#include "board_config.h"
#include "button_input.h"
#include "codex_micro.h"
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
    const char *key;
} key_button_t;

static const key_button_t s_mic_button = {.name = "Mic", .key = "ACT10"};
static const key_button_t s_send_button = {.name = "Send", .key = "ACT12"};
static const key_button_t s_approve_button = {.name = "Approve", .key = "ACT07"};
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

static void send_key_state(const key_button_t *button, bool pressed)
{
    const codex_key_action_t action = pressed ? CODEX_KEY_PRESS : CODEX_KEY_RELEASE;
    const esp_err_t status = codex_micro_send_key(button->key, action, -1);
    if (status != ESP_OK) {
        ESP_LOGW(TAG, "%s %s was not sent: %s", button->name,
                 pressed ? "press" : "release",
                 esp_err_to_name(status));
    }
}

static void key_button_changed(bool pressed, void *context)
{
    send_key_state((const key_button_t *)context, pressed);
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

    const key_button_t decline_button = {.name = "Decline", .key = "ACT08"};
    send_key_state(&decline_button, true);
    vTaskDelay(pdMS_TO_TICKS(CLICK_RELEASE_DELAY_MS));
    send_key_state(&decline_button, false);
}

void app_main(void)
{
    ESP_ERROR_CHECK(initialize_nvs());
    ESP_ERROR_CHECK(codex_micro_init());
    ESP_ERROR_CHECK(codex_micro_set_battery(100, false));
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
