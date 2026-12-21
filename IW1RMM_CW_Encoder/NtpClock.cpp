#include "NtpClock.h"

#include <Arduino.h>
#include <Preferences.h>
#include <atomic>
#include <esp_heap_caps.h>
#include <esp_netif_sntp.h>
#include <time.h>

extern bool rtcHardwareFound;
bool ds3231Write(int dd, int mo, int yy, int hh, int mi, int ss);

namespace {
bool enabled = true;
bool running = false;
bool syncRequested = false;
bool waiting = false;
uint32_t startedAt = 0;
const char *status = "Waiting for Wi-Fi";
std::atomic<bool> synced{false};

void onSync(timeval *) {
  synced.store(true);
}
}

void ntpLoad() {
  Preferences settings;
  if (settings.begin("cyd-ntp", true)) enabled = settings.getBool("enabled", true);
}

bool ntpEnabled() { return enabled; }

bool ntpSetEnabled(bool value) {
  if (value == enabled) return true;
  Preferences settings;
  if (!settings.begin("cyd-ntp", false) || !settings.putBool("enabled", value)) return false;
  enabled = value;
  return true;
}

void ntpRequestSync() { syncRequested = enabled; }

const char *ntpStatus() { return status; }

void ntpLoop(bool connected, bool textLogs) {
  constexpr uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
  if ((!enabled || !connected) && running) {
    esp_netif_sntp_deinit();
    synced.store(false);
    running = false;
    waiting = false;
  }
  if (!enabled || !connected) {
    status = enabled ? "Waiting for Wi-Fi" : "OFF";
    syncRequested = false;
    startedAt = 0;
    return;
  }

  const uint32_t now = millis();
  if (syncRequested || (!running && (!startedAt || now - startedAt >= 60000))) {
    const bool alreadyRunning = running;
    const unsigned before = heap_caps_get_free_size(caps);
    const unsigned largest = heap_caps_get_largest_free_block(caps);
    esp_err_t result;
    if (alreadyRunning) {
      result = esp_netif_sntp_start();
    } else {
      auto config = esp_sntp_config_t ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
      config.wait_for_sync = false;
      config.sync_cb = onSync;
      result = esp_netif_sntp_init(&config);
      running = result == ESP_OK;
    }
    waiting = result == ESP_OK;
    startedAt = now;
    syncRequested = false;
    status = waiting ? "Synchronizing" : "Start failed";
    if (textLogs) Serial.printf("[NTP] %s rc=%s heap=%u->%u largest=%u->%u\n",
        alreadyRunning ? "SYNC NOW" : "START", esp_err_to_name(result), before,
        unsigned(heap_caps_get_free_size(caps)), largest,
        unsigned(heap_caps_get_largest_free_block(caps)));
  }

  if (synced.exchange(false)) {
    waiting = false;
    status = "Synchronized";
    const time_t epoch = time(nullptr);
    struct tm rtc{};
    const bool written = rtcHardwareFound && gmtime_r(&epoch, &rtc) &&
        ds3231Write(rtc.tm_mday, rtc.tm_mon + 1, rtc.tm_year + 1900,
                    rtc.tm_hour, rtc.tm_min, rtc.tm_sec);
    if (textLogs) Serial.printf("[NTP] SYNC epoch=%lld RTC=%s heap=%u largest=%u\n",
        static_cast<long long>(epoch), !rtcHardwareFound ? "assente" : written ? "OK" : "errore",
        unsigned(heap_caps_get_free_size(caps)), unsigned(heap_caps_get_largest_free_block(caps)));
  } else if (waiting && now - startedAt >= 30000) {
    waiting = false;
    status = "Timeout, retrying";
    if (textLogs) Serial.println("[NTP] Timeout, ritentativi SNTP attivi");
  }
}
