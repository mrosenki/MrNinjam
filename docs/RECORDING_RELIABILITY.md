# Recording reliability contract

This document defines the development contract for issue #1. It separates a
user's recording request from output eligibility, active writing, finalisation,
and recovery so the editor never has to infer success from a selected toggle.

## Storage and consent

These are release acceptance criteria. See the [0.4.18 investigation and tests](RECORDING_0.4.18.md)
for known failures in 0.4.17. The [future overview](RECORDING_OVERVIEW.md)
will expose these distinctions without requiring users to understand codecs.

| User expectation | Examples | Lifetime |
| --- | --- | --- |
| Cached | Received Session clips, intermediate sources needed to create WAV stems | Release after the last legitimate use. Clean up on normal close. |
| Recorded or retained | Selected mix and stems, RAW when requested, explicitly exported media, future saved arrangements | Keep after close. Changing defaults or clearing caches must never delete them. |
| Awaiting recovery | An unfinished take or the only usable source of a failed export | Protect until recovery succeeds or the user explicitly discards it. Never sweep as abandoned cache. |

- Record admits new eligible audio for the chosen outputs. Stop closes that
  window. Starting Record never copies prior playback history into RAW.
  Playing a previously cached part through an armed RECORD path during the
  window can create a new WAV performance. This does not retain its source.
- Playback caching can continue with Record off. Transmission, playback,
  monitor mute and recording are separate. RAW captures eligible transmitted
  and subscribed received sources, including superseded Session performances.
  Monitor and Record mix mutes do not guarantee exclusion from RAW.
- Keep RAW session alone never starts recording. With it off, WAV stems
  may still need temporary RAW files. Decide retention per take and preserve
  that decision through finalisation and retries. Later preference changes
  cannot authorise deletion of an earlier retained take.
- Explicit export or future arrangement retention can preserve selected
  cached material independently of Record. Validate the durable copy or
  ownership transfer before releasing the source. Failure must leave the
  source available for retry. Never silently retain unrelated history.
- Preserve complete eligible RAW clips unchanged. For intersecting clips,
  exclude out-of-window samples, preserve placement and validate independent
  decoding and native import. Test trimming and re-encoding only where needed.
  Never byte-cut Vorbis or count missing files as successful capture. If
  safe representation is unavailable, report incomplete RAW and protect
  eligible recoverable material. Never silently widen the recording window.
- Require exclusive ownership and non-overwriting publication across hosts.
  Reserve files and directories atomically. Test concurrent same-name starts,
  duplicated instances, restored projects and simultaneous export/recovery.
  Hold readers through export. Recheck ownership before repair or removal.
  Never follow links outside managed storage or remove a parent folder.
- Generate independent clip IDs across processes. On incoming reuse, never
  truncate the existing source. Disambiguate by sender and transfer where
  possible, remap consistently in the local standard archive, and flag
  ambiguous input without replacing valid material.
- Before automatic removal require temporary status, closed writers, no
  readers, verified ownership, complete source accounting and successfully
  validated durable outputs. Check references, stream count, decoding,
  durations, offsets, gaps and output content. Preserve suspect sources.
  Exercise disk full, unavailable volumes, crashes and interrupted cleanup.
  A disconnected drive is not evidence of deletion.

## 0.4.19 recording boundaries

| Scenario | What to expect |
| --- | --- |
| Local Session send already playing when Record starts | The archive starts at the first admitted PCM block. The local Session log uses the adjusted project position and recorded duration. |
| Stop during a local transmission | The recording worker finishes the admitted samples. Transmission continues on the original encoder. Complete clips use the original encoded bytes. |
| Local Normal or Voice send already mid-clip at Record | The worker saves the admitted tail separately. The interval log lacks a start offset, so the tail stays unindexed and the take is marked incomplete. |
| Incoming transfer already in progress at Record | Earlier playback data stays in the cache. If more bytes arrive, the archive reports an incomplete take. The remaining encoded bytes alone cannot reconstruct a standalone clip. |
| Stop before incoming Session transfer or placement finishes | Preserve the available file for recovery. Omit the unresolved Session entry and report incomplete. Later placement cannot amend a closed take. |
| Incoming clip uses a local file ID | Create the incoming OGG exclusively under a fresh archive ID and log that ID. Keep the network and playback IDs unchanged. |

For aligned local clips, a second encoder on the worker follows the same
samples while archiving. It supplies a final tail on Stop only if previously
written bytes match. A mismatch leaves the source incomplete. This costs
extra encoding work during recording. Test CPU headroom with multiple
sends. No encoding, file operations or allocation were added to the audio
callback.

The local regression suite checks decoded marker content, streamed stereo
duration, metadata arrival order, echoed clip IDs and late loop positions.
Native partial import, cross-host load and real transport behaviour still
need [host testing](TEST_BUILD.md#0419-recording-checklist). These checks do
not establish full media validity, concurrent instance isolation or safe
recovery in every failure case.

## 0.4.18 implementation boundary

Stop retires the current archive before WAV export. A partial transfer,
unfinished encoder stream, unresolved incoming descriptor or detected writer
failure can produce **Recording incomplete**. Preserve the source folder.
Session playback caching continues independently. A later Record starts with
a new writer identity. The full storage contract above remains a release gate.
See [test results and remaining risks](RECORDING_0.4.18.md#local-validation).

## Session Mix WAV lifecycle

| State | Meaning | Required UI treatment |
| --- | --- | --- |
| Idle | No capture has been requested or attempted. | Ready when an output is selected. |
| Starting | The output directory, partial file, WAV header, and writer are being prepared. | Starting; do not claim recording yet. |
| Recording | The partial WAV is open and the writer accepts audio frames. | Recording. Intentional digital silence remains valid audio. |
| Finalizing | New frames are rejected while queued frames drain and the WAV header and rename complete. | Finalizing; do not claim saved yet. |
| Completed | Finalization and the collision-safe rename succeeded. | Saved. |
| Recoverable | Writing, checkpointing, close, or rename failed after a partial capture was created. | Recording incomplete; retain and expose recovery. |
| Failed | Capture could not start, for example because the sample rate or destination was invalid. | Recorder unavailable with the actionable recorder status. |

A failed start is attempted once per explicit recording request. It must not be
retried continuously by the main-thread pump because repeated retries can hide
the original failure and create multiple files. Turning the request off and on,
changing the recording destination, or re-enabling Session Mix WAV permits a
new attempt.

Session Mix WAV is eligible whenever it is selected and DAW audio processing is
running. It may record local-only, remote-only, mixed, or deliberately silent
material. A live server connection and a configured local send are therefore
not eligibility requirements.

## Other recording outputs

- Local WAV stems require DAW processing and at least one enabled local input
  route. A missing route is an unavailable configuration, not a silent stem.
- Local and remote WAV stems from one recording share a flat capture folder.
  Sortable filenames identify their local/remote scope, capture timestamp,
  participant, and channel so the set can be imported directly into a DAW.
- Remote RAW/remix capture requires an active NINJAM connection because its
  source material is written by the network client.
- RAW metadata must include interval timing and remote-track records alongside
  the captured OGG files. Both interval-mode and session-mode clipsort records
  are valid import/export sources.
- Selecting outputs only expresses intent. The global RECORD control is active
  only after at least one selected output has entered its active capture state.
- Exporting previously captured RAW material is a separate finalisation job and
  must not be presented as live recording. Remote stem writers retain a
  `.partial` suffix until finalisation succeeds, and the editor reports
  Exporting until every selected recording output is actually complete.

## Failure and recovery rules

- Output directory and initial file/header creation must succeed before a
  recorder becomes active.
- Clean stop drains queued frames, checkpoints the header, closes the partial,
  renames it to the final WAV, and removes its metadata sidecar.
- A partial is retained after a write, checkpoint, close, or rename failure.
  Recovery remains an explicit user action.
- Empty and silent captures are structurally valid when the user deliberately
  requested them; content is not used as a proxy for eligibility.
- Audio-thread callers only close the input gate and request finalisation. File
  I/O and thread joining remain outside the real-time callback.

## Recover an interrupted take

1. Open **Recover Incomplete Recordings** in the Record panel. The initial scan
   uses the instance’s recording folder, shown as **Recording Folder (Default)**
   when you haven’t chosen a custom location. If the take was
   saved elsewhere, use **Scan folder…** and select the folder that contains
   the take. This leaves your recording folder unchanged.
2. Choose **Recover Recording** for one WAV. Check several rows and choose
   **Recover Selected**, or leave the boxes clear and choose **Recover All**.
   The same action repairs unfinished session mix and local stem WAVs and
   rebuilds missing remote stems from the saved `.ninjam` clips.
3. Recovered WAVs appear in the same list. Use **Open Folder** beside a file
   to find it. Rebuilt remote stems use the original stem folder, sample rate
   and bit depth. The results list
   the timestamp and reason for each missing or unreadable clip under its stem.

Recovery preserves existing WAVs and the RAW source folders. For older takes,
automatic remote recovery needs an unambiguous match to the original stem
folder and a readable local WAV to identify its format. If the scan finds
nothing it can recover, you can still use **Open .ninjam folder…** in the Record
panel’s RAW NINJAM Session Exporter to export a saved session manually.

WAV stems saves the RAW NINJAM clips received from the server during a
connected take. If the DAW or plug-in crashes or is force-quit before export
finishes, you may find a `.ninjam` folder in your recording folder even with
**Keep RAW session** off. It contains the source clips that made it to disk
before the interruption, which recovery uses to rebuild remote stems.

**Keep RAW session** retains those clips after a successful automatic export
for later re-export. The manual RAW exporter uses the same stem renderer and
writes **Stem gaps.txt** in its output folder when clips are skipped in an
otherwise successful export.

The automated recorder suite owns lifecycle, invalid-destination, format,
finalisation, restart, shutdown, partial-recovery, and output-structure checks.
Focused DAW validation remains required for host suspension and visible failure
reporting.

## Session Mode playback

In Local Sends, open Send Settings and select Session Mode. The mode applies
immediately. Normal uses the room interval and Voice Chat plays as soon as
possible. Session Mode places clips at their original DAW timeline positions.

1. Connect both participants. Agree on the same timeline start and backing
   track. Each DAW controls its own transport.
2. Play a part from 00:00 to 00:15 in the sending DAW with the send enabled.
3. Allow the clips to arrive, then play that range in the receiving DAW.
   Check the remote monitor level and routing. Remote meters follow playback.
   A stopped transport or a playhead outside the received part can be silent.

Neither participant needs to record. To save a RAW take, select **Keep RAW
session** and start recording before the performance. Playback storage is
temporary. Starting a recording does not import earlier cached parts.

When a replacement arrives during playback, the receiver finishes the
current clip. Replay the edited range to hear the replacement. For a clean
start, park the receiving transport at the desired position before pressing
Play. A jump to an unprepared position can still take time to decode.

If a REAPER instrument crackles when you unmute its track, try clearing
**Preferences → Audio → Mute/Solo → Do not process muted tracks** on the
sending computer. This keeps processing active while muted and can increase
CPU use. It resolved the unmute noise in a REAPER-to-Bitwig test.

### Recording a received part

**Session mix WAV** captures the RECORD mix as the DAW processes audio.
To include a received Session Mode part, start recording in MrNinjam and
play through that part on the receiving timeline. Incoming clips can still
reach RAW storage and remote WAV stems while the transport is stopped.
Normal and Voice Chat channels do not require timeline playback, provided
the host keeps processing audio.

With **WAV stems** on, start recording after connecting and subscribing to
the Session Mode channels. The stem folder can contain two versions of a part.

- Import **session-playback** WAVs alongside the local stems and mix at the
  same start position. Each follows the receiving DAW's playback, including
  seeks, repeated sections and silence while stopped. These stems use RECORD
  levels before monitor adjustments or Live Send attenuation. They can include
  earlier cached material played during the take. Up to 32 subscribed Session
  Mode channels present at the start of the take get separate playback files.
- The **remote** WAVs come from clips received during the take. They can
  differ in length and content from playback. Use them to access the incoming
  material separately. Avoid layering both versions of the same part.

When a host suspends audio callbacks, live WAV files pause together. Only
processed frames are recorded. Re-exporting RAW clips cannot recreate your
transport moves or the exact playback mix.

For a correction, replay just 00:05–00:10 on the sender after sending
00:00–00:15. Once transferred, the new section replaces those five seconds
on the receiving timeline. The earlier and later sections remain audible.
This does not rewrite a previously recorded mix WAV.

### Temporary audio and disk space

Under **Record → Session playback storage**, **Use recording folder** is
on by default. MrNinjam creates a temporary `SessionCache` subfolder inside
the recording folder. On a fresh Mac installation this resolves to
`~/Library/Application Support/MrNinjam/recordings/SessionCache`.

Both paths are read-only. Select text and press Cmd+C on macOS or Ctrl+C
on Windows and Linux to copy it. Use the folder buttons to choose paths.

Turn off **Use recording folder** to use the last custom playback folder.
The first time, choose a folder or cancel to keep following the recording
folder. Turn the switch back on to dim the saved custom path and disable
its picker. You can still copy the path. Each plugin instance has its own setting.
Save the project to remember it. The project stores a reference to the
custom playback folder on this computer. If that reference is missing,
MrNinjam follows the recording folder. Projects from 0.4.5 and earlier
start in that mode too. Choose any custom playback folder again per instance.

Changes apply immediately until the first clip arrives.
After that, the panel shows where existing clips remain until disconnect.
The new playback folder takes effect when you reconnect.

The recording folder readout totals MrNinjam session mixes, stems and RAW
sessions, including incomplete takes. It excludes temporary playback files.
The playback readout counts this connection’s cache. Both show free space on
their respective drives. Sizes update periodically in the background.

Allow roughly 58 MB per hour per incoming channel at a continuous 128 kbps.
If writes fail, check free space, permissions and drive availability. Choose a
writable folder before reconnecting. Missed audio may need to be sent again.

Each connection uses a separate temporary directory. Disconnecting removes
its clips. A crash can leave temporary audio on disk until another Session
Mode clip arrives using the same storage location. Do not move or delete an
active cache. It is separate from saved recordings and has no clipsort.log.
The recovery wizard looks for interrupted takes and their RAW sources.
