#pragma once

namespace services::user_name {

/** Load the saved name from NVS, or use the config default. Call once at boot. */
void init();

/** Name greeted on the splash screen; empty when none is set. */
const char* get();

/**
 * Persist a name entered in the portal. Characters the display font cannot draw
 * (anything but printable ASCII) are dropped, outer spaces are trimmed and the
 * result is cut to config::kUserNameMaxLen. An empty name is allowed.
 */
void save(const char* text);

/** Clear the stored name (e.g. with WiFi credential reset). */
void clear();

}  // namespace services::user_name
