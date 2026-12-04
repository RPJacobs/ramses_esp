/********************************************************************
 * ramses_esp
 * ramses-mqtt.c
 *
 * (C) 2023 Peter Price
 *
 * MQTT Client
 *
 */
#include <string.h>

static const char* TAG = "MQTT";
#include "esp_log.h"

#include "esp_app_desc.h"
#include "esp_event.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "cJSON.h"
#include "mqtt_client.h"

#include "esp_system.h"
#include "../ramses-network/ramses_ota.h"
#include "device.h"
#include "gateway.h"
#include "ramses-mqtt.h"
#include "ramses_wifi.h"
#include "ramses_network.h"
#include "mqtt_update.h"

/****************************************************
 * States
 */
#define MQTT_STATE_LIST                     \
    MQTT_STATE(MQTT_IDLE, "Idle")           \
    MQTT_STATE(MQTT_WAIT, "Wait")           \
    MQTT_STATE(MQTT_START, "Start")         \
    MQTT_STATE(MQTT_STARTING, "Starting")   \
    MQTT_STATE(MQTT_CONNECTED, "Connected") \
    MQTT_STATE(MQTT_ACTIVE, "Active")       \
    MQTT_STATE(MQTT_DISCONNECTED, "Disconnected")

#define MQTT_STATE(_e, _t) _e,
enum mqtt_state {
    MQTT_STATE_LIST
        MQTT_STATE_MAX
};
#undef MQTT_STATE

static char const* mqtt_state_text(enum mqtt_state state)
{
    static char const* const state_text[MQTT_STATE_MAX] = {
#define MQTT_STATE(_e, _t) _t,
        MQTT_STATE_LIST
#undef MQTT_STATE
    };

    char const* text = "Unknown";
    if (state < MQTT_STATE_MAX)
        text = state_text[state];

    return text;
}

struct mqtt_data {
    BaseType_t coreID;
    TaskHandle_t task;

    enum mqtt_state state;
    char root[20];
    char topic[32];

    esp_mqtt_client_config_t cfg;
    esp_mqtt_client_handle_t client;

    uint8_t info;
    int wait_ticks;  /* reconnect backoff counter */
};

static struct mqtt_data* mqtt_ctxt(void)
{
    static struct mqtt_data mqtt = {
        .state = MQTT_IDLE,
        .root = CONFIG_MQTT_ROOT,
        .cfg = {
            .outbox.limit = 16 * 1024,
            .session = {
                .last_will = {
                    .msg = "offline",
                    .topic = mqtt.topic,
                    .qos = 1,
                    .retain = 1,
                },
                .keepalive = 60,
            },
        },
        .info = 0,
    };
    static struct mqtt_data* ctxt
        = NULL;
    if (!ctxt) {
        ctxt = &mqtt;
        // Runtime Initialisation?
    }

    return ctxt;
}

static void log_error_if_nonzero(const char* message, int error_code)
{
    if (error_code != 0) {
        ESP_LOGE(TAG, "Last error %s: 0x%x", message, error_code);
    }
}

static bool mqtt_broker_configured(struct mqtt_data* ctxt)
{
    bool res;

    // Most recent config
    char const* uri = NET_get_mqtt_broker();
    char const* user = NET_get_mqtt_user();
    char const* password = NET_get_mqtt_password();

    res = uri && uri[0] != '\0';
    if (res) { // Have URI, are we trying to authenticate
        if (user || password) {
            res = user && password; // Need both
            if (res)
                res = user[0] != '\0';
            if (res)
                res = password[0] != '\0';
        }
    }

    if (res) {
        ctxt->cfg.broker.address.uri = uri;
        ctxt->cfg.credentials.username = user;
        ctxt->cfg.credentials.authentication.password = password;
    }

    return res;
}

static void mqtt_set_state(struct mqtt_data* ctxt, enum mqtt_state newState)
{
    if (ctxt) {
        if (ctxt->state != newState) {
            ESP_LOGI(TAG, "state %s->%s ", mqtt_state_text(ctxt->state), mqtt_state_text(newState));
            ctxt->state = newState;
        }
    }
}

/****************************************************
 * Information topics
 */

typedef void (*info_field)(struct mqtt_data* ctxt, char* topic);

enum info_topic {
    INFO_FW,
    INFO_VER,
    // last
    INFO_MAX
};

static void publish_firmware(struct mqtt_data* ctxt, char* topic)
{
    const esp_app_desc_t* app = esp_app_get_description();
    strcat(topic, "/firmware");
    (void)esp_mqtt_client_publish(ctxt->client, topic, app->project_name, strlen(app->project_name), 1, 1);
}

static void publish_version(struct mqtt_data* ctxt, char* topic)
{
    const esp_app_desc_t* app = esp_app_get_description();
    strcat(topic, "/version");
    (void)esp_mqtt_client_publish(ctxt->client, topic, app->version, strlen(app->version), 1, 1);
}

static void mqtt_publish_info(struct mqtt_data* ctxt)
{
    static info_field const publish[INFO_MAX] = {
        [INFO_FW] = publish_firmware,
        [INFO_VER] = publish_version,
    };
    if (ctxt->info < INFO_MAX) {
        char topic[64];
        sprintf(topic, "%s/info", ctxt->topic);
        publish[ctxt->info](ctxt, topic);
        ctxt->info++;
    }
}

/*******************************************************************************
 * RX message
 */
static void mqtt_publish_rx(struct mqtt_data* ctxt, char const* ts, char const* msg)
{
    /* Both strings come from the firmware's RAMSES and ISO timestamp formatters.
     * Enforce their printable JSON alphabet before writing into the fixed buffer. */
    size_t length = strcspn(msg, "\r\n");
    if (length > 255 || strlen(ts) > 40 || ts[strspn(ts, "0123456789-T:+.Z")]) return;
    for (size_t i = 0; i < length; ++i)
        if ((unsigned char)msg[i] < 32 || (unsigned char)msg[i] > 126 ||
            msg[i] == '"' || msg[i] == '\\') return;
    char payload[320], topic[64];
    int written = snprintf(payload, sizeof(payload), "{\"msg\":\"%.*s\",\"ts\":\"%s\"}", (int)length, msg, ts);
    if (written <= 0 || written >= sizeof(payload)) return;
    snprintf(topic, sizeof(topic), "%s/rx", ctxt->topic);
    esp_mqtt_client_enqueue(ctxt->client, topic, payload, written, 1, 0, true);
}

void MQTT_publish_rx(char const* ts, char const* msg)
{
    struct mqtt_data* ctxt = mqtt_ctxt();
    if (ctxt->state == MQTT_ACTIVE)
        mqtt_publish_rx(ctxt, ts, msg);
}

/*******************************************************************************
 * TX message
 */
static void mqtt_subscribe_tx(struct mqtt_data* ctxt)
{
    char topic[64];
    sprintf(topic, "%s/tx", ctxt->topic);
    esp_mqtt_client_subscribe(ctxt->client, topic, 0);
}

/* Limit the stack used by cJSON's recursive parser on the MQTT worker. */
static bool json_within_limits(const char *data, size_t size)
{
    unsigned depth = 0;
    bool quoted = false;
    for (size_t i = 0; i < size; ++i) {
        char c = data[i];
        if (quoted && c == '\\') {
            if (++i == size || (size - i >= 5 && !memcmp(data + i, "u0000", 5))) return false;
        } else if (c == '"') {
            quoted = !quoted;
        } else if (!quoted && (c == '{' || c == '[')) {
            if (++depth > 8) return false;
        } else if (!quoted && (c == '}' || c == ']')) {
            if (!depth) return false;
            --depth;
        }
    }
    return !depth && !quoted;
}

static void mqtt_process_tx(struct mqtt_data* ctxt, char const* data, int dataLen)
{
    if (!data || dataLen <= 0 || dataLen > 512 || memchr(data, 0, dataLen) ||
        !json_within_limits(data, dataLen))
        return;

    const char *end = NULL;
    cJSON *json = cJSON_ParseWithLengthOpts(data, (size_t)dataLen, &end, false);
    if (!json) return;
    const char *limit = data + dataLen;
    while (end < limit && (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n'))
        ++end;
    const cJSON *msg = cJSON_GetObjectItemCaseSensitive(json, "msg");
    if (end == limit && cJSON_IsObject(json) && cJSON_IsString(msg)) {
        const char *line = msg->valuestring;
        if (line && *line && strlen(line) < 256 && !strpbrk(line, "\r\n"))
            gateway_tx(line);
    }
    cJSON_Delete(json);
}

/*******************************************************************************
 * General command
 */

static void mqtt_subscribe_cmd(struct mqtt_data* ctxt)
{
    char topic[64];
    sprintf(topic, "%s/cmd/cmd", ctxt->topic);
    esp_mqtt_client_subscribe(ctxt->client, topic, 2);
}

static void mqtt_publish_cmd_result(struct mqtt_data* ctxt, char const* cmd, esp_err_t err, int retVal)
{
    char topic[192];
    char data[128];

    (void)snprintf(topic, sizeof(topic), "%s/cmd/result", ctxt->topic);
    int n = snprintf(data, sizeof(data), "{ \"cmd\":\"%s\", \"err\":\"%s\", \"return\":%d} ", cmd ? cmd : "", esp_err_to_name(err), retVal);
    if (n < 0) {
        data[0] = '\0';
    }
    // snprintf guarantees NUL-termination; if truncated, publish the truncated string
    (void)esp_mqtt_client_publish(ctxt->client, topic, data, strlen(data), 0, 0);
}

static void mqtt_publish_cmd_result_str(struct mqtt_data* ctxt, char const* cmd, esp_err_t err, char const* retVal)
{
    char topic[192];
    char data[128];

    (void)snprintf(topic, sizeof(topic), "%s/cmd/result", ctxt->topic);
    int n = snprintf(data, sizeof(data), "{ \"cmd\":\"%s\", \"err\":\"%s\", \"return\":\"%s\"} ", cmd ? cmd : "", esp_err_to_name(err), retVal ? retVal : "");
    if (n < 0) {
        data[0] = '\0';
    }
    (void)esp_mqtt_client_publish(ctxt->client, topic, data, strlen(data), 0, 0);
}

static void mqtt_process_cmd(struct mqtt_data* ctxt, char const* data, int dataLen)
{
    char command[128];
    esp_err_t err = ESP_ERR_INVALID_ARG;
    if (dataLen < 1 || dataLen >= sizeof(command)) goto result;
    for (int i = 0; i < dataLen; ++i)
        if ((unsigned char)data[i] < 32 || (unsigned char)data[i] > 126) goto result;
    memcpy(command, data, dataLen);
    command[dataLen] = 0;

    if (!strcmp(command, "!V")) {
        const esp_app_desc_t *app = esp_app_get_description();
        char version[sizeof("# evofw3 ") + sizeof(app->version)];
        snprintf(version, sizeof(version), "# evofw3 %s", app->version);
        mqtt_publish_cmd_result_str(ctxt, "!V", ESP_OK, version);
        return;
    }
    if (!strcmp(command, "reset")) {
        esp_restart();
        return;
    }
    if (!strcmp(command, "ota check"))
        err = mqtt_update_check();
    else if (!strncmp(command, "ota install ", 12))
        err = ota_start_version(command + 12, false);
    else if (!strncmp(command, "sntp server ", 12)) {
        const char *host = command + 12;
        if (*host && strspn(host, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.:-") == strlen(host))
            err = NET_set_sntp_server(host);
    } else if (!strncmp(command, "timezone ", 9)) {
        const char *zone = command + 9;
        if (*zone && !strchr(zone, ' ')) err = NET_set_timezone(zone);
    } else {
        err = ESP_ERR_NOT_SUPPORTED;
    }
result:
    mqtt_publish_cmd_result(ctxt, "command", err, err);
}

/*******************************************************************************
 * Process subscribed topics
 */

static void mqtt_process_data(struct mqtt_data* ctxt, esp_mqtt_event_handle_t event)
{
    if (mqtt_update_command(event)) return;
    if (event->retain || !event->data || event->data_len <= 0 ||
        event->current_data_offset != 0 || event->data_len != event->total_data_len)
        return;

    size_t base_len = strlen(ctxt->topic);
    if (!event->topic || event->topic_len <= (int)base_len ||
        memcmp(event->topic, ctxt->topic, base_len) != 0)
        return;
    const char *suffix = event->topic + base_len;
    size_t length = event->topic_len - base_len;
    if (length == sizeof("/tx") - 1 && memcmp(suffix, "/tx", length) == 0)
        mqtt_process_tx(ctxt, event->data, event->data_len);
    else if (length == sizeof("/cmd/cmd") - 1 && memcmp(suffix, "/cmd/cmd", length) == 0)
        mqtt_process_cmd(ctxt, event->data, event->data_len);
}

static void mqtt_event_handler(void* handler_args, esp_event_base_t base, int32_t event_id, void* event_data)
{
    struct mqtt_data* ctxt = handler_args;

    ESP_LOGD(TAG, "Event dispatched from event loop base=%s, event_id=%" PRIi32 "", base, event_id);
    esp_mqtt_event_handle_t event = event_data;
    //  esp_mqtt_client_handle_t client = event->client;
    switch ((esp_mqtt_event_id_t)event_id) {
    case MQTT_EVENT_CONNECTED:
        ESP_LOGI(TAG, "MQTT_EVENT_CONNECTED");
        mqtt_set_state(ctxt, MQTT_CONNECTED);
        break;

    case MQTT_EVENT_DISCONNECTED:
        ESP_LOGI(TAG, "MQTT_EVENT_DISCONNECTED");
        printf("# MQTT: Disonnected\n");
        mqtt_set_state(ctxt, MQTT_DISCONNECTED);
        break;

    case MQTT_EVENT_SUBSCRIBED:
        ESP_LOGI(TAG, "MQTT_EVENT_SUBSCRIBED, msg_id=%d", event->msg_id);
        break;

    case MQTT_EVENT_UNSUBSCRIBED:
        ESP_LOGI(TAG, "MQTT_EVENT_UNSUBSCRIBED, msg_id=%d", event->msg_id);
        break;

    case MQTT_EVENT_PUBLISHED:
        ESP_LOGI(TAG, "MQTT_EVENT_PUBLISHED, msg_id=%d %s", event->msg_id, esp_log_system_timestamp());
        break;

    case MQTT_EVENT_DATA:
        mqtt_process_data(ctxt, event);
        break;

    case MQTT_EVENT_ERROR:
        ESP_LOGI(TAG, "MQTT_EVENT_ERROR");
        if (event->error_handle->error_type == MQTT_ERROR_TYPE_TCP_TRANSPORT) {
            log_error_if_nonzero("reported from esp-tls", event->error_handle->esp_tls_last_esp_err);
            log_error_if_nonzero("reported from tls stack", event->error_handle->esp_tls_stack_err);
            log_error_if_nonzero("captured as transport's socket errno", event->error_handle->esp_transport_sock_errno);
            ESP_LOGI(TAG, "Last errno string (%s)", strerror(event->error_handle->esp_transport_sock_errno));
        }
        break;

    default:
        ESP_LOGI(TAG, "Other event id:%d", event->event_id);
        break;
    }
}

static void mqtt_state_machine(struct mqtt_data* ctxt)
{

    switch (ctxt->state) {
    case MQTT_IDLE:
        mqtt_set_state(ctxt, MQTT_WAIT);
        break;

    case MQTT_WAIT:
        if (ctxt->wait_ticks > 0) {
            ctxt->wait_ticks--;
        } else if (wifi_is_connected()) {
            mqtt_set_state(ctxt, MQTT_START);
        }
        break;

    case MQTT_START:
        char const* dev = device();
        if (dev[0]) {
            if (ctxt->client) {
                /* Client exists from a previous connection — reconnect without
                 * destroying it. Calling destroy() while esp_mqtt_task is still
                 * running causes a crash (MEPC=0x00010008 race condition). */
                ESP_LOGI(TAG, "Reconnecting to MQTT broker");
                printf("# MQTT: Reconnecting to broker\n");
                esp_mqtt_client_reconnect(ctxt->client);
            } else {
                /* Fresh start: create and start a new client. */
                sprintf(ctxt->topic, "%s/%s", ctxt->root, dev);
                NET_lock_settings();
                if (mqtt_broker_configured(ctxt))
                    ctxt->client = esp_mqtt_client_init(&ctxt->cfg);
                NET_unlock_settings();
                if (!ctxt->client) {
                    ESP_LOGD(TAG, "MQTT client waiting for configuration or memory");
                    ctxt->wait_ticks = 5000 / 50;
                    mqtt_set_state(ctxt, MQTT_WAIT);
                    break;
                }
                ESP_LOGI(TAG, "Connecting to MQTT broker");
                printf("# MQTT: Connecting to broker\n");
                esp_mqtt_client_register_event(ctxt->client, ESP_EVENT_ANY_ID, mqtt_event_handler, ctxt);
                esp_mqtt_client_start(ctxt->client);
            }
            mqtt_set_state(ctxt, MQTT_STARTING);
        }
        break;

    case MQTT_STARTING:
        break;

    case MQTT_CONNECTED:
        printf("# MQTT: Connected\n");
        ctxt->info = 0;  // re-publish firmware/version info on every (re)connect
        esp_mqtt_client_publish(ctxt->client, ctxt->topic, "online", strlen("online"), 1, 1);
        mqtt_subscribe_tx(ctxt);
        mqtt_subscribe_cmd(ctxt);
        mqtt_update_connected(ctxt->client, ctxt->topic);
        mqtt_set_state(ctxt, MQTT_ACTIVE);
        break;

    case MQTT_ACTIVE:
        if (ctxt->info < INFO_MAX)
            mqtt_publish_info(ctxt);
        break;

    case MQTT_DISCONNECTED:
        /* Do NOT call stop()+destroy() here. The esp_mqtt_task is still running
         * when this state is entered (the disconnect event was dispatched from
         * within that task). Destroying the handle while the task runs causes
         * a use-after-free crash (MEPC=0x00010008 / Instruction access fault).
         * Instead we keep the client alive and use esp_mqtt_client_reconnect()
         * in MQTT_START, which is safe to call from any context. */
        ctxt->wait_ticks = 5000 / 50;
        mqtt_set_state(ctxt, MQTT_WAIT);
        break;

    default:
        break;
    };
}

static void Mqtt(void* param)
{
    struct mqtt_data* ctxt = param;

    ESP_LOGI(TAG, "Task Started");

    do {
        mqtt_state_machine(ctxt);
        vTaskDelay(50 / portTICK_PERIOD_MS);
    } while (1);
}

MQTT_HNDL ramses_mqtt_init(BaseType_t coreID)
{
    struct mqtt_data* ctxt = mqtt_ctxt();
    ctxt->coreID = coreID;
    esp_log_level_set(TAG, CONFIG_MQTT_LOG_LEVEL);
    ESP_LOGI(TAG, "MQTT started");
    xTaskCreatePinnedToCore(Mqtt, "MQTT", 4096, ctxt, 10, &ctxt->task, ctxt->coreID);

    return ctxt;
}

