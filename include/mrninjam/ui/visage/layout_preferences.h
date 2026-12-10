#pragma once

#include <array>
#include <filesystem>
#include <cstdint>
#include <vector>
#include <iosfwd>

namespace mrninjam::ui::mixer {

struct LayoutPreferences {
  bool show_session_panel = true;
  bool show_recording_panel = true;
  bool input_collapsed = false;
  bool remote_collapsed = false;
  bool chat_collapsed = false;
  bool masters_collapsed = true;
  int chat_font_size = 1;
  int chat_views = 6;
  float beat_chat_split = 0.55f;
  int monitor_views = 1;
  float monitor_split = 0.50f;
  float server_split = 0.50f;
  float input_row_weight = 0.34f;
  float remote_row_weight = 0.46f;
  float chat_row_weight = 0.20f;

  std::array<int, 7> rack_order{6, 0, 1, 2, 3, 4, 5};
  std::vector<int> local_send_order;
  std::vector<std::uint64_t> remote_participant_order;
  std::vector<std::uint64_t> remote_track_order;
  int hidden_rack_sections = 0;
  int rack_zoom_percent = 100;
  int sends_width = 0;
  int receive_width = 0;
  int tutorial_width = 390;
  int tutorial_side = -1;
  int tutorial_pin = 0;
  bool rack_compact = false;
  bool tutorial_open = true;
  bool send_settings_open = false;
  bool receive_settings_open = false;

  bool operator==(const LayoutPreferences&) const = default;
};

std::filesystem::path DefaultLayoutPreferencesPath();
LayoutPreferences LoadNativeRackLayoutPreferences(const std::filesystem::path& path);
LayoutPreferences ReadLayoutPreferences(std::istream& input);
bool WriteLayoutPreferences(std::ostream& output, const LayoutPreferences& preferences);
LayoutPreferences LoadLayoutPreferences(const std::filesystem::path& path);
bool SaveLayoutPreferences(const std::filesystem::path& path,
                           const LayoutPreferences& preferences);

}  // namespace mrninjam::ui::mixer
