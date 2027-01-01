#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <new>
#include <string>
#include <system_error>
#include <thread>

#if defined(__APPLE__)
#include <malloc/malloc.h>
#endif

#include "mrninjam/core/connection_config.h"
#include "mrninjam/core/debug_log.h"
#include "mrninjam/core/ninjam_bridge.h"
#include "mrninjam/format/clap/session_transport.h"
#if defined(_WIN32)
#include "mrninjam/platform/windows_upstream_compat.h"
#include <mmsystem.h>
#endif
#include "jnetlib/jnetlib.h"
#include "mpb.h"
#include "netmsg.h"

namespace {

thread_local bool g_measure_allocations = false;
thread_local std::size_t g_allocation_count = 0U;
thread_local std::size_t g_c_allocation_count = 0U;

void CountAllocation() {
  if (g_measure_allocations) ++g_allocation_count;
}

void CountCAllocation() {
  if (g_measure_allocations) ++g_c_allocation_count;
}

int SocketErrorCode() {
#if defined(_WIN32)
  return WSAGetLastError();
#else
  return errno;
#endif
}

class SocketLibrary final {
 public:
  SocketLibrary() : open_(JNL::open_socketlib() == 0), error_(SocketErrorCode()) {}
  ~SocketLibrary() {
    if (open_) JNL::close_socketlib();
  }

  SocketLibrary(const SocketLibrary&) = delete;
  SocketLibrary& operator=(const SocketLibrary&) = delete;

  bool is_open() const { return open_; }
  int error() const { return error_; }

 private:
  bool open_ = false;
  int error_ = 0;
};

void CooperativeSchedule(int iteration, int sleep_period = 32) {
  if ((iteration + 1) % sleep_period == 0)
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  else
    std::this_thread::yield();
}

template <typename Predicate, typename Service>
bool WaitFor(std::chrono::milliseconds timeout, Predicate predicate,
             Service service) {
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  for (int iteration = 0; !predicate(); ++iteration) {
    if (std::chrono::steady_clock::now() >= deadline) return false;
    service();
    CooperativeSchedule(iteration);
  }
  return true;
}

class FixtureServer {
 public:
  bool Start() {
    const auto seed = static_cast<unsigned int>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    for (int attempt = 0; attempt < 64; ++attempt) {
      const int candidate = 20000 + static_cast<int>(
          (seed + static_cast<unsigned int>(attempt) * 7919U) % 10000U);
      auto listener = std::make_unique<JNL_Listen>(static_cast<short>(candidate),
          JNL::ipstr_to_addr("127.0.0.1"));
      if (!listener->is_error()) {
        port_ = candidate;
        listener_ = std::move(listener);
        break;
      }
      listener_error_ = SocketErrorCode();
      listener_error_port_ = candidate;
    }
    if (!listener_) {
      std::cerr << "failed to create fixture listener port=" << listener_error_port_
                << " socket_error=" << listener_error_ << " ("
                << std::system_category().message(listener_error_) << ")\n";
      return false;
    }
    thread_ = std::thread(&FixtureServer::Run, this);
    return true;
  }

  void Stop() {
    stop_.store(true, std::memory_order_release);
    if (thread_.joinable()) thread_.join();
  }

  ~FixtureServer() { Stop(); }
  int port() const { return port_; }
  int normal_uploads() const { return normal_uploads_.load(std::memory_order_acquire); }
  int voice_uploads() const { return voice_uploads_.load(std::memory_order_acquire); }
  int session_uploads() const { return session_uploads_.load(std::memory_order_acquire); }
  int session_messages() const { return session_messages_.load(std::memory_order_acquire); }
  int bpm_votes() const { return bpm_votes_.load(std::memory_order_acquire); }
  int bpi_votes() const { return bpi_votes_.load(std::memory_order_acquire); }
  int upload_begins() const { return upload_begins_.load(std::memory_order_acquire); }
  int channel_updates() const { return channel_updates_.load(std::memory_order_acquire); }
  int presence_updates() const { return presence_updates_.load(std::memory_order_acquire); }
  int thread_socket_error() const {
    return thread_socket_error_.load(std::memory_order_acquire);
  }
  void SetCurrentAudioBlock(int block) { current_audio_block_.store(block, std::memory_order_release); }
  int first_voice_upload_block() const {
    return first_voice_upload_block_.load(std::memory_order_acquire);
  }
  int latest_voice_upload_block() const {
    return latest_voice_upload_block_.load(std::memory_order_acquire);
  }
  void SetTiming(const int bpm, const int bpi) {
    requested_bpm_.store(bpm, std::memory_order_relaxed);
    requested_bpi_.store(bpi, std::memory_order_relaxed);
    timing_revision_.fetch_add(1U, std::memory_order_release);
  }
  void DeferInitialTiming() {
    defer_initial_timing_.store(true, std::memory_order_release);
  }
  void ReleaseInitialTiming() {
    initial_timing_released_.store(true, std::memory_order_release);
  }

 private:
  static void Send(Net_Connection* connection, Net_Message* message) {
    if (connection != nullptr && message != nullptr) connection->Send(message);
  }

  void PublishRoom(Net_Connection* connection) {
    mpb_server_auth_reply auth;
    auth.flag = 1;
    auth.errmsg = "fixture-client";
    auth.maxchan = 8;
    Send(connection, auth.build());

    if (!defer_initial_timing_.load(std::memory_order_acquire)) {
      mpb_server_config_change_notify config;
      config.beats_minute = requested_bpm_.load(std::memory_order_relaxed);
      config.beats_interval = requested_bpi_.load(std::memory_order_relaxed);
      Send(connection, config.build());
    }

    mpb_server_userinfo_change_notify users;
    users.build_add_rec(1, 0, 0, 0, 0, "peer", "Normal");
    users.build_add_rec(1, 1, 0, 0, 2, "peer", "Voice");
    users.build_add_rec(1, 2, 0, 0, 4, "peer", "Session");
    users.build_add_rec(1, 3, 0, 0, 2, "peer", "Voice-2");
    Send(connection, users.build());
  }

  void PublishPresence(Net_Connection* connection, bool active, const char* suffix) {
    mpb_server_userinfo_change_notify users;
    users.build_add_rec(active ? 1 : 0, 0, 0, 0, 0, "peer", suffix);
    users.build_add_rec(active ? 1 : 0, 1, 0, 0, 2, "peer", "Voice");
    users.build_add_rec(active ? 1 : 0, 2, 0, 0, 4, "peer", "Session");
    users.build_add_rec(active ? 1 : 0, 3, 0, 0, 2, "peer", "Voice-2");
    Send(connection, users.build());
    presence_updates_.fetch_add(1, std::memory_order_relaxed);
  }

  void EchoBegin(Net_Connection* connection,
                 const mpb_client_upload_interval_begin& upload) {
    if (upload.chidx < 0 || upload.chidx > 2 || upload.fourcc == 0) return;
    mpb_server_download_interval_begin download;
    std::memcpy(download.guid, upload.guid, sizeof(download.guid));
    download.estsize = upload.estsize;
    download.fourcc = upload.fourcc;
    download.chidx = upload.chidx;
    download.username = "peer";
    Send(connection, download.build());
    if (upload.chidx == 1) {
      std::memcpy(mirror_voice_guid_.data(), upload.guid, mirror_voice_guid_.size());
      mirror_voice_guid_.back() ^= 0x5aU;
      mirror_voice_guid_valid_ = true;
      std::memcpy(download.guid, mirror_voice_guid_.data(), sizeof(download.guid));
      download.chidx = 3;
      Send(connection, download.build());
    }
  }

  void EchoWrite(Net_Connection* connection,
                 const mpb_client_upload_interval_write& upload) {
    mpb_server_download_interval_write download;
    std::memcpy(download.guid, upload.guid, sizeof(download.guid));
    download.flags = upload.flags;
    download.audio_data = upload.audio_data;
    download.audio_data_len = upload.audio_data_len;
    Send(connection, download.build());
    if (mirror_voice_guid_valid_ && channel_guid_valid_[1] &&
        std::memcmp(upload.guid, channel_guids_[1].data(), 16) == 0) {
      std::memcpy(download.guid, mirror_voice_guid_.data(), sizeof(download.guid));
      Send(connection, download.build());
    }
  }

  void EchoSessionMessage(Net_Connection* connection, mpb_chat_message* message) {
    if (message->parms[0] != nullptr && message->parms[1] != nullptr &&
        std::strcmp(message->parms[0], "MSG") == 0) {
      if (std::strncmp(message->parms[1], "!vote bpm ", 10) == 0)
        bpm_votes_.fetch_add(1, std::memory_order_relaxed);
      if (std::strncmp(message->parms[1], "!vote bpi ", 10) == 0)
        bpi_votes_.fetch_add(1, std::memory_order_relaxed);
    }
    if (message->parms[0] == nullptr || std::strcmp(message->parms[0], "SESSION") != 0 ||
        message->parms[1] == nullptr || message->parms[2] == nullptr ||
        message->parms[3] == nullptr) return;
    mpb_chat_message echoed;
    echoed.parms[0] = "SESSION";
    echoed.parms[1] = "peer";
    echoed.parms[2] = message->parms[1];
    echoed.parms[3] = "2";
    echoed.parms[4] = message->parms[3];
    Send(connection, echoed.build());
    session_messages_.fetch_add(1, std::memory_order_relaxed);
  }

  void Run() {
    // Follow JNetLib's documented convention for each thread using network
    // objects. The main test lifetime remains open until every fixture and
    // bridge object has been destroyed.
    SocketLibrary thread_socket_library;
    if (!thread_socket_library.is_open()) {
      thread_socket_error_.store(thread_socket_library.error(), std::memory_order_release);
      return;
    }
    JNL_IConnection* accepted = nullptr;
    while (!stop_.load(std::memory_order_acquire) && accepted == nullptr) {
      accepted = listener_->get_connect(1 << 20, 1 << 20);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (accepted == nullptr) return;
    Net_Connection connection;
    connection.attach(accepted);
    mpb_server_auth_challenge challenge;
    challenge.protocol_version = PROTO_VER_CUR;
    challenge.server_caps = 2 << 8;
    for (std::size_t i = 0; i < sizeof(challenge.challenge); ++i)
      challenge.challenge[i] = static_cast<unsigned char>(i + 1U);
    Send(&connection, challenge.build());

    bool room_published = false;
    bool participant_left = false;
    bool participant_rejoined = false;
    bool channel_changed = false;
    bool initial_timing_published = false;
    std::uint64_t applied_timing_revision = 0U;
    while (!stop_.load(std::memory_order_acquire)) {
      int wants_sleep = 1;
      Net_Message* raw = connection.Run(&wants_sleep);
      if (raw != nullptr) {
        raw->addRef();
        switch (raw->get_type()) {
          case MESSAGE_CLIENT_AUTH_USER: {
            mpb_client_auth_user auth;
            if (!auth.parse(raw) && !room_published) {
              PublishRoom(&connection);
              room_published = true;
              initial_timing_published =
                  !defer_initial_timing_.load(std::memory_order_acquire);
            }
            break;
          }
          case MESSAGE_CLIENT_UPLOAD_INTERVAL_BEGIN: {
            mpb_client_upload_interval_begin upload;
            if (!upload.parse(raw)) {
              upload_begins_.fetch_add(1, std::memory_order_relaxed);
              if (upload.fourcc != 0 && upload.chidx >= 0 && upload.chidx < 3)
                std::memcpy(
                    channel_guids_[static_cast<std::size_t>(upload.chidx)].data(),
                    upload.guid, 16);
              if (upload.fourcc != 0 && upload.chidx >= 0 && upload.chidx < 3)
                channel_guid_valid_[static_cast<std::size_t>(upload.chidx)] = true;
              EchoBegin(&connection, upload);
            }
            break;
          }
          case MESSAGE_CLIENT_SET_CHANNEL_INFO: {
            channel_updates_.fetch_add(1, std::memory_order_relaxed);
            mpb_client_set_channel_info channels;
            const char* name = nullptr;
            short volume = 0;
            int pan = 0;
            int flags = 0;
            if (!channels.parse(raw) && channels.parse_get_rec(0, &name, &volume, &pan, &flags) > 0 &&
                volume != echoed_live_send_volume_) {
              echoed_live_send_volume_ = volume;
              mpb_server_userinfo_change_notify users;
              users.build_add_rec(1, 0, volume, 0, 0, "peer", "Normal");
              Send(&connection, users.build());
            }
            break;
          }
          case MESSAGE_CLIENT_UPLOAD_INTERVAL_WRITE: {
            mpb_client_upload_interval_write upload;
            if (!upload.parse(raw)) {
              EchoWrite(&connection, upload);
              // Upload messages do not carry a channel index, so associate
              // them with the most recent begin GUID.
              for (int channel = 0; channel < 3; ++channel) {
                if (channel_guid_valid_[static_cast<std::size_t>(channel)] &&
                    std::memcmp(upload.guid,
                        channel_guids_[static_cast<std::size_t>(channel)].data(), 16) == 0) {
                  if (channel == 0) normal_uploads_.fetch_add(1, std::memory_order_relaxed);
                  if (channel == 1) {
                    latest_voice_upload_block_.store(
                        current_audio_block_.load(std::memory_order_acquire),
                        std::memory_order_release);
                    if (voice_uploads_.fetch_add(1, std::memory_order_relaxed) == 0)
                      first_voice_upload_block_.store(
                          current_audio_block_.load(std::memory_order_acquire),
                          std::memory_order_release);
                  }
                  if (channel == 2) session_uploads_.fetch_add(1, std::memory_order_relaxed);
                }
              }
            }
            break;
          }
          case MESSAGE_CHAT_MESSAGE: {
            mpb_chat_message message;
            if (!message.parse(raw)) EchoSessionMessage(&connection, &message);
            break;
          }
          default:
            break;
        }
        raw->releaseRef();
      }
      const int audio_block = current_audio_block_.load(std::memory_order_acquire);
      const std::uint64_t timing_revision =
          timing_revision_.load(std::memory_order_acquire);
      const bool timing_released =
          !defer_initial_timing_.load(std::memory_order_acquire) ||
          initial_timing_released_.load(std::memory_order_acquire);
      if (room_published && timing_released &&
          (!initial_timing_published || timing_revision != applied_timing_revision)) {
        mpb_server_config_change_notify config;
        config.beats_minute = requested_bpm_.load(std::memory_order_relaxed);
        config.beats_interval = requested_bpi_.load(std::memory_order_relaxed);
        Send(&connection, config.build());
        initial_timing_published = true;
        applied_timing_revision = timing_revision;
      }
      if (room_published && !participant_left && audio_block >= 2200) {
        PublishPresence(&connection, false, "Normal");
        participant_left = true;
      }
      if (room_published && participant_left && !participant_rejoined && audio_block >= 2240) {
        PublishPresence(&connection, true, "Normal-Rejoined");
        participant_rejoined = true;
      }
      if (room_published && participant_rejoined && !channel_changed && audio_block >= 2300) {
        PublishPresence(&connection, true, "Normal-Renamed");
        channel_changed = true;
      }
      if (connection.GetStatus() != 0) break;
      if (wants_sleep) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }

  std::unique_ptr<JNL_Listen> listener_;
  std::thread thread_;
  std::atomic_bool stop_{false};
  int port_ = 0;
  int listener_error_ = 0;
  int listener_error_port_ = 0;
  std::atomic<int> thread_socket_error_{0};
  std::array<std::array<unsigned char, 16>, 3> channel_guids_{};
  std::array<bool, 3> channel_guid_valid_{};
  std::array<unsigned char, 16> mirror_voice_guid_{};
  bool mirror_voice_guid_valid_ = false;
  std::atomic<int> normal_uploads_{0};
  std::atomic<int> voice_uploads_{0};
  std::atomic<int> session_uploads_{0};
  std::atomic<int> session_messages_{0};
  std::atomic<int> bpm_votes_{0};
  std::atomic<int> bpi_votes_{0};
  std::atomic<int> upload_begins_{0};
  std::atomic<int> channel_updates_{0};
  short echoed_live_send_volume_ = 0;
  std::atomic<int> presence_updates_{0};
  std::atomic<int> current_audio_block_{-1};
  std::atomic<int> first_voice_upload_block_{-1};
  std::atomic<int> latest_voice_upload_block_{-1};
  std::atomic<int> requested_bpm_{120};
  std::atomic<int> requested_bpi_{1};
  std::atomic<std::uint64_t> timing_revision_{0U};
  std::atomic_bool defer_initial_timing_{false};
  std::atomic_bool initial_timing_released_{false};
};

}  // namespace

#if defined(__APPLE__)
extern "C" void* malloc(std::size_t size) {
  CountCAllocation();
  return malloc_zone_malloc(malloc_default_zone(), size);
}
extern "C" void* calloc(std::size_t count, std::size_t size) {
  CountCAllocation();
  return malloc_zone_calloc(malloc_default_zone(), count, size);
}
extern "C" void* realloc(void* memory, std::size_t size) {
  CountCAllocation();
  return malloc_zone_realloc(malloc_default_zone(), memory, size);
}
extern "C" void free(void* memory) { malloc_zone_free(malloc_default_zone(), memory); }
#endif

void* operator new(std::size_t size) {
  CountAllocation();
  if (void* memory = std::malloc(size)) return memory;
  throw std::bad_alloc();
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete[](void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
void operator delete[](void* memory, std::size_t) noexcept { std::free(memory); }

static bool CheckLoopTransport() {
  constexpr double block = 512.0 / 48000.0;
  mrninjam::format::clap::SessionTransport clock;
  const auto step = [&](double position, double start = 0., double end = 8., bool play = true) {
    mrninjam::core::HostTransportState h{play, false, position, start, end};
    clock.Advance(h, block, 48000.);
    return h;
  };
  // Captured CLAP endpoint and VST3 loop-start sequences.
  for (double reported : {8., 0.}) {
    step(7.989333333448);
    const auto wrap = step(reported);
    const auto next = step(0.010666666552);
    if (wrap.position_seconds != 0 || !wrap.seeked || next.seeked) return false;
  }
  // When a callback straddles the wrap, the bridge already rendered the
  // first 424 frames. Some hosts report the next position on the old pass.
  for (int offset : {1, 127, 424, 511}) {
    for (double start : {0., 2.}) {
      const double over = offset / 48000.;
      step(8. + over - block, start);
      const auto resumed = step(8. + over, start);
      if (std::abs(resumed.position_seconds - start - over) * 48000. > 0.5 ||
          resumed.seeked || step(start + over + block, start).seeked) return false;
      step(8. + over - block, start);
      if (step(8. + over + 0.1, start).position_seconds < 8.) return false;
    }
  }
  step(8. - block, 2.);
  if (step(8., 2.).position_seconds != 2.) return false;
  step(3.);
  if (step(8.).position_seconds != 8.) return false;
  step(8. - block);
  if (step(8., 1.).position_seconds != 8.) return false;
  step(8. - block);
  if (step(8., -1., -1.).position_seconds != 8.) return false;
  step(8. - block);
  if (step(8., 0., 8., false).position_seconds != 8. || step(8.).position_seconds != 8.)
    return false;
  step(8. - block);
  const double last = 8. - 1. / 48000.;
  return step(last).position_seconds == last && !step(511. / 48000.).seeked;
}

static int CheckRecordingLoopback(bool voice_test, FixtureServer& server,
                                  mrninjam::core::NinjamBridge& bridge,
                                  mrninjam::core::ConnectionSettings settings,
                                  const std::filesystem::path& recordings_root) {
  // Use the actual loopback codec worker. Preloading packets directly into
  // the callback FIFO would bypass the producer's queue limit.
  constexpr int voice_blocks = 440;
  std::array<std::array<float, 512>, 6> inputs{};
  std::array<const float*, 6> input_ptrs{};
  for (std::size_t i = 0; i < inputs.size(); ++i) input_ptrs[i] = inputs[i].data();
  std::array<float, 512> output_left{}, output_right{};
  double position = 0.0;
  double voice_peak = 0.0;
  bridge.SetMetronomeEnabled(false);
  bridge.SetLocalMonitorMaster(0.0);
  unsigned noise = 1U;
  int first_signal = -1;
  int measured = 0;
  int empty_tails = 0;
  const auto run_blocks = [&](int blocks) {
    for (int block = 0; block < blocks; ++block) {
      for (int frame = 0; frame < 512; ++frame) {
        const double time = position + frame / 48000.0;
        for (auto& input : inputs) {
          noise = noise * 1664525U + 1013904223U;
          input[static_cast<std::size_t>(frame)] = static_cast<float>(
              0.15 * std::sin(time * 440.0 * 6.283185307) +
              0.05 * (static_cast<double>(noise >> 16U) / 32768.0 - 1.0));
        }
      }
      if (!bridge.ProcessAudio(input_ptrs.data(), input_ptrs.size(), output_left.data(),
              output_right.data(), 512U, 1.0F, false, {true, false, position})) return false;
      position += 512.0 / 48000.0;
      bridge.MainThreadTick();
      if (voice_test) {
        for (int channel : {0, 2, 3})
          bridge.SetRemoteUserChannelMonitorMuted(0, channel, true);
        voice_peak = std::max(voice_peak, bridge.GetRemoteUserChannelMonitorPeakLevel(0, 1));
        if (block >= 60) {
          const auto audible = [](float x) { return std::fabs(x) > 1.e-6F; };
          if (std::any_of(output_left.begin(), output_left.begin() + 256, audible)) {
            if (first_signal < 0) first_signal = block;
            ++measured;
            if (std::none_of(output_left.begin() + 256, output_left.end(), audible))
              ++empty_tails;
          }
        }
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(11));
    }
    return true;
  };
  if (!run_blocks(voice_test ? voice_blocks : 180)) return 6;
  if (voice_test) {
    const auto depth = bridge.GetRealtimePipelineDiagnostics().voice_peak_queued_packets;
    std::cerr << "Voice first=" << first_signal << " peak=" << voice_peak
              << " depth=" << depth << " empty second halves " << empty_tails
              << "/" << measured << '\n';
    // Allow brief codec startup and network scheduling jitter. Sustained
    // whole-block gaps must not mask the half-block regression.
    if (measured < 240 || measured < (voice_blocks - first_signal) * 9 / 10 ||
        empty_tails > measured / 20 || depth > 10U || depth < 8U)
      return 6;
  } else {
    namespace fs = std::filesystem;
    FixtureServer reconnect;
    if (!reconnect.Start()) return 7;
    const fs::path stems = bridge.GetWavStemExportDirectory();
    const auto raw1 = bridge.GetMultitrackCaptureDirectory();
    bridge.SetConnectRequested(false);
    if (!WaitFor(std::chrono::seconds(5), [&] {
          return !bridge.IsConnected() && !bridge.IsWavStemExportActive();
        }, [&] { bridge.MainThreadTick(); })) return 7;
    const auto read = [](const fs::path& file) {
      std::ifstream stream(file, std::ios::binary);
      return std::string(std::istreambuf_iterator<char>(stream), {});
    };
    const auto remote = [&](const std::string& prefix) {
      for (const auto& entry : fs::directory_iterator(stems))
        if (entry.path().extension() == ".wav" &&
            entry.path().filename().string().find(prefix) != std::string::npos)
          return entry.path();
      return fs::path{};
    };
    const auto first = remote("_remote-");
    const auto bytes = read(first);
    if (bytes.empty()) { std::cerr << "Missing first export\n"; return 7; }
    server.Stop();
    settings.host = "127.0.0.1:" + std::to_string(reconnect.port());
    bridge.ApplyConnectionSettings(settings);
    bridge.SetConnectRequested(true);
    if (!WaitFor(std::chrono::seconds(5), [&] { return bridge.IsConnected(); },
                 [&] { bridge.MainThreadTick(); }) || !run_blocks(240)) return 7;
    const auto raw2 = bridge.GetMultitrackCaptureDirectory();
    bridge.SetRecordingRequested(false);
    if (!WaitFor(std::chrono::seconds(5), [&] { return !bridge.IsWavStemExportActive(); },
                 [&] { bridge.MainThreadTick(); })) return 7;
    if (read(first) != bytes) { std::cerr << "Reconnect overwrote first stem\n"; return 7; }
    const auto second = remote("_remote-seg2-");
    if (second.empty() || raw1 == raw2 || stems != bridge.GetWavStemExportDirectory()) {
      std::cerr << "Missing independent second segment\n";
      return 7;
    }
    const auto second_bytes = read(second);
    // Simulate a conflicting final WAV and a partial from another writer.
    // A failed automatic export must not delete the unconverted RAW source.
    const auto partial = fs::path(first.string() + ".partial");
    std::ofstream(partial) << "other writer";
    std::ofstream(first) << "existing stem";
    auto collision = mrninjam::core::RemixStemExportOptions{};
    collision.output_directory = stems.string();
    collision.filename_timestamp = stems.filename().string().substr(10, 15);
    collision.filename_scope = "remote";
    collision.include_local_tracks = false;
    collision.use_output_directory_directly = true;
    collision.track_number_offset = 3;
    collision.preserve_session_directory = false;
    mrninjam::core::RemixStemExporter exporter;
    if (!exporter.Start(raw1, collision)) return 7;
    exporter.Wait();
    if (read(first) != "existing stem" || read(partial) != "other writer" ||
        !fs::exists(fs::path(raw1) / "clipsort.log") || exporter.GetProgress().succeeded) {
      std::cerr << "Conflicting automatic export damaged existing files\n";
      return 7;
    }
    fs::remove(partial);
    fs::remove(first);
    fs::remove(second);
    const auto repairs = mrninjam::core::ScanInterruptedTakes(recordings_root.string());
    for (const auto& repair : repairs) {
      for (const auto& raw : repair.raw_directories) {
        if (!exporter.Start(raw, repair.options)) return 7;
        exporter.Wait();
      }
    }
    if (read(first) != bytes || read(second) != second_bytes || second_bytes.empty()) {
      std::cerr << "Recovery did not reproduce both segments\n";
      return 7;
    }
  }
  return 0;
}

int main(int argc, char** argv) try {
#if defined(_WIN32)
  // This synthetic host schedules audio and network work with short sleeps.
  // A coarse Windows timer can put an entire refill after the next callback.
  struct TimerResolution {
    bool active = timeBeginPeriod(1) == TIMERR_NOERROR;
    ~TimerResolution() { if (active) timeEndPeriod(1); }
  } timer;
#endif
  if (!CheckLoopTransport()) {
    std::cerr << "Session loop transport mismatch\n";
    return 5;
  }
  using mrninjam::core::ConnectionSettings;
  using mrninjam::core::NinjamBridge;
  // This guard is constructed before, and therefore destroyed after, every
  // fixture server and bridge client that owns a JNetLib socket.
  SocketLibrary socket_library;
  if (!socket_library.is_open()) {
    std::cerr << "failed to initialise JNetLib socket library error="
              << socket_library.error() << " ("
              << std::system_category().message(socket_library.error()) << ")\n";
    return 1;
  }
  const auto test_started = std::chrono::steady_clock::now();
  auto phase_started = test_started;
  auto report_phase = [&](const char* name) {
    const auto now = std::chrono::steady_clock::now();
    const auto total_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        now - test_started).count();
    const auto phase_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        now - phase_started).count();
    std::cerr << "connected_fixture phase=" << name
              << " total_ms=" << total_ms
              << " phase_ms=" << phase_ms << std::endl;
    phase_started = now;
  };
  FixtureServer server;
  FixtureServer secondary_server;
  secondary_server.SetTiming(120, 8);
  secondary_server.DeferInitialTiming();
  if (!server.Start() || !secondary_server.Start()) {
    std::cerr << "failed to start in-process NINJAM fixture\n";
    return 1;
  }
  report_phase("fixtures-started");

  const auto recordings_root = std::filesystem::temp_directory_path() /
      ("mrninjam-phase2-" + std::to_string(
          std::chrono::steady_clock::now().time_since_epoch().count()));
  std::filesystem::create_directories(recordings_root);
#if defined(_WIN32)
  _putenv_s("MRNINJAM_CONNECTION_CONFIG_PATH", (recordings_root / "fixture.cfg").string().c_str());
  _putenv_s("MRNINJAM_DEBUG_LOG", "1");
  _putenv_s("MRNINJAM_DEBUG_LOG_PATH",
            (recordings_root / "diagnostics.log").string().c_str());
#else
  setenv("MRNINJAM_CONNECTION_CONFIG_PATH", (recordings_root / "fixture.cfg").string().c_str(), 1);
  setenv("MRNINJAM_DEBUG_LOG", "1", 1);
  setenv("MRNINJAM_DEBUG_LOG_PATH",
         (recordings_root / "diagnostics.log").string().c_str(), 1);
#endif
  // Release both clients and their file handles before deleting the fixture.
  struct Cleanup {
    std::filesystem::path root;
    bool enabled = false;
    ~Cleanup() {
      if (!enabled || std::getenv("MRNINJAM_KEEP_CONNECTED_FIXTURE")) return;
      std::error_code error;
      std::filesystem::remove_all(root, error);
      if (error) std::cerr << "Fixture cleanup: " << error.message() << '\n';
    }
  } cleanup{recordings_root};
  NinjamBridge bridge;
  NinjamBridge secondary_bridge;
  ConnectionSettings settings;
  settings.host = "127.0.0.1:" + std::to_string(server.port());
  settings.user = "fixture";
  settings.pass = "fixture";
  settings.recordings_path = recordings_root.string();
  bridge.ApplyConnectionSettings(settings);
  ConnectionSettings secondary_settings = settings;
  secondary_settings.host = "127.0.0.1:" + std::to_string(secondary_server.port());
  secondary_settings.recordings_path = (recordings_root / "unused").string();
  secondary_bridge.ApplyConnectionSettings(secondary_settings);
  if (!bridge.Initialize(48000.0) || !bridge.Activate(512U) || !bridge.StartProcessing() ||
      !secondary_bridge.Initialize(48000.0) || !secondary_bridge.Activate(512U) ||
      !secondary_bridge.StartProcessing()) {
    std::cerr << "bridge preparation failed\n";
    return 2;
  }
  report_phase("bridges-prepared");
  bridge.SetActiveDawInputChannelCount(6);
  auto routes = std::array<mrninjam::core::LocalInputRouteConfig,
                           NinjamBridge::kMaxSupportedLocalInputPairs>{};
  for (int index = 0; index < 3; ++index) {
    auto& route = routes[static_cast<std::size_t>(index)];
    route.configured = true;
    route.enabled = true;
    route.source_pair_index = index;
    route.source_channel_index = index * 2;
    route.source_channel_count = 2;
    route.name = index == 0 ? "Normal" : index == 1 ? "Voice" : "Session";
    route.channel_mode = index;
    route.bitrate = 64;
    route.send_level = 0.5;
  }
  bridge.ReplaceLocalInputRoutes(routes);
  secondary_bridge.SetActiveDawInputChannelCount(6);
  secondary_bridge.ReplaceLocalInputRoutes(routes);
  bridge.SetMultitrackCaptureEnabled(true);
  bridge.SetWavStemExportEnabled(true);
  bridge.SetRecordingRequested(true);
  bridge.SetConnectRequested(true);
  secondary_bridge.SetConnectRequested(true);
  mrninjam::core::ResetRealtimeDebugLogViolationCount();

  const bool initially_connected = WaitFor(std::chrono::seconds(5), [&] {
    return bridge.IsConnected() && secondary_bridge.IsConnected();
  }, [&] {
    bridge.MainThreadTick();
    secondary_bridge.MainThreadTick();
  });
  if (!initially_connected) {
    std::cerr << "fixture client did not connect server_thread_socket_error="
              << server.thread_socket_error()
              << " secondary_thread_socket_error="
              << secondary_server.thread_socket_error() << '\n';
    return 3;
  }
  report_phase("initial-connect");
  if (argc == 2) {
    const auto result = CheckRecordingLoopback(std::string(argv[1]) == "voice",
                                                server, bridge, settings, recordings_root);
    bridge.SetRecordingRequested(false);
    bridge.Deactivate();
    secondary_bridge.Deactivate();
    cleanup.enabled = result == 0;
    return result;
  }

  secondary_bridge.MainThreadTick();
  if (secondary_bridge.HasSessionProposalSyncedForConnection()) {
    std::cerr << "proposal synchronized before the server timing message\n";
    return 5;
  }
  std::uint64_t cache_bytes = 0;
  bool storage_error = false;
  if (!secondary_bridge.GetPlaybackRoot(cache_bytes, storage_error).empty()) return 5;
  secondary_settings.recordings_path = recordings_root.string();
  secondary_bridge.ApplyConnectionSettings(secondary_settings);
  secondary_server.ReleaseInitialTiming();

  constexpr int kMaximumFrames = 512;
  std::array<std::array<float, kMaximumFrames>, 6> inputs{};
  std::array<float, kMaximumFrames> output_left{};
  std::array<float, kMaximumFrames> output_right{};
  std::array<float, kMaximumFrames> secondary_left{};
  std::array<float, kMaximumFrames> secondary_right{};
  std::array<const float*, 6> input_ptrs{};
  for (std::size_t channel = 0; channel < inputs.size(); ++channel)
    input_ptrs[channel] = inputs[channel].data();
  double position = 0.0;
  std::size_t audio_allocations = 0U;
  std::size_t audio_c_allocations = 0U;
  double normal_peak = 0.0;
  double voice_peak = 0.0;
  double second_voice_peak = 0.0;
  double playback_only_peak = 0.0;
  double session_peak = 0.0;
  int first_voice_block = -1;
  int voice_source_block_at_first_output = -1;
  int consecutive_normal_silence = 0;
  int longest_normal_silence = 0;
  bool normal_continuity_armed = false;
  int normal_silence_start_block = -1;
  int longest_normal_silence_block = -1;
  constexpr std::array<int, 6> kVariableFrames = {1, 64, 127, 128, 257, 512};
  report_phase("audio-start");
  for (int block = 0; block < 2500; ++block) {
    if (block == 200) {
      server.SetTiming(160, 4);
    }
    if (block == 1000) {
      bridge.SetRealtimeWorkerPausedForTesting(true);
      report_phase("worker-saturation-start");
    }
    if (block == 2100) {
      // Before the variable-size phase there are only two 128-frame Voice
      // channels. Keep the original low-latency ceiling for those callbacks.
      if (bridge.GetRealtimePipelineDiagnostics().voice_peak_queued_packets > 4U) {
        std::cerr << "Excess Voice backlog at 128 frames\n";
        return 11;
      }
      bridge.SetRealtimeWorkerPausedForTesting(false);
      report_phase("worker-saturation-end");
    }
    server.SetCurrentAudioBlock(block);
    secondary_server.SetCurrentAudioBlock(block);
    const int block_frames = block < 2100
        ? 128
        : kVariableFrames[static_cast<std::size_t>(block) % kVariableFrames.size()];
    for (int frame = 0; frame < block_frames; ++frame) {
      const double time = position + static_cast<double>(frame) / 48000.0;
      for (int channel = 0; channel < 6; ++channel)
        inputs[static_cast<std::size_t>(channel)][static_cast<std::size_t>(frame)] =
            static_cast<float>(0.2 * std::sin(time * (180.0 + channel * 37.0) * 6.283185307));
    }
    const bool seek = block == 500 || block == 2300;
    if (seek) position = 0.0;
    g_allocation_count = 0U;
    g_c_allocation_count = 0U;
    g_measure_allocations = true;
    const bool processed = bridge.ProcessAudio(input_ptrs.data(), input_ptrs.size(),
        output_left.data(), output_right.data(), static_cast<std::size_t>(block_frames),
        1.0F, false,
        {true, seek, position});
    const bool secondary_processed = secondary_bridge.ProcessAudio(
        input_ptrs.data(), input_ptrs.size(), secondary_left.data(), secondary_right.data(),
        static_cast<std::size_t>(block_frames), 1.0F, false,
        {true, seek, position});
    g_measure_allocations = false;
    audio_allocations += g_allocation_count;
    audio_c_allocations += g_c_allocation_count;
    if (!processed || !secondary_processed) {
      std::cerr << "connected audio block failed\n";
      return 4;
    }
    if (block >= 400 && block < 1000) {
      for (int frame = 0; frame < block_frames; ++frame) {
        if (std::fabs(output_left[static_cast<std::size_t>(frame)]) <= 1.0e-7F) {
          if (!normal_continuity_armed) continue;
          if (consecutive_normal_silence == 0) normal_silence_start_block = block;
          longest_normal_silence =
              std::max(longest_normal_silence, ++consecutive_normal_silence);
          if (longest_normal_silence == consecutive_normal_silence)
            longest_normal_silence_block = normal_silence_start_block;
        } else {
          normal_continuity_armed = true;
          consecutive_normal_silence = 0;
        }
      }
    }
    position += static_cast<double>(block_frames) / 48000.0;
    // Deliberately stall the codec worker long enough to saturate the prepared
    // local SPSC ring while the protocol/network service remains connected.
    // The callback must stay bounded and the worker must later account for the
    // dropped duration with silence instead of shortening compressed time.
    bridge.MainThreadTick();
    secondary_bridge.MainThreadTick();
    normal_peak = std::max(normal_peak, bridge.GetRemoteUserChannelMonitorPeakLevel(0, 0));
    const double block_voice = bridge.GetRemoteUserChannelMonitorPeakLevel(0, 1);
    voice_peak = std::max(voice_peak, block_voice);
    second_voice_peak = std::max(second_voice_peak,
        bridge.GetRemoteUserChannelMonitorPeakLevel(0, 3));
    playback_only_peak = std::max(playback_only_peak,
        secondary_bridge.GetRemoteUserChannelMonitorPeakLevel(0, 2));
    session_peak = std::max(session_peak,
        bridge.GetRemoteUserChannelMonitorPeakLevel(0, 2));
    if (block_voice > 0.0 && first_voice_block < 0) {
      first_voice_block = block;
      voice_source_block_at_first_output = server.latest_voice_upload_block();
    }
    // Allow the decoder to refill after accelerated startup before measuring
    // continuity from block 400. Keep the measured interval and stall unchanged.
    if (block >= 368 && block < 1000)
      std::this_thread::sleep_for(std::chrono::milliseconds(3));
    CooperativeSchedule(block);
  }
  report_phase("audio-complete");
  const auto cached_root = (recordings_root / "SessionCache").string();
  if (secondary_bridge.GetPlaybackRoot(cache_bytes, storage_error) != cached_root ||
      !cache_bytes || storage_error || std::filesystem::exists(recordings_root / "unused")) {
    std::cerr << "First Session clip ignored updated recording folder\n";
    return 5;
  }
  secondary_settings.recordings_path = (recordings_root / "later").string();
  secondary_bridge.ApplyConnectionSettings(secondary_settings);
  if (secondary_bridge.GetPlaybackRoot(cache_bytes, storage_error) != cached_root) return 5;
  // Reproduce stopping RAW on the receiver, then replay an earlier passage.
  // A fresh seek must decode from the same cache after the RAW path is cleared.
  secondary_bridge.SetMultitrackCaptureEnabled(true);
  secondary_bridge.SetRecordingRequested(true);
  const auto tick_both = [&] {
    bridge.MainThreadTick();
    secondary_bridge.MainThreadTick();
  };
  if (!WaitFor(std::chrono::seconds(2), [&] {
        return secondary_bridge.IsMultitrackCaptureActive();
      }, tick_both)) return 5;
  secondary_bridge.SetRecordingRequested(false);
  // Stop must retire the archive without waiting for the next UI tick.
  if (secondary_bridge.IsMultitrackCaptureActive()) return 5;
  secondary_bridge.SetMultitrackCaptureEnabled(false);
  double replay_peak = 0.0;
  for (int block = 0; block < 160; ++block) {
    if (!secondary_bridge.ProcessAudio(input_ptrs.data(), input_ptrs.size(),
        secondary_left.data(), secondary_right.data(), 128U, 1.0F, false,
        {true, block == 0, block * 128.0 / 48000.0})) return 5;
    tick_both();
    const auto peak = secondary_bridge.GetRemoteUserChannelMonitorPeakLevel(0, 2);
    if (block > 16) replay_peak = std::max(replay_peak, peak);
    std::this_thread::sleep_for(std::chrono::milliseconds(3));
  }
  if (replay_peak <= 0.0) {
    std::cerr << "Session replay silent after stopping RAW capture\n";
    return 5;
  }
  // With only the remote Session RECORD lane audible, its playback stem
  // must equal the mix, including silence during a stopped transport.
  for (int channel : {0, 1, 3}) {
    secondary_bridge.SetRemoteUserChannelMuted(0, channel, true);
    secondary_bridge.SetRemoteUserChannelMonitorMuted(0, channel, true);
  }
  secondary_bridge.SetSessionCaptureEnabled(true);
  secondary_bridge.SetWavStemExportEnabled(true);
  secondary_bridge.SetRecordingRequested(true);
  tick_both();
  const std::filesystem::path playback_directory = secondary_bridge.GetWavStemExportDirectory();
  std::array<float, 512> zeros{};
  const float* silent_inputs[6] = {};
  for (auto& ptr : silent_inputs) ptr = zeros.data();
  // Compare aligned starts with blocks straddling the loop by 511 and 128
  // frames. Exercise the prepared/streaming handoff and both record lanes.
  constexpr int parked = 2048;
  constexpr int loop = 4608;
  constexpr std::array<int, 4> sizes{512, 128, 257, 64};
  mrninjam::format::clap::SessionTransport playback_clock;
  for (int frame = -parked; frame < loop * 4;) {
    const int offset = frame < 0 ? 0 : frame % loop;
    int count = frame < 0 ? 512 : std::min(loop - offset, sizes[static_cast<std::size_t>(frame / loop)]);
    if (frame == loop - 512) count = 511;
    if (frame == loop - 1) count = 512;
    if (frame == loop * 2 - 129) count = 257;
    // Report the unwrapped continuation immediately after both split blocks.
    const bool late = frame == loop + 511 || frame == loop * 2 + 128;
    mrninjam::core::HostTransportState host{frame >= 0, false,
        (offset + (late ? loop : 0)) / 48000.0, 0.0, loop / 48000.0};
    playback_clock.Advance(host, count / 48000.0, 48000.0);

    if (!secondary_bridge.ProcessAudio(silent_inputs, 6, secondary_left.data(),
          secondary_right.data(), static_cast<std::size_t>(count), 1.0F, false,
          host)) return 5;
    tick_both();
    if (frame == -parked || frame == 0) {
      bool saw_session = false;
      for (const auto& user : secondary_bridge.GetSessionOverview().remote_users) {
        for (const auto& channel : user.channels) {
          const bool session = channel.channel_mode == NinjamBridge::kChannelModeSession;
          saw_session |= session;
          if (channel.session_waiting != (session && frame < 0)) {
            std::cerr << "Session playback prompt disagrees with host transport\n";
            return 5;
          }
        }
      }
      if (!saw_session) return 5;
    }
    std::this_thread::sleep_for(std::chrono::microseconds(count * 22));
    frame += count;
  }
  secondary_bridge.SetRecordingRequested(false);
  if (!WaitFor(std::chrono::seconds(3), [&] {
        return !secondary_bridge.GetSavedRecordingPath().empty();
      }, tick_both)) return 5;
  std::filesystem::path playback_file;
  for (const auto& entry : std::filesystem::directory_iterator(playback_directory))
    if (entry.path().filename().string().starts_with("session-playback-") &&
        entry.path().extension() == ".wav") playback_file = entry.path();
  std::ifstream playback(playback_file, std::ios::binary);
  std::ifstream mix(secondary_bridge.GetSavedRecordingPath(), std::ios::binary);
  playback.seekg(80);
  mix.seekg(80);
  float playback_peak = 0;
  int first_audio = -1;
  std::array<float, loop * 2> reference{};
  for (int i = 0; i < (parked + loop * 4) * 2; ++i) {
    float a, b;
    if (!playback.read(reinterpret_cast<char*>(&a), sizeof(a)) ||
        !mix.read(reinterpret_cast<char*>(&b), sizeof(b)) ||
        a != b || (i < parked * 2 && a != 0)) {
      std::cerr << "Session playback stem mismatch at sample " << i << "\n";
      return 5;
    }
    if (i >= parked * 2) {
      const int sample = i - parked * 2;
      auto& expected = reference[static_cast<std::size_t>(sample % (loop * 2))];
      if (sample < loop * 2) expected = a;
      else if (std::fabs(a - expected) > 0.000001F) {
        std::cerr << "Loop mismatch at frame " << sample / 2 << " expected "
                  << expected << " got " << a << '\n';
        return 5;
      }
    }
    if (first_audio < 0 && std::fabs(a) > 0.00001F) first_audio = i / 2;
    playback_peak = std::max(playback_peak, std::fabs(a));
  }
  if (playback_peak == 0 || playback.peek() != EOF || mix.peek() != EOF) return 5;
  std::cerr << "Session onset after play: " << first_audio - parked << " frames\n";
  if (first_audio < parked || first_audio >= parked + 64) return 5;
  for (int start = 0; start < loop; start += 64) {
    bool signal = false;
    for (int i = start * 2; i < (start + 64) * 2; ++i)
      signal |= std::fabs(reference[static_cast<std::size_t>(i)]) > 0.00001F;
    if (!signal) {
      std::cerr << "Unexpected Session silence at " << start << '\n';
      return 5;
    }
  }
  // Compare the monitor output with a stem that excludes the metronome.
  // A free-running click can otherwise land anywhere in this comparison.
  secondary_bridge.SetMetronomeEnabled(false);
  // A host can also deliver the seek a few frames past zero without
  // providing loop bounds. Do not replay the skipped prefix.
  for (int start : {1, 127, 511}) {
    if (!secondary_bridge.ProcessAudio(silent_inputs, 6, secondary_left.data(),
          secondary_right.data(), 512U, 1.0F, false, {true, true, start / 48000.0})) return 5;
    for (std::size_t j = 0; j < 512; ++j) {
      const auto sample = (static_cast<std::size_t>(start) + j) * 2;
      if (std::fabs(secondary_left[j] - reference[sample]) > 1.e-6F ||
          std::fabs(secondary_right[j] - reference[sample + 1]) > 1.e-6F) {
        std::cerr << "Late loop seek mismatch at " << start << " + " << j
                  << " expected " << reference[sample] << "," << reference[sample+1]
                  << " got " << secondary_left[j] << "," << secondary_right[j] << '\n';
        return 5;
      }
    }
  }
  playback.close();
  mix.close();
  const double updated_actual_bpm = bridge.GetActualSessionBpm();
  const int updated_actual_bpi = bridge.GetActualSessionBpi();
  if (!bridge.HasSessionProposalSyncedForConnection() ||
      std::fabs(bridge.GetSessionBpm() - 120.0) > 0.1 ||
      bridge.GetSessionBpi() != 1) {
    std::cerr << "proposal did not initialise from the joined session bpm="
              << bridge.GetSessionBpm() << " bpi=" << bridge.GetSessionBpi() << '\n';
    return 5;
  }
  if (!secondary_bridge.HasSessionProposalSyncedForConnection() ||
      std::fabs(secondary_bridge.GetSessionBpm() - 120.0) > 0.1 ||
      secondary_bridge.GetSessionBpi() != 8) {
    std::cerr << "first connection retained the 120/32 placeholder bpm="
              << secondary_bridge.GetSessionBpm()
              << " bpi=" << secondary_bridge.GetSessionBpi() << '\n';
    return 5;
  }
  bridge.SubmitTimingVote(updated_actual_bpm, updated_actual_bpi);
  const bool complete_vote_sent = WaitFor(std::chrono::seconds(2), [&] {
    return server.bpm_votes() > 0 && server.bpi_votes() > 0;
  }, [&] {
    bridge.MainThreadTick();
    secondary_bridge.MainThreadTick();
  });
  if (!complete_vote_sent) {
    std::cerr << "transactional timing vote omitted a displayed value bpm_votes="
              << server.bpm_votes() << " bpi_votes=" << server.bpi_votes() << '\n';
    return 5;
  }
  const int bpm_votes_after_complete = server.bpm_votes();
  const int bpi_votes_after_complete = server.bpi_votes();
  bridge.SubmitTimingVote(updated_actual_bpm, updated_actual_bpi + 1);
  const bool bpi_only_vote_sent = WaitFor(std::chrono::seconds(2), [&] {
    return server.bpi_votes() == bpi_votes_after_complete + 1;
  }, [&] {
    bridge.MainThreadTick();
    secondary_bridge.MainThreadTick();
  });
  if (!bpi_only_vote_sent || server.bpm_votes() != bpm_votes_after_complete) {
    std::cerr << "BPI-only edit also submitted BPM bpm_votes="
              << server.bpm_votes() << " bpi_votes=" << server.bpi_votes() << '\n';
    return 5;
  }
  const int bpi_votes_after_bpi_only = server.bpi_votes();
  bridge.SubmitTimingVote(updated_actual_bpm + 1.0, updated_actual_bpi + 1);
  const bool bpm_only_vote_sent = WaitFor(std::chrono::seconds(2), [&] {
    return server.bpm_votes() == bpm_votes_after_complete + 1;
  }, [&] {
    bridge.MainThreadTick();
    secondary_bridge.MainThreadTick();
  });
  if (!bpm_only_vote_sent || server.bpi_votes() != bpi_votes_after_bpi_only) {
    std::cerr << "BPM-only edit also submitted BPI bpm_votes="
              << server.bpm_votes() << " bpi_votes=" << server.bpi_votes() << '\n';
    return 5;
  }
  const auto before_drain = bridge.GetRealtimePipelineDiagnostics();
  const auto drain_target =
      before_drain.local_submitted_frames + before_drain.local_overflow_frames;
  const bool worker_drained = WaitFor(std::chrono::seconds(5), [&] {
    const auto diagnostics = bridge.GetRealtimePipelineDiagnostics();
    return diagnostics.local_processed_frames >= drain_target &&
        server.normal_uploads() > 0 && server.voice_uploads() > 0 &&
        server.session_uploads() > 0;
  }, [&] {
    bridge.MainThreadTick();
    secondary_bridge.MainThreadTick();
  });
  if (!worker_drained) {
    const auto diagnostics = bridge.GetRealtimePipelineDiagnostics();
    std::cerr << "worker drain timeout target=" << drain_target
              << " processed=" << diagnostics.local_processed_frames << '\n';
    return 5;
  }
  // One unchanged stereo Normal send spans several intervals. Comparing
  // the nominal bitrate with the stereo-adjusted bitrate used to rebuild
  // its Vorbis encoder at each boundary.
  const auto creations = bridge.GetRealtimePipelineDiagnostics().normal_encoder_creations;
  if (creations != 1) {
    std::cerr << "expected one persistent stereo Normal encoder, got " << creations << '\n';
    return 5;
  }
  report_phase("worker-drained");

  // Make a trailing overflow deterministic: fill the prepared packet ring,
  // drop a short final tail, then stop producing before the worker resumes.
  // The worker must account for that tail without relying on a later real
  // packet to reveal the timeline gap.
  const auto before_trailing_overflow = bridge.GetRealtimePipelineDiagnostics();
  bridge.SetRealtimeWorkerPausedForTesting(true);
  std::this_thread::sleep_for(std::chrono::milliseconds(10));
  report_phase("trailing-overflow-start");
  for (int block = 0; block < 520; ++block) {
    if (!bridge.ProcessAudio(input_ptrs.data(), input_ptrs.size(),
            output_left.data(), output_right.data(), 1U, 1.0F, false,
            {true, false, position})) {
      std::cerr << "trailing overflow setup block failed\n";
      return 5;
    }
    position += 1.0 / 48000.0;
  }
  const auto trailing_target_diagnostics = bridge.GetRealtimePipelineDiagnostics();
  const auto trailing_drain_target =
      trailing_target_diagnostics.local_submitted_frames +
      trailing_target_diagnostics.local_overflow_frames;
  if (trailing_target_diagnostics.local_overflow_frames <=
          before_trailing_overflow.local_overflow_frames ||
      trailing_target_diagnostics.local_processed_frames >= trailing_drain_target) {
    std::cerr << "trailing overflow setup did not leave an unprocessed tail\n";
    return 5;
  }
  bridge.SetRealtimeWorkerPausedForTesting(false);
  const bool trailing_overflow_drained = WaitFor(std::chrono::seconds(5), [&] {
    return bridge.GetRealtimePipelineDiagnostics().local_processed_frames >=
        trailing_drain_target;
  }, [&] {
    bridge.MainThreadTick();
    secondary_bridge.MainThreadTick();
  });
  if (!trailing_overflow_drained) {
    const auto diagnostics = bridge.GetRealtimePipelineDiagnostics();
    std::cerr << "trailing overflow drain timeout target="
              << trailing_drain_target
              << " processed=" << diagnostics.local_processed_frames << '\n';
    return 5;
  }
  report_phase("trailing-overflow-drained");

  // Output deselection must drain admitted packets even with a stalled worker.
  const auto before_stop = bridge.GetRealtimePipelineDiagnostics().local_processed_frames;
  bridge.SetRealtimeWorkerPausedForTesting(true);
  for (int block = 0; block < 8; ++block) {
    const bool processed = bridge.ProcessAudio(input_ptrs.data(), input_ptrs.size(),
        output_left.data(), output_right.data(), 128U, 1.0F, false,
        {true, true, position});
    if (!processed) {
      std::cerr << "stale-queue setup block failed\n";
      return 5;
    }
    position += 128.0 / 48000.0;
    bridge.MainThreadTick();
  }

  bridge.SetMultitrackCaptureEnabled(false);
  bridge.SetWavStemExportEnabled(false);
  if (bridge.IsMultitrackCaptureActive() ||
      bridge.GetRealtimePipelineDiagnostics().local_processed_frames < before_stop + 8 * 128) {
    std::cerr << "stalled capture failed to drain " << bridge.GetRealtimePipelineDiagnostics().local_processed_frames << "\n";
    return 5;
  }
  // Leave unrecorded packets queued. The next connection must discard them.
  for (int block = 0; block < 8; ++block) {
    if (!bridge.ProcessAudio(input_ptrs.data(), input_ptrs.size(), output_left.data(),
          output_right.data(), 128U, 1.0F, false, {true, true, position})) return 5;
    position += 128.0 / 48000.0;
  }
  bridge.SetConnectRequested(false);
  bridge.SetMultitrackCaptureEnabled(true);
  bridge.SetWavStemExportEnabled(true);
  const bool disconnected = WaitFor(std::chrono::seconds(3), [&] {
    return !bridge.IsConnected();
  }, [&] {
    bridge.MainThreadTick();
  });
  if (!disconnected) {
    std::cerr << "fixture client did not disconnect\n";
    return 5;
  }
  report_phase("disconnected");
  server.Stop();
  report_phase("first-fixture-stopped");
  FixtureServer reconnect_server;
  if (!reconnect_server.Start()) {
    std::cerr << "failed to start reconnect fixture\n";
    return 5;
  }
  settings.host = "127.0.0.1:" + std::to_string(reconnect_server.port());
  bridge.ApplyConnectionSettings(settings);
  bridge.SetConnectRequested(true);
  const bool reconnected = WaitFor(std::chrono::seconds(5), [&] {
    return bridge.IsConnected();
  }, [&] {
    bridge.MainThreadTick();
  });
  if (!reconnected) {
    std::cerr << "fixture client did not reconnect server_thread_socket_error="
              << reconnect_server.thread_socket_error() << '\n';
    return 5;
  }
  report_phase("reconnected");
  bridge.SetRealtimeWorkerPausedForTesting(false);
  // Let a full two-second Voice transfer reach the receiver. Stopping at
  // 0.8 s could leave only identification headers for the recovery test.
  for (int block = 0; block < 1000; ++block) {
    reconnect_server.SetCurrentAudioBlock(block);
    g_allocation_count = 0U;
    g_c_allocation_count = 0U;
    g_measure_allocations = true;
    const bool processed = bridge.ProcessAudio(input_ptrs.data(), input_ptrs.size(),
        output_left.data(), output_right.data(), 128U, 1.0F, false,
        {true, false, position});
    g_measure_allocations = false;
    audio_allocations += g_allocation_count;
    audio_c_allocations += g_c_allocation_count;
    if (!processed) {
      std::cerr << "reconnected audio block failed\n";
      return 5;
    }
    position += 128.0 / 48000.0;
    bridge.MainThreadTick();
    secondary_bridge.MainThreadTick();
    CooperativeSchedule(block, 16);
  }
  report_phase("reconnect-audio-complete");
  const auto peer_attenuation_is = [&](int expected) {
    for (const auto& user : bridge.GetSessionOverview().remote_users) {
      for (const auto& channel : user.channels) {
        if (channel.runtime_channel_index == 0 &&
            channel.live_send_attenuation == expected) return true;
      }
    }
    return false;
  };
  const auto wait_for_attenuation = [&](int expected) {
    return WaitFor(std::chrono::seconds(3), [&] { return peer_attenuation_is(expected); },
                   [&] { bridge.MainThreadTick(); });
  };
  bridge.SetLiveSendAttenuation(0, -120);
  bridge.SetLiveSendAttenuation(-1, mrninjam::core::kLiveSendMute);
  if (!wait_for_attenuation(mrninjam::core::kLiveSendMute)) {
    std::cerr << "Live Send group mute did not round trip through channel metadata\n";
    return 5;
  }
  bridge.SetLiveSendAttenuation(-1, 0);
  if (!wait_for_attenuation(-120)) {
    std::cerr << "Lifting group mute did not restore the channel attenuation\n";
    return 5;
  }
  bridge.SetLiveSendAttenuation(0, 0);
  if (!wait_for_attenuation(0)) {
    std::cerr << "Live Send reset did not restore unity\n";
    return 5;
  }
  const bool interval_valid = bridge.HasSessionIntervalPosition();
  const double interval_progress = bridge.GetSessionIntervalProgress();
  const double actual_bpm = bridge.GetActualSessionBpm();
  const int actual_bpi = bridge.GetActualSessionBpi();
  const auto realtime = bridge.GetRealtimePipelineDiagnostics();
  const int voice_schedule_blocks = first_voice_block >= 0 &&
          voice_source_block_at_first_output >= 0
      ? first_voice_block - voice_source_block_at_first_output
      : -1;
  std::size_t recorded_file_count = 0U;
  for (const auto& entry : std::filesystem::recursive_directory_iterator(recordings_root))
    if (entry.is_regular_file()) ++recorded_file_count;

  const std::filesystem::path completed_multitrack =
      bridge.GetMultitrackCaptureDirectory();
  const auto original_stems = bridge.GetWavStemExportDirectory();
  for (int restart = 0; restart < 3; ++restart) {
    bridge.StopProcessing();
    bridge.MainThreadTick();
    if (!bridge.StartProcessing()) return 5;
    bridge.Reset();
    bridge.MainThreadTick();
    if (original_stems.empty() || original_stems != bridge.GetWavStemExportDirectory() ||
        completed_multitrack != bridge.GetMultitrackCaptureDirectory()) {
      std::cerr << "host restart split the active take\n";
      return 5;
    }
  }
  bridge.StopProcessing();
  bridge.Deactivate();
  std::filesystem::path remote_stem;
  std::filesystem::path local_stem;
  for (const auto& entry : std::filesystem::recursive_directory_iterator(recordings_root)) {
    if (entry.path().extension() != ".wav" ||
        entry.path().parent_path() == playback_directory ||
        entry.path().parent_path() != original_stems) continue;
    const auto name = entry.path().filename().string();
    if (name.find("_remote-") != std::string::npos) remote_stem = entry.path();
    if (name.find("-local-") != std::string::npos) local_stem = entry.path();
  }
  if (remote_stem.empty() || local_stem.empty() ||
      local_stem.parent_path() != original_stems || remote_stem.parent_path() != original_stems ||
      !mrninjam::core::ScanInterruptedTakes(recordings_root.string()).empty()) {
    std::cerr << "capture teardown did not complete the take\n";
    return 5;
  }
  const auto local_partial = std::filesystem::path(local_stem.string() + ".partial");
  std::filesystem::rename(local_stem, local_partial);
  std::filesystem::remove(remote_stem);
  auto recovery = mrninjam::core::ScanInterruptedTakes(recordings_root.string());
  if (recovery.size() != 1 || recovery.front().partials.size() != 1 ||
      std::find(recovery.front().remote_stems.begin(), recovery.front().remote_stems.end(),
                remote_stem.filename().string()) == recovery.front().remote_stems.end() ||
      recovery.front().options.output_directory != local_stem.parent_path().string() ||
      recovery.front().options.recovery_sample_rate != 48000) {
    std::cerr << "recovery did not match the missing remote stem and local partial\n";
    return 5;
  }
  if (!mrninjam::core::FinalizeIncompleteSessionCapture(local_partial.string(), nullptr, nullptr)) {
    std::cerr << "could not repair local stem during recovery\n";
    return 5;
  }
  recovery = mrninjam::core::ScanInterruptedTakes(recordings_root.string());
  mrninjam::core::RemixStemExporter recovery_export;
  if (recovery.size() != 1 || !recovery.front().partials.empty()) {
    std::cerr << "remote-only recovery did not find the take\n";
    return 5;
  }
  auto selected_options = recovery.front().options;
  selected_options.recovery_filenames = {"different-stem.wav"};
  for (const auto& raw : recovery.front().raw_directories) {
    if (!mrninjam::core::FindMissingRemoteStems(raw, selected_options).empty()) {
      std::cerr << "recovery offered an unselected remote stem\n";
      return 5;
    }
    if (!recovery_export.Start(raw, selected_options)) {
      std::cerr << "could not test filtered remote export\n";
      return 5;
    }
    recovery_export.Wait();
    if (std::filesystem::exists(remote_stem)) {
      std::cerr << "recovery exported an unselected remote stem\n";
      return 5;
    }
  }
  selected_options.recovery_filenames = {remote_stem.filename().string()};
  std::vector<std::string> recovered_paths;
  for (const auto& raw : recovery.front().raw_directories) {
    if (mrninjam::core::FindMissingRemoteStems(raw, recovery.front().options).empty()) continue;
    if (!recovery_export.Start(raw, selected_options)) {
      std::cerr << "remote-only recovery did not start\n";
      return 5;
    }
    recovery_export.Wait();
    const auto progress = recovery_export.GetProgress();
    recovered_paths.insert(recovered_paths.end(), progress.recovered_files.begin(),
                           progress.recovered_files.end());
  }
  if (std::find(recovered_paths.begin(), recovered_paths.end(), remote_stem.string()) ==
          recovered_paths.end() ||
      !std::filesystem::is_regular_file(remote_stem) ||
      !std::filesystem::is_regular_file(completed_multitrack / "clipsort.log") ||
      !mrninjam::core::ScanInterruptedTakes(recordings_root.string()).empty() ||
      !bridge.Activate(512U) || !bridge.StartProcessing()) {
    std::cerr << "remote recovery did not recreate the original stem or preserve its source\n";
    return 5;
  }
  std::ifstream clipsort(completed_multitrack / "clipsort.log");
  const std::string clipsort_text{
      std::istreambuf_iterator<char>(clipsort), std::istreambuf_iterator<char>()};
  const bool clipsort_has_interval = clipsort_text.find("interval ") != std::string::npos;
  const bool clipsort_has_remote = clipsort_text.find("user ") != std::string::npos ||
      clipsort_text.find("sessionlog ") != std::string::npos;
  bridge.SetConnectRequested(false);
  secondary_bridge.SetConnectRequested(false);
  const bool final_disconnect = WaitFor(std::chrono::seconds(3), [&] {
    return !bridge.IsConnected() && !secondary_bridge.IsConnected();
  }, [&] {
    bridge.MainThreadTick();
    secondary_bridge.MainThreadTick();
  });
  if (!final_disconnect) {
    std::cerr << "fixture clients did not disconnect during teardown\n";
    return 5;
  }
  report_phase("teardown-disconnected");
  bridge.StopProcessing();
  bridge.Deactivate();
  report_phase("primary-deactivated");
  secondary_bridge.StopProcessing();
  secondary_bridge.Deactivate();
  report_phase("secondary-deactivated");
  reconnect_server.Stop();
  secondary_server.Stop();
  report_phase("fixtures-stopped");
  if (!std::filesystem::is_empty(recordings_root / "SessionCache")) {
    int folders = 0, clips = 0, leases = 0;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(recordings_root / "SessionCache")) {
      if (entry.is_directory()) ++folders;
      if (entry.path().extension() == ".ogg") ++clips;
      if (entry.path().filename() == ".mrninjam-playback-v1") ++leases;
    }
    std::cerr << "Playback data left behind on disconnect folders=" << folders
              << " clips=" << clips << " leases=" << leases << '\n';
    return 5;
  }
  std::error_code cleanup_error;
#if defined(_WIN32)
  _putenv_s("MRNINJAM_DEBUG_LOG", "0");
#else
  setenv("MRNINJAM_DEBUG_LOG", "0", 1);
#endif
  if (std::getenv("MRNINJAM_KEEP_CONNECTED_FIXTURE") == nullptr)
    std::filesystem::remove_all(recordings_root, cleanup_error);
  else
    std::cout << "fixture_recordings=" << recordings_root.string() << '\n';

  if (audio_allocations != 0U) {
    std::cerr << "connected callback allocations=" << audio_allocations << '\n';
    return 5;
  }
  if (mrninjam::core::GetRealtimeDebugLogViolationCount() != 0U) {
    std::cerr << "connected callback diagnostic violations="
              << mrninjam::core::GetRealtimeDebugLogViolationCount() << '\n';
    return 5;
  }
#if defined(__APPLE__)
  if (audio_c_allocations != 0U) {
    std::cerr << "connected callback C allocations=" << audio_c_allocations << '\n';
    return 5;
  }
#endif
  if (server.normal_uploads() == 0 || server.voice_uploads() == 0 ||
      server.session_uploads() == 0) {
    std::cerr << "missing uploads begins=" << server.upload_begins()
              << " channel_updates=" << server.channel_updates()
              << " normal=" << server.normal_uploads()
              << " voice=" << server.voice_uploads()
              << " session=" << server.session_uploads()
              << " interval_valid=" << (interval_valid ? 1 : 0)
              << " interval_progress=" << interval_progress
              << " submitted=" << realtime.local_submitted_frames
              << " processed=" << realtime.local_processed_frames
              << " overflow=" << realtime.local_overflow_frames << '\n';
    return 6;
  }
  if (std::fabs(updated_actual_bpm - 160.0) > 0.1 || updated_actual_bpi != 4) {
    std::cerr << "server timing did not reach the bridge snapshot bpm="
              << updated_actual_bpm << " bpi=" << updated_actual_bpi << '\n';
    return 6;
  }
  if (std::fabs(actual_bpm - 120.0) > 0.1 || actual_bpi != 1) {
    std::cerr << "reconnected session retained stale timing bpm="
              << actual_bpm << " bpi=" << actual_bpi << '\n';
    return 6;
  }
  if (normal_peak <= 0.0 || voice_peak <= 0.0 || second_voice_peak <= 0.0 ||
      first_voice_block < 0) {
    std::cerr << "missing decoded return normal=" << normal_peak
              << " voice=" << voice_peak
              << " voice2=" << second_voice_peak << '\n';
    return 7;
  }
  if (longest_normal_silence >= 64) {
    std::cerr << "normal return contained an interval-boundary gap frames="
              << longest_normal_silence << " block="
              << longest_normal_silence_block << '\n';
    return 7;
  }
  if (!clipsort_has_interval || !clipsort_has_remote) {
    std::cerr << "clipsort metadata omitted interval or remote records path="
              << completed_multitrack.string() << '\n';
    return 7;
  }
  if (playback_only_peak <= 0.0 || secondary_server.session_messages() == 0) {
    std::cerr << "Session Mode silent without recording\n";
    return 1;
  }
  if (session_peak <= 0.0 || server.session_messages() == 0 || recorded_file_count == 0U) {
    std::cerr << "missing session return peak=" << session_peak
              << " messages=" << server.session_messages()
              << " files=" << recorded_file_count << '\n';
    return 8;
  }
  if (realtime.voice_first_schedule_callbacks > 2U) {
    std::cerr << "voice scheduling latency callbacks="
              << realtime.voice_first_schedule_callbacks << '\n';
    return 9;
  }
  if (server.presence_updates() < 3 || realtime.local_overflow_frames == 0U ||
      realtime.local_marker_overflows != 0U || realtime.prepared_memory_bytes == 0U) {
    std::cerr << "coverage failure presence=" << server.presence_updates()
              << " overflow=" << realtime.local_overflow_frames
              << " marker_overflow=" << realtime.local_marker_overflows
              << " memory=" << realtime.prepared_memory_bytes << '\n';
    return 10;
  }
  if (realtime.stale_local_frames == 0U || realtime.stale_local_markers == 0U ||
      realtime.voice_peak_queued_packets > 10U) {
    std::cerr << "generation/pacing failure stale_frames="
              << realtime.stale_local_frames
              << " stale_markers=" << realtime.stale_local_markers
              << " voice_peak_queue=" << realtime.voice_peak_queued_packets << '\n';
    return 11;
  }
  std::cout << "connected_fixture allocations=" << audio_allocations
            << " c_allocations=" << audio_c_allocations
            << " voice_first_block=" << first_voice_block
            << " voice_schedule_blocks=" << voice_schedule_blocks
            << " voice_schedule_callbacks="
            << realtime.voice_first_schedule_callbacks
            << " normal_peak=" << normal_peak
            << " voice_peak=" << voice_peak
            << " voice2_peak=" << second_voice_peak
            << " session_peak=" << session_peak
            << " session_messages=" << server.session_messages()
            << " session_files=" << recorded_file_count
            << " local_submitted=" << realtime.local_submitted_frames
            << " local_processed=" << realtime.local_processed_frames
            << " local_overflow=" << realtime.local_overflow_frames
            << " marker_overflow=" << realtime.local_marker_overflows
            << " stale_local_frames=" << realtime.stale_local_frames
            << " stale_local_markers=" << realtime.stale_local_markers
            << " voice_peak_queue=" << realtime.voice_peak_queued_packets
            << " presence_updates=" << server.presence_updates()
            << " memory_bytes=" << realtime.prepared_memory_bytes
            << " session_underflow=" << realtime.session_underflow_frames
            << " stale_session=" << realtime.stale_session_packets << '\n';
  return 0;
} catch (const std::exception& error) {
  std::cerr << "Connected fixture exception: " << error.what() << '\n';
  return 8;
}
