#!/bin/sh

# Prints every step's recorded state and attempt count in graph order, as
# JSON array members (json) or indented lines (text), in one awk pass.
workflow_status_steps() {
    WORKFLOW_RUN_DIR="$1" awk -F '\t' -v format="$2" '
        BEGIN { dir = ENVIRON["WORKFLOW_RUN_DIR"] }
        $1 == "step" {
            state = ""; file = dir "/steps/" $2 "/state"
            getline state < file; close(file)
            attempts = ""; file = dir "/steps/" $2 "/attempts"
            getline attempts < file; close(file)
            if (format == "json") {
                printf "%s{\"step_id\":\"%s\",\"state\":\"%s\",\"attempts\":%s}", separator, $2, state, attempts
                separator = ","
            } else {
                why = ""; file = dir "/steps/" $2 "/attempt-" attempts "/skipped"
                getline why < file; close(file)
                if (why != "") state = "skipped, " why
                printf "  %s [%s]: %s (attempts=%s)\n", $2, $3, state, attempts
            }
        }' "$1/graph.tsv"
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
        plan) shift; cmd_workflow_plan "$@" ;;
        review)
            shift
            git_isolate_config
            workflow_review "$@"
            ;;
        --driver-hook)
            # Internal: the shell parts of a native drive (see workflow_driver_hook).
            [ "$#" -ge 3 ] || return 2
            shift
            workflow_driver_hook "$@"
            ;;
        --review-parse)
            [ "$#" -eq 3 ] || return 2
            case "$3" in normalized|runtime|data) ;; *) return 2 ;; esac
            workflow_parse "$2" "$3"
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
        list)
            [ "$#" -eq 1 ] || { cli_error workflow invalid_arguments "list accepts no arguments" "run hydra workflow --help"; return 1; }
            workflow_list
            ;;
        show|validate|dry-run)
            [ "$#" -eq 2 ] || { cli_error workflow invalid_arguments "$_cw_action requires exactly one workflow ID or path" "run hydra workflow --help"; return 1; }
            _cw_file="$(workflow_resolve "$2")" || return 1
            workflow_require_trust "$_cw_file" || return 1
            workflow_data_validate "$_cw_file" || { cli_error workflow invalid_data "invalid workflow data manifest" "check declared paths, types, bounds, references and dependencies"; return 1; }
            case "$_cw_action" in
                show) workflow_parse "$_cw_file" normalized ;;
                validate)
                    workflow_parse "$_cw_file" validate || return 1
                    printf 'Valid workflow: %s\n' "$_cw_file"
                    ;;
                dry-run) workflow_parse "$_cw_file" dry-run ;;
            esac
            ;;
        run)
            [ "$#" -eq 2 ] || { cli_error workflow invalid_arguments "run requires exactly one workflow ID or path" "run hydra workflow --help"; return 1; }
            # Every run is driven by hydra-fleet: refuse before a record exists.
            workflow_native_driver > /dev/null || return 1
            _cw_file="$(workflow_resolve "$2")" || return 1
            workflow_require_trust "$_cw_file" || return 1
            workflow_parse "$_cw_file" validate || return 1
            workflow_data_validate "$_cw_file" || { cli_error workflow invalid_data "invalid workflow data manifest" "check declared paths, types, bounds, references and dependencies"; return 1; }
            _cw_terminal="$(workflow_parse "$_cw_file" terminal)" || return 1
            [ -z "$_cw_terminal" ] || check_tmux_version || return 1
            _cw_runs="$(workflow_runs_dir)" || return 1; hydra_private_mkdir "$_cw_runs" || return 1
            _cw_project="$(hydra_get_project_id)" _cw_base="$(git rev-parse HEAD)"
            _cw_run="$(hydra_new_id run "$_cw_project|workflow|$_cw_file")" || return 1
            _cw_tmp="$(mktemp -d "$_cw_runs/.run.XXXXXX")" || return 1
            _cw_dir="$_cw_runs/$_cw_run"
            hydra_private_mkdir "$_cw_tmp/steps" || { rm -rf "$_cw_tmp"; return 1; }
            # Run records are private whatever the caller's umask.
            hydra_private_touch "$_cw_tmp/resolved.yml" "$_cw_tmp/graph.tsv" "$_cw_tmp/manifest.tsv" \
                "$_cw_tmp/events.jsonl" || { rm -rf "$_cw_tmp"; return 1; }
            workflow_parse "$_cw_file" normalized > "$_cw_tmp/resolved.yml" || { rm -rf "$_cw_tmp"; return 1; }
            workflow_parse "$_cw_file" runtime > "$_cw_tmp/graph.tsv" || { rm -rf "$_cw_tmp"; return 1; }
            workflow_data_initialize "$_cw_file" "$_cw_tmp" || { rm -rf "$_cw_tmp"; return 1; }
            _cw_hash="$(git hash-object "$_cw_tmp/resolved.yml")" _cw_created="$(date -u +%Y-%m-%dT%H:%M:%SZ)"
            state_v2_write_scalar "$_cw_tmp/run-id" "$_cw_run"
            state_v2_write_scalar "$_cw_tmp/schema-version" 1
            state_v2_write_scalar "$_cw_tmp/recovery-count" 0
            state_v2_write_scalar "$_cw_tmp/project-id" "$_cw_project"
            state_v2_write_scalar "$_cw_tmp/definition-path" "$_cw_file"
            state_v2_write_scalar "$_cw_tmp/definition-hash" "$_cw_hash"
            state_v2_write_scalar "$_cw_tmp/base-commit" "$_cw_base"
            state_v2_write_scalar "$_cw_tmp/owner" "${USER:-unknown}"
            state_v2_write_scalar "$_cw_tmp/created-at" "$_cw_created"
            IFS="$(printf '\t')" read -r _cw_header _cw_workflow _cw_parallelism _cw_disk _cw_heads < "$_cw_tmp/graph.tsv"
            state_v2_write_scalar "$_cw_tmp/workflow-id" "$_cw_workflow"
            state_v2_write_scalar "$_cw_tmp/parallelism" "$_cw_parallelism"
            state_v2_write_scalar "$_cw_tmp/disk-mb" "$_cw_disk"
            state_v2_write_scalar "$_cw_tmp/max-heads" "$_cw_heads"
            while IFS="$(printf '\t')" read -r _cw_tag _cw_id _cw_rest; do
                [ "$_cw_tag" = step ] || continue
                hydra_private_mkdir "$_cw_tmp/steps/$_cw_id"
                state_v2_write_scalar "$_cw_tmp/steps/$_cw_id/state" queued
                state_v2_write_scalar "$_cw_tmp/steps/$_cw_id/attempts" 0
            done < "$_cw_tmp/graph.tsv"
            {
                printf 'run_id\t%s\n' "$_cw_run"
                printf 'project_id\t%s\n' "$_cw_project"
                printf 'workflow_id\t%s\n' "$_cw_workflow"
                printf 'definition_hash\t%s\n' "$_cw_hash"
                printf 'base_commit\t%s\n' "$_cw_base"
                printf 'parallelism\t%s\n' "$_cw_parallelism"
                printf 'disk_mb\t%s\n' "$_cw_disk"
                printf 'max_heads\t%s\n' "$_cw_heads"
            } > "$_cw_tmp/manifest.tsv"
            workflow_plan_initialize "$_cw_tmp" || { rm -rf "$_cw_tmp"; return 1; }
            workflow_task_initialize "$_cw_tmp" || { rm -rf "$_cw_tmp"; return 1; }
            state_v2_write_scalar "$_cw_tmp/state" queued
            mv "$_cw_tmp" "$_cw_dir" || { rm -rf "$_cw_tmp"; return 1; }
            workflow_event "$_cw_dir" "" run.created
            if [ -n "${_workflow_plan_launch:-}" ]; then
                state_v2_write_scalar "$_workflow_plan_launch/run-id" "$_cw_run" || return 1
            fi
            printf '%s\n' "$_cw_run"
            workflow_drive "$_cw_dir" tail
            ;;
        status)
            if [ "$#" -lt 2 ] || [ "$#" -gt 3 ]; then
                cli_error "workflow status" invalid_arguments "status requires a run ID and optional --json" "run hydra workflow --help"
                return 1
            fi
            hydra_valid_id "$2" || { cli_error "workflow status" invalid_run_id "invalid workflow run ID: $2" "use a run ID reported by hydra workflow run"; return 1; }
            _cw_runs="$(workflow_runs_dir)" || return 1; _cw_dir="$_cw_runs/$2"; [ -d "$_cw_dir" ] || { cli_error "workflow status" run_not_found "workflow run not found: $2" "inspect the project workflow runs"; return 1; }
            _cw_state="$(sed -n '1p' "$_cw_dir/state")"; _cw_owner="$(sed -n '1p' "$_cw_dir/owner-pid" 2>/dev/null || true)"
            if [ "$_cw_state" = running ] && ! workflow_run_owner_fresh "$_cw_dir"; then _cw_state=stale; fi
            _cw_expired=false
            [ ! -e "$_cw_dir/retention.json" ] && [ ! -L "$_cw_dir/retention.json" ] || _cw_expired=true
            # The driver of the latest drive, as its run.running event names
            # it: native (hydra-fleet workflow-drive) or shell. A run that was
            # never driven, or only by a release that did not record it, has none.
            _cw_driver="$(sed -n 's/.*"type":"run\.running","detail":"driver=\([a-z]*\)".*/\1/p' "$_cw_dir/events.jsonl" 2>/dev/null | sed -n '$p')"
            if [ "${3:-}" = --json ]; then
                printf '{"schema_version":1,"ok":true,"command":"workflow status","data":{"run_id":"%s","state":"%s","source":"recorded","driver":"%s","evidence_expired":%s,"steps":[' "$2" "$_cw_state" "${_cw_driver:-unknown}" "$_cw_expired"
                workflow_status_steps "$_cw_dir" json; printf ']}}\n'
            else
                printf 'Workflow %s: %s (source: recorded%s)\n' "$2" "$_cw_state" "${_cw_driver:+, driver: $_cw_driver}"
                [ "$_cw_expired" != true ] || printf '  Evidence expired; this historical state is not a verified outcome.\n'
                workflow_status_steps "$_cw_dir" text
                case "$_cw_driver:$_cw_state" in
                    shell:succeeded|shell:failed|shell:cancelled) ;;
                    shell:*) printf '  Started by the removed shell driver; hydra workflow resume %s continues it with hydra-fleet.\n' "$2" ;;
                esac
            fi
            ;;
        replay)
            if [ "$#" -ne 2 ] || ! hydra_valid_id "$2"; then
                cli_error workflow invalid_arguments "replay requires a valid run ID" "run hydra workflow --help"
                return 1
            fi
            _cw_runs="$(workflow_runs_dir)" || return 1
            workflow_task_tool replay "$_cw_runs/$2"
            ;;
        cancel)
            [ "$#" -eq 2 ] || { cli_error workflow invalid_arguments "cancel requires a run ID" "run hydra workflow --help"; return 1; }
            hydra_valid_id "$2" || { cli_error workflow invalid_run_id "invalid workflow run ID: $2" "use a run ID reported by hydra workflow run"; return 1; }
            _cw_runs="$(workflow_runs_dir)" || return 1; _cw_dir="$_cw_runs/$2"
            [ -d "$_cw_dir" ] || { cli_error workflow run_not_found "workflow run not found: $2" "use a recorded run ID"; return 1; }
            _cw_state="$(sed -n '1p' "$_cw_dir/state")"
            case "$_cw_state" in running|waiting-approval|waiting-remote) ;; *) cli_error workflow not_running "workflow run is already terminal: $_cw_state" "inspect it with hydra workflow status $2"; return 1 ;; esac
            _cw_owner="$(sed -n '1p' "$_cw_dir/owner-pid" 2>/dev/null || true)"
            # A live owner, whichever release started it, records the
            # cancellation itself. Otherwise hydra-fleet drives it: without one
            # the run is left exactly as it is.
            if ! { [ "$_cw_state" = running ] && workflow_run_owner_active "$_cw_dir"; } &&
                ! workflow_task_needs_owner "$_cw_dir"; then
                workflow_native_driver > /dev/null || return 1
            fi
            state_v2_write_scalar "$_cw_dir/cancel-requested" "$(date +%s)"; workflow_event "$_cw_dir" "" run.cancel_requested
            if [ "$_cw_state" = running ] && workflow_run_owner_active "$_cw_dir"; then
                kill -TERM "$_cw_owner" 2>/dev/null || true
            else
                workflow_drive "$_cw_dir" || true
            fi
            _cw_wait=0
            while [ "$(sed -n '1p' "$_cw_dir/state")" = running ] && [ "$_cw_wait" -lt 7 ]; do sleep 1; _cw_wait=$((_cw_wait + 1)); done
            _cw_state="$(sed -n '1p' "$_cw_dir/state")"
            printf 'Workflow %s: %s\n' "$2" "$_cw_state"
            if [ -s "$_cw_dir/residual-children.tsv" ]; then
                sed 's/^/  remaining child: /' "$_cw_dir/residual-children.tsv"
                return 1
            fi
            [ "$_cw_state" = cancelled ]
            ;;
        requests|decide)
            if [ "$#" -lt 2 ] || ! hydra_valid_id "$2"; then cli_error workflow invalid_arguments "a valid run ID is required" "run hydra workflow --help"; return 1; fi
            _cw_runs="$(workflow_runs_dir)" || return 1
            _cw_dir="$_cw_runs/$2"
            [ -d "$_cw_dir" ] || { cli_error workflow run_not_found "workflow run not found" "use a recorded run ID"; return 1; }
            if [ "$_cw_action" = requests ]; then
                [ "$#" -eq 2 ] || { [ "$#" -eq 3 ] && [ "$3" = --json ]; } || cli_invalid workflow "requests takes a run ID and optionally --json" || return 1
                workflow_approval_list "$_cw_dir" "${3:-}"
            else
                [ "$#" -eq 4 ] || { [ "$#" -eq 6 ] && [ "$5" = --by ]; } || { cli_error workflow invalid_arguments "decide requires a request ID and approve or reject" "run hydra workflow --help"; return 1; }
                workflow_decision_agent_guard workflow || return 1
                workflow_approval_decide "$_cw_dir" "$3" "$4" "${6:-}" || {
                    # A plan asks again about what changed by itself.
                    ! hydra_valid_id "$3" || [ ! -d "$_cw_dir/approvals/$3" ] || workflow_approval_wake "$_cw_dir" || true
                    cli_error workflow stale_approval "request is unavailable, expired, changed, or already decided differently" "inspect requests; resume to refresh changed evidence before deciding"
                    return 1
                }
                if [ ! -f "$_cw_dir/compiled.json" ]; then
                    printf 'Decision recorded for %s; explicitly resume %s to continue.\n' "$3" "$2"
                elif workflow_approval_wake "$_cw_dir"; then
                    printf 'Decision recorded for %s; run %s takes it up now.\n' "$3" "$2"
                else
                    printf 'Decision recorded for %s, but run %s could not be continued; resume it with hydra workflow resume %s.\n' "$3" "$2" "$2"
                fi
            fi
            ;;
        resume)
            [ "$#" -eq 2 ] || { cli_error workflow invalid_arguments "resume requires a run ID" "run hydra workflow --help"; return 1; }
            hydra_valid_id "$2" || { cli_error workflow invalid_run_id "invalid workflow run ID: $2" "use a run ID reported by hydra workflow run"; return 1; }
            _cw_runs="$(workflow_runs_dir)" || return 1; _cw_dir="$_cw_runs/$2"
            [ -d "$_cw_dir" ] || { cli_error workflow run_not_found "workflow run not found: $2" "use a recorded run ID"; return 1; }
            _cw_owner="$(sed -n '1p' "$_cw_dir/owner-pid" 2>/dev/null || true)"; _cw_state="$(sed -n '1p' "$_cw_dir/state")"
            case "$_cw_state" in succeeded|failed|cancelled) return 0 ;; esac
            if [ "$_cw_state" = running ] && workflow_run_owner_active "$_cw_dir"; then cli_error workflow already_running "workflow owner is still active" "wait or cancel the run"; return 1; fi
            # A run left by the removed shell driver resumes under hydra-fleet;
            # without one it stays as it is.
            if ! workflow_task_needs_owner "$_cw_dir"; then workflow_native_driver > /dev/null || return 1; fi
            workflow_bindings_match "$_cw_dir" || { state_v2_write_scalar "$_cw_dir/state" recovery-required; cli_error workflow binding_mismatch "recorded workflow bindings do not match this checkout" "restore the recorded project and base commit"; return 1; }
            if [ "${HYDRA_WORKFLOW_LOCKED_RUN:-}" != "$_cw_dir" ]; then
                workflow_event "$_cw_dir" "" run.resume_requested source=local-cli
            fi
            workflow_event "$_cw_dir" "" run.recovered "previous_owner=$_cw_owner"; workflow_drive "$_cw_dir" tail
            ;;
        *)
            cli_error workflow invalid_arguments "unknown workflow command '$_cw_action'" "run hydra workflow --help"
            return 1
            ;;
    esac
}
