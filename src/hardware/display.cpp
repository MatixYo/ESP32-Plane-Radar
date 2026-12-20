#include "hardware/display.h"

#include "hardware/display_font.h"

LGFX tft;

namespace {

/** LovyanGFX has no ESP8266 backlight driver; drive the pin directly. */
void backlightInit() {
  if (config::kDisplayPinBacklight < 0) {
    return;
  }
  pinMode(config::kDisplayPinBacklight, OUTPUT);
  digitalWrite(config::kDisplayPinBacklight,
               config::kDisplayBacklightActiveLow ? LOW : HIGH);
}

}  // namespace

void displayInit() {
  tft.init();
  tft.setRotation(0);
  tft.setBrightness(255);
  tft.setTextWrap(false);
  backlightInit();
  displayFontInit();
}
