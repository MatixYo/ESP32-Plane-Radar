#include "services/recovery.h"

#include "platform.h"

#if defined(ESP8266)

#include <ArduinoOTA.h>
#include <ESP8266HTTPUpdateServer.h>
#include <ESP8266WebServer.h>
#include <user_interface.h>

#include "config.h"

namespace services::recovery {

namespace {

constexpr uint32_t kRtcMagic = 0x504c5244;  // "PLRD"
/** RTC user memory block (4-byte units; the SDK reserves blocks 0..63). */
constexpr uint32_t kRtcBlock = 96;
constexpr uint32_t kCrashBootsForRecovery = 3;
constexpr unsigned long kStableUptimeMs = 60000;
constexpr unsigned long kRecoveryStaWaitMs = 20000;
constexpr char kRecoveryApName[] = "PlaneRadar-Recovery";

struct RtcState {
  uint32_t magic;
  uint32_t crash_boots;
};

bool s_marked_stable = false;
bool s_ota_started = false;

void writeCrashBoots(uint32_t count) {
  RtcState state{kRtcMagic, count};
  ESP.rtcUserMemoryWrite(kRtcBlock, reinterpret_cast<uint32_t*>(&state),
                         sizeof(state));
}

bool lastResetWasCrash() {
  const rst_info* info = ESP.getResetInfoPtr();
  return info != nullptr && (info->reason == REASON_EXCEPTION_RST ||
                             info->reason == REASON_SOFT_WDT_RST ||
                             info->reason == REASON_WDT_RST);
}

void startOta() {
  ArduinoOTA.setHostname(config::kPortalHostname);
  ArduinoOTA.onStart([]() { Serial.println("OTA: update starting"); });
  ArduinoOTA.onError([](ota_error_t err) {
    Serial.printf("OTA: error %u\n", static_cast<unsigned>(err));
  });
  // No mDNS from ArduinoOTA: WiFiManager already announces plane-radar.local.
  ArduinoOTA.begin(false);
}

[[noreturn]] void runRecovery() {
  Serial.println("RECOVERY MODE: repeated crashes -- app not started");
  writeCrashBoots(0);  // a manual reset after this tries the app again

  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.begin();  // saved network
  const unsigned long deadline = millis() + kRecoveryStaWaitMs;
  while (WiFi.status() != WL_CONNECTED && millis() < deadline) {
    delay(100);
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.printf("Recovery: http://%s/update\n",
                  WiFi.localIP().toString().c_str());
  } else {
    WiFi.mode(WIFI_AP);
    WiFi.softAP(kRecoveryApName);
    Serial.printf("Recovery: join %s, open http://%s/update\n", kRecoveryApName,
                  WiFi.softAPIP().toString().c_str());
  }

  ESP8266WebServer server(80);
  ESP8266HTTPUpdateServer updater;
  updater.setup(&server, "/update");
  server.on("/", [&server]() {
    server.send(200, "text/html",
                "<h1>Plane Radar recovery</h1>"
                "<p>The firmware crashed repeatedly at startup.</p>"
                "<p><a href=\"/update\">Upload firmware</a></p>");
  });
  server.begin();
  startOta();

  for (;;) {
    server.handleClient();
    ArduinoOTA.handle();
    delay(2);
  }
}

}  // namespace

void bootGuard() {
  RtcState state{};
  ESP.rtcUserMemoryRead(kRtcBlock, reinterpret_cast<uint32_t*>(&state),
                        sizeof(state));
  if (state.magic != kRtcMagic) {
    state.crash_boots = 0;  // power-on: RTC memory holds garbage
  }
  const uint32_t crash_boots =
      lastResetWasCrash() ? state.crash_boots + 1 : 0;
  writeCrashBoots(crash_boots);
  if (crash_boots > 0) {
    Serial.printf("Crash reset #%u (%s)\n", static_cast<unsigned>(crash_boots),
                  ESP.getResetReason().c_str());
  }
  if (crash_boots >= kCrashBootsForRecovery) {
    runRecovery();
  }
}

void loop() {
  if (!s_marked_stable && millis() >= kStableUptimeMs) {
    writeCrashBoots(0);
    s_marked_stable = true;
  }
  if (WiFi.status() != WL_CONNECTED) {
    return;
  }
  if (!s_ota_started) {
    startOta();
    s_ota_started = true;
  }
  ArduinoOTA.handle();
}

}  // namespace services::recovery

#else

namespace services::recovery {
void bootGuard() {}
void loop() {}
}  // namespace services::recovery

#endif
