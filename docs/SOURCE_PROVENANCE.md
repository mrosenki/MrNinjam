# Source provenance inventory

## Project-authored material

Copyright © 2026 Micah Rosenkind. The copyright owner has confirmed that the
MrNinjam material listed in this section is an independently authored
personal project and that the owner has authority to license it under
GPL-3.0-or-later. This statement excludes all third-party code and assets.

| Area | Paths | Migration treatment |
| --- | --- | --- |
| Core and state | `include/mrninjam/core/`, `src/core/` | Exported from the reviewed `0.1.132` baseline |
| Plug-in adapter | `include/mrninjam/format/`, `src/format/clap/` | Exported unchanged except configurable dependency paths |
| UI/controller | `include/mrninjam/ui/`, `src/ui/` | Exported from the baseline |
| Production editor | `include/mrninjam/ui/visage/`, `src/ui/visage/`, `src/ui/editor_shell_visage.cpp` | Exported from the prototype tree, renamed, and made the sole production UI |
| Standalone UI harness | `tools/ui_harness/` | Retained as optional development and layout-validation tooling |
| Tests | `src/tests/` | Exported from the baseline |
| Build/tooling | `CMakeLists.txt`, `cmake/`, `scripts/`, workflow files | Exported then revised for locked independent dependency preparation |
| Documentation | `README.md`, `docs/` | Rewritten for the clean source line |
| Integration patches | `patches/` | Project modifications against exact locked third-party revisions |

The project-authored material is covered by the root licence subject to any
file-specific notice. It does not include the upstream material represented by
the integration patches.

## Incorporated or modified third-party code

- NINJAM `njclient` is GPL-2.0-or-later. The project patch changes
  `njclient.cpp` and `njclient.h` and records the modification and date.
- The same patch changes `WDL/rng.cpp` to serialize the process-global RNG
  state for concurrent plug-in instances and records the MrNinjam modification
  date, 2026-11-09. WDL/JNetLib files retain their permissive
  source notices.
- The Visage patch changes styling constants in
  `visage_widgets/text_editor.cpp`; the upstream Vital Audio notice remains.
- CLAP, clap-wrapper, bundled fmt, the PreSonus extension, and the VST3 SDK
  retain their upstream terms.
- The Visage graphics link graph includes FreeType, bgfx, bx, bimg, and bimg's
  compiled third-party codec/image sources. The reviewed inventory is in
  `THIRD_PARTY_NOTICES.md`.

Patches are applied only to disposable build-owned copies. Locked dependency
checkouts remain pristine.

## Separately obtained build dependencies

Third-party source is not vendored into the approved snapshot.
`dependencies.lock` declares the direct source repositories and immutable
commits. `scripts/fetch_dependencies.sh` and its PowerShell counterpart
create ignored checkouts under `deps/` and `external/`.

The VST3 SDK, bgfx.cmake, and FreeType parents contain nested sources whose
revisions are verified by the fetch scripts and documented in
`docs/DEPENDENCIES.md`. System or package-manager Ogg/Vorbis resolution is
still provisional; direct Xiph pins are documented as the next technical task
but have not been added to the lockfile or build.

## Bundled fonts, icons, and generated resources

The pinned Visage source embeds these fonts into the plug-in:

| Asset | SHA-256 | Provenance and licence |
| --- | --- | --- |
| `visage_graphics/fonts/Lato-Regular.ttf` | `ea8979c22cf1d830e3ff939aadd49cc4d78c851e3cb59d2aa95ea10ee752d5d1` | Lato Regular 1.104; copyright 2010-2011 tyPoland Lukasz Dziedzic; OFL 1.1; Reserved Font Name "Lato" |
| `visage_graphics/fonts/DroidSansMono.ttf` | `12b552de765dc1265d64f9f5566649930dde4dba07da0251d9f92801e70a1047` | Droid Sans Mono 1.00; digitized data copyright 2007 Google Corporation; Apache-2.0 |
| `visage_graphics/fonts/linux/Twemoji.Mozilla.ttf` | `6d90152ee0d29e82fe2a87793af5aa4b7ad13e6538360889e141e81ed299ee8e` | Mozilla twemoji-colr v0.7.0 release asset; code/font work Apache-2.0; incorporated Twemoji artwork CC BY 4.0 |

The project mixer additionally embeds
`visage/examples/fonts/Lato-Regular.ttf`; it is byte-for-byte identical to the
Lato file listed above. The unused Droid copy in `examples/fonts/` is likewise
identical to the core Droid asset, but Visage example targets are disabled.
Other fonts found inside ignored bgfx and VSTGUI example trees are not built
or packaged by MrNinjam.

The native editor also embeds the unmodified Lato Bold from
[Google Fonts revision 7085eb8](https://github.com/google/fonts/tree/7085eb89a950e85db5b166b7a58d414544b4140c/ofl/lato).
The tracked file is `third_party/fonts/Lato-Bold.ttf` with SHA-256
`8a0aace75d33794eece4b28187bfc1df0bbd2888b5d8a56e01788c8d65d16be1`.
Its upstream OFL notice is retained in `third_party/licenses/Lato-Bold-OFL-1.1.txt`.

The Visage-provided fonts, icons, shader sources, and tools are not tracked in this
repository; they are material in the separately fetched pinned Visage
checkout. Visage embeds `check_circle.svg`, `menu.svg`, and `x_circle.svg`. No
separate notices were found next to those files, and `menu.svg` says it was
generated by IcoMoon. Their exact upstream origin and any notice beyond the
Visage repository licence remain unresolved before official binary
distribution. Visage's prebuilt host `shaderc` executables are build tools
rather than packaged plug-in files, but their provenance and integrity also
remain to be documented for trusted, reproducible official builds. These
items do not restrict publication of the tracked source-only repository.

## Ogg/Vorbis source-publication boundary

The repository contains build discovery and proposed source revisions for
Ogg/Vorbis, but no codec source or compiled library. The current package-manager
resolution is not a reproducible cross-platform binary policy and the inspected
macOS archives do not establish the declared macOS 11 deployment target. Those
are official-binary build and compatibility requirements, not restrictions on
publishing the project source.

## Excluded provenance

The historical Git graph, private tutorial, phase reports, recordings, logs,
crash reports, connection settings, packaged plug-ins, build caches, generated
renders, dependency worktrees, and operating-system metadata are excluded from
the proposed initial snapshot. The historical project remains an evidence
archive and is not a source or build dependency.
