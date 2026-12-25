#include "services/user_name.h"

#include <Arduino.h>
#include <Preferences.h>

#include <cstring>

#include "config.h"

namespace services::user_name {

namespace {

constexpr char kPrefsNamespace[] = "user";
constexpr char kKeyName[] = "name";

char s_name[config::kUserNameMaxLen + 1] = "";

void assign(const char* text) {
  size_t n = 0;
  for (const char* p = text; p != nullptr && *p != '\0'; ++p) {
    if (n >= config::kUserNameMaxLen) {
      break;
    }
    const bool printable = *p >= ' ' && *p <= '~';
    const bool leading_space = n == 0 && *p == ' ';
    if (printable && !leading_space) {
      s_name[n++] = *p;
    }
  }
  while (n > 0 && s_name[n - 1] == ' ') {
    --n;
  }
  s_name[n] = '\0';
}

}  // namespace

void init() {
  assign(config::kDefaultUserName);
  Preferences prefs;
  if (!prefs.begin(kPrefsNamespace, true)) {
    return;
  }
  if (prefs.isKey(kKeyName)) {
    assign(prefs.getString(kKeyName).c_str());
  }
  prefs.end();
}

const char* get() { return s_name; }

void save(const char* text) {
  assign(text);
  Preferences prefs;
  if (!prefs.begin(kPrefsNamespace, false)) {
    Serial.println("Name not saved: NVS unavailable");
    return;
  }
  prefs.putString(kKeyName, s_name);
  prefs.end();
  Serial.printf("Name saved: %s\n", s_name[0] != '\0' ? s_name : "(none)");
}

void clear() {
  Preferences prefs;
  if (prefs.begin(kPrefsNamespace, false)) {
    prefs.remove(kKeyName);
    prefs.end();
  }
  assign(config::kDefaultUserName);
}

}  // namespace services::user_name
