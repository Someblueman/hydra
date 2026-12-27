#!/bin/sh
# The policy of scripts/quality-c-calls.sh, including its failure boundaries.
set -eu
root="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
fixture="$(mktemp -d "${TMPDIR:-/tmp}/hydra-test.XXXXXX")"
trap 'rm -rf "$fixture"' 0
trap 'exit 130' INT
trap 'exit 143' TERM
trap 'exit 129' HUP
cd "$fixture"
fail() { echo "FAIL: $*" >&2; cat check.log >&2; exit 1; }
check() { sh "$root/scripts/quality-c-calls.sh" baseline.tsv "$@" > check.log 2>&1; }

cat > old.c <<'C'
/* snprintf(in a comment); */
int f_copy(char *out, unsigned long size, const char *text) {
    int n = snprintf(out, size, "%s", text);
    if (snprintf(out, size, "%s", text) >= (int)size) return -1;
    used += (size_t)snprintf(out, size, "%s", text);
    snprintf(out, size, "one");
    if (n) (void)snprintf(out, size, "two"); else snprintf(out, size, "three");
    (void)f_copy(out, size, "four"); f_format(out, size, "five");
    value = f_read_json(path, limit);
}
C
: > baseline.tsv
if check old.c; then fail 'a file the baseline does not list was accepted'; fi
grep -q 'old.c: 5 calls that can cut text' check.log || fail 'the five statements were not counted'
grep -q 'old.c: 1 f_read_json' check.log || fail 'the read was not counted'
sh "$root/scripts/quality-c-calls.sh" --update baseline.tsv old.c
check old.c || fail 'the recorded counts were refused'
printf '    snprintf(out, size, "six");\n' >> old.c
if check old.c; then fail 'a sixth call was accepted'; fi
grep -q 'old.c: 6 .*, at most 5 allowed' check.log || fail 'the rise was not named'
grep -v 'one\|six' old.c > less.c
mv less.c old.c
check old.c || fail 'fewer calls were refused'
grep -q '1 fewer' check.log || fail 'the lower count was not mentioned'
printf 'old.c\tcut\n' >> baseline.tsv
if check old.c; then fail 'a broken baseline was accepted'; fi
rm baseline.tsv
if check old.c; then fail 'a missing baseline was accepted'; fi
echo 'C call limits: ok'
