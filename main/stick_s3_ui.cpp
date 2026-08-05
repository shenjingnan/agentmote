#include "stick_s3_ui.h"

#include <math.h>
#include <string.h>

#include "stick_s3_config.h"

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "stick_s3_ui";
static esp_lcd_panel_handle_t s_panel;
static uint16_t *s_framebuffer;
static SemaphoreHandle_t s_state_mutex;
static stick_s3_ui_state_t s_state;
static bool s_dirty;

static constexpr uint16_t BLACK = 0x0000;
static constexpr uint16_t WHITE = 0xFFFF;
static constexpr uint16_t GRAY = 0x8410;
static constexpr uint16_t DARK = 0x18E3;
static constexpr uint16_t GREEN = 0x07E0;
static constexpr uint16_t CYAN = 0x07FF;
static constexpr uint16_t RED = 0xF800;
static constexpr uint16_t AMBER = 0xFD20;

static uint16_t wire_color(uint16_t value)
{
    return (uint16_t)((value << 8) | (value >> 8));
}

static uint16_t rgb565(uint32_t rgb, float brightness)
{
    brightness = brightness < 0.0f ? 0.0f : (brightness > 1.0f ? 1.0f : brightness);
    const uint8_t red = (uint8_t)(((rgb >> 16) & 0xFFU) * brightness);
    const uint8_t green = (uint8_t)(((rgb >> 8) & 0xFFU) * brightness);
    const uint8_t blue = (uint8_t)((rgb & 0xFFU) * brightness);
    return (uint16_t)(((red & 0xF8U) << 8) | ((green & 0xFCU) << 3) | (blue >> 3));
}

static void pixel(int x, int y, uint16_t color)
{
    if ((unsigned)x < STICK_S3_LCD_WIDTH && (unsigned)y < STICK_S3_LCD_HEIGHT) {
        s_framebuffer[y * STICK_S3_LCD_WIDTH + x] = wire_color(color);
    }
}

static void fill_rect(int x, int y, int width, int height, uint16_t color)
{
    for (int row = y; row < y + height; ++row) {
        for (int column = x; column < x + width; ++column) {
            pixel(column, row, color);
        }
    }
}

static void frame_rect(int x, int y, int width, int height, uint16_t color)
{
    fill_rect(x, y, width, 1, color);
    fill_rect(x, y + height - 1, width, 1, color);
    fill_rect(x, y, 1, height, color);
    fill_rect(x + width - 1, y, 1, height, color);
}

static void circle(int center_x, int center_y, int radius, uint16_t color)
{
    for (int y = -radius; y <= radius; ++y) {
        for (int x = -radius; x <= radius; ++x) {
            if (x * x + y * y <= radius * radius) {
                pixel(center_x + x, center_y + y, color);
            }
        }
    }
}

static const uint8_t *glyph(char character)
{
    static const uint8_t font[][7] = {
        {14,17,19,21,25,17,14},{4,12,4,4,4,4,14},{14,17,1,2,4,8,31},
        {30,1,1,14,1,1,30},{2,6,10,18,31,2,2},{31,16,16,30,1,1,30},
        {14,16,16,30,17,17,14},{31,1,2,4,8,8,8},{14,17,17,14,17,17,14},
        {14,17,17,15,1,1,14},
        {14,17,17,31,17,17,17},{30,17,17,30,17,17,30},
        {14,17,16,16,16,17,14},{30,17,17,17,17,17,30},
        {31,16,16,30,16,16,31},{31,16,16,30,16,16,16},
        {14,17,16,23,17,17,15},{17,17,17,31,17,17,17},
        {14,4,4,4,4,4,14},{7,2,2,2,2,18,12},{17,18,20,24,20,18,17},
        {16,16,16,16,16,16,31},{17,27,21,21,17,17,17},
        {17,25,21,19,17,17,17},{14,17,17,17,17,17,14},
        {30,17,17,30,16,16,16},{14,17,17,17,21,18,13},
        {30,17,17,30,20,18,17},{15,16,16,14,1,1,30},
        {31,4,4,4,4,4,4},{17,17,17,17,17,17,14},
        {17,17,17,17,17,10,4},{17,17,17,21,21,21,10},
        {17,17,10,4,10,17,17},{17,17,10,4,4,4,4},{31,1,2,4,8,16,31},
    };
    static const uint8_t blank[7] = {};
    if (character >= '0' && character <= '9') {
        return font[character - '0'];
    }
    if (character >= 'a' && character <= 'z') {
        character = (char)(character - 'a' + 'A');
    }
    if (character >= 'A' && character <= 'Z') {
        return font[10 + character - 'A'];
    }
    return blank;
}

static void text(int x, int y, const char *value, uint16_t color, int scale = 1)
{
    while (*value != '\0') {
        const uint8_t *rows = glyph(*value++);
        for (int row = 0; row < 7; ++row) {
            for (int column = 0; column < 5; ++column) {
                if ((rows[row] & (1U << (4 - column))) != 0) {
                    fill_rect(x + column * scale, y + row * scale, scale, scale, color);
                }
            }
        }
        x += 6 * scale;
    }
}

static void render_home(const stick_s3_ui_state_t &state, int64_t now_us)
{
    text(8, 8, "CODEX MICRO", WHITE);
    circle(12, 25, 4, state.ble_connected ? GREEN : GRAY);
    text(20, 21, "BLE", state.ble_connected ? GREEN : GRAY);
    circle(55, 25, 4, state.usb_microphone_active ? CYAN : GRAY);
    text(63, 21, "USB", state.usb_microphone_active ? CYAN : GRAY);
    char battery[4] = {(char)('0' + state.battery_percentage / 100),
                       (char)('0' + state.battery_percentage / 10 % 10),
                       (char)('0' + state.battery_percentage % 10), '\0'};
    if (state.battery_percentage < 100) {
        battery[0] = battery[1];
        battery[1] = battery[2];
        battery[2] = '\0';
    }
    text(104, 21, battery, state.charging ? AMBER : WHITE);

    text(8, 40, "AGENTS", GRAY);
    for (uint8_t index = 0; index < CODEX_AGENT_COUNT; ++index) {
        const int y = 57 + index * 24;
        const stick_s3_ui_agent_t &agent = state.agents[index];
        float brightness = agent.known ? agent.brightness : 0.12f;
        if (strcmp(agent.effect, "breath") == 0) {
            const float phase = (float)(now_us % 1800000) / 1800000.0f;
            brightness *= 0.35f + 0.65f * (0.5f - 0.5f * cosf(phase * 6.2831853f));
        }
        const uint16_t status_color = agent.known
                                          ? rgb565(agent.color_rgb, brightness)
                                          : DARK;
        if (index == state.selected_agent) {
            frame_rect(4, y - 10, 127, 20, CYAN);
        }
        circle(17, y, 6, status_color);
        char label[] = "AGENT 1";
        label[6] = (char)('1' + index);
        text(31, y - 4, label, index == state.selected_agent ? WHITE : GRAY);
        text(92, y - 4, agent.known && agent.brightness > 0.01f ? "ON" : "OFF",
             agent.known && agent.brightness > 0.01f ? status_color : GRAY);
    }
    text(8, 208, "K1 TALK SEND", GRAY);
    text(8, 222, "K2 AGENT", GRAY);
}

static void render_palette(const stick_s3_ui_state_t &state)
{
    static const char *const entries[] = {
        "FAST", "FORK", "AGENT 1", "AGENT 2", "AGENT 3",
        "AGENT 4", "AGENT 5", "AGENT 6",
    };
    text(8, 9, "COMMANDS", WHITE);
    for (uint8_t index = 0; index < 8; ++index) {
        const int y = 32 + index * 23;
        if (index == state.palette_index) {
            fill_rect(4, y - 5, 127, 18, CYAN);
            text(12, y, entries[index], BLACK);
        } else {
            text(12, y, entries[index], GRAY);
        }
    }
    text(8, 220, "K1 NEXT K2 OK", GRAY);
}

static void render_confirm(void)
{
    text(17, 72, "DECLINE", RED, 2);
    text(29, 98, "CONFIRM", WHITE);
    frame_rect(11, 137, 113, 36, RED);
    text(29, 151, "K2 YES", RED);
    text(32, 192, "K1 CANCEL", GRAY);
}

static void display_task(void *context)
{
    (void)context;
    while (true) {
        stick_s3_ui_state_t state;
        bool redraw;
        xSemaphoreTake(s_state_mutex, portMAX_DELAY);
        state = s_state;
        redraw = s_dirty;
        s_dirty = false;
        xSemaphoreGive(s_state_mutex);

        bool animated = false;
        for (const auto &agent : state.agents) {
            animated = animated || strcmp(agent.effect, "breath") == 0;
        }
        if (redraw || animated) {
            fill_rect(0, 0, STICK_S3_LCD_WIDTH, STICK_S3_LCD_HEIGHT, BLACK);
            if (state.mode == STICK_S3_UI_PALETTE) {
                render_palette(state);
            } else if (state.mode == STICK_S3_UI_DECLINE_CONFIRM) {
                render_confirm();
            } else {
                render_home(state, esp_timer_get_time());
            }
            esp_lcd_panel_draw_bitmap(s_panel, 0, 0, STICK_S3_LCD_WIDTH,
                                      STICK_S3_LCD_HEIGHT, s_framebuffer);
        }
        vTaskDelay(pdMS_TO_TICKS(animated ? 80 : 50));
    }
}

extern "C" esp_err_t stick_s3_ui_start(void)
{
    spi_bus_config_t bus_config = {};
    bus_config.mosi_io_num = STICK_S3_LCD_MOSI;
    bus_config.miso_io_num = GPIO_NUM_NC;
    bus_config.sclk_io_num = STICK_S3_LCD_CLOCK;
    bus_config.quadwp_io_num = GPIO_NUM_NC;
    bus_config.quadhd_io_num = GPIO_NUM_NC;
    bus_config.max_transfer_sz = STICK_S3_LCD_WIDTH * STICK_S3_LCD_HEIGHT * 2;
    ESP_RETURN_ON_ERROR(spi_bus_initialize(SPI3_HOST, &bus_config, SPI_DMA_CH_AUTO), TAG,
                        "initialize display SPI");

    esp_lcd_panel_io_handle_t panel_io = nullptr;
    esp_lcd_panel_io_spi_config_t io_config = {};
    io_config.cs_gpio_num = STICK_S3_LCD_CS;
    io_config.dc_gpio_num = STICK_S3_LCD_DC;
    io_config.spi_mode = 0;
    io_config.pclk_hz = 40000000;
    io_config.trans_queue_depth = 4;
    io_config.lcd_cmd_bits = 8;
    io_config.lcd_param_bits = 8;
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi(SPI3_HOST, &io_config, &panel_io), TAG,
                        "create display IO");

    esp_lcd_panel_dev_config_t panel_config = {};
    panel_config.reset_gpio_num = STICK_S3_LCD_RESET;
    panel_config.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
    panel_config.bits_per_pixel = 16;
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_st7789(panel_io, &panel_config, &s_panel), TAG,
                        "create ST7789 panel");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(s_panel), TAG, "reset display");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(s_panel), TAG, "initialize display");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_set_gap(s_panel, STICK_S3_LCD_OFFSET_X,
                                              STICK_S3_LCD_OFFSET_Y), TAG,
                        "set display offset");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_invert_color(s_panel, true), TAG,
                        "invert display colors");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_disp_on_off(s_panel, true), TAG, "enable display");

    gpio_set_direction(STICK_S3_LCD_BACKLIGHT, GPIO_MODE_OUTPUT);
    gpio_set_level(STICK_S3_LCD_BACKLIGHT, 1);
    s_framebuffer = static_cast<uint16_t *>(heap_caps_malloc(
        STICK_S3_LCD_WIDTH * STICK_S3_LCD_HEIGHT * sizeof(uint16_t),
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (s_framebuffer == nullptr) {
        s_framebuffer = static_cast<uint16_t *>(malloc(
            STICK_S3_LCD_WIDTH * STICK_S3_LCD_HEIGHT * sizeof(uint16_t)));
    }
    ESP_RETURN_ON_FALSE(s_framebuffer != nullptr, ESP_ERR_NO_MEM, TAG,
                        "allocate display framebuffer");
    s_state_mutex = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_state_mutex != nullptr, ESP_ERR_NO_MEM, TAG,
                        "create UI state mutex");
    memset(&s_state, 0, sizeof(s_state));
    s_state.battery_percentage = 100;
    s_dirty = true;
    ESP_RETURN_ON_FALSE(xTaskCreate(display_task, "stick_ui", 4096, nullptr, 4, nullptr) ==
                            pdPASS,
                        ESP_ERR_NO_MEM, TAG, "create display task");
    return ESP_OK;
}

extern "C" void stick_s3_ui_update(const stick_s3_ui_state_t *state)
{
    if (state == nullptr || s_state_mutex == nullptr) {
        return;
    }
    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    s_state = *state;
    s_dirty = true;
    xSemaphoreGive(s_state_mutex);
}
