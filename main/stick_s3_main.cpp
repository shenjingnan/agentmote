#include "codex_ble_espidf.h"
#include "codex_control.h"
#include "microphone_input.h"
#include "stick_s3_board.h"
#include "stick_s3_config.h"
#include "stick_s3_ui.h"
#include "two_button_input.h"

#include <string.h>

#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#define CLICK_RELEASE_MS 30
#define CONTROL_POLL_MS 10
#define PALETTE_TIMEOUT_MS 8000
#define CONFIRM_TIMEOUT_MS 2000

static const char *TAG = "stick_s3_codex";
static codex_control_t *s_codex;
static SemaphoreHandle_t s_ui_mutex;
static stick_s3_ui_state_t s_ui;
static bool s_microphone_action_active;
static int64_t s_mode_deadline_ms;

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static void publish_ui(void)
{
    stick_s3_ui_state_t copy;
    xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
    copy = s_ui;
    xSemaphoreGive(s_ui_mutex);
    stick_s3_ui_update(&copy);
}

static esp_err_t initialize_nvs(void)
{
    esp_err_t status = nvs_flash_init();
    if (status == ESP_ERR_NVS_NO_FREE_PAGES || status == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_RETURN_ON_ERROR(nvs_flash_erase(), TAG, "erase NVS");
        status = nvs_flash_init();
    }
    return status;
}

static codex_status_t send_action(codex_action_t action, codex_action_phase_t phase)
{
    const codex_status_t status = codex_control_send_action(s_codex, action, phase);
    if (status != CODEX_STATUS_OK) {
        ESP_LOGW(TAG, "action %d phase %d not sent: %s", (int)action, (int)phase,
                 codex_status_to_string(status));
    }
    return status;
}

static void click_action(codex_action_t action)
{
    if (send_action(action, CODEX_ACTION_PRESS) == CODEX_STATUS_OK) {
        vTaskDelay(pdMS_TO_TICKS(CLICK_RELEASE_MS));
        send_action(action, CODEX_ACTION_RELEASE);
        microphone_input_play_tone(MICROPHONE_TONE_SUCCESS);
    }
}

static void click_agent(uint8_t agent)
{
    const codex_status_t status = codex_control_send_agent(s_codex, agent,
                                                           CODEX_ACTION_PRESS);
    if (status == CODEX_STATUS_OK) {
        vTaskDelay(pdMS_TO_TICKS(CLICK_RELEASE_MS));
        codex_control_send_agent(s_codex, agent, CODEX_ACTION_RELEASE);
        xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
        s_ui.selected_agent = agent;
        xSemaphoreGive(s_ui_mutex);
        microphone_input_play_tone(MICROPHONE_TONE_SUCCESS);
        publish_ui();
    } else {
        ESP_LOGW(TAG, "Agent %u not selected: %s", (unsigned)agent + 1,
                 codex_status_to_string(status));
    }
}

static bool agent_is_eligible(const stick_s3_ui_agent_t &agent)
{
    return !agent.known || agent.brightness > 0.01f ||
           (agent.effect[0] != '\0' && strcmp(agent.effect, "off") != 0);
}

static void select_next_agent(void)
{
    uint8_t current;
    stick_s3_ui_agent_t agents[CODEX_AGENT_COUNT];
    xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
    current = s_ui.selected_agent;
    memcpy(agents, s_ui.agents, sizeof(agents));
    xSemaphoreGive(s_ui_mutex);
    for (uint8_t offset = 1; offset <= CODEX_AGENT_COUNT; ++offset) {
        const uint8_t candidate = (uint8_t)((current + offset) % CODEX_AGENT_COUNT);
        if (agent_is_eligible(agents[candidate])) {
            click_agent(candidate);
            return;
        }
    }
    ESP_LOGI(TAG, "No assigned Agent slot is available");
}

static void set_mode(stick_s3_ui_mode_t mode, int timeout_ms)
{
    xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
    s_ui.mode = mode;
    xSemaphoreGive(s_ui_mutex);
    s_mode_deadline_ms = timeout_ms > 0 ? now_ms() + timeout_ms : 0;
    publish_ui();
}

static void execute_palette(void)
{
    uint8_t selection;
    xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
    selection = s_ui.palette_index;
    xSemaphoreGive(s_ui_mutex);
    set_mode(STICK_S3_UI_HOME, 0);
    if (selection == 0) {
        click_action(CODEX_ACTION_FAST);
    } else if (selection == 1) {
        click_action(CODEX_ACTION_FORK);
    } else {
        click_agent((uint8_t)(selection - 2));
    }
}

static void handle_home_event(two_button_event_t event)
{
    switch (event) {
    case TWO_BUTTON_EVENT_MIC_PRESS:
        microphone_input_set_ptt_active(true);
        if (send_action(CODEX_ACTION_MIC, CODEX_ACTION_PRESS) == CODEX_STATUS_OK) {
            s_microphone_action_active = true;
        }
        break;
    case TWO_BUTTON_EVENT_MIC_RELEASE:
        if (s_microphone_action_active) {
            send_action(CODEX_ACTION_MIC, CODEX_ACTION_RELEASE);
        }
        s_microphone_action_active = false;
        microphone_input_set_ptt_active(false);
        break;
    case TWO_BUTTON_EVENT_SEND:
        click_action(CODEX_ACTION_SEND);
        break;
    case TWO_BUTTON_EVENT_APPROVE:
        click_action(CODEX_ACTION_APPROVE);
        break;
    case TWO_BUTTON_EVENT_NEXT_AGENT:
        select_next_agent();
        break;
    case TWO_BUTTON_EVENT_DECLINE_PROMPT:
        set_mode(STICK_S3_UI_DECLINE_CONFIRM, CONFIRM_TIMEOUT_MS);
        break;
    case TWO_BUTTON_EVENT_FORK:
        click_action(CODEX_ACTION_FORK);
        break;
    case TWO_BUTTON_EVENT_PALETTE_OPEN:
        set_mode(STICK_S3_UI_PALETTE, PALETTE_TIMEOUT_MS);
        break;
    }
}

static void handle_palette_event(two_button_event_t event)
{
    if (event == TWO_BUTTON_EVENT_PALETTE_OPEN || event == TWO_BUTTON_EVENT_MIC_PRESS) {
        set_mode(STICK_S3_UI_HOME, 0);
        return;
    }
    if (event == TWO_BUTTON_EVENT_SEND || event == TWO_BUTTON_EVENT_APPROVE) {
        xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
        s_ui.palette_index = (uint8_t)((s_ui.palette_index + 1) % 8);
        xSemaphoreGive(s_ui_mutex);
        s_mode_deadline_ms = now_ms() + PALETTE_TIMEOUT_MS;
        publish_ui();
        return;
    }
    if (event == TWO_BUTTON_EVENT_NEXT_AGENT ||
        event == TWO_BUTTON_EVENT_DECLINE_PROMPT || event == TWO_BUTTON_EVENT_FORK) {
        execute_palette();
    }
}

static void handle_confirm_event(two_button_event_t event)
{
    if (event == TWO_BUTTON_EVENT_NEXT_AGENT ||
        event == TWO_BUTTON_EVENT_DECLINE_PROMPT || event == TWO_BUTTON_EVENT_FORK) {
        set_mode(STICK_S3_UI_HOME, 0);
        click_action(CODEX_ACTION_DECLINE);
    } else if (event == TWO_BUTTON_EVENT_SEND || event == TWO_BUTTON_EVENT_APPROVE ||
               event == TWO_BUTTON_EVENT_MIC_PRESS ||
               event == TWO_BUTTON_EVENT_PALETTE_OPEN) {
        set_mode(STICK_S3_UI_HOME, 0);
        microphone_input_play_tone(MICROPHONE_TONE_CANCEL);
    }
}

static void input_event(two_button_event_t event, void *context)
{
    (void)context;
    stick_s3_ui_mode_t mode;
    xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
    mode = s_ui.mode;
    xSemaphoreGive(s_ui_mutex);
    if (mode == STICK_S3_UI_PALETTE) {
        handle_palette_event(event);
    } else if (mode == STICK_S3_UI_DECLINE_CONFIRM) {
        handle_confirm_event(event);
    } else {
        handle_home_event(event);
    }
}

static void codex_event(const codex_event_t *event, void *context)
{
    (void)context;
    bool connected_tone = false;
    xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
    if (event->type == CODEX_EVENT_CONNECTED) {
        s_ui.ble_connected = true;
        connected_tone = true;
    } else if (event->type == CODEX_EVENT_DISCONNECTED) {
        s_ui.ble_connected = false;
    } else if (event->type == CODEX_EVENT_HOST_STATUS) {
        for (size_t index = 0; index < event->agent_status_count; ++index) {
            const codex_agent_status_t &update = event->agent_statuses[index];
            stick_s3_ui_agent_t &agent = s_ui.agents[update.id];
            agent.known = true;
            if ((update.fields & CODEX_AGENT_FIELD_COLOR) != 0) {
                agent.color_rgb = update.color_rgb;
            }
            if ((update.fields & CODEX_AGENT_FIELD_BRIGHTNESS) != 0) {
                agent.brightness = update.brightness;
            }
            if ((update.fields & CODEX_AGENT_FIELD_EFFECT) != 0) {
                memcpy(agent.effect, update.effect, sizeof(agent.effect));
                if (strcmp(agent.effect, "breath") == 0) {
                    s_ui.selected_agent = update.id;
                }
            }
            if ((update.fields & CODEX_AGENT_FIELD_SPEED) != 0) {
                agent.speed = update.speed;
            }
        }
    }
    xSemaphoreGive(s_ui_mutex);
    publish_ui();
    if (connected_tone) {
        microphone_input_play_tone(MICROPHONE_TONE_CONNECTED);
    }
}

static esp_err_t initialize_codex(void)
{
    const codex_control_config_t config = {
        .firmware_version = "0.2.0-stick-s3",
        .profile_index = 0,
        .layer_index = 1,
        .event_callback = codex_event,
        .event_context = nullptr,
    };
    const codex_status_t status = codex_control_create(&config, &s_codex);
    ESP_RETURN_ON_FALSE(status == CODEX_STATUS_OK, ESP_FAIL, TAG,
                        "create Codex control: %s", codex_status_to_string(status));
    return codex_ble_espidf_start(s_codex);
}

static void control_task(void *context)
{
    (void)context;
    two_button_input_t input;
    two_button_input_init(&input, nullptr, (uint32_t)now_ms(),
                          gpio_get_level(STICK_S3_KEY1) == 0,
                          gpio_get_level(STICK_S3_KEY2) == 0);
    int64_t next_battery_ms = 0;
    while (true) {
        const int64_t current_ms = now_ms();
        two_button_input_update(&input, (uint32_t)current_ms,
                                gpio_get_level(STICK_S3_KEY1) == 0,
                                gpio_get_level(STICK_S3_KEY2) == 0, input_event, nullptr);

        stick_s3_ui_mode_t mode;
        xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
        mode = s_ui.mode;
        xSemaphoreGive(s_ui_mutex);
        if (mode != STICK_S3_UI_HOME && s_mode_deadline_ms != 0 &&
            current_ms >= s_mode_deadline_ms) {
            set_mode(STICK_S3_UI_HOME, 0);
            if (mode == STICK_S3_UI_DECLINE_CONFIRM) {
                microphone_input_play_tone(MICROPHONE_TONE_CANCEL);
            }
        }

        if (current_ms >= next_battery_ms) {
            uint8_t percentage;
            bool charging;
            const bool battery_available =
                stick_s3_board_battery(&percentage, &charging);
            if (battery_available) {
                codex_control_set_battery(s_codex, percentage, charging);
            }
            xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
            if (battery_available) {
                s_ui.battery_percentage = percentage;
                s_ui.charging = charging;
            }
            s_ui.usb_microphone_active = microphone_input_usb_active();
            xSemaphoreGive(s_ui_mutex);
            publish_ui();
            next_battery_ms = current_ms + 1000;
        }
        vTaskDelay(pdMS_TO_TICKS(CONTROL_POLL_MS));
    }
}

extern "C" void app_main(void)
{
    ESP_ERROR_CHECK(initialize_nvs());
    s_ui_mutex = xSemaphoreCreateMutex();
    ESP_ERROR_CHECK(s_ui_mutex == nullptr ? ESP_ERR_NO_MEM : ESP_OK);
    memset(&s_ui, 0, sizeof(s_ui));
    s_ui.battery_percentage = 100;
    s_ui.mode = STICK_S3_UI_HOME;
    for (auto &agent : s_ui.agents) {
        agent.color_rgb = 0x394B59;
        strcpy(agent.effect, "off");
    }

    ESP_ERROR_CHECK(stick_s3_board_initialize());
    ESP_ERROR_CHECK(stick_s3_ui_start());
    publish_ui();
    ESP_ERROR_CHECK(microphone_input_start());
    ESP_ERROR_CHECK(initialize_codex());
    ESP_ERROR_CHECK(xTaskCreate(control_task, "stick_controls", 4096, nullptr, 5, nullptr) ==
                            pdPASS
                        ? ESP_OK
                        : ESP_ERR_NO_MEM);
    ESP_LOGI(TAG, "StickS3 Codex Micro ready: K1 talk/send/approve, K2 agent/decline/fork");
    ESP_LOGI(TAG, "Press both keys for command palette");
    ESP_LOGI(TAG, "AGENTMOTE_READY");
}
