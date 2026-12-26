#!/bin/sh
# Message queue functions for Hydra
# POSIX-compliant shell script
#
# Provides inter-session messaging via file-based queues.
# State v2 messages are stored under the project/head identity.

# =============================================================================
# Message Directory Management
# =============================================================================

# Get message directory for a branch
# Usage: get_message_dir <branch>
# Returns: Path to message directory on stdout
get_message_dir() {
    [ -n "$1" ] && _state_load_head_dir "$1" || return 1
    printf '%s/messages\n' "$STATE_HEAD_DIR"
}

get_message_lock() {
    _state_load_head_dir "$1" || return 1
    printf 'messages_%s_%s\n' "$STATE_PROJECT_ID" "$STATE_V2_HEAD_ID"
}

# Ensure message directories exist for a branch
# Usage: ensure_message_dir <branch>
# Returns: 0 on success
ensure_message_dir() {
    branch="$1"
    msg_dir="$(get_message_dir "$branch")" || return 1
    hydra_private_mkdir "$msg_dir/queue" "$msg_dir/archive" "$msg_dir/metadata" "$msg_dir/receipts" 2>/dev/null || return 1
    chmod 700 "$msg_dir" "$msg_dir/queue" "$msg_dir/archive" "$msg_dir/metadata" "$msg_dir/receipts" 2>/dev/null || true
    return 0
}

# =============================================================================
# Send Message
# =============================================================================

# Print the ID of a branch's current instance, or nothing without a head.
# Usage: message_current_instance <branch>
message_current_instance() {
    _mci_project="$(hydra_get_project_id 2>/dev/null)" || return 0
    _mci_head="$(state_v2_find_head_by_branch "$_mci_project" "$1" 2>/dev/null)" || return 0
    sed -n '1p' "$(state_v2_head_dir "$_mci_project" "$_mci_head")/current-instance" 2>/dev/null || true
}

# Send a message to a session's queue
# Usage: send_message <target_branch> <message> [sender_branch] [type] [delivery]
# Returns: 0 on success, 1 on failure
send_message() {
    target="$1"
    message="$2"
    sender="${3:-}"
    msg_type="${4:-note}"
    delivery="${5:-inbox}"

    case "$msg_type" in note|request|steer|handoff|cancel) ;; *) echo "Error: unsupported message type '$msg_type'" >&2; return 1 ;; esac
    case "$delivery" in inbox|safe-point) ;; *) echo "Error: delivery must be inbox or safe-point" >&2; return 1 ;; esac

    if [ -z "$target" ] || [ -z "$message" ]; then
        echo "Error: Target branch and message are required" >&2
        return 1
    fi

    # Determine sender (use current session's branch if not specified)
    if [ -z "$sender" ]; then
        sender="$(get_current_branch 2>/dev/null || echo 'unknown')"
    fi

    ensure_message_dir "$target" || return 1

    msg_dir="$(get_message_dir "$target")" || return 1
    msg_lock="$(get_message_lock "$target")" || return 1

    # Sanitize sender for filename
    safe_sender="$(printf '%s' "$sender" | sed 's/[^a-zA-Z0-9_-]/_/g')"
    target_instance="$(message_current_instance "$target")"

    # The shared lock path: it retries, and takes over a lock whose owner died
    # on this host (a sender that was killed while it held the lock).
    if ! acquire_lock "$msg_lock" "message append"; then
        echo "Error: Failed to acquire message lock for '$target'" >&2
        return 1
    fi
    # The name is <timestamp>-<number>_<sender>_<hash>. The number counts the
    # messages of one second, so that they are received as they were sent; under
    # the lock no two get the same.
    timestamp="$(date +%s)"
    hash="$(printf '%s%s%s' "$timestamp" "$sender" "$$" | cksum | cut -d' ' -f1)"
    _sm_number=0
    while :; do
        _sm_number=$((_sm_number + 1))
        _sm_order="$timestamp-$(printf '%05d' "$_sm_number")"
        _sm_taken=0
        for _sm_file in "$msg_dir"/*/"$_sm_order"_*; do [ ! -e "$_sm_file" ] || _sm_taken=1; done
        [ "$_sm_taken" -eq 1 ] || break
    done
    filename="${_sm_order}_${safe_sender}_${hash}"
    msg_file="$msg_dir/queue/$filename"
    meta_file="$msg_dir/metadata/$filename"
    receipt_file="$msg_dir/receipts/$filename"
    _sm_body_tmp="$(mktemp_adjacent "$msg_file")" || { release_lock "$msg_lock"; return 1; }
    _sm_meta_tmp="$(mktemp_adjacent "$meta_file")" || { rm -f "$_sm_body_tmp"; release_lock "$msg_lock"; return 1; }
    _sm_receipt_tmp="$(mktemp_adjacent "$receipt_file")" || { rm -f "$_sm_body_tmp" "$_sm_meta_tmp"; release_lock "$msg_lock"; return 1; }
    # A failed write must not queue an empty or truncated message.
    if ! printf '%s\n' "$message" > "$_sm_body_tmp" ||
        ! {
            printf 'type=%s\n' "$msg_type" &&
            printf 'delivery=%s\n' "$delivery" &&
            printf 'sender=%s\n' "$sender" &&
            printf 'target=%s\n' "$target" &&
            printf 'target_instance=%s\n' "$target_instance" &&
            printf 'queued_at=%s\n' "$timestamp"
        } > "$_sm_meta_tmp" ||
        ! {
            printf 'status=queued\n' &&
            printf 'updated_at=%s\n' "$timestamp" &&
            printf 'target_instance=%s\n' "$target_instance"
        } > "$_sm_receipt_tmp"; then
        rm -f "$_sm_body_tmp" "$_sm_meta_tmp" "$_sm_receipt_tmp"
        release_lock "$msg_lock"
        return 1
    fi
    if ! atomic_replace "$meta_file" "$_sm_meta_tmp" || \
       ! atomic_replace "$receipt_file" "$_sm_receipt_tmp" || \
       ! atomic_replace "$msg_file" "$_sm_body_tmp"; then
        rm -f "$_sm_body_tmp" "$_sm_meta_tmp" "$_sm_receipt_tmp"
        release_lock "$msg_lock"
        return 1
    fi
    release_lock "$msg_lock"
    printf '%s\n' "$filename"
    return 0
}

# =============================================================================
# Receive Messages
# =============================================================================

# Receive all pending messages for a branch
# Usage: recv_messages <branch> [--peek] [--archive]
# Options:
#   --peek    Don't remove messages after reading
#   --archive Move to archive instead of delete
# Returns: Messages on stdout (format: "FROM sender: message"), 0 if any,
# 1 on an error, 2 if none
_message_write_receipt_locked() {
    _mwr_dir="$1"
    _mwr_id="$2"
    _mwr_status="$3"
    _mwr_instance="$4"
    case "$_mwr_status" in queued|delivered|stale) ;; *) return 1 ;; esac
    _mwr_path="$_mwr_dir/receipts/$_mwr_id"
    _mwr_tmp="$(mktemp_adjacent "$_mwr_path")" || return 1
    if ! printf 'status=%s\nupdated_at=%s\ntarget_instance=%s\n' \
        "$_mwr_status" "$(date +%s)" "$_mwr_instance" > "$_mwr_tmp"; then
        rm -f "$_mwr_tmp"
        return 1
    fi
    if ! atomic_replace "$_mwr_path" "$_mwr_tmp"; then
        rm -f "$_mwr_tmp"
        return 1
    fi
}

# Take the queued messages of a branch, oldest first, and print them.
# Usage: recv_messages <branch> [--peek] [--json]
# --peek leaves them queued; --json prints JSON objects separated by commas.
# Returns: 0 when messages were printed, 2 when there were none, 1 on failure
recv_messages() {
    branch=""
    peek=0
    recv_json=0

    while [ $# -gt 0 ]; do
        case "$1" in
            --peek) peek=1 ;;
            --json) recv_json=1 ;;
            -*) echo "Error: Unknown option '$1'" >&2; return 1 ;;
            *) [ -n "$branch" ] || branch="$1" ;;
        esac
        shift
    done

    if [ -z "$branch" ]; then
        echo "Error: Branch name required" >&2
        return 1
    fi

    msg_dir="$(get_message_dir "$branch")" || return 1
    msg_lock="$(get_message_lock "$branch")" || return 1
    msg_count=0

    # The names begin with a timestamp and a number, so they sort by age.
    for msg_file in "$msg_dir"/queue/*; do
        [ -f "$msg_file" ] || continue
        acquire_lock "$msg_lock" "message receive" || {
            echo "Error: the messages of '$branch' are in use by another process; try again" >&2
            return 1
        }
        _recv_status=0
        if [ -f "$msg_file" ]; then _recv_message_locked || _recv_status=1; fi
        release_lock "$msg_lock"
        [ "$_recv_status" -eq 0 ] || return 1
    done

    [ "$msg_count" -gt 0 ] || return 2
}

# Print and take the message in msg_file, on the variables of recv_messages.
_recv_message_locked() {
    # Parse filename: timestamp-number_sender_hash; older ones have no number.
    filename="${msg_file##*/}"
    _rml_at="${filename%%_*}"
    sender="${filename#*_}"
    sender="${sender%_*}"

    meta_file="$msg_dir/metadata/$filename"
    msg_type="$(sed -n 's/^type=//p' "$meta_file" 2>/dev/null || true)"
    delivery="$(sed -n 's/^delivery=//p' "$meta_file" 2>/dev/null || true)"
    target_instance="$(sed -n 's/^target_instance=//p' "$meta_file" 2>/dev/null || true)"
    msg_type="${msg_type:-note}"
    delivery="${delivery:-inbox}"
    current_instance="$(message_current_instance "$branch")"
    if [ -n "$target_instance" ] && [ "$target_instance" != "$current_instance" ]; then
        [ "$peek" -eq 0 ] || return 0
        _message_write_receipt_locked "$msg_dir" "$filename" stale "$target_instance" || return 1
        mv "$msg_file" "$msg_dir/archive/$filename" 2>/dev/null || rm -f "${msg_file:?}"
        return 0
    fi

    msg_count=$((msg_count + 1))
    message="$(cat "$msg_file")"
    if [ "$recv_json" -eq 1 ]; then
        [ "$msg_count" -eq 1 ] || printf ','
        printf '{"message_id":"%s","from": "%s", "timestamp": %s, "type":"%s","delivery":"%s","target_instance":%s,"message": "%s"}' \
            "$(json_escape "$filename")" "$(json_escape "$sender")" "${_rml_at%%-*}" \
            "$(json_escape "$msg_type")" "$(json_escape "$delivery")" \
            "$(json_string_or_null "$target_instance")" "$(json_escape "$message")"
    elif [ -f "$meta_file" ]; then
        printf 'FROM %s [%s/%s]: %s\n' "$sender" "$msg_type" "$delivery" "$message"
    else
        printf 'FROM %s: %s\n' "$sender" "$message"
    fi

    [ "$peek" -eq 0 ] || return 0
    rm -f "${msg_file:?}"
    [ ! -f "$meta_file" ] || _message_write_receipt_locked "$msg_dir" "$filename" delivered "$current_instance"
}

message_receipts() {
    _mr_branch="$1"
    _mr_json="${2:-}"
    _mr_dir="$(get_message_dir "$_mr_branch")"
    if [ "$_mr_json" = --json ]; then
        printf '{"schema_version":1,"ok":true,"command":"receipts","data":{"branch":"%s","receipts":[' "$(json_escape "$_mr_branch")"
    fi
    _mr_first=1
    for _mr_file in "$_mr_dir"/receipts/*; do
        [ -f "$_mr_file" ] || continue
        _mr_id="$(basename "$_mr_file")"
        _mr_status="$(sed -n 's/^status=//p' "$_mr_file")"
        _mr_at="$(sed -n 's/^updated_at=//p' "$_mr_file")"
        _mr_instance="$(sed -n 's/^target_instance=//p' "$_mr_file")"
        if [ "$_mr_json" = --json ]; then
            [ "$_mr_first" -eq 1 ] || printf ','
            _mr_first=0
            printf '{"message_id":"%s","status":"%s","updated_at":%s,"target_instance":%s}' \
                "$(json_escape "$_mr_id")" "$(json_escape "$_mr_status")" "${_mr_at:-0}" "$(json_string_or_null "$_mr_instance")"
        else
            printf '%s %s instance=%s updated=%s\n' "$_mr_id" "$_mr_status" "${_mr_instance:-unknown}" "${_mr_at:-unknown}"
        fi
    done
    [ "$_mr_json" != --json ] || printf ']}}\n'
}

# Drain only messages addressed to this exact instance at a turn boundary.
# A receipt means copied into the caller's prompt transport, not model obedience.
messages_safe_point() (
    _msp_branch="$1" _msp_instance="$2" _msp_budget="$3"
    case "$_msp_budget" in ''|*[!0-9]*) exit 1 ;; esac
    [ "$_msp_budget" -le 65536 ] || exit 1
    lifecycle_load_head "$_msp_branch" || exit 1
    [ "$LIFECYCLE_INSTANCE_ID" = "$_msp_instance" ] || exit 1
    _msp_dir="$(get_message_dir "$_msp_branch")" || exit 1
    _msp_lock="$(get_message_lock "$_msp_branch")" || exit 1
    acquire_lock "$_msp_lock" "deliver safe-point steering" || exit 1
    trap 'release_lock "$_msp_lock"' 0
    for _msp_file in "$_msp_dir"/queue/*; do
        if [ ! -f "$_msp_file" ] || [ -L "$_msp_file" ]; then continue; fi
        _msp_id="${_msp_file##*/}"
        _msp_meta="$_msp_dir/metadata/$_msp_id"
        [ "$(sed -n 's/^delivery=//p' "$_msp_meta" 2>/dev/null)" = safe-point ] || continue
        _msp_target="$(sed -n 's/^target_instance=//p' "$_msp_meta" 2>/dev/null)"
        if [ "$_msp_target" != "$_msp_instance" ]; then
            _message_write_receipt_locked "$_msp_dir" "$_msp_id" stale "$_msp_target" || exit 1
            mv "$_msp_file" "$_msp_dir/archive/$_msp_id" || exit 1
            continue
        fi
        _msp_bytes="$(wc -c < "$_msp_file" | tr -d ' ')"
        [ "$_msp_bytes" -le "$_msp_budget" ] || break
        cat "$_msp_file" || exit 1
        _msp_budget=$((_msp_budget - _msp_bytes))
        mv "$_msp_file" "$_msp_dir/archive/$_msp_id" || exit 1
        _message_write_receipt_locked "$_msp_dir" "$_msp_id" delivered "$_msp_instance" || exit 1
    done
)

# =============================================================================
# Helper Functions
# =============================================================================

# Get current branch from tmux session mapping
# Usage: get_current_branch
# Returns: Branch name on stdout
get_current_branch() {
    current_session="$(get_current_session 2>/dev/null || true)"
    if [ -z "$current_session" ]; then
        return 1
    fi
    get_branch_for_session "$current_session"
}

# Clean up messages for a dead session
# Usage: cleanup_messages_for_branch <branch>
# Returns: 0 always
cleanup_messages_for_branch() {
    branch="$1"
    if [ -z "$branch" ]; then
        return 0
    fi

    msg_dir="$(get_message_dir "$branch")" || return 1
    if [ -d "$msg_dir" ]; then
        _cmb_lock="$(get_message_lock "$branch")"
        acquire_lock "$_cmb_lock" "archive messages on teardown" || return 1
        for _cmb_file in "$msg_dir"/queue/*; do
            [ -f "$_cmb_file" ] || continue
            mv "$_cmb_file" "$msg_dir/archive/" 2>/dev/null || true
        done
        release_lock "$_cmb_lock"
    fi

    return 0
}
