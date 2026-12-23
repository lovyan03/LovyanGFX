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

#include <stddef.h>

#include "Panel_Device.hpp"
#include "../misc/range.hpp"

namespace lgfx
{
 inline namespace v1
 {
//----------------------------------------------------------------------------

  struct Panel_FrameBufferBase : public Panel_Device
  {
  public:

    bool init(bool use_reset) override;
    void beginTransaction(void) override {}
    void endTransaction(void) override {}
    void setRotation(uint_fast8_t r) override;

    void initDMA(void) override {}
    void waitDMA(void) override {}
    bool dmaBusy(void) override { return false; }
    void waitDisplay(void) override {}
    bool displayBusy(void) override { return false; }
    color_depth_t setColorDepth(color_depth_t depth) override { _write_depth = depth; _read_depth = depth; return depth; }

    void setInvert(bool invert) override { _invert = invert; }
    void setSleep(bool /*flg*/) override {}
    void setPowerSave(bool /*flg*/) override {}

    void display(uint_fast16_t x, uint_fast16_t y, uint_fast16_t w, uint_fast16_t h) override;

    void setWindow(uint_fast16_t xs, uint_fast16_t ys, uint_fast16_t xe, uint_fast16_t ye) override;
    void drawPixelPreclipped(uint_fast16_t x, uint_fast16_t y, uint32_t rawcolor) override;
    void writeFillRectPreclipped(uint_fast16_t x, uint_fast16_t y, uint_fast16_t w, uint_fast16_t h, uint32_t rawcolor) override;
    void writeBlock(uint32_t rawcolor, uint32_t length) override;
    void writeImage(uint_fast16_t x, uint_fast16_t y, uint_fast16_t w, uint_fast16_t h, pixelcopy_t* param, bool use_dma) override;
    void writeImageARGB(uint_fast16_t x, uint_fast16_t y, uint_fast16_t w, uint_fast16_t h, pixelcopy_t* param) override;
    void writePixels(pixelcopy_t* param, uint32_t len, bool use_dma) override;

    uint32_t readCommand(uint_fast16_t, uint_fast8_t, uint_fast8_t) override { return 0; }
    uint32_t readData(uint_fast8_t, uint_fast8_t) override { return 0; }

    void readRect(uint_fast16_t x, uint_fast16_t y, uint_fast16_t w, uint_fast16_t h, void* dst, pixelcopy_t* param) override;
    void copyRect(uint_fast16_t dst_x, uint_fast16_t dst_y, uint_fast16_t w, uint_fast16_t h, uint_fast16_t src_x, uint_fast16_t src_y) override;

    // Raw pointer to the frame buffer that drawing goes into (setDrawBufferIndex, default 0),
    // or nullptr when the panel does not expose its frame buffer.
    virtual void* getBuffer(void) const { return getBuffer(_draw_buffer); }
    // Raw pointer to physical frame buffer `index` (0 .. getBufferCount() - 1), or nullptr
    // when `index` is out of range or no buffer is available (e.g. before a successful init()).
    // Valid from a successful init() until releaseBus() or panel destruction.
    virtual void* getBuffer(size_t index) const { (void)index; return nullptr; }
    // Number of frame buffers available through getBuffer(index); 0 if the panel does not expose them.
    virtual size_t getBufferCount(void) const { return 0; }
    // Select the buffer later drawing writes into. false, and the target is unchanged, when
    // index is out of range or no buffer is available. Does not change which buffer is shown.
    virtual bool setDrawBufferIndex(size_t index) { (void)index; return false; }
    // Select the buffer the panel scans. Returns false in two cases:
    //  1) Shown buffer record unchanged: unsupported panel, before a successful init, index out of
    //     range, switching to another buffer while refresh notice is unbound, or draw_bitmap
    //     failure (in the last two cases, pending wait count may be cleared and the draw buffer
    //     may already be written back).
    //  2) Request accepted and recorded (with any pending range written back before waiting when
    //     index is also the draw buffer), but waiting for the refresh notice timed out (~100 ms):
    //     call again with the same index (with no intervening call for another valid index, even
    //     a failed one) to wait out the remaining notices, then write back any newly pending range
    //     if it is also the draw buffer. When initialized and notice-bound, with no intervening
    //     call for another valid index between setVisibleBufferIndex() and getVisibleBufferIndex(),
    //     a valid getVisibleBufferIndex() (!= static_cast<size_t>(-1)) equal to index distinguishes
    //     this case from (1). If waiting is abandoned, synchronization is lost and it is unknown
    //     when the previous buffer is no longer scanned.
    // Already shown with no wait pending: true (even if refresh notice is unbound), and if it is
    // also the draw buffer, write the pending range back.
    // Not safe from an ISR. A raw write to the draw buffer (getBuffer()) must be passed to
    // display(x, y, w, h) before showing that buffer. A raw write to another buffer must make
    // that buffer the draw buffer first, then call display.
    // Do not call esp_lcd_dpi_panel_register_event_callbacks() on a panel while using
    // setVisibleBufferIndex(): it replaces the callback this wait uses and causes waits to time out.
    // IDF without on_frame_buf_complete (5.5.0-5.5.4, 6.0.0-6.0.2), built for ESP32-P4 rev3+,
    // delivers the notice from VSYNC, so the previous buffer may still be scanned.
    virtual bool setVisibleBufferIndex(size_t index) { (void)index; return false; }
    // Recorded index of the buffer selected for scanning, or static_cast<size_t>(-1) when
    // unsupported or no buffer is available (e.g. before a successful init).
    // Reflects the last index recorded by setVisibleBufferIndex() (0 after init, including single-buffer
    // panels), not a hardware readback of the buffer currently being scanned.
    virtual size_t getVisibleBufferIndex(void) const { return static_cast<size_t>(-1); }

  protected:
    uint8_t** _lines_buffer = nullptr;
    size_t _draw_buffer = 0;
    // Row count and stride captured when _lines_buffer was allocated.
    uint16_t _fb_lines = 0;
    size_t _fb_stride = 0;

    // Point each row of _lines_buffer at fb, using the allocation size above.
    void _assign_lines_buffer(uint8_t* fb);
    // Write the pending range back to the current buffer, then retarget drawing at index.
    bool _set_draw_buffer(size_t index);
    uint16_t _xpos, _ypos;

    range_rect_t _range_mod;

    void _rotate_pixelcopy(uint_fast16_t& x, uint_fast16_t& y, uint_fast16_t& w, uint_fast16_t& h, pixelcopy_t* param, uint32_t& nextx, uint32_t& nexty);
  };

//----------------------------------------------------------------------------
 }
}
