// ============================================================================
// net_solar.ino — solar & band conditions from hamqsl.com (N0NBH), hourly
// HTTPS without certificate check: public read-only data, nothing is sent.
// ============================================================================
#include <WiFiClientSecure.h>

static SolarData solar;
static uint32_t solarVersion = 0;
static char solarStatus[48] = "Solar: waiting for WiFi";
static volatile bool solarRefreshReq = false;

static void xmlTag(const String &x, const char *tag, char *out, size_t n) {
  String open = String("<") + tag + ">";
  int a = x.indexOf(open);
  if (a < 0) {
    out[0] = 0;
    return;
  }
  a += open.length();
  int b = x.indexOf('<', a);
  String v = x.substring(a, b);
  v.trim();
  strlcpy(out, v.c_str(), n);
}

static bool solarFetch() {
  // TLS needs ~40 KB while connected; skip (and retry later) rather than
  // squeeze the rest of the system
  if (ESP.getFreeHeap() < 52000 || ESP.getMaxAllocHeap() < 36000) {
    snprintf(solarStatus, sizeof(solarStatus), "Solar: low memory, retry later");
    Serial.printf("[MEM] solar skipped: free=%u largest=%u\n", ESP.getFreeHeap(), ESP.getMaxAllocHeap());
    return false;
  }
  Serial.printf("[MEM] before solar: free=%u largest=%u\n", ESP.getFreeHeap(), ESP.getMaxAllocHeap());
  WiFiClientSecure *cli = new WiFiClientSecure;
  if (!cli) return false;
  cli->setInsecure();
  cli->setTimeout(8);
  bool ok = false;
  // Plain HTTP/1.0 GET (no chunked encoding); HTTPClient is avoided because it
  // drags strptime() into IRAM, which is full with WiFi + Bluetooth linked.
  if (cli->connect("www.hamqsl.com", 443, 8000)) {
    cli->print("GET /solarxml.php HTTP/1.0\r\nHost: www.hamqsl.com\r\nUser-Agent: CYD-CW-Keyer\r\nConnection: close\r\n\r\n");
    String x;
    x.reserve(6000);
    uint32_t t0 = millis();
    while ((cli->connected() || cli->available()) && millis() - t0 < 10000 && x.length() < 12000) {
      while (cli->available() && x.length() < 12000) x += (char)cli->read();
      vTaskDelay(10 / portTICK_PERIOD_MS);
    }
    cli->stop();
    int code = x.startsWith("HTTP/") ? x.substring(9, 12).toInt() : 0;
    int body = x.indexOf("\r\n\r\n");
    if (code == 200 && body > 0) {
      x.remove(0, body + 4);
      SolarData d;
      memset(&d, 0, sizeof(d));
      xmlTag(x, "solarflux", d.sfi, sizeof(d.sfi));
      xmlTag(x, "sunspots", d.ssn, sizeof(d.ssn));
      xmlTag(x, "aindex", d.aidx, sizeof(d.aidx));
      xmlTag(x, "kindex", d.kidx, sizeof(d.kidx));
      xmlTag(x, "xray", d.xray, sizeof(d.xray));
      xmlTag(x, "geomagfield", d.geomag, sizeof(d.geomag));
      xmlTag(x, "signalnoise", d.noise, sizeof(d.noise));
      xmlTag(x, "updated", d.updated, sizeof(d.updated));
      static const char *names[4] = { "80m-40m", "30m-20m", "17m-15m", "12m-10m" };
      for (int b = 0; b < 4; b++)
        for (int t = 0; t < 2; t++) {
          String key = String("<band name=\"") + names[b] + "\" time=\"" + (t ? "night" : "day") + "\">";
          int a = x.indexOf(key);
          if (a >= 0) {
            a += key.length();
            strlcpy(d.band[b][t], x.substring(a, x.indexOf('<', a)).c_str(), sizeof(d.band[b][t]));
          }
        }
      d.valid = d.sfi[0] != 0;
      if (d.valid) {
        NET_LOCK();
        solar = d;
        solarVersion++;
        NET_UNLOCK();
        ok = true;
      }
    }
    snprintf(solarStatus, sizeof(solarStatus), ok ? "Solar: updated" : "Solar: error %d", code);
  } else {
    snprintf(solarStatus, sizeof(solarStatus), "Solar: connect failed");
  }
  delete cli;
  Serial.printf("[MEM] after solar: free=%u min-ever=%u\n", ESP.getFreeHeap(), ESP.getMinFreeHeap());
  return ok;
}

// Runs in netTask
void solarTaskStep(bool online) {
  static uint32_t last = 0;
  static bool okOnce = false;
  if (!online) return;
  uint32_t every = okOnce ? 3600000UL : 300000UL;  // hourly, retry 5 min
  if (last == 0 || millis() - last > every || solarRefreshReq) {
    solarRefreshReq = false;
    last = millis();
    if (solarFetch()) okOnce = true;
  }
}

String solarJson() {
  NET_LOCK();
  SolarData d = solar;
  NET_UNLOCK();
  String j = "{\"status\":\"" + jsonEsc(solarStatus) + "\",\"valid\":" + (d.valid ? "true" : "false");
  if (d.valid) {
    j += ",\"sfi\":\"" + String(d.sfi) + "\",\"ssn\":\"" + d.ssn + "\",\"a\":\"" + d.aidx + "\",\"k\":\"" + d.kidx +
         "\",\"xray\":\"" + d.xray + "\",\"geomag\":\"" + jsonEsc(d.geomag) + "\",\"noise\":\"" + jsonEsc(d.noise) +
         "\",\"updated\":\"" + jsonEsc(d.updated) + "\",\"bands\":[";
    for (int b = 0; b < 4; b++) {
      if (b) j += ",";
      j += "[\"" + String(d.band[b][0]) + "\",\"" + d.band[b][1] + "\"]";
    }
    j += "]";
  }
  return j + "}";
}

// ---------------------------------------------------------------------------
// Solar screen
// ---------------------------------------------------------------------------
static struct {
  lv_obj_t *lblTop, *lblBands, *lblDay, *lblNight, *lblUpd, *lblStatus;
  uint32_t shown;
} sol;

static const char *condColor(const char *c) {
  if (!strcmp(c, "Good")) return "00FF66";
  if (!strcmp(c, "Fair")) return "FFDD00";
  return "FF5555";
}

static void solRefresh() {
  NET_LOCK();
  SolarData d = solar;
  sol.shown = solarVersion;
  NET_UNLOCK();
  lv_label_set_text(sol.lblStatus, solarStatus);
  if (!d.valid) {
    lv_label_set_text(sol.lblTop, "No data yet...");
    lv_label_set_text(sol.lblDay, "");
    lv_label_set_text(sol.lblNight, "");
    return;
  }
  char b[200];
  snprintf(b, sizeof(b), "SFI #FFFF00 %s#   SSN #FFFF00 %s#\nA #FFFF00 %s#   K #FFFF00 %s#   X-ray #FFFF00 %s#\nGeomag: %s\nNoise: %s",
           d.sfi, d.ssn, d.aidx, d.kidx, d.xray, d.geomag, d.noise);
  lv_label_set_text(sol.lblTop, b);
  String day = "Day\n", night = "Night\n";
  for (int i = 0; i < 4; i++) {
    day += String("#") + condColor(d.band[i][0]) + " " + d.band[i][0] + "#\n";
    night += String("#") + condColor(d.band[i][1]) + " " + d.band[i][1] + "#\n";
  }
  lv_label_set_text(sol.lblDay, day.c_str());
  lv_label_set_text(sol.lblNight, night.c_str());
  lv_label_set_text(sol.lblUpd, d.updated);
}

void solarLoop() {
  if (!sol.lblTop) return;
  static uint32_t last = 0;
  if (millis() - last < 1000) return;
  last = millis();
  NET_LOCK();
  bool ch = solarVersion != sol.shown;
  NET_UNLOCK();
  if (ch) solRefresh();
  else lv_label_set_text(sol.lblStatus, solarStatus);
}

static void onSolRefresh(lv_event_t *e) {
  solarRefreshReq = true;
  toolsToast("Refreshing...", 1200);
}
static void solClosed() { sol.lblTop = sol.lblBands = sol.lblDay = sol.lblNight = sol.lblUpd = sol.lblStatus = NULL; }

void solarOpen() {
  lv_obj_t *s = toolsScreenOpen("Solar / Bands", solClosed);
  if (!radioModeIsWifi()) {
    toolsLabel(s, "Solar data needs WiFi.\n\nSettings tab > RADIO, or\nTools > Setup > Use WiFi.", 20, 60,
               &lv_font_montserrat_16, 0xFFFFFF);
    return;
  }
  toolsBtn(s, LV_SYMBOL_REFRESH, 176, 1, 56, 24, onSolRefresh, 0x444444);
  sol.lblTop = toolsLabel(s, "", 8, 32, &lv_font_montserrat_14, 0xFFFFFF);
  lv_label_set_recolor(sol.lblTop, true);
  sol.lblBands = toolsLabel(s, "Band\n80-40m\n30-20m\n17-15m\n12-10m", 8, 120, &lv_font_montserrat_14, 0xAAAAAA);
  sol.lblDay = toolsLabel(s, "", 110, 120, &lv_font_montserrat_14, 0xFFFFFF);
  lv_label_set_recolor(sol.lblDay, true);
  sol.lblNight = toolsLabel(s, "", 210, 120, &lv_font_montserrat_14, 0xFFFFFF);
  lv_label_set_recolor(sol.lblNight, true);
  sol.lblUpd = toolsLabel(s, "", 8, 222, &lv_font_montserrat_10, 0x666666);
  sol.lblStatus = toolsLabel(s, "", 200, 206, &lv_font_montserrat_10, 0x666666);
  sol.shown = 0xFFFFFFFF;
  solRefresh();
}
