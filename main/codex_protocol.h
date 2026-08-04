#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#define CODEX_PROTOCOL_REPORT_ID 6
#define CODEX_PROTOCOL_REPORT_SIZE 63
#define CODEX_PROTOCOL_PAYLOAD_SIZE 61
#define CODEX_PROTOCOL_BUFFER_SIZE 4096

typedef esp_err_t (*codex_protocol_send_json_t)(const char *json, void *context);

typedef struct {
    char buffer[CODEX_PROTOCOL_BUFFER_SIZE + 1];
    size_t length;
    uint8_t battery_percentage;
    bool charging;
    codex_protocol_send_json_t send_json;
    void *send_context;
} codex_protocol_t;

void codex_protocol_init(codex_protocol_t *protocol, codex_protocol_send_json_t send_json,
                         void *send_context);
void codex_protocol_reset(codex_protocol_t *protocol);
void codex_protocol_set_battery(codex_protocol_t *protocol, uint8_t percentage, bool charging);
esp_err_t codex_protocol_receive_report(codex_protocol_t *protocol, const uint8_t *data,
                                        size_t length);
