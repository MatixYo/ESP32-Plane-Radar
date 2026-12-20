#pragma once

namespace ui {

/**
 * Top screen row of the band currently being drawn.
 *
 * The ESP8266 can't hold a 240×240 frame buffer next to the TLS buffers, so
 * the radar is composed in horizontal bands: a 240×N sprite is drawn into once
 * per band and pushed to the panel. Geometry stays in screen coordinates; every
 * draw call converts its y with bandY(). LovyanGFX's own bounds checks drop
 * whatever falls outside the band sprite. Always 0 when drawing a full frame.
 */
extern int g_band_top;

inline int bandY(int screen_y) { return screen_y - g_band_top; }

}  // namespace ui
