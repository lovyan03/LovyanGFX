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
#include <type_traits>
#include <esp_attr.h>
#include <esp_heap_caps.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_io.h>
#include <freertos/idf_additions.h>
#if __has_include(<esp_idf_version.h>)
 #include <esp_idf_version.h>
#endif

namespace lgfx
{
 inline namespace v1
 {
//----------------------------------------------------------------------------

  // esp_lcd renamed on_refresh_done to on_frame_buf_complete (backported 5.5.5, 6.0.3, 6.1).
  // Detect by member presence. Panel_LT8912B.inl (same translation unit) uses these too.
  template <typename T, typename = void>
  struct has_on_frame_buf_complete : std::false_type {};
  template <typename T>
  struct has_on_frame_buf_complete<T, decltype(void(&T::on_frame_buf_complete))> : std::true_type {};

  template <typename T, typename Fn>
  static void assign_refresh_done_callback(T& callbacks, Fn fn, std::true_type) { callbacks.on_frame_buf_complete = fn; }
  template <typename T, typename Fn>
  static void assign_refresh_done_callback(T& callbacks, Fn fn, std::false_type) { callbacks.on_refresh_done = fn; }

  // Internal RAM. Free only after the DPI interrupt is gone. Until then a late ISR writes isr_core and Gives sem.
  struct dpi_refresh_ctx_t {
    SemaphoreHandle_t sem;
    volatile int8_t isr_core; // -1 until the first ISR
  };

  // user_ctx is that block, not the panel. The ISR does not touch the panel.
  static bool IRAM_ATTR dpi_on_refresh_done(esp_lcd_panel_handle_t, esp_lcd_dpi_panel_event_data_t*, void* user_ctx)
  {
    auto ctx = static_cast<dpi_refresh_ctx_t*>(user_ctx);
    if (!ctx || !ctx->sem) {
      return false;
    }
    ctx->isr_core = static_cast<int8_t>(xPortGetCoreID());
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(ctx->sem, &woken);
    return woken == pdTRUE;
  }

  // A failed register keeps the block and leaves bound false, so the switch does not run.
  // Re-init reuses the block. Free only when the semaphore was never created.
  static void dpi_bind_refresh(esp_lcd_panel_handle_t handle, dpi_refresh_ctx_t*& ctx, bool& bound)
  {
    bound = false;
    if (!ctx) {
      auto mem = static_cast<dpi_refresh_ctx_t*>(heap_caps_malloc(sizeof(dpi_refresh_ctx_t), MALLOC_CAP_INTERNAL));
      if (!mem) {
        return;
      }
      mem->sem = xSemaphoreCreateBinary();
      mem->isr_core = -1;
      if (!mem->sem) {
        heap_caps_free(mem);
        return;
      }
      ctx = mem;
    }
    if (!handle || !ctx->sem) {
      return;
    }
    ctx->isr_core = -1;
    esp_lcd_dpi_panel_event_callbacks_t callbacks = {};
    assign_refresh_done_callback(callbacks, dpi_on_refresh_done, has_on_frame_buf_complete<esp_lcd_dpi_panel_event_callbacks_t>{});
    if (esp_lcd_dpi_panel_register_event_callbacks(handle, &callbacks, ctx) == ESP_OK) {
      bound = true;
    }
  }

  // Delete a DPI panel. The delete result alone decides; on failure the panel and its interrupt remain.
  // IDF 6.x refuses the delete while DMA2D is enabled, so disable it first. Its result is not checked:
  // it fails when DMA2D was never enabled, and the delete then goes on.
  // A copy still pending from the public handle is the caller's to finish first: IDF 6.1 then fails
  // both calls and the panel stays, but IDF 6.0 frees the copy and deletes the panel anyway.
  static bool dpi_delete_panel(esp_lcd_panel_handle_t handle)
  {
  #if defined (ESP_IDF_VERSION_VAL) && (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0))
    (void)esp_lcd_dpi_panel_disable_dma2d(handle);
  #endif
    return esp_lcd_panel_del(handle) == ESP_OK;
  }

  // Only after the DPI panel is deleted: its ISR uses the block until then.
  static void dpi_free_refresh(dpi_refresh_ctx_t*& ctx)
  {
    if (ctx) {
      if (ctx->sem) {
        vSemaphoreDelete(ctx->sem);
      }
      heap_caps_free(ctx);
      ctx = nullptr;
    }
  }

  // One wait only when this task is pinned to the core the ISR last ran on.
  // Unpinned, not yet recorded, or another core: the first notice can still be the previous scan.
  static int dpi_notice_count(const dpi_refresh_ctx_t* ctx)
  {
    if (ctx == nullptr || ctx->isr_core < 0) {
      return 2;
    }
    const BaseType_t core = xTaskGetCoreID(nullptr);
    if (core == tskNO_AFFINITY || static_cast<int8_t>(core) != ctx->isr_core) {
      return 2;
    }
    return 1;
  }

  // `count` takes share one 100 ms budget. On timeout, left is how many notices are still due.
  static bool dpi_take_notices(SemaphoreHandle_t sem, int count, uint8_t& left)
  {
    const TickType_t start = xTaskGetTickCount();
    const TickType_t budget = pdMS_TO_TICKS(100);
    for (int i = 0; i < count; ++i) {
      const TickType_t elapsed = xTaskGetTickCount() - start;
      const TickType_t remain = (elapsed >= budget) ? 0 : (budget - elapsed);
      if (xSemaphoreTake(sem, remain) != pdTRUE) {
        left = static_cast<uint8_t>(count - i);
        return false;
      }
    }
    left = 0;
    return true;
  }

  // Non-virtual write-back: Panel_LT8912B::display also submits the scanned buffer.
  static bool dpi_set_visible_buffer(Panel_FrameBufferBase& panel, size_t& visible, size_t index,
                                      bool index_is_draw, esp_lcd_panel_handle_t handle,
                                      dpi_refresh_ctx_t* ctx, bool bound, uint8_t& waits_left)
  {
    if (panel.getBufferCount() == 0 || handle == nullptr || index >= panel.getBufferCount()) {
      return false;
    }
    void* fb = panel.getBuffer(index);
    if (fb == nullptr) {
      return false;
    }
    SemaphoreHandle_t sem = (bound && ctx) ? ctx->sem : nullptr;
    // Timeout left notices for this index. Do not draw again. Flush only after they arrive.
    if (waits_left > 0 && index == visible) {
      if (sem == nullptr || !dpi_take_notices(sem, waits_left, waits_left)) {
        return false;
      }
      if (index_is_draw) {
        panel.Panel_FrameBufferBase::display(0, 0, 0, 0);
      }
      return true;
    }
    waits_left = 0;
    if (index_is_draw) {
      panel.Panel_FrameBufferBase::display(0, 0, 0, 0);
    }
    if (index == visible) {
      return true;
    }
    if (sem == nullptr) {
      return false;
    }
    const auto& cfg = panel.config();
    if (esp_lcd_panel_draw_bitmap(handle, 0, 0, cfg.panel_width, cfg.panel_height, fb) != ESP_OK) {
      return false;
    }
    // Drain after draw_bitmap. Its cache write-back takes a few ms, and a DMA-done
    // IRQ in that window signals the old scan. Taking earlier returns while that scan runs.
    (void)xSemaphoreTake(sem, 0);
    const int waits = dpi_notice_count(ctx);
    if (!dpi_take_notices(sem, waits, waits_left)) {
      visible = index;
      return false;
    }
    visible = index;
    return true;
  }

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

  Panel_DSI::~Panel_DSI(void)
  {
    release_panel();
  }

  void Panel_DSI::releaseBus(void)
  {
    if (_disp_panel_handle != nullptr) {
      _dpi_bus_released = true;
    }
    Panel_FrameBufferBase::releaseBus();
  }

  // Keeps the DPI panel and what its interrupt uses when it cannot be stopped safely or deleted.
  // Uses the bus and the light, so both must outlive the panel: declare the panel after them.
  void Panel_DSI::release_panel(void)
  {
    // Aliases into the DPI panel's memory. Not usable after this, deleted or not.
    for (auto& fb : _frame_buffers) {
      fb = nullptr;
    }
    _config_detail.buffer = nullptr;
    if (_disp_panel_handle != nullptr) {
      bool lcd_off = false;
      if (!_dpi_bus_released) {
        // Turn the LCD off before its video stream stops. Removing the DPI clock from a panel that is
        // still displaying leaves the liquid crystal undriven (seen as a fading, burn-in-like image).
        if (_light) {
          _light->setBrightness(0);
        }
        lcd_off = write_params(CMD_DISPOFF);
        vTaskDelay(pdMS_TO_TICKS(20));
        lcd_off = write_params(CMD_SLPIN) && lcd_off;
        vTaskDelay(pdMS_TO_TICKS(120)); // ILI9881C: 120 ms to enter Sleep In after SLPIN
      }
      // If a command could not be sent, keep the video stream running rather than stop it.
      // A sent command is not read back: this assumes the panel accepts standard DCS commands here.
      if (!lcd_off || !dpi_delete_panel(_disp_panel_handle)) {
        // The line table is ours only, not used by the interrupt.
        if (_lines_buffer != nullptr) {
          heap_free(_lines_buffer);
          _lines_buffer = nullptr;
        }
        return;
      }
      _disp_panel_handle = nullptr;
    }
    dpi_free_refresh(_refresh_ctx);
    _refresh_bound = false;
    if (_lines_buffer != nullptr) {
      heap_free(_lines_buffer);
      _lines_buffer = nullptr;
    }
  }

  bool Panel_DSI::init(bool use_reset)
  {
    // A DPI panel left by a failed delete still holds its interrupt. Do not create another.
    if (_lines_buffer != nullptr || _disp_panel_handle != nullptr) return false;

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
    if (ptr == nullptr) {
      release_panel();
      return false;
    }


//--------------------------------------------------------------------------------
    const auto height = _cfg.panel_height;
// printf ("panel_width  : %d \n", _cfg.panel_width );
// printf ("panel_height : %d \n", _cfg.panel_height);
    size_t la_size = height * sizeof(void*);
    uint8_t** lineArray = (uint8_t**)heap_alloc_dma(la_size);

// printf ("lineArray ptr : %08x \n", (uintptr_t)lineArray);
    if ( nullptr == lineArray ) {
      release_panel();
      return false;
    }
    memset(lineArray, 0, la_size);

    _lines_buffer = lineArray;
    _draw_buffer = 0;
    _visible_buffer = 0;
    _visible_waits_left = 0;
    _fb_lines = static_cast<uint16_t>(_cfg.panel_height);
    _fb_stride = ((_cfg.panel_width * _write_bits >> 3) + 3) & ~3;
    _assign_lines_buffer(ptr);
    if (getBufferCount() >= 2) {
      dpi_bind_refresh(_disp_panel_handle, _refresh_ctx, _refresh_bound);
    }

    return true;
  }

  bool Panel_DSI::setVisibleBufferIndex(size_t index)
  {
    return dpi_set_visible_buffer(*this, _visible_buffer, index, index == _draw_buffer,
                                  getPanelHandle(), _refresh_ctx, _refresh_bound,
                                  _visible_waits_left);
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
