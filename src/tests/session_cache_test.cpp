#include "mrninjam/core/session_cache.h"

#include <chrono>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
using namespace mrninjam::core;

int main() {
  const auto base = fs::temp_directory_path() / ("mrninjam-cache-test-" +
      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  const auto recordings = (base / "recordings").string();
  const auto custom = (base / "audio").string();
  std::string profile;
  const auto root = PlaybackRoot(recordings, ReadPlaybackPreference(recordings, profile));
  if (root != (base / "recordings" / "SessionCache").string() ||
      !SavePlaybackPreference(recordings, custom, profile) ||
      PlaybackRoot(recordings, ReadPlaybackPreference(recordings, profile)) !=
          (base / "audio" / "SessionCache").string() ||
      !SavePlaybackPreference(recordings, "", profile) || !ReadPlaybackPreference(recordings, profile).empty())
    return 1;
  std::string remembered;
  if (!ReadPlaybackPreference(recordings, profile, &remembered).empty() || remembered != custom) return 8;
  auto copy = profile;
  const auto other_folder = (base / "other_folder").string();
  if (!SavePlaybackPreference(recordings, other_folder, copy) ||
      ReadPlaybackPreference(recordings, copy) != other_folder ||
      !ReadPlaybackPreference(recordings, profile, &remembered).empty() || remembered != custom ||
      !SavePlaybackPreference(recordings, custom, profile) ||
      ReadPlaybackPreference(recordings, profile) != custom ||
      !ReadPlaybackPreference(recordings, "").empty()) return 9;
  fs::create_directories(base / "recordings/wav-stems-test");
  fs::create_directories(base / "recordings/multitrack-test.ninjam/a");
  std::ofstream(base / "recordings/session-capture-test.wav.partial") << "123";
  std::ofstream(base / "recordings/wav-stems-test/stem.wav") << "456";
  std::ofstream(base / "recordings/multitrack-test.ninjam/a/clip.ogg") << "789";
  const auto abandoned = fs::path(root) / std::string(32, 'b');
  fs::create_directories(abandoned);
  const std::string id(32, 'a');
  const auto clip = id + ".ogg";
  std::ofstream(abandoned / ".mrninjam-playback-v1");
  std::ofstream(abandoned / clip) << "abandoned";
  const auto unrelated = fs::path(root) / std::string(32, 'c');
  fs::create_directory(unrelated);
  std::ofstream(unrelated / clip) << "keep";
  std::ofstream(base / "recordings" / "test.wav.partial") << "keep";
  if (RecordingBytes(recordings) != 9U) return 9;
  SessionCache first, second;
  auto* file = first.Open(root, id);
  if (!file || fs::exists(abandoned) || !fs::exists(unrelated / clip)) return 2;
  fclose(file);
  auto* another = second.Open(root, id);
  if (!another || first.Directory() == second.Directory()) return 3;
  fclose(another);
  second.Reset();
  if (!fs::exists(first.Directory() / clip)) return 4;
  auto original = first.Directory();
  first.Reset();
  if (fs::exists(original) || !fs::exists(unrelated / clip) ||
      !fs::exists(base / "recordings" / "test.wav.partial")) return 5;
  if (first.Open("", id) || first.Open(root, "../invalid") ||
      first.Open((base / "recordings" / "test.wav.partial").string(), id)) return 6;
#ifndef _WIN32
  fs::create_directory_symlink(unrelated, base / "linked");
  if (first.Open((base / "linked").string(), id)) return 7;
#endif
  fs::remove_all(base);
  std::cout << "Session cache isolation and cleanup passed\n";
}
