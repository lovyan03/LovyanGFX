// Sipeed SPI2HDMI : drive an HDMI monitor or TV like an SPI LCD.
// https://wiki.sipeed.com/spi2hdmi
//
// Wiring (3.3V signals): SCK -> SCK, MOSI -> IO0, D/C -> IO1, CS -> CS, RST -> RST (optional)
//                        leave IO2, IO3 and TE unconnected. Power: 5V, GND.

#include <LovyanGFX.hpp>

class LGFX : public lgfx::LGFX_Device
{
  lgfx::Panel_SPI2HDMI _panel_instance;
  lgfx::Bus_SPI        _bus_instance;

public:
  LGFX(void)
  {
    {
      auto cfg = _bus_instance.config();
      cfg.spi_host   = SPI2_HOST;
      cfg.spi_mode   = 0;
      cfg.freq_write = 40000000;   // tested at 40MHz on short wiring; use 20MHz on long jumper wires
      cfg.spi_3wire  = true;       // MISO is not used
      cfg.use_lock   = true;
      cfg.dma_channel = SPI_DMA_CH_AUTO;
      cfg.pin_sclk = 12;
      cfg.pin_mosi = 11;
      cfg.pin_miso = -1;
      cfg.pin_dc   = 13;
      _bus_instance.config(cfg);
      _panel_instance.setBus(&_bus_instance);
    }
    {
      auto cfg = _panel_instance.config();
      cfg.pin_cs   = 10;
      cfg.pin_rst  = 8;            // -1 if RST is not connected
      cfg.pin_busy = -1;
      cfg.readable = false;        // the module cannot be read back
      cfg.bus_shared = false;
      _panel_instance.config(cfg);
    }
    // 640x480 output, zoom 2 -> 320x240 canvas. Set this after config().
    _panel_instance.setVideoMode(lgfx::Panel_SPI2HDMI::mode_640x480_60, 2);
    setPanel(&_panel_instance);
  }

  // change the output mode / zoom at run time
  bool setVideoMode(lgfx::Panel_SPI2HDMI::video_mode_t mode, uint8_t zoom)
  {
    if (!_panel_instance.setVideoMode(mode, zoom)) { return false; }
    setRotation(0);                // refresh width(), height() and the clip rectangle
    return true;
  }
};

static LGFX display;

static void drawInfo(const char* title)
{
  display.fillScreen(TFT_BLACK);
  display.drawRect(0, 0, display.width(), display.height(), TFT_GREEN);
  display.setTextColor(TFT_WHITE);
  display.setTextSize(display.width() >= 320 ? 2 : 1);
  display.setCursor(8, 8);
  display.printf("%s  %dx%d", title, (int)display.width(), (int)display.height());
  for (int i = 0; i < 6; ++i)
  {
    display.fillCircle(display.width() * (i + 1) / 7, display.height() * 2 / 3, display.height() / 10, display.color565(40 * i, 255 - 40 * i, 160));
  }
}

void setup(void)
{
  display.init();
  drawInfo("Hello HDMI!");
}

void loop(void)
{
  delay(4000);
  display.setVideoMode(lgfx::Panel_SPI2HDMI::mode_640x480_60, 1);   drawInfo("480p x1");
  delay(4000);
  display.setVideoMode(lgfx::Panel_SPI2HDMI::mode_640x480_60, 4);   drawInfo("480p x4");
  delay(4000);
  display.setVideoMode(lgfx::Panel_SPI2HDMI::mode_1280x720_30, 2);  drawInfo("720p x2");   // some PC monitors reject 720p30
  delay(4000);
  display.setVideoMode(lgfx::Panel_SPI2HDMI::mode_640x480_60, 2);   drawInfo("480p x2");
}
