#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

typedef enum {
    CODEX_KEY_RELEASE = 0,
    CODEX_KEY_PRESS = 1,
    CODEX_KEY_STEP = 2,
} codex_key_action_t;

esp_err_t codex_micro_init(void);
bool codex_micro_is_connected(void);
esp_err_t codex_micro_send_key(const char *key, codex_key_action_t action, int agent);
esp_err_t codex_micro_send_joystick(float angle, float distance);
esp_err_t codex_micro_set_battery(uint8_t percentage, bool charging);
