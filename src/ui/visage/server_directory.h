#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mrninjam::ui::mixer {

struct DirectoryRoom {
  std::string address;
  std::string timing;
  std::string occupancy;
};

std::vector<DirectoryRoom> ParseServerDirectory(std::string_view body);

struct ServerDirectoryResult {
  std::vector<DirectoryRoom> rooms;
  std::string error;
};

class ServerDirectoryRequest {
public:
  ServerDirectoryRequest();
  ~ServerDirectoryRequest();

  ServerDirectoryRequest(const ServerDirectoryRequest&) = delete;
  ServerDirectoryRequest& operator=(const ServerDirectoryRequest&) = delete;

  void start();
  std::optional<ServerDirectoryResult> takeResult();

private:
  struct State;
  std::unique_ptr<State> state_;
};

}  // namespace mrninjam::ui::mixer
