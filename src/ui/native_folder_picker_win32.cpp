#include "mrninjam/ui/native_folder_picker.h"

#include <windows.h>
#include <shlobj.h>

#include <filesystem>
#include <shellapi.h>

namespace mrninjam::ui {

std::string BrowseForRecordingFolder(const std::string& current_path) {
  return BrowseForFolder(
      current_path, "Choose a folder for NINJAM session recordings.", true);
}

static int CALLBACK SelectInitialFolder(HWND window, UINT message, LPARAM, LPARAM path) {
  if (message == BFFM_INITIALIZED && path)
    SendMessageW(window, BFFM_SETSELECTIONW, TRUE, path);
  return 0;
}

std::string BrowseForFolder(const std::string& current_path,
                            const std::string& prompt,
                            const bool allow_create) {
  const std::filesystem::path title_path(prompt);
  const std::wstring title = title_path.wstring();
  BROWSEINFOW info{};
  info.lpszTitle = title.c_str();
  auto initial = std::filesystem::path(current_path);
  std::error_code error;
  while (!initial.empty() && !std::filesystem::is_directory(initial, error)) {
    if (initial == initial.parent_path()) { initial.clear(); break; }
    initial = initial.parent_path();
  }
  if (!initial.empty()) {
    info.lpfn = SelectInitialFolder;
    info.lParam = reinterpret_cast<LPARAM>(initial.c_str());
  }
  info.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE |
                 (allow_create ? 0U : BIF_NONEWFOLDERBUTTON);
  PIDLIST_ABSOLUTE item = SHBrowseForFolderW(&info);
  if (item == nullptr)
    return {};
  wchar_t path[MAX_PATH]{};
  const bool resolved = SHGetPathFromIDListW(item, path) != FALSE;
  CoTaskMemFree(item);
  return resolved ? std::filesystem::path(path).string() : std::string{};
}

void RevealInFileBrowser(const std::string& path) {
  const auto item = std::filesystem::path(path);
  std::error_code error;
  if (std::filesystem::is_directory(item, error)) {
    ShellExecuteW(nullptr, L"open", item.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return;
  }
  const std::wstring argument =
      L"/select,\"" + std::filesystem::path(path).wstring() + L"\"";
  ShellExecuteW(nullptr, L"open", L"explorer.exe", argument.c_str(), nullptr, SW_SHOWNORMAL);
}

}  // namespace mrninjam::ui
