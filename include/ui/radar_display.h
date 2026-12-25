#pragma once

namespace ui {

/** Draw the static sonar/radar grid (black disc, green overlay, labels). */
void radarDisplayDraw();

/** Redraw aircraft only (blits cached grid; no full-screen clear). */
void radarDisplayRefreshAircraft();

/** Show the current range over the radar for config::kRangeToastMs, starting with
 *  the next draw; the periodic redraw removes it. */
void radarDisplayShowRangeToast();

}  // namespace ui
