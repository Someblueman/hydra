#!/bin/sh

# Usage: workflow_native_driver
# Prints the hydra-fleet that drives runs. Every run is driven by
# `hydra-fleet workflow-drive`; there is no shell driver. Without a hydra-fleet
# that answers the capability probe (none installed, or one built before the
# native driver or for another run layout), or with HYDRA_NATIVE_DRIVER=0, which
# once selected the removed shell driver, it prints one error and returns 1.
# No other value of HYDRA_NATIVE_DRIVER has an effect.
workflow_native_driver() {
    _wnd_next="build it with make build-fleet (it needs JSON-C development files and pkg-config) and install it with ./install.sh, which puts it at <prefix>/libexec/hydra/hydra-fleet, or point HYDRA_FLEET_BIN at one"
    if [ "${HYDRA_NATIVE_DRIVER:-}" = 0 ]; then
        cli_error workflow helper_missing "workflows need the hydra-fleet helper: the shell workflow driver was removed, so HYDRA_NATIVE_DRIVER=0 no longer selects it, and nothing was started" "unset HYDRA_NATIVE_DRIVER; $_wnd_next"
        return 1
    fi
    if ! _wnd_binary="$(fleet_binary 2>/dev/null)"; then
        cli_error workflow helper_missing "workflows need the hydra-fleet helper, which was not found: workflows are unavailable and nothing was started" "$_wnd_next"
        return 1
    fi
    if [ "$("$_wnd_binary" workflow-drive --capability 2>/dev/null)" != 'workflow-drive 1' ]; then
        cli_error workflow helper_unsupported "workflows need the hydra-fleet helper, and $_wnd_binary is too old or for another run layout (it does not answer workflow-drive 1): workflows are unavailable and nothing was started" "$_wnd_next"
        return 1
    fi
    printf '%s\n' "$_wnd_binary"
}

cmd_workflow() {
    _cw_action="${1:-}"
    case "$_cw_action" in
        tui-data)
            _load_lib workflow_tui
            workflow_tui_data
            ;;
        attention)
            _load_lib workflow_attention
            workflow_attention "$@"
            ;;
        attention-data)
            _load_lib workflow_attention
            workflow_attention_data "$@"
            ;;
        attention-seen)
            _load_lib workflow_attention
            workflow_attention_seen "$@"
            ;;
        --workspace-links)
            [ "$#" -eq 1 ] || return 2
            _load_lib workflow_links
            workflow_links
            ;;
        --workspace-control)
            _load_lib workflow_control
            shift
            workflow_control "$@"
            ;;
        --workspace-evidence)
            _load_lib workflow_evidence
            shift
            workflow_evidence "$@"
            ;;
        statistics-data)
            [ "$#" -eq 1 ] || return 2
            _load_lib workflow_statistics
            workflow_statistics_data
            ;;
        statistics-json)
            [ "$#" -eq 1 ] || return 2
            _load_lib workflow_statistics
            _load_lib core
            _cw_tmp="$(mktemp "${TMPDIR:-/tmp}/hydra-statistics.XXXXXX")" || return 1
            trap 'rm -f "$_cw_tmp"' EXIT HUP INT TERM
            workflow_statistics_data >"$_cw_tmp" || return 1
            _cw_core="$(hydra_core_path 2>/dev/null || true)"
            [ -x "$_cw_core" ] || { cli_error workflow unavailable "native statistics exporter unavailable" "build hydra-core"; return 1; }
            "$_cw_core" statistics-json "$_cw_tmp"
            ;;
        statistics-compare)
            [ "$#" -eq 3 ] || [ "$#" -eq 5 ] || return 2
            _load_lib core
            _cw_core="$(hydra_core_path 2>/dev/null || true)"
            [ -x "$_cw_core" ] || { cli_error workflow unavailable "native statistics exporter unavailable" "build hydra-core"; return 1; }
            shift
            "$_cw_core" statistics-compare "$@"
            ;;
        plan)
            shift
            case "${1:-}" in
                run)
                    shift
                    # A process of its own, which goes on when this one is killed.
                    ( workflow_native_driver > /dev/null && cmd_fleet_dispatch workflow-run plan "$@" ) ;;
                # Starting an approved plan (src/fleet/launch).
                --workspace-owner) shift; cmd_fleet_dispatch plan-launch owner "$@" ;;
                --workspace-status) shift; cmd_fleet_dispatch plan-launch status "$@" ;;
                *) cmd_fleet_dispatch plan-expert "$@" ;;
            esac
            ;;
        review)
            shift
            git_isolate_config
            workflow_review "$@"
            ;;
        review-data)
            shift
            [ "$#" -eq 13 ] || [ "$#" -eq 14 ] || return 2
            git_isolate_config
            cmd_fleet_dispatch workflow-review-data "$@"
            ;;
        -h|--help|'')
            printf '%s\n' \
                'Usage: hydra workflow list' \
                '       hydra workflow show <id|path>' \
                '       hydra workflow validate <id|path>' \
                '       hydra workflow dry-run <id|path>' \
                '       hydra workflow run <id|path>' \
                '       hydra workflow review <project> <run> <step> <attempt> <revision> [references-json]' \
                '       hydra workflow review[-data] KIND PROJECT HOST TASK RUN STEP ATTEMPT HEAD INSTANCE REQUEST BINDING REVISION_SHA256 IDENTITY_SHA256 [REFERENCES_JSON]' \
                '       hydra workflow plan --help' \
                '       hydra workflow statistics-data' \
                '       hydra workflow statistics-json' \
                '       hydra workflow statistics-compare <left.tsv> <right.tsv> [--format json|text]' \
                '       hydra workflow attention --json' \
                '       hydra workflow attention-seen list | mark IDENTITY REVISION | clear IDENTITY' \
                '       hydra workflow status <run-id> [--json]' \
                '       hydra workflow cancel <run-id>' \
                '       hydra workflow resume <run-id>' \
                '       hydra workflow replay <run-id>' \
                '       hydra workflow requests <run-id> [--json]' \
                '       hydra workflow decide <run-id> <request-id> approve|reject [--by <label>]'
            [ -n "$_cw_action" ]
            return
            ;;
        list|show|validate|dry-run)
            cmd_fleet_dispatch workflow-definition "$@"
            ;;
        run|cancel|resume|replay)
            # The process becomes the driver of the run (src/fleet/runs/runs.h).
            workflow_native_driver > /dev/null || return 1
            cmd_fleet_dispatch workflow-run "$@"
            ;;
        status)
            shift
            fleet_native workflow-status "$@" # src/fleet/workflow/run_status.c
            ;;
        requests|decide)
            workflow_answers_dispatch "$@"
            ;;
        *)
            cli_error workflow invalid_arguments "unknown workflow command '$_cw_action'" "run hydra workflow --help"
            return 1
            ;;
    esac
}
