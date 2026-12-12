#include "mrninjam/ui/native_folder_picker.h"

#include <cerrno>
#include <filesystem>
#include <spawn.h>
#include <sys/wait.h>

extern char** environ;

namespace mrninjam::ui {
namespace {

std::string LocalFileUri(const std::string& path) {
  constexpr char hex[] = "0123456789ABCDEF";
  std::string uri = "file://";
  for (const char character : path) {
    const auto byte = static_cast<unsigned char>(character);
    if ((byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') ||
        (byte >= '0' && byte <= '9') || byte == '/' || byte == '-' ||
        byte == '_' || byte == '.' || byte == '~') {
      uri += character;
    } else {
      uri += '%';
      uri += hex[byte >> 4];
      uri += hex[byte & 15];
    }
  }
  return uri;
}

}  // namespace

std::string BrowseForRecordingFolder(const std::string&) { return {}; }
std::string BrowseForFolder(const std::string&, const std::string&, bool) { return {}; }

void RevealInFileBrowser(const std::string& path) {
  namespace fs = std::filesystem;
  if (path.empty() || path.find('\0') != std::string::npos)
    return;
  std::error_code error;
  const auto item = fs::absolute(path, error);
  if (error) return;
  const auto status = fs::status(item, error);
  if (error || !fs::exists(status)) return;

  const bool is_directory = fs::is_directory(status);
  auto items = "['" + LocalFileUri(item.string()) + "']";
  auto folder = (is_directory ? item : item.parent_path()).string();
  // The launcher exits immediately after handing off the desktop work. The
  // path arguments stay separate from the fixed script, even with shell syntax
  // in a recording name. There is no plugin thread to outlive the editor.
  char shell[] = "sh";
  char command[] = "-c";
  char script[] = R"sh(
    (
      if [ "$3" = directory ]; then exec xdg-open "$2"; fi
      gdbus call --session --dest org.freedesktop.FileManager1 \
        --object-path /org/freedesktop/FileManager1 \
        --method org.freedesktop.FileManager1.ShowItems --timeout 2 "$1" "" ||
        exec xdg-open "$2"
    ) </dev/null >/dev/null 2>&1 &
  )sh";
  std::string kind = is_directory ? "directory" : "file";
  char* arguments[] = {shell, command, script, shell, items.data(), folder.data(), kind.data(), nullptr};
  pid_t launcher{};
  if (posix_spawn(&launcher, "/bin/sh", nullptr, nullptr, arguments, environ) != 0)
    return;
  while (waitpid(launcher, nullptr, 0) < 0 && errno == EINTR) {}
}

}  // namespace mrninjam::ui
