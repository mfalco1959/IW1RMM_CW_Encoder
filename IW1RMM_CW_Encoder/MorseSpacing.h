#pragma once

// Farnsworth spacing for the CW keyer and Trainer.
namespace MorseSpacing {
struct Gaps { float character, word; };

inline Gaps farnsworth(unsigned effectiveWpm, float weight = 1.0f, unsigned characterWpm = 0) {
  const float slowDit = characterWpm
      ? (60000.0f / effectiveWpm - 31.0f * (1200.0f / characterWpm)) / 19.0f
      : 1200.0f / effectiveWpm;
  return {slowDit * 3.0f * weight, slowDit * 7.0f * weight};
}

inline Gaps weightedParisGaps(unsigned effectiveWpm, int ditMs, int dahMs,
                             int elementMs, float normalGapUnit) {
  // PARIS contains 10 dots, 4 dashes, 9 internal gaps and 19 external units.
  const int characterTime = 10 * ditMs + 4 * dahMs + 9 * elementMs;
  const float farnsworthUnit = (60000.0f / effectiveWpm - characterTime) / 19.0f;
  const float unit = farnsworthUnit > normalGapUnit ? farnsworthUnit : normalGapUnit;
  return {3.0f * unit, 7.0f * unit};
}
}
