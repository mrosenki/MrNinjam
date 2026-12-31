# MrNinjam current-editor test build

This development build contains MrNinjam CLAP and VST3 for the platform and
architecture described in `BUILD.txt`. Use the build that matches your DAW.
The [0.2.19 tester prerelease](https://github.com/mrosenki/MrNinjam/releases/tag/v0.2.19)
predates the native rack. Check `BUILD.txt` for the source revision when
comparing an archive with current documentation. Verify the SHA-256 checksum
against the matching .sha256 file when one is supplied.

Linux folder pickers require Zenity or KDialog.

## Install

Close the DAW and extract the archive. Move the intact plug-in files or bundles
to the appropriate folders:

| Platform | CLAP | VST3 |
| --- | --- | --- |
| macOS | `~/Library/Audio/Plug-Ins/CLAP` | `~/Library/Audio/Plug-Ins/VST3` |
| Windows | `C:\Program Files\Common Files\CLAP` | `C:\Program Files\Common Files\VST3` |
| Linux | `~/.clap` | `~/.vst3` |

Move older MrNinjam copies outside the DAW's plug-in scan paths, then reopen the
DAW and rescan. Linux builds may require the system Ogg and Vorbis runtime
libraries. This test package has no installer and has not been production
signed or notarized. Host or OS security checks may reject the plug-in.

## 0.4.18 recording checklist

Use disposable projects and synthetic signals. Check the version in both
hosts. Record the OS, DAW, plugin format, sample rate and block size.

- [ ] Send distinct tones before, during and after Record in Normal, Voice
  Chat and Session. Stop mid-clip and at boundaries. Keep transmitting for
  40 clips. Check closed RAW files for changes and listen for later tones.
- [ ] Try RAW alone, stems alone, both and Session mix. Verify retained RAW
  survives reopening. Check incomplete warnings and preserve any partials.
- [ ] Seek, loop, punch in and stop the DAW transport. Confirm one take,
  aligned WAVs, uninterrupted peer audio and Session replay after Record stops.
- [ ] Repeat with two instances sharing a folder. Stop one, reconnect and
  unload it. Verify the other still records and plays cached clips.
  See the [detailed acceptance plan](RECORDING_0.4.18.md).

## 0.4.17 routing checklist

Test on Windows, Linux or macOS in each format your DAW supports. Use a
fresh instance first. Work on a copy of older projects because the switch
from a single multichannel bus to stereo pairs may require repatching.

- [ ] Confirm the header shows 0.4.18. Open **DAW I/O** and compare the
  eight input and output pairs with the buses enabled in the DAW. The DAW
  controls activation. An active bus can still be unpatched. If any pair
  is unreported, the header shows 16 for that direction.
- [ ] Route distinct signals to main 1/2 and sidechain 3/4. Check each send
  meter independently. Where supported, test 5/6 and 15/16 in both directions.
- [ ] Try a mono route on channel 16. Disable an earlier pair in the host
  if possible and verify that the later route keeps its channel number.
- [ ] Open the input, monitor output and metronome output menus. Check that
  long lists show up to eight rows, scroll with the wheel or scrollbar,
  and reopen with the selected route visible.
- [ ] Save and reopen the project. Check both the assignments and the audio.
- [ ] Loop a Session Mode performance, listen for clicks at loop boundaries
  and disconnect. Check that temporary clips clear and saved takes remain.

## Reporting a test

Include the version, operating system, DAW version, and plug-in format in
feedback. Use sample data in public reports and omit passwords, server
addresses, recordings, and personal paths.

`BUILD.txt` links to the exact source revision. Build instructions and the
dependency lock are in that revision. The license and third-party notices
are included with the archive.
