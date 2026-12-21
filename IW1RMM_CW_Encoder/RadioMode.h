#pragma once

#include <cstdint>

enum class RadioBoot : uint32_t { Off = 1, Wifi, Ble, Scan };

bool radioBleOwnsStack();
bool radioRestartPending();
bool radioAllowWifi(bool scan);
bool wifiStaHasDriver();
void wifiStaResume(bool scan);

constexpr uint32_t radioBootToken(RadioBoot mode) {
  return 0x57495200u | static_cast<uint32_t>(mode);
}
constexpr RadioBoot decodeRadioBoot(uint32_t token, uint32_t inverse, bool softwareReset) {
  return softwareReset && inverse == ~token &&
         token >= radioBootToken(RadioBoot::Off) && token <= radioBootToken(RadioBoot::Scan)
         ? static_cast<RadioBoot>(token & 0xFFu) : RadioBoot::Off;
}
