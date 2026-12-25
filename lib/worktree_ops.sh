#!/bin/sh
# Hydra 1.7 worktree disk accounting, garbage collection, and repair helpers.

worktree_du_rows() {
    parallel_project_load || return 1
    for _wdr_head in "$PARALLEL_PROJECT_DIR"/heads/head_*; do
        [ -d "$_wdr_head" ] || continue
        _wdr_branch="$(sed -n '1p' "$_wdr_head/branch" 2>/dev/null || true)"
        _wdr_path="$(sed -n '1p' "$_wdr_head/worktree" 2>/dev/null || true)"
        if [ -d "$_wdr_path" ]; then
            _wdr_worktree_kib="$(du -sk "$_wdr_path" 2>/dev/null | awk '{print $1}')"
        else
            _wdr_worktree_kib=0
        fi
        _wdr_state_kib="$(du -sk "$_wdr_head" 2>/dev/null | awk '{print $1}')"
        printf '%s\t%s\t%s\t%s\t%s\n' "$(basename "$_wdr_head")" "$_wdr_branch" "$_wdr_worktree_kib" "$_wdr_state_kib" "$_wdr_path"
    done
}

# Physical form of an existing directory, or the path unchanged.
worktree_physical_path() {
    (CDPATH='' cd -- "$1" 2>/dev/null && pwd -P) || printf '%s\n' "$1"
}

# Recorded head worktree paths, as stored and in physical form, one per line.
worktree_recorded_head_paths() {
    for _wrhp_head in "$PARALLEL_PROJECT_DIR"/heads/head_*; do
        state_v2_read_scalar "$_wrhp_head/worktree"
        _wrhp_path="$STATE_V2_SCALAR"
        [ -n "$_wrhp_path" ] || continue
        printf '%s\n' "$_wrhp_path"
        [ ! -d "$_wrhp_path" ] || worktree_physical_path "$_wrhp_path"
    done
}

# The single orphaned-worktree authority for gc, doctor, cleanup and the TUI.
# A worktree is an orphan only when Hydra provably created it: an
# identity-scoped head_<id> directory directly under this project's recorded
# worktree root whose head record is gone and that no head record refers to.
# Sibling worktrees, legacy hydra-<branch> names and other paths under the root
# (such as integration worktrees) are never candidates. Read-only and lock-free.
# Output: <clean|dirty>\t<branch, or - when detached>\t<path>
worktree_orphan_rows() {
    parallel_project_load || return 1
    _wor_root="$(project_worktree_root "$PARALLEL_PROJECT_ID")" || return 1
    _wor_repo="$(get_repo_root)" || return 1
    _wor_list="$(git -C "$_wor_repo" worktree list --porcelain)" || return 1
    _wor_known="$(worktree_recorded_head_paths)"
    _wor_tab="$(printf '\t')"
    while IFS="$_wor_tab" read -r _wor_branch _wor_path; do
        case "$_wor_path" in "$_wor_root"/head_*) ;; *) continue ;; esac
        _wor_name="${_wor_path#"$_wor_root"/}"
        if ! hydra_valid_id "$_wor_name" || [ ! -d "$_wor_path" ]; then continue; fi
        [ ! -d "$PARALLEL_PROJECT_DIR/heads/$_wor_name" ] || continue
        printf '%s\n' "$_wor_known" | grep -Fqx -e "$_wor_path" -e "$(worktree_physical_path "$_wor_path")" && continue
        # A status failure counts as dirty so unreadable work is never discarded.
        if _wor_dirty="$(git -C "$_wor_path" status --porcelain=v1 2>/dev/null)" && [ -z "$_wor_dirty" ]; then
            printf 'clean\t%s\t%s\n' "$_wor_branch" "$_wor_path"
        else
            printf 'dirty\t%s\t%s\n' "$_wor_branch" "$_wor_path"
        fi
    done <<EOF
$(printf '%s\n' "$_wor_list" | awk '
    function flush() { if (path != "") printf "%s\t%s\n", branch, path }
    /^worktree / { flush(); path = substr($0, 10); branch = "-"; next }
    /^branch / { branch = substr($0, 8); sub(/^refs\/heads\//, "", branch); next }
    END { flush() }')
EOF
}

# Size of a directory in KiB, or "unknown" when du fails or runs past the
# budget in whole seconds, so a huge tree cannot stall doctor, du or the TUI.
# Usage: worktree_size_kib <path> [seconds, default HYDRA_WORKTREE_SIZE_TIMEOUT or 5]
worktree_size_kib() {
    _wsk_limit="${2:-${HYDRA_WORKTREE_SIZE_TIMEOUT:-5}}"
    case "$_wsk_limit" in ''|*[!0-9]*) _wsk_limit=5 ;; esac
    _wsk_out="$(mktemp "${TMPDIR:-/tmp}/hydra-size.XXXXXX")" || { printf 'unknown\n'; return 0; }
    du -sk "$1" > "$_wsk_out" 2>/dev/null &
    _wsk_pid=$!
    _wsk_ticks=$((_wsk_limit * 10))
    while [ "$_wsk_ticks" -gt 0 ] && kill -0 "$_wsk_pid" 2>/dev/null; do
        sleep 0.1
        _wsk_ticks=$((_wsk_ticks - 1))
    done
    _wsk_kib=""
    if kill -0 "$_wsk_pid" 2>/dev/null; then
        kill "$_wsk_pid" 2>/dev/null || true
        wait "$_wsk_pid" 2>/dev/null || true
    elif wait "$_wsk_pid"; then
        _wsk_kib="$(awk 'NR == 1 { print $1 }' "$_wsk_out")"
    fi
    rm -f "$_wsk_out"
    case "$_wsk_kib" in ''|*[!0-9]*) printf 'unknown\n' ;; *) printf '%s\n' "$_wsk_kib" ;; esac
}

# Human-readable size for KiB, or "size unknown".
worktree_format_kib() {
    case "${1:-}" in ''|*[!0-9]*) printf 'size unknown\n'; return 0 ;; esac
    awk -v kib="$1" 'BEGIN {
        split("KiB MiB GiB TiB", unit, " "); i = 1; v = kib
        while (v >= 1024 && i < 4) { v /= 1024; i++ }
        if (i == 1) printf "%d %s\n", v, unit[i]; else printf "%.1f %s\n", v, unit[i]
    }'
}

# Cached leftover-worktree size for frequently refreshed views. Leftover
# worktrees are idle, so a measured size is reused for five minutes and an
# unknown one for a minute. The cache is disposable derived data.
# Usage: worktree_cached_size_kib <path> <seconds> <measure 1|0>
# Returns 0 for a cache hit, 2 after a fresh measurement, 1 when not measured.
worktree_cached_size_kib() {
    _wcsk_file="$HYDRA_HOME/cache/worktree-size/$(basename "$1")"
    _wcsk_now="$(date +%s)"
    if [ -f "$_wcsk_file" ]; then
        _wcsk_line="$(sed -n '1p' "$_wcsk_file" 2>/dev/null || true)"
        _wcsk_at="${_wcsk_line%%	*}"
        _wcsk_rest="${_wcsk_line#*	}"
        _wcsk_kib="${_wcsk_rest%%	*}"
        _wcsk_ttl=300
        [ "$_wcsk_kib" != unknown ] || _wcsk_ttl=60
        case "$_wcsk_at" in
            ''|*[!0-9]*) ;;
            *) if [ "${_wcsk_rest#*	}" = "$1" ] && [ $((_wcsk_now - _wcsk_at)) -lt "$_wcsk_ttl" ]; then
                   printf '%s\n' "$_wcsk_kib"
                   return 0
               fi ;;
        esac
    fi
    if [ "$3" -ne 1 ]; then
        printf 'unknown\n'
        return 1
    fi
    _wcsk_kib="$(worktree_size_kib "$1" "$2")"
    if hydra_private_mkdir "$(dirname "$_wcsk_file")" 2>/dev/null &&
        _wcsk_tmp="$(mktemp "$_wcsk_file.XXXXXX" 2>/dev/null)"; then
        if ! { printf '%s\t%s\t%s\n' "$_wcsk_now" "$_wcsk_kib" "$1" > "$_wcsk_tmp" && mv -f "$_wcsk_tmp" "$_wcsk_file"; }; then
            rm -f "$_wcsk_tmp"
        fi
    fi
    printf '%s\n' "$_wcsk_kib"
    return 2
}

# Leftover worktrees with a bounded size measurement.
# Usage: worktree_orphan_sized_rows [fresh|cached]
# fresh measures every row (doctor, du); cached reuses recent sizes and measures
# at most three uncached rows per call (the TUI snapshot refreshes every few seconds).
# Output: <clean|dirty>\t<branch>\t<kib|unknown>\t<path>
worktree_orphan_sized_rows() {
    _wosr_mode="${1:-fresh}"
    _wosr_rows="$(worktree_orphan_rows)" || return 1
    _wosr_tab="$(printf '\t')"
    _wosr_budget=3
    while IFS="$_wosr_tab" read -r _wosr_state _wosr_branch _wosr_path; do
        [ -n "$_wosr_path" ] || continue
        if [ "$_wosr_mode" = fresh ]; then
            _wosr_kib="$(worktree_size_kib "$_wosr_path")"
        else
            _wosr_measure=0
            [ "$_wosr_budget" -le 0 ] || _wosr_measure=1
            _wosr_kib="$(worktree_cached_size_kib "$_wosr_path" 1 "$_wosr_measure")"
            [ $? -ne 2 ] || _wosr_budget=$((_wosr_budget - 1))
        fi
        printf '%s\t%s\t%s\t%s\n' "$_wosr_state" "$_wosr_branch" "$_wosr_kib" "$_wosr_path"
    done <<EOF
$_wosr_rows
EOF
}

# Remove (or with apply=0 preview) orphaned worktrees. Dirty worktrees need
# include_dirty=1. An optional path limits the run to that one worktree.
worktree_gc_orphaned_rows() {
    _wgor_apply="$1"
    _wgor_include_dirty="$2"
    _wgor_only="${3:-}"
    parallel_project_load || return 1
    _wgor_repo="$(get_repo_root)" || return 1
    [ -z "$_wgor_only" ] || _wgor_only="$(worktree_physical_path "$_wgor_only")"
    _wgor_lock="worktree_project_${PARALLEL_PROJECT_ID}"
    acquire_lock "$_wgor_lock" "orphaned worktree GC" || return 1
    if ! _wgor_rows="$(worktree_orphan_rows)"; then
        release_lock "$_wgor_lock"
        return 1
    fi
    _wgor_tab="$(printf '\t')"
    _wgor_matched=0
    _wgor_status=0
    while IFS="$_wgor_tab" read -r _wgor_state _wgor_branch _wgor_path; do
        [ -n "$_wgor_path" ] || continue
        if [ -n "$_wgor_only" ] && [ "$(worktree_physical_path "$_wgor_path")" != "$_wgor_only" ]; then
            continue
        fi
        _wgor_matched=1
        if [ "$_wgor_state" != clean ] && [ "$_wgor_include_dirty" -eq 0 ]; then
            printf 'preserved-dirty\t%s\n' "$_wgor_path"
        elif [ "$_wgor_apply" -eq 0 ]; then
            printf 'would-remove-orphan\t%s\n' "$_wgor_path"
        elif [ "$_wgor_state" != clean ] && git -C "$_wgor_repo" worktree remove --force "$_wgor_path"; then
            printf 'removed-orphan-dirty\t%s\n' "$_wgor_path"
        elif [ "$_wgor_state" = clean ] && git -C "$_wgor_repo" worktree remove "$_wgor_path"; then
            printf 'removed-orphan\t%s\n' "$_wgor_path"
        else
            printf 'failed\t%s\n' "$_wgor_path"
            _wgor_status=1
        fi
    done <<EOF
$_wgor_rows
EOF
    release_lock "$_wgor_lock"
    if [ -n "$_wgor_only" ] && [ "$_wgor_matched" -eq 0 ]; then
        cli_error gc not_found "'$3' is not a leftover Hydra worktree" "run hydra gc --policy orphaned --dry-run to list them"
        return 1
    fi
    return "$_wgor_status"
}

worktree_gc_stopped_rows() {
    _wgsr_apply="$1"
    _wgsr_include_dirty="$2"
    parallel_project_load || return 1
    _wgsr_repo="$(get_repo_root)" || return 1
    _wgsr_status=0
    for _wgsr_head in "$PARALLEL_PROJECT_DIR"/heads/head_*; do
        [ -d "$_wgsr_head" ] || continue
        [ "$(sed -n '1p' "$_wgsr_head/desired-state" 2>/dev/null || true)" = stopped ] || continue
        _wgsr_lock="head_$(basename "$_wgsr_head")"
        acquire_lock "$_wgsr_lock" "stopped worktree GC" "$(basename "$_wgsr_head")" || return 1
        if [ "$(sed -n '1p' "$_wgsr_head/desired-state" 2>/dev/null || true)" != stopped ]; then
            release_lock "$_wgsr_lock"
            continue
        fi
        _wgsr_path="$(sed -n '1p' "$_wgsr_head/worktree" 2>/dev/null || true)"
        if [ ! -d "$_wgsr_path" ]; then
            release_lock "$_wgsr_lock"
            continue
        fi
        _wgsr_dirty="$(git -C "$_wgsr_path" status --porcelain=v1 2>/dev/null || true)"
        if [ -n "$_wgsr_dirty" ] && [ "$_wgsr_include_dirty" -eq 0 ]; then
            printf 'preserved-dirty\t%s\n' "$_wgsr_path"
        elif [ "$_wgsr_apply" -eq 0 ]; then
            printf 'would-remove-stopped\t%s\n' "$_wgsr_path"
        elif [ -n "$_wgsr_dirty" ] && git -C "$_wgsr_repo" worktree remove --force "$_wgsr_path"; then
            printf 'removed-stopped-dirty\t%s\n' "$_wgsr_path"
        elif [ -z "$_wgsr_dirty" ] && git -C "$_wgsr_repo" worktree remove "$_wgsr_path"; then
            printf 'removed-stopped\t%s\n' "$_wgsr_path"
        else
            printf 'failed\t%s\n' "$_wgsr_path"
            _wgsr_status=1
        fi
        release_lock "$_wgsr_lock"
    done
    return "$_wgsr_status"
}

worktree_gc_archive_rows() {
    _wgar_apply="$1"
    _wgar_days="$2"
    case "$_wgar_days" in ''|*[!0-9]*) return 1 ;; esac
    parallel_project_load || return 1
    _wgar_now="$(date +%s)"
    _wgar_age=$((_wgar_days * 86400))
    for _wgar_head in "$PARALLEL_PROJECT_DIR"/heads/head_*; do
        [ -d "$_wgar_head" ] || continue
        _wgar_head_id="$(basename "$_wgar_head")"
        _wgar_context_lock="context_${_wgar_head_id}"
        _wgar_integration_lock="integration_${_wgar_head_id}"
        acquire_lock "$_wgar_context_lock" "context archive GC" "$_wgar_head_id" || return 1
        acquire_lock "$_wgar_integration_lock" "integration archive GC" "$_wgar_head_id" || {
            release_lock "$_wgar_context_lock"
            return 1
        }
        for _wgar_parent in "$_wgar_head/context-packs" "$_wgar_head"/archives/*; do
            [ -d "$_wgar_parent" ] || continue
            for _wgar_dir in "$_wgar_parent"/*; do
                [ -d "$_wgar_dir" ] || continue
                _wgar_created="$(sed -n '1p' "$_wgar_dir/created-at" 2>/dev/null || true)"
                case "$_wgar_created" in ''|*[!0-9]*) continue ;; esac
                [ $((_wgar_now - _wgar_created)) -ge "$_wgar_age" ] || continue
                if [ "$_wgar_apply" -eq 0 ]; then
                    printf 'would-remove-archive\t%s\n' "$_wgar_dir"
                else
                    rm -rf "$_wgar_dir"
                    printf 'removed-archive\t%s\n' "$_wgar_dir"
                fi
            done
        done
        integration_release_locks "$_wgar_integration_lock" "$_wgar_context_lock"
    done
}

worktree_doctor_lock() {
    _wdl_branch="$1"
    _wdl_reason="$2"
    _wdl_dry="$3"
    parallel_head_load "$_wdl_branch" || return 1
    if [ "$_wdl_dry" -eq 1 ]; then
        printf 'would-lock\t%s\n' "$PARALLEL_WORKTREE"
        return 0
    fi
    if [ -n "$_wdl_reason" ]; then
        git -C "$PARALLEL_WORKTREE" worktree lock --reason "$_wdl_reason" "$PARALLEL_WORKTREE"
    else
        git -C "$PARALLEL_WORKTREE" worktree lock "$PARALLEL_WORKTREE"
    fi
}

worktree_doctor_unlock() {
    _wdu_branch="$1"
    _wdu_dry="$2"
    parallel_head_load "$_wdu_branch" || return 1
    if [ "$_wdu_dry" -eq 1 ]; then
        printf 'would-unlock\t%s\n' "$PARALLEL_WORKTREE"
    else
        git -C "$PARALLEL_WORKTREE" worktree unlock "$PARALLEL_WORKTREE"
    fi
}

worktree_doctor_move() {
    _wdm_branch="$1"
    _wdm_target="$2"
    _wdm_dry="$3"
    parallel_head_load "$_wdm_branch" || return 1
    parallel_validate_path_pattern "${_wdm_target#/}" || return 1
    # Resolve against the caller before git -C changes the command's directory.
    _wdm_parent="$(CDPATH='' cd -- "$(dirname "$_wdm_target")" && pwd -P)" || return 1
    _wdm_target="$_wdm_parent/$(basename "$_wdm_target")"
    [ ! -e "$_wdm_target" ] || return 1
    _wdm_lock="head_${PARALLEL_HEAD_ID}"
    acquire_lock "$_wdm_lock" "worktree path move" "$PARALLEL_HEAD_ID" || return 1
    _wdm_session="$(sed -n '1p' "$PARALLEL_HEAD_DIR/session")"
    if tmux_session_exists "$_wdm_session"; then
        echo "Error: stop the tmux session before moving its worktree" >&2
        release_lock "$_wdm_lock"
        return 1
    fi
    if [ "$(sed -n '1p' "$PARALLEL_HEAD_DIR/desired-state" 2>/dev/null || true)" != stopped ]; then
        echo "Error: mark the head stopped before moving its worktree" >&2
        release_lock "$_wdm_lock"
        return 1
    fi
    integration_require_clean "$PARALLEL_WORKTREE" "head '$_wdm_branch'" || {
        release_lock "$_wdm_lock"
        return 1
    }
    if [ "$_wdm_dry" -eq 1 ]; then
        printf 'would-move\t%s\t%s\n' "$PARALLEL_WORKTREE" "$_wdm_target"
        release_lock "$_wdm_lock"
        return 0
    fi
    _wdm_old="$PARALLEL_WORKTREE"
    git -C "$(get_repo_root)" worktree move "$_wdm_old" "$_wdm_target" || {
        release_lock "$_wdm_lock"
        return 1
    }
    if ! state_v2_write_scalar "$PARALLEL_HEAD_DIR/worktree" "$_wdm_target"; then
        release_lock "$_wdm_lock"
        git -C "$(get_repo_root)" worktree move "$_wdm_target" "$_wdm_old" >/dev/null 2>&1 || true
        return 1
    fi
    release_lock "$_wdm_lock"
}

worktree_doctor_repair() {
    _wdr_apply="$1"
    _wdr_repo="$(get_repo_root)" || return 1
    parallel_project_load || return 1
    for _wdr_head in "$PARALLEL_PROJECT_DIR"/heads/head_*; do
        [ -d "$_wdr_head" ] || continue
        _wdr_path="$(sed -n '1p' "$_wdr_head/worktree" 2>/dev/null || true)"
        [ -n "$_wdr_path" ] || continue
        # Older doctor move stored a relative destination passed to git -C.
        # Explicit repair normalizes those records against the repository root.
        case "$_wdr_path" in
            /*) ;;
            *) _wdr_path="$(CDPATH='' cd -- "$_wdr_repo/$_wdr_path" && pwd -P)" || return 1 ;;
        esac
        if [ "$_wdr_apply" -eq 0 ]; then
            printf 'would-repair\t%s\n' "$_wdr_path"
        else
            _wdr_lock="head_$(basename "$_wdr_head")"
            acquire_lock "$_wdr_lock" "worktree repair" "$(basename "$_wdr_head")" || return 1
            git -C "$_wdr_repo" worktree repair "$_wdr_path" || {
                release_lock "$_wdr_lock"
                return 1
            }
            state_v2_write_scalar "$_wdr_head/worktree" "$_wdr_path" || {
                release_lock "$_wdr_lock"
                return 1
            }
            printf 'repaired\t%s\n' "$_wdr_path"
            release_lock "$_wdr_lock"
        fi
    done
}

worktree_doctor_prune() {
    _wdp_apply="$1"
    _wdp_repo="$(get_repo_root)" || return 1
    if [ "$_wdp_apply" -eq 0 ]; then
        git -C "$_wdp_repo" worktree prune --dry-run --verbose
    else
        parallel_project_load || return 1
        _wdp_lock="worktree_project_${PARALLEL_PROJECT_ID}"
        acquire_lock "$_wdp_lock" "worktree prune" || return 1
        git -C "$_wdp_repo" worktree prune --verbose
        _wdp_status=$?
        release_lock "$_wdp_lock"
        return "$_wdp_status"
    fi
}
