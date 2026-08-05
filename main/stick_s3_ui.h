#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "codex_control.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    STICK_S3_UI_HOME = 0,
    STICK_S3_UI_PALETTE,
    STICK_S3_UI_DECLINE_CONFIRM,
} stick_s3_ui_mode_t;

typedef struct {
    bool known;
    uint32_t color_rgb;
    float brightness;
    float speed;
    char effect[CODEX_EFFECT_NAME_SIZE];
} stick_s3_ui_agent_t;

typedef struct {
    bool ble_connected;
    bool usb_microphone_active;
    bool charging;
    uint8_t battery_percentage;
    uint8_t selected_agent;
    uint8_t palette_index;
    stick_s3_ui_mode_t mode;
    stick_s3_ui_agent_t agents[CODEX_AGENT_COUNT];
} stick_s3_ui_state_t;

esp_err_t stick_s3_ui_start(void);
void stick_s3_ui_update(const stick_s3_ui_state_t *state);

#ifdef __cplusplus
}
#endif
