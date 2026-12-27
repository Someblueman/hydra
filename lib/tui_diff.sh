#!/bin/sh
# Private native-TUI adapter: what a head changed since it started, new files
# included, as one bounded text for the control centre's diff page.

# The longest patch passed on; the page says when it was cut.
TUI_DIFF_LIMIT=6291456

# Usage: tui_diff_base_name <worktree> <commit>
# Prints the main branch when the head started on it, else nothing.
tui_diff_base_name() {
    for _tdb_name in "$(git -C "$1" symbolic-ref --short -q refs/remotes/origin/HEAD)" main master; do
        [ -n "$_tdb_name" ] || continue
        if git -C "$1" merge-base --is-ancestor "$2" "$_tdb_name" 2>/dev/null; then
            printf '%s\n' "${_tdb_name#origin/}"
            return 0
        fi
    done
}

# Usage: tui_diff_untracked <worktree> <directory>
# The files the copied index does not have; a repository ends with a slash.
tui_diff_untracked() {
    GIT_INDEX_FILE="$2/index" git -C "$1" -c core.quotePath=false ls-files --others --exclude-standard 2> "$2/reason"
}

# Usage: tui_diff_add <worktree> <index> <untracked-list>
# A repository without a commit cannot be compared. Git before 2.56 refuses to
# add one; later ones add it, and every diff fails from then on.
tui_diff_add() {
    _tda_tree="$1" _tda_index="$2" _tda_list="$3"
    set -- .
    while IFS= read -r _tda_name; do
        case "$_tda_name" in */) ;; *) continue ;; esac
        git -C "$_tda_tree/$_tda_name" rev-parse --verify -q HEAD >/dev/null 2>&1 || set -- "$@" ":(exclude,literal)${_tda_name%/}"
    done < "$_tda_list"
    GIT_INDEX_FILE="$_tda_index" git -C "$_tda_tree" add --intent-to-add --ignore-errors -- "$@" >/dev/null 2>&1 || :
}

# Usage: tui_diff_patch <worktree> <commit> <directory>
# Writes <directory>/patch. New files are in no diff until git knows them.
# They are added, as names only, to a copy of the index, so the agent's own
# index is never touched. What git cannot compare is left out and named in
# <directory>/left. When git fails, <directory>/reason says why.
tui_diff_patch() {
    _tdp_index="$(git -C "$1" rev-parse --git-path index)" || return 1
    case "$_tdp_index" in /*) ;; *) _tdp_index="$1/$_tdp_index" ;; esac
    if [ -f "$_tdp_index" ]; then cp "$_tdp_index" "$3/index" 2> "$3/reason" || return 1; fi
    tui_diff_untracked "$1" "$3" > "$3/new" || return 1
    tui_diff_add "$1" "$3/index" "$3/new"
    tui_diff_untracked "$1" "$3" > "$3/left" || return 1
    # head ends git once it has enough, which is no failure of git's.
    {
        GIT_INDEX_FILE="$3/index" git -C "$1" -c core.quotePath=false -c diff.noprefix=false -c diff.mnemonicPrefix=false \
            --no-pager diff --no-color --no-ext-diff --no-textconv --find-renames --unified=3 \
            --src-prefix=a/ --dst-prefix=b/ "$2" -- 2> "$3/reason" || echo failed > "$3/failed"
    } | head -c "$((TUI_DIFF_LIMIT + 1))" > "$3/patch" || return 1
    [ ! -f "$3/failed" ] || [ "$(wc -c < "$3/patch")" -gt "$TUI_DIFF_LIMIT" ]
}

# Usage: tui_diff <branch>
# HYDRA_DIFF<TAB>1, then ERROR<TAB>reason, or BASE<TAB>commit<TAB>name, where
# new files are missing LEFT<TAB>count<TAB>the first, and PATCH<TAB>whole|cut
# with the patch after it.
tui_diff() {
    printf 'HYDRA_DIFF\t1\n'
    lifecycle_load_head "$1" 2>/dev/null || { printf 'ERROR\tHydra has no record of this head\n'; return 0; }
    git_isolate_config
    _td_tree="$(sed -n '1p' "$LIFECYCLE_HEAD_DIR/worktree")"
    _td_base="$(sed -n '1p' "$LIFECYCLE_HEAD_DIR/base-ref")"
    [ -d "$_td_tree" ] || { printf 'ERROR\tIts worktree is gone; the branch may still hold the work\n'; return 0; }
    git -C "$_td_tree" rev-parse --verify -q "$_td_base^{commit}" >/dev/null ||
        { printf 'ERROR\tThe commit it started from is not in this repository\n'; return 0; }
    _td_dir="$(mktemp -d "${TMPDIR:-/tmp}/hydra-tui-diff.XXXXXX")" || return 1
    trap 'rm -rf "$_td_dir"' EXIT
    trap 'exit 1' HUP INT TERM
    if ! tui_diff_patch "$_td_tree" "$_td_base" "$_td_dir"; then
        printf 'ERROR\tgit could not compare the files: %s\n' "$(sed -n '1p' "$_td_dir/reason" 2>/dev/null | tr '\t' ' ' | cut -c 1-110)"
        return 0
    fi
    _td_size="$(wc -c < "$_td_dir/patch")"
    printf 'BASE\t%s\t%s\n' "$_td_base" "$(tui_diff_base_name "$_td_tree" "$_td_base")"
    if [ -s "$_td_dir/left" ]; then
        printf 'LEFT\t%d\t%s\n' "$(wc -l < "$_td_dir/left")" "$(sed -n '1p' "$_td_dir/left")"
    fi
    if [ "$_td_size" -gt "$TUI_DIFF_LIMIT" ]; then printf 'PATCH\tcut\n'; else printf 'PATCH\twhole\n'; fi
    head -c "$TUI_DIFF_LIMIT" "$_td_dir/patch"
}
