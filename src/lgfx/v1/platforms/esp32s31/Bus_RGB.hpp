/*----------------------------------------------------------------------------/
  Lovyan GFX - Graphics library for embedded devices.

Original Source:
  https://github.com/lovyan03/LovyanGFX/

Licence:
  [FreeBSD](https://github.com/lovyan03/LovyanGFX/blob/master/license.txt)

Author:
  [lovyan03](https://twitter.com/lovyan03)

Contributors:
  [ciniml](https://github.com/ciniml)
  [mongonta0716](https://github.com/mongonta0716)
  [tobozo](https://github.com/tobozo)
  [mratseeed](https://github.com/mratseeed)
/----------------------------------------------------------------------------*/
#pragma once

#include <stdint.h>

#if __has_include (<esp_lcd_panel_rgb.h>)
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_rgb.h>
#include <esp_lcd_panel_vendor.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_interface.h>

#include "../../Bus.hpp"
#include "../../panel/Panel_FrameBufferBase.hpp"
#include "../common.hpp"

#if defined ( SOC_PPA_SUPPORTED ) && __has_include (<driver/ppa.h>)
 #include <driver/ppa.h>
 #define LGFX_BUS_RGB_HAS_PPA
#endif

namespace lgfx
{
 inline namespace v1
 {
//----------------------------------------------------------------------------

  /// ESP32-S31 LCD_CAM RGB bus.
  /// The LCD controller, its DMA and the frame buffer are brought up by the
  /// ESP-IDF RGB panel driver; this class only hands LGFX a drawing surface and
  /// converts it to the panel format.
  class Bus_RGB : public IBus
  {
  public:
    struct config_t
    {
      Panel_FrameBufferBase* panel = nullptr;

      // LCD_CAM peripheral number. No need to change (only 0 for ESP32-S31.)
      int8_t port = 0;

      // pixel clock
      uint32_t freq_write = 16000000;

      // 16 = RGB565 (2 bytes/pixel) / 24 = RGB888 (3 bytes/pixel)
      uint8_t data_width = 16;

      // Draw in RGB565 and convert to the panel format with the PPA.
      // Ignored when data_width is 16 (the frame buffer is drawn directly).
      bool use_ppa = true;

      // Non-zero asks the RGB driver for DRAM bounce buffers of this size.
      size_t bounce_buffer_size_px = 0;

      int8_t pin_pclk = -1;
      int8_t pin_vsync = -1;
      int8_t pin_hsync = -1;
      int8_t pin_henable = -1;
      union
      {
        int8_t pin_data[24];
        struct
        {
          int8_t pin_d0;
          int8_t pin_d1;
          int8_t pin_d2;
          int8_t pin_d3;
          int8_t pin_d4;
          int8_t pin_d5;
          int8_t pin_d6;
          int8_t pin_d7;
          int8_t pin_d8;
          int8_t pin_d9;
          int8_t pin_d10;
          int8_t pin_d11;
          int8_t pin_d12;
          int8_t pin_d13;
          int8_t pin_d14;
          int8_t pin_d15;
          int8_t pin_d16;
          int8_t pin_d17;
          int8_t pin_d18;
          int8_t pin_d19;
          int8_t pin_d20;
          int8_t pin_d21;
          int8_t pin_d22;
          int8_t pin_d23;
        };
      };

      int16_t hsync_pulse_width = 0;
      int16_t hsync_back_porch = 0;
      int16_t hsync_front_porch = 0;
      int16_t vsync_pulse_width = 0;
      int16_t vsync_back_porch = 0;
      int16_t vsync_front_porch = 0;
      bool hsync_polarity = 0;
      bool vsync_polarity = 0;
      bool pclk_active_neg = 1;
      bool de_idle_high = 0;
      bool pclk_idle_high = 0;
    };

    const config_t& config(void) const { return _cfg; }
    void config(const config_t& config);

    bus_type_t busType(void) const override { return bus_type_t::bus_unknown; }

    bool init(void) override;
    void release(void) override;

    void beginTransaction(void) override {}
    void endTransaction(void) override {}
    void wait(void) override {}
    bool busy(void) const override { return false; }

    void flush(void) override {}
    bool writeCommand(uint32_t data, uint_fast8_t bit_length) override { return true; }
    void writeData(uint32_t data, uint_fast8_t bit_length) override {}
    void writeDataRepeat(uint32_t data, uint_fast8_t bit_length, uint32_t count) override {}
    void writePixels(pixelcopy_t* param, uint32_t length) override {}
    void writeBytes(const uint8_t* data, uint32_t length, bool dc, bool use_dma) override {}

    void initDMA(void) override {}
    void addDMAQueue(const uint8_t* data, uint32_t length) override {}
    void execDMAQueue(void) override {}
    uint8_t* getDMABuffer(uint32_t length) override;

    void beginRead(void) override {}
    void endRead(void) override {}
    uint32_t readData(uint_fast8_t bit_length) override { return 0; }
    bool readBytes(uint8_t* dst, uint32_t length, bool use_dma) override { return false; }
    void readPixels(void* dst, pixelcopy_t* param, uint32_t length) override {}

    /// Convert a dirty rectangle from the RGB565 drawing surface to the panel
    /// frame buffer (PPA when available, CPU otherwise).
    void flushRegion(uint_fast16_t x, uint_fast16_t y, uint_fast16_t w, uint_fast16_t h);

    bool ppaEnabled(void) const
    {
#ifdef LGFX_BUS_RGB_HAS_PPA
      return _ppa_client != nullptr;
#else
      return false;
#endif
    }

  private:
    config_t _cfg;

    esp_lcd_panel_handle_t _panel_handle = nullptr;

    uint8_t* _scanout_buffer = nullptr;   // frame buffer scanned out by the LCD DMA
    uint8_t* _draw_buffer = nullptr;       // RGB565 surface LGFX draws into
    size_t _scanout_bytes = 0;
    size_t _scanout_alloc_bytes = 0;
    size_t _draw_stride_px = 0;            // draw buffer line stride (4 pixel aligned)
    bool _own_draw_buffer = false;
    bool _own_scanout_buffer = false;

#ifdef LGFX_BUS_RGB_HAS_PPA
    ppa_client_handle_t _ppa_client = nullptr;
#endif

    void flushRegionCPU(uint_fast16_t x, uint_fast16_t y, uint_fast16_t w, uint_fast16_t h);
  };

//----------------------------------------------------------------------------
 }
}
#endif