#!/bin/sh
# What an interactive agent says it is waiting for, in its own terminal output
# or through a plugin. The record is the one lib/agent_hooks.sh describes; that
# file covers Claude Code, this one the other agents:
#
#   codex, copilot, agy  OSC 7501 program status reports in the output
#   gemini               its window title, one of three fixed texts
#   custom profiles      OSC 7501, when their agent sends it
#   opencode             a plugin of the instance that reads its events
#
# tmux does not act on either sequence, so `tmux pipe-pane` hands Hydra a copy
# of the pane's output. Only reports are read from it and nothing is stored.
# Cursor and aider say nothing that tells a prompt from work. A screen that only
# looks like a question is never taken for one. HYDRA_NO_AGENT_HOOKS=1 turns all
# of it off.
#
# Both paths become lines of state<TAB>kind<TAB>id<TAB>detail, `-` for nothing:
#   blocked  waits for the user; kind is permission or question
#   working  goes on, so its wait and the last turn are over
#   done     finished its turn
#   idle     stopped by the user, or it dropped a question the user dismissed
#   clear    the wait <id> is over
# In the record their keys are status/<id>.

# Prints how the profile reports: output, plugin, or nothing.
# Usage: agent_status_source <profile> <terminal-mode>
agent_status_source() {
    [ "$2" = interactive ] && [ -z "${HYDRA_NO_AGENT_HOOKS:-}" ] || return 0
    if [ ! -f "$HYDRA_HOME/profiles/$1/executable" ]; then
        case "$1" in
            opencode)
                # This variable is the only way to add a plugin to one session.
                [ -n "${OPENCODE_CONFIG_CONTENT:-}" ] || printf 'plugin\n'
                return 0
                ;;
            codex|copilot|agy|gemini) ;;
            *) return 0 ;;
        esac
    fi
    printf 'output\n'
}

agent_status_plugin_file() {
    printf '%s/instances/%s/opencode-plugin.js\n' "$1" "$2"
}

# Prints the launch command with what the agent needs to report.
# Usage: agent_status_command <profile> <terminal-mode> <command> <head-dir> <instance>
agent_status_command() {
    case "$1:$(agent_status_source "$1" "$2")" in
        opencode:plugin)
            _asc_config="{\"plugin\":[\"file://$(json_escape "$(_agent_status_url_path "$(agent_status_plugin_file "$4" "$5")")")\"]}"
            printf 'env OPENCODE_CONFIG_CONTENT=%s %s\n' "$(profile_shell_quote "$_asc_config")" "$3"
            ;;
        agy:output)
            # It asks the terminal first, and tmux does not answer.
            if [ -z "${AGY_CLI_OSC7501:-}" ]; then printf 'env AGY_CLI_OSC7501=on %s\n' "$3"; else printf '%s\n' "$3"; fi
            ;;
        *) printf '%s\n' "$3" ;;
    esac
}

_agent_status_url_path() {
    printf '%s' "$1" | sed 's/%/%25/g; s/ /%20/g; s/#/%23/g; s/?/%3F/g'
}

# Prints the tmux command, without its target, that has Hydra read the pane.
# Usage: _agent_status_reader <profile> <project> <head> <instance>
_agent_status_reader() {
    # tmux expands formats and strftime in it.
    printf 'exec env HYDRA_HOME=%s HYDRA_STATE_V2_ROOT=%s %s adapter agent-output %s %s %s %s >/dev/null 2>&1' \
        "$(profile_shell_quote "$HYDRA_HOME")" "$(profile_shell_quote "$HYDRA_STATE_V2_ROOT")" \
        "$(profile_shell_quote "$HYDRA_BIN_PATH")" "$1" "$2" "$3" "$4" | sed 's/#/##/g; s/%/%%/g'
}

# Prints the launcher line that starts the reader before the agent does, so the
# first report is not missed.
# Usage: agent_status_launcher_line <profile> <terminal-mode> <project> <head> <instance>
agent_status_launcher_line() {
    [ "$(agent_status_source "$1" "$2")" = output ] || return 0
    # shellcheck disable=SC2016 # expanded by the launcher
    printf 'tmux pipe-pane -O -t "$TMUX_PANE" %s 2>/dev/null || :\n' \
        "$(profile_shell_quote "$(_agent_status_reader "$1" "$3" "$4" "$5")")"
}

# The same for an agent that is typed into a running shell.
# Usage: agent_status_attach <session> <profile> <terminal-mode> <project> <head> <instance>
agent_status_attach() {
    [ "$(agent_status_source "$2" "$3")" = output ] || return 0
    tmux pipe-pane -O -t "$(tmux_exact_target "$1:0.0")" "$(_agent_status_reader "$2" "$4" "$5" "$6")" 2>/dev/null || :
}

# Writes the OpenCode plugin of the instance. It runs beside the user's own
# plugins and keeps one Hydra process, which gets the lines on its stdin. Every
# failure is swallowed: a report must not disturb the agent.
# Usage: agent_status_write_plugin <project> <head> <head-dir> <instance>
agent_status_write_plugin() {
    _aswp_file="$(agent_status_plugin_file "$3" "$4")"
    _aswp_tmp="$(mktemp_adjacent "$_aswp_file")" || return 1
    if ! {
        printf '// Written by hydra spawn: tells Hydra what this head waits for.\n'
        printf 'import { spawn } from "node:child_process";\n'
        printf 'const hydra = "%s";\n' "$(json_escape "$HYDRA_BIN_PATH")"
        printf 'const args = ["adapter", "agent-status", "opencode", "%s", "%s", "%s"];\n' "$1" "$2" "$4"
        printf 'const roots = { HYDRA_HOME: "%s", HYDRA_STATE_V2_ROOT: "%s" };\n' \
            "$(json_escape "$HYDRA_HOME")" "$(json_escape "$HYDRA_STATE_V2_ROOT")"
        cat <<'PLUGIN'
export const HydraStatus = async () => {
  let child, turn = "", stopped = false;
  const subagents = new Set();
  const send = (state, kind, id, detail) => {
    try {
      if (!child) {
        child = spawn(hydra, args, { detached: true, stdio: ["pipe", "ignore", "ignore"], env: { ...process.env, ...roots } });
        child.on("error", () => {});
        child.stdin.on("error", () => {});
        child.unref();
      }
      const text = String(detail || "-").slice(0, 1000).replace(/[\u0000-\u001f\u007f-\u009f]+/g, " ");
      child.stdin.write([state, kind || "-", id || "-", text].join("\t") + "\n");
    } catch {}
  };
  const handle = ({ type, properties: p }) => {
    switch (type) {
      case "session.created":
        if (p.info?.parentID) subagents.add(p.info.id);
        break;
      case "permission.asked":
        send("blocked", "permission", p.id, `${p.permission}: ${p.metadata?.command || p.metadata?.filepath || (p.patterns || []).join(" ")}`);
        break;
      case "question.asked":
        send("blocked", "question", p.id, p.questions?.[0]?.question);
        break;
      case "permission.replied":
      case "question.replied":
      case "question.rejected":
        stopped = type === "question.rejected" || p.reply === "reject";
        send("clear", "-", p.requestID || p.permissionID);
        break;
      case "session.error":
        if (!subagents.has(p.sessionID)) stopped = p.error?.name === "MessageAbortedError";
        break;
      case "session.status":
        if (subagents.has(p.sessionID) || p.status?.type === "idle" || turn === "working") break;
        turn = "working"; stopped = false;
        send("working");
        break;
      case "session.idle":
        if (subagents.has(p.sessionID) || turn !== "working") break;
        turn = "idle";
        send(stopped ? "idle" : "done");
        break;
    }
  };
  return { event: async ({ event }) => { try { handle(event); } catch {} } };
};
PLUGIN
    } > "$_aswp_tmp"; then
        rm -f "$_aswp_tmp"
        return 1
    fi
    atomic_replace "$_aswp_file" "$_aswp_tmp"
}

# Reads a pane's output on stdin and prints a line for each change it reports.
# A report ends with ESC \ or, from agy and Gemini, with BEL. It is often the last
# thing written before a prompt, so the record must end right there: a report
# that waits for the next output would come after the answer.
# Usage: _agent_output_parse <profile>
_agent_output_parse() {
    # shellcheck disable=SC2016 # awk's own fields
    _aop_program='
        BEGIN {
            if (separator == "escape") RS = "\033"
            else if (separator == "bell") RS = "\007"
            digits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"
            for (i = 1; i <= 64; i++) value[substr(digits, i, 1)] = i - 1
        }
        function decode(text,    i, j, c, bits, held, byte, out) {
            gsub(/[^A-Za-z0-9+\/]/, "", text)
            text = substr(text, 1, 1024)
            for (i = 1; i <= length(text); i++) {
                held = held * 64 + value[substr(text, i, 1)]; bits += 6
                if (bits < 8) continue
                bits -= 8; j = 1
                for (c = 0; c < bits; c++) j *= 2
                byte = int(held / j); held -= byte * j
                out = out (byte < 32 || byte == 127 ? " " : sprintf("%c", byte))
            }
            return out
        }
        function report(state, kind, id, detail,    line) {
            # The end of a turn is one report, however often it is repeated, and
            # an agent that starts without a task waits for nothing.
            if (id != "-" && state != "blocked") state = "clear"
            else if (state == "idle" && last[id] != "working" && last[id] != "blocked") return
            else if (state == "done" && (last[id] == "done" || last[id] == "idle")) return
            line = state "\t" kind "\t" id "\t" detail
            if (line == sent[id]) return
            sent[id] = line; last[id] = state
            print line
            fflush()
        }
        function status(text,    n, i, part, at, name, state, kind, id, detail) {
            n = split(text, part, ":")
            for (i = 1; i <= n; i++) {
                at = index(part[i], "=")
                name = substr(part[i], 1, at - 1); part[i] = substr(part[i], at + 1)
                if (name == "state") state = part[i]
                else if (name == "kind") kind = part[i]
                else if (name == "id") id = part[i]
                else if (name == "msg") detail = decode(part[i])
            }
            gsub(/[^A-Za-z0-9_.\/-]/, "_", id); id = substr(id, 1, 80)
            if (id == "") id = "-"
            if (state == "blocked") {
                if (kind == "auth" && detail == "") detail = "Sign in"
                report(state, kind == "permission" ? kind : "question", id, detail == "" ? "-" : detail)
            } else if (state == "error") report("done", "-", id, "-")
            else if (state == "working" || state == "done" || state == "idle" || state == "clear") report(state, "-", id, "-")
        }
        # Gemini CLI writes one of these at every change of state. It says Ready
        # after a dismissed question as well as at the end of a turn.
        function title(text) {
            if (index(text, "\342\234\213  Action Required") == 1) report("blocked", "permission", "-", "-")
            else if (index(text, "\342\234\246  Working") == 1) report("working", "-", "-", "-")
            else if (index(text, "\342\227\207  Ready") == 1) report(last["-"] == "working" ? "done" : "idle", "-", "-", "-")
        }
        {
            text = $0
            if (separator == "bell") {
                # Everything drawn since the last report comes before this one.
                if (length(text) > 8192) text = substr(text, length(text) - 8191)
                if (!match(text, /\033[^\033]*$/)) next
                text = substr(text, RSTART + 1)
            }
            if (length(text) > 8192) next
            if (substr(text, 1, 6) == "]7501;") { sub(/[\007\r].*/, "", text); status(substr(text, 7)) }
            else if (titles && substr(text, 1, 3) == "]0;") { sub(/[\007\r].*/, "", text); title(substr(text, 4)) }
        }'
    _aop_titles=0 _aop_separator=escape
    case "$1" in
        agy) _aop_separator=bell ;;
        gemini) _aop_separator=bell _aop_titles=1 ;;
        codex|copilot) ;;
        # Either end is possible, and awk takes one separator.
        *) [ -z "$(_agent_output_splitter)" ] || _aop_separator=line ;;
    esac
    _aop_awk="awk"
    case "$(LC_ALL=C awk -W version 2>&1 </dev/null)" in
        # It fills a large buffer before it looks at a record, unless records
        # are lines and it is told to be interactive.
        mawk*) _aop_awk="awk -W interactive" _aop_separator=line ;;
    esac
    if [ "$_aop_separator" = line ]; then
        # shellcheck disable=SC2046 # a command and its option
        LC_ALL=C $(_agent_output_splitter) '\033\007' '\n\n' |
            LC_ALL=C $_aop_awk -v titles="$_aop_titles" -v separator=line "$_aop_program"
    else
        LC_ALL=C $_aop_awk -v titles="$_aop_titles" -v separator="$_aop_separator" "$_aop_program"
    fi
}

# Prints a tr that writes at once: GNU has a wrapper for it, BSD an option.
_agent_output_splitter() {
    if command -v stdbuf >/dev/null 2>&1; then printf 'stdbuf -o0 tr\n'
    elif tr -u a a </dev/null >/dev/null 2>&1; then printf 'tr -u\n'; fi
}

# One printable line of at most 160 bytes, without a character cut in half.
_agent_status_detail() {
    printf '%s\n' "$1" | LC_ALL=C sed "s/$(printf '\302')[$(printf '\200')-$(printf '\237')]/ /g" |
        LC_ALL=C tr '\001-\011\013-\037\177' ' ' | LC_ALL=C awk 'NR == 1 {
            gsub(/  +/, " "); sub(/^ /, ""); sub(/ $/, "")
            if (length($0) > 160) {
                $0 = substr($0, 1, 157)
                while (length($0) && substr($0, length($0)) >= "\200" && substr($0, length($0)) < "\300") $0 = substr($0, 1, length($0) - 1)
                if (substr($0, length($0)) >= "\300") $0 = substr($0, 1, length($0) - 1)
                $0 = $0 "..."
            }
            print ($0 == "" ? "-" : $0)
        }'
}

# Records one line. Sets _AGENT_HOOK_EVENT and _AGENT_HOOK_PAYLOAD when a wait
# or the end of a turn is news.
# Usage: _agent_status_apply <dir> <state> <kind> <id> <detail>
_agent_status_apply() {
    _asa_tab="$(printf '\t')"
    _asa_key="status/$4"
    _asa_line=""
    # The expressions are awk's, not the shell's.
    # shellcheck disable=SC2016
    _asa_drop='$3 == key || $2 == "turn"' _asa_only='$3 == key'
    case "$2" in
        blocked)
            case "$3" in permission|question) ;; *) return 1 ;; esac
            _asa_line="$(date +%s)$_asa_tab$3$_asa_tab$_asa_key$_asa_tab$(_agent_status_detail "$5")"
            _AGENT_HOOK_EVENT=lifecycle.waiting
            _AGENT_HOOK_PAYLOAD="{\"kind\":\"$3\",\"tool\":null}"
            ;;
        done|idle)
            _asa_line="$(date +%s)${_asa_tab}turn${_asa_tab}status/turn$_asa_tab-"
            [ "$2" = idle ] || { _AGENT_HOOK_EVENT=lifecycle.turn-ended; _AGENT_HOOK_PAYLOAD='{}'; }
            ;;
        working) ;;
        clear) [ "$4" = - ] || _asa_drop="$_asa_only" ;;
        *) return 1 ;;
    esac
    _agent_waiting_update "$1" "$_asa_drop" "$_asa_key" "" "$_asa_line"
}

# Reads lines on stdin until they end or the instance is no longer the head's
# current one with its agent running. The end of the lines is the end of the
# agent, so nothing waits after it.
# Usage: _agent_status_follow <profile> <project> <head> <instance>
_agent_status_follow() {
    _load_libs agent_hooks agent_usage
    _asf_head_dir="$(state_v2_head_dir "$2" "$3")" || return 1
    _asf_dir="$_asf_head_dir/instances/$4"
    _asf_tab="$(printf '\t')"
    # Nothing called below may take a line.
    exec 3<&0 </dev/null
    while IFS="$_asf_tab" read -r _asf_state _asf_kind _asf_id _asf_detail <&3; do
        _agent_status_current || return 1
        case "$_asf_id" in ''|*[!A-Za-z0-9_./-]*) continue ;; esac
        _AGENT_HOOK_EVENT="" _AGENT_HOOK_PAYLOAD=""
        HYDRA_LOCK_RETRIES="${HYDRA_LOCK_RETRIES:-40}" acquire_lock "waiting_$4" "record agent wait" || continue
        _agent_status_apply "$_asf_dir" "$_asf_state" "$_asf_kind" "$_asf_id" "$_asf_detail" || _AGENT_HOOK_EVENT=""
        release_lock "waiting_$4"
        case "$_asf_state" in done|idle) agent_usage_record "$1" "$2" "$3" "$4" || : ;; esac
        [ -n "$_AGENT_HOOK_EVENT" ] || continue
        # Notification settings belong to the repository.
        state_v2_read_scalar "$_asf_head_dir/worktree"
        (
            cd "$STATE_V2_SCALAR" 2>/dev/null || :
            event_emit "$2" "$3" "$4" "$_AGENT_HOOK_EVENT" adapter "$1" "$_AGENT_HOOK_PAYLOAD" >/dev/null
        ) || :
    done
    [ -d "$_asf_dir" ] || return 0
    acquire_lock "waiting_$4" "record agent wait" || return 1
    rm -f "$_asf_dir/waiting"
    release_lock "waiting_$4"
}

_agent_status_current() {
    state_v2_read_scalar "$_asf_head_dir/current-instance"
    [ "$_asf_dir" = "$_asf_head_dir/instances/$STATE_V2_SCALAR" ] && [ -d "$_asf_dir" ] && [ ! -f "$_asf_dir/agent-exit" ]
}

# hydra adapter agent-output <profile> <project> <head> <instance>, a pane's
# output on stdin; agent-status takes the lines themselves. Run by tmux and the
# plugin above, never by hand.
agent_status_ingest() {
    _asi_from="$1"
    shift
    if [ $# -ne 4 ] || ! profile_validate_name "$1" || ! hydra_valid_id "$2" || ! hydra_valid_id "$3" || ! hydra_valid_id "$4"; then
        echo "Usage: hydra adapter $_asi_from <profile> <project-id> <head-id> <instance-id>" >&2
        return 1
    fi
    if [ "$_asi_from" = agent-output ]; then
        _agent_output_parse "$1" | _agent_status_follow "$@"
    else
        _agent_status_follow "$@"
    fi
}
