#include "codex_micro.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "codex_protocol.h"
#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_check.h"
#include "esp_gap_ble_api.h"
#include "esp_gatt_defs.h"
#include "esp_gatts_api.h"
#include "esp_hid_common.h"
#include "esp_hidd.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#define CODEX_DEVICE_NAME "Codex Micro"
#define CODEX_MANUFACTURER_NAME "Work Louder"
#define CODEX_VENDOR_ID 0x303A
#define CODEX_PRODUCT_ID 0x8360
#define CODEX_DEVICE_VERSION 0x0101
#define CODEX_MESSAGE_TYPE_JSON 2
#define CODEX_REPORT_MAP_INDEX 0
#define CODEX_SEND_FRAGMENT_DELAY_MS 4

static const char *TAG = "codex_micro";

static const uint8_t s_report_map[] = {
    0x06, 0x00, 0xFF,        /* Usage Page (Vendor Defined 0xFF00) */
    0x09, 0x01,              /* Usage (1) */
    0xA1, 0x01,              /* Collection (Application) */
    0x85, 0x06,              /* Report ID (6) */
    0x15, 0x00,              /* Logical Minimum (0) */
    0x26, 0xFF, 0x00,        /* Logical Maximum (255) */
    0x75, 0x08,              /* Report Size (8) */
    0x95, 0x3F,              /* Report Count (63) */
    0x09, 0x01,              /* Usage (1) */
    0x81, 0x02,              /* Input (Data, Variable, Absolute) */
    0x95, 0x3F,              /* Report Count (63) */
    0x09, 0x02,              /* Usage (2) */
    0x91, 0x02,              /* Output (Data, Variable, Absolute) */
    0xC0                     /* End Collection */
};

static esp_hid_raw_report_map_t s_report_maps[] = {
    {
        .data = s_report_map,
        .len = sizeof(s_report_map),
    },
};

static esp_hid_device_config_t s_hid_config = {
    .vendor_id = CODEX_VENDOR_ID,
    .product_id = CODEX_PRODUCT_ID,
    .version = CODEX_DEVICE_VERSION,
    .device_name = CODEX_DEVICE_NAME,
    .manufacturer_name = CODEX_MANUFACTURER_NAME,
    .serial_number = NULL,
    .report_maps = s_report_maps,
    .report_maps_len = 1,
};

static esp_hidd_dev_t *s_hid_device;
static SemaphoreHandle_t s_send_mutex;
static codex_protocol_t s_protocol;
static atomic_bool s_connected;
static atomic_bool s_adv_data_ready;
static atomic_bool s_scan_response_ready;
static atomic_bool s_hid_ready;

static uint8_t s_hid_service_uuid[] = {
    0xFB, 0x34, 0x9B, 0x5F, 0x80, 0x00, 0x00, 0x80,
    0x00, 0x10, 0x00, 0x00, 0x12, 0x18, 0x00, 0x00,
};

static esp_ble_adv_data_t s_advertising_data = {
    .set_scan_rsp = false,
    .include_name = false,
    .include_txpower = false,
    .appearance = ESP_HID_APPEARANCE_GENERIC,
    .service_uuid_len = sizeof(s_hid_service_uuid),
    .p_service_uuid = s_hid_service_uuid,
    .flag = ESP_BLE_ADV_FLAG_GEN_DISC | ESP_BLE_ADV_FLAG_BREDR_NOT_SPT,
};

static esp_ble_adv_data_t s_scan_response_data = {
    .set_scan_rsp = true,
    .include_name = true,
    .include_txpower = false,
    .min_interval = 0x0006,
    .max_interval = 0x0012,
};

static esp_ble_adv_params_t s_advertising_params = {
    .adv_int_min = 0x20,
    .adv_int_max = 0x30,
    .adv_type = ADV_TYPE_IND,
    .own_addr_type = BLE_ADDR_TYPE_PUBLIC,
    .channel_map = ADV_CHNL_ALL,
    .adv_filter_policy = ADV_FILTER_ALLOW_SCAN_ANY_CON_ANY,
};

static void start_advertising_if_ready(void)
{
    if (!atomic_load(&s_adv_data_ready) || !atomic_load(&s_scan_response_ready) ||
        !atomic_load(&s_hid_ready) || atomic_load(&s_connected)) {
        return;
    }

    const esp_err_t status = esp_ble_gap_start_advertising(&s_advertising_params);
    if (status != ESP_OK && status != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "start advertising failed: %s", esp_err_to_name(status));
    }
}

static void gap_event_handler(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *params)
{
    switch (event) {
    case ESP_GAP_BLE_ADV_DATA_SET_COMPLETE_EVT:
        atomic_store(&s_adv_data_ready, true);
        start_advertising_if_ready();
        break;
    case ESP_GAP_BLE_SCAN_RSP_DATA_SET_COMPLETE_EVT:
        atomic_store(&s_scan_response_ready, true);
        start_advertising_if_ready();
        break;
    case ESP_GAP_BLE_ADV_START_COMPLETE_EVT:
        if (params->adv_start_cmpl.status == ESP_BT_STATUS_SUCCESS) {
            ESP_LOGI(TAG, "advertising as %s", CODEX_DEVICE_NAME);
        } else {
            ESP_LOGE(TAG, "advertising failed, status=%d", params->adv_start_cmpl.status);
        }
        break;
    case ESP_GAP_BLE_AUTH_CMPL_EVT:
        ESP_LOGI(TAG, "pairing %s", params->ble_security.auth_cmpl.success ? "complete" : "failed");
        if (!params->ble_security.auth_cmpl.success) {
            ESP_LOGW(TAG, "pairing failure reason=0x%02x",
                     params->ble_security.auth_cmpl.fail_reason);
        }
        break;
    case ESP_GAP_BLE_SEC_REQ_EVT:
        esp_ble_gap_security_rsp(params->ble_security.ble_req.bd_addr, true);
        break;
    case ESP_GAP_BLE_KEY_EVT:
        ESP_LOGD(TAG, "bonding key exchanged, type=%d", params->ble_security.ble_key.key_type);
        break;
    default:
        break;
    }
}

static esp_err_t configure_gap(void)
{
    ESP_RETURN_ON_ERROR(esp_ble_gap_register_callback(gap_event_handler), TAG,
                        "register GAP callback");

    esp_ble_auth_req_t auth_request = ESP_LE_AUTH_BOND;
    esp_ble_io_cap_t io_capability = ESP_IO_CAP_NONE;
    uint8_t key_size = 16;
    uint8_t init_key = ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK;
    uint8_t response_key = ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK;

    ESP_RETURN_ON_ERROR(esp_ble_gap_set_security_param(ESP_BLE_SM_AUTHEN_REQ_MODE,
                                                       &auth_request, sizeof(auth_request)),
                        TAG, "set authentication mode");
    ESP_RETURN_ON_ERROR(esp_ble_gap_set_security_param(ESP_BLE_SM_IOCAP_MODE, &io_capability,
                                                       sizeof(io_capability)),
                        TAG, "set IO capability");
    ESP_RETURN_ON_ERROR(esp_ble_gap_set_security_param(ESP_BLE_SM_MAX_KEY_SIZE, &key_size,
                                                       sizeof(key_size)),
                        TAG, "set key size");
    ESP_RETURN_ON_ERROR(esp_ble_gap_set_security_param(ESP_BLE_SM_SET_INIT_KEY, &init_key,
                                                       sizeof(init_key)),
                        TAG, "set initiator key mask");
    ESP_RETURN_ON_ERROR(esp_ble_gap_set_security_param(ESP_BLE_SM_SET_RSP_KEY, &response_key,
                                                       sizeof(response_key)),
                        TAG, "set response key mask");
    ESP_RETURN_ON_ERROR(esp_ble_gap_set_device_name(CODEX_DEVICE_NAME), TAG, "set device name");

    ESP_RETURN_ON_ERROR(esp_ble_gap_config_adv_data(&s_advertising_data), TAG,
                        "configure advertising data");
    return esp_ble_gap_config_adv_data(&s_scan_response_data);
}

static esp_err_t initialize_bluetooth(void)
{
    const esp_err_t release_status = esp_bt_controller_mem_release(ESP_BT_MODE_CLASSIC_BT);
    if (release_status != ESP_OK && release_status != ESP_ERR_INVALID_STATE) {
        ESP_RETURN_ON_ERROR(release_status, TAG, "release Classic BT memory");
    }

    esp_bt_controller_config_t controller_config = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_bt_controller_init(&controller_config), TAG, "initialize controller");
    ESP_RETURN_ON_ERROR(esp_bt_controller_enable(ESP_BT_MODE_BLE), TAG, "enable BLE controller");

    esp_bluedroid_config_t bluedroid_config = BT_BLUEDROID_INIT_CONFIG_DEFAULT();
    bluedroid_config.ssp_en = false;
    ESP_RETURN_ON_ERROR(esp_bluedroid_init_with_cfg(&bluedroid_config), TAG,
                        "initialize Bluedroid");
    return esp_bluedroid_enable();
}

static esp_err_t send_json(const char *json, void *context)
{
    (void)context;
    if (json == NULL || s_hid_device == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!atomic_load(&s_connected)) {
        return ESP_ERR_INVALID_STATE;
    }

    const size_t json_length = strlen(json);
    char *framed = malloc(json_length + 2);
    if (framed == NULL) {
        return ESP_ERR_NO_MEM;
    }
    memcpy(framed, json, json_length);
    framed[json_length] = '\n';
    framed[json_length + 1] = '\0';

    if (xSemaphoreTake(s_send_mutex, portMAX_DELAY) != pdTRUE) {
        free(framed);
        return ESP_ERR_TIMEOUT;
    }

    esp_err_t status = ESP_OK;
    const size_t framed_length = json_length + 1;
    for (size_t offset = 0; offset < framed_length; offset += CODEX_PROTOCOL_PAYLOAD_SIZE) {
        const size_t remaining = framed_length - offset;
        const size_t chunk = remaining < CODEX_PROTOCOL_PAYLOAD_SIZE
                                 ? remaining
                                 : CODEX_PROTOCOL_PAYLOAD_SIZE;
        uint8_t report[CODEX_PROTOCOL_REPORT_SIZE] = {0};
        report[0] = CODEX_MESSAGE_TYPE_JSON;
        report[1] = (uint8_t)chunk;
        memcpy(report + 2, framed + offset, chunk);

        status = esp_hidd_dev_input_set(s_hid_device, CODEX_REPORT_MAP_INDEX,
                                        CODEX_PROTOCOL_REPORT_ID, report, sizeof(report));
        if (status != ESP_OK) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(CODEX_SEND_FRAGMENT_DELAY_MS));
    }

    xSemaphoreGive(s_send_mutex);
    free(framed);
    return status;
}

static void hid_event_handler(void *handler_args, esp_event_base_t event_base, int32_t event_id,
                              void *event_data)
{
    (void)handler_args;
    (void)event_base;
    const esp_hidd_event_t event = (esp_hidd_event_t)event_id;
    esp_hidd_event_data_t *params = event_data;

    switch (event) {
    case ESP_HIDD_START_EVENT:
        atomic_store(&s_hid_ready, true);
        start_advertising_if_ready();
        break;
    case ESP_HIDD_CONNECT_EVENT:
        atomic_store(&s_connected, true);
        codex_protocol_reset(&s_protocol);
        ESP_LOGI(TAG, "host connected");
        break;
    case ESP_HIDD_OUTPUT_EVENT:
        if (params != NULL && params->output.report_id == CODEX_PROTOCOL_REPORT_ID) {
            const esp_err_t status = codex_protocol_receive_report(
                &s_protocol, params->output.data, params->output.length);
            if (status != ESP_OK && status != ESP_ERR_INVALID_STATE) {
                ESP_LOGW(TAG, "process output report failed: %s", esp_err_to_name(status));
            }
        }
        break;
    case ESP_HIDD_DISCONNECT_EVENT:
        atomic_store(&s_connected, false);
        codex_protocol_reset(&s_protocol);
        ESP_LOGI(TAG, "host disconnected, reason=%d", params != NULL ? params->disconnect.reason : 0);
        start_advertising_if_ready();
        break;
    case ESP_HIDD_PROTOCOL_MODE_EVENT:
        ESP_LOGD(TAG, "protocol mode=%u", params->protocol_mode.protocol_mode);
        break;
    default:
        break;
    }
}

esp_err_t codex_micro_init(void)
{
    atomic_init(&s_connected, false);
    atomic_init(&s_adv_data_ready, false);
    atomic_init(&s_scan_response_ready, false);
    atomic_init(&s_hid_ready, false);
    codex_protocol_init(&s_protocol, send_json, NULL);

    s_send_mutex = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_send_mutex != NULL, ESP_ERR_NO_MEM, TAG, "create send mutex");

    ESP_RETURN_ON_ERROR(initialize_bluetooth(), TAG, "initialize Bluetooth");
    ESP_RETURN_ON_ERROR(configure_gap(), TAG, "configure GAP");
    ESP_RETURN_ON_ERROR(esp_ble_gatts_register_callback(esp_hidd_gatts_event_handler), TAG,
                        "register GATTS callback");
    ESP_RETURN_ON_ERROR(esp_hidd_dev_init(&s_hid_config, ESP_HID_TRANSPORT_BLE,
                                          hid_event_handler, &s_hid_device),
                        TAG, "initialize HID device");

    ESP_LOGI(TAG, "vendor HID ready VID=%04X PID=%04X usage=FF00 report=%u",
             CODEX_VENDOR_ID, CODEX_PRODUCT_ID, CODEX_PROTOCOL_REPORT_ID);
    return ESP_OK;
}

bool codex_micro_is_connected(void)
{
    return atomic_load(&s_connected);
}

esp_err_t codex_micro_send_key(const char *key, codex_key_action_t action, int agent)
{
    if (key == NULL || key[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }

    cJSON *message = cJSON_CreateObject();
    cJSON *params = cJSON_CreateObject();
    if (message == NULL || params == NULL) {
        cJSON_Delete(message);
        cJSON_Delete(params);
        return ESP_ERR_NO_MEM;
    }

    cJSON_AddStringToObject(message, "method", "v.oai.hid");
    cJSON_AddStringToObject(params, "k", key);
    cJSON_AddNumberToObject(params, "act", action);
    if (agent >= 0) {
        cJSON_AddNumberToObject(params, "ag", agent);
    }
    cJSON_AddItemToObject(message, "params", params);

    char *json = cJSON_PrintUnformatted(message);
    cJSON_Delete(message);
    if (json == NULL) {
        return ESP_ERR_NO_MEM;
    }

    const esp_err_t status = send_json(json, NULL);
    cJSON_free(json);
    if (status == ESP_OK) {
        ESP_LOGI(TAG, "key=%s action=%u", key, action);
    }
    return status;
}

esp_err_t codex_micro_send_joystick(float angle, float distance)
{
    cJSON *message = cJSON_CreateObject();
    cJSON *params = cJSON_CreateObject();
    if (message == NULL || params == NULL) {
        cJSON_Delete(message);
        cJSON_Delete(params);
        return ESP_ERR_NO_MEM;
    }

    cJSON_AddStringToObject(message, "method", "v.oai.rad");
    cJSON_AddNumberToObject(params, "a", angle);
    cJSON_AddNumberToObject(params, "d", distance);
    cJSON_AddItemToObject(message, "params", params);

    char *json = cJSON_PrintUnformatted(message);
    cJSON_Delete(message);
    if (json == NULL) {
        return ESP_ERR_NO_MEM;
    }

    const esp_err_t status = send_json(json, NULL);
    cJSON_free(json);
    return status;
}

esp_err_t codex_micro_set_battery(uint8_t percentage, bool charging)
{
    const uint8_t bounded_percentage = percentage > 100 ? 100 : percentage;
    codex_protocol_set_battery(&s_protocol, bounded_percentage, charging);
    if (s_hid_device == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    return esp_hidd_dev_battery_set(s_hid_device, bounded_percentage);
}
