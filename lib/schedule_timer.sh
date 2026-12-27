#!/bin/sh
# Exact host-timer entries for a schedule: a crontab line, systemd timer and
# service units, and a launchd property list. Hydra prints them, and installs
# one only when the user asks (schedule_install.sh). Every entry runs the same
# public command, `hydra schedule run-now <name>`, from the repository with
# HYDRA_HOME and the recorded PATH set.

# Paths are embedded literally in three different quoting dialects; refuse
# characters any of them would reinterpret instead of guessing an escape.
schedule_timer_path_ok() {
    case "$1" in
        ''|*"'"*|*'"'*|*"\\"*|*'%'*|*'<'*|*'>'*|*'&'*|*'$'*|*'`'*|*' '*|*'	'*|*'
'*) return 1 ;;
    esac
}

# The absolute directories of PATH that an entry can quote. A timer starts with
# a bare PATH, where tmux, gh or an agent is often missing.
schedule_timer_search_path() {
    printf '%s\n' "$PATH" | tr ':' '\n' | awk '!seen[$0]++' | while IFS= read -r _stsp_dir; do
        case "$_stsp_dir" in /*) ;; *) continue ;; esac
        ! schedule_timer_path_ok "$_stsp_dir" || printf '%s\n' "$_stsp_dir"
    done | paste -s -d : -
}

# Usage: schedule_timer_record_path <schedule-dir>
schedule_timer_record_path() {
    state_v2_write_scalar "$1/path" "$(schedule_timer_search_path)"
}

schedule_timer_load() {
    _stl_dir="$1"
    SCHEDULE_TIMER_NAME="$(pool_read "$_stl_dir/schedule-id")"
    SCHEDULE_TIMER_EVERY="$(pool_read "$_stl_dir/every")"
    SCHEDULE_TIMER_INTERVAL="$(pool_read "$_stl_dir/interval-seconds")"
    SCHEDULE_TIMER_REBOOT="$(pool_read "$_stl_dir/reboot-recovery")"
    SCHEDULE_TIMER_REPO="$POOL_REPO_ROOT"
    SCHEDULE_TIMER_HOME="$HYDRA_HOME"
    SCHEDULE_TIMER_BIN="${HYDRA_BIN_PATH:-hydra}"
    SCHEDULE_TIMER_PATH="$(pool_read "$_stl_dir/path")"
    schedule_parse_every "$SCHEDULE_TIMER_EVERY" || return 1
    for _stl_path in "$SCHEDULE_TIMER_REPO" "$SCHEDULE_TIMER_HOME" "$SCHEDULE_TIMER_BIN"; do
        schedule_timer_path_ok "$_stl_path" || {
            cli_error schedule unsupported_path "path contains characters timer entries cannot quote safely: $_stl_path" "move the repository, HYDRA_HOME or the hydra binary to a plain path"
            return 1
        }
    done
}

# A cadence of several days gets a daily entry: cron and systemd count days
# from the start of each month, while run-now skips a slot that already fired.
schedule_timer_cron_fields() {
    case "$SCHEDULE_UNIT" in
        m) printf '*/%s * * * *\n' "$SCHEDULE_COUNT" ;;
        h) if [ "$SCHEDULE_COUNT" -eq 1 ]; then printf '0 * * * *\n'; else printf '0 */%s * * *\n' "$SCHEDULE_COUNT"; fi ;;
        d) printf '0 0 * * *\n' ;;
    esac
}

schedule_timer_on_calendar() {
    case "$SCHEDULE_UNIT" in
        m) printf '*-*-* *:0/%s:00\n' "$SCHEDULE_COUNT" ;;
        h) printf '*-*-* 0/%s:00:00\n' "$SCHEDULE_COUNT" ;;
        d) printf '*-*-* 00:00:00\n' ;;
    esac
}

schedule_timer_command() {
    _stc_path=""
    [ -z "$SCHEDULE_TIMER_PATH" ] || _stc_path="PATH='$SCHEDULE_TIMER_PATH' "
    printf "cd '%s' && %sHYDRA_HOME='%s' HYDRA_NONINTERACTIVE=1 '%s' schedule run-now '%s'" \
        "$SCHEDULE_TIMER_REPO" "$_stc_path" "$SCHEDULE_TIMER_HOME" "$SCHEDULE_TIMER_BIN" "$SCHEDULE_TIMER_NAME"
}

schedule_timer_crontab() {
    printf '# hydra schedule %s: every %s (install with crontab -e)\n' "$SCHEDULE_TIMER_NAME" "$SCHEDULE_TIMER_EVERY"
    printf '%s %s\n' "$(schedule_timer_cron_fields)" "$(schedule_timer_command)"
    [ "$SCHEDULE_TIMER_REBOOT" != true ] || printf '@reboot %s\n' "$(schedule_timer_command)"
}

schedule_timer_systemd_timer() {
    _sts_persistent=false
    [ "$SCHEDULE_TIMER_REBOOT" != true ] || _sts_persistent=true
    printf '%s\n' \
        '[Unit]' \
        "Description=Hydra schedule $SCHEDULE_TIMER_NAME (every $SCHEDULE_TIMER_EVERY)" \
        '' \
        '[Timer]' \
        "OnCalendar=$(schedule_timer_on_calendar)" \
        "Persistent=$_sts_persistent" \
        "Unit=hydra-schedule-$SCHEDULE_TIMER_NAME.service" \
        '' \
        '[Install]' \
        'WantedBy=timers.target'
}

# KillMode=process: a tmux server that a firing starts outlives the firing.
schedule_timer_systemd_service() {
    printf '%s\n' \
        '[Unit]' \
        "Description=Hydra schedule $SCHEDULE_TIMER_NAME firing" \
        '' \
        '[Service]' \
        'Type=oneshot' \
        'KillMode=process' \
        "WorkingDirectory=$SCHEDULE_TIMER_REPO"
    [ -z "$SCHEDULE_TIMER_PATH" ] || printf 'Environment=PATH=%s\n' "$SCHEDULE_TIMER_PATH"
    printf '%s\n' \
        "Environment=HYDRA_HOME=$SCHEDULE_TIMER_HOME" \
        'Environment=HYDRA_NONINTERACTIVE=1' \
        "ExecStart=$SCHEDULE_TIMER_BIN schedule run-now $SCHEDULE_TIMER_NAME"
}

schedule_timer_systemd() {
    printf '# ~/.config/systemd/user/hydra-schedule-%s.timer\n' "$SCHEDULE_TIMER_NAME"
    schedule_timer_systemd_timer
    printf '\n# ~/.config/systemd/user/hydra-schedule-%s.service\n' "$SCHEDULE_TIMER_NAME"
    schedule_timer_systemd_service
}

# AbandonProcessGroup: what a firing leaves running, such as a tmux server,
# outlives the firing.
schedule_timer_launchd() {
    _stld_load='<false/>'
    [ "$SCHEDULE_TIMER_REBOOT" != true ] || _stld_load='<true/>'
    printf '%s\n' \
        '<?xml version="1.0" encoding="UTF-8"?>' \
        "<!-- ~/Library/LaunchAgents/com.hydra.schedule.$SCHEDULE_TIMER_NAME.plist -->" \
        '<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">' \
        '<plist version="1.0">' \
        '<dict>' \
        '  <key>Label</key>' \
        "  <string>com.hydra.schedule.$SCHEDULE_TIMER_NAME</string>" \
        '  <key>ProgramArguments</key>' \
        '  <array>' \
        "    <string>$SCHEDULE_TIMER_BIN</string>" \
        '    <string>schedule</string>' \
        '    <string>run-now</string>' \
        "    <string>$SCHEDULE_TIMER_NAME</string>" \
        '  </array>' \
        '  <key>WorkingDirectory</key>' \
        "  <string>$SCHEDULE_TIMER_REPO</string>" \
        '  <key>EnvironmentVariables</key>' \
        '  <dict>'
    [ -z "$SCHEDULE_TIMER_PATH" ] || printf '    <key>PATH</key>\n    <string>%s</string>\n' "$SCHEDULE_TIMER_PATH"
    printf '%s\n' \
        '    <key>HYDRA_HOME</key>' \
        "    <string>$SCHEDULE_TIMER_HOME</string>" \
        '    <key>HYDRA_NONINTERACTIVE</key>' \
        '    <string>1</string>' \
        '  </dict>' \
        '  <key>StartInterval</key>' \
        "  <integer>$SCHEDULE_TIMER_INTERVAL</integer>" \
        '  <key>RunAtLoad</key>' \
        "  $_stld_load" \
        '  <key>AbandonProcessGroup</key>' \
        '  <true/>' \
        '</dict>' \
        '</plist>'
}

# Usage: schedule_timer_text <schedule-dir> <crontab|systemd|launchd>
schedule_timer_text() {
    schedule_timer_load "$1" || return 1
    case "$2" in
        crontab) schedule_timer_crontab ;;
        systemd) schedule_timer_systemd ;;
        launchd) schedule_timer_launchd ;;
        *) return 1 ;;
    esac
}

schedule_timer_default_format() {
    case "$(uname -s 2>/dev/null)" in
        Darwin) printf 'launchd\n' ;;
        *) printf 'systemd\n' ;;
    esac
}
