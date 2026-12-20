/**
 * Plane Radar — WiFi setup, then radar UI (GC9A01 round display on the
 * ESP32-C3 build, ST7789 on the GeekMagic SmallTV / ESP8266 build).
 */

#include "platform.h"

#include "config.h"
#include "hardware/display.h"
#include "services/adsb_client.h"
#include "services/radar_location.h"
#include "services/recovery.h"
#include "services/wifi_setup.h"
#include "ui/radar_display.h"
#include "ui/radar_range.h"
#include "ui/status_screens.h"

namespace {

bool g_radar_visible = false;
unsigned long g_wifi_down_since = 0;
unsigned long g_last_reconnect_ms = 0;
unsigned long g_last_redraw_ms = 0;

void showRadarIfConnected() {
  if (WiFi.status() != WL_CONNECTED) {
    g_radar_visible = false;
    return;
  }
  ui::radarDisplayDraw();
  g_radar_visible = true;
}

void onRangeTap() {
  ui::radar::rangeNext();
  char range_label[12];
  ui::radar::formatCurrentRing3Label(range_label, sizeof(range_label));
  Serial.printf("Range: %s (outer ~%.0f km)\n", range_label,
                ui::radar::rangeCurrent().outer_km);

  if (g_radar_visible && WiFi.status() == WL_CONNECTED) {
    ui::radarDisplayDraw();
  }
}

void handleBootButton() {
  bootButtonPollLongPress();
  if (bootButtonConsumeTap()) {
    onRangeTap();
  }
}

void fetchAircraft() {
  services::adsb::fetchUpdate(services::location::lat(),
                              services::location::lon(),
                              ui::radar::fetchRadiusKm());
}

#if PLANE_RADAR_HAS_RTOS
// ADS-B fetch runs on its own task: the HTTPS request blocks for ~1-2 s, and
// keeping it off the main loop lets the radar keep redrawing (dead-reckoned) at
// 4 Hz throughout. The task publishes into the shared aircraft buffer under a
// lock; the render loop reads a snapshot.
void adsbFetchTask(void*) {
  for (;;) {
    if (WiFi.status() == WL_CONNECTED) {
      fetchAircraft();
    }
    vTaskDelay(pdMS_TO_TICKS(config::kAdsbFetchIntervalMs));
  }
}
#else
// No threads (ESP8266): fetch inline from loop(). The radar holds still for
// the ~1-2 s the HTTPS request takes, then catches up by dead-reckoning.
unsigned long g_last_fetch_ms = 0;
bool g_fetched_once = false;

void fetchAircraftIfDue() {
  if (g_fetched_once &&
      millis() - g_last_fetch_ms < config::kAdsbFetchIntervalMs) {
    return;
  }
  g_fetched_once = true;
  g_last_fetch_ms = millis();
  fetchAircraft();
  g_last_redraw_ms = 0;  // show the fresh positions right away
}
#endif

}  // namespace

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println();
  Serial.println("Plane Radar");

  services::recovery::bootGuard();
  bootButtonInit();
  displayInit();
  if (wifiShowsSetupScreenOnBoot()) {
    statusScreenPortal();
  }
  services::location::init();
  ui::radar::rangeInit();
  services::adsb::init();

  const bool connected = wifiSetupConnect();
  // Reserve the frame buffer only now: the Wi-Fi connect and the setup portal
  // need the RAM more (it's tight on the ESP8266), and this is still before
  // the first TLS fetch fragments the heap.
  ui::radarDisplayInit();
  if (connected) {
    showRadarIfConnected();
  }

#if PLANE_RADAR_HAS_RTOS
  // Start the background ADS-B fetch (pinned to core 0, away from the render
  // loop on core 1). It checks Wi-Fi state each cycle.
  xTaskCreatePinnedToCore(adsbFetchTask, "adsb", 16384, nullptr, 1, nullptr, 0);
#endif
  Serial.printf("Free heap after setup: %u\n",
                static_cast<unsigned>(ESP.getFreeHeap()));
}

void loop() {
  services::recovery::loop();
  handleBootButton();
  wifiLoop();

  if (WiFi.status() != WL_CONNECTED) {
    if (g_radar_visible) {
      Serial.println("WiFi lost — will reconnect");
      g_radar_visible = false;
    }

    if (g_wifi_down_since == 0) {
      g_wifi_down_since = millis();
    }

    const unsigned long down_ms = millis() - g_wifi_down_since;
    if (down_ms >= config::kWifiDownGraceMs &&
        millis() - g_last_reconnect_ms >= config::kWifiReconnectIntervalMs) {
      g_last_reconnect_ms = millis();
      if (wifiReconnect()) {
        g_wifi_down_since = 0;
        showRadarIfConnected();
      }
    }
  } else {
    g_wifi_down_since = 0;
#if !PLANE_RADAR_HAS_RTOS
    fetchAircraftIfDue();
#endif
    if (!g_radar_visible) {
      showRadarIfConnected();
    } else if (millis() - g_last_redraw_ms >= config::kRadarRedrawIntervalMs) {
      // Redraw at 4 Hz with dead-reckoned positions; the ADS-B fetch runs on
      // its own task (adsbFetchTask).
      g_last_redraw_ms = millis();
      ui::radarDisplayRefreshAircraft();
    }
  }

  delay(10);
}
