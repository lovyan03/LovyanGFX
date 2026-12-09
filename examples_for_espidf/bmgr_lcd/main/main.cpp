#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_attr.h"
#include "esp_err.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_log.h"
#include "sdkconfig.h"
#if CONFIG_ESP_BOARD_DEV_DISPLAY_LCD_SUB_DSI_SUPPORT
#include "esp_lcd_mipi_dsi.h"
#endif
#if CONFIG_ESP_BOARD_DEV_DISPLAY_LCD_SUB_RGB_SUPPORT || CONFIG_ESP_BOARD_DEV_DISPLAY_LCD_SUB_RGB_3WIRE_SPI_SUPPORT
#include "esp_lcd_panel_rgb.h"
#endif
#include <LovyanGFX.hpp>
#include "dev_display_lcd.h"
#include "esp_board_manager.h"

static constexpr char TAG[] = "bmgr_lcd";
static constexpr int STRIPE_ROWS = 8;

static void require_ok(esp_err_t result, const char *operation)
{
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "%s: %s", operation, esp_err_to_name(result));
        std::abort();
    }
}

static bool IRAM_ATTR signal_transfer_done(void *user_ctx)
{
    auto transfer_done = static_cast<SemaphoreHandle_t>(user_ctx);
    // CPU copies signal from the drawing task. DMA transfers can signal from an ISR.
    if (xPortInIsrContext()) {
        BaseType_t task_woken = pdFALSE;
        xSemaphoreGiveFromISR(transfer_done, &task_woken);
        return task_woken == pdTRUE;
    }
    xSemaphoreGive(transfer_done);
    return false;
}

static bool IRAM_ATTR on_spi_transfer_done(esp_lcd_panel_io_handle_t, esp_lcd_panel_io_event_data_t *, void *user_ctx)
{
    return signal_transfer_done(user_ctx);
}

#if CONFIG_ESP_BOARD_DEV_DISPLAY_LCD_SUB_DSI_SUPPORT
static bool IRAM_ATTR on_dpi_transfer_done(esp_lcd_panel_handle_t, esp_lcd_dpi_panel_event_data_t *, void *user_ctx)
{
    return signal_transfer_done(user_ctx);
}
#endif

#if CONFIG_ESP_BOARD_DEV_DISPLAY_LCD_SUB_RGB_SUPPORT || CONFIG_ESP_BOARD_DEV_DISPLAY_LCD_SUB_RGB_3WIRE_SPI_SUPPORT
static bool IRAM_ATTR on_rgb_transfer_done(esp_lcd_panel_handle_t, const esp_lcd_rgb_panel_event_data_t *, void *user_ctx)
{
    return signal_transfer_done(user_ctx);
}
#endif

static esp_err_t set_transfer_callback(const char *sub_type, const dev_display_lcd_handles_t &lcd,
                                       SemaphoreHandle_t transfer_done)
{
    if (std::strcmp(sub_type, ESP_BOARD_DEVICE_LCD_SUB_TYPE_SPI) == 0) {
        if (!lcd.io_handle) {
            return ESP_ERR_INVALID_STATE;
        }
        if (!transfer_done) {
            // Drain the SPI IO queue before removing the callback and releasing its context.
            const auto result = esp_lcd_panel_io_tx_param(lcd.io_handle, -1, nullptr, 0);
            if (result != ESP_OK) {
                return result;
            }
        }
        esp_lcd_panel_io_callbacks_t callbacks{};
        callbacks.on_color_trans_done = transfer_done ? on_spi_transfer_done : nullptr;
        return esp_lcd_panel_io_register_event_callbacks(lcd.io_handle, &callbacks, transfer_done);
    }
#if CONFIG_ESP_BOARD_DEV_DISPLAY_LCD_SUB_DSI_SUPPORT
    if (std::strcmp(sub_type, ESP_BOARD_DEVICE_LCD_SUB_TYPE_DSI) == 0) {
        esp_lcd_dpi_panel_event_callbacks_t callbacks{};
        callbacks.on_color_trans_done = transfer_done ? on_dpi_transfer_done : nullptr;
        return esp_lcd_dpi_panel_register_event_callbacks(lcd.panel_handle, &callbacks, transfer_done);
    }
#endif
#if CONFIG_ESP_BOARD_DEV_DISPLAY_LCD_SUB_RGB_SUPPORT || CONFIG_ESP_BOARD_DEV_DISPLAY_LCD_SUB_RGB_3WIRE_SPI_SUPPORT
    if (std::strcmp(sub_type, ESP_BOARD_DEVICE_LCD_SUB_TYPE_RGB) == 0 ||
            std::strcmp(sub_type, ESP_BOARD_DEVICE_LCD_SUB_TYPE_RGB_3WIRE_SPI) == 0) {
        esp_lcd_rgb_panel_event_callbacks_t callbacks{};
        callbacks.on_color_trans_done = transfer_done ? on_rgb_transfer_done : nullptr;
        return esp_lcd_rgb_panel_register_event_callbacks(lcd.panel_handle, &callbacks, transfer_done);
    }
#endif
    return ESP_ERR_NOT_SUPPORTED;
}

static void draw_stripe(LGFX_Sprite &sprite, int width, int height, int top, const char *subtitle)
{
    const int short_side = std::min(width, height);
    const int margin = short_side / 16;
    const int border = margin / 2;

    // Use screen coordinates offset by the stripe's top row. The sprite clips each draw.
    sprite.fillScreen(TFT_BLACK);
    sprite.drawRect(border, border - top, width - 2 * border, height - 2 * border, TFT_WHITE);
    sprite.setTextColor(TFT_WHITE);
    sprite.setTextSize(std::max(1, short_side / 100));
    sprite.drawCenterString("LovyanGFX + BMGR", width / 2, height / 10 - top);
    sprite.setTextSize(std::max(1, short_side / 180));
    sprite.drawCenterString(subtitle, width / 2, height / 5 - top);

    const int bar_width = width - 2 * margin;
    const uint16_t colors[] = {TFT_RED, TFT_GREEN, TFT_BLUE};
    for (int i = 0; i < 3; ++i) {
        const int left = margin + i * bar_width / 3;
        const int right = margin + (i + 1) * bar_width / 3;
        sprite.fillRect(left, 3 * height / 10 - top, right - left, height / 5, colors[i]);
    }

    const int center_y = 3 * height / 4 - top;
    const int radius = short_side / 10;
    const int square_x = width / 4;
    sprite.drawRect(square_x - radius, center_y - radius, 2 * radius + 1, 2 * radius + 1, TFT_WHITE);
    sprite.drawLine(square_x - radius, center_y + radius, square_x + radius, center_y - radius, TFT_DARKGREY);
    sprite.fillCircle(width / 2, center_y, radius, TFT_YELLOW);
    const int triangle_x = 3 * width / 4;
    sprite.drawTriangle(triangle_x, center_y - radius, triangle_x - radius, center_y + radius,
                        triangle_x + radius, center_y + radius, TFT_CYAN);
}

extern "C" void app_main()
{
    // Board Manager starts the LCD and its dependencies without opening unrelated devices.
    require_ok(esp_board_manager_init_device_by_name("display_lcd"), "Initialize LCD");
    if (esp_board_manager_check_name("lcd_brightness")) {
        require_ok(esp_board_manager_init_device_by_name("lcd_brightness"), "Initialize LCD backlight");
    }

    void *lcd_config = nullptr;
    void *lcd_handle = nullptr;
    require_ok(esp_board_manager_get_device_config("display_lcd", &lcd_config), "Get display config");
    require_ok(esp_board_manager_get_device_handle("display_lcd", &lcd_handle), "Get display handle");
    const auto &display = *static_cast<const dev_display_lcd_config_t *>(lcd_config);
    const auto &lcd = *static_cast<const dev_display_lcd_handles_t *>(lcd_handle);
    require_ok(lcd.panel_handle ? ESP_OK : ESP_ERR_INVALID_STATE, "Get LCD panel");

    // On ESP32, LovyanGFX's swapped RGB565 mode stores the high byte first.
    // Select the sprite's output format so each pixel is converted as it is drawn.
    LGFX_Sprite sprite;
    switch (display.frame_format) {
        case DEV_DISPLAY_LCD_FRAME_FORMAT_RGB565_BE:
            sprite.setColorDepth(lgfx::rgb565_2Byte);
            break;
        case DEV_DISPLAY_LCD_FRAME_FORMAT_RGB565_LE:
            sprite.setColorDepth(lgfx::rgb565_nonswapped);
            break;
        default:
            require_ok(ESP_ERR_NOT_SUPPORTED, "Expected an RGB565 framebuffer format");
    }

    const int width = display.lcd_width;
    const int height = display.lcd_height;
    const int stripe_rows = std::min(STRIPE_ROWS, height);
    char subtitle[48];
    std::snprintf(subtitle, sizeof(subtitle), "%dx%d (%s)", width, height, display.sub_type);
    // With PSRAM disabled for the sprite, createSprite allocates DMA-capable memory.
    const void *pixels = sprite.createSprite(width, stripe_rows);
    require_ok(pixels ? ESP_OK : ESP_ERR_NO_MEM, "Allocate display stripe");

    // ESP-IDF allocates FreeRTOS semaphores in internal RAM for cache-safe callbacks.
    SemaphoreHandle_t transfer_done = xSemaphoreCreateBinary();
    require_ok(transfer_done ? ESP_OK : ESP_ERR_NO_MEM, "Create transfer semaphore");
    require_ok(set_transfer_callback(display.sub_type, lcd, transfer_done),
               "Register LCD transfer callback");

    for (int y = 0; y < height; y += stripe_rows) {
        draw_stripe(sprite, width, height, y, subtitle);
        const int end_y = std::min(y + stripe_rows, height);
        require_ok(esp_lcd_panel_draw_bitmap(lcd.panel_handle, 0, y, width, end_y, pixels), "Queue display stripe");
        // Abort on failure so an in-flight buffer is never rewritten or freed on timeout.
        require_ok(xSemaphoreTake(transfer_done, pdMS_TO_TICKS(1000)) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT,
                   "Wait for LCD color transfer");
    }

    require_ok(set_transfer_callback(display.sub_type, lcd, nullptr),
               "Unregister LCD transfer callback");
    vSemaphoreDelete(transfer_done);
    ESP_LOGI(TAG, "Displayed %s RGB565 test image (%d stripes completed, ESP_OK)",
             subtitle, (height + stripe_rows - 1) / stripe_rows);
    // The panel and backlight stay on under Board Manager ownership.
}
