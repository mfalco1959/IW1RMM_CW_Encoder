#include "ClockSettings.h"
#include "ClockTime.h"
#include "NtpClock.h"
#include "WifiSta.h"
#include <Arduino.h>
#include <Preferences.h>
#include <atomic>
#include <sys/time.h>
#include <time.h>

extern bool rtcHardwareFound;
bool ds3231Write(int dd, int mo, int yy, int hh, int mi, int ss);

namespace {
std::atomic<int> baseOffset{1};
bool localDisplay=false, euDst=false; // GUI thread only
lv_obj_t *panel=nullptr, *entry=nullptr, *statusLabel=nullptr, *clockLabel=nullptr;
lv_obj_t *modeBtn=nullptr, *dstBtn=nullptr, *ntpBtn=nullptr, *syncBtn=nullptr, *offsetLabel=nullptr;
bool manual=false;
bool saveBool(const char *key, bool value) {
  Preferences p;
  return p.begin("cyd-morse",false) && p.putBool(key,value)==1;
}
bool saveOffset(int value) {
  if (value < -12 || value > 14) return false;
  Preferences p;
  if (!p.begin("cyd-morse",false) || p.putLong("gmt_off",value)!=4) return false;
  baseOffset.store(value);
  return true;
}
void closePanel() {
  if (panel) lv_obj_del(panel);
  panel=entry=statusLabel=clockLabel=modeBtn=dstBtn=ntpBtn=syncBtn=offsetLabel=nullptr;
  manual=false;
}
void status(const char *s) { if(statusLabel) lv_label_set_text(statusLabel,s); }
bool poolReady(size_t bytes) {
  lv_mem_monitor_t m{};
  lv_mem_monitor(&m);
  return m.free_size >= bytes && m.free_biggest_size >= 2048;
}
lv_obj_t *label(lv_obj_t *parent,const char *s,int x,int y,int w) {
  lv_obj_t *l=lv_label_create(parent);
  lv_obj_set_pos(l,x,y); lv_obj_set_width(l,w);
  lv_obj_set_style_text_font(l,&lv_font_montserrat_12,0);
  lv_label_set_text(l,s);
  return l;
}
lv_obj_t *button(lv_obj_t *parent,const char *s,int x,int y,int w,int h,lv_event_cb_t cb) {
  lv_obj_t *b=lv_btn_create(parent);
  lv_obj_set_pos(b,x,y); lv_obj_set_size(b,w,h);
  lv_obj_set_style_bg_color(b,lv_color_hex(0x0066CC),0);
  lv_obj_t *l=lv_label_create(b); lv_label_set_text(l,s);
  lv_obj_set_style_text_font(l,&lv_font_montserrat_12,0); lv_obj_center(l);
  lv_obj_add_event_cb(b,cb,LV_EVENT_CLICKED,nullptr);
  return b;
}
void appearance(lv_obj_t *b,const char *text,bool active) {
  lv_label_set_text(lv_obj_get_child(b,0),text);
  lv_obj_set_style_bg_color(b,lv_color_hex(active?0x0066CC:0x555555),0);
}
void openSettings(lv_event_t *);
void openManual(lv_event_t *);
void backFromManual(lv_event_t *) { closePanel(); openSettings(nullptr); }
void createPanel() {
  panel=lv_obj_create(lv_layer_top());
  lv_obj_set_size(panel,320,240); lv_obj_center(panel);
  lv_obj_set_style_bg_color(panel,lv_color_hex(0x0A0A1A),0);
  lv_obj_set_style_bg_opa(panel,LV_OPA_COVER,0);
  lv_obj_set_style_pad_all(panel,0,0); lv_obj_set_style_border_width(panel,0,0);
  lv_obj_clear_flag(panel,LV_OBJ_FLAG_SCROLLABLE);
}
void saveManual(lv_event_t *) {
  const char *result=ClockSettings::setUtc(lv_textarea_get_text(entry));
  status(result);
}
void openManual(lv_event_t *) {
  closePanel();
  if (!poolReady(10500)) { openSettings(nullptr); status("Low GUI memory"); return; }
  manual=true; createPanel();
  label(panel,"Set UTC: DDMMYYYYHHMMSS",8,5,304);
  entry=lv_textarea_create(panel);
  lv_obj_set_pos(entry,8,24); lv_obj_set_size(entry,304,34);
  lv_textarea_set_one_line(entry,true); lv_textarea_set_max_length(entry,14);
  lv_textarea_set_accepted_chars(entry,"0123456789");
  lv_obj_set_style_text_font(entry,&lv_font_montserrat_16,0);
  const time_t now=time(nullptr);
  struct tm utc{};
  char stamp[16]={};
  if (now>=1577836800 && gmtime_r(&now,&utc)) strftime(stamp,sizeof(stamp),"%d%m%Y%H%M%S",&utc);
  lv_textarea_set_text(entry,stamp);
  statusLabel=label(panel,"UTC; NTP may update it",8,60,304);
  button(panel,"SAVE UTC",8,93,104,28,saveManual);
  button(panel,"CLEAR",118,93,84,28,[](lv_event_t *) { lv_textarea_set_text(entry,""); status("Enter 14 UTC digits"); });
  button(panel,"BACK",208,93,104,28,backFromManual);
  lv_obj_t *kb=lv_keyboard_create(panel);
  lv_obj_set_size(kb,320,112); lv_obj_align(kb,LV_ALIGN_BOTTOM_MID,0,0);
  lv_keyboard_set_mode(kb,LV_KEYBOARD_MODE_NUMBER);
  lv_keyboard_set_textarea(kb,entry);
  // LVGL draws the cursor only on a focused textarea
  lv_obj_add_state(entry, LV_STATE_FOCUSED);
  lv_textarea_set_cursor_pos(entry, LV_TEXTAREA_CURSOR_LAST);
  // Explicit SAVE/BACK are the only commit/close actions.
}
void openSettings(lv_event_t *e) {
  if (panel) return;
  if (!poolReady(10500)) {
    if (e) lv_label_set_text(lv_obj_get_child(lv_event_get_current_target(e),0),"LOW MEMORY");
    return;
  }
  if(e) lv_label_set_text(lv_obj_get_child(lv_event_get_current_target(e),0),"CLOCK SETTINGS");
  createPanel();
  lv_obj_set_style_text_color(label(panel,"CLOCK SETTINGS",8,4,304),lv_color_white(),0);
  clockLabel=label(panel,"",8,22,304);
  lv_label_set_recolor(clockLabel,true);
  modeBtn=button(panel,"",8,60,144,30,[](lv_event_t *) {
    if(saveBool("clk_local",!localDisplay)) { localDisplay=!localDisplay; status(""); }
    else status("Settings save failed");
    ClockSettings::refresh();
  });
  dstBtn=button(panel,"",168,60,144,30,[](lv_event_t *) {
    if(saveBool("clk_dst",!euDst)) { euDst=!euDst; status(""); }
    else status("Settings save failed");
    ClockSettings::refresh();
  });
  button(panel,"-",8,96,44,28,[](lv_event_t *) {
    if (baseOffset.load()>-12 && !saveOffset(baseOffset.load()-1)) status("Offset save failed");
    ClockSettings::refresh();
  });
  offsetLabel=label(panel,"",65,103,190);
  lv_obj_set_style_text_color(offsetLabel,lv_color_white(),0);
  button(panel,"+",268,96,44,28,[](lv_event_t *) {
    if (baseOffset.load()<14 && !saveOffset(baseOffset.load()+1)) status("Offset save failed");
    ClockSettings::refresh();
  });
  ntpBtn=button(panel,"",8,130,144,30,[](lv_event_t *) {
    if (!ntpSetEnabled(!ntpEnabled())) status("NTP save failed"); else status("");
    ClockSettings::refresh();
  });
  syncBtn=button(panel,"SYNC NOW",168,130,144,30,[](lv_event_t *) { ntpRequestSync(); status("Sync requested"); });
  button(panel,"SET UTC",8,166,144,30,openManual);
  button(panel,"CLOSE",168,166,144,30,[](lv_event_t *) { closePanel(); });
  statusLabel=label(panel,"",8,203,304);
  ClockSettings::refresh();
}
}
namespace ClockSettings {
void load() {
  Preferences p;
  if (!p.begin("cyd-morse",true)) return;
  long value=p.getLong("gmt_off",1);
  baseOffset.store(value>=-12 && value<=14 ? int(value):1);
  localDisplay=p.getBool("clk_local",false); euDst=p.getBool("clk_dst",false);
}
int offset() { return baseOffset.load(); }
bool setOffsetText(const char *text) {
  if (!text || !*text) return false;
  int sign=1;
  if (*text=='-' || *text=='+') { if (*text++=='-') sign=-1; }
  if (!*text) return false;
  int n=0;
  while (*text) { if (*text<'0' || *text>'9' || n>14) return false; n=n*10+*text++-'0'; }
  return saveOffset(sign*n);
}
const char *setUtc(const char *text) {
  int64_t seconds;
  if(!ClockTime::parse(text,seconds)) return "ERR: invalid UTC date/time";
  time_t now=static_cast<time_t>(seconds);
  struct tm utc{};
  if (!gmtime_r(&now,&utc)) return "ERR: invalid UTC";
  timeval tv{now,0};
  if(settimeofday(&tv,nullptr)!=0) return "ERR: time set failed";
  if(!rtcHardwareFound) return "OK: UTC set (no RTC)";
  return ds3231Write(utc.tm_mday,utc.tm_mon+1,utc.tm_year+1900,utc.tm_hour,utc.tm_min,utc.tm_sec)
      ? "OK: UTC and RTC set" : "UTC set; RTC write failed";
}
void formatDisplay(char *out,size_t size) {
  time_t now=time(nullptr);
  struct tm utc{};
  if(now<1577836800 || !gmtime_r(&now,&utc)) { snprintf(out,size,"UTC unavailable"); return; }
  if(localDisplay) {
    now += (baseOffset.load() + (euDst && ClockTime::europeanDst(now,utc.tm_year+1900) ? 1:0))*3600;
    if(!gmtime_r(&now,&utc)) { snprintf(out,size,"Time unavailable"); return; }
  }
  snprintf(out,size,"#ADD8E6 %02d/%02d/%04d#\n#FFFF00 %02d:%02d:%02d %s#",
    utc.tm_mday,utc.tm_mon+1,utc.tm_year+1900,utc.tm_hour,utc.tm_min,utc.tm_sec,localDisplay?"LOC":"UTC");
}
void createButton(lv_obj_t *parent) { button(parent,"CLOCK SETTINGS",160,90,140,32,openSettings); }
void refresh() {
  if(!panel || manual) return;
  char timeBuf[80]; formatDisplay(timeBuf,sizeof(timeBuf));
  lv_label_set_text(clockLabel,timeBuf);
  appearance(modeBtn,localDisplay?"Display: LOCAL":"Display: UTC",localDisplay);
  appearance(dstBtn,euDst?"EU DST ON":"EU DST OFF",euDst);
  appearance(ntpBtn,ntpEnabled()?"NTP ON":"NTP OFF",ntpEnabled());
  lv_label_set_text_fmt(offsetLabel,"UTC offset: %+d h",baseOffset.load());
  if(ntpEnabled() && wifiStaTcpAddress()) lv_obj_clear_state(syncBtn,LV_STATE_DISABLED);
  else lv_obj_add_state(syncBtn,LV_STATE_DISABLED);
  // Dedicated status line is reserved for user action feedback; show live RTC/NTP above.
  lv_label_set_text_fmt(lv_obj_get_child(panel,0),"CLOCK | RTC %s | %s",clockRtcStatus(),ntpStatus());
}
}
