#include "codex_protocol.h"

#include <string.h>

#include "cJSON.h"
#include "esp_log.h"

#define CODEX_MESSAGE_TYPE_JSON 2
#define CODEX_FIRMWARE_VERSION "0.1.0-agentmote"

static const char *TAG = "codex_protocol";

static esp_err_t send_document(codex_protocol_t *protocol, cJSON *document)
{
    char *json = cJSON_PrintUnformatted(document);
    if (json == NULL) {
        return ESP_ERR_NO_MEM;
    }

    const esp_err_t result = protocol->send_json(json, protocol->send_context);
    cJSON_free(json);
    return result;
}

static void add_response_id(cJSON *response, const cJSON *request_id)
{
    if (request_id == NULL) {
        cJSON_AddNullToObject(response, "id");
        return;
    }

    cJSON *id_copy = cJSON_Duplicate(request_id, true);
    if (id_copy != NULL) {
        cJSON_AddItemToObject(response, "id", id_copy);
    } else {
        cJSON_AddNullToObject(response, "id");
    }
}

static esp_err_t send_result(codex_protocol_t *protocol, const cJSON *request_id, cJSON *result)
{
    cJSON *response = cJSON_CreateObject();
    if (response == NULL) {
        cJSON_Delete(result);
        return ESP_ERR_NO_MEM;
    }

    add_response_id(response, request_id);
    cJSON_AddItemToObject(response, "result", result);
    const esp_err_t status = send_document(protocol, response);
    cJSON_Delete(response);
    return status;
}

static esp_err_t send_success(codex_protocol_t *protocol, const cJSON *request_id)
{
    cJSON *result = cJSON_CreateObject();
    if (result == NULL) {
        return ESP_ERR_NO_MEM;
    }
    cJSON_AddBoolToObject(result, "ok", true);
    return send_result(protocol, request_id, result);
}

static esp_err_t send_method_not_found(codex_protocol_t *protocol, const cJSON *request_id)
{
    cJSON *response = cJSON_CreateObject();
    cJSON *error = cJSON_CreateObject();
    if (response == NULL || error == NULL) {
        cJSON_Delete(response);
        cJSON_Delete(error);
        return ESP_ERR_NO_MEM;
    }

    add_response_id(response, request_id);
    cJSON_AddNumberToObject(error, "code", -32601);
    cJSON_AddStringToObject(error, "message", "Method not found");
    cJSON_AddItemToObject(response, "error", error);
    const esp_err_t status = send_document(protocol, response);
    cJSON_Delete(response);
    return status;
}

static esp_err_t handle_rpc(codex_protocol_t *protocol, const cJSON *request)
{
    const cJSON *method_item = cJSON_GetObjectItemCaseSensitive(request, "method");
    const cJSON *params = cJSON_GetObjectItemCaseSensitive(request, "params");
    const cJSON *request_id = cJSON_GetObjectItemCaseSensitive(request, "id");
    const char *method = cJSON_IsString(method_item) ? method_item->valuestring : "";

    ESP_LOGI(TAG, "RPC method=%s", method);

    if (strcmp(method, "sys.version") == 0) {
        cJSON *result = cJSON_CreateObject();
        if (result == NULL) {
            return ESP_ERR_NO_MEM;
        }
        cJSON_AddStringToObject(result, "version", CODEX_FIRMWARE_VERSION);
        return send_result(protocol, request_id, result);
    }

    if (strcmp(method, "device.status") == 0) {
        cJSON *result = cJSON_CreateObject();
        if (result == NULL) {
            return ESP_ERR_NO_MEM;
        }
        cJSON_AddStringToObject(result, "version", CODEX_FIRMWARE_VERSION);
        cJSON_AddNumberToObject(result, "profile_index", 0);
        cJSON_AddNumberToObject(result, "layer_index", 1);
        cJSON_AddNumberToObject(result, "battery", protocol->battery_percentage);
        cJSON_AddBoolToObject(result, "is_charging", protocol->charging);
        return send_result(protocol, request_id, result);
    }

    if (strcmp(method, "v.oai.thstatus") == 0 && cJSON_IsArray(params)) {
        return send_success(protocol, request_id);
    }

    if (strcmp(method, "v.oai.rgbcfg") == 0 && cJSON_IsObject(params)) {
        return send_success(protocol, request_id);
    }

    if (strcmp(method, "lights.preview") == 0 || strcmp(method, "host.focused_app") == 0) {
        return send_success(protocol, request_id);
    }

    return send_method_not_found(protocol, request_id);
}

static bool is_complete_json_object(const char *buffer, size_t length)
{
    size_t object_depth = 0;
    size_t array_depth = 0;
    bool in_string = false;
    bool escaped = false;

    for (size_t index = 0; index < length; index++) {
        const char value = buffer[index];
        if (in_string) {
            if (escaped) {
                escaped = false;
            } else if (value == '\\') {
                escaped = true;
            } else if (value == '"') {
                in_string = false;
            }
            continue;
        }

        if (value == '"') {
            in_string = true;
        } else if (value == '{') {
            object_depth++;
        } else if (value == '}') {
            if (object_depth == 0) {
                return true;
            }
            object_depth--;
            if (object_depth == 0 && array_depth == 0) {
                return true;
            }
        } else if (value == '[') {
            array_depth++;
        } else if (value == ']') {
            if (array_depth == 0) {
                return true;
            }
            array_depth--;
        }
    }

    return false;
}

void codex_protocol_init(codex_protocol_t *protocol, codex_protocol_send_json_t send_json,
                         void *send_context)
{
    memset(protocol, 0, sizeof(*protocol));
    protocol->battery_percentage = 100;
    protocol->send_json = send_json;
    protocol->send_context = send_context;
}

void codex_protocol_reset(codex_protocol_t *protocol)
{
    protocol->length = 0;
    protocol->buffer[0] = '\0';
}

void codex_protocol_set_battery(codex_protocol_t *protocol, uint8_t percentage, bool charging)
{
    protocol->battery_percentage = percentage > 100 ? 100 : percentage;
    protocol->charging = charging;
}

esp_err_t codex_protocol_receive_report(codex_protocol_t *protocol, const uint8_t *data,
                                        size_t length)
{
    if (protocol == NULL || data == NULL || protocol->send_json == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    size_t offset = 0;
    if (length >= 3 && data[0] == CODEX_PROTOCOL_REPORT_ID) {
        offset = 1;
    }
    if (length < offset + 2 || data[offset] != CODEX_MESSAGE_TYPE_JSON) {
        return ESP_ERR_INVALID_ARG;
    }

    const size_t payload_length = data[offset + 1];
    if (payload_length > CODEX_PROTOCOL_PAYLOAD_SIZE || length < offset + 2 + payload_length) {
        ESP_LOGW(TAG, "invalid report length: report=%u payload=%u", (unsigned)length,
                 (unsigned)payload_length);
        codex_protocol_reset(protocol);
        return ESP_ERR_INVALID_SIZE;
    }

    const char *payload = (const char *)(data + offset + 2);
    static const char top_level_prefix[] = "{\"method\"";
    if (payload_length >= sizeof(top_level_prefix) - 1 &&
        memcmp(payload, top_level_prefix, sizeof(top_level_prefix) - 1) == 0 &&
        protocol->length != 0) {
        ESP_LOGW(TAG, "resynchronizing dropped RPC fragments");
        codex_protocol_reset(protocol);
    }

    size_t payload_start = 0;
    if (protocol->length == 0) {
        while (payload_start < payload_length && payload[payload_start] != '{') {
            payload_start++;
        }
        if (payload_start == payload_length) {
            return ESP_OK;
        }
    }

    const size_t append_length = payload_length - payload_start;
    if (append_length > CODEX_PROTOCOL_BUFFER_SIZE - protocol->length) {
        ESP_LOGW(TAG, "RPC buffer overflow");
        codex_protocol_reset(protocol);
        return ESP_ERR_INVALID_SIZE;
    }

    memcpy(protocol->buffer + protocol->length, payload + payload_start, append_length);
    protocol->length += append_length;
    protocol->buffer[protocol->length] = '\0';

    if (!is_complete_json_object(protocol->buffer, protocol->length)) {
        return ESP_OK;
    }

    cJSON *request = cJSON_ParseWithLength(protocol->buffer, protocol->length + 1);
    if (request == NULL || !cJSON_IsObject(request)) {
        ESP_LOGW(TAG, "invalid RPC JSON");
        cJSON_Delete(request);
        codex_protocol_reset(protocol);
        return ESP_ERR_INVALID_RESPONSE;
    }

    const esp_err_t status = handle_rpc(protocol, request);
    cJSON_Delete(request);
    codex_protocol_reset(protocol);
    return status;
}
