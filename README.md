# MrNinjam

MrNinjam is a cross-platform NINJAM client that runs inside a DAW. Its
native plugin implementation is CLAP; the same implementation is packaged as
VST3 through clap-wrapper.

The canonical repository is <https://github.com/mrosenki/MrNinjam>.

The 0.4.19 development build includes the native rack, Live Send and
[Session Mode playback independent of recording](docs/RECORDING_RELIABILITY.md#session-mode-playback).
GitHub Actions produces CLAP and VST3 test packages for Windows x64, Linux x64,
and macOS Apple Silicon. See the [test build instructions](docs/TEST_BUILD.md)
for installation and the [recording checklist](docs/TEST_BUILD.md#0419-recording-checklist)
for feedback.

**Session playback** follows your local DAW timeline. When a remote strip
shows **SESSION · Play DAW**, start your transport over a passage the other
musician has sent. A clip that arrives after the playhead may be heard in
full on the next pass. Recording is optional.

If MrNinjam reports **Recording incomplete**, keep the recording folder
for recovery, even if the WAVs sound fine. See [RAW recording boundaries](docs/RECORDING_RELIABILITY.md#0419-recording-boundaries).

The [GitHub Releases page](https://github.com/mrosenki/MrNinjam/releases)
currently offers the 0.2.19 tester prerelease. Its archives predate the native
rack and the features described here.

Open **DAW I/O** to inspect the eight stereo input and output pairs.
The header counts active channels when the host reports every pair in
that direction. Otherwise it shows the capacity of 16. Check the DAW for
actual patching. Mono and stereo assignments remain available. Long menus
show up to eight rows and scroll to the selected route when reopened.
Check the routing on a copy of older projects before saving them.

On Linux, install **Zenity** or **KDialog** to use the folder pickers.

Current product milestones and issue order are maintained in the
[active development roadmap](docs/DEVELOPMENT_ROADMAP.md). Packaging and
distribution gates are maintained separately in the
[binary release roadmap](docs/public_release_roadmap.md).

## Implemented product

- NINJAM connection, authentication, timing, reconnect, chat, and session
  status, with explicit consent for server-provided licence agreements.
- Configurable DAW input routes with independent SEND and local MONITOR state.
- Live Send attenuation and mute for compatible listeners, with controls for
  individual sends and All Sends. Transmitted audio and recording levels are
  preserved.
- Remote-participant RECORD and MONITOR paths with gain, pan, mute, solo,
  routing, metering, and clip indication.
- A full monitor mix plus isolated session-return outputs for DAW routing.
- Session-mix and native NINJAM multitrack capture, interrupted-recording
  [recovery](docs/RECORDING_RELIABILITY.md#recover-an-interrupted-take), RAW session import, and WAV stem export.
- A Visage editor shared by the CLAP implementation and VST3 wrapper.
- Versioned per-instance DAW project state, including connection identity and
  recording location; passwords remain outside project state.

The product is a plugin, not a standalone client. Video, mastering, automatic
loudness processing, and additional plugin formats are outside the current
scope. See [Product Scope](docs/PRODUCT_SCOPE.md).

## Source layout

- `include/` — public project headers.
- `src/` — shared core, NINJAM bridge, production UI, CLAP adapter, and tests.
- `tools/ui_harness/` — optional standalone harness for production UI layout
  and interaction checks.
- `cmake/` — build helpers, including build-owned dependency patch staging.
- `patches/` — reviewed NINJAM and Visage integration patches.
- `scripts/` — dependency preparation, builds, tests, and artifact checks.
- `docs/` — architecture, build, licensing, validation, and roadmap.
- `third_party/licenses/` — retained third-party licence texts and notices.

Dependency source checkouts and build products are intentionally absent from
the source snapshot.

## Build outline

Prepare the exact locked dependency revisions, then configure and verify a
release build:

```bash
./scripts/fetch_dependencies.sh
./scripts/verify.sh Release
```

The fetch script creates ignored checkouts under `deps/` and `external/`. It
will verify, but never reset or overwrite, an existing checkout. CMake copies
NINJAM and Visage into the build directory before applying project patches, so
the locked dependency checkouts remain pristine.

See [Build and validation](docs/BUILD.md) for platform requirements and manual
commands. Exact source pins and provenance are in
[Dependencies and provenance](docs/DEPENDENCIES.md) and the
[Source provenance inventory](docs/SOURCE_PROVENANCE.md).

After verification, use the
[development installation and DAW smoke workflow](docs/DAW_TESTING.md) to
install local builds in per-user CLAP/VST3 locations for REAPER and Bitwig.

## Status and compatibility

The permanent product identities are the CLAP ID
`io.github.mrosenki.mrninjam` and VST3 CID
`CF3108E94031432BAEC75E1A03E0978F`. Parameter IDs remain stable. Development
build identities and settings from before the public MrNinjam identity are not
supported or carried forward.

The generated bundles are `MrNinjam.clap` and `MrNinjam.vst3`. Hosts may require
a rescan after installing a new development build.

Current automated, validator, and hands-on evidence is summarized in
[Validation](docs/VALIDATION.md).

## Licence

Copyright © 2026 mrosenki. Except where otherwise indicated, original
MrNinjam material is licensed under the GNU General Public License,
version 3 or (at your option) any later version. See [LICENSE](LICENSE) and
[Licensing](docs/LICENSING.md). Third-party code and assets retain their own
terms as listed in [Third-party notices](THIRD_PARTY_NOTICES.md).

The source may be used, modified, and redistributed under the GPL and the
applicable third-party terms. Test archives are available as a prerelease.
The first supported binary release is tracked in the
[Binary release roadmap](docs/public_release_roadmap.md), which covers package
notices and Corresponding Source.
