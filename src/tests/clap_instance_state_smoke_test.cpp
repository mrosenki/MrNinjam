#include "mrninjam/core/connection_config.h"
#include "mrninjam/core/plugin_state.h"
#include "mrninjam/format/clap/plugin_config.h"
#include "mrninjam/format/clap/plugin_entry.h"

#include <clap/ext/state.h>
#include <clap/ext/audio-ports.h>
#include <clap/ext/audio-ports-activation.h>
#include "mrninjam/ui/daw_buses.h"
#include <clap/factory/plugin-factory.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>

namespace {

bool SetEnvironment(const char* name, const char* value) {
#if defined(_WIN32)
  return _putenv_s(name, value == nullptr ? "" : value) == 0;
#else
  return value == nullptr ? unsetenv(name) == 0 : setenv(name, value, 1) == 0;
#endif
}

class ScopedConfigPath final {
 public:
  ScopedConfigPath() {
    const char* previous = std::getenv(kName);
    if (previous != nullptr) {
      previous_present_ = true;
      previous_value_ = previous;
    }
    const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
    path_ = std::filesystem::temp_directory_path() /
            ("mrninjam-instance-state-" + std::to_string(unique)) /
            "settings.cfg";
    if (!SetEnvironment(kName, path_.string().c_str())) return;
    mrninjam::core::ConnectionSettings settings;
    settings.host = "shared.example.test:2049";
    settings.user = "shared-user";
    ready_ = mrninjam::core::SaveConnectionSettings(settings);
  }

  ~ScopedConfigPath() {
    SetEnvironment(kName, previous_present_ ? previous_value_.c_str() : nullptr);
    std::error_code error;
    std::filesystem::remove_all(path_.parent_path(), error);
  }

  bool ready() const { return ready_; }

 private:
  static constexpr const char* kName = "MRNINJAM_CONNECTION_CONFIG_PATH";
  bool previous_present_ = false;
  bool ready_ = false;
  std::string previous_value_;
  std::filesystem::path path_;
};

struct ReadContext {
  std::string_view data;
  std::size_t offset = 0;
};

int64_t CLAP_ABI ReadState(const clap_istream_t* stream, void* buffer,
                           const uint64_t size) {
  if (stream == nullptr || stream->ctx == nullptr || buffer == nullptr) {
    return -1;
  }
  auto* context = static_cast<ReadContext*>(stream->ctx);
  const std::size_t remaining = context->data.size() - context->offset;
  const std::size_t count =
      std::min(remaining, static_cast<std::size_t>(size));
  if (count == 0U) {
    return 0;
  }
  std::memcpy(buffer, context->data.data() + context->offset, count);
  context->offset += count;
  return static_cast<int64_t>(count);
}

int64_t CLAP_ABI WriteState(const clap_ostream_t* stream, const void* buffer,
                            const uint64_t size) {
  if (stream == nullptr || stream->ctx == nullptr || buffer == nullptr) {
    return -1;
  }
  auto* output = static_cast<std::string*>(stream->ctx);
  output->append(static_cast<const char*>(buffer), static_cast<std::size_t>(size));
  return static_cast<int64_t>(size);
}

int restarts = 0, rescans = 0;
void CLAP_ABI Restart(const clap_host_t*) { ++restarts; }
bool CLAP_ABI Supports(const clap_host_t*, uint32_t flag) {
  return flag == CLAP_AUDIO_PORTS_RESCAN_LIST;
}
void CLAP_ABI Rescan(const clap_host_t*, uint32_t flag) {
  if (flag == CLAP_AUDIO_PORTS_RESCAN_LIST) ++rescans;
}
const void* CLAP_ABI HostGetExtension(const clap_host_t*, const char* id) {
  static const clap_host_audio_ports_t ports{Supports, Rescan};
  return std::strcmp(id, CLAP_EXT_AUDIO_PORTS) == 0 ? &ports : nullptr;
}

void CLAP_ABI HostRequest(const clap_host_t*) {}

bool LoadState(const clap_plugin_t* plugin, const std::string& blob) {
  const auto* state = static_cast<const clap_plugin_state_t*>(
      plugin->get_extension(plugin, CLAP_EXT_STATE));
  ReadContext context{blob};
  const clap_istream_t stream{&context, ReadState};
  return state != nullptr && state->load(plugin, &stream);
}

bool SaveState(const clap_plugin_t* plugin, std::string* blob) {
  const auto* state = static_cast<const clap_plugin_state_t*>(
      plugin->get_extension(plugin, CLAP_EXT_STATE));
  const clap_ostream_t stream{blob, WriteState};
  return state != nullptr && blob != nullptr && state->save(plugin, &stream);
}

mrninjam::core::PersistedPluginState MakeState(
    std::string host, std::string user, std::string recordings_path) {
  mrninjam::core::PersistedPluginState state;
  state.has_instance_connection_settings = true;
  state.connection_host = std::move(host);
  state.connection_user = std::move(user);
  state.playback_profile = std::string(32, recordings_path.find("reaper") != std::string::npos ? 'a' : 'b');
  state.recordings_path = std::move(recordings_path);
  return state;
}

bool MatchesInstance(const std::string& blob, const std::string_view host,
                     const std::string_view user,
                     const std::string_view recordings_path,
                     const std::string_view rack_layout) {
  mrninjam::core::PersistedPluginState state;
  return mrninjam::core::PluginStateCodec::Deserialize(blob, &state) &&
         state.has_instance_connection_settings && state.connection_host == host &&
         state.playback_profile == std::string(recordings_path.empty() ? 0 : 32, recordings_path.find("reaper") != std::string_view::npos ? 'a' : 'b') &&
         state.connection_user == user && state.recordings_path == recordings_path &&
         state.rack_layout == rack_layout && !state.connect_requested;
}

bool CheckBuses(const clap_plugin_t* plugin) {
  const auto* ports = static_cast<const clap_plugin_audio_ports_t*>(
      plugin->get_extension(plugin, CLAP_EXT_AUDIO_PORTS));
  const auto* activation = static_cast<const clap_plugin_audio_ports_activation_t*>(
      plugin->get_extension(plugin, CLAP_EXT_AUDIO_PORTS_ACTIVATION));
  if (!ports || !activation || !activation->can_activate_while_processing(plugin) ||
      activation->set_active(plugin, true, 8, true, 32) ||
      activation->set_active(plugin, false, 0, true, 64)) return false;
  const mrninjam::ui::BusStatus partial{0x0200}, sparse{0xff81};
  if (partial.complete() || partial.channels() != 16 || !partial.inactive(1) ||
      partial.known(0) || sparse.channels() != 4 || sparse.inactive(7) ||
      sparse.outputSuffix(8+11).empty() || !sparse.outputSuffix(8+15).empty()) return false;
  for (bool input : {false, true}) {
    if (ports->count(plugin, input) != 8) return false;
    clap_audio_port_info_t info{};
    for (uint32_t index = 0; index < 8; ++index) {
      if (!ports->get(plugin, index, input, &info) || info.channel_count != 2 ||
          !info.port_type || std::strcmp(info.port_type, CLAP_PORT_STEREO) != 0 ||
          bool(info.flags & CLAP_AUDIO_PORT_IS_MAIN) != (index == 0)) return false;
    }
  }
  if (!plugin->activate(plugin, 48000, 1, 64)) return false;
  mrninjam::core::PersistedPluginState layout;
  layout.active_daw_input_channel_count = 8;
  layout.active_daw_output_channel_count = 12;
  layout.monitor_mix = 1;
  layout.metronome_enabled = false;
  auto& stereo = layout.local_input_routes[0];
  stereo.source_pair_index = 1;
  stereo.source_channel_index = 2;
  stereo.output_pair_index = 1;
  auto& mono = layout.local_input_routes[1];
  mono.enabled = true;
  mono.source_pair_index = 3;
  mono.source_channel_index = 7;
  mono.source_channel_count = 1;
  mono.output_pair_index = 8 + 11;  // mono output 12
  if (!LoadState(plugin, mrninjam::core::PluginStateCodec::Serialize(layout)) ||
      restarts || rescans || ports->count(plugin, true) != 8 ||
      ports->count(plugin, false) != 8) return false;
  std::array<std::array<float, 64>, 20> audio{};
  float* pointers[20]{};
  clap_audio_buffer_t buses[10]{};
  for (std::size_t i = 0; i < audio.size(); ++i) {
    pointers[i] = audio[i].data();
    buses[i / 2].channel_count = 2;
    buses[i / 2].data32 = pointers + 2 * (i / 2);
  }
  buses[2].data32 = nullptr;
  audio[2].fill(0.125f);
  audio[3].fill(-0.25f);
  audio[7].fill(0.5f);
  clap_process_t block{};
  block.frames_count = 64;
  block.audio_inputs_count = 4;
  block.audio_outputs_count = 6;
  block.audio_inputs = buses;
  block.audio_outputs = buses + 4;
  bool ok = plugin->start_processing(plugin);
  if (ok) {
    ok = plugin->process(plugin, &block) == CLAP_PROCESS_CONTINUE &&
        audio[10] == audio[2] && audio[11] == audio[3] && audio[19] == audio[7] &&
        audio[18] == audio[0];
    // Disable the sidechain and main output. The later mono assignment
    // must keep working and the old sidechain return must become silent.
    ok = ok && activation->set_active(plugin, true, 1, false, 32);
    buses[4].data32 = nullptr;
    audio[19].fill(0);
    ok = ok && plugin->process(plugin, &block) == CLAP_PROCESS_CONTINUE &&
        audio[10] == audio[0] && audio[11] == audio[0] && audio[19] == audio[7];
    ok = ok && activation->set_active(plugin, false, 5, false, 32) &&
        activation->set_active(plugin, true, 1, true, 32) &&
        plugin->process(plugin, &block) == CLAP_PROCESS_CONTINUE &&
        audio[10] == audio[2] && audio[19] == audio[0] &&
        activation->set_active(plugin, false, 5, true, 32) &&
        plugin->process(plugin, &block) == CLAP_PROCESS_CONTINUE && audio[19] == audio[7];
    plugin->stop_processing(plugin);
  }
  plugin->deactivate(plugin);
  return ok;
}

}  // namespace

int main() {
  ScopedConfigPath config_path;
  if (!config_path.ready()) {
    return 1;
  }
  clap_host_t host{};
  host.clap_version = CLAP_VERSION;
  host.name = "Instance state test host";
  host.vendor = "MrNinjam";
  host.url = "https://github.com/mrosenki/MrNinjam";
  host.version = "1";
  host.get_extension = HostGetExtension;
  host.request_restart = Restart;
  host.request_process = HostRequest;
  host.request_callback = HostRequest;

  if (!MrNinjamEntryInit("instance-state-test")) {
    std::cerr << "Failed to initialise CLAP entry\n";
    return 1;
  }
  const auto* factory = static_cast<const clap_plugin_factory_t*>(
      MrNinjamEntryGetFactory(CLAP_PLUGIN_FACTORY_ID));
  if (factory == nullptr) {
    MrNinjamEntryDeinit();
    return 1;
  }

  const clap_plugin_t* first = factory->create_plugin(
      factory, &host, mrninjam::format::clap::kPluginId);
  const clap_plugin_t* second = factory->create_plugin(
      factory, &host, mrninjam::format::clap::kPluginId);
  if (first == nullptr || second == nullptr || !first->init(first) ||
      !second->init(second)) {
    if (first != nullptr) first->destroy(first);
    if (second != nullptr) second->destroy(second);
    MrNinjamEntryDeinit();
    return 1;
  }

  if (!CheckBuses(first)) {
    std::cerr << "Stereo bus routing failed restart=" << restarts << " rescan=" << rescans << '\n';
    return 1;
  }
  auto first_state = MakeState("first.example.test:2049", "first-user",
                               "/recordings/reaper-instance");
  auto second_state = MakeState("second.example.test:2050", "second-user",
                                "/recordings/bitwig-instance");
  first_state.rack_layout = "rack_zoom_percent=60\n";
  second_state.rack_layout = "rack_zoom_percent=125\n";
  first_state.connect_requested = true;
  second_state.connect_requested = true;
  const std::string first_input =
      mrninjam::core::PluginStateCodec::Serialize(first_state);
  const std::string second_input =
      mrninjam::core::PluginStateCodec::Serialize(second_state);

  std::string first_output;
  std::string second_output;
  std::string fresh_output;
  const bool fresh_isolated = SaveState(second, &fresh_output) &&
      MatchesInstance(fresh_output, "", "anonymous", "", "");
  const bool ok = fresh_isolated && LoadState(first, first_input) && LoadState(second, second_input) &&
                  SaveState(first, &first_output) && SaveState(second, &second_output) &&
                  MatchesInstance(first_output, "first.example.test:2049", "first-user",
                                  "/recordings/reaper-instance", first_state.rack_layout) &&
                  MatchesInstance(second_output, "second.example.test:2050", "second-user",
                                  "/recordings/bitwig-instance", second_state.rack_layout) &&
                  first_output.find("pass=") == std::string::npos &&
                  second_output.find("pass=") == std::string::npos;

  first->destroy(first);
  second->destroy(second);
  MrNinjamEntryDeinit();
  if (!ok) {
    std::cerr << "CLAP instances did not retain independent non-secret state\n";
    return 1;
  }
  std::cout << "CLAP instance state isolation passed\n";
  return 0;
}
