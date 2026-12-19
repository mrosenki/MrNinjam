#pragma once

#include <cstdio>
#include <optional>
#include <filesystem>
#include <string>

namespace mrninjam::core {

// Empty preference follows the effective recording folder. A custom path
// belongs to the local user, never to a project or plugin state.
std::optional<std::uintmax_t> RecordingBytes(const std::filesystem::path& root);
std::string ReadPlaybackPreference(const std::string& default_recordings,
                                   const std::string& profile, std::string* remembered = nullptr);
bool SavePlaybackPreference(const std::string& default_recordings, const std::string& value,
                            std::string& profile);
std::string PlaybackRoot(const std::string& recordings, const std::string& preference);

class SessionCache {
 public:
  SessionCache() = default;
  SessionCache(const SessionCache&) = delete;
  SessionCache& operator=(const SessionCache&) = delete;
  ~SessionCache();
  void Reset();
  std::FILE* Open(const std::string& root, const std::string& id);
  const std::filesystem::path& Directory() const { return directory_; }
 private:
  std::filesystem::path directory_;
  std::FILE* lease_ = nullptr;
};

}  // namespace mrninjam::core
