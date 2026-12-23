# LovyanGFX with ESP Board Manager

ESP Board Manager initializes `display_lcd` and the optional `lcd_brightness`
device at the board's default brightness. The example supports RGB565 LCDs with
SPI, MIPI-DSI, RGB, and RGB with 3-wire SPI control. LovyanGFX draws one stripe at
a time into an `LGFX_Sprite` using the dimensions and RGB565 byte order reported
by `display_lcd`. The application submits each stripe with
`esp_lcd_panel_draw_bitmap()` and waits for the color transfer callback
before reusing the sprite buffer.

| Board selection | ESP-IDF target | LCD controller | Interface | Resolution |
| --- | --- | --- | --- | --- |
| `esp32_s3_usb_otg` | `esp32s3` | ST7789 | SPI | 240 × 240 |
| `esp32_s3_box_3` | `esp32s3` | ILI9342C via the ILI9341 driver | SPI | 320 × 240 |
| `esp32_p4_function_ev_board` | `esp32p4` | EK79007 | MIPI-DSI | 1024 × 600 |
| `esp32_s3_lcd_ev_board` | `esp32s3` | GC9503 | RGB with 3-wire SPI control | 480 × 480 |

## Build and run

Activate ESP-IDF 5.5.3 or later, then install the Board Manager helper from the
LovyanGFX checkout.

```sh
cd examples_for_espidf/bmgr_lcd
python -m pip install esp-bmgr-assist
```

Select a board from the table with `idf.py bmgr -b <board>`. Board Manager sets
the corresponding ESP-IDF target. To build and run on the ESP32-P4-Function-EV-Board,
use the following commands.

```sh
idf.py bmgr -b esp32_p4_function_ev_board
idf.py build flash monitor
```

For an ESP32-P4 rev v3.2, leave `CONFIG_ESP32P4_SELECTS_REV_LESS_V3` disabled.
Board Manager automatically applies the P4 overlay in `components/board_overlays/`.
The overlay skips the unused camera during generation and sets the bootloader
log level to Warning so the bootloader fits before the default partition table.

The LCD shows `LovyanGFX + BMGR`, the resolution and bus type, RGB color bars,
and a square, circle, and triangle inside a white frame. The monitor reports
the resolution, bus type, and number of stripes after the final stripe completes.

## Verification

The example was build-tested with ESP-IDF 5.5.4 and a 6.1 development checkout.
On a physical ESP32-P4-Function-EV-Board with ESP32-P4 rev v3.2, the ESP-IDF
5.5.4 firmware initialized the LCD and backlight and reported all 75 stripes
complete over USB Serial/JTAG. The EK79007 driver starts the DPI stream during
panel initialization. Board Manager may also log `ESP_ERR_NOT_SUPPORTED` for
the optional axis-swap and display on/off operations on this panel.
