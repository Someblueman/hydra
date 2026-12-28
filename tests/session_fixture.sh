#!/bin/sh
# Sourced by the session summary and maintenance tests, with root set: a trusted
# repository, the libraries loaded, and helpers to find and drive its heads.
# shellcheck disable=SC2034 # The sourcing test reads these.
test_root="$(mktemp -d "${TMPDIR:-/tmp}/hydra-test.XXXXXX")"
repo="$test_root/repo"
export HYDRA_HOME="$test_root/home" HYDRA_NONINTERACTIVE=1 HYDRA_NO_SWITCH=1 HYDRA_SKIP_AI=1
hydra="${root:?}/bin/hydra"
mkdir -p "$repo"
# Hydra refuses a group-writable home; the caller's umask may be 002.
(umask 077; mkdir -p "$HYDRA_HOME")
unset TMUX TMUX_PANE HYDRA_HEAD_ID HYDRA_INSTANCE_ID
# The cleanup stops this server: it must never be the developer's own.
TMUX_TMPDIR="$test_root/tmux"
export TMUX_TMPDIR
mkdir -p "$TMUX_TMPDIR"
# shellcheck source=/dev/null
. "$root/tests/helpers.sh"
for library in output locks identity state_v2 events workflow_sessions cmd_fleet; do
    # shellcheck source=/dev/null
    . "$root/lib/$library.sh"
done

cleanup() {
    tmux kill-server 2>/dev/null || true
    cd / 2>/dev/null || true
    rm -rf "$test_root"
}
trap cleanup EXIT
test_exit_on_signals

test_git_repo "$repo"
git -C "$repo" commit --allow-empty -qm fixture
cd "$repo" || exit 1
"$hydra" init --no-agent --trust >/dev/null || exit 1
project="$(hydra_get_project_id)"
project_dir="$(state_v2_project_dir "$project")"
summaries="$project_dir/sessions"
tab="$(printf '\t')"

head_of() { state_v2_find_head_by_branch "$project" "$1"; }
head_dir_of() { state_v2_head_dir "$project" "$(head_of "$1")"; }
instance_of() { sed -n '1p' "$(head_dir_of "$1")/current-instance"; }
activity() {
    printf '{"schema_version":1,"instance_id":"%s","kind":"activity","state":"%s","since":%s}\n' \
        "$(instance_of "$1")" "$2" "$(($(date +%s) - ${3:-0}))" | "$hydra" adapter activity "$1" >/dev/null 2>&1
}
