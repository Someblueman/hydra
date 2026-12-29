#!/bin/sh
# Refuse `NAME=value function ...` in shell files.
#
# In dash the value lasts for that call. In the sh of macOS (bash 3.2 in POSIX
# mode) it stays set, exported, for the rest of the script, and in ksh the
# function's programs never see it. A case that passes on Linux then fails on a
# Mac, or tests something else. Use `test_with NAME=value function ...`
# (tests/helpers.sh), which runs the call in a subshell.
#
# Usage: lint-function-env.sh <file>...
# Function names are collected from every file given, since cases source their
# helpers. Only names in capitals count: `x=1 f` is not written here.
set -eu
[ "$#" -gt 0 ] || { echo 'usage: lint-function-env.sh <file>...' >&2; exit 2; }
# The files are read twice: first for the names, then for the calls.
awk -v files="$#" '
    FNR == 1 { file++; heredoc = "" }
    file <= files {
        line = $0
        while (match(line, /(^|[;{ \t])[A-Za-z_][A-Za-z_0-9]*\(\)[ \t]*([{(]|$)/)) {
            name = substr(line, RSTART, RLENGTH)
            gsub(/[^A-Za-z_0-9]/, "", name)
            names[name] = names[name] FILENAME "\n"
            # helpers, fixtures and *_cases are sourced by other files
            if (FILENAME ~ /(helpers|fixture|_cases|test-env)[^\/]*$/) shared[name] = 1
            line = substr(line, RSTART + RLENGTH)
        }
        next
    }
    /^[ \t]*#/ { next }
    {
        line = $0
        while (match(line, /(^|[;&|({!]|[ \t](then|do|else|if|while|until))[ \t]*([A-Z_][A-Z_0-9]*=("([^"\\]|\\.)*"|'\''[^'\'']*'\''|[$][{][^}]*[}]|[$]|[^ \t"'\'';|&(){}$])*[ \t]+)+[A-Za-z_][A-Za-z_0-9]*/)) {
            call = substr(line, RSTART, RLENGTH)
            line = substr(line, RSTART + RLENGTH)
            if (substr(line, 1, 1) !~ /^[ \t;)|&]?$/) continue
            match(call, /[A-Za-z_][A-Za-z_0-9]*$/)
            name = substr(call, RSTART)
            if (name in names && (name in shared || index("\n" names[name], "\n" FILENAME "\n"))) {
                sub(/^[^A-Z_]*/, "", call)
                printf "%s:%d: %s: a variable in front of a function call outlives it in some shells; use test_with\n", FILENAME, FNR, call
                failed = 1
            }
        }
    }
    END { exit failed }
' "$@" "$@"
