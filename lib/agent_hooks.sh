#!/bin/sh
# What Claude Code says it is waiting for, from its own hooks. The other agents
# are in lib/agent_status.sh and write the same record.
#
# A head's terminal looks the same whether its agent works or has stopped at a
# question, so Hydra asks the agent CLI to say so. Claude Code is started with a
# per-instance settings file whose hooks call `hydra adapter claude-hook`;
# Claude Code runs them beside the user's own hooks and settings, which are
# not read or changed. HYDRA_NO_AGENT_HOOKS=1 starts it without them.
#
# The record is instances/<instance>/waiting: one line per open wait,
# since<TAB>kind<TAB>key<TAB>detail, absent when nothing waits. Kinds:
#   permission  a tool needs approval
#   question    the agent asked something
#   turn        the agent finished its turn and has nothing else running
# lifecycle_load_waiting (lib/lifecycle.sh) and src/tui/store_rows.c read it.
# How a wait is answered from elsewhere is lib/agent_reply.sh.

# The oldest Claude Code that accepts every hook event below. An event name a
# version does not know makes it refuse the file or stop at a warning.
AGENT_HOOKS_CLAUDE_MIN='2 1 0'
AGENT_HOOKS_CLAUDE_INTERRUPT_MIN='2 1 335'

# True when "<name> X.Y.Z..." or "X.Y.Z ..." is at least "X Y Z".
# Usage: _agent_version_at_least <version-line> <minimum>
_agent_version_at_least() {
    printf '%s\n' "$1" | awk -v minimum="$2" '
        {
            if (!match($0, /[0-9]+\.[0-9]+\.[0-9]+/)) exit 1
            split(substr($0, RSTART, RLENGTH), have, "."); split(minimum, need, " ")
            for (i = 1; i <= 3; i++) if (have[i] + 0 != need[i] + 0) exit !(have[i] + 0 > need[i] + 0)
            exit 0
        }'
}

# Sets AGENT_HOOKS_VERSION to the version line of an agent that will be started
# with hooks, or empties it: other agents, custom profiles, heads without a
# terminal, versions that lack the events, and the opt-out start as they are.
# Usage: agent_hooks_probe <profile> <terminal-mode> <executable>
agent_hooks_probe() {
    AGENT_HOOKS_VERSION=
    [ "$1" = claude ] && [ "$2" = interactive ] && [ -n "$3" ] || return 0
    [ -z "${HYDRA_NO_AGENT_HOOKS:-}" ] || return 0
    [ ! -f "$HYDRA_HOME/profiles/$1/executable" ] || return 0
    _ahp_version="$(agent_executable_version "$3")"
    if _agent_version_at_least "$_ahp_version" "$AGENT_HOOKS_CLAUDE_MIN"; then
        AGENT_HOOKS_VERSION="$_ahp_version"
    fi
}

agent_hooks_settings_file() {
    printf '%s/instances/%s/claude-settings.json\n' "$1" "$2"
}

# Writes the settings file that agent_hooks_probe allowed.
# Usage: agent_hooks_write <project> <head> <head-dir> <instance>
agent_hooks_write() {
    _ahw_file="$(agent_hooks_settings_file "$3" "$4")"
    _ahw_run="HYDRA_HOME=$(profile_shell_quote "$HYDRA_HOME") HYDRA_STATE_V2_ROOT=$(profile_shell_quote "$HYDRA_STATE_V2_ROOT") $(profile_shell_quote "$HYDRA_BIN_PATH") adapter claude-hook $1 $2 $4 >/dev/null 2>&1 || :"
    # What a permission hook prints is the answer that `hydra reply` gave it, for
    # which it stays while the prompt is open: a week at most.
    _ahw_ask="${_ahw_run% >/dev/null*} request 2>/dev/null || :"
    # A finished tool matters only while something waits, and tools finish
    # often: the shell looks before it starts Hydra.
    _ahw_if_waiting="[ ! -s $(profile_shell_quote "$3/instances/$4/waiting") ] || $_ahw_run"
    _ahw_tmp="$(mktemp_adjacent "$_ahw_file")" || return 1
    _load_lib agent_usage
    if ! {
        printf '{"hooks":{'
        _ahw_separator=""
        for _ahw_event in PermissionRequest Notification Stop UserPromptSubmit SessionEnd PostToolUse PostToolUseFailure Interrupt; do
            _ahw_command="$_ahw_run" _ahw_timeout=10
            case "$_ahw_event" in
                PermissionRequest) _ahw_command="$_ahw_ask" _ahw_timeout=604800 ;;
                Stop) _ahw_command="${_ahw_run% >/dev/null*} request >/dev/null 2>&1 || :" ;;
                PostToolUse*) _ahw_command="$_ahw_if_waiting" ;;
                Interrupt) _agent_version_at_least "$AGENT_HOOKS_VERSION" "$AGENT_HOOKS_CLAUDE_INTERRUPT_MIN" || continue ;;
            esac
            printf '%s"%s":[{"hooks":[{"type":"command","command":"%s","timeout":%s}]}]' \
                "$_ahw_separator" "$_ahw_event" "$(json_escape "$_ahw_command")" "$_ahw_timeout"
            _ahw_separator=,
        done
        printf '}'
        state_v2_read_scalar "$3/worktree"
        agent_usage_status_line "$3/instances/$4" "$STATE_V2_SCALAR"
        printf '}\n'
    } > "$_ahw_tmp"; then
        rm -f "$_ahw_tmp"
        return 1
    fi
    atomic_replace "$_ahw_file" "$_ahw_tmp"
}

# Reads one hook's JSON on stdin and prints four lines:
#   event<TAB>agent<TAB>tool<TAB>notification type<TAB>running background tasks
#   the detail to show: the question, or the tool and what it would do
#   the start of the tool's input, which tells two calls of a tool apart
#   the file that holds the session
# The input is streamed, split at quotes: a tool's input and output have no
# size limit, and only the beginning of a string is ever kept.
_agent_hook_parse() {
    LC_ALL=C awk '
        BEGIN { RS = "\""; keep = 4096; depth = 0; quoted = 0 }
        function token(text) { gsub(/[^A-Za-z0-9_.:-]/, "_", text); return substr(text, 1, 80) }
        function plain(text) {
            gsub(/\\u[0-9a-fA-F][0-9a-fA-F][0-9a-fA-F][0-9a-fA-F]/, " ", text)
            gsub(/\\[nrtbf]/, " ", text); gsub(/\\\//, "/", text)
            gsub(/\\"/, "\"", text); gsub(/\\\\/, "\\", text)
            gsub(/[\001-\037\177]/, " ", text); gsub(/  +/, " ", text); sub(/^ /, "", text); sub(/ $/, "", text)
            return text
        }
        # The first 160 bytes, without a character cut in half at the end.
        function shorten(text) {
            if (length(text) <= 160) return text
            text = substr(text, 1, 157)
            while (length(text) && substr(text, length(text)) >= "\200" && substr(text, length(text)) < "\300")
                text = substr(text, 1, length(text) - 1)
            if (substr(text, length(text)) >= "\300") text = substr(text, 1, length(text) - 1)
            return text "..."
        }
        function input(text) {
            if (key[1] == "tool_input" && length(material) < keep) material = substr(material text, 1, keep)
        }
        function string_done() {
            input("\"" text "\"")
            if (object[depth] && !valued[depth]) { key[depth] = text; return }
            if (depth == 1) top[key[1]] = text
            else if (key[1] == "tool_input" && !(key[depth] in tool)) tool[key[depth]] = text
        }
        function punctuation(chunk,    i, c) {
            for (i = 1; i <= length(chunk); i++) {
                c = substr(chunk, i, 1)
                if (c == "{" || c == "[") {
                    if (c == "{" && key[1] == "background_tasks") tasks++
                    input(c)
                    depth++; object[depth] = c == "{"; valued[depth] = 0; key[depth] = ""
                } else if (c == "}" || c == "]") { depth--; if (depth > 0) input(c) }
                else if (c == ":") valued[depth] = 1
                else if (c == ",") { valued[depth] = 0; if (depth == 1) key[1] = ""; input(c) }
                else if (c !~ /[ \t\r\n]/) input(c)
            }
        }
        quoted {
            if (length(text) < keep) text = substr(text $0, 1, keep)
            slashes = match($0, /\\+$/) ? RLENGTH : 0
            if (slashes % 2) { if (length(text) < keep) text = text "\""; next }
            quoted = 0; string_done(); next
        }
        { punctuation($0); quoted = 1; text = "" }
        END {
            name = token(top["tool_name"])
            if (name == "AskUserQuestion") detail = tool["question"]
            else if (name == "ExitPlanMode") detail = "approve its plan"
            else if (name != "") {
                split("command file_path notebook_path url query pattern description", wanted, " ")
                for (i = 1; i in wanted; i++) if (tool[wanted[i]] != "") { detail = ": " tool[wanted[i]]; break }
                detail = name detail
            } else detail = top["message"]
            detail = shorten(plain(detail))
            printf "%s\t%s\t%s\t%s\t%d\n", token(top["hook_event_name"]), token(top["agent_id"]), name, token(top["notification_type"]), tasks
            print (detail == "" ? "-" : detail)
            print material
            print plain(top["transcript_path"])
        }' | LC_ALL=C sed "2s/$(printf '\302')[$(printf '\200')-$(printf '\237')]/ /g"
}

# Drops the waits that awk condition <expression> names and adds <line>, under
# the instance's lock. Fields in the expression: $1 since, $2 kind, $3 key; `key` and
# `prefix` are the arguments.
# Usage: _agent_waiting_update <dir> <expression> <key> <prefix> [line]
_agent_waiting_update() {
    _awu_file="$1/waiting" _awu_tab="$(printf '\t')"
    _awu_tmp="$(mktemp_adjacent "$_awu_file")" || return 1
    if { [ ! -f "$_awu_file" ] || awk -F '\t' -v key="$3" -v prefix="$4" "!($2)" "$_awu_file"; } > "$_awu_tmp" &&
        { [ -z "${5:-}" ] || { printf '%s\n' "$5" >> "$_awu_tmp" && printf '%s\n' "${5%%"$_awu_tab"*}" > "$1/last-wait"; }; }; then
        if [ -s "$_awu_tmp" ]; then atomic_replace "$_awu_file" "$_awu_tmp"; return $?; fi
        rm -f "$_awu_tmp" "$_awu_file"
        return 0
    fi
    rm -f "$_awu_tmp"
    return 1
}

# One hook of the current instance. Keys are <agent>/<tool>/<input>: `-` is the
# main agent, a subagent has its own ID. An approved tool is known to be
# approved only when it finishes, since Claude Code reports nothing earlier.
# Sets _AGENT_HOOK_EVENT and _AGENT_HOOK_PAYLOAD when a wait began.
_agent_hook_apply() {
    _aha_dir="$1"
    _aha_tab="$(printf '\t')"
    _aha_detail="" _aha_input="" _aha_transcript="" # Empty lines at the end are gone.
    { IFS= read -r _aha_head && IFS= read -r _aha_detail && IFS= read -r _aha_input && IFS= read -r _aha_transcript || :; } <<EOF
$2
EOF
    # Taken apart by hand: a tab is IFS white space, so read would close up
    # the empty fields.
    _aha_event="${_aha_head%%"$_aha_tab"*}"; _aha_head="${_aha_head#*"$_aha_tab"}"
    _aha_agent="${_aha_head%%"$_aha_tab"*}"; _aha_head="${_aha_head#*"$_aha_tab"}"
    _aha_tool="${_aha_head%%"$_aha_tab"*}"; _aha_head="${_aha_head#*"$_aha_tab"}"
    _aha_type="${_aha_head%%"$_aha_tab"*}" _aha_tasks="${_aha_head#*"$_aha_tab"}"
    _aha_prefix="${_aha_agent:--}/$_aha_tool/"
    _aha_key="$_aha_prefix$(printf '%s' "$_aha_input" | cksum | tr ' ' -)"
    _aha_now="$(date +%s)"
    # No two waits of an instance begin at the same time, since that time is
    # part of a wait's ID. A clock that was set back starts afresh.
    state_v2_read_scalar "$_aha_dir/last-wait" 2>/dev/null
    case "$STATE_V2_SCALAR" in
        ''|0*|*[!0-9]*) ;;
        *) if [ "$STATE_V2_SCALAR" -ge "$_aha_now" ] && [ $((STATE_V2_SCALAR - _aha_now)) -lt 60 ]; then _aha_now=$((STATE_V2_SCALAR + 1)); fi ;;
    esac
    _aha_kind=permission
    # The expressions are awk's, not the shell's.
    # shellcheck disable=SC2016
    case "$_aha_event" in
        PermissionRequest)
            [ "$_aha_tool" != AskUserQuestion ] || _aha_kind=question
            _agent_waiting_update "$_aha_dir" '$3 == key || $2 == "turn"' "$_aha_key" "" \
                "$_aha_now$_aha_tab$_aha_kind$_aha_tab$_aha_key$_aha_tab$_aha_detail" || return 1
            ;;
        PostToolUse|PostToolUseFailure)
            # The answers are part of a finished question's input.
            case "$_aha_tool" in AskUserQuestion|ExitPlanMode) ;; *) _aha_prefix="$_aha_key" ;; esac
            _aha_also=""
            [ -n "$_aha_agent" ] || _aha_also=' || $2 == "turn" || $3 == "notice"'
            _agent_waiting_update "$_aha_dir" "index(\$3, prefix) == 1$_aha_also" "" "$_aha_prefix"
            return $?
            ;;
        Notification)
            case "$_aha_type" in
                elicitation_complete|elicitation_response)
                    _agent_waiting_update "$_aha_dir" '$3 == "notice"' "" ""; return $? ;;
                elicitation_dialog|elicitation_url_dialog|agent_needs_input) _aha_kind=question ;;
                # A prompt that no PermissionRequest announced.
                permission_prompt) [ ! -s "$_aha_dir/waiting" ] || return 0 ;;
                *) return 0 ;;
            esac
            _agent_waiting_update "$_aha_dir" '$3 == "notice" || $2 == "turn"' "" "" \
                "$_aha_now$_aha_tab$_aha_kind${_aha_tab}notice$_aha_tab$_aha_detail" || return 1
            ;;
        Stop)
            _aha_line=""
            # Claude Code goes on by itself when a background task ends.
            [ "$_aha_tasks" != 0 ] || _aha_line="$_aha_now${_aha_tab}turn${_aha_tab}turn$_aha_tab-"
            # With none left no subagent runs either, so nothing can still be open:
            # a permission refused in the terminal had no hook that said so.
            _aha_over='index($3, "-/") == 1 || $2 == "turn" || $3 == "notice"'
            [ "$_aha_tasks" != 0 ] || _aha_over=1
            _agent_waiting_update "$_aha_dir" "$_aha_over" "" "" "$_aha_line" || return 1
            [ -n "$_aha_line" ] || return 0
            _AGENT_HOOK_EVENT=lifecycle.turn-ended _AGENT_HOOK_PAYLOAD='{}'
            return 0
            ;;
        UserPromptSubmit|SessionEnd) rm -rf "$_aha_dir/waiting" "$_aha_dir/requests/turn"; return $? ;;
        # Stopped by hand, so nobody needs to be told; the prompt is empty again.
        Interrupt)
            _agent_waiting_update "$_aha_dir" 1 "" "" "$_aha_now${_aha_tab}turn${_aha_tab}turn$_aha_tab-"
            return $?
            ;;
        *) return 0 ;;
    esac
    _AGENT_HOOK_EVENT=lifecycle.waiting
    _AGENT_HOOK_PAYLOAD="{\"kind\":\"$_aha_kind\",\"tool\":$(json_string_or_null "$_aha_tool")}"
}

# hydra adapter claude-hook <project> <head> <instance> [request], JSON on stdin.
# Run by the settings file above, never by hand. An instance that is no longer
# the head's current one changes nothing. With `request`, what the agent asks or
# last said is kept as well, and a hook whose request can be answered from
# elsewhere stays until it is, then prints the answer.
agent_hook_ingest() {
    if [ $# -lt 3 ] || [ $# -gt 4 ] || [ "${4:-request}" != request ] ||
        ! hydra_valid_id "$1" || ! hydra_valid_id "$2" || ! hydra_valid_id "$3"; then
        echo "Usage: hydra adapter claude-hook <project-id> <head-id> <instance-id> [request]" >&2
        return 1
    fi
    _load_lib agent_reply
    AGENT_REQUEST_DIR=""
    if [ -z "${4:-}" ]; then _agent_hook_record "$1" "$2" "$3" ""; return $?; fi
    _ahi_input="$(mktemp "${TMPDIR:-/tmp}/hydra-hook.XXXXXX")" || return 1
    trap 'rm -f "$_ahi_input"' 0
    trap 'exit 0' HUP INT TERM
    cat > "$_ahi_input"
    # shellcheck disable=SC2094 # only read
    _agent_hook_record "$1" "$2" "$3" "$_ahi_input" < "$_ahi_input" >/dev/null || return 1
    rm -f "$_ahi_input"
    [ -n "$AGENT_REQUEST_DIR" ] || return 0
    # The hook's own shell stands between the agent and this process.
    _ahi_agent="$(ps -o ppid= -p "$PPID" 2>/dev/null | tr -d ' ')"
    agent_request_await "$_ahi_head_dir" "$3" "$_aha_now" "$_aha_key" "${_ahi_agent:-$PPID}"
}

# Usage: _agent_hook_record <project> <head> <instance> <input-file-or-empty>
_agent_hook_record() {
    _ahi_parsed="$(_agent_hook_parse)" || return 1
    _ahi_head_dir="$(state_v2_head_dir "$1" "$2")" || return 1
    state_v2_read_scalar "$_ahi_head_dir/current-instance"
    if [ "$STATE_V2_SCALAR" != "$3" ] || [ ! -d "$_ahi_head_dir/instances/$3" ]; then
        echo "Error: stale hook for non-current instance" >&2
        return 1
    fi
    _AGENT_HOOK_EVENT="" _AGENT_HOOK_PAYLOAD=""
    HYDRA_LOCK_RETRIES="${HYDRA_LOCK_RETRIES:-40}" acquire_lock "waiting_$3" "record agent wait" || return 1
    if _agent_hook_apply "$_ahi_head_dir/instances/$3" "$_ahi_parsed"; then _ahi_status=0; else _ahi_status=1; fi
    if [ "$_ahi_status" -eq 0 ] && [ -n "$4" ]; then
        case "$_aha_event" in
            Stop) agent_turn_record "$_ahi_head_dir/instances/$3" "$4" || : ;;
            # Claude Code shows a subagent's prompt only after its hooks ended,
            # so those are left to the terminal.
            PermissionRequest) [ -n "$_aha_agent" ] || agent_request_offer "$_ahi_head_dir/instances/$3" "$_aha_now" "$_aha_key" "$4" ;;
        esac
    fi
    release_lock "waiting_$3"
    case "$_ahi_status/$_aha_event" in
        0/Stop|0/SessionEnd|0/Interrupt) _load_lib agent_usage; agent_usage_record claude "$1" "$2" "$3" "$_aha_transcript" || : ;;
    esac
    [ "$_ahi_status" -eq 0 ] && [ -n "$_AGENT_HOOK_EVENT" ] || return "$_ahi_status"
    # Notification settings belong to the repository; the agent may have
    # changed to a directory outside it.
    state_v2_read_scalar "$_ahi_head_dir/worktree"
    cd "$STATE_V2_SCALAR" 2>/dev/null || :
    event_emit "$1" "$2" "$3" "$_AGENT_HOOK_EVENT" adapter claude "$_AGENT_HOOK_PAYLOAD" >/dev/null || :
}
