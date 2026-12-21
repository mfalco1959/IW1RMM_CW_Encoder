#pragma once

namespace SdWorker {
enum class Slot { Ready, Busy, NoMemory };
Slot reserve();
void dispatch(void (*job)(void *), void *argument);
void cancel();
bool busy();
bool started();
}
