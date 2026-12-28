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
#error "Panel_RGB.inl is part of lgfx_v1.cpp and is not meant to be included on its own"
#endif
#if defined (ESP_PLATFORM)
#include <sdkconfig.h>
#if defined (CONFIG_IDF_TARGET_ESP32S31)

#include "Panel_RGB.hpp"
#include "../../Bus.hpp"
#include "../common.hpp"
#include "Bus_RGB.hpp"

#include <soc/gpio_reg.h>
#include <soc/gpio_periph.h>

namespace lgfx
{
 inline namespace v1
 {
//----------------------------------------------------------------------------

  Panel_RGB::Panel_RGB(void)
  {
    // The ESP32-S31 RGB DMA scans the frame buffer as native RGB565. LGFX's
    // rgb565_2Byte type is byte-swapped for SPI panels, so using it here would
    // swap every color once more on the way into the frame buffer.
    _write_depth = color_depth_t::rgb565_nonswapped;
    _read_depth = color_depth_t::rgb565_nonswapped;
  }

  Panel_RGB::~Panel_RGB(void)
  {
    if (_lines_buffer)
    {
      heap_free(_lines_buffer);
      _lines_buffer = nullptr;
    }
  }

  bool Panel_RGB::init(bool use_reset)
  {
    if (!Panel_FrameBufferBase::init(use_reset)) { return false; }

    auto h = _cfg.panel_height;

    auto frame_buffer_ = _bus->getDMABuffer(0);
    size_t lineArray_size = h * sizeof(void*);
    uint8_t** lineArray = (uint8_t**)heap_alloc_dma(lineArray_size);

    if (lineArray)
    {
      // Re-init after releaseBus() replaces the frame buffer, so the previous line array is dead.
      if (_lines_buffer) { heap_free(_lines_buffer); }
      _lines_buffer = lineArray;
      memset(lineArray, 0, lineArray_size);

      uint8_t bits = _write_bits;
      int w = (_cfg.panel_width + 3) & ~3;
      if (frame_buffer_) {
        auto fb = frame_buffer_;
        for (int i = 0; i < h; ++i) {
          lineArray[i] = fb;
          fb += w * bits >> 3;
        }

        int32_t pin_cs = _config_detail.pin_cs;
        if (pin_cs >= 0) {
          lgfx::gpio_hi(pin_cs);
          lgfx::pinMode(pin_cs, pin_mode_t::output);
        }

        return true;
      }
      heap_free(lineArray);
      _lines_buffer = nullptr;
    }

    return false;
  }

  static void _write_swspi(uint32_t data, uint8_t bits, uint8_t pin_sclk, uint8_t pin_mosi)
  {
    uint_fast8_t mask = 1 << (bits - 1);
    do
    {
      gpio_lo(pin_sclk);
      if (data & mask) { gpio_hi(pin_mosi); } else { gpio_lo(pin_mosi); }
      gpio_hi(pin_sclk);
    } while (mask >>= 1);
  }

  void Panel_RGB::writeCommand(uint32_t data, uint_fast8_t len)
  {
    do
    {
      _write_swspi(data & 0xFF, 9, _config_detail.pin_sclk, _config_detail.pin_mosi);
      data >>= 8;
    } while (--len);
  }

  void Panel_RGB::writeData(uint32_t data, uint_fast8_t len)
  {
    do
    {
      _write_swspi(data | 0x100, 9, _config_detail.pin_sclk, _config_detail.pin_mosi);
      data >>= 8;
    } while (--len);
  }

  void Panel_RGB::display(uint_fast16_t x, uint_fast16_t y, uint_fast16_t w, uint_fast16_t h)
  {
    if (0 < w && 0 < h)
    {
      uint_fast8_t r = _internal_rotation;
      if (r)
      {
        if ((1u << r) & 0b10010110) { y = _height - (y + h); }
        if (r & 2)                  { x = _width  - (x + w); }
        if (r & 1) { std::swap(x, y); std::swap(w, h); }
      }
      if (x < _range_mod.left)             { _range_mod.left   = x; }
      if (x + w - 1 > _range_mod.right)    { _range_mod.right  = x + w - 1; }
      if (y < _range_mod.top)              { _range_mod.top    = y; }
      if (y + h - 1 > _range_mod.bottom)   { _range_mod.bottom = y + h - 1; }
    }
    if (_range_mod.empty()) { return; }

    const int_fast16_t left   = _range_mod.left;
    const int_fast16_t top    = _range_mod.top;
    const int_fast16_t right  = _range_mod.right;
    const int_fast16_t bottom = _range_mod.bottom;

    // Write back the dirty rows and reset the bookkeeping.
    Panel_FrameBufferBase::display(0, 0, 0, 0);

    if (auto bus = static_cast<Bus_RGB*>(_bus))
    {
      bus->flushRegion(left, top, right - left + 1, bottom - top + 1);
    }
  }

//----------------------------------------------------------------------------
 }
}
#endif
#endif
