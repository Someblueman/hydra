#!/bin/sh
# Read-only projection of recorded workflow runs. No definition execution.
#
# Protocol 2 (internal, versioned with the native TUI; fields never contain
# tabs or newlines, "-" means unknown or not applicable):
#   W run name state kind planning-branch planning-head created-at completed-at digest12
#   N run step kind state attempts needs role head profile started completed
#   E run step attempt <agent receipt summary: see agent-view receipt-view>
#   R run branch spawn-step class retirement detail
#     (class: run, worker, verifier, or result for the plan's one result head)
#   X warning
# Only recorded state is read. Derived role and receipt summaries of finished
# attempts are cached under $HYDRA_HOME/cache, which is never an authority.

# Usage: workflow_tui_roles <run-dir> <run-id> -> path of a step-role table
workflow_tui_roles() {
    if [ -f "$1/plan-roles.tsv" ]; then printf '%s\n' "$1/plan-roles.tsv"; return 0; fi
    [ -f "$1/compiled.json" ] || { printf '/dev/null\n'; return 0; }
    # Runs recorded before role tables existed: derive once into the cache.
    _wtr_cache="$HYDRA_HOME/cache/tui-workflow/$2/roles.tsv"
    if [ ! -f "$_wtr_cache" ]; then
        (umask 077; mkdir -p "$(dirname "$_wtr_cache")" &&
            workflow_plan_tool roles "$1/compiled.json" > "$_wtr_cache.$$") 2>/dev/null &&
            mv "$_wtr_cache.$$" "$_wtr_cache" 2>/dev/null
        rm -f "$_wtr_cache.$$" 2>/dev/null
    fi
    if [ -f "$_wtr_cache" ]; then printf '%s\n' "$_wtr_cache"; else printf '/dev/null\n'; fi
}

# Usage: workflow_tui_receipt <exec-root> <run-dir> <run-id> <step> <attempt>
# Prints one E row for an agent step attempt. A finished attempt's summary is
# immutable and cached; a running one is read again on each observation.
workflow_tui_receipt() {
    _wtx_attempt_dir="$2/steps/$4/attempt-$5"
    _wtx_cache="$HYDRA_HOME/cache/tui-workflow/$3/$4.$5.tsv"
    if [ -f "$_wtx_cache" ]; then cat "$_wtx_cache"; return 0; fi
    # The exec envelope publishes its run ID before the agent starts.
    _wtx_exec="$(dd if="$_wtx_attempt_dir/stdout" bs=256 count=1 2>/dev/null | sed -n 's/^.*"run_id":"\(run_[a-z0-9_]*\)".*$/\1/p' | sed -n '1p')"
    _wtx_receipt=""
    if [ -n "$_wtx_exec" ] && [ -d "$1/$_wtx_exec" ]; then
        for _wtx_candidate in "$1/$_wtx_exec"/head_*/agent.json; do
            [ -f "$_wtx_candidate" ] && _wtx_receipt="$_wtx_candidate" && break
        done
    fi
    if [ -z "$_wtx_receipt" ]; then
        printf 'E\t%s\t%s\t%s\t-\tpending\t-\t-\t-\t-\t-\t-\t-\t-\t-\t-\t-\t-\t-\n' "$3" "$4" "$5"
        return 0
    fi
    _wtx_row="$(cmd_fleet_dispatch agent-view receipt-view "$_wtx_receipt" 2>/dev/null)" || _wtx_row=""
    _wtx_newline='
'
    case "$_wtx_row" in
        *"$_wtx_newline"*|'') printf 'E\t%s\t%s\t%s\t-\tunavailable\t-\t-\t-\t-\t-\t-\t-\t-\t-\t-\t-\t-\t-\n' "$3" "$4" "$5"; return 0 ;;
    esac
    _wtx_line="$(printf 'E\t%s\t%s\t%s\t%s' "$3" "$4" "$5" "$_wtx_row")"
    printf '%s\n' "$_wtx_line"
    if [ -f "$_wtx_attempt_dir/completed-at" ] && hydra_private_mkdir "$(dirname "$_wtx_cache")" 2>/dev/null; then
        (umask 077; printf '%s\n' "$_wtx_line" > "$_wtx_cache.$$") 2>/dev/null && mv "$_wtx_cache.$$" "$_wtx_cache" 2>/dev/null
        rm -f "$_wtx_cache.$$" 2>/dev/null
    fi
    return 0
}

# Usage: workflow_tui_run_rows <run-dir> <run-id> <roles-file> <node-budget>
# One pass over the recorded graph: N rows, Q requests for agent receipts,
# and R rows for the heads the run's spawn steps created.
workflow_tui_run_rows() {
    awk -F '\t' -v OFS='\t' -v dir="$1" -v run="$2" -v roles="$3" -v budget="$4" -v plan="$([ -f "$1/compiled.json" ] && echo 1 || echo 0)" '
        function first(path,   line) {
            line = "-"
            if ((getline line < path) <= 0 || line == "") line = "-"
            close(path)
            gsub(/[\t\r]/, " ", line)
            return line
        }
        BEGIN {
            while ((getline line < roles) > 0) {
                split(line, f, "\t")
                role[f[1]] = f[2]
                if (f[3] != "spawn" && f[4] != "-" && f[4] != "") {
                    if (f[2] == "verify") verifies[f[4]] = 1
                    else works[f[4]] = 1
                }
            }
            close(roles)
        }
        $1 == "step" {
            if ($2 !~ /^[a-z][a-z0-9_-]*$/) { print "X", "Invalid recorded step ID"; next }
            if (++steps > 128 || steps > budget) { print "X", "Workflow exceeds visualization node limit"; exit 3 }
            sd = dir "/steps/" $2
            state = first(sd "/state"); attempts = first(sd "/attempts")
            if (attempts !~ /^[0-9]+$/) attempts = 0
            started = first(sd "/started-at")
            completed = attempts > 0 ? first(sd "/attempt-" attempts "/completed-at") : "-"
            head = $3 == "spawn" ? $8 : $7
            if (head == "") head = "-"
            print "N", run, $2, $3, state, attempts, $4, ($2 in role ? role[$2] : "-"), head, ($10 == "" ? "-" : $10), started, completed
            if ($3 == "exec" && $10 != "-" && $10 != "" && attempts > 0) print "Q", $2, attempts
            if ($3 == "spawn" && head != "-") { spawned[++count] = head; spawn_step[count] = $2 }
        }
        END {
            result = first(dir "/result-head")
            for (i = 1; i <= count; i++) {
                b = spawned[i]
                class = !plan ? "run" : b == result ? "result" : (b in works) ? "worker" : (b in verifies) ? "verifier" : "worker"
                rd = dir "/retirement/" spawn_step[i]
                print "R", run, b, spawn_step[i], class, first(rd "/state"), substr(first(rd "/detail"), 1, 200)
            }
        }
    ' "$1/graph.tsv"
}

# Prints the run directories to show, at most 32: the runs that have not ended
# first, then the newest. Run IDs are random, so their order says nothing.
# Usage: workflow_tui_runs <runs-dir>; an X row says when runs were left out
workflow_tui_runs() {
    for _wtl_dir in "$1"/run_*; do
        [ -d "$_wtl_dir" ] && hydra_valid_id "${_wtl_dir##*/}" && printf '%s\n' "${_wtl_dir##*/}"
    done | awk -v root="$1" '
        function first(name,  line) {
            line = ""
            if ((getline line < name) < 0) line = ""
            close(name)
            return line
        }
        {
            state = first(root "/" $0 "/state")
            ended = state == "succeeded" || state == "failed" || state == "cancelled"
            created = first(root "/" $0 "/created-at")
            print ended, (created == "" ? "-" : created), $0
        }' | LC_ALL=C sort -k1,1n -k2,2r -k3,3 | awk '
        NR <= 32 { print $NF }
        END { if (NR > 32) print "X\t32 of " NR " runs shown: unfinished, then newest" }'
}

workflow_tui_data() (
    printf 'HYDRA_WORKFLOW_TUI\t2\n'
    _wtd_root="$(workflow_runs_dir 2>/dev/null)" || return 0
    [ -d "$_wtd_root" ] || return 0
    _wtd_exec="$(dirname "$(dirname "$_wtd_root")")/exec"
    _wtd_nodes=0
    while IFS= read -r _wtd_id <&3; do
        case "$_wtd_id" in '') continue ;; X*) printf '%s\n' "$_wtd_id"; continue ;; esac
        _wtd_dir="$_wtd_root/$_wtd_id"
        _wtd_name="$(sed -n '1p' "$_wtd_dir/workflow-id" 2>/dev/null || printf unavailable)"
        _wtd_state="$(sed -n '1p' "$_wtd_dir/state" 2>/dev/null || printf unavailable)"
        if [ "$_wtd_state" = running ] && ! workflow_run_owner_fresh "$_wtd_dir"; then _wtd_state=stale; fi
        _wtd_kind=workflow
        [ ! -f "$_wtd_dir/compiled.json" ] || _wtd_kind=plan
        _wtd_planning="$(sed -n '1p' "$_wtd_dir/planning-branch" 2>/dev/null)" || true
        _wtd_planning_head="$(sed -n '1p' "$_wtd_dir/planning-head" 2>/dev/null)" || true
        _wtd_created="$(sed -n '1p' "$_wtd_dir/created-at" 2>/dev/null)" || true
        _wtd_completed="$(sed -n '1p' "$_wtd_dir/completed-at" 2>/dev/null)" || true
        _wtd_digest="$(sed -n '1p' "$_wtd_dir/plan-accepted" 2>/dev/null | cut -c1-12)"
        printf 'W\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' "$_wtd_id" "${_wtd_name:-unavailable}" "${_wtd_state:-unavailable}" \
            "$_wtd_kind" "${_wtd_planning:--}" "${_wtd_planning_head:--}" "${_wtd_created:--}" "${_wtd_completed:--}" "${_wtd_digest:--}" | tr '\r' ' '
        if [ ! -f "$_wtd_dir/graph.tsv" ]; then printf 'X\tRecorded workflow graph unavailable\n'; continue; fi
        _wtd_roles="$(workflow_tui_roles "$_wtd_dir" "$_wtd_id")"
        _wtd_budget=$((512 - _wtd_nodes))
        _wtd_over=0
        _wtd_rows="$(workflow_tui_run_rows "$_wtd_dir" "$_wtd_id" "$_wtd_roles" "$_wtd_budget")" || _wtd_over=$?
        while IFS="$(printf '\t')" read -r _wtd_tag _wtd_a _wtd_b _wtd_rest; do
            case "$_wtd_tag" in
                Q) workflow_tui_receipt "$_wtd_exec" "$_wtd_dir" "$_wtd_id" "$_wtd_a" "$_wtd_b" ;;
                N) _wtd_nodes=$((_wtd_nodes + 1)); printf '%s\t%s\t%s\t%s\n' "$_wtd_tag" "$_wtd_a" "$_wtd_b" "$_wtd_rest" ;;
                '') ;;
                *) if [ -n "$_wtd_rest" ]; then printf '%s\t%s\t%s\t%s\n' "$_wtd_tag" "$_wtd_a" "$_wtd_b" "$_wtd_rest"
                   elif [ -n "$_wtd_b" ]; then printf '%s\t%s\t%s\n' "$_wtd_tag" "$_wtd_a" "$_wtd_b"
                   else printf '%s\t%s\n' "$_wtd_tag" "$_wtd_a"; fi ;;
            esac
        done <<EOF
$_wtd_rows
EOF
        [ "$_wtd_over" -ne 3 ] || return 0
    done 3<<EOF
$(workflow_tui_runs "$_wtd_root")
EOF
)
