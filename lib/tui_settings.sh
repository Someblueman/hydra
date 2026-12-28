#!/bin/sh
# Private native-TUI adapter: what is set, for the control centre's Settings
# screen, and the control centre's own saved settings. Everything else the
# screen changes goes through the command a user would type for it.

# Usage: tui_settings_value <name> <value>
tui_settings_value() { printf 'V\t%s\t%s\n' "$1" "$2"; }

# Usage: tui_settings_line <file>
# The first line of a file, or nothing.
tui_settings_line() { sed -n '1p' "$1" 2>/dev/null || :; }

# The agents a new task can start with, then those that can do a plan's steps:
# only the ones found on this computer.
tui_settings_agents() {
    profile_list | while IFS= read -r _tsa_name; do
        if profile_executable_path "$_tsa_name" >/dev/null 2>&1; then printf 'A\theads\t%s\n' "$_tsa_name"; fi
    done
    for _tsa_name in claude codex cursor agy opencode pi; do
        [ "$_tsa_name" = cursor ] && _tsa_program=cursor-agent || _tsa_program="$_tsa_name"
        if agent_location_resolve "$_tsa_program" >/dev/null 2>&1; then printf 'A\tsteps\t%s\n' "$_tsa_name"; fi
    done
    for _tsa_dir in "$HYDRA_HOME"/profiles/*; do
        [ -f "$_tsa_dir/adapter.json" ] || continue
        # The names a plan can write, as hydra agent default --steps asks for.
        case "${_tsa_dir##*/}" in [!a-z]*|*[!a-z0-9_-]*|*[-_][-_]*|*[-_]) ;; *) printf 'A\tsteps\t%s\n' "${_tsa_dir##*/}" ;; esac
    done
}

# The run limits of this computer; without a policy, those of admission_open.
tui_settings_limits() {
    _tsl_file="$HYDRA_HOME/admission/policy"
    [ -f "$_tsl_file" ] || _tsl_file=/dev/null
    awk -F= '
        BEGIN { value["host_limit"] = value["project_limit"] = value["disk_floor_kb"] = 0; value["queue_limit"] = 128; value["labels"] = "-" }
        $1 in value { value[$1] = substr($0, length($1) + 2) }
        END {
            printf "V\tlimit.host\t%s\nV\tlimit.project\t%s\nV\tlimit.disk\t%s\nV\tlimit.queue\t%s\nV\tlimit.labels\t%s\n",
                value["host_limit"], value["project_limit"], value["disk_floor_kb"], value["queue_limit"], value["labels"]
        }' "$_tsl_file"
}

# Usage: tui_settings_policy <project-id or nothing>
# The project's plan policy, or the one it would start with. Reading does not
# write it, as hydra plan policy does.
tui_settings_policy() {
    _tsp_file=""
    [ -z "$1" ] || _tsp_file="$(state_v2_project_dir "$1")/plan-policy.json"
    if [ -f "$_tsp_file" ]; then workflow_plan_tool policy-rows "$_tsp_file" 2>/dev/null || :; return 0; fi
    _tsp_file="$(mktemp "${TMPDIR:-/tmp}/hydra-tui-settings.XXXXXX")" || return 0
    (cmd_fleet_dispatch plan-proposal guided-policy) > "$_tsp_file"
    workflow_plan_tool policy-rows "$_tsp_file" 2>/dev/null || :
    rm -f "$_tsp_file"
}

# The settings of the project whose checkout Hydra was started in, if any.
tui_settings_project() {
    _tspr_dir="$(project_host_dir 2>/dev/null)" || return 0
    _tspr_root="$(git rev-parse --show-toplevel 2>/dev/null)" || return 0
    _tspr_id="$(hydra_get_project_id 2>/dev/null || true)"
    printf 'P\t%s\t%s\n' "$(if [ -n "$_tspr_id" ]; then echo registered; else echo new; fi)" "$(printf '%s' "${_tspr_root##*/}" | tr '\t\n' '  ')"
    tui_settings_value project.heads "$(tui_settings_line "$_tspr_dir/default-profile")"
    tui_settings_value project.steps "$(tui_settings_line "$_tspr_dir/default-step-profile")"
    if [ -f "$_tspr_dir/notifications" ]; then
        awk '$1 == "lifecycle.waiting" { print "V\tnotify.waiting\t" $2 " " $3 }
             $1 == "lifecycle.turn-ended" { print "V\tnotify.turn\t" $2 " " $3 }' "$_tspr_dir/notifications"
    fi
    tui_settings_policy "$_tspr_id"
}

# Usage: tui_settings_data
# HYDRA_SETTINGS<TAB>1, then rows of a kind, a name and a value, then END:
# V a setting's value, L an entry of one that is a list, A an agent that can
# do heads or steps, P whether the project is registered and its name.
tui_settings_data() {
    printf 'HYDRA_SETTINGS\t1\n'
    tui_settings_value agent.heads "$(tui_settings_line "$(profile_default_file default-profile)")"
    tui_settings_value agent.steps "$(tui_settings_line "$(profile_default_file default-step-profile)")"
    for _tsd_name in theme motion pull-requests; do
        tui_settings_value "tui.$_tsd_name" "$(tui_settings_line "$HYDRA_HOME/tui/$_tsd_name")"
    done
    tui_settings_limits
    tui_settings_agents
    tui_settings_project
    echo END
}

# Usage: tui_settings_set <theme|motion|pull-requests> <value|default>
# Keeps a setting of the control centre for the next time it opens.
tui_settings_set() {
    case "$1:$2" in
        theme:default|motion:default|pull-requests:default) rm -f "$HYDRA_HOME/tui/$1"; return ;;
        theme:terminal|theme:dark|theme:light|motion:on|motion:off) ;;
        theme:*) echo "Error: theme is terminal, dark, light or default" >&2; return 2 ;;
        motion:*) echo "Error: motion is on, off or default" >&2; return 2 ;;
        pull-requests:*[!0-9]*|pull-requests:|pull-requests:??????*)
            echo "Error: pull-requests is a number of seconds up to 86400, 0 for never, or default" >&2; return 2 ;;
        pull-requests:*)
            [ "$2" -le 86400 ] || { echo "Error: pull-requests is a number of seconds up to 86400, 0 for never, or default" >&2; return 2; } ;;
        *) echo "Error: unknown setting '$1'; hydra tui --set takes theme, motion or pull-requests" >&2; return 2 ;;
    esac
    hydra_private_mkdir "$HYDRA_HOME/tui" && state_v2_write_scalar "$HYDRA_HOME/tui/$1" "$2"
}
