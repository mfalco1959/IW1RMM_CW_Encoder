#include "WifiSta.h"
#include "RadioMode.h"
#include "WifiProfiles.h"
#include "WifiScanResults.h"
#include "TcpK3ng.h"
#include "WebControl.h"
#include "NtpClock.h"
#include "ClockSettings.h"

#include <Arduino.h>
#include <atomic>
#include <cstring>
#include <esp_event.h>
#include <esp_netif.h>
#include <esp_wifi.h>
#include <esp_wifi_default.h>
#include <time.h>

extern bool rtcHardwareFound;

namespace {
lv_obj_t *ntpInfo = nullptr;
lv_obj_t *ntpToggle = nullptr;
lv_obj_t *ntpSync = nullptr;
uint32_t lastClockUpdate = 0;

#ifndef WIFI_SCAN_RAW_DIAGNOSTICS
#define WIFI_SCAN_RAW_DIAGNOSTICS 0
#endif

constexpr size_t SSID_BYTES = WIFI_SSID_BYTES;
constexpr size_t PASSWORD_BYTES = WIFI_PASSWORD_BYTES;
constexpr size_t SCAN_RECORDS_PER_LOOP = 8;
constexpr uint32_t START_TIMEOUT = 2500;
constexpr uint32_t CONNECT_TIMEOUT = 12000;
constexpr uint32_t SCAN_TIMEOUT = 6500;
constexpr uint32_t RETRY_FIRST = 5000;
constexpr uint32_t RETRY_MAX = 30000;

enum class Radio { Off, Starting, Running, Stopping };
enum class Link { Idle, Connecting, Online, Retry };
enum class Failure { None, Config, Connect, Auth, Association, Disconnected, Timeout, Dhcp };
enum Event : uint32_t {
  Started = 1u,
  Stopped = 2u,
  Disconnected = 4u,
  ScanDone = 8u,
  ScanFailed = 16u
};

// L'event loop ESP-IDF pubblica solo valori elementari. Tutto il resto vive nel loop Arduino.
std::atomic<uint32_t> events{0};
std::atomic<uint32_t> eventAddress{0};

std::atomic<bool> associated{false};
std::atomic<uint8_t> disconnectReason{0};
std::atomic<uint32_t> scanEventStatus{0};

WifiProfiles profiles;
WifiCredentials drafts[WifiProfiles::Count]{};
WifiCredentials connectionCredentials{};
int8_t requestedProfile = -1;
int8_t connectedProfile = -1;
Failure failure = Failure::None;
bool textLogsEnabled = true;
esp_netif_t *station = nullptr;
esp_event_handler_instance_t wifiHandler = nullptr;
esp_event_handler_instance_t ipHandler = nullptr;
uint32_t releaseAttempt = 0;
Radio radio = Radio::Off;
Link linkState = Link::Idle;
bool wantRadio = false;
bool restartRadio = false;
bool radioError = false;
int8_t saveRequested = -1;
int8_t deleteRequested = -1;
bool scanRequested = false;
bool scanRunning = false;
bool scanCollecting = false;
uint16_t scanTotal = 0;
uint16_t scanRead = 0;
uint32_t scanStarted = 0;
uint32_t scanDuration = 0;
uint32_t scanHeapBefore = 0;
uint32_t scanHeapResults = 0;
uint32_t radioDeadline = 0;
uint32_t linkDeadline = 0;
uint32_t scanDeadline = 0;
uint32_t scanNextAttempt = 0;
uint8_t scanRetries = 0;
uint32_t rssiDeadline = 0;
uint32_t retryDelay = RETRY_FIRST;
uint32_t address = 0;
int rssi = 0;

lv_obj_t *wifiButton = nullptr;
lv_obj_t *settingsState = nullptr;
lv_obj_t *settingsIp = nullptr;
lv_obj_t *netState = nullptr;
lv_obj_t *netConnected = nullptr;
lv_obj_t *profileButtons[WifiProfiles::Count]{};
lv_obj_t *netIp = nullptr;
lv_obj_t *tcpButton = nullptr;
lv_obj_t *webButton = nullptr;
lv_obj_t *netRssi = nullptr;
lv_obj_t *netSsid = nullptr;
lv_obj_t *netPassword = nullptr;
lv_obj_t *showButton = nullptr;
lv_obj_t *scanButton = nullptr;
lv_obj_t *feedback = nullptr;
bool passwordVisible = false;

lv_obj_t *editor = nullptr;
lv_obj_t *editField = nullptr;
lv_obj_t *editKeys = nullptr;
lv_obj_t *editFeedback = nullptr;
bool editingPassword = false;

lv_obj_t *scanDialog = nullptr;
lv_obj_t *scanMessage = nullptr;
lv_obj_t *scanChoices = nullptr;
lv_obj_t *scanDetails = nullptr;
lv_obj_t *deleteDialog = nullptr;
WifiScanResults scanResults;
char scanOptions[WifiScanResults::Capacity * (SSID_BYTES + 1)]{};

WifiCredentials &draft() { return drafts[profiles.selected()]; }

bool due(uint32_t now, uint32_t deadline) {
  return static_cast<int32_t>(now - deadline) >= 0;
}

const char *failureText(Failure value) {
  switch (value) {
    case Failure::None: return "Waiting";
    case Failure::Config: return "Config rejected";
    case Failure::Connect: return "Connect failed";
    case Failure::Auth: return "Authentication failed";
    case Failure::Association: return "Association failed";
    case Failure::Disconnected: return "Disconnected";
    case Failure::Timeout: return "Connection timeout";
    case Failure::Dhcp: return "DHCP timeout";
  }
  return "Error";
}

Failure classifyDisconnect(uint8_t reason, bool wasOnline) {
  switch (reason) {
    case WIFI_REASON_AUTH_EXPIRE:
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
      return Failure::Auth;
    case WIFI_REASON_NO_AP_FOUND:
    case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
    case WIFI_REASON_ASSOC_FAIL:
    case WIFI_REASON_ASSOC_TOOMANY:
    case WIFI_REASON_CONNECTION_FAIL:
      return Failure::Association;
    default:
      return wasOnline ? Failure::Disconnected : Failure::Association;
  }
}

void onDriverEvent(void *, esp_event_base_t base, int32_t id, void *data) {
  uint32_t flag = 0;
  if (base == WIFI_EVENT) {
    switch (id) {
      case WIFI_EVENT_STA_START: flag = Started; break;
      case WIFI_EVENT_STA_STOP: flag = Stopped; break;
      case WIFI_EVENT_STA_CONNECTED: associated.store(true); break;
      case WIFI_EVENT_STA_DISCONNECTED:
        disconnectReason.store(static_cast<const wifi_event_sta_disconnected_t *>(data)->reason);
        associated.store(false);
        flag = Disconnected;
        break;
      case WIFI_EVENT_SCAN_DONE: {
        const auto status = static_cast<const wifi_event_sta_scan_done_t *>(data)->status;
        scanEventStatus.store(status);
        flag = status == 0 ? ScanDone : ScanFailed;
        break;
      }
    }
  } else if (base == IP_EVENT) {
    if (id == IP_EVENT_STA_GOT_IP) {
      eventAddress.store(static_cast<const ip_event_got_ip_t *>(data)->ip_info.ip.addr);
    } else if (id == IP_EVENT_STA_LOST_IP) {
      eventAddress.store(0);
    }
  }
  if (flag == Stopped) associated.store(false);
  if (flag == Stopped || flag == Disconnected) eventAddress.store(0);
  if (flag) events.fetch_or(flag);
}

bool initStation() {
  if (station) return true;
  if (esp_netif_init() != ESP_OK) return false;
  const esp_err_t eventLoop = esp_event_loop_create_default();
  if (eventLoop != ESP_OK && eventLoop != ESP_ERR_INVALID_STATE) return false;

  wifi_init_config_t wifiConfig = WIFI_INIT_CONFIG_DEFAULT();
  wifiConfig.nvs_enable = 0;
  if (esp_wifi_init(&wifiConfig) != ESP_OK) return false;

  esp_netif_config_t netifConfig = ESP_NETIF_DEFAULT_WIFI_STA();
  esp_netif_t *candidate = esp_netif_new(&netifConfig);
  const bool ready = candidate &&
                     esp_netif_attach_wifi_station(candidate) == ESP_OK &&
                     esp_wifi_set_default_wifi_sta_handlers() == ESP_OK &&
                     esp_wifi_set_storage(WIFI_STORAGE_RAM) == ESP_OK &&
                     esp_wifi_set_mode(WIFI_MODE_STA) == ESP_OK &&
                     esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, onDriverEvent,
                                                         nullptr, &wifiHandler) == ESP_OK &&
                     esp_event_handler_instance_register(IP_EVENT, ESP_EVENT_ANY_ID, onDriverEvent,
                                                         nullptr, &ipHandler) == ESP_OK;
  if (!ready) {
    if (wifiHandler) esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, wifiHandler);
    wifiHandler = nullptr;
    if (candidate) esp_netif_destroy_default_wifi(candidate);
    esp_wifi_deinit();
    return false;
  }
  station = candidate;
  return true;
}

bool releaseStation() {
  const esp_err_t result = esp_wifi_deinit();
  if (result != ESP_OK && result != ESP_ERR_WIFI_NOT_INIT) return false;
  esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, wifiHandler);
  esp_event_handler_instance_unregister(IP_EVENT, ESP_EVENT_ANY_ID, ipHandler);
  esp_netif_destroy_default_wifi(station);
  station = nullptr;
  wifiHandler = ipHandler = nullptr;
  events.store(0);
  eventAddress.store(0);
  return true;
}

lv_obj_t *label(lv_obj_t *parent, const char *text, int x, int y, const lv_font_t *font = &lv_font_montserrat_12) {
  lv_obj_t *obj = lv_label_create(parent);
  lv_label_set_text(obj, text);
  lv_obj_set_pos(obj, x, y);
  lv_obj_set_style_text_font(obj, font, 0);
  return obj;
}

lv_obj_t *button(lv_obj_t *parent, const char *text, int x, int y, int width, int height,
                uint32_t color, lv_event_cb_t action, void *userData = nullptr) {
  lv_obj_t *obj = lv_btn_create(parent);
  lv_obj_set_pos(obj, x, y);
  lv_obj_set_size(obj, width, height);
  lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
  lv_obj_t *caption = label(obj, text, 0, 0);
  lv_obj_center(caption);
  lv_obj_add_event_cb(obj, action, LV_EVENT_CLICKED, userData);
  return obj;
}

void buttonText(lv_obj_t *obj, const char *text) {
  lv_label_set_text(lv_obj_get_child(obj, 0), text);
}

lv_obj_t *overlay() {
  lv_obj_t *obj = lv_obj_create(lv_layer_top());
  lv_obj_set_size(obj, 320, 240);
  lv_obj_set_style_bg_color(obj, lv_color_hex(0x0A0A1A), 0);
  lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(obj, 0, 0);
  lv_obj_set_style_pad_all(obj, 0, 0);
  lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
  return obj;
}

void refreshCredentials() {
  if (!netSsid) return;
  buttonText(netSsid, draft().ssid[0] ? draft().ssid : "(empty)");
  buttonText(netPassword, draft().password[0] ? (passwordVisible ? draft().password : "********") : "(empty)");
  buttonText(showButton, passwordVisible ? "HIDE" : "SHOW");
  for (uint8_t i = 0; i < WifiProfiles::Count; ++i) {
    char text[16];
    snprintf(text, sizeof(text), "NET %u %s", unsigned(i + 1), profiles.valid(i) ? "+" : "-");
    buttonText(profileButtons[i], text);
    lv_obj_set_style_bg_color(profileButtons[i], lv_color_hex(i == profiles.selected() ? 0x0066CC : 0x555555), 0);
  }
}

void refreshConnection() {
  const char *shortState = "OFF";
  const char *detail = "Wi-Fi off";
  if (radioError) {
    shortState = "ERROR"; detail = "Wi-Fi start/stop failed";
  } else if (radio == Radio::Stopping) {
    shortState = "STOP"; detail = "Stopping Wi-Fi";
  } else if (radio == Radio::Starting) {
    shortState = "START"; detail = "Starting Wi-Fi STA";
  } else if (scanRunning) {
    shortState = "SCAN"; detail = "Scanning networks";
  } else if (radio == Radio::Running) {
    switch (linkState) {
      case Link::Idle: shortState = "STA"; detail = "Ready"; break;
      case Link::Connecting: shortState = "CONN."; detail = "Connecting"; break;
      case Link::Online: shortState = "ONLINE"; detail = "Connected"; break;
      case Link::Retry: shortState = "WAIT"; detail = failureText(failure); break;
    }
  }

  static const char *lastDetail = nullptr;
  static bool lastOn = false;
  static bool lastScan = true;
  static uint32_t lastAddress = UINT32_MAX;
  static int lastRssi = INT32_MIN;
  static int lastConnected = -2;
  static auto lastTcp = TcpK3ng::State::Off;
  const auto tcp = TcpK3ng::state();
  const bool tcpChanged = tcp != lastTcp;
  if (tcpChanged) {
    const char *caption = "TCP OFF";
    switch (tcp) {
      case TcpK3ng::State::Off: break;
      case TcpK3ng::State::Waiting: caption = "TCP WAIT"; break;
      case TcpK3ng::State::Listening: caption = "TCP LISTEN"; break;
      case TcpK3ng::State::Connected: caption = "TCP CONNECTED"; break;
    }
    buttonText(tcpButton, caption);
    lv_obj_set_style_bg_color(tcpButton, lv_color_hex(tcp == TcpK3ng::State::Off ? 0x555555 : 0x0066CC), 0);
    if (textLogsEnabled) {
      Serial.printf("[TCP] %s heap=%u largest=%u\n", caption,
                    unsigned(ESP.getFreeHeap()), unsigned(ESP.getMaxAllocHeap()));
    }
    lastTcp = tcp;
  }
  static auto lastWeb = WebControl::Service::Off;
  const auto web = WebControl::service();
  if (web != lastWeb) {
    const char *caption = "WEB OFF";
    switch (web) {
      case WebControl::Service::Off: break;
      case WebControl::Service::Starting: caption = "WEB START"; break;
      case WebControl::Service::Ready: caption = "WEB ON"; break;
      case WebControl::Service::Stopping: caption = "WEB STOP"; break;
      case WebControl::Service::Error: caption = "WEB ERR"; break;
    }
    buttonText(webButton, caption);
    lv_obj_set_style_bg_color(webButton, lv_color_hex(web == WebControl::Service::Ready ? 0x0066CC : 0x555555), 0);
    lastWeb = web;
  }
  const bool on = radio == Radio::Starting || radio == Radio::Running || (radioError && radio != Radio::Off);
  const bool canScan = !radioRestartPending() && !scanRequested && !scanRunning;
  if (lastDetail != detail || on != lastOn) {
    lv_label_set_text(settingsState, shortState);
    lv_label_set_text_fmt(netState, "%s | %s", on ? "NET ON" : "NET OFF", detail);
    lastDetail = detail;
  }
  if (on != lastOn) {
    buttonText(wifiButton, on ? "WIFI ON" : "WIFI OFF");
    lv_obj_set_style_bg_color(wifiButton, lv_color_hex(on ? 0x0066CC : 0x555555), 0);
    lv_obj_set_style_text_color(netState, lv_color_hex(on ? 0x003366 : 0x555555), 0);
    lastOn = on;
  }
  if (canScan != lastScan) {
    if (canScan) lv_obj_clear_state(scanButton, LV_STATE_DISABLED);
    else lv_obj_add_state(scanButton, LV_STATE_DISABLED);
    lastScan = canScan;
  }
  if (address != lastAddress || tcpChanged) {
    char ip[24] = "IP: --";
    if (address) {
      const auto bytes = reinterpret_cast<const uint8_t *>(&address);
      snprintf(ip, sizeof(ip), "IP: %u.%u.%u.%u", bytes[0], bytes[1], bytes[2], bytes[3]);
    }
    lv_label_set_text(settingsIp, ip);
    if (address && tcp != TcpK3ng::State::Off) lv_label_set_text_fmt(netIp, "%s:%u", ip, unsigned(TcpK3ng::Port));
    else lv_label_set_text(netIp, ip);
    lastAddress = address;
  }
  if (connectedProfile != lastConnected) {
    if (connectedProfile < 0) lv_label_set_text(netConnected, "Connected: --");
    else lv_label_set_text_fmt(netConnected, "Connected: NET %u", unsigned(connectedProfile + 1));
    lastConnected = connectedProfile;
  }
  if (rssi != lastRssi) {
    if (rssi) lv_label_set_text_fmt(netRssi, "RSSI: %d dBm", rssi);
    else lv_label_set_text(netRssi, "RSSI: --");
    lastRssi = rssi;
  }
}

void closeEditor() {
  lv_obj_t *old = editor;
  editor = editField = editKeys = editFeedback = nullptr;
  lv_obj_del(old);
}

void onEditCancel(lv_event_t *) {
  closeEditor();
}

void onEditApply(lv_event_t *) {
  const char *text = lv_textarea_get_text(editField);
  const size_t maxBytes = editingPassword ? PASSWORD_BYTES : SSID_BYTES;
  const bool valid = editingPassword ? validWifiPassword(text) : validWifiSsid(text);
  if (strlen(text) > maxBytes || (!valid && text[0])) {
    lv_label_set_text(editFeedback, editingPassword ? "8-63 ASCII, 64 hex or empty" : "SSID: max 32 byte");
    return;
  }
  char *field = editingPassword ? draft().password : draft().ssid;
  memset(field, 0, maxBytes + 1);
  strcpy(field, text);
  passwordVisible = false;
  refreshCredentials();
  lv_label_set_text(feedback, "Unsaved");
  closeEditor();
}

void onEditorShow(lv_event_t *event) {
  const bool masked = !lv_textarea_get_password_mode(editField);
  lv_textarea_set_password_mode(editField, masked);
  buttonText(lv_event_get_target(event), masked ? "SHOW" : "HIDE");
}

void onEditorSymbols(lv_event_t *) {
  const auto mode = lv_keyboard_get_mode(editKeys);
  lv_keyboard_set_mode(editKeys, mode == LV_KEYBOARD_MODE_USER_1 ? LV_KEYBOARD_MODE_TEXT_LOWER
                                                                : LV_KEYBOARD_MODE_USER_1);
}

void onEdit(lv_event_t *event) {
  if (editor || scanDialog) return;
  editingPassword = lv_event_get_user_data(event) != nullptr;
  editor = overlay();
  lv_obj_t *caption = label(editor, editingPassword ? "Wi-Fi password" : "Wi-Fi SSID", 6, 8);
  lv_obj_set_style_text_color(caption, lv_color_hex(0xFFFF00), 0);
  button(editor, "ALT", 174, 3, 60, 25, 0x555555, onEditorSymbols);
  if (editingPassword) button(editor, "SHOW", 242, 3, 72, 25, 0x555555, onEditorShow);

  editField = lv_textarea_create(editor);
  lv_obj_set_pos(editField, 6, 31);
  lv_obj_set_size(editField, 308, 32);
  lv_textarea_set_one_line(editField, true);
  lv_textarea_set_max_length(editField, editingPassword ? PASSWORD_BYTES : SSID_BYTES);
  lv_obj_set_style_text_font(editField, &lv_font_montserrat_12, 0);
  lv_obj_set_style_pad_all(editField, 4, 0);
  lv_textarea_set_password_show_time(editField, 0);
  lv_textarea_set_password_mode(editField, editingPassword);
  lv_textarea_set_text(editField, editingPassword ? draft().password : draft().ssid);
  lv_textarea_set_cursor_pos(editField, LV_TEXTAREA_CURSOR_LAST);
  lv_obj_add_event_cb(editField, onEditApply, LV_EVENT_READY, nullptr);
  editFeedback = label(editor, "", 6, 69, &lv_font_montserrat_10);
  lv_obj_set_style_text_color(editFeedback, lv_color_hex(0xFFFF00), 0);
  button(editor, "OK", 184, 65, 50, 23, 0x007700, onEditApply);
  button(editor, "CANCEL", 242, 65, 72, 23, 0x770000, onEditCancel);
  editKeys = createEditorKeyboard(editor, editField, LV_KEYBOARD_MODE_TEXT_LOWER);
  lv_obj_add_event_cb(editKeys, onEditApply, LV_EVENT_READY, nullptr);
  lv_obj_add_event_cb(editKeys, onEditCancel, LV_EVENT_CANCEL, nullptr);

  // Completa i simboli ASCII assenti nella mappa LVGL standard.
  static const char *extraKeys[] = { "^", "~", "`", "|", LV_SYMBOL_BACKSPACE, "\n",
                                     LV_SYMBOL_KEYBOARD, LV_SYMBOL_LEFT, " ", LV_SYMBOL_RIGHT, LV_SYMBOL_OK, "" };
  static const lv_btnmatrix_ctrl_t extraCtrl[] = { 1, 1, 1, 1, 2, 2, 1, 4, 1, 2 };
  lv_keyboard_set_map(editKeys, LV_KEYBOARD_MODE_USER_1, extraKeys, extraCtrl);
}

void onShow(lv_event_t *) {
  passwordVisible = !passwordVisible;
  refreshCredentials();
}

void onNetVisibility(lv_event_t *event) {
  const auto tabview = lv_event_get_target(event);
  if (lv_tabview_get_tab_act(tabview) != 4 && passwordVisible) {
    passwordVisible = false;
    refreshCredentials();
  }
}

void requestWifiOff() {
  wantRadio = false;
  requestedProfile = -1;
  releaseAttempt = millis();
  radioError = false;
}

void onToggle(lv_event_t *) {
  if (radioRestartPending()) return;
  if (wantRadio) requestWifiOff();
  else if (radioAllowWifi(false)) wifiStaResume(false);
}

void onSelectProfile(lv_event_t *event) {
  if (radioRestartPending()) return;
  const auto next = static_cast<uint8_t>(reinterpret_cast<uintptr_t>(lv_event_get_user_data(event)));
  if (!profiles.select(next)) {
    lv_label_set_text(feedback, "NVS error");
    return;
  }
  passwordVisible = false;
  refreshCredentials();
  lv_label_set_text(feedback, sameWifiCredentials(draft(), profiles.get(next)) ? "" : "Unsaved");
}

void onSave(lv_event_t *) {
  if (!radioRestartPending()) saveRequested = profiles.selected();
}

void saveCredentials() {
  const auto index = static_cast<uint8_t>(saveRequested);
  saveRequested = -1;
  const auto &value = drafts[index];
  if (!validWifiSsid(value.ssid)) {
    lv_label_set_text(feedback, "SSID required");
    return;
  }
  if (!validWifiPassword(value.password)) {
    lv_label_set_text(feedback, "Invalid password");
    return;
  }
  if (!profiles.write(index, value)) {
    lv_label_set_text(feedback, "NVS error");
    return;
  }
  passwordVisible = false;
  refreshCredentials();
  lv_label_set_text(feedback, "Saved");
}

void onConnectProfile(lv_event_t *) {
  if (radioRestartPending()) return;
  const auto index = profiles.selected();
  if (!sameWifiCredentials(draft(), profiles.get(index))) {
    lv_label_set_text(feedback, "Save first");
    return;
  }
  if (!profiles.valid(index)) {
    lv_label_set_text(feedback, "Empty profile");
    return;
  }
  if (radioAllowWifi(false)) {
    wifiStaResume(false);
    lv_label_set_text(feedback, "");
  } else {
    lv_label_set_text(feedback, "Radio restart");
  }
}

void closeDelete(lv_event_t *) {
  lv_obj_del(deleteDialog);
  deleteDialog = nullptr;
}

void confirmDelete(lv_event_t *event) {
  deleteRequested = profiles.selected();
  closeDelete(event);
}

void onDeleteProfile(lv_event_t *) {
  if (radioRestartPending() || deleteDialog) return;
  deleteDialog = overlay();
  auto *message = label(deleteDialog, "", 12, 48, &lv_font_montserrat_16);
  lv_label_set_text_fmt(message, "Delete NET %u?", unsigned(profiles.selected() + 1));
  button(deleteDialog, "DELETE", 12, 108, 120, 34, 0x990000, confirmDelete);
  button(deleteDialog, "CANCEL", 168, 108, 130, 34, 0x555555, closeDelete);
}

void deleteProfile() {
  const auto index = static_cast<uint8_t>(deleteRequested);
  deleteRequested = -1;
  if (!profiles.write(index, {})) {
    lv_label_set_text(feedback, "NVS error");
    return;
  }
  drafts[index] = {};
  if (requestedProfile == index) requestWifiOff();
  passwordVisible = false;
  refreshCredentials();
  lv_label_set_text(feedback, "Deleted");
}

void closeScan(lv_event_t *) {
  lv_obj_t *old = scanDialog;
  scanDialog = scanMessage = scanChoices = scanDetails = nullptr;
  lv_obj_del(old);
}

void selectScan(lv_event_t *event) {
  if (!scanChoices) return;
  const size_t index = lv_dropdown_get_selected(scanChoices);
  if (index >= scanResults.size()) return;
  const auto &network = scanResults[index];
  if (strcmp(draft().ssid, network.ssid) != 0) {
    strcpy(draft().ssid, network.ssid);
    memset(draft().password, 0, sizeof(draft().password));
  }
  passwordVisible = false;
  refreshCredentials();
  lv_label_set_text(feedback, "Unsaved");
  closeScan(event);
}

void openScanDialog() {
  scanResults.clear();
  scanDialog = overlay();
  lv_obj_t *title = label(scanDialog, "Wi-Fi scan", 10, 12, &lv_font_montserrat_16);
  lv_obj_set_style_text_color(title, lv_color_hex(0xFFFF00), 0);
  scanMessage = label(scanDialog, "Scan pending", 10, 42);
  lv_obj_set_style_text_color(scanMessage, lv_color_hex(0xFFFFFF), 0);
  button(scanDialog, "CLOSE", 215, 196, 95, 32, 0x555555, closeScan);
}

void confirmBleOff(lv_event_t *event) {
  radioAllowWifi(true);
  lv_label_set_text(scanMessage, "Restart to switch from BLE to Wi-Fi");
  lv_obj_add_state(lv_event_get_target(event), LV_STATE_DISABLED);
}

void onScan(lv_event_t *) {
  if (radioRestartPending() || scanRequested || scanRunning || editor || scanDialog) return;
  if (radioBleOwnsStack()) {
    openScanDialog();
    lv_label_set_text(scanMessage, "BLE will stop on restart.\nContinue?");
    button(scanDialog, "CONTINUE", 105, 196, 100, 32, 0x007700, confirmBleOff);
    return;
  }
  if (radioAllowWifi(true)) wifiStaResume(true);
}

void scanNotice(const char *text) {
  if (scanMessage) lv_label_set_text(scanMessage, text);
}

void showScanDetails(lv_event_t *) {
  const size_t index = lv_dropdown_get_selected(scanChoices);
  if (index >= scanResults.size()) return;
  const auto &network = scanResults[index];
  const auto *mac = network.bssid;
  lv_label_set_text_fmt(scanDetails, "%02X:%02X:%02X:%02X:%02X:%02X  CH %u  %d dBm",
                        mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
                        unsigned(network.channel), int(network.rssi));
}

void finishScan(esp_err_t result) {
  if (scanRunning) esp_wifi_clear_ap_list();
  scanRunning = scanCollecting = false;
  if (textLogsEnabled) {
    Serial.printf("[WIFI] SCAN rc=%s status=%lu ms=%lu ap=%u letti=%u ssid=%u heap=%u/%u/%u min=%u\n",
                  esp_err_to_name(result), (unsigned long)scanEventStatus.load(),
                  (unsigned long)scanDuration, unsigned(scanTotal), unsigned(scanRead),
                  unsigned(scanResults.size()), unsigned(scanHeapBefore), unsigned(scanHeapResults),
                  unsigned(ESP.getFreeHeap()), unsigned(ESP.getMinFreeHeap()));
  }
  if (!scanDialog) return;
  if (result != ESP_OK) {
    scanNotice(result == ESP_ERR_TIMEOUT ? "Scan timeout" : "Scan failed");
    return;
  }

  lv_label_set_text_fmt(scanMessage, "APs found: %u   Shown: %u",
                        unsigned(scanTotal), unsigned(scanResults.size()));
  if (!scanResults.size()) return;
  scanResults.sort();
  size_t used = 0;
  for (size_t i = 0; i < scanResults.size(); ++i) {
    const auto &network = scanResults[i];
    if (i) scanOptions[used++] = '\n';
    const size_t length = strlen(network.ssid);
    memcpy(scanOptions + used, network.ssid, length);
    used += length;
  }
  scanOptions[used] = '\0';

  scanDetails = label(scanDialog, "", 10, 59, &lv_font_montserrat_10);
  scanChoices = lv_dropdown_create(scanDialog);
  lv_obj_set_pos(scanChoices, 10, 77);
  lv_obj_set_size(scanChoices, 300, 30);
  lv_obj_set_style_text_font(scanChoices, &lv_font_montserrat_12, 0);
  lv_dropdown_set_options_static(scanChoices, scanOptions);
  auto *list = lv_dropdown_get_list(scanChoices);
  lv_obj_set_style_max_height(list, 89, 0);
  lv_obj_set_style_text_font(list, &lv_font_montserrat_12, 0);
  lv_obj_set_scroll_dir(list, LV_DIR_VER);
  lv_obj_add_event_cb(scanChoices, showScanDetails, LV_EVENT_VALUE_CHANGED, nullptr);
  showScanDetails(nullptr);
  button(scanDialog, "USA", 105, 196, 95, 32, 0x007700, selectScan);
}

void collectScanRecords() {
  for (size_t i = 0; i < SCAN_RECORDS_PER_LOOP && scanRead < scanTotal; ++i) {
    wifi_ap_record_t record{};
    const esp_err_t result = esp_wifi_scan_get_ap_record(&record);
    if (result != ESP_OK) {
      finishScan(result);
      return;
    }
    ++scanRead;
#if WIFI_SCAN_RAW_DIAGNOSTICS
    if (textLogsEnabled) {
      const auto *mac = record.bssid;
      Serial.printf("[WIFI] AP %u ssid=%.32s bssid=%02X:%02X:%02X:%02X:%02X:%02X ch=%u rssi=%d auth=%d\n",
                    unsigned(scanRead), reinterpret_cast<const char *>(record.ssid),
                    mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
                    unsigned(record.primary), int(record.rssi), int(record.authmode));
    }
#endif
    WifiScanResults::Network network{};
    memcpy(network.ssid, record.ssid, SSID_BYTES);
    memcpy(network.bssid, record.bssid, sizeof(network.bssid));
    network.rssi = record.rssi;
    network.channel = record.primary;
    scanResults.add(network);
  }
  if (scanRead == scanTotal) finishScan(ESP_OK);
}

void clearLink() {
  connectedProfile = -1;
  associated.store(false);
  address = 0;
  rssi = 0;
  eventAddress.store(0);
}

void enterRetry(uint32_t now, Failure cause) {
  failure = cause;
  clearLink();
  linkState = Link::Retry;
  linkDeadline = now + retryDelay;
  retryDelay = min(retryDelay * 2, RETRY_MAX);
}

void startLink(uint32_t now) {
  wifi_config_t config{};
  memcpy(config.sta.ssid, connectionCredentials.ssid, strlen(connectionCredentials.ssid));
  memcpy(config.sta.password, connectionCredentials.password, strlen(connectionCredentials.password));
  config.sta.threshold.rssi = -127;
  config.sta.threshold.authmode = connectionCredentials.password[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
  config.sta.pmf_cfg.capable = true;

  const esp_err_t configured = esp_wifi_set_config(WIFI_IF_STA, &config);
  if (configured != ESP_OK) {
    if (textLogsEnabled) Serial.printf("[WIFI] NET %u set_config=%s\n",
                                     unsigned(requestedProfile + 1), esp_err_to_name(configured));
    enterRetry(now, Failure::Config);
    return;
  }
  const esp_err_t connected = esp_wifi_connect();
  if (connected != ESP_OK) {
    if (textLogsEnabled) Serial.printf("[WIFI] NET %u connect=%s\n",
                                     unsigned(requestedProfile + 1), esp_err_to_name(connected));
    enterRetry(now, Failure::Connect);
    return;
  }
  failure = Failure::None;
  linkState = Link::Connecting;
  linkDeadline = now + CONNECT_TIMEOUT;
}

void stopRadio(uint32_t now) {
  if (scanRunning && !scanCollecting) esp_wifi_scan_stop();
  scanRunning = scanCollecting = false;
  if (scanRequested || (scanDialog && !scanChoices)) scanNotice("Scan cancelled");
  scanRequested = false;
  esp_wifi_clear_ap_list();
  const esp_err_t result = esp_wifi_stop();
  if (result != ESP_OK && result != ESP_ERR_WIFI_NOT_STARTED) {
    radioError = true;
    radioDeadline = now + 1000;
    return;
  }
  clearLink();
  linkState = Link::Idle;
  radio = result == ESP_OK ? Radio::Stopping : Radio::Off;
  radioDeadline = now + START_TIMEOUT;
  radioError = false;
  restartRadio = false;
}

void tickRadio(uint32_t now) {
  const uint32_t signal = events.exchange(0);
  if (radio == Radio::Stopping) {
    if ((signal & Stopped) || due(now, radioDeadline)) radio = Radio::Off;
    return;
  }

  if (radio == Radio::Off) restartRadio = false;
  if (!wantRadio || restartRadio) {
    if (radio != Radio::Off && (!radioError || due(now, radioDeadline))) stopRadio(now);
    if (!wantRadio && radio == Radio::Off && station && due(now, releaseAttempt)) {
      if (!releaseStation()) {
        releaseAttempt = now + 1000;
        radioError = true;
      }
    }
    return;
  }

  if (radio == Radio::Off) {
    clearLink();
    if (!initStation() || esp_wifi_start() != ESP_OK) {
      wantRadio = false;
      releaseAttempt = now;
      radioError = true;
      if (scanRequested) scanNotice("Wi-Fi start failed");
      scanRequested = false;
      return;
    }
    radio = Radio::Starting;
    radioDeadline = now + START_TIMEOUT;
    retryDelay = RETRY_FIRST;
    return;
  }

  if (radio == Radio::Starting) {
    if (signal & Started) radio = Radio::Running;
    else if (due(now, radioDeadline)) {
      wantRadio = false;
      releaseAttempt = now;
      radioError = true;
      radioDeadline = now;
      lv_label_set_text(feedback, "Start timeout");
    }
    return;
  }

  const uint32_t newAddress = eventAddress.load();
  if (newAddress) {
    if (newAddress != address && textLogsEnabled) {
      const auto bytes = reinterpret_cast<const uint8_t *>(&newAddress);
      Serial.printf("[WIFI] NET %u GOT_IP %u.%u.%u.%u\n",
                    unsigned(requestedProfile + 1), bytes[0], bytes[1], bytes[2], bytes[3]);
    }
    if (linkState != Link::Online) {
      connectedProfile = requestedProfile;
      linkState = Link::Online;
      retryDelay = RETRY_FIRST;
      rssiDeadline = now;
    }
    address = newAddress;
  } else if (linkState == Link::Online || (linkState == Link::Connecting && (signal & Disconnected))) {
    // Una perdita IP senza DISCONNECTED puo lasciare l'associazione attiva.
    const bool lostIp = !(signal & Disconnected);
    const uint8_t reason = lostIp ? 0 : disconnectReason.load();
    const auto cause = lostIp ? Failure::Disconnected : classifyDisconnect(reason, linkState == Link::Online);
    if (textLogsEnabled) {
      Serial.printf("[WIFI] %s reason=%u %s\n",
                    lostIp ? "LOST_IP" : "STA_DISCONNECTED", unsigned(reason), failureText(cause));
    }
    if (lostIp) esp_wifi_disconnect();
    enterRetry(now, cause);
  } else if (linkState == Link::Connecting && due(now, linkDeadline)) {
    const bool waitingForIp = associated.load();
    if (textLogsEnabled) Serial.printf("[WIFI] NET %u %s ms=%lu\n", unsigned(requestedProfile + 1),
                                     waitingForIp ? "DHCP_TIMEOUT" : "CONNECT_TIMEOUT",
                                     (unsigned long)CONNECT_TIMEOUT);
    esp_wifi_disconnect();
    enterRetry(now, waitingForIp ? Failure::Dhcp : Failure::Timeout);
  }

  if (linkState == Link::Online && due(now, rssiDeadline)) {
    wifi_ap_record_t record{};
    rssi = esp_wifi_sta_get_ap_info(&record) == ESP_OK ? record.rssi : 0;
    rssiDeadline = now + 2000;
  }

  if (scanRunning) {
    if (scanCollecting) {
      collectScanRecords();
    } else if (signal & (ScanDone | ScanFailed)) {
      scanDuration = now - scanStarted;
      if (textLogsEnabled) scanHeapResults = ESP.getFreeHeap();
      const esp_err_t counted = (signal & ScanFailed) ? ESP_FAIL : esp_wifi_scan_get_ap_num(&scanTotal);
      if (counted == ESP_OK && scanTotal) scanCollecting = true;
      else finishScan(counted);
    } else if (due(now, scanDeadline)) {
      esp_wifi_scan_stop();
      scanDuration = now - scanStarted;
      finishScan(ESP_ERR_TIMEOUT);
      restartRadio = true;
      stopRadio(now);
      scanNotice("Scan timeout");
    }
    return;
  }

  if (scanRequested && linkState != Link::Connecting) {
    if (!due(now, scanNextAttempt)) return;
    wifi_scan_config_t config{};
    config.scan_type = WIFI_SCAN_TYPE_ACTIVE;
    config.scan_time.active.max = 120;
    wifi_country_t country{};
    const bool countryKnown = textLogsEnabled && esp_wifi_get_country(&country) == ESP_OK;
    const bool background = associated.load();
    scanEventStatus.store(0);
    scanHeapBefore = textLogsEnabled ? ESP.getFreeHeap() : 0;
    scanHeapResults = 0;
    const esp_err_t result = esp_wifi_scan_start(&config, false);
    // La disassociazione puo essere ancora in corso nel driver.
    if (result == ESP_ERR_WIFI_STATE && scanRetries < 4) {
      ++scanRetries;
      scanNextAttempt = now + 200;
      return;
    }
    scanRequested = false;
    scanRunning = result == ESP_OK;
    scanCollecting = false;
    scanStarted = now;
    scanDuration = 0;
    scanTotal = scanRead = 0;
    scanDeadline = now + SCAN_TIMEOUT;
    if (scanRunning) {
      if (countryKnown) {
        Serial.printf("[WIFI] SCAN country=%.3s schan=%u nchan=%u policy=%u bg=%u\n",
                      country.cc, unsigned(country.schan), unsigned(country.nchan),
                      unsigned(country.policy), unsigned(background));
      }
      scanNotice("Scanning...");
    } else {
      finishScan(result);
    }
    return;
  }

  if (requestedProfile >= 0 && (linkState == Link::Idle || (linkState == Link::Retry && due(now, linkDeadline)))) startLink(now);
}

}  // namespace

void wifiStaLoadCredentials() {
  ntpLoad();
  profiles.load();
  for (uint8_t i = 0; i < WifiProfiles::Count; ++i) drafts[i] = profiles.get(i);
}

void wifiStaCreateSettings(lv_obj_t *parent) {
  wifiButton = button(parent, "WIFI OFF", 10, 5, 76, 26, 0x555555, onToggle);
  settingsState = label(parent, "OFF", 91, 12, &lv_font_montserrat_10);
  settingsIp = label(parent, "IP: --", 10, 34, &lv_font_montserrat_10);
}

void wifiStaCreateNet(lv_obj_t *parent, const char *title, const char *version) {
  lv_obj_set_style_pad_all(parent, 0, 0);
  lv_obj_clear_flag(parent, LV_OBJ_FLAG_SCROLLABLE);
  // Il genitore e' il contenitore delle pagine, il suo genitore e' il tabview.
  lv_obj_t *tabs = lv_obj_get_parent(lv_obj_get_parent(parent));
  lv_obj_add_event_cb(tabs, onNetVisibility, LV_EVENT_VALUE_CHANGED, nullptr);
  label(parent, title, 10, 3, &lv_font_montserrat_16);
  tcpButton = button(parent, "TCP OFF", 208, 2, 102, 22, 0x555555, [](lv_event_t *) {
    if (radioRestartPending()) return;
    if (WebControl::busy()) lv_label_set_text(feedback, "Turn WEB off");
    else TcpK3ng::setEnabled(!TcpK3ng::enabled());
  });
  lv_obj_set_style_text_font(lv_obj_get_child(tcpButton, 0), &lv_font_montserrat_10, 0);
  lv_obj_t *firmware = label(parent, "", 10, 24, &lv_font_montserrat_10);
  lv_label_set_text_fmt(firmware, "FW %s - IW1RMM", version);
  feedback = label(parent, "", 186, 24, &lv_font_montserrat_10);
  lv_obj_set_width(feedback, 124);
  lv_label_set_long_mode(feedback, LV_LABEL_LONG_DOT);

  for (uint8_t i = 0; i < WifiProfiles::Count; ++i) {
    profileButtons[i] = button(parent, "", 10 + 102 * i, 43, 96, 28, 0x555555, onSelectProfile,
                               reinterpret_cast<void *>(static_cast<uintptr_t>(i)));
  }

  netState = label(parent, "NET OFF | Wi-Fi off", 10, 76);
  lv_obj_set_width(netState, 184);
  lv_label_set_long_mode(netState, LV_LABEL_LONG_DOT);
  lv_obj_set_style_text_color(netState, lv_color_hex(0xB0B0B0), 0);
  netConnected = label(parent, "Connected: --", 198, 76, &lv_font_montserrat_10);
  netIp = label(parent, "IP: --", 10, 94, &lv_font_montserrat_10);
  netRssi = label(parent, "RSSI: --", 152, 94, &lv_font_montserrat_10);
  webButton = button(parent, "WEB OFF", 233, 89, 77, 20, 0x555555, [](lv_event_t *) {
    if (WebControl::enabled()) WebControl::setEnabled(false);
    else if (WebControl::busy()) lv_label_set_text(feedback, "WEB busy");
    else if (TcpK3ng::enabled()) lv_label_set_text(feedback, "Turn TCP off");
    else if (!wifiStaTcpAddress()) lv_label_set_text(feedback, "Connect Wi-Fi");
    else {
      lv_label_set_text(feedback, "");
      WebControl::setEnabled(true);
    }
  });
  lv_obj_set_style_text_font(lv_obj_get_child(webButton, 0), &lv_font_montserrat_10, 0);

  label(parent, "SSID", 10, 114);
  netSsid = button(parent, "", 54, 111, 256, 21, 0x555555, onEdit);
  auto *ssidText = lv_obj_get_child(netSsid, 0);
  lv_obj_set_width(ssidText, 238);
  lv_obj_set_style_text_align(ssidText, LV_TEXT_ALIGN_LEFT, 0);
  lv_label_set_long_mode(ssidText, LV_LABEL_LONG_DOT);

  label(parent, "PWD", 10, 138);
  netPassword = button(parent, "", 54, 135, 182, 21, 0x555555, onEdit, &passwordVisible);
  auto *passwordText = lv_obj_get_child(netPassword, 0);
  lv_obj_set_width(passwordText, 164);
  lv_obj_set_style_text_align(passwordText, LV_TEXT_ALIGN_LEFT, 0);
  lv_label_set_long_mode(passwordText, LV_LABEL_LONG_DOT);
  showButton = button(parent, "SHOW", 242, 135, 68, 21, 0x770000, onShow);

  scanButton = button(parent, "SCAN", 10, 160, 69, 25, 0x0066CC, onScan);
  button(parent, "SAVE", 85, 160, 65, 25, 0x007700, onSave);
  button(parent, "CONNECT", 156, 160, 89, 25, 0x007700, onConnectProfile);
  button(parent, "DEL", 251, 160, 59, 25, 0x990000, onDeleteProfile);
  ntpInfo = label(parent, "", 10, 189, &lv_font_montserrat_10);
  ntpToggle = button(parent, ntpEnabled() ? "NTP ON" : "NTP OFF", 166, 189, 68, 24, ntpEnabled() ? 0x0066CC : 0x555555,
      [](lv_event_t *) {
        if (ntpSetEnabled(!ntpEnabled())) {
          lv_label_set_text(lv_obj_get_child(ntpToggle, 0), ntpEnabled() ? "NTP ON" : "NTP OFF");
          lv_obj_set_style_bg_color(ntpToggle, lv_color_hex(ntpEnabled() ? 0x0066CC : 0x555555), 0);
        } else lv_label_set_text(feedback, "NTP save failed");
      });
  ntpSync = button(parent, "SYNC NOW", 239, 189, 71, 24, 0x0066CC, [](lv_event_t *) {
    ntpRequestSync();
  });
  lv_obj_set_style_text_font(lv_obj_get_child(ntpToggle, 0), &lv_font_montserrat_10, 0);
  lv_obj_set_style_text_font(lv_obj_get_child(ntpSync, 0), &lv_font_montserrat_10, 0);
  refreshCredentials();
}

lv_obj_t *createEditorKeyboard(lv_obj_t *parent, lv_obj_t *textarea, lv_keyboard_mode_t mode) {
  lv_obj_t *kb = lv_keyboard_create(parent);
  lv_obj_set_width(kb, 320);
  lv_obj_set_height(kb, 150);
  lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_obj_set_style_pad_top(kb, 1, LV_PART_ITEMS);
  lv_obj_set_style_pad_bottom(kb, 1, LV_PART_ITEMS);
  lv_obj_set_style_pad_left(kb, 2, LV_PART_ITEMS);
  lv_obj_set_style_pad_right(kb, 2, LV_PART_ITEMS);
  lv_obj_set_style_border_width(kb, 1, LV_PART_ITEMS);
  lv_keyboard_set_textarea(kb, textarea);
  lv_keyboard_set_mode(kb, mode);
  // LVGL draws the cursor only on a focused textarea
  lv_obj_add_state(textarea, LV_STATE_FOCUSED);
  lv_textarea_set_cursor_pos(textarea, LV_TEXTAREA_CURSOR_LAST);
  return kb;
}

bool wifiStaHasDriver() {
  return wantRadio || station || radio != Radio::Off;
}

void wifiStaResume(bool scan) {
  const auto index = profiles.selected();
  if (scan) {
    openScanDialog();
    scanRequested = true;
    scanNextAttempt = millis();
    scanRetries = 0;
  } else if (profiles.valid(index)) {
    const auto &credentials = profiles.get(index);
    const bool changed = requestedProfile != index || !sameWifiCredentials(connectionCredentials, credentials);
    if (changed && wantRadio && (radio == Radio::Starting || radio == Radio::Running) && linkState != Link::Idle) {
      restartRadio = true;
    }
    if (!changed && linkState == Link::Retry) linkDeadline = millis();
    requestedProfile = index;
    connectionCredentials = credentials;
  }
  wantRadio = true;
  radioError = false;
}

void wifiStaLoop(bool textLogs) {
  textLogsEnabled = textLogs;
  if (saveRequested >= 0) saveCredentials();
  if (deleteRequested >= 0) deleteProfile();
  if (!radioRestartPending() && !radioBleOwnsStack()) tickRadio(millis());
  const bool connected = wifiStaTcpAddress() != 0;
  ntpLoop(connected, textLogs);
  const uint32_t now = millis();
  if (ntpInfo && lv_obj_is_visible(ntpInfo) && now - lastClockUpdate >= 1000) {
    lastClockUpdate = now;
    char stamp[24] = "UTC unavailable";
    const time_t epoch = time(nullptr);
    struct tm utc{};
    if (gmtime_r(&epoch, &utc) && utc.tm_year >= 120) {
      strftime(stamp, sizeof(stamp), "%d/%m/%Y %H:%M:%S UTC", &utc);
    }
    lv_label_set_text_fmt(ntpInfo, "%s\n%s | RTC %s", stamp,
                          ntpStatus(), clockRtcStatus());
    if (connected && ntpEnabled()) lv_obj_clear_state(ntpSync, LV_STATE_DISABLED);
    else lv_obj_add_state(ntpSync, LV_STATE_DISABLED);
    lv_label_set_text(lv_obj_get_child(ntpToggle, 0), ntpEnabled() ? "NTP ON" : "NTP OFF");
    lv_obj_set_style_bg_color(ntpToggle, lv_color_hex(ntpEnabled() ? 0x0066CC : 0x555555), 0);
  }
  refreshConnection();
}

uint32_t wifiStaTcpAddress() {
  return wantRadio && !restartRadio && !radioRestartPending() && !radioBleOwnsStack() &&
         radio == Radio::Running && linkState == Link::Online ? address : 0;
}
