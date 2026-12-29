#!/bin/sh
# The parallel runner must preserve failure and clean only its own resources.
set -eu
root=$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)
HYDRA_SHELL_EXEC=${HYDRA_SHELL_EXEC:?HYDRA_SHELL_EXEC is required: run via make test or make test-one T=shell_runner}
export HYDRA_SHELL_EXEC
for option in --jobserver-fds --jobserver-auth; do
    # shellcheck disable=SC2016 # The case's shell expands it.
    MAKEFLAGS="$option=8,9" "$HYDRA_SHELL_EXEC" sh -c '
        if ( : <&8 ) 2>/dev/null; then exit 1; fi
        if ( : >&9 ) 2>/dev/null; then exit 1; fi
        if ( : <&7 ) 2>/dev/null; then exit 1; fi
        [ -z "${MAKEFLAGS+set}${MFLAGS+set}${MAKELEVEL+set}" ]
    ' 8</dev/null 9>/dev/null 7<&8
done
echo 'PASS shell runner: detached cases cannot inherit Make jobserver pipes or options'
fixture=$(mktemp -d "${TMPDIR:-/tmp}/hydra-test.XXXXXX")
trap 'rm -rf "$fixture"' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
trap 'exit 129' HUP
cat > "$fixture/case.sh" <<'CASE'
#!/bin/sh
set -eu
printf '%s\n' "$TMPDIR" "$TMUX_TMPDIR" > "$RUNNER_MARKER"
tmux new-session -d -s runner-contract 'sleep 30'
printf ready >> "$RUNNER_MARKER"
if [ "$RUNNER_MODE" = signal ]; then sleep 30; fi
if [ "$RUNNER_MODE" = interrupt ]; then trap 'exit 130' INT; kill -INT "$$"; exit 99; fi
exit 7
CASE
export RUNNER_MARKER="$fixture/paths" RUNNER_MODE=exit
status=0
MAKEFLAGS='SHELL_TEST_FILES=foundation' sh "$root/scripts/run-shell-test.sh" "$fixture/logs" failed "$fixture/case.sh" > "$fixture/output" 2>&1 || status=$?
[ "$status" -eq 7 ]
grep -q 'exit 7' "$fixture/output"
test -f "$fixture/logs/failed.log"
test ! -e "$(sed -n '1p' "$RUNNER_MARKER")"
test ! -e "$(sed -n '2p' "$RUNNER_MARKER")"
echo 'PASS shell runner: failure status, retained log and private cleanup'
# What the caller has set for their own Hydra must not reach a case.
cat > "$fixture/environment.sh" <<'CASE'
#!/bin/sh
env | grep -E '^(HYDRA_|GIT_)' > "$RUNNER_MARKER"
CASE
HYDRA_SKIP_AI=1 HYDRA_NO_AGENT_HOOKS=1 HYDRA_PLAN_ALLOW_AGENT=1 HYDRA_HEAD_ID=head_x HYDRA_HOME="$fixture/own" \
    GIT_AUTHOR_NAME=Caller GIT_CONFIG_COUNT=0 HYDRA_TEST_KEPT=1 \
    sh "$root/scripts/run-shell-test.sh" "$fixture/logs" environment "$fixture/environment.sh" > "$fixture/output" 2>&1
if grep -E 'SKIP_AI|AGENT|HEAD_ID|HYDRA_HOME|AUTHOR|CONFIG_COUNT' "$RUNNER_MARKER"; then
    echo 'the caller'\''s settings reached the case' >&2; exit 1
fi
grep -q '^HYDRA_TEST_KEPT=1$' "$RUNNER_MARKER"
grep -q '^HYDRA_FLEET_BIN=' "$RUNNER_MARKER"
echo 'PASS shell runner: the caller'\''s Hydra and Git settings stay out'
# The lint that keeps cases working in the sh of macOS.
printf 'f() { :; }\nA_NAME="x y" f\n' > "$fixture/bad.sh"
printf 'f() { :; }\ntest_with A_NAME="x y" f\nA_NAME=1 env\nA_NAME="x y"\nf\n' > "$fixture/good.sh"
if sh "$root/scripts/lint-function-env.sh" "$fixture/bad.sh" > "$fixture/output"; then exit 1; fi
grep -q 'bad.sh:2: A_NAME="x y" f' "$fixture/output"
sh "$root/scripts/lint-function-env.sh" "$fixture/good.sh"
echo 'PASS shell runner: variables in front of a function call are found'
RUNNER_MODE=interrupt
export RUNNER_MODE
status=0
sh "$root/scripts/run-shell-test.sh" "$fixture/logs" signal-default "$fixture/case.sh" > "$fixture/output" 2>&1 || status=$?
[ "$status" -eq 130 ]
echo 'PASS shell runner: asynchronous launch preserves the test SIGINT contract'
rm "$RUNNER_MARKER"
RUNNER_MODE=signal
export RUNNER_MODE
sh "$root/scripts/run-shell-test.sh" "$fixture/logs" interrupted "$fixture/case.sh" > "$fixture/output" 2>&1 &
runner=$!
tries=0
while ! grep -q ready "$RUNNER_MARKER" 2>/dev/null; do
    tries=$((tries + 1))
    if [ "$tries" -ge 100 ]; then kill -TERM "$runner"; wait "$runner" || true; exit 1; fi
    sleep 0.02
done
kill -TERM "$runner"
status=0
wait "$runner" || status=$?
[ "$status" -eq 143 ]
test ! -e "$(sed -n '1p' "$RUNNER_MARKER")"
test ! -e "$(sed -n '2p' "$RUNNER_MARKER")"
echo 'PASS shell runner: interruption fails and removes only owned resources'
