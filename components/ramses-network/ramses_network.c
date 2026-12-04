/********************************************************************
 * ramses_esp
 * ramses_network.c
 *
 * (C) 2023 Peter Price
 *
 * Network
 *
 */
#include <stdlib.h>
#include <stdatomic.h>
#include "lwip/sockets.h"
#include <string.h>
#include <time.h>

#include "freertos/FreeRTOS.h"

#include "esp_err.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "nvs.h"
#include "freertos/semphr.h"

#include "ramses-mqtt.h"
#include "ramses_ota.h"
#include "ramses_sntp.h"
#include "ramses_wifi.h"
#include "zigbee.h"

static const char* TAG = "NETWORK";

// NVS identifiers
#define NETWORK_NAMESPACE "network"

#define MQTT_BROKER "mqtt_broker"
#define MQTT_USER "mqtt_user"
#define MQTT_PASSWORD "mqtt_password"

#define SNTP_SERVER "sntp_server"
#define TIMEZONE "timezone"

#define NETWORK_MODE "net_mode"
#define NET_MODE_ZIGBEE "zigbee"
#define NET_MODE_WIFI    "wifi"

#include "network_cmd.h"
#include "ramses_network.h"

/********************************************************************************
 * Network context
 */

struct network_data {
    nvs_handle_t nvs;
    SemaphoreHandle_t lock;

    char net_mode[8];  /* "zigbee" or "wifi" — read from NVS at boot */

    char* mqtt_broker;
    char* mqtt_user;
    char* mqtt_password;

    char* sntp_server;
    char* timezone;
};

static struct network_data* network_ctxt(void)
{
    static struct network_data data;
    static struct network_data* ctxt = NULL;
    if (!ctxt) {
        ctxt = &data;
        // Runtime initialisation ?
    }

    return ctxt;
}

/********************************************************************************
 * MQTT broker uri
 */

static char *read_setting(nvs_handle_t nvs, const char *key)
{
    size_t size = 0;
    if (nvs_get_str(nvs, key, NULL, &size) != ESP_OK || !size) return NULL;
    char *value = malloc(size);
    if (value && nvs_get_str(nvs, key, value, &size) != ESP_OK) {
        free(value);
        return NULL;
    }
    return value;
}

void NET_lock_settings(void) { xSemaphoreTake(network_ctxt()->lock, portMAX_DELAY); }
void NET_unlock_settings(void) { xSemaphoreGive(network_ctxt()->lock); }

/* Caller holds the settings mutex. Readers see only committed values. */
static esp_err_t save_setting(const char *key, char **current, const char *value)
{
    struct network_data *ctxt = network_ctxt();
    if (!value || !*value) return ESP_ERR_INVALID_ARG;
    if (*current && strcmp(*current, value) == 0) return ESP_OK;
    char *next = strdup(value);
    if (!next) return ESP_ERR_NO_MEM;
    esp_err_t err = nvs_set_str(ctxt->nvs, key, next);
    if (err == ESP_OK) err = nvs_commit(ctxt->nvs);
    if (err == ESP_OK) {
        free(*current);
        *current = next;
    } else {
        free(next);
    }
    return err;
}

esp_err_t NET_set_mqtt_broker(const char *value)
{
    NET_lock_settings();
    esp_err_t err = save_setting(MQTT_BROKER, &network_ctxt()->mqtt_broker, value);
    NET_unlock_settings();
    return err;
}

const char *NET_get_mqtt_broker(void) { return network_ctxt()->mqtt_broker; }

esp_err_t NET_set_mqtt_user(const char *value)
{
    NET_lock_settings();
    esp_err_t err = save_setting(MQTT_USER, &network_ctxt()->mqtt_user, value);
    NET_unlock_settings();
    return err;
}

const char *NET_get_mqtt_user(void) { return network_ctxt()->mqtt_user; }

esp_err_t NET_set_mqtt_password(const char *value)
{
    NET_lock_settings();
    esp_err_t err = save_setting(MQTT_PASSWORD, &network_ctxt()->mqtt_password, value);
    NET_unlock_settings();
    return err;
}

const char *NET_get_mqtt_password(void) { return network_ctxt()->mqtt_password; }

esp_err_t NET_set_sntp_server(const char *value)
{
    if (!value || strlen(value) >= 32) return ESP_ERR_INVALID_ARG;
    NET_lock_settings();
    esp_err_t err = save_setting(SNTP_SERVER, &network_ctxt()->sntp_server, value);
    NET_unlock_settings();
    return err;
}

static struct tz {
    char const* abbrev;
    char const* tz_str;
} const tz_list[] = {
    // List of timezones where ramses_esp is likely to be used
    { "GMT", "GMT0BST-1,M3.5.0/01,M10.5.0/02" },
    { "CET", "CET-1CEST-2,M3.5.0/02,M10.5.0/03" },
    { "EET", "EET-2EEST-3,M3.5.0/03,M10.5.0/04" },
    { "WET", "WET0WEST-1,M3.5.0/01,M10.5.0/02" },
    { "IST", "IST-1GMT0,M10.5.0/02,M3.5.0/01" },
    { NULL, NULL }
};

static void net_timezone(char const* tz)
{
    setenv("TZ", tz, 1);
    tzset();
}

static char const* find_timezone(char const* zone)
{
    struct tz const* pTz = tz_list;
    do {
        if (!strcmp(pTz->abbrev, zone)) {
            zone = pTz->tz_str;
            break;
        }
        pTz++;
    } while (pTz->abbrev != NULL);

    // If we didn't find a matching abbreviation return the original string
    return zone;
}

esp_err_t NET_set_timezone(const char *value)
{
    if (!value || !*value) return ESP_ERR_INVALID_ARG;
    struct network_data *ctxt = network_ctxt();
    NET_lock_settings();
    esp_err_t err = save_setting(TIMEZONE, &ctxt->timezone, find_timezone(value));
    if (err == ESP_OK) net_timezone(ctxt->timezone);
    NET_unlock_settings();
    return err;
}

static void net_get_mode(struct network_data* ctxt)
{
    size_t len = sizeof(ctxt->net_mode);
    esp_err_t err = nvs_get_str(ctxt->nvs, NETWORK_MODE, ctxt->net_mode, &len);
    if (err != ESP_OK)
        strncpy(ctxt->net_mode, NET_MODE_WIFI, sizeof(ctxt->net_mode));
}

esp_err_t NET_set_mode(const char *mode)
{
    if (!mode || (strcmp(mode, NET_MODE_WIFI) && strcmp(mode, NET_MODE_ZIGBEE)))
        return ESP_ERR_INVALID_ARG;
    NET_lock_settings();
    nvs_handle_t nvs = network_ctxt()->nvs;
    esp_err_t err = nvs_set_str(nvs, NETWORK_MODE, mode);
    if (err == ESP_OK) err = nvs_commit(nvs);
    NET_unlock_settings();
    return err;
}

const char* NET_get_mode(void)
{
    struct network_data* ctxt = network_ctxt();
    return ctxt ? ctxt->net_mode : NET_MODE_WIFI;
}

/* Network byte order. Zero selects LAN clients; all ones disables HTTP monitoring. */
static _Atomic uint32_t monitor_peer;

uint32_t NET_get_monitor_peer(void) { return atomic_load(&monitor_peer); }

esp_err_t NET_set_monitor_peer(const char *value)
{
    struct in_addr address = {0};
    if (!strcmp(value, "off")) address.s_addr = UINT32_MAX;
    else if (strcmp(value, "lan") &&
             (inet_pton(AF_INET, value, &address) != 1 || !address.s_addr || address.s_addr == UINT32_MAX))
        return ESP_ERR_INVALID_ARG;
    NET_lock_settings();
    nvs_handle_t nvs = network_ctxt()->nvs;
    esp_err_t err = nvs_set_u32(nvs, "monitor_peer", address.s_addr);
    if (err == ESP_OK) err = nvs_commit(nvs);
    if (err == ESP_OK) atomic_store(&monitor_peer, address.s_addr);
    NET_unlock_settings();
    return err;
}

void NET_show_timezones(void)
{
    struct tz const* pTz = tz_list;

    printf("Supported timezones (For other zones specify full string)\n");
    do {
        printf("%-4s %s\n", pTz->abbrev, pTz->tz_str);
        pTz++;
    } while (pTz->abbrev != NULL);
}

/********************************************************************************
 * Initialisation
 */
void ramses_network_init(BaseType_t coreID)
{
    struct network_data* ctxt = network_ctxt();

    ctxt->lock = xSemaphoreCreateMutex();
    ESP_ERROR_CHECK(ctxt->lock ? ESP_OK : ESP_ERR_NO_MEM);

    ESP_ERROR_CHECK(esp_netif_init());

    esp_err_t err = nvs_open(NETWORK_NAMESPACE, NVS_READWRITE, &ctxt->nvs);
    if (err == ESP_OK) {
        ctxt->mqtt_broker = read_setting(ctxt->nvs, MQTT_BROKER);
        ctxt->mqtt_user = read_setting(ctxt->nvs, MQTT_USER);
        ctxt->mqtt_password = read_setting(ctxt->nvs, MQTT_PASSWORD);
        ctxt->sntp_server = read_setting(ctxt->nvs, SNTP_SERVER);
        ctxt->timezone = read_setting(ctxt->nvs, TIMEZONE);
        if (ctxt->timezone) net_timezone(ctxt->timezone);
        net_get_mode(ctxt);
    } else {
        strncpy(ctxt->net_mode, NET_MODE_WIFI, sizeof(ctxt->net_mode));
    }

    uint32_t peer = UINT32_MAX;
    if (err == ESP_OK) {
        esp_err_t read = nvs_get_u32(ctxt->nvs, "monitor_peer", &peer);
        if (read == ESP_ERR_NVS_NOT_FOUND) peer = 0;
        else if (read != ESP_OK) peer = UINT32_MAX;
    }
    atomic_store(&monitor_peer, peer);
    network_register();
    ESP_LOGI(TAG, "Network mode: %s", ctxt->net_mode);

    if (strcmp(ctxt->net_mode, NET_MODE_WIFI) == 0) {
        if (ctxt->sntp_server)
            ramses_sntp_init(coreID, ctxt->sntp_server);
        ramses_ota_init(coreID);
        ramses_wifi_init(coreID);
        ramses_mqtt_init(coreID);
    } else {
        /* Default: zigbee */
        ramses_zigbee_init(coreID);
    }
}
