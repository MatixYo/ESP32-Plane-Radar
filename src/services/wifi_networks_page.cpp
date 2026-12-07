#include "services/wifi_networks_page.h"

#include <WebServer.h>
#include <WiFi.h>
#include <esp_system.h>

#include <cstdio>

#include "config.h"
#include "services/radar_location.h"
#include "services/wifi_setup.h"
#include "services/wifi_networks.h"

namespace services::wifi_networks {

const char kPageMenuHtml[] =
    "<form action='/networks' method='get'><button>Saved networks</button></form>"
    "<br/>\n";

namespace {

constexpr char kPageHead[] =
    "<!DOCTYPE html><html lang='en'><head><meta charset='UTF-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<title>Saved networks</title><style>"
    "body{text-align:center;font-family:verdana}"
    ".wrap{text-align:left;display:inline-block;min-width:260px;max-width:500px}"
    "input,button{width:100%;box-sizing:border-box;padding:5px;margin:5px 0;"
    "font-size:1em;border-radius:.3rem}"
    "button{border:0;background:#1fa3ec;color:#fff;line-height:2rem}"
    "button.D{background:#dc3630}h3{overflow-wrap:anywhere}"
    "</style></head><body><div class='wrap'><h1>Saved networks</h1>";

String escapeHtml(const char* text) {
  String out;
  for (const char* p = text; *p != '\0'; ++p) {
    switch (*p) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '"': out += "&quot;"; break;
      case '\'': out += "&#39;"; break;
      default: out += *p; break;
    }
  }
  return out;
}

/** Per-boot secret in every form; other web sites cannot read it, so they cannot
 *  submit the forms from a visitor's browser. */
const String& formToken() {
  static String token;
  if (token.length() == 0) {
    char buf[33];
    snprintf(buf, sizeof(buf), "%08lx%08lx%08lx%08lx",
             static_cast<unsigned long>(esp_random()),
             static_cast<unsigned long>(esp_random()),
             static_cast<unsigned long>(esp_random()),
             static_cast<unsigned long>(esp_random()));
    token = buf;
  }
  return token;
}

/** Only answer to the device's own names: a foreign host name that resolves here
 *  (DNS rebinding) would let another web site read the page and its token. */
bool checkHost(WebServer& server) {
  String host = server.hostHeader();
  const int port = host.indexOf(':');
  if (port >= 0) {
    host = host.substring(0, port);
  }
  if (host.equalsIgnoreCase(config::kPortalHostUrl) ||
      host.equalsIgnoreCase(config::kPortalHostname) ||
      host == config::kPortalIp || host == WiFi.localIP().toString()) {
    return true;
  }
  server.send(403, "text/plain", "Open this page by the device's IP address.");
  return false;
}

bool checkPost(WebServer& server) {
  if (!checkHost(server)) {
    return false;
  }
  if (server.arg("token") != formToken()) {
    server.send(403, "text/plain", "Form expired. Reload the page and try again.");
    return false;
  }
  return true;
}

void appendFormStart(String& page, const char* action) {
  page += "<form method='POST' action='";
  page += action;
  page += "'><input type='hidden' name='token' value='" + formToken() + "'>";
}

void appendLocationInputs(String& page, const char* lat, const char* lon) {
  page += "<label>Latitude (deg)<input name='lat' type='number' step='0.000001' "
          "required value='";
  page += lat;
  page += "'></label><label>Longitude (deg)<input name='lon' type='number' "
          "step='0.000001' required value='";
  page += lon;
  page += "'></label>";
}

void sendPage(WebServer& server) {
  const String connected = wifiConnectedSsid();

  String page;
  page.reserve(2048 + count() * 1024);
  page += kPageHead;
  if (count() == 0) {
    page += "<p>No saved networks.</p>";
  }
  for (size_t i = 0; i < count(); ++i) {
    const Network& network = at(i);
    const String ssid = escapeHtml(network.ssid);
    char lat[16];
    char lon[16];
    snprintf(lat, sizeof(lat), "%.6f", network.lat);
    snprintf(lon, sizeof(lon), "%.6f", network.lon);
    page += "<h3>" + ssid;
    page += connected == network.ssid ? " (connected)</h3>" : "</h3>";
    appendFormStart(page, "/networks/location");
    page += "<input type='hidden' name='ssid' value='" + ssid + "'>";
    appendLocationInputs(page, lat, lon);
    page += "<button>Save location</button></form>";
    appendFormStart(page, "/networks/forget");
    page += "<input type='hidden' name='ssid' value='" + ssid + "'>"
            "<button class='D'>Forget</button></form><hr>";
  }

  // Passwords are write-only: they are never sent back to the browser.
  page += "<h2>Add a network</h2><p>Saved without connecting, so it does not need "
          "to be in range.";
  if (count() == config::kMaxSavedNetworks) {
    page += " The list is full: adding one drops the last network above.";
  }
  page += "</p>";
  appendFormStart(page, "/networks/add");
  page += "<label>SSID<input name='ssid' maxlength='32' autocapitalize='none' "
          "autocorrect='off' required></label>"
          "<label>Password<input name='password' type='password' maxlength='64'>"
          "</label>";
  appendLocationInputs(page, "", "");
  page += "<button>Add</button></form><hr>"
          "<form action='/' method='get'><button>Back</button></form>"
          "</div></body></html>";
  server.send(200, "text/html", page);
}

void redirectToPage(WebServer& server) {
  server.sendHeader("Location", "/networks");
  server.send(303);
}

/** Plain-text error; the browser's back button returns to the filled-in form. */
void sendError(WebServer& server, int code, const char* message) {
  server.send(code, "text/plain", message);
}

bool parseLocationArgs(WebServer& server, double* lat, double* lon) {
  if (location::parse(server.arg("lat").c_str(), server.arg("lon").c_str(), lat,
                      lon)) {
    return true;
  }
  sendError(server, 400, "Invalid latitude or longitude.");
  return false;
}

}  // namespace

void registerPage(WebServer& server, void (*on_changed)()) {
  server.on("/networks", HTTP_GET, [&server]() {
    if (checkHost(server)) {
      sendPage(server);
    }
  });

  server.on("/networks/location", HTTP_POST, [&server, on_changed]() {
    if (!checkPost(server)) {
      return;
    }
    double lat = 0.0;
    double lon = 0.0;
    if (!parseLocationArgs(server, &lat, &lon)) {
      return;
    }
    if (!setLocation(server.arg("ssid").c_str(), lat, lon)) {
      sendError(server, 500, "Could not save the location.");
      return;
    }
    on_changed();
    redirectToPage(server);
  });

  server.on("/networks/forget", HTTP_POST, [&server, on_changed]() {
    if (!checkPost(server)) {
      return;
    }
    if (!remove(server.arg("ssid").c_str())) {
      sendError(server, 500, "Could not forget the network.");
      return;
    }
    on_changed();
    redirectToPage(server);
  });

  server.on("/networks/add", HTTP_POST, [&server, on_changed]() {
    if (!checkPost(server)) {
      return;
    }
    const String ssid = server.arg("ssid");
    const String password = server.arg("password");
    if (!validCredentials(ssid.c_str(), password.c_str())) {
      sendError(server, 400,
                "SSID must be 1-32 bytes; password must be empty or 8-64 bytes.");
      return;
    }
    double lat = 0.0;
    double lon = 0.0;
    if (!parseLocationArgs(server, &lat, &lon)) {
      return;
    }
    if (!save(ssid.c_str(), password.c_str(), lat, lon)) {
      sendError(server, 500, "Could not save the network.");
      return;
    }
    on_changed();
    redirectToPage(server);
  });
}

}  // namespace services::wifi_networks
