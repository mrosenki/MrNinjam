#include "mrninjam/ui/native_folder_picker.h"

#include <cerrno>
#include <filesystem>
#include <spawn.h>
#include <unistd.h>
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

std::string BrowseForRecordingFolder(const std::string& current) {
  return BrowseForFolder(current, "Choose a folder for NINJAM session recordings.");
}

std::string BrowseForFolder(const std::string& current, const std::string& prompt, bool) {
  namespace fs = std::filesystem;
  std::error_code ec;
  fs::path initial(current);
  while (initial.is_absolute() && !fs::is_directory(initial, ec) && initial != initial.root_path())
    initial = initial.parent_path();
  std::string folder = initial.is_absolute() ? (initial / "").string() : "";
  std::string title = prompt, ztitle = "--title=" + prompt, filename = "--filename=" + folder;
  char zenity[] = "zenity", select[] = "--file-selection", directory[] = "--directory";
  char kde[] = "kdialog", get[] = "--getexistingdirectory", label[] = "--title";
  char* gtk_args[] = {zenity, select, directory, ztitle.data(), folder.empty() ? nullptr : filename.data(), nullptr};
  char* kde_args[] = {kde, get, folder.data(), label, title.data(), nullptr};

  int fds[2];
  if (pipe(fds) != 0) return {};
  posix_spawn_file_actions_t actions;
  pid_t child{};
  int result = posix_spawn_file_actions_init(&actions);
  if (!result) {
    result = posix_spawn_file_actions_addclose(&actions, fds[0]);
    if (!result) result = posix_spawn_file_actions_adddup2(&actions, fds[1], STDOUT_FILENO);
    if (!result && fds[1] != STDOUT_FILENO)
      result = posix_spawn_file_actions_addclose(&actions, fds[1]);
    if (!result) {
      result = posix_spawnp(&child, zenity, &actions, nullptr, gtk_args, environ);
      if (result == ENOENT)
        result = posix_spawnp(&child, kde, &actions, nullptr, kde_args, environ);
    }
    posix_spawn_file_actions_destroy(&actions);
  }
  close(fds[1]);
  if (result) { close(fds[0]); return {}; }
  std::string chosen;
  char buffer[1024];
  ssize_t count;
  while ((count = read(fds[0], buffer, sizeof(buffer))) != 0) {
    if (count < 0) {
      if (errno == EINTR) continue;
      break;
    }
    chosen.append(buffer, static_cast<size_t>(count));
  }
  close(fds[0]);
  int status{};
  pid_t waited;
  do { waited = waitpid(child, &status, 0); } while (waited < 0 && errno == EINTR);
  if (count < 0 || waited != child || !WIFEXITED(status) || WEXITSTATUS(status) != 0) return {};
  if (!chosen.empty() && chosen.back() == '\n') chosen.pop_back();
  return fs::path(chosen).is_absolute() && fs::is_directory(chosen, ec) ? chosen : std::string{};
}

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
