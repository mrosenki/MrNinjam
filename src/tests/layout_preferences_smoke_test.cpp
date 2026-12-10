#include "mrninjam/ui/visage/layout_preferences.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace {

void SetEnvironment(const char* key, const std::string& value) {
#if defined(_WIN32)
  _putenv_s(key, value.c_str());
#else
  setenv(key, value.c_str(), 1);
#endif
}

void ClearEnvironment(const char* key) {
#if defined(_WIN32)
  _putenv_s(key, "");
#else
  unsetenv(key);
#endif
}

}  // namespace

int main() {
  namespace fs = std::filesystem;
  using mrninjam::ui::mixer::DefaultLayoutPreferencesPath;
  using mrninjam::ui::mixer::LayoutPreferences;
  using mrninjam::ui::mixer::LoadLayoutPreferences;
  using mrninjam::ui::mixer::SaveLayoutPreferences;

  const fs::path root =
      fs::temp_directory_path() /
      ("mrninjam-layout-preferences-" +
       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  std::error_code error;
  fs::remove_all(root, error);
  fs::create_directories(root, error);
  if (error) {
    std::cerr << "Could not create the isolated preferences directory\n";
    return 1;
  }

#if defined(_WIN32)
  SetEnvironment("APPDATA", root.string());
#elif defined(__APPLE__)
  SetEnvironment("HOME", root.string());
#else
  SetEnvironment("XDG_CONFIG_HOME", root.string());
#endif
  ClearEnvironment("MRNINJAM_VISAGE_LAYOUT_PREFERENCES");

  const fs::path standard_path = DefaultLayoutPreferencesPath();
  const LayoutPreferences standard_preferences{
      .show_session_panel = false,
      .show_recording_panel = false,
      .chat_font_size = 2,
      .chat_views = 6,
      .monitor_views = 3,
      .monitor_split = 0.86f,
      .server_split = 0.37f,
      .rack_order = {0, 6, 1, 3, 2, 5, 4},
      .local_send_order = {2, 0, 1},
      .remote_participant_order = {18446744073709551615ULL, 21},
      .remote_track_order = {456, 123},
      .hidden_rack_sections = 18,
      .rack_zoom_percent = 95,
      .sends_width = 450,
      .receive_width = 520,
      .tutorial_width = 390,
      .tutorial_side = 1,
      .rack_compact = true,
      .tutorial_open = false,
      .send_settings_open = true,
  };
  if (!SaveLayoutPreferences(standard_path, standard_preferences) ||
      LoadLayoutPreferences(standard_path) != standard_preferences) {
    std::cerr << "Standard MrNinjam preferences did not round-trip\n";
    fs::remove_all(root, error);
    return 2;
  }

  {
    std::ofstream older_layout(standard_path, std::ios::app);
    older_layout << "input_row_weight=0.35\n"
                    "remote_row_weight=0.45\n"
                    "chat_row_weight=0.20\n";
  }
  if (LoadLayoutPreferences(standard_path) != standard_preferences) {
    std::cerr << "Obsolete stacked-editor keys changed restored rack preferences\n";
    fs::remove_all(root, error);
    return 6;
  }

  const fs::path missing_override = root / "custom" / "missing-layout.conf";
  SetEnvironment("MRNINJAM_VISAGE_LAYOUT_PREFERENCES",
                 missing_override.string());
  if (DefaultLayoutPreferencesPath() != missing_override) {
    std::cerr << "Layout preference override was not selected\n";
    fs::remove_all(root, error);
    return 3;
  }

  const LayoutPreferences overridden_preferences =
      LoadLayoutPreferences(missing_override);
  if (!overridden_preferences.show_session_panel ||
      !overridden_preferences.show_recording_panel ||
      overridden_preferences.chat_font_size != 1) {
    std::cerr << "Missing override incorrectly loaded former preferences\n";
    fs::remove_all(root, error);
    return 4;
  }

  const auto native = mrninjam::ui::mixer::LoadNativeRackLayoutPreferences(missing_override);
  const auto restored = mrninjam::ui::mixer::LoadNativeRackLayoutPreferences(standard_path);
  if (!native.tutorial_open || native.tutorial_side != -1 || native.rack_order.front() != 6 ||
      native.rack_zoom_percent != 100 || native.show_session_panel || native.show_recording_panel ||
      !native.input_collapsed || !native.remote_collapsed || !native.chat_collapsed ||
      !native.masters_collapsed || native.chat_views != 7 ||
      restored != standard_preferences) {
    std::cerr << "Native rack defaults or saved preferences did not load correctly\n";
    fs::remove_all(root, error);
    return 5;
  }

  fs::remove_all(root, error);
  return 0;
}
