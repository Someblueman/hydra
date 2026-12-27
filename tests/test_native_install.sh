#!/bin/sh
# Offline/source native artifact installation, verification, and rollback safety.

set -u

repo_root="$(cd "$(dirname "$0")/.." && pwd)"
# Package the helpers make built (BUILD_DIR); the source-build cases below
# run make in copied trees like a user would, so they must not inherit this
# build directory, including through the calling make's MAKEFLAGS.
native_build="${BUILD_DIR:-$repo_root/build}"
unset BUILD_DIR MAKEFLAGS MFLAGS MAKELEVEL
test_root="$(mktemp -d "${TMPDIR:-/tmp}/hydra-test.XXXXXX")"
package="$test_root/package"

# shellcheck source=helpers.sh
# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"

cleanup() {
    rm -rf "$test_root"
}
trap cleanup EXIT
test_exit_on_signals

assert_file() {
    [ -f "$1" ]
    assert_success $? "$2: $1"
}

file_hash() {
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum "$1" | awk '{print $1}'
    else
        shasum -a 256 "$1" | awk '{print $1}'
    fi
}

echo "Running native install tests..."
echo "==============================="

BUILD_DIR="$native_build" HYDRA_ALLOW_DIRTY_PACKAGE=1 HYDRA_CORE_PACKAGE_DIR="$package" sh "$repo_root/scripts/package-native.sh" core >/dev/null
BUILD_DIR="$native_build" HYDRA_ALLOW_DIRTY_PACKAGE=1 HYDRA_TUI_PACKAGE_DIR="$package" sh "$repo_root/scripts/package-native.sh" tui >/dev/null
prefix="$test_root/offline-prefix"
home="$test_root/home"
mkdir -p "$home"
HOME="$home" PREFIX="$prefix" HYDRA_INSTALL_CORE=required HYDRA_INSTALL_TUI=required \
    HYDRA_CORE_ARTIFACT="$package/hydra-core" HYDRA_TUI_ARTIFACT="$package/hydra-tui" \
    sh "$repo_root/install.sh" > "$test_root/install.out" 2>&1
assert_success $? "offline native installation succeeds"
assert_file "$prefix/libexec/hydra/hydra-core" "offline install places native helper"
assert_file "$prefix/libexec/hydra/hydra-core.sha256" "offline install records checksum"
assert_file "$prefix/libexec/hydra/hydra-core.platform" "offline install records platform"
assert_file "$prefix/libexec/hydra/hydra-core.dependencies" "offline install records dependency declaration"
assert_file "$prefix/libexec/hydra/hydra-core.source" "offline install records qualified source identity"
assert_equal "1" "$("$prefix/libexec/hydra/hydra-core" --protocol-version)" "installed core protocol handshake"
assert_file "$prefix/libexec/hydra/hydra-tui" "offline install places native TUI"
assert_file "$prefix/libexec/hydra/hydra-tui.sha256" "offline install records native TUI checksum"
assert_file "$prefix/libexec/hydra/hydra-tui.platform" "offline install records native TUI platform"
assert_file "$prefix/libexec/hydra/hydra-tui.dependencies" "offline install records native TUI dependencies"
assert_file "$prefix/libexec/hydra/hydra-tui.source" "offline install records native TUI source identity"
assert_equal "2" "$("$prefix/libexec/hydra/hydra-tui" --protocol-version)" "installed TUI protocol handshake"
HOME="$home" HYDRA_HOME="$home/.hydra" "$prefix/bin/hydra" tui --capabilities --json > "$test_root/tui-capabilities.json"
grep -Fq '"native":true' "$test_root/tui-capabilities.json"
assert_success $? "installed CLI discovers adjacent native TUI"
mkdir -p "$home/.hydra/state/v2/projects"
printf '2\n' > "$home/.hydra/state/v2/schema-version"
HOME="$home" HYDRA_HOME="$home/.hydra" "$prefix/bin/hydra" snapshot --native \
    > "$test_root/installed-snapshot.out" 2> "$test_root/installed-snapshot.err"
assert_success $? "installed CLI discovers adjacent native helper"
assert_equal "" "$(sed -n '1p' "$test_root/installed-snapshot.err")" "installed native helper needs no fallback"
installed_hash="$(file_hash "$prefix/libexec/hydra/hydra-core")"
installed_tui_hash="$(file_hash "$prefix/libexec/hydra/hydra-tui")"

shell_only_prefix="$test_root/shell-only-prefix"
mkdir -p "$shell_only_prefix/libexec/hydra"
for installed in hydra-tui hydra-tui.sha256 hydra-tui.platform hydra-tui.dependencies hydra-tui.source; do
    cp "$prefix/libexec/hydra/$installed" "$shell_only_prefix/libexec/hydra/$installed"
done
HOME="$home" PREFIX="$shell_only_prefix" HYDRA_INSTALL_CORE=never HYDRA_INSTALL_TUI=never \
    sh "$repo_root/install.sh" > "$test_root/shell-only.out" 2>&1
assert_success $? "shell-only installation succeeds over an existing native TUI"
find "$shell_only_prefix/libexec/hydra" -name 'hydra-tui*' -print | grep . >/dev/null
assert_failure $? "shell-only installation removes the native TUI and metadata"
(unset HYDRA_TUI_BIN; HOME="$home" HYDRA_HOME="$home/.hydra" "$shell_only_prefix/bin/hydra" tui \
    > "$test_root/shell-only-tui.out" 2> "$test_root/shell-only-tui.err")
assert_equal "1" "$?" "shell-only installation refuses hydra tui instead of starting another interface"
assert_equal "" "$(cat "$test_root/shell-only-tui.out")" "shell-only hydra tui writes nothing to stdout"
if grep -Fq "native TUI is unavailable" "$test_root/shell-only-tui.err" &&
   grep -Fq "'hydra list' and 'hydra switch' work without it" "$test_root/shell-only-tui.err"; then
    assert_success 0 "shell-only hydra tui says what is missing and what still works"
else
    assert_success 1 "shell-only hydra tui says what is missing and what still works"
fi
if find "$shell_only_prefix/lib/hydra" -name 'tui_*.sh' ! -name tui_native.sh ! -name tui_attach.sh \
    ! -name tui_head_output.sh ! -name tui_diff.sh ! -name tui_settings.sh -print | grep . >/dev/null; then
    assert_success 1 "installation ships only the native TUI's shell libraries"
else
    assert_success 0 "installation ships only the native TUI's shell libraries"
fi

bad="$test_root/bad"
mkdir -p "$bad"
cp "$package/hydra-core" "$bad/hydra-core"
cp "$package/hydra-core.platform" "$bad/hydra-core.platform"
cp "$package/hydra-core.dependencies" "$bad/hydra-core.dependencies"
cp "$package/hydra-core.source" "$bad/hydra-core.source"
printf '0000  hydra-core\n' > "$bad/hydra-core.sha256"
HOME="$home" PREFIX="$prefix" HYDRA_INSTALL_CORE=required \
    HYDRA_CORE_ARTIFACT="$bad/hydra-core" sh "$repo_root/install.sh" > "$test_root/bad.out" 2>&1
assert_failure $? "checksum mismatch rejects offline artifact"
assert_equal "$installed_hash" "$(file_hash "$prefix/libexec/hydra/hydra-core")" "checksum failure preserves installed core"

bad_tui="$test_root/bad-tui"
mkdir -p "$bad_tui"
cp "$package/hydra-tui" "$bad_tui/hydra-tui"
cp "$package/hydra-tui.platform" "$bad_tui/hydra-tui.platform"
cp "$package/hydra-tui.dependencies" "$bad_tui/hydra-tui.dependencies"
cp "$package/hydra-tui.source" "$bad_tui/hydra-tui.source"
printf '0000  hydra-tui\n' > "$bad_tui/hydra-tui.sha256"
HOME="$home" PREFIX="$prefix" HYDRA_INSTALL_CORE=never HYDRA_INSTALL_TUI=required \
    HYDRA_TUI_ARTIFACT="$bad_tui/hydra-tui" sh "$repo_root/install.sh" > "$test_root/bad-tui.out" 2>&1
assert_failure $? "checksum mismatch rejects offline native TUI artifact"
assert_equal "$installed_tui_hash" "$(file_hash "$prefix/libexec/hydra/hydra-tui")" "checksum failure preserves installed native TUI"

fake="$test_root/version-skew"
mkdir -p "$fake"
# shellcheck disable=SC2016
printf '%s\n' '#!/bin/sh' 'case "$1" in --protocol-version) echo 1 ;; --version) echo "Hydra core 0.0.0 protocol 1" ;; esac' > "$fake/hydra-core"
chmod +x "$fake/hydra-core"
printf '%s  hydra-core\n' "$(file_hash "$fake/hydra-core")" > "$fake/hydra-core.sha256"
printf '%s %s\n' "$(uname -s)" "$(uname -m)" > "$fake/hydra-core.platform"
printf 'shell fixture\n' > "$fake/hydra-core.dependencies"
printf 'fixture-source\n' > "$fake/hydra-core.source"
HOME="$home" PREFIX="$prefix" HYDRA_INSTALL_CORE=required \
    HYDRA_CORE_ARTIFACT="$fake/hydra-core" sh "$repo_root/install.sh" > "$test_root/skew.out" 2>&1
assert_failure $? "version-skewed native artifact is rejected"
assert_equal "$installed_hash" "$(file_hash "$prefix/libexec/hydra/hydra-core")" "handshake failure preserves installed core"

# A replacement that fails half way puts every previous file back.
real_mv="$(command -v mv)"
mkdir -p "$test_root/mv-bin"
cat > "$test_root/mv-bin/mv" <<EOF
#!/bin/sh
for target; do :; done
case "\$target:\$*" in
    *.source:*.rollback*) ;;
    */hydra-*.source:*) exit 1 ;;
esac
exec "$real_mv" "\$@"
EOF
chmod +x "$test_root/mv-bin/mv"
helper_files() { (cd "$prefix/libexec/hydra" && for file in hydra-*; do printf '%s %s\n' "$(file_hash "$file")" "$file"; done); }
for helper in core tui; do
    # Files that differ from what the package would install.
    printf 'previous install\n' > "$prefix/libexec/hydra/hydra-$helper.dependencies"
    rm -f "$prefix/libexec/hydra/"*.rollback
    before="$(helper_files)"
    if [ "$helper" = core ]; then core_mode=required tui_mode=auto; else core_mode=never tui_mode=required; fi
    HOME="$home" PREFIX="$prefix" PATH="$test_root/mv-bin:$PATH" \
        HYDRA_INSTALL_CORE="$core_mode" HYDRA_INSTALL_TUI="$tui_mode" \
        HYDRA_CORE_ARTIFACT="$package/hydra-core" HYDRA_TUI_ARTIFACT="$package/hydra-tui" \
        sh "$repo_root/install.sh" > "$test_root/mv-$helper.out" 2>&1
    assert_failure $? "a failed replacement of the native $helper fails the installation"
    assert_contains "$(cat "$test_root/mv-$helper.out")" "restoring prior" "the failed $helper replacement is reported"
    assert_equal "$before" "$(helper_files)" "a failed $helper replacement restores every installed file"
done

HOME="$home" PREFIX="$prefix" sh "$repo_root/uninstall.sh" --purge >/dev/null 2>&1
assert_test "uninstall removes native helper and metadata" ! -e "$prefix/libexec/hydra"

source_prefix="$test_root/source-prefix"
source_home="$test_root/source-home"
mkdir -p "$source_home"
HOME="$source_home" PREFIX="$source_prefix" HYDRA_INSTALL_CORE=required HYDRA_BUILD_CORE=1 \
    HYDRA_INSTALL_TUI=required HYDRA_BUILD_TUI=1 \
    sh "$repo_root/install.sh" > "$test_root/source.out" 2>&1
assert_success $? "source build and native installation succeeds"
assert_file "$source_prefix/libexec/hydra/hydra-core" "source workflow installs native helper"
assert_file "$source_prefix/libexec/hydra/hydra-tui" "source workflow installs native TUI"
HOME="$source_home" PREFIX="$source_prefix" sh "$repo_root/uninstall.sh" --purge >/dev/null 2>&1

archive_checkout="$test_root/source-archive"
archive_prefix="$test_root/archive-prefix"
archive_home="$test_root/archive-home"
mkdir -p "$archive_checkout/scripts" "$archive_home"
cp "$repo_root/Makefile" "$repo_root/install.sh" "$archive_checkout/"
cp -R "$repo_root/bin" "$repo_root/lib" "$repo_root/src" "$archive_checkout/"
cp "$repo_root/scripts/"*.mk "$archive_checkout/scripts/"
archive_status=0
HOME="$archive_home" PREFIX="$archive_prefix" HYDRA_INSTALL_CORE=required HYDRA_BUILD_CORE=1 \
    sh "$archive_checkout/install.sh" > "$test_root/archive-source.out" 2>&1 || archive_status=$?
if [ "$archive_status" -ne 0 ]; then cat "$test_root/archive-source.out"; fi
assert_success "$archive_status" "source archive auto-builds native TUI without Git metadata"
assert_file "$archive_prefix/libexec/hydra/hydra-tui" "auto install builds and installs native TUI when a compiler is available"
assert_equal "hydra-5.2.0-source-tree" \
    "$(sed -n '1p' "$archive_prefix/libexec/hydra/hydra-core.source")" \
    "source archive records explicit non-commit provenance"
assert_equal "hydra-5.2.0-source-tree" \
    "$(sed -n '1p' "$archive_prefix/libexec/hydra/hydra-tui.source")" \
    "source archive records explicit native TUI provenance"

missing_prefix="$test_root/missing-prefix"
HOME="$test_root" PREFIX="$missing_prefix" HYDRA_INSTALL_CORE=required \
    HYDRA_CORE_ARTIFACT="$test_root/does-not-exist" sh "$repo_root/install.sh" > "$test_root/missing.out" 2>&1
assert_failure $? "required mode fails when offline artifact is absent"

test_summary
