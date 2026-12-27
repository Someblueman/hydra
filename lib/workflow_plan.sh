#!/bin/sh
# Optional planning projections feed the existing workflow runtime.
# Initialization is called inside cmd_workflow_plan's subshell, where these
# private variables are intentionally scoped for the nested cmd_workflow call.
# shellcheck disable=SC2030,SC2031

workflow_plan_tool() (
    cmd_fleet_dispatch workflow-plan "$@"
)

# Usage: workflow_plan_agent_guard <command> <action> [<next>]
# Refuses what only the user does (approving, running and landing a plan, its
# policy, the answer to a run's question) from inside an agent's head, where
# Hydra sets HYDRA_HEAD_ID and HYDRA_INSTANCE_ID, and from inside a step of a
# run, where it sets HYDRA_WORKFLOW_STEP, unless HYDRA_PLAN_ALLOW_AGENT=1.
# This guards against an obedient agent approving its own plan; it is not a
# security boundary, since the agent runs as the same user with the same files.
workflow_plan_agent_guard() {
    [ -n "${HYDRA_HEAD_ID:-}${HYDRA_INSTANCE_ID:-}${HYDRA_WORKFLOW_STEP:-}" ] || return 0
    [ "${HYDRA_PLAN_ALLOW_AGENT:-}" != 1 ] || return 0
    if [ -n "${HYDRA_HEAD_ID:-}${HYDRA_INSTANCE_ID:-}" ]; then
        _wpag_where="an agent's head (HYDRA_HEAD_ID or HYDRA_INSTANCE_ID is set)"
    else _wpag_where="a step of a run (HYDRA_WORKFLOW_STEP is set)"; fi
    cli_error "$1" agent_environment "refusing to $2 from inside $_wpag_where: the user approves plans" \
        "${3:-approve it from your own terminal with hydra plan approve, or in the control centre}; experts can set HYDRA_PLAN_ALLOW_AGENT=1"
    return 1
}

# Usage: workflow_decision_agent_guard <command>
workflow_decision_agent_guard() {
    workflow_plan_agent_guard "$1" "answer a run's question" "answer it from your own terminal or in the control centre's Inbox"
}

cmd_workflow_plan() (
    _cwp_action="${1:-}"
    case "$_cwp_action" in
        propose|proposal)
            _load_lib workflow_plan_proposal
            workflow_plan_proposal "$@"
            ;;
        --workspace-owner|--workspace-status)
            _load_lib workflow_plan_launch
            shift
            if [ "$_cwp_action" = --workspace-owner ]; then workflow_plan_launch_owner "$@"
            else workflow_plan_launch_status "$@"; fi
            ;;
        validate|compile)
            if [ "$_cwp_action" = validate ]; then _cwp_count=3; else _cwp_count=4; fi
            _cwp_usage='use validate <plan.json> <policy.json> or compile <plan.json> <policy.json> <new-output.json>, each with an optional --head <head> and --assets-dir <dir>, in this order'
            [ "$#" -ge "$_cwp_count" ] || { cli_error 'workflow plan' invalid_arguments "$_cwp_usage" 'run hydra workflow plan --help'; exit 1; }
            _cwp_plan="$2" _cwp_policy="$3" _cwp_output="${4:-}"
            shift "$_cwp_count"
            # A head that plans a part of an epic plans from the epic's branch.
            _cwp_head=""
            if [ "$#" -ge 2 ] && [ "$1" = --head ]; then _cwp_head="$2"; shift 2; fi
            # Assets a plan names by data.inputs.<name>.asset come from this
            # directory, never from the source checkout.
            if [ "$#" -eq 2 ] && [ "$1" = --assets-dir ]; then set -- --assets-dir "$2"
            elif [ "$#" -ne 0 ]; then cli_error 'workflow plan' invalid_arguments "$_cwp_usage" 'run hydra workflow plan --help'; exit 1; fi
            _cwp_root="$(get_repo_root 2>/dev/null)" || {
                cli_error 'workflow plan' invalid_source "source $(pwd) is not a Git repository" "run validation from the project's main checkout"
                exit 1
            }
            if [ -n "$_cwp_head" ]; then
                parallel_head_load "$_cwp_head" || exit 1
                if [ -f "$PARALLEL_HEAD_DIR/epic" ]; then
                    _load_lib epic
                    _cwp_root="$(epic_head_root "$PARALLEL_HEAD_DIR")" || { cli_error 'workflow plan' epic_unavailable "the worktree of the epic that $_cwp_head plans a part of is not available" 'see hydra epic status'; exit 1; }
                    cd "$_cwp_root" || exit 1
                fi
            fi
            if [ "$_cwp_action" = validate ]; then workflow_plan_tool validate "$_cwp_plan" "$_cwp_policy" "$_cwp_root" "$@"
            else workflow_plan_tool compile "$_cwp_plan" "$_cwp_policy" "$_cwp_root" "$_cwp_output" "$@"; fi
            ;;
        show)
            if [ "$#" -eq 2 ]; then workflow_plan_tool preview "$2"
            elif [ "$#" -eq 3 ] && [ "$3" = --json ]; then workflow_plan_tool show "$2"
            else exit 1; fi
            ;;
        schema|obligations|explain|compare|evaluate|tui-data|check-definition|check-recipe)
            workflow_plan_tool "$@"
            ;;
        observed)
            if [ "$#" -ne 2 ] || ! hydra_valid_id "$2"; then cli_error 'workflow plan' invalid_arguments 'observed takes one run ID' 'run hydra workflow plan --help'; exit 1; fi
            workflow_plan_tool observed "$(workflow_runs_dir)/$2"
            ;;
        decision)
            _load_lib workflow_plan_decision
            shift
            workflow_plan_decision "$@"
            ;;
        expand)
            _load_lib workflow_plan_expansion
            shift
            workflow_plan_expansion "$@"
            ;;
        result)
            [ "$#" -eq 2 ] && hydra_valid_id "$2" || exit 1
            workflow_plan_tool result "$(workflow_runs_dir)/$2"
            ;;
        run)
            if [ "$#" -ne 4 ] || [ "$3" != --accept ]; then
                cli_error 'workflow plan' acceptance_required 'run requires <compiled.json> --accept <sha256>' 'review workflow plan show and accept its exact digest'
                exit 1
            fi
            # A launch owner was already checked when it started.
            [ -n "${_workflow_plan_launch:-}" ] || workflow_plan_agent_guard 'workflow plan' 'run a plan' || exit 1
            # Nor do the run's own agents get the override.
            unset HYDRA_PLAN_ALLOW_AGENT
            _cwp_root="$(get_repo_root 2>/dev/null)" || exit 1
            _workflow_plan_stage="$(mktemp -d)" || exit 1
            trap 'rm -rf "$_workflow_plan_stage"' EXIT
            trap 'exit 130' INT
            trap 'exit 143' TERM
            trap 'exit 129' HUP
            # An admitted expansion round executes once, with its admitted digest.
            _load_lib workflow_plan_expansion
            workflow_plan_expansion_bind "$2" "$4" "$_workflow_plan_stage" || exit 1
            workflow_plan_tool admit "$2" "$_cwp_root" "$4" "$_workflow_plan_stage" > "$_workflow_plan_stage/admission.json" || {
                cat "$_workflow_plan_stage/admission.json" >&2
                exit 1
            }
            _cwp_project="$(hydra_get_project_id)" || exit 1
            workflow_plan_tool heads "$_workflow_plan_stage/compiled.json" > "$_workflow_plan_stage/heads" || exit 1
            while IFS= read -r _cwp_head; do
                if state_v2_find_head_by_branch "$_cwp_project" "$_cwp_head" >/dev/null 2>&1; then
                    cli_error 'workflow plan' head_exists "durable head state exists for $_cwp_head" 'use fresh head names in a newly compiled and accepted plan'
                    exit 1
                fi
            done < "$_workflow_plan_stage/heads"
            _workflow_plan_accepted="$4"
            cmd_workflow run "$_workflow_plan_stage/workflow.yml"
            ;;
        ''|-h|--help)
            printf '%s\n' \
                'Usage: hydra workflow plan schema' \
                '       hydra workflow plan propose <draft.json> [--branch <head>] [--asset NAME=FILE]...' \
                '       hydra workflow plan proposal <head> [--local-policy | --return <feedback>]' \
                '       hydra workflow plan validate <plan.json> <policy.json> [--assets-dir <dir>]' \
                '       hydra workflow plan compile <plan.json> <policy.json> <new-output.json> [--head <head>] [--assets-dir <dir>]' \
                '       hydra workflow plan show <compiled.json> [--json]' \
                '       hydra workflow plan obligations <compiled.json> [--json]' \
                '       hydra workflow plan explain <compiled.json> [--estimates <estimates.json>]' \
                '       hydra workflow plan compare <left.json> <right.json> [--estimates <estimates.json>]' \
                '       hydra workflow plan evaluate <left.json> <right.json> [--estimates <estimates.json>]' \
                '       hydra workflow plan observed <run-id>' \
                '       hydra workflow plan decision record <head> --select <compiled.json> <reason> [--reject <compiled.json> <reason>]... [--estimates <estimates.json>] [--json]' \
                '       hydra workflow plan decision list <head> [--json]' \
                '       hydra workflow plan decision show <head> <decision-id> [--json]' \
                '       hydra workflow plan expand <head> --run <run-id> [--proposal <expansion.json>] [--json]' \
                '       hydra workflow plan run <compiled.json> --accept <sha256>' \
                '       hydra workflow plan result <run-id>' \
                '       hydra workflow plan check-definition <compiled.json> <check-id>' \
                '       hydra workflow plan check-recipe <compiled.json> <check-id>' \
                'propose exits 0 when the revision it published passes the project'"'"'s plan policy,' \
                '3 when the revision is published but fails it, and 4 when it is published but' \
                'could not be checked; any other failure (1, or 2 for usage) published nothing.' \
                'Compile from the source repository. Keep compiled output outside it.' \
                'Plans carry inline agent prompts and --asset files in the compiled artifact;' \
                'nothing needs to be committed to the source to plan.' \
                'Execution uses the existing workflow status, cancel and resume commands.' \
                'evaluate separates decomposition, fixed-graph scheduling and placement; observed turns' \
                'a run'"'"'s recorded step durations into an estimates file; decisions replay their comparison.' \
                'expand admits a bounded hydra-plan-expansion-1 proposal over a finished run as a new version;' \
                'each round runs through plan run with its own exact digest and never enlarges the policy.'
            ;;
        *) cli_error 'workflow plan' invalid_arguments 'unknown planning command' 'run hydra workflow plan --help'; exit 1 ;;
    esac
)

workflow_plan_initialize() {
    [ -n "${_workflow_plan_stage:-}" ] || return 0
    cp "$_workflow_plan_stage/compiled.json" "$1/compiled.json" || return 1
    state_v2_write_scalar "$1/plan-accepted" "$_workflow_plan_accepted" || return 1
    # The launch owner's planning association travels with the run it creates.
    for _wpi_name in planning-head planning-instance planning-branch epic; do
        [ ! -f "${_workflow_plan_launch:-}/$_wpi_name" ] || cp "$_workflow_plan_launch/$_wpi_name" "$1/$_wpi_name" || return 1
    done
    if [ -n "${_workflow_plan_launch:-}" ]; then
        _load_lib plan_away
        plan_away_record "$_workflow_plan_launch" "$1" || return 1
    fi
    # Step roles (work, compose, verify) and heads, for display and for
    # retiring verifier heads when the run finishes.
    hydra_private_touch "$1/plan-roles.tsv" || return 1
    workflow_plan_tool roles "$1/compiled.json" > "$1/plan-roles.tsv" || return 1
    # Exec steps on the plan's own heads: agent steps are followed by a commit,
    # commands record the commit they ran on (see workflow_plan_step_hook).
    hydra_private_touch "$1/plan-hooks.tsv" || return 1
    workflow_plan_tool hooks "$1/compiled.json" > "$1/plan-hooks.tsv" || return 1
    # The one head whose verified commit is the run's result, when there is one.
    _wpi_result="$(workflow_plan_tool result-head "$1/compiled.json")" || return 1
    [ "$_wpi_result" = - ] || state_v2_write_scalar "$1/result-head" "$_wpi_result" || return 1
    _wpi_timeout="$(workflow_plan_tool timeout "$1/compiled.json")" || return 1
    # Repair rounds are an advanced schema 2 feature; a run that has none
    # never enters them (see workflow_plan_repair).
    state_v2_write_scalar "$1/plan-repair-budget" "$(workflow_plan_tool repair-budget "$1/compiled.json")" || return 1
    state_v2_write_scalar "$1/plan-deadline" "$(($(date +%s) + _wpi_timeout))" || return 1
    if [ -n "${_workflow_plan_expansion:-}" ]; then
        _load_lib workflow_plan_expansion
        workflow_plan_expansion_link "$1" || return 1
    fi
    # Admission compiled the plan afresh against the source moments ago; the
    # run's definition must be exactly that plan's projection. Its digests are
    # then recorded for the guard before every step.
    workflow_plan_projection_match "$1" && workflow_plan_tool guard "$1" --record >/dev/null
}

# Usage: workflow_plan_bindings_match <run-dir>
# The check before each step, at the finish and on resume: the plan as it was
# approved and the inputs the run copied, never the live checkout (see
# plan_run_guard). An untracked or changed file in the source does not stop a
# running plan; a moved source commit is only recorded in plan-warnings.
workflow_plan_bindings_match() {
    [ -f "$1/compiled.json" ] || return 0
    workflow_plan_tool guard "$1" >/dev/null
}

workflow_plan_projection_match() (
    _wpb_dir="$1"
    workflow_plan_tool data-match "$_wpb_dir/compiled.json" "$_wpb_dir" >/dev/null || exit 1
    _wpb_tmp="$(mktemp -d)" || exit 1
    trap 'rm -rf "$_wpb_tmp"' EXIT
    trap 'exit 130' INT
    trap 'exit 143' TERM
    trap 'exit 129' HUP
    workflow_plan_tool projection "$_wpb_dir/compiled.json" > "$_wpb_tmp/workflow.yml" || exit 1
    workflow_parse "$_wpb_tmp/workflow.yml" normalized > "$_wpb_tmp/expected.yml" || exit 1
    workflow_parse "$_wpb_tmp/workflow.yml" runtime > "$_wpb_tmp/expected.tsv" || exit 1
    cmp -s "$_wpb_tmp/expected.yml" "$_wpb_dir/resolved.yml" &&
        cmp -s "$_wpb_tmp/expected.tsv" "$_wpb_dir/graph.tsv" || exit 1
    IFS="$(printf '\t')" read -r _wpb_header _wpb_id _wpb_parallel _wpb_disk _wpb_heads < "$_wpb_tmp/expected.tsv"
    [ "$(sed -n '1p' "$_wpb_dir/parallelism")" = "$_wpb_parallel" ] &&
        [ "$(sed -n '1p' "$_wpb_dir/disk-mb")" = "$_wpb_disk" ] &&
        [ "$(sed -n '1p' "$_wpb_dir/max-heads")" = "$_wpb_heads" ]
)

# Usage: workflow_plan_step_hook <run-dir> <step>
# Prints "<kind><TAB><head>[<TAB><check or merged steps>]" for an exec step on
# one of the plan's own heads (kind agent, merge, command or run), or nothing.
workflow_plan_step_hook() {
    [ -f "$1/plan-hooks.tsv" ] || return 0
    awk -F '\t' -v id="$2" '$1 == id { sub(/^[^\t]*\t/, ""); print; exit }' "$1/plan-hooks.tsv"
}

# Usage: workflow_plan_worktree <run-dir> <branch>
# The worktree of the head the run's project records for branch.
workflow_plan_worktree() {
    _wpw_project="$(sed -n '1p' "$1/project-id")"
    _wpw_head="$(state_v2_find_head_by_branch "$_wpw_project" "$2")" || return 1
    _wpw_dir="$(state_v2_head_dir "$_wpw_project" "$_wpw_head")" || return 1
    _wpw_tree="$(sed -n '1p' "$_wpw_dir/worktree" 2>/dev/null || true)"
    [ -n "$_wpw_tree" ] && [ -d "$_wpw_tree" ] || return 1
    printf '%s\n' "$_wpw_tree"
}

# Usage: workflow_plan_record_commit <worktree> <file>
workflow_plan_record_commit() {
    _wprc_commit="$(git -C "$1" rev-parse --verify HEAD 2>/dev/null)" || return 1
    state_v2_write_scalar "$2" "$_wprc_commit"
}

# Usage: workflow_plan_record_tree <worktree> <attempt-dir>
# Before a command starts on a plan's head, records how the worktree differs
# from its commit: head-changes lists the changed tracked files and
# head-untracked counts the untracked ones. Neither exists without a difference.
workflow_plan_record_tree() (
    umask 077
    unset GIT_DIR GIT_WORK_TREE GIT_INDEX_FILE GIT_OBJECT_DIRECTORY GIT_COMMON_DIR
    # A build inside a submodule is not a change to the commit.
    git -C "$1" diff --name-only --no-renames --no-ext-diff --ignore-submodules=untracked HEAD -- > "$2/head-changes" || exit 1
    [ -s "$2/head-changes" ] || rm -f "$2/head-changes"
    git -C "$1" ls-files --others --exclude-standard > "$2/.untracked" || exit 1
    _wprt_count="$(wc -l < "$2/.untracked" | tr -d ' ')"
    rm -f "$2/.untracked"
    [ "$_wprt_count" -eq 0 ] || state_v2_write_scalar "$2/head-untracked" "$_wprt_count"
)

# Usage: workflow_plan_ignored <worktree> [--directory]
# Lists the files in the worktree that Git ignores, without the caches that
# tools make again. With --directory, a whole directory is one entry.
workflow_plan_ignored() (
    unset GIT_DIR GIT_WORK_TREE GIT_INDEX_FILE GIT_OBJECT_DIRECTORY GIT_COMMON_DIR
    git -C "$1" -c core.quotePath=false ls-files --others --ignored --exclude-standard ${2:+"$2"} |
        grep -Ev '(^|/)(node_modules|__pycache__|\.(pytest_cache|mypy_cache|ruff_cache|tox|venv|gradle|cache))/|\.(pyc|pyo|o)$|(^|/)\.DS_Store$' || :
)

# Usage: workflow_plan_ignored_new <step-dir> <worktree> <attempt-dir>
# After an agent step, lists the ignored files that were not there before it in
# <attempt-dir>/ignored, a directory that is all new as one entry. They are in
# no commit, so the checks' evidence names them and landing keeps the worktree
# that holds the only copy.
workflow_plan_ignored_new() {
    [ -f "$1/ignored-before" ] || return 0
    workflow_plan_ignored "$2" > "$3/.ignored" && workflow_plan_ignored "$2" --directory > "$3/.ignored-dirs" || return 1
    awk '
        # The ignored directory that holds a file, and "" when none does.
        function top(name,   i, n, part, at) {
            n = split(name, part, "/"); at = ""
            for (i = 1; i < n; i++) { at = at part[i] "/"; if (at in dirs) return at }
            return ""
        }
        FILENAME == ARGV[1] { if ($0 ~ /\/$/) dirs[$0] = 1; next }
        { dir = top($0) }
        FILENAME == ARGV[2] { before[$0] = 1; if (dir != "") old[dir] = 1; next }
        $0 in before { next }
        dir == "" || dir in old { print; next }
        !(dir in shown) { shown[dir] = 1; print dir }
    ' "$3/.ignored-dirs" "$1/ignored-before" "$3/.ignored" > "$3/ignored" || return 1
    rm -f "$3/.ignored" "$3/.ignored-dirs"
    [ -s "$3/ignored" ] || rm -f "$3/ignored"
}

# Usage: workflow_plan_ignored_left <run-dir> <head> <worktree>
# Lists the ignored files the run's agent steps made on a head that are still
# in its worktree. A name Git quotes counts as still there.
workflow_plan_ignored_left() {
    [ -f "$1/plan-hooks.tsv" ] || return 0
    awk -F '\t' -v head="$2" '$2 == "agent" && $3 == head { print $1 }' "$1/plan-hooks.tsv" | while IFS= read -r _wpil_step; do
        cat "$1/steps/$_wpil_step"/attempt-*/ignored 2>/dev/null || :
    done | LC_ALL=C sort -u | while IFS= read -r _wpil_name; do
        case "$_wpil_name" in '"'*) ;; *) [ -e "$3/$_wpil_name" ] || [ -L "$3/$_wpil_name" ] || continue ;; esac
        printf '%s\n' "$_wpil_name"
    done
}

# Usage: workflow_plan_nested <worktree>
# Lists staged entries that are Git repositories of their own and not declared
# submodules: a commit would hold only their commit ID, and none of their files.
workflow_plan_nested() {
    git -C "$1" -c core.quotePath=false diff --cached --raw --no-renames --ignore-submodules=none |
        awk -F '\t' '{ split($1, f, " ") } f[2] == "160000" && f[1] != ":160000" { print $2 }' |
        while IFS= read -r _wpn_path; do
            git -C "$1" config -f "$1/.gitmodules" --get-regexp '^submodule\..*\.path$' 2>/dev/null |
                sed 's/^[^ ]* //' | grep -Fqx -- "$_wpn_path" || printf '%s\n' "$_wpn_path"
        done
}

# Usage: workflow_plan_check_refused <attempt-dir>
# Says why a command check did not run: it would have tested uncommitted
# changes and vouched for a commit without them.
workflow_plan_check_refused() {
    echo "Hydra did not run this check: an earlier command changed tracked files that are not in the commit it checks:"
    sed -n '1,20s/^/  /p' "$1/head-changes"
    echo "Let an agent step make those changes, so that Hydra commits them, or restore the files before the check."
}

# Usage: workflow_plan_secret_path <path>
# Names of new files that look like secrets (environment files, private keys,
# key stores, credential files). Narrow on purpose: a match is left out of
# Hydra's commit, so a broad pattern would drop real work.
workflow_plan_secret_path() {
    _wpsp_base="$(printf '%s' "${1##*/}" | tr '[:upper:]' '[:lower:]')"
    case "$_wpsp_base" in
        *.example|*.sample|*.template|*.dist) return 1 ;;
        .env|.env.*|*.pem|*.key|*.p12|*.pfx|*.jks|*.keystore|id_rsa*|id_dsa*|id_ecdsa*|id_ed25519*|\
        credentials|credentials.*|.netrc|.npmrc|.pypirc) return 0 ;;
        *) return 1 ;;
    esac
}

# Usage: workflow_plan_withhold <worktree> <attempt-dir>
# Unstages new files that look like secrets before Hydra commits an agent
# step, and lists them in <attempt-dir>/withheld. They stay in the worktree
# as untracked files, so `hydra land` keeps the worker head instead of
# removing them, and the review lists them as uncommitted work.
workflow_plan_withhold() {
    # NUL-separated, so git quotes no name; a newline inside a name travels as
    # the byte 001. A renamed file counts as new under its new name.
    git -C "$1" diff --cached --name-only --no-renames --diff-filter=A -z > "$2/.staged" || return 1
    _wph_list="$(tr '\n\000' '\001\n' < "$2/.staged")" || return 1
    rm -f "$2/.staged"
    _wph_held=''
    while IFS= read -r _wph_name; do
        [ -n "$_wph_name" ] || continue
        _wph_path="$(printf '%s.' "$_wph_name" | tr '\001' '\n')"
        _wph_path="${_wph_path%.}"
        workflow_plan_secret_path "$_wph_path" || continue
        git -C "$1" --literal-pathspecs rm --cached -q -- "$_wph_path" >/dev/null || return 1
        _wph_held="$_wph_held$(printf '%s' "$_wph_name" | tr '\001' '?')
"
    done <<EOF
$_wph_list
EOF
    [ -n "$_wph_held" ] || return 0
    hydra_private_touch "$2/withheld" && printf '%s' "$_wph_held" > "$2/withheld"
}

# Usage: workflow_plan_commit <run-dir> <step> <worktree> <attempt-dir>
# After an agent step, commits whatever it left in its worker head (tracked,
# new and deleted files, as .gitignore allows, except new files that look like
# secrets: see workflow_plan_withhold), so the checks, the review and
# landing all refer to one commit. Commit hooks and signing are not run: the
# plan's checks verify the work. A step that changed nothing records the head
# commit as it is. The commit is also offered to the step as its "commit"
# output, unless the step's command wrote that file itself.
workflow_plan_commit() (
    _wpc_dir="$1" _wpc_step="$2" _wpc_tree="$3" _wpc_attempt="$4"
    unset GIT_DIR GIT_WORK_TREE GIT_INDEX_FILE GIT_OBJECT_DIRECTORY GIT_COMMON_DIR
    git -C "$_wpc_tree" add -A >/dev/null || exit 1
    _wpc_nested="$(workflow_plan_nested "$_wpc_tree")" || exit 1
    if [ -n "$_wpc_nested" ]; then
        git -C "$_wpc_tree" reset -q || true
        echo "Hydra cannot commit this step: these directories are Git repositories of their own, so their files would be in no commit of this one:"
        printf '%s\n' "$_wpc_nested" | sed 's/^/  /'
        echo "Remove the .git inside them, or add them as submodules, and run the plan again."
        exit 1
    fi
    workflow_plan_ignored_new "$_wpc_dir/steps/$_wpc_step" "$_wpc_tree" "$_wpc_attempt" || exit 1
    workflow_plan_withhold "$_wpc_tree" "$_wpc_attempt" || exit 1
    if ! git -C "$_wpc_tree" diff --cached --quiet; then
        _wpc_plan="$(sed -n '1p' "$_wpc_dir/graph.tsv" | cut -f2)"
        _wpc_run="$(sed -n '1p' "$_wpc_dir/run-id")"
        set -- -c commit.gpgsign=false
        [ -n "$(git -C "$_wpc_tree" config user.name 2>/dev/null)" ] || set -- "$@" -c user.name=Hydra
        [ -n "$(git -C "$_wpc_tree" config user.email 2>/dev/null)" ] || set -- "$@" -c user.email=hydra@localhost
        git -C "$_wpc_tree" "$@" commit --no-verify -q \
            -m "Hydra plan $_wpc_plan: $_wpc_step" \
            -m "Hydra committed what the agent step $_wpc_step of run $_wpc_run left in this worktree, so the plan's checks, its review and landing refer to this commit." \
            >/dev/null || exit 1
    fi
    workflow_plan_offer_commit "$_wpc_tree" "$_wpc_attempt"
)

# Usage: workflow_plan_offer_commit <worktree> <attempt-dir>
# Records the commit a step left, and offers it as the step's "commit" output.
workflow_plan_offer_commit() {
    workflow_plan_record_commit "$1" "$2/commit" || return 1
    if [ -n "${HYDRA_WORKFLOW_OUTPUTS_DIR:-}" ] && [ -d "$HYDRA_WORKFLOW_OUTPUTS_DIR" ] &&
        [ ! -e "$HYDRA_WORKFLOW_OUTPUTS_DIR/commit" ] && [ ! -L "$HYDRA_WORKFLOW_OUTPUTS_DIR/commit" ]; then
        cp "$2/commit" "$HYDRA_WORKFLOW_OUTPUTS_DIR/commit" || return 1
    fi
}

# Usage: workflow_plan_unchanged <step-dir> <attempt-dir> <worktree>
# Whether the files are as they were before the agent step first started.
workflow_plan_unchanged() (
    unset GIT_DIR GIT_WORK_TREE GIT_INDEX_FILE GIT_OBJECT_DIRECTORY GIT_COMMON_DIR
    git -C "$3" diff --quiet --no-ext-diff "$(sed -n '1p' "$1/start-commit")" "$(sed -n '1p' "$2/commit")" --
)

# Usage: workflow_plan_unchanged_reason <attempt-dir> <worktree>
# Says why the step failed, and marks the attempt so that the review shows it.
workflow_plan_unchanged_reason() {
    hydra_private_touch "$1/no-changes" || return 1
    if [ -f "$1/withheld" ]; then
        echo "The agent only left files that look like secrets, which Hydra does not commit, so this step has no work to check:"
        sed -n '1,20s/^/  /p' "$1/withheld"
        return
    fi
    echo "The agent finished without changing a file, so there is no work to check or land."
    echo "Either the work was there already, or something kept the agent from doing it, such as its own settings."
    _wpur_ignored="$(git -C "$2" status --porcelain --ignored 2>/dev/null | sed -n 's/^!! /  /p' | sed -n '1,10p')"
    [ -z "$_wpur_ignored" ] || printf 'Git ignores these files in its worktree, so Hydra does not commit them:\n%s\n' "$_wpur_ignored"
    [ ! -s "$1/outputs/summary" ] || { echo "It answered:"; sed -n '1,10s/^/  /p' "$1/outputs/summary"; }
}

# Usage: workflow_plan_merge <run-dir> <step> <worktree> <head> <timeout> <step,step>
# Runs a plan's merge step: merges the commit each listed step recorded (the
# step's bound input of that name) into the head, in the listed order. Hooks,
# signing and recorded conflict resolutions are off, so the same commits always
# merge the same way. A conflict is undone and fails the step; merges before it
# stay on the head's branch, and the other branches are never changed.
workflow_plan_merge() (
    _wpm_dir="$1" _wpm_step="$2" _wpm_tree="$3" _wpm_head="$4" _wpm_timeout="$5"
    _wpm_plan="$(sed -n '1p' "$_wpm_dir/graph.tsv" | cut -f2)"
    set -f
    IFS=,
    # shellcheck disable=SC2086 # The projected list of step IDs.
    set -- $6
    unset IFS
    for _wpm_source in "$@"; do
        _wpm_commit="$(sed -n '1p' "$HYDRA_WORKFLOW_INPUTS_DIR/$_wpm_source")" || exit 1
        case "$_wpm_commit" in ''|*[!0-9a-f]*) echo "Step $_wpm_source recorded no commit to merge." >&2; exit 1 ;; esac
        set -- git -c rerere.enabled=false -c commit.gpgsign=false -c core.hooksPath=/dev/null
        [ -n "$(git -C "$_wpm_tree" config user.name 2>/dev/null)" ] || set -- "$@" -c user.name=Hydra
        [ -n "$(git -C "$_wpm_tree" config user.email 2>/dev/null)" ] || set -- "$@" -c user.email=hydra@localhost
        if "$HYDRA_BIN_PATH" exec --exit-code --branch "$_wpm_head" --timeout "$_wpm_timeout" -- \
            "$@" merge --no-ff --no-edit -m "Hydra plan $_wpm_plan: $_wpm_step merges $_wpm_source" "$_wpm_commit"; then
            continue
        fi
        _wpm_conflicts="$(git -C "$_wpm_tree" -c core.quotePath=false diff --name-only --diff-filter=U 2>/dev/null)" || _wpm_conflicts=""
        git -C "$_wpm_tree" merge --abort >/dev/null 2>&1 || true
        if [ -n "$_wpm_conflicts" ]; then
            workflow_event "$_wpm_dir" "$_wpm_step" step.merge_conflict "$_wpm_source"
            echo "Merging the work of step $_wpm_source into $_wpm_head conflicts in:" >&2
            printf '%s\n' "$_wpm_conflicts" | sed -n '1,20s/^/  /p' >&2
            echo "Hydra undid that merge and stopped the run. Every branch is kept; resolve it yourself, or plan the work so that these files change on one branch only." >&2
        else
            echo "Git could not merge the work of step $_wpm_source into $_wpm_head; see this step's output." >&2
        fi
        exit 1
    done
)

# Usage: workflow_plan_prepare <run-dir> <step> <kind> <worktree> <head> <attempt-dir>
# Before an exec step on a plan's own head: a command records the commit it
# starts on, a reviewer gets that commit, and a round that has nothing to do
# sets _ws_skip to "why<TAB>earlier step<TAB>result file".
workflow_plan_prepare() {
    case "$3" in merge|push|checks|away) return 0 ;; esac
    _wpp_commit="$(unset GIT_DIR GIT_WORK_TREE GIT_INDEX_FILE; git -C "$4" rev-parse HEAD)" || return 1
    [ "$3" != review ] || _wpp_commit="$(sed -n '1p' "$6/inputs/subject")" || return 1
    _wpp_again="$(workflow_plan_tool again "$1" "$2" "$_wpp_commit")" || return 1
    case "$_wpp_again" in skip*) _ws_skip="${_wpp_again#*	}" ;; esac
    case "$3" in
        agent)
            # A retry keeps what was there before the first attempt.
            [ -f "$1/steps/$2/ignored-before" ] || { hydra_private_touch "$1/steps/$2/ignored-before" &&
                workflow_plan_ignored "$4" > "$1/steps/$2/ignored-before"; } || return 1
            # A retry keeps the commit the first attempt started on.
            [ -f "$1/steps/$2/start-commit" ] || state_v2_write_scalar "$1/steps/$2/start-commit" "$_wpp_commit" || return 1
            [ "$_wpp_again" != fix ] || workflow_plan_fix_start "$1" "$2" "$6" ;;
        review) [ -n "$_ws_skip" ] || workflow_plan_review_start "$1" "$2" "$4" "$5" "$6" "$_wpp_again" ;;
        *)
            workflow_plan_record_commit "$4" "$6/head-commit" || return 1
            [ -z "$_ws_skip" ] || return 0
            workflow_plan_record_tree "$4" "$6" || return 1
            _wpp_ignored="$(workflow_plan_ignored_left "$1" "$5" "$4" | awk 'NR <= 5 { printf "%s%s", (NR > 1 ? ", " : ""), $0 } END { if (NR > 5) printf " and %d more", NR - 5 }' | cut -c1-300)"
            [ -z "$_wpp_ignored" ] || state_v2_write_scalar "$6/head-ignored" "$_wpp_ignored" ;;
    esac
}

# Usage: workflow_plan_skip <run-dir> <kind> <attempt-dir> <why, step and result file>
# Stands in for a step of a review round that has nothing to do. A repeated
# review keeps the approval of the one before it.
workflow_plan_skip() {
    _wps_why="${4%%	*}" _wps_rest="${4#*	}"
    _wps_step="${_wps_rest%%	*}" _wps_result="${_wps_rest#*	}"
    hydra_private_touch "$3/skipped" || return 1
    printf '%s\n' "$_wps_why" > "$3/skipped" || return 1
    printf 'Skipped: %s.\n' "$_wps_why"
    case "$2" in
        agent) printf 'Nothing to fix: %s.\n' "$_wps_why" > "$3/outputs/$_wps_result" ;;
        review)
            _wps_from="$1/steps/$_wps_step"
            _wps_from="$_wps_from/attempt-$(sed -n '1p' "$_wps_from/authoritative-attempt")/artifacts" || return 1
            cp "$_wps_from/review" "$_wps_from/verdict" "$3/outputs/" ;;
    esac
}

# Usage: workflow_plan_prompt <run-dir> <step> <attempt-dir>
# The step's prompt from the plan. A plan may name the input that holds it.
workflow_plan_prompt() {
    _wppr_input="$(awk -F '\t' -v id="$2" '$1=="profile_args" && $2==id {print $4; exit}' "$1/graph.tsv")" || return 1
    case "$_wppr_input" in ''|-|*/*) return 1 ;; esac
    cat "$3/inputs/$_wppr_input"
}

# Usage: workflow_plan_fix_start <run-dir> <step> <attempt-dir>
# Sets _ws_prompt to the plan's prompt with what the reviewer found.
workflow_plan_fix_start() {
    hydra_private_touch "$3/fix-prompt" || return 1
    {
        workflow_plan_prompt "$1" "$2" "$3" && printf '\nThe review:\n' && cat "$3/inputs/review" && printf '\n'
    } > "$3/fix-prompt" || return 1
    _ws_prompt="$3/fix-prompt"
}

# Usage: workflow_plan_review_checkout <worktree> <head> <commit>
# Puts the reviewer's own head on exactly the commit, whatever was there.
workflow_plan_review_checkout() (
    unset GIT_DIR GIT_WORK_TREE GIT_INDEX_FILE GIT_OBJECT_DIRECTORY GIT_COMMON_DIR
    git -C "$1" -c core.hooksPath=/dev/null checkout -q -f -B "$2" "$3" &&
        git -C "$1" clean -ffdq && git -C "$1" -c core.hooksPath=/dev/null reset -q --hard "$3" &&
        [ "$(git -C "$1" rev-parse HEAD)" = "$3" ]
)

# Usage: workflow_plan_review_start <run-dir> <step> <worktree> <head> <attempt-dir> <again|run>
# Checks out the commit under review and sets _ws_prompt to the plan's prompt
# with the commits to compare, and with again the findings of the review before.
workflow_plan_review_start() {
    _wprs_commit="$(sed -n '1p' "$5/inputs/subject")" || return 1
    case "$_wprs_commit" in ''|*[!0-9a-f]*) return 1 ;; esac
    _wprs_base="$(sed -n '1p' "$1/base-commit")"
    workflow_plan_review_checkout "$3" "$4" "$_wprs_commit" >/dev/null 2>&1 || return 1
    hydra_private_touch "$5/review-prompt" || return 1
    {
        workflow_plan_prompt "$1" "$2" "$5" &&
            printf '\nThe work started from commit %s. The commit to review is %s.\nThe change is: git diff %s %s\n' \
                "$_wprs_base" "$_wprs_commit" "$_wprs_base" "$_wprs_commit" &&
            if [ "$6" = again ]; then
                printf '\nAn earlier review of this work follows. Its author has worked on it since: check that every finding was dealt with, and that the change brought no new problem.\n\n'
                cat "$5/inputs/previous"
                printf '\n'
            fi
    } > "$5/review-prompt" || return 1
    _ws_prompt="$5/review-prompt"
}

# Usage: workflow_plan_review_finish <run-dir> <step> <worktree> <head> <attempt-dir> <exit-code>
# Records the verdict and throws away whatever the reviewer changed.
workflow_plan_review_finish() {
    _wprf_project="$(state_v2_project_dir "$(sed -n '1p' "$1/project-id")")" || return 1
    workflow_plan_tool review-record "$1" "$_wprf_project" "$2" "$5" "$6" >/dev/null || return 1
    workflow_plan_review_checkout "$3" "$4" "$(sed -n '1p' "$5/inputs/subject")"
}

workflow_plan_finish() {
    [ -f "$1/compiled.json" ] || return 0
    workflow_plan_bindings_match "$1" && hydra_private_touch "$1/plan-verification.json" &&
        workflow_plan_tool finish "$1" > "$1/plan-verification.json" || return 1
    # Historical timing of the independent gate, bound to the accepted revision.
    # Optional telemetry must not change delivery. Invalidate old timing first,
    # and publish the binding last so a partial write remains unknown.
    rm -f "$1/verification-plan-sha256" "$1/verified-at" || return 0
    if ! { state_v2_write_scalar "$1/verified-at" "$(date +%s)" &&
        state_v2_write_scalar "$1/verification-plan-sha256" "$(sed -n '1p' "$1/plan-accepted")"; }; then
        rm -f "$1/verification-plan-sha256" "$1/verified-at" || true
    fi
    return 0
}

# Usage: workflow_plan_repair <run-dir> [repair | repair-resume]
# Prints 1 when a repair round was prepared, else 0. A run whose plan may not
# repair (schema 1, or a repair budget of 0, as under the project's plan policy)
# never calls the repair code; runs admitted before plan-repair-budget was
# recorded still ask it.
workflow_plan_repair() {
    if [ ! -f "$1/compiled.json" ] || [ "$(sed -n '1p' "$1/plan-repair-budget" 2>/dev/null)" = 0 ]; then
        printf '0\n'; return 0
    fi
    workflow_plan_tool "${2:-repair}" "$1" || {
        state_v2_write_scalar "$1/state" recovery-required
        rm -rf "$1/.drive.lock"
        return 1
    }
}
