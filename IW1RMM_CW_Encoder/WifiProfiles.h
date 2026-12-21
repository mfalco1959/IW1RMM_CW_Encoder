#pragma once

#include <cstddef>
#include <cstdint>

constexpr size_t WIFI_SSID_BYTES = 32;
constexpr size_t WIFI_PASSWORD_BYTES = 64;

struct WifiCredentials {
  char ssid[WIFI_SSID_BYTES + 1]{};
  char password[WIFI_PASSWORD_BYTES + 1]{};
};

bool validWifiSsid(const char *text);
bool validWifiPassword(const char *text);
bool sameWifiCredentials(const WifiCredentials &left, const WifiCredentials &right);

class WifiProfiles {
 public:
  static constexpr uint8_t Count = 3;
  void load();
  bool select(uint8_t index);
  bool write(uint8_t index, const WifiCredentials &credentials);
  bool valid(uint8_t index) const;
  const WifiCredentials &get(uint8_t index) const { return profiles[index]; }
  uint8_t selected() const { return selection; }

 private:
  WifiCredentials profiles[Count]{};
  uint8_t selection = 0;
};
