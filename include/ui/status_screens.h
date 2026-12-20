#pragma once

void statusScreenPortal();
/** One line of status under the portal instructions (e.g. why the last
 *  connect attempt failed). Overwrites the previous note. */
void statusScreenPortalNote(const char* text);
void statusScreenConnectFailed();
void statusScreenWifiReset();

/** Saved-network connect animation (call Tick until connect finishes). */
void statusScreenConnectingBegin(const char* ssid);
void statusScreenConnectingTick();
