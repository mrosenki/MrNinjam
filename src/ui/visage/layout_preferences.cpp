#include "mrninjam/ui/visage/layout_preferences.h"

#include <algorithm>
#include <cmath>
#include <charconv>
#include <cstdlib>
#include <fstream>
#include <string>

namespace mrninjam::ui::mixer {
namespace {

bool ParseBoolean(const std::string& value, bool fallback) {
  if (value == "1" || value == "true")
    return true;
  if (value == "0" || value == "false")
    return false;
  return fallback;
}

float ParseWeight(const std::string& value, float fallback, float minimum = 0.10f,
                  float maximum = 0.80f) {
  try {
    const float parsed = std::stof(value);
    return std::isfinite(parsed) ? std::clamp(parsed, minimum, maximum) : fallback;
  }
  catch (...) {
    return fallback;
  }
}

int ParseChatFontSize(const std::string& value, int fallback) {
  try {
    return std::clamp(std::stoi(value), 0, 2);
  }
  catch (...) {
    return fallback;
  }
}

int ParseInteger(std::string_view value, int fallback, int low, int high) {
  int number = fallback;
  const auto result = std::from_chars(value.data(), value.data() + value.size(), number);
  if (result.ec != std::errc{} || result.ptr != value.data() + value.size())
    return fallback;
  return std::clamp(number, low, high);
}

std::vector<int> ParseOrder(std::string_view value, int max_id, std::size_t maximum_size) {
  std::vector<int> order;
  while (!value.empty() && order.size() < maximum_size) {
    const auto comma = value.find(',');
    const int id = ParseInteger(value.substr(0, comma), -1, -1, max_id + 1);
    if (id < 0 || id > max_id || std::find(order.begin(), order.end(), id) != order.end())
      return {};
    order.push_back(id);
    if (comma == std::string_view::npos) break;
    value.remove_prefix(comma + 1);
  }
  return order;
}

std::vector<std::uint64_t> ParseRemoteOrder(std::string_view value) {
  std::vector<std::uint64_t> order;
  while (!value.empty() && order.size() < 1024) {
    const auto entry = value.substr(0, value.find(','));
    std::uint64_t id = 0;
    const auto result = std::from_chars(entry.data(), entry.data() + entry.size(), id);
    if (result.ec != std::errc{} || result.ptr != entry.data() + entry.size())
      return {};
    order.push_back(id);
    if (entry.size() == value.size()) break;
    value.remove_prefix(entry.size() + 1);
  }
  return order;
}

const char* LayoutPreferencesOverridePath() {
  const char* path = std::getenv("MRNINJAM_VISAGE_LAYOUT_PREFERENCES");
  return path != nullptr && path[0] != '\0' ? path : nullptr;
}

std::filesystem::path StandardLayoutPreferencesPath() {
#if defined(_WIN32)
  const char* base = std::getenv("APPDATA");
  return base == nullptr ? std::filesystem::path{}
                         : std::filesystem::path(base) / "MrNinjam" /
                               "visage-layout.conf";
#elif defined(__APPLE__)
  const char* base = std::getenv("HOME");
  return base == nullptr ? std::filesystem::path{}
                         : std::filesystem::path(base) / "Library" /
                               "Application Support" / "MrNinjam" /
                               "visage-layout.conf";
#else
  const char* xdg_config = std::getenv("XDG_CONFIG_HOME");
  if (xdg_config != nullptr && xdg_config[0] != '\0')
    return std::filesystem::path(xdg_config) / "MrNinjam" /
           "visage-layout.conf";
  const char* home = std::getenv("HOME");
  return home == nullptr ? std::filesystem::path{}
                         : std::filesystem::path(home) / ".config" / "MrNinjam" /
                               "visage-layout.conf";
#endif
}

}  // namespace

std::filesystem::path DefaultLayoutPreferencesPath() {
  if (const char* override_path = LayoutPreferencesOverridePath()) {
    return override_path;
  }

  return StandardLayoutPreferencesPath();
}

LayoutPreferences LoadNativeRackLayoutPreferences(const std::filesystem::path& path) {
  std::error_code error;
  if (!path.empty() && (std::filesystem::exists(path, error) || error))
    return LoadLayoutPreferences(path);

  LayoutPreferences preferences;
  preferences.show_session_panel = false;
  preferences.show_recording_panel = false;
  preferences.input_collapsed = true;
  preferences.remote_collapsed = true;
  preferences.chat_collapsed = true;
  return preferences;
}

LayoutPreferences LoadLayoutPreferences(const std::filesystem::path& path) {
  std::ifstream input(path);
  return ReadLayoutPreferences(input);
}

LayoutPreferences ReadLayoutPreferences(std::istream& input) {
  LayoutPreferences preferences;
  std::string line;
  while (std::getline(input, line)) {
    const auto separator = line.find('=');
    if (separator == std::string::npos)
      continue;
    const std::string key = line.substr(0, separator);
    const std::string value = line.substr(separator + 1);
    if (key == "show_session_panel")
      preferences.show_session_panel = ParseBoolean(value, preferences.show_session_panel);
    else if (key == "show_recording_panel")
      preferences.show_recording_panel = ParseBoolean(value, preferences.show_recording_panel);
    else if (key == "input_collapsed")
      preferences.input_collapsed = ParseBoolean(value, preferences.input_collapsed);
    else if (key == "remote_collapsed")
      preferences.remote_collapsed = ParseBoolean(value, preferences.remote_collapsed);
    else if (key == "chat_collapsed")
      preferences.chat_collapsed = ParseBoolean(value, preferences.chat_collapsed);
    else if (key == "masters_collapsed")
      preferences.masters_collapsed = ParseBoolean(value, preferences.masters_collapsed);
    else if (key == "chat_font_size")
      preferences.chat_font_size =
          ParseChatFontSize(value, preferences.chat_font_size);
    else if (key == "chat_views") {
      if (value.size() == 1 && value[0] >= '1' && value[0] <= '7')
        preferences.chat_views = value[0] - '0';
    } else if (key == "beat_chat_split")
      preferences.beat_chat_split = std::clamp(ParseWeight(value, preferences.beat_chat_split), 0.15f, 0.80f);
    else if (key == "monitor_views") {
      if (value.size() == 1 && value[0] >= '1' && value[0] <= '3')
        preferences.monitor_views = value[0] - '0';
    } else if (key == "monitor_split")
      preferences.monitor_split = ParseWeight(value, preferences.monitor_split, 0.0f, 1.0f);
    else if (key == "server_split")
      preferences.server_split = std::clamp(ParseWeight(value, preferences.server_split), 0.25f, 0.75f);
    else if (key == "input_row_weight")
      preferences.input_row_weight = ParseWeight(value, preferences.input_row_weight);
    else if (key == "remote_row_weight")
      preferences.remote_row_weight = ParseWeight(value, preferences.remote_row_weight);
    else if (key == "chat_row_weight")
      preferences.chat_row_weight = ParseWeight(value, preferences.chat_row_weight);
    else if (key == "rack_order") {
      const auto order = ParseOrder(value, 6, 8);
      if (order.size() == preferences.rack_order.size())
        std::copy(order.begin(), order.end(), preferences.rack_order.begin());
    } else if (key == "local_send_order")
      preferences.local_send_order = ParseOrder(value, 255, 256);
    else if (key == "remote_participant_order")
      preferences.remote_participant_order = ParseRemoteOrder(value);
    else if (key == "remote_track_order")
      preferences.remote_track_order = ParseRemoteOrder(value);
    else if (key == "hidden_rack_sections")
      preferences.hidden_rack_sections = ParseInteger(value, 0, 0, 127);
    else if (key == "rack_zoom_percent")
      preferences.rack_zoom_percent = ParseInteger(value, 100, 50, 150);
    else if (key == "sends_width")
      preferences.sends_width = ParseInteger(value, 0, 0, 2250);
    else if (key == "receive_width")
      preferences.receive_width = ParseInteger(value, 0, 0, 2250);
    else if (key == "tutorial_width")
      preferences.tutorial_width = ParseInteger(value, 390, 240, 810);
    else if (key == "tutorial_side")
      preferences.tutorial_side = value == "1" ? 1 : -1;
    else if (key == "tutorial_pin")
      preferences.tutorial_pin = ParseInteger(value, 0, -1, 1);
    else if (key == "rack_compact")
      preferences.rack_compact = ParseBoolean(value, false);
    else if (key == "tutorial_open")
      preferences.tutorial_open = ParseBoolean(value, true);
    else if (key == "send_settings_open")
      preferences.send_settings_open = ParseBoolean(value, false);
    else if (key == "receive_settings_open")
      preferences.receive_settings_open = ParseBoolean(value, false);
  }
  const float total = preferences.input_row_weight + preferences.remote_row_weight +
                      preferences.chat_row_weight;
  preferences.input_row_weight /= total;
  preferences.remote_row_weight /= total;
  preferences.chat_row_weight /= total;
  return preferences;
}

bool SaveLayoutPreferences(const std::filesystem::path& path,
                           const LayoutPreferences& preferences) {
  if (path.empty())
    return false;
  std::error_code error;
  if (!path.parent_path().empty())
    std::filesystem::create_directories(path.parent_path(), error);
  if (error)
    return false;

  std::ofstream output(path, std::ios::trunc);
  return WriteLayoutPreferences(output, preferences);
}

bool WriteLayoutPreferences(std::ostream& output, const LayoutPreferences& preferences) {
  if (!output) return false;
  output << "show_session_panel=" << (preferences.show_session_panel ? 1 : 0) << '\n';
  output << "show_recording_panel=" << (preferences.show_recording_panel ? 1 : 0) << '\n';
  output << "input_collapsed=" << (preferences.input_collapsed ? 1 : 0) << '\n';
  output << "remote_collapsed=" << (preferences.remote_collapsed ? 1 : 0) << '\n';
  output << "masters_collapsed=" << (preferences.masters_collapsed ? 1 : 0) << '\n';
  output << "chat_collapsed=" << (preferences.chat_collapsed ? 1 : 0) << '\n';
  output << "chat_font_size=" << preferences.chat_font_size << '\n';
  output << "chat_views=" << preferences.chat_views << '\n';
  output << "beat_chat_split=" << preferences.beat_chat_split << '\n';
  output << "monitor_views=" << preferences.monitor_views << '\n';
  output << "monitor_split=" << preferences.monitor_split << '\n';
  output << "server_split=" << preferences.server_split << '\n';
  output << "input_row_weight=" << preferences.input_row_weight << '\n';
  output << "remote_row_weight=" << preferences.remote_row_weight << '\n';
  output << "chat_row_weight=" << preferences.chat_row_weight << '\n';
  const auto write_order = [&](const char* key, const auto& order) {
    output << key << '=';
    bool first = true;
    for (const auto id : order) {
      if (!first) output << ',';
      output << id;
      first = false;
    }
    output << '\n';
  };
  write_order("rack_order", preferences.rack_order);
  write_order("local_send_order", preferences.local_send_order);
  write_order("remote_participant_order", preferences.remote_participant_order);
  write_order("remote_track_order", preferences.remote_track_order);
  output << "hidden_rack_sections=" << preferences.hidden_rack_sections << '\n'
         << "rack_zoom_percent=" << preferences.rack_zoom_percent << '\n'
         << "sends_width=" << preferences.sends_width << '\n'
         << "receive_width=" << preferences.receive_width << '\n'
         << "tutorial_width=" << preferences.tutorial_width << '\n'
         << "tutorial_side=" << preferences.tutorial_side << '\n'
         << "tutorial_pin=" << preferences.tutorial_pin << '\n'
         << "rack_compact=" << preferences.rack_compact << '\n'
         << "tutorial_open=" << preferences.tutorial_open << '\n'
         << "send_settings_open=" << preferences.send_settings_open << '\n'
         << "receive_settings_open=" << preferences.receive_settings_open << '\n';
  return output.good();
}

}  // namespace mrninjam::ui::mixer
