#!/bin/sh
# Pack a ready-to-install Hydra for one platform: the CLI, its libraries, the
# installer and the prebuilt helpers, in hydra-VERSION-PLATFORM.tar.gz.
#
# Usage: scripts/package-release.sh PLATFORM BINDIR OUTDIR
#   PLATFORM  linux-x86_64, linux-aarch64, macos-arm64 or macos-x86_64
#   BINDIR    holds hydra-{core,tui,fleet}-PLATFORM (scripts/build-fleet-static.sh)
#
# Prints the package's path. install.sh in the package installs it without a
# compiler; get-hydra.sh downloads, checks and installs it.
set -eu

usage() {
    echo 'Usage: package-release.sh linux-x86_64|linux-aarch64|macos-arm64|macos-x86_64 BINDIR OUTDIR' >&2
    exit 2
}
[ "$#" -eq 3 ] || usage
platform="$1" binaries="$2" out="$3"
# As uname -s and uname -m print it: install.sh compares it with the computer.
case "$platform" in
    linux-x86_64|linux-aarch64) uname="Linux ${platform#linux-}" ;;
    macos-arm64|macos-x86_64) uname="Darwin ${platform#macos-}" ;;
    *) usage ;;
esac
root="$(cd "$(dirname "$0")/.." && pwd)"
version="$(sed -n 's/^HYDRA_VERSION="\([^"]*\)"$/\1/p' "$root/bin/hydra" | sed -n 1p)"
[ -n "$version" ] || { echo 'Error: cannot read the version from bin/hydra' >&2; exit 1; }
commit="$(git -C "$root" rev-parse HEAD 2>/dev/null || echo "hydra-$version-source-tree")"

sha256_of() {
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum "$1" | awk '{print $1}'
    else
        shasum -a 256 "$1" | awk '{print $1}'
    fi
}

work="$(mktemp -d "${TMPDIR:-/tmp}/hydra-package.XXXXXX")"
trap 'rm -rf "$work"' 0
trap 'exit 130' INT
trap 'exit 143' HUP TERM
name="hydra-$version-$platform"
tree="$work/$name"
mkdir -p "$tree/bin" "$tree/lib" "$tree/native" "$tree/scripts" "$tree/release" "$tree/docs/licenses"
cp "$root/install.sh" "$root/uninstall.sh" "$root/LICENSE" "$tree/"
cp "$root/bin/hydra" "$tree/bin/"
cp "$root"/lib/*.sh "$tree/lib/"
cp "$root/scripts/install-fleet.sh" "$tree/scripts/"
cp "$root/release/fleet-assets.tsv" "$tree/release/"
cp "$root/docs/licenses/json-c.txt" "$tree/docs/licenses/"
for helper in core tui fleet; do
    source="$binaries/hydra-$helper-$platform"
    [ -f "$source" ] || { echo "Error: missing $source; run scripts/build-fleet-static.sh" >&2; exit 1; }
    target="$tree/native/hydra-$helper"
    cp "$source" "$target"
    chmod 755 "$target"
    printf '%s  hydra-%s\n' "$(sha256_of "$target")" "$helper" > "$target.sha256"
    printf '%s\n' "$uname" > "$target.platform"
    printf '%s\n' "$commit" > "$target.source"
    case "$platform" in
        linux-*) echo 'statically linked' > "$target.dependencies" ;;
        *) echo 'macOS system libraries only' > "$target.dependencies" ;;
    esac
done
mkdir -p "$out"
# COPYFILE_DISABLE keeps macOS tar from adding ._ files.
COPYFILE_DISABLE=1 tar -cf "$work/package.tar" -C "$work" "$name"
gzip -n "$work/package.tar"
mv "$work/package.tar.gz" "$out/$name.tar.gz"
chmod 644 "$out/$name.tar.gz"
printf '%s\n' "$out/$name.tar.gz"
