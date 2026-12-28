#!/bin/sh
# Disk accounting, policy GC, and worktree doctor commands.

cmd_du() {
    case "${1:-}" in -h|--help) printf '%s\n' 'Usage: hydra du [--json]' '       Lists head worktrees, then leftover worktrees from removed tasks (KIND leftover).'; return 0 ;; esac
    # Leftover worktrees come from the same authority as gc --policy orphaned.
    if [ $# -eq 0 ] || [ "$*" = --json ]; then worktree_orphan_rows 2>/dev/null; fi | fleet_native du "$@"
}

cmd_gc() {
    case "${1:-}" in -h|--help) printf '%s\n' 'Usage: hydra gc --policy orphaned|stopped|archives [--dry-run|--apply] [--include-dirty] [--older-than <days>] [--path <worktree>]' '       --path limits the orphaned policy to one listed worktree'; return 0 ;; esac
    _cgc_policy="" _cgc_apply=0 _cgc_include_dirty=0 _cgc_days=30 _cgc_path=""
    while [ $# -gt 0 ]; do
        case "$1" in
            --policy|--older-than|--path)
                if [ $# -lt 2 ] || [ -z "$2" ]; then cli_error gc invalid_input "$1 requires a value" "run hydra gc --help"; return 1; fi
                case "$1" in --policy) _cgc_policy="$2" ;; --older-than) _cgc_days="$2" ;; --path) _cgc_path="$2" ;; esac
                shift 2 ;;
            --apply) _cgc_apply=1; shift ;;
            --include-dirty) _cgc_include_dirty=1; shift ;;
            --dry-run) _cgc_apply=0; shift ;;
            *) cli_error gc invalid_input "unknown option '$1'" "use --policy orphaned|stopped|archives, --dry-run, or --apply"; return 1 ;;
        esac
    done
    if [ -n "$_cgc_path" ] && [ "$_cgc_policy" != orphaned ]; then
        cli_error gc invalid_input "--path applies only to --policy orphaned" "run hydra gc --policy orphaned --dry-run"
        return 1
    fi
    case "$_cgc_policy" in
        orphaned) worktree_gc_orphaned_rows "$_cgc_apply" "$_cgc_include_dirty" "$_cgc_path" ;;
        stopped) worktree_gc_stopped_rows "$_cgc_apply" "$_cgc_include_dirty" ;;
        archives) fleet_native gc-archives "$_cgc_apply" "$_cgc_days" ;;
        *) cli_error gc invalid_input "a known policy is required" "choose orphaned, stopped, or archives"; return 1 ;;
    esac
}

# Usage: cmd_worktree_unexpected <action> <arguments>; always fails
cmd_worktree_unexpected() {
    cli_invalid worktree "unexpected argument for doctor $1: $2"
}

cmd_worktree() {
    case "${1:-}" in -h|--help) printf '%s\n' 'Usage: hydra worktree doctor status' '       hydra worktree doctor lock|unlock <head> [--dry-run]' '       hydra worktree doctor move <head> <path> [--dry-run]' '       hydra worktree doctor repair [--dry-run|--apply]' '       hydra worktree doctor prune [--apply]'; return 0 ;; esac
    [ "${1:-}" = doctor ] || { cli_error worktree invalid_input "expected doctor" "run hydra worktree doctor <action>"; return 1; }
    shift
    _cwd_action="${1:-status}"
    [ $# -eq 0 ] || shift
    case "$_cwd_action" in
        status)
            [ $# -eq 0 ] || cmd_worktree_unexpected status "$1" || return 1
            git -C "$(get_repo_root)" worktree list --porcelain
            ;;
        lock)
            _cwd_branch="${1:-}"; [ -n "$_cwd_branch" ] || cli_invalid worktree "doctor lock requires a head" || return 1; shift
            _cwd_reason="" _cwd_dry=0
            while [ $# -gt 0 ]; do
                case "$1" in --reason) [ $# -ge 2 ] || cli_invalid worktree "--reason requires a value" || return 1; _cwd_reason="$2"; shift 2 ;; --dry-run) _cwd_dry=1; shift ;; *) cmd_worktree_unexpected lock "$1" || return 1 ;; esac
            done
            worktree_doctor_lock "$_cwd_branch" "$_cwd_reason" "$_cwd_dry"
            ;;
        unlock)
            _cwd_branch="${1:-}"; [ -n "$_cwd_branch" ] || cli_invalid worktree "doctor unlock requires a head" || return 1; shift
            _cwd_dry=0
            [ $# -eq 0 ] || { [ $# -eq 1 ] && [ "$1" = --dry-run ] && _cwd_dry=1; } || cmd_worktree_unexpected unlock "$*" || return 1
            worktree_doctor_unlock "$_cwd_branch" "$_cwd_dry"
            ;;
        move)
            _cwd_branch="${1:-}" _cwd_target="${2:-}"
            if [ -z "$_cwd_branch" ] || [ -z "$_cwd_target" ]; then cli_invalid worktree "doctor move requires a head and a path" || return 1; fi
            shift 2
            _cwd_dry=0
            [ $# -eq 0 ] || { [ $# -eq 1 ] && [ "$1" = --dry-run ] && _cwd_dry=1; } || cmd_worktree_unexpected move "$*" || return 1
            worktree_doctor_move "$_cwd_branch" "$_cwd_target" "$_cwd_dry"
            ;;
        repair)
            _cwd_apply=0
            while [ $# -gt 0 ]; do
                case "$1" in --apply) _cwd_apply=1 ;; --dry-run) _cwd_apply=0 ;; *) cmd_worktree_unexpected repair "$1" || return 1 ;; esac
                shift
            done
            worktree_doctor_repair "$_cwd_apply"
            ;;
        prune)
            _cwd_apply=0
            [ $# -eq 0 ] || { [ $# -eq 1 ] && [ "$1" = --apply ] && _cwd_apply=1; } || cmd_worktree_unexpected prune "$*" || return 1
            worktree_doctor_prune "$_cwd_apply"
            ;;
        *) cli_error worktree invalid_input "unknown doctor action '$_cwd_action'" "use status, lock, unlock, move, repair, or prune"; return 1 ;;
    esac
}
