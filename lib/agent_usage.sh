#!/bin/sh
# The tokens of the agents in head sessions, as rows of the statistics. When a
# turn ends hydra-fleet adds up what the agent's own session files say
# (src/fleet/waiting/usage.c), and what is not recorded is unknown.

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
