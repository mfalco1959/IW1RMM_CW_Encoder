#pragma once

#include "WifiProfiles.h"
#include <algorithm>
#include <cstring>

class WifiScanResults {
 public:
  static constexpr size_t Capacity = 24;
  struct Network {
    char ssid[WIFI_SSID_BYTES + 1]{};
    uint8_t bssid[6]{};
    int8_t rssi = 0;
    uint8_t channel = 0;
  };

  void clear() { count = 0; }
  size_t size() const { return count; }
  const Network &operator[](size_t index) const { return networks[index]; }

  void add(const Network &candidate) {
    if (!validWifiSsid(candidate.ssid)) return;
    size_t weakest = 0;
    for (size_t i = 0; i < count; ++i) {
      if (strcmp(networks[i].ssid, candidate.ssid) == 0) {
        if (candidate.rssi > networks[i].rssi) networks[i] = candidate;
        return;
      }
      if (comesFirst(networks[weakest], networks[i])) weakest = i;
    }
    if (count < Capacity) networks[count++] = candidate;
    else if (comesFirst(candidate, networks[weakest])) networks[weakest] = candidate;
  }

  void sort() { std::sort(networks, networks + count, comesFirst); }

 private:
  static bool comesFirst(const Network &left, const Network &right) {
    if (left.rssi != right.rssi) return left.rssi > right.rssi;
    return strcmp(left.ssid, right.ssid) < 0;
  }

  Network networks[Capacity]{};
  size_t count = 0;
};
