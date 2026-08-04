#include "microphone_input.h"

#include <math.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "board_config.h"
#include "driver/i2s_std.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "usb_device_uac.h"

#define CAPTURE_FRAME_MS 10
#define PCM_FIFO_MS 100
#define CAPTURE_FRAME_SAMPLES \
    (AGENTMOTE_AUDIO_INPUT_SAMPLE_RATE * CAPTURE_FRAME_MS / 1000)
#define PCM_FIFO_SAMPLES (AGENTMOTE_AUDIO_INPUT_SAMPLE_RATE * PCM_FIFO_MS / 1000)
#define USB_STREAM_RESTART_US 100000
#define AUDIO_STATS_INTERVAL_US 5000000
#define AUDIO_CAPTURE_TASK_STACK_SIZE 4096
#define AUDIO_CAPTURE_TASK_PRIORITY 6
#define PCM_GAIN_ONE_Q15 32768

_Static_assert(CONFIG_UAC_SPEAKER_CHANNEL_NUM == 0, "AgentMote UAC must be mic-only");
_Static_assert(CONFIG_UAC_MIC_CHANNEL_NUM == 1, "AgentMote UAC must be mono");
_Static_assert(CONFIG_UAC_BIT_RESOLUTION == 16, "AgentMote UAC must use 16-bit PCM");
_Static_assert(CONFIG_UAC_SAMPLE_RATE == AGENTMOTE_AUDIO_INPUT_SAMPLE_RATE,
               "I2S and UAC sample rates must match");

static const char *TAG = "microphone";

typedef struct {
    i2s_chan_handle_t rx_channel;
    SemaphoreHandle_t fifo_mutex;
    int16_t fifo[PCM_FIFO_SAMPLES];
    size_t read_position;
    size_t write_position;
    size_t samples_available;
    uint64_t dropped_samples;
    uint64_t silence_samples;
    int64_t last_usb_read_us;
    int32_t capture_raw[CAPTURE_FRAME_SAMPLES];
    int16_t capture_pcm[CAPTURE_FRAME_SAMPLES];
} microphone_state_t;

static microphone_state_t s_microphone;
static atomic_bool s_usb_muted;
static atomic_int s_usb_gain_q15;

static int16_t convert_sample(int32_t raw)
{
    int32_t sample = raw >> 12;
    if (sample > INT16_MAX) {
        sample = INT16_MAX;
    } else if (sample < INT16_MIN) {
        sample = INT16_MIN;
    }

    sample = (int32_t)(((int64_t)sample * atomic_load(&s_usb_gain_q15)) >> 15);
    if (sample > INT16_MAX) {
        sample = INT16_MAX;
    } else if (sample < INT16_MIN) {
        sample = INT16_MIN;
    }
    return (int16_t)sample;
}

static void fifo_drop_oldest_locked(size_t samples)
{
    if (samples > s_microphone.samples_available) {
        samples = s_microphone.samples_available;
    }
    s_microphone.read_position = (s_microphone.read_position + samples) % PCM_FIFO_SAMPLES;
    s_microphone.samples_available -= samples;
    const int64_t now = esp_timer_get_time();
    if (s_microphone.last_usb_read_us != 0 &&
        now - s_microphone.last_usb_read_us <= USB_STREAM_RESTART_US) {
        s_microphone.dropped_samples += samples;
    }
}

static void fifo_push(const int16_t *samples, size_t sample_count)
{
    xSemaphoreTake(s_microphone.fifo_mutex, portMAX_DELAY);

    const size_t free_samples = PCM_FIFO_SAMPLES - s_microphone.samples_available;
    if (sample_count > free_samples) {
        fifo_drop_oldest_locked(sample_count - free_samples);
    }

    const size_t first = sample_count < PCM_FIFO_SAMPLES - s_microphone.write_position
                             ? sample_count
                             : PCM_FIFO_SAMPLES - s_microphone.write_position;
    memcpy(&s_microphone.fifo[s_microphone.write_position], samples,
           first * sizeof(samples[0]));
    memcpy(s_microphone.fifo, samples + first,
           (sample_count - first) * sizeof(samples[0]));
    s_microphone.write_position = (s_microphone.write_position + sample_count) % PCM_FIFO_SAMPLES;
    s_microphone.samples_available += sample_count;

    xSemaphoreGive(s_microphone.fifo_mutex);
}

static size_t fifo_pop(int16_t *destination, size_t requested_samples)
{
    xSemaphoreTake(s_microphone.fifo_mutex, portMAX_DELAY);

    const int64_t now = esp_timer_get_time();
    if (s_microphone.last_usb_read_us == 0 ||
        now - s_microphone.last_usb_read_us > USB_STREAM_RESTART_US) {
        s_microphone.read_position = s_microphone.write_position;
        s_microphone.samples_available = 0;
    }
    s_microphone.last_usb_read_us = now;

    const size_t samples_to_read = requested_samples < s_microphone.samples_available
                                       ? requested_samples
                                       : s_microphone.samples_available;
    const size_t first = samples_to_read < PCM_FIFO_SAMPLES - s_microphone.read_position
                             ? samples_to_read
                             : PCM_FIFO_SAMPLES - s_microphone.read_position;
    memcpy(destination, &s_microphone.fifo[s_microphone.read_position],
           first * sizeof(destination[0]));
    memcpy(destination + first, s_microphone.fifo,
           (samples_to_read - first) * sizeof(destination[0]));
    s_microphone.read_position = (s_microphone.read_position + samples_to_read) % PCM_FIFO_SAMPLES;
    s_microphone.samples_available -= samples_to_read;
    s_microphone.silence_samples += requested_samples - samples_to_read;

    xSemaphoreGive(s_microphone.fifo_mutex);
    return samples_to_read;
}

static esp_err_t usb_microphone_read(uint8_t *buffer, size_t length, size_t *bytes_read,
                                     void *context)
{
    (void)context;
    if (buffer == NULL || bytes_read == NULL || length % sizeof(int16_t) != 0) {
        return ESP_ERR_INVALID_ARG;
    }

    memset(buffer, 0, length);
    const size_t requested_samples = length / sizeof(int16_t);
    fifo_pop((int16_t *)buffer, requested_samples);
    if (atomic_load(&s_usb_muted)) {
        memset(buffer, 0, length);
    }
    *bytes_read = length;
    return ESP_OK;
}

static void usb_microphone_set_mute(uint32_t mute, void *context)
{
    (void)context;
    microphone_input_set_usb_mute(mute != 0);
}

static void usb_microphone_set_volume(uint32_t volume, void *context)
{
    (void)context;
    if (volume > 100) {
        volume = 100;
    }
    microphone_input_set_usb_volume_db(-50 + (int)volume / 2);
}

static void log_audio_stats(int peak)
{
    uint64_t dropped;
    uint64_t silence;
    size_t buffered;

    xSemaphoreTake(s_microphone.fifo_mutex, portMAX_DELAY);
    dropped = s_microphone.dropped_samples;
    silence = s_microphone.silence_samples;
    buffered = s_microphone.samples_available;
    xSemaphoreGive(s_microphone.fifo_mutex);

    ESP_LOGI(TAG, "capture peak=%d buffered=%u ms dropped=%llu silence=%llu",
             peak,
             (unsigned)(buffered * 1000 / AGENTMOTE_AUDIO_INPUT_SAMPLE_RATE),
             (unsigned long long)dropped,
             (unsigned long long)silence);
}

static void capture_task(void *context)
{
    (void)context;
    int peak = 0;
    int64_t last_stats_us = esp_timer_get_time();

    while (true) {
        size_t bytes_read = 0;
        const esp_err_t status = i2s_channel_read(
            s_microphone.rx_channel, s_microphone.capture_raw,
            sizeof(s_microphone.capture_raw), &bytes_read, portMAX_DELAY);
        if (status != ESP_OK) {
            ESP_LOGE(TAG, "I2S read failed: %s", esp_err_to_name(status));
            vTaskDelay(pdMS_TO_TICKS(CAPTURE_FRAME_MS));
            continue;
        }

        const size_t sample_count = bytes_read / sizeof(s_microphone.capture_raw[0]);
        for (size_t index = 0; index < sample_count; ++index) {
            const int16_t sample = convert_sample(s_microphone.capture_raw[index]);
            s_microphone.capture_pcm[index] = sample;
            const int magnitude = sample < 0 ? -(int)sample : sample;
            if (magnitude > peak) {
                peak = magnitude;
            }
        }
        fifo_push(s_microphone.capture_pcm, sample_count);

        const int64_t now = esp_timer_get_time();
        if (now - last_stats_us >= AUDIO_STATS_INTERVAL_US) {
            log_audio_stats(peak);
            peak = 0;
            last_stats_us = now;
        }
    }
}

static esp_err_t initialize_i2s(void)
{
    i2s_chan_config_t channel_config = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
    channel_config.dma_desc_num = 6;
    channel_config.dma_frame_num = CAPTURE_FRAME_SAMPLES;
    ESP_RETURN_ON_ERROR(i2s_new_channel(&channel_config, NULL, &s_microphone.rx_channel),
                        TAG, "create I2S RX channel");

    i2s_std_config_t standard_config = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(AGENTMOTE_AUDIO_INPUT_SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT,
                                                        I2S_SLOT_MODE_MONO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = AGENTMOTE_I2S_MIC_SCK_GPIO,
            .ws = AGENTMOTE_I2S_MIC_WS_GPIO,
            .dout = I2S_GPIO_UNUSED,
            .din = AGENTMOTE_I2S_MIC_DIN_GPIO,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv = false,
            },
        },
    };
    standard_config.slot_cfg.slot_mask = I2S_STD_SLOT_LEFT;
    ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(s_microphone.rx_channel, &standard_config),
                        TAG, "configure INMP441 I2S");
    return i2s_channel_enable(s_microphone.rx_channel);
}

esp_err_t microphone_input_start(void)
{
    memset(&s_microphone, 0, sizeof(s_microphone));
    atomic_init(&s_usb_muted, false);
    atomic_init(&s_usb_gain_q15, PCM_GAIN_ONE_Q15);

    s_microphone.fifo_mutex = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_microphone.fifo_mutex != NULL, ESP_ERR_NO_MEM, TAG,
                        "create PCM FIFO mutex");
    ESP_RETURN_ON_ERROR(initialize_i2s(), TAG, "initialize microphone I2S");

    const BaseType_t task_status = xTaskCreate(
        capture_task, "inmp441_capture", AUDIO_CAPTURE_TASK_STACK_SIZE, NULL,
        AUDIO_CAPTURE_TASK_PRIORITY, NULL);
    ESP_RETURN_ON_FALSE(task_status == pdPASS, ESP_ERR_NO_MEM, TAG,
                        "create microphone capture task");

    uac_device_config_t usb_config = {
        .skip_tinyusb_init = false,
        .output_cb = NULL,
        .input_cb = usb_microphone_read,
        .set_mute_cb = usb_microphone_set_mute,
        .set_volume_cb = usb_microphone_set_volume,
        .cb_ctx = NULL,
    };
    ESP_RETURN_ON_ERROR(uac_device_init(&usb_config), TAG,
                        "initialize USB microphone");

    ESP_LOGI(TAG, "INMP441 WS=%d SCK=%d DIN=%d; USB PCM %d Hz mono 16-bit",
             AGENTMOTE_I2S_MIC_WS_GPIO, AGENTMOTE_I2S_MIC_SCK_GPIO,
             AGENTMOTE_I2S_MIC_DIN_GPIO, AGENTMOTE_AUDIO_INPUT_SAMPLE_RATE);
    return ESP_OK;
}

void microphone_input_set_usb_mute(bool muted)
{
    atomic_store(&s_usb_muted, muted);
    ESP_LOGI(TAG, "USB microphone %s", muted ? "muted" : "unmuted");
}

void microphone_input_set_usb_volume_db(int volume_db)
{
    if (volume_db < -50) {
        volume_db = -50;
    } else if (volume_db > 0) {
        volume_db = 0;
    }
    const float linear_gain = powf(10.0f, (float)volume_db / 20.0f);
    atomic_store(&s_usb_gain_q15, (int)lroundf(linear_gain * PCM_GAIN_ONE_Q15));
    ESP_LOGI(TAG, "USB microphone gain=%d dB", volume_db);
}
