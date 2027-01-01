# Active development roadmap

## Product direction

MrNinjam is moving from source publication into issue-driven product
development. The immediate goal is a repeatable development build that can be
installed in REAPER and Bitwig, used in real NINJAM sessions, and improved from
observed behaviour toward `1.0.0`.

This is the living product roadmap. Separate official-binary gates remain in
[`public_release_roadmap.md`](public_release_roadmap.md).

### 0.4.15–0.4.17 — Stereo bus routing and compact menus

- [x] Verify main and sidechain routing in Reason with 0.4.15. Reason kept
  the initial bus layout when the plugin requested changes.
- [x] Expose eight fixed stereo pairs each way and display host activation.
- [x] Confirm fixed bus exposure in Reason and limit long routing menus to eight rows.
- [ ] Compare Reason rack indicators with DAW I/O and verify audio on
  5/6 and 15/16 after saving and reopening.
- [ ] Retest REAPER and Bitwig host routing before wider distribution.

### 0.4.13 — Restore the first block at loop restart

- [x] Handle both endpoint and loop-start reports during continuous playback.
- [x] Compare both restart sequences with an aligned RAW playback reference.
- [x] Confirm smooth four-bar loop restarts in Bitwig with sustained sine
  and musical content sent from REAPER on macOS.

### 0.4.12 — Investigate receiver loop starts

- [x] Identify a 512-frame gap at repeated loop starts in Bitwig captures.
- [x] Compare host timing, split blocks and prepared audio delivery over
  three consecutive four-bar wraps before changing playback.

### 0.4.11 — Session Mode loop restarts

- [x] Reproduce missing buffers with an off-grid wrap and verify two
  consecutive wraps against the same audio with aligned playback.
- [x] Test split blocks and near-zero seeks in the connected fixture.
- [ ] Verify continuous four-bar looping in Bitwig and REAPER, including
  sustained notes, incoming edits and playback recordings.

### 0.4.10 — Session Mode clip transitions

- [x] Reproduce the periodic level dip using cached audio and test a
  400 Hz tone across consecutive clips.
- [ ] Confirm sustained tones and punch-in transitions in live DAW tests.

### 0.4.9 — Session Mode loop playback

- [x] Reproduce a missing first buffer offline and compare repeated loop
  recordings at different host block sizes.
- [x] Retest four-bar loops and mid-playback replacements in REAPER and Bitwig.
  The previously reported start and end gaps were absent in the retest.

### 0.4.8 — Session Mode and recording sync

- [x] Exercise concurrent recorder startup and shutdown with sample markers.
- [x] Compare a received Session playback stem against an isolated mix on
  the same transport, including stopped blocks and cached playback.
- [ ] Verify the same alignment with audible sends in REAPER and Bitwig.

### 0.4.7 priority — interval stutter

- [x] Reproduce Normal channel dropouts offline with the 0.4.6 engine.
  Replay two 44.1 kHz RAW streams at 128 BPM, 8 BPI with eight local
  stereo sends and a 48 kHz receiver. See [offline findings](INTERVAL_STUTTER.md).
- [x] Avoid redundant stereo encoder recreation and keep local encoder
  maintenance from blocking remote preparation across interval changes.
- [x] Check sample alignment offline after a missed deadline. Test 128 and 512 frame
  blocks, matched and mixed rates, multiple sends, and both recording states.
- [ ] Repeat with remote partners before declaring the issue resolved.

## Status language

- **Implemented** means the code exists in the public repository.
- **Automated** means focused tests or CI exercise the behaviour.
- **DAW validated** means the stated CLAP/VST3 behaviour was checked by hand in
  the named host and the result was recorded without private session data.
- **Release certified** is reserved for the separate official-binary process.

Passing CI is not DAW validation, and a locally installable build is not an
official binary release.

## Current preview and proposed milestones

**0.4.19 is a test preview.** Stabilise the existing public feature set before
expanding it. Follow the [recording and storage contract](RECORDING_RELIABILITY.md#storage-and-consent)
and the [recording checklist](TEST_BUILD.md#0419-recording-checklist).
Native partial import and host validation remain open. The 0.4.19
archive writer protects against a server echo reusing a local file ID.
Full concurrent instance isolation remains scheduled for 0.4.20.

| Proposed build | Required outcome |
| --- | --- |
| 0.4.18 | Stop closes admission to permanent capture. Drain eligible writes and release all take-owned writers before export or cleanup. |
| 0.4.19 | Cover Record during transmission, late descriptors and partial clips. Prevent missing sources and out-of-window capture. Verify RAW placement in REAPER. |
| 0.4.20 | Isolate concurrent instances, duplicated projects, exports and recovery. Prevent duplicate generated IDs and destructive incoming ID collisions. |
| 0.4.21 | Correct existing WAV exports for overlaps, punch-ins and mode changes. Separate chronological capture from project-time reconstruction. |
| 0.4.22 | Validate media, recovery and safe cleanup end to end. Retest native RAW import, including mixed modes and partial boundaries. |

Insert extra patch builds as needed. No known loss, capture beyond consent,
unsafe recovery or destructive cleanup may ship in the public baseline.
Require synthetic regressions and hands-on cross-platform recording, long
sessions, reconnects, [routing and recall](TEST_BUILD.md#0417-routing-checklist)
including Reason 5/6 and 15/16, REAPER and Bitwig. Track host, OS, format
and version. Complete privacy, security, licensing, packaging, documentation
and [binary release checks](public_release_roadmap.md) for a reliable public
0.4.x preview before feature expansion. Keep 1.0.0 as the production release.

These targets describe priorities and may change with tester feedback.

| Version | Focus |
| --- | --- |
| **0.4.x** | Public preview, remote testing, stability and bug fixes |
| **0.5.0** | Secure credential storage, connection usability and server management |
| **0.6.0** | Recording Overview, Session Mode improvements and dedicated tutorials |
| **0.7.0** | Realtime audio benchmarking, diagnostics and optimisation |
| **0.8.0** | Companion server hosting application |
| **0.9.0** | Release preparation, compatibility and performance testing |
| **1.0.0** | Stable public release |
| **1.x / experimental** | Direct peer-to-peer audio only if testing justifies it |

### After the public reliability gate

1. **0.5.0** keeps the connection and credential milestone. In parallel,
   test DAW integration with synthetic media before committing to export UI.
   Benchmark waveform summaries under concurrent recording and playback.
2. **0.6 foundations** separate stable track and arrangement identity from
   the live roster. Reuse the verified overlap resolver, existing playback
   workers, routing and recording paths. Pin immutable source snapshots for
   preview and export. Establish safe ownership across disconnect and restore.
3. **0.6.x features** deliver the [Recording Overview](RECORDING_OVERVIEW.md)
   incrementally, including storage transparency, selection, lightweight
   waveforms, BWF and consolidated export, offline Session playback, optional
   arrangement retention and guided examples. Validate each independently.
4. **Later decisions** use 0.7.0 measurements of latency, reliability and
   audio quality to decide whether direct connections solve a demonstrated
   problem. Keep the server and production milestones above.

### Earlier integration milestones

Version `0.2.13` was an earlier `main` development baseline.
Its MrNinjam-only naming and compatibility
cleanup passed focused REAPER and Bitwig validation in CLAP and VST3, followed
by Linux, Windows, and macOS CI on the merged commit.

Version `0.2.16` was a DAW-validated integration milestone. Its
collapsed RECEIVE layout and reconnect authentication-order corrections pass
focused Bitwig CLAP and REAPER VST3 testing.

Implemented, automated, and already DAW validated in the integration line:

- permanent CLAP and VST3 identities, one Visage production editor, and
  instance-owned saved state;
- a repeatable per-user verify/install workflow for macOS, Linux, and Windows;
- host-independent CLAP timer/editor lifecycle guards, disconnected local
  metering, and offline Session Mix WAV and per-route WAV-stem recording;
- instance-owned operational configuration with passwords excluded from host
  state and defaults;
- host-cadence-independent meter ballistics and capability-driven session
  actions, including truthful disconnected and failed-authentication states;
- server-authoritative BPM/BPI publication for the header, interval ring,
  metronome, and LIVE SESSION current-timing display; and
- bounded audio lifecycle work, preallocated steady-state processing,
  race-free routing publication, guarded real-time diagnostics, and clean-clone
  Linux, Windows, and macOS builds and tests.

Current repository gate:

1. **Completed:** `0.2.10` passed Linux, Windows, and macOS CI and the focused
   first-connection REAPER VST3 test. Server proposal initialization plus
   BPM-only, BPI-only, and combined voting passed; archived tracker issue `#9`
   is closed.
2. **Completed:** archived tracker issue `#27` is closed after reconciling its
   focused defect evidence;
   broader cross-host/format interoperability remains tracked by #5.
3. **Completed:** the consolidated review preserves permanent identities,
   parameter/state compatibility, and host-independent lifecycle behavior. The
   review removed a public endpoint literal, added a repository privacy scan,
   corrected V21 documentation, and recorded non-blocking decomposition work
   under #7.
4. **Completed:** #6 is closed after documenting the host-independent CLAP
   timer lifecycle correction, focused sanitizer/regression coverage, and
   passing REAPER/Bitwig add-remove and shutdown checks.
5. **Completed:** #4 is closed after `0.2.12` replaced automatic server-licence
   acceptance with bounded, instance-scoped explicit consent. Automated tests
   and controlled-server validation in REAPER and Bitwig pass, including
   accept, decline, reconnect, wrapped long-form terms, and per-instance use.
6. **Completed:** the canonical source tree builds CLAP and VST3, passes all 31
   tests plus repository and packaged-artifact privacy scans, and passes Linux,
   Windows, and macOS CI. This remains automation evidence rather than DAW
   validation.
7. **Completed:** `0.2.13` removes unpublished legacy naming, migration, and
   state-decoding code for #8. Local Release CLAP/VST3 builds and all 31 tests,
   focused REAPER and Bitwig checks, branch CI, and post-merge `main` CI pass.
   The hosts covered load, connection/consent/reconnect, recall, audio, meters,
   monitoring, WAV recording, instance lifecycle, and shutdown.
8. **Completed:** the architecture audit in #7 documented ownership and
   lifecycle boundaries and created focused follow-up issues #15, #16, and #17
   instead of beginning an unbounded rewrite.
9. **Completed:** `0.2.15` resolves #20 by preserving
   collapsed RECEIVE layout through live-state refresh, scrolling, and resize.
   The correction passes focused Bitwig CLAP and REAPER VST3 checks.
10. **Completed:** `0.2.16` resolves #19 by preparing
    local channel topology before opening the reconnect socket, keeping the
    authentication reply first in the protocol exchange. First-attempt
    reconnect and active LOGS highlighting pass in Bitwig CLAP and REAPER VST3;
    all 31 local tests pass.

Still requiring product work or broader hands-on evidence:

- focused architecture follow-ups for the CLAP adapter, editor controller, and
  NINJAM bridge (#15, #16, and #17);
- compact mixer usability with realistic participant and channel counts (#2);
  and
- reproducible Ogg/Vorbis dependencies and macOS 11 compatibility (#3).

## Development sequence

### `0.2.2` through `0.2.7` — Installable baseline and DAW corrections

Completed and recorded:

- archived tracker issues `#7`, `#21`, and `#22` completed real-time diagnostic
  safety, worker-drain reliability, and the
  development installer;
- archived tracker issues `#33`, `#34`, `#35`, `#38`, and `#39` completed
  capability-driven actions, disconnected metering/offline WAV recording,
  distinct build versions, per-instance configuration, and host-independent
  meter ballistics; and
- repeated REAPER and Bitwig add/remove, project recall, multi-instance,
  recording, and shutdown checks without a reproduced crash.

Open at this boundary:

- archived tracker issue `#9` is complete after the focused `0.2.10`
  first-connection test, and archived tracker issue `#27` is closed after
  reconciliation of its broader host/format criteria;
- #6 is closed with the corrected lifecycle risk and the unresolved status of
  the earlier allocator signature documented separately; and
- #8, #7, and #5 continue after the integration merge rather than
  enlarging the current branch stack.

### `0.2.x` milestone — Participant monitoring and branding

1. Validate participant Solo and the header on macOS in a live session.
2. Run cross-platform builds after macOS validation. Schedule hands-on Windows
   DAW validation separately.
3. Schedule the bounded decomposition issues
   [#15](https://github.com/mrosenki/MrNinjam/issues/15),
   [#16](https://github.com/mrosenki/MrNinjam/issues/16), and
   [#17](https://github.com/mrosenki/MrNinjam/issues/17) around validated
   product work; preserve behaviour and avoid a simultaneous broad rewrite.

### Recording and recovery reliability

Objective: make recording state and saved output accurately reflect what the
plug-in can and did capture.

Primary issue: [#1](https://github.com/mrosenki/MrNinjam/issues/1).

Acceptance criteria:

- requested, eligible, active, finalising, completed, recoverable, and failed
  states are distinguishable;
- local-only, remote-only, mixed, intentional-silence, disconnected, suspended,
  invalid-path, cancellation, and shutdown cases are covered;
- output existence, duration, channels, content, metadata, and recovery are
  checked with synthetic material; and
- hands-on REAPER and Bitwig recording results are added to #5 without
  publishing recordings or private paths.

### `0.3.0` — Compact mixer usability

Objective: fit materially more SEND and RECEIVE channels on screen without
removing controls or changing routing semantics.

Primary issue: [#2](https://github.com/mrosenki/MrNinjam/issues/2).

Dependencies: approved reference screenshots and layout decisions, plus an
integrated stable DAW baseline.

Acceptance criteria:

- compact, default, wide, and tall layouts are specified before implementation;
- realistic participant/channel counts show more useful rows with clear
  grouping, meters, warnings, and interaction targets;
- harness renders and host resize checks cover macOS, Windows, and Linux where
  practical; and
- audio, networking, routing, IDs, parameters, and the current saved-state
  schema are unchanged.

### Native rack parity with prototype v61

The native rack, per-channel settings, tutorial navigation, compact chrome,
Monitor Masters split, Server Browser split, licence dialog, and Add Send
workflow are implemented. The following checks remain before parity sign-off.

Use v61 as the visual baseline and retain the later native design decisions:

- The Tutorials body stays at a fixed reading scale. It has a Getting
  Started shortcut, grouped concept pages, and native display-aware wrapping.
- The compact header slides in, and compact notices use a small muted
  overlay above the scrollbar. The licence dialog also stays at host scale.
- Opening a panel at the rack edge scrolls with the animation and preserves
  previously visible trailing content when it would otherwise move offscreen.
- Monitor Masters keeps the faders and audition list in independent views,
  with its divider constrained to the usable fader heights.
- Add Send chooses a free stereo pair, then a free mono input, and visibly
  reports input or send exhaustion.
- Server Browser remembers its divider and highlights the selected address.
  Record presents real capture, recovery and export state, including the
  saved-take action and the current export destination.
- Active icons share their button border colour. Native controls retain
  host routing, capabilities and disabled states.

- [ ] Compare remaining visual details against v61 in REAPER and Bitwig,
  including typography, control states, spacing, dropdowns and menus.
  Check minimum and typical window sizes and several zoom levels.
- [ ] Verify rack interactions in both hosts. Cover reorder preview and
  edge auto-scroll, resize and saved layout, disclosure reversals, pinned
  tutorials, and independent interaction in multiple plugin instances.
- [ ] Verify channel settings overlays, monitor slider/rotary/fader
  transitions, and Monitor Masters divider limits at short and tall sizes.
- [ ] Run connected checks for ALL SENDS broadcast and audition, per-channel
  state, routing, public server selection and licence, and Chat / Vote.
- [x] Complete the unified recording recovery workflow. REAPER testing approved
  single-recording recovery, checkbox selection, and the wider dialog at fixed
  scale in 0.3.69.
- [x] Verify Bitwig mix, stems, RAW capture and shutdown finalization.
  Manual RAW export and the result layout passed in Bitwig and REAPER
  on 0.3.70.
- [x] Verify Bitwig focus, scrolling, and pinned tutorial links in use.
  Use live links and highlights for control guidance.
- [ ] Verify the export and recovery folder actions on Linux.
- [x] Retire the superseded editor and build the native rack by default.
- [x] Build, test, and package the 0.3.71 preview in CI on Windows, Linux, and
  macOS.
- [ ] Run the Windows and Linux DAW smoke tests, including the Windows Server
  Browser lookup.

### Live Send

- [x] Implement per-send and All Sends attenuation and mute, the receiver
  indication, and linked tutorial guidance.
- [x] Confirm in Bitwig that attenuation leaves recordings unaffected and
  confirm that the stock NINJAM client ignores it in the tested session.
- [ ] Check the release candidate in additional host and format combinations,
  including reconnect, channel remapping, and restoring projects saved with
  Live Send settings.

### `0.4.x` onward — Session-driven reliability and interoperability

Use [#5](https://github.com/mrosenki/MrNinjam/issues/5) to run representative
sessions and create focused issues for reproducible defects. Prioritise
connection recovery, participant slot reuse, bus layouts, routing, timing,
capture, recovery, and legacy-client interoperability. Do not create speculative
large rewrites in place of observed, testable failures.

Reserve 1.0.0 for the first stable public release. Increment the minor version
when a major feature milestone has been tested. Until then, give every distinct
build delivered for testing its own patch number, including local fixes.
Every installable build must keep the
CMake project version, CLAP descriptor, VST3 metadata, and package metadata in
sync while preserving the established IDs, parameter IDs, and supported
saved-state schema.

### Session Mode playback and documentation checklist

The preview decouples received playback from recording. In macOS testing,
Bitwig played Session Mode clips from REAPER with recording off. See the
[recording guide](RECORDING_RELIABILITY.md#session-mode-playback) for the
difference between receiving clips and capturing a timeline performance.

#### Storage and recording behaviour

- [x] Default to **Use recording folder**, including the default application
  recordings directory. Offer a custom path and folder picker under
  **Session playback storage** in Record.
  Show recorded and cached sizes and the space available on each drive.
  Keep the custom path local and save a separate reference per instance.
  Follow changes until the first incoming clip opens. Then retain the
  current cache and explain when a new location will take effect.
- [x] For every location, create a dedicated temporary subfolder on first
  use with a private, random per-connection directory and no participant or
  server names. Even under the recording folder, exclude it from recovery
  and RAW export discovery. Never delete a user-selected parent directory.
  Check ownership and live locks across hosts before removing abandoned
  caches. Avoid following symlinks or junctions during cleanup.
- [x] Use received encoded clips and the in-memory timeline index for playback.
  No playback-only clipsort.log is needed. Keep the recording destination
  independent. Keep complete eligible encoded clips unchanged
  and use standard sessionlog and localsessionlog records.
- [ ] Verify partial boundaries and ensure Record never archives earlier
  cached media implicitly. See the storage and consent contract above.
- [x] Release playback files on disconnect after readers and writers stop.
  Retry safe cleanup after crashes. Warn on low space, unavailable drives,
  denied access or failed writes. Offer a location change without silently
  switching to the system disk or evicting active performances.

#### Proposed controls and follow-up ideas

- [x] Apply Session Mode directly from the mode selector. Keep the timeline
  explanation in the menu and footer. Apply Voice Chat directly as well.
- [ ] Evaluate compact Remote Receive feedback for waiting, receiving, ready,
  playing and storage failure, with available timeline range and footer help.
  Avoid adding height to the strip.
- [ ] In 0.6.x, retain available Session tracks across disconnect under the
  overview lifecycle. Explicitly save or export selected cached material.
  Current disconnect cleanup remains the baseline until that work ships.

#### Validation and tutorial

- [x] Check simultaneous recording and playback-only clients, stale cache
  cleanup, active leases and preservation of unrelated files in local tests.
- [x] Add linked steps for mode selection, timeline playback and storage.
  Retain the longer cross-host walkthrough below for DAW validation.

- [x] Separate received Session Mode clips from recording storage. Use a
  private per-connection cache independent of recording controls. Keep
  disk access off the audio thread. Report storage failures on the receiver.
- [x] REAPER to Bitwig on macOS. Verified 15-second playback, replacement
  from 5 to 10 seconds, mix capture during playback and cleanup on disconnect.
- [x] Verified on macOS in 0.4.6 that REAPER and Bitwig can use separate
  playback folders, both retain their choices after reopening projects,
  and Reveal saved recordings opens Finder without crashing Bitwig.
- [x] Check short, nested and overlapping Session Mode replacements offline.
  Verify that the original clip resumes at the correct source offset, including
  edits inside a processing block and one-frame tails.
- [ ] Repeat short punch-ins live from REAPER to Bitwig and listen for
  discontinuities at both ends of each edit.
- [ ] Test both directions with recording off and Keep RAW session off.
  Start and stop mix, stem and RAW recording during playback. Check seeking,
  looping, repeated takes, mixed channel modes and clips crossing record
  boundaries. Verify saved RAW exports after disconnect and cache cleanup.
- [ ] Verify cleanup after disconnect and crash with multiple instances.
  Preserve active caches, user recordings and incomplete takes.
- [x] Add a linked tutorial and manual example covering the sender's mode
  selector, both DAW transports, matching timeline positions, transfer time,
  remote meter behaviour and troubleshooting silent playback.
- [ ] Explain temporary storage, disconnect and crash behaviour, Keep RAW
  session, and how to save a performance. Document tested recording boundaries
  and whether replaying an earlier section replaces or layers performances.
- [ ] Compare Normal, Voice and Session timing. Link directly to storage
  controls and show how to locate temporary files, choose another drive and
  distinguish disposable playback clips from saved RAW sessions. Test drive
  removal, full disks, changed preferences and recovery scans in all locations.

## Separate release-readiness track

Official binary release work does not block local development installs or DAW
testing unless it exposes a direct safety or compatibility problem.

- [#3](https://github.com/mrosenki/MrNinjam/issues/3) provides controlled
  Ogg/Vorbis sources and validates the macOS 11 deployment target.
- Asset and shader-tool provenance, package notices, Corresponding Source,
  validator runs on final candidates, runtime dependency review, checksums,
  signing/notarisation decisions, VST trademark treatment, and distribution
  approval remain release-certification work.
- `1.0.0` requires representative supported-host and public-session evidence,
  resolved high-priority product defects, complete package obligations, and
  explicit release approval. Development builds must not imply those claims.

## Issue hygiene and change safeguards

- Keep one focused issue and PR per unrelated change.
- Use #15, #16, and #17 as the bounded architecture follow-ups from the
  completed #7 audit; observed symptoms still receive focused issues and
  regression tests rather than accumulating local patches.
- Record whether evidence is automated, controlled-fixture, or hands-on DAW
  testing.
- Turn reproducible DAW/session findings into focused issues; do not commit
  private logs, recordings, credentials, server details, or machine paths.
- Before every push, review tracked and untracked changes, generated artifacts,
  diagnostics, network/authentication changes, file operations, licences, and
  the full proposed commit for public-repository suitability.
- Do not merge without independent approval and do not wait for CI; report a
  pending run URL when checks have not completed.


### Optional host-specific follow-up

- [ ] If REAPER continues to route Paste to its FX window while the server
  host field has focus, consider a Paste from Clipboard button for that field.
