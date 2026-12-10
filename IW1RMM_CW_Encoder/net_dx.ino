// ============================================================================
// net_dx.ino — DX cluster spots (plain telnet, logs in with your callsign)
// Connects only after the DX screen (or the web page's DX panel) is first used.
// ============================================================================

static DxSpot dxSpots[DX_MAX_SPOTS];  // ring, newest at dxHead-1
static int dxHead = 0, dxCount = 0;
static uint32_t dxVersion = 0;
static volatile bool dxWanted = false;
static bool dxCwOnly = true;
static char dxStatus[64] = "DX: idle";

void dxEnable() { dxWanted = true; }

static bool dxIsCw(float khz, const char *comment) {
  String c = comment;
  c.toUpperCase();
  if (c.indexOf("FT8") >= 0 || c.indexOf("FT4") >= 0 || c.indexOf("SSB") >= 0 || c.indexOf("RTTY") >= 0 ||
      c.indexOf("PSK") >= 0 || c.indexOf("USB") >= 0 || c.indexOf("LSB") >= 0)
    return false;
  if (c.indexOf("CW") >= 0) return true;
  static const float seg[][2] = { { 1800, 1840 }, { 3500, 3570 }, { 7000, 7040 }, { 10100, 10130 }, { 14000, 14070 },
                                  { 18068, 18095 }, { 21000, 21070 }, { 24890, 24915 }, { 28000, 28070 }, { 50000, 50100 } };
  for (auto &s : seg)
    if (khz >= s[0] && khz < s[1]) return true;
  return false;
}

// "DX de W3LPL:     14025.0  JA1ABC       CW 15 dB 25 WPM CQ      1234Z"
static void dxParseLine(const String &line) {
  if (!line.startsWith("DX de ")) return;
  int colon = line.indexOf(':', 6);
  if (colon < 0) return;
  DxSpot s;
  memset(&s, 0, sizeof(s));
  strlcpy(s.spotter, line.substring(6, colon).c_str(), sizeof(s.spotter));
  String rest = line.substring(colon + 1);
  rest.trim();
  int sp1 = rest.indexOf(' ');
  if (sp1 < 0) return;
  s.khz = rest.substring(0, sp1).toFloat();
  rest = rest.substring(sp1);
  rest.trim();
  int sp2 = rest.indexOf(' ');
  String call = sp2 > 0 ? rest.substring(0, sp2) : rest;
  strlcpy(s.call, call.c_str(), sizeof(s.call));
  rest = sp2 > 0 ? rest.substring(sp2) : "";
  rest.trim();
  // time token at the end: 4 digits + 'Z'
  int z = rest.length() - 1;
  if (z >= 4 && rest[z] == 'Z' && isdigit(rest[z - 1]) && isdigit(rest[z - 4])) {
    strlcpy(s.time, rest.substring(z - 4, z).c_str(), sizeof(s.time));
    rest = rest.substring(0, z - 4);
    rest.trim();
  }
  strlcpy(s.comment, rest.c_str(), sizeof(s.comment));
  if (s.khz < 1000 || s.call[0] == 0) return;
  if (dxCwOnly && !dxIsCw(s.khz, s.comment)) return;
  NET_LOCK();
  dxSpots[dxHead] = s;
  dxHead = (dxHead + 1) % DX_MAX_SPOTS;
  if (dxCount < DX_MAX_SPOTS) dxCount++;
  dxVersion++;
  NET_UNLOCK();
}

// Runs in netTask
void dxTaskStep(bool online) {
  static WiFiClient cli;
  static uint32_t lastTry = 0, connMs = 0;
  static bool loginSent = false;
  static String line;
  if (!dxWanted || !online || stationCall.length() == 0) {
    if (cli.connected()) cli.stop();
    if (dxWanted && stationCall.length() == 0) strlcpy(dxStatus, "DX: set your callsign in Setup", sizeof(dxStatus));
    else if (dxWanted && !online) strlcpy(dxStatus, "DX: waiting for WiFi", sizeof(dxStatus));
    return;
  }
  if (!cli.connected()) {
    if (lastTry && millis() - lastTry < 30000) return;
    lastTry = millis();
    String host;
    uint16_t port;
    netGetDxHost(host, port);
    snprintf(dxStatus, sizeof(dxStatus), "DX: connecting %s", host.c_str());
    if (cli.connect(host.c_str(), port, 6000)) {
      connMs = millis();
      loginSent = false;
      line = "";
      snprintf(dxStatus, sizeof(dxStatus), "DX: %s as %s", host.c_str(), stationCall.c_str());
    } else {
      snprintf(dxStatus, sizeof(dxStatus), "DX: can't reach %s, retry 30s", host.c_str());
    }
    return;
  }
  int budget = 1024;
  while (cli.available() && budget-- > 0) {
    char c = cli.read();
    if (c == '\r') continue;
    if (c == '\n') {
      dxParseLine(line);
      line = "";
    } else if (line.length() < 200) {
      line += c;
    }
  }
  if (!loginSent) {
    String l = line;
    l.toLowerCase();
    if (l.indexOf("login") >= 0 || l.indexOf("call") >= 0 || millis() - connMs > 6000) {
      cli.print(stationCall + "\r\n");
      loginSent = true;
      line = "";
    }
  }
}

String dxJson() {
  String j = "{\"status\":\"" + jsonEsc(dxStatus) + "\",\"cw\":" + (dxCwOnly ? "true" : "false") + ",\"spots\":[";
  NET_LOCK();
  for (int i = 0; i < dxCount; i++) {
    const DxSpot &s = dxSpots[(dxHead - 1 - i + DX_MAX_SPOTS) % DX_MAX_SPOTS];
    if (i) j += ",";
    j += "{\"t\":\"" + String(s.time) + "\",\"f\":" + String(s.khz, 1) + ",\"c\":\"" + jsonEsc(s.call) + "\",\"b\":\"" +
         bandFromKHz(s.khz) + "\",\"m\":\"" + jsonEsc(s.comment) + "\",\"by\":\"" + jsonEsc(s.spotter) + "\"}";
  }
  NET_UNLOCK();
  return j + "]}";
}

void dxSetCwOnly(bool cw) {
  NET_LOCK();
  if (cw != dxCwOnly) {
    dxCwOnly = cw;
    dxCount = dxHead = 0;
    dxVersion++;
  }
  NET_UNLOCK();
}

// ---------------------------------------------------------------------------
// DX screen
// ---------------------------------------------------------------------------
static struct {
  lv_obj_t *lblStatus, *list, *btnFilter;
  uint32_t shownVersion;
  DxSpot sel;
} dxs;

static void onDxLogIt(lv_event_t *e) {
  closePopup();
  qlogPrefill(dxs.sel.call, bandFromKHz(dxs.sel.khz));
}

static void onDxRow(lv_event_t *e) {
  int idx = (int)(intptr_t)lv_event_get_user_data(e);
  NET_LOCK();
  if (idx >= dxCount) {
    NET_UNLOCK();
    return;
  }
  dxs.sel = dxSpots[(dxHead - 1 - idx + DX_MAX_SPOTS) % DX_MAX_SPOTS];
  NET_UNLOCK();
  char title[40];
  snprintf(title, sizeof(title), "%s  %.1f", dxs.sel.call, dxs.sel.khz);
  lv_obj_t *box = createPopupBase(title);
  lv_obj_t *l = lv_label_create(box);
  char b[120];
  snprintf(b, sizeof(b), "%s  %sZ  by %s\n%s", bandFromKHz(dxs.sel.khz), dxs.sel.time, dxs.sel.spotter, dxs.sel.comment);
  lv_label_set_text(l, b);
  lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(l, 210);
  lv_obj_set_style_text_font(l, &lv_font_montserrat_12, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(0xDDDDDD), 0);
  lv_obj_align(l, LV_ALIGN_TOP_MID, 0, 22);
  lv_obj_t *ok = lv_btn_create(box);
  lv_obj_set_size(ok, 100, 30);
  lv_obj_align(ok, LV_ALIGN_BOTTOM_LEFT, 0, 0);
  lv_obj_set_style_bg_color(ok, lv_color_hex(0x5A2D7A), 0);
  lv_obj_t *lo = lv_label_create(ok);
  lv_label_set_text(lo, LV_SYMBOL_LIST " Log it");
  lv_obj_center(lo);
  lv_obj_add_event_cb(ok, onDxLogIt, LV_EVENT_CLICKED, NULL);
  lv_obj_t *no = lv_btn_create(box);
  lv_obj_set_size(no, 100, 30);
  lv_obj_align(no, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
  lv_obj_set_style_bg_color(no, lv_color_hex(0x444444), 0);
  lv_obj_t *ln = lv_label_create(no);
  lv_label_set_text(ln, "Close");
  lv_obj_center(ln);
  lv_obj_add_event_cb(no, onPopupCancel, LV_EVENT_CLICKED, NULL);
}

static void dxRebuildList() {
  lv_obj_clean(dxs.list);
  NET_LOCK();
  int n = min(dxCount, 20);
  DxSpot tmp[20];
  for (int i = 0; i < n; i++) tmp[i] = dxSpots[(dxHead - 1 - i + DX_MAX_SPOTS) % DX_MAX_SPOTS];
  dxs.shownVersion = dxVersion;
  NET_UNLOCK();
  if (n == 0) {
    lv_obj_t *l = lv_label_create(dxs.list);
    lv_label_set_text(l, "No spots yet...");
    lv_obj_set_style_text_color(l, lv_color_hex(0x888888), 0);
    return;
  }
  for (int i = 0; i < n; i++) {
    lv_obj_t *row = lv_obj_create(dxs.list);
    lv_obj_set_size(row, 300, 20);
    lv_obj_set_style_pad_all(row, 1, 0);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_set_style_radius(row, 0, 0);
    lv_obj_set_style_bg_color(row, lv_color_hex(i % 2 ? 0x14142A : 0x1C1C38), 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(row, onDxRow, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    char b[80];
    snprintf(b, sizeof(b), "%s  %8.1f  #FFFF00 %-10s#  %s", tmp[i].time, tmp[i].khz, tmp[i].call, tmp[i].comment);
    lv_obj_t *l = lv_label_create(row);
    lv_label_set_recolor(l, true);
    lv_label_set_text(l, b);
    lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
    lv_obj_set_width(l, 296);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(0xFFFFFF), 0);
  }
}

static void onDxFilter(lv_event_t *e) {
  dxSetCwOnly(!dxCwOnly);
  toolsBtnSetText(dxs.btnFilter, dxCwOnly ? "CW only" : "All modes");
  dxRebuildList();
}

void dxLoop() {
  if (!dxs.list) return;
  static uint32_t last = 0;
  if (millis() - last < 1000) return;
  last = millis();
  lv_label_set_text(dxs.lblStatus, dxStatus);
  NET_LOCK();
  bool changed = dxVersion != dxs.shownVersion;
  NET_UNLOCK();
  if (changed && !popupBox) dxRebuildList();
}

static void dxClosed() { dxs.lblStatus = dxs.list = dxs.btnFilter = NULL; }

void dxOpen() {
  lv_obj_t *s = toolsScreenOpen("DX Spots", dxClosed);
  if (!radioModeIsWifi()) {
    lv_obj_t *l = toolsLabel(s, "DX spots need WiFi.\n\nSettings tab > RADIO, or\nTools > Setup > Use WiFi.", 20, 60,
                             &lv_font_montserrat_16, 0xFFFFFF);
    (void)l;
    return;
  }
  dxEnable();
  dxs.btnFilter = toolsBtn(s, dxCwOnly ? "CW only" : "All modes", 150, 1, 84, 24, onDxFilter, 0x1F4F7F);
  dxs.lblStatus = toolsLabel(s, dxStatus, 6, 30, &lv_font_montserrat_10, 0x9AD0FF);
  dxs.list = lv_obj_create(s);
  lv_obj_set_size(dxs.list, 316, 196);
  lv_obj_set_pos(dxs.list, 2, 44);
  lv_obj_set_style_bg_color(dxs.list, lv_color_hex(0x0A0A1A), 0);
  lv_obj_set_style_border_width(dxs.list, 0, 0);
  lv_obj_set_style_pad_all(dxs.list, 2, 0);
  lv_obj_set_style_pad_row(dxs.list, 1, 0);
  lv_obj_set_flex_flow(dxs.list, LV_FLEX_FLOW_COLUMN);
  dxs.shownVersion = 0xFFFFFFFF;
  dxRebuildList();
}
