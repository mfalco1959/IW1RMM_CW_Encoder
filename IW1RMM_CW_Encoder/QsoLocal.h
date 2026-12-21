#pragma once
#include <lvgl.h>

namespace QsoLocal {
void addButton(lv_obj_t *parent);
void poll();
bool startPaddle();
void stopPaddle();
bool paddleActive();
unsigned takePaddle();
}
