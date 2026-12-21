#pragma once

#include <lvgl.h>

void wifiStaLoadCredentials();
void wifiStaCreateSettings(lv_obj_t *parent);
void wifiStaCreateNet(lv_obj_t *parent, const char *title, const char *version);
void wifiStaLoop(bool textLogs);
uint32_t wifiStaTcpAddress();
lv_obj_t *createEditorKeyboard(lv_obj_t *parent, lv_obj_t *textarea, lv_keyboard_mode_t mode);
