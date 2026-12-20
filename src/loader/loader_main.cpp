/**
 * Minimal OTA loader for the GeekMagic SmallTV (env `smalltv-loader`).
 *
 * The stock GIFTV firmware reserves most of the flash for its GIF storage, so
 * its web updater rejects the full Plane Radar image ("Not Enough Space").
 * This loader is small enough to fit; once running, it uses Plane Radar's
 * flash layout (~3 MB update space), so the full firmware can be uploaded
 * through it in a second step.
 *
 * Wi-Fi: tries the network saved on the device for 15 s, otherwise opens the
 * open access point "PlaneRadar-Loader". Upload page: http://<ip>/update
 * (http://192.168.4.1/update on the access point).
 *
 * Compiled only into the loader env (see build_src_filter in platformio.ini).
 */
#if defined(PLANE_RADAR_LOADER)

#include <Arduino.h>
#include <ESP8266HTTPUpdateServer.h>
#include <ESP8266WebServer.h>
#include <ESP8266WiFi.h>

namespace {

constexpr char kApName[] = "PlaneRadar-Loader";
constexpr unsigned long kStaWaitMs = 15000;
constexpr int kBacklightPin = 5;  // LOW = on

ESP8266WebServer s_server(80);
ESP8266HTTPUpdateServer s_updater;

void handleRoot() {
  s_server.send(200, "text/html",
                "<!doctype html><meta name=viewport content='width=device-width'>"
                "<h2>Plane Radar loader</h2>"
                "<p>Upload the full Plane Radar firmware "
                "(<code>firmware.bin</code> from the <code>smalltv</code> build):</p>"
                "<form method=POST action=/update enctype=multipart/form-data>"
                "<input type=file accept=.bin name=firmware> "
                "<input type=submit value=Update></form>");
}

}  // namespace

void setup() {
  Serial.begin(115200);
  // Backlight off: the panel isn't initialised, so there's nothing to show.
  pinMode(kBacklightPin, OUTPUT);
  digitalWrite(kBacklightPin, HIGH);

  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.begin();  // network saved in the SDK config, if any
  const unsigned long deadline = millis() + kStaWaitMs;
  while (WiFi.status() != WL_CONNECTED && millis() < deadline) {
    delay(100);
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.printf("Loader: http://%s/update\n", WiFi.localIP().toString().c_str());
  } else {
    WiFi.mode(WIFI_AP);
    WiFi.softAP(kApName);
    Serial.printf("Loader: join %s, open http://%s/update\n", kApName,
                  WiFi.softAPIP().toString().c_str());
  }

  s_updater.setup(&s_server, "/update");
  s_server.on("/", handleRoot);
  s_server.begin();
}

void loop() {
  s_server.handleClient();
  delay(2);
}

#endif  // PLANE_RADAR_LOADER
