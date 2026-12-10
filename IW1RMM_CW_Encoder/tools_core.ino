// ============================================================================
// tools_core.ino — Tools tab, shared UI helpers, event plumbing
// ============================================================================

static QueueHandle_t toolsEvtQueue = NULL;
static lv_obj_t *toolsScreen = NULL;          // full-screen overlay of the open tool
static void (*toolsScreenOnClose)() = NULL;
static lv_obj_t *toolsTabStatus = NULL;
static int txSuppressCount = 0;
static lv_obj_t *toolsKbObj = NULL;            // shared keyboard of the open tool
static bool txSavedState = true;

// ---------------------------------------------------------------------------
// Early init (setup, before morseTask starts)
// ---------------------------------------------------------------------------
void toolsInitEarly() {
  toolsEvtQueue = xQueueCreate(96, sizeof(ToolsEvt));
  Preferences p;
  p.begin("cydtools", true);
  stationCall = p.getString("call", "");
  // default from the original whole-hour GMT setting
  tzOffsetMin = p.getInt("tz_min", (int)gmtOffsetHours * 60);
  p.end();
}

// ---------------------------------------------------------------------------
// Hooks from morseTask: push only, never block
// ---------------------------------------------------------------------------
static inline void toolsPush(ToolsEvtType t, char c) {
  if (!toolsEvtQueue) return;
  ToolsEvt e;
  e.type = t;
  e.ch = c;
  e.ms = millis();
  xQueueSend(toolsEvtQueue, &e, 0);
}
void toolsOnKeyDown() { toolsPush(TEV_KEY_DOWN, 0); }
void toolsOnKeyUp() { toolsPush(TEV_KEY_UP, 0); }
void toolsOnPaddleChar(char c) { toolsPush(TEV_PADDLE_CHAR, c); }

// ---------------------------------------------------------------------------
// TX suppression: practice must not key the transmitter
// ---------------------------------------------------------------------------
void toolsSetTxSuppressed(bool on) {
  if (on) {
    if (txSuppressCount++ == 0) {
      LOCK();
      txSavedState = txEnabled;
      txEnabled = false;
      UNLOCK();
      digitalWrite(MORSE_OUT, LOW);
    }
  } else if (txSuppressCount > 0) {
    if (--txSuppressCount == 0) {
      LOCK();
      txEnabled = txSavedState;
      UNLOCK();
    }
  }
}

// ---------------------------------------------------------------------------
// UI helpers
// ---------------------------------------------------------------------------
lv_obj_t *toolsBtn(lv_obj_t *parent, const char *txt, int x, int y, int w, int h,
                   lv_event_cb_t cb, uint32_t color, const lv_font_t *font) {
  lv_obj_t *b = lv_btn_create(parent);
  lv_obj_set_size(b, w, h);
  lv_obj_set_pos(b, x, y);
  lv_obj_set_style_bg_color(b, lv_color_hex(color), 0);
  lv_obj_set_style_pad_all(b, 2, 0);
  lv_obj_t *l = lv_label_create(b);
  lv_label_set_text(l, txt);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_center(l);
  if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
  return b;
}

void toolsBtnSetText(lv_obj_t *btn, const char *txt) {
  if (!btn) return;
  lv_obj_t *l = lv_obj_get_child(btn, 0);
  if (l) lv_label_set_text(l, txt);
}

lv_obj_t *toolsLabel(lv_obj_t *parent, const char *txt, int x, int y,
                     const lv_font_t *font, uint32_t color) {
  lv_obj_t *l = lv_label_create(parent);
  lv_label_set_text(l, txt);
  lv_obj_set_pos(l, x, y);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
  return l;
}

static void toolsToastTimerCb(lv_timer_t *t) {
  lv_obj_t *o = (lv_obj_t *)t->user_data;
  if (o) lv_obj_del(o);
  lv_timer_del(t);
}

void toolsToast(const char *msg, uint32_t ms, uint32_t color) {
  lv_obj_t *box = lv_obj_create(lv_layer_top());
  lv_obj_set_width(box, 290);
  lv_obj_set_height(box, LV_SIZE_CONTENT);
  lv_obj_align(box, LV_ALIGN_BOTTOM_MID, 0, -8);
  lv_obj_set_style_bg_color(box, lv_color_hex(color), 0);
  lv_obj_set_style_border_width(box, 0, 0);
  lv_obj_set_style_radius(box, 6, 0);
  lv_obj_set_style_pad_all(box, 6, 0);
  lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_clear_flag(box, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t *l = lv_label_create(box);
  lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(l, 276);
  lv_label_set_text(l, msg);
  lv_obj_set_style_text_color(l, lv_color_hex(0xFFFFFF), 0);
  lv_obj_set_style_text_font(l, &lv_font_montserrat_14, 0);
  lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
  lv_timer_create(toolsToastTimerCb, ms, box);
}

static void toolsBackCb(lv_event_t *e) { toolsScreenClose(); }

// Full-screen overlay with a title bar and a Back button. Returns the overlay.
lv_obj_t *toolsScreenOpen(const char *title, void (*onClose)()) {
  toolsScreenClose();
  lv_obj_t *s = lv_obj_create(lv_scr_act());
  lv_obj_set_size(s, 320, 240);
  lv_obj_set_pos(s, 0, 0);
  lv_obj_set_style_bg_color(s, lv_color_hex(0x0A0A1A), 0);
  lv_obj_set_style_bg_opa(s, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(s, 0, 0);
  lv_obj_set_style_radius(s, 0, 0);
  lv_obj_set_style_pad_all(s, 0, 0);
  lv_obj_clear_flag(s, LV_OBJ_FLAG_SCROLLABLE);
  toolsScreen = s;
  toolsScreenOnClose = onClose;

  lv_obj_t *bar = lv_obj_create(s);
  lv_obj_set_size(bar, 320, 26);
  lv_obj_set_pos(bar, 0, 0);
  lv_obj_set_style_bg_color(bar, lv_color_hex(0x16213E), 0);
  lv_obj_set_style_border_width(bar, 0, 0);
  lv_obj_set_style_radius(bar, 0, 0);
  lv_obj_set_style_pad_all(bar, 0, 0);
  lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
  toolsLabel(bar, title, 8, 5, &lv_font_montserrat_14, 0xFFFF00);
  toolsBtn(bar, LV_SYMBOL_LEFT " Back", 238, 1, 80, 24, toolsBackCb, 0x770000);
  return s;
}

void toolsScreenClose() {
  if (!toolsScreen) return;
  void (*cb)() = toolsScreenOnClose;
  toolsScreenOnClose = NULL;
  if (cb) cb();  // let the tool release references first
  lv_obj_del(toolsScreen);
  toolsScreen = NULL;
  toolsKbObj = NULL;
}

static void toolsKbEventCb(lv_event_t *e) {
  lv_event_code_t code = lv_event_get_code(e);
  lv_obj_t *kb = lv_event_get_target(e);
  if (code == LV_EVENT_READY || code == LV_EVENT_CANCEL) {
    lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);
  }
}
static void toolsTaFocusCb(lv_event_t *e) {
  lv_obj_t *ta = lv_event_get_target(e);
  lv_obj_t *kb = (lv_obj_t *)lv_event_get_user_data(e);
  lv_obj_t *prev = lv_keyboard_get_textarea(kb);
  if (prev && prev != ta) lv_obj_clear_state(prev, LV_STATE_FOCUSED);
  lv_keyboard_set_textarea(kb, ta);
  lv_obj_add_state(ta, LV_STATE_FOCUSED);  // cursor visible
  // keep the field visible: keyboard at the top if the field is in the lower half
  if (lv_obj_get_y(ta) + lv_obj_get_height(ta) > 118) lv_obj_align(kb, LV_ALIGN_TOP_MID, 0, 26);
  else lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_obj_clear_flag(kb, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_foreground(kb);
}

// One keyboard per screen; tapping any textarea registered here shows it.
lv_obj_t *toolsKeyboardFor(lv_obj_t *parent, lv_obj_t *ta) {
  static lv_obj_t *lastParent = NULL;
  lv_obj_t *&kb = toolsKbObj;
  if (parent != lastParent || kb == NULL) {
    kb = lv_keyboard_create(parent);
    lv_obj_set_size(kb, 320, 120);
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_TEXT_UPPER);
    lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(kb, toolsKbEventCb, LV_EVENT_ALL, NULL);
    lastParent = parent;
  }
  lv_obj_add_event_cb(ta, toolsTaFocusCb, LV_EVENT_FOCUSED, kb);
  lv_obj_add_event_cb(ta, toolsTaFocusCb, LV_EVENT_CLICKED, kb);
  return kb;
}

// ---------------------------------------------------------------------------
// Tools tab
// ---------------------------------------------------------------------------
static void onToolTrainer(lv_event_t *e) { trainerOpen(); }
static void onToolFist(lv_event_t *e) { fistOpen(); }
static void onToolClock(lv_event_t *e) { clockOpen(); }
static void onToolLog(lv_event_t *e) { qlogOpen(); }
static void onToolDx(lv_event_t *e) { dxOpen(); }
static void onToolSolar(lv_event_t *e) { solarOpen(); }
static void onToolSetup(lv_event_t *e) { netSetupOpen(); }

void toolsCreateTab(lv_obj_t *tab) {
  lv_obj_clear_flag(tab, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_pad_all(tab, 0, 0);
  toolsTabStatus = toolsLabel(tab, "", 6, 6, &lv_font_montserrat_12, 0x9AD0FF);
  lv_label_set_long_mode(toolsTabStatus, LV_LABEL_LONG_DOT);
  lv_obj_set_width(toolsTabStatus, 222);
  toolsBtn(tab, LV_SYMBOL_SETTINGS " Setup", 232, 2, 84, 24, onToolSetup, 0x555555);

  struct {
    const char *txt;
    lv_event_cb_t cb;
    uint32_t col;
  } items[6] = {
    { LV_SYMBOL_AUDIO "\nTrainer", onToolTrainer, 0x1F6F3F },
    { LV_SYMBOL_EDIT "\nMy Fist", onToolFist, 0x6F4A1F },
    { LV_SYMBOL_BELL "\nClock / ID", onToolClock, 0x1F4F7F },
    { LV_SYMBOL_LIST "\nQSO Log", onToolLog, 0x5A2D7A },
    { LV_SYMBOL_GPS "\nDX Spots", onToolDx, 0x7A2D2D },
    { LV_SYMBOL_CHARGE "\nSolar", onToolSolar, 0x7A6A1F },
  };
  for (int i = 0; i < 6; i++) {
    int col = i % 3, row = i / 3;
    toolsBtn(tab, items[i].txt, 6 + col * 104, 32 + row * 90, 98, 84, items[i].cb, items[i].col,
             &lv_font_montserrat_14);
  }
}

static void toolsRefreshTabStatus() {
  if (!toolsTabStatus) return;
  String s = netStatusLine();
  if (stationCall.length()) s = stationCall + "  " + s;
  lv_label_set_text(toolsTabStatus, s.c_str());
}

// ---------------------------------------------------------------------------
// Settings tab: radio mode button (Bluetooth <-> WiFi, one at a time)
// ---------------------------------------------------------------------------
static void onRadioConfirm(lv_event_t *e) {
  closePopup();
  radioModeSwitch(radioMode == RADIO_WIFI ? RADIO_BT : RADIO_WIFI);
}
void onRadioBtn(lv_event_t *e) {
  lv_obj_t *box = createPopupBase(radioMode == RADIO_WIFI ? "Switch to Bluetooth?" : "Switch to WiFi?");
  lv_obj_t *l = lv_label_create(box);
  lv_label_set_text(l, "Only one radio runs at a time.\nThe keyer will restart.");
  lv_obj_set_style_text_font(l, &lv_font_montserrat_12, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(0xDDDDDD), 0);
  lv_obj_align(l, LV_ALIGN_TOP_MID, 0, 26);
  lv_obj_t *ok = lv_btn_create(box);
  lv_obj_set_size(ok, 100, 30);
  lv_obj_align(ok, LV_ALIGN_BOTTOM_LEFT, 0, 0);
  lv_obj_set_style_bg_color(ok, lv_color_hex(0x007700), 0);
  lv_obj_t *lo = lv_label_create(ok);
  lv_label_set_text(lo, "Restart");
  lv_obj_center(lo);
  lv_obj_add_event_cb(ok, onRadioConfirm, LV_EVENT_CLICKED, NULL);
  lv_obj_t *no = lv_btn_create(box);
  lv_obj_set_size(no, 100, 30);
  lv_obj_align(no, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
  lv_obj_set_style_bg_color(no, lv_color_hex(0x770000), 0);
  lv_obj_t *ln = lv_label_create(no);
  lv_label_set_text(ln, "Cancel");
  lv_obj_center(ln);
  lv_obj_add_event_cb(no, onPopupCancel, LV_EVENT_CLICKED, NULL);
}

void toolsCreateSettingsButtons(lv_obj_t *tab) {
  const char *txt = radioMode == RADIO_WIFI ? LV_SYMBOL_BLUETOOTH "  Switch radio to Bluetooth" : LV_SYMBOL_WIFI "  Switch radio to WiFi";
  toolsBtn(tab, txt, 10, 170, 290, 30, onRadioBtn, 0x444444);
}

// ---------------------------------------------------------------------------
// loop() hook
// ---------------------------------------------------------------------------
void toolsLoop() {
  ToolsEvt e;
  int n = 0;
  while (toolsEvtQueue && n++ < 64 && xQueueReceive(toolsEvtQueue, &e, 0) == pdTRUE) {
    switch (e.type) {
      case TEV_KEY_DOWN:
        toolsLastKeyMs = e.ms;
        fistOnKey(true, e.ms);
        break;
      case TEV_KEY_UP: fistOnKey(false, e.ms); break;
      case TEV_PADDLE_CHAR:
        trainerOnChar(e.ch);
        fistOnChar(e.ch);
        break;
    }
  }
  trainerLoop();
  fistLoop();
  clockLoop();  // ID reminder runs even when the clock screen is closed
  qlogLoop();
  dxLoop();
  solarLoop();

  static uint32_t lastStatus = 0;
  if (millis() - lastStatus > 2000) {
    lastStatus = millis();
    toolsRefreshTabStatus();
    if (radioModeIsWifi() && btnBle) {  // Settings: status button shows WiFi
      String st = netStatusLine();
      if (st.startsWith("AP")) st = "WiFi: setup AP";
      st.replace("WiFi ", "WiFi: ");
      if (st.length() > 20) st = st.substring(0, 20);
      toolsBtnSetText(btnBle, st.c_str());
    }
  }
}

