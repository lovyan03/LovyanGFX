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
#error "Touch_ST7123.inl is part of lgfx_v1.cpp and is not meant to be included on its own"
#endif
#include "Touch_ST7123.hpp"

#include "../../platforms/common.hpp"

#include <cstring>

namespace lgfx
{
 inline namespace v1
 {
//----------------------------------------------------------------------------

  static constexpr uint16_t ST7123_FW_VERSION_REG     = 0x0000;
  static constexpr uint16_t ST7123_FW_REVISION_REG    = 0x000C;
  static constexpr uint16_t ST7123_MAX_X_COORD_H_REG  = 0x0005;
  static constexpr uint16_t ST7123_MAX_TOUCHES_REG    = 0x0009;
  static constexpr uint16_t ST7123_ADV_INFO_REG       = 0x0010;
  static constexpr uint16_t ST7123_REPORT_COORD_0_REG = 0x0014;

  bool Touch_ST7123::_readParams(uint16_t reg, uint8_t* read_data, size_t read_len)
  {
    uint8_t write_data[2] = { (uint8_t)(reg >> 8), (uint8_t)(reg & 0xFF) };
    return lgfx::i2c::transactionWriteRead(_cfg.i2c_port, _cfg.i2c_addr, write_data, sizeof(write_data), read_data, read_len, _cfg.freq).has_value();
  }

  bool Touch_ST7123::_read_fw_info(void)
  {
    uint8_t version = 0;
    uint8_t revision[4] = { 0 };
    struct {
        uint8_t max_x_h;
        uint8_t max_x_l;
        uint8_t max_y_h;
        uint8_t max_y_l;
        uint8_t max_touches;
    } info;

    if (_readParams(ST7123_FW_VERSION_REG, &version, 1)
     && _readParams(ST7123_FW_REVISION_REG, revision, 4)
     && _readParams(ST7123_MAX_X_COORD_H_REG, (uint8_t*)&info, sizeof(info)))
    {
      uint32_t sum = version + revision[0] + revision[1] + revision[2] + revision[3]
                  + info.max_x_h + info.max_x_l + info.max_y_h + info.max_y_l + info.max_touches;
      if (sum == 0)
      {
        return false;
      }
      _max_touches = (info.max_touches >= 1 && info.max_touches <= max_touch_points)
                   ? info.max_touches
                   : static_cast<uint8_t>(max_touch_points);
    }
    return true;
  }

  bool Touch_ST7123::init(void)
  {
    if (_inited) return true;

    if (isSPI()) return false;

    if (_cfg.pin_rst >= 0)
    {
      lgfx::pinMode(_cfg.pin_rst, pin_mode_t::output);
      lgfx::gpio_lo(_cfg.pin_rst);
      lgfx::delay(5);
      lgfx::gpio_hi(_cfg.pin_rst);
    }

    if (_cfg.pin_int >= 0)
    {
      lgfx::pinMode(_cfg.pin_int, pin_mode_t::input);
    }

    if (lgfx::i2c::init(_cfg.i2c_port, _cfg.pin_sda, _cfg.pin_scl).has_value())
    {
      for (int retry = 6; retry; --retry)
      {
        if (_read_fw_info())
        {
          _last_count = 0;
          _has_last_update = false;
          _inited = true;
          wakeup();
          return true;
        }
      }
    }
    return false;
  }

  uint_fast8_t Touch_ST7123::getTouchRaw(touch_point_t *tp, uint_fast8_t count)
  {
    if (!_inited || count == 0 || tp == nullptr) { return 0; }

    // While idle (_last_count == 0), skip I2C reads unless INT is asserted low.
    // Once touched, ST7121/ST7123 firmware leaves adv_info.with_coord latched high,
    // so skipping on idle INT avoids continuous 74-byte reads.
    // While pressed (_last_count > 0), INT is not used to skip reads once
    // min_poll_interval_ms elapses, preventing both spurious releases during the
    // ~60 us inter-frame INT-high gap and stuck presses if a release INT pulse is missed.
    if (_last_count == 0 && _cfg.pin_int >= 0 && lgfx::gpio_in(_cfg.pin_int))
    {
      return 0;
    }

    const uint32_t msec = lgfx::millis();
    if (_has_last_update && (msec - _last_update < min_poll_interval_ms))
    {
      const uint_fast8_t out_count = (_last_count < count) ? _last_count : count;
      for (uint_fast8_t i = 0; i < out_count; ++i)
      {
        tp[i] = _last_points[i];
      }
      return out_count;
    }

    struct touch_report_t {
        uint8_t x_h: 6;
        uint8_t reserved_6: 1;
        uint8_t valid: 1;
        uint8_t x_l;
        uint8_t y_h;
        uint8_t y_l;
        uint8_t area;
        uint8_t intensity;
        uint8_t reserved_49_55;
    };
    static_assert(sizeof(touch_report_t) == 7, "ST7123 touch_report_t must be 7 bytes");
    struct adv_info_t {
        uint8_t reserved_0_1: 2;
        uint8_t with_prox: 1;
        uint8_t with_coord: 1;
        uint8_t prox_status: 3;
        uint8_t rst_chip: 1;
    };
    static_assert(sizeof(adv_info_t) == 1, "ST7123 adv_info_t must be 1 byte");

    static constexpr size_t header_bytes = ST7123_REPORT_COORD_0_REG - ST7123_ADV_INFO_REG;
    static_assert(header_bytes == 4, "ST7123 header size mismatch");

    uint8_t max_touches = _max_touches;
    if (max_touches == 0)
    {
      // If _read_fw_info() did not populate _max_touches during init(), query 0x0009 once
      // before issuing the multi-slot read so we never read past the device's report table.
      uint8_t reg_max = 0;
      if (!_readParams(ST7123_MAX_TOUCHES_REG, &reg_max, 1))
      {
        _last_update = msec;
        _has_last_update = true;
        _last_count = 0;
        return 0;
      }
      _max_touches = (reg_max >= 1 && reg_max <= max_touch_points)
                   ? reg_max
                   : static_cast<uint8_t>(max_touch_points);
      max_touches = _max_touches;
    }
    if (max_touches > max_touch_points)
    {
      max_touches = max_touch_points;
    }

    // Read 0x0010 (adv_info) through the end of the active coordinate table in one
    // contiguous I2C transaction (4 header bytes including 0x0011..0x0013 + 7 * max_touches
    // bytes = 74 bytes for 10 points), which also clears INT per ST7123 protocol.
    uint8_t buf[header_bytes + sizeof(touch_report_t) * max_touch_points] = {};
    _last_update = msec;
    _has_last_update = true;
    if (!_readParams(ST7123_ADV_INFO_REG, buf, header_bytes + sizeof(touch_report_t) * max_touches))
    {
      _last_count = 0;
      return 0;
    }

    size_t valid_count = 0;
    adv_info_t adv_info;
    std::memcpy(&adv_info, &buf[0], sizeof(adv_info));
    if (adv_info.with_coord)
    {
      touch_report_t rep;
      for (size_t i = 0; i < max_touches; ++i)
      {
        std::memcpy(&rep, &buf[header_bytes + i * sizeof(touch_report_t)], sizeof(rep));
        if (!rep.valid) { continue; }
        _last_points[valid_count].id = i;
        _last_points[valid_count].x = (rep.x_h << 8) | rep.x_l;
        _last_points[valid_count].y = (rep.y_h << 8) | rep.y_l;
        _last_points[valid_count].size = rep.area;
        ++valid_count;
      }
    }
    _last_count = static_cast<uint8_t>(valid_count);

    const uint_fast8_t out_count = (_last_count < count) ? _last_count : count;
    for (uint_fast8_t i = 0; i < out_count; ++i)
    {
      tp[i] = _last_points[i];
    }
    return out_count;
  }

//----------------------------------------------------------------------------
 }
}
