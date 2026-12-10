// ============================================================================
// tools_clock.ino — Station clock, QSO timer, 10-minute ID reminder
// Time model (kept compatible with the original sketch): the ESP32 system
// clock and the DS3231 hold LOCAL time. UTC = local - tzOffsetMin.
// ============================================================================

String stationCall = "";
int tzOffsetMin = 60;
char clockSyncSource[24] = "not set";
uint32_t toolsLastKeyMs = 0;  // last paddle activity (for auto-ID)

enum IdMode : uint8_t { ID_OFF = 0, ID_REMIND, ID_AUTO };
static struct {
  IdMode idMode = ID_OFF;
  uint32_t idIntervalMs = 10UL * 60UL * 1000UL;
  uint32_t idLastMs = 0;
  bool idPending = false;
  bool qsoRunning = false;
  uint32_t qsoStartMs = 0, qsoElapsed = 0;
  lv_obj_t *lblUtc, *lblLocal, *lblDate, *lblTz, *taCall, *lblQso, *btnQso, *btnId, *lblId;
} clk;

bool toolsClockValid() { return time(NULL) > 1700000000; }

time_t toolsUtcNow() {
  if (!toolsClockValid()) return 0;
  return time(NULL) - (time_t)tzOffsetMin * 60;
}

void toolsSetClockFromUtc(time_t utc, const char *source) {
  time_t local = utc + (time_t)tzOffsetMin * 60;
  struct timeval tv = { .tv_sec = local, .tv_usec = 0 };
  settimeofday(&tv, NULL);
  if (rtcHardwareFound) {
    struct tm t;
    gmtime_r(&local, &t);  // "local" epoch rendered without TZ = local wall time
    ds3231Write(t.tm_mday, t.tm_mon + 1, t.tm_year + 1900, t.tm_hour, t.tm_min, t.tm_sec);
  }
  struct tm u;
  gmtime_r(&utc, &u);
  snprintf(clockSyncSource, sizeof(clockSyncSource), "%s %02d:%02dZ", source, u.tm_hour, u.tm_min);
}

void toolsSaveStation() {
  Preferences p;
  p.begin("cydtools", false);
  p.putString("call", stationCall);
  p.putInt("tz_min", tzOffsetMin);
  p.end();
  // keep the original whole-hour setting roughly in step
  preferences.begin("cyd-morse", false);
  preferences.putLong("gmt_off", tzOffsetMin / 60);
  preferences.end();
  gmtOffsetHours = tzOffsetMin / 60;
}

static String fmtOffset(int m) {
  char b[16];
  snprintf(b, sizeof(b), "UTC%c%d:%02d", m < 0 ? '-' : '+', abs(m) / 60, abs(m) % 60);
  return String(b);
}
static String fmtDur(uint32_t ms) {
  uint32_t s = ms / 1000;
  char b[16];
  if (s >= 3600) snprintf(b, sizeof(b), "%u:%02u:%02u", s / 3600, (s / 60) % 60, s % 60);
  else snprintf(b, sizeof(b), "%02u:%02u", s / 60, s % 60);
  return String(b);
}

static void clkRefresh() {
  if (!clk.lblUtc) return;
  char b[64];
  if (toolsClockValid()) {
    time_t utc = toolsUtcNow(), loc = time(NULL);
    struct tm u, l;
    gmtime_r(&utc, &u);
    gmtime_r(&loc, &l);
    snprintf(b, sizeof(b), "%02d:%02d:%02d", u.tm_hour, u.tm_min, u.tm_sec);
    lv_label_set_text(clk.lblUtc, b);
    static const char *wd[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
    static const char *mo[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    snprintf(b, sizeof(b), "Local %02d:%02d:%02d  %s %d %s", l.tm_hour, l.tm_min, l.tm_sec, wd[l.tm_wday], l.tm_mday,
             mo[l.tm_mon]);
    lv_label_set_text(clk.lblLocal, b);
    snprintf(b, sizeof(b), "UTC %s %d %s  %s", wd[u.tm_wday], u.tm_mday, mo[u.tm_mon],
             clockSyncSource);
    lv_label_set_text(clk.lblDate, b);
  } else {
    lv_label_set_text(clk.lblUtc, "--:--:--");
    lv_label_set_text(clk.lblLocal, "Clock not set");
    lv_label_set_text(clk.lblDate, radioModeIsWifi() ? "Waiting for WiFi time (NTP)..." : "Set via WiFi, web page or \\Z command");
  }
  lv_label_set_text(clk.lblTz, fmtOffset(tzOffsetMin).c_str());
  uint32_t q = clk.qsoElapsed + (clk.qsoRunning ? millis() - clk.qsoStartMs : 0);
  lv_label_set_text(clk.lblQso, ("QSO " + fmtDur(q)).c_str());
  toolsBtnSetText(clk.btnQso, clk.qsoRunning ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
  static const char *idn[] = { "ID: OFF", "ID: REMIND", "ID: AUTO" };
  toolsBtnSetText(clk.btnId, idn[clk.idMode]);
  if (clk.idMode == ID_OFF) lv_label_set_text(clk.lblId, "10-min callsign reminder");
  else {
    uint32_t el = millis() - clk.idLastMs;
    uint32_t left = el >= clk.idIntervalMs ? 0 : clk.idIntervalMs - el;
    lv_label_set_text(clk.lblId, ("next ID in " + fmtDur(left)).c_str());
  }
}

void clockLoop() {
  // ID reminder (background)
  if (clk.idMode != ID_OFF && millis() - clk.idLastMs >= clk.idIntervalMs) clk.idPending = true;
  if (clk.idPending) {
    if (clk.idMode == ID_REMIND) {
      toolsToast(LV_SYMBOL_BELL "  Time to send your ID!", 6000, 0xAA0000);
      clk.idPending = false;
      clk.idLastMs = millis();
    } else if (clk.idMode == ID_AUTO) {
      LOCK();
      bool idle = buffer.length() == 0 && !isBufferMode && !isTuneMode;
      UNLOCK();
      if (idle && millis() - toolsLastKeyMs > 3000) {
        addToBuffer(" DE " + stationCall);
        clk.idPending = false;
        clk.idLastMs = millis();
      }
    } else {
      clk.idPending = false;
    }
  }
  static uint32_t last = 0;
  if (clk.lblUtc && millis() - last >= 250) {
    last = millis();
    clkRefresh();
  }
}

static void onTz(lv_event_t *e) {
  int d = (int)(intptr_t)lv_event_get_user_data(e);
  time_t utc = toolsUtcNow();
  tzOffsetMin = constrain(tzOffsetMin + d, -12 * 60, 14 * 60);
  if (utc) {  // keep UTC fixed, shift local wall clock
    time_t local = utc + (time_t)tzOffsetMin * 60;
    struct timeval tv = { .tv_sec = local, .tv_usec = 0 };
    settimeofday(&tv, NULL);
    if (rtcHardwareFound) {
      struct tm t;
      gmtime_r(&local, &t);
      ds3231Write(t.tm_mday, t.tm_mon + 1, t.tm_year + 1900, t.tm_hour, t.tm_min, t.tm_sec);
    }
  }
  toolsSaveStation();
  clkRefresh();
}
static void onQso(lv_event_t *e) {
  if (clk.qsoRunning) {
    clk.qsoElapsed += millis() - clk.qsoStartMs;
    clk.qsoRunning = false;
  } else {
    clk.qsoStartMs = millis();
    clk.qsoRunning = true;
  }
  clkRefresh();
}
static void onQsoReset(lv_event_t *e) {
  clk.qsoElapsed = 0;
  clk.qsoStartMs = millis();
  clkRefresh();
}
static void onId(lv_event_t *e) {
  clk.idMode = (IdMode)((clk.idMode + 1) % 3);
  if (clk.idMode == ID_AUTO && stationCall.length() == 0) {
    toolsToast("Enter your callsign first (Call box above)", 3000, 0xAA5500);
    clk.idMode = ID_OFF;
  }
  if (clk.idMode == ID_AUTO) toolsToast("AUTO sends \"DE <call>\" on the air every 10 min when idle", 3500, 0xAA5500);
  clk.idLastMs = millis();
  clk.idPending = false;
  clkRefresh();
}
static void onCallReady(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_READY) return;
  String c = lv_textarea_get_text(clk.taCall);
  c.trim();
  c.toUpperCase();
  stationCall = c;
  toolsSaveStation();
  toolsToast(c.length() ? ("Callsign saved: " + c).c_str() : "Callsign cleared", 2000, 0x007700);
}

static void clockClosed() { memset(&clk.lblUtc, 0, sizeof(lv_obj_t *) * 9); }

void clockOpen() {
  lv_obj_t *s = toolsScreenOpen("Station Clock", clockClosed);
  clk.lblUtc = toolsLabel(s, "", 0, 28, &lv_font_montserrat_48, 0xFFFF00);
  lv_obj_set_width(clk.lblUtc, 296);
  lv_obj_set_style_text_align(clk.lblUtc, LV_TEXT_ALIGN_CENTER, 0);
  toolsLabel(s, "UTC", 282, 58, &lv_font_montserrat_12, 0xFFFF00);
  clk.lblLocal = toolsLabel(s, "", 8, 82, &lv_font_montserrat_16, 0xADD8E6);
  clk.lblDate = toolsLabel(s, "", 8, 104, &lv_font_montserrat_10, 0xAAAAAA);
  lv_label_set_long_mode(clk.lblDate, LV_LABEL_LONG_DOT);
  lv_obj_set_width(clk.lblDate, 174);

  lv_obj_t *bm = toolsBtn(s, "-", 186, 100, 28, 18, NULL, 0x444444);
  lv_obj_add_event_cb(bm, onTz, LV_EVENT_CLICKED, (void *)(intptr_t)-30);
  clk.lblTz = toolsLabel(s, "", 218, 102, &lv_font_montserrat_12, 0xFFFFFF);
  lv_obj_t *bp = toolsBtn(s, "+", 288, 100, 28, 18, NULL, 0x444444);
  lv_obj_add_event_cb(bp, onTz, LV_EVENT_CLICKED, (void *)(intptr_t)30);

  toolsLabel(s, "Call", 8, 126, &lv_font_montserrat_14, 0xFFFFFF);
  clk.taCall = lv_textarea_create(s);
  lv_obj_set_size(clk.taCall, 120, 34);
  lv_obj_set_pos(clk.taCall, 46, 118);
  lv_textarea_set_one_line(clk.taCall, true);
  lv_textarea_set_max_length(clk.taCall, 12);
  lv_textarea_set_placeholder_text(clk.taCall, "your call");
  lv_textarea_set_text(clk.taCall, stationCall.c_str());
  lv_obj_set_style_text_font(clk.taCall, &lv_font_montserrat_14, 0);
  lv_obj_add_event_cb(clk.taCall, onCallReady, LV_EVENT_READY, NULL);

  clk.lblQso = toolsLabel(s, "", 176, 124, &lv_font_montserrat_16, 0x00FF99);
  clk.btnQso = toolsBtn(s, LV_SYMBOL_PLAY, 176, 150, 66, 30, onQso, 0x007700, &lv_font_montserrat_16);
  toolsBtn(s, LV_SYMBOL_REFRESH, 248, 150, 66, 30, onQsoReset, 0x444444, &lv_font_montserrat_16);

  clk.btnId = toolsBtn(s, "ID: OFF", 8, 196, 110, 36, onId, 0x7A2D2D, &lv_font_montserrat_14);
  clk.lblId = toolsLabel(s, "", 126, 208, &lv_font_montserrat_12, 0xFFFFFF);
  toolsKeyboardFor(s, clk.taCall);
  clkRefresh();
}
