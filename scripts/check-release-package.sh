#!/bin/sh
# Install a release package the way a user does, with get-hydra.sh, and use it.
#
# Usage: scripts/check-release-package.sh PLATFORM DIR
#
# DIR holds hydra-VERSION-PLATFORM.tar.gz (scripts/package-release.sh). Linux
# packages are installed in containers with glibc and with musl that have no compiler
# and no JSON-C; macOS ones on this Mac, Intel ones through Rosetta.
set -eu
[ "$#" -eq 2 ] || { echo 'Usage: check-release-package.sh PLATFORM DIR' >&2; exit 2; }
platform="$1"
root="$(cd "$(dirname "$0")/.." && pwd)"
packages="$(cd "$2" && pwd)"

work="$(mktemp -d "${TMPDIR:-/tmp}/hydra-check-package.XXXXXX")"
trap 'rm -rf "$work"' 0
trap 'exit 130' INT
trap 'exit 143' HUP TERM
mkdir -p "$work/releases/latest/download"
cp "$packages"/hydra-*-"$platform".tar.gz "$work/releases/latest/download/"
(
    cd "$work/releases/latest/download"
    if command -v sha256sum >/dev/null 2>&1; then sha256sum ./*.tar.gz; else shasum -a 256 ./*.tar.gz; fi |
        sed 's|\./||' > SHA256SUMS
)
cp "$root/get-hydra.sh" "$work/"

# Runs where the package is installed: $1 is the directory prepared above.
cat > "$work/use.sh" <<'EOF'
set -eu
HOME="$(mktemp -d)"
export HOME
unset HYDRA_ROOT HYDRA_HOME HYDRA_FLEET_BIN HYDRA_TUI_BIN HYDRA_CORE 2>/dev/null || true
HYDRA_RELEASES_URL="file://$1/releases" sh < "$1/get-hydra.sh"
hydra="$HOME/.local/bin/hydra"
"$hydra" version
"$hydra" tui --capabilities --json | grep '"native":true'
"$hydra" doctor > "$HOME/doctor.log" 2>&1 || true
grep 'workflows available' "$HOME/doctor.log"
"$HOME/.local/libexec/hydra/hydra-core" --version
sh "$HOME/.local/share/hydra/uninstall.sh" < /dev/null > /dev/null
test ! -e "$hydra"
EOF

case "$platform" in
    linux-*)
        for image in debian:12-slim alpine:3.22; do
            echo "== $image"
            case "$image" in
                debian*) setup='apt-get update -qq && apt-get install -y -qq curl git tmux >/dev/null 2>&1' ;;
                alpine*) setup='apk add -q curl git tmux' ;;
            esac
            docker run --rm -v "$work:/check:ro" "$image" sh -c \
                "$setup; if command -v cc; then echo 'this image has a compiler' >&2; exit 1; fi; sh /check/use.sh /check"
        done ;;
    macos-x86_64) arch -x86_64 /bin/sh "$work/use.sh" "$work" ;;
    macos-arm64) sh "$work/use.sh" "$work" ;;
esac
echo "Release package check passed: $platform"
