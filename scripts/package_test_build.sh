#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 2 ]]; then
  printf 'Usage: %s <built plugin directory> <output directory>\n' "$0" >&2
  exit 2
fi

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
plugins="$(cd "$1" && pwd)"
mkdir -p "$2"
output="$(cd "$2" && pwd)"
version="$(sed -nE 's/^project\(MrNinjam VERSION ([0-9]+\.[0-9]+\.[0-9]+) .*/\1/p' "$root/CMakeLists.txt")"
test -n "$version"

case "$(uname -s)" in
  Darwin) platform=macOS ;;
  Linux) platform=Linux ;;
  MINGW*|MSYS*|CYGWIN*) platform=Windows ;;
  *) printf 'Unsupported build platform\n' >&2; exit 1 ;;
esac
case "$(uname -m)" in
  x86_64|amd64) arch=x64 ;;
  arm64|aarch64) arch=arm64 ;;
  *) printf 'Unsupported build architecture\n' >&2; exit 1 ;;
esac

name="MrNinjam-${version}-${platform}-${arch}-test"
staging="$(mktemp -d)"
trap 'rm -rf -- "$staging"' EXIT
package="$staging/$name"
mkdir -p "$package/third_party"

for format in clap vst3; do
  bundle="$(find "$plugins" -name "MrNinjam.$format" -print -quit)"
  test -n "$bundle"
  cp -R "$bundle" "$package/"
  if [[ "$platform" == macOS ]]; then
    packaged_bundle="$package/MrNinjam.$format"
    if ! codesign --verify --deep --strict "$packaged_bundle" 2>/dev/null; then
      codesign --force --sign - "$packaged_bundle"
    fi
    codesign --verify --deep --strict "$packaged_bundle"
  fi
done
cp "$root/LICENSE" "$root/THIRD_PARTY_NOTICES.md" "$root/CHANGELOG.md" "$package/"
cp -R "$root/third_party/licenses" "$package/third_party/"
cp "$root/docs/TEST_BUILD.md" "$package/INSTALL.md"
printf 'Version: %s\nPlatform: %s %s\nSource: https://github.com/mrosenki/MrNinjam/tree/%s\n' \
  "$version" "$platform" "$arch" "$(git -C "$root" rev-parse HEAD)" > "$package/BUILD.txt"

if [[ "$platform" == Linux ]]; then
  archive="$name.tar.gz"
  (cd "$staging" && cmake -E tar czf "$output/$archive" --format=gnutar "$name")
else
  archive="$name.zip"
  (cd "$staging" && cmake -E tar cf "$output/$archive" --format=zip "$name")
fi
(cd "$output" && cmake -E sha256sum "$archive" > "$archive.sha256")
if [[ -n "${GITHUB_OUTPUT:-}" ]]; then printf 'name=%s\n' "$name" >> "$GITHUB_OUTPUT"; fi
printf 'Packaged %s\n' "$archive"
