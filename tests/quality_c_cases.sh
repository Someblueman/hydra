#!/bin/sh
# Real clang-tidy checks for the baseline policy, including failure boundaries.
set -eu
root="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
tool="$root/${1:-build/quality-tools/bin/clang-tidy}"
case "${1:-}" in /*) tool="$1" ;; esac
fixture="$(mktemp -d "${TMPDIR:-/tmp}/hydra-test.XXXXXX")"
cleanup() {
    code=$?
    [ "$code" -eq 0 ] || cat check.log >&2
    rm -rf "$fixture"
    exit "$code"
}
trap cleanup 0
trap 'exit 130' INT
trap 'exit 143' TERM
trap 'exit 129' HUP
cd "$fixture"
mkdir src
printf '# clang-tidy 22.1.8, threshold 15\n' > baseline.tsv
emit_probe() {
    printf 'int probe(int x) {\n'
    i=0
    while [ "$i" -lt "$1" ]; do
        printf 'if (x == %s) x++;\n' "$i"
        i=$((i + 1))
    done
    printf 'return x;\n}\n'
}
check() { sh "$root/scripts/quality-c.sh" baseline.tsv "$tool" src/probe.c -- -std=c99 > check.log 2>&1; }
emit_probe 15 > src/probe.c
check
emit_probe 16 > src/probe.c
if check; then echo 'new complex function was accepted' >&2; exit 1; fi
grep -q 'increased from 15 to 16' check.log
cp build/quality-c.tsv baseline.tsv
check
# Source-line movement is not a regression.
printf '\n\n' > src/moved.c
cat src/probe.c >> src/moved.c
mv src/moved.c src/probe.c
check
emit_probe 17 > src/probe.c
if check; then echo 'increased complexity was accepted' >&2; exit 1; fi
grep -q 'increased from 16 to 17' check.log
# Allowances that are not needed any more are taken back, and never raised.
score=$(cut -f 3 build/quality-c.tsv | head -n 1)
printf '# kept\nsrc/probe.c\tgone\t40\nsrc/probe.c\tprobe\t%s\n' "$((score + 5))" > baseline.tsv
check
grep -q '^2 functions are simpler than the baseline allows' check.log || { echo 'loose allowances were not named' >&2; exit 1; }
sh "$root/scripts/quality-c.sh" --lower baseline.tsv "$tool" src/probe.c -- -std=c99 > check.log 2>&1
{ printf '# kept\n'; cat build/quality-c.tsv; } | cmp -s - baseline.tsv || { echo 'allowances were not lowered' >&2; cat baseline.tsv >&2; exit 1; }
# A score that only macOS has stays, wherever the limits are lowered.
printf '# macOS scores: x\nsrc/probe.c\tprobe\t%s\n' "$((score + 5))" > baseline.tsv
cp baseline.tsv expected.tsv
sh "$root/scripts/quality-c.sh" --lower baseline.tsv "$tool" src/probe.c -- -std=c99 > check.log 2>&1
cmp -s expected.tsv baseline.tsv || { echo 'a macOS score was lowered' >&2; exit 1; }
if grep -q 'simpler than' check.log; then echo 'a macOS score was called loose' >&2; exit 1; fi
printf 'src/probe.c\tprobe\t16\n' > baseline.tsv
if sh "$root/scripts/quality-c.sh" --lower baseline.tsv "$tool" src/probe.c -- -std=c99 > check.log 2>&1; then
    echo 'an allowance was raised' >&2; exit 1
fi
# An empty baseline must not accidentally treat current records as allowances.
: > baseline.tsv
if check; then echo 'empty baseline hid new complexity' >&2; exit 1; fi
printf 'malformed C\n' > src/probe.c
if check; then echo 'compiler failure was accepted' >&2; exit 1; fi
if sh "$root/scripts/quality-c.sh" baseline.tsv "$tool" -- -std=c99 > check.log 2>&1; then
    echo 'analysis without sources was accepted' >&2; exit 1
fi
if sh "$root/scripts/quality-c.sh" baseline.tsv "$tool" src/missing.c -- -std=c99 > check.log 2>&1; then
    echo 'missing source was accepted' >&2; exit 1
fi
emit_probe 16 > src/probe.c
printf 'src/probe.c\tprobe\t16\nsrc/probe.c\tprobe\t16\n' > baseline.tsv
if check; then echo 'duplicate baseline was accepted' >&2; exit 1; fi
grep -q 'Invalid complexity baseline record' check.log

# In a repository a clean analysis is reused until the source, a header it
# includes or a flag changes; a failed one never is. The stand-in tool logs
# each analysis it is asked for.
git init -q
printf 'src/probe.c\tprobe\t16\n' > baseline.tsv
cat > counted-tidy << 'EOF'
#!/bin/sh
[ "${1:-}" = --version ] || echo run >> "$COUNTED_RUNS"
exec "$COUNTED_TOOL" "$@"
EOF
chmod +x counted-tidy
COUNTED_TOOL="$tool" COUNTED_RUNS="$fixture/runs"
export COUNTED_TOOL COUNTED_RUNS
: > runs
analyses() {
    sh "$root/scripts/quality-c.sh" baseline.tsv ./counted-tidy src/probe.c -- -std=c99 "$@" > check.log 2>&1 || return 1
    grep -c . runs || true
}
printf '#define PROBE 1\n' > src/probe.h
{ printf '#include "probe.h"\n'; emit_probe 16; } > src/probe.c
[ "$(analyses)" -eq 1 ]
[ "$(analyses)" -eq 1 ] || { echo 'an unchanged source was analysed again' >&2; exit 1; }
grep -q '1 advisory functions' check.log
printf '#define PROBE 2 /* NOLINT */\n' > src/probe.h
[ "$(analyses)" -eq 2 ] || { echo 'a changed header did not repeat the analysis' >&2; exit 1; }
[ "$(analyses -DOTHER)" -eq 3 ] || { echo 'a changed flag did not repeat the analysis' >&2; exit 1; }
# A header only the analyser's compiler includes counts as well.
printf 'int probe_other;\n' > src/other.h
{ printf '#include "probe.h"\n#ifdef __clang__\n#include "other.h"\n#endif\n'; emit_probe 16; } > src/probe.c
[ "$(analyses)" -eq 4 ]
printf 'long probe_other;\n' > src/other.h
[ "$(analyses)" -eq 5 ] || { echo 'a changed clang-only header did not repeat the analysis' >&2; exit 1; }
{ printf '#include "probe.h"\n'; emit_probe 17; } > src/probe.c
if analyses > /dev/null || analyses > /dev/null; then echo 'a kept analysis hid increased complexity' >&2; exit 1; fi
printf 'malformed C\n' > src/probe.c
: > runs
if analyses > /dev/null || analyses > /dev/null; then echo 'compiler failure was accepted' >&2; exit 1; fi
[ "$(grep -c . runs)" -eq 2 ] || { echo 'a failed analysis was kept' >&2; exit 1; }
# The verdict does not depend on where the checkout lies. A function in a header
# counts below src and tests/c, and nowhere else, also when a directory above the
# repository has one of those names.
for place in plain src/tests/c/work 'od+d (src)'; do
    mkdir -p "$fixture/places/$place/src" "$fixture/places/$place/tests/c" "$fixture/places/$place/tests/fixture"
    cd "$fixture/places/$place"
    for header in src/counted tests/c/counted tests/fixture/ignored; do
        emit_probe 16 | sed "s/^int probe/static inline int $(printf '%s' "$header" | tr '/' '_')/" > "$header.h"
        printf '#include "%s.h"\nint use(int x) { return %s(x); }\n' "$(basename "$header")" "$(printf '%s' "$header" | tr '/' '_')" > "$header.c"
    done
    printf '#include "../../src/counted.h"\nint through(int x) { return src_counted(x); }\n' > tests/fixture/through.c
    printf 'src/counted.h\tsrc_counted\t16\ntests/c/counted.h\ttests_c_counted\t16\n' > baseline.tsv
    sh "$root/scripts/quality-c.sh" baseline.tsv "$tool" src/counted.c tests/c/counted.c tests/fixture/ignored.c tests/fixture/through.c -- -std=c99 > "$fixture/check.log" 2>&1
    if ! cmp -s baseline.tsv build/quality-c.tsv; then
        echo "another verdict in a checkout called $place:" >&2; cat build/quality-c.tsv >&2; exit 1
    fi
done
cd "$fixture"

# What is found without the preprocessor must still notice a header that newly
# stands in front of the one that was read, and one that has gone.
: > runs
mkdir -p first second
printf 'int which;\n' > second/which.h
printf '#include "which.h"\nint probe(int x) { return x + which; }\n' > src/probe.c
: > baseline.tsv
[ "$(analyses -Ifirst -Isecond)" -eq 1 ]
[ "$(analyses -Ifirst -Isecond)" -eq 1 ] || { echo 'an unchanged source was analysed again' >&2; exit 1; }
printf 'long which;\n' > first/which.h
[ "$(analyses -Ifirst -Isecond)" -eq 2 ] || { echo 'a header in front of the one read was missed' >&2; exit 1; }
rm first/which.h second/which.h
if analyses -Ifirst -Isecond > /dev/null; then echo 'a missing header was not noticed' >&2; exit 1; fi
printf 'C quality gate: threshold, new/increased functions, line movement, empty/duplicate baselines, missing sources, compiler errors, reuse of unchanged analyses and the checkout directory passed\n'
