// ============================================================================
// net_core.ino — Radio mode (Bluetooth OR WiFi), WiFi connection, NTP, Setup
// Only one radio runs at a time: in WiFi mode the Bluetooth stack is never
// started and its memory is handed back to the heap.
// ============================================================================
#include <WiFi.h>
#include <WiFiUdp.h>
#include <ESPmDNS.h>
#include "esp_bt.h"

#define NET_AP_SSID "CYD-Morse"
#define NET_AP_PASS "morse1234"
#define NET_HOSTNAME "cydmorse"

RadioMode radioMode = RADIO_BT;
SemaphoreHandle_t netMutex = NULL;

// Shared state: written by netTask, read by loop()/web (hold NET_LOCK)
static struct {
  String ssid, pass, dxHost;
  uint16_t dxPort = 23;
  bool connected = false, apOn = false, mdnsOn = false;
  String ip, apIp;
  int rssi = 0;
  bool scanReq = false, scanBusy = false, scanDone = false;
  String scanList;  // '\n' separated SSIDs
  bool reconnectReq = false;
  uint32_t lastNtpMs = 0;
  bool ntpOk = false;
  char ntpStatus[32] = "NTP: waiting";
} net;

RadioMode radioModeLoad() {
  if (!netMutex) netMutex = xSemaphoreCreateMutex();
  Preferences p;
  p.begin("cydnet", true);
  radioMode = (RadioMode)p.getUChar("radio", RADIO_BT);
  net.ssid = p.getString("ssid", "");
  net.pass = p.getString("pass", "");
  net.dxHost = p.getString("dxhost", "dxc.ve7cc.net");
  net.dxPort = p.getUShort("dxport", 23);
  p.end();
  return radioMode;
}

bool radioModeIsWifi() { return radioMode == RADIO_WIFI; }

void radioModeSwitch(RadioMode m) {
  Preferences p;
  p.begin("cydnet", false);
  p.putUChar("radio", m);
  p.end();
  Serial.printf("Radio mode -> %s, restarting\n", m == RADIO_WIFI ? "WiFi" : "Bluetooth");
  delay(300);
  ESP.restart();
}

static void netSaveCreds() {
  Preferences p;
  p.begin("cydnet", false);
  NET_LOCK();
  p.putString("ssid", net.ssid);
  p.putString("pass", net.pass);
  p.putString("dxhost", net.dxHost);
  p.putUShort("dxport", net.dxPort);
  NET_UNLOCK();
  p.end();
}

// ---------------------------------------------------------------------------
// NTP (one UDP packet, no background SNTP so the local-time model stays ours)
// ---------------------------------------------------------------------------
static bool ntpQuery(time_t &utc) {
  IPAddress ip;
  if (!WiFi.hostByName("pool.ntp.org", ip)) return false;
  WiFiUDP udp;
  if (!udp.begin(12123)) return false;
  uint8_t pkt[48] = { 0 };
  pkt[0] = 0x1B;  // LI=0, VN=3, Mode=3 (client)
  udp.beginPacket(ip, 123);
  udp.write(pkt, 48);
  udp.endPacket();
  uint32_t t0 = millis();
  bool ok = false;
  while (millis() - t0 < 2000) {
    if (udp.parsePacket() >= 48) {
      udp.read(pkt, 48);
      uint32_t secs = ((uint32_t)pkt[40] << 24) | ((uint32_t)pkt[41] << 16) | ((uint32_t)pkt[42] << 8) | pkt[43];
      utc = (time_t)(secs - 2208988800UL);
      ok = utc > 1700000000;
      break;
    }
    vTaskDelay(20 / portTICK_PERIOD_MS);
  }
  udp.stop();
  return ok;
}

// implemented in net_dx.ino / net_solar.ino
void dxTaskStep(bool online);
void solarTaskStep(bool online);

// ---------------------------------------------------------------------------
// Network task (Core 1, low priority): connection, NTP, scans, DX, solar
// ---------------------------------------------------------------------------
static void netStartAp() {
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(NET_AP_SSID, NET_AP_PASS);
  NET_LOCK();
  net.apOn = true;
  net.apIp = WiFi.softAPIP().toString();
  NET_UNLOCK();
  Serial.printf("WiFi: setup AP '%s' on %s\n", NET_AP_SSID, WiFi.softAPIP().toString().c_str());
}

static void netTask(void *) {
  uint32_t beginMs = millis();
  bool wasConnected = false;
  uint32_t connectedSince = 0;
  for (;;) {
    NET_LOCK();
    String ssid = net.ssid, pass = net.pass;
    bool scanReq = net.scanReq, reconnect = net.reconnectReq;
    net.scanReq = false;
    net.reconnectReq = false;
    NET_UNLOCK();

    if (reconnect) {
      WiFi.disconnect();
      vTaskDelay(200 / portTICK_PERIOD_MS);
      if (ssid.length()) WiFi.begin(ssid.c_str(), pass.c_str());
      beginMs = millis();
    }

    bool conn = WiFi.status() == WL_CONNECTED;
    if (conn && !wasConnected) {
      connectedSince = millis();
      Serial.printf("WiFi: connected to %s, IP %s\n", ssid.c_str(), WiFi.localIP().toString().c_str());
      if (!net.mdnsOn && MDNS.begin(NET_HOSTNAME)) {
        MDNS.addService("http", "tcp", 80);
        net.mdnsOn = true;
      }
      net.lastNtpMs = 0;  // sync now
    }
    if (!conn && wasConnected) Serial.println("WiFi: disconnected");
    wasConnected = conn;

    // Fallback setup AP: no network configured, or it can't be reached
    if (!net.apOn && !conn && (ssid.length() == 0 || millis() - beginMs > 20000)) netStartAp();
    // Once connected for a while, drop the setup AP to free memory
    if (net.apOn && conn && millis() - connectedSince > 60000) {
      WiFi.softAPdisconnect(true);
      WiFi.mode(WIFI_STA);
      NET_LOCK();
      net.apOn = false;
      NET_UNLOCK();
    }

    NET_LOCK();
    net.connected = conn;
    net.ip = conn ? WiFi.localIP().toString() : "";
    net.rssi = conn ? WiFi.RSSI() : 0;
    NET_UNLOCK();

    if (scanReq) {
      NET_LOCK();
      net.scanBusy = true;
      NET_UNLOCK();
      int n = WiFi.scanNetworks(false, false);
      String list;
      for (int i = 0; i < n && i < 15; i++) {
        String s = WiFi.SSID(i);
        if (s.length() == 0 || list.indexOf(s + "\n") >= 0) continue;
        list += s + "\n";
      }
      WiFi.scanDelete();
      if (list.endsWith("\n")) list.remove(list.length() - 1);
      NET_LOCK();
      net.scanList = list;
      net.scanBusy = false;
      net.scanDone = true;
      NET_UNLOCK();
    }

    // NTP every 6 h (retry after 1 min on failure)
    uint32_t ntpEvery = net.ntpOk ? 6UL * 3600UL * 1000UL : 60000UL;
    if (conn && (net.lastNtpMs == 0 || millis() - net.lastNtpMs > ntpEvery)) {
      net.lastNtpMs = millis();
      time_t utc;
      if (ntpQuery(utc)) {
        toolsSetClockFromUtc(utc, "NTP");
        net.ntpOk = true;
        snprintf(net.ntpStatus, sizeof(net.ntpStatus), "NTP: synced");
        Serial.println("NTP: clock synced");
      } else {
        snprintf(net.ntpStatus, sizeof(net.ntpStatus), "NTP: failed, retrying");
      }
    }

    dxTaskStep(conn);
    solarTaskStep(conn);
    vTaskDelay(100 / portTICK_PERIOD_MS);
  }
}

void netSetup() {
  // Hand Bluetooth controller memory back to the heap (BT is off in this mode)
  uint32_t h0 = ESP.getFreeHeap();
  esp_err_t rel = esp_bt_controller_mem_release(ESP_BT_MODE_BTDM);
  Serial.printf("[MEM] BT mem release: %s, heap %u -> %u\n", esp_err_to_name(rel), h0, ESP.getFreeHeap());
  WiFi.persistent(false);
  WiFi.setHostname(NET_HOSTNAME);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  if (net.ssid.length()) {
    Serial.printf("WiFi: connecting to '%s'\n", net.ssid.c_str());
    WiFi.begin(net.ssid.c_str(), net.pass.c_str());
  }
  xTaskCreatePinnedToCore(netTask, "NetTask", 10240, NULL, 1, NULL, 1);
}

String netStatusLine() {
  if (!radioModeIsWifi()) return bleEnabled ? (bleClientConnected ? "BT connected" : "BT waiting") : "Radio: Bluetooth (off)";
  NET_LOCK();
  String s;
  if (net.connected) s = "WiFi " + net.ip;
  else if (net.apOn) s = String("AP ") + NET_AP_SSID + " " + net.apIp;
  else s = "WiFi connecting...";
  NET_UNLOCK();
  return s;
}

// ---------------------------------------------------------------------------
// Setup screen
// ---------------------------------------------------------------------------
static struct {
  lv_obj_t *lblStatus, *taSsid, *taPass, *taCall, *taDx, *ddScan, *btnScan;
} ns;

static void nsRefresh() {
  if (!ns.lblStatus) return;
  String s;
  if (!radioModeIsWifi()) {
    s = "Radio: Bluetooth. WiFi is off.\nSave settings, then switch to WiFi.";
  } else {
    NET_LOCK();
    if (net.connected) s = "Connected: " + net.ssid + " (" + String(net.rssi) + " dBm)\nhttp://" + net.ip + "  " + NET_HOSTNAME ".local";
    else if (net.ssid.length()) s = "Connecting to " + net.ssid + "...";
    else s = "No WiFi network set.";
    if (net.apOn) s += String("\nSetup AP: ") + NET_AP_SSID + " / " + NET_AP_PASS + "  http://" + net.apIp;
    if (net.scanBusy) s += "\nScanning...";
    NET_UNLOCK();
  }
  lv_label_set_text(ns.lblStatus, s.c_str());
}

static void onNsRadio(lv_event_t *e) { onRadioBtn(e); }  // confirm popup (tools_core)

static void onNsScan(lv_event_t *e) {
  if (!radioModeIsWifi()) {
    toolsToast("Switch the radio to WiFi to scan. You can type the network name now.", 3500, 0xAA5500);
    return;
  }
  NET_LOCK();
  net.scanReq = true;
  NET_UNLOCK();
  toolsToast("Scanning WiFi...", 1500);
}

static void onNsPick(lv_event_t *e) {
  char b[40];
  lv_dropdown_get_selected_str(ns.ddScan, b, sizeof(b));
  lv_textarea_set_text(ns.taSsid, b);
  lv_obj_add_flag(ns.ddScan, LV_OBJ_FLAG_HIDDEN);
}

static void onNsSave(lv_event_t *e) {
  String ssid = lv_textarea_get_text(ns.taSsid);
  String pass = lv_textarea_get_text(ns.taPass);
  String dx = lv_textarea_get_text(ns.taDx);
  String call = lv_textarea_get_text(ns.taCall);
  ssid.trim();
  dx.trim();
  call.trim();
  call.toUpperCase();
  NET_LOCK();
  bool wifiChanged = ssid != net.ssid || pass.length() > 0;
  net.ssid = ssid;
  if (pass.length()) net.pass = pass;
  int colon = dx.lastIndexOf(':');
  if (colon > 0) {
    net.dxHost = dx.substring(0, colon);
    net.dxPort = dx.substring(colon + 1).toInt();
  } else if (dx.length()) {
    net.dxHost = dx;
  }
  if (wifiChanged) net.reconnectReq = true;
  NET_UNLOCK();
  netSaveCreds();
  stationCall = call;
  toolsSaveStation();
  lv_textarea_set_text(ns.taPass, "");
  toolsToast(radioModeIsWifi() ? "Saved. Connecting..." : "Saved. Switch the radio to WiFi to connect.", 2500, 0x007700);
}

static void nsClosed() { memset(&ns, 0, sizeof(ns)); }

static lv_obj_t *nsTa(lv_obj_t *s, int x, int y, int w, const char *ph, const char *val, int maxLen) {
  lv_obj_t *ta = lv_textarea_create(s);
  lv_obj_set_size(ta, w, 34);
  lv_obj_set_pos(ta, x, y);
  lv_textarea_set_one_line(ta, true);
  lv_textarea_set_max_length(ta, maxLen);
  lv_textarea_set_placeholder_text(ta, ph);
  lv_textarea_set_text(ta, val);
  lv_obj_set_style_text_font(ta, &lv_font_montserrat_12, 0);
  lv_obj_set_style_pad_all(ta, 7, 0);
  toolsKeyboardFor(s, ta);
  return ta;
}

void netSetupOpen() {
  lv_obj_t *s = toolsScreenOpen("Setup", nsClosed);
  ns.lblStatus = toolsLabel(s, "", 6, 30, &lv_font_montserrat_10, 0x9AD0FF);
  lv_obj_set_width(ns.lblStatus, 220);
  lv_label_set_long_mode(ns.lblStatus, LV_LABEL_LONG_WRAP);
  toolsBtn(s, radioModeIsWifi() ? "Use\nBluetooth" : "Use\nWiFi", 232, 30, 82, 40, onNsRadio, 0x2D2D7A);

  NET_LOCK();
  String ssid = net.ssid, dx = net.dxHost + ":" + String(net.dxPort);
  NET_UNLOCK();
  ns.btnScan = toolsBtn(s, LV_SYMBOL_WIFI " Scan", 6, 76, 64, 34, onNsScan, 0x1F4F7F);
  ns.taSsid = nsTa(s, 74, 76, 240, "WiFi network name", ssid.c_str(), 32);
  ns.ddScan = lv_dropdown_create(s);
  lv_obj_set_size(ns.ddScan, 240, 34);
  lv_obj_set_pos(ns.ddScan, 74, 76);
  lv_obj_add_flag(ns.ddScan, LV_OBJ_FLAG_HIDDEN);
  lv_obj_add_event_cb(ns.ddScan, onNsPick, LV_EVENT_VALUE_CHANGED, NULL);
  ns.taPass = nsTa(s, 6, 114, 308, "WiFi password (blank = keep)", "", 63);
  lv_textarea_set_password_mode(ns.taPass, true);
  ns.taCall = nsTa(s, 6, 152, 100, "your call", stationCall.c_str(), 12);
  ns.taDx = nsTa(s, 110, 152, 204, "DX cluster host:port", dx.c_str(), 48);
  toolsBtn(s, LV_SYMBOL_SAVE " Save", 6, 192, 150, 40, onNsSave, 0x007700, &lv_font_montserrat_16);
  toolsLabel(s, "Web page works in\nWiFi mode only", 166, 198, &lv_font_montserrat_10, 0x888888);
  nsRefresh();
}

// ---------------------------------------------------------------------------
// loop() hook: web server + setup screen refresh
// ---------------------------------------------------------------------------
void webLoop();  // net_web.ino

void netLoop() {
  if (!radioModeIsWifi()) return;
  webLoop();
  if (ns.lblStatus) {
    static uint32_t last = 0;
    if (millis() - last > 1000) {
      last = millis();
      nsRefresh();
    }
    NET_LOCK();
    bool done = net.scanDone;
    String list = net.scanList;
    net.scanDone = false;
    NET_UNLOCK();
    if (done) {
      if (list.length() == 0) toolsToast("No networks found", 2000, 0xAA5500);
      else {
        lv_dropdown_set_options(ns.ddScan, list.c_str());
        lv_obj_clear_flag(ns.ddScan, LV_OBJ_FLAG_HIDDEN);
        lv_dropdown_open(ns.ddScan);
      }
    }
  }
}

// Accessors used by the web page
String netGetSsid() {
  NET_LOCK();
  String s = net.ssid;
  NET_UNLOCK();
  return s;
}
String netGetDx() {
  NET_LOCK();
  String s = net.dxHost + ":" + String(net.dxPort);
  NET_UNLOCK();
  return s;
}
void netGetDxHost(String &h, uint16_t &p) {
  NET_LOCK();
  h = net.dxHost;
  p = net.dxPort;
  NET_UNLOCK();
}
void netSetFromWeb(const String &ssid, const String &pass, const String &dx) {
  NET_LOCK();
  bool changed = (ssid.length() && ssid != net.ssid) || pass.length();
  if (ssid.length()) net.ssid = ssid;
  if (pass.length()) net.pass = pass;
  int colon = dx.lastIndexOf(':');
  if (colon > 0) {
    net.dxHost = dx.substring(0, colon);
    net.dxPort = dx.substring(colon + 1).toInt();
  } else if (dx.length()) net.dxHost = dx;
  if (changed) net.reconnectReq = true;
  NET_UNLOCK();
  netSaveCreds();
}
String netStatusJson() {
  NET_LOCK();
  String s = "\"ssid\":\"" + jsonEsc(net.ssid) + "\",\"ip\":\"" + net.ip + "\",\"rssi\":" + String(net.rssi) +
             ",\"ap\":" + (net.apOn ? "true" : "false") + ",\"ntp\":\"" + String(net.ntpStatus) + "\"";
  NET_UNLOCK();
  return s;
}
