#pragma once

#define LGFX_USE_V1
#include <LovyanGFX.hpp>

#include "config.h"

/**
 * LovyanGFX device. Pin values come from config.h.
 * - ESP32-C3 Super Mini: GC9A01 round panel on SPI2.
 * - GeekMagic SmallTV (ESP8266): ST7789 on HSPI (fixed pins 14/13), no CS.
 */
class LGFX : public lgfx::LGFX_Device {
  lgfx::Bus_SPI _bus;
#if defined(BOARD_SMALLTV)
  lgfx::Panel_ST7789 _panel;
#else
  lgfx::Panel_GC9A01 _panel;
#endif

public:
  LGFX() {
    {
      auto cfg = _bus.config();
#if !defined(ESP8266)
      cfg.spi_host = SPI2_HOST;
#endif
#if defined(ESP8266)
      // The ESP8266 core encodes SPI modes as CPOL<<4 | CPHA (SPI_MODE3 is
      // 0x11) and LovyanGFX hands spi_mode straight to SPI.setDataMode(), so a
      // plain 3 would come out as mode 1 -- which the CS-less ST7789 ignores.
      cfg.spi_mode = static_cast<uint8_t>(((config::kDisplaySpiMode & 2) << 3) |
                                          (config::kDisplaySpiMode & 1));
#else
      cfg.spi_mode = config::kDisplaySpiMode;
#endif
      cfg.freq_write = config::kDisplaySpiWriteHz;
      cfg.pin_sclk = static_cast<int>(config::kDisplayPinSclk);
      cfg.pin_mosi = static_cast<int>(config::kDisplayPinMosi);
      cfg.pin_miso = -1;
      cfg.pin_dc = static_cast<int>(config::kDisplayPinDc);
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs = static_cast<int>(config::kDisplayPinCs);
      cfg.pin_rst = static_cast<int>(config::kDisplayPinRst);
      cfg.invert = config::kDisplayInvert;
      cfg.rgb_order = config::kDisplayRgbOrder;
#if defined(BOARD_SMALLTV)
      // 240×240 glass on the ST7789's 240×320 RAM, no offset at rotation 0.
      cfg.panel_width = config::kDisplayWidth;
      cfg.panel_height = config::kDisplayHeight;
      cfg.memory_width = 240;
      cfg.memory_height = 320;
      cfg.offset_x = 0;
      cfg.offset_y = 0;
      cfg.readable = false;
      cfg.bus_shared = false;
#endif
      _panel.config(cfg);
    }
    setPanel(&_panel);
  }
};
