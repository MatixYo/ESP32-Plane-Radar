#include "services/wifi_networks.h"

#include <Arduino.h>
#include <Preferences.h>
#include <nvs_flash.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "config.h"

namespace services::wifi_networks {

namespace {

constexpr char kPrefsNamespace[] = "wifinets";
constexpr char kPrefsListKey[] = "list";
/** NVS partition beyond the merged firmware image, so that flashing one at 0x0
 *  keeps the list (see partitions/plane_radar.csv). */
constexpr char kSettingsPartition[] = "settings";
/** Bump when Network changes layout, and convert older lists in readList(): lists
 *  with an unknown version are ignored, which loses the user's networks. */
constexpr uint8_t kListVersion = 1;

/** NVS blob: header plus the first `count` networks. */
struct StoredList {
  uint8_t version;
  uint8_t count;
  Network networks[config::kMaxSavedNetworks];
};

// Lists written by released firmware have exactly this layout.
static_assert(kListVersion == 1 && offsetof(StoredList, networks) == 8 &&
                  sizeof(Network) == 120 && offsetof(Network, password) == 33 &&
                  offsetof(Network, lat) == 104 && offsetof(Network, lon) == 112,
              "Saved network layout changed: convert existing lists in readList()");

StoredList s_list = {kListVersion, 0, {}};
/** kSettingsPartition, or nullptr for the default NVS partition when only the app
 *  was updated and the partition table is still an older one. */
const char* s_partition = nullptr;
bool s_has_stored_list = false;

size_t storedSize(size_t count) {
  return offsetof(StoredList, networks) + count * sizeof(Network);
}

bool persist() {
  Preferences prefs;
  if (!prefs.begin(kPrefsNamespace, false, s_partition)) {
    Serial.println("Saved networks: NVS open failed");
    return false;
  }
  const size_t size = storedSize(s_list.count);
  const bool ok = prefs.putBytes(kPrefsListKey, &s_list, size) == size;
  prefs.end();
  if (!ok) {
    Serial.println("Saved networks: NVS write failed");
    return false;
  }
  s_has_stored_list = true;
  return true;
}

void moveToFront(size_t index) {
  std::rotate(s_list.networks, s_list.networks + index,
              s_list.networks + index + 1);
}

bool initSettingsPartition() {
  esp_err_t err = nvs_flash_init_partition(kSettingsPartition);
  if (err == ESP_ERR_NVS_NO_FREE_PAGES) {
    // Not formatted as NVS yet: this area belonged to another partition before.
    nvs_flash_erase_partition(kSettingsPartition);
    err = nvs_flash_init_partition(kSettingsPartition);
  }
  return err == ESP_OK;
}

/** Load s_list from an NVS partition (nullptr = default). */
bool readList(const char* partition) {
  Preferences prefs;
  if (!prefs.begin(kPrefsNamespace, true, partition)) {
    return false;  // namespace does not exist yet
  }
  // Sized by what is stored: the list may come from a build with a larger
  // kMaxSavedNetworks.
  std::vector<uint8_t> data(
      prefs.isKey(kPrefsListKey) ? prefs.getBytesLength(kPrefsListKey) : 0);
  const size_t size =
      data.empty() ? 0 : prefs.getBytes(kPrefsListKey, data.data(), data.size());
  prefs.end();

  if (size < storedSize(0) || size != data.size() ||
      data[offsetof(StoredList, version)] != kListVersion ||
      size != storedSize(data[offsetof(StoredList, count)])) {
    return false;
  }
  s_list = {kListVersion, 0, {}};
  // Most recently used first, so the ones that do not fit are the oldest.
  s_list.count = static_cast<uint8_t>(std::min<size_t>(
      data[offsetof(StoredList, count)], config::kMaxSavedNetworks));
  memcpy(s_list.networks, data.data() + offsetof(StoredList, networks),
         s_list.count * sizeof(Network));
  return true;
}

}  // namespace

void init() {
  s_list = {kListVersion, 0, {}};
  s_partition = initSettingsPartition() ? kSettingsPartition : nullptr;
  s_has_stored_list = readList(s_partition);

  if (!s_has_stored_list && s_partition != nullptr && readList(nullptr)) {
    s_has_stored_list = true;
    // Remove the old copy only once the new one reads back.
    if (persist() && readList(s_partition)) {
      Preferences prefs;
      if (prefs.begin(kPrefsNamespace, false)) {
        prefs.remove(kPrefsListKey);
        prefs.end();
      }
      Serial.println("Saved networks moved to the settings partition");
    }
  }
  Serial.printf("Saved networks: %u\n", static_cast<unsigned>(s_list.count));
}

bool hasStoredList() { return s_has_stored_list; }

size_t count() { return s_list.count; }

const Network& at(size_t index) { return s_list.networks[index]; }

int find(const char* ssid) {
  for (size_t i = 0; i < s_list.count; ++i) {
    if (strcmp(s_list.networks[i].ssid, ssid) == 0) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

bool validCredentials(const char* ssid, const char* password) {
  const size_t ssid_len = strlen(ssid);
  const size_t password_len = strlen(password);
  return ssid_len >= 1 && ssid_len <= kMaxSsidLen &&
         (password_len == 0 ||
          (password_len >= 8 && password_len <= kMaxPasswordLen));
}

bool save(const char* ssid, const char* password, double lat, double lon) {
  if (!validCredentials(ssid, password)) {
    return false;
  }
  // Copy first: ssid/password may point into the list that is about to shift.
  Network network = {};
  strncpy(network.ssid, ssid, kMaxSsidLen);
  strncpy(network.password, password, kMaxPasswordLen);
  network.lat = lat;
  network.lon = lon;

  const int existing = find(network.ssid);
  size_t slot = 0;
  if (existing >= 0) {
    slot = static_cast<size_t>(existing);
  } else if (s_list.count < config::kMaxSavedNetworks) {
    slot = s_list.count++;
  } else {
    slot = config::kMaxSavedNetworks - 1;
    Serial.printf("Saved networks full, dropping %s\n",
                  s_list.networks[slot].ssid);
  }
  s_list.networks[slot] = network;
  moveToFront(slot);
  Serial.printf("Saved network %s at %.6f, %.6f\n", network.ssid, lat, lon);
  return persist();
}

bool setLocation(const char* ssid, double lat, double lon) {
  const int index = find(ssid);
  if (index < 0) {
    return false;
  }
  Network& network = s_list.networks[index];
  if (network.lat == lat && network.lon == lon) {
    return true;
  }
  network.lat = lat;
  network.lon = lon;
  Serial.printf("Location for %s: %.6f, %.6f\n", network.ssid, lat, lon);
  return persist();
}

void markUsed(const char* ssid) {
  const int index = find(ssid);
  if (index <= 0) {
    return;  // unknown, or already at the front: no flash write needed
  }
  moveToFront(static_cast<size_t>(index));
  persist();
}

bool remove(const char* ssid) {
  const int index = find(ssid);
  if (index < 0) {
    return false;
  }
  std::copy(s_list.networks + index + 1, s_list.networks + s_list.count,
            s_list.networks + index);
  --s_list.count;
  s_list.networks[s_list.count] = {};
  return persist();
}

void clear() {
  if (s_has_stored_list && s_list.count == 0) {
    return;
  }
  // Store an empty list rather than removing the key, so hasStoredList() stays
  // true and old ESP-IDF credentials are not imported again.
  s_list = {kListVersion, 0, {}};
  persist();
}

void connectOrder(const int* rssi, size_t* order) {
  for (size_t i = 0; i < s_list.count; ++i) {
    order[i] = i;
  }
  // Ties (including every unseen network) fall back to most recently used.
  std::sort(order, order + s_list.count, [rssi](size_t a, size_t b) {
    return rssi[a] != rssi[b] ? rssi[a] > rssi[b] : a < b;
  });
}

}  // namespace services::wifi_networks
