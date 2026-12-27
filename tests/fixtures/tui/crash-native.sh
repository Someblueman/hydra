#!/bin/sh

if [ "${1:-}" = --version ]; then
    echo "Hydra TUI 5.1.0 protocol 2"
    exit 0
fi

stty -echo -icanon min 0 time 1
printf '\033[?1000h\033[?1006h'
kill -"${HYDRA_TEST_CRASH_SIGNAL:-SEGV}" "$$"
