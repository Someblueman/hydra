#!/bin/sh
# Every library that bin/hydra or a library loads by name is there. A command
# that names one which was removed fails only when somebody runs it.
set -eu
cd "$(dirname "$0")/.."
missing="$(awk '
    { line = held $0; held = "" }
    line ~ /\\$/ { held = substr(line, 1, length(line) - 1); next }
    line ~ /^[ \t]*#/ { next }
    {
        while (match(line, /_load_libs? [^;&|)]*/)) {
            count = split(substr(line, RSTART, RLENGTH), words, /[ \t]+/)
            line = substr(line, RSTART + RLENGTH)
            for (i = 2; i <= count; i++) if (words[i] ~ /^[a-z][a-z0-9_]*$/) print words[i], FILENAME
        }
    }' bin/hydra lib/*.sh | sort -u | while read -r library user; do
        [ -f "lib/$library.sh" ] || echo "Error: $user loads lib/$library.sh, which does not exist"
    done)"
[ -z "$missing" ] || { printf '%s\n' "$missing" >&2; exit 1; }
