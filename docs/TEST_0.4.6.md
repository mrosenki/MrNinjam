# MrNinjam 0.4.6 • Windows and Linux preview

Thanks for testing! Please use a spare project. One DAW and one format are
enough to start. If you can, repeat with the other format or a second DAW.

## What's changed since 0.4.0

- Session Mode plays received parts at their original timeline positions with
  recording and Keep RAW off. Session Mode and Voice Chat apply immediately.
- Each instance can follow its recording folder or remember a separate
  playback folder. The Record panel shows cache size, recording size and free space.
- Recording and playback paths are selectable for copying. Folder pickers,
  the Record panel layout and the linked tutorial have been updated.

If you tried 0.4.1–0.4.5, choose your custom playback folder again once per
instance. On Linux, install Zenity or KDialog for the folder pickers.

## Start here • one computer

- [ ] Load CLAP or VST3 and confirm 0.4.6. Open Record. Session playback
  storage and Recovery & export should be visible without toggling anything.
- [ ] Choose a recording folder. Copy the path with Ctrl+C. With Use recording
  folder on, only the custom path and picker should be dimmed.
- [ ] Turn it off and choose different custom folders in two instances. Save
  and reopen the project. Each should remember its own folder. Toggle on and
  off again to check that the custom choice survives.
- [ ] Record a short local input with Session mix WAV and WAV stems enabled.
  Stop, reveal the files and play them. The file manager should open without
  a crash. Open Recover Incomplete Recordings and try Scan folder on an empty
  test folder. Your recording destination should stay unchanged.

## With a partner • both running 0.4.6

- [ ] Refresh Server Browser and join the same room. Agree on a timeline
  start. Keep recording and Keep RAW off. Set the sender to Session Mode.
- [ ] Send 0–15 seconds of recognisable audio, then stop. Allow time for
  transfer. Play 0–15 seconds in the receiving DAW. Check timing and meters.
- [ ] Send a different sound just from 5–10 seconds. Replay all 15 seconds.
  Only the middle should change. Swap roles if possible.
- [ ] On the receiver, record a Session mix WAV while playing through the
  part. Stop recording and replay. The WAV should contain the part and
  timeline playback should still work. With transport stopped, received
  clips can reach stems while the Session Mode part is silent in the mix.
- [ ] During a new transmission, record WAV stems with Keep RAW enabled.
  Stop recording. Export the saved .ninjam folder and try Open Folder.
  Report unexpected silence, gaps or timing differences.
- [ ] Change the playback folder after receiving clips. Playback should
  continue until disconnect. Reconnect and send again. Check that new clips
  use the new folder, old temporary clips are cleared and saved WAVs and RAW
  remain. Cache size should exclude permanent recordings.

## Optional • Live Send regression check

- [ ] Switch to Normal and send a steady signal. Have the receiver record
  while you drag the cyan triangle down to mute, then double-click to reset.
  Their monitor should go quiet and return. Their recording, your SEND meter
  and your own monitor should stay steady.

## Send back

Please mark each check Pass, Fail or Skipped. Include Windows version or
Linux distribution and desktop, DAW version, CLAP or VST3, and which side
sent or received. For failures, include steps, expected and actual results,
and whether it happens again. Redact personal paths, credentials, server
addresses and participant names from reports and screenshots.
