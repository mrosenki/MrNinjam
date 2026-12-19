#pragma once

#include <string>

namespace mrninjam::core {

struct ConnectionSettings {
  std::string host;
  std::string user = "anonymous";
  // Runtime-only secret. Config files and plug-in state must never serialize it.
  std::string pass;
  std::string recordings_path;
  std::string playback_profile;  // Local folder reference, never the custom path.
  std::string source;
};

using ConnectionConfig = ConnectionSettings;

struct ConnectionSettingsValidationResult {
  bool ok = false;
  std::string message;
};

std::string GetConnectionConfigPath();
std::string GetConnectionConfigDirectory();
ConnectionSettingsValidationResult ValidateConnectionSettings(
    const ConnectionSettings& settings, bool require_host = true);
bool LoadPersistedConnectionSettings(ConnectionSettings* out_settings);
bool LoadEffectiveConnectionSettings(ConnectionSettings* out_settings);
bool SaveConnectionSettings(const ConnectionSettings& settings, const std::string& path = {});

// Compatibility wrapper for the Phase 47 config-backed runtime path.
bool LoadConnectionConfig(ConnectionConfig* out_config);

}  // namespace mrninjam::core
