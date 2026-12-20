#pragma once

namespace ui {

/** Allocate the off-screen frame buffer. Call early in setup(), before
 *  Wi-Fi/TLS traffic fragments the heap (it matters on the ESP8266). */
void radarDisplayInit();

/** Draw the static sonar/radar grid (black disc, green overlay, labels). */
void radarDisplayDraw();

/** Redraw aircraft only (blits cached grid; no full-screen clear). */
void radarDisplayRefreshAircraft();

}  // namespace ui
