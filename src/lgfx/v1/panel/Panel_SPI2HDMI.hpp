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

#include "Panel_LCD.hpp"

namespace lgfx
{
 inline namespace v1
 {
//----------------------------------------------------------------------------

  /// Sipeed SPI2HDMI : an FPGA module that behaves like an ILI9341 SPI LCD and outputs HDMI.
  /// https://wiki.sipeed.com/spi2hdmi
  /// The module keeps the picture in its own frame buffer. The canvas is the output size divided
  /// by an integer zoom: 640x480@60 -> 640x480 / 320x240 / 160x120 / 80x60 / 40x30,
  ///                     1280x720@30 -> 640x360 / 320x180 / 160x90 / 80x45.
  /// 4-wire SPI (Bus_SPI), mode 0, tested at 40MHz. Rotation, mirroring and readback are not available.
  struct Panel_SPI2HDMI : public Panel_LCD
  {
    enum video_mode_t : uint8_t
    { mode_640x480_60  = 0
    , mode_1280x720_30 = 1
    };

    Panel_SPI2HDMI(void)
    {
      _cfg.readable = false;
      _cfg.offset_rotation = 0;
      _cfg.rgb_order = true;              // MADCTL bit 3 makes the module swap red and blue; keep it clear
      setVideoMode(mode_640x480_60, 2);   // 320x240
    }

    /// Select the HDMI mode and the zoom (1,2,4,8,16 ; 720p: 2,4,8,16).
    /// Before init(): only stores the setting.
    /// After init(): also sends it to the module; call the device's setRotation(0) afterwards so that
    ///               width() / height() and the clip rectangle follow the new canvas.
    bool setVideoMode(video_mode_t mode, uint8_t zoom)
    {
      uint8_t shift = 0;
      while (shift < 5 && (1u << shift) != zoom) { ++shift; }
      if (shift > 4 || (mode == mode_1280x720_30 && shift == 0)) { return false; }

      _video_mode = mode;
      _zoom_shift = shift;
      _cfg.memory_width  = _cfg.panel_width  = (mode == mode_1280x720_30 ? 1280 : 640) >> shift;
      _cfg.memory_height = _cfg.panel_height = (mode == mode_1280x720_30 ?  720 : 480) >> shift;
      _cfg.offset_x = 0;
      _cfg.offset_y = 0;

      if (_initialized)
      {
        startWrite();
        command_list(build_mode_commands());
        endWrite();
        Panel_LCD::setRotation(0);
      }
      return true;
    }

    video_mode_t getVideoMode(void) const { return _video_mode; }
    uint8_t getZoom(void) const { return (uint8_t)(1u << _zoom_shift); }

    bool init(bool use_reset) override
    {
      _cfg.readable = false;
      _initialized = Panel_LCD::init(use_reset);
      return _initialized;
    }

    /// The module has no rotation: every value is treated as 0.
    void setRotation(uint_fast8_t) override { Panel_LCD::setRotation(0); }

    void setSleep(bool) override {}
    void setPowerSave(bool) override {}

    // Override to throttle narrow fills that would overflow the 512-byte
    // SPI receive FIFO.  Each row that falls in a different 128-byte
    // HyperRAM block stalls the FIFO consumer for ~1-8 us while the SPI
    // master keeps pushing.  Within one CS transaction (startWrite /
    // endWrite), a FIFO overflow sets a hardware discard flag that drops
    // ALL remaining bytes -- destroying every subsequent draw in the batch.
    // The delay after a narrow fill lets the pending flushes drain.
    void writeFillRectPreclipped(uint_fast16_t x, uint_fast16_t y, uint_fast16_t w, uint_fast16_t h, uint32_t rawcolor) override
    {
      static constexpr uint_fast16_t CHUNK = 128;
      uint32_t row_bytes = w * 2u;
      if (row_bytes < 64 && h > CHUNK)
      {
        // Break narrow fills into chunks so the 512-byte FIFO never
        // overflows.  setWindow covers the full rect; writeDataRepeat
        // continues the RAMWR pixel stream.
        uint_fast16_t xe = x + w - 1;
        uint_fast16_t ye = y + h - 1;
        setWindow(x, y, xe, ye);
        uint_fast16_t remaining = h;
        while (remaining > 0)
        {
          uint_fast16_t chunk = (remaining > CHUNK) ? CHUNK : remaining;
          _bus->writeDataRepeat(rawcolor, _write_bits, (uint32_t)chunk * w);
          remaining -= chunk;
          if (remaining > 0) { _s2h_narrow_throttle(w, chunk); }
        }
        _s2h_narrow_throttle(w, (h > CHUNK) ? (uint_fast16_t)CHUNK : h);
      }
      else
      {
        Panel_LCD::writeFillRectPreclipped(x, y, w, h, rawcolor);
        _s2h_narrow_throttle(w, h);
      }
    }

  protected:

    static constexpr uint8_t CMD_SCALESET = 0x88;   // zoom, counted from the mode's smallest
    static constexpr uint8_t CMD_MODESET  = 0x8B;   // 0: 640x480@60, 1: 1280x720@30
    static constexpr uint8_t CMD_ERASE    = 0x8C;   // 1: blank the whole frame buffer

    video_mode_t _video_mode = mode_640x480_60;
    uint8_t _zoom_shift = 1;
    bool _initialized = false;
    mutable uint8_t _mode_commands[16];

    uint8_t getMadCtl(uint8_t) const override { return MAD_RGB; }

    void _s2h_narrow_throttle(uint_fast16_t w, uint_fast16_t h) const
    {
      uint32_t row_bytes = w * 2u; // RGB565, the only supported depth
      if (row_bytes >= 64 || h <= 1) { return; }
      // flush cost per row ~1.2-8 us; use 3 as a safe middle ground
      uint32_t drain_us = h * 3u;
      uint32_t spi_us   = (row_bytes * h) / 4u; // ~4 MB/s effective
      if (drain_us > spi_us) { delayMicroseconds(drain_us - spi_us); }
    }

    /// The module only takes RGB565 here: COLMOD 0x66 is ignored, so 24-bit data would be read as 565.
    void setColorDepth_impl(color_depth_t) override { _write_depth = rgb565_2Byte; _read_depth = rgb565_2Byte; }

    const uint8_t* build_mode_commands(void) const
    {
      uint8_t* p = _mode_commands;
      *p++ = CMD_MODESET;  *p++ = 1 + CMD_INIT_DELAY; *p++ = _video_mode; *p++ = 50;   // the video clock re-locks
      *p++ = CMD_SCALESET; *p++ = 1; *p++ = (uint8_t)(_video_mode == mode_1280x720_30 ? _zoom_shift - 1 : _zoom_shift);
      *p++ = CMD_ERASE;    *p++ = 1 + CMD_INIT_DELAY; *p++ = 1; *p++ = 32;            // blank the frame buffer (two frames)
      *p++ = CMD_DISPON;   *p++ = 0;
      *p++ = 0xFF; *p++ = 0xFF; // end
      return _mode_commands;
    }

    const uint8_t* getInitCommands(uint8_t listno) const override
    {
      static constexpr uint8_t list0[] =
      {
          CMD_SWRESET, 0+CMD_INIT_DELAY, 5,
          0xFF,0xFF, // end
      };
      switch (listno)
      {
      case 0: return list0;
      case 1: return build_mode_commands();
      default: return nullptr;
      }
    }
  };

//----------------------------------------------------------------------------
 }
}
