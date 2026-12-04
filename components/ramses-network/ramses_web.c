#include "ramses_web.h"
#include "ramses_network.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "lwip/sockets.h"
#include "mbedtls/platform_util.h"

extern const char monitor_html[] asm("_binary_monitor_html_start");
extern const char setup_html[] asm("_binary_setup_html_start");

enum { FRAME_COUNT = 8, LINE_SIZE = 256 };
struct sample {
    uint64_t number;
    int64_t ms;
    char line[LINE_SIZE];
};
static struct sample frames[FRAME_COUNT];
static uint64_t received;
static portMUX_TYPE ring_lock = portMUX_INITIALIZER_UNLOCKED;
static httpd_handle_t server;
static uint32_t boot_id;
static atomic_bool monitor_enabled;

void ramses_web_rx(const char *line)
{
    if (!atomic_load(&monitor_enabled)) return;
    size_t size = strcspn(line, "\r\n");
    if (size >= LINE_SIZE) size = LINE_SIZE - 1;
    int64_t now = esp_timer_get_time() / 1000;
    portENTER_CRITICAL(&ring_lock);
    struct sample *frame = &frames[received % FRAME_COUNT];
    frame->number = ++received;
    frame->ms = now;
    memcpy(frame->line, line, size);
    frame->line[size] = 0;
    portEXIT_CRITICAL(&ring_lock);
}

// The IDF HTTP listener is dual-stack when IPv6 is enabled. IPv4 clients
// can therefore arrive as AF_INET or as IPv4-mapped AF_INET6 peers.
static uint32_t socket_ipv4(int fd, bool peer)
{
    struct sockaddr_storage address;
    socklen_t len = sizeof(address);
    struct sockaddr *sa = (struct sockaddr *)&address;
    if ((peer ? getpeername(fd, sa, &len) : getsockname(fd, sa, &len)) != 0) return 0;
    if (sa->sa_family == AF_INET) return ((struct sockaddr_in *)sa)->sin_addr.s_addr;
#if CONFIG_LWIP_IPV6
    if (sa->sa_family == AF_INET6) {
        struct in6_addr *ip = &((struct sockaddr_in6 *)sa)->sin6_addr;
        if (IN6_IS_ADDR_V4MAPPED(ip)) {
            uint32_t ipv4;
            memcpy(&ipv4, ip->s6_addr + 12, sizeof(ipv4));
            return ipv4;
        }
    }
#endif
    return 0;
}

static bool setup_interface(httpd_req_t *req)
{
    if (wifi_setup_state() == SETUP_OFF) return false;
    esp_netif_t *ap = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
    esp_netif_ip_info_t info;
    int fd = httpd_req_to_sockfd(req);
    if (!ap || esp_netif_get_ip_info(ap, &info) != ESP_OK || socket_ipv4(fd, false) != info.ip.addr)
        return false;
    wifi_sta_list_t clients;
    if (esp_wifi_ap_get_sta_list(&clients) != ESP_OK || clients.num != 1) return false;
    esp_netif_pair_mac_ip_t lease = {0};
    memcpy(lease.mac, clients.sta[0].mac, sizeof(lease.mac));
    return esp_netif_dhcps_get_clients_by_mac(ap, 1, &lease) == ESP_OK &&
        lease.ip.addr != 0 && lease.ip.addr == socket_ipv4(fd, true);
}

static bool monitor_access(httpd_req_t *req)
{
    uint32_t rule = NET_get_monitor_peer();
    if (rule == UINT32_MAX) return false;
    int fd = httpd_req_to_sockfd(req);
    uint32_t peer = socket_ipv4(fd, true);
    if (rule) return peer == rule;
    uint32_t ip = ntohl(peer);
    if (ip) return (ip >> 24) == 10 || (ip >> 20) == 0xac1 ||
                   (ip >> 16) == 0xc0a8 || (ip >> 16) == 0xa9fe;
#if CONFIG_LWIP_IPV6
    struct sockaddr_in6 addr;
    socklen_t len = sizeof(addr);
    if (getpeername(fd, (struct sockaddr *)&addr, &len) == 0 && addr.sin6_family == AF_INET6)
        return (addr.sin6_addr.s6_addr[0] & 0xfe) == 0xfc || IN6_IS_ADDR_LINKLOCAL(&addr.sin6_addr);
#endif
    return false;
}

static void response_headers(httpd_req_t *req, const char *type)
{
    httpd_resp_set_type(req, type);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(req, "Referrer-Policy", "no-referrer");
    httpd_resp_set_hdr(req, "Content-Security-Policy",
        "default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; connect-src 'self'; frame-ancestors 'none'; form-action 'none'");
}

static esp_err_t home(httpd_req_t *req)
{
    response_headers(req, "text/html; charset=utf-8");
    if (wifi_setup_state() == SETUP_OFF)
        return monitor_access(req) ? httpd_resp_sendstr(req, monitor_html) : httpd_resp_send_404(req);
    return setup_interface(req) ? httpd_resp_sendstr(req, setup_html) : httpd_resp_send_404(req);
}

static esp_err_t live(httpd_req_t *req)
{
    if (wifi_setup_state() != SETUP_OFF || !monitor_access(req)) return httpd_resp_send_404(req);
    response_headers(req, "text/plain; charset=utf-8");
    char query[80], cursor[24], epoch[16];
    uint64_t after = 0;
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK &&
        httpd_query_key_value(query, "boot", epoch, sizeof(epoch)) == ESP_OK &&
        strtoul(epoch, NULL, 10) == boot_id &&
        httpd_query_key_value(query, "after", cursor, sizeof(cursor)) == ESP_OK)
        after = strtoull(cursor, NULL, 10);

    portENTER_CRITICAL(&ring_lock);
    uint64_t newest = received;
    portEXIT_CRITICAL(&ring_lock);
    uint64_t first = newest < FRAME_COUNT ? 1 : newest - FRAME_COUNT + 1;
    if (after >= first && after <= newest) first = after + 1;
    char header[96];
    int length = snprintf(header, sizeof(header), "%" PRIu32 " %" PRIu64 " %" PRId64 " %u %u\n",
        boot_id, newest, esp_timer_get_time() / 1000,
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    esp_err_t err = httpd_resp_send_chunk(req, header, length);
    for (uint64_t n = first; n <= newest && err == ESP_OK; n++) {
        struct sample frame;
        portENTER_CRITICAL(&ring_lock);
        frame = frames[(n - 1) % FRAME_COUNT];
        portEXIT_CRITICAL(&ring_lock);
        if (frame.number != n) continue;  // A fresh frame arrived during the HTTP response.
        char row[LINE_SIZE + 48];
        length = snprintf(row, sizeof(row), "%" PRIu64 " %" PRId64 " %s\n", n, frame.ms, frame.line);
        err = httpd_resp_send_chunk(req, row, length);
    }
    return err == ESP_OK ? httpd_resp_send_chunk(req, NULL, 0) : err;
}

static esp_err_t setup_status(httpd_req_t *req)
{
    if (!setup_interface(req)) return httpd_resp_send_404(req);
    response_headers(req, "text/plain");
    switch (wifi_setup_state()) {
    case SETUP_TESTING: return httpd_resp_sendstr(req, "testing");
    case SETUP_FAILED: return httpd_resp_sendstr(req, "failed");
    case SETUP_SAVED: {
        esp_netif_ip_info_t info;
        esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
        char result[32] = "saved";
        if (sta && esp_netif_get_ip_info(sta, &info) == ESP_OK)
            snprintf(result, sizeof(result), "saved " IPSTR, IP2STR(&info.ip));
        return httpd_resp_sendstr(req, result);
    }
    default: return httpd_resp_sendstr(req, "ready");
    }
}

static esp_err_t setup_submit(httpd_req_t *req)
{
    if (!setup_interface(req)) return httpd_resp_send_404(req);
    response_headers(req, "text/plain");
    // A cross-origin HTML form cannot supply this header. No CORS preflight is allowed.
    char marker[4];
    if (httpd_req_get_hdr_value_str(req, "X-Ramses-Setup", marker, sizeof(marker)) != ESP_OK ||
        strcmp(marker, "1") != 0)
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Setup header required");
    uint8_t body[1 + 32 + 63];
    size_t size = req->content_len;
    if (size < 10 || size > sizeof(body))
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid length");
    wifi_credentials_t creds = {0};
    esp_err_t result = ESP_FAIL;
    size_t used = 0;
    while (used < size) {
        int count = httpd_req_recv(req, (char *)body + used, size - used);
        if (count <= 0) goto finish;
        used += count;
    }
    size_t ssid = body[0];
    if (!ssid || ssid > sizeof(creds.ssid) || size < 1 + ssid + 8 ||
        size > 1 + ssid + 63 || memchr(body + 1, 0, size - 1)) {
        result = httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid credentials format");
        goto finish;
    }
    memcpy(creds.ssid, body + 1, ssid);
    memcpy(creds.password, body + 1 + ssid, size - 1 - ssid);
    if (!wifi_setup_submit(&creds)) {
        httpd_resp_set_status(req, "409 Conflict");
        result = httpd_resp_sendstr(req, "Setup busy");
    } else {
        httpd_resp_set_status(req, "202 Accepted");
        result = httpd_resp_sendstr(req, "testing");
    }
finish:
    mbedtls_platform_zeroize(body, sizeof(body));
    mbedtls_platform_zeroize(&creds, sizeof(creds));
    return result;
}

void ramses_web_start(void)
{
    static int64_t next_attempt_us;
    if (server) return;
    int64_t now = esp_timer_get_time();
    if (now < next_attempt_us) return;
    next_attempt_us = now + 30000000;
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_open_sockets = 2;
    config.lru_purge_enable = true;
    config.recv_wait_timeout = 2;
    config.send_wait_timeout = 2;
    const httpd_uri_t routes[] = {
        { .uri = "/", .method = HTTP_GET, .handler = home },
        { .uri = "/live", .method = HTTP_GET, .handler = live },
        { .uri = "/setup/status", .method = HTTP_GET, .handler = setup_status },
        { .uri = "/setup", .method = HTTP_POST, .handler = setup_submit },
    };
    boot_id = esp_random();
    esp_err_t err = httpd_start(&server, &config);
    if (err == ESP_OK) {
        for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); i++) {
            err = httpd_register_uri_handler(server, &routes[i]);
            if (err != ESP_OK) break;
        }
    }
    if (err != ESP_OK) {
        ESP_LOGE("WEB", "HTTP server: %s", esp_err_to_name(err));
        if (server) httpd_stop(server);
        server = NULL;
    } else {
        atomic_store(&monitor_enabled, wifi_setup_state() == SETUP_OFF);
    }
}
