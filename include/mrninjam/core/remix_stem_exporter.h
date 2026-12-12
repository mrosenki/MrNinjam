#pragma once

#include <atomic>
#include <cstdio>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace mrninjam::core {

struct RemixSessionPreflight {
  std::string session_directory;
  std::string clipsort_log_path;
  std::string validation_message;
  std::vector<std::string> local_track_names;
  std::vector<std::string> remote_track_names;
  int track_count = 0;
  int clip_count = 0;
  int missing_clip_count = 0;
  double estimated_duration_seconds = 0.0;
  bool valid = false;
};

struct RemixStemExportOptions {
  std::string output_directory;
  std::string filename_scope;
  std::string filename_timestamp;
  bool include_local_tracks = true;
  bool include_remote_tracks = true;
  bool preserve_session_directory = true;
  bool use_output_directory_directly = false;
  int track_number_offset = 0;
  int bits_per_sample = 32;
  bool recover_missing_only = false;
  std::vector<std::string> recovery_filenames;
  int recovery_sample_rate = 0;
  std::string rebuild_existing_filename;
};

struct StemGap {
  std::string output_path;
  double position_ms = 0.0;
  std::string reason;

  bool operator==(const StemGap&) const = default;
};

inline std::string DescribeStemGap(const StemGap& gap) {
  const auto milliseconds = static_cast<long long>(gap.position_ms > 0 ? gap.position_ms : 0);
  const auto seconds = milliseconds / 1000;
  char time[40];
  if (milliseconds % 1000 != 0)
    std::snprintf(time, sizeof(time), "%lld:%02lld.%03lld", seconds / 60, seconds % 60,
                  milliseconds % 1000);
  else
    std::snprintf(time, sizeof(time), "%lld:%02lld", seconds / 60, seconds % 60);
  return gap.reason + " at " + time;
}

struct RemixStemExportProgress {
  std::string current_track_name;
  std::string output_directory;
  std::string status_text;
  std::vector<std::string> recovered_files;
  std::vector<StemGap> gaps;
  int tracks_completed = 0;
  int tracks_total = 0;
  int clips_completed = 0;
  int clips_total = 0;
  int skipped_clip_count = 0;
  std::int64_t elapsed_milliseconds = 0;
  bool active = false;
  bool succeeded = false;
  bool partial = false;
};

RemixSessionPreflight InspectRemixSession(const std::string& session_directory);

std::vector<std::string> FindMissingRemoteStems(
    const std::string& session_directory, const RemixStemExportOptions& options);

class RemixStemExporter {
 public:
  using ProgressNotification = std::function<void(bool force)>;

  RemixStemExporter() = default;
  ~RemixStemExporter();

  RemixStemExporter(const RemixStemExporter&) = delete;
  RemixStemExporter& operator=(const RemixStemExporter&) = delete;

  bool Start(const std::string& session_directory, bool preserve_session_directory);
  bool Start(const std::string& session_directory, const RemixStemExportOptions& options);
  void Wait();

  bool IsActive() const;
  std::string GetStatusText() const;
  std::string GetOutputDirectory() const;
  RemixStemExportProgress GetProgress() const;
  void SetProgressNotification(ProgressNotification notification);

 private:
  void WorkerThreadLoop(std::string session_directory, RemixStemExportOptions options);
  void UpdateProgress(const RemixStemExportProgress& progress);
  void NotifyProgress(bool force);

  mutable std::mutex state_mutex_;
  std::string status_text_ = "Idle";
  std::string output_directory_;
  RemixStemExportProgress progress_;
  ProgressNotification progress_notification_;
  std::thread worker_thread_;
  std::atomic_bool active_{false};
};

}  // namespace mrninjam::core
