#pragma once

/** Splash: "Hello, <name>" plus a status block that depends on the boot stage. */
void statusScreenSplashStarting();
/** Connected: where the settings page can be opened on the LAN. */
void statusScreenSplashConnected(const char* ip);
/** No Wi-Fi: credentials of the device's own AP and the portal address. */
void statusScreenSplashPortal(const char* ap_ssid, const char* ap_password,
                              const char* ip);

void statusScreenConnectFailed();
void statusScreenWifiReset();

/** Saved-network connect animation (call Tick until connect finishes).
 *  splash = true shows the greeting above it (boot); false is the plain screen. */
void statusScreenConnectingBegin(const char* ssid, bool splash);
void statusScreenConnectingTick();
