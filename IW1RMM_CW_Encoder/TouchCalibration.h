#pragma once

#include <cstdint>

struct TouchBounds {
  int32_t xmin, xmax, ymin, ymax;
};

inline bool touchBoundsValid(const TouchBounds &b) {
  return b.xmin >= 0 && b.ymin >= 0 && b.xmax <= 4095 && b.ymax <= 4095 &&
         b.xmax - int64_t(b.xmin) > 2000 && b.ymax - int64_t(b.ymin) > 2000;
}

// I punti sono TL, TR, BR, BL e il mapping storico usa i limiti esclusivi W/H.
inline bool extrapolateTouch(const int (&x)[4], const int (&y)[4], int w, int h,
                             int margin, TouchBounds &result) {
  if (margin <= 0 || w <= 2LL * margin || h <= 2LL * margin) return false;
  for (int i = 0; i < 4; ++i) {
    if (x[i] < 0 || x[i] > 4095 || y[i] < 0 || y[i] > 4095) return false;
  }
  if (x[1] - x[0] <= 0 || x[2] - x[3] <= 0 || y[3] - y[0] <= 0 || y[2] - y[1] <= 0)
    return false;

  auto axis = [margin](int64_t nearSum, int64_t farSum, int size, int32_t &low, int32_t &high) {
    const int64_t den = 2 * (int64_t(size) - 2LL * margin);
    const int64_t extension = (farSum - nearSum) * margin;
    const int64_t a = nearSum * (den / 2) - extension;
    const int64_t b = farSum * (den / 2) + extension;
    if (a < 0 || b > 4095 * den) return false;
    low = (a + den / 2) / den;
    high = (b + den / 2) / den;
    return true;
  };

  TouchBounds candidate{};
  if (!axis(x[0] + x[3], x[1] + x[2], w, candidate.xmin, candidate.xmax) ||
      !axis(y[0] + y[1], y[2] + y[3], h, candidate.ymin, candidate.ymax) ||
      !touchBoundsValid(candidate))
    return false;
  result = candidate;
  return true;
}

// Calibrations saved before v7.8.0 hold the raw readings taken at the
// crosses, `margin` px inside the edges, as if they were the edges. Extend
// them to the true edges with the same mapping as extrapolateTouch().
inline bool extrapolateLegacyTouch(const TouchBounds &in, int w, int h, int margin,
                                   TouchBounds &result) {
  if (margin <= 0 || w <= 2LL * margin || h <= 2LL * margin) return false;
  auto axis = [margin](int32_t low, int32_t high, int size, int32_t &outLow, int32_t &outHigh) {
    const int64_t den = int64_t(size) - 2LL * margin;
    const int64_t ext = ((int64_t(high) - low) * margin + den / 2) / den;
    outLow = int32_t(low - ext);
    outHigh = int32_t(high + ext);
  };
  TouchBounds candidate{};
  axis(in.xmin, in.xmax, w, candidate.xmin, candidate.xmax);
  axis(in.ymin, in.ymax, h, candidate.ymin, candidate.ymax);
  if (!touchBoundsValid(candidate)) return false;
  result = candidate;
  return true;
}
