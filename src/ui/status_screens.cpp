#include "ui/status_screens.h"

#include <lgfx/v1/lgfx_fonts.hpp>

#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstddef>
#include <cstring>

#include "config.h"
#include "hardware/display.h"
#include "hardware/display_font.h"
#include "services/user_name.h"

namespace {

constexpr int kLineGap = 6;
const int kCenterX = config::kDisplayWidth / 2;
const int kCenterY = config::kDisplayHeight / 2;

constexpr int kSpinnerDotCount = 10;
constexpr int kSpinnerRadius = 113;
constexpr int kSpinnerDotRadius = 2;
constexpr int kSpinnerEraseRadius = 4;
constexpr float kSpinnerStepDeg = 6.0f;

struct SpinnerDot {
  int x = 0;
  int y = 0;
  bool drawn = false;
};

char s_connecting_ssid[33];
char s_ssid_line[33];
constexpr int kConnectingTextMaxWidthPx = 220;
float s_spinner_angle_deg = -90.0f;
SpinnerDot s_spinner_dots[kSpinnerDotCount];
bool s_connecting_text_drawn = false;
bool s_connecting_splash = false;

constexpr auto& kGfxTitle = fonts::FreeSans18pt7b;
constexpr auto& kGfxBody = fonts::FreeSans12pt7b;
constexpr auto& kGfxDetail = fonts::Font2;
constexpr auto& kPortalGfxTitle = fonts::FreeSansBold18pt7b;
constexpr auto& kPortalGfxBody = fonts::FreeSansBold12pt7b;
constexpr auto& kConnectingGfxDetail = fonts::FreeSans9pt7b;

struct TextLine {
  const char* text;
  float vlw_size;
  const lgfx::GFXfont* gfx_font;
};

int lineHeightGfx(const lgfx::GFXfont* font) {
  displayFontSetBitmap(tft, font);
  return tft.fontHeight();
}

int lineHeightVlw(float size) {
  displayFontSetSmoothSize(tft, size);
  return tft.fontHeight();
}

void applyLineStyle(const TextLine& line) {
  if (displayFontIsSmooth()) {
    displayFontSetSmoothSize(tft, line.vlw_size);
  } else {
    displayFontSetBitmap(tft, line.gfx_font);
  }
}

void drawTextBlock(uint16_t bg, uint16_t fg, const TextLine* lines, size_t count) {
  tft.fillScreen(bg);
  tft.setTextColor(fg, bg);
  tft.setTextDatum(textdatum_t::middle_center);

  int total_h = 0;
  for (size_t i = 0; i < count; ++i) {
    if (displayFontIsSmooth()) {
      total_h += lineHeightVlw(lines[i].vlw_size);
    } else {
      total_h += lineHeightGfx(lines[i].gfx_font);
    }
    if (i + 1 < count) {
      total_h += kLineGap;
    }
  }

  int y = (config::kDisplayHeight - total_h) / 2;
  for (size_t i = 0; i < count; ++i) {
    applyLineStyle(lines[i]);
    const int h =
        displayFontIsSmooth() ? lineHeightVlw(lines[i].vlw_size)
                              : lineHeightGfx(lines[i].gfx_font);
    tft.drawString(lines[i].text, kCenterX, y + h / 2);
    y += h + kLineGap;
  }
}

// --- Splash ---

/** Text stays inside this radius: clear of the bezel and the spinner dots. */
constexpr int kSplashTextRadius = 106;
/** R/B-symmetric colors, so they look the same on RGB and BGR panels. */
constexpr uint16_t kSplashFg = config::kTextOnBlack;
constexpr uint16_t kSplashLabel = 0xAD55;   // light gray
constexpr uint16_t kSplashAccent = 0x5FEB;  // light green

struct SplashLine {
  const char* text;
  int y;           // vertical center
  float vlw_size;  // upper limit; shrunk when the line would not fit
  const lgfx::GFXfont* gfx_font;
  uint16_t color;
};

/** Width of the round text area across a line of height h centered at y. */
int splashWidthAt(int y, int h) {
  const int edge = std::abs(y - kCenterY) + h / 2;
  if (edge >= kSplashTextRadius) {
    return 0;
  }
  return static_cast<int>(
      2.0f * std::sqrt(static_cast<float>(kSplashTextRadius * kSplashTextRadius -
                                          edge * edge)));
}

void drawSplashLine(const SplashLine& line) {
  float size = 1.0f;
  if (displayFontIsSmooth()) {
    size = line.vlw_size;
    displayFontSetSmoothSize(tft, size);
  } else {
    displayFontSetBitmap(tft, line.gfx_font);
  }
  const int width = tft.textWidth(line.text);
  const int max_width = splashWidthAt(line.y, tft.fontHeight());
  if (width > max_width) {
    tft.setTextSize(size * static_cast<float>(max_width) / static_cast<float>(width));
  }
  tft.setTextColor(line.color, config::kColorBlack);
  tft.drawString(line.text, kCenterX, line.y);
}

void drawSplash(const SplashLine* lines, size_t count) {
  tft.fillScreen(config::kColorBlack);
  tft.setTextDatum(textdatum_t::middle_center);

  const char* name = services::user_name::get();
  if (name[0] != '\0') {
    drawSplashLine({"Hello,", 37, 1.2f, &kGfxBody, kSplashFg});
    drawSplashLine({name, 66, 1.9f, &kPortalGfxTitle, kSplashFg});
  } else {
    drawSplashLine({"Hello!", 56, 1.9f, &kPortalGfxTitle, kSplashFg});
  }
  for (size_t i = 0; i < count; ++i) {
    drawSplashLine(lines[i]);
  }
}

constexpr float kConnectingDetailVlw = 0.92f;

void applyConnectingDetailStyle() {
  if (displayFontIsSmooth()) {
    displayFontSetSmoothSize(tft, kConnectingDetailVlw);
  } else {
    displayFontSetBitmap(tft, &kConnectingGfxDetail);
  }
}

/** SSID on one line; truncate with … if wider than kConnectingTextMaxWidthPx. */
void fitSsidLine() {
  strncpy(s_ssid_line, s_connecting_ssid, sizeof(s_ssid_line) - 1);
  s_ssid_line[sizeof(s_ssid_line) - 1] = '\0';
  applyConnectingDetailStyle();
  if (tft.textWidth(s_ssid_line) <= kConnectingTextMaxWidthPx) {
    return;
  }
  const size_t len = strlen(s_connecting_ssid);
  for (size_t n = len; n > 0; --n) {
    snprintf(s_ssid_line, sizeof(s_ssid_line), "%.*s…", static_cast<int>(n),
             s_connecting_ssid);
    if (tft.textWidth(s_ssid_line) <= kConnectingTextMaxWidthPx) {
      return;
    }
  }
  strncpy(s_ssid_line, "…", sizeof(s_ssid_line) - 1);
  s_ssid_line[sizeof(s_ssid_line) - 1] = '\0';
}

void drawConnectingText() {
  if (s_connecting_splash) {
    const SplashLine lines[] = {
        {"Connecting to", 124, 0.95f, &kConnectingGfxDetail, kSplashLabel},
        {s_ssid_line, 148, 1.15f, &kConnectingGfxDetail, kSplashAccent},
    };
    drawSplash(lines, sizeof(lines) / sizeof(lines[0]));
    s_connecting_text_drawn = true;
    return;
  }

  tft.fillScreen(config::kColorBlack);

  tft.setTextDatum(textdatum_t::middle_center);
  tft.setTextColor(config::kTextOnBlack, config::kColorBlack);

  applyConnectingDetailStyle();
  const int detail_h = tft.fontHeight();
  const int total_h = detail_h * 2 + kLineGap;
  const int block_top = (config::kDisplayHeight - total_h) / 2;
  constexpr int kPanelPadY = 8;
  tft.fillRect(kCenterX - kConnectingTextMaxWidthPx / 2, block_top - kPanelPadY,
               kConnectingTextMaxWidthPx, total_h + kPanelPadY * 2, config::kColorBlack);

  int y = block_top;
  tft.drawString("Connecting to", kCenterX, y + detail_h / 2);
  y += detail_h + kLineGap;
  tft.drawString(s_ssid_line, kCenterX, y + detail_h / 2);

  s_connecting_text_drawn = true;
}

void eraseSpinnerDots() {
  for (int i = 0; i < kSpinnerDotCount; ++i) {
    if (!s_spinner_dots[i].drawn) {
      continue;
    }
    tft.fillCircle(s_spinner_dots[i].x, s_spinner_dots[i].y, kSpinnerEraseRadius,
                   config::kColorBlack);
    s_spinner_dots[i].drawn = false;
  }
}

void drawSpinnerDots() {
  constexpr float kDegToRad = 0.01745329252f;
  const float head_rad = s_spinner_angle_deg * kDegToRad;

  for (int i = 0; i < kSpinnerDotCount; ++i) {
    const float a = head_rad - static_cast<float>(i) * (6.283185307f / kSpinnerDotCount);
    const int x = kCenterX + static_cast<int>(std::lround(std::cos(a) * kSpinnerRadius));
    const int y = kCenterY + static_cast<int>(std::lround(std::sin(a) * kSpinnerRadius));

    const int fade = 255 - i * 22;
    const uint16_t color = tft.color565(0, fade, 0);
    tft.fillSmoothCircle(x, y, kSpinnerDotRadius, color);

    s_spinner_dots[i].x = x;
    s_spinner_dots[i].y = y;
    s_spinner_dots[i].drawn = true;
  }
}

}  // namespace

void statusScreenConnectingBegin(const char* ssid, bool splash) {
  s_connecting_splash = splash;
  const char* name = (ssid != nullptr && ssid[0] != '\0') ? ssid : "network";
  strncpy(s_connecting_ssid, name, sizeof(s_connecting_ssid) - 1);
  s_connecting_ssid[sizeof(s_connecting_ssid) - 1] = '\0';
  fitSsidLine();
  s_spinner_angle_deg = -90.0f;
  for (auto& dot : s_spinner_dots) {
    dot.drawn = false;
  }
  s_connecting_text_drawn = false;
  drawConnectingText();
  drawSpinnerDots();
}

void statusScreenConnectingTick() {
  if (!s_connecting_text_drawn) {
    drawConnectingText();
  }
  eraseSpinnerDots();
  s_spinner_angle_deg += kSpinnerStepDeg;
  if (s_spinner_angle_deg >= 270.0f) {
    s_spinner_angle_deg -= 360.0f;
  }
  drawSpinnerDots();
}

void statusScreenSplashStarting() {
  const SplashLine lines[] = {
      {"Starting...", 136, 0.95f, &kConnectingGfxDetail, kSplashLabel},
  };
  drawSplash(lines, sizeof(lines) / sizeof(lines[0]));
}

void statusScreenSplashConnected(const char* ip) {
  const SplashLine lines[] = {
      {"Settings page", 118, 0.95f, &kConnectingGfxDetail, kSplashLabel},
      {ip, 143, 1.45f, &kPortalGfxBody, kSplashAccent},
#ifdef WM_MDNS
      {"or", 168, 0.95f, &kConnectingGfxDetail, kSplashLabel},
      {config::kPortalHostUrl, 188, 1.0f, &kConnectingGfxDetail, kSplashFg},
#endif
  };
  drawSplash(lines, sizeof(lines) / sizeof(lines[0]));
}

void statusScreenSplashPortal(const char* ap_ssid, const char* ap_password,
                              const char* ip) {
  const SplashLine lines[] = {
      {"Join Wi-Fi", 98, 0.9f, &kConnectingGfxDetail, kSplashLabel},
      {ap_ssid, 117, 1.2f, &kPortalGfxBody, kSplashAccent},
      {"Password", 139, 0.9f, &kConnectingGfxDetail, kSplashLabel},
      {ap_password, 158, 1.2f, &kPortalGfxBody, kSplashAccent},
      {"Then open", 180, 0.9f, &kConnectingGfxDetail, kSplashLabel},
      {ip, 199, 1.2f, &kPortalGfxBody, kSplashAccent},
  };
  drawSplash(lines, sizeof(lines) / sizeof(lines[0]));
}

void statusScreenConnectFailed() {
  const TextLine lines[] = {
      {"Could not connect", 1.15f, &kGfxTitle},
      {"Check Wi-Fi password", 1.0f, &kGfxBody},
      {"and signal strength.", 1.0f, &kGfxBody},
      {"Hold BOOT 3 sec", 1.0f, &kGfxBody},
      {"to reset Wi-Fi", 1.0f, &kGfxBody},
  };
  drawTextBlock(config::kColorYellow, config::kTextOnYellow, lines,
                sizeof(lines) / sizeof(lines[0]));
}

void statusScreenWifiReset() {
  const TextLine lines[] = {
      {"Wi-Fi reset", 1.15f, &kPortalGfxTitle},
      {"Restarting...", 1.05f, &kPortalGfxBody},
  };
  drawTextBlock(config::kColorYellow, config::kTextOnYellow, lines,
                sizeof(lines) / sizeof(lines[0]));
}
