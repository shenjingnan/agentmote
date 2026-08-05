#include "two_button_input.h"

#include <stddef.h>
#include <string.h>

enum {
    KEY1 = 0,
    KEY2 = 1,
};

static uint32_t elapsed(uint32_t now, uint32_t then)
{
    return now - then;
}

static void emit(two_button_event_callback_t callback, void *context,
                 two_button_event_t event)
{
    if (callback != NULL) {
        callback(event, context);
    }
}

two_button_config_t two_button_default_config(void)
{
    return (two_button_config_t){
        .debounce_ms = 25,
        .double_click_ms = 350,
        .mic_hold_ms = 300,
        .fork_hold_ms = 700,
        .chord_ms = 120,
    };
}

void two_button_input_init(two_button_input_t *input, const two_button_config_t *config,
                           uint32_t now_ms, bool key1_pressed, bool key2_pressed)
{
    if (input == NULL) {
        return;
    }
    memset(input, 0, sizeof(*input));
    input->config = config != NULL ? *config : two_button_default_config();
    input->key[KEY1].raw = key1_pressed;
    input->key[KEY1].stable = key1_pressed;
    input->key[KEY1].raw_changed_at = now_ms;
    input->key[KEY1].pressed_at = now_ms;
    input->key[KEY2].raw = key2_pressed;
    input->key[KEY2].stable = key2_pressed;
    input->key[KEY2].raw_changed_at = now_ms;
    input->key[KEY2].pressed_at = now_ms;
    input->initialized = true;
}

static void cancel_clicks(two_button_input_t *input)
{
    input->key[KEY1].click_count = 0;
    input->key[KEY2].click_count = 0;
}

static void handle_stable_edge(two_button_input_t *input, int key, uint32_t now_ms,
                               bool pressed, two_button_event_callback_t callback,
                               void *context)
{
    const int other = key == KEY1 ? KEY2 : KEY1;
    if (pressed) {
        input->key[key].pressed_at = now_ms;
        input->key[key].long_fired = false;
        if (input->key[other].stable &&
            elapsed(now_ms, input->key[other].pressed_at) <= input->config.chord_ms) {
            input->chord_active = true;
            cancel_clicks(input);
            emit(callback, context, TWO_BUTTON_EVENT_PALETTE_OPEN);
        }
        return;
    }

    input->key[key].released_at = now_ms;
    if (input->chord_active) {
        if (!input->key[other].stable) {
            input->chord_active = false;
            input->key[KEY1].long_fired = false;
            input->key[KEY2].long_fired = false;
        }
        return;
    }

    if (input->key[key].long_fired) {
        if (key == KEY1) {
            emit(callback, context, TWO_BUTTON_EVENT_MIC_RELEASE);
        }
        input->key[key].click_count = 0;
        input->key[key].long_fired = false;
        return;
    }

    ++input->key[key].click_count;
    if (input->key[key].click_count == 2) {
        emit(callback, context,
             key == KEY1 ? TWO_BUTTON_EVENT_APPROVE : TWO_BUTTON_EVENT_DECLINE_PROMPT);
        input->key[key].click_count = 0;
    }
}

static void update_key(two_button_input_t *input, int key, uint32_t now_ms, bool raw,
                       two_button_event_callback_t callback, void *context)
{
    if (raw != input->key[key].raw) {
        input->key[key].raw = raw;
        input->key[key].raw_changed_at = now_ms;
    }
    if (input->key[key].stable != input->key[key].raw &&
        elapsed(now_ms, input->key[key].raw_changed_at) >= input->config.debounce_ms) {
        input->key[key].stable = input->key[key].raw;
        handle_stable_edge(input, key, now_ms, input->key[key].stable, callback, context);
    }
}

void two_button_input_update(two_button_input_t *input, uint32_t now_ms,
                             bool key1_pressed, bool key2_pressed,
                             two_button_event_callback_t callback, void *context)
{
    if (input == NULL) {
        return;
    }
    if (!input->initialized) {
        two_button_input_init(input, NULL, now_ms, key1_pressed, key2_pressed);
        return;
    }

    update_key(input, KEY1, now_ms, key1_pressed, callback, context);
    update_key(input, KEY2, now_ms, key2_pressed, callback, context);

    if (!input->chord_active) {
        if (input->key[KEY1].stable && !input->key[KEY1].long_fired &&
            elapsed(now_ms, input->key[KEY1].pressed_at) >= input->config.mic_hold_ms) {
            input->key[KEY1].long_fired = true;
            input->key[KEY1].click_count = 0;
            emit(callback, context, TWO_BUTTON_EVENT_MIC_PRESS);
        }
        if (input->key[KEY2].stable && !input->key[KEY2].long_fired &&
            elapsed(now_ms, input->key[KEY2].pressed_at) >= input->config.fork_hold_ms) {
            input->key[KEY2].long_fired = true;
            input->key[KEY2].click_count = 0;
            emit(callback, context, TWO_BUTTON_EVENT_FORK);
        }
    }

    for (int key = KEY1; key <= KEY2; ++key) {
        if (!input->key[key].stable && input->key[key].click_count == 1 &&
            elapsed(now_ms, input->key[key].released_at) >=
                input->config.double_click_ms) {
            emit(callback, context,
                 key == KEY1 ? TWO_BUTTON_EVENT_SEND : TWO_BUTTON_EVENT_NEXT_AGENT);
            input->key[key].click_count = 0;
        }
    }
}
