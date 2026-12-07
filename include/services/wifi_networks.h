#pragma once

#include <cstddef>

namespace services::wifi_networks {

constexpr size_t kMaxSsidLen = 32;
constexpr size_t kMaxPasswordLen = 64;

/** rssi[] value for a saved network that the scan did not see. */
constexpr int kNotSeen = -1000;

/** One saved Wi-Fi network and the radar center to use while connected to it. */
struct Network {
  char ssid[kMaxSsidLen + 1];
  char password[kMaxPasswordLen + 1];
  double lat;
  double lon;
};

/** Load the list from NVS. Call once before WiFi setup. */
void init();

/** False until the list is first written; firmware before multi-network support
 *  kept its only network in the ESP-IDF Wi-Fi config instead. */
bool hasStoredList();

/** Saved networks, most recently used first. */
size_t count();
const Network& at(size_t index);
/** Index of ssid (case-sensitive), or -1. */
int find(const char* ssid);

/** SSID 1-32 bytes; password empty (open network) or 8-64 bytes. */
bool validCredentials(const char* ssid, const char* password);

/** Add or replace a network and move it to the front. When the list is full the
 *  least recently used network is dropped. */
bool save(const char* ssid, const char* password, double lat, double lon);
bool setLocation(const char* ssid, double lat, double lon);
/** Move a network to the front after connecting to it. */
void markUsed(const char* ssid);
bool remove(const char* ssid);
void clear();

/** Fill order[] with list indices in the order to try them: seen networks by
 *  signal strength, then unseen ones (may be hidden) by last use. Both arrays
 *  hold count() entries. */
void connectOrder(const int* rssi, size_t* order);

}  // namespace services::wifi_networks
