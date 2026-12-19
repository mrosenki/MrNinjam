# MrNinjam current-editor test build

This development build contains MrNinjam CLAP and VST3 for the platform and
architecture described in `BUILD.txt`. Use the build that matches your DAW.
The [0.2.19 tester prerelease](https://github.com/mrosenki/MrNinjam/releases/tag/v0.2.19)
predates the native rack. Check `BUILD.txt` for the source revision when
comparing an archive with current documentation. Verify the SHA-256 checksum
against the matching .sha256 file when one is supplied.

For 0.4.6, use the [Windows and Linux changelog and checklist](TEST_0.4.6.md).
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

## Reporting a test

Include the version, operating system, DAW version, and plug-in format in
feedback. Use sample data in public reports and omit passwords, server
addresses, recordings, and personal paths.

`BUILD.txt` links to the exact source revision. Build instructions and the
dependency lock are in that revision. The license and third-party notices
are included with the archive.
