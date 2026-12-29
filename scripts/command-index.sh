#!/bin/sh
# Where each hydra command is: its function and the tests that run it.
#   sh scripts/command-index.sh            one line per command
#   sh scripts/command-index.sh workflow   that command's words and all its tests
# It is read from the sources on every call, so there is no index to keep current.
set -eu
cd "$(dirname "$0")/.."

if [ $# -gt 1 ]; then echo "Usage: sh scripts/command-index.sh [<command>]" >&2; exit 2; fi
# The makefile passes an empty word when none is asked for.
wanted=${1:-}

# The commands of the user, as front.c lists them; the tables of main.c, which
# name their functions; every function and table of words; the tests.
{
    awk '/names\[\] = \{/ { on = 1; next } on { print; if (/\}/) exit }' src/fleet/front.c |
        tr -c 'a-z-' '\n' | sed -n 's/^[a-z][a-z-]*$/command &/p'
    find src/fleet -name '*.c' -exec awk '
        function table(text, kind,   word, fn, end) {
            while (match(text, /\{"[a-z-]+", (NULL, |"[a-z-]+", )?[a-z_][a-z_0-9]*(, [0-9])?\}/)) {
                word = substr(text, RSTART + 2, RLENGTH - 3); end = RSTART + RLENGTH
                fn = word; sub(/".*/, "", word); sub(/, [0-9]$/, "", fn); sub(/.*, /, "", fn)
                print kind, word, fn, FILENAME ":" FNR
                text = substr(text, end)
            }
        }
        /^(static )?(int|void|bool|json_object \*)[ ]?[a-z_][a-z_0-9]*\(/ && !/;[ ]*$/ {
            name = $0; sub(/\(.*/, "", name); sub(/.*[ *]/, "", name); print "function", name, FILENAME ":" FNR, (/^static/ ? "own" : "shared")
        }
        # A word that is sent on to a command of main.c, or compared on its own.
        match($0, /^ *\{"[a-z-]+", "[a-z-]+", (true|false)\}/) {
            text = $0
            while (match(text, /\{"[a-z-]+", "[a-z-]+", (true|false)\}/)) {
                split(substr(text, RSTART, RLENGTH), part, "\""); print "word", part[2], "@" part[4], FILENAME ":" FNR
                text = substr(text, RSTART + RLENGTH)
            }
            next
        }
        /!strcmp\((action|argv\[0\]), "[a-z-]+"\)/ {
            text = $0
            while (match(text, /!strcmp\((action|argv\[0\]), "[a-z-]+"\)/)) {
                split(substr(text, RSTART, RLENGTH), part, "\""); print "word", part[2], "=", FILENAME ":" FNR
                text = substr(text, RSTART + RLENGTH)
            }
        }
        { table($0, FILENAME == "src/fleet/main.c" ? "entry" : "word") }' {} +
    awk '{
        line = $0; gsub(/["'\''(){}`]/, " ", line); n = split(line, word, /[ \t]+/)
        for (i = 1; i < n; i++)
            if (word[i] ~ /(^|[\/$_])(hydra|HYDRA|HYDRA_BIN)$/ && word[i + 1] ~ /^[a-z][a-z-]+$/) print "test", word[i + 1], FILENAME
    }' tests/*.sh | sort | uniq -c | sort -k1,1nr -k4,4 | awk '{ print $2, $3, $4, $1 }'
} | awk -v wanted="$wanted" '
    $1 == "command" { names[++count] = $2; next }
    $1 == "entry" { entry[$2] = $3; next }
    $1 == "function" { split($3, at, ":"); if ($4 == "shared") place[$2] = $3; here[at[1], $2] = $3; next }
    $1 == "word" { split($4, at, ":"); words[at[1]] = words[at[1]] " " $2 "=" $3 "=" $4; next }
    $1 == "test" { tests[$2] = tests[$2] " " $3; next }
    # Words that main.c and front.c send on without a table.
    function function_of(name) {
        if (name == "fleet") return "f_cli"
        if (name == "send" || name == "recv") return entry["messages"]
        return entry[name]
    }
    function shown(list, most,   n, i, part, text) {
        n = split(list, part, " ")
        for (i = 1; i <= n && (!most || i <= most); i++) { sub(/^tests\//, "", part[i]); text = text (i > 1 ? " " : "") part[i] }
        return n ? text (most && n > most ? " +" n - most : "") : "none names it"
    }
    function detail(name, fn,   at, n, i, pair, part, where, known) {
        printf "%s\n  function  %s  %s\n", name, fn, place[fn]
        split(place[fn], at, ":"); n = split(words[at[1]], pair, " ")
        for (i = 1; i <= n; i++) {
            split(pair[i], part, "=")
            if (part[2] ~ /^@/) part[2] = entry[substr(part[2], 2)]
            where = here[at[1], part[2]]; if (where == "") where = place[part[2]]
            if (where == "") where = part[4] ? part[4] : part[3]
            if (known[part[1]]++) continue
            printf "  %-9s %-20s %s\n", (i > 1 ? "" : "words"), part[1], where
        }
        print "  help      src/fleet/commands/table*.c"
        n = split(tests[name], part, " ")
        for (i = 1; i <= n; i++) printf "  %-9s %s\n", (i > 1 ? "" : "tests"), part[i]
        if (!n) print "  tests     none names it"
    }
    END {
        for (i = 1; i <= count; i++) {
            fn = function_of(names[i])
            if (!(fn in place)) { printf "command-index: no function found for %s\n", names[i] > "/dev/stderr"; bad = 1; continue }
            if (wanted == "") printf "%-15s %-45s %s\n", names[i], place[fn], shown(tests[names[i]], 3)
            else if (wanted == names[i]) { detail(names[i], fn); found = 1 }
        }
        if (wanted != "" && !found) { printf "command-index: hydra has no command %s\n", wanted > "/dev/stderr"; bad = 1 }
        exit bad
    }'
