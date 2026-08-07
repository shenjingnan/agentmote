#pragma once

#include <stdbool.h>

#include "driver/gpio.h"
#include "esp_err.h"

typedef void (*button_input_callback_t)(bool pressed, void *context);

esp_err_t button_input_start(gpio_num_t gpio, button_input_callback_t callback, void *context);
