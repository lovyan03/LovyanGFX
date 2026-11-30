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
/----------------------------------------------------------------------------*/

#ifndef LGFX_V1_IMPLEMENTATION
#error "Panel_DSI.inl is part of lgfx_v1.cpp and is not meant to be included on its own"
#endif
#include "Panel_DSI.hpp"

#if SOC_MIPI_DSI_SUPPORTED

#include "../common.hpp"

#include <algorithm>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_io.h>
#if __has_include(<esp_idf_version.h>)
 #include <esp_idf_version.h>
#endif

namespace lgfx
{
 inline namespace v1
 {
//----------------------------------------------------------------------------
  bool Panel_DSI::init_panel(void)
  {
    auto bus = getBusDSI();
    if (bus == nullptr) { return false; }

    const bool init_in_command_mode = initInCommandMode();
    if (!init_in_command_mode
     && ESP_OK != esp_lcd_panel_init(_disp_panel_handle)) {
      return false;
    }

    uint8_t madctl_val = 0;
    if (_cfg.rgb_order == false) {
      madctl_val = 1<<3; //LCD_CMD_BGR_BIT;
    }

    uint8_t colmod_val = 0x55;
    if (_write_bits >= 24) {
      colmod_val = 0x77;
    }

    const uint8_t* params;
    for (size_t i = 0; nullptr != (params = getInitParams(i)); ++i)
    {
      size_t len;
      while (0 != (len = params[0])) {
// printf("cmd: %02x, len: %d\n", params[1], len);
        bus->writeParams(params[1], &params[2], len - 1);
        params += len + 1;
      }
      vTaskDelay(pdMS_TO_TICKS(getInitDelay(i)));
    }

    if (init_in_command_mode) {
      bus->writeParams(CMD_MADCTL, &(madctl_val), 1);
      bus->writeParams(CMD_COLMOD, &(colmod_val), 1);
      return (ESP_OK == esp_lcd_panel_init(_disp_panel_handle));
    }
    return true;
  }


  bool Panel_DSI::init_dpi(Bus_DSI* bus)
  {
    esp_lcd_dsi_bus_handle_t mipi_dsi_bus = bus->getMipiDsiBus();

    esp_lcd_dpi_panel_config_t dpi_config;
    memset(&dpi_config, 0, sizeof(dpi_config));
    dpi_config.virtual_channel = 0;
    dpi_config.dpi_clk_src = MIPI_DSI_DPI_CLK_SRC_DEFAULT;
    dpi_config.dpi_clock_freq_mhz = _config_detail.dpi_freq_mhz;
  #if defined (ESP_IDF_VERSION_VAL) && (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0))
    dpi_config.in_color_format = LCD_COLOR_FMT_RGB565;
    dpi_config.out_color_format = LCD_COLOR_FMT_RGB565;
  #else
    dpi_config.pixel_format = LCD_COLOR_PIXEL_FORMAT_RGB565;
  #endif
    dpi_config.num_fbs = _config_detail.fb_num;
    dpi_config.video_timing.h_size = _cfg.panel_width;
    dpi_config.video_timing.v_size = _cfg.panel_height;
    dpi_config.video_timing.hsync_back_porch  = _config_detail.hsync_back_porch;
    dpi_config.video_timing.hsync_pulse_width = _config_detail.hsync_pulse_width;
    dpi_config.video_timing.hsync_front_porch = _config_detail.hsync_front_porch;
    dpi_config.video_timing.vsync_back_porch  = _config_detail.vsync_back_porch;
    dpi_config.video_timing.vsync_pulse_width = _config_detail.vsync_pulse_width;
    dpi_config.video_timing.vsync_front_porch = _config_detail.vsync_front_porch;
  #if !defined (ESP_IDF_VERSION_VAL) || (ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(6, 0, 0))
    dpi_config.flags.use_dma2d = true;
  #endif
    auto ret = esp_lcd_new_panel_dpi(mipi_dsi_bus, &dpi_config, &_disp_panel_handle);
  #if defined (ESP_IDF_VERSION_VAL) && (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0))
    if (ret == ESP_OK)
    {
      (void)esp_lcd_dpi_panel_enable_dma2d(_disp_panel_handle);
    }
  #endif
    return ret == ESP_OK;
  }

  color_depth_t Panel_DSI::setColorDepth(color_depth_t depth)
  {
    _write_depth = color_depth_t::rgb565_nonswapped;
    _read_depth = color_depth_t::rgb565_nonswapped;
    return color_depth_t::rgb565_nonswapped;
  }

  bool Panel_DSI::init(bool use_reset)
  {
    if (_lines_buffer != nullptr) return false;

    if (!Panel_FrameBufferBase::init(use_reset))
    {
      return false;
    }

    auto bus = getBusDSI();
    if (bus == nullptr) { return false; }
    const size_t reset_delay = getResetDelayBeforeDpi();
    if (reset_delay
     && (!bus->writeParams(CMD_SWRESET, nullptr, 0))) {
      return false;
    }
    if (reset_delay) {
      vTaskDelay(pdMS_TO_TICKS(reset_delay));
    }

    _config_detail.fb_num = std::max<uint8_t>(1, std::min<uint8_t>(_config_detail.fb_num, 3));
    for (auto& fb : _frame_buffers) {
      fb = nullptr;
    }
    _config_detail.buffer = nullptr;

    if (init_dpi(bus) && init_panel())
    {
      // In ESP-IDF 5.x, esp_lcd_dpi_panel_get_frame_buffer reads one extra va_arg past the last output pointer (not read in 6.x).
      esp_err_t ret;
      switch (_config_detail.fb_num) {
      case 1:
        ret = esp_lcd_dpi_panel_get_frame_buffer(_disp_panel_handle, 1, &_frame_buffers[0],
                                                 static_cast<void**>(nullptr));
        break;
      case 2:
        ret = esp_lcd_dpi_panel_get_frame_buffer(_disp_panel_handle, 2, &_frame_buffers[0], &_frame_buffers[1],
                                                 static_cast<void**>(nullptr));
        break;
      default:
        ret = esp_lcd_dpi_panel_get_frame_buffer(_disp_panel_handle, 3, &_frame_buffers[0], &_frame_buffers[1],
                                                 &_frame_buffers[2], static_cast<void**>(nullptr));
        break;
      }
      bool ok = (ret == ESP_OK);
      for (uint8_t i = 0; i < _config_detail.fb_num; ++i) {
        if (_frame_buffers[i] == nullptr) {
          ok = false;
        }
      }
      if (ok) {
        _config_detail.buffer = _frame_buffers[0];
      } else {
        for (auto& fb : _frame_buffers) {
          fb = nullptr;
        }
      }
    }

    auto ptr = (uint8_t*)_config_detail.buffer;
// printf ("ptr : %08x \n", (uintptr_t)ptr);
    if (ptr == nullptr) { return false; }


//--------------------------------------------------------------------------------
    const auto height = _cfg.panel_height;
// printf ("panel_width  : %d \n", _cfg.panel_width );
// printf ("panel_height : %d \n", _cfg.panel_height);
    size_t la_size = height * sizeof(void*);
    uint8_t** lineArray = (uint8_t**)heap_alloc_dma(la_size);

// printf ("lineArray ptr : %08x \n", (uintptr_t)lineArray);
    if ( nullptr == lineArray ) {
      for (auto& fb : _frame_buffers) {
        fb = nullptr;
      }
      _config_detail.buffer = nullptr;
      return false;
    }
    memset(lineArray, 0, la_size);

    const size_t line_length = ((_cfg.panel_width * _write_bits >> 3) + 3) & ~3;

    _lines_buffer = lineArray;

    for (int y = 0; y < height; y ++)
    {
      lineArray[y] = ptr;
      ptr = ptr + line_length;
    }

    return true;
  }

//----------------------------------------------------------------------------

  bool Panel_DSI::write_params(uint32_t cmd, const uint8_t* data, size_t length)
  {
    bool res = false;
    auto b = getBusDSI();
    if (b) {
      startWrite();
      res = b->writeParams(cmd, data, length);
      b->flush();
      endWrite();
    }
    return res;
  }

  void Panel_DSI::setInvert(bool invert)
  {
    _invert = invert;
    write_params((invert ^ _cfg.invert) ? CMD_INVON : CMD_INVOFF);
  }

  void Panel_DSI::setSleep(bool flg_sleep)
  {
    write_params(flg_sleep ? CMD_SLPIN : CMD_SLPOUT);
  }

  void Panel_DSI::setPowerSave(bool flg_idle)
  {
    write_params(flg_idle ? CMD_IDMON : CMD_IDMOFF);
  }

//----------------------------------------------------------------------------
}
}

#endif
