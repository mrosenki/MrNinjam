#include "server_directory.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <system_error>
#include <thread>
#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>
#include <chrono>
#elif MRNINJAM_SERVER_DIRECTORY_CURL
#include <curl/curl.h>
#endif

namespace mrninjam::ui::mixer {
namespace {

constexpr std::size_t kMaximumResponse = 64 * 1024;
constexpr std::size_t kMaximumRooms = 120;

bool SafeEndpoint(std::string_view address) {
  const auto split = address.find_last_of(':');
  if (split == std::string_view::npos || split == 0 || address.size() > 253)
    return false;
  const auto host = address.substr(0, split);
  const bool valid_host = std::all_of(host.begin(), host.end(), [](char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') || c == '.' || c == '-';
  });
  unsigned int port = 0;
  const auto digits = address.substr(split + 1);
  const auto result = std::from_chars(digits.data(), digits.data() + digits.size(), port);
  return valid_host && result.ec == std::errc{} &&
         result.ptr == digits.data() + digits.size() && port > 0 && port <= 65535;
}

#if MRNINJAM_SERVER_DIRECTORY_CURL
std::size_t AppendDirectory(char* data, std::size_t size, std::size_t count, void* userdata) {
  auto& output = *static_cast<std::string*>(userdata);
  if (size != 0 && count > (kMaximumResponse - output.size()) / size) return 0;
  const std::size_t bytes = size * count;
  output.append(data, bytes);
  return bytes;
}

int CancelDirectory(void* userdata, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
  return static_cast<const std::atomic<bool>*>(userdata)->load(std::memory_order_relaxed) ? 1 : 0;
}
#endif

ServerDirectoryResult FetchServerDirectory(const std::atomic<bool>& cancelled) {
#if defined(_WIN32)
  using InternetHandle = std::unique_ptr<void, decltype(&WinHttpCloseHandle)>;
  const ServerDirectoryResult failed{{}, "Could not load public rooms. Try Refresh."};
  const InternetHandle session(
      WinHttpOpen(L"MrNinjam", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0),
      WinHttpCloseHandle);
  if (!session || !WinHttpSetTimeouts(session.get(), 2500, 2500, 2500, 2500))
    return failed;
  const InternetHandle connection(
      WinHttpConnect(session.get(), L"autosong.ninjam.com", INTERNET_DEFAULT_HTTP_PORT, 0),
      WinHttpCloseHandle);
  if (!connection) return failed;
  const InternetHandle request(
      WinHttpOpenRequest(connection.get(), L"GET", L"/serverlist.php", nullptr,
                         WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0),
      WinHttpCloseHandle);
  if (!request) return failed;
  DWORD disabled = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
  if (!WinHttpSetOption(request.get(), WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled)) ||
      cancelled.load(std::memory_order_relaxed) ||
      !WinHttpSendRequest(request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                          WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
      !WinHttpReceiveResponse(request.get(), nullptr))
    return failed;

  DWORD status = 0;
  DWORD status_size = sizeof(status);
  if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                           WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size, WINHTTP_NO_HEADER_INDEX) ||
      status != HTTP_STATUS_OK)
    return failed;

  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(6);
  std::string body;
  char buffer[8192];
  while (!cancelled.load(std::memory_order_relaxed) && std::chrono::steady_clock::now() < deadline) {
    DWORD count = 0;
    if (!WinHttpReadData(request.get(), buffer, sizeof(buffer), &count) ||
        count > kMaximumResponse - body.size())
      return failed;
    if (count == 0) return {ParseServerDirectory(body), {}};
    body.append(buffer, count);
  }
  return failed;
#elif MRNINJAM_SERVER_DIRECTORY_CURL
  static const bool ready = curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK;
  if (!ready) return {{}, "Public rooms are unavailable."};
  const std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), curl_easy_cleanup);
  if (!curl) return {{}, "Public rooms are unavailable."};
  std::string body;
  curl_easy_setopt(curl.get(), CURLOPT_URL, "http://autosong.ninjam.com/serverlist.php");
  curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT_MS, 2500L);
  curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT_MS, 6000L);
  curl_easy_setopt(curl.get(), CURLOPT_FAILONERROR, 1L);
  curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, AppendDirectory);
  curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &body);
  curl_easy_setopt(curl.get(), CURLOPT_NOPROGRESS, 0L);
  curl_easy_setopt(curl.get(), CURLOPT_XFERINFOFUNCTION, CancelDirectory);
  curl_easy_setopt(curl.get(), CURLOPT_XFERINFODATA, &cancelled);
  if (curl_easy_perform(curl.get()) != CURLE_OK)
    return {{}, "Could not load public rooms. Try Refresh."};
  return {ParseServerDirectory(body), {}};
#else
  (void)cancelled;
  return {{}, "Public room lookup is unavailable in this build."};
#endif
}

}  // namespace

std::vector<DirectoryRoom> ParseServerDirectory(std::string_view body) {
  std::vector<DirectoryRoom> rooms;
  std::istringstream lines{std::string(body.substr(0, kMaximumResponse))};
  std::string line;
  while (rooms.size() < kMaximumRooms && std::getline(lines, line)) {
    if (!line.starts_with("SERVER \"") || line.size() > 2048) continue;
    DirectoryRoom room;
    std::istringstream fields(line.substr(7));
    if (!(fields >> std::quoted(room.address) >> std::quoted(room.timing) >>
          std::quoted(room.occupancy)) || !SafeEndpoint(room.address))
      continue;
    room.timing.resize(std::min<std::size_t>(room.timing.size(), 45));
    if (const auto end = room.occupancy.find(':'); end != std::string::npos)
      room.occupancy.resize(end);
    room.occupancy.resize(std::min<std::size_t>(room.occupancy.size(), 16));
    if (std::none_of(rooms.begin(), rooms.end(), [&](const auto& row) {
          return row.address == room.address;
        }))
      rooms.push_back(std::move(room));
  }
  return rooms;
}

struct ServerDirectoryRequest::State {
  std::atomic<bool> cancelled{false};
  std::mutex mutex;
  std::optional<ServerDirectoryResult> result;
  std::thread worker;
};

ServerDirectoryRequest::ServerDirectoryRequest() : state_(std::make_unique<State>()) {}

ServerDirectoryRequest::~ServerDirectoryRequest() {
  state_->cancelled.store(true, std::memory_order_relaxed);
  if (state_->worker.joinable()) state_->worker.join();
}

void ServerDirectoryRequest::start() {
  if (state_->worker.joinable()) state_->worker.join();
  state_->cancelled.store(false, std::memory_order_relaxed);
  try {
    state_->worker = std::thread([state = state_.get()] {
      auto result = FetchServerDirectory(state->cancelled);
      const std::lock_guard lock(state->mutex);
      state->result = std::move(result);
    });
  } catch (const std::system_error&) {
    const std::lock_guard lock(state_->mutex);
    state_->result = ServerDirectoryResult{{}, "Could not start the public room lookup."};
  }
}

std::optional<ServerDirectoryResult> ServerDirectoryRequest::takeResult() {
  const std::lock_guard lock(state_->mutex);
  return std::exchange(state_->result, std::nullopt);
}

}  // namespace mrninjam::ui::mixer
