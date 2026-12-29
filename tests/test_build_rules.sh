#!/bin/sh
# What the make targets for tests promise: a changed header rebuilds the test
# programs that include it, one case started alone builds what it runs, and the
# fast lane runs every native fleet test. Nothing is built here: make -n says what
# it would do, and -W which file to take as changed.
set -u
root="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
# shellcheck source=tests/helpers.sh
# shellcheck disable=SC1091
. "$root/tests/helpers.sh"
cd "$root" || exit 1
: "${BUILD_DIR:?BUILD_DIR is required: run make test-one T=build_rules}"
unset MAKEFLAGS MFLAGS MAKEOVERRIDES MAKELEVEL
would() { make -n V=1 BUILD_DIR="$BUILD_DIR" "$@" 2>&1; }

checked=0
while read -r header program; do
    [ -x "$BUILD_DIR/$program" ] || continue # Not built here, so make would build it anyway.
    checked=$((checked + 1))
    # The programs as they are: a tree that is behind its sources proves nothing.
    case "$(would "${BUILD_DIR}/$program")" in *"-o "*) continue ;; esac
    again="$(would -W "$header" "$BUILD_DIR/$program")"
    assert_contains "$again" "/$program" "$program is built again when $header changes"
    # Clang refuses a header beside -o, and GCC then forgets the others.
    case " $again " in *".h "*|*".inc "*) given=1 ;; *) given=0 ;; esac
    assert_equal 0 "$given" "and the compiler is not given $header to compile"
done <<'PAIRS'
tests/fixture/fixture.h native-tests/fixture-json
src/fleet/fleet.h native-tests/fixture-json
src/hydra_statistics.h test-statistics
src/fleet/fleet.h fixture-epic
tests/c/test_tui_mouse.inc test-tui-pty
src/tui/internal.h test-tui-actions
src/tui/internal.h test-tui-held
src/tui/internal.h test-tui-setup
tests/kettle/pty_support.h native-tests/pty-attached-pty
src/tui/fleet_budget.h native-tests/pty-attached-pty
tests/native/retention_scale.inc native-tests/test-retention
tests/native/support.h native-tests/discovery-ssh-fixture
src/libhydra.h hydra-core
PAIRS
assert_test 'at least one program was there to look at' "$checked" -gt 0

# In a directory with nothing in it, a case alone builds its programs.
none="$(test_mktemp_dir)/none"
alone() {
    _a_plan="$(would BUILD_DIR="$none" "$1")"
    shift
    for _a_program do
        assert_contains "$_a_plan" "-o $none/$_a_program" "$_a_program is built for its case"
    done
}
alone pty-case-attached-pty hydra-tui hydra-fleet native-tests/pty-attached-pty
alone pty-case-responsive-reads hydra-tui native-tests/pty-responsive-reads
alone tui-pty-part-review hydra-tui test-tui-pty
alone tui-pty-refresh-cost-quiet hydra-tui native-tests/pty-refresh-cost
alone fleet-case-native-plan test-plan
alone shell-case-kill hydra-fleet hydra-tui hydra-core test-shell-exec

# A test asks for a helper by its whole path (tests/fixture-tools.sh).
root="$(pwd)"
assert_contains "$(would BUILD_DIR="$root/build-of-none" "$root/build-of-none/native-tests/statistics-evidence")" \
    "-o build-of-none/native-tests/statistics-evidence" "a program named by its whole path is built"

fast="$(would test-fast-native)"
names="$(sed -n 's/^FLEET_TEST_NAMES = //p' Makefile)"
for name in $names; do
    [ "$name" != task-result ] || continue # Only decodes what the shell cases hand it.
    assert_contains "$fast" "\"fleet-case-native-$name\"" "make test-fast runs test-$name"
done
test_summary
