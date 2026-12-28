#!/bin/sh
# 'hydra tui': option dispatch for the native control centre and the private
# data, output and attach entry points it calls back into.

# Entry point for TUI command
# Usage: cmd_tui [option ...]
# Returns: the native control centre's status, 1 when it is unavailable,
#          2 on a usage error
cmd_tui() {
    case "${1:-}" in
        --attach)
            shift
            _load_lib tui_attach
            tui_attach_instance "$@"
            ;;
        --capabilities)
            shift
            if [ "${1:-}" = --json ]; then
                shift
                [ $# -eq 0 ] || return 2
                tui_native_capabilities 1
            else
                [ $# -eq 0 ] || return 2
                tui_native_capabilities 0
            fi
            ;;
        --remote-data)
            shift
            case "$*" in ''|--now) ;; *) return 2 ;; esac
            tui_native_emit_remote_data "$@"
            ;;
        --attention-data)
            shift
            [ $# -eq 0 ] || return 2
            tui_native_emit_attention_data
            ;;
        --onboarding-home)
            shift
            [ $# -eq 0 ] || return 2
            tui_native_onboarding_home
            ;;
        --orphan-rows)
            shift
            [ $# -eq 0 ] || return 2
            _load_lib cmd_fleet
            fleet_native leftover-rows
            ;;
        --diff-data)
            shift
            [ $# -eq 1 ] || return 2
            _load_libs lifecycle tui_diff
            tui_diff "$1"
            ;;
        --settings-data)
            shift
            _load_lib cmd_fleet
            fleet_native settings-rows "$@"
            ;;
        --set)
            shift
            _load_lib cmd_fleet
            fleet_native settings-set "$@"
            ;;
        --head-output)
            shift
            [ $# -eq 1 ] || return 2
            _load_lib cmd_fleet
            _load_lib tui_head_output
            tui_head_output "$1"
            ;;
        --headless-fixture)
            shift
            tui_native_exec --headless-fixture "$@"
            ;;
        --print-keys)
            shift
            [ $# -eq 0 ] || return 2
            tui_native_exec --print-keys
            ;;
        '')
            tui_native_run
            ;;
        --task|--view|--theme|--ascii|--no-color|--no-motion|--location)
            tui_native_run "$@"
            ;;
        *)
            echo "Error: unknown TUI option '$1'" >&2
            echo "Usage: hydra tui [--capabilities [--json]|--task BRANCH|--view NAME|--location all|local|remote|HOST|--theme NAME|--ascii|--no-color|--no-motion|--set NAME VALUE|--print-keys|--headless-fixture FILE ...]" >&2
            return 2
            ;;
    esac
}
