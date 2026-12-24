#!/bin/sh
# Compare cognitive complexity by source/function, independent of line numbers.
# Usage: quality-c.sh <baseline> <clang-tidy> <source>... -- <compiler flag>...
#
# Sources are analysed several at a time. A clean analysis depends only on the
# tool, this script, the checks, the flags and the source with everything it
# includes, so its output is kept in the git common directory, which every
# worktree of a clone shares, and reused until one of those changes. Failed
# analyses are never kept. HYDRA_QUALITY_NO_CACHE=1 analyses every source.
set -eu

# Print the key for source $1 with the flags in the remaining arguments, or
# fail when it cannot be known. The preprocessor is a clang, as in the analyser,
# so both take the same side of "#ifdef __clang__". Its text covers the system headers;
# the repository files it names are added as written, for their comments
# (NOLINT) and the lines the preprocessor skipped.
analysis_key() (
    source=$1
    shift
    "$QUALITY_C_CLANG" -E -dD -D__clang_analyzer__=1 "$@" "$source" > "$QUALITY_C_WORK/$name.i" 2>/dev/null || exit 1
    sed -n 's/^# [0-9][0-9]* "\([^/<"][^"]*\)".*/\1/p' "$QUALITY_C_WORK/$name.i" | LC_ALL=C sort -u > "$QUALITY_C_WORK/$name.files"
    {
        cat "$QUALITY_C_WORK/policy"
        printf '%s\n' "$source" "$@"
        cat "$QUALITY_C_WORK/$name.i"
        while IFS= read -r file; do
            [ ! -f "$file" ] || cat "$file" || exit 1
        done < "$QUALITY_C_WORK/$name.files"
    } > "$QUALITY_C_WORK/$name.input" || exit 1
    git hash-object --no-filters -- "$QUALITY_C_WORK/$name.input"
)

if [ "${1:-}" = --analyze ]; then
    # One source, the last argument, run by xargs below. Leaves <name>.log, and
    # <name>.ok when the analysis succeeded.
    shift
    tool=$1
    shift
    count=$#
    for source do :; done
    while [ "$count" -gt 1 ]; do
        set -- "$@" "$1"
        shift
        count=$((count - 1))
    done
    shift
    name=$(printf '%s\n' "$source" | tr / %)
    key=
    if [ -n "$QUALITY_C_KEPT" ]; then
        key=$(analysis_key "$source" "$@") || key=
    fi
    if [ -n "$key" ] && [ -f "$QUALITY_C_KEPT/$key" ]; then
        cp "$QUALITY_C_KEPT/$key" "$QUALITY_C_WORK/$name.log"
        : > "$QUALITY_C_WORK/$name.ok"
        exit 0
    fi
    status=0
    "$tool" --header-filter='(src|tests/c)/' --checks="$QUALITY_C_CHECKS" --config="$QUALITY_C_CONFIG" \
        "$source" -- "$@" > "$QUALITY_C_WORK/$name.raw" 2>&1 || status=$?
    # Relative paths, so that a kept report is true in every worktree, and one
    # spelling for a header however it was included (tests/c/../../src/x.h).
    awk -v root="$(pwd)/" '
        { while ((at = index($0, root)) > 0) $0 = substr($0, 1, at - 1) substr($0, at + length(root)) }
        /^[^ :]+:[0-9]+:[0-9]+: / { while (sub(/^[^ :\/]+\/\.\.\//, "") || sub(/\/[^ :\/]+\/\.\.\//, "/")) { } }
        { print }
    ' "$QUALITY_C_WORK/$name.raw" > "$QUALITY_C_WORK/$name.log"
    [ "$status" -eq 0 ] || exit 1
    : > "$QUALITY_C_WORK/$name.ok"
    # Keep it only if nothing changed meanwhile; appear whole or not at all.
    if [ -n "$key" ] && [ "$(analysis_key "$source" "$@")" = "$key" ]; then
        if cp "$QUALITY_C_WORK/$name.log" "$QUALITY_C_KEPT/$key.$$" 2>/dev/null; then
            mv "$QUALITY_C_KEPT/$key.$$" "$QUALITY_C_KEPT/$key" 2>/dev/null || true
        fi
    fi
    exit 0
fi

baseline="$1" tool="$2"; shift 2
if [ "$#" -eq 0 ] || [ "$1" = -- ]; then
    echo 'C analysis requires source files' >&2
    exit 2
fi
[ -f "$baseline" ] || { echo "Missing complexity baseline: $baseline" >&2; exit 2; }
"$tool" --version | grep -q 'version 22\.1\.8' || { echo 'C analysis requires clang-tidy 22.1.8' >&2; exit 2; }
QUALITY_C_CHECKS="${QUALITY_C_CHECKS:--*,clang-analyzer-*,readability-function-cognitive-complexity}"
QUALITY_C_CONFIG='{CheckOptions: {readability-function-cognitive-complexity.Threshold: 15, readability-function-cognitive-complexity.DescribeBasicIncrements: false}}'
report="${QUALITY_C_LOG:-build/quality-c.log}"
mkdir -p "$(dirname "$report")"
QUALITY_C_WORK=$(mktemp -d "${TMPDIR:-/tmp}/hydra-quality-c.XXXXXX")
trap 'rm -r "$QUALITY_C_WORK"' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
trap 'exit 129' HUP

# Separate the sources from the compiler flags.
: > "$QUALITY_C_WORK/sources"
expected=0
while [ "$#" -gt 0 ] && [ "$1" != -- ]; do
    [ -f "$1" ] || { echo "Missing C source: $1" >&2; exit 2; }
    printf '%s\n' "$1" >> "$QUALITY_C_WORK/sources"
    expected=$((expected + 1))
    shift
done
[ "$#" -eq 0 ] || shift

# Where clean analyses are kept; empty outside a git repository, or without a
# clang to tell which files the analyser reads.
QUALITY_C_KEPT=
QUALITY_C_CLANG=
for compiler in "${CC:-cc}" clang; do
    if "$compiler" -dM -E -x c /dev/null 2>/dev/null | grep -q ' __clang__ '; then
        QUALITY_C_CLANG=$compiler
        break
    fi
done
if [ -z "${HYDRA_QUALITY_NO_CACHE:-}" ] && [ -n "$QUALITY_C_CLANG" ] && git_directory=$(git rev-parse --git-common-dir 2>/dev/null); then
    QUALITY_C_KEPT="$git_directory/hydra-quality-c"
    mkdir -p "$QUALITY_C_KEPT" 2>/dev/null || QUALITY_C_KEPT=
    # Results of old source versions are never looked up again.
    [ -z "$QUALITY_C_KEPT" ] || find "$QUALITY_C_KEPT" -type f -mtime +30 -exec rm -f {} + 2>/dev/null || true
    { cat "$0"; "$tool" --version; "$QUALITY_C_CLANG" --version; printf '%s\n' "$QUALITY_C_CHECKS" "$QUALITY_C_CONFIG"; } > "$QUALITY_C_WORK/policy"
fi
export QUALITY_C_CHECKS QUALITY_C_CONFIG QUALITY_C_WORK QUALITY_C_KEPT QUALITY_C_CLANG

jobs=$(getconf _NPROCESSORS_ONLN 2>/dev/null) || jobs=4
tr '\n' '\0' < "$QUALITY_C_WORK/sources" |
    xargs -0 -n 1 -P "$jobs" sh "$0" --analyze "$tool" "$@" || true

# The report, in the order given. Every source must have been analysed.
processed=0
failed=0
: > "$report"
while IFS= read -r source; do
    name="$QUALITY_C_WORK/$(printf '%s\n' "$source" | tr / %)"
    [ -f "$name.log" ] || continue
    processed=$((processed + 1))
    {
        printf '[%s/%s] Processing file %s.\n' "$processed" "$expected" "$source"
        cat "$name.log"
    } >> "$report"
    [ -f "$name.ok" ] || failed=$((failed + 1))
done < "$QUALITY_C_WORK/sources"
cat "$report"
[ "$processed" -eq "$expected" ] || { echo "Incomplete C analysis: $processed/$expected files" >&2; exit 2; }
[ "$failed" -eq 0 ] || { echo "C analysis failed for $failed of $expected files" >&2; exit 1; }
metrics="${report%.log}.tsv"
awk -v root="$(pwd)/" '
    /warning: function .* has cognitive complexity of .*\[readability-function-cognitive-complexity\]/ {
        path=$0; sub(/:[0-9]+:[0-9]+: warning:.*/, "", path)
        if (index(path, root)==1) path=substr(path, length(root)+1)
        sub(/^\.\//, "", path)
        name=$0; sub(/^.*warning: function /, "", name)
        sub(/ has cognitive complexity of .*/, "", name)
        name=substr(name, 2, length(name)-2)
        score=$0; sub(/^.*has cognitive complexity of /, "", score); sub(/ .*/, "", score)
        printf "%s\t%s\t%d\n", path, name, score
    }
' "$report" | LC_ALL=C sort -u > "$metrics"
awk -F '\t' '
    /^[[:space:]]*#/ || NF==0 { next }
    FILENAME==ARGV[1] {
        if (NF!=3 || $3 !~ /^[0-9]+$/ || $3<=15 || (($1 SUBSEP $2) in allowed)) {
            print "Invalid complexity baseline record: " $0; failed=1
        }
        allowed[$1,$2]=$3; next
    }
    {
        key=$1 SUBSEP $2; previous=(key in allowed) ? allowed[key] : 15
        if ($3>previous) {
            printf "COMPLEXITY %s:%s increased from %d to %d\n", $1, $2, previous, $3
            failed=1
        }
        count++
    }
    END {
        if (failed) exit 1
        printf "C complexity: %d advisory functions, no regressions against the reviewed baseline\n", count
    }
' "$baseline" "$metrics"
