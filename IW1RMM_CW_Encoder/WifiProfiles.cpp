#include "WifiProfiles.h"

#include <Preferences.h>
#include <cstring>

namespace {
constexpr char nameSpace[] = "cyd-wifi";
constexpr char legacyKey[] = "sta";
constexpr char selectionKey[] = "net_sel";
constexpr const char *profileKeys[WifiProfiles::Count] = {"net1", "net2", "net3"};
static_assert(sizeof(WifiCredentials) == 98, "Maintain compatibility with the beta.4 blob");

bool readProfile(Preferences &nvs, const char *key, WifiCredentials &credentials) {
  WifiCredentials value{};
  if (nvs.getBytesLength(key) != sizeof(value) ||
      nvs.getBytes(key, &value, sizeof(value)) != sizeof(value) ||
      !validWifiSsid(value.ssid) || !validWifiPassword(value.password)) return false;
  credentials = value;
  return true;
}
}

bool validWifiSsid(const char *text) {
  const size_t size = strnlen(text, WIFI_SSID_BYTES + 1);
  if (!size || size > WIFI_SSID_BYTES) return false;
  for (size_t i = 0; i < size; ++i) {
    const auto c = static_cast<unsigned char>(text[i]);
    if (c < 32 || c == 127) return false;
  }
  return true;
}

bool validWifiPassword(const char *text) {
  const size_t size = strnlen(text, WIFI_PASSWORD_BYTES + 1);
  if (!size) return true;
  if (size < 8 || size > WIFI_PASSWORD_BYTES) return false;
  for (size_t i = 0; i < size; ++i) {
    const auto c = static_cast<unsigned char>(text[i]);
    if (c < 32 || c > 126) return false;
    if (size == WIFI_PASSWORD_BYTES && !((c >= '0' && c <= '9') ||
                                        (c >= 'a' && c <= 'f') ||
                                        (c >= 'A' && c <= 'F'))) return false;
  }
  return true;
}

bool sameWifiCredentials(const WifiCredentials &left, const WifiCredentials &right) {
  return strcmp(left.ssid, right.ssid) == 0 && strcmp(left.password, right.password) == 0;
}

void WifiProfiles::load() {
  Preferences nvs;
  if (!nvs.begin(nameSpace, true)) return;
  for (uint8_t i = 0; i < Count; ++i) readProfile(nvs, profileKeys[i], profiles[i]);
  // An empty blob is an explicit deletion. It still prevents a legacy import.
  const bool migrate = !nvs.isKey(profileKeys[0]) && readProfile(nvs, legacyKey, profiles[0]);
  const auto stored = nvs.getUChar(selectionKey, 0);
  selection = stored < Count ? stored : 0;
  nvs.end();
  if (migrate) write(0, profiles[0]);
}

bool WifiProfiles::select(uint8_t index) {
  if (index >= Count) return false;
  if (index == selection) return true;
  Preferences nvs;
  if (!nvs.begin(nameSpace, false) || nvs.putUChar(selectionKey, index) != sizeof(index)) return false;
  selection = index;
  return true;
}

bool WifiProfiles::write(uint8_t index, const WifiCredentials &credentials) {
  if (index >= Count) return false;
  Preferences nvs;
  if (!nvs.begin(nameSpace, false) ||
      nvs.putBytes(profileKeys[index], &credentials, sizeof(credentials)) != sizeof(credentials)) return false;
  profiles[index] = credentials;
  return true;
}

bool WifiProfiles::valid(uint8_t index) const {
  return index < Count && validWifiSsid(profiles[index].ssid) && validWifiPassword(profiles[index].password);
}
