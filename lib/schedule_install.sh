#!/bin/sh
# Installs and removes the host timer of a schedule, only when the user asks.
# The scalar timer-installed in the schedule record names the kind of entry:
# launchd, systemd or crontab.

schedule_install_format() {
    if [ "$(uname -s 2>/dev/null)" = Darwin ]; then printf 'launchd\n'
    elif systemctl --user show-environment >/dev/null 2>&1; then printf 'systemd\n'
    else printf 'crontab\n'; fi
}

# Usage: schedule_install_file <schedule-dir> <launchd|systemd>
# The file that holds the entry; for systemd the timer unit.
schedule_install_file() {
    _sif_name="$(pool_read "$1/schedule-id")"
    case "$2" in
        launchd) printf '%s/Library/LaunchAgents/com.hydra.schedule.%s.plist\n' "$HOME" "$_sif_name" ;;
        systemd) printf '%s/systemd/user/hydra-schedule-%s.timer\n' "${XDG_CONFIG_HOME:-$HOME/.config}" "$_sif_name" ;;
    esac
}

schedule_install_failed() {
    cli_error schedule timer_failed "$1" "$2"
    return 1
}

# Succeeds when the entry in a file is this schedule's. Another project may
# have a schedule of the same name, and timers are named after the schedule.
# Usage: _schedule_install_owned <file>
_schedule_install_owned() {
    _sio_file="$1"
    case "$_sio_file" in *.timer) _sio_file="${_sio_file%.timer}.service" ;; esac
    [ -f "$_sio_file" ] || return 0
    grep -qxF -e "WorkingDirectory=$SCHEDULE_TIMER_REPO" -e "  <string>$SCHEDULE_TIMER_REPO</string>" "$_sio_file" &&
        grep -qxF -e "Environment=HYDRA_HOME=$SCHEDULE_TIMER_HOME" -e "    <string>$SCHEDULE_TIMER_HOME</string>" "$_sio_file"
}

_schedule_install_write() {
    mkdir -p "$(dirname "$1")" && _siw_tmp="$(mktemp_adjacent "$1")" || return 1
    if cat > "$_siw_tmp" && [ -s "$_siw_tmp" ] && atomic_replace "$1" "$_siw_tmp"; then return 0; fi
    rm -f "$_siw_tmp"
    return 1
}

# The user's crontab without this schedule's entry. Fails when the crontab
# cannot be read, so that nobody's entries are replaced by nothing.
_schedule_install_crontab() {
    _sic_dir="$(mktemp -d "${TMPDIR:-/tmp}/hydra-crontab.XXXXXX")" || return 1
    if LC_ALL=C crontab -l > "$_sic_dir/out" 2> "$_sic_dir/err" || grep -qi 'no crontab' "$_sic_dir/err"; then
        awk -v start="cd '$SCHEDULE_TIMER_REPO' && " -v home="HYDRA_HOME='$SCHEDULE_TIMER_HOME' " \
            -v end=" schedule run-now '$SCHEDULE_TIMER_NAME'" -v title="# hydra schedule $SCHEDULE_TIMER_NAME:" '
            function ours(line) {
                return index(line, start) && index(line, home) && length(line) >= length(end) &&
                    substr(line, length(line) - length(end) + 1) == end
            }
            ours($0) { held = 0; next }
            held { print kept; held = 0 }
            index($0, title) == 1 { kept = $0; held = 1; next }
            { print }
            END { if (held) print kept }' "$_sic_dir/out"
        _sic_status=$?
    else
        _sic_status=1
    fi
    rm -rf "$_sic_dir"
    return "$_sic_status"
}

# Reads and replaces the crontab under one lock for the whole user, because
# every project and every HYDRA_HOME shares it.
# Usage: _schedule_install_crontab_change <add|remove>
_schedule_install_crontab_change() (
    HYDRA_HOME="$HOME/.hydra"
    hydra_private_mkdir "$HYDRA_HOME/locks" && acquire_lock crontab "change the crontab" 200 || exit 1
    trap 'release_lock crontab' EXIT
    trap 'exit 130' INT
    trap 'exit 143' TERM
    _sicc_rest="$(_schedule_install_crontab)" || exit 1
    {
        [ -z "$_sicc_rest" ] || printf '%s\n' "$_sicc_rest"
        [ "$1" = remove ] || schedule_timer_crontab | sed '1s/ (install with crontab -e)$//'
    } | crontab -
)

_schedule_install_launchd() {
    _sil_file="$(schedule_install_file "$1" launchd)"
    schedule_timer_launchd | _schedule_install_write "$_sil_file" || return 1
    _sil_domain="gui/$(id -u)"
    launchctl bootout "$_sil_domain/com.hydra.schedule.$SCHEDULE_TIMER_NAME" >/dev/null 2>&1 || true
    # An entry that was just unloaded can take a moment to go.
    _sil_try=1
    until launchctl bootstrap "$_sil_domain" "$_sil_file" >/dev/null 2>&1; do
        [ "$_sil_try" -lt 5 ] || { rm -f "$_sil_file"; return 1; }
        _sil_try=$((_sil_try + 1))
        sleep 1
    done
}

_schedule_install_systemd() {
    _sis_file="$(schedule_install_file "$1" systemd)"
    schedule_timer_systemd_timer | _schedule_install_write "$_sis_file" &&
        schedule_timer_systemd_service | _schedule_install_write "${_sis_file%.timer}.service" &&
        systemctl --user daemon-reload >/dev/null 2>&1 &&
        systemctl --user enable "${_sis_file##*/}" >/dev/null 2>&1 &&
        systemctl --user restart "${_sis_file##*/}" >/dev/null 2>&1 && return 0
    systemctl --user disable --now "${_sis_file##*/}" >/dev/null 2>&1 || true
    rm -f "$_sis_file" "${_sis_file%.timer}.service"
    return 1
}

# Usage: schedule_install <schedule-dir> <launchd|systemd|crontab>
# Replaces the entry this schedule had. Caller holds the schedule lock.
schedule_install() {
    _si_old="$(pool_read "$1/timer-installed")"
    if [ -n "$_si_old" ] && [ "$_si_old" != "$2" ]; then schedule_uninstall "$1" || return 1; fi
    schedule_timer_record_path "$1" && schedule_timer_load "$1" || return 1
    if [ "$2" != crontab ] && ! _schedule_install_owned "$(schedule_install_file "$1" "$2")"; then
        schedule_install_failed "another project already installed a timer for a schedule named '$SCHEDULE_TIMER_NAME'" "add this schedule under another name"
        return 1
    fi
    case "$2" in
        launchd) _schedule_install_launchd "$1" ;;
        systemd) _schedule_install_systemd "$1" ;;
        crontab) _schedule_install_crontab_change add ;;
    esac || {
        [ "$2" = crontab ] || state_v2_write_scalar "$1/timer-installed" "" || true
        schedule_install_failed "the $2 timer could not be installed; no timer was added" "install the entry yourself: hydra schedule status $SCHEDULE_TIMER_NAME --format $2"
        return 1
    }
    state_v2_write_scalar "$1/timer-installed" "$2" || return 1
    schedule_event "$1" schedule.timer-installed "format=$2"
}

# Usage: schedule_uninstall <schedule-dir>
# Removes the entry Hydra installed, if any. Caller holds the schedule lock.
schedule_uninstall() {
    _su_format="$(pool_read "$1/timer-installed")"
    [ -n "$_su_format" ] || return 0
    schedule_timer_load "$1" || return 1
    _su_file="$(schedule_install_file "$1" "$_su_format")"
    if [ "$_su_format" = crontab ]; then
        _schedule_install_crontab_change remove || {
            schedule_install_failed "the crontab could not be changed" "remove the entry with crontab -e"
            return 1
        }
    elif _schedule_install_owned "$_su_file"; then
        case "$_su_format" in
            launchd) launchctl bootout "gui/$(id -u)/com.hydra.schedule.$SCHEDULE_TIMER_NAME" >/dev/null 2>&1 || true ;;
            systemd) systemctl --user disable --now "${_su_file##*/}" >/dev/null 2>&1 || true ;;
        esac
        rm -f "$_su_file" "${_su_file%.timer}.service" || return 1
        [ "$_su_format" != systemd ] || systemctl --user daemon-reload >/dev/null 2>&1 || true
    fi
    state_v2_write_scalar "$1/timer-installed" "" || return 1
    schedule_event "$1" schedule.timer-removed "format=$_su_format"
}
