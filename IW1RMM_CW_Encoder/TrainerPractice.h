#pragma once

#include <cstddef>
#include <cstdint>

namespace TrainerPractice {
enum class Tolerance : uint8_t { Relaxed, Normal, Strict };
enum class Mark : uint8_t { Bounce, Dot, Dash, Invalid };

constexpr unsigned characterGap(unsigned dit, Tolerance profile) {
  return profile == Tolerance::Relaxed ? dit * 2 :
         profile == Tolerance::Strict ? dit * 14 / 5 : dit * 5 / 2;
}

constexpr unsigned wordGap(unsigned dit, Tolerance profile) {
  return profile == Tolerance::Relaxed ? dit * 5 :
         profile == Tolerance::Strict ? dit * 13 / 2 : dit * 6;
}

constexpr Mark classify(unsigned markMs, unsigned dit, Tolerance profile) {
  if (markMs < dit / 4) return Mark::Bounce;
  if (profile == Tolerance::Strict) {
    if (markMs >= dit / 2 && markMs <= dit * 3 / 2) return Mark::Dot;
    if (markMs >= dit * 5 / 2 && markMs <= dit * 4) return Mark::Dash;
    return Mark::Invalid;
  }
  if (markMs > dit * (profile == Tolerance::Relaxed ? 7 : 5)) return Mark::Invalid;
  const unsigned split = profile == Tolerance::Relaxed ? dit * 9 / 4 : dit * 2;
  return markMs < split ? Mark::Dot : Mark::Dash;
}

struct Errors {
  uint8_t wrong = 0, missing = 0, added = 0;
  constexpr unsigned distance() const { return unsigned(wrong) + missing + added; }
};

constexpr bool better(const Errors &a, const Errors &b) {
  if (a.distance() != b.distance()) return a.distance() < b.distance();
  return a.wrong > b.wrong; // Prefer substitution over two equally costly gap alignments.
}

template <size_t Capacity>
constexpr Errors compare(const char (&target)[Capacity], const char (&copy)[Capacity]) {
  static_assert(Capacity <= 128, "Edit counters must fit in uint8_t");
  Errors row[Capacity]{};
  size_t width = 0;
  while (width + 1 < Capacity && copy[width]) {
    ++width;
    row[width].added = width;
  }
  for (size_t i = 0; i + 1 < Capacity && target[i]; ++i) {
    Errors diagonal = row[0];
    ++row[0].missing;
    for (size_t j = 1; j <= width; ++j) {
      auto above = row[j];
      Errors replacement = diagonal;
      if (target[i] != copy[j - 1]) ++replacement.wrong;
      Errors deletion = above;
      ++deletion.missing;
      Errors insertion = row[j - 1];
      ++insertion.added;
      row[j] = better(deletion, replacement) ? deletion : replacement;
      if (better(insertion, row[j])) row[j] = insertion;
      diagonal = above;
    }
  }
  return row[width];
}

constexpr unsigned percentage(unsigned target, unsigned distance) {
  return distance >= target ? 0 : (100 * (target - distance) + target / 2) / target;
}
}
