#!/bin/sh
# Run hydra version, which needs no build, with each shell named: bin/hydra is
# the only shell file that users run.
# Usage: check-shell-compat.sh <shell>...
set -eu
root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
[ "$#" -gt 0 ] || { echo 'usage: check-shell-compat.sh <shell>...' >&2; exit 2; }
for shell do
    SHELL=$shell "$shell" "$root/bin/hydra" version > /dev/null || { printf 'hydra version fails under %s\n' "$shell" >&2; exit 1; }
    printf '%s: hydra version runs\n' "$shell"
done
