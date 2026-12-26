#!/bin/sh
# Answers to an interactive agent that waits, without opening its terminal.
#
# Claude Code shows its own prompt while a PermissionRequest hook still runs and
# takes whichever answers first. So the hook that records a wait stays, and
# `hydra reply` hands it the answer: that answer belongs to one request and can
# reach no other prompt. Only a finished turn is answered by typing, into a
# prompt that is seen to be empty.
#
# instances/<instance>/requests/<since>-<input sum>/ holds one open request:
#   text       what the agent asks, for people to read
#   input      the tool's input, as JSON
#   questions  one line for each question: 1 when several options may be chosen,
#              the question and its options, all still escaped as in JSON
#   listener   the process ID of the hook that waits; written last
#   answer     what `hydra reply` hands over; the hook renames it to the
#              directory's name with `.taken` before it passes it on, and with
#              `.passed` after
# requests/turn/text is what the agent said at the end of its turn, and
# requests/turn/typed is there until the agent confirms a text typed into it.

# Bytes of a tool's input that can be shown and answered here.
AGENT_REQUEST_LIMIT=131072
AGENT_REPLY_LIMIT=32768

# Usage: agent_request_dir <instance-dir> <since> <key>
agent_request_dir() {
    printf '%s/requests/%s-%s\n' "$1" "$2" "${3##*/}"
}

# Reads one hook's JSON on stdin into <dir>: text, input and questions for a
# tool's request, text alone for a finished turn. Prints the permission mode and
# the tool. Fails when the input is too long to show.
# Escapes other than a line break or tab stay visible, and characters that
# would hide or reorder text become `?`: people approve what they read here.
_agent_request_parse() {
    LC_ALL=C awk -v dir="$1" -v limit="$AGENT_REQUEST_LIMIT" '
        BEGIN { RS = "\""; depth = 0; quoted = 0 }
        function raw_add(text) {
            if (key[1] != "tool_input") return
            if (length(raw) + length(text) > limit) { big = 1; return }
            raw = raw text
        }
        function decode(text,    out, at, c) {
            out = ""
            while ((at = index(text, "\\")) > 0) {
                c = substr(text, at + 1, 1)
                out = out substr(text, 1, at - 1)
                if (c == "n") out = out "\n"
                else if (c == "t") out = out "\t"
                else if (c == "\"" || c == "\\" || c == "/") out = out c
                else out = out "\\" c
                text = substr(text, at + 2)
            }
            return out text
        }
        function indent(text) { gsub(/\n/, "\n  ", text); return text }
        function member(    value) {
            if (key[1] != "tool_input" || !valued[2] || tool() == "AskUserQuestion") return
            value = substr(raw, start)
            if (substr(value, 1, 1) == "\"") value = decode(substr(value, 2, length(value) - 2))
            shown = shown key[2] ":" (index(value, "\n") ? "\n  " : " ") indent(value) "\n"
        }
        function tool() { return top["tool_name"] }
        function question_done(    i) {
            line = multi + 0 "\t" question
            shown = shown (asked++ ? "\n" : "") indent(decode(question)) (multi ? " (choose any)" : "") "\n"
            for (i = 1; i <= options; i++) {
                line = line "\t" label[i]
                shown = shown "  " i ". " indent(decode(label[i])) (about[i] == "" ? "" : ": " indent(decode(about[i]))) "\n"
            }
            print line > (dir "/questions")
            multi = 0; question = ""; options = 0
        }
        function string_done() {
            raw_add("\"" text "\"")
            if (object[depth] && !valued[depth]) { key[depth] = text; return }
            if (depth == 1) top[key[1]] = text
            if (key[1] != "tool_input" || key[2] != "questions") return
            if (depth == 4 && key[4] == "question") question = text
            else if (depth == 6 && key[4] == "options" && key[6] == "label") label[options + 1] = text
            else if (depth == 6 && key[4] == "options" && key[6] == "description") about[options + 1] = text
        }
        function opened(c) {
            raw_add(c)
            depth++; object[depth] = c == "{"; valued[depth] = 0; key[depth] = ""
            if (depth == 6) { label[options + 1] = ""; about[options + 1] = "" }
        }
        function closed(c) {
            if (c == "}" && key[1] == "tool_input") {
                if (depth == 2) member()
                else if (key[2] == "questions" && depth == 4) question_done()
                else if (key[2] == "questions" && depth == 6 && key[4] == "options") options++
            }
            depth--
            if (depth > 0) raw_add(c)
        }
        function punctuation(chunk,    i, c) {
            for (i = 1; i <= length(chunk); i++) {
                c = substr(chunk, i, 1)
                if (c == "{" || c == "[") opened(c)
                else if (c == "}" || c == "]") closed(c)
                else if (c == ":") {
                    valued[depth] = 1
                    if (depth > 1) raw_add(c)
                    if (depth == 2) start = length(raw) + 1
                } else if (c == ",") {
                    if (depth == 2) member()
                    valued[depth] = 0
                    if (depth == 1) key[1] = ""
                    raw_add(c)
                } else if (c !~ /[ \t\r\n]/) {
                    raw_add(c)
                    if (c == "t" && depth == 4 && key[4] == "multiSelect") multi = 1
                }
            }
        }
        quoted {
            if (length(text) <= limit) text = text $0
            slashes = match($0, /\\+$/) ? RLENGTH : 0
            if (slashes % 2) { text = text "\""; next }
            quoted = 0; string_done(); next
        }
        { punctuation($0); quoted = 1; text = "" }
        END {
            if (big) exit 1
            if (top["hook_event_name"] == "Stop") shown = decode(top["last_assistant_message"])
            else print raw > (dir "/input")
            sub(/\n+$/, "", shown); if (shown != "") print shown > (dir "/shown"); else printf "" > (dir "/shown")
            print top["permission_mode"] "\t" tool()
        }' || return 1
    _agent_text_plain < "$1/shown" > "$1/text" && rm -f "$1/shown"
}

# Control characters other than line breaks and tabs, C1 controls, and the
# marks that change the direction of text, each as `?`.
_agent_text_plain() {
    LC_ALL=C tr '\001-\010\013-\037\177' '[?*]' | LC_ALL=C sed \
        -e "s/$(printf '\302')[$(printf '\200')-$(printf '\237')]/?/g" \
        -e "s/$(printf '\342\200')[$(printf '\213')-$(printf '\217')$(printf '\252')-$(printf '\256')]/?/g" \
        -e "s/$(printf '\342\201')[$(printf '\246')-$(printf '\251')]/?/g"
}

# Records what the agent said at the end of its turn.
# Usage: agent_turn_record <instance-dir> <hook-json-file>
agent_turn_record() {
    rm -rf "$1/requests/turn"
    hydra_private_mkdir "$1/requests/turn" && _agent_request_parse "$1/requests/turn" < "$2" >/dev/null
}

# Offers one recorded wait for an answer. Not offered, so left to the terminal:
# a request too long to show, and one in a mode that never shows a prompt.
# Sets AGENT_REQUEST_DIR, empty when the wait is not offered.
# Usage: agent_request_offer <instance-dir> <since> <key> <hook-json-file>
agent_request_offer() {
    AGENT_REQUEST_DIR="$(agent_request_dir "$1" "$2" "$3")"
    if ! hydra_private_mkdir "$1/requests" || ! mkdir -m 700 "$AGENT_REQUEST_DIR" 2>/dev/null; then
        AGENT_REQUEST_DIR=""
        return 0
    fi
    _aro_mode="$(_agent_request_parse "$AGENT_REQUEST_DIR" < "$4")" || _aro_mode=dontAsk
    case "$_aro_mode" in
        dontAsk*) ;;
        *) lock_load_self_pid || _LOCK_SELF_PID="$$"
            state_v2_write_scalar "$AGENT_REQUEST_DIR/listener" "$_LOCK_SELF_PID" && return 0 ;;
    esac
    rm -rf "$AGENT_REQUEST_DIR"
    AGENT_REQUEST_DIR=""
}

# Waits for the answer to an offered request and prints it. Ends without one
# when the wait left the record (it was answered in the terminal, and the tool
# has finished) or the agent is gone.
# Usage: agent_request_await <head-dir> <instance> <since> <key> <agent-pid>
agent_request_await() {
    _arw_dir="$1/instances/$2"
    trap 'rm -rf "$AGENT_REQUEST_DIR"; exit 0' HUP INT TERM
    while :; do
        if [ -f "$AGENT_REQUEST_DIR/answer" ] && mv "$AGENT_REQUEST_DIR/answer" "$AGENT_REQUEST_DIR.taken" 2>/dev/null; then
            # The rename tells the reply that Claude Code has it, not before.
            ! cat "$AGENT_REQUEST_DIR.taken" || mv "$AGENT_REQUEST_DIR.taken" "$AGENT_REQUEST_DIR.passed" || :
            rm -rf "$AGENT_REQUEST_DIR"
            agent_wait_drop "$_arw_dir" "$2" "$3" "$4"
            return 0
        fi
        state_v2_read_scalar "$1/current-instance"
        if [ "$STATE_V2_SCALAR" != "$2" ] || [ -f "$_arw_dir/agent-exit" ] || ! kill -0 "$5" 2>/dev/null ||
            ! agent_wait_open "$_arw_dir" "$3" "$4"; then break; fi
        sleep 0.3 2>/dev/null || sleep 1
    done
    rm -rf "$AGENT_REQUEST_DIR"
}

# True while the record holds this wait; sets AGENT_WAIT_KIND and _DETAIL.
# Usage: agent_wait_open <instance-dir> <since> <key>
agent_wait_open() {
    AGENT_WAIT_KIND=""
    [ -f "$1/waiting" ] || return 1
    _awo_tab="$(printf '\t')"
    while IFS="$_awo_tab" read -r _awo_since AGENT_WAIT_KIND _awo_key AGENT_WAIT_DETAIL; do
        [ "$_awo_since" != "$2" ] || [ "$_awo_key" != "$3" ] || return 0
    done < "$1/waiting"
    AGENT_WAIT_KIND=""
    return 1
}

# An answered request waits no longer, although its tool may still run.
# Usage: agent_wait_drop <instance-dir> <instance> <since> <key>
agent_wait_drop() {
    HYDRA_LOCK_RETRIES="${HYDRA_LOCK_RETRIES:-40}" acquire_lock "waiting_$2" "record agent answer" || return 1
    # The expression is awk's, not the shell's.
    # shellcheck disable=SC2016
    _agent_waiting_update "$1" '$1 == prefix && $3 == key' "$4" "$3" || :
    release_lock "waiting_$2"
}

# ---- hydra reply -----------------------------------------------------------

# Sets why a reply was refused, and fails.
# Usage: _agent_reply_refuse <code> <message> [next step]
# shellcheck disable=SC2034 # read by the commands that reply
_agent_reply_refuse() {
    AGENT_REPLY_CODE="$1" AGENT_REPLY_MESSAGE="$2" AGENT_REPLY_NEXT="${3:-run hydra reply $AGENT_REPLY_BRANCH to see what waits now}"
    return 1
}

# Loads the wait to answer: the one an ID names, else what the head waits for
# now. Sets AGENT_REPLY_ID, _KIND, _SINCE, _KEY, _DETAIL, _MODE (how it can be answered,
# see lifecycle_waiting_reply) and _DIR (its request, when it has one).
# Usage: agent_reply_load <branch> <id-or-empty>
# shellcheck disable=SC2034 # read by the commands that reply
agent_reply_load() {
    AGENT_REPLY_CODE="" AGENT_REPLY_MESSAGE="" AGENT_REPLY_NEXT="" AGENT_REPLY_BRANCH="$1"
    lifecycle_load_head "$1" 2>/dev/null || { _agent_reply_refuse unknown_head "no head named '$1'" "run hydra list"; return 1; }
    _lifecycle_load_liveness
    lifecycle_load_waiting "$LIFECYCLE_LIVENESS"
    AGENT_REPLY_KIND="$LIFECYCLE_WAITING_KIND" AGENT_REPLY_SINCE="$LIFECYCLE_WAITING_SINCE" AGENT_REPLY_KEY="$LIFECYCLE_WAITING_KEY"
    AGENT_REPLY_DETAIL="$LIFECYCLE_WAITING_DETAIL"
    if [ -n "$2" ]; then
        case "$2" in *:*:*) ;; *) _agent_reply_refuse invalid_input "'$2' is not a wait ID"; return 1 ;; esac
        [ "${2%%:*}" = "$LIFECYCLE_INSTANCE_ID" ] || {
            _agent_reply_refuse stale_instance "the agent was restarted since that question"; return 1; }
        AGENT_REPLY_KEY="${2#*:}"
        AGENT_REPLY_SINCE="${AGENT_REPLY_KEY%%:*}" AGENT_REPLY_KEY="${AGENT_REPLY_KEY#*:}"
        if [ "$LIFECYCLE_LIVENESS" = live ] && [ ! -f "$LIFECYCLE_INSTANCE_DIR/agent-exit" ] &&
            agent_wait_open "$LIFECYCLE_INSTANCE_DIR" "$AGENT_REPLY_SINCE" "$AGENT_REPLY_KEY"; then
            AGENT_REPLY_KIND="$AGENT_WAIT_KIND" AGENT_REPLY_DETAIL="${AGENT_WAIT_DETAIL#-}"
        else AGENT_REPLY_KIND=""; fi
    fi
    [ -n "$AGENT_REPLY_KIND" ] || { _agent_reply_refuse wait_ended "'$1' does not wait for that any more"; return 1; }
    AGENT_REPLY_ID="$LIFECYCLE_INSTANCE_ID:$AGENT_REPLY_SINCE:$AGENT_REPLY_KEY"
    AGENT_REPLY_DIR="$(agent_request_dir "$LIFECYCLE_INSTANCE_DIR" "$AGENT_REPLY_SINCE" "$AGENT_REPLY_KEY")"
    [ "$AGENT_REPLY_KIND" != turn ] || AGENT_REPLY_DIR="$LIFECYCLE_INSTANCE_DIR/requests/turn"
    lifecycle_waiting_reply "$AGENT_REPLY_KIND" "$AGENT_REPLY_SINCE" "$AGENT_REPLY_KEY"
    AGENT_REPLY_MODE="$LIFECYCLE_WAITING_REPLY"
}

# Usage: _agent_reply_expect <branch> <mode>...
_agent_reply_expect() {
    _are_branch="$1"
    shift
    for _are_mode in "$@"; do [ "$_are_mode" != "$AGENT_REPLY_MODE" ] || return 0; done
    case "$AGENT_REPLY_MODE" in
        terminal) _agent_reply_refuse terminal_only "this can only be answered in the terminal of '$_are_branch'" "run hydra switch $_are_branch" ;;
        decision) _agent_reply_refuse wait_mismatch "'$_are_branch' asks for permission: answer with --allow or --deny" ;;
        answers) _agent_reply_refuse wait_mismatch "'$_are_branch' has a question: answer with --answer" ;;
        *) _agent_reply_refuse wait_mismatch "'$_are_branch' finished its turn: write to it with -- TEXT or --stdin" ;;
    esac
}

# Hands a decision to the hook that waits, and waits until it was taken.
# Usage: _agent_reply_hand_over <decision-json>
_agent_reply_hand_over() {
    HYDRA_LOCK_RETRIES="${HYDRA_LOCK_RETRIES:-40}" acquire_lock "waiting_$LIFECYCLE_INSTANCE_ID" "answer an agent" || {
        _agent_reply_refuse not_delivered "the agent's record is busy; nothing was sent" "try again"; return 1; }
    _arh_answer="$AGENT_REPLY_DIR/answer" _arh_status=1
    if ! agent_wait_open "$LIFECYCLE_INSTANCE_DIR" "$AGENT_REPLY_SINCE" "$AGENT_REPLY_KEY"; then
        _agent_reply_refuse wait_ended "the question was answered meanwhile; nothing was sent"
    elif [ -e "$_arh_answer" ] || [ -e "$AGENT_REPLY_DIR.taken" ]; then
        _agent_reply_refuse wait_ended "another reply is on its way; nothing was sent"
    elif _arh_tmp="$(mktemp_adjacent "$_arh_answer")" &&
        printf '{"hookSpecificOutput":{"hookEventName":"PermissionRequest","decision":%s}}\n' "$1" > "$_arh_tmp" &&
        atomic_replace "$_arh_answer" "$_arh_tmp"; then
        _arh_status=0
    else
        _agent_reply_refuse not_delivered "the reply could not be written; nothing was sent" "try again"
    fi
    release_lock "waiting_$LIFECYCLE_INSTANCE_ID"
    [ "$_arh_status" -eq 0 ] || return 1
    _arh_i=0
    while [ "$_arh_i" -lt 50 ] && [ ! -e "$AGENT_REPLY_DIR.passed" ] && { [ -e "$_arh_answer" ] || [ -e "$AGENT_REPLY_DIR.taken" ]; }; do
        _arh_i=$((_arh_i + 1)); sleep 0.1 2>/dev/null || sleep 1
    done
    # Taking it back and the hook's taking it are both a rename: one wins.
    if mv "$_arh_answer" "$AGENT_REPLY_DIR.withdrawn" 2>/dev/null; then
        rm -f "$AGENT_REPLY_DIR.withdrawn"
        _agent_reply_refuse not_delivered "the agent did not take the reply; nothing was sent" "answer in its terminal"
        return 1
    fi
    if [ -e "$AGENT_REPLY_DIR.passed" ]; then rm -f "$AGENT_REPLY_DIR.passed"; return 0; fi
    if [ -e "$AGENT_REPLY_DIR.taken" ]; then
        rm -f "$AGENT_REPLY_DIR.taken"
        _agent_reply_refuse unconfirmed "the reply was handed over, but not confirmed" "look at its terminal: hydra switch $AGENT_REPLY_BRANCH"
        return 1
    fi
    _agent_reply_refuse wait_ended "the question was answered meanwhile; nothing was sent"
}

# Allows or refuses a permission. A refusal without a text stops the agent, as
# No does in its terminal; with one it goes on and is told why.
# Usage: agent_reply_decide <branch> <allow|deny> [text]
agent_reply_decide() {
    _agent_reply_expect "$1" decision || return 1
    if [ "$2" = allow ]; then
        # A plan is approved only with its input handed back.
        _ard_input=""
        case "$AGENT_REPLY_KEY" in */ExitPlanMode/*) _ard_input=",\"updatedInput\":$(cat "$AGENT_REPLY_DIR/input")" ;; esac
        _agent_reply_hand_over "{\"behavior\":\"allow\"$_ard_input}"
    elif [ -n "${3:-}" ]; then _agent_reply_hand_over "{\"behavior\":\"deny\",\"message\":\"$(json_escape "$3")\"}"
    else _agent_reply_hand_over '{"behavior":"deny","message":"The user refused this.","interrupt":true}'; fi
}

# One answer as Claude Code records it, escaped for JSON: an option's number
# stands for its label, and several numbers for several labels where the
# question allows that. Anything else is the user's own words.
# Usage: _agent_reply_answer <questions-line> <answer>
_agent_reply_answer() {
    printf '%s\n' "$1" | ANSWER="$2" LC_ALL=C awk -F '\t' '
        {
            count = 1; part[1] = ENVIRON["ANSWER"]
            if ($1 == 1) count = split(ENVIRON["ANSWER"], part, ",")
            for (i = 1; i <= count; i++) {
                gsub(/^ +| +$/, "", part[i])
                if (part[i] !~ /^[0-9]+$/ || length(part[i]) > 2 || part[i] < 1 || part[i] + 2 > NF) exit 1
                out = out (i > 1 ? ", " : "") $(part[i] + 2)
            }
            if (!count) exit 1
            print out
        }' || printf '%s\n' "$(json_escape "$2")"
}

# Answers every question of a request, in order.
# Usage: agent_reply_answers <branch> <answer>...
agent_reply_answers() {
    _agent_reply_expect "$1" answers || return 1
    shift
    _ara_count="$(wc -l < "$AGENT_REPLY_DIR/questions" 2>/dev/null | tr -d ' ')"
    [ "${_ara_count:-0}" -eq "$#" ] || {
        _agent_reply_refuse wait_mismatch "the agent asks ${_ara_count:-0} question(s) and got $# answer(s)"; return 1; }
    _ara_answers="" _ara_tab="$(printf '\t')"
    while IFS= read -r _ara_line; do
        [ -n "$1" ] || { _agent_reply_refuse invalid_input "an answer is empty"; return 1; }
        _ara_question="${_ara_line#*"$_ara_tab"}"
        _ara_answers="$_ara_answers${_ara_answers:+,}\"${_ara_question%%"$_ara_tab"*}\":\"$(_agent_reply_answer "$_ara_line" "$1")\""
        shift
    done < "$AGENT_REPLY_DIR/questions"
    _ara_input="$(cat "$AGENT_REPLY_DIR/input")"
    _agent_reply_hand_over "{\"behavior\":\"allow\",\"updatedInput\":${_ara_input%\}},\"answers\":{$_ara_answers}}}"
}

# True when Claude Code's prompt is on screen and empty: the last line that
# starts with its mark stands under a rule and holds nothing, or only the dimmed
# suggestion Claude Code shows in an empty prompt, and so do the lines below it
# up to the next rule. A draft, a menu or another program is none of these.
# Usage: _agent_prompt_empty <pane>
_agent_prompt_empty() {
    tmux -u capture-pane -e -p -t "$1" 2>/dev/null | LC_ALL=C awk '
        function plain(text) { gsub(/\033\[[0-9;:]*m/, "", text); return text }
        {
            bare = plain($0)
            if (index(bare, "\342\235\257") == 1) {
                empty = 0
                rest = substr($0, index($0, "\342\235\257") + 3)
                sub(/^(\033\[[0-9;:]*m)*(\302\240| )/, "", rest)
                if (index(above, "\342\224\200") == 1)
                    empty = plain(rest) ~ /^ *$/ || rest ~ /^(\033\[0?m)?\033\[(0;)?2m/ ||
                        rest ~ /^(\033\[0?m)?\033\[(0;)?7m([^\033]|[\300-\377][\200-\277]+)(\033\[0?m)?\033\[(0;)?2m/
                inside = 1
            } else if (index(bare, "\342\224\200") == 1) inside = 0
            else if (inside && bare ~ /[^ ]/) empty = 0
            above = bare
        }
        END { exit !empty }'
}

# Writes to an agent whose turn is over: the whole text as one paste, submitted
# once. The wait ends when Claude Code reports the prompt.
# Usage: agent_reply_text <branch> <file>
agent_reply_text() {
    _agent_reply_expect "$1" prompt || return 1
    _art_session="$(sed -n '1p' "$LIFECYCLE_HEAD_DIR/session")"
    _art_pane="$(tmux_exact_target "$_art_session:0.0")"
    HYDRA_LOCK_RETRIES="${HYDRA_LOCK_RETRIES:-40}" acquire_lock "waiting_$LIFECYCLE_INSTANCE_ID" "write to an agent" || {
        _agent_reply_refuse not_delivered "the agent's record is busy; nothing was sent" "try again"; return 1; }
    _art_buffer="hydra-reply-$$" _art_status=1
    # The hook that reports the prompt removes this mark. The record alone would
    # not do: a turn that ends within the same second looks like the last one.
    _art_mark="$LIFECYCLE_INSTANCE_DIR/requests/turn/typed"
    if ! agent_wait_open "$LIFECYCLE_INSTANCE_DIR" "$AGENT_REPLY_SINCE" "$AGENT_REPLY_KEY"; then
        _agent_reply_refuse wait_ended "the agent works again; nothing was sent"
    elif ! _agent_prompt_empty "$_art_pane"; then
        _agent_reply_refuse terminal_only "the agent's prompt is not empty, or shows something else; nothing was sent" "run hydra switch $1"
    elif ! hydra_private_mkdir "${_art_mark%/*}" || ! : > "$_art_mark" || ! tmux load-buffer -b "$_art_buffer" "$2" 2>/dev/null; then
        _agent_reply_refuse not_delivered "tmux did not take the text; nothing was sent" "try again"
    else
        # Keys go to a scrolled-back pane's own mode, not to the agent.
        [ "$(tmux display-message -p -t "$_art_pane" '#{pane_in_mode}' 2>/dev/null)" = 0 ] ||
            tmux send-keys -t "$_art_pane" -X cancel 2>/dev/null || :
        if tmux paste-buffer -p -r -d -b "$_art_buffer" -t "$_art_pane" 2>/dev/null; then
            # From here on the text may be in the prompt.
            _art_status=0
            tmux send-keys -t "$_art_pane" Enter 2>/dev/null || :
        else
            tmux delete-buffer -b "$_art_buffer" 2>/dev/null || :
            _agent_reply_refuse not_delivered "tmux did not write the text; nothing was sent" "try again"
        fi
    fi
    release_lock "waiting_$LIFECYCLE_INSTANCE_ID"
    [ "$_art_status" -eq 0 ] || return 1
    _art_i=0
    while [ "$_art_i" -lt 50 ]; do
        [ -e "$_art_mark" ] || return 0
        _art_i=$((_art_i + 1)); sleep 0.1 2>/dev/null || sleep 1
    done
    _agent_reply_refuse unconfirmed "the text was typed, but the agent did not confirm it" "look at its terminal before you send it again: hydra switch $1"
}

# Refuses a text that is empty, too long, or would do more than say something:
# control characters could end the paste, and Claude Code runs / and ! lines.
# Usage: agent_reply_check_text <file>
agent_reply_check_text() {
    _act_size="$(wc -c < "$1" | tr -d ' ')"
    if [ "$_act_size" -gt "$AGENT_REPLY_LIMIT" ]; then
        _agent_reply_refuse invalid_input "the text is longer than $AGENT_REPLY_LIMIT bytes" "shorten it"
    elif [ "$(LC_ALL=C tr -d '\000-\010\013-\037\177' < "$1" | wc -c | tr -d ' ')" -ne "$_act_size" ]; then
        _agent_reply_refuse invalid_input "the text holds control characters" "remove everything but line breaks and tabs"
    elif ! LC_ALL=C grep -q '[^[:space:]]' "$1"; then
        _agent_reply_refuse invalid_input "the text is empty" "write something"
    fi
}

# The first character that is not white space decides.
_agent_reply_plain_prompt() {
    case "$(LC_ALL=C tr -d '[:space:]' < "$1" | cut -c1)" in
        /|!) _agent_reply_refuse invalid_input "Claude Code would run a text that starts with / or ! as a command" "start with a word, or type it in the terminal" ;;
    esac
}

# For other commands: writes a file's text to an agent whose turn is over.
# Fails with AGENT_REPLY_CODE and AGENT_REPLY_MESSAGE set.
# Usage: agent_reply_turn <branch> <file> [id]
agent_reply_turn() {
    agent_reply_check_text "$2" && _agent_reply_plain_prompt "$2" && agent_reply_load "$1" "${3:-}" && agent_reply_text "$1" "$2"
}
