#include "board_config.h"
#include "button_input.h"
#include "codex_ble_espidf.h"
#include "codex_control.h"
#include "microphone_input.h"

#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#define DECLINE_HOLD_MS 700
#define CLICK_RELEASE_DELAY_MS 30

static const char *TAG = "agentmote";

typedef struct {
    const char *name;
    codex_action_t action;
} key_button_t;

static const key_button_t s_mic_button = {.name = "Mic", .action = CODEX_ACTION_MIC};
static const key_button_t s_send_button = {.name = "Send", .action = CODEX_ACTION_SEND};
static const key_button_t s_approve_button = {
    .name = "Approve",
    .action = CODEX_ACTION_APPROVE,
};
static const key_button_t s_decline_button = {
    .name = "Decline",
    .action = CODEX_ACTION_DECLINE,
};
static codex_control_t *s_codex;
static int64_t s_decline_pressed_at_us;

static esp_err_t initialize_nvs(void)
{
    esp_err_t status = nvs_flash_init();
    if (status == ESP_ERR_NVS_NO_FREE_PAGES || status == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_RETURN_ON_ERROR(nvs_flash_erase(), TAG, "erase NVS");
        status = nvs_flash_init();
    }
    return status;
}

static esp_err_t initialize_codex_control(void)
{
    const codex_control_config_t config = {
        .firmware_version = "0.1.0-agentmote",
        .profile_index = 0,
        .layer_index = 1,
    };
    const codex_status_t create_status = codex_control_create(&config, &s_codex);
    if (create_status != CODEX_STATUS_OK) {
        ESP_LOGE(TAG, "create Codex control failed: %s",
                 codex_status_to_string(create_status));
        return create_status == CODEX_STATUS_NO_MEMORY ? ESP_ERR_NO_MEM : ESP_FAIL;
    }

    const esp_err_t transport_status = codex_ble_espidf_start(s_codex);
    if (transport_status != ESP_OK) {
        codex_control_destroy(s_codex);
        s_codex = NULL;
        return transport_status;
    }
    const codex_status_t battery_status = codex_control_set_battery(s_codex, 100, false);
    if (battery_status != CODEX_STATUS_OK) {
        ESP_LOGE(TAG, "set initial battery failed: %s",
                 codex_status_to_string(battery_status));
        return ESP_FAIL;
    }
    return ESP_OK;
}

static void send_action_state(const key_button_t *button, bool pressed)
{
    const codex_action_phase_t phase =
        pressed ? CODEX_ACTION_PRESS : CODEX_ACTION_RELEASE;
    const codex_status_t status =
        codex_control_send_action(s_codex, button->action, phase);
    if (status != CODEX_STATUS_OK) {
        ESP_LOGW(TAG, "%s %s was not sent: %s", button->name,
                 pressed ? "press" : "release",
                 codex_status_to_string(status));
    }
}

static void key_button_changed(bool pressed, void *context)
{
    send_action_state((const key_button_t *)context, pressed);
}

static void decline_button_changed(bool pressed, void *context)
{
    (void)context;
    if (pressed) {
        s_decline_pressed_at_us = esp_timer_get_time();
        return;
    }

    if (s_decline_pressed_at_us == 0) {
        return;
    }

    const int64_t held_ms = (esp_timer_get_time() - s_decline_pressed_at_us) / 1000;
    s_decline_pressed_at_us = 0;
    if (held_ms < DECLINE_HOLD_MS) {
        ESP_LOGI(TAG, "Decline ignored after %lld ms; hold for %d ms",
                 (long long)held_ms, DECLINE_HOLD_MS);
        return;
    }

    send_action_state(&s_decline_button, true);
    vTaskDelay(pdMS_TO_TICKS(CLICK_RELEASE_DELAY_MS));
    send_action_state(&s_decline_button, false);
}

void app_main(void)
{
    ESP_ERROR_CHECK(initialize_nvs());
    ESP_ERROR_CHECK(initialize_codex_control());
    ESP_ERROR_CHECK(microphone_input_start());
    ESP_ERROR_CHECK(button_input_start(AGENTMOTE_MIC_BUTTON_GPIO, key_button_changed,
                                       (void *)&s_mic_button));
    ESP_ERROR_CHECK(button_input_start(AGENTMOTE_BOOT_BUTTON_GPIO, key_button_changed,
                                       (void *)&s_send_button));
    ESP_ERROR_CHECK(button_input_start(AGENTMOTE_VOLUME_DOWN_BUTTON_GPIO, key_button_changed,
                                       (void *)&s_approve_button));
    ESP_ERROR_CHECK(button_input_start(AGENTMOTE_VOLUME_UP_BUTTON_GPIO, decline_button_changed,
                                       NULL));

    ESP_LOGI(TAG, "Controls top-to-bottom: GPIO40=Decline(hold), GPIO39=Approve, "
                  "GPIO0=Send, GPIO47=Mic");
    ESP_LOGI(TAG, "AGENTMOTE_READY");
}
