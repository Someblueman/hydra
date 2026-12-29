#!/bin/sh
# Shared POSIX/style and syntax policy for make, CI and development hooks.
# Usage: lint-shell.sh             every shell file; files that already passed are skipped
#        lint-shell.sh <file>...   these files, always checked
set -eu
if [ "${1:-}" = --version ]; then
    exec shellcheck --version
fi
# Findings differ between ShellCheck releases. Say so in one line, without
# failing, when the installed release is not the one quality.json pins.
version_warning() {
    quality="$(dirname "$0")/../quality.json"
    [ -f "$quality" ] || return 0
    pinned="$(sed -n '/"shellcheck": {/,/}/s/.*"version": "\([^"]*\)".*/\1/p' "$quality" | head -n 1)"
    installed="$(shellcheck --version 2>/dev/null | sed -n 's/^version: //p')"
    if [ -n "$pinned" ] && [ -n "$installed" ] && [ "$pinned" != "$installed" ]; then
        printf 'lint-shell: warning: ShellCheck %s is installed but quality.json pins %s; findings may differ from CI\n' \
            "$installed" "$pinned" >&2
    fi
}

# A result depends only on the file, the tools and this script, so a file that
# passed is not checked again until one of them changes. Each pass is an empty
# file in the git common directory, which every worktree of a clone shares;
# failures are never recorded. HYDRA_LINT_NO_CACHE=1 checks every file.
# Prints the directory for the current tools, or nothing when passes cannot be
# recorded or a ShellCheck setting outside that key could change a result.
pass_directory() {
    [ -z "${HYDRA_LINT_NO_CACHE:-}" ] || return 0
    [ -z "${SHELLCHECK_OPTS:-}" ] || return 0
    rc_directory=$(pwd -P)
    while :; do
        for rc in "$rc_directory/.shellcheckrc" "$rc_directory/shellcheckrc"; do
            [ ! -e "$rc" ] || return 0
        done
        [ -n "$rc_directory" ] || break
        rc_directory=${rc_directory%/*}
    done
    for rc in "${HOME:-}/.shellcheckrc" "${XDG_CONFIG_HOME:-${HOME:-}/.config}/shellcheckrc"; do
        [ ! -e "$rc" ] || return 0
    done
    policy=$({ cat "$0" "$(command -v dash)" && shellcheck --version; } 2>/dev/null | git hash-object --stdin) || return 0
    passes="$(git rev-parse --git-common-dir)/hydra-lint"
    # Passes of old file versions are never looked up again; start over rather
    # than let them accumulate.
    if [ -d "$passes" ] && [ "$(find "$passes" -type f | wc -l)" -gt 5000 ]; then
        rm -rf "$passes"
    fi
    mkdir -p "$passes/$policy" 2>/dev/null || return 0
    printf '%s\n' "$passes/$policy"
}

# The mktemp rule applies only under tests/, so equal content can pass in one
# place and fail in another. Sets pass to the record for <file> <content hash>,
# or fails when a ShellCheck setting in a directory above the file, below the
# root that pass_directory covers, could change the result.
set_pass() {
    rc_directory=$1
    while [ "$rc_directory" != "${rc_directory%/*}" ]; do
        rc_directory=${rc_directory%/*}
        for rc in "$rc_directory/.shellcheckrc" "$rc_directory/shellcheckrc"; do
            [ ! -e "$rc" ] || return 1
        done
    done
    case $1 in
        tests/*) pass="$HYDRA_LINT_PASSES/tests-$2" ;;
        *) pass="$HYDRA_LINT_PASSES/other-$2" ;;
    esac
}

check_file() {
    status=0
    shellcheck --shell=sh --severity=style "$1" || status=1
    dash -n "$1" || status=1
    # A bare mktemp ignores TMPDIR on macOS and escapes the per-case test directory.
    case $1 in
        tests/*)
            if grep -nE '\$\(mktemp( -d)?\)' "$1"; then
                printf '%s: use test_mktemp_dir/test_mktemp_file or a template under TMPDIR\n' "$1"
                status=1
            fi
            ;;
    esac
    return "$status"
}

case ${1:-} in
    '')
        # Include new source files while excluding ignored build fixtures and worktrees.
        HYDRA_LINT_PASSES=$(pass_directory)
        export HYDRA_LINT_PASSES
        jobs=$(getconf _NPROCESSORS_ONLN 2>/dev/null) || jobs=4
        # Files rather than a pipe: a failed listing must fail the check, not
        # leave it with nothing to look at.
        work=$(mktemp -d "${TMPDIR:-/tmp}/hydra-lint.XXXXXX")
        trap 'rm -rf "$work"' EXIT
        trap 'exit 130' INT
        trap 'exit 143' TERM
        trap 'exit 129' HUP
        git ls-files -z --cached --others --exclude-standard -- '*.sh' bin/hydra > "$work/all"
        xargs -0 sh "$0" --unrecorded < "$work/all" > "$work/unrecorded"
        status=0
        if [ -s "$work/unrecorded" ]; then
            xargs -0 -n 4 -P "$jobs" sh "$0" --check < "$work/unrecorded" || status=$?
        fi
        # Only files with findings are named. The counts say what the rest rests on.
        [ "$status" -ne 0 ] || printf 'Shell files: %s pass, %s of them checked now, the rest unchanged since they passed\n' \
            "$(tr -cd '\000' < "$work/all" | wc -c | tr -d ' ')" "$(tr -cd '\000' < "$work/unrecorded" | wc -c | tr -d ' ')"
        version_warning
        exit "$status"
        ;;
    --unrecorded)
        # Print, NUL-separated, the files that have no recorded pass.
        shift
        hashes=
        if [ -n "$HYDRA_LINT_PASSES" ]; then
            hashes=$(git hash-object --no-filters -- "$@" 2>/dev/null) || hashes=
        fi
        for file do
            hash=${hashes%%
*}
            hashes=${hashes#*
}
            if [ -n "$hash" ] && set_pass "$file" "$hash" && [ -e "$pass" ]; then
                continue
            fi
            printf '%s\0' "$file"
        done
        exit 0
        ;;
    --check)
        # One batch of several running at once: print each file's output together.
        shift
        failed=0
        for file do
            before=$(git hash-object --no-filters -- "$file" 2>/dev/null) || before=
            status=0
            output=$(check_file "$file" 2>&1) || status=1
            if [ "$status" -ne 0 ]; then
                printf 'Checking %s...\n%s' "$file" "${output:+$output
}"
                failed=1
            elif [ -n "$HYDRA_LINT_PASSES" ] && [ -n "$before" ] &&
                [ "$(git hash-object --no-filters -- "$file" 2>/dev/null)" = "$before" ] &&
                set_pass "$file" "$before"; then
                # The file did not change while it was being checked.
                (: > "$pass") 2>/dev/null || true
            fi
        done
        exit "$failed"
        ;;
esac

failed=0
for file do
    printf 'Checking %s...\n' "$file"
    check_file "$file" || failed=1
done
version_warning
exit "$failed"
