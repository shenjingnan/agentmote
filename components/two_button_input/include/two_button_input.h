#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    TWO_BUTTON_EVENT_MIC_PRESS = 0,
    TWO_BUTTON_EVENT_MIC_RELEASE,
    TWO_BUTTON_EVENT_SEND,
    TWO_BUTTON_EVENT_APPROVE,
    TWO_BUTTON_EVENT_NEXT_AGENT,
    TWO_BUTTON_EVENT_DECLINE_PROMPT,
    TWO_BUTTON_EVENT_FORK,
    TWO_BUTTON_EVENT_PALETTE_OPEN,
} two_button_event_t;

typedef void (*two_button_event_callback_t)(two_button_event_t event, void *context);

typedef struct {
    uint16_t debounce_ms;
    uint16_t double_click_ms;
    uint16_t mic_hold_ms;
    uint16_t fork_hold_ms;
    uint16_t chord_ms;
} two_button_config_t;

typedef struct {
    two_button_config_t config;
    struct {
        bool raw;
        bool stable;
        uint32_t raw_changed_at;
        uint32_t pressed_at;
        uint32_t released_at;
        uint8_t click_count;
        bool long_fired;
    } key[2];
    bool initialized;
    bool chord_active;
} two_button_input_t;

two_button_config_t two_button_default_config(void);
void two_button_input_init(two_button_input_t *input, const two_button_config_t *config,
                           uint32_t now_ms, bool key1_pressed, bool key2_pressed);
void two_button_input_update(two_button_input_t *input, uint32_t now_ms,
                             bool key1_pressed, bool key2_pressed,
                             two_button_event_callback_t callback, void *context);

#ifdef __cplusplus
}
#endif
