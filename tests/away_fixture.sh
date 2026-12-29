# shellcheck shell=sh disable=SC2154
# Sourced by the cases about plans on another computer, with REPO set: what
# tests/epic_fixture.sh sets up, and a second computer named far, which is a
# clone with a HYDRA_HOME of its own behind a stand-in for ssh. Creating
# $root/unplugged takes it off the network, and $root/drop-start loses its answer
# to the next plan that is started there.
# shellcheck source=tests/epic_fixture.sh disable=SC1091
. "$REPO/tests/epic_fixture.sh"

far="$root/far"
cat > "$root/bin/ssh" <<EOF
#!/bin/sh
[ "\${1:-}" != -G ] || { printf 'user test\nhostname far\nport 22\n'; exit 0; }
[ ! -f "$root/unplugged" ] || { echo 'ssh: connect to host far port 22: No route to host' >&2; exit 255; }
for command do :; done
cd "$far" || exit 1
[ -f "$root/drop-start" ] || HOME="$far" exec /bin/sh -c "\$command"
cat > "$root/request.\$\$"
HOME="$far" /bin/sh -c "\$command" < "$root/request.\$\$" > "$root/answer.\$\$"
status=\$?
if grep -q '"op": *"start"' "$root/request.\$\$"; then mv "$root/drop-start" "$root/dropped"; exit 255; fi
cat "$root/answer.\$\$"
exit "\$status"
EOF
chmod +x "$root/bin/ssh"
mkdir -p "$far"
git clone -q "$root/repo" "$far/repo"
git -C "$far/repo" config user.name Far
git -C "$far/repo" config user.email far@example.invalid
on_far() { (unset HYDRA_HEAD_ID HYDRA_INSTANCE_ID; cd "$far/repo" && HOME="$far" HYDRA_HOME="$far/home" "$HYDRA_BIN" "$@"); }
on_far init --no-agent --trust >/dev/null
hydra remote add far far --hydra "$HYDRA_BIN" --home "$far/home" >/dev/null 2>"$root/log"
assert_success $? 'the other computer is registered'

# host_plan <host> <instruction> <check>
host_plan() { plan "$2" "$3" | sed "s/^{/{\"host\":\"$1\",/"; }
propose_plan() { cat > "$worktree/plan.json"; (cd "$worktree" && hydra plan propose plan.json) > "$root/log" 2>&1; }
approve_plan() { hydra plan approve architect --accept "$(hydra plan show architect --json | python3 -c 'import json, sys; print(json.load(sys.stdin)["data"]["sha256"])')" > "$root/log" 2>&1; }
# The latest run here.
run_dir() {
    # By the time of the file: two runs can begin within one second.
    # shellcheck disable=SC2012 # The names are Hydra's own.
    _rd_file="$(ls -t "$store"/workflows/runs/run_*/created-at | head -n 1)"
    printf '%s\n' "${_rd_file%/created-at}"
}
run_ended() { case "$(cat "$(run_dir)/state")" in succeeded|failed|cancelled|recovery-required) ;; *) return 1 ;; esac; }
review_has() { hydra plan review > "$root/log" 2>&1; grep -q -e "$1" "$root/log"; }
status_has() { hydra plan status > "$root/log" 2>&1; grep -q -e "$1" "$root/log"; }
started() { host_plan "$@" | propose_plan && approve_plan; }
# hold_plan <host> <file> <release>: its agent works until $root/<release> exists.
hold_plan() { started "$1" "hold $3\\nwrite $2.txt text" "$2"; }
agent_there() { [ -f "$root/meet/$1.txt" ]; }
# is <what>: the result of the last command, with $root/log when it failed.
is() {
    _is_status=$?
    [ "$_is_status" -eq 0 ] || cat "$root/log"
    assert_success "$_is_status" "$1"
}
