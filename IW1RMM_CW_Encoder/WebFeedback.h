#pragma once

#include <cstddef>
#include <cstdint>

namespace WebControl {
struct FeedbackRing {
  static constexpr size_t Capacity = 128;
  static constexpr size_t Batch = 32;
  uint8_t events[Capacity];
  uint32_t next;
  uint32_t count;

  void push(uint8_t value) {
    events[next % Capacity] = value;
    ++next;
    if (count < Capacity) ++count;
  }

  size_t read(uint32_t &cursor, uint8_t (&out)[Batch], bool &gap) const {
    const uint32_t distance = next - cursor;
    gap = distance > count;
    if (gap) {
      cursor = next;
      return 0;
    }
    const size_t size = distance < Batch ? distance : Batch;
    for (size_t i = 0; i < size; ++i) out[i] = events[(cursor++) % Capacity];
    return size;
  }
};
}
