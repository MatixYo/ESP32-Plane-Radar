#include "services/wifi_setup.h"

#include <WiFi.h>
#include <WiFiManager.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

#include <Preferences.h>
#include <esp_system.h>
#include <esp_wifi.h>

#ifdef WM_MDNS
#include <ESPmDNS.h>
#endif

#include "config.h"
#include "services/radar_location.h"
#include "services/wifi_networks.h"
#include "services/wifi_networks_page.h"
#include "ui/radar_range.h"
#include "ui/status_screens.h"

portMUX_TYPE s_boot_mux = portMUX_INITIALIZER_UNLOCKED;
volatile bool s_boot_tap_pending = false;
volatile bool s_boot_is_down = false;
volatile unsigned long s_boot_down_ms = 0;
bool s_long_press_handled = false;
bool s_boot_interrupt_attached = false;

void IRAM_ATTR onBootButtonIsr() {
  const bool down = digitalRead(config::kBootPin) == LOW;
  const unsigned long now = millis();
  portENTER_CRITICAL_ISR(&s_boot_mux);
  if (down) {
    s_boot_is_down = true;
    s_boot_down_ms = now;
  } else if (s_boot_is_down) {
    const unsigned long held = now - s_boot_down_ms;
    if (held >= config::kBootTapMinMs && held < config::kBootResetHoldMs) {
      s_boot_tap_pending = true;
    }
    s_boot_is_down = false;
  }
  portEXIT_CRITICAL_ISR(&s_boot_mux);
}

void initBootButton() {
  pinMode(config::kBootPin, INPUT_PULLUP);
  if (s_boot_interrupt_attached) {
    return;
  }
  attachInterrupt(digitalPinToInterrupt(static_cast<uint8_t>(config::kBootPin)),
                  onBootButtonIsr, CHANGE);
  s_boot_interrupt_attached = true;
}

namespace {

/** Separate from planeradar prefs (rangeInit) to avoid NVS handle conflicts. */
constexpr char kWifiPrefsNamespace[] = "wifi";
constexpr char kPrefsForcePortalKey[] = "portal";

bool s_force_config_portal = false;
WiFiManager s_wm;
bool s_wm_configured = false;

void ensureWifiManager();
void startLanWebPortal();
void stopLanWebPortal();
bool wifiLinkUp();
void onStaConnected(WiFiEvent_t event, WiFiEventInfo_t info);
void onStaDisconnected(WiFiEvent_t event, WiFiEventInfo_t info);

namespace networks = services::wifi_networks;

/** Network submitted in the portal; saved only once it has connected, so a typo
 *  never replaces working credentials. */
struct PendingNetwork {
  bool active;
  String ssid;
  String password;
  double lat;
  double lon;
};
PendingNetwork s_pending = {};

/** Credentials the current link was made with, copied when it associates. Used
 *  instead of WiFi.SSID(), which reports what the access point announces and so
 *  cannot be relied on for a hidden network. */
struct LinkCredentials {
  char ssid[networks::kMaxSsidLen + 1];
  char password[networks::kMaxPasswordLen + 1];
};
LinkCredentials s_link = {};
portMUX_TYPE s_link_mux = portMUX_INITIALIZER_UNLOCKED;

LinkCredentials linkCredentials() {
  portENTER_CRITICAL(&s_link_mux);
  const LinkCredentials link = s_link;
  portEXIT_CRITICAL(&s_link_mux);
  return link;
}

constexpr int kCoordParamLen = 20;
constexpr char kCoordInputAttrs[] =
    " type=\"number\" step=\"0.000001\"";

WiFiManagerParameter s_param_lat("radar_lat", "Latitude for this network (deg)", "0",
                                kCoordParamLen, kCoordInputAttrs);
WiFiManagerParameter s_param_lon("radar_lon", "Longitude for this network (deg)", "0",
                                kCoordParamLen, kCoordInputAttrs);

char s_miles_checkbox_attrs[32] = "type=\"checkbox\"";
WiFiManagerParameter s_param_miles("use_miles", "Display distances in miles", "T", 2,
                                   s_miles_checkbox_attrs, WFM_LABEL_AFTER);

char s_runways_checkbox_attrs[32] = "type=\"checkbox\"";
WiFiManagerParameter s_param_runways("show_runways", "Show airport runways", "T", 2,
                                     s_runways_checkbox_attrs, WFM_LABEL_AFTER);

/** Location the form was last filled with, to tell whether the user edited it. */
char s_prefilled_lat[kCoordParamLen + 1];
char s_prefilled_lon[kCoordParamLen + 1];

void refreshPortalParamValues(bool show_location, double lat, double lon) {
  s_prefilled_lat[0] = '\0';
  s_prefilled_lon[0] = '\0';
  if (show_location) {
    snprintf(s_prefilled_lat, sizeof(s_prefilled_lat), "%.6f", lat);
    snprintf(s_prefilled_lon, sizeof(s_prefilled_lon), "%.6f", lon);
  }
  s_param_lat.setValue(s_prefilled_lat, kCoordParamLen);
  s_param_lon.setValue(s_prefilled_lon, kCoordParamLen);
  snprintf(s_miles_checkbox_attrs, sizeof(s_miles_checkbox_attrs), "type=\"checkbox\"%s",
           ui::radar::useMiles() ? " checked" : "");
  s_param_miles.setValue("T", 2);
  snprintf(s_runways_checkbox_attrs, sizeof(s_runways_checkbox_attrs),
           "type=\"checkbox\"%s", ui::radar::showRunways() ? " checked" : "");
  s_param_runways.setValue("T", 2);
}

/** The setup AP opens away from saved networks, where the last location is wrong:
 *  leave the fields empty there. */
void refreshPortalParamValues() {
  refreshPortalParamValues(wifiLinkUp(), services::location::lat(),
                           services::location::lon());
}

void onPortalParamsSaved() {
  // WiFiManager's form fields: s = SSID, p = password.
  const String form_s = s_wm.server->arg("s");
  const String form_p = s_wm.server->arg("p");
  const String connected = wifiConnectedSsid();
  // Like WiFiManager, take a password without SSID as a new password for the last
  // network tried. With neither, the form edits the current network.
  String ssid = form_s;
  if (ssid.length() == 0) {
    ssid = form_p.length() > 0 ? s_wm.getWiFiSSID() : connected;
  }
  const int saved = networks::find(ssid.c_str());

  double lat = services::location::lat();
  double lon = services::location::lon();
  const bool valid = services::location::parse(s_param_lat.getValue(),
                                               s_param_lon.getValue(), &lat, &lon);
  if (!valid) {
    Serial.println("No valid lat/lon in portal — using saved or default location");
  }
  // Rejoining another saved network must not give it the prefilled location of
  // the current one.
  const bool edited = strcmp(s_param_lat.getValue(), s_prefilled_lat) != 0 ||
                      strcmp(s_param_lon.getValue(), s_prefilled_lon) != 0;
  const double form_lat = lat;
  const double form_lon = lon;
  if (saved >= 0 && ssid != connected && (!valid || !edited)) {
    lat = networks::at(saved).lat;
    lon = networks::at(saved).lon;
  } else if (saved < 0 && ssid != connected && !valid) {
    // Nor does a new network inherit it: it is most likely somewhere else.
    lat = config::kDefaultRadarLat;
    lon = config::kDefaultRadarLon;
  }

  if (saved >= 0) {
    networks::setLocation(ssid.c_str(), lat, lon);
  }
  if (ssid == connected) {
    services::location::set(lat, lon);
  }

  s_pending = {};
  if (ssid.length() > 0 && (form_s.length() > 0 || form_p.length() > 0)) {
    s_pending = {true, ssid, form_p, lat, lon};
  }

  ui::radar::saveMilesFromPortal(s_param_miles.getValue());
  ui::radar::saveRunwaysFromPortal(s_param_runways.getValue());

  // Show what was submitted, so a failed connect does not lose the location.
  if (valid) {
    refreshPortalParamValues(true, form_lat, form_lon);
  } else {
    refreshPortalParamValues();
  }
}

/** True when the current connection was made with the pending network's
 *  credentials, not with ones saved earlier for the same SSID. */
bool connectedWithPending() {
  const LinkCredentials link = linkCredentials();
  return s_pending.active && s_pending.ssid == link.ssid &&
         s_pending.password == link.password;
}

/** Save a pending portal network once it is up, then use the connected network's
 *  location. */
void onNetworkConnected() {
  const String ssid = linkCredentials().ssid;
  if (connectedWithPending()) {
    networks::save(ssid.c_str(), s_pending.password.c_str(), s_pending.lat,
                   s_pending.lon);
  }
  s_pending = {};

  const int index = networks::find(ssid.c_str());
  if (index >= 0) {
    services::location::set(networks::at(index).lat, networks::at(index).lon);
    networks::markUsed(ssid.c_str());
  } else {
    // Not saved, so its location is unknown; do not keep the previous network's.
    services::location::set(config::kDefaultRadarLat, config::kDefaultRadarLon);
  }
  refreshPortalParamValues();
}

/** The saved networks page edited the list; pick up a new current location. */
void onSavedNetworksChanged() {
  if (wifiLinkUp()) {
    const int index = networks::find(wifiConnectedSsid().c_str());
    if (index >= 0) {
      services::location::set(networks::at(index).lat, networks::at(index).lon);
    }
  }
  refreshPortalParamValues();
}

void attachPortalParams(WiFiManager& wm) {
  refreshPortalParamValues();
  wm.addParameter(&s_param_lat);
  wm.addParameter(&s_param_lon);
  wm.addParameter(&s_param_miles);
  wm.addParameter(&s_param_runways);
  wm.setSaveParamsCallback(onPortalParamsSaved);
}

void markForceConfigPortal() {
  s_force_config_portal = true;
  Preferences prefs;
  if (!prefs.begin(kWifiPrefsNamespace, false)) {
    return;
  }
  prefs.putBool(kPrefsForcePortalKey, true);
  prefs.end();
}

bool consumeForceConfigPortal() {
  if (s_force_config_portal) {
    s_force_config_portal = false;
    Preferences prefs;
    if (prefs.begin(kWifiPrefsNamespace, false)) {
      prefs.remove(kPrefsForcePortalKey);
      prefs.end();
    }
    return true;
  }

  Preferences prefs;
  if (!prefs.begin(kWifiPrefsNamespace, true)) {
    return false;
  }
  const bool pending = prefs.getBool(kPrefsForcePortalKey, false);
  prefs.end();
  if (!pending) {
    return false;
  }

  if (prefs.begin(kWifiPrefsNamespace, false)) {
    prefs.remove(kPrefsForcePortalKey);
    prefs.end();
  }
  return true;
}

bool storedWifiCredentials() { return networks::count() > 0; }

/** Firmware before multi-network support stored one network in the ESP-IDF Wi-Fi
 *  config; carry it over together with the saved location. */
void importLegacyCredentials() {
  if (networks::hasStoredList()) {
    return;
  }

  wifi_mode_t mode = WIFI_MODE_NULL;
  if (esp_wifi_get_mode(&mode) != ESP_OK || mode == WIFI_MODE_NULL) {
    WiFi.mode(WIFI_STA);
    delay(50);
  }

  wifi_config_t conf = {};
  if (esp_wifi_get_config(WIFI_IF_STA, &conf) != ESP_OK ||
      conf.sta.ssid[0] == '\0') {
    return;
  }

  // ESP-IDF stores the SSID in a fixed 32-byte field. A maximum-length
  // SSID has no room for a trailing NUL, so copy it to a larger buffer
  // that stays terminated.
  char ssid[sizeof(conf.sta.ssid) + 1] = {};
  memcpy(ssid, conf.sta.ssid, sizeof(conf.sta.ssid));
  char password[sizeof(conf.sta.password) + 1] = {};
  memcpy(password, conf.sta.password, sizeof(conf.sta.password));

  Serial.println("Importing WiFi network saved by older firmware");
  networks::save(ssid, password, services::location::lat(),
                 services::location::lon());
}

void eraseWifiCredentials() {
  stopLanWebPortal();
  WiFi.setAutoReconnect(false);
  WiFi.mode(WIFI_OFF);
  delay(100);

  networks::clear();
  ensureWifiManager();
  WiFi.persistent(true);
  s_wm.resetSettings();
  s_wm.erase();
  WiFi.disconnect(true, true);
  WiFi.persistent(false);

  WiFi.mode(WIFI_OFF);
  delay(100);
}

void resetWifiCredentials() {
  markForceConfigPortal();
  eraseWifiCredentials();
  services::location::clear();
  ui::radar::unitsReset();
  Serial.println("WiFi networks, locations, and units cleared");
}

void onConfigPortalApStarted(WiFiManager*) {
  WiFi.setTxPower(WIFI_POWER_8_5dBm);
  statusScreenPortal();
#ifdef WM_MDNS
  if (MDNS.begin(config::kPortalHostname)) {
    MDNS.addService("http", "tcp", 80);
    Serial.printf("Setup portal: http://%s.local (or http://%s)\n",
                  config::kPortalHostname, config::kPortalIp);
  } else {
    Serial.printf("Setup portal: http://%s (mDNS unavailable)\n", config::kPortalIp);
  }
#else
  Serial.printf("Setup portal: http://%s\n", config::kPortalIp);
#endif
}

bool wifiLinkUp() {
  return WiFi.status() == WL_CONNECTED &&
         WiFi.localIP() != IPAddress(0, 0, 0, 0);
}

void ensureWifiManager() {
  if (s_wm_configured) {
    return;
  }
  s_wm.setConfigPortalTimeout(config::kWifiPortalTimeoutSec);
  s_wm.setAPStaticIPConfig(IPAddress(192, 168, 4, 1), IPAddress(192, 168, 4, 1),
                           IPAddress(255, 255, 255, 0));
  s_wm.setHostname(config::kPortalHostname);
  // By default WiFiManager gives up the first time the network is not found, which
  // is common for a hidden one.
  s_wm.setSaveConnectTimeout(config::kWifiConnectAttemptMs / 1000);
  s_wm.setConnectRetries(config::kWifiPortalConnectTries);
  s_wm.setAPCallback(onConfigPortalApStarted);
  s_wm.setSaveConfigCallback(onNetworkConnected);
  s_wm.setWebServerCallback([]() {
    networks::registerPage(*s_wm.server, onSavedNetworksChanged);
  });
  std::vector<const char*> menu = {"wifi", "custom", "info", "exit", "sep", "update"};
  s_wm.setMenu(menu);
  s_wm.setCustomMenuHTML(networks::kPageMenuHtml);
  // WiFiManager's erase only knows the ESP-IDF config, not the saved networks.
  s_wm.setShowInfoErase(false);
  attachPortalParams(s_wm);
  WiFi.onEvent(onStaConnected, ARDUINO_EVENT_WIFI_STA_CONNECTED);
  WiFi.onEvent(onStaDisconnected, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  s_wm_configured = true;
}

void startLanWebPortal() {
  if (!wifiLinkUp() || s_wm.getWebPortalActive() ||
      s_wm.getConfigPortalActive()) {
    return;
  }
  onNetworkConnected();
  WiFi.mode(WIFI_STA);
  s_wm.setConfigPortalBlocking(false);
#ifdef WM_MDNS
  MDNS.end();
  if (MDNS.begin(config::kPortalHostname)) {
    MDNS.addService("http", "tcp", 80);
  }
#endif
  s_wm.startWebPortal();
  Serial.printf("LAN config: http://%s.local or http://%s\n",
                config::kPortalHostname, WiFi.localIP().toString().c_str());
}

void stopLanWebPortal() {
  if (!s_wm.getWebPortalActive()) {
    return;
  }
  s_wm.stopWebPortal();
#ifdef WM_MDNS
  MDNS.end();
#endif
}

/** Counted in the WiFi event task: searches that did not find the network being
 *  joined. */
volatile uint8_t s_ap_misses = 0;

void onStaConnected(WiFiEvent_t, WiFiEventInfo_t) {
  wifi_config_t conf = {};
  if (esp_wifi_get_config(WIFI_IF_STA, &conf) != ESP_OK) {
    return;
  }
  // The ESP-IDF fields have no room for a NUL at maximum length.
  LinkCredentials link = {};
  memcpy(link.ssid, conf.sta.ssid, sizeof(conf.sta.ssid));
  memcpy(link.password, conf.sta.password, sizeof(conf.sta.password));
  portENTER_CRITICAL(&s_link_mux);
  s_link = link;
  portEXIT_CRITICAL(&s_link_mux);
}

void onStaDisconnected(WiFiEvent_t, WiFiEventInfo_t info) {
  if (info.wifi_sta_disconnected.reason == WIFI_REASON_NO_AP_FOUND) {
    s_ap_misses = s_ap_misses + 1;
  }
}

/** Restart the radio in STA mode, dropping any connection attempt in progress. */
void restartSta() {
  WiFi.setAutoReconnect(false);  // would keep retrying the previous network
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  delay(400);
  WiFi.mode(WIFI_STA);
  delay(50);
  WiFi.setTxPower(WIFI_POWER_8_5dBm);  // needs a started interface
  WiFi.setSleep(WIFI_PS_NONE);
}

void connectingTick() {
  bootButtonPollLongPress();
  statusScreenConnectingTick();
  delay(config::kWifiConnectingFrameMs);
}

/** Scan and fill rssi[] with the strongest signal of each saved network. */
void scanSavedNetworks(int* rssi) {
  std::fill(rssi, rssi + networks::count(), networks::kNotSeen);

  // scanComplete() reports failure after 6 s, but a full scan can take slightly
  // longer and still delivers its results, so wait on our own timeout.
  const unsigned long start_ms = millis();
  int16_t found = WiFi.scanNetworks(true);
  if (found != WIFI_SCAN_FAILED) {
    do {
      connectingTick();
      found = WiFi.scanComplete();
    } while (found < 0 && millis() - start_ms < config::kWifiScanTimeoutMs);
  }
  Serial.printf("WiFi scan: %d networks in %lu ms\n", found, millis() - start_ms);
  for (int16_t i = 0; i < found; ++i) {
    const int index = networks::find(WiFi.SSID(i).c_str());
    if (index >= 0) {
      rssi[index] = std::max(rssi[index], static_cast<int>(WiFi.RSSI(i)));
    }
  }
  WiFi.scanDelete();
}

bool tryConnectWithUi(const networks::Network& network, int rssi) {
  if (rssi == networks::kNotSeen) {
    Serial.printf("WiFi trying %s (not in scan, may be hidden)\n", network.ssid);
  } else {
    Serial.printf("WiFi trying %s (%d dBm)\n", network.ssid, rssi);
  }
  statusScreenConnectingBegin(network.ssid);
  s_ap_misses = 0;
  WiFi.setAutoReconnect(true);  // retries transient failures during the wait
  WiFi.begin(network.ssid, network.password);

  const unsigned long start_ms = millis();
  while (millis() - start_ms < config::kWifiConnectAttemptMs) {
    if (wifiLinkUp()) {
      return true;
    }
    // A hidden network only shows up when it answers a probe for its name, and one
    // search easily misses that: let auto-reconnect search again before moving on.
    // With no other network to try, use the whole timeout.
    if (networks::count() > 1 && s_ap_misses >= config::kWifiMaxApMisses) {
      Serial.printf("WiFi %s not found\n", network.ssid);
      return false;
    }
    connectingTick();
  }
  return wifiLinkUp();
}

/** Join the strongest saved network in range and switch to its location. */
bool connectSavedNetwork() {
  if (networks::count() == 0) {
    return false;
  }

  // Keep rescanning for a while: after a power cut the router boots slower than
  // this device does. Always rescan at least once, even if searching for many
  // absent networks used up the time.
  constexpr unsigned long kGiveUpMs =
      config::kWifiConnectAttempts * config::kWifiConnectAttemptMs;
  const unsigned long start_ms = millis();
  uint8_t rounds = 0;
  restartSta();
  do {
    statusScreenConnectingBegin("network");

    int rssi[config::kMaxSavedNetworks];
    size_t order[config::kMaxSavedNetworks];
    scanSavedNetworks(rssi);
    networks::connectOrder(rssi, order);

    for (size_t i = 0; i < networks::count(); ++i) {
      if (tryConnectWithUi(networks::at(order[i]), rssi[order[i]])) {
        onNetworkConnected();
        return true;
      }
      restartSta();
    }
  } while (++rounds < 2 || millis() - start_ms < kGiveUpMs);

  return false;
}

bool openConfigPortal() {
  stopLanWebPortal();
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  delay(50);
  refreshPortalParamValues();
  statusScreenPortal();
  s_wm.setConfigPortalBlocking(false);
  s_wm.startConfigPortal(config::kPortalApName);
  while (s_wm.getConfigPortalActive()) {
    bootButtonPollLongPress();
    if (s_wm.process()) {
      return true;
    }
    delay(10);
  }
  return wifiLinkUp();
}

}  // namespace

String wifiConnectedSsid() {
  return wifiLinkUp() ? String(linkCredentials().ssid) : String();
}

bool wifiShowsSetupScreenOnBoot() {
  if (s_force_config_portal) {
    return true;
  }
  Preferences prefs;
  if (!prefs.begin(kWifiPrefsNamespace, true)) {
    return false;
  }
  const bool pending = prefs.getBool(kPrefsForcePortalKey, false);
  prefs.end();
  return pending;
}

bool wifiBootButtonPressed() {
  return digitalRead(config::kBootPin) == LOW;
}

void bootButtonInit() { initBootButton(); }

bool bootButtonConsumeTap() {
  portENTER_CRITICAL(&s_boot_mux);
  const bool tap = s_boot_tap_pending;
  if (tap) {
    s_boot_tap_pending = false;
  }
  portEXIT_CRITICAL(&s_boot_mux);
  return tap;
}

void bootButtonPollLongPress() {
  if (wifiBootButtonPressed()) {
    portENTER_CRITICAL(&s_boot_mux);
    if (!s_boot_is_down) {
      s_boot_is_down = true;
      s_boot_down_ms = millis();
    }
    const unsigned long down_ms = s_boot_down_ms;
    portEXIT_CRITICAL(&s_boot_mux);

    if (!s_long_press_handled &&
        millis() - down_ms >= config::kBootResetHoldMs) {
      s_long_press_handled = true;
      Serial.println("BOOT held — resetting WiFi");
      wifiResetCredentialsAndReboot();
    }
  } else {
    portENTER_CRITICAL(&s_boot_mux);
    s_boot_is_down = false;
    portEXIT_CRITICAL(&s_boot_mux);
    s_long_press_handled = false;
  }
}

void wifiResetCredentialsAndReboot() {
  resetWifiCredentials();
  statusScreenWifiReset();
  delay(800);
  esp_restart();
}

bool wifiReconnect() {
  initBootButton();
  Serial.println("WiFi reconnecting...");
  return connectSavedNetwork();
}

void wifiLoop() {
  ensureWifiManager();
  if (wifiLinkUp()) {
    if (!s_wm.getWebPortalActive() && !s_wm.getConfigPortalActive()) {
      startLanWebPortal();
    }
    if (s_wm.getWebPortalActive() || s_wm.getConfigPortalActive()) {
      bootButtonPollLongPress();
      s_wm.process();
    }
  } else {
    stopLanWebPortal();
  }
}

bool wifiSetupConnect() {
  initBootButton();
  ensureWifiManager();

  const bool force_portal = consumeForceConfigPortal();
  WiFi.setAutoReconnect(false);

  if (force_portal) {
    eraseWifiCredentials();
    WiFi.mode(WIFI_OFF);
    delay(100);
  }

  if (force_portal) {
    Serial.println("Opening WiFi setup portal (after reset)");
    if (openConfigPortal() && wifiLinkUp()) {
      WiFi.setAutoReconnect(true);
      Serial.printf("Connected: %s  IP %s\n", wifiConnectedSsid().c_str(),
                    WiFi.localIP().toString().c_str());
      return true;
    }
    Serial.println("WiFi connection failed");
    statusScreenConnectFailed();
    return false;
  }

  importLegacyCredentials();
  Serial.println("Connecting to WiFi (portal opens if needed)...");

  if (wifiLinkUp()) {
    WiFi.setAutoReconnect(true);
    Serial.printf("Connected: %s  IP %s\n", wifiConnectedSsid().c_str(),
                  WiFi.localIP().toString().c_str());
    return true;
  }

  if (connectSavedNetwork()) {
    WiFi.setAutoReconnect(true);
    Serial.printf("Connected: %s  IP %s\n", wifiConnectedSsid().c_str(),
                  WiFi.localIP().toString().c_str());
    return true;
  }

  if (storedWifiCredentials()) {
    Serial.println("Saved WiFi could not connect — opening setup portal");
  } else {
    Serial.println("No saved WiFi — opening setup portal");
  }

  if (openConfigPortal() && wifiLinkUp()) {
    WiFi.setAutoReconnect(true);
    Serial.printf("Connected: %s  IP %s\n", wifiConnectedSsid().c_str(),
                  WiFi.localIP().toString().c_str());
    return true;
  }

  Serial.println("WiFi connection failed");
  statusScreenConnectFailed();
  return false;
}
