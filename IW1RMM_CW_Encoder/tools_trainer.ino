// ============================================================================
// tools_trainer.ino — CW trainer
//   KEY IT  : the keyer plays an item, you key it back on the paddle, it scores
//   LISTEN  : the keyer plays an item, then shows it (copy practice)
//   Sets    : Koch (adaptive lessons), Letters, Callsigns, Ham words
// TX output is suppressed while the trainer is open (practice never keys the rig).
// ============================================================================

static const char KOCH_ORDER[] = "KMRSUAPTLOWI.NJEF0YV,G5/Q9ZH38B?427C1D6X";
static const char *const HAM_WORDS[] = {
  "CQ", "DE", "TNX", "FB", "UR", "RST", "NAME", "QTH", "WX", "HR", "ES", "73", "88", "GM", "GA", "GE",
  "OM", "YL", "RIG", "ANT", "PWR", "AGN", "PSE", "BK", "QRZ", "QSL", "QRM", "QRN", "QSB", "QRP",
  "CUL", "TU", "HW", "CPY", "SOLID", "FER", "ABT", "DX", "TEST", "5NN", "599", "SRI", "WID", "GUD",
  "HPE", "NW", "OP", "SIG", "CONDX", "VY", "TKS", "RPT", "QRS", "QRQ", "DIPOLE", "YAGI", "KEY", "BUG"
};
static const int HAM_WORDS_N = sizeof(HAM_WORDS) / sizeof(HAM_WORDS[0]);

// Farnsworth: characters at full WPM, gaps stretched to this effective WPM
static const int TR_FARN[] = { 0, 5, 8, 10, 12, 15, 18 };
static const int TR_FARN_N = sizeof(TR_FARN) / sizeof(TR_FARN[0]);


static struct {
  TrSet set = TR_KOCH;
  bool listen = false;
  int kochLevel = 2;   // number of Koch characters in use (2..40)
  int groupLen = 3;    // characters per group (Koch / letters)
  int farnIdx = 0;     // index into TR_FARN (0 = off)
  bool savedFarnOn = false;
  int savedFarnWpm = 12;
  TrState state = TRS_IDLE;
  String item, input;
  uint32_t stateMs = 0, lastCharMs = 0;
  int total = 0, correct = 0, streak = 0, best = 0;
  uint16_t recent = 0;  // bit history of last 10 results (1 = right)
  int recentN = 0;
  lv_obj_t *lblItem, *lblInput, *lblResult, *lblStats, *lblSet, *btnStart, *btnMode, *btnResp, *lblLevel, *btnFarn;
} tr;

static void trainerSavePrefs() {
  Preferences p;
  p.begin("cydtools", false);
  p.putUChar("tr_set", tr.set);
  p.putBool("tr_listen", tr.listen);
  p.putInt("tr_koch", tr.kochLevel);
  p.putInt("tr_glen", tr.groupLen);
  p.putInt("tr_farn", tr.farnIdx);
  p.end();
}
static void trainerLoadPrefs() {
  static bool loaded = false;
  if (loaded) return;
  loaded = true;
  Preferences p;
  p.begin("cydtools", true);
  tr.set = (TrSet)p.getUChar("tr_set", TR_KOCH);
  tr.listen = p.getBool("tr_listen", false);
  tr.kochLevel = constrain(p.getInt("tr_koch", 2), 2, (int)strlen(KOCH_ORDER));
  tr.groupLen = constrain(p.getInt("tr_glen", 3), 1, 6);
  tr.farnIdx = constrain(p.getInt("tr_farn", 0), 0, TR_FARN_N - 1);
  p.end();
}

static char trRandFrom(const char *set, int n) { return set[esp_random() % n]; }

static String trMakeCall() {
  static const char L[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
  String c;
  switch (esp_random() % 5) {
    case 0: c = "VU"; break;                       // India
    case 1: c += trRandFrom("KWN", 3); break;      // USA 1x
    case 2: c += trRandFrom("KWN", 3); c += trRandFrom(L, 26); break;
    case 3: c += trRandFrom("GFIDEJ", 6); break;
    default: c += trRandFrom("GFIDEJOPS", 9); c += trRandFrom(L, 26); break;
  }
  c += (char)('0' + esp_random() % 10);
  int suf = 1 + esp_random() % 3;
  for (int i = 0; i < suf; i++) c += trRandFrom(L, 26);
  return c;
}

static String trMakeItem() {
  String s;
  switch (tr.set) {
    case TR_KOCH:
      for (int i = 0; i < tr.groupLen; i++) s += trRandFrom(KOCH_ORDER, tr.kochLevel);
      break;
    case TR_LETTERS:
      for (int i = 0; i < tr.groupLen; i++) s += (char)('A' + esp_random() % 26);
      break;
    case TR_CALLS: s = trMakeCall(); break;
    case TR_WORDS: s = HAM_WORDS[esp_random() % HAM_WORDS_N]; break;
  }
  return s;
}

static const char *trSetName() {
  switch (tr.set) {
    case TR_KOCH: return "Koch";
    case TR_LETTERS: return "Letters";
    case TR_CALLS: return "Calls";
    default: return "Words";
  }
}

// Trainer-only Farnsworth: applied while the trainer is open, the keyer's own
// setting is restored on exit
static void trApplyFarn() {
  int f = TR_FARN[tr.farnIdx];
  LOCK();
  if (f > 0 && f < wpm) {
    farnsworthEnabled = true;
    farnsworthWPM = f;
  } else {
    farnsworthEnabled = false;
  }
  calculateMorseTiming();
  UNLOCK();
}

static void trUpdateLabels() {
  if (!tr.lblStats) return;
  char b[96];
  int pct = tr.total ? (tr.correct * 100 / tr.total) : 0;
  snprintf(b, sizeof(b), "Score %d/%d (%d%%)   Streak %d   Best %d   %d WPM", tr.correct, tr.total, pct,
           tr.streak, tr.best, wpm);
  lv_label_set_text(tr.lblStats, b);
  toolsBtnSetText(tr.btnMode, trSetName());
  toolsBtnSetText(tr.btnResp, tr.listen ? "LISTEN" : "KEY IT");
  int f = TR_FARN[tr.farnIdx];
  if (f == 0) toolsBtnSetText(tr.btnFarn, "Farns OFF");
  else {
    snprintf(b, sizeof(b), f < wpm ? "Farns %d" : "Farns %d!", f);
    toolsBtnSetText(tr.btnFarn, b);
  }
  lv_obj_set_style_bg_color(tr.btnFarn, lv_color_hex(f && f < wpm ? 0x1F6F3F : 0x444444), 0);
  if (tr.set == TR_KOCH) {
    snprintf(b, sizeof(b), "L%d", tr.kochLevel - 1);
    lv_label_set_text(tr.lblLevel, b);
    String cs = "Chars: ";
    for (int i = 0; i < tr.kochLevel; i++) {
      cs += KOCH_ORDER[i];
      cs += ' ';
    }
    lv_label_set_text(tr.lblSet, cs.c_str());
  } else if (tr.set == TR_LETTERS) {
    snprintf(b, sizeof(b), "x%d", tr.groupLen);
    lv_label_set_text(tr.lblLevel, b);
    lv_label_set_text(tr.lblSet, "Random letters A-Z");
  } else {
    lv_label_set_text(tr.lblLevel, "--");
    lv_label_set_text(tr.lblSet, tr.set == TR_CALLS ? "Random callsigns" : "Common CW words & abbreviations");
  }
  toolsBtnSetText(tr.btnStart, tr.state == TRS_IDLE ? LV_SYMBOL_PLAY " START" : LV_SYMBOL_STOP " STOP");
}

static void trSetState(TrState s) {
  tr.state = s;
  tr.stateMs = millis();
}

static void trPlayItem() {
  clearBuffer();
  addToBuffer(tr.item);
  tr.input = "";
  lv_label_set_text(tr.lblInput, tr.listen ? "" : "...");
  lv_label_set_text(tr.lblItem, tr.listen ? "?" : "? ? ?");
  lv_label_set_text(tr.lblResult, tr.listen ? "Copy it in your head..." : "Listen, then key it back");
  lv_obj_set_style_text_color(tr.lblResult, lv_color_hex(0xCCCCCC), 0);
  trSetState(TRS_PLAYING);
}

static void trNextItem() {
  tr.item = trMakeItem();
  trPlayItem();
}

static void trRecord(bool ok) {
  tr.total++;
  if (ok) {
    tr.correct++;
    tr.streak++;
    if (tr.streak > tr.best) tr.best = tr.streak;
  } else {
    tr.streak = 0;
  }
  tr.recent = (tr.recent << 1) | (ok ? 1 : 0);
  if (tr.recentN < 10) tr.recentN++;
  // Koch: 9 of the last 10 right -> add the next character
  if (tr.set == TR_KOCH && tr.recentN >= 10) {
    int good = __builtin_popcount(tr.recent & 0x3FF);
    if (good >= 9 && tr.kochLevel < (int)strlen(KOCH_ORDER)) {
      tr.kochLevel++;
      tr.recent = 0;
      tr.recentN = 0;
      trainerSavePrefs();
      char m[64];
      snprintf(m, sizeof(m), "Level up! New character: %c", KOCH_ORDER[tr.kochLevel - 1]);
      toolsToast(m, 3000, 0x007700);
    }
  }
}

static void trEvaluate() {
  String got = tr.input;
  got.trim();
  bool ok = got.equalsIgnoreCase(tr.item);
  lv_label_set_text(tr.lblItem, tr.item.c_str());
  // colour each typed char: green if right position/char, red otherwise
  String col;
  for (int i = 0; i < (int)got.length(); i++) {
    bool same = i < (int)tr.item.length() && toupper(got[i]) == toupper(tr.item[i]);
    col += same ? "#00FF66 " : "#FF4444 ";
    col += got[i];
    col += "#";
  }
  lv_label_set_text(tr.lblInput, col.length() ? col.c_str() : "#FF4444 (nothing)#");
  lv_label_set_text(tr.lblResult, ok ? LV_SYMBOL_OK " Correct!" : LV_SYMBOL_CLOSE " Not quite");
  lv_obj_set_style_text_color(tr.lblResult, lv_color_hex(ok ? 0x00FF66 : 0xFF6666), 0);
  trRecord(ok);
  trSetState(TRS_SHOW);
  trUpdateLabels();
}

// ---------------------------------------------------------------------------
// Events
// ---------------------------------------------------------------------------
void trainerOnChar(char c) {
  if (tr.state != TRS_WAIT_INPUT || tr.listen) return;
  if (c == ' ') {
    if (tr.input.length() > 0) trEvaluate();  // word gap = "I'm done"
    return;
  }
  tr.input += c;
  tr.lastCharMs = millis();
  if (tr.lblInput) lv_label_set_text(tr.lblInput, tr.input.c_str());
}

void trainerLoop() {
  if (tr.state == TRS_IDLE || !tr.lblItem) return;
  uint32_t now = millis();
  LOCK();
  bool playing = isBufferMode || buffer.length() > 0;
  UNLOCK();
  switch (tr.state) {
    case TRS_PLAYING:
      if (!playing && now - tr.stateMs > 300) {
        if (tr.listen) {
          trSetState(TRS_WAIT_INPUT);  // short pause before revealing
        } else {
          lv_label_set_text(tr.lblResult, "Your turn - key it now");
          trSetState(TRS_WAIT_INPUT);
          tr.lastCharMs = now;
        }
      }
      break;
    case TRS_WAIT_INPUT:
      if (tr.listen) {
        if (now - tr.stateMs > 1500) {
          lv_label_set_text(tr.lblItem, tr.item.c_str());
          lv_label_set_text(tr.lblResult, "");
          trSetState(TRS_SHOW);
        }
      } else if (tr.input.length() > 0 && now - tr.lastCharMs > 3000) {
        trEvaluate();  // safety net if the word gap was not detected
      } else if (tr.input.length() == 0 && now - tr.stateMs > 15000) {
        trEvaluate();  // nothing keyed
      }
      break;
    case TRS_SHOW:
      if (now - tr.stateMs > (tr.listen ? 1800u : 2200u)) trNextItem();
      break;
    default: break;
  }
}

static void trStop() {
  if (tr.state != TRS_IDLE) clearBuffer();
  trSetState(TRS_IDLE);
}

static void onTrStart(lv_event_t *e) {
  if (tr.state == TRS_IDLE) {
    tr.total = tr.correct = tr.streak = 0;
    trNextItem();
  } else {
    trStop();
    lv_label_set_text(tr.lblResult, "Stopped");
  }
  trUpdateLabels();
}
static void onTrReplay(lv_event_t *e) {
  if (tr.state == TRS_IDLE || tr.item.length() == 0) return;
  trPlayItem();
}
static void onTrMode(lv_event_t *e) {
  trStop();
  tr.set = (TrSet)((tr.set + 1) % 4);
  trainerSavePrefs();
  trUpdateLabels();
}
static void onTrResp(lv_event_t *e) {
  trStop();
  tr.listen = !tr.listen;
  trainerSavePrefs();
  trUpdateLabels();
}
static void onTrFarn(lv_event_t *e) {
  trStop();
  tr.farnIdx = (tr.farnIdx + 1) % TR_FARN_N;
  int f = TR_FARN[tr.farnIdx];
  if (f && f >= wpm) {  // skip speeds that aren't slower than the character speed
    tr.farnIdx = 0;
    char m[64];
    snprintf(m, sizeof(m), "Farnsworth speed must be below %d WPM", wpm);
    toolsToast(m, 2000, 0xAA5500);
  }
  trApplyFarn();
  trainerSavePrefs();
  trUpdateLabels();
}

static void onTrLevel(lv_event_t *e) {
  int d = (int)(intptr_t)lv_event_get_user_data(e);
  if (tr.set == TR_KOCH) tr.kochLevel = constrain(tr.kochLevel + d, 2, (int)strlen(KOCH_ORDER));
  else if (tr.set == TR_LETTERS) tr.groupLen = constrain(tr.groupLen + d, 1, 6);
  trainerSavePrefs();
  trUpdateLabels();
}

static void trainerClosed() {
  trStop();
  toolsSetTxSuppressed(false);
  LOCK();  // restore the keyer's own Farnsworth setting
  farnsworthEnabled = tr.savedFarnOn;
  farnsworthWPM = tr.savedFarnWpm;
  calculateMorseTiming();
  UNLOCK();
  memset(&tr.lblItem, 0, sizeof(lv_obj_t *) * 10);
}

void trainerOpen() {
  trainerLoadPrefs();
  lv_obj_t *s = toolsScreenOpen("CW Trainer", trainerClosed);
  toolsSetTxSuppressed(true);
  LOCK();
  tr.savedFarnOn = farnsworthEnabled;
  tr.savedFarnWpm = farnsworthWPM;
  UNLOCK();
  tr.btnFarn = toolsBtn(s, "Farns OFF", 112, 1, 96, 24, onTrFarn, 0x444444);
  trApplyFarn();

  tr.btnMode = toolsBtn(s, "Koch", 6, 32, 84, 28, onTrMode, 0x1F4F7F);
  tr.btnResp = toolsBtn(s, "KEY IT", 96, 32, 84, 28, onTrResp, 0x5A2D7A);
  lv_obj_t *bm = toolsBtn(s, "-", 190, 32, 36, 28, NULL, 0x444444, &lv_font_montserrat_16);
  lv_obj_add_event_cb(bm, onTrLevel, LV_EVENT_CLICKED, (void *)(intptr_t)-1);
  tr.lblLevel = toolsLabel(s, "L1", 232, 38, &lv_font_montserrat_14, 0xFFFF00);
  lv_obj_t *bp = toolsBtn(s, "+", 278, 32, 36, 28, NULL, 0x444444, &lv_font_montserrat_16);
  lv_obj_add_event_cb(bp, onTrLevel, LV_EVENT_CLICKED, (void *)(intptr_t)1);

  tr.lblItem = toolsLabel(s, "", 0, 70, &lv_font_montserrat_24, 0xFFFFFF);
  lv_obj_set_width(tr.lblItem, 320);
  lv_obj_set_style_text_align(tr.lblItem, LV_TEXT_ALIGN_CENTER, 0);
  tr.lblInput = toolsLabel(s, "", 0, 102, &lv_font_montserrat_24, 0x00FFFF);
  lv_obj_set_width(tr.lblInput, 320);
  lv_obj_set_style_text_align(tr.lblInput, LV_TEXT_ALIGN_CENTER, 0);
  lv_label_set_recolor(tr.lblInput, true);
  tr.lblResult = toolsLabel(s, "Press START", 0, 136, &lv_font_montserrat_16, 0xCCCCCC);
  lv_obj_set_width(tr.lblResult, 320);
  lv_obj_set_style_text_align(tr.lblResult, LV_TEXT_ALIGN_CENTER, 0);
  tr.lblStats = toolsLabel(s, "", 6, 160, &lv_font_montserrat_12, 0x9AD0FF);
  tr.lblSet = toolsLabel(s, "", 6, 177, &lv_font_montserrat_10, 0x888888);
  lv_label_set_long_mode(tr.lblSet, LV_LABEL_LONG_DOT);
  lv_obj_set_width(tr.lblSet, 308);

  tr.btnStart = toolsBtn(s, LV_SYMBOL_PLAY " START", 6, 198, 150, 36, onTrStart, 0x007700, &lv_font_montserrat_16);
  toolsBtn(s, LV_SYMBOL_REFRESH " Replay", 164, 198, 150, 36, onTrReplay, 0x2D4A7A, &lv_font_montserrat_16);
  trSetState(TRS_IDLE);
  trUpdateLabels();
}
