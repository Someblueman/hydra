#!/bin/sh
# Admission waits run inside an existing execution owner, never a scheduler.

# The same words as src/fleet/admission/store.c accepts.
admission_token() {
    case "$1" in ''|*[!a-zA-Z0-9_.-]*|[!a-zA-Z0-9]*) return 1 ;; esac
    [ "${#1}" -le 160 ]
}
admission_number() {
    case "$1" in ''|*[!0-9]*|0[0-9]*) return 1 ;; esac
    [ "${#1}" -le 12 ]
}
admission_labels() {
    [ "$1" != - ] || return 0
    [ "${#1}" -le 2048 ] || return 1
    case "$1" in ''|,*|*,|*,,*) return 1 ;; esac
    _al_rest="$1"
    while :; do
        admission_token "${_al_rest%%,*}" || return 1
        case "$_al_rest" in *,*) _al_rest="${_al_rest#*,}" ;; *) return 0 ;; esac
    done
}

# Receiver-owned Git metadata binds isolated workspaces to their mapped project.
# This is scalar data, not sourced shell code. IDs retain a task prefix so that
# confirmed receiver cancellation can reconcile only that task's reservations.
admission_binding() {
    ADMISSION_ID="$1" ADMISSION_PROJECT="$2"
    # This owner's admission operations (request, claim, release) wait for a
    # busy admission lock up to its queue deadline, not the default 2 s.
    _ad_lock_seconds="${HYDRA_ADMISSION_QUEUE_SECONDS:-60}"
    _ab_common="$(hydra_git_common_dir 2>/dev/null)" || return 1
    _ab_context="$_ab_common/hydra/admission-context"
    [ -e "$_ab_context" ] || [ -L "$_ab_context" ] || return 0
    [ -f "$_ab_context" ] && [ ! -L "$_ab_context" ] || return 1
    # Exactly one line: a second read finds nothing.
    {
        IFS=' ' read -r _ab_task _ab_project _ab_seconds _ab_labels _ab_extra || return 1
        ! IFS= read -r _ab_more || return 1
    } < "$_ab_context" || return 1
    [ -z "$_ab_extra" ] || return 1
    case "$_ab_task" in task_*) ;; *) return 1 ;; esac
    admission_token "$_ab_task" && admission_token "$_ab_project" &&
        admission_number "$_ab_seconds" && admission_labels "$_ab_labels" || return 1
    ADMISSION_ID="$_ab_task.$1" ADMISSION_PROJECT="$_ab_project"
    admission_token "$ADMISSION_ID" || return 1
    HYDRA_ADMISSION_QUEUE_SECONDS="$_ab_seconds" HYDRA_ADMISSION_LABELS="$_ab_labels"
    _ad_lock_seconds="$_ab_seconds"
}

# Stops the wait. It gives its request back itself, unless the place was
# granted at this very moment: no command has started, so that is given back.
_admission_wait_stop() {
    trap - INT TERM HUP
    if [ -n "$_aw_pid" ]; then
        kill "$_aw_pid" 2>/dev/null || true
        if wait "$_aw_pid"; then cmd_admission release "$_aw_id" --confirmed >/dev/null 2>&1 || true; fi
    fi
    exit "$1"
}

# Asks for a place and waits for it. One process waits, in the background, so
# that a signal to this shell is acted on at once.
# Usage: admission_wait <id> <project> <response-file>
admission_wait() (
    umask 077
    _aw_id="$1" _aw_response="$3" _aw_pid=''
    trap '_admission_wait_stop 130' INT
    trap '_admission_wait_stop 143' TERM
    trap '_admission_wait_stop 129' HUP
    command -v fleet_binary >/dev/null 2>&1 || _load_lib cmd_fleet
    _aw_binary="$(fleet_binary)" || exit 125
    HYDRA_ADMISSION_LOCK_SECONDS="${_ad_lock_seconds:-}"
    export HYDRA_ADMISSION_LOCK_SECONDS HYDRA_HOME
    "$_aw_binary" admission wait "$_aw_id" "$2" "${HYDRA_ADMISSION_QUEUE_SECONDS:-60}" "${HYDRA_ADMISSION_LABELS:--}" > "$_aw_response" &
    _aw_pid=$!
    if wait "$_aw_pid"; then exit 0; fi
    cat "$_aw_response" >&2
    exit 125
)

# Run a synchronous command after admission; an interrupted owner never executes
# the release below. The caller supplies a fresh execution identity and directory.
admission_command() (
    admission_binding "$1" "$2" || exit 125
    _ac_id="$ADMISSION_ID" _ac_project="$ADMISSION_PROJECT" _ac_evidence="$3"
    shift 3
    admission_wait "$_ac_id" "$_ac_project" "$_ac_evidence/admission.json" || exit 125
    if "$@"; then _ac_status=0; else _ac_status=$?; fi
    (umask 077; cmd_admission release "$_ac_id" --confirmed > "$_ac_evidence/admission-release.json") || true
    exit "$_ac_status"
)

# The lifecycle callback binds HEAD_ADMISSION_ID before launching an agent, and
# marks HEAD_ADMISSION_EFFECTS before setup or agent execution can begin.
admission_head() (
    admission_binding "$1" "$2" || exit 125
    HEAD_ADMISSION_ID="$ADMISSION_ID" _ah_project="$ADMISSION_PROJECT" _ah_profile="$3"
    shift 3
    HEAD_ADMISSION_EFFECTS=0
    _ah_tmp="$(mktemp -d "$HYDRA_HOME/.admission-head.XXXXXX")" || exit 1
    trap 'rm -rf "$_ah_tmp"' 0
    trap 'exit 130' INT
    trap 'exit 143' TERM
    trap 'exit 129' HUP
    admission_wait "$HEAD_ADMISSION_ID" "$_ah_project" "$_ah_tmp/admission.json" || exit 125
    if "$@"; then _ah_status=0; else _ah_status=$?; fi
    if { [ "$_ah_status" -eq 0 ] && [ "$_ah_profile" = none ]; } ||
        { [ "$_ah_status" -ne 0 ] && [ "$HEAD_ADMISSION_EFFECTS" -eq 0 ]; }; then
        cmd_admission release "$HEAD_ADMISSION_ID" --confirmed >/dev/null || exit 1
    elif [ "$_ah_status" -ne 0 ]; then
        cmd_admission unknown "$HEAD_ADMISSION_ID" >/dev/null || true
    fi
    exit "$_ah_status"
)
