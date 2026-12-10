// ============================================================================
// tools_fist.ino — "My Fist" keying analyzer
// Measures real key-down (mark) and key-up (space) times from the paddle/key.
// In Iambic/Auto modes the keyer times the dits and dahs itself, so only your
// spacing is analysed; in MANUAL (straight key) mode the marks are yours too.
// ============================================================================

#define FIST_N 160
static struct {
  uint16_t mark[FIST_N];
  uint16_t space[FIST_N];
  int nMark = 0, iMark = 0, nSpace = 0, iSpace = 0;
  uint32_t downMs = 0, upMs = 0;
  bool down = false;
  bool dirty = false;
  bool txOn = false;  // allow keying the rig while analysing
  String text;
  lv_obj_t *lblStats, *lblText, *lblNote, *chart, *btnTx;
  lv_chart_series_t *serMark, *serSpace;
} fist;

static void fistReset() {
  fist.nMark = fist.iMark = fist.nSpace = fist.iSpace = 0;
  fist.upMs = 0;
  fist.text = "";
  fist.dirty = true;
}

void fistOnKey(bool down, uint32_t ms) {
  if (down) {
    if (fist.upMs && !fist.down) {
      uint32_t sp = ms - fist.upMs;
      if (sp < 3000) {  // longer = new session, ignore
        fist.space[fist.iSpace] = sp;
        fist.iSpace = (fist.iSpace + 1) % FIST_N;
        if (fist.nSpace < FIST_N) fist.nSpace++;
      }
    }
    fist.downMs = ms;
    fist.down = true;
  } else if (fist.down) {
    uint32_t mk = ms - fist.downMs;
    if (mk > 5 && mk < 2000) {
      fist.mark[fist.iMark] = mk;
      fist.iMark = (fist.iMark + 1) % FIST_N;
      if (fist.nMark < FIST_N) fist.nMark++;
    }
    fist.upMs = ms;
    fist.down = false;
    fist.dirty = true;
  }
}

void fistOnChar(char c) {
  if (!fist.lblText) return;
  fist.text += c;
  if (fist.text.length() > 34) fist.text.remove(0, fist.text.length() - 34);
  lv_label_set_text(fist.lblText, fist.text.c_str());
}

static FistStat fistStat(const uint16_t *a, int n, float lo, float hi) {
  FistStat s = { 0, 0, 0 };
  double sum = 0, sq = 0;
  for (int i = 0; i < n; i++) {
    if (a[i] >= lo && a[i] < hi) {
      sum += a[i];
      sq += (double)a[i] * a[i];
      s.n++;
    }
  }
  if (s.n) {
    s.mean = sum / s.n;
    double v = sq / s.n - (double)s.mean * s.mean;
    s.sd = v > 0 ? sqrt(v) : 0;
  }
  return s;
}

static const char *fistGrade(float err) {  // err = relative error
  if (err < 0.10f) return "#00FF66 good#";
  if (err < 0.25f) return "#FFDD00 ok#";
  return "#FF5555 work on it#";
}

static void fistAnalyse() {
  if (!fist.lblStats) return;
  LOCK();
  float unitCfg = ditLength;
  KeyerMode mode = currentMode;
  UNLOCK();
  bool manual = (mode == MANUAL);

  // Unit estimate: manual -> from your dits; keyer modes -> configured speed
  float u = unitCfg;
  if (manual && fist.nMark >= 6) {
    for (int it = 0; it < 3; it++) {
      FistStat d = fistStat(fist.mark, fist.nMark, 0, u * 2.0f);
      if (d.n >= 3) u = d.mean;
    }
  }
  FistStat dit = fistStat(fist.mark, fist.nMark, 0, u * 2.0f);
  FistStat dah = fistStat(fist.mark, fist.nMark, u * 2.0f, u * 6.0f);
  FistStat sEl = fistStat(fist.space, fist.nSpace, 0, u * 2.0f);
  FistStat sCh = fistStat(fist.space, fist.nSpace, u * 2.0f, u * 5.0f);
  FistStat sWd = fistStat(fist.space, fist.nSpace, u * 5.0f, u * 12.0f);

  char b[420];
  int pos = 0;
  if (fist.nMark < 6) {
    snprintf(b, sizeof(b), "Send a few words on the paddle...\n\n(%s mode, %d WPM set)", getModeName().c_str(), wpm);
  } else {
    float ratio = (dit.n && dah.n) ? dah.mean / dit.mean : 0;
    float chU = sCh.n ? sCh.mean / u : 0;
    float wdU = sWd.n ? sWd.mean / u : 0;
    float elU = sEl.n ? sEl.mean / u : 0;
    pos += snprintf(b + pos, sizeof(b) - pos, "#FFFF00 Speed# %.0f WPM %s\n", 1200.0f / u, manual ? "(yours)" : "(keyer)");
    if (manual) {
      pos += snprintf(b + pos, sizeof(b) - pos, "Dah/dit ratio %.2f  (3.0) %s\n", ratio, fistGrade(fabsf(ratio - 3.0f) / 3.0f));
      pos += snprintf(b + pos, sizeof(b) - pos, "Dit steadiness %d%% %s\n", dit.n ? (int)(100 - dit.sd * 100 / dit.mean) : 0,
                      fistGrade(dit.n ? dit.sd / dit.mean : 1));
      pos += snprintf(b + pos, sizeof(b) - pos, "Element gap %.1f u  (1.0) %s\n", elU, fistGrade(fabsf(elU - 1.0f)));
    }
    pos += snprintf(b + pos, sizeof(b) - pos, "Letter gap %.1f u  (3.0) %s\n", chU, sCh.n ? fistGrade(fabsf(chU - 3.0f) / 3.0f) : "-");
    pos += snprintf(b + pos, sizeof(b) - pos, "Word gap   %.1f u  (7.0) %s\n", wdU, sWd.n ? fistGrade(fabsf(wdU - 7.0f) / 7.0f) : "-");
    pos += snprintf(b + pos, sizeof(b) - pos, "Gap steadiness %d%%", sCh.n ? (int)max(0.0f, 100 - sCh.sd * 100 / sCh.mean) : 0);
  }
  lv_label_set_text(fist.lblStats, b);

  // Histogram in units: 0..8u, 0.25u bins
  lv_chart_set_all_value(fist.chart, fist.serMark, 0);
  lv_chart_set_all_value(fist.chart, fist.serSpace, 0);
  for (int i = 0; i < fist.nMark; i++) {
    int bin = (int)(fist.mark[i] / u * 4.0f);
    if (bin >= 0 && bin < 32) fist.serMark->y_points[bin]++;
  }
  for (int i = 0; i < fist.nSpace; i++) {
    int bin = (int)(fist.space[i] / u * 4.0f);
    if (bin >= 0 && bin < 32) fist.serSpace->y_points[bin]++;
  }
  int mx = 4;
  for (int i = 0; i < 32; i++) mx = max(mx, (int)max(fist.serMark->y_points[i], fist.serSpace->y_points[i]));
  lv_chart_set_range(fist.chart, LV_CHART_AXIS_PRIMARY_Y, 0, mx);
  lv_chart_refresh(fist.chart);
}

void fistLoop() {
  if (!fist.lblStats || !fist.dirty) return;
  static uint32_t last = 0;
  if (millis() - last < 400) return;
  last = millis();
  fist.dirty = false;
  fistAnalyse();
}

static void onFistReset(lv_event_t *e) {
  fistReset();
  if (fist.lblText) lv_label_set_text(fist.lblText, "");
  fistAnalyse();
}
static void fistUpdateTxBtn() {
  toolsBtnSetText(fist.btnTx, fist.txOn ? "TX: ON" : "TX: OFF");
  lv_obj_set_style_bg_color(fist.btnTx, lv_color_hex(fist.txOn ? 0xAA0000 : 0x555555), 0);
}
static void onFistTx(lv_event_t *e) {
  fist.txOn = !fist.txOn;
  toolsSetTxSuppressed(!fist.txOn);
  fistUpdateTxBtn();
}

static void fistClosed() {
  if (!fist.txOn) toolsSetTxSuppressed(false);
  fist.lblStats = fist.lblText = fist.lblNote = fist.chart = fist.btnTx = NULL;
}

void fistOpen() {
  lv_obj_t *s = toolsScreenOpen("My Fist", fistClosed);
  fist.txOn = false;
  toolsSetTxSuppressed(true);

  fist.lblStats = toolsLabel(s, "", 6, 30, &lv_font_montserrat_12, 0xFFFFFF);
  lv_label_set_recolor(fist.lblStats, true);
  fist.lblText = toolsLabel(s, "", 6, 128, &lv_font_montserrat_12, 0x00FFFF);
  lv_label_set_long_mode(fist.lblText, LV_LABEL_LONG_CLIP);
  lv_obj_set_width(fist.lblText, 308);

  fist.chart = lv_chart_create(s);
  lv_obj_set_size(fist.chart, 308, 62);
  lv_obj_set_pos(fist.chart, 6, 146);
  lv_chart_set_type(fist.chart, LV_CHART_TYPE_BAR);
  lv_chart_set_point_count(fist.chart, 32);
  lv_chart_set_div_line_count(fist.chart, 0, 9);  // vertical line every 1 unit
  lv_obj_set_style_bg_color(fist.chart, lv_color_hex(0x111122), 0);
  lv_obj_set_style_border_width(fist.chart, 0, 0);
  lv_obj_set_style_pad_all(fist.chart, 2, 0);
  lv_obj_set_style_pad_column(fist.chart, 0, 0);
  lv_obj_set_style_pad_column(fist.chart, 1, LV_PART_ITEMS);
  lv_obj_set_style_line_color(fist.chart, lv_color_hex(0x333355), LV_PART_MAIN);
  fist.serMark = lv_chart_add_series(fist.chart, lv_color_hex(0xFFDD00), LV_CHART_AXIS_PRIMARY_Y);
  fist.serSpace = lv_chart_add_series(fist.chart, lv_color_hex(0x00BBFF), LV_CHART_AXIS_PRIMARY_Y);
  fist.lblNote = toolsLabel(s, "#FFDD00 key-down#  #00BBFF gaps#  grid = 1 unit   MANUAL mode = full analysis", 6, 209, &lv_font_montserrat_10, 0xAAAAAA);
  lv_label_set_recolor(fist.lblNote, true);

  toolsBtn(s, LV_SYMBOL_TRASH, 104, 1, 56, 24, onFistReset, 0x444444);
  fist.btnTx = toolsBtn(s, "TX: OFF", 164, 1, 70, 24, onFistTx, 0x555555);
  fistUpdateTxBtn();
  fistReset();
  fistAnalyse();
}
