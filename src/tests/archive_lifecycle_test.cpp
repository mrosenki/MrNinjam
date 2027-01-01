#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <map>
#include <stdexcept>
#include <string>
#if defined(_WIN32)
#include "mrninjam/platform/windows_upstream_compat.h"
#endif
// As in session_punch_test, exercise the pinned implementation's private
// codec types directly. No socket, host, installed plugin or user audio.
#include <ninjam/njclient.cpp>

namespace {
namespace fs = std::filesystem;
using Files = std::map<fs::path, std::pair<std::string, fs::file_time_type>>;

void Check(bool ok, const char* what) {
  if (!ok) throw std::runtime_error(what);
}

Files Snapshot(const fs::path& root) {
  Files files;
  for (const auto& entry : fs::recursive_directory_iterator(root)) {
    if (!entry.is_regular_file()) continue;
    std::ifstream input(entry.path(), std::ios::binary);
    Check(input.good(), "unreadable capture");
    files[entry.path()] = {std::string(std::istreambuf_iterator<char>(input), {}),
                           entry.last_write_time()};
  }
  return files;
}

struct Probe : NJClient {
  explicit Probe(int flags) : mode(flags) {
    m_netcon = new Net_Connection;
    m_srate = 48000;
    SetLocalChannelInfo(0, "Test", true, 0, true, 128, true, true, true, 0, true, flags);
  }

  void Begin(const fs::path& root) {
    Check(fs::create_directory(root), "take exists");
    auto path = root.string();
    auto log = (root / "clipsort.log").string();
    SetWorkDir(path.data());
    SetLogFile(log.data());
    Check(m_logFile != nullptr, "log open");
    archiveIncomplete = false;
    config_savelocalaudio = 2;
    archiveAdmission.store(++archiveTake);
  }

  bool Stop() {
    archiveAdmission.store(0);
    if (m_netcon) RunEncoder(nullptr);
    config_savelocalaudio = 0;
    CloseArchiveWriters();
    SetLogFile(nullptr);
    SetWorkDir(nullptr);
    return !archiveIncomplete;
  }

  void Queue(double position, bool begin, bool end) {
    auto& queue = m_locchannels.Get(0)->m_bq;
    if (begin && mode == 4) queue.AddBlock(0, position, nullptr, -1);
    float samples[12000];
    const double hz = archiveAdmission.load() ? 440.0 : 880.0;
    for (int i = 0; i < 12000; ++i)
      samples[i] = static_cast<float>(0.3 * std::sin(i * hz * 6.28318530718 / 48000));
    queue.AddBlock(1, 0, samples, 12000, nullptr, archiveAdmission.load());
    if (end) queue.AddBlock(0, 0, nullptr, 0);
  }

  void CheckMarker(const fs::path& take, const Files& saved, bool indexed) {
    for (const auto& [path, data] : saved) {
      if (path.extension() == ".wav") Check(data.first.size() == 44+3*12000, "WAV length");
      else if (path.extension() != ".log") {
        const std::string bos("\x01vorbis", 7);
        Check(data.first.find(bos) != std::string::npos &&
              data.first.find(bos) == data.first.rfind(bos), "chained OGG");
        std::unique_ptr<I_NJDecoder> decoder(CreateNJDecoder());
        const int size = static_cast<int>(data.first.size());
        std::memcpy(decoder->DecodeGetSrcBuffer(size), data.first.data(), size);
        decoder->DecodeWrote(size);
        Check(decoder->Available() >= 11900 && decoder->Available() <= 12100, "decoded length");
        double inside = 0, outside = 0;
        for (int i = 0; i < decoder->Available(); ++i) {
          const double phase = i * 440.0 * 6.28318530718 / 48000;
          inside += decoder->Get()[i] * std::sin(phase);
          outside += decoder->Get()[i] * std::sin(phase * 2);
        }
        Check(inside > 1200 && std::abs(outside) < 15, "wrong recorded marker");
        Check((saved.at(take / "clipsort.log").first.find(path.stem().string()) !=
              std::string::npos) == indexed, "wrong archive placement");
      }
    }
  }

  void Local(const fs::path& root) {
    const auto take = root / "first";
    Begin(take);
    Queue(0, true, true);
    Check(Stop() && Stop(), "queued complete clip or repeated Stop failed");
    const auto saved = Snapshot(take);
    Check(saved.size() == 3, "expected log, optional WAV and OGG");
    CheckMarker(take, saved, true);
    for (int i = 1; i <= 40; ++i) {
      Queue(i, true, true);
      RunEncoder(nullptr);
    }
    Check(saved == Snapshot(take), "post-stop transmission changed saved media");
    Queue(42, true, true);  // Unrecorded block stalled across the next Start.
    const auto partial = root / "partial";
    Begin(partial);
    Queue(43, true, false);
    RunEncoder(nullptr);
    Check(Stop(), "independent Stop failed");
    const auto frozen = Snapshot(partial);
    Check(frozen.size() == 3, "old queued audio entered new take");
    CheckMarker(partial, frozen, true);
    // Keep sending an excluded 880 Hz marker in the same network stream.
    Queue(43, false, false);
    Begin(root / "next");
    Queue(43, false, true);
    Check(Stop() == (mode == 4), "joined interval must not be shifted to frame zero");
    const auto restarted = Snapshot(root / "next");
    Check(restarted.size() == 3, "missing joined tail");
    CheckMarker(root / "next", restarted, mode == 4);
    if (mode == 4)
      Check(restarted.at(root / "next" / "clipsort.log").first.find(
          "43.5000000000 0.2500000000") != std::string::npos, "wrong source offset");
    Begin(root / "following");
    Queue(44, true, true);
    Check(Stop(), "subsequent full take failed");
    CheckMarker(root / "following", Snapshot(root / "following"), true);
    Check(frozen == Snapshot(partial) && saved == Snapshot(take), "old take mutated");
  }

  void StereoStop(const fs::path& root) {
    Begin(root);
    config_savelocalaudio = 1;
    auto* lane = m_locchannels.Get(0);
    lane->src_channel = 1024;
    auto& queue = lane->m_bq;
    if (mode == 4) queue.AddBlock(0, 6.0, nullptr, -1);
    float left[512], right[512];
    unsigned seed = 77;
    for (int block = 0; block < 160; ++block) {
      for (int i = 0; i < 512; ++i) {
        seed = seed * 1664525u + 1013904223u;
        left[i] = static_cast<float>(seed >> 16) / 131072.0f - 0.25f;
        right[i] = -left[i];
      }
      queue.AddBlock(2, 0, left, 512, right, archiveAdmission.load());
      RunEncoder(nullptr);
    }
    Check(Snapshot(root).size() == 2 && lane->m_enc_header_needsend == nullptr,
          "fixture never streamed before Stop");
    Check(Stop(), "could not finish a streamed prefix");
    const auto frozen = Snapshot(root);
    for (const auto& [path, data] : frozen) {
      if (path.extension() == ".log") continue;
      const auto& ogg = data.first;
      const auto last = ogg.rfind("OggS");
      Check(last != std::string::npos && (ogg.at(last + 5) & 4), "missing EOS");
      std::unique_ptr<I_NJDecoder> decoder(CreateNJDecoder());
      const int n = static_cast<int>(ogg.size());
      std::memcpy(decoder->DecodeGetSrcBuffer(n), ogg.data(), n);
      decoder->DecodeWrote(n);
      Check(decoder->GetNumChannels() == 2 && decoder->Available() == 160 * 512 * 2,
            "streamed stereo duration");
    }
    queue.AddBlock(2, 0, left, 512, right, 0);
    queue.AddBlock(0, 0, nullptr, 0);
    RunEncoder(nullptr);
    Check(Snapshot(root) == frozen, "network end mutated archived prefix");
  }

  void Retire(const fs::path& root, int transition) {
    Begin(root);
    Queue(0, true, false);
    RunEncoder(nullptr);
    if (transition == 0) DeleteLocalChannel(0);
    if (transition == 1)
      SetLocalChannelInfo(0, "Test", true, 0, true, 128, true, true, true, 0, true, mode ^ 2);
    if (transition == 2) Disconnect();
    FlushLogFile();
    auto files = Snapshot(root);
    Check(Stop() && files.size() == 3, "retired clip did not finish");
    CheckMarker(root, files, true);
    auto closed = Snapshot(root);
    // On Windows the open log's timestamp can settle only at fclose.
    // Compare log bytes and keep both timestamp and byte checks for media.
    const auto log = root / "clipsort.log";
    Check(files.at(log).first == closed.at(log).first, "retired log changed");
    files.erase(log);
    closed.erase(log);
    Check(closed == files, "retired writer still active");
  }

  void Failure(const fs::path& root) {
    Begin(root);
    config_savelocalaudio = 1;
    for (const auto& entry : fs::directory_iterator(root))
      if (entry.is_directory()) fs::remove(entry.path());
    Queue(0, true, true);
    Check(!Stop(), "failed RAW open reported success");
    Check(Snapshot(root).size() == 1, "unexpected media after failed open");
  }

  void Incoming(const fs::path& root) {
    auto cache = (root / "playback.ogg").string();
    SessionClipUser = cache.data();
    OpenSessionClip = [](void* path, const unsigned char*) {
      return ::fopenUTF8(static_cast<char*>(path), "wb");
    };
    Begin(root / "received");
    auto* download = new RemoteDownload;
    m_downloads.Add(download);
    download->guid[0] = 9;
    download->Open(this, NJ_ENCODER_FMT_TYPE, mode == 4, true);
    download->Write("before", 6);
    archiveAdmission.store(0);
    download->Write("after", 5);  // Network pump before finalisation.
    Check(!Stop(), "incomplete transfer reported success");
    const auto frozen = Snapshot(root / "received");
    Check(frozen.size() == 2, "remote archive missing");
    for (const auto& [path, data] : frozen)
      if (path.extension() != ".log") Check(data.first == "before", "late remote data");
    Begin(root / "restarted");
    download->Write("later", 5);
    download->Close();
    Check(!Stop(), "unrepresentable incoming tail reported success");
    Check(frozen == Snapshot(root / "received"), "old download changed closed archive");
    Check(Snapshot(root / "restarted").size() == 1, "late download migrated");
    if (mode == 4)
      Check(Snapshot(root).at(cache).first == "beforeafterlater", "cache interrupted");
    else
      Check(!fs::exists(cache), "unexpected Session cache");
    Check(pendingRemoteLogs.empty(), "descriptor owner survived Stop");
    for (int i = 1; i <= 40; ++i) {
      RemoteDownload next;
      next.guid[0] = static_cast<unsigned char>(i);
      next.Open(this, NJ_ENCODER_FMT_TYPE, mode == 4, true);
      Check(!next.Archiving(), "unarmed download acquired permanent handle");
      next.Write("off", 3);
    }
    Check(frozen == Snapshot(root / "received"), "later downloads changed old take");
    SessionClipUser = nullptr;
    OpenSessionClip = nullptr;
  }
  void Echo(const fs::path& root) {
    Begin(root);
    Queue(0, true, false);
    RunEncoder(nullptr);
    auto* local = m_locchannels.Get(0);
    RemoteDownload echo;
    std::memcpy(echo.guid, local->m_curwritefile.guid, 16);
    char wire[64];
    guidtostr(echo.guid, wire);
    echo.Open(this, NJ_ENCODER_FMT_TYPE, true, true, "peer", 1);
    const auto incoming = pendingRemoteLogs.at(wire).archiveId;
    Check(incoming != wire, "echo reused local destination");
    for (const auto& [path, data] : Snapshot(root.parent_path() / "first"))
      if (path.extension() != ".wav" && path.extension() != ".log")
        echo.Write(data.first.data(), static_cast<int>(data.first.size()));
    echo.CloseArchive(true);
    ArchiveSessionDescriptor(wire, "peer", 1, "track", 9, 0.25);
    Check(Stop(), "echo failed");
    const auto saved = Snapshot(root);
    Check(saved.size() == 4, "missing echo or local file");
    CheckMarker(root, saved, true);
    const auto log = saved.at(root / "clipsort.log").first;
    Check(log.find("sessionlog " + incoming) != std::string::npos &&
          log.find(std::string("localsessionlog ") + wire) != std::string::npos,
          "misplaced echo or local file");
  }

  void Placement(const fs::path& root, bool descriptor_first, bool interrupt) {
    Begin(root);
    auto* download = new RemoteDownload;
    m_downloads.Add(download);
    download->guid[0] = 9;
    char id[64];
    guidtostr(download->guid, id);
    download->Open(this, NJ_ENCODER_FMT_TYPE, true, true, "peer", 1);
    auto place = [&] { ArchiveSessionDescriptor(id, "peer", 1, "track", 4, 0.25); };
    ArchiveSessionDescriptor(id, "wrong", 1, "track", 2, 1);
    ArchiveSessionDescriptor(id, "peer", 2, "track", 2, 1);
    // A truncated line must neither publish nor consume the real placement.
    const std::string oversized = "name\n" + std::string(4096, 'x');
    ArchiveSessionDescriptor(id, "peer", 1, oversized.c_str(), 2, 1);
    Check(pendingRemoteLogs.at(id).descriptor.empty(), "truncated descriptor queued");
    if (descriptor_first) place();
    const auto original = Snapshot(root.parent_path() / "first");
    for (const auto& [path, data] : original)
      if (path.extension() != ".wav" && path.extension() != ".log")
        download->Write(data.first.data(), static_cast<int>(data.first.size()));
    FlushLogFile();
    Check(Snapshot(root).at(root / "clipsort.log").first.empty(), "premature log");
    // Also cover a complete source whose descriptor only arrives next take.
    if (!interrupt || !descriptor_first) download->CloseArchive(true);
    if (!interrupt) {
      if (!descriptor_first) place();
      place();
    }
    Check(Stop() == !interrupt, "incorrect descriptor status");
    const auto saved = Snapshot(root);
    const auto log = saved.at(root / "clipsort.log").first;
    Check(interrupt ? log.find(id) == std::string::npos :
          (log.find("4.0000000000 0.2500000000") != std::string::npos &&
           log.find(id) == log.rfind(id)), "wrong placement or duplicate");
    Begin(root.string() + "-restart");
    place();
    Check(Stop() && saved == Snapshot(root), "late metadata changed a retired take");
    Check(Snapshot(root.string() + "-restart").begin()->second.first.find(id) ==
          std::string::npos, "late descriptor crossed takes");
  }
  int mode;
};
}  // namespace

int main() {
  try {
    const auto root = fs::temp_directory_path() / ("mrninjam-archive-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Check(fs::create_directory(root), "test root exists");
    for (int mode : {0, 2, 4}) {
      const auto dir = root / std::to_string(mode);
      fs::create_directory(dir);
      Probe(mode).Local(dir);
      Probe(mode).StereoStop(dir / "stereo");
      Probe(mode).Incoming(dir);
      if (mode == 4) {
        Probe(mode).Echo(dir / "echo");
        Probe(mode).Placement(dir / "early", true, false);
        Probe(mode).Placement(dir / "late", false, false);
        Probe(mode).Placement(dir / "interrupted", true, true);
        Probe(mode).Placement(dir / "missing", false, true);
      }
      for (int transition = 0; transition < 3; ++transition)
        Probe(mode).Retire(dir / ("retire" + std::to_string(transition)), transition);
      Probe(mode).Failure(dir / "failed");
    }

    fs::remove_all(root);
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
