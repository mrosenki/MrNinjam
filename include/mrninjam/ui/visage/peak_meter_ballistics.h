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
    const float sample = std::max(peak, 0.0f);
    level_ = std::max(level_, sample);
    maximum_ = std::max(maximum_, sample);
    if (sample > 0.0f && sample >= marker_) {
      marker_ = sample;
      hold_remaining_ = kMarkerHoldSeconds;
    }
  }

  void Advance(float seconds) {
    if (!std::isfinite(seconds) || seconds <= 0.0f)
      return;
    level_ *= std::pow(kDecayPerReferenceInterval,
                       seconds / kReferenceIntervalSeconds);
    const float release_time = std::max(0.0f, seconds - hold_remaining_);
    hold_remaining_ = std::max(0.0f, hold_remaining_ - seconds);
    if (marker_ > 0.0f && release_time > 0.0f)
      marker_ *= std::pow(10.0f, -kMarkerReleaseDbPerSecond * release_time / 20.0f);
  }

  [[nodiscard]] float level() const { return level_; }
  [[nodiscard]] float marker() const { return std::max(marker_, level_); }
  [[nodiscard]] float maximum() const { return maximum_; }
  void ResetPeak() {
    maximum_ = 0.0f;
    marker_ = 0.0f;
    hold_remaining_ = 0.0f;
  }

private:
  static constexpr float kDecayPerReferenceInterval = 0.72f;
  static constexpr float kReferenceIntervalSeconds = 0.080f;
  float level_ = 0.0f;
  static constexpr float kMarkerHoldSeconds = 1.0f;
  static constexpr float kMarkerReleaseDbPerSecond = 24.0f;
  float marker_ = 0.0f;
  float hold_remaining_ = 0.0f;
  float maximum_ = 0.0f;
};

}  // namespace mrninjam::ui::mixer
