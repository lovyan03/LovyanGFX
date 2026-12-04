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
#pragma once

#if __has_include(<soc/soc_caps.h>)
#include <soc/soc_caps.h> 
#if SOC_MIPI_DSI_SUPPORTED

#include <esp_lcd_mipi_dsi.h>
#include <esp_ldo_regulator.h>
#include <freertos/semphr.h>

#include "../../panel/Panel_FrameBufferBase.hpp"

#include "Bus_DSI.hpp"

namespace lgfx
{
 inline namespace v1
 {
//----------------------------------------------------------------------------
  struct Bus_DSI;
  struct dpi_refresh_ctx_t;

  struct Panel_DSI : public Panel_FrameBufferBase
  {
  public:

    struct config_detail_t
    {
      void* buffer = nullptr;
      uint32_t buffer_length = 0;

      uint16_t dpi_freq_mhz = 60;
      uint16_t hsync_back_porch = 1;
      uint16_t hsync_pulse_width = 1;
      uint16_t hsync_front_porch = 1;
      uint16_t vsync_back_porch = 1;
      uint16_t vsync_pulse_width = 1;
      uint16_t vsync_front_porch = 1;

      uint8_t fb_num = 1;
    };

    Panel_DSI(void) = default;
    // Deletes the DPI panel and frees its buffers. Keeps them if the delete fails or releaseBus() ran first.
    ~Panel_DSI(void) override;
    Panel_DSI(const Panel_DSI&) = delete;
    Panel_DSI& operator=(const Panel_DSI&) = delete;

    bool init(bool use_reset) override;

    // Releases the bus only. The DPI panel stays and is not deleted later,
    // because deleting it reads the DSI bus that is gone by then.
    void releaseBus(void) override;

    color_depth_t setColorDepth(color_depth_t depth) override;

    const config_detail_t& config_detail(void) const { return _config_detail; }
    void config_detail(const config_detail_t& config_detail) { _config_detail = config_detail; };

    using Panel_FrameBufferBase::getBuffer;
    void* getBuffer(size_t index) const override { return (index < 3) ? _frame_buffers[index] : nullptr; }
    size_t getBufferCount(void) const override
    {
      size_t count = 0;
      while (count < 3 && _frame_buffers[count] != nullptr) { ++count; }
      return count;
    }
    bool setDrawBufferIndex(size_t index) override { return _set_draw_buffer(index); }
    bool setVisibleBufferIndex(size_t index) override;
    size_t getVisibleBufferIndex(void) const override { return (getPanelHandle() != nullptr && getBufferCount() > 0) ? _visible_buffer : static_cast<size_t>(-1); }

    // Underlying esp_lcd DPI panel handle, or nullptr before a successful init().
    // Calling init() again on an initialized panel returns false and keeps the handle and buffers.
    // Choose the scanned buffer only with setVisibleBufferIndex. Driving it through IDF directly desynchronizes that index.
    // Do not register DPI event callbacks on this handle via esp_lcd_dpi_panel_register_event_callbacks() while using
    // setVisibleBufferIndex(): it overwrites the internal callback and makes synchronous waits time out (~100 ms).
    // The handle is owned by this panel: do not delete it. The destructor deletes it and frees the frame buffers.
    // Copies started on this handle from your own buffer (esp_lcd_panel_draw_bitmap with DMA2D) must finish
    // before the panel is destroyed.
    esp_lcd_panel_handle_t getPanelHandle(void) const { return (_lines_buffer != nullptr) ? _disp_panel_handle : nullptr; }

    void setInvert(bool invert) override;
    void setSleep(bool flg_sleep) override;
    void setPowerSave(bool flg_idle) override;

    Bus_DSI* getBusDSI(void) const
    {
      auto b = getBus();
      return (b && b->busType() == bus_type_t::bus_dsi)
           ? static_cast<Bus_DSI*>(b)
           : nullptr;
    }

  protected:

    static constexpr uint8_t CMD_SWRESET = 0x01;
    static constexpr uint8_t CMD_SLPIN   = 0x10;
    static constexpr uint8_t CMD_SLPOUT  = 0x11;
    static constexpr uint8_t CMD_INVOFF  = 0x20;
    static constexpr uint8_t CMD_INVON   = 0x21;
    static constexpr uint8_t CMD_DISPOFF = 0x28;
    static constexpr uint8_t CMD_DISPON  = 0x29;
    static constexpr uint8_t CMD_MADCTL  = 0x36;
    static constexpr uint8_t CMD_IDMOFF  = 0x38;
    static constexpr uint8_t CMD_IDMON   = 0x39;
    static constexpr uint8_t CMD_COLMOD  = 0x3A;

    virtual const uint8_t* getInitParams(size_t listno) const { return nullptr; }
    virtual size_t getInitDelay(size_t listno) const { return 0; }
    virtual size_t getResetDelayBeforeDpi(void) const { return 0; }
    virtual bool initInCommandMode(void) const { return true; }

    bool write_params(uint32_t cmd, const uint8_t* data = nullptr, size_t length = 0);

    bool init_dpi(Bus_DSI* bus);
    bool init_panel(void);
    void release_panel(void);

    config_detail_t _config_detail;

    esp_lcd_panel_handle_t _disp_panel_handle = nullptr;
    void* _frame_buffers[3] = {};
    // Freed only after the DPI panel is deleted. Until then the DPI ISR writes isr_core and Gives sem.
    // A failed register leaves this allocated and _refresh_bound false, so the switch does not run.
    // The ISR is the DMA-done path after it starts scanning cur_fb_index, except IDF
    // without on_frame_buf_complete (5.5.0-5.5.4, 6.0.0-6.0.2) built for P4 rev3+,
    // where the notice is VSYNC and the previous buffer may still be scanned.
    dpi_refresh_ctx_t* _refresh_ctx = nullptr;
    bool _refresh_bound = false;
    // Set by releaseBus() while the DPI panel exists. Never cleared: that panel is never deleted.
    bool _dpi_bus_released = false;
    size_t _visible_buffer = 0;
    uint8_t _visible_waits_left = 0;
  };

//----------------------------------------------------------------------------
 }
}

#endif
#endif
