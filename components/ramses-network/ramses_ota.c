/********************************************************************
 * ramses_esp
 * ramses_ota.c
 *
 * (C) 2023 Peter Price
 *
 * Over The Air upgrade
 *
 */

#include <string.h>
#include <stdlib.h>

static const char* TAG = "OTA";
#include "esp_log.h"

#include "esp_crt_bundle.h"
#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "ota_cmd.h"
#include "ramses_ota.h"
#include "firmware_update.h"
extern void mqtt_update_progress(bool active, int percent);

struct ota_data {
    BaseType_t coreID;

    char version[16];
    uint8_t force;

    esp_https_ota_handle_t ota_handle;
};
static portMUX_TYPE ota_config_lock = portMUX_INITIALIZER_UNLOCKED;

struct ota_data* ota_ctxt(void)
{
    static struct ota_data Ctxt = {
        .version = CONFIG_OTA_VERSION,

        .ota_handle = NULL,
    };
    return &Ctxt;
}

esp_err_t _http_event_handler(esp_http_client_event_t* evt)
{
    switch (evt->event_id) {
    case HTTP_EVENT_ERROR:
        ESP_LOGD(TAG, "HTTP_EVENT_ERROR");
        break;
    case HTTP_EVENT_ON_CONNECTED:
        ESP_LOGD(TAG, "HTTP_EVENT_ON_CONNECTED");
        break;
    case HTTP_EVENT_HEADER_SENT:
        ESP_LOGD(TAG, "HTTP_EVENT_HEADER_SENT");
        break;
    case HTTP_EVENT_ON_HEADER:
        ESP_LOGD(TAG, "HTTP_EVENT_ON_HEADER");
        break;
    case HTTP_EVENT_ON_DATA:
        ESP_LOGD(TAG, "HTTP_EVENT_ON_DATA, len=%d", evt->data_len);
        break;
    case HTTP_EVENT_ON_FINISH:
        ESP_LOGD(TAG, "HTTP_EVENT_ON_FINISH");
        break;
    case HTTP_EVENT_DISCONNECTED:
        ESP_LOGD(TAG, "HTTP_EVENT_DISCONNECTED");
        break;
    case HTTP_EVENT_REDIRECT:
        ESP_LOGD(TAG, "HTTP_EVENT_REDIRECT");
        break;
    }

    return ESP_OK;
}

static esp_err_t ota_begin(esp_https_ota_config_t* config, struct ota_data* ctxt)
{
    esp_err_t err = esp_https_ota_begin(config, &ctxt->ota_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "OTA Begin failed");
    }

    return err;
}

static esp_err_t ota_check_file_hdr(struct ota_data* ctxt)
{
    esp_app_desc_t app_info;
    esp_err_t err = esp_https_ota_get_img_desc(ctxt->ota_handle, &app_info);
    if (err != ESP_OK) return err;
    if (strncmp(app_info.project_name, "ramses_esp_c6", sizeof(app_info.project_name)))
        return ESP_ERR_INVALID_ARG;
    if (!memchr(app_info.version, 0, sizeof(app_info.version))) return ESP_ERR_INVALID_VERSION;
    if (strcmp(ctxt->version, "latest") && strcmp(ctxt->version, app_info.version))
        return ESP_ERR_INVALID_VERSION;
    uint32_t version;
    if (!ota_parse_version(app_info.version, &version) || version < RAMSES_OTA_FILE_VERSION ||
        (!ctxt->force && version == RAMSES_OTA_FILE_VERSION)) return ESP_ERR_INVALID_VERSION;
    ESP_LOGI(TAG, "Downloading firmware %s", app_info.version);
    return ESP_OK;
}

static esp_err_t ota_download_file(struct ota_data* ctxt)
{
    esp_err_t err;

    while (1) {
        err = esp_https_ota_perform(ctxt->ota_handle);
        int size = esp_https_ota_get_image_size(ctxt->ota_handle);
        if (size > 0) mqtt_update_progress(true, (int)((int64_t)esp_https_ota_get_image_len_read(ctxt->ota_handle) * 100 / size));
        if (err != ESP_ERR_HTTPS_OTA_IN_PROGRESS) {
            break;
        }
    }

    return err;
}

static esp_err_t ota_finish(struct ota_data* ctxt)
{
    esp_err_t err = ESP_FAIL;

    if (esp_https_ota_is_complete_data_received(ctxt->ota_handle) != true) {
        // the OTA image was not completely received and user can customise the response to this situation.
        ESP_LOGE(TAG, "Complete data was not received.");
        printf("# OTA: complete data was not received\n");
    } else {
        err = esp_https_ota_finish(ctxt->ota_handle);
        ctxt->ota_handle = NULL;
        if (err != ESP_OK) {
            if (err == ESP_ERR_OTA_VALIDATE_FAILED) {
                ESP_LOGE(TAG, "Image validation failed, image is corrupted");
                printf("# OTA: Image corrupted\n");
            } else {
                printf("# OTA: upgrde failed\n");
                ESP_LOGE(TAG, "upgrade failed 0x%x", err);
            }
        }
    }
    return err;
}

static void Ota(void* param)
{
    esp_err_t err;
    struct ota_data* ctxt = param;

    char url[256];
    esp_http_client_config_t config = {
        .url = url,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .event_handler = _http_event_handler,
        .keep_alive_enable = true,
        .buffer_size_tx = 4096,
    };
    esp_https_ota_config_t ota_config = {
        .http_config = &config,
    };

    ESP_LOGI(TAG, "Task Started");
    int length;
    if (!strcmp(ctxt->version, "latest"))
        length = snprintf(url, sizeof(url), "%s/latest/download/%s", CONFIG_OTA_URL_SERVER, CONFIG_OTA_FILENAME);
    else
        length = snprintf(url, sizeof(url), "%s/download/%s/%s", CONFIG_OTA_URL_SERVER, ctxt->version, CONFIG_OTA_FILENAME);
    ESP_LOGI(TAG, "URL <%s>", url);

    err = length > 0 && length < sizeof(url) ? ota_begin(&ota_config, ctxt) : ESP_ERR_INVALID_SIZE;
    if (err == ESP_OK) {
        err = ota_check_file_hdr(ctxt);
        if (err == ESP_OK)
            err = ota_download_file(ctxt);
        if (err == ESP_OK)
            err = ota_finish(ctxt);
        if (err != ESP_OK && ctxt->ota_handle)
            esp_https_ota_abort(ctxt->ota_handle);
    }
    ctxt->ota_handle = NULL;
    free(ctxt);

    if (err == ESP_OK) {
        printf("# OTA: Upgrade complete. Rebooting ...\n");
        ESP_LOGI(TAG, "ESP_HTTPS_OTA upgrade successful. Rebooting ...");
        vTaskDelay(1000 / portTICK_PERIOD_MS);
        esp_restart();
    } else {
        mqtt_update_progress(false, 0);
        firmware_update_release();
        vTaskDelete(NULL);
    }
}

/********************************************************************
 * External commands
 */
bool ota_parse_version(const char *text, uint32_t *version)
{
    if (!text || *text++ != 'v') return false;
    uint32_t result = 0;
    for (int i = 0; i < 3; ++i) {
        if (*text < '0' || *text > '9') return false;
        unsigned part = 0;
        do {
            part = part * 10 + (*text++ - '0');
            if (part > 255) return false;
        } while (*text >= '0' && *text <= '9');
        result = (result << 8) | part;
        if (i < 2 && *text++ != '.') return false;
    }
    if (*text) return false;
    *version = result << 8;
    return true;
}

static bool valid_target(const char *version)
{
    uint32_t numeric;
    return version && strlen(version) < sizeof(ota_ctxt()->version) &&
        (!strcmp(version, "latest") || ota_parse_version(version, &numeric));
}

esp_err_t ota_set_version(const char *version)
{
    if (!valid_target(version)) return ESP_ERR_INVALID_VERSION;
    portENTER_CRITICAL(&ota_config_lock);
    strlcpy(ota_ctxt()->version, version, sizeof(ota_ctxt()->version));
    portEXIT_CRITICAL(&ota_config_lock);
    return ESP_OK;
}

esp_err_t ota_start_version(const char *version, bool force)
{
    if (version && !valid_target(version)) return ESP_ERR_INVALID_VERSION;
    if (!firmware_update_claim()) return ESP_ERR_INVALID_STATE;
    struct ota_data* ctxt = malloc(sizeof(*ctxt));
    if (!ctxt) {
        firmware_update_release();
        return ESP_ERR_NO_MEM;
    }
    portENTER_CRITICAL(&ota_config_lock);
    *ctxt = *ota_ctxt();
    portEXIT_CRITICAL(&ota_config_lock);
    if (version) strlcpy(ctxt->version, version, sizeof(ctxt->version));
    ctxt->force = force;
    mqtt_update_progress(true, 0);
    if (xTaskCreatePinnedToCore(Ota, "OTA", 8 * 1024, ctxt, 5, NULL, ctxt->coreID) != pdPASS) {
        mqtt_update_progress(false, 0);
        firmware_update_release();
        free(ctxt);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

/********************************************************************/

void ramses_ota_init(BaseType_t coreID)
{
    struct ota_data* ctxt = ota_ctxt();
    ctxt->coreID = coreID;

    esp_log_level_set(TAG, CONFIG_OTA_LOG_LEVEL);

    ota_register();
}
