#pragma once

#include <algorithm>
#include <cmath>

namespace mrninjam::ui::mixer {

// Keeps meter rendering independent of host/runtime snapshot cadence. New
// samples can only raise the displayed peak; elapsed UI time owns the decay.
class PeakMeterBallistics {
public:
  explicit PeakMeterBallistics(float initial_level = 0.0f) {
    Push(initial_level);
  }

  void Push(float peak) {
    if (!std::isfinite(peak))
      return;
    const float sample = std::clamp(peak, 0.0f, 1.0f);
    level_ = std::max(level_, sample);
    held_ = std::max(held_, sample);
  }

  void Advance(float seconds) {
    if (!std::isfinite(seconds) || seconds <= 0.0f)
      return;
    level_ *= std::pow(kDecayPerReferenceInterval,
                       seconds / kReferenceIntervalSeconds);
  }

  [[nodiscard]] float level() const { return level_; }
  [[nodiscard]] float held() const { return held_; }
  void ResetHold() { held_ = 0.0f; }

private:
  static constexpr float kDecayPerReferenceInterval = 0.72f;
  static constexpr float kReferenceIntervalSeconds = 0.080f;
  float level_ = 0.0f;
  float held_ = 0.0f;
};

}  // namespace mrninjam::ui::mixer
