#pragma once

#include <cstdint>

// Board selection: the "smalltv" env defines BOARD_SMALLTV (GeekMagic SmallTV /
// Ultra, ESP8266 + ST7789). Everything else is the ESP32-C3 Super Mini build.

namespace config {

// --- Wi-Fi portal ---
constexpr char kPortalApName[] = "PlaneRadar-Setup";
constexpr char kPortalIp[] = "192.168.4.1";
/** mDNS host (no ".local" suffix); browser: http://plane-radar.local */
constexpr char kPortalHostname[] = "plane-radar";
constexpr char kPortalHostUrl[] = "plane-radar.local";

/** Per-attempt STA connect wait (ms); retried kWifiConnectAttempts times. */
constexpr unsigned long kWifiConnectAttemptMs = 15000;
constexpr uint8_t kWifiConnectAttempts = 3;
constexpr unsigned long kWifiPortalTimeoutSec = 0;  // 0 = no timeout while configuring
constexpr unsigned long kWifiConnectingFrameMs = 50;
/** Wait after disconnect before reconnecting (avoids portal on brief drops). */
constexpr unsigned long kWifiDownGraceMs = 4000;
/** Minimum interval between background reconnect tries. */
constexpr unsigned long kWifiReconnectIntervalMs = 15000;

#if defined(BOARD_SMALLTV)
// --- Button: none. The SmallTV's touch pad GPIO is undocumented; guessing one
// risks a floating pin reading as a 3 s hold (= Wi-Fi reset). Range is set in
// the web portal instead, and the setup portal opens on its own when Wi-Fi
// fails.
constexpr bool kHasButton = false;
constexpr int kBootPin = -1;

// --- Display: ST7789 1.54" 240×240 IPS, hardware SPI (HSPI), no CS line ---
constexpr int kDisplayPinRst = 2;
constexpr int kDisplayPinCs = -1;
constexpr int kDisplayPinDc = 0;
constexpr int kDisplayPinMosi = 13;
constexpr int kDisplayPinSclk = 14;
/** Backlight PWM; LOW = on. */
constexpr int kDisplayPinBacklight = 5;
constexpr bool kDisplayBacklightActiveLow = true;
/** CS is tied low on this board, so the panel only syncs in SPI mode 3. */
constexpr uint8_t kDisplaySpiMode = 3;

constexpr int kDisplayWidth = 240;
constexpr int kDisplayHeight = 240;

constexpr uint32_t kDisplaySpiWriteHz = 40000000;
constexpr bool kDisplayInvert = true;
constexpr bool kDisplayRgbOrder = false;
/** GC9A01 workaround (swap R/B for the aircraft colour); not needed here. */
constexpr bool kPaletteSwapAircraftRB = false;
#else
// --- BOOT button (ESP32-C3 Super Mini, active LOW) ---
constexpr bool kHasButton = true;
constexpr int kBootPin = 9;

// --- Display: GC9A01 1.28" round 240×240 (SPI) ---
constexpr int kDisplayPinRst = 0;
constexpr int kDisplayPinCs = 1;
constexpr int kDisplayPinDc = 10;
constexpr int kDisplayPinMosi = 3;  // display SDA
constexpr int kDisplayPinSclk = 4;  // display SCL
constexpr int kDisplayPinBacklight = -1;
constexpr bool kDisplayBacklightActiveLow = false;
constexpr uint8_t kDisplaySpiMode = 0;

constexpr int kDisplayWidth = 240;
constexpr int kDisplayHeight = 240;

constexpr uint32_t kDisplaySpiWriteHz = 40000000;
// GC9A01 modules often need invert + BGR for correct black/green output
constexpr bool kDisplayInvert = true;
constexpr bool kDisplayRgbOrder = true;
/** GC9A01 BGR panel: swap R/B in color565 so logical red renders red. */
constexpr bool kPaletteSwapAircraftRB = true;
#endif

constexpr unsigned long kBootResetHoldMs = 3000UL;
/** Ignore BOOT taps shorter than this (debounce). */
constexpr unsigned long kBootTapMinMs = 40UL;

// --- Radar center defaults (overridden via WiFi setup portal) ---
constexpr double kDefaultRadarLat = 52.3676;
constexpr double kDefaultRadarLon = 4.9041;

#if defined(ESP8266)
/** The fetch blocks the (single-threaded) loop for ~1-2 s of TLS, so poll
 *  less often than the ESP32 build. */
constexpr unsigned long kAdsbFetchIntervalMs = 8000;
#else
/** Poll adsb.fi (API public limit: 1 req/s). */
constexpr unsigned long kAdsbFetchIntervalMs = 5000;
#endif
/** Redraw cadence; aircraft are dead-reckoned along their track/speed so motion
 *  is smooth. ~4 Hz = 250 ms (panel scanout caps at ~24 Hz; the full-frame
 *  recompose+present is the practical limit ~10-15 Hz). */
#if defined(ESP8266)
/** No frame buffer: each frame is composed in horizontal bands (see
 *  radar_display.cpp), which takes longer per frame. */
constexpr unsigned long kRadarRedrawIntervalMs = 500;
#else
constexpr unsigned long kRadarRedrawIntervalMs = 250;
#endif
/** Legacy scale unused — fetch uses radar::fetchRadiusKm() to screen edge. */
constexpr float kAdsbFetchRadiusScale = 1.0f;
/** false = hide aircraft with alt_baro "ground"; true = show them too. */
constexpr bool kAdsbShowGroundAircraft = false;

// --- UI colors (RGB565) — status screens ---
constexpr uint16_t kColorBlack = 0x0000;
constexpr uint16_t kColorYellow = 0xFFE0;
constexpr uint16_t kTextOnYellow = kColorBlack;
constexpr uint16_t kTextOnBlack = 0xFFFF;

}  // namespace config
