#include "button_input.h"

#include <stdint.h>
#include <stdlib.h>

#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define BUTTON_POLL_INTERVAL_MS 10
#define BUTTON_DEBOUNCE_SAMPLES 3
#define BUTTON_TASK_STACK_SIZE 6144
#define BUTTON_TASK_PRIORITY 5

static const char *TAG = "button_input";

typedef struct {
    gpio_num_t gpio;
    button_input_callback_t callback;
    void *context;
} button_input_config_t;

static void button_input_task(void *argument)
{
    button_input_config_t *config = argument;
    int stable_level = gpio_get_level(config->gpio);
    int candidate_level = stable_level;
    uint8_t candidate_samples = 0;
    bool armed = stable_level != 0;

    ESP_LOGI(TAG, "GPIO%d ready, active low%s", config->gpio,
             armed ? "" : ", waiting for release");

    while (true) {
        const int level = gpio_get_level(config->gpio);
        if (level != candidate_level) {
            candidate_level = level;
            candidate_samples = 1;
        } else if (candidate_samples < BUTTON_DEBOUNCE_SAMPLES) {
            candidate_samples++;
        }

        if (candidate_samples >= BUTTON_DEBOUNCE_SAMPLES && candidate_level != stable_level) {
            stable_level = candidate_level;
            const bool pressed = stable_level == 0;
            if (!armed) {
                if (!pressed) {
                    armed = true;
                    ESP_LOGI(TAG, "GPIO%d released and armed", config->gpio);
                }
            } else {
                config->callback(pressed, config->context);
                ESP_LOGI(TAG, "GPIO%d %s, minimum free stack=%u bytes", config->gpio,
                         pressed ? "pressed" : "released",
                         (unsigned)uxTaskGetStackHighWaterMark(NULL));
            }
        }

        vTaskDelay(pdMS_TO_TICKS(BUTTON_POLL_INTERVAL_MS));
    }
}

esp_err_t button_input_start(gpio_num_t gpio, button_input_callback_t callback, void *context)
{
    ESP_RETURN_ON_FALSE(GPIO_IS_VALID_GPIO(gpio), ESP_ERR_INVALID_ARG, TAG, "invalid GPIO");
    ESP_RETURN_ON_FALSE(callback != NULL, ESP_ERR_INVALID_ARG, TAG, "callback is required");

    const gpio_config_t config = {
        .pin_bit_mask = 1ULL << gpio,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&config), TAG, "configure GPIO%d", gpio);

    button_input_config_t *task_config = calloc(1, sizeof(*task_config));
    ESP_RETURN_ON_FALSE(task_config != NULL, ESP_ERR_NO_MEM, TAG, "allocate task config");
    task_config->gpio = gpio;
    task_config->callback = callback;
    task_config->context = context;

    const BaseType_t created = xTaskCreate(button_input_task, "button_input", BUTTON_TASK_STACK_SIZE,
                                           task_config, BUTTON_TASK_PRIORITY, NULL);
    if (created != pdPASS) {
        free(task_config);
        ESP_LOGE(TAG, "create button task failed");
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
