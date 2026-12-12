#pragma once

#include <algorithm>
#include <cmath>

namespace mrninjam::core {

// Attenuation in tenths of a dB, with a separate mute detent.
inline constexpr int kLiveSendMute = -601;
inline constexpr int kLiveSendFloor = -600;

// Reserve a band outside ordinary legacy volume values. Zero stays unity
// and a legacy client can continue to ignore the channel-volume metadata.
inline constexpr int kLiveSendWireBase = -32000;

inline int EffectiveLiveSendAttenuation(int channel, int group) {
  return channel == kLiveSendMute || group == kLiveSendMute
      ? kLiveSendMute : std::max(kLiveSendFloor, channel + group);
}

inline short EncodeLiveSendAttenuation(int attenuation) {
  return attenuation == 0 ? 0 : static_cast<short>(kLiveSendWireBase + attenuation);
}

inline int DecodeLiveSendAttenuation(short metadata) {
  const int attenuation = metadata - kLiveSendWireBase;
  return attenuation >= kLiveSendMute && attenuation < 0 ? attenuation : 0;
}

inline float LiveSendGain(int attenuation) {
  return attenuation == kLiveSendMute
      ? 0.0f : std::pow(10.0f, static_cast<float>(attenuation) / 200.0f);
}

}  // namespace mrninjam::core
