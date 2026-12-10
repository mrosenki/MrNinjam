#include "mrninjam/ui/visage/peak_meter_ballistics.h"

#include <cmath>
#include <iostream>
#include <limits>

namespace {

bool NearlyEqual(float left, float right, float tolerance = 0.00001f) {
  return std::abs(left - right) <= tolerance;
}

}  // namespace

int main() {
  using mrninjam::ui::mixer::PeakMeterBallistics;

  PeakMeterBallistics peak{0.6f};
  peak.Push(0.2f);
  if (!NearlyEqual(peak.level(), 0.6f)) {
    std::cerr << "A lower runtime sample reduced the displayed peak\n";
    return 1;
  }

  peak.Push(1.4f);
  peak.Push(std::numeric_limits<float>::quiet_NaN());
  if (!NearlyEqual(peak.level(), 1.4f) || !NearlyEqual(peak.maximum(), 1.4f)) {
    std::cerr << "Over-range peak was lost or invalid input was accepted\n";
    return 2;
  }

  peak.Advance(2.0f);
  if (peak.marker() >= 1.0f || !NearlyEqual(peak.maximum(), 1.4f)) {
    std::cerr << "Over-range maximum did not stay latched as the marker fell\n";
    return 12;
  }

  PeakMeterBallistics regular{1.0f};
  for (int frame = 0; frame < 5; ++frame)
    regular.Advance(0.016f);
  PeakMeterBallistics sparse{1.0f};
  sparse.Advance(0.080f);
  if (!NearlyEqual(regular.level(), sparse.level())) {
    std::cerr << "Decay changed with UI update cadence\n";
    return 3;
  }

  PeakMeterBallistics bursty;
  bursty.Push(0.3f);
  bursty.Push(0.8f);
  bursty.Push(0.5f);
  if (!NearlyEqual(bursty.level(), 0.8f)) {
    std::cerr << "Bursty samples did not preserve the highest peak\n";
    return 4;
  }

  const float before_invalid_time = bursty.level();
  bursty.Advance(-1.0f);
  bursty.Advance(std::numeric_limits<float>::infinity());
  if (!NearlyEqual(bursty.level(), before_invalid_time)) {
    std::cerr << "Invalid elapsed time changed the meter\n";
    return 5;
  }

  bursty.Advance(0.080f);
  if (!NearlyEqual(bursty.maximum(), 0.8f)) {
    std::cerr << "Peak hold decayed with the live meter\n";
    return 6;
  }

  bursty.Advance(0.42f);
  if (!NearlyEqual(bursty.marker(), 0.8f)) {
    std::cerr << "Peak marker did not hold for the first half second\n";
    return 9;
  }

  bursty.Advance(1.0f);
  const float expected_marker = 0.8f * std::pow(10.0f, -12.0f / 20.0f);
  if (!NearlyEqual(bursty.marker(), expected_marker) ||
      !NearlyEqual(bursty.maximum(), 0.8f)) {
    std::cerr << "Peak marker did not decay independently of the maximum readout\n";
    return 10;
  }

  PeakMeterBallistics combined{0.8f};
  combined.Advance(1.5f);
  if (!NearlyEqual(combined.marker(), bursty.marker())) {
    std::cerr << "Peak marker release changed with UI update cadence\n";
    return 11;
  }

  const float decayed_level = bursty.level();
  bursty.ResetPeak();
  if (!NearlyEqual(bursty.maximum(), 0.0f) ||
      !NearlyEqual(bursty.marker(), decayed_level) || !NearlyEqual(bursty.level(), decayed_level)) {
    std::cerr << "Resetting peak hold changed the live meter\n";
    return 7;
  }

  bursty.Push(0.4f);
  if (!NearlyEqual(bursty.maximum(), 0.4f)) {
    std::cerr << "Peak hold did not resume after reset\n";
    return 8;
  }

  return 0;
}
