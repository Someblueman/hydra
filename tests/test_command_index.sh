#!/bin/sh
# scripts/command-index.sh finds every command in the sources as they are now.
set -u
root="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
# shellcheck disable=SC1091
. "$root/tests/helpers.sh"
index() {
    status=0
    out="$(sh "$root/scripts/command-index.sh" "$@" 2>&1)" || status=$?
}
# "" when the line of a source file that the index names holds the function.
wrong_places() {
    printf '%s\n' "$out" | awk 'match($0, /src\/[a-z_\/]*\.c:[0-9]+/) { print substr($0, RSTART, RLENGTH) }' | sort -u |
        while IFS=: read -r file line; do
            sed -n "${line}p" "$root/$file" | grep -q '[a-z_]*(' || echo "$file:$line"
        done
}

index
assert_success "$status" "every command that front.c knows has a function"
assert_test "all commands are listed" "$(printf '%s\n' "$out" | wc -l)" -gt 50
assert_equal "" "$(wrong_places)" "each place is a function"
assert_contains "$out" "src/fleet/list/list_cli.c" "a command is not mistaken for a private function of its name"
assert_equal "" "$(printf '%s\n' "$out" | grep 'none names it')" "a test runs each command"

index workflow
assert_contains "$out" "src/fleet/runs/runs_cli.c" "a word that another command answers is followed"
assert_equal "" "$(wrong_places)" "and each place is right"
assert_contains "$out" "tests/test_workflow_driver.sh" "the tests are listed"

index nonsense
assert_failure "$status" "a command that does not exist is refused"

test_summary
