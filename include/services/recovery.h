#pragma once

/**
 * Over-the-air update safety net for boards that can only be flashed over
 * Wi-Fi (GeekMagic SmallTV: no USB serial). No-ops on other boards.
 *
 * - Crash-loop guard: three crash resets in a row (exception / watchdog)
 *   without a stable minute in between boot a minimal recovery mode instead
 *   of the app: Wi-Fi (saved network, else AP "PlaneRadar-Recovery") plus a
 *   firmware upload page at http://<ip>/update and ArduinoOTA. Nothing in it
 *   touches the display, so a display or app bug can't lock the device out.
 * - ArduinoOTA in normal operation, for `pio run -e smalltv -t upload`.
 */
namespace services::recovery {

/** Call first thing in setup(). Never returns if recovery mode is due. */
void bootGuard();

/** Call every loop: marks the boot stable after a minute; serves ArduinoOTA
 *  while Wi-Fi is up. */
void loop();

}  // namespace services::recovery
