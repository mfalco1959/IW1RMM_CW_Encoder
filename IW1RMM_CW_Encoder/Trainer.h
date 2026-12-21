#pragma once
#include <lvgl.h>
#include <cstddef>
#include <cstdint>
#include "TrainerPractice.h"

namespace Trainer {
enum class Phase : uint8_t { Off, Ready, Running, Paused, Stopping, Closing };
void addButton(lv_obj_t *parent);
void poll();
Phase phase();
bool active();
void activate();
void closed();
void stop();
void stopped();
void serialDrained();
bool serialIsDrained();
bool listening();
bool captureEnabled();
bool resetInput();
bool straight();
unsigned ditMs();
unsigned characterGapMs();
unsigned wordGapMs();
unsigned playbackGapMs(bool word);
TrainerPractice::Mark classifyStraight(unsigned ms);
char queued();
void consumed();
void decoded(char c);
void straightTiming(unsigned mark, unsigned gap, bool dash);

// Access to the existing keyer and SD ownership in the sketch.
bool acquireKey();
unsigned textCount();
const char *textName(unsigned index);
int openText(unsigned index);
int readText(int fd, char *out, size_t capacity);
void closeText(int fd);
}
