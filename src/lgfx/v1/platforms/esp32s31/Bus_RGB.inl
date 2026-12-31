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
#ifndef LGFX_V1_IMPLEMENTATION
#error "Bus_RGB.inl is part of lgfx_v1.cpp and is not meant to be included on its own"
#endif
#if defined (ESP_PLATFORM)
#include <sdkconfig.h>
#if defined (CONFIG_IDF_TARGET_ESP32S31)
#if __has_include (<esp_lcd_panel_rgb.h>)

#include "Bus_RGB.hpp"

#include <esp_lcd_panel_rgb.h>
#include <esp_cache.h>
#include <esp_log.h>
#include <esp_heap_caps.h>
#include <string.h>

#if __has_include (<esp_private/esp_cache_private.h>)
 #include <esp_private/esp_cache_private.h>
 #define LGFX_HAS_CACHE_ALIGN_QUERY
#endif

#if __has_include (<esp_efuse.h>)
 #include <esp_efuse.h>
 #define LGFX_HAS_EFUSE
#endif

namespace lgfx
{
 inline namespace v1
 {
//----------------------------------------------------------------------------

  void Bus_RGB::config(const config_t& cfg)
  {
    _cfg = cfg;
  }

  bool Bus_RGB::init(void)
  {
    if (_panel_handle) { return true; }
    if (_cfg.panel == nullptr) { return false; }

    const auto width  = _cfg.panel->config().panel_width;
    const auto height = _cfg.panel->config().panel_height;
    if (width == 0 || height == 0) { return false; }
    if (_cfg.data_width != 16 && _cfg.data_width != 24) { return false; }

    const size_t bytes_per_pixel = _cfg.data_width >> 3;
    _scanout_bytes = (size_t)width * height * bytes_per_pixel;
    _draw_stride_px = (width + 3) & ~3u;

    esp_lcd_rgb_panel_config_t panel_config;
    memset(&panel_config, 0, sizeof(panel_config));

    panel_config.clk_src = LCD_CLK_SRC_DEFAULT;
    panel_config.timings.pclk_hz = _cfg.freq_write;
    panel_config.timings.h_res = width;
    panel_config.timings.v_res = height;
    panel_config.timings.hsync_pulse_width = _cfg.hsync_pulse_width;
    panel_config.timings.hsync_back_porch = _cfg.hsync_back_porch;
    panel_config.timings.hsync_front_porch = _cfg.hsync_front_porch;
    panel_config.timings.vsync_pulse_width = _cfg.vsync_pulse_width;
    panel_config.timings.vsync_back_porch = _cfg.vsync_back_porch;
    panel_config.timings.vsync_front_porch = _cfg.vsync_front_porch;
    // LGFX stores the idle polarity, the RGB driver the idle level.
    panel_config.timings.flags.hsync_idle_low = !_cfg.hsync_polarity;
    panel_config.timings.flags.vsync_idle_low = !_cfg.vsync_polarity;
    panel_config.timings.flags.de_idle_high = _cfg.de_idle_high;
    panel_config.timings.flags.pclk_active_neg = _cfg.pclk_active_neg;
    panel_config.timings.flags.pclk_idle_high = _cfg.pclk_idle_high;

    panel_config.data_width = _cfg.data_width;
    panel_config.in_color_format  = (_cfg.data_width == 24) ? LCD_COLOR_FMT_RGB888 : LCD_COLOR_FMT_RGB565;
    panel_config.out_color_format = panel_config.in_color_format;
    panel_config.num_fbs = 1;
    panel_config.bounce_buffer_size_px = _cfg.bounce_buffer_size_px;

    panel_config.hsync_gpio_num = (gpio_num_t)_cfg.pin_hsync;
    panel_config.vsync_gpio_num = (gpio_num_t)_cfg.pin_vsync;
    panel_config.de_gpio_num    = (gpio_num_t)_cfg.pin_henable;
    panel_config.pclk_gpio_num  = (gpio_num_t)_cfg.pin_pclk;
    panel_config.disp_gpio_num  = GPIO_NUM_NC;
    for (size_t i = 0; i < _cfg.data_width; ++i)
    {
      panel_config.data_gpio_nums[i] = (gpio_num_t)_cfg.pin_data[i];
    }

    // The scan-out buffer is allocated here, aligned for both the LCD DMA and
    // the PPA, so a partial PPA blit can target any window of it.
    size_t cache_align = 64;
#if defined ( LGFX_HAS_CACHE_ALIGN_QUERY )
    {
      size_t align = 0;
      if (ESP_OK == esp_cache_get_alignment(MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA, &align) && align > cache_align)
      {
        cache_align = align;
      }
    }
#endif
    const size_t scanout_alloc = (size_t)((_scanout_bytes + cache_align - 1) / cache_align) * cache_align;
    _scanout_alloc_bytes = scanout_alloc;
    uint32_t scanout_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA | MALLOC_CAP_8BIT;
    _scanout_buffer = (uint8_t*)heap_caps_aligned_calloc(cache_align, 1, scanout_alloc, scanout_caps);
    if (_scanout_buffer == nullptr)
    {
      // No PSRAM: fall back to internal RAM (smaller panels only).
      scanout_caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT;
      _scanout_buffer = (uint8_t*)heap_caps_aligned_calloc(cache_align, 1, scanout_alloc, scanout_caps);
    }
    if (_scanout_buffer)
    {
      panel_config.user_fbs[0] = _scanout_buffer;
      panel_config.flags.fb_in_psram = (scanout_caps & MALLOC_CAP_SPIRAM) != 0;
      _own_scanout_buffer = true;
    }
    else
    {
      // Let the driver allocate it; PPA stays disabled if the alignment differs.
      panel_config.flags.fb_in_psram = 1;
    }

    if (ESP_OK != esp_lcd_new_rgb_panel(&panel_config, &_panel_handle))
    {
      _panel_handle = nullptr;
      if (_own_scanout_buffer) { heap_caps_free(_scanout_buffer); _scanout_buffer = nullptr; _own_scanout_buffer = false; }
      ESP_LOGE("Bus_RGB", "esp_lcd_new_rgb_panel failed");
      return false;
    }
    if (ESP_OK != esp_lcd_panel_init(_panel_handle))
    {
      ESP_LOGE("Bus_RGB", "esp_lcd_panel_init failed");
      esp_lcd_panel_del(_panel_handle);
      _panel_handle = nullptr;
      if (_own_scanout_buffer) { heap_caps_free(_scanout_buffer); _scanout_buffer = nullptr; _own_scanout_buffer = false; }
      return false;
    }

    if (_scanout_buffer == nullptr)
    {
      void* fb = nullptr;
      if (ESP_OK != esp_lcd_rgb_panel_get_frame_buffer(_panel_handle, 1, &fb) || fb == nullptr)
      {
        ESP_LOGE("Bus_RGB", "no frame buffer");
        esp_lcd_panel_del(_panel_handle);
        _panel_handle = nullptr;
        return false;
      }
      _scanout_buffer = (uint8_t*)fb;
      _scanout_alloc_bytes = _scanout_bytes;
    }

    if (_cfg.data_width == 16 && _draw_stride_px == width)
    {
      // RGB565 is the drawing format as well: draw straight into the scan-out buffer.
      _draw_buffer = _scanout_buffer;
      _own_draw_buffer = false;
    }
    else
    {
      size_t draw_bytes = (size_t)_draw_stride_px * height * 2;
      _draw_buffer = (uint8_t*)heap_caps_aligned_calloc(cache_align, 1, draw_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
      if (_draw_buffer == nullptr)
      {
        _draw_buffer = (uint8_t*)heap_caps_aligned_calloc(cache_align, 1, draw_bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
      }
      if (_draw_buffer == nullptr)
      {
        ESP_LOGE("Bus_RGB", "no draw buffer");
        esp_lcd_panel_del(_panel_handle);
        _panel_handle = nullptr;
        if (_own_scanout_buffer) { heap_caps_free(_scanout_buffer); _scanout_buffer = nullptr; _own_scanout_buffer = false; }
        return false;
      }
      _own_draw_buffer = true;

#ifdef LGFX_BUS_RGB_HAS_PPA
      bool ppa_ok = _cfg.use_ppa && _own_scanout_buffer;
      // IDF do NOT guarantee that the scan-out buffer from IDF driver is aligned for the PPA.
      // If IDF owns the buffer, PPA must be disabled.
#if defined ( LGFX_HAS_EFUSE )
      // PPA SRM cannot process external memory while flash encryption is on.
      if (ppa_ok && esp_efuse_is_flash_encryption_enabled()) { ppa_ok = false; }
#endif
      if (ppa_ok)
      {
        ppa_client_config_t ppa_config;
        memset(&ppa_config, 0, sizeof(ppa_config));
        ppa_config.oper_type = PPA_OPERATION_SRM;
        ppa_config.max_pending_trans_num = 1;
        if (ESP_OK != ppa_register_client(&ppa_config, &_ppa_client))
        {
          _ppa_client = nullptr;
          ESP_LOGW("Bus_RGB", "PPA unavailable, using CPU conversion");
        }
      }
#endif
    }

    return true;
  }

  uint8_t* Bus_RGB::getDMABuffer(uint32_t length)
  {
    (void)length;
    return _draw_buffer;
  }

  void Bus_RGB::release(void)
  {
#ifdef LGFX_BUS_RGB_HAS_PPA
    if (_ppa_client)
    {
      ppa_unregister_client(_ppa_client);
      _ppa_client = nullptr;
    }
#endif
    if (_panel_handle)
    {
      esp_lcd_panel_del(_panel_handle);
      _panel_handle = nullptr;
    }
    if (_own_draw_buffer && _draw_buffer)
    {
      heap_caps_free(_draw_buffer);
      _own_draw_buffer = false;
    }
    if (_own_scanout_buffer && _scanout_buffer)
    {
      heap_caps_free(_scanout_buffer);
      _own_scanout_buffer = false;
    }
    _draw_buffer = nullptr;
    _scanout_buffer = nullptr;
  }

  void Bus_RGB::flushRegionCPU(uint_fast16_t x, uint_fast16_t y, uint_fast16_t w, uint_fast16_t h)
  {
    if (w == 0 || h == 0) { return; }
    const size_t bytes_per_pixel = _cfg.data_width >> 3;
    const size_t dst_stride = (size_t)_cfg.panel->config().panel_width * bytes_per_pixel;
    const uint8_t* src = _draw_buffer + ((size_t)y * _draw_stride_px + x) * 2;
    uint8_t* dst = _scanout_buffer + (size_t)y * dst_stride + (size_t)x * bytes_per_pixel;
    uint8_t* const dst_begin = dst;
    const size_t src_stride = _draw_stride_px * 2;

    for (uint_fast16_t row = 0; row < h; ++row)
    {
      if (bytes_per_pixel == 3)
      {
        auto s = (const uint16_t*)src;
        for (uint_fast16_t i = 0; i < w; ++i)
        {
          const uint32_t c = s[i];
          const uint32_t r5 = (c >> 11) & 0x1F;
          const uint32_t g6 = (c >>  5) & 0x3F;
          const uint32_t b5 =  c        & 0x1F;
          dst[i * 3 + 0] = (b5 << 3) | (b5 >> 2);
          dst[i * 3 + 1] = (g6 << 2) | (g6 >> 4);
          dst[i * 3 + 2] = (r5 << 3) | (r5 >> 2);
        }
      }
      else
      {
        memcpy(dst, src, (size_t)w * 2);
      }
      src += src_stride;
      dst += dst_stride;
    }

    if (esp_ptr_external_ram(dst_begin))
    {
      const size_t written_span = (size_t)(h - 1) * dst_stride + (size_t)w * bytes_per_pixel;
      esp_cache_msync(dst_begin, written_span,
                      ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_TYPE_DATA | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
    }
  }

  void Bus_RGB::flushRegion(uint_fast16_t x, uint_fast16_t y, uint_fast16_t w, uint_fast16_t h)
  {
    if (_draw_buffer == nullptr || _scanout_buffer == nullptr || _draw_buffer == _scanout_buffer) { return; }

    const uint_fast16_t panel_w = _cfg.panel->config().panel_width;
    const uint_fast16_t panel_h = _cfg.panel->config().panel_height;
    if (x >= panel_w || y >= panel_h) { return; }
    if (w > panel_w - x) { w = panel_w - x; }
    if (h > panel_h - y) { h = panel_h - y; }
    if (w == 0 || h == 0) { return; }

#ifdef LGFX_BUS_RGB_HAS_PPA
    if (_ppa_client)
    {
      ppa_srm_oper_config_t oper;
      memset(&oper, 0, sizeof(oper));
      oper.in.buffer = _draw_buffer;
      oper.in.pic_w = _draw_stride_px;
      oper.in.pic_h = panel_h;
      oper.in.block_w = w;
      oper.in.block_h = h;
      oper.in.block_offset_x = x;
      oper.in.block_offset_y = y;
      oper.in.srm_cm = PPA_SRM_COLOR_MODE_RGB565;

      oper.out.buffer = _scanout_buffer;
      oper.out.buffer_size = _scanout_alloc_bytes;
      oper.out.pic_w = panel_w;
      oper.out.pic_h = panel_h;
      oper.out.block_offset_x = x;
      oper.out.block_offset_y = y;
      oper.out.srm_cm = (_cfg.data_width == 24) ? PPA_SRM_COLOR_MODE_RGB888 : PPA_SRM_COLOR_MODE_RGB565;

      oper.rotation_angle = PPA_SRM_ROTATION_ANGLE_0;
      oper.scale_x = 1.0f;
      oper.scale_y = 1.0f;
      oper.mode = PPA_TRANS_MODE_BLOCKING;

      if (ESP_OK == ppa_do_scale_rotate_mirror(_ppa_client, &oper))
      {
        return;
      }
    }
#endif
    flushRegionCPU(x, y, w, h);
  }

//----------------------------------------------------------------------------
 }
}

#endif
#endif
#endif
