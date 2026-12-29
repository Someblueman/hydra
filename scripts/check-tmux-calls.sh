#!/bin/sh
# Keep every tmux command of the C sources in src/hydra_tmux.c.
#
# Usage: check-tmux-calls.sh <source directory>
#
# Refuses, outside hydra_tmux.[ch], a tmux subcommand or format in a string, a
# tmux command line and a look at TMUX or TMUX_PANE. The word "tmux" alone is
# fine: it also names a capability, a requirement and an observer. src/kettle is
# left out: it asks the environment which terminal it draws in.
set -eu
if [ "$#" -ne 1 ] || [ ! -d "$1" ]; then
    echo 'usage: check-tmux-calls.sh <source directory>' >&2
    exit 2
fi
sub='(new|has|kill|attach|list)-sessions?|set-environment|(show|set)(-window)?-options?|(display|send)-(message|keys)|(capture|pipe|split|join|break|kill|select|resize|swap|respawn)-(pane|window)|(new|kill|move|rename|select|list)-windows?|list-panes|select-layout|(load|paste|delete|set|show)-buffer|copy-mode|(switch|detach|refresh|list)-clients?|(un)?bind-key|(run|if)-shell|kill-server'
found=$(find "$1" -type f \( -name '*.c' -o -name '*.h' \) ! -name 'hydra_tmux.[ch]' ! -path "$1/kettle/*" -exec \
    grep -nE "\"($sub)[\" ]|#\\{(session|window|pane|socket|client|@hydra|W:)|\"tmux\", *(\\(char \\*\\) *)?\"-|\"[^\"]*tmux ($sub)|(getenv|setting|f_env)\\(\"TMUX(_PANE)?\"" /dev/null {} + || :)
[ -z "$found" ] && exit 0
printf '%s\n' "$found" >&2
echo 'check-tmux-calls: tmux is asked only through src/hydra_tmux.h; add the call there' >&2
exit 1
