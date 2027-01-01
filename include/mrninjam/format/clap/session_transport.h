#pragma once

#include "mrninjam/core/ninjam_bridge.h"
#include <algorithm>
#include <cmath>

namespace mrninjam::format::clap {

class SessionTransport {
 public:
  void Advance(core::HostTransportState& host, double duration, double rate) {
    const double start = host.loop_start_seconds;
    const double end = host.loop_end_seconds;
    const auto same_frame = [rate](double a, double b) {
      return std::abs(a - b) * rate < 0.5;
    };
    const bool looping = host.playing && start >= 0 && end > start;
    // Bitwig can report the exclusive endpoint for the first block of
    // the next pass. Only alias it when we just played up to that boundary.
    const bool wrap = looping && ended_at_boundary_ &&
        same_frame(start, previous_start_) && same_frame(end, previous_end_) &&
        (same_frame(host.position_seconds, end) || same_frame(host.position_seconds, start));
    if (wrap) host.position_seconds = start;
    // A split block already rendered the beginning of the next pass.
    // Accept its unwrapped continuation only for that exact next sample.
    if (looping && crossed_boundary_ && same_frame(start, previous_start_) &&
        same_frame(end, previous_end_) && same_frame(host.position_seconds, expected_ + end - start))
      host.position_seconds = expected_;
    host.seeked = wrap || (playing_ && host.playing &&
        std::abs(host.position_seconds - expected_) > std::max(0.05, duration * 2));

    playing_ = host.playing;
    previous_start_ = start;
    previous_end_ = end;
    expected_ = host.position_seconds + duration;
    const bool inside = looping && host.position_seconds >= start && host.position_seconds < end;
    ended_at_boundary_ = inside && same_frame(expected_, end);
    crossed_boundary_ = inside && expected_ > end && !ended_at_boundary_;
    if (inside && expected_ > end) expected_ -= end - start;
  }

 private:
  bool crossed_boundary_ = false;
  bool playing_ = false, ended_at_boundary_ = false;
  double previous_start_ = -1, previous_end_ = -1, expected_ = 0;
};

}  // namespace mrninjam::format::clap
