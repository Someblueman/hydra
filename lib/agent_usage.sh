#!/bin/sh
# What agents used: tokens per session, and the limits of the account.
#
# Claude Code and Codex write down each answer's tokens themselves, in the
# session files they keep for resuming. When a turn ends Hydra has hydra-core
# add up those that belong to the head (src/hydra_usage.c) and keeps only the
# sums, never anything of the conversation:
#   projects/<project>/usage/<instance>.<session>  D rows, one per hour
#   limits/<agent>                                 L rows, one per window
# Codex writes the limits in the same files. Claude Code tells them only to its
# status line, so a head's Claude Code gets one that keeps them and then runs
# the status line that is set in the user's own settings, if any.
# Without hydra-core nothing is recorded, and what is not recorded is unknown.

agent_usage_core() {
    _auc_core="$(hydra_core_path 2>/dev/null)" && [ -x "$_auc_core" ] || return 1
    printf '%s\n' "$_auc_core"
}

# Replaces <file> with stdin, unless that is empty. The directory is private.
_agent_usage_keep() {
    _auk_text="$(cat)"
    [ -n "$_auk_text" ] || return 0
    [ ! -L "${1%/*}" ] && [ ! -L "$1" ] && hydra_private_mkdir "${1%/*}" || return 1
    _auk_tmp="$(mktemp_adjacent "$1")" || return 1
    if printf '%s\n' "$_auk_text" > "$_auk_tmp" && atomic_replace "$1" "$_auk_tmp"; then return 0; fi
    rm -f "$_auk_tmp"
    return 1
}

# Lists the session files of an instance, one per line.
# Usage: _agent_usage_files <profile> <instance-dir> <transcript-or-empty>
_agent_usage_files() {
    if [ "$1" = codex ]; then
        find "${CODEX_HOME:-$HOME/.codex}/sessions" -type f -name 'rollout-*.jsonl' -newer "$2/started-at" -print 2>/dev/null
        return 0
    fi
    case "$3" in /*.jsonl) ;; *) return 0 ;; esac
    [ -f "$3" ] || return 0
    printf '%s\n' "$3"
    # Subagents write files of their own.
    [ ! -d "${3%.jsonl}/subagents" ] || find "${3%.jsonl}/subagents" -type f -name '*.jsonl' -print 2>/dev/null
}

# Adds up what an instance's agent has used so far. Counting from the start
# each time makes a repeated or missed report harmless.
# Usage: agent_usage_record <profile> <project> <head> <instance> [transcript]
agent_usage_record() {
    case "$1" in claude|codex) ;; *) return 0 ;; esac
    hydra_valid_id "$2" && hydra_valid_id "$3" && hydra_valid_id "$4" || return 1
    _aur_core="$(agent_usage_core)" || return 0
    _aur_head_dir="$(state_v2_head_dir "$2" "$3")" || return 1
    _aur_dir="$_aur_head_dir/instances/$4"
    state_v2_read_scalar "$_aur_dir/started-at" || return 0
    _aur_since="$STATE_V2_SCALAR"
    state_v2_read_scalar "$_aur_head_dir/worktree" || return 0
    # The agents write down the physical path.
    _aur_worktree="$(CDPATH='' cd -- "$STATE_V2_SCALAR" 2>/dev/null && pwd -P)" || _aur_worktree="$STATE_V2_SCALAR"
    _aur_profile="$1" _aur_session=codex
    if [ "$1" = claude ]; then _aur_session="${5##*/}"; _aur_session="${_aur_session%.jsonl}"; fi
    case "$_aur_session" in ''|*[!A-Za-z0-9_-]*) return 0 ;; esac
    _aur_rows="$(_agent_usage_files "$1" "$_aur_dir" "${5:-}" | (
        set --
        while IFS= read -r _aur_file; do set -- "$@" "$_aur_file"; done
        [ $# -gt 0 ] || exit 0
        "$_aur_core" agent-usage "$_aur_profile" "$_aur_since" "$_aur_worktree" "$@" 2>/dev/null
    ))" || return 1
    printf '%s\n' "$_aur_rows" | sed -n '/^D/p' |
        _agent_usage_keep "$(state_v2_project_dir "$2")/usage/$4.$_aur_session" || return 1
    # Not over newer ones: this agent may not have been the last to answer.
    printf '%s\n' "$_aur_rows" | sed -n '/^L/p' | {
        cat
        if [ -f "$HYDRA_HOME/limits/$1" ]; then cat "$HYDRA_HOME/limits/$1"; fi
    } | "$_aur_core" agent-limits merge | _agent_usage_keep "$HYDRA_HOME/limits/$1"
}

# Prints K rows of the statistics feed for the sessions whose H rows are on
# stdin: a session's tokens in all ("-") and per 24 hours before <now>.
# Usage: agent_usage_rows <now-epoch>
agent_usage_rows() {
    _aurw_project="$(hydra_get_project_id 2>/dev/null)" || return 0
    _aurw_dir="$(state_v2_project_dir "$_aurw_project" 2>/dev/null)/usage"
    if [ ! -d "$_aurw_dir" ] || [ -L "$_aurw_dir" ]; then return 0; fi
    # find does not follow links, so only regular files are read.
    _aurw_files="$(find "$_aurw_dir" -type f -name 'instance_*' ! -size +2048 -print 2>/dev/null)"
    # The paths follow the rows on stdin: a long list does not fit an argument or
    # an environment string.
    { cat; printf '%s\n' "$_aurw_files"; } | LC_ALL=C awk -v now="$1" '
        BEGIN { FS = "\t" }
        function count(value) { return value ~ /^[0-9]+$/ && length(value) <= 14 }
        /^\// { file[++n] = $0; next }
        $1 == "H" { listed[$3] = 1 }
        END {
            for (i = 1; i <= n; i++) {
                id = file[i]; sub(/.*\//, "", id); sub(/\..*/, "", id)
                if (!(id in listed)) continue
                while ((getline row < file[i]) > 0) {
                    if (split(row, f, "\t") != 5 || f[1] != "D" || !count(f[2]) || !count(f[3]) || !count(f[4]) || !count(f[5])) continue
                    if (f[4] + 0 > f[3] + 0) continue
                    if (!(id in total_in)) order[++ids] = id
                    total_in[id] += f[3]; total_cached[id] += f[4]; total_out[id] += f[5]
                    age = now - f[2]; day = age > 0 ? int(age / 86400) : 0
                    if (day < 14) { day_in[id, day] += f[3]; day_cached[id, day] += f[4]; day_out[id, day] += f[5] }
                }
                close(file[i])
            }
            for (i = 1; i <= ids; i++) {
                id = order[i]
                printf "K\t%s\t-\t%.0f\t%.0f\t%.0f\n", id, total_in[id], total_cached[id], total_out[id]
                for (day = 0; day < 14; day++) if ((id, day) in day_in)
                    printf "K\t%s\t%d\t%.0f\t%.0f\t%.0f\n", id, day, day_in[id, day], day_cached[id, day], day_out[id, day]
            }
        }'
}

# The status line of a head's Claude Code, as the end of its settings file. The
# script is written beside that file, and looks up the user's own command each
# time, so a change to it shows at once.
# Usage: agent_usage_status_line <instance-dir> <worktree>
agent_usage_status_line() {
    _ausl_core="$(agent_usage_core)" || return 0
    _ausl_file="$1/claude-status-line"
    _ausl_quoted_core="$(profile_shell_quote "$_ausl_core")"
    _ausl_limits="$(profile_shell_quote "$HYDRA_HOME/limits")"
    _ausl_project="$(profile_shell_quote "$2/.claude")"
    cat > "$_ausl_file" <<EOF || return 0
#!/bin/sh
# Written by Hydra: keeps the limits Claude Code reports, then runs the status
# line of the user's own settings.
core=$_ausl_quoted_core limits=$_ausl_limits project=$_ausl_project
input="\$(cat)"
rows="\$({ printf '%s\n' "\$input" | "\$core" agent-limits claude
    [ -L "\$limits/claude" ] || cat "\$limits/claude"; } 2>/dev/null | "\$core" agent-limits merge 2>/dev/null)"
if [ -n "\$rows" ] && [ ! -L "\$limits" ]; then
    umask 077
    mkdir -p "\$limits" && printf '%s\n' "\$rows" > "\$limits/claude.\$\$" && mv -f "\$limits/claude.\$\$" "\$limits/claude"
fi
own="\$("\$core" claude-status-line command "\$project/settings.local.json" "\$project/settings.json" "\${CLAUDE_CONFIG_DIR:-\$HOME/.claude}/settings.json" 2>/dev/null)"
[ -z "\$own" ] || printf '%s\n' "\$input" | sh -c "\$own"
EOF
    printf ',"statusLine":{"type":"command","command":"%s"%s}' "$(json_escape "sh $(profile_shell_quote "$_ausl_file")")" \
        "$("$_ausl_core" claude-status-line options "$2/.claude/settings.local.json" "$2/.claude/settings.json" "${CLAUDE_CONFIG_DIR:-$HOME/.claude}/settings.json" 2>/dev/null)"
}
