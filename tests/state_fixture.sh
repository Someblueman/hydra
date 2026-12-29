#!/bin/sh
# Sourced by tests and benchmarks that need records of state without starting
# what hydra spawn starts: writes them as src/fleet/state and src/fleet/head
# do. Needs HYDRA_HOME; HYDRA_FLEET_BIN names another hydra-fleet than that of
# this checkout.
HYDRA_STATE_V2_ROOT="${HYDRA_STATE_V2_ROOT:-${HYDRA_HOME:?HYDRA_HOME is required}/state/v2}"

# What the parts of Hydra ask each other, on this test's state.
fleet_native() {
    HYDRA_HOME="$HYDRA_HOME" HYDRA_STATE_V2_ROOT="$HYDRA_STATE_V2_ROOT" "${HYDRA_FLEET_BIN:?HYDRA_FLEET_BIN is required}" "$@"
}

# Usage: hydra_new_id <kind> [seed]
hydra_new_id() {
    printf '%s_%.20s\n' "$1" "$(printf '%s\n' "$1|${2:-}|$(date +%s)|$$" | git hash-object --stdin)"
}

# The identity of the repository of the working directory; a new one if it has
# none yet.
hydra_ensure_project_id() (
    cd "$(git rev-parse --git-common-dir)" || exit 1
    if [ ! -f hydra/project-id ]; then
        umask 077
        mkdir -p hydra && hydra_new_id project "$PWD" > hydra/project-id || exit 1
    fi
    sed -n 1p hydra/project-id
)

# The same without making one.
hydra_get_project_id() { sed -n 1p "$(git rev-parse --git-common-dir)/hydra/project-id"; }

state_v2_write_scalar() { (umask 077; printf '%s\n' "$2" > "$1.new" && mv "$1.new" "$1"); }
state_v2_project_dir() { printf '%s/projects/%s\n' "$HYDRA_STATE_V2_ROOT" "$1"; }
state_v2_head_dir() { printf '%s/projects/%s/heads/%s\n' "$HYDRA_STATE_V2_ROOT" "$1" "$2"; }

# Usage: state_v2_init_project <project> <repository>
state_v2_init_project() (
    umask 077
    _sip_dir="$(state_v2_project_dir "$1")"
    mkdir -p "$_sip_dir/heads" || exit 1
    [ -f "$HYDRA_STATE_V2_ROOT/schema-version" ] || echo 2 > "$HYDRA_STATE_V2_ROOT/schema-version"
    printf '%s\n' "$1" > "$_sip_dir/project-id"
    printf '%s\n' "$2" > "$_sip_dir/repo-root"
)

# Usage: state_v2_find_head_by_branch <project> <branch>
# Starts no program: a fixture of a hundred heads looks through all of them for
# each one that it adds.
state_v2_find_head_by_branch() {
    for _fhb_dir in "$HYDRA_STATE_V2_ROOT/projects/$1"/heads/head_*; do
        [ -f "$_fhb_dir/branch" ] || continue
        IFS= read -r _fhb_branch < "$_fhb_dir/branch" || :
        [ "$_fhb_branch" != "$2" ] || { printf '%s\n' "${_fhb_dir##*/}"; return 0; }
    done
    return 1
}

# Prints the head's ID; that of the branch's record if it has one.
# Usage: state_v2_create_head <project> <branch> <session> [profile] [group] [created]
#   [dependencies] [pr] [repository] [head] [instance] [worktree] [task] [base]
#   [provider session] [scopes] [completion policy] [terminal mode]
state_v2_create_head() (
    umask 077
    project="$1" branch="$2" session="$3" created="${6:-$(date +%s)}" mode="${18:-interactive}"
    state_v2_init_project "$project" "${9:-$(git rev-parse --show-toplevel 2>/dev/null)}" || exit 1
    ! state_v2_find_head_by_branch "$project" "$branch" || exit 0
    head="${10:-$(hydra_new_id head "$project|$branch")}"
    instance="${11:-$(hydra_new_id instance "$head|$session")}"
    dir="$(state_v2_head_dir "$project" "$head")"
    mkdir -p "$dir/instances/$instance" "$dir/events/archive" || exit 1
    cd "$dir" || exit 1
    desired=running
    [ "$mode" != headless ] || desired=headless
    # A name and its value by turns.
    records() { while [ "$#" -gt 0 ]; do printf '%s\n' "$2" > "$1"; shift 2; done; }
    records head-id "$head" branch "$branch" session "$session" terminal-mode "$mode" profile "${4:--}" group "${5:--}" \
        created-at "$created" dependencies "${7:--}" pr "${8:--}" current-instance "$instance" desired-state "$desired" \
        completion-policy "${17:-declared-done}" worktree "${12:-}" base-ref "${14:-}"
    printf '%s' "${13:-}" > task
    printf '%s' "${16:-}" > scopes
    : > events/events.jsonl
    cd "instances/$instance" || exit 1
    records instance-id "$instance" session "$session" terminal-mode "$mode" started-at "$created" observed-status starting \
        observed-source hydra observed-confidence exact observed-at "$created" observed-exit-code "" provider-session-id "${15:-}"
    printf '%s\n' "$head"
)

# --- events ---

event_file_for_head() { printf '%s/events/events.jsonl\n' "$(state_v2_head_dir "$1" "$2")"; }
event_activity_file() { printf '%s/instances/%s/activity.jsonl\n' "$(state_v2_head_dir "$1" "$2")" "$3"; }
event_verify_file() { fleet_native event verify "$1"; }
# Usage: event_emit <project> <head> <instance> <type> [actor-kind] [actor] [payload]
event_emit() {
    _ee_payload="${7:-}"
    [ -n "$_ee_payload" ] || _ee_payload='{}'
    fleet_native event emit "$1" "$2" "$3" "$4" "${5:-hydra}" "${6:-local}" "$_ee_payload"
}

# --- a lock held by this test, as src/fleet/state/locks.c keeps them ---

# The holder is this script, also for a lock that a subshell takes.
# Usage: acquire_lock <name> <operation> [tries]
acquire_lock() {
    _al_path="$HYDRA_HOME/locks/$1.lock" _al_left="${3:-100}"
    (umask 077; mkdir -p "$HYDRA_HOME/locks")
    # mkdir of some systems reports success to two at once; noclobber does not.
    until mkdir "$_al_path" 2>/dev/null && (set -C; : > "$_al_path/.claim") 2>/dev/null; do
        _al_left=$((_al_left - 1))
        [ "$_al_left" -gt 0 ] || return 1
        sleep 0.05
    done
    hostname > "$_al_path/host" 2>/dev/null || uname -n > "$_al_path/host"
    printf '%s\n' "$2" > "$_al_path/operation"
    echo "$$" > "$_al_path/pid"
}
lock_load_host_name() { _LOCK_HOST_NAME="$(hostname 2>/dev/null || uname -n)"; }
release_lock() { rm -rf "${HYDRA_HOME:?}/locks/${1:?}.lock"; }
