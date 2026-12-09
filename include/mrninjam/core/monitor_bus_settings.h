#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace mrninjam::core {

struct MonitorBusSettings {
  enum Bus : std::size_t { Local, Remote, Click, Count };

  std::array<double, Count> pan{};
  std::uint32_t mute_mask = 0;
  std::uint32_t solo_mask = 0;
  int click_output_route = 0;

  bool audible(Bus bus) const {
    const auto bit = std::uint32_t{1} << bus;
    return !(mute_mask & bit) && (!solo_mask || (solo_mask & bit));
  }

  bool operator==(const MonitorBusSettings&) const = default;
};

}  // namespace mrninjam::core
