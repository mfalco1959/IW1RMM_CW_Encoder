#pragma once
#include <lvgl.h>
#include <cstddef>
const char *clockRtcStatus();
namespace ClockSettings {
void load();
int offset();
bool setOffsetText(const char *text);
const char *setUtc(const char *text);
void createButton(lv_obj_t *parent);
void formatDisplay(char *out, size_t size);
void refresh();
}
