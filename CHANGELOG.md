# Changelog

MrNinjam uses [Semantic Versioning](https://semver.org/) for the active
development line. Before `1.0.0`, minor versions may add or revise supported
behaviour while patch versions contain compatible fixes and refinements. Host
identity, parameter identity, and saved-state compatibility are maintained
independently of the package version.

## 0.4.19 - Recording boundaries and Session playback

- Starting Record during a local Session transmission saves the newly
  recorded part at its project position. Stop can finish the local RAW
  file while the sender continues playing.
- Match incoming Session placement to the completed file, sender, channel
  and take. Protect local files when the server echoes their clip IDs.
  See [limitations for partial clips](docs/RECORDING_RELIABILITY.md#0419-recording-boundaries).
- Correct a missing audio block when a DAW reports a late loop wrap.
  Recheck empty timeline regions as new clips arrive.
- Label Session sends and returns. Show **Play DAW** while the receiving
  transport is stopped.
- Smooth remote monitor mute and solo changes. Keep the recording mix
  independent. Wait for decoded Voice audio before indexing a Voice clip.

- Keep separate remote WAV stems after reconnecting during a recording.
  The first segment keeps its existing names. Later segments use
  `remote-seg2`, `remote-seg3` and so on. Recovery uses the same names.
- Protect existing remote WAV files and partials during automatic export
  and recovery. Preserve the source archive if export cannot publish a stem.
- Fix the repeating silence in Voice Chat when the DAW requests more
  than 256 frames at once.

## 0.4.18 - Recording Stop integrity

- Close local and incoming RAW writers on Stop. Continued Normal, Voice Chat
  and Session transmissions can no longer append new clips through those handles.
- Keep queued audio and delayed clip references associated with their take.
  Session playback caching can continue after Stop.
- Finalise WAV stems when deselected. Preserve requested RAW and flag
  incomplete captures, including clips interrupted by Stop. A partial source
  may be unusable. See the [test notes](docs/RECORDING_0.4.18.md).

## 0.4.17 - Compact routing menus

- Show up to eight channels or pairs at once. Scroll longer lists with
  the mouse wheel, trackpad or scrollbar. Reopen on the current route.

## 0.4.16 - Fixed DAW buses and activation display

- Expose 16 inputs and 16 outputs as stereo pairs on load, including when
  reopening projects saved with smaller channel counts.
- Show host activation per pair in DAW I/O. Mark inactive routes while
  keeping mono and stereo assignments selectable.

## 0.4.15 - Stereo buses for DAW routing

- Start new instances with main input and output 1/2, sidechain input 3/4
  and auxiliary output 3/4. Hosts control which buses are active.
- Request additional stereo pairs through DAW I/O up to 16 channels each
  way. Mono routes keep their individual channel numbers.
- Check host patching when opening projects saved with the old single bus.

## 0.4.14 - Session playback cache cleanup

- Close preview and streaming readers before removing temporary Session Mode
  clips on disconnect. This addresses a potential Windows file lock.
- Report remaining clip, folder and lease counts if the cleanup test fails.

## 0.4.13 - Session Mode loop playback

- Restore the first block of audio when Bitwig reports the loop endpoint
  at the start of a repeated pass. Avoid a second seek on the next block.
- Prevent a crash when disconnecting with a pending Session stop marker.
- Remove temporary loop diagnostics.

## 0.4.12 - Session Mode loop diagnostics

- With diagnostic logging enabled, capture host timing and playback frame
  counts around Session Mode loop boundaries. No playback changes.

## 0.4.11 - Session Mode loop restarts

- Process both sides of a loop boundary within one audio block when the host
  provides the loop range. Preserve the correct recording and monitor offsets.
- Use prepared playback audio when a host resumes a few samples past zero.

## 0.4.10 - Session Mode clip transitions

- Reduce periodic dips on sustained notes at two-second clip boundaries.
  Use a short correction when adjacent waveforms line up and keep the
  existing crossfade for trimmed joins and larger discontinuities.

## 0.4.9 - Session Mode playback boundaries

- Prepare the start of the timeline and the most recent playback position
  in the background to reduce missing audio when starting or looping.
- Finish the current Session clip before switching to an incoming replacement.
  Seeking or looping back picks up the updated performance.

## 0.4.8 - Session playback and recording sync

- Restore the previous performance immediately after a short Session Mode
  punch-in. Follow edit points inside audio blocks and crossfade adjoining
  clips to reduce clicks without moving the timeline.
- Start and stop the session mix and live WAV stems together on audio block
  boundaries. Capture received Session Mode playback in separate
  `session-playback` WAVs aligned with the mix. Keep the remote source exports.

## 0.4.7 - Interval playback and recording stability

- Keep the session mix and local WAV stems in one take when the DAW
  temporarily suspends audio processing during transport changes.
  Remote stems export to the same folder when the take ends.
- Keep stereo send encoders across intervals when the channel format and
  bitrate stay the same. Let remote audio preparation continue during local
  encoding, including when several sends finish an interval together.
- Prepare Normal channel audio further ahead within the existing queue.
  After a missed deadline, advance the decoder with the playback timeline
  so the rest of the interval stays in time.

## 0.4.6 - Session Mode and Finder

- Isolate playback folder choices per plugin instance. Re-select custom
  folders once when upgrading from the shared setting.
- Defer Finder actions until after mouse handling and guard against a
  detached macOS plugin view during focus changes.
- Explain timeline punch-ins and Session mix WAV capture in the tutorial.

## 0.4.5 - Recording panel layout

- Reserve space for Session playback storage and recovery on first open so
  the RAW exporter stays below them without toggling Use recording folder.

## 0.4.4 - Folder selection

- Make recording and playback paths selectable and read-only.
- Keep the saved custom playback path visible while following the recording
  folder. Cancel the first folder selection to keep following it.
- Start the Windows picker in the selected folder and support Zenity or
  KDialog on Linux.

## 0.4.3 - Recording and playback storage

- Replace the playback storage menu with a path field, folder button and
  Use recording folder switch. Remember the last custom directory.
- Show recorded size and free disk space beneath the recording folder.
  Measure storage in the background and keep playback cache usage separate.

## 0.4.2 - Playback folder selection

- Follow recording folder changes until the first Session clip opens. Explain
  pending changes separately when playback already uses the previous folder.
- Run automatic recovery scans in the background and open the recording
  folder picker on mouse release. Start at an existing folder on macOS.

## 0.4.1 - Session playback

- Play incoming Session Mode clips without starting a recording or keeping RAW.
- Choose temporary playback storage in Record. It follows the recording folder
  by default. The tutorial explains timeline playback and clip lifetime.
- Apply Voice Chat and Session Mode immediately from Send Settings.

## 0.4.0 - Live Send preview

- Add Live Send attenuation and mute for individual sends and All Sends.
  Compatible clients apply the level to listening only. Existing SEND,
  local MONITOR, and remote RECORD levels remain independent.
- Show sender attenuation in the receiving mixer. The in-app tutorial links
  directly to the Live Send handle, Add Send, and recording recovery.

## 0.3.71 - Native rack preview

- Use MrOsenki as the host-visible vendor for CLAP and VST3.
- Enable public room lookup in the Windows build through system WinHTTP.

## 0.3.70 - Native rack preview

- Wrap RAW exporter paths and messages, and keep spacing consistent as
  export results appear. Open the output folder directly from the result.

## 0.3.69 - Native rack preview

- Keep the recording recovery dialog at normal size at every rack zoom.
- Give recovery filenames a full-width line and wrap long names.

## 0.3.68 - Native rack preview

- Keep recovery in one dialog, with individual WAV recovery and checkbox
  selection for batch recovery.
- Show recovered files and clip gaps alongside remaining recordings, and
  keep the last successful recovery available when reopening the dialog.

## 0.3.67 - Native rack preview

- Fix the missing Scan folder action in the recovery dialog.
- Show the default recording location and identify the folder recovery scanned.

## 0.3.66 - Native rack preview

- Enable Beat in Chat / Vote for new instances.
- Let recovery scan another folder on macOS and Windows without changing the
  instance’s recording destination.

## 0.3.65 - Native rack preview

- Save rack layout and connection identity per plug-in instance. New instances
  start with a clean layout and an anonymous username. Passwords stay out of
  project files.
- Refine the rack header, panel spacing and rollover feedback. Channel strip
  headers show the track name and selected DAW input or monitor output. Flush
  Settings tabs open individual drawers, and the panel gear opens all drawers.
- Anchor meter colours to the dBFS scale, separate the falling peak marker from
  the resettable maximum, and distinguish input overload from post-send
  overload. Document that All Sends shows the hottest outgoing level on each
  side across the sends.
- Refine tutorial pinning and link highlights. Links such as Show Send Settings
  highlight the entire drawer. Update the recording and recovery guidance.
- Finish remote WAV stems on normal DAW shutdown. After a crash, recover a
  single take or all takes in one action. Recovery repairs unfinished WAVs and
  rebuilds missing remote stems in their original format and folder while
  preserving existing WAVs and RAW clips.
- Use the same RAW renderer for recovery and manual export. Stems can include
  both mono and stereo clips. Recovery reports gaps under each affected file
  with their times and reasons, and manual export writes **Stem gaps.txt**.
- Show the current recovery scan first. Use **View last recovery** to revisit
  the recovered files and open their folders.

## 0.2.19 - DAW test build

- Add SEND group gain, balance, and peak displays, plus local monitor balance.
- Add per-participant RECORD gain, balance, mute, solo, and peak displays,
  plus monitor balance.
- Add participant-wide Receive and Audition Record controls that preserve
  individual track settings.

## 0.2.18 - DAW test build

- Add participant Solo to Receive monitoring, independent of recording.
- Display MrNinjam in the plug-in header.

## 0.2.17 - DAW test build

- Publish explicit Session Mix WAV starting, recording, finalizing, completed,
  recoverable, and failed states.
- Attempt Session Mix WAV startup once per user request so invalid destinations
  and writer failures remain visible instead of being retried continuously.
- Render server topic, join, and leave notices in muted UI grey so participant
  chat colours remain visually distinct.
- Prepare decoded remote audio for the next interval before its BPI boundary,
  avoiding a host-block gap and crackle at interval rollover.
- Restore interval and remote-track records in RAW-session `clipsort.log` files
  and accept session-mode records during WAV-stem export and RAW import.
- Keep remote WAV stems under `.partial` names until their writers finalize,
  and report Exporting until all selected recording outputs are actually done.
- Restore saved DAW projects disconnected because passwords and live connection
  requests are intentionally transient rather than project state.
- Place local and remote WAV stems in one capture folder with sortable scope,
  timestamp, participant, and channel names suited to direct DAW import.
- Show only Input 1/2 on new instances; additional inputs remain available
  through Add and saved projects retain their explicit route layouts.

## 0.2.16 - DAW test build

- Prepare the local channel topology before opening a connection so reconnect
  authentication remains the first protocol exchange and cannot be preceded by
  stale channel information.
- Highlight the LOGS button while privacy-safe diagnostic logging is enabled.
- Retain regression coverage for receive layout refresh and the connected
  real-time pipeline while correcting reconnect packet ordering.

## 0.2.15 - DAW test build

- Preserve collapsed RECEIVE channel heights across continuous remote-state
  refreshes so invisible rows cannot reopen blank layout space on redraw,
  scrolling, or resizing.
- Extend participant collapse coverage through the live-state refresh that
  exposed the DAW-only regression.
- Keep the repeatable first-reconnect authentication failure under
  investigation; this build does not mask it with an automatic retry.

## 0.2.14 - DAW test build

- Recompute RECEIVE participant layout before clamping its scroll extent so a
  collapsed participant cannot leave stale row-sized spacing.
- Add multi-participant collapse/scroll regression coverage.
- Classify authentication rejections in diagnostics without recording server
  messages, credentials, endpoints, or identities.

## 0.2.13 - DAW test build

- Remove retired pre-publication settings, layout, saved-state, bundle, and
  installer compatibility paths.
- Rename project-owned namespaces, include paths, build targets, tests, and
  private entry symbols to MrNinjam while preserving the permanent CLAP ID,
  VST3 CID, and parameter IDs.
- Keep settings, diagnostics, UI preferences, and development overrides on
  the single MrNinjam path and `MRNINJAM_*` interface.

## 0.2.12 - DAW test build

- Model a pending server-licence decision explicitly instead of converting it
  into an ordinary disconnect request.
- Pause the underlying NINJAM connection once while a decision is pending and
  suppress authentication retries until the user accepts or declines.
- Allow a declined agreement to be presented again on a later connection and
  verify that consent never crosses plug-in instances.
- Queue each connection-settings snapshot and apply it on the plug-in main
  thread before its matching Connect command, preventing intermittent attempts
  with a previous credential draft in hosts with deferred callbacks.

## 0.2.11 - DAW test build

- Replace silent server-licence acceptance with an explicit, blocking consent
  flow that identifies the configured server and renders bounded plain text.
- Scope acceptance to the exact server and agreement text in the current
  plug-in instance; do not save agreement text or consent in projects,
  presets, defaults, or diagnostic logs.
- Treat decline, dismissal, changed terms, and oversized terms as disconnected
  outcomes, with synthetic state-machine and lifecycle regression coverage.
- Known DAW-test defect: the bridge repeatedly entered its deferred-disconnect
  path while consent was pending, making reconnect behavior misleading.
  Superseded by `0.2.12`.

## 0.2.10 - DAW test build

- Initialize timing proposals only from an actual server-config notification,
  rather than inferring that timing is ready from successful authentication.
- Exercise authentication and server-timing publication as separate fixture
  events so first connection cannot copy the engine's 120/32 placeholder.

## 0.2.9 - DAW test build

- Require a server-control publication from the current connection before
  treating matching active/pending timing values as authoritative proposal
  initialization.
- Cover the exact first-connection case where both the server and engine use
  120 BPM but the server uses 8 BPI and the engine placeholder uses 32 BPI.
- Known DAW-test defect: successful authentication could be observed before
  the first server-config message, causing the first connection to copy the
  120/32 placeholder. Superseded by `0.2.10`.

## 0.2.8 - DAW test build

- Wait for the first active interval that matches the server control timing
  before replacing the editable proposal, rather than accepting the audio
  engine's temporary 120/32 startup placeholder.
- Publish proposal synchronization explicitly through the controller/UI state
  so the editor updates exactly once per connection without overwriting later
  user edits.
- Submit only BPM or BPI values that differ from the connected-session proposal
  baseline while capturing both editor values in one main-thread command.
- Known DAW-test defect: the first connection could still accept matching
  placeholder stores as authoritative before server timing was published.
  Superseded by `0.2.9`.

## 0.2.7 - DAW test build

- Attempt to capture both timing fields in one main-thread vote request and
  initialise proposals from connected-session timing.
- Known DAW-test defect: the proposal could latch the temporary 120/32 startup
  interval and every vote emitted both fields. Superseded by `0.2.8`.

## 0.2.6 - DAW test build

- Harden the host-independent CLAP timer and editor lifecycle, including
  teardown ordering and offline editor updates.
- Keep local input metering active before connecting to a NINJAM server.
- Allow Session Mix WAV and per-route WAV stem recording while offline, while
  retaining server-dependent native NINJAM RAW capture.
- Give DAW test builds a distinct host-visible version for reliable issue and
  screenshot identification.
- Store connection identity and recording location in V21 host state so
  multiple plug-in instances remain independent; passwords remain outside DAW
  projects and presets.
- Make mixer peak rendering independent of host snapshot cadence by ingesting
  maxima and applying decay exclusively from elapsed UI time.
- Derive connection-dependent action availability in the editor controller so
  timing votes, chat, remote controls, and RAW capture cannot report success
  while unavailable; keep offline WAV recording available.
- Remove the unused duplicate connection drawer and require every editor
  delegate command to have an explicit implementation.
- Treat authentication and connection failures as terminal attempts so users
  can edit credentials and retry immediately without a fictitious disconnect.
- Keep passwords memory-only: omit them from defaults and host state, ignore
  legacy saved password entries, and remove the obsolete persistence option.
- Publish the replacement real-time engine's active server BPM and BPI at
  interval boundaries so current timing, metronome and interval UI agree.
- Add a verified per-user development installer for CLAP and VST3 on macOS,
  Windows, and Linux, with transactional rollback and symbolic-link/path
  safeguards.
- Add a privacy-safe REAPER and Bitwig smoke-test baseline for locally built
  development versions.
- Preserve the permanent plug-in identifiers and parameter IDs established
  through the current development line.

## 0.2.1 - Development baseline

- Establish the permanent CLAP ID `io.github.mrosenki.mrninjam` and VST3
  CID `CF3108E94031432BAEC75E1A03E0978F` before public release.
- Establish the visible `MrNinjam` product, bundle, and artifact names before
  public release. The VST3 CID remains unchanged.
- Make the Visage-backed editor the only production editor on macOS, Windows,
  and Linux; remove the deprecated Classic platform shells.
- Move production UI sources out of the prototype tree while retaining an
  optional standalone UI test harness.
- Collapse local and CI builds to one production configuration per platform.
- Preserve parameter IDs. Projects saved with
  the temporary pre-`0.2.1` host identities may require manual replacement.

## 0.2.0 - Private development baseline

- Begin active development in the independent repository.
- Preserve the existing CLAP plug-in IDs, clap-wrapper VST3 class identifiers,
  and parameter identities.
- Align CMake, CLAP, VST3 wrapper, Visage display, and vcpkg metadata on
  version `0.2.0`.
- Warn when a connected session stops receiving valid DAW audio-processing
  blocks for approximately 1.5 seconds, without changing network status.

This private development baseline has no Git tag, GitHub release, or public binary
distribution.

## 0.1.132 - Migration snapshot

- Preserve the final reviewed implementation from the historical private
  project as the independent repository's initial source snapshot.
