#include <array>
#include <cmath>
#include "../core/session_join.h"
#include <iostream>

#if defined(_WIN32)
#include "mrninjam/platform/windows_upstream_compat.h"
#endif
// The pinned client defines its timeline class only in this translation unit.
// Test the patched implementation without exporting private types in the plugin.
#include <ninjam/njclient.cpp>

// Simulate the small phase error across independently encoded 400 Hz clips.
// Measure a full cycle so the assertion is independent of initial phase.
static bool CheckToneJoin() {
  constexpr int cycle = 120;
  const auto tone = [](double frame) {
    return static_cast<float>(0.31 * std::sin(frame * 6.283185307179586 / cycle));
  };
  float previous[]{tone(-2), tone(-2)};
  float last[]{tone(-1), tone(-1)};
  std::array<float, cycle * 2> samples{};
  for (int i = 0; i < cycle; ++i)
    samples[2 * i] = samples[2 * i + 1] = tone(i + 0.55);
  const auto original = samples;
  if (!mrninjam::core::SmoothSessionJoin(samples.data(), cycle, 2, previous, last))
    return false;
  double before = 0, after = 0;
  for (int i = 0; i < cycle; ++i) {
    if (samples[2 * i] != samples[2 * i + 1]) return false;
    if (i >= 8 && samples[2 * i] != original[2 * i]) return false;
    before += original[2 * i] * original[2 * i];
    after += samples[2 * i] * samples[2 * i];
  }
  if (std::abs(10 * std::log10(after / before)) > 0.01 ||
      std::abs(samples[0] - tone(0)) > 0.0001F) return false;

  // A jump in only the right channel must preserve both for the normal fade.
  samples = original;
  for (int i = 1; i < cycle * 2; i += 2) samples[i] += 0.4F;
  const auto punch = samples;
  return !mrninjam::core::SmoothSessionJoin(samples.data(), cycle, 2, previous, last) &&
      samples == punch &&
      !mrninjam::core::SmoothSessionJoin(samples.data(), 1, 2, previous, last);
}

int main() {
  // Disconnect can clear the queue before the encoder consumes a stop.
  {
    BufferQueue pending;
    float sample = 0.5f;
    pending.AddBlock(1, 0., &sample, 1);
    pending.AddBlock(0, 0., nullptr, 0);
    pending.AddBlock(0, -1., nullptr, -1);
    pending.Clear();
    if (pending.m_samplequeue.GetSize() != 0) return 1;
    pending.AddBlock(0, -1., nullptr, -1);
  }
  if (!CheckToneJoin()) {
    std::cerr << "Session tone join or punch fallback failed\n";
    return 1;
  }
  RemoteUser_Channel channel;
  constexpr double rate = 48000.0;
  const auto insert = [&](unsigned char id, int start, int end) {
    unsigned char guid[16]{id};
    channel.AddSessionInfo(guid, start / rate, (end - start) / rate);
  };
  const auto check = [&](int frame, int id, int source, int end) {
    unsigned char guid[16]{};
    double offset = 0.0, remaining = 0.0;
    if (channel.GetSessionInfo(frame / rate, guid, &offset, &remaining, 0.25 / rate) &&
        guid[0] == id && std::llround(offset * rate) == source &&
        std::llround(remaining * rate) == end - frame) return true;
    std::cerr << "Wrong Session Mode clip or offset at frame " << frame << '\n';
    return false;
  };

  insert(1, 0, 96000);
  insert(2, 96000, 192000);
  insert(3, 0, 18944);
  if (!check(18943, 3, 18943, 18944) || !check(18944, 1, 18944, 96000)) return 1;
  // Split an already trimmed clip, then punch across both edits.
  insert(4, 22001, 62003);
  if (!check(22000, 1, 22000, 22001) || !check(22001, 4, 0, 62003) ||
      !check(62003, 1, 62003, 96000)) return 1;
  insert(5, 33007, 95999);
  if (!check(33006, 4, 11005, 33007) || !check(95999, 1, 95999, 96000) ||
      !check(96000, 2, 0, 192000)) return 1;
  insert(6, 80001, 120003);
  if (!check(80000, 5, 46993, 80001) || !check(120002, 6, 40001, 120003) ||
      !check(120003, 2, 24003, 192000)) return 1;
  return 0;
}
