#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

esp_err_t microphone_input_start(void);
void microphone_input_set_usb_mute(bool muted);
void microphone_input_set_usb_volume_db(int volume_db);

