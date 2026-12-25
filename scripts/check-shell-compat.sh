#!/bin/sh
# Parse every shell file, and print the help, with each shell named.
# Usage: check-shell-compat.sh <shell>...
set -eu
root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
[ "$#" -gt 0 ] || { echo 'usage: check-shell-compat.sh <shell>...' >&2; exit 2; }
for shell do
    for script in "$root/bin/hydra" "$root"/lib/*.sh; do
        "$shell" -n "$script" || { printf '%s does not parse %s\n' "$shell" "$script" >&2; exit 1; }
    done
    SHELL=$shell "$shell" "$root/bin/hydra" --help > /dev/null || { printf 'hydra --help fails under %s\n' "$shell" >&2; exit 1; }
    printf '%s: every file parses and hydra --help runs\n' "$shell"
done
