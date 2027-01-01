#include "mrninjam/core/ninjam_bridge.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <limits>
#include <new>

#include "mrninjam/core/debug_log.h"
#include "mrninjam/core/connection_config.h"
#include "mpb.h"

#if !defined(MRNINJAM_HAS_NJCLIENT_RUNTIME)
#define MRNINJAM_HAS_NJCLIENT_RUNTIME 0
#endif

#if MRNINJAM_HAS_NJCLIENT_RUNTIME
#include "jnetlib/util.h"
#include "mrninjam/core/njclient_extended.h"
#endif

namespace mrninjam::core {
namespace {

constexpr std::uint64_t kConnectAttemptTimeoutMs = 30ULL * 1000ULL;
constexpr std::uint64_t kReconnectRetryIntervalMs = 1000ULL;
constexpr std::uint64_t kReconnectCooldownMs = 250ULL;
constexpr std::uint64_t kSessionBpmVoteDebounceMs = 250ULL;
constexpr std::uint64_t kSessionBpiVoteDebounceMs = 250ULL;
constexpr std::uint64_t kDeferredDisconnectDelayMs = 150ULL;
constexpr std::uint64_t kLevelDiagnosticsLogIntervalMs = 1000ULL;
constexpr std::size_t kSessionFeedMaxLines = 256;
constexpr float kUpstreamMetronomeDefaultGain = 0.5f;
constexpr std::uint32_t kLifecycleStarted = 1U << 0U;
constexpr std::uint32_t kLifecycleStopped = 1U << 1U;
constexpr std::uint32_t kLifecycleReset = 1U << 2U;
int EncodeOutputRoute(const int route) {
  const int clamped = std::clamp(route, 0, NinjamBridge::kMaximumOutputRoute);
  if (clamped < NinjamBridge::kStereoOutputRouteCount) return clamped * 2;
  return 1024 | (clamped - NinjamBridge::kMonoOutputRouteBase);
}

int DecodeOutputRoute(const int upstream_channel) {
  if ((upstream_channel & 1024) != 0)
    return std::clamp((upstream_channel & 1023) + NinjamBridge::kMonoOutputRouteBase,
                      NinjamBridge::kMonoOutputRouteBase,
                      NinjamBridge::kMaximumOutputRoute);
  return std::clamp(upstream_channel / 2, 0,
                    NinjamBridge::kStereoOutputRouteCount - 1);
}

int ChannelModeFlags(const int mode) {
  if (mode == NinjamBridge::kChannelModeVoiceChat)
    return 2;
  if (mode == NinjamBridge::kChannelModeSession)
    return 4;
  return 0;
}

int RouteSourceStart(const LocalInputRouteConfig& route) {
  return route.source_channel_index >= 0 ? route.source_channel_index
                                         : route.source_pair_index * 2;
}

int RouteSourceCount(const LocalInputRouteConfig& route) {
  return std::clamp(route.source_channel_count, 1, 2);
}

std::string BuildInputSourceLabel(const LocalInputRouteConfig& route) {
  const int first = RouteSourceStart(route) + 1;
  if (RouteSourceCount(route) == 1)
    return "Input " + std::to_string(first);
  return "Input " + std::to_string(first) + "/" + std::to_string(first + 1);
}

bool SourceRangesOverlap(const int first_start, const int first_count,
                         const int second_start, const int second_count) {
  return first_start < second_start + second_count &&
         second_start < first_start + first_count;
}

int ClampAvailableInputPairCount(const int channel_count) {
  return std::clamp(channel_count / 2, 1, NinjamBridge::kMaxSupportedLocalInputPairs);
}

bool HasSameLocalChannelTopology(
    const std::array<LocalInputRouteConfig, NinjamBridge::kMaxSupportedLocalInputPairs>& lhs,
    const std::array<LocalInputRouteConfig, NinjamBridge::kMaxSupportedLocalInputPairs>& rhs) {
  return std::equal(lhs.begin(),
                    lhs.end(),
                    rhs.begin(),
                    rhs.end(),
                    [](const LocalInputRouteConfig& left, const LocalInputRouteConfig& right) {
                      return left.HasSameTransmitTopology(right);
                    });
}

double ReadEnvDoubleOrDefault(const char* key, const double fallback) {
  const char* value = std::getenv(key);
  if (value == nullptr || value[0] == '\0') {
    return fallback;
  }
  char* end = nullptr;
  const double parsed = std::strtod(value, &end);
  if (end == value || !std::isfinite(parsed)) {
    return fallback;
  }
  return parsed;
}

int ReadEnvIntOrDefault(const char* key, const int fallback) {
  const char* value = std::getenv(key);
  if (value == nullptr || value[0] == '\0') {
    return fallback;
  }
  char* end = nullptr;
  const long parsed = std::strtol(value, &end, 10);
  if (end == value) {
    return fallback;
  }
  while (*end == ' ' || *end == '\t') {
    ++end;
  }
  if (*end != '\0') {
    return fallback;
  }
  return static_cast<int>(parsed);
}

bool ReadEnvBoolOrDefault(const char* key, const bool fallback) {
  const char* value = std::getenv(key);
  if (value == nullptr || value[0] == '\0') {
    return fallback;
  }
  if (std::strcmp(value, "1") == 0 || std::strcmp(value, "true") == 0 ||
      std::strcmp(value, "TRUE") == 0 || std::strcmp(value, "yes") == 0 ||
      std::strcmp(value, "YES") == 0 || std::strcmp(value, "on") == 0 ||
      std::strcmp(value, "ON") == 0) {
    return true;
  }
  if (std::strcmp(value, "0") == 0 || std::strcmp(value, "false") == 0 ||
      std::strcmp(value, "FALSE") == 0 || std::strcmp(value, "no") == 0 ||
      std::strcmp(value, "NO") == 0 || std::strcmp(value, "off") == 0 ||
      std::strcmp(value, "OFF") == 0) {
    return false;
  }
  return fallback;
}

int RoundedSessionBpm(const double value) {
  return static_cast<int>(std::lround(value));
}

int RoundedSessionBpi(const int value) {
  return value;
}

std::uint64_t MonotonicNowMs() {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count());
}

std::uint32_t FloatToBits(const float value) {
  return std::bit_cast<std::uint32_t>(value);
}

float BitsToFloat(const std::uint32_t bits) {
  return std::bit_cast<float>(bits);
}

void AccumulatePeakAtomic(std::atomic<std::uint32_t>* target, const float peak) {
  const float clamped_peak = std::isfinite(peak) && peak > 0.0f ? peak : 0.0f;
  std::uint32_t current = target->load(std::memory_order_relaxed);
  while (BitsToFloat(current) < clamped_peak &&
         !target->compare_exchange_weak(current,
                                        FloatToBits(clamped_peak),
                                        std::memory_order_relaxed,
                                        std::memory_order_relaxed)) {
  }
}

float ExchangePeakAtomic(std::atomic<std::uint32_t>* target) {
  return BitsToFloat(target->exchange(0, std::memory_order_acq_rel));
}

float ComputePeakStereo(const float* left, const float* right, const std::size_t frame_count) {
  float peak = 0.0f;
  for (std::size_t frame = 0; frame < frame_count; ++frame) {
    peak = std::max(peak, std::fabs(left[frame]));
    peak = std::max(peak, std::fabs(right[frame]));
  }
  return peak;
}

const char* ConnectionStateName(const int state) {
  switch (state) {
    case NinjamBridge::kConnectionStateUnavailable:
      return "Unavailable";
    case NinjamBridge::kConnectionStateDisconnected:
      return "Disconnected";
    case NinjamBridge::kConnectionStateConnecting:
      return "Connecting";
    case NinjamBridge::kConnectionStateConnected:
      return "Connected";
    case NinjamBridge::kConnectionStateInvalidAuth:
      return "InvalidAuth";
    case NinjamBridge::kConnectionStateCantConnect:
      return "CantConnect";
    default:
      return "Unknown";
  }
}

const char* LastFailureName(const int reason) {
  switch (reason) {
    case NinjamBridge::kLastFailureNone:
      return "None";
    case NinjamBridge::kLastFailureInvalidAuth:
      return "InvalidAuth";
    case NinjamBridge::kLastFailureCantConnect:
      return "CantConnect";
    default:
      return "Unknown";
  }
}

const char* TransmitModeName(const int mode) {
  return mode == NinjamBridge::kTransmitModeMono ? "Mono" : "Stereo";
}

std::string SanitizeCaptureToken(const std::string& value, const char* fallback) {
  std::string sanitized;
  sanitized.reserve(value.size());
  for (const char raw_character : value) {
    const auto ch = static_cast<unsigned char>(raw_character);
    if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')) {
      sanitized.push_back(static_cast<char>(ch));
    } else if (ch == '-' || ch == '_' || ch == '.') {
      sanitized.push_back(static_cast<char>(ch));
    } else {
      sanitized.push_back('_');
    }
  }
  if (sanitized.empty()) {
    sanitized = fallback;
  }
  return sanitized;
}

std::string BuildCaptureTimestampToken() {
  const std::time_t now = std::time(nullptr);
  std::tm local_time{};
#if defined(_WIN32)
  localtime_s(&local_time, &now);
#else
  localtime_r(&now, &local_time);
#endif
  char buffer[32];
  std::strftime(buffer, sizeof(buffer), "%Y%m%d-%H%M%S", &local_time);
  return buffer;
}

std::string BuildMultitrackSessionDirectoryName(const std::string& host_name,
                                                const std::string& user_name) {
  return "multitrack-" + BuildCaptureTimestampToken() + "-" +
         SanitizeCaptureToken(user_name, "anonymous") + "-" +
         SanitizeCaptureToken(host_name, "session") + ".ninjam";
}

std::string CreateMultitrackSessionDirectory(const std::string& recordings_root,
                                             const std::string& host_name,
                                             const std::string& user_name) {
  namespace fs = std::filesystem;
  const fs::path root_path =
      recordings_root.empty() ? fs::path(GetDefaultSessionCaptureDirectory())
                              : fs::path(recordings_root);
  const fs::path base = root_path / BuildMultitrackSessionDirectoryName(host_name, user_name);
  for (int suffix = 1; suffix < 10000; ++suffix) {
    const auto candidate = suffix == 1 ? base : base.parent_path() /
        (base.stem().string() + "-" + std::to_string(suffix) + base.extension().string());
    std::error_code error;
    if (fs::create_directories(candidate, error)) return candidate.string();
    if (error) return {};
  }
  return {};
}

std::string CreateWavStemCaptureDirectory(const std::string& recordings_root) {
  namespace fs = std::filesystem;
  const fs::path root_path =
      recordings_root.empty() ? fs::path(GetDefaultSessionCaptureDirectory())
                              : fs::path(recordings_root);
  const std::string base_name =
      "wav-stems-" + BuildCaptureTimestampToken() + "-local";
  for (int suffix = 1; suffix < 10000; ++suffix) {
    const fs::path candidate =
        root_path /
        (suffix == 1 ? base_name : base_name + "-" + std::to_string(suffix));
    std::error_code create_error;
    if (fs::create_directories(candidate, create_error)) {
      return candidate.string();
    }
    if (create_error) {
      return {};
    }
  }
  return {};
}

std::string CaptureTimestampFromStemDirectory(const std::string& directory) {
  const std::string name = std::filesystem::path(directory).filename().string();
  constexpr std::string_view prefix = "wav-stems-";
  constexpr std::size_t timestamp_length = 15;
  if (!name.starts_with(prefix) || name.size() < prefix.size() + timestamp_length ||
      !std::string_view(name).substr(prefix.size() + timestamp_length).starts_with("-local"))
    return {};
  return name.substr(prefix.size(), timestamp_length);
}

std::string ChatParam(const char** parms, const int nparms, const int index) {
  if (parms == nullptr || index < 0 || index >= nparms || parms[index] == nullptr) {
    return {};
  }
  return parms[index];
}

#if MRNINJAM_HAS_NJCLIENT_RUNTIME
const char* NJStatusName(const int status) {
  switch (status) {
    case NJClient::NJC_STATUS_DISCONNECTED:
      return "Disconnected";
    case NJClient::NJC_STATUS_INVALIDAUTH:
      return "InvalidAuth";
    case NJClient::NJC_STATUS_CANTCONNECT:
      return "CantConnect";
    case NJClient::NJC_STATUS_OK:
      return "OK";
    case NJClient::NJC_STATUS_PRECONNECT:
      return "Preconnect";
    default:
      return "Unknown";
  }
}

const char* NJAuthErrorCategory(const char* error_text) {
  if (error_text == nullptr || error_text[0] == '\0') return "unspecified";
  const std::string error(error_text);
  if (error == "invalid login/password") return "credentials";
  if (error == "license not agreed to") return "licence";
  if (error == "server full") return "capacity";
  if (error == "incorrect client version") return "protocol-version";
  if (error == "invalid authorization reply") return "protocol-reply";
  return "server-defined";
}

#endif

}  // namespace

int NinjamBridge::ServerLicenseAgreementCallback(void* user_data,
                                                 const char* agreement_text) {
  auto* bridge = static_cast<NinjamBridge*>(user_data);
  return bridge != nullptr ? bridge->HandleServerLicenseAgreement(agreement_text) : 0;
}

int NinjamBridge::HandleServerLicenseAgreement(const char* agreement_text) {
  const bool accepted = server_license_consent_.Observe(connection_host_, agreement_text);
  if (!accepted) {
    // The upstream callback is synchronous and still sends an authentication
    // reply when consent is withheld. Keep the user's connection intent, but
    // gate all further network work until the UI records a decision.
    server_license_connection_stopped_.store(false, std::memory_order_release);
    server_license_decision_pending_.store(true, std::memory_order_release);
    DebugLog("bridge", "Server licence decision required");
  }
  return accepted ? 1 : 0;
}

void NinjamBridge::ChatMessageCallback(void* user_data,
                                       NJClient* inst,
                                       const char** parms,
                                       const int nparms) {
  (void)inst;
  auto* bridge = static_cast<NinjamBridge*>(user_data);
  if (bridge == nullptr) {
    return;
  }
  bridge->HandleChatMessage(parms, nparms);
}

void NinjamBridge::HandleChatMessage(const char** parms, const int nparms) {
  const std::string type = ChatParam(parms, nparms, 0);
  if (type.empty()) {
    return;
  }

  std::string line;
  if (type == "TOPIC") {
    const std::string user = ChatParam(parms, nparms, 1);
    const std::string topic = ChatParam(parms, nparms, 2);
    {
      std::lock_guard<std::mutex> lock(session_feed_mutex_);
      session_topic_ = topic;
    }
    if (!topic.empty()) {
      line = user.empty() ? ("Topic is: " + topic) : (user + " set the topic: " + topic);
    } else {
      line = user.empty() ? "No topic is set." : (user + " removed the topic.");
    }
  } else if (type == "MSG") {
    const std::string user = ChatParam(parms, nparms, 1);
    const std::string text = ChatParam(parms, nparms, 2);
    if (text.empty()) {
      return;
    }
    line = user.empty() ? ("[server] " + text) : (user + ": " + text);
  } else if (type == "PRIVMSG") {
    const std::string user = ChatParam(parms, nparms, 1);
    const std::string text = ChatParam(parms, nparms, 2);
    if (text.empty()) {
      return;
    }
    line = user.empty() ? ("[private] " + text) : ("*" + user + "* " + text);
  } else if (type == "JOIN") {
    const std::string user = ChatParam(parms, nparms, 1);
    if (user.empty()) {
      return;
    }
    line = user + " joined the server.";
  } else if (type == "PART") {
    const std::string user = ChatParam(parms, nparms, 1);
    if (user.empty()) {
      return;
    }
    line = user + " left the server.";
  } else {
    return;
  }

  AppendSessionFeedLine(line);
}

void NinjamBridge::AppendSessionFeedLine(const std::string& line) {
  if (line.empty()) {
    return;
  }
  std::lock_guard<std::mutex> lock(session_feed_mutex_);
  if (session_feed_lines_.size() >= kSessionFeedMaxLines) {
    session_feed_lines_.erase(session_feed_lines_.begin());
  }
  session_feed_lines_.push_back(line);
}

void NinjamBridge::ClearSessionFeedState() {
  std::lock_guard<std::mutex> lock(session_feed_mutex_);
  session_topic_.clear();
  session_feed_lines_.clear();
}

void NinjamBridge::ServiceRealtimeLifecycleRequests() {
  const std::uint32_t events =
      pending_realtime_lifecycle_events_.exchange(0, std::memory_order_acq_rel);
  if ((events & kLifecycleReset) != 0U) {
    ClearSessionFeedState();
  }
  if ((events & kLifecycleStarted) != 0U) {
    DebugLog("bridge", "StartProcessing");
  }
  if ((events & kLifecycleStopped) != 0U) {
    DebugLog("bridge", "StopProcessing");
  }
  if ((events & kLifecycleReset) != 0U) {
    DebugLog("bridge", "Reset");
  }
}

void NinjamBridge::FinishMultitrackCapture() {
#if MRNINJAM_HAS_NJCLIENT_RUNTIME
  if (!multitrack_capture_active_) return;
  if (client_) client_->StopArchiveAdmission();
  const std::string completed_multitrack_directory = multitrack_capture_directory_;
  {
    std::lock_guard<std::mutex> lock(client_mutex_);
    if (!client_ || !client_->FinishArchive()) archive_incomplete_ = true;
  }
  const bool preserve_multitrack_directory = take_keep_raw_ || archive_incomplete_;
  const bool wav_stem_export_enabled = take_export_stems_;
  multitrack_capture_active_ = false;
  multitrack_capture_directory_.clear();
  std::error_code raw_error;
  if (take_keep_raw_ && !archive_incomplete_ && !completed_multitrack_directory.empty() &&
      std::filesystem::is_regular_file(
          std::filesystem::path(completed_multitrack_directory) / "clipsort.log", raw_error))
    saved_raw_directory_ = completed_multitrack_directory;
  multitrack_capture_status_text_ =
      (preserve_multitrack_directory || wav_stem_export_enabled) ? "Ready" : "Idle";
  if (wav_stem_export_enabled && !completed_multitrack_directory.empty()) {
    RemixStemExportOptions options;
    options.output_directory = local_stem_capture_directory_;
    options.filename_scope = RemoteStemScope(take_archive_segment_);
    options.filename_timestamp =
        CaptureTimestampFromStemDirectory(local_stem_capture_directory_);
    options.include_local_tracks = false;
    options.include_remote_tracks = true;
    options.preserve_session_directory = preserve_multitrack_directory;
    options.use_output_directory_directly = true;
    options.track_number_offset = take_local_stem_count_;
    options.bits_per_sample =
        session_capture_bits_per_sample_.load(std::memory_order_acquire);
    if (remix_stem_exporter_.Start(completed_multitrack_directory, options)) {
      take_started_stem_export_ = true;
      DebugLogf("bridge",
                "Remote WAV stem export started source=%s output=%s preserve=%d",
                completed_multitrack_directory.c_str(),
                options.output_directory.c_str(),
                preserve_multitrack_directory ? 1 : 0);
    } else {
      DebugLogf("bridge",
                "WAV stem export unavailable source=%s status=%s",
                completed_multitrack_directory.c_str(),
                remix_stem_exporter_.GetStatusText().c_str());
    }
  }
  DebugLog("bridge", "Multitrack capture disarmed");
#endif
}

void NinjamBridge::FinishLifecycleWorkers() {
#if MRNINJAM_HAS_NJCLIENT_RUNTIME
  if (client_) client_->StopArchiveAdmission();
#endif
  CloseCaptureGate();
  session_capture_recorder_.Stop();
  StopLocalStemCaptureRecorders();
  if (multitrack_capture_active_) {
    recording_requested_.store(false, std::memory_order_release);
    FinishMultitrackCapture();
  }
  remix_stem_exporter_.Wait();
}

void NinjamBridge::StartKeepaliveThread() {
#if MRNINJAM_HAS_NJCLIENT_RUNTIME
  if (keepalive_thread_.joinable()) {
    return;
  }
  keepalive_thread_stop_.store(false, std::memory_order_release);
  keepalive_thread_ = std::thread(&NinjamBridge::KeepaliveThreadLoop, this);
#endif
}

void NinjamBridge::StopKeepaliveThread() {
#if MRNINJAM_HAS_NJCLIENT_RUNTIME
  keepalive_thread_stop_.store(true, std::memory_order_release);
  if (keepalive_thread_.joinable()) {
    keepalive_thread_.join();
  }
#endif
}

void NinjamBridge::KeepaliveThreadLoop() {
#if MRNINJAM_HAS_NJCLIENT_RUNTIME
  const bool thread_socket_library_open = JNL::open_socketlib() == 0;
  if (!thread_socket_library_open) {
    DebugLog("bridge", "Keepalive socket library initialization failed");
    return;
  }
  auto next_capture_flush = std::chrono::steady_clock::now();
  while (!keepalive_thread_stop_.load(std::memory_order_acquire)) {
    const bool should_pump =
        connect_requested_.load(std::memory_order_acquire) && !connection_host_.empty();
    if (should_pump) {
      std::lock_guard<std::mutex> lock(client_mutex_);
      if (client_ != nullptr) {
        // Keep network/ping handling alive when host callbacks are throttled.
        client_->Run();
        if (recording_requested_.load(std::memory_order_acquire)) {
          const auto now = std::chrono::steady_clock::now();
          if (now >= next_capture_flush) {
            client_->FlushLogFile();
            next_capture_flush = now + std::chrono::seconds(1);
          }
        }
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  JNL::close_socketlib();
#endif
}

NinjamBridge::NinjamBridge() {
  std::lock_guard<std::mutex> lock(local_input_routes_mutex_);
  PublishLocalInputRoutingSnapshotLocked();
}

void NinjamBridge::PublishLocalInputRoutingSnapshotLocked() {
  LocalInputRoutingSnapshot next{};
  for (std::size_t index = 0; index < local_input_routes_.size(); ++index) {
    const auto& source = local_input_routes_[index];
    auto& destination = next.routes[index];
    destination.configured = source.configured;
    destination.enabled = source.enabled;
    destination.monitor_enabled = source.monitor_enabled;
    destination.source_channel_index = RouteSourceStart(source);
    destination.source_channel_count = RouteSourceCount(source);
    destination.send_level = source.send_level;
    destination.monitor_level = source.monitor_level;
    destination.output_pair_index = source.output_pair_index;
    destination.monitor_pan = source.monitor_pan;
    destination.monitor_muted = source.monitor_muted;
    destination.monitor_solo = source.monitor_solo;
    destination.send_pan = source.send_pan;
    destination.send_muted = source.send_muted;
    destination.send_solo = source.send_solo;
    destination.audition_send = source.audition_send;
    next.send_solo_active =
        next.send_solo_active || (source.configured && source.enabled && source.send_solo);
    next.monitor_solo_active =
        next.monitor_solo_active ||
        (source.configured && source.monitor_enabled && source.monitor_solo);
  }

  while (local_input_routing_readers_acquiring_.load(std::memory_order_seq_cst) != 0) {
    std::this_thread::yield();
  }
  const std::uint32_t current =
      published_local_input_routing_snapshot_.load(std::memory_order_seq_cst);
  for (std::uint32_t offset = 1;
       offset < static_cast<std::uint32_t>(kLocalInputRoutingSnapshotSlotCount);
       ++offset) {
    const std::uint32_t candidate =
        (current + offset) %
        static_cast<std::uint32_t>(kLocalInputRoutingSnapshotSlotCount);
    auto& slot = local_input_routing_snapshots_[candidate];
    if (slot.readers.load(std::memory_order_seq_cst) != 0) continue;
    slot.snapshot = next;
    while (local_input_routing_readers_acquiring_.load(std::memory_order_seq_cst) != 0) {
      std::this_thread::yield();
    }
    published_local_input_routing_snapshot_.store(candidate,
                                                  std::memory_order_seq_cst);
    return;
  }

  // A conforming host has one process callback in flight per instance. With
  // one published slot and at most one older pinned slot, the third slot is
  // always reusable. Keep the previous complete publication if a host breaks
  // that contract instead of waiting or overwriting storage still in use.
  DebugLog("bridge", "Routing snapshot publication deferred: all spare slots are pinned");
}

NinjamBridge::LocalInputRoutingSnapshotRead
NinjamBridge::AcquireLocalInputRoutingSnapshot() const {
  local_input_routing_readers_acquiring_.fetch_add(1,
                                                   std::memory_order_seq_cst);
  const std::uint32_t slot =
      published_local_input_routing_snapshot_.load(std::memory_order_seq_cst);
  local_input_routing_snapshots_[slot].readers.fetch_add(1,
                                                        std::memory_order_seq_cst);
  local_input_routing_readers_acquiring_.fetch_sub(1,
                                                   std::memory_order_seq_cst);
  return LocalInputRoutingSnapshotRead{
      &local_input_routing_snapshots_[slot].snapshot, slot};
}

void NinjamBridge::ReleaseLocalInputRoutingSnapshot(const std::uint32_t slot) const {
  local_input_routing_snapshots_[slot].readers.fetch_sub(1,
                                                        std::memory_order_seq_cst);
}

NinjamBridge::~NinjamBridge() {
  ServiceRealtimeLifecycleRequests();
  DebugLogf("bridge",
            "Destroy begin state=%d connected=%d recording_requested=%d session_capture_active=%d multitrack_active=%d export_active=%d",
            static_cast<int>(state_.load(std::memory_order_acquire)),
            connected_ ? 1 : 0,
            recording_requested_.load(std::memory_order_acquire) ? 1 : 0,
            session_capture_recorder_.IsActive() ? 1 : 0,
            multitrack_capture_active_ ? 1 : 0,
            remix_stem_exporter_.IsActive() ? 1 : 0);
  FinishLifecycleWorkers();
  StopKeepaliveThread();
#if MRNINJAM_HAS_NJCLIENT_RUNTIME
  {
    std::lock_guard<std::mutex> lock(client_mutex_);
    if (client_ != nullptr) {
      client_->Disconnect();
      delete client_;
      client_ = nullptr;
    }
  }
  if (socket_library_open_) {
    JNL::close_socketlib();
    socket_library_open_ = false;
  }
#endif
  DebugLog("bridge", "Destroy complete");
}

bool NinjamBridge::Initialize(const double sample_rate, bool load_connection_defaults) {
  if (!std::isfinite(sample_rate) || sample_rate <= 0.0) {
    return false;
  }

  // CLAP hosts are allowed to deactivate and reactivate an instance while
  // rescanning audio-port channel counts.  In that case the NJClient remains
  // connected by Deactivate(), so reinitializing all connection bookkeeping
  // here would discard the live session and trigger an unnecessary reconnect.
  const RuntimeState current_state = state_.load(std::memory_order_acquire);
  if (current_state != RuntimeState::kUninitialized) {
    const double previous_sample_rate = sample_rate_;
    sample_rate_ = sample_rate;
    DebugLogf("bridge",
              "Initialize reused runtime previous_sample_rate=%.1f sample_rate=%.1f state=%d",
              previous_sample_rate,
              sample_rate_,
              static_cast<int>(current_state));
    return true;
  }

  if (!connection_config_loaded_) {
    ConnectionSettings connection_settings;
    if (load_connection_defaults && LoadEffectiveConnectionSettings(&connection_settings)) {
      connection_host_ = connection_settings.host;
      connection_user_ = connection_settings.user;
      connection_pass_ = connection_settings.pass;
      session_capture_directory_ = connection_settings.recordings_path;
      DebugLogf("bridge",
                "Loaded connection config endpoint_configured=%d identity_configured=%d recordings_dir=%s source=%s",
                connection_host_.empty() ? 0 : 1,
                connection_user_.empty() ? 0 : 1,
                session_capture_directory_.empty() ? "<default>"
                                                   : session_capture_directory_.c_str(),
                connection_settings.source.empty() ? "<unknown>" : connection_settings.source.c_str());
    } else {
      connection_host_.clear();
      connection_user_ = "anonymous";
      connection_pass_.clear();
      session_capture_directory_.clear();
      DebugLogf("bridge",
                "No connection config found. Checked path=%s",
                GetConnectionConfigPath().empty() ? "<unset>" : GetConnectionConfigPath().c_str());
    }
    const double legacy_monitor_mix =
        ClampMonitorMix(ReadEnvDoubleOrDefault("MRNINJAM_MONITOR_MIX", kMonitorMixDefault));
    monitor_mix_.store(
        ClampMonitorMix(ReadEnvDoubleOrDefault("MRNINJAM_REMOTE_RETURN_LEVEL",
                                               legacy_monitor_mix)),
        std::memory_order_release);
    metronome_level_.store(
        ClampMetronomeLevel(ReadEnvDoubleOrDefault("MRNINJAM_METRONOME_LEVEL",
                                                   legacy_monitor_mix)),
        std::memory_order_release);
    transmit_mode_.store(
        ClampTransmitMode(ReadEnvIntOrDefault(
            "MRNINJAM_TRANSMIT_MODE", kTransmitModeStereo)),
        std::memory_order_release);
    transmit_bitrate_.store(
        ClampTransmitBitrate(ReadEnvIntOrDefault(
            "MRNINJAM_TRANSMIT_BITRATE", kTransmitBitrateDefault)),
        std::memory_order_release);
    level_diagnostics_enabled_ =
        ReadEnvBoolOrDefault("MRNINJAM_LEVEL_DIAGNOSTICS", false);
    connection_config_loaded_ = true;
  }

#if MRNINJAM_HAS_NJCLIENT_RUNTIME
  if (!socket_library_open_) {
    if (JNL::open_socketlib() != 0) {
      DebugLog("bridge", "Socket library initialization failed");
      return false;
    }
    socket_library_open_ = true;
  }
  if (client_ == nullptr) {
    client_ = new MrNinjamNJClient();
  }
  client_->RemoteReceive_User = this;
  client_->RemoteReceiveCallback = [](void* context, int index, const char* name) {
    const auto& bridge = *static_cast<NinjamBridge*>(context);
    if (name == nullptr) return true;
    if (index >= 0 && index < kMaxRemoteUsers &&
        bridge.remote_solo_roster_[index] == name)
      return bridge.remote_groups_[index].receive.load();
    // The upstream roster can compact inside Run before the next main tick.
    for (std::size_t slot = 0; slot < bridge.remote_solo_roster_.size(); ++slot) {
      if (bridge.remote_solo_roster_[slot] == name)
        return bridge.remote_groups_[slot].receive.load();
    }
    return true;
  };
  client_->RemoteChannelAudio_User = this;
  client_->RemoteChannelAudioCallback = &NinjamBridge::RemoteChannelAudioCallback;
  client_->LicenseAgreement_User = this;
  client_->LicenseAgreementCallback = &NinjamBridge::ServerLicenseAgreementCallback;
  client_->ChatMessage_User = this;
  client_->ChatMessage_Callback = &NinjamBridge::ChatMessageCallback;
  StartKeepaliveThread();
  connection_state_ = connection_host_.empty() ? kConnectionStateUnavailable
                                               : kConnectionStateDisconnected;
#else
  connection_state_ = kConnectionStateUnavailable;
#endif

  sample_rate_ = sample_rate;
  actual_session_bpm_ = session_bpm_;
  actual_session_bpi_ = session_bpi_;
  connect_attempt_started_ = false;
  last_connect_attempt_ms_ = 0;
  connect_attempt_started_ms_ = 0;
  connect_timeout_reported_ = false;
  last_failure_reason_ = kLastFailureNone;
  connect_attempt_count_ = 0;
  session_bpm_last_changed_ms_ = 0;
  session_bpi_last_changed_ms_ = 0;
  applied_local_channel_topology_revision_.store(0, std::memory_order_release);
  disconnect_pending_ = false;
  disconnect_pending_since_ms_ = 0;
  disconnect_completed_ms_ = 0;
  level_diagnostics_last_log_ms_ = 0;
  diagnostics_dry_peak_bits_.store(0, std::memory_order_release);
  diagnostics_return_peak_bits_.store(0, std::memory_order_release);
  diagnostics_output_peak_bits_.store(0, std::memory_order_release);
  for (auto& level : remote_user_monitor_levels_)
    level.store(1.0, std::memory_order_release);
  for (auto& muted : remote_user_monitor_muted_)
    muted.store(false, std::memory_order_release);
  ClearSessionFeedState();
  state_.store(RuntimeState::kInitialized, std::memory_order_release);
  DebugLogf("bridge",
            "Initialize sample_rate=%.1f runtime_available=%d endpoint_configured=%d identity_configured=%d remote_return=%.2f metronome=%.2f tx_mode=%s tx_bitrate=%d level_diag=%d log_path=%s",
            sample_rate_,
            IsRuntimeConnectionAvailable() ? 1 : 0,
            connection_host_.empty() ? 0 : 1,
            connection_user_.empty() ? 0 : 1,
            monitor_mix_.load(std::memory_order_acquire),
            metronome_level_.load(std::memory_order_acquire),
            TransmitModeName(transmit_mode_.load(std::memory_order_acquire)),
            transmit_bitrate_.load(std::memory_order_acquire),
            level_diagnostics_enabled_ ? 1 : 0,
            GetDebugLogPath());
  return true;
}

bool NinjamBridge::PrepareAudioStorage(
    const std::size_t maximum_frame_count) {
  if (maximum_frame_count == 0U ||
      maximum_frame_count >
          static_cast<std::size_t>(std::numeric_limits<int>::max()) /
              (sizeof(float) * 2U)) {
    return false;
  }

  try {
    for (auto& buffer : routed_output_buffers_) {
      buffer.resize(maximum_frame_count);
    }
    session_capture_left_buffer_.resize(maximum_frame_count);
    session_capture_right_buffer_.resize(maximum_frame_count);
    for (auto& buffer : local_stem_left_buffers_) {
      buffer.resize(maximum_frame_count);
    }
    for (auto& buffer : local_stem_right_buffers_) {
      buffer.resize(maximum_frame_count);
    }
    for (auto& buffer : runtime_send_input_buffers_) {
      buffer.resize(maximum_frame_count);
    }
  } catch (const std::bad_alloc&) {
    return false;
  }

#if MRNINJAM_HAS_NJCLIENT_RUNTIME
  if (client_ != nullptr && !client_->PrepareAudio(maximum_frame_count)) {
    return false;
  }
#endif
  prepared_maximum_frame_count_ = maximum_frame_count;
  oversized_audio_block_count_.store(0U, std::memory_order_release);
  return true;
}

bool NinjamBridge::Activate(const std::size_t maximum_frame_count) {
  const RuntimeState current_state = state_.load(std::memory_order_acquire);
  if (current_state == RuntimeState::kUninitialized) {
    return false;
  }
  if (current_state == RuntimeState::kProcessing) {
    return true;
  }

  if (!PrepareAudioStorage(maximum_frame_count)) {
    return false;
  }

  state_.store(RuntimeState::kActive, std::memory_order_release);
  MainThreadTick();
  DebugLog("bridge", "Activate");
  return true;
}

void NinjamBridge::Deactivate() {
  if (state_.load(std::memory_order_acquire) == RuntimeState::kUninitialized) {
    return;
  }
  const bool keep_runtime_connection =
      connect_requested_.load(std::memory_order_acquire) && IsRuntimeConnectionAvailable();
  state_.store(RuntimeState::kInitialized, std::memory_order_release);
  ServiceRealtimeLifecycleRequests();
  FinishLifecycleWorkers();
  session_bpm_sync_pending_ = false;
  session_bpi_sync_pending_ = false;
  if (!keep_runtime_connection) {
    connect_attempt_started_ = false;
    last_connect_attempt_ms_ = 0;
    connect_attempt_started_ms_ = 0;
    connect_timeout_reported_ = false;
    interval_position_valid_.store(false, std::memory_order_release);
    connected_ = false;
    last_failure_reason_ = kLastFailureNone;
    connect_attempt_count_ = 0;
    connection_state_ = IsRuntimeConnectionAvailable() ? kConnectionStateDisconnected
                                                       : kConnectionStateUnavailable;
    multitrack_capture_active_ = false;
    multitrack_capture_directory_.clear();
    multitrack_capture_status_text_ =
        (multitrack_capture_enabled_.load(std::memory_order_acquire) ||
         wav_stem_export_enabled_.load(std::memory_order_acquire))
            ? "Ready"
            : "Idle";
    ClearSessionFeedState();
  }
  DebugLogf("bridge",
            "Deactivate state=%s keep_runtime_connection=%d",
            ConnectionStateName(connection_state_),
            keep_runtime_connection ? 1 : 0);

#if MRNINJAM_HAS_NJCLIENT_RUNTIME
  if (!keep_runtime_connection) {
    std::lock_guard<std::mutex> lock(client_mutex_);
    if (client_ != nullptr) {
      client_->Disconnect();
    }
  }
#endif
}

bool NinjamBridge::StartProcessing() {
  const RuntimeState current_state = state_.load(std::memory_order_acquire);
  if (current_state == RuntimeState::kProcessing) {
    return true;
  }
  if (current_state != RuntimeState::kActive) {
    return false;
  }

  state_.store(RuntimeState::kProcessing, std::memory_order_release);
  pending_realtime_lifecycle_events_.fetch_or(kLifecycleStarted,
                                              std::memory_order_release);
  return true;
}

void NinjamBridge::StopProcessing() {
  if (state_.load(std::memory_order_acquire) == RuntimeState::kProcessing) {
    state_.store(RuntimeState::kActive, std::memory_order_release);
  }
  // Hosts can suspend callbacks during transport changes. Keep the take open
  // until recording is stopped or the instance is deactivated.
  pending_realtime_lifecycle_events_.fetch_or(kLifecycleStopped,
                                              std::memory_order_release);
}

void NinjamBridge::Reset() {
  pending_realtime_lifecycle_events_.fetch_or(kLifecycleReset,
                                              std::memory_order_release);
}

void NinjamBridge::MainThreadTick() {
  ServiceRealtimeLifecycleRequests();
#if MRNINJAM_HAS_NJCLIENT_RUNTIME
  const bool connect_requested = connect_requested_.load(std::memory_order_acquire);
  const bool awaiting_server_license =
      server_license_decision_pending_.load(std::memory_order_acquire);
  const bool was_connected = connected_;
  const int prev_connection_state = connection_state_;
  const std::uint64_t now_ms = MonotonicNowMs();
  if (client_ == nullptr || !IsActive()) {
    connected_ = false;
    actual_session_bpm_ = session_bpm_;
    actual_session_bpi_ = session_bpi_;
    connection_state_ = IsRuntimeConnectionAvailable() ? kConnectionStateDisconnected
                                                       : kConnectionStateUnavailable;
    ServiceCaptureRecorders();
    return;
  }

  int status = NJClient::NJC_STATUS_DISCONNECTED;
  int negotiated_local_channel_limit = kMaxSupportedLocalInputPairs;
  {
    std::lock_guard<std::mutex> lock(client_mutex_);
    if (client_ != nullptr) {
      status = client_->GetStatus();
      const int user_count =
          status == NJClient::NJC_STATUS_OK ? client_->GetNumUsers() : 0;
      std::array<std::string_view, kMaxRemoteUsers> roster{};
      for (int index = 0; index < std::min(user_count, kMaxRemoteUsers); ++index) {
        const char* name = client_->GetUserState(index, nullptr, nullptr, nullptr);
        if (name != nullptr) roster[index] = name;
      }
      if (!std::equal(roster.begin(), roster.end(), remote_solo_roster_.begin())) {
        std::array<MixerGroupSettings, kMaxRemoteUsers> previous_groups{};
        std::array<std::uint32_t, kMaxRemoteUsers> previous_disabled{};
        for (int index = 0; index < kMaxRemoteUsers; ++index) {
          previous_groups[index] = GetMixerGroup(index);
          previous_disabled[index] = remote_groups_[index].disabled_tracks;
        }
        const auto previous_monitor_solos = remote_user_solo_mask_.load();
        std::uint32_t monitor_solos = 0;
        std::uint32_t record_solos = 0;
        for (int index = 0; index < kMaxRemoteUsers; ++index) {
          const auto previous = std::find(remote_solo_roster_.begin(),
                                          remote_solo_roster_.end(), roster[index]);
          MixerGroupSettings settings;
          std::uint32_t disabled = 0;
          const auto bit = std::uint32_t{1} << index;
          if (!roster[index].empty() && previous != remote_solo_roster_.end()) {
            const auto old_index = previous - remote_solo_roster_.begin();
            settings = previous_groups[old_index];
            disabled = previous_disabled[old_index];
            if (previous_monitor_solos & (std::uint32_t{1} << old_index))
              monitor_solos |= bit;
          }
          auto& group = remote_groups_[index];
          group.receive.store(settings.receive);
          group.audition.store(settings.audition);
          group.muted.store(settings.muted);
          group.gain.store(settings.gain);
          group.pan.store(settings.pan);
          group.monitor_pan.store(settings.monitor_pan);
          group.disabled_tracks = disabled;
          if (settings.solo) record_solos |= bit;
        }
        remote_user_solo_mask_.store(monitor_solos);
        record_group_solo_mask_.store(record_solos);
        for (int index = 0; index < kMaxRemoteUsers; ++index)
          remote_solo_roster_[index] = roster[index];
      }
      if (status == NJClient::NJC_STATUS_OK) {
        for (int index = 0; index < std::min(user_count, kMaxRemoteUsers); ++index) {
          if (remote_groups_[index].receive.load()) continue;
          for (int ordinal = 0; ; ++ordinal) {
            const int channel = client_->EnumUserChannels(index, ordinal);
            if (channel < 0) break;
            client_->SetUserChannelState(index, channel, true, false,
                                        false, 0, false, 0, false, false, false, false);
          }
        }
        negotiated_local_channel_limit =
            std::clamp(client_->GetMaxLocalChannels(), 0, kMaxSupportedLocalInputPairs);
      }
    }
  }
  server_max_local_channels_.store(negotiated_local_channel_limit,
                                   std::memory_order_release);
  if (connect_requested && !awaiting_server_license) {
    disconnect_pending_ = false;
    disconnect_pending_since_ms_ = 0;
  }
  const bool multitrack_capture_enabled =
      multitrack_capture_enabled_.load(std::memory_order_acquire);
  const bool wav_stem_export_enabled =
      wav_stem_export_enabled_.load(std::memory_order_acquire);
  const bool recording_requested = recording_requested_.load(std::memory_order_acquire);
  const bool should_prepare_multitrack =
      recording_requested && connect_requested && (multitrack_capture_enabled || wav_stem_export_enabled) &&
      status == NJClient::NJC_STATUS_OK &&
      !connection_host_.empty();
  if (should_prepare_multitrack && multitrack_capture_directory_.empty()) {
    const std::string recordings_root =
        session_capture_directory_.empty() ? GetDefaultSessionCaptureDirectory()
                                           : session_capture_directory_;
    multitrack_capture_directory_ =
        CreateMultitrackSessionDirectory(recordings_root, connection_host_, connection_user_);
    if (multitrack_capture_directory_.empty()) {
      archive_incomplete_ = true;
      multitrack_capture_status_text_ = "Multitrack unavailable";
      DebugLogf("bridge",
                "Multitrack capture directory create failed root=%s",
                recordings_root.c_str());
    } else {
      multitrack_capture_status_text_ = "Armed";
      DebugLogf("bridge",
                "Multitrack capture directory prepared path=%s",
                multitrack_capture_directory_.c_str());
    }
  }
  if (should_prepare_multitrack && !multitrack_capture_directory_.empty() &&
      !multitrack_capture_active_ && !archive_start_failed_) {
    const std::filesystem::path log_path =
        std::filesystem::path(multitrack_capture_directory_) / "clipsort.log";
    std::lock_guard<std::mutex> lock(client_mutex_);
    if (client_ != nullptr) {
      auto work_dir = multitrack_capture_directory_;
      auto log_path_text = log_path.string();
      take_keep_raw_ = multitrack_capture_enabled;
      take_export_stems_ = wav_stem_export_enabled;
      const int mode = take_keep_raw_ && multitrack_wav_clips_enabled_.load() ? 2 : 1;
      if (!client_->BeginArchive(work_dir, log_path_text, mode)) {
        archive_start_failed_ = true;
        archive_incomplete_ = true;
        multitrack_capture_status_text_ = "Recording log unavailable";
      } else {
        // Disconnect closes the archive, but the local WAV take stays open.
        ++take_archive_segment_;
        multitrack_capture_active_ = true;
        DebugLogf("bridge",
                "Multitrack capture armed path=%s log=%s",
                work_dir.c_str(),
                log_path_text.c_str());
      }
    }
  } else if ((!should_prepare_multitrack || multitrack_capture_directory_.empty()) &&
             multitrack_capture_active_) {
    FinishMultitrackCapture();
  } else if (!multitrack_capture_enabled && !wav_stem_export_enabled) {
    multitrack_capture_status_text_ = "Idle";
  }
  if ((connection_host_.empty() || !connect_requested) && !awaiting_server_license) {
    const bool runtime_needs_disconnect =
        status != NJClient::NJC_STATUS_DISCONNECTED &&
        status != NJClient::NJC_STATUS_PRECONNECT;
    if (runtime_needs_disconnect && !disconnect_pending_) {
      disconnect_pending_ = true;
      disconnect_pending_since_ms_ = now_ms;
      DebugLog("bridge", "Deferred disconnect armed");
    } else if (runtime_needs_disconnect && disconnect_pending_since_ms_ > 0 &&
               (now_ms - disconnect_pending_since_ms_) >= kDeferredDisconnectDelayMs) {
      {
        std::lock_guard<std::mutex> lock(client_mutex_);
        if (client_ != nullptr) {
          client_->Disconnect();
        }
      }
      disconnect_pending_ = false;
      disconnect_pending_since_ms_ = 0;
      disconnect_completed_ms_ = MonotonicNowMs();
      status = NJClient::NJC_STATUS_DISCONNECTED;
      applied_local_channel_topology_revision_.store(0, std::memory_order_release);
      ClearSessionFeedState();
      DebugLog("bridge", "Deferred disconnect executed");
    } else if (!runtime_needs_disconnect) {
      disconnect_pending_ = false;
      disconnect_pending_since_ms_ = 0;
    }
    connect_attempt_started_ = false;
    last_connect_attempt_ms_ = 0;
    connect_attempt_started_ms_ = 0;
    connect_timeout_reported_ = false;
    last_failure_reason_ = kLastFailureNone;
  }

  const int transmit_mode = transmit_mode_.load(std::memory_order_acquire);
  const int transmit_bitrate = transmit_bitrate_.load(std::memory_order_acquire);
  const bool transmit_broadcast = connect_requested && send_group_.receive.load();
  const int observed_input_channel_count = std::max(
      2,
      std::min(kMaxSupportedAudioChannels,
               active_daw_input_channel_count_.load(std::memory_order_acquire)));
  const int available_input_pair_count = ClampAvailableInputPairCount(observed_input_channel_count);
  std::array<LocalInputRouteConfig, kMaxSupportedLocalInputPairs> local_input_routes;
  std::uint64_t local_channel_topology_revision = 0;
  {
    std::lock_guard<std::mutex> lock(local_input_routes_mutex_);
    local_input_routes = local_input_routes_;
    local_channel_topology_revision =
        local_channel_topology_revision_.load(std::memory_order_acquire);
  }
  const bool topology_changed =
      applied_local_channel_topology_revision_.load(std::memory_order_acquire) !=
          local_channel_topology_revision ||
      local_channel_input_channel_count_ != observed_input_channel_count ||
      local_channel_server_limit_ != negotiated_local_channel_limit ||
      !HasSameLocalChannelTopology(applied_local_input_routes_, local_input_routes);
  const int group_attenuation = group_live_send_attenuation_.load();
  const bool attenuation_changed =
      applied_group_live_send_attenuation_ != group_attenuation ||
      !std::equal(local_input_routes.begin(), local_input_routes.end(),
                  applied_local_input_routes_.begin(), [](const auto& a, const auto& b) {
                    return a.live_send_attenuation == b.live_send_attenuation;
                  });
  if (topology_changed || attenuation_changed ||
      local_channel_broadcast_ != transmit_broadcast) {
    std::lock_guard<std::mutex> lock(client_mutex_);
    if (client_ != nullptr) {
      if (topology_changed) {
        for (int local_channel_index = 0; local_channel_index < kMaxSupportedLocalInputPairs;
             ++local_channel_index) {
          client_->DeleteLocalChannel(local_channel_index);
        }
      }

      const bool configure_channels = topology_changed ||
          local_channel_broadcast_ != transmit_broadcast;
      bool metadata_changed = false;
      int transmit_channel_index = 0;
      for (const auto& route : local_input_routes) {
        const int source_start = RouteSourceStart(route);
        const int source_count = RouteSourceCount(route);
        if (!route.configured || !route.enabled || source_start < 0 ||
            source_start + source_count > observed_input_channel_count) {
          continue;
        }
        if (transmit_channel_index >= negotiated_local_channel_limit) {
          break;
        }

        const int source_channel = source_count == 2 ? (source_start | 1024) : source_start;
        const std::string channel_name = route.name.empty() ? BuildInputSourceLabel(route)
                                                            : route.name;
        if (configure_channels) {
          client_->SetLocalChannelInfo(transmit_channel_index,
                                       channel_name.c_str(),
                                       true,
                                       source_channel,
                                       true,
                                       ClampTransmitBitrate(route.bitrate),
                                       true,
                                       transmit_broadcast,
                                       true,
                                       EncodeOutputRoute(route.output_pair_index),
                                       true,
                                       ChannelModeFlags(ClampChannelMode(route.channel_mode)));
          // The plugin already provides dry host pass-through, so disable NJClient's
          // local-channel monitoring to avoid doubling the track signal in the DAW.
          client_->SetLocalChannelMonitoring(transmit_channel_index,
                                             true,
                                             0.0f,
                                             true,
                                             0.0f,
                                             true,
                                             true,
                                             true,
                                             false);
        }
        const int effective = EffectiveLiveSendAttenuation(route.live_send_attenuation,
                                                           group_attenuation);
        metadata_changed |= client_->SetChannelMetadataVolume(
            transmit_channel_index, EncodeLiveSendAttenuation(effective));
        ++transmit_channel_index;
      }
      if ((configure_channels || metadata_changed) && connect_requested &&
          status == NJClient::NJC_STATUS_OK) {
        client_->NotifyServerOfChannelChange();
      }
      local_channel_broadcast_ = transmit_broadcast;
      local_channel_input_channel_count_ = observed_input_channel_count;
      local_channel_server_limit_ = negotiated_local_channel_limit;
      applied_local_input_routes_ = local_input_routes;
      applied_group_live_send_attenuation_ = group_attenuation;
      applied_local_channel_topology_revision_.store(
          local_channel_topology_revision, std::memory_order_release);
      DebugLogf("bridge",
                "Local channels configured mode=%s bitrate=%d broadcast=%d inputs=%d pairs=%d server_limit=%d enabled={%d,%d} active_transmit=%d notify_sent=%d",
                TransmitModeName(transmit_mode),
                transmit_bitrate,
                transmit_broadcast ? 1 : 0,
                observed_input_channel_count,
                available_input_pair_count,
                negotiated_local_channel_limit,
                GetLocalInputChannelConfig(0).enabled ? 1 : 0,
                GetLocalInputChannelConfig(1).enabled ? 1 : 0,
                transmit_channel_index,
                (connect_requested && status == NJClient::NJC_STATUS_OK) ? 1 : 0);
    }
  }

  // Build the local channel topology before opening a new socket. Upstream
  // DeleteLocalChannel() automatically queues a channel-info message whenever
  // a socket exists. Rebuilding immediately after Connect() therefore placed
  // that message ahead of the required authentication reply on reconnect, and
  // the server correctly rejected the malformed sequence as an invalid
  // authorization reply. NJClient publishes the prepared topology itself once
  // authentication succeeds.
  if (!connection_host_.empty() && connect_requested && !awaiting_server_license) {
    const bool reconnect_cooldown_elapsed =
        disconnect_completed_ms_ == 0 ||
        (now_ms - disconnect_completed_ms_) >= kReconnectCooldownMs;
    const bool disconnected_retry_due =
        status == NJClient::NJC_STATUS_DISCONNECTED &&
        (last_connect_attempt_ms_ == 0 ||
         (now_ms - last_connect_attempt_ms_) >= kReconnectRetryIntervalMs);
    const bool initial_attempt_due =
        !connect_attempt_started_ &&
        (status == NJClient::NJC_STATUS_DISCONNECTED ||
         status == NJClient::NJC_STATUS_PRECONNECT);
    if (reconnect_cooldown_elapsed &&
        (initial_attempt_due || disconnected_retry_due)) {
      DebugLogf("bridge",
                "Connect attempt prev_status=%s attempt_started=%d",
                NJStatusName(status),
                connect_attempt_started_ ? 1 : 0);
      {
        std::lock_guard<std::mutex> lock(client_mutex_);
        if (client_ != nullptr) {
          remote_user_solo_mask_.store(0, std::memory_order_relaxed);
          client_->default_recordings = GetDefaultSessionCaptureDirectory();
          client_->playback_recordings = session_capture_directory_;
          client_->playback_profile = playback_profile_;
          client_->Connect(connection_host_.data(),
                           connection_user_.data(),
                           connection_pass_.data());
        }
      }
      connect_attempt_started_ = true;
      last_connect_attempt_ms_ = now_ms;
      connect_attempt_started_ms_ = now_ms;
      connect_timeout_reported_ = false;
      ++connect_attempt_count_;
      DebugLogf("bridge", "Connect attempt count=%d", connect_attempt_count_);
    }
  }

  if (connect_requested && !awaiting_server_license) {
    for (int i = 0; i < 4; ++i) {
      if (server_license_decision_pending_.load(std::memory_order_acquire)) break;
      bool yielded = false;
      {
        std::lock_guard<std::mutex> lock(client_mutex_);
        if (client_ != nullptr) {
          yielded = client_->Run();
        }
      }
      if (yielded) {
        break;
      }
    }
  }

  if (server_license_decision_pending_.load(std::memory_order_acquire) &&
      !server_license_connection_stopped_.exchange(true, std::memory_order_acq_rel)) {
    std::lock_guard<std::mutex> lock(client_mutex_);
    if (client_ != nullptr) client_->Disconnect();
    status = NJClient::NJC_STATUS_PRECONNECT;
    disconnect_pending_ = false;
    disconnect_pending_since_ms_ = 0;
    DebugLog("bridge", "Connection paused for server licence decision");
  }

  {
    std::lock_guard<std::mutex> lock(client_mutex_);
    if (client_ != nullptr) {
      status = client_->GetStatus();
      const int next_limit = status == NJClient::NJC_STATUS_OK
                                 ? std::clamp(client_->GetMaxLocalChannels(), 0,
                                              kMaxSupportedLocalInputPairs)
                                 : kMaxSupportedLocalInputPairs;
      server_max_local_channels_.store(next_limit, std::memory_order_release);
      if (next_limit != local_channel_server_limit_)
        applied_local_channel_topology_revision_.store(0, std::memory_order_release);
    }
  }
  if (status != last_nj_status_) {
    last_nj_status_ = status;
    DebugLogf("bridge",
              "NJ status=%s connect_requested=%d",
              NJStatusName(status),
              connect_requested ? 1 : 0);
    if (status == NJClient::NJC_STATUS_INVALIDAUTH) {
      const char* category = "unspecified";
      {
        std::lock_guard<std::mutex> lock(client_mutex_);
        if (client_ != nullptr)
          category = NJAuthErrorCategory(client_->GetErrorStr());
      }
      DebugLogf("bridge", "NJ authentication rejection category=%s", category);
    }
  }
  const bool license_decision_pending =
      server_license_decision_pending_.load(std::memory_order_acquire);
  connected_ = connect_requested && !license_decision_pending &&
               !connection_host_.empty() && status == NJClient::NJC_STATUS_OK;
  const bool timed_out_preconnect =
      connect_requested && !license_decision_pending && connect_attempt_started_ &&
      connect_attempt_started_ms_ > 0 &&
      status == NJClient::NJC_STATUS_PRECONNECT &&
      now_ms >= connect_attempt_started_ms_ &&
      (now_ms - connect_attempt_started_ms_) >= kConnectAttemptTimeoutMs;
  if (timed_out_preconnect && !connect_timeout_reported_) {
    connect_timeout_reported_ = true;
    DebugLogf("bridge",
              "Connect timeout after %llu ms (status=Preconnect). Reporting CantConnect.",
              static_cast<unsigned long long>(now_ms - connect_attempt_started_ms_));
  }
  if (!IsRuntimeConnectionAvailable()) {
    connection_state_ = kConnectionStateUnavailable;
  } else if (!connect_requested) {
    connection_state_ = kConnectionStateDisconnected;
  } else if (license_decision_pending) {
    connection_state_ = kConnectionStateConnecting;
  } else if (status == NJClient::NJC_STATUS_OK) {
    connection_state_ = kConnectionStateConnected;
  } else if (status == NJClient::NJC_STATUS_PRECONNECT) {
    connection_state_ = timed_out_preconnect ? kConnectionStateCantConnect : kConnectionStateConnecting;
  } else if (status == NJClient::NJC_STATUS_INVALIDAUTH) {
    connection_state_ = kConnectionStateInvalidAuth;
  } else if (status == NJClient::NJC_STATUS_CANTCONNECT) {
    connection_state_ = kConnectionStateCantConnect;
  } else {
    connection_state_ = kConnectionStateDisconnected;
  }

  const int prev_last_failure_reason = last_failure_reason_;
  if (!connect_requested || license_decision_pending || !IsRuntimeConnectionAvailable()) {
    last_failure_reason_ = kLastFailureNone;
  } else if (status == NJClient::NJC_STATUS_OK) {
    last_failure_reason_ = kLastFailureNone;
  } else if (status == NJClient::NJC_STATUS_INVALIDAUTH) {
    last_failure_reason_ = kLastFailureInvalidAuth;
  } else if (status == NJClient::NJC_STATUS_CANTCONNECT || timed_out_preconnect) {
    last_failure_reason_ = kLastFailureCantConnect;
  }

  bool active_timing_matches_server = false;
  bool server_timing_published_for_connection = false;
  if (connected_) {
    double observed_bpm = 0.0;
    int pending_bpm = 0;
    int pending_bpi = 0;
    {
      std::lock_guard<std::mutex> lock(client_mutex_);
      if (client_ != nullptr) {
        observed_bpm = static_cast<double>(client_->GetActualBPM());
        actual_session_bpi_ = client_->GetBPI();
        pending_bpm = client_->GetPendingBPM();
        pending_bpi = client_->GetPendingBPI();
        server_timing_published_for_connection =
            client_->GetServerTimingGeneration() >
            server_timing_generation_at_connect_;
      }
    }
    actual_session_bpm_ =
        std::isfinite(observed_bpm) && observed_bpm > 0.0 ? observed_bpm : session_bpm_;
    active_timing_matches_server =
        RoundedSessionBpm(actual_session_bpm_) == pending_bpm &&
        actual_session_bpi_ == pending_bpi;
  } else {
    actual_session_bpm_ = session_bpm_;
    actual_session_bpi_ = session_bpi_;
  }

  if (connected_ && !was_connected) {
    DebugLog("bridge", "Connected transition observed");
  }
  if (connected_ && interval_position_valid_.load(std::memory_order_acquire) &&
      server_timing_published_for_connection &&
      active_timing_matches_server &&
      !session_proposal_synced_for_connection_) {
    // NJClient reports OK and the replacement audio path starts an initial
    // placeholder interval before the first server configuration becomes
    // active. Wait until the active interval agrees with the server control
    // snapshot so the placeholder can never become the proposal baseline.
    session_bpm_ = actual_session_bpm_;
    session_bpi_ = actual_session_bpi_;
    last_sent_session_bpm_ = RoundedSessionBpm(session_bpm_);
    last_sent_session_bpi_ = RoundedSessionBpi(session_bpi_);
    session_bpm_sync_pending_ = false;
    session_bpi_sync_pending_ = false;
    session_proposal_synced_for_connection_ = true;
    DebugLogf("bridge", "Proposal timing synced from server: %.2f BPM / %d BPI",
              session_bpm_, session_bpi_);
  }
  if ((multitrack_capture_enabled || wav_stem_export_enabled) && multitrack_capture_active_ &&
      connection_state_ == kConnectionStateConnected) {
    multitrack_capture_status_text_ =
        wav_stem_export_enabled ? "Capturing stems source" : "Writing clips";
  } else if ((multitrack_capture_enabled || wav_stem_export_enabled) &&
             !multitrack_capture_directory_.empty()) {
    multitrack_capture_status_text_ = recording_requested ? "Armed" : "Ready";
  } else if (!multitrack_capture_enabled && !wav_stem_export_enabled) {
    multitrack_capture_status_text_ = "Idle";
  }
  const bool bpm_vote_debounce_elapsed =
      session_bpm_last_changed_ms_ == 0 ||
      (now_ms - session_bpm_last_changed_ms_) >= kSessionBpmVoteDebounceMs;
  const bool bpi_vote_debounce_elapsed =
      session_bpi_last_changed_ms_ == 0 ||
      (now_ms - session_bpi_last_changed_ms_) >= kSessionBpiVoteDebounceMs;
  if (connected_ && session_bpm_sync_pending_ && bpm_vote_debounce_elapsed) {
    const int target_bpm = RoundedSessionBpm(session_bpm_);
    char vote_command[64];
    std::snprintf(vote_command, sizeof(vote_command), "!vote bpm %d", target_bpm);
    bool vote_sent = false;
    {
      std::lock_guard<std::mutex> lock(client_mutex_);
      if (client_ != nullptr) {
        client_->ChatMessage_Send("MSG", vote_command);
        vote_sent = true;
      }
    }
    if (vote_sent) {
      last_sent_session_bpm_ = target_bpm;
      session_bpm_sync_pending_ = false;
      DebugLogf("bridge", "Sent vote command: %s", vote_command);
    }
  }
  if (connected_ && session_bpi_sync_pending_ && bpi_vote_debounce_elapsed) {
    const int target_bpi = RoundedSessionBpi(session_bpi_);
    char vote_command[64];
    std::snprintf(vote_command, sizeof(vote_command), "!vote bpi %d", target_bpi);
    bool vote_sent = false;
    {
      std::lock_guard<std::mutex> lock(client_mutex_);
      if (client_ != nullptr) {
        client_->ChatMessage_Send("MSG", vote_command);
        vote_sent = true;
      }
    }
    if (vote_sent) {
      last_sent_session_bpi_ = target_bpi;
      session_bpi_sync_pending_ = false;
      DebugLogf("bridge", "Sent vote command: %s", vote_command);
    }
  }
  if (connection_state_ != prev_connection_state) {
    DebugLogf("bridge",
              "Connection state transition: %s -> %s",
              ConnectionStateName(prev_connection_state),
              ConnectionStateName(connection_state_));
  }
  if (last_failure_reason_ != prev_last_failure_reason) {
    DebugLogf("bridge",
              "Last failure transition: %s -> %s",
              LastFailureName(prev_last_failure_reason),
              LastFailureName(last_failure_reason_));
  }
  if (level_diagnostics_enabled_ &&
      (level_diagnostics_last_log_ms_ == 0 ||
       (now_ms - level_diagnostics_last_log_ms_) >= kLevelDiagnosticsLogIntervalMs)) {
    const float dry_peak = ExchangePeakAtomic(&diagnostics_dry_peak_bits_);
    const float return_peak = ExchangePeakAtomic(&diagnostics_return_peak_bits_);
    const float output_peak = ExchangePeakAtomic(&diagnostics_output_peak_bits_);
    level_diagnostics_last_log_ms_ = now_ms;
    DebugLogf("levels",
              "state=%s remote_return=%.2f metronome=%.2f dry_peak=%.5f return_peak=%.5f output_peak=%.5f",
              ConnectionStateName(connection_state_),
              monitor_mix_.load(std::memory_order_acquire),
              metronome_level_.load(std::memory_order_acquire),
              static_cast<double>(dry_peak),
              static_cast<double>(return_peak),
              static_cast<double>(output_peak));
  }
#else
  connected_ = false;
  connection_state_ = kConnectionStateUnavailable;
  actual_session_bpm_ = session_bpm_;
  last_failure_reason_ = kLastFailureNone;
#endif
  ServiceCaptureRecorders();
  if (multitrack_capture_active_ && !local_stem_capture_directory_.empty()) {
    SaveStemRecoveryInfo(multitrack_capture_directory_, local_stem_capture_directory_,
                         session_capture_recorder_.GetActiveFilePath(),
                         static_cast<int>(sample_rate_),
                         session_capture_bits_per_sample_.load(std::memory_order_acquire),
                         take_local_stem_count_, take_archive_segment_);
  }
}

void NinjamBridge::CloseCaptureGate() {
  // An admitted block owns every writer until all its samples are queued.
  // Never wait on the audio thread, or for a future host callback.
  capture_gate_.fetch_and(kCaptureBusy, std::memory_order_acq_rel);
  while (capture_gate_.load(std::memory_order_acquire) & kCaptureBusy)
    std::this_thread::yield();
}

void NinjamBridge::ServiceCaptureRecorders() {
  ServiceSessionCaptureRecorder();
  ServiceLocalStemCaptureRecorders();
  const unsigned ready = (session_capture_recorder_.IsActive() ? kCaptureMix : 0U) |
      (local_stem_capture_active_.load(std::memory_order_acquire) ? kCaptureStems : 0U);
  if ((capture_gate_.load(std::memory_order_acquire) & ~kCaptureBusy) != ready) {
    CloseCaptureGate();
    capture_gate_.store(ready, std::memory_order_release);
  }
}

void NinjamBridge::ServiceSessionCaptureRecorder() {
  const bool should_record =
      recording_requested_.load(std::memory_order_acquire) &&
      session_capture_enabled_.load(std::memory_order_acquire);
  if (should_record && IsProcessing() && !session_capture_recorder_.IsActive() &&
      !session_capture_start_attempted_) {
    session_capture_start_attempted_ = true;
    const std::string recordings_dir =
        session_capture_directory_.empty() ? GetDefaultSessionCaptureDirectory()
                                           : session_capture_directory_;
    const bool connected = connection_state_ == kConnectionStateConnected;
    const std::string capture_host = connected ? connection_host_ : "offline";
    if (session_capture_recorder_.Start(sample_rate_, recordings_dir,
                                        capture_host, connection_user_,
                                        session_capture_bits_per_sample_.load(
                                            std::memory_order_acquire))) {
      take_started_mix_ = true;
      DebugLogf("bridge", "Session capture started mode=%s path=%s",
                connected ? "connected" : "offline-local",
                session_capture_recorder_.GetActiveFilePath().c_str());
    } else {
      DebugLogf("bridge", "Session capture start failed dir=%s status=%s",
                recordings_dir.c_str(),
                session_capture_recorder_.GetStatusText().c_str());
    }
  } else if (!should_record && session_capture_recorder_.NeedsCleanup()) {
    DebugLogf("bridge", "Session capture stopping status=%s",
              session_capture_recorder_.GetStatusText().c_str());
    CloseCaptureGate();
    session_capture_recorder_.Stop();
  }
  if (!should_record) {
    session_capture_start_attempted_ = false;
  }
}

void NinjamBridge::StopLocalStemCaptureRecorders() {
  CloseCaptureGate();
  for (auto& stem : playback_stems_) {
    stem->recorder.Stop();
    if (stem->recorder.GetState() == SessionCaptureState::kCompleted)
      saved_local_stems_directory_ = stem->recorder.GetDirectory();
  }
  playback_stems_.clear();
  bool had_capture =
      local_stem_capture_active_.load(std::memory_order_acquire);
  for (auto& recorder : local_stem_recorders_) {
    const bool needs_cleanup = recorder.NeedsCleanup();
    had_capture = had_capture || needs_cleanup;
    recorder.Stop();
    if (needs_cleanup && recorder.GetState() == SessionCaptureState::kCompleted)
      saved_local_stems_directory_ = recorder.GetDirectory();
  }
  local_stem_capture_active_.store(false, std::memory_order_release);
  local_stem_capture_start_attempted_ = false;
  if (had_capture && !local_stem_capture_directory_.empty()) {
    multitrack_capture_status_text_ = "Saved local WAV stems";
  }
}

void NinjamBridge::ServiceLocalStemCaptureRecorders() {
  const bool should_record =
      recording_requested_.load(std::memory_order_acquire) &&
      wav_stem_export_enabled_.load(std::memory_order_acquire);
  if (!should_record) {
    local_stem_capture_start_attempted_ = false;
    bool needs_cleanup = false;
    for (const auto& recorder : local_stem_recorders_) {
      needs_cleanup = needs_cleanup || recorder.NeedsCleanup();
    }
    if (needs_cleanup || !playback_stems_.empty()) {
      StopLocalStemCaptureRecorders();
    }
    return;
  }
  if (local_stem_capture_active_.load(std::memory_order_acquire)) {
    const bool any_recorder_active = std::any_of(
        local_stem_recorders_.begin(), local_stem_recorders_.end(),
        [](const SessionCaptureRecorder& recorder) { return recorder.IsActive(); });
    if (any_recorder_active || std::any_of(playback_stems_.begin(), playback_stems_.end(),
            [](const auto& stem) { return stem->recorder.IsActive(); })) {
      return;
    }
    StopLocalStemCaptureRecorders();
    local_stem_capture_start_attempted_ = true;
    multitrack_capture_status_text_ = "WAV stem recording error";
    return;
  }
  if (!IsProcessing() || local_stem_capture_start_attempted_) {
    return;
  }
  std::array<LocalInputRouteConfig, kMaxSupportedLocalInputPairs> routes{};
  bool has_enabled_route = false;
  for (int route_index = 0; route_index < kMaxSupportedLocalInputPairs;
       ++route_index) {
    auto& route = routes[static_cast<std::size_t>(route_index)];
    route = GetLocalInputRouteConfig(route_index);
    has_enabled_route = has_enabled_route || (route.configured && route.enabled);
  }
  if (!has_enabled_route && !multitrack_capture_active_) {
    multitrack_capture_status_text_ =
        "WAV stems unavailable: no enabled inputs";
    return;
  }

  local_stem_capture_start_attempted_ = true;
  const std::string recordings_root =
      session_capture_directory_.empty() ? GetDefaultSessionCaptureDirectory()
                                         : session_capture_directory_;
  local_stem_capture_directory_ =
      CreateWavStemCaptureDirectory(recordings_root);
  if (local_stem_capture_directory_.empty()) {
    multitrack_capture_status_text_ = "WAV stems unavailable";
    return;
  }

  bool started_any = false;
  int stem_number = 0;
  const auto connection_settings = GetConnectionSettings();
  for (int route_index = 0; route_index < kMaxSupportedLocalInputPairs;
       ++route_index) {
    const auto& route = routes[static_cast<std::size_t>(route_index)];
    if (!route.configured || !route.enabled) {
      continue;
    }
    const std::string route_name =
        route.name.empty() ? "input-" + std::to_string(route_index + 1)
                           : route.name;
    char numbered_scope[32];
    std::snprintf(numbered_scope, sizeof(numbered_scope), "%02d-local",
                  ++stem_number);
    if (local_stem_recorders_[static_cast<std::size_t>(route_index)].Start(
            sample_rate_, local_stem_capture_directory_, route_name,
            connection_settings.user,
            session_capture_bits_per_sample_.load(std::memory_order_acquire),
            numbered_scope)) {
      started_any = true;
    }
  }
  take_local_stem_count_ = stem_number;
  bool incomplete_playback = false;
#if MRNINJAM_HAS_NJCLIENT_RUNTIME
  // RAW clips use project positions and may arrive while playback is stopped.
  // Also print the Session RECORD lanes on the same sample clock as the mix.
  if (multitrack_capture_active_) {
    for (const auto& user : GetSessionOverview().remote_users) {
      for (const auto& channel : user.channels) {
        if (channel.channel_mode != kChannelModeSession || !channel.subscribed ||
            RemoteRouteSlotIndex(user.runtime_user_index, channel.runtime_channel_index) < 0)
          continue;
        // Bound the number of extra disk workers and their ten-second rings.
        if (playback_stems_.size() >= kMaxRemoteUsers) {
          incomplete_playback = true;
          break;
        }
        auto stem = std::make_unique<PlaybackStem>();
        stem->user_id = MrNinjamNJClient::SessionUserId(user.name);
        stem->channel = channel.runtime_channel_index;
        stem->left.resize(prepared_maximum_frame_count_);
        stem->right.resize(prepared_maximum_frame_count_);
        const auto scope = "session-playback-" + std::to_string(playback_stems_.size() + 1);
        if (stem->recorder.Start(sample_rate_, local_stem_capture_directory_, channel.name,
                user.name.substr(0, user.name.find('@')), session_capture_bits_per_sample_.load(std::memory_order_acquire),
                scope)) {
          playback_stems_.push_back(std::move(stem));
          started_any = true;
        } else {
          incomplete_playback = true;
        }
      }
    }
  }
#endif
  local_stem_capture_active_.store(started_any, std::memory_order_release);
  multitrack_capture_status_text_ =
      started_any ? "Writing local WAV stems"
                  : "WAV stems unavailable: no enabled inputs";
  if (incomplete_playback) {
    multitrack_capture_status_text_ = "Some Session playback stems could not start";
    DebugLog("bridge", "Session playback stem limit reached or file unavailable");
  }
  DebugLogf("bridge", "Local WAV stem capture started=%d path=%s",
            started_any ? 1 : 0, local_stem_capture_directory_.c_str());
}

bool NinjamBridge::IsInitialized() const {
  return state_.load(std::memory_order_acquire) != RuntimeState::kUninitialized;
}

bool NinjamBridge::IsActive() const {
  const RuntimeState current_state = state_.load(std::memory_order_acquire);
  return current_state == RuntimeState::kActive ||
         current_state == RuntimeState::kProcessing;
}

bool NinjamBridge::IsProcessing() const {
  return state_.load(std::memory_order_acquire) == RuntimeState::kProcessing;
}

std::size_t NinjamBridge::GetPreparedMaximumFrameCount() const {
  return prepared_maximum_frame_count_;
}

std::uint64_t NinjamBridge::GetOversizedAudioBlockCount() const {
  return oversized_audio_block_count_.load(std::memory_order_acquire);
}

double NinjamBridge::GetSampleRate() const {
  return sample_rate_;
}

void NinjamBridge::SetConnectRequested(const bool value) {
  const bool was_requested = connect_requested_.load(std::memory_order_acquire);
  if (!value && multitrack_capture_active_) FinishMultitrackCapture();
  if (value && !was_requested) {
    interval_position_valid_.store(false, std::memory_order_release);
#if MRNINJAM_HAS_NJCLIENT_RUNTIME
    {
      std::lock_guard<std::mutex> lock(client_mutex_);
      server_timing_generation_at_connect_ =
          client_ != nullptr ? client_->GetServerTimingGeneration() : 0U;
    }
    if (disconnect_pending_) {
      std::lock_guard<std::mutex> lock(client_mutex_);
      if (client_ != nullptr) {
        client_->Disconnect();
      }
      applied_local_channel_topology_revision_.store(0, std::memory_order_release);
      disconnect_pending_ = false;
      disconnect_pending_since_ms_ = 0;
      disconnect_completed_ms_ = MonotonicNowMs();
      last_nj_status_ = 9999;
      DebugLog("bridge", "Pending disconnect finalized before reconnect");
    }
#endif
    connect_attempt_started_ = false;
    last_connect_attempt_ms_ = 0;
    connect_attempt_started_ms_ = 0;
    connect_timeout_reported_ = false;
    connect_attempt_count_ = 0;
    last_failure_reason_ = kLastFailureNone;
    session_proposal_synced_for_connection_ = false;
    disconnect_pending_ = false;
    disconnect_pending_since_ms_ = 0;
  }
  connect_requested_.store(value, std::memory_order_release);
  if (!connect_requested_.load(std::memory_order_acquire)) {
    interval_position_valid_.store(false, std::memory_order_release);
    connected_ = false;
    connect_attempt_started_ = false;
    last_connect_attempt_ms_ = 0;
    connect_attempt_started_ms_ = 0;
    connect_timeout_reported_ = false;
    last_failure_reason_ = kLastFailureNone;
    session_proposal_synced_for_connection_ = false;
    disconnect_pending_ = true;
    disconnect_pending_since_ms_ = MonotonicNowMs();
  }
  DebugLogf("bridge",
            "SetConnectRequested=%d",
            connect_requested_.load(std::memory_order_acquire) ? 1 : 0);
}

bool NinjamBridge::IsConnectRequested() const {
  return connect_requested_.load(std::memory_order_acquire);
}

bool NinjamBridge::IsConnected() const {
  return connected_;
}

bool NinjamBridge::IsRuntimeConnectionAvailable() const {
#if MRNINJAM_HAS_NJCLIENT_RUNTIME
  return !connection_host_.empty();
#else
  return false;
#endif
}

ConnectionSettings NinjamBridge::GetConnectionSettings() const {
  ConnectionSettings settings;
  settings.host = connection_host_;
  settings.user = connection_user_.empty() ? "anonymous" : connection_user_;
  settings.pass = connection_pass_;
  settings.recordings_path = session_capture_directory_;
  settings.playback_profile = playback_profile_;
  settings.source = GetConnectionConfigPath();
  return settings;
}

void NinjamBridge::ApplyConnectionSettings(const ConnectionSettings& settings) {
  const ConnectionSettingsValidationResult validation =
      ValidateConnectionSettings(settings, false);
  if (!validation.ok) {
    connection_host_.clear();
    connection_user_ = "anonymous";
    connection_pass_.clear();
    connection_state_ = kConnectionStateUnavailable;
    connection_config_loaded_ = true;
    DebugLogf("bridge", "ApplyConnectionSettings invalid settings: %s", validation.message.c_str());
    return;
  }

  if (connection_host_ != settings.host) {
    server_license_consent_.ClearForServerChange();
    server_license_decision_pending_.store(false, std::memory_order_release);
    server_license_connection_stopped_.store(false, std::memory_order_release);
  }
  // A directory edit must not tear down the live send channels.
  const bool endpoint_changed = connection_host_ != settings.host ||
      connection_user_ != (settings.user.empty() ? "anonymous" : settings.user) ||
      connection_pass_ != settings.pass;
  if (session_capture_directory_ != settings.recordings_path) {
    session_capture_start_attempted_ = false;
  }
  if (session_capture_directory_ != settings.recordings_path || playback_profile_ != settings.playback_profile) {
    playback_profile_ = settings.playback_profile;
#if MRNINJAM_HAS_NJCLIENT_RUNTIME
    std::lock_guard<std::mutex> lock(client_mutex_);
    if (client_) {
      client_->playback_recordings = settings.recordings_path;
      client_->playback_profile = playback_profile_;
    }
#endif
  }
  connection_host_ = settings.host;
  connection_user_ = settings.user.empty() ? "anonymous" : settings.user;
  connection_pass_ = settings.pass;
  session_capture_directory_ = settings.recordings_path;
  connection_config_loaded_ = true;
  if (endpoint_changed)
    applied_local_channel_topology_revision_.store(0, std::memory_order_release);

  if (!connected_ && !connect_requested_.load(std::memory_order_acquire)) {
    connection_state_ = connection_host_.empty() ? kConnectionStateUnavailable
                                                 : kConnectionStateDisconnected;
    last_failure_reason_ = kLastFailureNone;
    connect_attempt_started_ = false;
    last_connect_attempt_ms_ = 0;
    connect_attempt_started_ms_ = 0;
    connect_timeout_reported_ = false;
  }

  DebugLogf("bridge",
            "ApplyConnectionSettings endpoint_configured=%d identity_configured=%d recordings_dir=%s",
            connection_host_.empty() ? 0 : 1,
            connection_user_.empty() ? 0 : 1,
            session_capture_directory_.empty() ? "<default>" : session_capture_directory_.c_str());
}

ServerLicenseAgreement NinjamBridge::GetPendingServerLicenseAgreement() const {
  return server_license_consent_.GetPendingAgreement();
}

bool NinjamBridge::AcceptPendingServerLicenseAgreement() {
  if (!server_license_consent_.AcceptPendingAgreement()) return false;
  server_license_decision_pending_.store(false, std::memory_order_release);
  server_license_connection_stopped_.store(false, std::memory_order_release);
#if MRNINJAM_HAS_NJCLIENT_RUNTIME
  {
    std::lock_guard<std::mutex> lock(client_mutex_);
    if (client_ != nullptr) client_->Disconnect();
  }
#endif
  connect_attempt_started_ = false;
  last_connect_attempt_ms_ = 0;
  connect_attempt_started_ms_ = 0;
  connect_timeout_reported_ = false;
  last_failure_reason_ = kLastFailureNone;
  disconnect_pending_ = false;
  disconnect_pending_since_ms_ = 0;
  connect_requested_.store(true, std::memory_order_release);
  return true;
}

void NinjamBridge::DeclinePendingServerLicenseAgreement() {
  server_license_consent_.DeclinePendingAgreement();
  server_license_decision_pending_.store(false, std::memory_order_release);
  server_license_connection_stopped_.store(false, std::memory_order_release);
  SetConnectRequested(false);
}

void NinjamBridge::DismissPendingServerLicenseAgreement() {
  server_license_consent_.DismissPendingAgreement();
  server_license_decision_pending_.store(false, std::memory_order_release);
  server_license_connection_stopped_.store(false, std::memory_order_release);
  SetConnectRequested(false);
}

int NinjamBridge::GetConnectionState() const {
  return connection_state_;
}

int NinjamBridge::GetLastFailureReason() const {
  return last_failure_reason_;
}

int NinjamBridge::GetConnectAttemptCount() const {
  return connect_attempt_count_;
}

SessionOverview NinjamBridge::GetSessionOverview() const {
  SessionOverview overview;
  overview.host_name = connection_host_;
  overview.effective_user = connection_user_;

#if MRNINJAM_HAS_NJCLIENT_RUNTIME
  std::lock_guard<std::mutex> lock(client_mutex_);
  if (client_ == nullptr) {
    return overview;
  }

  const char* host_name = client_->GetHostName();
  if (host_name != nullptr && host_name[0] != '\0') {
    overview.host_name = host_name;
  }
  const char* effective_user = client_->GetUser();
  if (effective_user != nullptr && effective_user[0] != '\0') {
    overview.effective_user = effective_user;
  }

  const int status = client_->GetStatus();
  if (status != NJClient::NJC_STATUS_OK) {
    return overview;
  }

  overview.actual_bpi = client_->GetBPI();
  overview.remote_user_count = client_->GetNumUsers();
  overview.remote_users.reserve(static_cast<std::size_t>(std::max(overview.remote_user_count, 0)));

  for (int user_index = 0; user_index < overview.remote_user_count; ++user_index) {
    float user_volume = 1.0f;
    float user_pan = 0.0f;
    bool user_muted = false;
    const char* user_name = client_->GetUserState(user_index, &user_volume, &user_pan, &user_muted);
    if (user_name == nullptr || user_name[0] == '\0') {
      continue;
    }

    RemoteUserInfo user_info;
    user_info.group = GetMixerGroup(user_index);
    user_info.monitor_solo = user_index < kMaxRemoteUsers &&
        (remote_user_solo_mask_.load(std::memory_order_relaxed) &
         (std::uint32_t{1} << user_index)) != 0;
    user_info.runtime_user_index = user_index;
    user_info.name = user_name;
    user_info.volume =
        remote_user_monitor_levels_[static_cast<std::size_t>(
            std::clamp(user_index, 0, kMaxRemoteUsers - 1))]
            .load(std::memory_order_acquire);
    user_info.pan = static_cast<double>(user_pan);
    user_info.muted =
        remote_user_monitor_muted_[static_cast<std::size_t>(
            std::clamp(user_index, 0, kMaxRemoteUsers - 1))]
            .load(std::memory_order_acquire);

    for (int channel_index = 0;; ++channel_index) {
      const int channel_id = client_->EnumUserChannels(user_index, channel_index);
      if (channel_id < 0) {
        break;
      }

      RemoteUserChannelInfo channel_info;
      channel_info.runtime_user_index = user_index;
      channel_info.runtime_channel_index = channel_id;
      bool subscribed = false;
      float channel_volume = 1.0f;
      float channel_pan = 0.0f;
      bool channel_muted = false;
      bool channel_solo = false;
      int output_channel = 0;
      int channel_flags = 0;
      const char* channel_name = client_->GetUserChannelState(user_index,
                                                              channel_id,
                                                              &subscribed,
                                                              &channel_volume,
                                                              &channel_pan,
                                                              &channel_muted,
                                                              &channel_solo,
                                                              &output_channel,
                                                              &channel_flags);
      if (channel_name != nullptr && channel_name[0] != '\0') {
        channel_info.name = channel_name;
      } else {
        char fallback_name[32];
        std::snprintf(fallback_name, sizeof(fallback_name), "Channel %02d", channel_id + 1);
        channel_info.name = fallback_name;
      }
      channel_info.key =
          std::to_string(user_index) + "\x1f" + std::to_string(channel_id);
      channel_info.live_send_attenuation = DecodeLiveSendAttenuation(
          client_->GetChannelMetadataVolume(user_index, channel_id));
      channel_info.subscribed = subscribed;
      if (user_index < kMaxRemoteUsers && channel_id < 32 &&
          !user_info.group.receive) {
        channel_info.subscribed =
            (remote_groups_[user_index].disabled_tracks &
             (std::uint32_t{1} << channel_id)) == 0;
      }
      const int route_slot = RemoteRouteSlotIndex(user_index, channel_id);
      if (route_slot >= 0) {
        const auto& route =
            remote_route_slots_[static_cast<std::size_t>(route_slot)];
        channel_info.volume =
            route.record_level.load(std::memory_order_acquire);
        channel_info.pan = route.record_pan.load(std::memory_order_acquire);
        channel_info.muted =
            route.record_muted.load(std::memory_order_acquire);
        channel_info.solo =
            route.record_solo.load(std::memory_order_acquire);
        channel_info.monitor_volume =
            route.monitor_level.load(std::memory_order_acquire);
        channel_info.monitor_pan =
            route.monitor_pan.load(std::memory_order_acquire);
        channel_info.monitor_muted =
            route.monitor_muted.load(std::memory_order_acquire);
        channel_info.monitor_solo =
            route.monitor_solo.load(std::memory_order_acquire);
        channel_info.audition_record =
            route.audition_record.load(std::memory_order_acquire);
        channel_info.output_pair_index =
            route.output_pair_index.load(std::memory_order_acquire);
      } else {
        channel_info.volume = static_cast<double>(channel_volume);
        channel_info.pan = static_cast<double>(channel_pan);
        channel_info.muted = channel_muted;
        channel_info.solo = channel_solo;
        channel_info.output_pair_index = DecodeOutputRoute(output_channel);
      }
      channel_info.channel_mode = (channel_flags & 2) != 0
                                      ? kChannelModeVoiceChat
                                      : ((channel_flags & 4) != 0 ? kChannelModeSession
                                                                 : kChannelModeNormal);
      channel_info.session_waiting = channel_info.channel_mode == kChannelModeSession &&
          !host_playing_.load(std::memory_order_relaxed);
      const int decoder_channel_count =
          client_->GetUserChannelCount(user_index, channel_id);
      channel_info.channel_count = decoder_channel_count;
      if (route_slot >= 0) {
        auto& observed = remote_observed_channel_counts_[static_cast<std::size_t>(route_slot)];
        if (decoder_channel_count > 0) {
          int unknown = 0;
          observed.compare_exchange_strong(unknown, decoder_channel_count);
        }
        channel_info.channel_count = observed.load(std::memory_order_acquire);
      }
      user_info.channels.push_back(std::move(channel_info));
    }

    overview.remote_users.push_back(std::move(user_info));
  }
#endif

  return overview;
}

std::string NinjamBridge::GetSessionFeedText() const {
  std::lock_guard<std::mutex> lock(session_feed_mutex_);
  std::string text;
  for (const auto& line : session_feed_lines_) {
    if (!text.empty()) {
      text += '\n';
    }
    text += line;
  }
  if (text.empty()) {
    if (!session_topic_.empty()) {
      return "Topic: " + session_topic_;
    }
    return connection_state_ == kConnectionStateConnected
               ? "No topic or session messages yet."
               : "Connect to a session to see topic and session messages.";
  }
  return text;
}

bool NinjamBridge::SendChatMessage(const std::string& text) {
#if MRNINJAM_HAS_NJCLIENT_RUNTIME
  if (text.empty()) {
    return false;
  }

  std::lock_guard<std::mutex> lock(client_mutex_);
  if (client_ == nullptr || !connected_) {
    return false;
  }

  DebugLogf("bridge", "SendChatMessage bytes=%zu", text.size());
  client_->ChatMessage_Send("MSG", text.c_str());
  return true;
#else
  (void)text;
  return false;
#endif
}

void NinjamBridge::SetSessionBpm(const double value) {
  const double next = ClampSessionBpm(value);
  if (std::fabs(next - session_bpm_) <= 1.0e-9) {
    return;
  }
  session_bpm_ = next;
  if (connected_) session_proposal_synced_for_connection_ = true;
  session_bpm_last_changed_ms_ = MonotonicNowMs();
  const int target_bpm = RoundedSessionBpm(session_bpm_);
  if (connected_ && target_bpm != last_sent_session_bpm_) {
    session_bpm_sync_pending_ = true;
  } else if (!connected_) {
    session_bpm_sync_pending_ = false;
  }
  DebugLogf("bridge", "SetSessionBpm=%.2f", session_bpm_);
}

void NinjamBridge::SubmitTimingVote(const double bpm, const int bpi) {
  session_bpm_ = ClampSessionBpm(bpm);
  session_bpi_ = ClampSessionBpi(bpi);
  const std::uint64_t now_ms = MonotonicNowMs();
  session_proposal_synced_for_connection_ = connected_;
  session_bpm_sync_pending_ =
      connected_ && RoundedSessionBpm(session_bpm_) != last_sent_session_bpm_;
  session_bpi_sync_pending_ =
      connected_ && RoundedSessionBpi(session_bpi_) != last_sent_session_bpi_;
  if (session_bpm_sync_pending_) session_bpm_last_changed_ms_ = now_ms;
  if (session_bpi_sync_pending_) session_bpi_last_changed_ms_ = now_ms;
  DebugLogf("bridge",
            "SubmitTimingVote=%.2f BPM / %d BPI pending_bpm=%d pending_bpi=%d",
            session_bpm_, session_bpi_, session_bpm_sync_pending_ ? 1 : 0,
            session_bpi_sync_pending_ ? 1 : 0);
}

double NinjamBridge::GetSessionBpm() const {
  return session_bpm_;
}

double NinjamBridge::GetActualSessionBpm() const {
  return actual_session_bpm_;
}

double NinjamBridge::GetSessionIntervalProgress() const {
  const int length = interval_length_samples_.load(std::memory_order_acquire);
  const int position = interval_position_samples_.load(std::memory_order_acquire);
  if (length <= 0)
    return 0.0;
  return std::clamp(static_cast<double>(position) / static_cast<double>(length), 0.0, 0.999999);
}

bool NinjamBridge::HasSessionIntervalPosition() const {
  return interval_position_valid_.load(std::memory_order_acquire) && IsConnected();
}

bool NinjamBridge::HasSessionProposalSyncedForConnection() const {
  return connected_ && session_proposal_synced_for_connection_;
}

void NinjamBridge::SetSessionBpi(const int value) {
  const int next = ClampSessionBpi(value);
  if (next == session_bpi_) {
    return;
  }
  session_bpi_ = next;
  if (connected_) session_proposal_synced_for_connection_ = true;
  session_bpi_last_changed_ms_ = MonotonicNowMs();
  if (connected_ && session_bpi_ != last_sent_session_bpi_) {
    session_bpi_sync_pending_ = true;
  } else if (!connected_) {
    session_bpi_sync_pending_ = false;
  }
  DebugLogf("bridge", "SetSessionBpi=%d", session_bpi_);
}

int NinjamBridge::GetSessionBpi() const {
  return session_bpi_;
}

int NinjamBridge::GetActualSessionBpi() const {
  return actual_session_bpi_;
}

int NinjamBridge::ClampSessionBpi(const int value) {
  return std::clamp(value, kSessionBpiMin, kSessionBpiMax);
}

double NinjamBridge::ClampSessionBpm(const double value) {
  if (!std::isfinite(value)) {
    return kSessionBpmDefault;
  }
  return std::clamp(value, kSessionBpmMin, kSessionBpmMax);
}

void NinjamBridge::SetMonitorMix(const double value) {
  const double next = ClampMonitorMix(value);
  const double prev = monitor_mix_.load(std::memory_order_acquire);
  if (std::fabs(next - prev) <= 1.0e-9) {
    return;
  }
  monitor_mix_.store(next, std::memory_order_release);
  DebugLogf("bridge", "SetMonitorMix=%.3f", next);
}

double NinjamBridge::GetMonitorMix() const {
  return monitor_mix_.load(std::memory_order_acquire);
}

double NinjamBridge::ClampMonitorMix(const double value) {
  if (!std::isfinite(value)) {
    return kMonitorMixDefault;
  }
  return std::clamp(value, kMonitorMixMin, kMonitorMixMax);
}

double NinjamBridge::ClampLocalInputSendLevel(const double value) {
  if (!std::isfinite(value)) {
    return kLocalInputSendLevelDefault;
  }
  return std::clamp(value, kLocalInputSendLevelMin, kLocalInputSendLevelMax);
}

double NinjamBridge::ClampLocalInputMonitorLevel(const double value) {
  if (!std::isfinite(value)) {
    return kLocalInputMonitorLevelDefault;
  }
  return std::clamp(value, kLocalInputMonitorLevelMin, kLocalInputMonitorLevelMax);
}

void NinjamBridge::SetMetronomeLevel(const double value) {
  const double next = ClampMetronomeLevel(value);
  const double prev = metronome_level_.load(std::memory_order_acquire);
  if (std::fabs(next - prev) <= 1.0e-9) {
    return;
  }
  metronome_level_.store(next, std::memory_order_release);
  DebugLogf("bridge", "SetMetronomeLevel=%.3f", next);
}

double NinjamBridge::GetMetronomeLevel() const {
  return metronome_level_.load(std::memory_order_acquire);
}

void NinjamBridge::SetMetronomeEnabled(const bool value) {
  const bool previous = metronome_enabled_.exchange(value, std::memory_order_acq_rel);
  if (previous != value) {
    DebugLogf("bridge", "SetMetronomeEnabled=%d", value ? 1 : 0);
  }
}

bool NinjamBridge::IsMetronomeEnabled() const {
  return metronome_enabled_.load(std::memory_order_acquire);
}

double NinjamBridge::ClampMetronomeLevel(const double value) {
  if (!std::isfinite(value)) {
    return kMetronomeLevelDefault;
  }
  return std::clamp(value, kMetronomeLevelMin, kMetronomeLevelMax);
}

MonitorBusSettings NinjamBridge::GetMonitorBusSettings() const {
  MonitorBusSettings settings;
  for (std::size_t i = 0; i < settings.pan.size(); ++i)
    settings.pan[i] = monitor_bus_pan_[i].load(std::memory_order_relaxed);
  settings.mute_mask = monitor_bus_mute_mask_.load(std::memory_order_relaxed);
  settings.solo_mask = monitor_bus_solo_mask_.load(std::memory_order_relaxed);
  settings.click_output_route = click_output_route_.load(std::memory_order_relaxed);
  return settings;
}

void NinjamBridge::SetMonitorBusSettings(const MonitorBusSettings& settings) {
  for (std::size_t i = 0; i < settings.pan.size(); ++i) {
    const double pan = settings.pan[i];
    monitor_bus_pan_[i].store(std::isfinite(pan) ? std::clamp(pan, -1.0, 1.0) : 0.0,
                              std::memory_order_relaxed);
  }
  constexpr auto bus_mask = (std::uint32_t{1} << MonitorBusSettings::Count) - 1;
  monitor_bus_mute_mask_.store(settings.mute_mask & bus_mask, std::memory_order_relaxed);
  monitor_bus_solo_mask_.store(settings.solo_mask & bus_mask, std::memory_order_relaxed);
  click_output_route_.store(std::clamp(settings.click_output_route, 0, kMaximumOutputRoute),
                           std::memory_order_relaxed);
}

std::array<float, 2> NinjamBridge::ConsumeMetronomePeaks() const {
#if MRNINJAM_HAS_NJCLIENT_RUNTIME
  if (client_ != nullptr) return client_->ConsumeMetronomePeaks();
#endif
  return {};
}

std::array<float, 2> NinjamBridge::ConsumeLocalMonitorPeaks() const {
  return {ExchangePeakAtomic(&local_monitor_bus_peaks_[0]),
          ExchangePeakAtomic(&local_monitor_bus_peaks_[1])};
}

std::array<float, 2> NinjamBridge::ConsumeRemoteMonitorPeaks() const {
  return {ExchangePeakAtomic(&remote_monitor_master_peak_left_bits_),
          ExchangePeakAtomic(&remote_monitor_master_peak_right_bits_)};
}

double NinjamBridge::GetSessionReturnPeakLevel() const {
  const auto peaks = ConsumeRemoteMonitorPeaks();
  return std::clamp(static_cast<double>(std::max(peaks[0], peaks[1])), 0.0, 1.0);
}

int NinjamBridge::RemoteRouteSlotIndex(const int user_index,
                                       const int channel_index) {
  if (user_index < 0 || user_index >= kMaxRemoteUsers ||
      channel_index < 0 || channel_index >= kMaxRemoteChannelsPerUser) {
    return -1;
  }
  return user_index * kMaxRemoteChannelsPerUser + channel_index;
}

void NinjamBridge::RemoteChannelAudioCallback(
    void* user_data, const int user_index, const int channel_index,
    const float* left, const float* right, const int channel_count,
    const int sample_offset, const int frame_count, const short metadata_volume,
    float& live_send_gain) {
  if (user_data == nullptr) return;
  const float target_gain = LiveSendGain(DecodeLiveSendAttenuation(metadata_volume));
  auto* bridge = static_cast<NinjamBridge*>(user_data);
  bridge->MixRemoteChannelAudio(
      user_index, channel_index, left, right, channel_count,
      sample_offset + bridge->current_remote_mix_offset_,
      frame_count, target_gain, &live_send_gain);
}

void NinjamBridge::MixRemoteChannelAudio(
    const int user_index, const int channel_index, const float* left,
    const float* right, const int channel_count, const int sample_offset,
    const int frame_count, const float target_gain, float* live_send_gain) const {
  const int slot_index = RemoteRouteSlotIndex(user_index, channel_index);
  if (slot_index < 0 || left == nullptr || frame_count <= 0 ||
      sample_offset < 0 ||
      static_cast<std::size_t>(sample_offset + frame_count) >
          current_remote_mix_frame_count_) {
    return;
  }
  const auto buses = GetMonitorBusSettings();
  const bool bus_audible = buses.audible(MonitorBusSettings::Remote);
  const double bus_pan = buses.pan[MonitorBusSettings::Remote];
  const float bus_left = static_cast<float>(1.0 - std::max(0.0, bus_pan));
  const float bus_right = static_cast<float>(1.0 + std::min(0.0, bus_pan));
  const bool stereo = channel_count > 1 && right != nullptr;
  remote_observed_channel_counts_[static_cast<std::size_t>(slot_index)].store(
      stereo ? 2 : 1, std::memory_order_release);
  const auto& slot = remote_route_slots_[static_cast<std::size_t>(slot_index)];
  const bool record_solo_active = std::any_of(
      remote_route_slots_.begin(), remote_route_slots_.end(),
      [](const RemoteRouteSlot& candidate) {
        return candidate.record_solo.load(std::memory_order_relaxed);
      });
  const bool monitor_solo_active = std::any_of(
      remote_route_slots_.begin(), remote_route_slots_.end(),
      [](const RemoteRouteSlot& candidate) {
        return candidate.monitor_solo.load(std::memory_order_relaxed);
      });
  const auto group = GetMixerGroup(user_index);
  if (!group.receive) return;
  const auto record_group_mask = record_group_solo_mask_.load();
  const bool record_audible =
      !group.muted && (record_group_mask == 0 || group.solo) &&
      !slot.record_muted.load(std::memory_order_relaxed) &&
      (!record_solo_active || slot.record_solo.load(std::memory_order_relaxed));
  const bool participant_muted =
      user_index >= 0 && user_index < kMaxRemoteUsers
          ? remote_user_monitor_muted_[static_cast<std::size_t>(user_index)].load(
                std::memory_order_relaxed)
          : false;
  const auto solo_mask = remote_user_solo_mask_.load(std::memory_order_relaxed);
  const bool participant_audible =
      solo_mask == 0 || (user_index >= 0 && user_index < kMaxRemoteUsers &&
                        (solo_mask & (std::uint32_t{1} << user_index)) != 0);
  const bool monitor_audible =
      participant_audible && !participant_muted &&
      !slot.monitor_muted.load(std::memory_order_relaxed) &&
      (!monitor_solo_active || slot.monitor_solo.load(std::memory_order_relaxed));
  const bool audition =
      group.audition || slot.audition_record.load(std::memory_order_relaxed);
  const float participant_level =
      user_index >= 0 && user_index < kMaxRemoteUsers
          ? static_cast<float>(
                remote_user_monitor_levels_[static_cast<std::size_t>(user_index)]
                    .load(std::memory_order_relaxed))
          : 1.0f;
  const float receive_master = static_cast<float>(
      ClampMonitorMix(monitor_mix_.load(std::memory_order_relaxed)));
  const float record_level =
      record_audible
          ? static_cast<float>(ClampRemoteChannelLevel(
                slot.record_level.load(std::memory_order_relaxed)) * group.gain)
          : 0.0f;
  const float record_pan = static_cast<float>(
      std::clamp(slot.record_pan.load(std::memory_order_relaxed), -1.0, 1.0));
  const float monitor_level =
      static_cast<float>(ClampRemoteChannelLevel(
          slot.monitor_level.load(std::memory_order_relaxed))) * participant_level * receive_master;
  // Smooth monitor gating with the per-lane live gain. Leave RECORD and AUD independent.
  const float monitor_target = monitor_audible ? target_gain : 0.0f;
  const float monitor_pan = static_cast<float>(
      std::clamp(slot.monitor_pan.load(std::memory_order_relaxed), -1.0, 1.0));
  const float output_level = bus_audible ? (audition ? record_level : monitor_level) : 0.0f;
  const int output_route =
      std::clamp(slot.output_pair_index.load(std::memory_order_relaxed),
                 0, kMaximumOutputRoute);
  float master_peak_left = 0.0f;
  float master_peak_right = 0.0f;
  float record_peak_left = 0.0f;
  float record_peak_right = 0.0f;
  float monitor_peak_left = 0.0f;
  float monitor_peak_right = 0.0f;
  float live_gain = live_send_gain && *live_send_gain >= 0.0f ? *live_send_gain : monitor_target;
  PlaybackStem* playback = nullptr;
#if MRNINJAM_HAS_NJCLIENT_RUNTIME
  if (capturing_playback_block_ && client_->CurrentSessionUserId() != 0) {
    for (const auto& stem : playback_stems_) {
      if (stem->user_id == client_->CurrentSessionUserId() && stem->channel == channel_index) {
        playback = stem.get();
        break;
      }
    }
  }
#endif
  const float live_step = 1.0f / static_cast<float>(std::max(1.0, sample_rate_ * 0.005));
  for (int frame = 0; frame < frame_count; ++frame) {
    const float source_left = left[frame];
    const float source_right = stereo ? right[frame] : source_left;
    const float record_left =
        source_left * record_level *
        (record_pan > 0.0f ? 1.0f - record_pan : 1.0f) * (1.0 - std::max(0.0, group.pan));
    const float record_right =
        source_right * record_level *
        (record_pan < 0.0f ? 1.0f + record_pan : 1.0f) * (1.0 + std::min(0.0, group.pan));
    live_gain += std::clamp(monitor_target - live_gain, -live_step, live_step);
    const float monitor_left =
        source_left * (monitor_level * live_gain) *
        (monitor_pan > 0.0f ? 1.0f - monitor_pan : 1.0f) * (1.0 - std::max(0.0, group.monitor_pan));
    const float monitor_right =
        source_right * (monitor_level * live_gain) *
        (monitor_pan < 0.0f ? 1.0f + monitor_pan : 1.0f) * (1.0 + std::min(0.0, group.monitor_pan));
    record_peak_left = std::max(record_peak_left, std::fabs(record_left));
    record_peak_right = std::max(record_peak_right, std::fabs(record_right));
    monitor_peak_left = std::max(monitor_peak_left, std::fabs(monitor_left));
    monitor_peak_right = std::max(monitor_peak_right, std::fabs(monitor_right));
    const std::size_t target_frame =
        static_cast<std::size_t>(sample_offset + frame);
    if (playback) {
      playback->left[target_frame] += record_left;
      playback->right[target_frame] += record_right;
    }
    if (session_capture_left_buffer_.size() > target_frame) {
      session_capture_left_buffer_[target_frame] += record_left;
      session_capture_right_buffer_[target_frame] += record_right;
    }
    if (output_level <= 0.0f) continue;
    const float output_left = (audition ? record_left : monitor_left) * bus_left;
    const float output_right = (audition ? record_right : monitor_right) * bus_right;
    master_peak_left = std::max(master_peak_left, std::fabs(output_left));
    master_peak_right = std::max(master_peak_right, std::fabs(output_right));
    if (output_route < kStereoOutputRouteCount) {
      const int first_channel = output_route * 2;
      if (first_channel + 1 < current_remote_mix_output_channel_count_) {
        routed_output_buffers_[static_cast<std::size_t>(first_channel)]
                              [target_frame] += output_left;
        routed_output_buffers_[static_cast<std::size_t>(first_channel + 1)]
                              [target_frame] += output_right;
      }
    } else {
      const int output_channel = output_route - kMonoOutputRouteBase;
      if (output_channel >= 0 &&
          output_channel < current_remote_mix_output_channel_count_) {
        routed_output_buffers_[static_cast<std::size_t>(output_channel)]
                              [target_frame] +=
            stereo ? (output_left + output_right) * 0.5f : output_left;
      }
    }
  }
  if (live_send_gain) *live_send_gain = live_gain;
  AccumulatePeakAtomic(
      &remote_record_peak_left_bits_[static_cast<std::size_t>(slot_index)],
      record_peak_left);
  AccumulatePeakAtomic(
      &remote_record_peak_right_bits_[static_cast<std::size_t>(slot_index)],
      record_peak_right);
  AccumulatePeakAtomic(
      &remote_monitor_peak_left_bits_[static_cast<std::size_t>(slot_index)],
      monitor_peak_left);
  AccumulatePeakAtomic(
      &remote_monitor_peak_right_bits_[static_cast<std::size_t>(slot_index)],
      monitor_peak_right);
  AccumulatePeakAtomic(&remote_monitor_master_peak_left_bits_,
                       master_peak_left);
  AccumulatePeakAtomic(&remote_monitor_master_peak_right_bits_,
                       master_peak_right);
}

double NinjamBridge::GetRemoteUserChannelPeakLevel(const int user_index,
                                                   const int channel_index,
                                                   const int channel) const {
  const int slot_index = RemoteRouteSlotIndex(user_index, channel_index);
  if (slot_index < 0) return 0.0;
  const auto index = static_cast<std::size_t>(slot_index);
  if (channel == 0)
    return static_cast<double>(
        ExchangePeakAtomic(&remote_record_peak_left_bits_[index]));
  if (channel == 1)
    return static_cast<double>(
        ExchangePeakAtomic(&remote_record_peak_right_bits_[index]));
  const auto left = ExchangePeakAtomic(&remote_record_peak_left_bits_[index]);
  const auto right = ExchangePeakAtomic(&remote_record_peak_right_bits_[index]);
  return static_cast<double>(std::max(left, right));
}

double NinjamBridge::GetRemoteUserChannelMonitorPeakLevel(
    const int user_index, const int channel_index, const int channel) const {
  const int slot_index = RemoteRouteSlotIndex(user_index, channel_index);
  if (slot_index < 0) return 0.0;
  const auto index = static_cast<std::size_t>(slot_index);
  if (channel == 0)
    return static_cast<double>(
        ExchangePeakAtomic(&remote_monitor_peak_left_bits_[index]));
  if (channel == 1)
    return static_cast<double>(
        ExchangePeakAtomic(&remote_monitor_peak_right_bits_[index]));
  const auto left = ExchangePeakAtomic(&remote_monitor_peak_left_bits_[index]);
  const auto right = ExchangePeakAtomic(&remote_monitor_peak_right_bits_[index]);
  return static_cast<double>(std::max(left, right));
}

void NinjamBridge::SetSessionCaptureEnabled(const bool value) {
  session_capture_enabled_.store(value, std::memory_order_release);
  session_capture_start_attempted_ = false;
  if (!value && session_capture_recorder_.NeedsCleanup()) {
    CloseCaptureGate();
    if (local_stem_capture_active_.load(std::memory_order_acquire))
      capture_gate_.store(kCaptureStems, std::memory_order_release);
    session_capture_recorder_.Stop();
  }
  DebugLogf("bridge", "SetSessionCaptureEnabled=%d", value ? 1 : 0);
}

void NinjamBridge::SetSessionCaptureBitsPerSample(const int value) {
  if (session_capture_recorder_.IsActive())
    return;
  session_capture_bits_per_sample_.store(value == 16 || value == 24 ? value : 32,
                                         std::memory_order_release);
}

int NinjamBridge::GetSessionCaptureBitsPerSample() const {
  return session_capture_bits_per_sample_.load(std::memory_order_acquire);
}

bool NinjamBridge::IsSessionCaptureEnabled() const {
  return session_capture_enabled_.load(std::memory_order_acquire);
}

bool NinjamBridge::IsSessionCaptureActive() const {
  return session_capture_recorder_.IsActive();
}

SessionCaptureState NinjamBridge::GetSessionCaptureState() const {
  return session_capture_recorder_.GetState();
}

std::string NinjamBridge::GetSessionCaptureStatusText() const {
  return session_capture_recorder_.GetStatusText();
}

std::string NinjamBridge::GetSessionCaptureDirectory() const {
  const std::string directory = session_capture_recorder_.GetDirectory();
  if (!directory.empty()) {
    return directory;
  }
  return session_capture_directory_.empty() ? GetDefaultSessionCaptureDirectory()
                                            : session_capture_directory_;
}

std::string NinjamBridge::GetPlaybackRoot(std::uint64_t& bytes, bool& failed) const {
  bytes = 0;
  failed = false;
#if MRNINJAM_HAS_NJCLIENT_RUNTIME
  std::lock_guard<std::mutex> lock(client_mutex_);
  if (client_) {
    bytes = client_->SessionBytes;
    failed = client_->SessionWriteFailed;
    return client_->playback_root;
  }
#endif
  return {};
}

std::string NinjamBridge::GetSavedRecordingPath() const {
  if (IsRecordingRequested() || multitrack_capture_active_ || remix_stem_exporter_.IsActive())
    return {};
  if (take_started_mix_ && GetSessionCaptureState() == SessionCaptureState::kCompleted)
    return session_capture_recorder_.GetActiveFilePath();
  if (take_started_stem_export_) {
    const auto progress = remix_stem_exporter_.GetProgress();
    if (progress.succeeded)
      return progress.output_directory;
  }
  if (!saved_local_stems_directory_.empty())
    return saved_local_stems_directory_;
  return saved_raw_directory_;
}

void NinjamBridge::SetRecordingRequested(const bool value) {
  if (value && remix_stem_exporter_.IsActive()) {
    DebugLog("bridge", "SetRecordingRequested ignored while WAV stem export is active");
    return;
  }
  if (value && !IsRecordingRequested()) {
    archive_start_failed_ = false;
    archive_incomplete_ = false;
    take_started_mix_ = false;
    take_local_stem_count_ = 0;
    take_archive_segment_ = 0;
    local_stem_capture_directory_.clear();
    take_started_stem_export_ = false;
    saved_local_stems_directory_.clear();
    saved_raw_directory_.clear();
  }
#if MRNINJAM_HAS_NJCLIENT_RUNTIME
  if (!value && client_) client_->StopArchiveAdmission();
#endif
  recording_requested_.store(value, std::memory_order_release);
  session_capture_start_attempted_ = false;
  local_stem_capture_start_attempted_ = false;
  if (!value) {
    CloseCaptureGate();
    session_capture_recorder_.Stop();
    StopLocalStemCaptureRecorders();
    if (multitrack_capture_active_) {
      FinishMultitrackCapture();
    } else {
      multitrack_capture_directory_.clear();
      multitrack_capture_status_text_ =
          (multitrack_capture_enabled_.load(std::memory_order_acquire) ||
           wav_stem_export_enabled_.load(std::memory_order_acquire))
              ? "Ready"
              : "Idle";
    }
  } else if ((multitrack_capture_enabled_.load(std::memory_order_acquire) ||
              wav_stem_export_enabled_.load(std::memory_order_acquire)) &&
             (multitrack_capture_status_text_.empty() || multitrack_capture_status_text_ == "Idle" ||
              multitrack_capture_status_text_ == "Ready")) {
    multitrack_capture_status_text_ = "Armed";
  }
  DebugLogf("bridge", "SetRecordingRequested=%d", value ? 1 : 0);
}

bool NinjamBridge::IsRecordingRequested() const {
  return recording_requested_.load(std::memory_order_acquire);
}

void NinjamBridge::SetMultitrackCaptureEnabled(const bool value) {
  if (value && multitrack_capture_active_) take_keep_raw_ = true;
  multitrack_capture_enabled_.store(value, std::memory_order_release);
  if (!value && !wav_stem_export_enabled_.load(std::memory_order_acquire)) {
    if (multitrack_capture_active_) FinishMultitrackCapture();
    multitrack_capture_status_text_ = "Idle";
  } else if (!multitrack_capture_active_) {
    multitrack_capture_status_text_ = IsRecordingRequested() ? "Armed" : "Ready";
  }
  DebugLogf("bridge", "SetMultitrackCaptureEnabled=%d", value ? 1 : 0);
}

bool NinjamBridge::IsMultitrackCaptureEnabled() const {
  return multitrack_capture_enabled_.load(std::memory_order_acquire);
}

bool NinjamBridge::IsMultitrackCaptureActive() const {
  return multitrack_capture_active_ ||
         local_stem_capture_active_.load(std::memory_order_acquire);
}

std::string NinjamBridge::GetMultitrackCaptureStatusText() const {
  if (archive_incomplete_ && !IsRecordingRequested()) return "RAW recording incomplete. Check recording folder.";
  return multitrack_capture_status_text_;
}

std::string NinjamBridge::GetMultitrackCaptureDirectory() const {
  if (!multitrack_capture_directory_.empty()) {
    return multitrack_capture_directory_;
  }
  return session_capture_directory_.empty() ? GetDefaultSessionCaptureDirectory()
                                            : session_capture_directory_;
}

void NinjamBridge::SetWavStemExportEnabled(const bool value) {
  if (value && multitrack_capture_active_) take_export_stems_ = true;
  wav_stem_export_enabled_.store(value, std::memory_order_release);
  local_stem_capture_start_attempted_ = false;
  if (!value) {
    const bool keep_raw = multitrack_capture_enabled_.load(std::memory_order_acquire);
#if MRNINJAM_HAS_NJCLIENT_RUNTIME
    if (!keep_raw && client_) client_->StopArchiveAdmission();
#endif
    if (local_stem_capture_active_.load(std::memory_order_acquire) || !playback_stems_.empty()) {
      StopLocalStemCaptureRecorders();
      if (session_capture_recorder_.IsActive())
        capture_gate_.store(kCaptureMix, std::memory_order_release);
    }
    if (!keep_raw) {
      if (multitrack_capture_active_) FinishMultitrackCapture();
      multitrack_capture_status_text_ = "Idle";
    }
  } else if (multitrack_capture_status_text_.empty() || multitrack_capture_status_text_ == "Idle") {
    multitrack_capture_status_text_ =
        recording_requested_.load(std::memory_order_acquire) ? "Armed" : "Ready";
  }
  DebugLogf("bridge", "SetWavStemExportEnabled=%d", value ? 1 : 0);
}

bool NinjamBridge::IsWavStemExportEnabled() const {
  return wav_stem_export_enabled_.load(std::memory_order_acquire);
}

bool NinjamBridge::IsWavStemExportActive() const {
  return remix_stem_exporter_.IsActive();
}

std::string NinjamBridge::GetWavStemExportStatusText() const {
  return remix_stem_exporter_.GetStatusText();
}

std::string NinjamBridge::GetWavStemExportDirectory() const {
  return local_stem_capture_directory_.empty()
             ? remix_stem_exporter_.GetOutputDirectory()
             : local_stem_capture_directory_;
}

void NinjamBridge::SetMultitrackWavClipsEnabled(const bool value) {
  multitrack_wav_clips_enabled_.store(value, std::memory_order_release);
  // The active take retains the writer configuration selected at start.
  DebugLogf("bridge", "SetMultitrackWavClipsEnabled=%d", value ? 1 : 0);
}

bool NinjamBridge::IsMultitrackWavClipsEnabled() const {
  return multitrack_wav_clips_enabled_.load(std::memory_order_acquire);
}

void NinjamBridge::SetTransmitMode(const int value) {
  const int next = ClampTransmitMode(value);
  const int prev = transmit_mode_.load(std::memory_order_acquire);
  if (next == prev) {
    return;
  }
  transmit_mode_.store(next, std::memory_order_release);
  DebugLogf("bridge", "SetTransmitMode=%s", TransmitModeName(next));
}

int NinjamBridge::GetTransmitMode() const {
  return transmit_mode_.load(std::memory_order_acquire);
}

int NinjamBridge::ClampTransmitMode(const int value) {
  return value <= kTransmitModeMono ? kTransmitModeMono : kTransmitModeStereo;
}

int NinjamBridge::ClampChannelMode(const int value) {
  return std::clamp(value, kChannelModeNormal, kChannelModeSession);
}

void NinjamBridge::SetTransmitBitrate(const int value) {
  const int next = ClampTransmitBitrate(value);
  const int prev = transmit_bitrate_.load(std::memory_order_acquire);
  if (next == prev) {
    return;
  }
  transmit_bitrate_.store(next, std::memory_order_release);
  DebugLogf("bridge", "SetTransmitBitrate=%d", next);
}

int NinjamBridge::GetTransmitBitrate() const {
  return transmit_bitrate_.load(std::memory_order_acquire);
}

int NinjamBridge::ClampTransmitBitrate(const int value) {
  return GetTransmitBitrateForIndex(static_cast<int>(GetTransmitBitrateIndex(value)));
}

int NinjamBridge::ClampTransmitBitrateIndex(const int value) {
  return std::clamp(value, 0, static_cast<int>(kSupportedTransmitBitrates.size()) - 1);
}

std::size_t NinjamBridge::GetTransmitBitrateIndex(const int bitrate) {
  std::size_t best_index = 0;
  int best_distance = std::numeric_limits<int>::max();
  for (std::size_t i = 0; i < kSupportedTransmitBitrates.size(); ++i) {
    const int candidate = kSupportedTransmitBitrates[i];
    const int distance = std::abs(candidate - bitrate);
    if (distance < best_distance ||
        (distance == best_distance && candidate < kSupportedTransmitBitrates[best_index])) {
      best_distance = distance;
      best_index = i;
    }
  }
  return best_index;
}

int NinjamBridge::GetTransmitBitrateForIndex(const int value) {
  return kSupportedTransmitBitrates[static_cast<std::size_t>(ClampTransmitBitrateIndex(value))];
}

double NinjamBridge::ClampRemoteChannelLevel(const double value) {
  if (!std::isfinite(value)) {
    return kRemoteChannelLevelDefault;
  }
  return std::clamp(value, kRemoteChannelLevelMin, kRemoteChannelLevelMax);
}

bool NinjamBridge::SetRemoteUserChannelSubscribed(const int user_index,
                                                  const int channel_index,
                                                  const bool value) {
#if MRNINJAM_HAS_NJCLIENT_RUNTIME
  std::lock_guard<std::mutex> lock(client_mutex_);
  if (client_ == nullptr) {
    return false;
  }
  if (user_index >= 0 && user_index < kMaxRemoteUsers &&
      channel_index >= 0 && channel_index < 32 &&
      !remote_groups_[user_index].receive.load()) {
    auto& disabled = remote_groups_[user_index].disabled_tracks;
    const auto bit = std::uint32_t{1} << channel_index;
    if (value) disabled &= ~bit;
    else disabled |= bit;
    return true;
  }
  client_->SetUserChannelState(user_index,
                               channel_index,
                               true,
                               value,
                               false,
                               0.0f,
                               false,
                               0.0f,
                               false,
                               false,
                               false,
                               false);
  DebugLogf("bridge",
            "SetRemoteUserChannelSubscribed user=%d channel=%d subscribed=%d",
            user_index,
            channel_index,
            value ? 1 : 0);
  return true;
#else
  (void)user_index;
  (void)channel_index;
  (void)value;
  return false;
#endif
}

bool NinjamBridge::SetRemoteUserSolo(int user_index, bool value) {
  if (user_index < 0 || user_index >= kMaxRemoteUsers) return false;
  const auto bit = std::uint32_t{1} << user_index;
  if (value)
    remote_user_solo_mask_.fetch_or(bit, std::memory_order_relaxed);
  else
    remote_user_solo_mask_.fetch_and(~bit, std::memory_order_relaxed);
  return true;
}

bool NinjamBridge::SetRemoteUserMuted(const int user_index, const bool value) {
#if MRNINJAM_HAS_NJCLIENT_RUNTIME
  if (user_index < 0 || user_index >= kMaxRemoteUsers) return false;
  remote_user_monitor_muted_[static_cast<std::size_t>(user_index)].store(
      value, std::memory_order_release);
  return true;
#else
  (void)user_index;
  (void)value;
  return false;
#endif
}

bool NinjamBridge::SetRemoteUserVolume(const int user_index,
                                       const double value) {
#if MRNINJAM_HAS_NJCLIENT_RUNTIME
  if (user_index < 0 || user_index >= kMaxRemoteUsers) return false;
  remote_user_monitor_levels_[static_cast<std::size_t>(user_index)].store(
      ClampRemoteChannelLevel(value), std::memory_order_release);
  return true;
#else
  (void)user_index;
  (void)value;
  return false;
#endif
}

bool NinjamBridge::SetRemoteUserChannelMuted(const int user_index,
                                             const int channel_index,
                                             const bool value) {
#if MRNINJAM_HAS_NJCLIENT_RUNTIME
  const int slot = RemoteRouteSlotIndex(user_index, channel_index);
  if (slot < 0) return false;
  remote_route_slots_[static_cast<std::size_t>(slot)].record_muted.store(
      value, std::memory_order_release);
  DebugLogf("bridge",
            "SetRemoteUserChannelMuted user=%d channel=%d muted=%d",
            user_index,
            channel_index,
            value ? 1 : 0);
  return true;
#else
  (void)user_index;
  (void)channel_index;
  (void)value;
  return false;
#endif
}

bool NinjamBridge::SetRemoteUserChannelSolo(const int user_index,
                                            const int channel_index,
                                            const bool value) {
#if MRNINJAM_HAS_NJCLIENT_RUNTIME
  const int slot = RemoteRouteSlotIndex(user_index, channel_index);
  if (slot < 0) return false;
  remote_route_slots_[static_cast<std::size_t>(slot)].record_solo.store(
      value, std::memory_order_release);
  return true;
#else
  (void)user_index; (void)channel_index; (void)value;
  return false;
#endif
}

bool NinjamBridge::SetRemoteUserChannelVolume(const int user_index,
                                              const int channel_index,
                                              const double value) {
#if MRNINJAM_HAS_NJCLIENT_RUNTIME
  const int slot = RemoteRouteSlotIndex(user_index, channel_index);
  if (slot < 0) return false;
  const double clamped_value = ClampRemoteChannelLevel(value);
  remote_route_slots_[static_cast<std::size_t>(slot)].record_level.store(
      clamped_value, std::memory_order_release);
  DebugLogf("bridge",
            "SetRemoteUserChannelVolume user=%d channel=%d volume=%.3f",
            user_index,
            channel_index,
            static_cast<double>(clamped_value));
  return true;
#else
  (void)user_index;
  (void)channel_index;
  (void)value;
  return false;
#endif
}

bool NinjamBridge::SetRemoteUserChannelPan(const int user_index,
                                           const int channel_index,
                                           const double value) {
#if MRNINJAM_HAS_NJCLIENT_RUNTIME
  const int slot = RemoteRouteSlotIndex(user_index, channel_index);
  if (slot < 0) return false;
  remote_route_slots_[static_cast<std::size_t>(slot)].record_pan.store(
      std::clamp(value, -1.0, 1.0), std::memory_order_release);
  return true;
#else
  (void)user_index; (void)channel_index; (void)value;
  return false;
#endif
}

bool NinjamBridge::SetRemoteUserChannelOutputPair(const int user_index,
                                                  const int channel_index,
                                                  const int output_pair_index) {
#if MRNINJAM_HAS_NJCLIENT_RUNTIME
  const int slot = RemoteRouteSlotIndex(user_index, channel_index);
  if (slot < 0) return false;
  remote_route_slots_[static_cast<std::size_t>(slot)].output_pair_index.store(
      std::clamp(output_pair_index, 0, kMaximumOutputRoute),
      std::memory_order_release);
  return true;
#else
  (void)user_index; (void)channel_index; (void)output_pair_index;
  return false;
#endif
}

bool NinjamBridge::SetRemoteUserChannelMonitorMuted(
    const int user_index, const int channel_index, const bool value) {
  const int slot = RemoteRouteSlotIndex(user_index, channel_index);
  if (slot < 0) return false;
  remote_route_slots_[static_cast<std::size_t>(slot)].monitor_muted.store(
      value, std::memory_order_release);
  return true;
}

bool NinjamBridge::SetRemoteUserChannelMonitorSolo(
    const int user_index, const int channel_index, const bool value) {
  const int slot = RemoteRouteSlotIndex(user_index, channel_index);
  if (slot < 0) return false;
  remote_route_slots_[static_cast<std::size_t>(slot)].monitor_solo.store(
      value, std::memory_order_release);
  return true;
}

bool NinjamBridge::SetRemoteUserChannelMonitorVolume(
    const int user_index, const int channel_index, const double value) {
  const int slot = RemoteRouteSlotIndex(user_index, channel_index);
  if (slot < 0) return false;
  remote_route_slots_[static_cast<std::size_t>(slot)].monitor_level.store(
      ClampRemoteChannelLevel(value), std::memory_order_release);
  return true;
}

bool NinjamBridge::SetRemoteUserChannelMonitorPan(
    const int user_index, const int channel_index, const double value) {
  const int slot = RemoteRouteSlotIndex(user_index, channel_index);
  if (slot < 0) return false;
  remote_route_slots_[static_cast<std::size_t>(slot)].monitor_pan.store(
      std::clamp(value, -1.0, 1.0), std::memory_order_release);
  return true;
}

bool NinjamBridge::SetRemoteUserChannelAuditionRecord(
    const int user_index, const int channel_index, const bool value) {
  const int slot = RemoteRouteSlotIndex(user_index, channel_index);
  if (slot < 0) return false;
  remote_route_slots_[static_cast<std::size_t>(slot)].audition_record.store(
      value, std::memory_order_release);
  return true;
}

void NinjamBridge::SetObservedInputChannelCount(const int value) {
  const int clamped_channel_count = std::max(2, std::min(kMaxSupportedAudioChannels, value));
  observed_input_channel_count_.store(clamped_channel_count, std::memory_order_release);
}

void NinjamBridge::SetActiveDawInputChannelCount(const int value) {
  const int clamped = std::clamp(value, 2, kMaxSupportedAudioChannels);
  active_daw_input_channel_count_.store(clamped, std::memory_order_release);
  DebugLogf("bridge", "Active DAW input layout set to %d channels", clamped);
}

int NinjamBridge::GetActiveDawInputChannelCount() const {
  return std::clamp(active_daw_input_channel_count_.load(std::memory_order_acquire),
                    2, kMaxSupportedAudioChannels);
}

void NinjamBridge::SetActiveDawOutputChannelCount(const int value) {
  const int clamped = std::clamp(value, 2, kMaxSupportedAudioChannels);
  active_daw_output_channel_count_.store(clamped, std::memory_order_release);
  std::lock_guard<std::mutex> lock(local_input_routes_mutex_);
  bool changed = false;
  for (auto& route : local_input_routes_) {
    const bool stereo_valid = route.output_pair_index >= 0 &&
                              route.output_pair_index < kStereoOutputRouteCount &&
                              route.output_pair_index * 2 + 1 < clamped;
    const bool mono_valid = route.output_pair_index >= kMonoOutputRouteBase &&
                            route.output_pair_index - kMonoOutputRouteBase < clamped;
    if (!stereo_valid && !mono_valid) {
      route.output_pair_index = 0;
      changed = true;
    }
  }
  if (changed) {
    local_channel_topology_revision_.fetch_add(1, std::memory_order_release);
    PublishLocalInputRoutingSnapshotLocked();
  }
  DebugLogf("bridge", "Active DAW output layout set to %d channels", clamped);
}

int NinjamBridge::GetActiveDawOutputChannelCount() const {
  return std::clamp(active_daw_output_channel_count_.load(std::memory_order_acquire),
                    2, kMaxSupportedAudioChannels);
}

int NinjamBridge::GetAvailableInputPairCount() const {
  const int observed_input_channel_count = std::max(
      2,
      std::min(kMaxSupportedAudioChannels,
               active_daw_input_channel_count_.load(std::memory_order_acquire)));
  return ClampAvailableInputPairCount(observed_input_channel_count);
}

int NinjamBridge::GetServerMaxLocalChannels() const {
  return std::clamp(server_max_local_channels_.load(std::memory_order_acquire),
                    0, kMaxSupportedLocalInputPairs);
}

float NinjamBridge::GetLocalInputPairPeakLevel(const int source_pair_index,
                                               const int channel_index) const {
  if (source_pair_index < 0 || source_pair_index >= kMaxSupportedLocalInputPairs ||
      channel_index < 0 || channel_index > 1) {
    return 0.0f;
  }
  const std::size_t index = static_cast<std::size_t>(source_pair_index);
  return channel_index == 0 ? ExchangePeakAtomic(&local_input_peak_left_bits_[index])
                            : ExchangePeakAtomic(&local_input_peak_right_bits_[index]);
}

float NinjamBridge::GetLocalInputRoutePeakLevel(const int route_index,
                                                const int channel_index) const {
  return GetLocalInputPairPeakLevel(route_index, channel_index);
}

float NinjamBridge::GetLocalInputRouteMonitorPeakLevel(const int route_index,
                                                       const int channel_index) const {
  if (route_index < 0 || route_index >= kMaxSupportedLocalInputPairs ||
      channel_index < 0 || channel_index > 1) {
    return 0.0f;
  }
  const std::size_t index = static_cast<std::size_t>(route_index);
  return channel_index == 0
             ? ExchangePeakAtomic(&local_input_monitor_peak_left_bits_[index])
             : ExchangePeakAtomic(&local_input_monitor_peak_right_bits_[index]);
}

namespace {
constexpr std::uint32_t kInputOverload = 1;
constexpr std::uint32_t kSendOverload = 2;
}

LocalInputOverload NinjamBridge::GetLocalInputRouteOverload(const int route_index) const {
  if (route_index < 0 || route_index >= kMaxSupportedLocalInputPairs) return {};
  const auto flags = local_input_overload_flags_[static_cast<std::size_t>(route_index)].load(
      std::memory_order_acquire);
  return {(flags & kInputOverload) != 0, (flags & kSendOverload) != 0};
}

bool NinjamBridge::IsLocalInputRouteClipLatched(const int route_index) const {
  return GetLocalInputRouteOverload(route_index).any();
}

void NinjamBridge::ClearLocalInputRouteClipLatch(const int route_index) {
  if (route_index < 0 || route_index >= kMaxSupportedLocalInputPairs) return;
  local_input_overload_flags_[static_cast<std::size_t>(route_index)].store(
      0, std::memory_order_release);
}

LocalInputChannelConfig NinjamBridge::GetLocalInputChannelConfig(const int index) const {
  if (index < 0 || index >= kMaxSupportedLocalInputPairs) {
    return LocalInputChannelConfig{false, index < 0 ? 0 : index};
  }
  std::lock_guard<std::mutex> lock(local_input_routes_mutex_);
  for (const auto& route : local_input_routes_) {
    if (route.configured && route.source_pair_index == index) {
      return LocalInputChannelConfig{route.enabled, route.source_pair_index};
    }
  }
  return LocalInputChannelConfig{false, index};
}

int NinjamBridge::GetLocalInputRouteCount() const {
  std::lock_guard<std::mutex> lock(local_input_routes_mutex_);
  int count = 0;
  for (const auto& route : local_input_routes_) {
    if (route.configured) {
      ++count;
    }
  }
  return count;
}

LocalInputRouteConfig NinjamBridge::GetLocalInputRouteConfig(const int index) const {
  if (index < 0 || index >= kMaxSupportedLocalInputPairs) {
    return {};
  }
  std::lock_guard<std::mutex> lock(local_input_routes_mutex_);
  return local_input_routes_[static_cast<std::size_t>(index)];
}

void NinjamBridge::ReplaceLocalInputRoutes(
    const std::array<LocalInputRouteConfig, kMaxSupportedLocalInputPairs>& routes) {
  std::array<LocalInputRouteConfig, kMaxSupportedLocalInputPairs> normalized{};
  for (std::size_t index = 0; index < routes.size(); ++index) {
    const auto& source = routes[index];
    if (!source.configured || source.source_pair_index < 0 ||
        source.source_pair_index >= kMaxSupportedLocalInputPairs) {
      continue;
    }
    auto& destination = normalized[index];
    destination = source;
    if (destination.source_channel_index < 0)
      destination.source_channel_index = destination.source_pair_index * 2;
    destination.source_channel_count = std::clamp(destination.source_channel_count, 1, 2);
    destination.source_pair_index = destination.source_channel_index / 2;
    destination.live_send_attenuation = std::clamp(source.live_send_attenuation, kLiveSendMute, 0);
    destination.send_level = ClampLocalInputSendLevel(source.send_level);
    destination.monitor_level = ClampLocalInputMonitorLevel(source.monitor_level);
    destination.output_pair_index =
        std::clamp(source.output_pair_index, 0, kMaximumOutputRoute);
    destination.monitor_pan = std::clamp(source.monitor_pan, -1.0, 1.0);
    destination.channel_mode = ClampChannelMode(source.channel_mode);
    destination.bitrate = ClampTransmitBitrate(source.bitrate);
  }
  std::lock_guard<std::mutex> lock(local_input_routes_mutex_);
  if (!HasSameLocalChannelTopology(local_input_routes_, normalized)) {
    local_channel_topology_revision_.fetch_add(1, std::memory_order_release);
  }
  local_input_routes_ = normalized;
  PublishLocalInputRoutingSnapshotLocked();
}

MixerGroupSettings NinjamBridge::GetMixerGroup(int user_index) const {
  if (user_index < -1 || user_index >= kMaxRemoteUsers) return {};
  const auto& group = user_index < 0 ? send_group_ : remote_groups_[user_index];
  return {group.gain.load(), group.pan.load(), group.monitor_pan.load(),
          group.muted.load(),
          user_index >= 0 && (record_group_solo_mask_.load() &
                              (std::uint32_t{1} << user_index)) != 0,
          group.receive.load(), group.audition.load()};
}

void NinjamBridge::SetMixerGroup(int user_index, const MixerGroupSettings& settings) {
  if (user_index < -1 || user_index >= kMaxRemoteUsers) return;
  std::lock_guard<std::mutex> lock(client_mutex_);
  auto& group = user_index < 0 ? send_group_ : remote_groups_[user_index];
  group.gain.store(ClampRemoteChannelLevel(settings.gain));
  group.pan.store(std::clamp(settings.pan, -1.0, 1.0));
  group.monitor_pan.store(std::clamp(settings.monitor_pan, -1.0, 1.0));
  if (user_index < 0) {
    group.receive.store(settings.receive);
    group.audition.store(settings.audition);
    return;
  }
  const auto bit = std::uint32_t{1} << user_index;
  if (settings.solo) record_group_solo_mask_.fetch_or(bit);
  else record_group_solo_mask_.fetch_and(~bit);
  group.muted.store(settings.muted);
  group.audition.store(settings.audition);
#if MRNINJAM_HAS_NJCLIENT_RUNTIME
  if (client_ != nullptr && client_->GetStatus() == NJClient::NJC_STATUS_OK &&
      group.receive.load() != settings.receive) {
    if (!settings.receive) group.disabled_tracks = 0;
    group.receive.store(settings.receive);
    for (int ordinal = 0; ; ++ordinal) {
      const int channel = client_->EnumUserChannels(user_index, ordinal);
      if (channel < 0) break;
      if (channel >= 32) continue;
      const auto track_bit = std::uint32_t{1} << channel;
      if (!settings.receive) {
        bool subscribed = false;
        client_->GetUserChannelState(user_index, channel, &subscribed,
                                    nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
        if (!subscribed) group.disabled_tracks |= track_bit;
      }
      client_->SetUserChannelState(
          user_index, channel, true,
          settings.receive && !(group.disabled_tracks & track_bit),
          false, 0, false, 0, false, false, false, false);
    }
  }
#endif
}

void NinjamBridge::SetLocalMonitorMaster(const double value) {
  local_monitor_master_.store(
      std::clamp(value, kLocalInputMonitorLevelMin, kLocalInputMonitorLevelMax),
      std::memory_order_release);
}

double NinjamBridge::GetLocalMonitorMaster() const {
  return local_monitor_master_.load(std::memory_order_acquire);
}

int NinjamBridge::AddLocalInputRoute() {
  const int active_channels = GetActiveDawInputChannelCount();
  const int source_count = GetTransmitMode() == kTransmitModeMono ? 1 : 2;
  for (int source = 0; source + source_count <= active_channels; source += source_count) {
    if (IsLocalInputSourceAvailable(-1, source, source_count))
      return AddLocalInputRoute(source, source_count);
  }
  return -1;
}

int NinjamBridge::AddLocalInputRoute(const int source_channel_index,
                                     const int source_channel_count) {
  const int available = GetAvailableInputPairCount();
  const int count = std::clamp(source_channel_count, 1, 2);
  if (source_channel_index < 0 ||
      source_channel_index + count > GetActiveDawInputChannelCount())
    return -1;
  std::lock_guard<std::mutex> lock(local_input_routes_mutex_);
  for (const auto& other : local_input_routes_) {
    if (other.configured &&
        SourceRangesOverlap(source_channel_index, count,
                            RouteSourceStart(other), RouteSourceCount(other))) {
      return -1;
    }
  }
  for (int slot = 0; slot < kMaxSupportedLocalInputPairs; ++slot) {
    auto& route = local_input_routes_[static_cast<std::size_t>(slot)];
    if (route.configured)
      continue;
    route = LocalInputRouteConfig{
        .configured = true,
        .enabled = true,
        .monitor_enabled = true,
        .source_pair_index = source_channel_index / 2,
        .send_level = kLocalInputSendLevelDefault,
        .monitor_level = kLocalInputMonitorLevelDefault,
        .output_pair_index = 0,
        .source_channel_index = source_channel_index,
        .source_channel_count = count,
        .name = {},
        .channel_mode = kChannelModeNormal,
        .bitrate = GetTransmitBitrate(),
    };
    local_channel_topology_revision_.fetch_add(1, std::memory_order_release);
    PublishLocalInputRoutingSnapshotLocked();
    DebugLogf("bridge",
              "AddLocalInputRoute slot=%d source_pair=%d available_pairs=%d",
              slot,
              source_channel_index / 2,
              available);
    return slot;
  }
  DebugLogf("bridge",
            "AddLocalInputRoute rejected route_limit=%d available_pairs=%d",
            kMaxSupportedLocalInputPairs,
            available);
  return -1;
}

bool NinjamBridge::IsLocalInputSourceAvailable(const int route_index,
                                               const int source_channel_index,
                                               const int source_channel_count) const {
  const int count = std::clamp(source_channel_count, 1, 2);
  if (source_channel_index < 0 || source_channel_index + count > GetActiveDawInputChannelCount())
    return false;
  std::lock_guard<std::mutex> lock(local_input_routes_mutex_);
  for (int slot = 0; slot < kMaxSupportedLocalInputPairs; ++slot) {
    if (slot == route_index)
      continue;
    const auto& other = local_input_routes_[static_cast<std::size_t>(slot)];
    if (other.configured && SourceRangesOverlap(source_channel_index, count,
                                                RouteSourceStart(other),
                                                RouteSourceCount(other)))
      return false;
  }
  return true;
}

bool NinjamBridge::SetLocalInputRouteSource(const int route_index,
                                            const int source_channel_index,
                                            const int source_channel_count) {
  const int count = std::clamp(source_channel_count, 1, 2);
  if (route_index < 0 || route_index >= kMaxSupportedLocalInputPairs ||
      source_channel_index < 0 ||
      source_channel_index + count > GetActiveDawInputChannelCount())
    return false;
  std::lock_guard<std::mutex> lock(local_input_routes_mutex_);
  for (int slot = 0; slot < kMaxSupportedLocalInputPairs; ++slot) {
    if (slot == route_index) continue;
    const auto& other = local_input_routes_[static_cast<std::size_t>(slot)];
    if (other.configured &&
        SourceRangesOverlap(source_channel_index, count,
                            RouteSourceStart(other), RouteSourceCount(other))) {
      return false;
    }
  }
  auto& route = local_input_routes_[static_cast<std::size_t>(route_index)];
  if (!route.configured)
    return false;
  if (route.source_channel_index == source_channel_index &&
      route.source_channel_count == count) {
    return true;
  }
  route.source_channel_index = source_channel_index;
  route.source_channel_count = count;
  route.source_pair_index = source_channel_index / 2;
  local_channel_topology_revision_.fetch_add(1, std::memory_order_release);
  PublishLocalInputRoutingSnapshotLocked();
  return true;
}

void NinjamBridge::SetLocalInputRouteName(const int route_index, const std::string& name) {
  if (route_index < 0 || route_index >= kMaxSupportedLocalInputPairs)
    return;
  std::lock_guard<std::mutex> lock(local_input_routes_mutex_);
  auto& route = local_input_routes_[static_cast<std::size_t>(route_index)];
  if (!route.configured)
    return;
  const std::string next = name.substr(0, 64);
  if (route.name == next) return;
  route.name = next;
  local_channel_topology_revision_.fetch_add(1, std::memory_order_release);
}

bool NinjamBridge::RemoveLocalInputRoute(const int index) {
  if (index < 0 || index >= kMaxSupportedLocalInputPairs)
    return false;
  std::lock_guard<std::mutex> lock(local_input_routes_mutex_);
  auto& route = local_input_routes_[static_cast<std::size_t>(index)];
  if (!route.configured)
    return false;
  route = {};
  local_channel_topology_revision_.fetch_add(1, std::memory_order_release);
  PublishLocalInputRoutingSnapshotLocked();
  DebugLogf("bridge", "RemoveLocalInputRoute slot=%d", index);
  return true;
}

void NinjamBridge::SetLocalInputRouteEnabled(const int route_index, const bool value) {
  if (route_index < 0 || route_index >= kMaxSupportedLocalInputPairs) {
    return;
  }
  std::lock_guard<std::mutex> lock(local_input_routes_mutex_);
  auto& route = local_input_routes_[static_cast<std::size_t>(route_index)];
  if (!route.configured || route.source_pair_index < 0) {
    return;
  }
  if (route.enabled == value) {
    return;
  }
  route.enabled = value;
  local_channel_topology_revision_.fetch_add(1, std::memory_order_release);
  PublishLocalInputRoutingSnapshotLocked();
  DebugLogf("bridge",
            "SetLocalInputRouteEnabled route=%d source_pair=%d enabled=%d",
            route_index,
            route.source_pair_index,
            value ? 1 : 0);
}

void NinjamBridge::SetLocalInputRouteSourcePairIndex(const int route_index,
                                                     const int source_pair_index) {
  if (route_index < 0 || route_index >= kMaxSupportedLocalInputPairs || source_pair_index < 0 ||
      source_pair_index >= kMaxSupportedLocalInputPairs) {
    return;
  }
  (void)SetLocalInputRouteSource(route_index, source_pair_index * 2, 2);
}

double NinjamBridge::GetLocalInputRouteMonitorLevel(const int route_index) const {
  if (route_index < 0 || route_index >= kMaxSupportedLocalInputPairs) {
    return kLocalInputMonitorLevelDefault;
  }
  std::lock_guard<std::mutex> lock(local_input_routes_mutex_);
  const auto& route = local_input_routes_[static_cast<std::size_t>(route_index)];
  return route.configured ? route.monitor_level : kLocalInputMonitorLevelDefault;
}

double NinjamBridge::GetLocalInputRouteSendLevel(const int route_index) const {
  if (route_index < 0 || route_index >= kMaxSupportedLocalInputPairs) {
    return kLocalInputSendLevelDefault;
  }
  std::lock_guard<std::mutex> lock(local_input_routes_mutex_);
  const auto& route = local_input_routes_[static_cast<std::size_t>(route_index)];
  return route.configured ? route.send_level : kLocalInputSendLevelDefault;
}

void NinjamBridge::SetLocalInputRouteSendLevel(const int route_index, const double value) {
  if (route_index < 0 || route_index >= kMaxSupportedLocalInputPairs) {
    return;
  }
  std::lock_guard<std::mutex> lock(local_input_routes_mutex_);
  auto& route = local_input_routes_[static_cast<std::size_t>(route_index)];
  if (!route.configured) {
    return;
  }
  const double next = ClampLocalInputSendLevel(value);
  if (std::fabs(route.send_level - next) <= 1.0e-9) {
    return;
  }
  route.send_level = next;
  PublishLocalInputRoutingSnapshotLocked();
  DebugLogf("bridge",
            "SetLocalInputRouteSendLevel route=%d source_pair=%d level=%.3f",
            route_index,
            route.source_pair_index,
            next);
}

int NinjamBridge::GetLiveSendAttenuation(const int route_index) const {
  return route_index == -1 ? group_live_send_attenuation_.load()
                           : GetLocalInputRouteConfig(route_index).live_send_attenuation;
}

void NinjamBridge::SetLiveSendAttenuation(const int route_index, const int value) {
  const int attenuation = std::clamp(value, kLiveSendMute, 0);
  if (route_index == -1) {
    group_live_send_attenuation_.store(attenuation);
  } else if (route_index >= 0 && route_index < kMaxSupportedLocalInputPairs) {
    std::lock_guard<std::mutex> lock(local_input_routes_mutex_);
    auto& route = local_input_routes_[static_cast<std::size_t>(route_index)];
    if (route.configured) route.live_send_attenuation = attenuation;
  }
}

void NinjamBridge::SetLocalInputRouteSendPan(const int route_index, const double value) {
  if (route_index < 0 || route_index >= kMaxSupportedLocalInputPairs) return;
  std::lock_guard<std::mutex> lock(local_input_routes_mutex_);
  auto& route = local_input_routes_[static_cast<std::size_t>(route_index)];
  if (!route.configured) return;
  const double next = std::clamp(value, -1.0, 1.0);
  if (route.send_pan == next) return;
  route.send_pan = next;
  PublishLocalInputRoutingSnapshotLocked();
}

void NinjamBridge::SetLocalInputRouteSendMuted(const int route_index, const bool value) {
  if (route_index < 0 || route_index >= kMaxSupportedLocalInputPairs) return;
  std::lock_guard<std::mutex> lock(local_input_routes_mutex_);
  auto& route = local_input_routes_[static_cast<std::size_t>(route_index)];
  if (!route.configured) return;
  if (route.send_muted == value) return;
  route.send_muted = value;
  PublishLocalInputRoutingSnapshotLocked();
}

void NinjamBridge::SetLocalInputRouteSendSolo(const int route_index, const bool value) {
  if (route_index < 0 || route_index >= kMaxSupportedLocalInputPairs) return;
  std::lock_guard<std::mutex> lock(local_input_routes_mutex_);
  auto& route = local_input_routes_[static_cast<std::size_t>(route_index)];
  if (!route.configured) return;
  if (route.send_solo == value) return;
  route.send_solo = value;
  PublishLocalInputRoutingSnapshotLocked();
}

void NinjamBridge::SetLocalInputRouteMonitorLevel(const int route_index, const double value) {
  if (route_index < 0 || route_index >= kMaxSupportedLocalInputPairs) {
    return;
  }
  std::lock_guard<std::mutex> lock(local_input_routes_mutex_);
  auto& route = local_input_routes_[static_cast<std::size_t>(route_index)];
  if (!route.configured) {
    return;
  }
  const double next = ClampLocalInputMonitorLevel(value);
  if (std::fabs(route.monitor_level - next) <= 1.0e-9) {
    return;
  }
  route.monitor_level = next;
  PublishLocalInputRoutingSnapshotLocked();
  DebugLogf("bridge",
            "SetLocalInputRouteMonitorLevel route=%d source_pair=%d level=%.3f",
            route_index,
            route.source_pair_index,
            next);
}

void NinjamBridge::SetLocalInputRouteMonitorPan(const int route_index, const double value) {
  if (route_index < 0 || route_index >= kMaxSupportedLocalInputPairs) return;
  std::lock_guard<std::mutex> lock(local_input_routes_mutex_);
  auto& route = local_input_routes_[static_cast<std::size_t>(route_index)];
  if (!route.configured) return;
  const double next = std::clamp(value, -1.0, 1.0);
  if (route.monitor_pan == next) return;
  route.monitor_pan = next;
  PublishLocalInputRoutingSnapshotLocked();
}

void NinjamBridge::SetLocalInputRouteMonitorMuted(const int route_index, const bool value) {
  if (route_index < 0 || route_index >= kMaxSupportedLocalInputPairs) return;
  std::lock_guard<std::mutex> lock(local_input_routes_mutex_);
  auto& route = local_input_routes_[static_cast<std::size_t>(route_index)];
  if (!route.configured) return;
  if (route.monitor_muted == value) return;
  route.monitor_muted = value;
  PublishLocalInputRoutingSnapshotLocked();
}

void NinjamBridge::SetLocalInputRouteMonitorSolo(const int route_index, const bool value) {
  if (route_index < 0 || route_index >= kMaxSupportedLocalInputPairs) return;
  std::lock_guard<std::mutex> lock(local_input_routes_mutex_);
  auto& route = local_input_routes_[static_cast<std::size_t>(route_index)];
  if (!route.configured) return;
  if (route.monitor_solo == value) return;
  route.monitor_solo = value;
  PublishLocalInputRoutingSnapshotLocked();
}

void NinjamBridge::SetLocalInputRouteAuditionSend(const int route_index, const bool value) {
  if (route_index < 0 || route_index >= kMaxSupportedLocalInputPairs) return;
  std::lock_guard<std::mutex> lock(local_input_routes_mutex_);
  auto& route = local_input_routes_[static_cast<std::size_t>(route_index)];
  if (!route.configured) return;
  if (route.audition_send == value) return;
  route.audition_send = value;
  PublishLocalInputRoutingSnapshotLocked();
}

void NinjamBridge::SetLocalInputRouteOutputPair(const int route_index,
                                                const int output_pair_index) {
  if (route_index < 0 || route_index >= kMaxSupportedLocalInputPairs) return;
  std::lock_guard<std::mutex> lock(local_input_routes_mutex_);
  auto& route = local_input_routes_[static_cast<std::size_t>(route_index)];
  if (!route.configured) return;
  const int next = std::clamp(output_pair_index, 0, kMaximumOutputRoute);
  if (route.output_pair_index == next) return;
  route.output_pair_index = next;
  local_channel_topology_revision_.fetch_add(1, std::memory_order_release);
  PublishLocalInputRoutingSnapshotLocked();
}

void NinjamBridge::SetLocalInputRouteChannelMode(const int route_index,
                                                 const int channel_mode) {
  if (route_index < 0 || route_index >= kMaxSupportedLocalInputPairs) return;
  std::lock_guard<std::mutex> lock(local_input_routes_mutex_);
  auto& route = local_input_routes_[static_cast<std::size_t>(route_index)];
  if (!route.configured) return;
  const int next = ClampChannelMode(channel_mode);
  if (route.channel_mode == next) return;
  route.channel_mode = next;
  local_channel_topology_revision_.fetch_add(1, std::memory_order_release);
}

void NinjamBridge::SetLocalInputRouteBitrate(const int route_index, const int bitrate) {
  if (route_index < 0 || route_index >= kMaxSupportedLocalInputPairs) return;
  std::lock_guard<std::mutex> lock(local_input_routes_mutex_);
  auto& route = local_input_routes_[static_cast<std::size_t>(route_index)];
  if (!route.configured) return;
  const int next = ClampTransmitBitrate(bitrate);
  if (route.bitrate == next) return;
  route.bitrate = next;
  local_channel_topology_revision_.fetch_add(1, std::memory_order_release);
}

void NinjamBridge::SetLocalInputChannelEnabled(const int index, const bool value) {
  if (index < 0 || index >= kMaxSupportedLocalInputPairs) {
    return;
  }
  std::lock_guard<std::mutex> lock(local_input_routes_mutex_);
  for (auto& route : local_input_routes_) {
    if (route.configured && route.source_pair_index == index) {
      if (route.enabled == value) {
        return;
      }
      route.enabled = value;
      if (value) {
        route.monitor_enabled = true;
      }
      local_channel_topology_revision_.fetch_add(1, std::memory_order_release);
      PublishLocalInputRoutingSnapshotLocked();
      DebugLogf("bridge",
                "SetLocalInputChannelEnabled source_pair=%d enabled=%d",
                index,
                value ? 1 : 0);
      return;
    }
  }
  if (!value) {
    return;
  }
  for (auto& route : local_input_routes_) {
    if (!route.configured) {
      route = LocalInputRouteConfig{
          .configured = true,
          .enabled = true,
          .monitor_enabled = true,
          .source_pair_index = index,
          .send_level = kLocalInputSendLevelDefault,
          .monitor_level = kLocalInputMonitorLevelDefault,
          .output_pair_index = 0,
      };
      local_channel_topology_revision_.fetch_add(1, std::memory_order_release);
      PublishLocalInputRoutingSnapshotLocked();
      DebugLogf("bridge",
                "SetLocalInputChannelEnabled source_pair=%d enabled=%d",
                index,
                1);
      return;
    }
  }
}

double NinjamBridge::GetLocalInputChannelMonitorLevel(const int index) const {
  if (index < 0 || index >= kMaxSupportedLocalInputPairs) {
    return kLocalInputMonitorLevelDefault;
  }
  std::lock_guard<std::mutex> lock(local_input_routes_mutex_);
  for (const auto& route : local_input_routes_) {
    if (route.configured && route.source_pair_index == index) {
      return route.monitor_level;
    }
  }
  return kLocalInputMonitorLevelDefault;
}

void NinjamBridge::SetLocalInputChannelMonitorLevel(const int index, const double value) {
  if (index < 0 || index >= kMaxSupportedLocalInputPairs) {
    return;
  }
  const double next = ClampLocalInputMonitorLevel(value);
  std::lock_guard<std::mutex> lock(local_input_routes_mutex_);
  for (auto& route : local_input_routes_) {
    if (!route.configured || route.source_pair_index != index) {
      continue;
    }
    if (std::fabs(route.monitor_level - next) <= 1.0e-9) {
      return;
    }
    route.monitor_level = next;
    PublishLocalInputRoutingSnapshotLocked();
    DebugLogf("bridge",
              "SetLocalInputChannelMonitorLevel source_pair=%d level=%.3f",
              index,
              next);
    return;
  }
}

bool NinjamBridge::ProcessAudio(const float* input_left,
                                const float* input_right,
                                float* output_left,
                                float* output_right,
                                const std::size_t frame_count,
                                const float gain,
                                const bool apply_gain,
                                const HostTransportState transport) const {
  const float* input_channels[2] = {input_left, input_right};
  return ProcessAudio(input_channels,
                      std::size(input_channels),
                      output_left,
                      output_right,
                      frame_count,
                      gain,
                      apply_gain,
                      transport);
}

bool NinjamBridge::ProcessAudio(const float* const* input_channels,
                                const std::size_t input_channel_count,
                                float* output_left,
                                float* output_right,
                                const std::size_t frame_count,
                                const float gain,
                                const bool apply_gain,
                                const HostTransportState transport) const {
  const RealtimeDebugLogScope realtime_debug_log_scope;
  if (input_channels == nullptr || input_channel_count < 2 || input_channels[0] == nullptr ||
      input_channels[1] == nullptr || output_left == nullptr || output_right == nullptr ||
      !std::isfinite(gain)) {
    return false;
  }
  const float* input_left = input_channels[0];
  const float* input_right = input_channels[1];
  const int active_input_channel_count = std::min(
      GetActiveDawInputChannelCount(),
      static_cast<int>(std::min<std::size_t>(input_channel_count, kMaxSupportedAudioChannels)));
  if (frame_count == 0U) {
    return true;
  }
  if (frame_count > prepared_maximum_frame_count_) {
    oversized_audio_block_count_.fetch_add(1U, std::memory_order_relaxed);
    std::fill_n(output_left, frame_count, 0.0F);
    std::fill_n(output_right, frame_count, 0.0F);
    last_runtime_monitor_valid_.store(false, std::memory_order_release);
    last_runtime_monitor_frame_count_.store(0U, std::memory_order_release);
    return false;
  }

  const LocalInputRoutingSnapshotRead routing_snapshot_read =
      AcquireLocalInputRoutingSnapshot();
  const LocalInputRoutingSnapshot& routing_snapshot =
      *routing_snapshot_read.snapshot;
  const auto& local_input_routes = routing_snapshot.routes;
  const auto buses = GetMonitorBusSettings();
  const auto local_bus_pan = buses.pan[MonitorBusSettings::Local];
  const float local_bus_left = static_cast<float>(1.0 - std::max(0.0, local_bus_pan));
  const float local_bus_right = static_cast<float>(1.0 + std::min(0.0, local_bus_pan));
  const auto send_group = GetMixerGroup(-1);
  const auto send_audible = [&](const auto& route) {
    return send_group.receive && route.enabled && !route.send_muted &&
           (!routing_snapshot.send_solo_active || route.send_solo);
  };
  const float send_left = static_cast<float>(send_group.gain * (1.0 - std::max(0.0, send_group.pan)));
  const float send_right = static_cast<float>(send_group.gain * (1.0 + std::min(0.0, send_group.pan)));
  unsigned capture = apply_gain ? 0U : capture_gate_.load(std::memory_order_acquire);
  if (capture && !capture_gate_.compare_exchange_strong(
          capture, capture | kCaptureBusy, std::memory_order_acq_rel))
    capture = 0U;
  const bool capture_session_mix = (capture & kCaptureMix) != 0;
  const bool capture_local_stems = (capture & kCaptureStems) != 0;
  capturing_playback_block_ = capture_local_stems && !playback_stems_.empty();
  if (capturing_playback_block_) {
    for (const auto& stem : playback_stems_) {
      std::fill_n(stem->left.data(), frame_count, 0.0F);
      std::fill_n(stem->right.data(), frame_count, 0.0F);
    }
  }

  if (!apply_gain) {
    last_runtime_monitor_valid_.store(false, std::memory_order_release);
    last_runtime_monitor_frame_count_.store(0U, std::memory_order_release);
    const bool monitor_solo_active = routing_snapshot.monitor_solo_active;
    for (int route_index = 0; route_index < kMaxSupportedLocalInputPairs; ++route_index) {
      const std::size_t slot = static_cast<std::size_t>(route_index);
      const auto& route = local_input_routes[slot];
      const int source_start = route.source_channel_index;
      const int source_count = route.source_channel_count;
      if (!route.configured || source_start < 0 ||
          source_start + source_count > active_input_channel_count) {
        local_input_peak_left_bits_[slot].store(0U, std::memory_order_relaxed);
        local_input_peak_right_bits_[slot].store(0U, std::memory_order_relaxed);
        local_input_monitor_peak_left_bits_[slot].store(0U, std::memory_order_relaxed);
        local_input_monitor_peak_right_bits_[slot].store(0U, std::memory_order_relaxed);
        continue;
      }
      const std::size_t left_index = static_cast<std::size_t>(source_start);
      const std::size_t right_index = left_index + 1U;
      const bool audible = send_audible(route);
      const float send_gain = audible
                                  ? static_cast<float>(ClampLocalInputSendLevel(route.send_level))
                                  : 0.0f;
      const float pan = source_count == 2
                            ? static_cast<float>(std::clamp(route.send_pan, -1.0, 1.0))
                            : 0.0f;
      const float left_gain = send_gain * (pan > 0.0f ? 1.0f - pan : 1.0f);
      const float right_gain = send_gain * (pan < 0.0f ? 1.0f + pan : 1.0f);
      float left_peak = 0.0f;
      float right_peak = 0.0f;
      float monitor_left_peak = 0.0f;
      float monitor_right_peak = 0.0f;
      const bool monitor_audible =
          route.monitor_enabled && !route.monitor_muted &&
          (!monitor_solo_active || route.monitor_solo);
      const float monitor_gain =
          monitor_audible
              ? static_cast<float>(ClampLocalInputMonitorLevel(route.monitor_level) *
                                   std::max(0.0, local_monitor_master_.load(
                                                     std::memory_order_acquire)))
              : 0.0f;
      const float monitor_pan =
          source_count == 2
              ? static_cast<float>(std::clamp(route.monitor_pan, -1.0, 1.0))
              : 0.0f;
      const float monitor_left_gain =
          monitor_gain * (monitor_pan > 0.0f ? 1.0f - monitor_pan : 1.0f);
      const float monitor_right_gain =
          monitor_gain * (monitor_pan < 0.0f ? 1.0f + monitor_pan : 1.0f);
      bool input_overloaded = false;
      for (std::size_t frame = 0; frame < frame_count; ++frame) {
        if (input_channels[left_index] != nullptr) {
          const float raw = std::fabs(input_channels[left_index][frame]);
          const float processed = raw * left_gain * send_left;
          left_peak = std::max(left_peak, processed);
          monitor_left_peak =
              std::max(monitor_left_peak, raw * monitor_left_gain);
          input_overloaded = input_overloaded || raw >= 1.0f;
        }
        if (source_count == 2 && right_index < input_channel_count &&
            input_channels[right_index] != nullptr) {
          const float raw = std::fabs(input_channels[right_index][frame]);
          const float processed = raw * right_gain * send_right;
          right_peak = std::max(right_peak, processed);
          monitor_right_peak =
              std::max(monitor_right_peak, raw * monitor_right_gain);
          input_overloaded = input_overloaded || raw >= 1.0f;
        }
      }
      AccumulatePeakAtomic(&local_input_peak_left_bits_[slot], left_peak);
      AccumulatePeakAtomic(&local_input_peak_right_bits_[slot], right_peak);
      AccumulatePeakAtomic(&local_input_monitor_peak_left_bits_[slot],
                           monitor_left_peak);
      AccumulatePeakAtomic(&local_input_monitor_peak_right_bits_[slot],
                           monitor_right_peak);
      const auto overload = (input_overloaded ? kInputOverload : 0U) |
                            (std::max(left_peak, right_peak) >= 1.0f ? kSendOverload : 0U);
      if (overload != 0)
        local_input_overload_flags_[slot].fetch_or(overload, std::memory_order_release);
    }

    std::fill_n(session_capture_left_buffer_.data(), frame_count, 0.0f);
    std::fill_n(session_capture_right_buffer_.data(), frame_count, 0.0f);
    if (capture_local_stems) {
      for (std::size_t slot = 0; slot < local_stem_recorders_.size(); ++slot) {
        if (!local_stem_recorders_[slot].IsActive()) {
          continue;
        }
        std::fill_n(local_stem_left_buffers_[slot].data(), frame_count, 0.0f);
        std::fill_n(local_stem_right_buffers_[slot].data(), frame_count, 0.0f);
      }
    }
    if (capture_session_mix || capture_local_stems) {
      // The session-mix recording follows the amber SEND/RECORD lanes,
      // independently of connection state and selected DAW monitor outputs.
      // Connected remote record lanes are added by MixRemoteChannelAudio().
      for (std::size_t slot = 0; slot < local_input_routes.size(); ++slot) {
        const auto& route = local_input_routes[slot];
        const int source_start = route.source_channel_index;
        const int source_count = route.source_channel_count;
        if (!route.configured || source_start < 0 ||
            source_start + source_count > active_input_channel_count ||
            input_channels[static_cast<std::size_t>(source_start)] == nullptr ||
            (source_count > 1 &&
             input_channels[static_cast<std::size_t>(source_start + 1)] == nullptr)) {
          continue;
        }
        const bool audible = send_audible(route);
        if (!audible) {
          continue;
        }
        const float level =
            static_cast<float>(ClampLocalInputSendLevel(route.send_level));
        const float pan = source_count == 2
                              ? static_cast<float>(
                                    std::clamp(route.send_pan, -1.0, 1.0))
                              : 0.0f;
        const float left_gain = level * (pan > 0.0f ? 1.0f - pan : 1.0f);
        const float right_gain = level * (pan < 0.0f ? 1.0f + pan : 1.0f);
        for (std::size_t frame = 0; frame < frame_count; ++frame) {
          const float left =
              input_channels[static_cast<std::size_t>(source_start)][frame];
          const float right =
              source_count > 1
                  ? input_channels[static_cast<std::size_t>(source_start + 1)]
                                  [frame]
                  : left;
          const float routed_left = left * left_gain * send_left;
          const float routed_right = right * right_gain * send_right;
          if (capture_session_mix) {
            session_capture_left_buffer_[frame] += routed_left;
            session_capture_right_buffer_[frame] += routed_right;
          }
          if (capture_local_stems && local_stem_recorders_[slot].IsActive()) {
            local_stem_left_buffers_[slot][frame] = routed_left;
            local_stem_right_buffers_[slot][frame] = routed_right;
          }
        }
      }
    }
  }

  float diagnostics_dry_peak = 0.0f;
  if (level_diagnostics_enabled_) {
    diagnostics_dry_peak = ComputePeakStereo(input_left, input_right, frame_count);
  }

#if MRNINJAM_HAS_NJCLIENT_RUNTIME
  // NJClient documents AudioProc() as audio-thread safe without external
  // locking. Avoiding the bridge mutex here prevents dropped runtime blocks
  // when keepalive/main-thread activity overlaps the host audio callback.
  // Pump it once in the initial non-gain pass only, so in-place gain passes
  // keep dry host audio untouched.
  bool runtime_monitor_ready = false;
  float diagnostics_return_peak = 0.0f;
  if (!apply_gain && client_ != nullptr && connect_requested_.load(std::memory_order_acquire) &&
      IsRuntimeConnectionAvailable() && IsActive() &&
      sample_rate_ > 0.0) {
    client_->config_mastervolume =
        static_cast<float>(monitor_mix_.load(std::memory_order_acquire));
    client_->config_mastermute = client_->config_mastervolume <= 0.0001f;
    client_->config_masterpan = 0.0f;
    client_->config_metronome =
        static_cast<float>(metronome_level_.load(std::memory_order_acquire)) *
        kUpstreamMetronomeDefaultGain;
    client_->config_metronome_mute =
        !metronome_enabled_.load(std::memory_order_acquire) ||
        !buses.audible(MonitorBusSettings::Click) ||
        client_->config_metronome <= 0.0001f;
    client_->config_metronome_pan = static_cast<float>(buses.pan[MonitorBusSettings::Click]);
    const int active_output_channel_count = GetActiveDawOutputChannelCount();
    const int click_route = buses.click_output_route;
    const bool stereo_click = click_route < kMonoOutputRouteBase;
    const bool route_available = stereo_click
        ? click_route * 2 + 1 < active_output_channel_count
        : click_route - kMonoOutputRouteBase < active_output_channel_count;
    client_->SetMetronomeChannel(EncodeOutputRoute(route_available ? click_route : 0));
    host_playing_.store(transport.playing, std::memory_order_relaxed);
    current_remote_mix_frame_count_ = frame_count;
    current_remote_mix_output_channel_count_ = active_output_channel_count;
    std::array<float*, kMaxSupportedAudioChannels> runtime_out{};
    for (int channel = 0; channel < active_output_channel_count; ++channel) {
      auto& buffer = routed_output_buffers_[static_cast<std::size_t>(channel)];
      std::fill_n(buffer.data(), frame_count, 0.0f);
      runtime_out[static_cast<std::size_t>(channel)] = buffer.data();
    }
    std::array<float*, kMaxSupportedAudioChannels> runtime_in{};
    bool needs_send_scaling = !send_group.receive || routing_snapshot.send_solo_active ||
                              send_group.gain != 1.0 || send_group.pan != 0.0;
    for (const auto& route : local_input_routes) {
      const int source_start = route.source_channel_index;
      if (!route.configured || source_start < 0 ||
          source_start + route.source_channel_count > active_input_channel_count) {
        continue;
      }
      if (std::fabs(route.send_level - kLocalInputSendLevelDefault) > 1.0e-6 ||
          std::fabs(route.send_pan) > 1.0e-6 || route.send_muted) {
        needs_send_scaling = true;
        break;
      }
    }
    for (std::size_t channel_index = 0; channel_index < runtime_send_input_ptrs_.size();
         ++channel_index) {
      runtime_send_input_ptrs_[channel_index] = nullptr;
    }
    if (needs_send_scaling) {
      for (std::size_t channel_index = 0;
           channel_index < input_channel_count && channel_index < runtime_send_input_ptrs_.size();
           ++channel_index) {
        runtime_send_input_ptrs_[channel_index] = input_channels[channel_index];
      }
      for (const auto& route : local_input_routes) {
        const int source_start = route.source_channel_index;
        const int source_count = route.source_channel_count;
        if (!route.configured || source_start < 0 ||
            source_start + source_count > active_input_channel_count) {
          continue;
        }
        const bool audible = send_audible(route);
        const float send_gain = audible
                                    ? static_cast<float>(ClampLocalInputSendLevel(route.send_level))
                                    : 0.0f;
        const float pan = source_count == 2
                              ? static_cast<float>(std::clamp(route.send_pan, -1.0, 1.0))
                              : 0.0f;
        const float channel_gains[2] = {
            send_gain * (pan > 0.0f ? 1.0f - pan : 1.0f) *
                (source_count == 1 ? static_cast<float>(send_group.gain) : send_left),
            send_gain * (pan < 0.0f ? 1.0f + pan : 1.0f) * send_right};
        const std::size_t left_index = static_cast<std::size_t>(source_start);
        const std::size_t right_index = left_index + 1;
        for (const std::size_t channel_index : {left_index, right_index}) {
          if (channel_index >= left_index + static_cast<std::size_t>(source_count))
            continue;
          if (channel_index >= input_channel_count ||
              channel_index >= runtime_send_input_buffers_.size() ||
              input_channels[channel_index] == nullptr) {
            continue;
          }
          auto& buffer = runtime_send_input_buffers_[channel_index];
          const std::size_t route_channel = channel_index - left_index;
          for (std::size_t frame = 0; frame < frame_count; ++frame) {
            buffer[frame] =
                input_channels[channel_index][frame] * channel_gains[route_channel];
          }
          runtime_send_input_ptrs_[channel_index] = buffer.data();
        }
      }
    } else {
      for (std::size_t channel_index = 0;
           channel_index < input_channel_count && channel_index < runtime_send_input_ptrs_.size();
           ++channel_index) {
        runtime_send_input_ptrs_[channel_index] = input_channels[channel_index];
      }
    }
    for (std::size_t channel_index = 0;
         channel_index < input_channel_count && channel_index < runtime_send_input_ptrs_.size();
         ++channel_index) {
      runtime_in[channel_index] =
          const_cast<float*>(runtime_send_input_ptrs_[channel_index]);
    }
    // Keep capture and routing on the original host block. Only the client
    // clock wraps, so callbacks for the second span need a block-relative offset.
    const int rate = static_cast<int>(std::lround(sample_rate_));
    const int frames = static_cast<int>(frame_count);
    int split = frames;
    if (transport.playing && transport.loop_start_seconds >= 0.0 &&
        transport.position_seconds >= transport.loop_start_seconds &&
        transport.position_seconds < transport.loop_end_seconds &&
        (transport.loop_end_seconds - transport.loop_start_seconds) * rate >= frames) {
      const double left = (transport.loop_end_seconds - transport.position_seconds) * rate;
      if (left < frames) split = static_cast<int>(std::lround(left));
    }
    const auto render = [&](int count, bool seek, double seconds) {
      client_->AudioProc(runtime_in.data(),
                         static_cast<int>(std::min(input_channel_count, runtime_in.size())),
                         runtime_out.data(), active_output_channel_count, count, rate,
                         false, transport.playing, seek, seconds, frames);
    };
    if (split > 0) render(split, transport.seeked, transport.position_seconds);
    if (split < frames) {
      for (auto& ptr : runtime_in) if (ptr) ptr += split;
      for (auto& ptr : runtime_out) if (ptr) ptr += split;
      current_remote_mix_offset_ = split;
      render(frames - split, true, transport.loop_start_seconds);
      current_remote_mix_offset_ = 0;
    }
    int interval_position = 0;
    int interval_length = 0;
    client_->GetPosition(&interval_position, &interval_length);
    interval_position_samples_.store(std::max(0, interval_position), std::memory_order_release);
    interval_length_samples_.store(std::max(0, interval_length), std::memory_order_release);
    interval_position_valid_.store(interval_length > 0, std::memory_order_release);
    runtime_monitor_ready = true;
    last_runtime_monitor_frame_count_.store(frame_count, std::memory_order_release);
    last_runtime_monitor_valid_.store(true, std::memory_order_release);
    if (level_diagnostics_enabled_) {
      diagnostics_return_peak = ComputePeakStereo(routed_output_buffers_[0].data(),
                                                   routed_output_buffers_[1].data(), frame_count);
    }
  }
#endif

  if (!apply_gain) {
    const int active_output_channel_count = GetActiveDawOutputChannelCount();
    for (int channel = 0; channel < active_output_channel_count; ++channel) {
      auto& buffer = routed_output_buffers_[static_cast<std::size_t>(channel)];
      if (!runtime_monitor_ready) std::fill_n(buffer.data(), frame_count, 0.0f);
    }
    const float monitor_master = static_cast<float>(GetLocalMonitorMaster());
    const bool local_solo_active = routing_snapshot.monitor_solo_active;
    const bool local_bus_audible = buses.audible(MonitorBusSettings::Local);
    std::array<float, 2> local_master_peaks{};
    for (std::size_t frame = 0; frame < frame_count; ++frame) {
      if (local_bus_audible) {
        for (const auto& route : local_input_routes) {
          const int source_start = route.source_channel_index;
          const int source_count = route.source_channel_count;
          const bool audition_send = send_group.audition || route.audition_send;
          const bool route_audible =
              audition_send ? send_audible(route)
                            : route.monitor_enabled && !route.monitor_muted &&
                                  (!local_solo_active || route.monitor_solo);
          if (!route.configured || !route_audible || source_start < 0 ||
              source_start + source_count > active_input_channel_count) {
            continue;
          }
          const float monitor_gain = audition_send
                                         ? static_cast<float>(
                                               ClampLocalInputSendLevel(route.send_level))
                                         : static_cast<float>(
                                               ClampLocalInputMonitorLevel(route.monitor_level));
          const float effective_monitor_gain = monitor_gain * (audition_send ? 1.0f : monitor_master);
          if (effective_monitor_gain <= 0.0f) {
            continue;
          }
          const std::size_t left_index = static_cast<std::size_t>(source_start);
          const std::size_t right_index = left_index + 1;
          float route_left = 0.0f;
          float route_right = 0.0f;
          if (source_count == 1) {
            const float mono = input_channels[left_index][frame] * effective_monitor_gain;
            route_left = mono;
            route_right = mono;
          } else {
            route_left = input_channels[left_index][frame] * effective_monitor_gain;
            route_right = input_channels[right_index][frame] * effective_monitor_gain;
          }
          const float pan = source_count == 2
                                ? static_cast<float>(std::clamp(
                                      audition_send ? route.send_pan : route.monitor_pan,
                                      -1.0, 1.0))
                                : 0.0f;
          route_left *= pan > 0.0f ? 1.0f - pan : 1.0f;
          route_right *= pan < 0.0f ? 1.0f + pan : 1.0f;
          route_left *= local_bus_left;
          route_right *= local_bus_right;
          route_left *= audition_send ? send_left : static_cast<float>(1.0 - std::max(0.0, send_group.monitor_pan));
          route_right *= audition_send ? send_right : static_cast<float>(1.0 + std::min(0.0, send_group.monitor_pan));
          if (route.output_pair_index < kStereoOutputRouteCount) {
            const int first_channel = route.output_pair_index * 2;
            if (first_channel + 1 >= active_output_channel_count) continue;
            local_master_peaks[0] = std::max(local_master_peaks[0], std::fabs(route_left));
            local_master_peaks[1] = std::max(local_master_peaks[1], std::fabs(route_right));
            routed_output_buffers_[static_cast<std::size_t>(first_channel)][frame] += route_left;
            routed_output_buffers_[static_cast<std::size_t>(first_channel + 1)][frame] += route_right;
          } else {
            const float mono = source_count == 1 ? route_left : (route_left + route_right) * 0.5f;
            const int channel = route.output_pair_index - kMonoOutputRouteBase;
            if (channel >= 0 && channel < active_output_channel_count) {
              local_master_peaks[0] = std::max(local_master_peaks[0], std::fabs(mono));
              local_master_peaks[1] = std::max(local_master_peaks[1], std::fabs(mono));
              routed_output_buffers_[static_cast<std::size_t>(channel)][frame] += mono;
            }
          }
        }
      }
      output_left[frame] = routed_output_buffers_[0][frame];
      output_right[frame] = routed_output_buffers_[1][frame];
    }
    for (std::size_t channel = 0; channel < local_master_peaks.size(); ++channel)
      AccumulatePeakAtomic(&local_monitor_bus_peaks_[channel], local_master_peaks[channel]);
  } else {
    if (output_left != input_left) {
      std::copy_n(input_left, frame_count, output_left);
    }
    if (output_right != input_right) {
      std::copy_n(input_right, frame_count, output_right);
    }
  }

  if (capture_session_mix) {
    session_capture_recorder_.Push(session_capture_left_buffer_.data(),
                                   session_capture_right_buffer_.data(),
                                   frame_count);
  }
  if (capture_local_stems) {
    for (std::size_t slot = 0; slot < local_stem_recorders_.size(); ++slot) {
      if (local_stem_recorders_[slot].IsActive()) {
        local_stem_recorders_[slot].Push(local_stem_left_buffers_[slot].data(),
                                         local_stem_right_buffers_[slot].data(),
                                         frame_count);
      }
    }
  }

  if (capturing_playback_block_) {
    for (const auto& stem : playback_stems_)
      stem->recorder.Push(stem->left.data(), stem->right.data(), frame_count);
    capturing_playback_block_ = false;
  }
  if (capture) capture_gate_.fetch_and(~kCaptureBusy, std::memory_order_release);

#if MRNINJAM_HAS_NJCLIENT_RUNTIME
  if (!apply_gain && runtime_monitor_ready) {
    for (std::size_t frame = 0; frame < frame_count; ++frame) {
      output_left[frame] = routed_output_buffers_[0][frame];
      output_right[frame] = routed_output_buffers_[1][frame];
    }
  }
#endif

  if (!apply_gain) {
    last_runtime_monitor_frame_count_.store(frame_count, std::memory_order_release);
    last_runtime_monitor_valid_.store(true, std::memory_order_release);
  }

  if (apply_gain && IsProcessing() && gain != 1.0F) {
    for (std::size_t frame = 0; frame < frame_count; ++frame) {
      output_left[frame] *= gain;
      output_right[frame] *= gain;
    }
  }
  if (level_diagnostics_enabled_) {
    AccumulatePeakAtomic(&diagnostics_dry_peak_bits_, diagnostics_dry_peak);
#if MRNINJAM_HAS_NJCLIENT_RUNTIME
    AccumulatePeakAtomic(&diagnostics_return_peak_bits_, diagnostics_return_peak);
#endif
    AccumulatePeakAtomic(
        &diagnostics_output_peak_bits_,
        ComputePeakStereo(output_left, output_right, frame_count));
  }
  ReleaseLocalInputRoutingSnapshot(routing_snapshot_read.slot);
  return true;
}

bool NinjamBridge::CopyLastSessionReturn(float* output_left,
                                         float* output_right,
                                         const std::size_t frame_count) const {
  return CopyLastOutputChannel(2, output_left, frame_count) &&
         CopyLastOutputChannel(3, output_right, frame_count);
}

bool NinjamBridge::CopyLastOutputChannel(const int channel_index,
                                         float* output,
                                         const std::size_t frame_count) const {
  if (output == nullptr || channel_index < 0 || channel_index >= kMaxSupportedAudioChannels)
    return false;
  if (frame_count == 0U) return true;
  const bool valid = last_runtime_monitor_valid_.load(std::memory_order_acquire);
  const std::size_t available_frame_count =
      last_runtime_monitor_frame_count_.load(std::memory_order_acquire);
  const auto& source = routed_output_buffers_[static_cast<std::size_t>(channel_index)];
  if (!valid || available_frame_count < frame_count || source.size() < frame_count) {
    std::fill_n(output, frame_count, 0.0F);
    return true;
  }
  std::copy_n(source.data(), frame_count, output);
  return true;
}

bool NinjamBridge::ProtocolSelfTest() const {
  mpb_server_config_change_notify outbound;
  outbound.beats_minute = 123;
  outbound.beats_interval = 16;

  Net_Message* message = outbound.build();
  if (message == nullptr) {
    return false;
  }

  mpb_server_config_change_notify inbound;
  const int parse_result = inbound.parse(message);
  delete message;

  if (parse_result != 0) {
    return false;
  }

  if (inbound.beats_minute != 123 || inbound.beats_interval != 16) {
    return false;
  }

  // Exercise the split remote routing without a live server. The amber record
  // lane must always feed session capture, while the cyan monitor lane follows
  // both participant and RECEIVE-master gain. Audition changes only the DAW
  // output source and must not change the recorded lane.
  NinjamBridge probe;
  constexpr std::size_t kFrames = 4U;
  const std::array<float, kFrames> left{0.5f, -0.5f, 0.25f, -0.25f};
  const std::array<float, kFrames> right{0.25f, -0.25f, 0.125f, -0.125f};
  probe.current_remote_mix_frame_count_ = kFrames;
  probe.current_remote_mix_output_channel_count_ = 2;
  probe.session_capture_left_buffer_.assign(kFrames, 0.0f);
  probe.session_capture_right_buffer_.assign(kFrames, 0.0f);
  probe.routed_output_buffers_[0].assign(kFrames, 0.0f);
  probe.routed_output_buffers_[1].assign(kFrames, 0.0f);
  auto& slot = probe.remote_route_slots_[0];
  slot.record_level.store(0.5, std::memory_order_relaxed);
  slot.monitor_level.store(0.5, std::memory_order_relaxed);
  probe.remote_user_monitor_levels_[0].store(0.5,
                                              std::memory_order_relaxed);
  probe.monitor_mix_.store(0.5, std::memory_order_relaxed);
  probe.MixRemoteChannelAudio(0, 0, left.data(), right.data(), 2, 0,
                              static_cast<int>(kFrames));

  const auto close = [](const float lhs, const float rhs) {
    return std::fabs(lhs - rhs) < 1.0e-6f;
  };
  if (!close(probe.session_capture_left_buffer_[0], 0.25f) ||
      !close(probe.session_capture_right_buffer_[0], 0.125f) ||
      !close(probe.routed_output_buffers_[0][0], 0.0625f) ||
      !close(probe.routed_output_buffers_[1][0], 0.03125f) ||
      probe.remote_observed_channel_counts_[0].load(
          std::memory_order_acquire) != 2 ||
      !close(static_cast<float>(
                 probe.GetRemoteUserChannelPeakLevel(0, 0, 0)),
             0.25f) ||
      !close(static_cast<float>(
                 probe.GetRemoteUserChannelPeakLevel(0, 0, 1)),
             0.125f) ||
      !close(static_cast<float>(
                 probe.GetRemoteUserChannelMonitorPeakLevel(0, 0, 0)),
             0.0625f) ||
      !close(static_cast<float>(
                 probe.GetRemoteUserChannelMonitorPeakLevel(0, 0, 1)),
             0.03125f)) {
    return false;
  }

  std::fill(probe.routed_output_buffers_[0].begin(),
            probe.routed_output_buffers_[0].end(), 0.0f);
  std::fill(probe.routed_output_buffers_[1].begin(),
            probe.routed_output_buffers_[1].end(), 0.0f);
  std::fill(probe.session_capture_left_buffer_.begin(),
            probe.session_capture_left_buffer_.end(), 0.0f);
  std::fill(probe.session_capture_right_buffer_.begin(),
            probe.session_capture_right_buffer_.end(), 0.0f);
  probe.sample_rate_ = 800.0;
  float live_gain = 1.0f;
  NinjamBridge::RemoteChannelAudioCallback(&probe, 0, 0, left.data(), right.data(),
                                          2, 0, static_cast<int>(kFrames),
                                          EncodeLiveSendAttenuation(kLiveSendMute), live_gain);
  if (!close(probe.session_capture_left_buffer_[0], 0.25f) ||
      !close(probe.routed_output_buffers_[0].back(), 0.0f) ||
      !close(live_gain, 0.0f)) return false;
  std::fill(probe.session_capture_left_buffer_.begin(),
            probe.session_capture_left_buffer_.end(), 0.0f);
  std::fill(probe.routed_output_buffers_[0].begin(),
            probe.routed_output_buffers_[0].end(), 0.0f);
  for (bool solo_other : {false, true}) {
    probe.SetRemoteUserSolo(1, solo_other);
    probe.MixRemoteChannelAudio(0, 0, left.data(), right.data(), 2, 0,
                                static_cast<int>(kFrames), 1.0f, &live_gain);
    for (std::size_t i = 0; i < kFrames; ++i) {
      const float gain = solo_other ? (3 - i) * 0.25f : (i + 1) * 0.25f;
      if (!close(probe.routed_output_buffers_[0][i], left[i] * 0.125f * gain) ||
          !close(probe.session_capture_left_buffer_[i], left[i] * 0.5f)) return false;
      probe.routed_output_buffers_[0][i] = probe.session_capture_left_buffer_[i] = 0.0f;
    }
  }
  probe.SetRemoteUserSolo(1, true);
  probe.MixRemoteChannelAudio(0, 0, left.data(), right.data(), 2, 0,
                              static_cast<int>(kFrames));
  if (!close(probe.session_capture_left_buffer_[0], 0.25f) ||
      !close(probe.routed_output_buffers_[0][0], 0.0f)) {
    return false;
  }
  probe.SetRemoteUserSolo(1, false);
  std::fill(probe.session_capture_left_buffer_.begin(),
            probe.session_capture_left_buffer_.end(), 0.0f);
  std::fill(probe.session_capture_right_buffer_.begin(),
            probe.session_capture_right_buffer_.end(), 0.0f);
  slot.audition_record.store(true, std::memory_order_relaxed);
  for (auto* buffer : {&probe.session_capture_right_buffer_,
                       &probe.routed_output_buffers_[1]})
    std::fill(buffer->begin(), buffer->end(), 0.0f);
  probe.MixRemoteChannelAudio(0, 0, left.data(), right.data(), 2, 0,
                             static_cast<int>(kFrames), 0.0f, &live_gain);
  if (!close(probe.session_capture_left_buffer_[0], 0.25f) ||
      !close(probe.session_capture_right_buffer_[0], 0.125f) ||
      !close(probe.routed_output_buffers_[0][0], 0.25f) ||
      !close(probe.routed_output_buffers_[1][0], 0.125f)) return false;

  slot.audition_record.store(false);
  probe.SetMixerGroup(0, {.gain = 0.5, .pan = 1.0, .audition = true});
  for (auto* buffer : {&probe.session_capture_left_buffer_,
                       &probe.session_capture_right_buffer_,
                       &probe.routed_output_buffers_[0],
                       &probe.routed_output_buffers_[1]}) {
    std::fill(buffer->begin(), buffer->end(), 0.0f);
  }
  probe.MixRemoteChannelAudio(0, 0, left.data(), right.data(), 2, 0,
                              static_cast<int>(kFrames));
  if (!close(probe.session_capture_left_buffer_[0], 0.0f) ||
      !close(probe.session_capture_right_buffer_[0], 0.0625f) ||
      !close(probe.routed_output_buffers_[1][0], 0.0625f) ||
      slot.audition_record.load()) return false;
  probe.SetMixerGroup(0, {.gain = 0.5, .pan = 1.0, .muted = true});
  probe.MixRemoteChannelAudio(0, 0, left.data(), right.data(), 2, 0,
                              static_cast<int>(kFrames));
  return close(probe.session_capture_right_buffer_[0], 0.0625f) &&
         close(probe.routed_output_buffers_[0][0], 0.0625f);
}

RealtimePipelineDiagnostics NinjamBridge::GetRealtimePipelineDiagnostics() const {
  RealtimePipelineDiagnostics result;
#if MRNINJAM_HAS_NJCLIENT_RUNTIME
  if (client_ != nullptr) {
    result.normal_encoder_creations = client_->normal_encoder_creations.load(std::memory_order_relaxed);
    const auto stats = client_->GetRealtimeStatistics();
    result.local_submitted_frames = stats.local_submitted_frames;
    result.local_processed_frames = stats.local_processed_frames;
    result.local_overflow_frames = stats.local_overflow_frames;
    result.local_marker_overflows = stats.local_marker_overflows;
    result.stale_local_frames = stats.stale_local_frames;
    result.stale_local_markers = stats.stale_local_markers;
    result.normal_underflow_frames = stats.normal_underflow_frames;
    result.normal_overflow_packets = stats.normal_overflow_packets;
    result.voice_overflow_packets = stats.voice_overflow_packets;
    result.voice_backlog_drops = stats.voice_backlog_drops;
    result.voice_peak_queued_packets = stats.voice_peak_queued_packets;
    result.voice_first_schedule_callbacks = stats.voice_first_schedule_callbacks;
    result.session_underflow_frames = stats.session_underflow_frames;
    result.session_overflow_packets = stats.session_overflow_packets;
    result.stale_session_packets = stats.stale_session_packets;
    result.prepared_memory_bytes = client_->GetPreparedRealtimeMemoryBytes();
  }
#endif
  return result;
}

void NinjamBridge::SetRealtimeWorkerPausedForTesting(bool paused) {
#if MRNINJAM_HAS_NJCLIENT_RUNTIME
  if (client_ != nullptr) client_->SetRealtimeWorkerPausedForTesting(paused);
#else
  static_cast<void>(paused);
#endif
}

}  // namespace mrninjam::core
