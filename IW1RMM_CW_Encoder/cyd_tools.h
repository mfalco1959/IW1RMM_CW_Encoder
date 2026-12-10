// ============================================================================
// cyd_tools.h — shared declarations for the "Tools" tab add-ons
//   Trainer, Fist analyzer, Station clock, QSO log  (tools_*.ino)
// Included by IW1RMM_CW_Encoder.ino right after the library includes, so every
// .ino tab (concatenated by Arduino into one unit) can use these.
// ============================================================================
#pragma once
#include <Arduino.h>
#include <lvgl.h>

// ---------------------------------------------------------------------------
// Events from morseTask (Core 0) to loop() (Core 1). Never touch LVGL from
// morseTask: hooks only push into this queue.
// ---------------------------------------------------------------------------
enum ToolsEvtType : uint8_t { TEV_KEY_DOWN = 0, TEV_KEY_UP, TEV_PADDLE_CHAR };
struct ToolsEvt {
  ToolsEvtType type;
  char ch;
  uint32_t ms;
};

// Hooks called from the original sketch
void toolsInitEarly();                // setup(), before tasks start
void toolsCreateTab(lv_obj_t *tab);   // fills the (former) Spare tab
void toolsOnKeyDown();                // morseTask: paddle/key tone on
void toolsOnKeyUp();                  // morseTask: paddle/key tone off
void toolsOnPaddleChar(char c);       // morseTask: decoded paddle char (' ' = word gap)
void toolsLoop();                     // loop(): drains events, timers, UI refresh

// Common UI helpers (tools_core.ino)
lv_obj_t *toolsScreenOpen(const char *title, void (*onClose)());
void toolsScreenClose();
lv_obj_t *toolsBtn(lv_obj_t *parent, const char *txt, int x, int y, int w, int h,
                   lv_event_cb_t cb, uint32_t color = 0x2D4A7A,
                   const lv_font_t *font = &lv_font_montserrat_12);
lv_obj_t *toolsLabel(lv_obj_t *parent, const char *txt, int x, int y,
                     const lv_font_t *font = &lv_font_montserrat_12, uint32_t color = 0xFFFFFF);
void toolsBtnSetText(lv_obj_t *btn, const char *txt);
void toolsToast(const char *msg, uint32_t ms = 2500, uint32_t color = 0x0066CC);
lv_obj_t *toolsKeyboardFor(lv_obj_t *parent, lv_obj_t *ta);
void toolsSetTxSuppressed(bool on);   // trainer/fist: keep TX key line off
extern uint32_t toolsLastKeyMs;

// Station info (tools_clock.ino)
extern String stationCall;            // operator callsign ("" if unset)
extern int tzOffsetMin;               // local offset from UTC, minutes
time_t toolsUtcNow();                 // UTC epoch, 0 if clock not set
bool toolsClockValid();
void toolsSetClockFromUtc(time_t utc, const char *source);
void toolsSaveStation();
extern char clockSyncSource[24];

// Types used in function signatures must live here: Arduino generates
// prototypes near the top of the combined sketch, before the .ino tabs.
enum TrSet : uint8_t { TR_KOCH = 0, TR_LETTERS, TR_CALLS, TR_WORDS };
enum TrState : uint8_t { TRS_IDLE = 0, TRS_PLAYING, TRS_WAIT_INPUT, TRS_SHOW };
struct FistStat {
  float mean, sd;
  int n;
};

// Screens
void trainerOpen();
void trainerOnChar(char c);
void trainerLoop();
void fistOpen();
void fistOnKey(bool down, uint32_t ms);
void fistOnChar(char c);
void fistLoop();
void clockOpen();
void clockLoop();
void qlogOpen();
void qlogPrefill(const char *call, const char *band);
void qlogLoop();
const char *bandFromKHz(float khz);

