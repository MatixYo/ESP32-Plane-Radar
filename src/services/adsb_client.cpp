#include "services/adsb_client.h"

#include "platform.h"

#if defined(ESP8266)
#include <ESP8266HTTPClient.h>
#include <WiFiClientSecureBearSSL.h>
#else
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#endif

#include <ArduinoJson.h>

#if PLANE_RADAR_HAS_RTOS
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#endif

#include <cstring>

#include "config.h"
#include "services/http_body_framing.h"

namespace services::adsb {

namespace {

constexpr char kApiBase[] = "https://opendata.adsb.fi/api/v3/lat/";
constexpr float kKmPerNm = 1.852f;
constexpr int kConnectTimeoutMs = 5000;  // TLS handshake needs room
constexpr unsigned long kRequestTimeoutMs = 6000;
/** HTTPC_ERROR_CONNECTION_REFUSED on ESP32, _FAILED on ESP8266; both -1. */
constexpr int kHttpErrorConnectFailed = -1;

#if defined(ESP8266)
using SecureClient = BearSSL::WiFiClientSecure;
/**
 * BearSSL's receive buffer must hold the largest TLS record the server sends.
 * adsb.fi sits behind Cloudflare, which ignores max-fragment-length
 * negotiation, so in theory that is 16 KB -- too much RAM next to everything
 * else. In practice Cloudflare's dynamic record sizing keeps records under
 * ~1.4 KB for responses this small, the largest being the ~2.5 KB certificate
 * message. Start small; if a record ever overflows (BR_ERR_TOO_LARGE), switch
 * to the full size for good.
 */
constexpr int kTlsRxBufferSmallBytes = 4096 + 325;
constexpr int kTlsRxBufferFullBytes = 16384 + 325;
constexpr int kTlsTxBufferBytes = 512;
bool s_tls_full_rx_buffer = false;
#else
using SecureClient = WiFiClientSecure;
#endif

Aircraft s_aircraft[kMaxAircraft];
size_t s_aircraft_count = 0;
unsigned long s_last_update_ms = 0;
PollFn s_poll_fn = nullptr;

#if PLANE_RADAR_HAS_RTOS
SemaphoreHandle_t s_mutex = nullptr;

void lock() {
  if (s_mutex != nullptr) {
    xSemaphoreTake(s_mutex, portMAX_DELAY);
  }
}

void unlock() {
  if (s_mutex != nullptr) {
    xSemaphoreGive(s_mutex);
  }
}
#else
// Single-threaded (ESP8266): fetch and render never overlap.
void lock() {}
void unlock() {}
#endif

/** Publish parsed aircraft to the shared buffer atomically. */
void publish(const Aircraft* src, size_t count) {
  lock();
  for (size_t i = 0; i < count; ++i) {
    s_aircraft[i] = src[i];
  }
  s_aircraft_count = count;
  s_last_update_ms = millis();  // base time for dead-reckoning
  unlock();
}

void pollNetwork() {
  if (s_poll_fn != nullptr) {
    s_poll_fn();
  }
}

int performGetWithPoll(HTTPClient& http) {
#if !defined(ESP8266)
  http.setConnectTimeout(kConnectTimeoutMs);
#endif
  const unsigned long deadline = millis() + kRequestTimeoutMs;
  while (millis() < deadline) {
    pollNetwork();
    const int code = http.GET();
    if (code > 0) {
      return code;
    }
    if (code != kHttpErrorConnectFailed &&
        code != HTTPC_ERROR_NOT_CONNECTED) {
      return code;
    }
    delay(5);
  }
  return HTTPC_ERROR_READ_TIMEOUT;
}

/**
 * Pumps the socket one byte at a time, in blocks, without buffering the whole
 * response.
 *
 * Each refill runs the network poll callback, which is why HTTPClient's own
 * body readers (getString/writeToStream) can't be used here -- they block
 * without giving the fetch task a chance to poll. That also means they can't
 * de-chunk for us, so the wire image comes out raw and BodyFramer unwraps it.
 *
 * Where the body ends is BodyFramer's business, not this class's: it stops
 * pulling at the right byte. Reading a little past that point into buffer_ is
 * harmless while the connection is torn down after every fetch.
 */
class PollingSocketSource {
 public:
  PollingSocketSource(HTTPClient& http, WiFiClient& stream,
                      unsigned long deadline)
      : http_(&http), stream_(&stream), deadline_(deadline) {}

  /** Next raw byte, or -1 once the socket closes or the deadline passes. */
  int read() {
    if (pos_ >= len_ && !refill()) {
      return -1;
    }
    return static_cast<unsigned char>(buffer_[pos_++]);
  }

 private:
  bool refill() {
    pos_ = 0;
    len_ = 0;
    while (millis() < deadline_) {
      pollNetwork();
      const int available = stream_->available();
      if (available > 0) {
        const int to_read = available > static_cast<int>(sizeof(buffer_))
                                ? static_cast<int>(sizeof(buffer_))
                                : available;
        const int read_bytes = stream_->readBytes(buffer_, to_read);
        if (read_bytes > 0) {
          len_ = static_cast<size_t>(read_bytes);
          return true;
        }
      }
      if (!http_->connected() && stream_->available() <= 0) {
        break;  // server closed and the socket is drained
      }
      delay(1);
    }
    return false;
  }

  HTTPClient* http_;
  WiFiClient* stream_;
  unsigned long deadline_;
  char buffer_[512];
  size_t pos_ = 0;
  size_t len_ = 0;
};

using BodyReader = services::http::BodyFramer<PollingSocketSource>;

/**
 * BodyReader plus one character of push-back, so the element loop can look at
 * the next non-space byte and hand it back to the JSON parser.
 * Implements the read()/readBytes() pair ArduinoJson expects of a reader.
 */
class ElementReader {
 public:
  explicit ElementReader(BodyReader& body) : body_(&body) {}

  int read() {
    if (pending_ >= 0) {
      const int c = pending_;
      pending_ = -1;
      return c;
    }
    return body_->read();
  }

  size_t readBytes(char* out, size_t length) {
    size_t n = 0;
    while (n < length) {
      const int c = read();
      if (c < 0) {
        break;
      }
      out[n++] = static_cast<char>(c);
    }
    return n;
  }

  void unread(int c) { pending_ = c; }

  /** Next byte that isn't JSON whitespace, or -1 at end of stream. */
  int readNonSpace() {
    for (;;) {
      const int c = read();
      if (c != ' ' && c != '\n' && c != '\r' && c != '\t') {
        return c;
      }
    }
  }

  /**
   * Consume the stream up to and including the `[` that opens the top-level
   * "ac" array. adsb.fi sends "ac" first, so this skips only a few bytes.
   */
  bool seekAircraftArray() {
    static const char kKey[] = "\"ac\"";
    constexpr size_t kKeyLen = sizeof(kKey) - 1;
    size_t matched = 0;
    while (matched < kKeyLen) {
      const int c = read();
      if (c < 0) {
        return false;
      }
      if (c == kKey[matched]) {
        ++matched;
      } else {
        matched = (c == kKey[0]) ? 1 : 0;
      }
    }
    return readNonSpace() == ':' && readNonSpace() == '[';
  }

 private:
  BodyReader* body_;
  int pending_ = -1;
};

#if defined(ESP8266)
/** After a failed fetch: grow the TLS receive buffer if a record overflowed. */
void noteTlsError(SecureClient& client) {
  const int err = client.getLastSSLError();
  if (err == BR_ERR_TOO_LARGE && !s_tls_full_rx_buffer) {
    s_tls_full_rx_buffer = true;
    Serial.println("adsb: TLS record too large -- using 16 KB buffer from now on");
  } else if (err != 0) {
    Serial.printf("adsb: TLS error %d, free heap %u\n", err,
                  static_cast<unsigned>(ESP.getFreeHeap()));
  }
}
#endif

float kmToNauticalMiles(float km) { return km / kKmPerNm; }

bool readJsonFloat(const JsonObject& obj, const char* key, float* out) {
  if (obj[key].is<float>() || obj[key].is<double>() || obj[key].is<int>()) {
    *out = obj[key].as<float>();
    return true;
  }
  return false;
}

float pickNoseHeading(const JsonObject& plane) {
  float v = 0.0f;
  if (readJsonFloat(plane, "true_heading", &v)) {
    return v;
  }
  if (readJsonFloat(plane, "mag_heading", &v)) {
    return v;
  }
  if (readJsonFloat(plane, "track", &v)) {
    return v;
  }
  if (readJsonFloat(plane, "dir", &v)) {
    return v;
  }
  return 0.0f;
}

float pickTrackHeading(const JsonObject& plane) {
  float v = 0.0f;
  if (readJsonFloat(plane, "track", &v)) {
    return v;
  }
  if (readJsonFloat(plane, "true_heading", &v)) {
    return v;
  }
  if (readJsonFloat(plane, "mag_heading", &v)) {
    return v;
  }
  if (readJsonFloat(plane, "dir", &v)) {
    return v;
  }
  return 0.0f;
}

float pickGroundSpeed(const JsonObject& plane) {
  float v = 0.0f;
  if (readJsonFloat(plane, "gs", &v)) {
    return v;
  }
  if (readJsonFloat(plane, "tas", &v)) {
    return v;
  }
  if (readJsonFloat(plane, "ias", &v)) {
    return v;
  }
  return 0.0f;
}

bool isOnGround(const JsonObject& plane) {
  if (!plane["alt_baro"].is<const char*>()) {
    return false;
  }
  return strcmp(plane["alt_baro"].as<const char*>(), "ground") == 0;
}

void copyJsonStringTrimmed(const JsonObject& obj, const char* key, char* out,
                           size_t out_len) {
  out[0] = '\0';
  if (out_len == 0 || !obj[key].is<const char*>()) {
    return;
  }
  const char* s = obj[key].as<const char*>();
  size_t n = strnlen(s, out_len - 1);
  while (n > 0 && s[n - 1] == ' ') {
    --n;
  }
  memcpy(out, s, n);
  out[n] = '\0';
}

void formatAltitudeTag(const JsonObject& plane, char* out, size_t out_len) {
  out[0] = '\0';
  if (out_len == 0) {
    return;
  }

  if (plane["alt_baro"].is<const char*>()) {
    const char* s = plane["alt_baro"].as<const char*>();
    if (strcmp(s, "ground") == 0) {
      strncpy(out, "GND", out_len - 1);
      out[out_len - 1] = '\0';
      return;
    }
  }

  float alt = 0.0f;
  if (readJsonFloat(plane, "alt_baro", &alt) ||
      readJsonFloat(plane, "alt_geom", &alt)) {
    snprintf(out, out_len, "%d ft", static_cast<int>(lroundf(alt)));
  }
}

void fillTagFields(Aircraft* ac, const JsonObject& plane) {
  copyJsonStringTrimmed(plane, "flight", ac->callsign, sizeof(ac->callsign));
  if (ac->callsign[0] == '\0') {
    copyJsonStringTrimmed(plane, "hex", ac->callsign, sizeof(ac->callsign));
  }

  copyJsonStringTrimmed(plane, "t", ac->type, sizeof(ac->type));
  formatAltitudeTag(plane, ac->alt, sizeof(ac->alt));
}

}  // namespace

void init() {
#if PLANE_RADAR_HAS_RTOS
  if (s_mutex == nullptr) {
    s_mutex = xSemaphoreCreateMutex();
  }
#endif
}

void setPollFn(PollFn fn) { s_poll_fn = fn; }

size_t aircraftCount() { return s_aircraft_count; }

const Aircraft* aircraftList() { return s_aircraft; }

unsigned long lastUpdateMs() { return s_last_update_ms; }

size_t snapshotAircraft(Aircraft* out, size_t max_out,
                        unsigned long* out_last_update_ms) {
  lock();
  const size_t count =
      s_aircraft_count < max_out ? s_aircraft_count : max_out;
  for (size_t i = 0; i < count; ++i) {
    out[i] = s_aircraft[i];
  }
  if (out_last_update_ms != nullptr) {
    *out_last_update_ms = s_last_update_ms;
  }
  unlock();
  return count;
}

bool fetchUpdate(double center_lat, double center_lon, float fetch_radius_km) {
  const float dist_nm = kmToNauticalMiles(fetch_radius_km);

  String url = kApiBase;
  url += String(center_lat, 6);
  url += "/lon/";
  url += String(center_lon, 6);
  url += "/dist/";
  url += String(dist_nm, 1);

  // Keep only the fields we render; the rest never reaches RAM. The filter
  // applies to one element of "ac" at a time (see the parse loop below).
  JsonDocument filter;
  JsonObject f = filter.to<JsonObject>();
  for (const char* key :
       {"lat", "lon", "true_heading", "mag_heading", "track", "dir", "gs",
        "tas", "ias", "alt_baro", "alt_geom", "seen_pos", "flight", "hex", "t",
        "category"}) {
    f[key] = true;
  }

  SecureClient client;
  client.setInsecure();
#if defined(ESP8266)
  client.setBufferSizes(
      s_tls_full_rx_buffer ? kTlsRxBufferFullBytes : kTlsRxBufferSmallBytes,
      kTlsTxBufferBytes);
#endif

  HTTPClient http;
  if (!http.begin(client, url)) {
    Serial.println("adsb: http.begin failed");
    return false;
  }

  // HTTPClient only records Transfer-Encoding in the collected headers when
  // it is asked for up front; _transferEncoding itself is private.
  static const char* kWantedHeaders[] = {"Transfer-Encoding"};
  http.collectHeaders(kWantedHeaders, 1);

  http.setTimeout(kRequestTimeoutMs);
  const int code = performGetWithPoll(http);
  if (code != HTTP_CODE_OK) {
    Serial.printf("adsb: HTTP %d\n", code);
#if defined(ESP8266)
    noteTlsError(client);
#endif
    http.end();
    return false;
  }

  WiFiClient* stream = http.getStreamPtr();
  if (stream == nullptr) {
    Serial.println("adsb: no response stream");
    http.end();
    return false;
  }

  // On HTTP/1.1 the CDN answers with Transfer-Encoding: chunked, and
  // getStreamPtr() hands back the raw socket -- chunk sizes and all. BodyFramer
  // strips that framing back off.
  const services::http::BodyFraming framing =
      http.header("Transfer-Encoding").equalsIgnoreCase("chunked")
          ? services::http::BodyFraming::kChunked
          : services::http::BodyFraming::kIdentity;

  PollingSocketSource source(http, *stream, millis() + kRequestTimeoutMs);
  BodyReader body(source, framing, http.getSize());
  ElementReader reader(body);

  // Parse the "ac" array one aircraft at a time instead of deserializing the
  // whole response: memory stays at one aircraft's worth of JSON no matter how
  // busy the sky is (the full document is several KB per dozen aircraft, too
  // much next to TLS on the ESP8266).
  //
  // Parse into a separate buffer, then publish atomically so a reader on
  // another thread never sees a half-updated list. Static: too big for the
  // ESP8266's 4 KB stack.
  static Aircraft parsed[kMaxAircraft];
  size_t n = 0;
  bool ok = reader.seekAircraftArray();
  if (!ok) {
    if (body.framingError()) {
      Serial.println("adsb: malformed chunked body");
    } else if (body.bytesRead() == 0) {
      Serial.println("adsb: empty response");
    } else {
      Serial.println("adsb: no \"ac\" array in response");
    }
  }

  JsonDocument doc;
  int next = ok ? reader.readNonSpace() : ']';
  if (next != ']') {
    reader.unread(next);
  }
  while (ok && next != ']' && n < kMaxAircraft) {
    const DeserializationError err =
        deserializeJson(doc, reader, DeserializationOption::Filter(filter));
    if (err) {
      if (body.framingError()) {
        Serial.println("adsb: malformed chunked body");
      } else {
        Serial.printf("adsb: JSON parse error: %s\n", err.c_str());
      }
      ok = false;
      break;
    }

    const JsonObject plane = doc.as<JsonObject>();
    next = reader.readNonSpace();
    if (next != ',' && next != ']') {
      Serial.println("adsb: malformed \"ac\" array");
      ok = false;
      break;
    }

    if (!plane["lat"].is<float>() || !plane["lon"].is<float>()) {
      continue;
    }
    if (isOnGround(plane) && !config::kAdsbShowGroundAircraft) {
      continue;
    }

    parsed[n].lat = plane["lat"].as<float>();
    parsed[n].lon = plane["lon"].as<float>();
    parsed[n].nose_deg = pickNoseHeading(plane);
    parsed[n].track_deg = pickTrackHeading(plane);
    parsed[n].gs_knots = pickGroundSpeed(plane);

    // seen_pos: seconds since this position was measured. Use it as the
    // dead-reckoning age offset, capped so a very stale fix isn't flung far.
    float seen_pos = 0.0f;
    readJsonFloat(plane, "seen_pos", &seen_pos);
    if (seen_pos < 0.0f) seen_pos = 0.0f;
    if (seen_pos > 30.0f) seen_pos = 30.0f;
    parsed[n].pos_age_ms = static_cast<uint32_t>(seen_pos * 1000.0f);

    fillTagFields(&parsed[n], plane);
    ++n;
  }

  // Read off the rest of the message so the socket sits at its end. Not needed
  // while every fetch builds its own connection, but a prerequisite for ever
  // reusing one. Skipped when the list is full (the rest is just discarded).
  if (ok && next == ']') {
    body.drain();
  }
#if defined(ESP8266)
  if (!ok) {
    noteTlsError(client);
  }
#endif
  http.end();
  if (!ok) {
    return false;
  }

  publish(parsed, n);
  Serial.printf("adsb: %u aircraft\n", static_cast<unsigned>(n));
  return true;
}

}  // namespace services::adsb
