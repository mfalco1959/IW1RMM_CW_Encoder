#include "SdWorker.h"
#include <Arduino.h>
#include <atomic>
#include <new>

namespace SdWorker {
namespace {
struct Worker {
  TaskHandle_t task = nullptr;
  void (*job)(void *) = nullptr;
  void *argument = nullptr;
};
std::atomic<Worker *> worker{nullptr};
std::atomic<bool> reserved{false};

void run(void *arg) {
  auto &self = *static_cast<Worker *>(arg);
  while (true) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    self.job(self.argument);
    reserved.store(false);
  }
}
}

Slot reserve() {
  if (reserved.exchange(true)) return Slot::Busy;
  if (!worker.load()) {
    auto *created = new (std::nothrow) Worker{};
    if (!created || xTaskCreatePinnedToCore(run, "CW-SD", 6144, created, 1, &created->task, 1) != pdPASS) {
      delete created;
      cancel();
      return Slot::NoMemory;
    }
    worker.store(created);
  }
  return Slot::Ready;
}

void dispatch(void (*job)(void *), void *argument) {
  auto &self = *worker.load();
  self.job = job;
  self.argument = argument;
  xTaskNotifyGive(self.task);
}

void cancel() { reserved.store(false); }
bool busy() { return reserved.load(); }
bool started() { return worker.load() != nullptr; }
}
