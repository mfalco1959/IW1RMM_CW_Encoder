// ============================================================================
// tools_log.ino — quick QSO log, saved as ADIF on the SD card (/qsolog.adi)
// Import the file into any logging program (or download it from the web page).
// ============================================================================

#define QLOG_FILE "/qsolog.adi"
static const char *QLOG_BANDS = "160m\n80m\n60m\n40m\n30m\n20m\n17m\n15m\n12m\n10m\n6m\n2m";

static struct {
  lv_obj_t *taCall, *taRstS, *taRstR, *taNote, *ddBand, *lblInfo, *lblRecent;
  time_t timeOnUtc = 0;
  String recent[5];
  int count = -1;  // QSOs in file, -1 = not scanned yet
  String preCall, preBand;
} ql;

const char *bandFromKHz(float k) {
  if (k >= 1800 && k <= 2000) return "160m";
  if (k >= 3500 && k <= 4000) return "80m";
  if (k >= 5250 && k <= 5450) return "60m";
  if (k >= 7000 && k <= 7300) return "40m";
  if (k >= 10100 && k <= 10150) return "30m";
  if (k >= 14000 && k <= 14350) return "20m";
  if (k >= 18068 && k <= 18168) return "17m";
  if (k >= 21000 && k <= 21450) return "15m";
  if (k >= 24890 && k <= 24990) return "12m";
  if (k >= 28000 && k <= 29700) return "10m";
  if (k >= 50000 && k <= 54000) return "6m";
  if (k >= 144000 && k <= 148000) return "2m";
  return "";
}

static void adifField(String &r, const char *name, const String &v) {
  if (v.length() == 0) return;
  r += "<";
  r += name;
  r += ":";
  r += String(v.length());
  r += ">";
  r += v;
  r += " ";
}

// Count records and pick the last few calls (reads the tail of the file only)
static void qlScan() {
  if (ql.count >= 0 || !sdAvailable) return;
  ql.count = 0;
  File f = SD.open(QLOG_FILE, FILE_READ);
  if (!f) return;
  size_t sz = f.size();
  // count <EOR> in 512-byte chunks
  char buf[513];
  while (f.available()) {
    int n = f.read((uint8_t *)buf, 512);
    buf[n] = 0;
    for (char *p = buf; (p = strstr(p, "<EOR>")) != NULL; p += 5) ql.count++;
  }
  // last ~1.5 KB for recent calls
  size_t start = sz > 1500 ? sz - 1500 : 0;
  f.seek(start);
  String tail = f.readString();
  f.close();
  int idx = 0, found = 0;
  String calls[5];
  while ((idx = tail.indexOf("<CALL:", idx)) >= 0) {
    int gt = tail.indexOf('>', idx);
    int len = tail.substring(idx + 6, gt).toInt();
    String c = tail.substring(gt + 1, gt + 1 + len);
    int t = tail.indexOf("<TIME_ON:", gt);
    String tm = t > 0 ? tail.substring(tail.indexOf('>', t) + 1, tail.indexOf('>', t) + 5) : "";
    for (int i = 4; i > 0; i--) calls[i] = calls[i - 1];
    calls[0] = tm + "Z  " + c;
    found++;
    idx = gt;
  }
  for (int i = 0; i < 5; i++) ql.recent[i] = calls[i];
}

static void qlRefresh() {
  if (!ql.lblInfo) return;
  char b[80];
  if (!sdAvailable) snprintf(b, sizeof(b), "#FF5555 No SD card - insert one to log#");
  else if (!toolsClockValid()) snprintf(b, sizeof(b), "#FFAA00 Clock not set - times will be wrong#");
  else snprintf(b, sizeof(b), "SD %s  -  %d QSOs logged", QLOG_FILE, ql.count < 0 ? 0 : ql.count);
  lv_label_set_text(ql.lblInfo, b);
  String r = "Recent:\n";
  for (int i = 0; i < 5; i++)
    if (ql.recent[i].length()) r += "  " + ql.recent[i] + "\n";
  lv_label_set_text(ql.lblRecent, r.c_str());
}

static void qlClear() {
  lv_textarea_set_text(ql.taCall, "");
  lv_textarea_set_text(ql.taNote, "");
  lv_textarea_set_text(ql.taRstS, "599");
  lv_textarea_set_text(ql.taRstR, "599");
  ql.timeOnUtc = 0;
}

static void onQlCallChanged(lv_event_t *e) {
  const char *t = lv_textarea_get_text(ql.taCall);
  if (t[0] && ql.timeOnUtc == 0) ql.timeOnUtc = toolsUtcNow();
  if (!t[0]) ql.timeOnUtc = 0;
}

static void onQlSave(lv_event_t *e) {
  String call = lv_textarea_get_text(ql.taCall);
  call.trim();
  call.toUpperCase();
  if (call.length() < 3) {
    toolsToast("Enter a callsign first", 2000, 0xAA5500);
    return;
  }
  if (!sdAvailable) {
    toolsToast("No SD card", 2000, 0xAA0000);
    return;
  }
  time_t off = toolsUtcNow();
  time_t on = ql.timeOnUtc ? ql.timeOnUtc : off;
  struct tm tOn, tOff;
  gmtime_r(&on, &tOn);
  gmtime_r(&off, &tOff);
  char d[12], hOn[8], hOff[8], band[8];
  snprintf(d, sizeof(d), "%04d%02d%02d", tOn.tm_year + 1900, tOn.tm_mon + 1, tOn.tm_mday);
  snprintf(hOn, sizeof(hOn), "%02d%02d%02d", tOn.tm_hour, tOn.tm_min, tOn.tm_sec);
  snprintf(hOff, sizeof(hOff), "%02d%02d%02d", tOff.tm_hour, tOff.tm_min, tOff.tm_sec);
  lv_dropdown_get_selected_str(ql.ddBand, band, sizeof(band));

  bool isNew = !SD.exists(QLOG_FILE);
  File f = SD.open(QLOG_FILE, FILE_APPEND);
  if (!f) {
    toolsToast("Could not open log file", 2000, 0xAA0000);
    return;
  }
  if (isNew) f.print("CYD CW Encoder QSO log\n<ADIF_VER:5>3.1.4 <PROGRAMID:16>IW1RMM_CW_Encoder <EOH>\n");
  String r;
  adifField(r, "CALL", call);
  adifField(r, "QSO_DATE", d);
  adifField(r, "TIME_ON", hOn);
  adifField(r, "TIME_OFF", hOff);
  adifField(r, "BAND", band);
  adifField(r, "MODE", "CW");
  adifField(r, "RST_SENT", lv_textarea_get_text(ql.taRstS));
  adifField(r, "RST_RCVD", lv_textarea_get_text(ql.taRstR));
  adifField(r, "COMMENT", lv_textarea_get_text(ql.taNote));
  adifField(r, "STATION_CALLSIGN", stationCall);
  r += "<EOR>\n";
  f.print(r);
  f.close();

  if (ql.count < 0) ql.count = 0;
  ql.count++;
  for (int i = 4; i > 0; i--) ql.recent[i] = ql.recent[i - 1];
  ql.recent[0] = String(hOn).substring(0, 4) + "Z  " + call + "  " + band;
  Preferences p;
  p.begin("cydtools", false);
  p.putUShort("ql_band", lv_dropdown_get_selected(ql.ddBand));
  p.end();
  toolsToast(("Logged " + call).c_str(), 1800, 0x007700);
  qlClear();
  qlRefresh();
}
static void onQlClear(lv_event_t *e) { qlClear(); }

static lv_obj_t *qlTa(lv_obj_t *s, int x, int y, int w, int maxLen, const char *ph) {
  lv_obj_t *ta = lv_textarea_create(s);
  lv_obj_set_size(ta, w, 34);
  lv_obj_set_pos(ta, x, y);
  lv_textarea_set_one_line(ta, true);
  lv_textarea_set_max_length(ta, maxLen);
  lv_textarea_set_placeholder_text(ta, ph);
  lv_obj_set_style_text_font(ta, &lv_font_montserrat_14, 0);
  lv_obj_set_style_pad_all(ta, 6, 0);
  toolsKeyboardFor(s, ta);
  return ta;
}

void qlogPrefill(const char *call, const char *band) {
  ql.preCall = call;
  ql.preBand = band;
  qlogOpen();
}

void qlogLoop() {}

static void qlogClosed() { memset(&ql.taCall, 0, sizeof(lv_obj_t *) * 7); }

void qlogOpen() {
  lv_obj_t *s = toolsScreenOpen("QSO Log", qlogClosed);
  qlScan();
  toolsLabel(s, "Call", 6, 40, &lv_font_montserrat_12, 0xFFFFFF);
  ql.taCall = qlTa(s, 36, 31, 124, 14, "callsign");
  lv_obj_add_event_cb(ql.taCall, onQlCallChanged, LV_EVENT_VALUE_CHANGED, NULL);
  ql.ddBand = lv_dropdown_create(s);
  lv_dropdown_set_options_static(ql.ddBand, QLOG_BANDS);
  lv_obj_set_size(ql.ddBand, 80, 34);
  lv_obj_set_pos(ql.ddBand, 166, 31);
  lv_obj_set_style_text_font(ql.ddBand, &lv_font_montserrat_12, 0);
  Preferences p;
  p.begin("cydtools", true);
  lv_dropdown_set_selected(ql.ddBand, p.getUShort("ql_band", 5));
  p.end();
  toolsBtn(s, LV_SYMBOL_SAVE " SAVE", 252, 31, 62, 34, onQlSave, 0x007700);

  toolsLabel(s, "S", 6, 78, &lv_font_montserrat_12, 0xFFFFFF);
  ql.taRstS = qlTa(s, 18, 69, 56, 3, "599");
  toolsLabel(s, "R", 80, 78, &lv_font_montserrat_12, 0xFFFFFF);
  ql.taRstR = qlTa(s, 92, 69, 56, 3, "599");
  ql.taNote = qlTa(s, 154, 69, 108, 30, "note / name");
  toolsBtn(s, "Clear", 266, 69, 48, 34, onQlClear, 0x444444);

  ql.lblInfo = toolsLabel(s, "", 6, 108, &lv_font_montserrat_12, 0xAAAAAA);
  lv_label_set_recolor(ql.lblInfo, true);
  ql.lblRecent = toolsLabel(s, "", 6, 128, &lv_font_montserrat_12, 0x9AD0FF);
  qlClear();
  if (ql.preCall.length()) {
    lv_textarea_set_text(ql.taCall, ql.preCall.c_str());
    int bi = lv_dropdown_get_option_index(ql.ddBand, ql.preBand.c_str());
    if (bi >= 0) lv_dropdown_set_selected(ql.ddBand, bi);
    ql.timeOnUtc = toolsUtcNow();
    ql.preCall = "";
  }
  qlRefresh();
}
