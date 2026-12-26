#!/bin/sh
# Hydra message command handlers

cmd_send() {
    msg_type=note
    delivery=inbox
    while [ $# -gt 0 ]; do
        case "$1" in
            --type) [ $# -ge 2 ] || return 1; msg_type="$2"; shift 2 ;;
            --delivery) [ $# -ge 2 ] || return 1; delivery="$2"; shift 2 ;;
            *) break ;;
        esac
    done
    if [ $# -lt 2 ]; then
        echo "Error: Target branch and message required" >&2
        echo "Usage: hydra send <branch> <message>" >&2
        return 1
    fi

    target="$1"
    shift
    message="$*"

    # Validate target has a session (warn only)
    session="$(get_session_for_branch "$target" 2>/dev/null || true)"
    if [ -z "$session" ]; then
        echo "Warning: No active session for '$target'" >&2
    fi

    if message_id="$(send_message "$target" "$message" "" "$msg_type" "$delivery")"; then
        echo "Message $message_id queued for '$target' [$msg_type/$delivery]"
    else
        echo "Error: Failed to send message" >&2
        return 1
    fi
}

cmd_recv() {
    peek=0
    json_output=""
    receipts=0
    receipt_branch=""

    while [ $# -gt 0 ]; do
        case "$1" in
            --peek)
                peek=1
                shift
                ;;
            -j|--json)
                json_output="1"
                shift
                ;;
            --receipts)
                receipts=1
                shift
                if [ $# -gt 0 ] && [ "${1#-}" = "$1" ]; then receipt_branch="$1"; shift; fi
                ;;
            -*)
                cli_error recv invalid_input "Unknown option '$1'" "run hydra recv --json"
                return 1
                ;;
            *)
                cli_error recv invalid_input "Unexpected argument '$1'" "run hydra recv --json"
                return 1
                ;;
        esac
    done

    if [ "$receipts" -eq 1 ]; then
        [ -n "$receipt_branch" ] || receipt_branch="$(get_current_branch 2>/dev/null || true)"
        [ -n "$receipt_branch" ] || { cli_error receipts invalid_input "receipt branch required outside a Hydra session" "pass hydra recv --receipts <branch> --json"; return 1; }
        if [ -n "$json_output" ]; then message_receipts "$receipt_branch" --json; else message_receipts "$receipt_branch"; fi
        return $?
    fi

    current_session="$(get_current_session 2>/dev/null || true)"
    if [ -z "$current_session" ]; then
        cli_error recv not_in_session "Not in a Hydra session" "run inside a Hydra tmux session"
        return 1
    fi

    branch="$(get_branch_for_session "$current_session" 2>/dev/null || true)"
    if [ -z "$branch" ]; then
        cli_error recv state_unavailable "Cannot determine branch for current session" "run hydra state verify"
        return 1
    fi

    recv_opts=""
    [ "$peek" -eq 0 ] || recv_opts="--peek"
    if [ -n "$json_output" ]; then
        recv_opts="$recv_opts --json"
        printf '{"schema_version":1,"ok":true,"command":"recv","data":{"branch":"%s","messages":[' "$(json_escape "$branch")"
    fi

    _cr_status=0
    # shellcheck disable=SC2086 # the options are separate words
    recv_messages "$branch" $recv_opts || _cr_status=$?
    case "$_cr_status" in
        0|2) ;;
        *) echo "Error: the messages of '$branch' could not all be received" >&2; return 1 ;;
    esac
    if [ -n "$json_output" ]; then
        printf ']}}\n'
    elif [ "$_cr_status" -eq 2 ]; then
        echo "No messages"
    fi
}
