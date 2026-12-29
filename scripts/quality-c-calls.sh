#!/bin/sh
# Keep the C calls that lose text or a reason in silence from growing.
#
# Usage: quality-c-calls.sh <baseline> <source>...
#        quality-c-calls.sh --update <baseline> <source>...
#
# Two kinds of call are counted for every source file:
#   cut     snprintf, vsnprintf, f_copy or f_format as a statement of its own,
#           with or without (void): text that does not fit is cut unnoticed.
#           Use hydra_text (src/hydra_text.h), or look at the result.
#   reason  f_read_json: a missing and a broken file give the same NULL.
#           Use f_load_json where the file may be absent.
# A file may not have more of either than the baseline allows; a file it does
# not list may have none. --update writes the counts of today, for a change
# that lowers them or that a reviewer has accepted.
set -eu

update=0
if [ "${1:-}" = --update ]; then update=1; shift; fi
[ "$#" -ge 2 ] || { echo 'usage: quality-c-calls.sh [--update] <baseline> <source>...' >&2; exit 2; }
baseline=$1
shift
work=$(mktemp -d "${TMPDIR:-/tmp}/hydra-quality-c-calls.XXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
trap 'exit 129' HUP

# A statement starts at the start of a line, after ; { } or else, or after the
# ") " that closes a condition. A cast has no space before the call, and a
# declaration or a definition has its type there.
awk '
    function count(text, pattern,    n) {
        n = 0
        while (match(text, pattern)) { n++; text = substr(text, RSTART + RLENGTH) }
        return n
    }
    /^[ \t]*(\/\*|\*)/ || /^#/ { next }
    {
        # The rest of a condition that began on an earlier line: its result is
        # compared, or it is one of several joined by || or &&.
        goes_on = before ~ /(\|\||&&|[(,=?:])[ \t]*$/ && before !~ /(case .*|^[ \t]*[a-z_]+):[ \t]*$/
        before = $0
        cut[FILENAME] += count((goes_on ? "" : " ; ") $0, "([;{}:]|else|\\) )[ \t]*(\\(void\\)[ \t]*)?(snprintf|vsnprintf|f_copy|f_format)[ \t]*\\(")
        if ($0 !~ /^[a-z].*[*]f_read_json\(/) reason[FILENAME] += count($0, "[^a-z_]f_read_json[ \t]*\\(")
    }
    END {
        for (file in cut) if (cut[file]) printf "%s\tcut\t%d\n", file, cut[file]
        for (file in reason) if (reason[file]) printf "%s\treason\t%d\n", file, reason[file]
    }
' "$@" | LC_ALL=C sort > "$work/now"

if [ "$update" = 1 ]; then
    {
        printf '# C calls that lose text or a reason in silence (scripts/quality-c-calls.sh).\n'
        printf '# file, kind, how many are allowed. Lower them; never raise them without a reason.\n'
        cat "$work/now"
    } > "$work/baseline"
    cp "$work/baseline" "$baseline"
    exit 0
fi

[ -f "$baseline" ] || { echo "Missing baseline: $baseline" >&2; exit 2; }
awk -F '\t' '
    /^#/ || NF == 0 { next }
    FILENAME == ARGV[1] {
        if (NF != 3 || $3 !~ /^[1-9][0-9]*$/ || (($1 SUBSEP $2) in allowed)) { print "Invalid baseline record: " $0; failed = 1 }
        allowed[$1, $2] = $3; left += $3; next
    }
    {
        most = (($1 SUBSEP $2) in allowed) ? allowed[$1, $2] : 0
        total += $3
        if ($3 > most) {
            printf "CALLS %s: %d %s, at most %d allowed\n", $1, $3, $2 == "cut" ? "calls that can cut text unnoticed" : "f_read_json calls", most
            failed = 1
        }
    }
    END {
        if (failed) { print "See scripts/quality-c-calls.sh for what to use instead."; exit 1 }
        printf "C calls that lose text or a reason: %d, no file above its baseline", total
        if (total < left) printf " (%d fewer: run make quality-c-calls-update)", left - total
        printf "\n"
    }
' "$baseline" "$work/now"
