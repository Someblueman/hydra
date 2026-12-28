#!/bin/sh
# Hydra 1.7 parallel-safety state and evidence helpers.

parallel_validate_name() {
    case "${1:-}" in
        ''|*[!A-Za-z0-9._-]*|[!A-Za-z0-9]*) return 1 ;;
        *) return 0 ;;
    esac
}

parallel_validate_path_pattern() {
    _pvp_pattern="${1:-}"
    case "$_pvp_pattern" in
        ''|/*|*'	'*|*'
'*|../*|*/../*|*/..) return 1 ;;
        *) return 0 ;;
    esac
}

parallel_project_load() {
    PARALLEL_PROJECT_ID=
    hydra_load_project_id || return 1
    PARALLEL_PROJECT_ID="$HYDRA_LOADED_PROJECT_ID"
    PARALLEL_PROJECT_DIR="$(state_v2_project_dir "$PARALLEL_PROJECT_ID")" || return 1
    [ -d "$PARALLEL_PROJECT_DIR" ] || return 1
    export PARALLEL_PROJECT_ID PARALLEL_PROJECT_DIR
}

parallel_head_load() {
    lifecycle_load_head "$1" || return 1
    PARALLEL_HEAD_ID="$LIFECYCLE_HEAD_ID"
    PARALLEL_HEAD_DIR="$LIFECYCLE_HEAD_DIR"
    PARALLEL_BRANCH="$(sed -n '1p' "$LIFECYCLE_HEAD_DIR/branch")"
    PARALLEL_WORKTREE="$(sed -n '1p' "$LIFECYCLE_HEAD_DIR/worktree")"
    PARALLEL_BASE_REF="$(sed -n '1p' "$LIFECYCLE_HEAD_DIR/base-ref")"
    export PARALLEL_HEAD_ID PARALLEL_HEAD_DIR PARALLEL_BRANCH PARALLEL_WORKTREE PARALLEL_BASE_REF
}

parallel_changed_files() {
    _pcf_worktree="$1"
    _pcf_base="$2"
    [ -d "$_pcf_worktree" ] || return 1
    _pcf_changed="$(git -C "$_pcf_worktree" -c core.quotePath=false diff --name-only "$_pcf_base" --)" || return 1
    _pcf_untracked="$(git -C "$_pcf_worktree" -c core.quotePath=false ls-files --others --exclude-standard)" || return 1
    printf '%s\n%s\n' "$_pcf_changed" "$_pcf_untracked" | sed '/^$/d' | LC_ALL=C sort -u
}

# Identify the content of a worktree: the tree a commit of all its tracked
# and untracked, not ignored files would have. Works on a private index and
# object store, so the repository is only read. The index keeps its time, by
# which git knows entries that may have changed since. A tree names only the
# commit of a submodule, so the content of each checked out one is added.
# Usage: parallel_worktree_hash <worktree>
parallel_worktree_hash() (
    cd "$1" || exit 1
    _pwh_index="$(git rev-parse --git-path index)" && _pwh_objects="$(git rev-parse --git-path objects)" || exit 1
    case "$_pwh_objects" in /*) ;; *) _pwh_objects="$(pwd)/$_pwh_objects" ;; esac
    _pwh_tmp="$(mktemp -d "${TMPDIR:-/tmp}/hydra-worktree.XXXXXX")" || exit 1
    trap 'rm -rf "$_pwh_tmp"' EXIT
    mkdir "$_pwh_tmp/objects" || exit 1
    [ ! -f "$_pwh_index" ] || cp -p "$_pwh_index" "$_pwh_tmp/index" || exit 1
    export GIT_INDEX_FILE="$_pwh_tmp/index" GIT_OBJECT_DIRECTORY="$_pwh_tmp/objects" \
        GIT_ALTERNATE_OBJECT_DIRECTORIES="$_pwh_objects"
    git add -A >/dev/null 2>&1 && _pwh_tree="$(git write-tree)" && \
        git -c core.quotePath=false ls-files -s > "$_pwh_tmp/files" || exit 1
    unset GIT_INDEX_FILE GIT_OBJECT_DIRECTORY GIT_ALTERNATE_OBJECT_DIRECTORIES
    sed -n 's/^160000 [^	]*	//p' "$_pwh_tmp/files" > "$_pwh_tmp/submodules" || exit 1
    printf '%s\n' "$_pwh_tree" > "$_pwh_tmp/hashes"
    while IFS= read -r _pwh_path; do
        # Git quotes a name with a control character, a quote or a backslash.
        case "$_pwh_path" in \"*) exit 1 ;; esac
        [ -e "$_pwh_path/.git" ] || continue
        parallel_worktree_hash "./$_pwh_path" >> "$_pwh_tmp/hashes" || exit 1
    done < "$_pwh_tmp/submodules"
    if [ "$(wc -l < "$_pwh_tmp/hashes")" -eq 1 ]; then printf '%s\n' "$_pwh_tree"
    else git hash-object --stdin < "$_pwh_tmp/hashes"; fi
)

# True when a gate's latest run passed on what the loaded head's worktree holds
# now: the same commit and the same uncommitted content.
# Usage: parallel_gate_current <gate-directory>
parallel_gate_current() {
    _pgc_commit="$(git -C "$PARALLEL_WORKTREE" rev-parse HEAD)" || return 1
    _pgc_hash="$(parallel_worktree_hash "$PARALLEL_WORKTREE")" || return 1
    [ "$(sed -n '1p' "$1/latest-status" 2>/dev/null || true)" = 0 ] && \
        [ "$(sed -n '1p' "$1/latest-head-commit" 2>/dev/null || true)" = "$_pgc_commit" ] && \
        [ "$(sed -n '1p' "$1/latest-worktree-hash" 2>/dev/null || true)" = "$_pgc_hash" ]
}
