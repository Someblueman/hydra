#!/bin/sh
# scripts/ci-wait.sh against a stand-in gh: it stops at the first failed job of
# a run that is still going, and tells passed, failed and unfinished runs apart.
set -eu
root="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
fixture="$(mktemp -d "${TMPDIR:-/tmp}/hydra-test.XXXXXX")"
trap 'rm -rf "$fixture"' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
trap 'exit 129' HUP
mkdir "$fixture/bin"
# Answers with the rows the real --jq programs print, from files in $fixture.
cat > "$fixture/bin/gh" <<'EOF'
#!/bin/sh
printf '%s\n' "$2" >> "$CI_WAIT_FIXTURE/calls"
case $2 in
    */logs) cat "$CI_WAIT_FIXTURE/log" ;;
    */jobs\?*) cat "$CI_WAIT_FIXTURE/jobs" ;;
    */runs\?*)
        cat "$CI_WAIT_FIXTURE/runs"
        [ ! -f "$CI_WAIT_FIXTURE/runs.next" ] || mv "$CI_WAIT_FIXTURE/runs.next" "$CI_WAIT_FIXTURE/runs"
        ;;
esac
EOF
chmod +x "$fixture/bin/gh"
CI_WAIT_FIXTURE="$fixture"
PATH="$fixture/bin:$PATH"
export CI_WAIT_FIXTURE PATH
sha=0123456789abcdef0123456789abcdef01234567

# Runs the script and checks its exit status; the output stays in $fixture/out.
expect() {
    wanted=$1
    shift
    status=0
    sh "$root/scripts/ci-wait.sh" --interval 0 "$@" > "$fixture/out" 2>&1 || status=$?
    [ "$status" -eq "$wanted" ] && return 0
    printf 'ci-wait %s: exit %s, expected %s\n' "$*" "$status" "$wanted" >&2
    cat "$fixture/out" >&2
    exit 1
}

printf '7\tin_progress\tnone\tCI\n' > "$fixture/runs"
printf '3\n41\tfailure\tFleet acceptance\thttps://example.invalid/job/41\n' > "$fixture/jobs"
printf '2026-11-21T19:01:22.123Z the reason it failed\n' > "$fixture/log"
expect 1 "$sha"
grep -q '^FAIL CI: Fleet acceptance (failure)$' "$fixture/out"
grep -qx 'https://example.invalid/job/41' "$fixture/out"
grep -qx 'the reason it failed' "$fixture/out"

# Unfinished with nothing failed yet: status 3 at the timeout.
printf '3\n' > "$fixture/jobs"
expect 3 --timeout 0 "$sha"
grep -q '^RUNNING .* CI$' "$fixture/out"

# Waits through an unfinished poll until every run has passed.
printf '7\tcompleted\tsuccess\tCI\n8\tcompleted\tskipped\tRelease\n' > "$fixture/runs.next"
: > "$fixture/calls"
expect 0 "$sha"
[ "$(grep -c 'head_sha=' "$fixture/calls")" -eq 2 ]

# A run that was cancelled before any job failed is not a pass.
printf '7\tcompleted\tcancelled\tCI\n' > "$fixture/runs"
expect 1 "$sha"

: > "$fixture/runs"
expect 2 --timeout 0 "$sha"
expect 2 not-a-commit
expect 2 --timeout
printf 'ci-wait stops at the first failed job and tells passed, failed, cancelled and unfinished runs apart\n'
