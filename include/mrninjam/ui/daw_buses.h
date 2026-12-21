#pragma once

#include <bit>
#include <cstdint>
#include <string>

namespace mrninjam::ui {
// Low byte: enabled pairs. High byte: pairs explicitly reported by the host.
// The routing matrix always has 16 channels, even for sparse activation.
struct BusStatus {
  std::uint32_t bits = 0;
  bool known(int pair) const { return pair >= 0 && pair < 8 && (bits & (256u << pair)); }
  bool inactive(int pair) const { return known(pair) && !(bits & (1u << pair)); }
  bool complete() const { return (bits & 0xff00u) == 0xff00u; }
  int channels() const { return complete() ? 2 * std::popcount(bits & 255u) : 16; }
  std::string suffix(int pair) const { return inactive(pair) ? " (inactive)" : ""; }
  bool outputInactive(int route) const {
    return inactive(route < 8 ? route : (route - 8) / 2);
  }
  std::string outputSuffix(int route) const {
    return outputInactive(route) ? " (inactive)" : "";
  }
  bool operator==(const BusStatus&) const = default;
};
struct DawBuses {
  BusStatus inputs, outputs;
  bool operator==(const DawBuses&) const = default;
};
}
