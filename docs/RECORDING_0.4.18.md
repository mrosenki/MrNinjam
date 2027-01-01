# 0.4.18 recording lifecycle and Stop integrity

Historical test notes against 0.4.17. See the [0.4.19 follow-up](RECORDING_RELIABILITY.md#0419-recording-boundaries).
Apply the [storage and consent contract](RECORDING_RELIABILITY.md#storage-and-consent).
No new controls, storage display, arrangement features, protocol changes or
playback algorithm changes.

## Evidence and scope

- In the isolated encoder probe, one recorded clip followed by two unrecorded
  clips produced three Vorbis streams in one file in Normal, Voice and Session.
  Six archive files contained multiple streams. Some appended audio was audible.
  In the patched NJClient encoder, opening the next local file depends on
  config_savelocalaudio, while subsequent writes use the existing handle.
  FinishMultitrackCapture clears the setting, log and path without explicitly
  retiring every writer. Audit optional local WAV writers too.
- Starting mid-transmission can log a Session clip whose file was never
  opened. Twelve references were missing near startup across ten test archives.
  Local failure reproduced. Exercise remote download and delayed SESSION
  metadata separately. Capture this regression now, complete startup work in
  0.4.19. Never let a previous take write into a subsequent take.
- Four same-second isolated processes generated matching IDs. Regress both
  generated and incoming duplicates in 0.4.20. Do not rely on path uniqueness.
- Existing recorded-size scans exclude SessionCache but can include temporary
  RAW folders, metadata and partial files. SessionBytes counts connection writes,
  not all cached files on disk. Neither figure provides a retention inventory.
  Keep RAW is consulted at finalisation. Verify settings changes cannot lose
  a requested archive. Defer new storage indicators to the overview.

## Implementation order

1. Trace Record, Stop, output deselection, disconnect, suspension, channel
   removal and shutdown through NinjamBridge, MrNinjamNJClient, NJClient
   and the WAV workers. Identify every local and incoming writer, queued
   block, pending descriptor and export handoff owned by a take.
2. Associate accepted material with a take and boundary before asynchronous
   processing. Use processed frames for WAV and locally observed admission
   for incoming media. Sender project position is not a consent clock.
   Serialize transitions with the worker pipeline off the audio thread.
3. Stop rejects new permanent capture immediately. Drain only eligible data.
   A delayed descriptor can complete an eligible source only for its owner.
   Close and check every take-owned handle exactly once, including error
   paths. Detach archival writing independently of network and playback
   cache handles. Preserve the existing encoder stream and loop behaviour.
4. Publish success and permit export only after finalisation. On failure
   preserve eligible recovery material, report incompleteness and block
   automatic deletion. Never attach stale work to a later take.

## Regression gate

Use unique synthetic markers before, inside and after capture. Check decoded
audio as well as log entries, file identities, lengths, modification times,
digests and OGG logical streams. Allow codec delay in comparisons without
accepting post-stop markers. Baseline after finalisation, then check again
after continued transmission and close. Run each applicable case locally
and remotely in Normal, Voice Chat and Session, with RAW only, stems only,
both and mix enabled. Track results by OS, host, format and build.

- [ ] Record one clip, Stop, then transmit 40 more. Saved files remain
  byte-identical, with one stream per completed RAW clip.
- [ ] Stop before, on and after a clip boundary and with pending writes,
  late metadata and a stalled worker. No out-of-window audio or dangling
  references. A partial capture must be valid or explicitly incomplete.
- [ ] Rapid Record/Stop/Record, repeated Stop, folder changes and output
  changes preserve earlier files and never transfer ownership.
- [ ] Continue looping and receiving after Stop. Playback cache still grows
  when needed. Other participants hear uninterrupted transmission.
- [ ] DAW play/stop, seeks and loops do not split a take. Confirm local
  and remote alignment, Session replacements and smooth loop starts.
- [ ] With Keep RAW off, temporary sources survive through verified WAV
  export. With it on, RAW remains after close and later settings changes.
- [ ] Disconnect, remove a channel, change mode, suspend, unload and inject
  failed writes or close errors. Verify safe completion or recovery.
- [ ] Exercise concurrent instances in one root. Stopping one must leave
  the other's recording and cache operational.
- [ ] Run existing regressions and new boundary tests. Record remaining
  startup limitations separately. No public release with unresolved loss.
- [ ] Before DAW checks, request permission and specify required setup.
  Verify version consistency and package identity before distributing builds.

## Local validation

macOS Apple Silicon, 0.4.18. CLAP and VST3 bundle versions verified.
All 33 original CTest cases passed locally. Boxes above remain open where the full
host and output matrix has not been exercised.

- The offline archive test uses the real encoder in all three modes. It
  checks decoded 440 Hz content against an 880 Hz out-of-window marker,
  duration, a single Vorbis identification header, GUID presence, optional
  WAV length and exact bytes and modification times after 40 more clips.
  It covers a queued pre-Record block, repeated Stop, restart, partial
  encoding, mode change, removal, disconnect and failed media open.
- Incoming tests use byte markers to check Stop during a transfer, late
  data across restart and 40 unarmed downloads. Only Session writes the
  fixture playback cache. The connected test uses loopback peers, real
  audio, cache replay, output deselection with a paused worker, old packets
  on reconnect, transport restarts, export and interrupted take recovery.
- Stop rejects new archive writes before waiting for the control pipeline.
  A bounded drain handles queued local packets. The audio callback takes
  no new lock. Archive close is independent of network encoder lifetime.
  Incomplete material is protected from automatic stem cleanup. Export
  can still salvage usable sources. A partial Vorbis file may lack a
  decodable tail or placement information.
- Pending checks include the manual host matrix, Windows and Linux,
  disk-full and close-error injection and long-session Stop latency.
  Startup coverage and partial-clip representation remain 0.4.19 work.
  Take IDs are instance-local. They do not prevent filesystem collisions,
  duplicate incoming GUIDs or cross-process recovery races (0.4.20).
  Full export validation and cleanup protections remain release gates.

## Local follow-up to host testing

- **Reconnect during Record.** The local WAV folder can span several RAW
  archives. Using the same track number, scope and take timestamp for each
  archive let a later remote WAV replace an earlier one. Each successful
  archive start now advances a counter for this recording. The first
  segment keeps the original names. Subsequent segments use `remote-seg2`,
  `remote-seg3` and so on. The optional fourth line of `stem-recovery.txt`
  stores the segment. Older manifests default to segment one. Recovery
  cannot infer which segment survived an old overwrite. Export each old
  archive separately if the sources are available.
- **File ownership.** Automatic export and recovery use private staging
  directories and publish completed WAVs without replacing existing files.
  Publication failure preserves the RAW source. Separate remote files
  contain segment audio. They do not insert silence for the disconnected
  period or reconstruct a continuous timeline.
- **Voice Chat.** The receiver previously queued just two 128-frame packets
  per channel. A 512-frame callback exhausted both halfway through the
  block. The worker now budgets one host block plus one packet per channel
  within the queue limits. Loop splits retain the host block size. Playback
  still starts immediately. Late packets can still cause gaps.
- **Offline checks.** `mrninjam_reconnect_stems_test` keeps Record on across
  reconnect, checks earlier WAV bytes, simulates a destination collision
  and rebuilds missing stems from both archives. `mrninjam_voice_512_test`
  checks the live codec path with two Voice channels at 48 kHz. The existing
  pipeline test retains the 128-frame queue limit check.
- **Follow-up results.** All 35 CTest cases passed on macOS Apple Silicon.
  The connected pipeline reported zero callback allocations. A separate
  offline check used copies of the two Test 7 RAW archives, with segment two
  marked in the copied manifest. Four WAVs exported with no skipped clips.
  Rebuilding all four reproduced the same bytes, and the second pair matched
  the surviving host exports.
- **Voice replay.** A separate loopback experiment used seven two-second
  stereo Test 9 clips with simulated packet delivery. Of the 512-frame
  blocks with signal in the first half, 1,315 of 1,317 had silent second
  halves under the old queue limit. With the fix, one of 1,313 did, at
  the first clip change. Delivering the next clip 100 ms early removed
  the internal gap. Only the final half-block after source end was silent.
  These runs do not reproduce the original network timing. No playback
  delay was added to the plugin.
- **Host retest.** Repeat Tests 7 and 9 at 512 frames. Keep RAW and stems
  enabled for Test 7. Verify both sets of remote WAVs and one continuous
  set of local WAVs. For Test 9 monitor Voice at low volume alongside a
  Normal channel. Switch back to Normal and check both channels. Session
  first-pass coverage and loop-boundary clicks remain separate investigations.

## Reference cases

The [mixed log template](../src/tests/fixtures/session-reference/clipsort.log.in)
and [expected regions](../src/tests/fixtures/session-reference/expected.json)
preserve the REAPER 7.86 import observations with remapped IDs. Generate
two-second mono 48 kHz Vorbis tones at 300 through 1000 Hz in 100 Hz steps,
in log order. Store each as first-ID-character/ID.OGG beside clipsort.log.
Compare the Session and Normal import choices separately. Check the remote
10–12 s replacement, 10.5–11.5 s punch and 1.5 s source offset on return.
The resolver matched all 96,000 frames in the original probe. Retest the
synthetic archive natively and compare offline WAV exports in 0.4.21–22.
