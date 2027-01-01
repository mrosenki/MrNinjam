#include "mrninjam/core/remix_stem_exporter.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cctype>
#include <chrono>
#include <cstring>
#include <cstdio>
#include <filesystem>
#if defined(__linux__)
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif
#include <functional>
#include <fstream>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "mrninjam/core/debug_log.h"
#include "lineparse.h"
#include "wavwrite.h"

#if MRNINJAM_HAS_REMIX_STEM_EXPORT
#include <vorbis/vorbisfile.h>
#endif

namespace mrninjam::core {
namespace {

namespace fs = std::filesystem;
constexpr int kExportRetryCount = 40;
constexpr auto kExportRetryDelay = std::chrono::milliseconds(100);
constexpr auto kCompletedClipMinimumAge = std::chrono::seconds(2);

struct ClipSegment {
  std::string guid;
  double position_ms = 0.0;
};

struct TrackDefinition {
  std::string key;
  std::string display_name;
  std::vector<ClipSegment> clips;
  bool is_local = false;
};

struct ExportSummary {
  bool success = false;
  bool partial = false;
  int skipped_clip_count = 0;
  int written_track_count = 0;
};

using ProgressCallback = std::function<void(const RemixStemExportProgress&)>;

constexpr std::uint64_t kStemWavHeaderSize = 80;
constexpr std::uint64_t kStemRiffOverhead = kStemWavHeaderSize - 8;
constexpr std::uint64_t kStemMaxRiffDataBytes =
    static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max()) -
    kStemRiffOverhead;

bool WriteBytes(std::FILE* file, const void* bytes, const std::size_t size) {
  return file != nullptr && std::fwrite(bytes, 1, size, file) == size;
}

bool WriteLe16(std::FILE* file, const std::uint16_t value) {
  const std::array<unsigned char, 2> bytes = {
      static_cast<unsigned char>(value & 0xFFU),
      static_cast<unsigned char>((value >> 8U) & 0xFFU)};
  return WriteBytes(file, bytes.data(), bytes.size());
}

bool WriteLe32(std::FILE* file, const std::uint32_t value) {
  const std::array<unsigned char, 4> bytes = {
      static_cast<unsigned char>(value & 0xFFU),
      static_cast<unsigned char>((value >> 8U) & 0xFFU),
      static_cast<unsigned char>((value >> 16U) & 0xFFU),
      static_cast<unsigned char>((value >> 24U) & 0xFFU)};
  return WriteBytes(file, bytes.data(), bytes.size());
}

bool WriteLe64(std::FILE* file, const std::uint64_t value) {
  std::array<unsigned char, 8> bytes{};
  for (std::size_t index = 0; index < bytes.size(); ++index) {
    bytes[index] =
        static_cast<unsigned char>((value >> (index * 8U)) & 0xFFU);
  }
  return WriteBytes(file, bytes.data(), bytes.size());
}

bool SeekFile(std::FILE* file, const std::uint64_t offset, const int origin) {
#if defined(_WIN32)
  return _fseeki64(file, static_cast<__int64>(offset), origin) == 0;
#else
  return fseeko(file, static_cast<off_t>(offset), origin) == 0;
#endif
}

bool WriteFloatWavHeader(std::FILE* file,
                         const int sample_rate,
                         const int channels,
                         const std::uint64_t frame_count) {
  const std::uint64_t data_bytes =
      frame_count * static_cast<std::uint64_t>(channels) * sizeof(float);
  const bool use_rf64 = data_bytes > kStemMaxRiffDataBytes;
  const std::uint64_t riff_size = kStemRiffOverhead + data_bytes;
  if (!SeekFile(file, 0, SEEK_SET) ||
      !WriteBytes(file, use_rf64 ? "RF64" : "RIFF", 4) ||
      !WriteLe32(file, use_rf64 ? std::numeric_limits<std::uint32_t>::max()
                                : static_cast<std::uint32_t>(riff_size)) ||
      !WriteBytes(file, "WAVE", 4) ||
      !WriteBytes(file, use_rf64 ? "ds64" : "JUNK", 4) ||
      !WriteLe32(file, 28) ||
      !WriteLe64(file, use_rf64 ? riff_size : 0) ||
      !WriteLe64(file, use_rf64 ? data_bytes : 0) ||
      !WriteLe64(file, use_rf64 ? frame_count : 0) ||
      !WriteLe32(file, 0) ||
      !WriteBytes(file, "fmt ", 4) ||
      !WriteLe32(file, 16) ||
      !WriteLe16(file, 3) ||
      !WriteLe16(file, static_cast<std::uint16_t>(channels)) ||
      !WriteLe32(file, static_cast<std::uint32_t>(sample_rate)) ||
      !WriteLe32(file, static_cast<std::uint32_t>(
                           sample_rate * channels * sizeof(float))) ||
      !WriteLe16(file, static_cast<std::uint16_t>(channels * sizeof(float))) ||
      !WriteLe16(file, 32) ||
      !WriteBytes(file, "data", 4) ||
      !WriteLe32(file, use_rf64 ? std::numeric_limits<std::uint32_t>::max()
                                : static_cast<std::uint32_t>(data_bytes))) {
    return false;
  }
  return std::fflush(file) == 0 && SeekFile(file, 0, SEEK_END);
}

class StemWaveWriter {
 public:
  StemWaveWriter(const fs::path& path,
                 const int bits_per_sample,
                 const int channels,
                 const int sample_rate)
      : bits_per_sample_(bits_per_sample),
        channels_(channels),
        sample_rate_(sample_rate) {
    if (bits_per_sample_ == 32) {
      float_file_ = fopenUTF8(path.string().c_str(), "w+b");
      status_ = float_file_ != nullptr &&
                WriteFloatWavHeader(float_file_, sample_rate_, channels_, 0);
    } else {
      pcm_writer_ = std::make_unique<WaveWriter>(
          path.string().c_str(), bits_per_sample_, channels_, sample_rate_, 0);
      status_ = pcm_writer_->Status();
    }
  }

  ~StemWaveWriter() {
    Finalize();
  }

  bool Finalize() {
    if (finalized_) {
      return status_;
    }
    finalized_ = true;
    if (float_file_ != nullptr) {
      const bool header_ok =
          WriteFloatWavHeader(float_file_, sample_rate_, channels_, written_frames_);
      status_ = std::fclose(float_file_) == 0 && header_ok && status_;
      float_file_ = nullptr;
    } else if (pcm_writer_) {
      status_ = pcm_writer_->Status() && status_;
      pcm_writer_.reset();
    }
    return status_;
  }

  bool Status() const {
    return status_;
  }

  bool WriteFloats(const float* samples, const int sample_count) {
    if (!status_ || samples == nullptr || sample_count < 0) {
      return false;
    }
    if (pcm_writer_) {
      // WDL's legacy API predates const-correctness; it only reads samples.
      pcm_writer_->WriteFloats(const_cast<float*>(samples), sample_count);
    } else if (std::fwrite(samples, sizeof(float),
                           static_cast<std::size_t>(sample_count),
                           float_file_) != static_cast<std::size_t>(sample_count)) {
      status_ = false;
      return false;
    }
    written_frames_ +=
        static_cast<std::uint64_t>(sample_count / std::max(channels_, 1));
    return true;
  }

 private:
  std::unique_ptr<WaveWriter> pcm_writer_;
  std::FILE* float_file_ = nullptr;
  std::uint64_t written_frames_ = 0;
  int bits_per_sample_ = 32;
  int channels_ = 0;
  int sample_rate_ = 0;
  bool status_ = false;
  bool finalized_ = false;
};

std::mutex& ExportMutex() {
  static std::mutex mutex;
  return mutex;
}

std::string BuildWavStemDirectoryName(const fs::path& session_directory) {
  std::string stem = session_directory.stem().string();
  constexpr char kMultitrackPrefix[] = "multitrack-";
  if (stem.rfind(kMultitrackPrefix, 0) == 0) {
    stem.replace(0, sizeof(kMultitrackPrefix) - 1, "wav-stems-");
    return stem;
  }
  return stem + "-wav-stems";
}

std::string SanitizeToken(const std::string& text, const std::string& fallback) {
  std::string sanitized;
  sanitized.reserve(text.size());
  bool last_was_sep = false;
  for (const unsigned char ch : text) {
    if (std::isalnum(ch)) {
      sanitized.push_back(static_cast<char>(ch));
      last_was_sep = false;
      continue;
    }
    if (ch == '-' || ch == '_' || ch == '.') {
      sanitized.push_back(static_cast<char>(ch));
      last_was_sep = false;
      continue;
    }
    if (!last_was_sep) {
      sanitized.push_back('_');
      last_was_sep = true;
    }
  }
  while (!sanitized.empty() && (sanitized.back() == '_' || sanitized.back() == '.')) {
    sanitized.pop_back();
  }
  if (sanitized.empty()) {
    sanitized = fallback;
  }
  return sanitized;
}

std::string BuildLocalTrackName(const int channel_index) {
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), "Yourself Channel %02d", channel_index + 1);
  return buffer;
}

std::string BuildRemoteTrackName(const std::string& username,
                                 const int channel_index,
                                 const std::string& channel_name) {
  if (!channel_name.empty()) {
    return username + " - " + channel_name;
  }
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), "Channel %02d", channel_index + 1);
  return username + " - " + buffer;
}

fs::path ResolveClipFile(const fs::path& session_directory, const std::string& guid) {
  if (guid.empty()) {
    return {};
  }
  const std::vector<std::string> extensions = {".ogg", ".OGG"};
  for (const auto& extension : extensions) {
    const fs::path flat_path = session_directory / (guid + extension);
    if (fs::exists(flat_path)) {
      return flat_path;
    }
    const fs::path bucket_path = session_directory / guid.substr(0, 1) / (guid + extension);
    if (fs::exists(bucket_path)) {
      return bucket_path;
    }
  }
  return {};
}

fs::path ResolveClipFileWithRetry(const fs::path& session_directory, const std::string& guid) {
  for (int attempt = 0; attempt < kExportRetryCount; ++attempt) {
    const fs::path resolved = ResolveClipFile(session_directory, guid);
    if (!resolved.empty()) {
      return resolved;
    }
    std::this_thread::sleep_for(kExportRetryDelay);
  }
  return {};
}

bool WriteSilentFrames(StemWaveWriter& writer, const int channels, int64_t frames) {
  if (frames <= 0) {
    return true;
  }
  std::vector<float> zeros(static_cast<size_t>(channels) * 4096U, 0.0f);
  while (frames > 0) {
    const int chunk_frames = static_cast<int>(std::min<int64_t>(frames, 4096));
    if (!writer.WriteFloats(zeros.data(), chunk_frames * channels)) {
      return false;
    }
    frames -= chunk_frames;
  }
  return true;
}

#if MRNINJAM_HAS_REMIX_STEM_EXPORT
bool ProbeOggClip(const fs::path& clip_path,
                  int* out_sample_rate,
                  int* out_channels) {
  if (out_sample_rate == nullptr || out_channels == nullptr) {
    return false;
  }

  OggVorbis_File file{};
  if (ov_fopen(clip_path.string().c_str(), &file) != 0) {
    return false;
  }
  const vorbis_info* info = ov_info(&file, -1);
  if (info == nullptr || info->rate <= 0 || info->channels <= 0) {
    ov_clear(&file);
    return false;
  }

  *out_sample_rate = info->rate;
  *out_channels = info->channels;
  ov_clear(&file);
  return true;
}

bool IsCompletedClipFile(const fs::path& clip_path) {
  std::error_code modified_error;
  const auto modified_at = fs::last_write_time(clip_path, modified_error);
  if (modified_error) {
    return false;
  }
  const auto now = fs::file_time_type::clock::now();
  return modified_at <= now &&
         now - modified_at >= kCompletedClipMinimumAge;
}

bool WaitForReadyOggClip(const fs::path& clip_path,
                         int* out_sample_rate,
                         int* out_channels) {
  // Finished RAW sessions can contain thousands of small interval files.
  // Waiting for two identical size polls adds 100 ms per clip (more than
  // ten minutes for a 6,000-clip session). An older file cannot still be the
  // current recorder output, so validate its OGG header immediately. Fresh
  // files retain the stability/retry path used by automatic post-recording
  // conversion.
  if (IsCompletedClipFile(clip_path) &&
      ProbeOggClip(clip_path, out_sample_rate, out_channels)) {
    return true;
  }

  std::uintmax_t last_size = 0;
  int stable_polls = 0;
  for (int attempt = 0; attempt < kExportRetryCount; ++attempt) {
    std::error_code error;
    const std::uintmax_t size = fs::file_size(clip_path, error);
    if (!error && size > 0) {
      stable_polls = (size == last_size) ? (stable_polls + 1) : 0;
      last_size = size;
      if (stable_polls >= 1 && ProbeOggClip(clip_path, out_sample_rate, out_channels)) {
        return true;
      }
    }
    std::this_thread::sleep_for(kExportRetryDelay);
  }
  return ProbeOggClip(clip_path, out_sample_rate, out_channels);
}

bool DecodeOggClipToWriter(const fs::path& clip_path,
                           StemWaveWriter* writer,
                           int* io_sample_rate,
                           int* io_channels,
                           int64_t* out_frames_written,
                           int output_sample_rate, int output_channels) {
  if (writer == nullptr || io_sample_rate == nullptr || io_channels == nullptr ||
      out_frames_written == nullptr) {
    return false;
  }

  OggVorbis_File file{};
  if (ov_fopen(clip_path.string().c_str(), &file) != 0) {
    return false;
  }

  const vorbis_info* info = ov_info(&file, -1);
  if (info == nullptr || info->rate <= 0 || info->channels <= 0) {
    ov_clear(&file);
    return false;
  }

  if (*io_sample_rate == 0) {
    *io_sample_rate = info->rate;
  }
  if (*io_channels == 0) {
    *io_channels = info->channels;
  }
  if (*io_sample_rate != info->rate || *io_channels != info->channels) {
    ov_clear(&file);
    return false;
  }

  *out_frames_written = 0;
  int64_t& frames_written = *out_frames_written;
  int current_bitstream = 0;
  std::vector<float> interleaved(static_cast<size_t>(output_channels) * 4096U, 0.0f);
  const int source_rate = *io_sample_rate;
  const bool resample = output_sample_rate > 0 && output_sample_rate != source_rate;
  std::vector<float> previous(static_cast<std::size_t>(output_channels));
  std::vector<float> converted;
  int64_t source_frame = 0;
  int64_t output_frame = 0;
  float** pcm = nullptr;
  while (true) {
    const long frames = ov_read_float(&file, &pcm, 4096, &current_bitstream);
    if (frames < 0) {
      ov_clear(&file);
      return false;
    }
    if (frames == 0) {
      break;
    }
    const auto* current_info = ov_info(&file, current_bitstream);
    if (!current_info || current_info->channels != *io_channels || current_info->rate != source_rate) {
      ov_clear(&file);
      return false;
    }
    if (resample) {
      converted.clear();
      for (long frame = 0; frame < frames; ++frame, ++source_frame) {
        while (output_frame * source_rate <= source_frame * output_sample_rate) {
          const double fraction = source_frame == 0 ? 1.0 :
              static_cast<double>(output_frame * source_rate -
                  (source_frame - 1) * output_sample_rate) / output_sample_rate;
          for (int ch = 0; ch < output_channels; ++ch) {
            const float current = pcm[std::min(ch, *io_channels - 1)][frame];
            const auto last = previous[static_cast<std::size_t>(ch)];
            converted.push_back(static_cast<float>(last + (current - last) * fraction));
          }
          ++output_frame;
        }
        for (int ch = 0; ch < output_channels; ++ch)
          previous[static_cast<std::size_t>(ch)] = pcm[std::min(ch, *io_channels - 1)][frame];
      }
      if (!converted.empty() &&
          !writer->WriteFloats(converted.data(), static_cast<int>(converted.size()))) {
        ov_clear(&file);
        return false;
      }
      frames_written = output_frame;
      continue;
    }
    for (long frame = 0; frame < frames; ++frame) {
      for (int channel = 0; channel < output_channels; ++channel) {
        interleaved[static_cast<size_t>(frame) * static_cast<size_t>(output_channels) +
                    static_cast<size_t>(channel)] = pcm[std::min(channel, *io_channels - 1)][frame];
      }
    }
    if (!writer->WriteFloats(
            interleaved.data(), static_cast<int>(frames) * output_channels)) {
      ov_clear(&file);
      return false;
    }
    frames_written += frames;
  }

  ov_clear(&file);
  return true;
}
#endif

bool LoadTrackDefinitions(const fs::path& session_directory,
                          std::vector<TrackDefinition>* out_tracks,
                          double* out_duration_ms = nullptr,
                          std::string* out_failure = nullptr) {
  const auto fail = [out_failure](const std::string& message) {
    if (out_failure != nullptr) {
      *out_failure = message;
    }
    return false;
  };
  if (out_tracks == nullptr) {
    return fail("Internal error: no track destination was provided.");
  }
  out_tracks->clear();
  if (out_failure != nullptr) {
    out_failure->clear();
  }
  if (out_duration_ms != nullptr) {
    *out_duration_ms = 0.0;
  }

  const fs::path log_path = session_directory / "clipsort.log";
#if defined(_WIN32)
  FILE* logfile = _wfopen(log_path.c_str(), L"rt");
#else
  FILE* logfile = fopen(log_path.string().c_str(), "rt");
#endif
  if (logfile == nullptr) {
    const int open_error = errno;
    return fail("Could not open clipsort.log" +
                std::string(open_error != 0 ? ": " : ".") +
                (open_error != 0 ? std::string(std::strerror(open_error)) + "."
                                 : std::string()));
  }

  std::unordered_map<std::string, size_t> track_index_by_key;
  double current_position_ms = 0.0;
  double current_interval_length_ms = 0.0;

  char buffer[4096];
  std::size_t line_number = 0;
  while (std::fgets(buffer, sizeof(buffer), logfile) != nullptr) {
    ++line_number;
    std::string line(buffer);
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) {
      line.pop_back();
    }
    if (line.empty()) {
      continue;
    }

    LineParser parser(false);
    if (parser.parse_ex(line.c_str(), true, true, false) != 0 || parser.getnumtokens() <= 0) {
      std::fclose(logfile);
      return fail("clipsort.log line " + std::to_string(line_number) +
                  " could not be parsed.");
    }

    const int record_type = parser.gettoken_enum(
        0, "interval\0local\0user\0end\0chat\0sessionlog\0localsessionlog\0");
    if (record_type < 0) {
      const std::string unsupported_type = parser.gettoken_str(0);
      std::fclose(logfile);
      return fail("clipsort.log line " + std::to_string(line_number) +
                  " uses unsupported record type '" + unsupported_type + "'.");
    }

    switch (record_type) {
      case 0: {
        if (parser.getnumtokens() != 4) {
          std::fclose(logfile);
          return fail("clipsort.log line " + std::to_string(line_number) +
                      " has an invalid interval record.");
        }
        current_position_ms += current_interval_length_ms;
        const double bpm = parser.gettoken_float(2);
        const int bpi = parser.gettoken_int(3);
        if (bpm <= 0.0 || bpi <= 0) {
          std::fclose(logfile);
          return fail("clipsort.log line " + std::to_string(line_number) +
                      " has invalid interval timing.");
        }
        current_interval_length_ms = (static_cast<double>(bpi) * 60000.0) / bpm;
        break;
      }
      case 1: {
        if (parser.getnumtokens() != 3) {
          std::fclose(logfile);
          return fail("clipsort.log line " + std::to_string(line_number) +
                      " has an invalid local record.");
        }
        const int channel_index = parser.gettoken_int(2) & 31;
        const std::string guid = parser.gettoken_str(1);
        const std::string key = "local:" + std::to_string(channel_index);
        const auto [it, inserted] =
            track_index_by_key.emplace(key, out_tracks->size());
        if (inserted) {
          TrackDefinition definition;
          definition.key = key;
          definition.display_name = BuildLocalTrackName(channel_index);
          definition.is_local = true;
          out_tracks->push_back(std::move(definition));
        }
        out_tracks->at(it->second).clips.push_back({guid, current_position_ms});
        break;
      }
      case 2: {
        if (parser.getnumtokens() != 5) {
          std::fclose(logfile);
          return fail("clipsort.log line " + std::to_string(line_number) +
                      " has an invalid user record.");
        }
        const std::string guid = parser.gettoken_str(1);
        const std::string username = parser.gettoken_str(2);
        const int channel_index = parser.gettoken_int(3);
        const std::string channel_name = parser.gettoken_str(4);
        const std::string key = "user:" + username + ":" + std::to_string(channel_index);
        const auto [it, inserted] =
            track_index_by_key.emplace(key, out_tracks->size());
        if (inserted) {
          TrackDefinition definition;
          definition.key = key;
          definition.display_name = BuildRemoteTrackName(username, channel_index, channel_name);
          out_tracks->push_back(std::move(definition));
        }
        auto& clips = out_tracks->at(it->second).clips;
        if (!clips.empty() && current_position_ms < clips.back().position_ms) {
          clips.push_back({guid, clips.back().position_ms});
        } else {
          clips.push_back({guid, current_position_ms});
        }
        break;
      }
      case 3:
        break;
      case 4:
        // Chat metadata is part of normal NJClient clipsort logs but does not
        // contribute audio or timing information to a stem export.
        if (parser.getnumtokens() < 2 || parser.getnumtokens() > 4) {
          std::fclose(logfile);
          return fail("clipsort.log line " + std::to_string(line_number) +
                      " has an invalid chat record.");
        }
        break;
      case 5:
      case 6: {
        if (parser.getnumtokens() != 7) {
          std::fclose(logfile);
          return fail("clipsort.log line " + std::to_string(line_number) +
                      " has an invalid session record.");
        }
        const std::string guid = parser.gettoken_str(1);
        const std::string username = parser.gettoken_str(2);
        const int channel_index = parser.gettoken_int(3);
        const std::string channel_name = parser.gettoken_str(4);
        const double position_ms = parser.gettoken_float(5) * 1000.0;
        const double length_ms = parser.gettoken_float(6) * 1000.0;
        const bool is_local = record_type == 6;
        const std::string key = is_local
            ? "local:" + std::to_string(channel_index)
            : "user:" + username + ":" + std::to_string(channel_index);
        const auto [it, inserted] =
            track_index_by_key.emplace(key, out_tracks->size());
        if (inserted) {
          TrackDefinition definition;
          definition.key = key;
          definition.display_name = is_local
              ? BuildLocalTrackName(channel_index)
              : BuildRemoteTrackName(username, channel_index, channel_name);
          definition.is_local = is_local;
          out_tracks->push_back(std::move(definition));
        }
        out_tracks->at(it->second).clips.push_back({guid, position_ms});
        if (out_duration_ms != nullptr)
          *out_duration_ms = std::max(*out_duration_ms, position_ms + length_ms);
        break;
      }
    }
  }

  if (std::ferror(logfile) != 0) {
    const int read_error = errno;
    std::fclose(logfile);
    return fail("Could not finish reading clipsort.log" +
                std::string(read_error != 0 ? ": " : ".") +
                (read_error != 0 ? std::string(std::strerror(read_error)) + "."
                                 : std::string()));
  }
  std::fclose(logfile);
  if (out_duration_ms != nullptr)
    *out_duration_ms = std::max(*out_duration_ms,
        current_position_ms + current_interval_length_ms);
  if (out_tracks->empty()) {
    return fail("No exportable track records were found in clipsort.log.");
  }
  return true;
}

std::string StemFileName(const std::string& display_name, int track_number,
                         const RemixStemExportOptions& options,
                         std::unordered_map<std::string, int>& filename_counts) {
  std::string base_name = SanitizeToken(display_name, "track");
  const int duplicate_index = ++filename_counts[base_name];
  if (duplicate_index > 1) {
    base_name += "_" + std::to_string(duplicate_index);
  }
  char numbered_name[64];
  std::snprintf(numbered_name, sizeof(numbered_name), "%02d_", track_number);
  std::string file_name = numbered_name;
  if (!options.filename_scope.empty()) {
    file_name += SanitizeToken(options.filename_scope, "stem") + "-";
  }
  if (!options.filename_timestamp.empty()) {
    file_name += SanitizeToken(options.filename_timestamp, "capture") + "-";
  }
  file_name += base_name + ".wav";
  return file_name;
}

// Automatic export and repair share a folder with live and completed WAVs.
// Reserve a private staging directory and leave sibling partials untouched.
struct StemStagingDirectory {
  fs::path path;

  bool Reserve(const fs::path& folder) {
    std::error_code error;
    for (int i = 1; i <= 1024; ++i) {
      const auto candidate = folder / (".mrninjam-export-" + std::to_string(i));
      if (fs::create_directory(candidate, error)) {
        path = candidate;
        return true;
      }
      if (error && error != std::errc::file_exists) return false;
    }
    return false;
  }

  ~StemStagingDirectory() {
    if (path.empty()) return;
    std::error_code ignored;
    fs::remove(path / "stem.tmp", ignored);
    fs::remove(path, ignored);
  }
};

// The destination may have appeared since discovery. Use an exclusive rename
// so removable recording volumes need not support hard links.
void PublishNewStem(const fs::path& source, const fs::path& target, std::error_code& error) {
#if defined(__APPLE__)
  if (renamex_np(source.c_str(), target.c_str(), RENAME_EXCL) == 0) return;
#elif defined(_WIN32)
  if (_wrename(source.c_str(), target.c_str()) == 0) return;
#elif defined(__linux__) && defined(SYS_renameat2)
  if (syscall(SYS_renameat2, AT_FDCWD, source.c_str(), AT_FDCWD, target.c_str(),
              RENAME_NOREPLACE) == 0) return;
#else
  fs::create_hard_link(source, target, error);
  return;
#endif
  error = std::error_code(errno, std::generic_category());
}

ExportSummary ExportTracksToDirectory(const fs::path& session_directory,
                                     const fs::path& output_directory,
                                     const RemixStemExportOptions& options,
                                     const ProgressCallback& report_progress) {
#if !MRNINJAM_HAS_REMIX_STEM_EXPORT
  (void)session_directory;
  (void)output_directory;
  (void)options;
  (void)report_progress;
  return {};
#else
  ExportSummary summary;
  std::vector<TrackDefinition> tracks;
  std::string track_load_failure;
  bool tracks_loaded = false;
  for (int attempt = 0; attempt < kExportRetryCount; ++attempt) {
    if (LoadTrackDefinitions(
            session_directory, &tracks, nullptr, &track_load_failure)) {
      tracks_loaded = true;
      break;
    }
    std::this_thread::sleep_for(kExportRetryDelay);
  }
  if (!tracks_loaded) {
    DebugLogf("remix-export",
              "Failed to load clipsort.log from %s reason=%s",
              session_directory.string().c_str(), track_load_failure.c_str());
    return summary;
  }

  std::vector<TrackDefinition> selected_tracks;
  for (const auto& track : tracks) {
    if ((track.is_local && options.include_local_tracks) ||
        (!track.is_local && options.include_remote_tracks)) {
      selected_tracks.push_back(track);
    }
  }
  if (selected_tracks.empty()) {
    return summary;
  }

  RemixStemExportProgress progress;
  progress.active = true;
  progress.output_directory = output_directory.string();
  progress.tracks_total = static_cast<int>(selected_tracks.size());
  for (const auto& track : selected_tracks) {
    progress.clips_total += static_cast<int>(track.clips.size());
  }
  progress.status_text = "Preparing WAV stem export...";
  report_progress(progress);

  std::error_code error;
  fs::create_directories(output_directory, error);
  if (error) {
    return summary;
  }

  StemStagingDirectory staging;
  const bool exclusive = options.use_output_directory_directly || options.recover_missing_only;
  if (exclusive && !staging.Reserve(output_directory)) return summary;

  std::unordered_map<std::string, int> filename_counts;
  int track_number = std::max(0, options.track_number_offset) + 1;
  for (const auto& track : selected_tracks) {
    progress.current_track_name = track.display_name;
    progress.status_text = "Exporting " + track.display_name;
    report_progress(progress);
    if (track.clips.empty()) {
      ++progress.tracks_completed;
      report_progress(progress);
      ++track_number;
      continue;
    }

    const auto file_name = StemFileName(track.display_name, track_number++, options,
                                        filename_counts);
    if (options.recover_missing_only && !options.recovery_filenames.empty() &&
        std::find(options.recovery_filenames.begin(), options.recovery_filenames.end(),
                  file_name) == options.recovery_filenames.end()) {
      ++progress.tracks_completed;
      continue;
    }
    fs::path output_path = output_directory / file_name;
    if (!options.rebuild_existing_filename.empty()) {
      if (file_name != options.rebuild_existing_filename) continue;
      const auto name = output_path.stem().string();
      output_path = output_directory / (name + "-rebuilt.wav");
      for (int index = 2; fs::exists(fs::symlink_status(output_path, error)); ++index)
        output_path = output_directory / (name + "-rebuilt-" + std::to_string(index) + ".wav");
    }
    if (options.recover_missing_only && fs::exists(fs::symlink_status(output_path, error))) {
      ++progress.tracks_completed;
      report_progress(progress);
      continue;
    }
    error.clear();
    const fs::path partial_output_path = exclusive
        ? staging.path / "stem.tmp" : fs::path(output_path.string() + ".partial");

    int sample_rate = options.recovery_sample_rate;
    int channels = 0;
    int64_t written_frames = 0;
    std::unique_ptr<StemWaveWriter> writer;
    bool track_wrote_audio = false;
    struct PreparedClip {
      fs::path path;
      int sample_rate = 0;
      int channels = 0;
    };
    std::vector<PreparedClip> prepared;
    prepared.reserve(track.clips.size());
    for (const auto& clip : track.clips) {
      PreparedClip input;
      input.path = options.recover_missing_only
          ? ResolveClipFile(session_directory, clip.guid)
          : ResolveClipFileWithRetry(session_directory, clip.guid);
      if (!input.path.empty() &&
          (options.recover_missing_only
               ? ProbeOggClip(input.path, &input.sample_rate, &input.channels)
               : WaitForReadyOggClip(input.path, &input.sample_rate, &input.channels))) {
        channels = std::max(channels, input.channels);
        if (sample_rate == 0) sample_rate = input.sample_rate;
      }
      prepared.push_back(std::move(input));
    }

    const auto record_gap = [&](double position_ms, const char* reason) {
      summary.partial = true;
      ++summary.skipped_clip_count;
      ++progress.skipped_clip_count;
      ++progress.clips_completed;
      progress.gaps.push_back({output_path.string(), position_ms, reason});
      report_progress(progress);
    };
    for (std::size_t index = 0; index < track.clips.size(); ++index) {
      const auto& clip = track.clips[index];
      const auto& input = prepared[index];
      if (input.path.empty() || !input.channels) {
        record_gap(clip.position_ms, input.path.empty() ? "Clip missing" : "Clip unreadable");
        continue;
      }
      if (!writer) {
        writer = std::make_unique<StemWaveWriter>(
            partial_output_path, options.bits_per_sample, channels, sample_rate);
        if (!writer->Status()) {
          record_gap(clip.position_ms, "Could not open output WAV");
          return summary;
        }
      }

      const int64_t target_start_frame =
          static_cast<int64_t>((clip.position_ms * static_cast<double>(sample_rate)) / 1000.0 + 0.5);
      if (target_start_frame > written_frames) {
        if (!WriteSilentFrames(
                *writer, channels, target_start_frame - written_frames)) {
          record_gap(clip.position_ms, "Could not write WAV silence");
          return summary;
        }
        written_frames = target_start_frame;
      }

      int clip_sample_rate = input.sample_rate;
      int clip_channels = input.channels;
      int64_t clip_frames = 0;
      if (!DecodeOggClipToWriter(input.path, writer.get(), &clip_sample_rate, &clip_channels,
                                 &clip_frames, sample_rate, channels)) {
        written_frames += clip_frames;
        record_gap(clip.position_ms, "Clip could not be decoded completely");
        continue;
      }
      written_frames += clip_frames;
      track_wrote_audio = true;
      ++progress.clips_completed;
      report_progress(progress);
    }

    const bool writer_finalized = !writer || writer->Finalize();
    writer.reset();
    if (!writer_finalized) {
      summary.partial = true;
      std::error_code remove_error;
      fs::remove(partial_output_path, remove_error);
      ++progress.tracks_completed;
      report_progress(progress);
      continue;
    }
    if (track_wrote_audio) {
      std::error_code promote_error;
      if (exclusive) {
        PublishNewStem(partial_output_path, output_path, promote_error);
        std::error_code cleanup_error;
        fs::remove(partial_output_path, cleanup_error);
      } else {
        fs::rename(partial_output_path, output_path, promote_error);
      }
      if (promote_error) {
        DebugLogf("remix-export",
                  "Failed to promote output partial=%s final=%s error=%s",
                  partial_output_path.string().c_str(),
                  output_path.string().c_str(),
                  promote_error.message().c_str());
        summary.partial = true;
        std::error_code remove_error;
        fs::remove(partial_output_path, remove_error);
      } else {
        summary.success = true;
        ++summary.written_track_count;
        if (options.recover_missing_only)
          progress.recovered_files.push_back(output_path.string());
      }
    } else {
      std::error_code remove_error;
      fs::remove(partial_output_path, remove_error);
    }
    ++progress.tracks_completed;
    report_progress(progress);
  }

  return summary;
#endif
}

}  // namespace

RemixSessionPreflight InspectRemixSession(const std::string& session_directory) {
  RemixSessionPreflight result;
  result.session_directory = session_directory;
  const fs::path session_path(session_directory);
  result.clipsort_log_path = (session_path / "clipsort.log").string();
  DebugLogf("remix-import", "Preflight start source=%s",
            session_directory.c_str());
  std::vector<TrackDefinition> tracks;
  double duration_ms = 0.0;
  std::string load_failure;
  if (session_directory.empty()) {
    result.validation_message = "No RAW NINJAM session folder was selected.";
    DebugLog("remix-import", "Preflight failed: no session folder selected");
    return result;
  }
  if (!LoadTrackDefinitions(
          session_path, &tracks, &duration_ms, &load_failure)) {
    result.validation_message = load_failure;
    DebugLogf("remix-import", "Preflight failed source=%s reason=%s",
              session_directory.c_str(), load_failure.c_str());
    return result;
  }

  result.track_count = static_cast<int>(tracks.size());
  result.estimated_duration_seconds = duration_ms / 1000.0;
  for (const auto& track : tracks) {
    if (track.is_local) {
      result.local_track_names.push_back(track.display_name);
    } else {
      result.remote_track_names.push_back(track.display_name);
    }
    result.clip_count += static_cast<int>(track.clips.size());
    for (const auto& clip : track.clips) {
      if (ResolveClipFile(session_path, clip.guid).empty()) {
        ++result.missing_clip_count;
      }
    }
  }
  result.valid = result.track_count > 0 && result.clip_count > 0;
  if (!result.valid) {
    result.validation_message = "No exportable tracks were found in clipsort.log.";
  } else if (result.missing_clip_count > 0) {
    result.validation_message =
        std::to_string(result.missing_clip_count) +
        " clip reference(s) have no audio file (often a silent interval); "
        "silence will be used and the RAW folder will be preserved.";
  } else {
    result.validation_message = "RAW NINJAM session is ready to export.";
  }
  DebugLogf("remix-import",
            "Preflight complete source=%s valid=%d tracks=%d clips=%d missing=%d",
            session_directory.c_str(), result.valid ? 1 : 0, result.track_count,
            result.clip_count, result.missing_clip_count);
  return result;
}

std::vector<std::string> FindMissingRemoteStems(
    const std::string& session_directory, const RemixStemExportOptions& options) {
  std::vector<std::string> missing;
  std::vector<TrackDefinition> tracks;
  if (!LoadTrackDefinitions(session_directory, &tracks, nullptr, nullptr)) return missing;
  int number = options.track_number_offset;
  std::unordered_map<std::string, int> names;
  for (const auto& track : tracks) {
    if (track.is_local) continue;
    ++number;
    if (track.clips.empty()) continue;
    const auto filename = StemFileName(track.display_name, number, options, names);
    if (!options.recovery_filenames.empty() &&
        std::find(options.recovery_filenames.begin(), options.recovery_filenames.end(),
                  filename) == options.recovery_filenames.end()) continue;
    std::error_code error;
    if (fs::exists(fs::symlink_status(fs::path(options.output_directory) / filename, error)))
      continue;
    if (std::any_of(track.clips.begin(), track.clips.end(), [&](const auto& clip) {
          return !ResolveClipFile(session_directory, clip.guid).empty();
        })) {
      missing.push_back(filename);
    }
  }
  return missing;
}

RemixStemExporter::~RemixStemExporter() {
  Wait();
}

bool RemixStemExporter::Start(const std::string& session_directory,
                              const bool preserve_session_directory) {
  RemixStemExportOptions options;
  options.preserve_session_directory = preserve_session_directory;
  options.bits_per_sample = 16;
  return Start(session_directory, options);
}

bool RemixStemExporter::Start(const std::string& session_directory,
                              const RemixStemExportOptions& requested_options) {
  Wait();
#if !MRNINJAM_HAS_REMIX_STEM_EXPORT
  (void)session_directory;
  (void)requested_options;
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    output_directory_.clear();
    status_text_ = "WAV stems unavailable: vorbisfile support missing.";
  }
  return false;
#else
  const RemixSessionPreflight preflight = InspectRemixSession(session_directory);
  if (!preflight.valid) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    output_directory_.clear();
    status_text_ = "WAV stems unavailable: " + preflight.validation_message;
    progress_ = {};
    progress_.status_text = status_text_;
    return false;
  }
  RemixStemExportOptions options = requested_options;
  if (options.bits_per_sample != 16 && options.bits_per_sample != 24 &&
      options.bits_per_sample != 32) {
    options.bits_per_sample = 32;
  }
  if (!options.include_local_tracks && !options.include_remote_tracks) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    output_directory_.clear();
    status_text_ = "WAV stems unavailable: select local or remote tracks.";
    progress_ = {};
    progress_.status_text = status_text_;
    return false;
  }

  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    output_directory_.clear();
    status_text_ = "Exporting WAV stems...";
    progress_ = {};
    progress_.active = true;
    progress_.status_text = status_text_;
  }
  active_.store(true, std::memory_order_release);
  worker_thread_ =
      std::thread(&RemixStemExporter::WorkerThreadLoop, this, session_directory, options);
  return true;
#endif
}

void RemixStemExporter::Wait() {
  if (worker_thread_.joinable()) {
    worker_thread_.join();
  }
}

bool RemixStemExporter::IsActive() const {
  return active_.load(std::memory_order_acquire);
}

std::string RemixStemExporter::GetStatusText() const {
  std::lock_guard<std::mutex> lock(state_mutex_);
  return status_text_;
}

std::string RemixStemExporter::GetOutputDirectory() const {
  std::lock_guard<std::mutex> lock(state_mutex_);
  return output_directory_;
}

RemixStemExportProgress RemixStemExporter::GetProgress() const {
  std::lock_guard<std::mutex> lock(state_mutex_);
  RemixStemExportProgress progress = progress_;
  progress.active = active_.load(std::memory_order_acquire);
  return progress;
}

void RemixStemExporter::SetProgressNotification(
    ProgressNotification notification) {
  std::lock_guard<std::mutex> lock(state_mutex_);
  progress_notification_ = std::move(notification);
}

void RemixStemExporter::NotifyProgress(const bool force) {
  ProgressNotification notification;
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    notification = progress_notification_;
  }
  if (notification) {
    notification(force);
  }
}

void RemixStemExporter::UpdateProgress(const RemixStemExportProgress& progress) {
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    progress_ = progress;
    status_text_ = progress.status_text;
    if (!progress.output_directory.empty()) {
      output_directory_ = progress.output_directory;
    }
  }
  NotifyProgress(false);
}

void RemixStemExporter::WorkerThreadLoop(const std::string session_directory,
                                         const RemixStemExportOptions options) {
  const fs::path session_path(session_directory);
  const fs::path requested_output = options.use_output_directory_directly
      ? fs::path(options.output_directory)
      : options.output_directory.empty()
          ? (options.preserve_session_directory
                 ? (session_path / "wav-stems")
                 : (session_path.parent_path() /
                    BuildWavStemDirectoryName(session_path)))
          : (fs::path(options.output_directory) /
             BuildWavStemDirectoryName(session_path));
  fs::path output_directory = requested_output;
  if (!options.use_output_directory_directly) {
    for (int suffix = 2; fs::exists(output_directory); ++suffix) {
      output_directory =
          requested_output.parent_path() /
          (requested_output.filename().string() + "-" + std::to_string(suffix));
    }
  }
  const auto started_at = std::chrono::steady_clock::now();
  auto report_progress = [&](RemixStemExportProgress progress) {
    progress.elapsed_milliseconds =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - started_at).count();
    UpdateProgress(progress);
  };

  ExportSummary summary;
  {
    std::lock_guard<std::mutex> lock(ExportMutex());
    DebugLogf("remix-export",
              "Start source=%s output=%s preserve=%d",
              session_path.string().c_str(),
              output_directory.string().c_str(),
              options.preserve_session_directory ? 1 : 0);
    summary = ExportTracksToDirectory(
        session_path, output_directory, options, report_progress);
  }

  if (summary.success && !options.recover_missing_only) {
    const auto progress = GetProgress();
    if (!progress.gaps.empty()) {
      std::ofstream report(output_directory / "Stem gaps.txt", std::ios::app);
      for (const auto& gap : progress.gaps)
        report << fs::path(gap.output_path).filename().string() << "  "
               << DescribeStemGap(gap) << '\n';
    }
  }

  if (!summary.success) {
    DebugLogf("remix-export",
              "Failed source=%s output=%s",
              session_path.string().c_str(),
              output_directory.string().c_str());
    std::error_code cleanup_error;
    if (!options.use_output_directory_directly) {
      fs::remove_all(output_directory, cleanup_error);
    }
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      output_directory_.clear();
      status_text_ = "WAV stem export failed.";
      progress_.active = false;
      progress_.succeeded = false;
      progress_.status_text = status_text_;
      progress_.elapsed_milliseconds =
          std::chrono::duration_cast<std::chrono::milliseconds>(
              std::chrono::steady_clock::now() - started_at).count();
      active_.store(false, std::memory_order_release);
    }
    NotifyProgress(true);
    return;
  }

  // A partial conversion is useful, but it is not permission to discard the
  // only copy of clips that could not be converted. Raw session material is
  // removed only after every requested stem succeeds.
  if (!options.preserve_session_directory && !summary.partial) {
    std::error_code error;
    fs::remove_all(session_path, error);
    if (error) {
      DebugLogf("remix-export",
                "Raw source cleanup failed source=%s error=%s",
                session_path.string().c_str(),
                error.message().c_str());
    }
  } else if (summary.partial) {
    DebugLogf("remix-export",
              "Raw source preserved after partial export source=%s",
              session_path.string().c_str());
  }

  DebugLogf("remix-export",
            "Complete source=%s output=%s tracks=%d skipped=%d partial=%d",
            session_path.string().c_str(),
            output_directory.string().c_str(),
            summary.written_track_count,
            summary.skipped_clip_count,
            summary.partial ? 1 : 0);
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    output_directory_ = output_directory.string();
    status_text_ = summary.partial ? "Saved WAV stems (some clips skipped)"
                                   : "Saved WAV stems";
    progress_.active = false;
    progress_.succeeded = true;
    progress_.partial = summary.partial;
    progress_.skipped_clip_count = summary.skipped_clip_count;
    progress_.status_text = status_text_;
    progress_.output_directory = output_directory_;
    progress_.elapsed_milliseconds =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - started_at).count();
  }
  active_.store(false, std::memory_order_release);
  NotifyProgress(true);
}

}  // namespace mrninjam::core
