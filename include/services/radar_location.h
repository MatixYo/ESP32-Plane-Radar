#pragma once

namespace services::location {

/** Load the last used lat/lon from NVS, or use config defaults. Call once before WiFi
 *  setup; connecting to a saved network then switches to that network's location. */
void init();

/** Factory defaults when nothing is stored (also used for portal field prefill). */
double lat();
double lon();

/** Parse and validate portal strings; outputs are unchanged on failure. */
bool parse(const char* lat_str, const char* lon_str, double* lat, double* lon);

/** Move the radar center and persist it to NVS (no write when unchanged). */
void set(double lat, double lon);

/** Clear stored coordinates (e.g. with WiFi credential reset). */
void clear();

}  // namespace services::location
