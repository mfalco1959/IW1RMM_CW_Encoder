#include "QsoLocal.h"
#include "Storage760.h"
#include "SdWorker.h"
#include "WifiSta.h"
#include <Arduino.h>
#include <atomic>
#include <cstring>
#include <ctime>
#include <new>
#include <initializer_list>
#include <unistd.h>

namespace QsoLocal {
namespace {
using namespace QsoAdif;
enum class Screen { Main, More, Edit, Logs, Record, Exit };
enum class Action { Latest, Save, Page, List, OpenLog, CloseLog, NewLog };
constexpr unsigned NoField = Count;
constexpr unsigned LogNameField = Count + 1;
constexpr char Bands[] = "2190M\n630M\n560M\n160M\n80M\n60M\n40M\n30M\n20M\n17M\n15M\n12M\n10M\n8M\n6M\n5M\n4M\n2M\n1.25M\n70CM\n33CM\n23CM\n13CM\n9CM\n6CM\n3CM\n1.25CM\n6MM\n4MM\n2.5MM\n2MM\n1MM";
constexpr char Modes[] = "CW\nSSB\nAM\nFM\nRTTY\nPSK\nMFSK\nDIGVOICE";
const char *const Titles[] = {"CALLSIGN", "DATE UTC", "TIME UTC", "BAND", "FREQ MHz", "MODE", "RST SENT", "RST RCVD", "STATION", "COMMENT", "MY POTA", "MY SOTA"};
struct Editor {
  Record record;
  lv_obj_t *overlay=nullptr, *status=nullptr, *clock=nullptr, *footer=nullptr, *input=nullptr, *save=nullptr, *paddle=nullptr, *more=nullptr;
  lv_obj_t *values[Count]{}, *controls[Count]{}, *sentTitle=nullptr, *receivedTitle=nullptr;
  Screen screen=Screen::Main, next=Screen::Main, editReturn=Screen::Main, recordReturn=Screen::Logs;
  Action action=Action::Latest;
  std::atomic<bool> done{true};
  bool createPending=false, pending=false, refresh=false, capturing=false, stopping=false, confirm=false, ioPending=false, failed=false;
  bool manualDate=false, manualTime=false, success=false, ioOk=false, saveOk=false;
  unsigned field=NoField, errorField=NoField, index=0, total=0, currentTotal=0, listStart=0, listNext=0;
  unsigned long lastClock=0;
  char result[96]{}, latest[Storage760::LogIdSize+32]="NO LOG OPEN", detail[RecordSize]{}, newName[33]{};
  char files[560]{}, selected[Storage760::LogIdSize]{};
  Storage760::LogStatus activeLog;
  uint32_t revision = 0, closeUntil = 0;
  lv_obj_t *fileList = nullptr;
  bool updateFiles = false;
};
Editor *editor=nullptr;
// Logger-only palette, matching the historical CYD colors.
constexpr uint32_t Bg=0x0A0A1A, Panel=0x0055AA, Border=0x0088CC, Ink=0xFFFFFF, Muted=0x00FFFF, Green=0x00FF7F, Red=0xFF6666, Amber=0xFFFF00;
constexpr uint32_t Value=0xFFFF00, Accept=0x007700, Danger=0xAA0000;
void message(Editor &e, const char *s, bool success=false, unsigned field=NoField) {
  snprintf(e.result,sizeof(e.result),"%s",s); e.success=success; e.failed=field!=NoField; e.errorField=field; e.refresh=true;
}
// Visual classification only: failed is used for status color, not control flow.
void errorMessage(Editor &e,const char *s) { message(e,s); e.failed=true; }
void changed(Editor &e, unsigned field=NoField) {
  e.confirm=false; e.success=false; e.failed=false;
  if (e.errorField==field || field==NoField) { e.errorField=NoField; e.result[0]=0; }
  else if (e.errorField==NoField) e.result[0]=0;
  e.refresh=true;
}
bool utc(char (&date)[ValueSize], char (&time)[ValueSize]) {
  const time_t now=std::time(nullptr); tm t{};
  if (!gmtime_r(&now,&t) || t.tm_year<120) return false;
  return strftime(date,sizeof(date),"%Y%m%d",&t)==8 && strftime(time,sizeof(time),"%H%M%S",&t)==6;
}
void autoTime(Editor &e) {
  char date[ValueSize]{},time[ValueSize]{};
  if (utc(date,time)) {
    if (!e.manualDate) strcpy(e.record.value[Date],date);
    if (!e.manualTime) strcpy(e.record.value[Time],time);
  } else {
    if (!e.manualDate) e.record.value[Date][0]=0;
    if (!e.manualTime) e.record.value[Time][0]=0;
  }
}
void request(Editor &e, Screen next) {
  if (!e.done.load() || e.ioPending) return;
  if(next==Screen::Logs||next==Screen::Record)e.confirm=false;
  e.next=next; e.pending=true;
  if (e.capturing) { stopPaddle(); e.stopping=true; message(e,"Release paddle to continue"); }
}
bool ready(Editor &e) { return e.done.load() && !e.ioPending && !e.pending && !e.capturing; }
void setField(Editor &e, unsigned field, const char *value) {
  auto &v=e.record.value;
  if (field==Mode) {
    const auto length=reportLength(value);
    for (auto f:{Sent,Received}) {
      if(length==2 && !strcmp(v[f],"599")) strcpy(v[f],"59");
      if(length==3 && !strcmp(v[f],"59")) strcpy(v[f],"599");
    }
  }
  if (field==Band && strcmp(v[Band],value)) v[Freq][0]=0;
  snprintf(v[field],ValueSize,"%s",value);
  if(field==Date) e.manualDate=true;
  if(field==Time) e.manualTime=true;
  changed(e,field);
}
void latest(Editor &e, bool verify = true) {
  Storage760::LogStatus status;
  Storage760::status(status,verify);
  if (strcasecmp(status.id, e.activeLog.id)) e.confirm = false;
  e.activeLog = status;
  e.revision = Storage760::logRevision();
  if (*status.id) snprintf(e.latest, sizeof(e.latest), "OPEN | %u QSO | %s", status.count, status.id);
  else snprintf(e.latest, sizeof(e.latest), "%s", status.missing ? "NO LOG OPEN (file unavailable)" : "NO LOG OPEN");
}

bool refreshFiles(Editor &e) {
  e.updateFiles = true;
  if (!Storage760::listLogs(e.listStart, e.files, sizeof(e.files), e.listNext)) {
    e.files[0] = 0;
    e.listNext = 0;
    return false;
  }
  const size_t n = strlen(e.files);
  if (n) e.files[n - 1] = 0;
  return true;
}
// All SD operations share the existing worker and reservation; UI state is
// touched by the worker only while done is false. No LVGL call from this task.
void io(void *arg) {
  auto &e=*static_cast<Editor *>(arg); e.ioOk=false; e.saveOk=false;
  if(e.action==Action::CloseLog) {
    const char *error=Storage760::closeLog(e.activeLog.id);
    e.ioOk=!error;
    latest(e,false);
    snprintf(e.result,sizeof(e.result),"%s",error?error:"Log closed");
    e.done.store(true);
    return;
  }
  const auto access=Storage760::begin();
  if(access==Storage760::Access::Busy && e.action==Action::Latest) {
    latest(e,false);
    e.ioOk=true;
  } else if(access!=Storage760::Access::Ready) {
    e.revision=Storage760::logRevision();
    if(access==Storage760::Access::Absent) {
      e.activeLog={};
      e.confirm=false;
      strcpy(e.latest,"NO LOG OPEN (SD unavailable)");
    }
    snprintf(e.result,sizeof(e.result),"SD %s",access==Storage760::Access::Absent?"not present":"busy");
  } else {
    if(e.action==Action::Save) {
      const char *error=Storage760::save(e.record,e.confirm,e.activeLog.id);
      e.confirm=error==Storage760::Prior;
      if(!error) { e.saveOk=true; e.ioOk=true; snprintf(e.result,sizeof(e.result),"SAVED %s",e.record.value[Call]); }
      else if(e.confirm) strcpy(e.result,"Worked today. Press CONFIRM QSO");
      else snprintf(e.result,sizeof(e.result),"%s",error);
      latest(e);
    } else if(e.action==Action::Latest) { latest(e); e.ioOk=true; }
    else if(e.action==Action::OpenLog || e.action==Action::NewLog) {
      const char *error = e.action==Action::OpenLog ? Storage760::openLog(e.selected) :
                                                       Storage760::newLog(e.newName);
      e.ioOk = !error;
      latest(e);
      if (e.action==Action::NewLog && !error) { e.listStart=0; refreshFiles(e); }
      snprintf(e.result,sizeof(e.result),"%s",error?error:*e.activeLog.id?"Log open":"Log closed");
    } else if(e.action==Action::List) {
      e.ioOk = refreshFiles(e);
      latest(e);
      snprintf(e.result,sizeof(e.result),"%s",e.ioOk?(*e.files?"Select an ADIF file":"No ADIF files"):"Cannot read ADIF list");
    } else if(e.action==Action::Page) {
      e.ioOk=Storage760::page(e.selected,e.index,e.total,e.detail);
      snprintf(e.result,sizeof(e.result),"%s",e.ioOk?"":"Cannot read selected log");
    }
    Storage760::end();
  }
  e.done.store(true);
}
void runIo(Editor &e,Action action) {
  const auto slot=SdWorker::reserve();
  if(slot!=SdWorker::Slot::Ready) { if(slot==SdWorker::Slot::Busy){
    if(action==Action::CloseLog){if(!e.closeUntil)e.closeUntil=millis()+2000;message(e,"Closing log when SD worker is free");}
    else message(e,"SD busy. Retry");
  }else errorMessage(e,"Insufficient RAM for SD"); return; }
  e.closeUntil=0;
  e.action=action; e.success=false; e.failed=false; e.errorField=NoField; e.refresh=true; e.ioPending=true; e.ioOk=false; e.saveOk=false;
  if(action!=Action::Latest) strcpy(e.result,"SD operation in progress");
  // Mark in progress only after all request parameters are set.
  e.done.store(false); SdWorker::dispatch(io,&e);
}
unsigned translateError(Editor &e) {
  char *s=e.result;
  for(unsigned i=0;i<Count;++i) if(!strcmp(s,Labels[i])) {
    snprintf(s,sizeof(e.result),"Invalid %s",Titles[i]); return i;
  }
  if(!strcmp(s,"Data o ora UTC futura")) { strcpy(s,"Future UTC date/time"); char d[ValueSize]{},t[ValueSize]{}; return utc(d,t)&&strcmp(e.record.value[Date],d)>0?Date:Time; }
  if(!strcmp(s,"FREQ fuori dalla banda")) { strcpy(s,"Frequency outside selected band"); return Freq; }
  if(!strncmp(s,"RS inviato",10)||!strncmp(s,"RST inviato",11)) { strcpy(s,"Invalid sent report for mode"); return Sent; }
  if(!strncmp(s,"RS ricevuto",11)||!strncmp(s,"RST ricevuto",12)) { strcpy(s,"Invalid received report for mode"); return Received; }
  if(!strcmp(s,Storage760::Duplicate)) { strcpy(s,"Exact duplicate - not saved"); return Call; }
  const char *const source[]={"Record ADIF troppo lungo","Scrittura SD non confermata"};
  const char *const dest[]={"ADIF record too long","SD write not confirmed"};
  for(unsigned i=0;i<sizeof(source)/sizeof(*source);++i) if(!strcmp(s,source[i])) { snprintf(s,sizeof(e.result),"%s",dest[i]); break; }
  return NoField;
}
lv_obj_t *label(lv_obj_t *p,int x,int y,int w,const char *s,uint32_t color=Ink) {
  auto *o=lv_label_create(p); if(!o) return nullptr;
  lv_obj_set_pos(o,x,y); lv_obj_set_width(o,w); lv_obj_set_style_text_font(o,&lv_font_montserrat_12,0);
  lv_obj_set_style_text_color(o,lv_color_hex(color),0); lv_label_set_long_mode(o,LV_LABEL_LONG_CLIP); lv_label_set_text(o,s); return o;
}
lv_obj_t *button(lv_obj_t *p,int x,int y,int w,int h,const char *s,lv_event_cb_t event,uintptr_t data=0,uint32_t color=Panel) {
  auto *b=lv_btn_create(p); if(!b) return nullptr;
  lv_obj_set_pos(b,x,y); lv_obj_set_size(b,w,h); lv_obj_set_style_bg_color(b,lv_color_hex(color),0);
  lv_obj_set_style_border_width(b,1,0); lv_obj_set_style_border_color(b,lv_color_hex(Border),0);
  auto *l=lv_label_create(b); if(!l) {lv_obj_del(b);return nullptr;}
  lv_obj_set_style_text_font(l,&lv_font_montserrat_12,0); lv_obj_set_style_text_color(l,lv_color_hex(Ink),0);
  lv_label_set_text(l,s); lv_obj_set_width(l,w-6); lv_label_set_long_mode(l,LV_LABEL_LONG_CLIP); lv_obj_set_style_text_align(l,LV_TEXT_ALIGN_CENTER,0); lv_obj_center(l);
  lv_obj_add_event_cb(b,event,LV_EVENT_CLICKED,reinterpret_cast<void *>(data)); return b;
}
void setLabel(lv_obj_t *l,const char *s) { if(l&&strcmp(lv_label_get_text(l),s))lv_label_set_text(l,s); }
void caption(lv_obj_t *b,const char *s) { if(b) setLabel(lv_obj_get_child(b,0),s); }
void edit(Editor &e,unsigned field) { if(!e.done.load()||e.ioPending||e.pending) return; e.field=field; e.editReturn=e.screen; request(e,Screen::Edit); }
void clickEdit(lv_event_t *ev) { edit(*editor,unsigned(reinterpret_cast<uintptr_t>(lv_event_get_user_data(ev)))); }
void clickScreen(lv_event_t *ev) { auto &e=*editor; if(!e.done.load()||e.ioPending) return; request(e,Screen(reinterpret_cast<uintptr_t>(lv_event_get_user_data(ev)))); }
void fieldButton(Editor &e,unsigned f,int x,int y,int w,int h) {
  auto *title=label(e.overlay,x,y,w,Titles[f],Muted);
  if(f==Sent)e.sentTitle=title; if(f==Received)e.receivedTitle=title;
  auto *b=button(e.overlay,x,y+14,w,h,"--",clickEdit,f); e.controls[f]=b;
  if(b){e.values[f]=lv_obj_get_child(b,0);lv_obj_set_style_text_color(e.values[f],lv_color_hex(Value),0);if(f==Call)lv_obj_set_style_text_font(e.values[f],&lv_font_montserrat_16,0);}
}
void styleDropdownList(lv_obj_t *dropdown) {
  auto *list=lv_dropdown_get_list(dropdown); if(!list)return;
  lv_obj_set_style_bg_color(list,lv_color_hex(Bg),LV_PART_MAIN);
  lv_obj_set_style_text_color(list,lv_color_hex(Ink),LV_PART_MAIN);
  lv_obj_set_style_bg_color(list,lv_color_hex(Panel),LV_PART_SELECTED|LV_STATE_CHECKED);
  lv_obj_set_style_text_color(list,lv_color_hex(Value),LV_PART_SELECTED|LV_STATE_CHECKED);
  lv_obj_set_style_bg_color(list,lv_color_hex(Panel),LV_PART_SELECTED|LV_STATE_PRESSED);
  lv_obj_set_style_text_color(list,lv_color_hex(Value),LV_PART_SELECTED|LV_STATE_PRESSED);
}
void dropdown(Editor &e,unsigned f,int x,int y,int w,const char *options) {
  label(e.overlay,x,y,w,Titles[f],Muted);
  auto *o=lv_dropdown_create(e.overlay); if(!o)return; e.controls[f]=o;
  lv_obj_set_pos(o,x,y+14); lv_obj_set_size(o,w,29); lv_obj_set_style_text_font(o,&lv_font_montserrat_12,0);
  lv_obj_set_style_bg_color(o,lv_color_hex(Panel),0); lv_obj_set_style_text_color(o,lv_color_hex(Value),0); lv_obj_set_style_border_width(o,1,0);
  lv_dropdown_set_options_static(o,options);
  styleDropdownList(o);
  // In LVGL 8 the list may be allocated only when the dropdown opens.
  lv_obj_add_event_cb(o,[](lv_event_t *ev){styleDropdownList(lv_event_get_target(ev));},LV_EVENT_READY,nullptr);
  lv_obj_add_event_cb(o,[](lv_event_t *ev){
    auto &e=*editor; const unsigned f=unsigned(reinterpret_cast<uintptr_t>(lv_event_get_user_data(ev)));
    if(!e.done.load()||e.ioPending||e.pending) {return;}
    char value[ValueSize]{}; lv_dropdown_get_selected_str(lv_event_get_target(ev),value,sizeof(value)); setField(e,f,value);
    if(e.capturing){stopPaddle();e.stopping=true;message(e,"Release paddle to continue");}
  },LV_EVENT_VALUE_CHANGED,reinterpret_cast<void *>(uintptr_t(f)));
}
unsigned optionIndex(const char *options,const char *value) {
  unsigned n=0; const size_t len=strlen(value);
  while(*options) {const char *end=strchr(options,'\n'); const size_t size=end?size_t(end-options):strlen(options); if(size==len&&!memcmp(options,value,len))return n; if(!end)break; options=end+1;++n;} return 0;
}
void save(Editor &e) { if(e.done.load()&&e.capturing){stopPaddle();e.stopping=true;message(e,"Release paddle, then SAVE QSO");return;} if(!ready(e))return; if(!*e.activeLog.id){errorMessage(e,"NO LOG OPEN");return;} if(!e.confirm)autoTime(e); if(const char *error=validate(e.record)){message(e,error);e.errorField=translateError(e);e.failed=true;return;} runIo(e,Action::Save); }
void clear(Editor &e) {
  if(!ready(e))return; e.record.value[Call][0]=0; e.record.value[Comment][0]=0; e.manualDate=e.manualTime=false; autoTime(e); changed(e); message(e,"Ready for next QSO",true);
}
void drawMain(Editor &e) {
  fieldButton(e,Call,8,28,202,32);
  e.paddle=button(e.overlay,216,42,96,32,"PADDLE",[](lv_event_t *){
    auto &e=*editor; if(!e.done.load()||e.ioPending||e.pending)return;
    if(e.capturing) {stopPaddle();e.stopping=true;message(e,"Release paddle");}
    else if(startPaddle()){e.confirm=false;e.capturing=true;e.stopping=false;message(e,"CALL capture - RF disabled");}
    else message(e,"CW busy or QRSS active");
  },0,Panel);
  dropdown(e,Band,8,80,96,Bands); dropdown(e,Mode,112,80,96,Modes); fieldButton(e,Freq,216,80,96,29);
  fieldButton(e,Sent,8,125,96,27); fieldButton(e,Received,112,125,96,27);
  e.more=button(e.overlay,216,139,96,27,"MORE",clickScreen,uintptr_t(Screen::More));
  e.status=label(e.overlay,8,168,304,"Ready",Green); if(e.status){lv_label_set_long_mode(e.status,LV_LABEL_LONG_WRAP);lv_obj_set_height(e.status,28);}
  e.footer=label(e.overlay,8,195,304,"",Muted);
  if(e.footer)lv_label_set_long_mode(e.footer,LV_LABEL_LONG_SCROLL_CIRCULAR);
  e.save=button(e.overlay,8,210,100,28,"SAVE QSO",[](lv_event_t *){save(*editor);},0,Accept);
  button(e.overlay,114,210,63,28,"CLEAR",[](lv_event_t *){clear(*editor);});
  button(e.overlay,183,210,63,28,"LOGS",clickScreen,uintptr_t(Screen::Logs));
  button(e.overlay,252,210,60,28,"EXIT",clickScreen,uintptr_t(Screen::Exit),Danger);
}
void drawMore(Editor &e) {
  fieldButton(e,Date,8,27,148,25); fieldButton(e,Time,164,27,148,25);
  fieldButton(e,Station,8,68,304,25); fieldButton(e,Pota,8,109,148,25); fieldButton(e,Sota,164,109,148,25);
  fieldButton(e,Comment,8,150,304,24);
  e.status=label(e.overlay,8,190,304,"",Amber);
  button(e.overlay,8,207,148,30,"AUTO UTC",[](lv_event_t *){auto &e=*editor;if(!ready(e))return;e.manualDate=e.manualTime=false;autoTime(e);changed(e);});
  button(e.overlay,164,207,148,30,"BACK",clickScreen,uintptr_t(Screen::Main));
}
void finishEdit(Editor &e,bool apply) {
  if(!ready(e)||!e.input)return;
  if(apply) {
    const char *value=lv_textarea_get_text(e.input);
    if(e.field==LogNameField) {snprintf(e.newName,sizeof(e.newName),"%s",value); e.createPending=true; e.result[0]=0;}
    else setField(e,e.field,value);
  }
  request(e,e.editReturn);
}
void drawEdit(Editor &e) {
  const bool archive=e.field==LogNameField; const unsigned f=e.field;
  if(!archive&&f>=Count){request(e,e.editReturn);return;}
  label(e.overlay,8,27,304,archive?"NEW LOG NAME (no extension)":Titles[f],Muted);
  e.input=lv_textarea_create(e.overlay); if(!e.input){request(e,e.editReturn);return;}
  lv_obj_set_pos(e.input,8,42); lv_obj_set_size(e.input,304,34); lv_textarea_set_one_line(e.input,true);
  lv_obj_set_style_bg_color(e.input,lv_color_hex(Bg),0);
  lv_obj_set_style_text_color(e.input,lv_color_hex(Value),0);
  lv_obj_set_style_border_color(e.input,lv_color_hex(Border),0);
  const unsigned length=archive?32:f==Call||f==Station?20:f==Date?8:f==Time?6:f==Freq?16:f==Sent||f==Received?3:f==Pota||f==Sota?20:64;
  lv_textarea_set_max_length(e.input,length);
  if(archive)lv_textarea_set_accepted_chars(e.input,"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-");
  else if(f==Date||f==Time||f==Sent||f==Received)lv_textarea_set_accepted_chars(e.input,"0123456789");
  else if(f==Freq)lv_textarea_set_accepted_chars(e.input,"0123456789.");
  lv_textarea_set_text(e.input,archive?e.newName:e.record.value[f]);
  const bool numeric=!archive&&(f==Date||f==Time||f==Sent||f==Received||f==Freq);
  auto *kb=createEditorKeyboard(e.overlay,e.input,numeric?LV_KEYBOARD_MODE_NUMBER:LV_KEYBOARD_MODE_TEXT_UPPER);
  if(!kb){request(e,e.editReturn);return;}
  lv_obj_set_height(kb,130);
  // Style this keyboard only; do not touch createEditorKeyboard or the theme.
  lv_obj_set_style_bg_color(kb,lv_color_hex(Bg),LV_PART_MAIN);
  lv_obj_set_style_bg_color(kb,lv_color_hex(Panel),LV_PART_ITEMS);
  lv_obj_set_style_text_color(kb,lv_color_hex(Ink),LV_PART_ITEMS);
  button(e.overlay,8,78,97,30,"OK",[](lv_event_t *){finishEdit(*editor,true);},0,Accept);
  button(e.overlay,112,78,97,30,"ERASE",[](lv_event_t *){if(editor->input)lv_textarea_set_text(editor->input,"");});
  button(e.overlay,216,78,96,30,"CANCEL",[](lv_event_t *){finishEdit(*editor,false);},0,Danger);
  lv_obj_add_event_cb(kb,[](lv_event_t *){finishEdit(*editor,true);},LV_EVENT_READY,nullptr);
  lv_obj_add_event_cb(kb,[](lv_event_t *){finishEdit(*editor,false);},LV_EVENT_CANCEL,nullptr);
}
void restoreLogSelection(Editor &e) {
  lv_dropdown_set_options(e.fileList,*e.files?e.files:"No ADIF files");
  if (!*e.files) return;
  lv_dropdown_add_option(e.fileList,"Select ADIF...",0);
  const auto index = lv_dropdown_get_option_index(e.fileList,e.selected);
  lv_dropdown_set_selected(e.fileList,index<1?0:index);
}
bool selectLog(Editor &e) {
  if (!ready(e) || !e.fileList || !*e.files || !lv_dropdown_get_selected(e.fileList)) return false;
  lv_dropdown_get_selected_str(e.fileList, e.selected, sizeof(e.selected));
  return *e.selected;
}
void drawLogs(Editor &e) {
  e.footer=label(e.overlay,8,27,304,e.latest);
  if(e.footer)lv_label_set_long_mode(e.footer,LV_LABEL_LONG_SCROLL_CIRCULAR);
  e.fileList=lv_dropdown_create(e.overlay);
  if (e.fileList) {
    lv_obj_set_pos(e.fileList,8,55);
    lv_obj_set_size(e.fileList,304,35);
    lv_obj_set_style_bg_color(e.fileList,lv_color_hex(Panel),0);
    lv_obj_set_style_text_color(e.fileList,lv_color_hex(Value),0);
    lv_obj_set_style_border_color(e.fileList,lv_color_hex(Border),0);
    restoreLogSelection(e);
    lv_obj_add_event_cb(e.fileList,[](lv_event_t *){
      auto &e=*editor;
      if (!ready(e)) return;
      if (!selectLog(e)) e.selected[0]=0;
    },LV_EVENT_VALUE_CHANGED,nullptr);
  }
  button(e.overlay,8,94,96,29,"FIRST",[](lv_event_t *){auto &e=*editor;if(ready(e)){e.listStart=0;runIo(e,Action::List);}});
  button(e.overlay,112,94,96,29,"NEXT PAGE",[](lv_event_t *){auto &e=*editor;if(ready(e)&&e.listNext){e.listStart=e.listNext;runIo(e,Action::List);}});
  button(e.overlay,216,94,96,29,"VIEW LOG",[](lv_event_t *){
    auto &e=*editor;if(!selectLog(e))return;
    e.recordReturn=e.screen;e.index=0;e.detail[0]=0;e.total=0;request(e,Screen::Record);
  });
  button(e.overlay,8,128,148,32,"OPEN LOG",[](lv_event_t *){auto &e=*editor;if(selectLog(e))runIo(e,Action::OpenLog);});
  button(e.overlay,164,128,148,32,"CLOSE LOG",[](lv_event_t *){auto &e=*editor;if(ready(e)&&*e.activeLog.id)runIo(e,Action::CloseLog);},0,Danger);
  button(e.overlay,8,165,148,31,"NEW LOG",clickEdit,LogNameField,Accept);
  button(e.overlay,164,165,148,31,"BACK",clickScreen,uintptr_t(Screen::Main));
  e.status=label(e.overlay,8,204,304,"",Amber);
}
void drawRecord(Editor &e) {
  auto *viewport=lv_obj_create(e.overlay);
  if(viewport){
    lv_obj_set_pos(viewport,8,27);lv_obj_set_size(viewport,304,150);
    lv_obj_set_style_bg_color(viewport,lv_color_hex(Bg),LV_PART_MAIN);
    lv_obj_set_style_bg_opa(viewport,LV_OPA_COVER,LV_PART_MAIN);
    lv_obj_set_style_border_color(viewport,lv_color_hex(Border),LV_PART_MAIN);
    lv_obj_set_style_border_width(viewport,1,LV_PART_MAIN);
    lv_obj_set_style_pad_all(viewport,2,0);lv_obj_set_scroll_dir(viewport,LV_DIR_VER);
    e.input=label(viewport,0,0,280,"",Value);
    if(e.input)lv_label_set_long_mode(e.input,LV_LABEL_LONG_WRAP);
  }
  e.status=label(e.overlay,8,179,304,"",Amber);
  button(e.overlay,8,208,96,29,"NEWER",[](lv_event_t *){auto &e=*editor;if(ready(e)&&e.index){--e.index;runIo(e,Action::Page);}});
  button(e.overlay,112,208,96,29,"OLDER",[](lv_event_t *){auto &e=*editor;if(ready(e)&&e.index+1<e.total){++e.index;runIo(e,Action::Page);}});
  button(e.overlay,216,208,96,29,"BACK",[](lv_event_t *){auto &e=*editor;if(ready(e))request(e,e.recordReturn);});
}
void draw(Editor &e) {
  lv_obj_clean(e.overlay); e.fileList=nullptr; e.status=e.clock=e.footer=e.input=e.save=e.paddle=e.more=e.sentTitle=e.receivedTitle=nullptr;
  memset(e.values,0,sizeof(e.values));memset(e.controls,0,sizeof(e.controls));
  lv_mem_monitor_t memory{};lv_mem_monitor(&memory);
  if(memory.free_size<(e.screen==Screen::Main?7500u:6000u)||memory.free_biggest_size<900){label(e.overlay,8,30,304,"Not enough GUI memory",Red);button(e.overlay,8,208,304,29,"EXIT",clickScreen,uintptr_t(Screen::Exit));return;}
  const char *title=e.screen==Screen::Main?"QSO LOGGER":e.screen==Screen::More?"MORE FIELDS":e.screen==Screen::Edit?"EDIT FIELD":e.screen==Screen::Logs?"LOGS":"VIEW LOG";
  label(e.overlay,8,6,150,title); e.clock=label(e.overlay,166,6,146,"",Muted);
  if(e.screen==Screen::Main)drawMain(e);else if(e.screen==Screen::More)drawMore(e);else if(e.screen==Screen::Edit)drawEdit(e);else if(e.screen==Screen::Logs)drawLogs(e);else if(e.screen==Screen::Record)drawRecord(e);
  e.refresh=true;
}
void refresh(Editor &e) {
  if(e.clock){const auto &v=e.record.value;char s[32];if(*v[Date]&&*v[Time])snprintf(s,sizeof(s),"UTC %.8s %.2s:%.2s",v[Date],v[Time],v[Time]+2);else strcpy(s,"UTC not set");setLabel(e.clock,s);}
  for(unsigned f=0;f<Count;++f){
    if(e.values[f])setLabel(e.values[f],*e.record.value[f]?e.record.value[f]:"--");
    if(e.controls[f]) {
      lv_obj_set_style_border_color(e.controls[f],lv_color_hex(e.errorField==f?Red:Border),0);
      lv_obj_set_style_border_width(e.controls[f],e.errorField==f?2:1,0);
    }
  }
  if(e.screen==Screen::Main){
    if(e.controls[Band]&&lv_dropdown_get_selected(e.controls[Band])!=optionIndex(Bands,e.record.value[Band]))lv_dropdown_set_selected(e.controls[Band],optionIndex(Bands,e.record.value[Band]));
    if(e.controls[Mode]&&lv_dropdown_get_selected(e.controls[Mode])!=optionIndex(Modes,e.record.value[Mode]))lv_dropdown_set_selected(e.controls[Mode],optionIndex(Modes,e.record.value[Mode]));
    if(e.more){const bool invalid=e.errorField==Date||e.errorField==Time||(e.errorField>=Station&&e.errorField<Count);
      lv_obj_set_style_border_color(e.more,lv_color_hex(invalid?Red:Border),0);
      lv_obj_set_style_border_width(e.more,invalid?2:1,0);
    }
    const bool phone=reportLength(e.record.value[Mode])==2;
    if(e.sentTitle)setLabel(e.sentTitle,phone?"RS SENT":"RST SENT");if(e.receivedTitle)setLabel(e.receivedTitle,phone?"RS RCVD":"RST RCVD");
    caption(e.paddle,e.capturing?(e.stopping?"RELEASE":"END PADDLE"):"PADDLE");caption(e.save,e.confirm?"CONFIRM QSO":"SAVE QSO");
  }
  if(e.screen==Screen::Main&&e.save) {
    if (*e.activeLog.id) lv_obj_clear_state(e.save,LV_STATE_DISABLED);
    else lv_obj_add_state(e.save,LV_STATE_DISABLED);
  }
  if(e.fileList && e.updateFiles) {
    e.updateFiles=false;
    restoreLogSelection(e);
  }
  if(e.screen==Screen::Record&&e.input){
    char text[RecordSize+Storage760::LogIdSize+32]{};size_t used=snprintf(text,sizeof(text),"%s  %u / %u\n",e.selected,e.total?e.index+1:0,e.total);
    if(!e.total && e.success && e.action==Action::Page)
      snprintf(text+used,sizeof(text)-used,"NO QSO IN LOG");
    else for(unsigned f=0;f<Count;++f){char field[ValueSize]{};if(!readField(e.detail,Field(f),field,sizeof(field)))continue;int n=snprintf(text+used,sizeof(text)-used,"%s: %s\n",Titles[f],field);if(n<0||size_t(n)>=sizeof(text)-used)break;used+=n;}
    setLabel(e.input,text);
  }
  if(e.footer){setLabel(e.footer,e.latest);lv_obj_set_style_text_color(e.footer,lv_color_hex(!strcmp(e.latest,"SD log unavailable")?Red:Muted),0);}
  if(e.status){setLabel(e.status,*e.result?e.result:"Ready");lv_obj_set_style_text_color(e.status,lv_color_hex(!*e.result?Green:e.failed||e.errorField!=NoField?Red:e.success?Green:Amber),0);}
}
void open(lv_event_t *ev) {
  if(editor)return;lv_mem_monitor_t memory{};lv_mem_monitor(&memory);
  if(memory.free_size<8000||memory.free_biggest_size<900){caption(lv_event_get_target(ev),"RAM GUI");return;}
  auto *e=new(std::nothrow) Editor{};if(!e)return;e->overlay=lv_obj_create(lv_layer_top());if(!e->overlay){delete e;return;}editor=e;
  Storage760::defaults(e->record);lv_obj_set_size(e->overlay,320,240);lv_obj_center(e->overlay);lv_obj_clear_flag(e->overlay,LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_pad_all(e->overlay,0,0);lv_obj_set_style_border_width(e->overlay,0,0);lv_obj_set_style_bg_color(e->overlay,lv_color_hex(Bg),0);
  draw(*e);refresh(*e);e->refresh=false;runIo(*e,Action::Latest);
}
} // namespace
void addButton(lv_obj_t *parent){
  // Keep the existing SD tab entry exactly as in beta.6.
  auto *b=button(parent,216,179,100,29,"QSO LOGGER",open,0,0x20364A);
  if(b){lv_obj_set_style_border_color(b,lv_color_hex(0x6C879D),0);lv_obj_set_style_text_color(lv_obj_get_child(b,0),lv_color_hex(0xF5FAFF),0);}
}
void poll(){
  if(!editor)return;auto &e=*editor;
  // Only the main GUI task accesses LVGL. During an SD job, do not read
  // worker-owned record/result fields. Show a fixed in-progress indication.
  static bool waiting=false;
  if(!e.done.load()){if(!waiting&&e.status){lv_label_set_text(e.status,"SD operation in progress");lv_obj_set_style_text_color(e.status,lv_color_hex(Amber),0);}waiting=true;return;}
  waiting=false;
  if(e.ioPending){
    e.ioPending=false;e.success=e.ioOk;e.failed=!e.ioOk&&!e.confirm;
    if(e.action==Action::Save && e.saveOk){e.confirm=false;e.errorField=NoField;e.record.value[Call][0]=0;e.record.value[Comment][0]=0;e.manualDate=e.manualTime=false;autoTime(e);}
    else if(!e.ioOk&&!e.confirm)e.errorField=translateError(e);
    e.saveOk=false;e.ioOk=false;e.refresh=true;
  }
  if(e.capturing){unsigned chars=takePaddle();while(chars){const char c=char(chars&255);auto *call=e.record.value[Call];const size_t n=strlen(call);if(((c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='/')&&n<20){call[n]=c;call[n+1]=0;e.confirm=false;e.errorField=NoField;e.refresh=true;}chars>>=8;}
    if(!paddleActive()){e.capturing=e.stopping=false;message(e,"CALL capture ended",true);} }
  if(e.pending&&!e.capturing){e.pending=false;if(e.next==Screen::Exit){lv_obj_del(e.overlay);editor=nullptr;delete &e;waiting=false;return;}
    e.screen=e.next;draw(e);
    if(e.screen==Screen::Record&&e.input)runIo(e,Action::Page);
    if(e.screen==Screen::Logs&&e.fileList){
      if(e.createPending){e.createPending=false;runIo(e,Action::NewLog);}
      else runIo(e,Action::List);
    }if(!e.done.load())return;}
  if(!e.confirm&& (e.screen==Screen::Main||e.screen==Screen::More) && millis()-e.lastClock>=1000){e.lastClock=millis();autoTime(e);e.refresh=true;}
  if(e.refresh){e.refresh=false;refresh(e);}
  if(e.closeUntil && ready(e)) {
    if(e.screen!=Screen::Logs) e.closeUntil=0;
    else if(int32_t(millis()-e.closeUntil)>=0){e.closeUntil=0;errorMessage(e,"SD worker busy. Close again");}
    else if(!SdWorker::busy()){runIo(e,Action::CloseLog);return;}
  }
  if((e.screen==Screen::Main||e.screen==Screen::Logs) && e.revision!=Storage760::logRevision() &&
     ready(e) && !SdWorker::busy()) runIo(e,Action::Latest);
}
} // namespace QsoLocal
