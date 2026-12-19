#include "mrninjam/core/session_cache.h"

#include <cstdlib>
#include <fstream>
#include <random>
#include <memory>
#include <string_view>
#ifdef _WIN32
#include <windows.h>
#include <share.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace mrninjam::core {
namespace fs = std::filesystem;
namespace {
fs::path PreferenceFile(const std::string& defaults, const std::string& id) {
  return fs::path(defaults).parent_path() / "playback-folders" / (id + ".conf");
}

bool RealDirectory(const fs::path& path) {
  std::error_code ec;
#ifdef _WIN32
  if ((GetFileAttributesW(path.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT) != 0) return false;
#endif
  return fs::is_directory(fs::symlink_status(path, ec));
}

FILE* Lock(const fs::path& dir, bool create) {
  const auto marker = dir / ".mrninjam-playback-v1";
  // Publish a new POSIX marker only after acquiring the lock. Otherwise a
  // simultaneous sweep could claim it between open() and flock().
#ifdef _WIN32
  const auto& file = marker;
  if (!create && (GetFileAttributesW(file.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT)) return nullptr;
  return _wfsopen(file.c_str(), create ? L"wbx" : L"r+b", _SH_DENYRW);
#else
  const auto file = create ? dir / ".initializing" : marker;
  int fd = open(file.c_str(), O_RDWR | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK |
                (create ? O_CREAT | O_EXCL : 0), 0600);
  if (fd < 0) return nullptr;
  struct stat info{};
  if (fstat(fd, &info) == 0 && S_ISREG(info.st_mode) && info.st_uid == geteuid() &&
      flock(fd, LOCK_EX | LOCK_NB) == 0 &&
      (!create || rename(file.c_str(), marker.c_str()) == 0)) {
    if (auto* stream = fdopen(fd, "r+")) return stream;
  }
  close(fd);
  return nullptr;
#endif
}

bool IsId(std::string_view text) {
  return text.size() == 32 && text.find_first_not_of("0123456789abcdef") == text.npos;
}

// Never remove a tree recursively. An unrelated file keeps the folder alive.
void Release(const fs::path& dir, FILE* lease) {
  std::unique_ptr<FILE, decltype(&fclose)> handle(lease, fclose);
  std::error_code ec;
  if (RealDirectory(dir.parent_path()) && RealDirectory(dir)) {
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
      const auto& path = it->path();
      if (path.extension() == ".ogg" && IsId(path.stem().string()) &&
          fs::is_regular_file(it->symlink_status(ec))) {
        fs::remove(path, ec);
        if (ec) break;
      }
    }
  }
  handle.reset();
  if (!ec && RealDirectory(dir.parent_path()) && RealDirectory(dir)) {
    fs::remove(dir / ".mrninjam-playback-v1", ec);
    fs::remove(dir, ec);
  }
}

void Sweep(const fs::path& root) {
  std::error_code ec;
  for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
    const auto& dir = it->path();
    if (!IsId(dir.filename().string()) || !RealDirectory(dir)) continue;
    if (auto* lease = Lock(dir, false)) Release(dir, lease);
  }
}
}  // namespace

std::optional<std::uintmax_t> RecordingBytes(const fs::path& root) {
  std::error_code ec;
  if (!fs::exists(root, ec) && !ec) return 0;
  std::uintmax_t total = 0;
  for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
    const auto status = it->symlink_status(ec);
    if (ec) break;
    const auto name = it->path().filename().string();
    if (fs::is_directory(status)) {
      const bool take = name.starts_with("wav-stems-") ||
          (name.starts_with("multitrack-") && name.ends_with(".ninjam"));
      if ((it.depth() == 0 && !take) || name == "SessionCache" || !RealDirectory(it->path()))
        it.disable_recursion_pending();
    } else if (fs::is_regular_file(status) &&
               (it.depth() > 0 || name.starts_with("session-capture-"))) {
      const auto size = it->file_size(ec);
      if (ec) break;
      total += size;
    }
  }
  if (ec) return std::nullopt;
  return total;
}

// Project copies may share a reference. Never modify an existing mapping.
std::string ReadPlaybackPreference(const std::string& defaults, const std::string& profile,
                                   std::string* remembered) {
  if (remembered) remembered->clear();
  const bool follow = profile.starts_with("follow-");
  const auto id = follow ? profile.substr(7) : profile;
  if (defaults.empty() || id.size() != 32 ||
      id.find_first_not_of("0123456789abcdef") != std::string::npos) return {};
  std::ifstream input(PreferenceFile(defaults, id), std::ios::binary);
  std::string path;
  if (!std::getline(input, path) || !fs::path(path).is_absolute()) return {};
  if (remembered) *remembered = path;
  return follow ? std::string{} : path;
}

bool SavePlaybackPreference(const std::string& defaults, const std::string& value,
                            std::string& profile) {
  if (defaults.empty() || value.find_first_of("\r\n") != value.npos) return false;
  if (value.empty()) {
    if (!profile.empty() && !profile.starts_with("follow-")) profile.insert(0, "follow-");
    return true;
  }
  if (!fs::path(value).is_absolute()) return false;
  if (profile.starts_with("follow-") && ReadPlaybackPreference(defaults, profile.substr(7)) == value) {
    profile.erase(0, 7);
    return true;
  }
  try {
    std::random_device random;
    std::string id(32, '0');
    for (char& digit : id) digit = "0123456789abcdef"[random() & 15U];
    const auto file = PreferenceFile(defaults, id);
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    if (ec || fs::exists(file, ec) || ec) return false;
    std::ofstream out(file, std::ios::binary);
    out << value;
    out.close();
    if (!out.good()) return false;
    profile = id;
    return true;
  } catch (...) { return false; }
}

std::string PlaybackRoot(const std::string& recordings, const std::string& preference) {
  fs::path base = preference.empty() ? recordings : preference;
  if (preference == "@system") {
#ifdef _WIN32
    if (const auto* local = std::getenv("LOCALAPPDATA")) base = fs::path(local) / "MrNinjam" / "Cache";
#elif defined(__APPLE__)
    if (const auto* home = std::getenv("HOME")) base = fs::path(home) / "Library/Caches/MrNinjam";
#else
    const auto* cache = std::getenv("XDG_CACHE_HOME");
    if (cache && fs::path(cache).is_absolute()) base = fs::path(cache) / "MrNinjam";
    else if (const auto* home = std::getenv("HOME")) base = fs::path(home) / ".cache/MrNinjam";
#endif
  }
  return base.is_absolute() ? (base / "SessionCache").string() : std::string{};
}

SessionCache::~SessionCache() { Reset(); }

void SessionCache::Reset() {
  if (lease_) {
    try {
      Release(directory_, lease_);
    } catch (...) {
      // Leave inaccessible storage for a later sweep.
    }
  }
  lease_ = nullptr;
  directory_.clear();
}

FILE* SessionCache::Open(const std::string& root, const std::string& id) {
  if (!IsId(id) || root.empty()) return nullptr;
  if (!lease_) {
    std::error_code ec;
    fs::create_directories(root, ec);
    if (ec || !RealDirectory(root)) return nullptr;
    Sweep(root);
    std::random_device random;
    std::string name(32, '0');
    for (char& digit : name) digit = "0123456789abcdef"[random() & 15U];
    auto dir = fs::path(root) / name;
#ifdef _WIN32
    if (!fs::create_directory(dir, ec)) return nullptr;
#else
    if (mkdir(dir.c_str(), 0700) != 0) return nullptr;
#endif
    lease_ = Lock(dir, true);
    if (!lease_) {
      fs::remove(dir, ec);
      return nullptr;
    }
    directory_ = std::move(dir);
  }
  if (!RealDirectory(root) || !RealDirectory(directory_)) return nullptr;
  auto path = directory_ / (id + ".ogg");
#ifdef _WIN32
  return _wfopen(path.c_str(), L"wbx");
#else
  return fopen(path.c_str(), "wbx");
#endif
}
}  // namespace mrninjam::core
