# shellcheck shell=sh
# Sourced by the cases about epics, with REPO set: a repository with a head
# that divides goals into parts, and a stand-in agent.
HYDRA_BIN="$REPO/bin/hydra"
root="$(mktemp -d "${TMPDIR:-/tmp}/hydra-test.XXXXXX")"
export HYDRA_HOME="$root/home" HYDRA_NONINTERACTIVE=1 HYDRA_NO_SWITCH=1
# shellcheck source=/dev/null
. "$REPO/tests/helpers.sh"
# shellcheck source=/dev/null
. "$REPO/tests/fixture-tools.sh"
cleanup() {
    if [ -x "$root/bin/tmux" ]; then
        PATH="$root/bin:$PATH" tmux kill-server >/dev/null 2>&1
    fi
    test_stop_processes_naming "$root" >/dev/null 2>&1 || :
    rm -rf "$root"
}
trap cleanup EXIT
test_exit_on_signals
mkdir -p "$root/bin" "$root/repo" "$root/meet"
printf '#!/bin/sh\nexec "%s" -S "%s" -f /dev/null "$@"\n' "$(command -v tmux)" "$root/tmux.sock" > "$root/bin/tmux"
# A stand-in agent: an instruction "write FILE TEXT" writes that file. "meet"
# makes it wait for another agent that meets, which only works side by side;
# "hold NAME" makes it wait until the test creates $root/NAME.
cat > "$root/bin/codex" <<EOF
#!/bin/sh
case "\$*" in *--help*) printf 'Usage: codex exec [--json] resume\n'; exit 0 ;; esac
case "\${1:-}" in --version|-V) printf 'codex-cli 0.0.0-fixture\n'; exit 0 ;; esac
[ "\${1:-}" = exec ] || exec sleep 600
prompt="\$(cat)"
file="\$(printf '%s\n' "\$prompt" | sed -n 's/^write \([^ ]*\) .*/\1/p')"
printf '%s\n' "\$prompt" | sed -n 's/^write [^ ]* //p' > "\$file"
hold="\$(printf '%s\n' "\$prompt" | sed -n 's/^hold //p')"
: > "$root/meet/\$file"
tries=0
while { [ -n "\$hold" ] && [ ! -f "$root/\$hold" ]; } ||
    { printf '%s\n' "\$prompt" | grep -q '^meet' && [ "\$(ls "$root/meet" | wc -l)" -lt 2 ]; }; do
    tries=\$((tries + 1)); [ "\$tries" -lt 900 ] || exit 1
    sleep 0.1
done
printf '{"type":"thread.started","thread_id":"stub"}\n{"type":"turn.started"}\n'
printf '{"type":"item.completed","item":{"type":"agent_message","text":"wrote %s"}}\n' "\$file"
printf '{"type":"turn.completed","usage":{"input_tokens":1,"output_tokens":1,"cached_input_tokens":0}}\n'
EOF
chmod +x "$root/bin/tmux" "$root/bin/codex"
PATH="$root/bin:$PATH"
export PATH
hydra() { "$HYDRA_BIN" "$@"; }
cd "$root/repo" || exit 1
git init -q && git config user.name Test && git config user.email test@example.invalid
git config commit.gpgSign false
cat > Makefile <<'EOF'
check-%:
	test -s $*.txt
EOF
git add . && git commit -qm base
hydra init --no-agent --trust >/dev/null
(unset HYDRA_SKIP_AI; hydra spawn architect --profile codex >/dev/null 2>&1)
assert_success $? 'a head that divides the goal starts'
project="$(cat .git/hydra/project-id)"
store="$HYDRA_HOME/state/v2/projects/$project"
worktree="$(hydra path architect)"
propose() { cat > "$worktree/epic.json"; (cd "$worktree" && hydra epic propose epic.json); }
# plan <instruction> <check>: a one-agent plan as a part carries it.
plan() {
    printf '{"plan":"simple-1","objective":"Write %s","steps":[{"id":"write","agent":"%s"},{"id":"check","run":["make","check-%s"]}],"done_when":[{"criterion":"%s is there","check":"check"}]}' "$2" "$1" "$2" "$2"
}
# A case about recovery sets EPIC_TRIES; the others leave a failed part as it is.
# EPIC_PLANS lets that many plans written along the way start without the user.
accept() { hydra epic approve "$1" --retries "${EPIC_TRIES:-0}" ${EPIC_PLANS:+--plans "$EPIC_PLANS"} --accept "$(hydra epic show "$1" | sed -n 's/^Automation passes --accept //p')"; }
# state <epic> <part>
state() { hydra epic status "$1" --json | python3 -c '
import json, sys
epic = json.load(sys.stdin)
epic = epic.get("data", epic)
print(next(part["state"] for part in epic["parts"] if part["id"] == sys.argv[1]))' "$2"; }
part_is() { [ "$(state "$1" "$2")" = "$3" ]; }
wait_part() { test_with WAIT_FOR_TIMEOUT="${EPIC_WAIT:-150}" wait_for "the part $2 to be $3" part_is "$1" "$2" "$3" || { hydra epic status "$1"; cat "$store/epics/$1/advance.log"; exit 1; } >&2; }
