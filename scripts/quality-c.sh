#!/bin/sh
# Compare cognitive complexity by source/function, independent of line numbers.
# Usage: quality-c.sh [--lower] <baseline> <clang-tidy> <source>... -- <compiler flag>...
#
# --lower takes back what the baseline allows beyond the scores of today. It
# never allows more: that is a reviewer's decision, made by hand.
#
# Sources are analysed several at a time. A clean analysis depends only on the
# tool, this script, the checks, the flags and the source with everything it
# includes, so its output is kept in the git common directory, which every
# worktree of a clone shares, and reused until one of those changes. Failed
# analyses are never kept. HYDRA_QUALITY_NO_CACHE=1 analyses every source.
#
# Beside each result lies a note, direct-<hash>, of the files its source was made
# from and their content. When they are all as noted, the result is found without
# running the preprocessor; anything else goes the long way round.
#
# The terminal shows failures and the count; everything is in the report,
# build/quality-c.log or $QUALITY_C_LOG.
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
    sed -n 's/^# [0-9][0-9]* "\([^<"][^"]*\)".*/\1/p' "$QUALITY_C_WORK/$name.i" | LC_ALL=C sort -u > "$QUALITY_C_WORK/$name.read"
    sed '/^\//d' "$QUALITY_C_WORK/$name.read" > "$QUALITY_C_WORK/$name.files"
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

# Note for source $1, whose result is $2, the files that analysis_key read last.
# The caller then compares the key once more, so a file that changed meanwhile
# is never noted: the note appears only when keep_note is called.
make_note() {
    git hash-object --no-filters --stdin-paths < "$QUALITY_C_WORK/$name.read" > "$QUALITY_C_WORK/$name.hashes" 2>/dev/null || return 1
    {
        printf 'names\t%s\n' "$QUALITY_C_NAMES"
        printf 'result\t%s\n' "$2"
        paste "$QUALITY_C_WORK/$name.hashes" "$QUALITY_C_WORK/$name.read"
    } > "$QUALITY_C_WORK/$name.note"
}
keep_note() {
    note=$(awk -F '\t' -v source="$1" '$1 == source { print $2 }' "$QUALITY_C_WORK/notes")
    [ -n "$note" ] || return 0
    if cp "$QUALITY_C_WORK/$name.note" "$QUALITY_C_KEPT/$note.$$" 2>/dev/null; then
        mv "$QUALITY_C_KEPT/$note.$$" "$QUALITY_C_KEPT/$note" 2>/dev/null || true
    fi
}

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
        if make_note "$source" "$key" && [ "$(analysis_key "$source" "$@")" = "$key" ]; then keep_note "$source"; fi
        exit 0
    fi
    status=0
    "$tool" --header-filter="$QUALITY_C_HEADERS" --checks="$QUALITY_C_CHECKS" --config="$QUALITY_C_CONFIG" \
        "$source" -- "$@" > "$QUALITY_C_WORK/$name.raw" 2>&1 || status=$?
    # Relative paths, so that a kept report is true in every worktree, and one
    # spelling for a header however it was included (tests/c/../../src/x.h).
    QUALITY_C_ROOT="$(pwd)/" awk '
        BEGIN { root = ENVIRON["QUALITY_C_ROOT"] }
        { while ((at = index($0, root)) > 0) $0 = substr($0, 1, at - 1) substr($0, at + length(root)) }
        /^[^ :]+:[0-9]+:[0-9]+: / { while (sub(/^[^ :\/]+\/\.\.\//, "") || sub(/\/[^ :\/]+\/\.\.\//, "/")) { } }
        { print }
    ' "$QUALITY_C_WORK/$name.raw" > "$QUALITY_C_WORK/$name.log"
    [ "$status" -eq 0 ] || exit 1
    : > "$QUALITY_C_WORK/$name.ok"
    # Keep it only if nothing changed meanwhile; appear whole or not at all.
    noted=0
    if [ -n "$key" ] && make_note "$source" "$key"; then noted=1; fi
    if [ -n "$key" ] && [ "$(analysis_key "$source" "$@")" = "$key" ]; then
        if cp "$QUALITY_C_WORK/$name.log" "$QUALITY_C_KEPT/$key.$$" 2>/dev/null; then
            mv "$QUALITY_C_KEPT/$key.$$" "$QUALITY_C_KEPT/$key" 2>/dev/null || true
            [ "$noted" = 0 ] || keep_note "$source"
        fi
    fi
    exit 0
fi

lower=0
if [ "${1:-}" = --lower ]; then lower=1; shift; fi
baseline="$1" tool="$2"; shift 2
if [ "$#" -eq 0 ] || [ "$1" = -- ]; then
    echo 'C analysis requires source files' >&2
    exit 2
fi
[ -f "$baseline" ] || { echo "Missing complexity baseline: $baseline" >&2; exit 2; }
"$tool" --version | grep -q 'version 22\.1\.8' || { echo 'C analysis requires clang-tidy 22.1.8' >&2; exit 2; }
QUALITY_C_CHECKS="${QUALITY_C_CHECKS:--*,clang-analyzer-*,readability-function-cognitive-complexity}"
QUALITY_C_CONFIG='{CheckOptions: {readability-function-cognitive-complexity.Threshold: 15, readability-function-cognitive-complexity.DescribeBasicIncrements: false}}'
# Headers of this repository whose functions count, however they are reached: by
# the repository's path, relative to it, or through "..". Only what follows the
# repository's own path may decide: a checkout below a directory called src must
# give the verdict of any other.
escaped_root() { printf '%s' "$1" | sed 's/[][\\.*^$+?(){}|]/\\&/g'; }
QUALITY_C_HEADERS="^(($(escaped_root "$(pwd)")|$(escaped_root "$(pwd -P)"))/)?(([^/]+/)*\.\./)?(src|tests/c)/"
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
    { cat "$0"; "$tool" --version; "$QUALITY_C_CLANG" --version; printf '%s\n' "$QUALITY_C_CHECKS" "$QUALITY_C_CONFIG" "${CPATH:-}" "${C_INCLUDE_PATH:-}" "${SDKROOT:-}"; } > "$QUALITY_C_WORK/policy"
fi
QUALITY_C_NAMES=
export QUALITY_C_CHECKS QUALITY_C_CONFIG QUALITY_C_WORK QUALITY_C_KEPT QUALITY_C_CLANG QUALITY_C_HEADERS QUALITY_C_NAMES

# Look every source up by its note: results<TAB>path for those whose files are all
# as noted. One process hashes every file once, so this takes no longer than
# reading the tree.
: > "$QUALITY_C_WORK/found"
if [ -n "$QUALITY_C_KEPT" ]; then
    # A header that appears may be found before the one that was read.
    QUALITY_C_NAMES=$(git ls-files --cached --others -- '*.h' '*.inc' | LC_ALL=C sort -u | git hash-object --stdin)
    # The note's name covers the tool, the checks, the flags and the source.
    settings=$({ cat "$QUALITY_C_WORK/policy"; printf '%s\n' "$@"; } | git hash-object --stdin)
    mkdir "$QUALITY_C_WORK/named"
    awk -v settings="$settings" -v directory="$QUALITY_C_WORK/named" '
        { file = directory "/" NR; printf "%s\n%s\n", settings, $0 > file; close(file); print file }
    ' "$QUALITY_C_WORK/sources" | git hash-object --no-filters --stdin-paths |
        paste "$QUALITY_C_WORK/sources" - | sed 's/\(.*\)\t/\1\tdirect-/' > "$QUALITY_C_WORK/notes"
    QUALITY_C_WANTED="$QUALITY_C_NAMES" awk -F '\t' -v kept="$QUALITY_C_KEPT" '
        {
            count = 0; result = ""; same = 0; file = kept "/" $2
            while ((getline line < file) > 0) {
                split(line, part, "\t")
                if (part[1] == "names") same = (part[2] == ENVIRON["QUALITY_C_WANTED"])
                else if (part[1] == "result") result = part[2]
                else { count++; print $1 "\t" result "\t" line }
                if (!same) break
            }
            close(file)
        }
    ' "$QUALITY_C_WORK/notes" > "$QUALITY_C_WORK/noted"
    cut -f 4 "$QUALITY_C_WORK/noted" | LC_ALL=C sort -u | while IFS= read -r file; do
        [ ! -f "$file" ] || printf '%s\n' "$file"
    done > "$QUALITY_C_WORK/present"
    if git hash-object --no-filters --stdin-paths < "$QUALITY_C_WORK/present" > "$QUALITY_C_WORK/hashes" 2>/dev/null; then
        paste "$QUALITY_C_WORK/hashes" "$QUALITY_C_WORK/present" | awk -F '\t' -v kept="$QUALITY_C_KEPT" '
            NR == FNR { now[$2] = $1; next }
            { result[$1] = $2; if (now[$4] != $3) changed[$1] = 1 }
            END {
                for (source in result) if (!(source in changed)) {
                    file = kept "/" result[source]
                    if ((getline line < file) >= 0) print source "\t" file
                    close(file)
                }
            }
        ' - "$QUALITY_C_WORK/noted" > "$QUALITY_C_WORK/found"
    fi
fi

jobs=$(getconf _NPROCESSORS_ONLN 2>/dev/null) || jobs=4
awk -F '\t' 'FILENAME == ARGV[1] { found[$1] = 1; next } !($0 in found)' "$QUALITY_C_WORK/found" "$QUALITY_C_WORK/sources" > "$QUALITY_C_WORK/left"
if [ -s "$QUALITY_C_WORK/left" ]; then
    tr '\n' '\0' < "$QUALITY_C_WORK/left" |
        xargs -0 -n 1 -P "$jobs" sh "$0" --analyze "$tool" "$@" || true
fi

# The report, in the order given. Every source must have been analysed.
: > "$QUALITY_C_WORK/failures"
awk -F '\t' -v work="$QUALITY_C_WORK" -v expected="$expected" -v failures="$QUALITY_C_WORK/failures" '
    FILENAME == ARGV[1] { found[$1] = $2; next }
    {
        name = $0; gsub("/", "%", name); name = work "/" name
        file = ($0 in found) ? found[$0] : name ".log"
        text = ""
        while ((state = (getline line < file)) > 0) text = text line "\n"
        close(file)
        if (state < 0) next
        processed++
        printf "[%s/%s] Processing file %s.\n%s", processed, expected, $0, text
        if (!($0 in found)) {
            if ((getline line < (name ".ok")) < 0) { failed++; printf "%s", text > failures }
            close(name ".ok")
        }
    }
    END { print processed + 0, failed + 0 > (work "/counts") }
' "$QUALITY_C_WORK/found" "$QUALITY_C_WORK/sources" > "$report"
read -r processed failed < "$QUALITY_C_WORK/counts"
[ "$processed" -eq "$expected" ] || { cat "$QUALITY_C_WORK/failures"; echo "Incomplete C analysis: $processed/$expected files; see $report" >&2; exit 2; }
[ "$failed" -eq 0 ] || { cat "$QUALITY_C_WORK/failures"; echo "C analysis failed for $failed of $expected files; see $report" >&2; exit 1; }
printf 'C analysis: %s files, %s of them unchanged since their last analysis; report: %s\n' "$expected" "$(grep -c . "$QUALITY_C_WORK/found" || true)" "$report"
metrics="${report%.log}.tsv"
awk '
    /warning: function .* has cognitive complexity of .*\[readability-function-cognitive-complexity\]/ {
        path=$0; sub(/:[0-9]+:[0-9]+: warning:.*/, "", path)
        sub(/^\.\//, "", path)
        name=$0; sub(/^.*warning: function /, "", name)
        sub(/ has cognitive complexity of .*/, "", name)
        name=substr(name, 2, length(name)-2)
        score=$0; sub(/^.*has cognitive complexity of /, "", score); sub(/ .*/, "", score)
        printf "%s\t%s\t%d\n", path, name, score
    }
' "$report" | LC_ALL=C sort -u > "$metrics"
if [ "$lower" = 1 ]; then
    awk -F '\t' '
        FILENAME==ARGV[1] { score[$1,$2]=$3; next }
        /^# macOS scores/ { kept=1 }
        kept { print; next }
        /^[[:space:]]*#/ || NF==0 { print; next }
        { now=score[$1,$2]; if (now>15) print $1 "\t" $2 "\t" (now<$3 ? now : $3) }
    ' "$metrics" "$baseline" > "$QUALITY_C_WORK/baseline"
    cat "$QUALITY_C_WORK/baseline" > "$baseline"
fi
awk -F '\t' '
    /^# macOS scores/ { kept=1 }
    /^[[:space:]]*#/ || NF==0 { next }
    FILENAME==ARGV[1] {
        if (kept) higher[$1,$2]=1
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
        if ($3>15) now[key]=$3
        count++
    }
    END {
        if (failed) exit 1
        for (key in allowed) if (!(key in higher) && now[key]+0<allowed[key]) loose++
        if (loose) printf "%d functions are simpler than the baseline allows: make quality-c-lower takes that back\n", loose
        printf "C complexity: %d advisory functions, no regressions against the reviewed baseline\n", count
    }
' "$baseline" "$metrics"
