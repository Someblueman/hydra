#!/bin/sh

cmd_pr() {
    for _cp_argument in "$@"; do
        case "$_cp_argument" in -*) cmd_pr_follow "$@"; return $? ;; esac
    done
    # Create or show PR for a branch
    branch="${1:-}"

    # If no branch specified, use current session's branch
    if [ -z "$branch" ]; then
        current_session=""
        if [ -n "${TMUX:-}" ]; then
            current_session="$(tmux display-message -p '#{session_name}' 2>/dev/null || true)"
        fi
        if [ -z "$current_session" ]; then
            echo "Error: Not in a Hydra session and no branch specified" >&2
            echo "Usage: hydra pr [<branch>]" >&2
            return 1
        fi
        branch="$(get_branch_for_session "$current_session" 2>/dev/null || true)"
        if [ -z "$branch" ]; then
            echo "Error: Could not determine branch for current session" >&2
            return 1
        fi
    fi

    session="$(get_session_for_branch "$branch" 2>/dev/null || true)"
    if [ -z "$session" ]; then
        echo "Error: No session found for branch '$branch'" >&2
        return 1
    fi

    existing_pr="$(get_pr_for_branch "$branch" 2>/dev/null || true)"
    if [ -n "$existing_pr" ] && [ "$existing_pr" != "-" ]; then
        echo "Branch '$branch' already has PR #$existing_pr"
        cmd_pr_offer_browser "$existing_pr"
        return
    fi

    if ! check_gh_cli; then
        return 1
    fi

    echo "Creating PR for branch '$branch'..."
    new_pr="$(create_pr_for_branch "$branch")" || return 1

    set_pr_for_branch "$branch" "$new_pr"

    echo "Created PR #$new_pr"
    cmd_pr_offer_browser "$new_pr"
}

# The recorded pull request of a head: reading it from GitHub, showing it, and
# sending what is new in one group to the agent.
cmd_pr_follow() {
    _cpf_action="" _cpf_branch="" _cpf_group="" _cpf_revision="" _cpf_all=0
    while [ $# -gt 0 ]; do
        case "$1" in
            --status|--refresh|--feedback|--send|--seen|--unseen)
                [ -z "$_cpf_action" ] || cli_invalid pr "$1 cannot be used with --$_cpf_action" || return 1
                _cpf_action="${1#--}" ;;
            --group|--revision)
                [ $# -ge 2 ] || cli_invalid pr "$1 requires a value" || return 1
                if [ "$1" = --group ]; then _cpf_group="$2"; else _cpf_revision="$2"; fi
                shift ;;
            --all) _cpf_all=1 ;;
            -j|--json) ;;
            -*) cli_invalid pr "Unknown option '$1'"; return 1 ;;
            *) [ -z "$_cpf_branch" ] || cli_invalid pr "Unexpected argument '$1'" || return 1; _cpf_branch="$1" ;;
        esac
        shift
    done
    _cpf_action="${_cpf_action:-status}"
    if [ "$_cpf_all" -eq 1 ]; then
        [ "$_cpf_action" = refresh ] && [ -z "$_cpf_branch" ] || cli_invalid pr "--all goes with --refresh alone" || return 1
        cmd_pr_need_gh || return 1
        pull_request_refresh_all
        return $?
    fi
    [ -n "$_cpf_branch" ] || cli_invalid pr "--$_cpf_action needs a branch" || return 1
    if ! _pull_request_dir "$_cpf_branch"; then
        cli_error pr head_not_found "No head found for branch '$_cpf_branch'" "run hydra list"
        return 1
    fi
    case "$_cpf_action" in
        refresh) cmd_pr_need_gh && pull_request_refresh "$_cpf_branch" && cmd_pr_status "$_cpf_branch" ;;
        status) cmd_pr_status "$_cpf_branch" ;;
        *) cmd_pr_group ;;
    esac
}

# An unauthenticated gh says so itself when it is asked something.
cmd_pr_need_gh() {
    command -v gh >/dev/null 2>&1 && return 0
    cli_error pr gh_unavailable "GitHub CLI (gh) is not installed" "install it from https://cli.github.com/"
    return 1
}

cmd_pr_status() {
    _cps_file="$PULL_REQUEST_DIR/status" _cps_error=""
    state_v2_read_scalar "$PULL_REQUEST_DIR/error"
    _cps_error="$STATE_V2_SCALAR"
    if [ "${HYDRA_JSON_REQUESTED:-0}" -eq 1 ]; then
        json_success pr "$(pull_request_json "$_cps_file" "$1" "$_cps_error")"
        return
    fi
    if [ ! -f "$_cps_file" ]; then echo "No pull request is recorded for '$1'"
    else pull_request_summary "$_cps_file"; fi
    [ -z "$_cps_error" ] || echo "The last read from GitHub failed: $_cps_error"
}

# --feedback, --send, --seen and --unseen act on one group of _cpf_branch.
cmd_pr_group() {
    case "$_cpf_group" in checks|review|outside) ;; *) cli_invalid pr "--$_cpf_action needs --group checks, review or outside"; return 1 ;; esac
    _cpg_dir="$(mktemp -d "${TMPDIR:-/tmp}/hydra-pull-request.XXXXXX")" || return 1
    if ! pull_request_take "$_cpf_branch" "$_cpf_group" "$_cpf_revision" "$_cpg_dir/status"; then
        cli_error pr changed "The feedback on '$_cpf_branch' is not what you looked at any more" "look again: hydra pr $_cpf_branch --status"
        _cpg_result=1
    elif [ "$_cpf_action" != unseen ] && [ -z "$(_pull_request_new "$_cpg_dir/status" "$_cpf_group")" ]; then
        cli_error pr nothing_new "Nothing new in $_cpf_group for '$_cpf_branch'" "read GitHub again: hydra pr $_cpf_branch --refresh"
        _cpg_result=1
    elif cmd_pr_group_act; then _cpg_result=0; else _cpg_result=$?; fi
    rm -rf "$_cpg_dir"
    return "$_cpg_result"
}

cmd_pr_group_act() {
    case "$_cpf_action" in
        feedback) pull_request_text "$_cpg_dir" "$_cpf_group" && cat "$_cpg_dir/text" ;;
        seen) pull_request_mark "$_cpf_branch" "$_cpf_group" seen "$_cpg_dir/status" ;;
        unseen) pull_request_mark "$_cpf_branch" "$_cpf_group" new "$_cpg_dir/status" ;;
        send)
            pull_request_text "$_cpg_dir" "$_cpf_group" || return 1
            pull_request_deliver "$_cpf_branch" "$_cpg_dir/text" || return $?
            pull_request_mark "$_cpf_branch" "$_cpf_group" sent "$_cpg_dir/status" ||
                echo "Warning: it was sent, but could not be marked as sent" >&2 ;;
    esac
}

# Usage: cmd_pr_offer_browser <pr>
cmd_pr_offer_browser() {
    [ -t 0 ] || return 0
    if confirm "Open in browser?"; then gh pr view "$1" --web; fi
}

# Usage: template_require_name <name> <subcommand>
template_require_name() {
    [ -z "$1" ] || return 0
    echo "Error: Template name required" >&2
    echo "Usage: hydra template $2 <name>" >&2
    return 1
}

cmd_template() {
    subcommand="${1:-}"
    shift 2>/dev/null || true

    case "$subcommand" in
        list|ls)
            templates="$(list_templates)"
            if [ -z "$templates" ]; then
                echo "No templates found"
                echo "Create one with: hydra template create <name>"
            else
                echo "Available templates:"
                echo "$templates" | while read -r t; do
                    [ -z "$t" ] && continue
                    desc="$(get_template_field "$(get_template_path "$t")" "description" 2>/dev/null || true)"
                    if [ -n "$desc" ]; then
                        printf "  %s - %s\n" "$t" "$desc"
                    else
                        printf "  %s\n" "$t"
                    fi
                done
            fi
            ;;

        create)
            name="${1:-}"
            template_require_name "$name" create || return 1

            # Try to find current session's config
            source_cfg=""
            if [ -n "${TMUX:-}" ]; then
                _load_lib git
                current_session="$(tmux display-message -p '#{session_name}' 2>/dev/null || true)"
                branch="$(get_branch_for_session "$current_session" 2>/dev/null || true)"
                if [ -n "$branch" ]; then
                    # The head's recorded worktree, as "hydra path" prints it.
                    _load_lib project
                    wt="$(project_branch_worktree "$branch" 2>/dev/null || true)"
                    if [ -n "$wt" ] && [ -f "$wt/.hydra/config.yml" ]; then
                        source_cfg="$wt/.hydra/config.yml"
                    elif [ -n "$wt" ] && [ -f "$wt/.hydra/config.yaml" ]; then
                        source_cfg="$wt/.hydra/config.yaml"
                    fi
                fi
            fi

            create_template "$name" "$source_cfg"
            ;;

        show|view)
            name="${1:-}"
            template_require_name "$name" show || return 1
            show_template "$name"
            ;;

        delete|rm)
            name=""
            force=""

            while [ $# -gt 0 ]; do
                case "$1" in
                    -f|--force)
                        force="--force"
                        shift
                        ;;
                    -*)
                        echo "Error: Unknown option '$1'" >&2
                        return 1
                        ;;
                    *)
                        name="$1"
                        shift
                        ;;
                esac
            done

            template_require_name "$name" delete || return 1

            delete_template "$name" "$force"
            ;;

        edit)
            name="${1:-}"
            template_require_name "$name" edit || return 1

            path="$(get_template_path "$name")" || {
                echo "Error: Template '$name' not found" >&2
                return 1
            }

            "${EDITOR:-vi}" "$path"
            ;;

        ""|help|-h|--help)
            cat <<EOF
hydra template - Manage session templates

Usage:
  hydra template list              List available templates
  hydra template create <name>     Save current config as template
  hydra template show <name>       Display template contents
  hydra template edit <name>       Edit template in \$EDITOR
  hydra template delete <name>     Delete a template
                                   Options: -f, --force

Templates are stored in: ${HYDRA_HOME:-~/.hydra}/templates/
EOF
            ;;

        *)
            echo "Error: Unknown subcommand '$subcommand'" >&2
            echo "Run 'hydra template help' for usage" >&2
            return 1
            ;;
    esac
}
