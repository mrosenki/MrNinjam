# Architecture

## Product formats

MrNinjam has one CLAP-native implementation. The `mrninjam_clap_impl`
target contains the shared plugin entry implementation and links the common
core, NINJAM bridge, and editor shell. The CLAP product exposes that
implementation directly; clap-wrapper adapts the same implementation into the
VST3 product.

VST3 is therefore a supported distribution of the same plugin rather than a
separate audio engine or UI implementation.

The permanent host identity established in `0.2.1` is:

| Surface | Value |
| --- | --- |
| Product and package name | `MrNinjam` |
| Bundle filenames | `MrNinjam.clap`, `MrNinjam.vst3` |
| CLAP ID | `io.github.mrosenki.mrninjam` |
| VST3 CID | `CF3108E94031432BAEC75E1A03E0978F` |
| Vendor | `MrOsenki` |

Identity is centralized in `plugin_config.h` and locked by a descriptor-level
test. The visible `MrNinjam` name and bundle filenames are separate from the
permanent CLAP ID and VST3 CID. Project namespaces, CMake targets, entry
symbols, environment variables, settings paths, and serialized-state headers
use the MrNinjam name. Parameter IDs remain stable.

Changing bundle filenames can expose host-specific recall limitations even
when a format identity is otherwise unchanged. The VST3 CID remains stable, so
CID-aware hosts can match that format after a scan. The approved CLAP ID change
is a one-time compatibility break: projects using the former development ID
may require manual replacement. A host that caches a former filename or
absolute installation path may also require a rescan or manual substitution.

## Major components

| Area | Primary location | Responsibility |
| --- | --- | --- |
| Format adapter | `src/format/clap` | CLAP entry/factory, host extensions, clap-wrapper export |
| Plugin state and controls | `src/core/plugin_state.cpp`, `parameter_model.cpp` | Versioned project state and parameter model |
| NINJAM runtime bridge | `src/core/ninjam_bridge.cpp`, `njclient_extended.cpp` | Session lifecycle, routing, audio exchange, remote state |
| Connection settings | `src/core/connection_config.cpp` | Application settings and credential boundary |
| Session recording | `src/core/session_capture_recorder.cpp` | Bounded asynchronous Session Mix and local-input stem capture, finalization, and recovery |
| Stem export | `src/core/remix_stem_exporter.cpp` | Non-destructive RAW-session decoding and WAV export |
| Shared editor controller | `src/ui/connection_editor_controller.cpp` | UI-independent view state and commands |
| Production editor | `src/ui/editor_shell_visage.cpp`, `src/ui/visage/` | Visage-backed rendering, layout, input, and UI preferences |
| UI test harness | `tools/ui_harness/` | Optional standalone layout and interaction validation |

The editor follows an MVC-style boundary rather than treating widgets as the
application model:

- the runtime bridge owns NINJAM, routing, recording, and connection state;
- the editor controller derives immutable view state, action capabilities, and
  command outcomes from that runtime state; and
- Visage renders the supplied state and forwards user intent without inferring
  action capability from labels, host names, or optimistic local click state.

This boundary is intentionally pragmatic rather than framework-driven. UI-only
layout and appearance preferences may remain in the view, but session and audio
behavior must remain testable without constructing Visage widgets. Dead
alternate views and duplicate command paths should be removed rather than kept
in parallel.

### Dependency direction and ownership audit

The November 2026 Issue #7 audit verified the intended dependency direction:

```text
CLAP / clap-wrapper adapter
  -> editor controller and shell
  -> NINJAM bridge
      -> project-owned core state and DSP
      -> patched NINJAM runtime and protocol
      -> recording and export workers

Visage widgets -> editor delegate -> editor controller -> adapter host contract
```

The Visage layer does not own or call the session runtime. `MrNinjamInstance`
owns one parameter model, one `NinjamBridge`, and the optional editor shell and
controller for the lifetime of a plug-in instance. `NinjamBridge` owns its
NJClient, routing snapshots, connection state, capture recorders, export
worker, and keepalive worker. Worker destructors and bridge teardown join their
threads before their owning instance is destroyed.

The same audit classified the principal architectural exceptions:

| Classification | Evidence | Disposition |
| --- | --- | --- |
| Justified | Process-global diagnostic logging serializes one shared log file and suppresses every real-time entry before locking or file access. | Retain; keep the real-time diagnostic regression. |
| Justified | The only host-name check selects a REAPER-specific text-entry hint and does not change audio, timer, connection, or lifecycle behaviour. | Retain as view-only compatibility text. |
| Justified | Routing uses three reader-pinned snapshots so the audio callback never waits for control-thread publication. | Retain; the unusual memory ordering is contract-driven and covered by stress tests. |
| Unverified | WAV stem exports are serialized across instances by a process-global mutex. No source comment establishes whether this protects a codec/global dependency or merely reflects an earlier conservative design. | Investigate with recording/export reliability work before changing concurrency. |
| Needs remediation | `clap_entry.cpp` combines format lifecycle, parameters, saved state, GUI extensions, host pumping, and a large set of main/audio-thread handoff atomics. | Extract behaviour-preserving adapter components behind the existing CLAP callbacks. |
| Needs remediation | `ConnectionEditorControllerHost` is a single broad interface and UI headers depend directly on `NinjamBridge` constants and runtime value types. | Split the contract by connection, routing, recording, and session capabilities; move shared view types out of the concrete bridge. |
| Needs remediation | `NinjamBridge` orchestrates connection state, protocol callbacks, routing, recording, export, and lifecycle workers in one class and translation unit. | Extract owned subsystems incrementally, preserving the public bridge facade and real-time tests. |
| Needs remediation | `mixer_editor.cpp` contains all major panels in one translation unit. | Decompose by existing panel ownership while implementing the compact mixer work; do not redesign audio or controller semantics at the same time. |

These are review-cost and change-isolation findings, not evidence of current
user-visible failure. They must be addressed in focused patches with unchanged
plug-in IDs, parameter IDs, current state schema, host behaviour, and real-time
invariants. Raw pointer ownership of NJClient is local, paired, and teardown
safe, but converting it to explicit RAII is appropriate when that bridge
boundary is extracted rather than as an unrelated churn-only patch.

## Threading boundaries

- CLAP `init`, `activate`, `deactivate`, `destroy`, and `on_main_thread` run on
  the CLAP main thread. They are not real-time callbacks, although long work on
  the main thread should still be avoided where ownership permits.
- CLAP `start_processing`, `stop_processing`, and `reset` run on the symbolic
  audio thread, as does `process`. The pinned clap-wrapper maps VST3
  `setProcessing(true)` to `start_processing`, and
  `setProcessing(false)` to `stop_processing` followed by `reset`. VST3 permits
  `setProcessing` on its processing thread, so all three callbacks must meet
  real-time constraints in both formats.
- The host audio callback owns bounded sample processing, routing, metering
  accumulation, and the documented `NJClient::AudioProc()` call.
- The audio callback must not wait on UI/control work, perform file I/O, parse
  unbounded control payloads, or allocate after processing has been prepared.
- Activation uses the host-declared maximum block size to allocate bridge
  routing, send, capture, and NINJAM mix scratch storage. Every block at or
  below that maximum is processed without growing those buffers. A host block
  above its declared maximum is a contract violation: the bridge returns
  failure, clears the main stereo output, invalidates the cached routed output,
  and increments a lock-free diagnostic counter rather than truncating or
  allocating on the audio thread.
- Issue #5 Phase 2 implements a hybrid connected path. The callback retains the
  NINJAM interval/transport clock, metronome, local monitoring, host routing,
  and recording alignment. It publishes local PCM and interval/transport
  markers through prepared SPSC rings and consumes generation-tagged decoded
  PCM. One codec worker per instance owns encoding, live decoding, normal
  interval promotion, and codec lifetime. A lazily created Session worker owns
  file open/read/seek and Session decoder lifetime so filesystem latency cannot
  delay Voice decoding. Normal and Session underflow is timestamped silence;
  Voice is consumed at the earliest callback without mandatory prefill.
- The Session worker prepares short PCM windows at timeline zero and the
  last parked or restart position. Four bounded pages allow two published
  windows, one pinned audio reader and one writer. The callback validates
  connection, topology and rate, then consumes the prepared prefix once.
  Streaming takes over at the first uncovered frame. The decoder retains its
  selected source through the current edit boundary during a replacement.
- The connected `AudioProc()` path does not acquire `m_locchan_cs`,
  `m_users_cs`, or the worker serialization mutex and does not call the codec,
  filesystem, buffer-growth, object-destruction, join, or wait paths. Codec and
  Session worker joins remain non-real-time lifecycle work. Queue ownership,
  capacities, overload recovery, memory cost, and verification evidence are
  specified in `REALTIME_ALLOCATION_AUDIT.md`.
- Main/control-thread work owns connection changes, persistence, topology
  updates, editor state, and other non-real-time tasks.
- Diagnostic file logging is also a non-real-time service. `PluginProcess()`
  and `NinjamBridge::ProcessAudio()` establish a nested thread-local real-time
  scope. Every logging entry point checks that scope before reading the
  persisted enablement preference, formatting, locking, constructing paths,
  rotating logs, or opening a file. An attempted callback log is suppressed
  with one relaxed atomic counter increment so the regression fails visibly;
  normal callbacks perform only the bounded scope enter/leave. Parameter and
  status values are logged when the existing main-thread control/status paths
  apply or observe them, not when CLAP consumes or emits the audio-thread
  events. Instance IDs and all ordinary non-real-time file logging are
  preserved.
- Recording uses bounded handoff to a writer path; export work runs outside the
  audio callback.
- A processing stop atomically asks the capture writer to drain and finalize;
  it closes the recorder input gate immediately and never joins that thread.
  A restart serviced while the previous capture is finalizing joins the old
  writer on the main thread before opening a new capture. Start/stop/reset
  diagnostics and reset's session-feed cleanup are handed to `on_main_thread`.
  Main-thread lifecycle service, deactivation, and destruction reap capture
  workers; deactivation and destruction also join export workers. Workers are
  never detached and cannot outlive the bridge.
- UI frames communicate through the shared controller and must not call the
  NINJAM runtime, recording services, or format adapter directly.
- UI peak meters ingest runtime snapshots as maxima; only elapsed UI time can
  reduce a displayed peak. This keeps the meter ballistics consistent when
  hosts deliver main-thread callbacks at different or irregular cadences.

The shared CLAP implementation records each valid, non-zero audio block with a
lock-free counter. A main-thread heartbeat compares that counter against a
monotonic clock and exposes an `Audio processing paused` warning after about
1.5 seconds without progress while the NINJAM connection remains active. The
audio callback does not read a clock, allocate, lock, or log for this check.

While connection work needs regular main-thread service, the plug-in registers
the CLAP timer-support extension at 33 ms. The pinned clap-wrapper forwards the
same extension to VST3, so both formats use one heartbeat and UI path. Native
hosts that do not implement CLAP timer support fall back to the existing host
callback pump. If a host suspends audio processing and all plug-in main-thread
or UI timers together, the warning cannot become visible until the host resumes
one of those callbacks; the plug-in does not create a private polling thread.

The lifecycle audit is enforced by source checks over audio-thread lifecycle
callbacks, CLAP parameter/status-event handlers, and
`MrNinjamNJClient::AudioProc()`. Phase 1's disconnected processing
regression still covers prepared bridge storage. Phase 2 adds a production
connected fixture. On macOS the connected test intercepts both C++ allocation
and direct C allocation on the callback thread. It covers real normal, Voice,
and Session streams, topology and decoder replacement, seeks, saturation,
variable blocks, two concurrent instances, recording, reconnect, and
teardown. The Issue #7 regression additionally runs CLAP parameter and status
events with logging enabled and disabled, stresses two simultaneous plug-in
instances, and requires the real-time diagnostic violation counter to remain
zero. Routing publication is the completed Issue #6 design.

## Audio and routing model

- Local input routes select active DAW input channels.
- SEND state controls what is transmitted to the NINJAM server.
- Local MONITOR state controls what the performer hears without changing the
  transmitted signal.
- Remote RECORD state controls the captured remote signal.
- Remote MONITOR state controls local audition independently of recording.
- Output `1/2` provides the default full monitor mix.
- Additional host outputs expose isolated session and routed participant paths
  according to the active DAW output layout.

Channel topology changes are distinct from live gain/pan changes. Mixer changes
must not unnecessarily delete and recreate NINJAM channels.

Session Mix WAV and local-input WAV stems consume the post-SEND route signal
and therefore remain available without a server connection. The mix, local stems and remote Session Mode playback stems share one
audio-block capture gate. The latter use the remote RECORD lane before
monitor gain. Incoming remote source stems are exported separately through
the NINJAM multitrack path. Native RAW
session material remains connection-dependent because it requires server
interval and participant data.

## Persistence boundaries

- DAW project state is instance-owned. It stores plug-in controls, versioned
  routing, connection endpoint and username, and recording location so copies,
  presets, projects, and simultaneous hosts do not share mutable operational
  configuration.
- Passwords and other connection secrets are not stored in DAW project state.
  A credential already loaded from application defaults is reused only when
  the restored endpoint and username match it.
- Application-data settings are explicit defaults, not live shared instance
  state. Saving or loading a default copies values to or from one instance.
- Diagnostics and optional UI appearance defaults remain user-global because
  they do not alter session audio, routing, connection, or recording output.
- Environment variables may override selected paths and connection settings for
  development or diagnostics.
- Recordings and exports go to a user-selected location or a platform-owned
  default, never a repository checkout.

Settings, UI preferences, diagnostics, logs, and fallback recording paths use
`MrNinjam` in their platform-owned directory or filename. The `MRNINJAM_*`
environment-variable interface is available for development and diagnostics.

## Runtime-path invariant

Public and release-candidate binaries must not contain or depend on the source
checkout path. They must never write logs, settings, recordings, exports,
temporary files, recovery data, or UI preferences into either the active source
repository or another development checkout.

The runtime repository-path fallbacks have been removed. Release builds also
remap compiler source paths to avoid leaking the developer checkout through
assertion strings or compiler metadata. Packaged-artifact scanning and DAW
filesystem observation remain mandatory repository-cutover checks.

## Dependency model

`dependencies.lock` records exact source commits for CLAP, clap-wrapper, the
VST3 SDK, Visage, NINJAM/WDL, bgfx.cmake, and FreeType. Preparation scripts
clone those sources into ignored local directories and refuse to reset or
overwrite an existing checkout. VST3 nested repositories remain pinned by the
SDK tree.

NINJAM and Visage integration changes are project-owned patches. CMake copies
their pristine source trees into `_patched_dependencies` under the build
directory, checks each patch, and applies it only there. The lockfile source
directories therefore remain auditable and clean after configuration and
compilation.

The historical private CLAP tutorial is not a production dependency and is not
present in this source tree. Codec package pinning and the complete transitive
licence closure remain migration gates documented in `DEPENDENCIES.md` and
`LICENSING.md`.
