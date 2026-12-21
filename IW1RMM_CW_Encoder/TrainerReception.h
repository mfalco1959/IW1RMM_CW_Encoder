#pragma once

#include "TrainerPractice.h"
#include <cstddef>
#include <cstdint>

namespace TrainerReception {
constexpr unsigned Capacity = 56;
constexpr unsigned MaxColumns = 2 * (Capacity - 1);
constexpr char Symbols[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.,?/=@<> ";
constexpr char Gap = '_';

struct Alignment {
  char target[MaxColumns]{}, copy[MaxColumns]{};
  uint8_t size = 0, expected = 0;
  TrainerPractice::Errors errors{};
};

inline unsigned normalize(const char *source, char (&out)[Capacity]) {
  unsigned n = 0;
  for (; *source && n < Capacity - 1; ++source) {
    unsigned char c = *source;
    if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
    if (c == '\t' || c == '\r' || c == '\n') c = ' ';
    if (c == ' ' && (!n || out[n - 1] == ' ')) continue;
    out[n++] = char(c);
  }
  if (n && out[n - 1] == ' ') --n;
  out[n] = 0;
  return n;
}

inline void align(const char *expected, const char *answer, Alignment &out) {
  char target[Capacity], copy[Capacity];
  const unsigned height = normalize(expected, target);
  const unsigned width = normalize(answer, copy);
  enum Move : uint8_t { Diagonal, Omit, Add };
  // Two bits per cell give a bounded traceback, with the same tie-break as PADDLE.
  uint8_t path[(Capacity * Capacity + 3) / 4]{};
  TrainerPractice::Errors row[Capacity]{};
  for (unsigned j = 1; j <= width; ++j) row[j].added = j;
  for (unsigned i = 1; i <= height; ++i) {
    auto diagonal = row[0];
    ++row[0].missing;
    for (unsigned j = 1; j <= width; ++j) {
      const auto above = row[j];
      if (target[i - 1] != copy[j - 1]) ++diagonal.wrong;
      auto omission = above;
      auto addition = row[j - 1];
      ++omission.missing;
      ++addition.added;
      Move move = Diagonal;
      auto best = diagonal;
      if (TrainerPractice::better(omission, best)) { best = omission; move = Omit; }
      if (TrainerPractice::better(addition, best)) { best = addition; move = Add; }
      row[j] = best;
      diagonal = above;
      const unsigned cell = i * Capacity + j;
      path[cell / 4] |= unsigned(move) << (2 * (cell % 4));
    }
  }
  out.errors = row[width];
  out.expected = height;
  unsigned n = 0, i = height, j = width;
  while (i || j) {
    const unsigned cell = i * Capacity + j;
    const unsigned move = !i ? Add : !j ? Omit : (path[cell / 4] >> (2 * (cell % 4))) & 3;
    out.target[n] = move == Add ? Gap : target[--i];
    out.copy[n] = move == Omit ? Gap : copy[--j];
    ++n;
  }
  for (unsigned k = 0; k < n / 2; ++k) {
    const unsigned other = n - k - 1;
    const char t = out.target[k], c = out.copy[k];
    out.target[k] = out.target[other];
    out.copy[k] = out.copy[other];
    out.target[other] = t;
    out.copy[other] = c;
  }
  out.size = n;
}

struct Totals {
  uint32_t checked = 0, exact = 0, expected = 0, replaced = 0, omitted = 0, added = 0;
  void add(const Alignment &a) {
    ++checked;
    exact += a.expected && !a.errors.distance();
    expected += a.expected;
    replaced += a.errors.wrong;
    omitted += a.errors.missing;
    added += a.errors.added;
  }
  unsigned accuracy() const {
    const uint64_t distance = uint64_t(replaced) + omitted + added;
    return distance >= expected ? 0 : (100 * (expected - distance) + expected / 2) / expected;
  }
};

struct Statistics {
  Totals overall, first, repeat;
  uint32_t completed = 0, revealed = 0;
  uint16_t errors[sizeof(Symbols) - 1]{};
  void collect(const Alignment &a) {
    overall.add(a);
    for (unsigned i = 0; i < a.size; ++i) {
      if (a.target[i] == a.copy[i]) continue;
      const char symbol = a.target[i] == Gap ? a.copy[i] : a.target[i];
      for (unsigned k = 0; k < sizeof(errors) / sizeof(*errors); ++k) {
        if (Symbols[k] == symbol && errors[k] != UINT16_MAX) { ++errors[k]; break; }
      }
    }
  }
};

struct Attempt {
  bool repeated = false, revealed = false, complete = false, firstCounted = false, repeatCounted = false;

  void check(const Alignment &answer, Statistics &stats) {
    if (!complete) {
      complete = true;
      ++stats.completed;
      if (revealed) ++stats.revealed;
      else stats.collect(answer);
    }
    if (revealed) return;
    bool &counted = repeated ? repeatCounted : firstCounted;
    if (!counted) {
      (repeated ? stats.repeat : stats.first).add(answer);
      counted = true;
    }
  }
};
}
