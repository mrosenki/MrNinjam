#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>

#if defined(_WIN32)
#include "mrninjam/platform/windows_upstream_compat.h"
#endif
#include "mrninjam/core/njclient_extended.h"

namespace {

constexpr int kSampleRate = 48000;
constexpr int kPacketFrames = 128;
constexpr int kPacketCount = 10;
constexpr int kTotalFrames = kPacketFrames * kPacketCount;
constexpr int kOutputChannels = 6;

float SampleValue(int channel, int side, int frame) {
  return static_cast<float>(1 + channel * 1024 + side * 512 + frame) / 8192.0F;
}

bool Close(float actual, float expected) {
  return std::fabs(actual - expected) <= 1.0e-6F;
}

bool RunContinuityTest(MrNinjamNJClient::RealtimePacketModeForTesting mode,
                       const char* label) {
  MrNinjamNJClient client;
  client.SetRealtimeWorkerPausedForTesting(true);
  if (!client.PrepareAudio(512U)) return false;
  client.SetRealtimeAudioEnabledForTesting();
  client.config_mastervolume = 1.0F;
  client.config_masterpan = 0.0F;
  client.config_mastermute = false;
  client.config_metronome = 0.0F;
  client.config_metronome_mute = true;

  std::array<std::array<float, 512>, kOutputChannels> output{};
  std::array<float*, kOutputChannels> output_pointers{};
  for (int channel = 0; channel < kOutputChannels; ++channel)
    output_pointers[static_cast<std::size_t>(channel)] =
        output[static_cast<std::size_t>(channel)].data();

  client.AudioProc(nullptr, 0, output_pointers.data(), kOutputChannels,
      1, kSampleRate, false, true, false, 0.0);
  int normal_start = 0;
  client.GetPosition(&normal_start, nullptr);
  const std::int64_t timeline_start =
      mode == MrNinjamNJClient::RealtimePacketModeForTesting::kVoice
          ? 0 : normal_start;

  for (int packet_index = 0; packet_index < kPacketCount; ++packet_index) {
    std::array<float, kPacketFrames> left{};
    std::array<float, kPacketFrames> right{};
    const int first_frame = packet_index * kPacketFrames;
    for (int remote_channel = 0; remote_channel < 3; ++remote_channel) {
      for (int frame = 0; frame < kPacketFrames; ++frame) {
        left[static_cast<std::size_t>(frame)] =
            SampleValue(remote_channel, 0, first_frame + frame);
        right[static_cast<std::size_t>(frame)] =
            SampleValue(remote_channel, 1, first_frame + frame);
      }
      if (!client.PushRemotePacketForTesting(mode, 0, remote_channel,
              timeline_start + first_frame, kPacketFrames, 2,
              remote_channel * 2, remote_channel == 1 ? 0.5F : 1.0F,
              remote_channel == 1 ? 0.5F : 0.0F, remote_channel == 2,
              left.data(), right.data())) {
        std::cerr << label << " failed to enqueue packet=" << packet_index
                  << " channel=" << remote_channel << '\n';
        return false;
      }
    }
  }

  constexpr std::array<int, 6> block_sizes = {1, 64, 127, 128, 257, 512};
  int cursor = 0;
  int block_index = 0;
  while (cursor < kTotalFrames) {
    const int frames = block_sizes[static_cast<std::size_t>(block_index) % block_sizes.size()];
    const double position = static_cast<double>(normal_start + cursor) / kSampleRate;
    client.AudioProc(nullptr, 0, output_pointers.data(), kOutputChannels,
        frames, kSampleRate, false, true, false, position);
    for (int frame = 0; frame < frames; ++frame) {
      const int source_frame = cursor + frame;
      const bool present = source_frame < kTotalFrames;
      const float expected_left_0 = present ? SampleValue(0, 0, source_frame) : 0.0F;
      const float expected_right_0 = present ? SampleValue(0, 1, source_frame) : 0.0F;
      const float expected_left_1 = present
          ? SampleValue(1, 0, source_frame) * 0.25F : 0.0F;
      const float expected_right_1 = present
          ? SampleValue(1, 1, source_frame) * 0.5F : 0.0F;
      if (!Close(output[0][static_cast<std::size_t>(frame)], expected_left_0) ||
          !Close(output[1][static_cast<std::size_t>(frame)], expected_right_0) ||
          !Close(output[2][static_cast<std::size_t>(frame)], expected_left_1) ||
          !Close(output[3][static_cast<std::size_t>(frame)], expected_right_1) ||
          !Close(output[4][static_cast<std::size_t>(frame)], 0.0F) ||
          !Close(output[5][static_cast<std::size_t>(frame)], 0.0F)) {
        std::cerr << label << " discontinuity block=" << block_index
                  << " frame=" << frame << " source=" << source_frame
                  << " actual=" << output[0][static_cast<std::size_t>(frame)]
                  << " expected=" << expected_left_0 << '\n';
        return false;
      }
    }
    cursor += frames;
    ++block_index;
  }
  return true;
}

bool RunSessionSeekTest() {
  using Mode = MrNinjamNJClient::RealtimePacketModeForTesting;
  MrNinjamNJClient client;
  client.SetRealtimeWorkerPausedForTesting(true);
  if (!client.PrepareAudio(128U)) return false;
  client.SetRealtimeAudioEnabledForTesting();
  client.config_mastervolume = 1.0F;
  client.config_metronome = 0.0F;
  client.config_metronome_mute = true;
  std::array<float, kPacketFrames> left{};
  std::array<float, kPacketFrames> right{};
  for (int frame = 0; frame < kPacketFrames; ++frame) {
    left[static_cast<std::size_t>(frame)] = SampleValue(0, 0, frame);
    right[static_cast<std::size_t>(frame)] = SampleValue(0, 1, frame);
  }
  std::array<float, 128> output_left{};
  std::array<float, 128> output_right{};
  float* output[] = {output_left.data(), output_right.data()};
  client.AudioProc(nullptr, 0, output, 2, 1, kSampleRate, false, true, false, 0.0);
  if (!client.PushRemotePacketForTesting(Mode::kSession, 0, 0, 1,
          kPacketFrames, 2, 0, 1.0F, 0.0F, false, left.data(), right.data()))
    return false;
  client.AudioProc(nullptr, 0, output, 2, 64, kSampleRate, false, true, false,
      1.0 / kSampleRate);
  for (int frame = 0; frame < 64; ++frame)
    if (!Close(output_left[static_cast<std::size_t>(frame)], SampleValue(0, 0, frame)))
      return false;

  constexpr std::int64_t seek_sample = 480000;
  client.AudioProc(nullptr, 0, output, 2, 64, kSampleRate, false, true, true,
      static_cast<double>(seek_sample) / kSampleRate);
  for (int frame = 0; frame < 64; ++frame)
    if (!Close(output_left[static_cast<std::size_t>(frame)], 0.0F)) return false;
  if (client.GetRealtimeStatistics().stale_session_packets == 0U) return false;

  if (!client.PushRemotePacketForTesting(Mode::kSession, 0, 0, seek_sample + 64,
          kPacketFrames, 2, 0, 1.0F, 0.0F, false, left.data(), right.data()))
    return false;
  client.AudioProc(nullptr, 0, output, 2, 64, kSampleRate, false, true, false,
      static_cast<double>(seek_sample + 64) / kSampleRate);
  for (int frame = 0; frame < 64; ++frame)
    if (!Close(output_left[static_cast<std::size_t>(frame)], SampleValue(0, 0, frame)))
      return false;
  return true;
}

bool RunMetronomeRoutingTest() {
  MrNinjamNJClient client;
  client.SetRealtimeWorkerPausedForTesting(true);
  if (!client.PrepareAudio(128)) return false;
  client.SetRealtimeAudioEnabledForTesting();
  client.config_metronome = 0.5F;
  client.config_metronome_mute = false;
  client.config_metronome_pan = 1.0F;
  client.SetMetronomeChannel(2);
  std::array<std::array<float, 128>, 4> output{};
  float* pointers[] = {output[0].data(), output[1].data(), output[2].data(), output[3].data()};
  client.AudioProc(nullptr, 0, pointers, 4, 128, kSampleRate);
  const auto peaks = client.ConsumeMetronomePeaks();
  float actual_peak = 0;
  for (float sample : output[3]) actual_peak = std::max(actual_peak, std::fabs(sample));
  const auto silent = [](const auto& channel) {
    return std::all_of(channel.begin(), channel.end(), [](float sample) { return sample == 0.0F; });
  };
  if (!silent(output[0]) || !silent(output[1]) || !silent(output[2]) ||
      actual_peak <= 0 || peaks[0] != 0 || !Close(peaks[1], actual_peak)) {
    std::cerr << "Click output 3/4 or click peak did not follow pan\n";
    return false;
  }
  if (client.ConsumeMetronomePeaks() != std::array<float, 2>{}) return false;

  client.SetMetronomeChannel(1024 | 2);
  client.AudioProc(nullptr, 0, pointers, 4, 128, kSampleRate);
  if (silent(output[2]) || !silent(output[3]) || client.ConsumeMetronomePeaks()[0] <= 0) {
    std::cerr << "Click did not reach the selected mono output\n";
    return false;
  }
  client.config_metronome_mute = true;
  client.AudioProc(nullptr, 0, pointers, 4, 128, kSampleRate);
  if (!silent(output[2]) || client.ConsumeMetronomePeaks() != std::array<float, 2>{}) {
    std::cerr << "Muted click continued to reach the output or meter\n";
    return false;
  }
  return true;
}

}  // namespace

int main() {
  using Mode = MrNinjamNJClient::RealtimePacketModeForTesting;
  if (!RunContinuityTest(Mode::kNormal, "normal") ||
      !RunContinuityTest(Mode::kVoice, "voice") ||
      !RunContinuityTest(Mode::kSession, "session") ||
      !RunSessionSeekTest() || !RunMetronomeRoutingTest())
    return 1;
  std::cout << "remote packet continuity passed\n";
  return 0;
}
