#!/bin/sh
# get-hydra.sh and the release package it installs, from a local release directory.
set -u
root="$(cd "$(dirname "$0")/.." && pwd)"
build="${BUILD_DIR:?BUILD_DIR is required: run via make test or make test-one T=get_hydra}"
fixture="$(mktemp -d "${TMPDIR:-/tmp}/hydra-test.XXXXXX")"
trap 'rm -rf "$fixture"' 0
trap 'exit 130' INT
trap 'exit 143' HUP TERM
# shellcheck disable=SC1091
. "$root/tests/helpers.sh"
unset HYDRA_ROOT HYDRA_FLEET_BIN HYDRA_TUI_BIN HYDRA_CORE

case "$(uname -s)" in Darwin) platform="macos-$(uname -m)" ;; *) platform="linux-$(uname -m)" ;; esac
mkdir -p "$fixture/bin" "$fixture/home" "$fixture/tmp"
for helper in core tui fleet; do cp "$build/hydra-$helper" "$fixture/bin/hydra-$helper-$platform"; done
version="$("$root/bin/hydra" version | sed -n '1s/.* \([0-9][0-9.]*\).*/\1/p')"
latest="$fixture/releases/latest/download"
package="$(sh "$root/scripts/package-release.sh" "$platform" "$fixture/bin" "$latest")"
assert_equal "$latest/hydra-$version-$platform.tar.gz" "$package" "the package is named after its version and platform"

sums() { # DIRECTORY
    (cd "$1" && if command -v sha256sum >/dev/null 2>&1; then sha256sum hydra-*; else shasum -a 256 hydra-*; fi > SHA256SUMS)
}
sums "$latest"
# As a user runs it: the script on standard input, no compiler to fall back on.
mkdir -p "$fixture/no-cc"
printf '#!/bin/sh\necho "a compiler ran" >&2\nexit 1\n' > "$fixture/no-cc/cc"
cp "$fixture/no-cc/cc" "$fixture/no-cc/make"
chmod +x "$fixture/no-cc/cc" "$fixture/no-cc/make"
get() {
    HOME="$fixture/home" TMPDIR="$fixture/tmp" SHELL=/bin/zsh PATH="$fixture/no-cc:$PATH" \
        HYDRA_RELEASES_URL="file://$fixture/releases" \
        sh -s -- "$@" < "$root/get-hydra.sh" > "$fixture/out" 2>&1
}
prefix="$fixture/home/.local"

get
assert_success $? "the latest release installs without options"
grep -q "Installed Hydra $version in $prefix" "$fixture/out"
assert_success $? "it says what was installed and where"
grep -q '\.zshrc' "$fixture/out" && grep -q "$prefix/bin" "$fixture/out"
assert_success $? "it says how to put hydra on PATH in the user's shell"
if grep -q 'a compiler ran' "$fixture/out"; then built=1; else built=0; fi
assert_success "$built" "nothing is compiled"
for helper in core tui fleet; do
    cmp "$build/hydra-$helper" "$prefix/libexec/hydra/hydra-$helper"
    assert_success $? "the ready-built hydra-$helper is installed"
done
HOME="$fixture/home" HYDRA_HOME="$fixture/home/.hydra" "$prefix/bin/hydra" tui --capabilities --json | grep -q '"native":true'
assert_success $? "the installed control centre is available"
assert_equal "" "$(ls -A "$fixture/tmp")" "no temporary files are left"

get
assert_success $? "running it again upgrades in place"

# A wrong checksum installs nothing.
mkdir -p "$fixture/releases/download/v9.9.9"
cp "$package" "$fixture/releases/download/v9.9.9/"
sums "$fixture/releases/download/v9.9.9"
printf 'x' >> "$fixture/releases/download/v9.9.9/hydra-$version-$platform.tar.gz"
get --version v9.9.9 --prefix "$fixture/bad"
assert_failure $? "a package that does not match its checksum is refused"
grep -q 'does not match the release' "$fixture/out"
assert_success $? "the refusal says so"
if [ -e "$fixture/bad" ]; then left=1; else left=0; fi
assert_success "$left" "a refused package leaves nothing behind"

# Releases before the packages have none.
printf '%064d  hydra-1.0.0.tar.gz\n' 0 > "$fixture/releases/download/v9.9.9/SHA256SUMS"
get --version 9.9.9 --prefix "$fixture/bad"
assert_failure $? "a release without packages is refused"
grep -q 'build it from source' "$fixture/out"
assert_success $? "it points to building from source"
get --version 8.8.8
assert_failure $? "an unknown version is refused"

# A package for another computer says so instead of failing half way.
mkdir "$fixture/other"
tar -xzf "$package" -C "$fixture/other"
printf 'Plan9 mips\n' > "$fixture/other/hydra-$version-$platform/native/hydra-core.platform"
PREFIX="$fixture/bad" sh "$fixture/other/hydra-$version-$platform/install.sh" > "$fixture/out" 2>&1
assert_failure $? "a package for another platform is refused"
grep -q 'this package is for Plan9 mips' "$fixture/out"
assert_success $? "the refusal names both platforms"

mkdir -p "$fixture/home/.hydra"
(unset PREFIX; HOME="$fixture/home" sh "$prefix/share/hydra/uninstall.sh" < /dev/null > "$fixture/out" 2>&1)
assert_success $? "the installed uninstaller finds its own installation"
if [ -e "$prefix/bin/hydra" ] || [ -e "$prefix/libexec/hydra" ] || [ -e "$prefix/share/hydra" ]; then left=1; else left=0; fi
assert_success "$left" "it removes Hydra"
[ -d "$fixture/home/.hydra" ]
assert_success $? "it keeps the user's data without an answer"

test_summary
