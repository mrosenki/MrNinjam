# Active development roadmap

## Product direction

MrNinjam is moving from source publication into issue-driven product
development. The immediate goal is a repeatable development build that can be
installed in REAPER and Bitwig, used in real NINJAM sessions, and improved from
observed behaviour toward `1.0.0`.

This is the living product roadmap. Separate official-binary gates remain in
[`public_release_roadmap.md`](public_release_roadmap.md).

## Status language

- **Implemented** means the code exists in the public repository.
- **Automated** means focused tests or CI exercise the behaviour.
- **DAW validated** means the stated CLAP/VST3 behaviour was checked by hand in
  the named host and the result was recorded without private session data.
- **Release certified** is reserved for the separate official-binary process.

Passing CI is not DAW validation, and a locally installable build is not an
official binary release.

## Current baseline

The current merged baseline is `0.2.17`. Recording reliability (#1) and the
controlled interoperability work (#5) are closed. The Windows x64 Actions
package is available for later hands-on validation.

The next patch adds participant Solo on the Receive monitor path and updates
the plug-in header to MrNinjam (#13). Initial development and DAW validation
take place on macOS, followed by Windows and Linux builds. Windows DAW
validation is a separate later step.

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

### Next `0.2.x` milestone — Participant monitoring and branding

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

### Native rack parity with prototype v60

Baseline is the native 0.3.12 development build.

- [ ] Animate Expand / Collapse All through the same width transitions as
  individual rails. Keep hidden panels out of the operation. Match the
  Tutorials rail's behavior and keep a pinned overlay from covering the
  target or leaving stale scroll space.
- [ ] Support drag reordering of panels, local sends, remote participants,
  and channels within a participant. Use visible drop positions, edge
  auto-scroll, and cancellation. Keep audio route IDs and routing intact.
- [ ] Match automatic fit and manual widths for the mixer panels. Keep the
  panel and its handle together during reordering. Check that width and
  scroll limits update after adding, removing, and collapsing channels.
- [ ] Restore panel and strip order, section visibility and folds, manual
  widths, zoom, compact mode, and settings visibility. Keep per-window
  interactions independent when several plugin instances are open.
- [ ] Scale the workspace independently of header and footer. Match the
  compact header reveal and check that footer notifications and hover help
  remain legible and clear of controls at the minimum window size.
- [ ] Finish matching type sizing and weight, rail titles, surfaces, outlines,
  spacing, and control states. The header and visibility menu have been
  refined, and native text fields and dropdowns use shared styling. Native
  headings use embedded Lato Bold while body copy retains Lato Regular. Check
  panel, group, and tutorial controls against the prototype in each host.
- [ ] Finish matching strip proportions. Channel settings use shared field
  bounds for drawing, input, hover help, and tutorial links. Verify the
  overlay and its scrolling at short window heights in both hosts.
  Remote Receive frames each participant and moves the frame with the group
  during reordering. Channel strips and Monitor Masters share meter drawing
  and peak-reset geometry. Check grouping, meter legibility, and monitor
  slider, rotary, and fader transitions at each size threshold in a host.
- [ ] Replace the legacy server licence dialog with a compact rack-styled
  dialog. Preserve scrollable licence text and explicit accept and decline
  actions. Verify those actions through the connection flow.
- [ ] Verify Connect Session, server selection and licence, Chat / Vote
  layouts, monitoring and audition, and the entire recording workflow
  against v60. Include the post-recording reveal action, recovery and RAW
  exporter controls, with real native data and host-backed actions.
- [ ] Match Tutorials search, subsections, link styling, and back history.
  Verify pin, unpin, resize, and control jumps at both edges. Verify that
  status messages take precedence over hover help.
- [ ] Validate the rack and recording workflows in REAPER and Bitwig at
  minimum and typical window sizes. Recheck focus recovery at 95% zoom
  after the embedded macOS visibility and pointer-capture changes.
  Profile REAPER and compare mouse and trackpad scrolling under the same
  mixer load. The rack now translates without relayout, and wheel input
  updates the destination without resetting the animation timer. Check
  nested vertical scrolling while testing.
- [ ] Capture tutorial screenshots from the approved native UI using
  synthetic data. Audit and remove replaced legacy UI paths after the
  native workflows are verified, then rerun build and host checks.

Incomplete ports identified in the follow-up audit:

- ALL SENDS now has a broadcast switch and a group SEND audition.
  Its monitor Mute and Solo share the Local Monitor bus controls.
  Verify broadcast off and on with a connected listener and check that
  per-channel enable and audition settings are preserved.
- Tutorials has inline green control links, purple chapter links and Back
  navigation. Footer help follows the hovered control and yields to status
  messages. Verify navigation and highlighting at both edges in a DAW.
- Workspace zoom uses a shared Visage subtree scale so the header and footer
  stay fixed. Verify zoomed faders, dropdowns, and drag interactions in both
  DAWs, including on a display with a different backing scale.
- Record has recovery, RAW export and a saved-take reveal action on macOS,
  Windows and Linux. Verify file manager integration in Linux and folder
  reveal after connected RAW capture and remote WAV export in a DAW.

Browser layout parity can be verified with the current controls. Public-room
authentication, a draggable Public / Recent split, and room selection feedback
stay in the separate browser follow-up.

### Rack follow-ups

- [x] Add shared pressed feedback for momentary buttons, including the rail
  Help buttons. Keep pressed feedback distinct from the selected toggle state.
- [x] Extend the compact header reveal zone across the unused top margin
  without intercepting the rack. Check slow and fast pointer movement near the
  native window title bar.
- [x] Keep the rack geometry fixed when a transient status appears in compact
  mode. Try a dismissible overlay, keep the horizontal scrollbar usable,
  and keep the audio-paused warning visible until processing resumes.
- [ ] Verify Local Sends, Remote Receive, and Tutorials disclosure in REAPER
  and Bitwig. They use the shared width transition. Check rapid reversals,
  scroll limits, reordering, and closing Tutorials from either pinned edge.
- [ ] Port the approved v61 Monitor Masters M (Monitor) and A (Audition)
  views and draggable split. Check gesture routing over the audition list.
- [ ] Review the v61 resizable Public Rooms / Recent Servers split before
  porting it. Keep the independent scrolling and 50/50 default.
- [ ] Audit rollover feedback against v61, including Add Send, Browse
  Servers, rail surfaces, and other interactive controls.
- [ ] Match the compact-mode header slide-in.
- [ ] Match the prototype’s upper limit on strip height at low zoom and
  verify settings remain reachable while open.
- [ ] Match the settings gear silhouette and square lower corners on
  channel headers.
- [ ] Verify Tutorials reveal at the right edge after expand animation,
  including low zoom and a rack full of open panels.

### Native rack follow-up — Add Send

- [ ] Review the Add Send workflow. Replace the upfront Mono / Stereo choice
  with a default that uses the next free stereo pair when available.
- [ ] Decide how to pick the next mapping when the previous send was mono or
  when only individual mono inputs remain. Keep explicit mono selection in
  Send Settings.
- [ ] Decide how Add Send communicates that no inputs remain, including whether
  to disable an exhausted action or offer a deliberate remap workflow.

### `0.4.x` onward — Session-driven reliability and interoperability

Use [#5](https://github.com/mrosenki/MrNinjam/issues/5) to run representative
sessions and create focused issues for reproducible defects. Prioritise
connection recovery, participant slot reuse, bus layouts, routing, timing,
capture, recovery, and legacy-client interoperability. Do not create speculative
large rewrites in place of observed, testable failures.

Minor versions may group larger product milestones. Compatible corrections and
refinements advance patch versions. Every installable milestone must keep the
CMake project version, CLAP descriptor, VST3 metadata, and package metadata in
sync while preserving the established IDs, parameter IDs, and supported
saved-state schema.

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
