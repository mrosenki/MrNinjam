#pragma once

#include <algorithm>
#include <cmath>

namespace mrninjam::core {

// For consecutive, untrimmed clips the Vorbis lapping tail can already be
// fading to silence. Mixing it over the next onset produces a periodic dip.
// Instead correct only a small prediction error, leaving the timeline intact.
// Reject the entire stereo pair if either edge looks like a different take.
inline bool SmoothSessionJoin(float* next, int frames, int channels,
                              const float* previous, const float* last) {
  constexpr int span = 8;
  if (channels < 1 || channels > 2 || frames < span) return false;
  float correction[2]{};
  for (int ch = 0; ch < channels; ++ch) {
    const float before = last[ch] - previous[ch];
    const float after = next[channels + ch] - next[ch];
    const float scale = std::max(std::abs(before), std::abs(after));
    const float step = (before + after) * 0.5F;
    correction[ch] = step - (next[ch] - last[ch]);
    // Allow sub-sample codec error, but avoid extrapolating sharp transients.
    if (std::abs(before - after) > 0.5F * scale + 1.e-5F ||
        std::abs(correction[ch]) > std::min(0.02F, 0.75F * scale + 1.e-5F))
      return false;
  }
  for (int i = 0; i < span; ++i) {
    const float weight = static_cast<float>(span - i) / span;
    for (int ch = 0; ch < channels; ++ch)
      next[i * channels + ch] += correction[ch] * weight;
  }
  return true;
}

}  // namespace mrninjam::core
