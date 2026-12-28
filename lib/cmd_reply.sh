#!/bin/sh
# hydra reply: see what an agent waits for, and answer it.

# Sets STATE_DURATION to a duration in seconds as short text ("5m", "2h 3m").
state_load_duration() {
    _fd_seconds="$1"
    case "$_fd_seconds" in ''|-|*[!0-9]*) STATE_DURATION=-; return 0 ;; esac
    if [ "$_fd_seconds" -lt 60 ]; then
        STATE_DURATION="$((_fd_seconds))s"
    elif [ "$_fd_seconds" -lt 3600 ]; then
        STATE_DURATION="$((_fd_seconds / 60))m"
    elif [ "$_fd_seconds" -lt 86400 ]; then
        STATE_DURATION="$((_fd_seconds / 3600))h $((_fd_seconds % 3600 / 60))m"
    else
        STATE_DURATION="$((_fd_seconds / 86400))d $((_fd_seconds % 86400 / 3600))h"
    fi
}

# The request as JSON: its text, and its questions with their options.
_cmd_reply_show_json() {
    _crj_text="$AGENT_REPLY_DETAIL"
    [ ! -s "$AGENT_REPLY_DIR/text" ] || _crj_text="$(cat "$AGENT_REPLY_DIR/text")"
    _crj_questions=""
    # shellcheck disable=SC2153 # agent_reply_load sets it
    [ "$AGENT_REPLY_MODE" != answers ] || _crj_questions="$(LC_ALL=C awk -F '\t' '
        {
            printf "%s{\"question\":\"%s\",\"multiple\":%s,\"options\":[", (NR > 1 ? "," : ""), $2, ($1 == 1 ? "true" : "false")
            for (i = 3; i <= NF; i++) printf "%s\"%s\"", (i > 3 ? "," : ""), $i
            printf "]}"
        }' "$AGENT_REPLY_DIR/questions")"
    json_success reply "{\"id\":\"$AGENT_REPLY_ID\",\"kind\":\"$AGENT_REPLY_KIND\",\"since\":$AGENT_REPLY_SINCE,\"reply\":\"$AGENT_REPLY_MODE\",\"text\":$(json_string_or_null "$_crj_text"),\"questions\":[$_crj_questions]}"
}

_cmd_reply_show() {
    [ "$HYDRA_JSON_REQUESTED" -eq 0 ] || { _cmd_reply_show_json; return; }
    state_load_duration $(($(date +%s) - AGENT_REPLY_SINCE))
    case "$AGENT_REPLY_KIND" in
        permission) _crs_what="needs your permission" ;;
        question) _crs_what="has a question for you" ;;
        *) _crs_what="finished its turn" ;;
    esac
    printf '%s %s, since %s\n' "$1" "$_crs_what" "$STATE_DURATION"
    if [ -s "$AGENT_REPLY_DIR/text" ]; then printf '\n%s\n' "$(cat "$AGENT_REPLY_DIR/text")"
    elif [ -n "$AGENT_REPLY_DETAIL" ]; then printf '\n%s\n' "$AGENT_REPLY_DETAIL"; fi
    printf '\nWait ID: %s\n' "$AGENT_REPLY_ID"
    case "$AGENT_REPLY_MODE" in
        decision) echo "Answer:  hydra reply $1 --allow, or --deny [-- WHY]" ;;
        answers) echo "Answer:  hydra reply $1 --answer <number or text>, once for each question" ;;
        prompt) echo "Answer:  hydra reply $1 -- TEXT" ;;
        *) echo "Answer:  in its terminal, hydra switch $1" ;;
    esac
}

_cmd_reply_answer() {
    case "$_cr_action" in
        allow|deny)
            _cr_text=""
            [ "$_cr_has_text" -eq 0 ] || _cr_text="$(cat "$_cr_file")"
            agent_reply_decide "$_cr_branch" "$_cr_action" "$_cr_text" ;;
        text)
            if [ "$AGENT_REPLY_MODE" = answers ]; then agent_reply_answers "$_cr_branch" "$(cat "$_cr_file")"
            else _agent_reply_plain_prompt "$_cr_file" && agent_reply_text "$_cr_branch" "$_cr_file"; fi ;;
    esac
}

_cmd_reply_failed() {
    cli_error reply "$AGENT_REPLY_CODE" "$AGENT_REPLY_MESSAGE" "$AGENT_REPLY_NEXT"
    return 1
}

# The answers of --answer are the positional parameters that remain.
# Usage: _cmd_reply_run [answer]...
_cmd_reply_run() {
    if [ "$_cr_has_text" -eq 1 ]; then agent_reply_check_text "$_cr_file" || return 1; fi
    agent_reply_load "$_cr_branch" "$_cr_wait" || return 1
    [ -z "$_cr_kind" ] || [ "$_cr_kind" = "$AGENT_REPLY_KIND" ] || {
        _agent_reply_refuse wait_mismatch "'$_cr_branch' waits with a $AGENT_REPLY_KIND, not a $_cr_kind"; return 1; }
    case "$_cr_action" in
        show) _cmd_reply_show "$_cr_branch"; return ;;
        answer) agent_reply_answers "$_cr_branch" "$@" || return 1 ;;
        *) _cmd_reply_answer || return 1 ;;
    esac
    if [ "$HYDRA_JSON_REQUESTED" -eq 1 ]; then
        json_success reply "{\"id\":\"$AGENT_REPLY_ID\",\"kind\":\"$AGENT_REPLY_KIND\",\"delivered\":true}"
    else
        echo "Sent to the agent of $_cr_branch"
        # Claude Code reports a permission given in its terminal only when the
        # tool has finished, so a reply cannot tell that it came second.
        [ "$AGENT_REPLY_MODE" != decision ] || echo "If the question was answered in its terminal first, that answer holds."
    fi
}

# One option of each kind; --answer alone repeats.
_cmd_reply_action() {
    [ "$_cr_action" = show ] || { [ "$1" = answer ] && [ "$_cr_action" = answer ]; } || {
        cli_invalid reply "choose one of --allow, --deny, --answer and a text"; return 1; }
    _cr_action="$1"
}

cmd_reply() {
    _cr_branch="" _cr_wait="" _cr_kind="" _cr_action=show _cr_has_text=0 _cr_file="" _cr_stdin=0
    # The answers collect behind the arguments still to read.
    _cr_left=$#
    while [ "$_cr_left" -gt 0 ]; do
        _cr_arg="$1"
        shift; _cr_left=$((_cr_left - 1))
        case "$_cr_arg" in
            --wait|--kind|--answer)
                [ "$_cr_left" -gt 0 ] || { cli_invalid reply "$_cr_arg requires a value"; return 1; }
                # An empty --wait, as from an unset variable, would answer whatever waits now.
                case "$_cr_arg:$1" in --wait:|--kind:) cli_invalid reply "$_cr_arg requires a value"; return 1 ;; esac
                case "$_cr_arg" in
                    --wait) _cr_wait="$1" ;;
                    --kind) _cr_kind="$1" ;;
                    --answer) _cmd_reply_action answer || return 1; set -- "$@" "$1" ;;
                esac
                shift; _cr_left=$((_cr_left - 1)) ;;
            --allow) _cmd_reply_action allow || return 1 ;;
            --deny) _cmd_reply_action deny || return 1 ;;
            --stdin) _cr_stdin=1 ;;
            -j|--json) ;;
            --) break ;;
            -*) cli_invalid reply "unknown option '$_cr_arg'"; return 1 ;;
            *) [ -z "$_cr_branch" ] || { cli_invalid reply "unexpected argument '$_cr_arg'; put a text after --"; return 1; }
                _cr_branch="$_cr_arg" ;;
        esac
    done
    case "$_cr_kind" in ''|permission|question|turn) ;; *) cli_invalid reply "--kind takes permission, question or turn"; return 1 ;; esac
    [ -n "$_cr_branch" ] || { cli_invalid reply "a branch is required"; return 1; }
    _cr_words=""
    while [ "$_cr_left" -gt 0 ]; do
        _cr_words="$_cr_words${_cr_words:+ }$1"
        shift; _cr_left=$((_cr_left - 1)); _cr_has_text=1
    done
    if [ "$_cr_stdin" -eq 1 ]; then
        [ "$_cr_has_text" -eq 0 ] || { cli_invalid reply "give the text after -- or with --stdin, not both"; return 1; }
        _cr_has_text=1
    fi
    if [ "$_cr_has_text" -eq 1 ]; then
        case "$_cr_action" in show) _cr_action=text ;; deny) ;; *) cli_invalid reply "--$_cr_action takes no text"; return 1 ;; esac
        _cr_file="$(mktemp "${TMPDIR:-/tmp}/hydra-reply.XXXXXX")" || return 1
        trap 'rm -f "$_cr_file"' 0
        trap 'exit 130' INT
        trap 'exit 143' HUP TERM
        # One byte more than allowed is enough to refuse it.
        if [ "$_cr_stdin" -eq 1 ]; then head -c $((AGENT_REPLY_LIMIT + 1)) > "$_cr_file"
        else printf '%s' "$_cr_words" > "$_cr_file"; fi
    fi
    _cmd_reply_run "$@" || { [ -n "$AGENT_REPLY_CODE" ] && _cmd_reply_failed; return 1; }
}
