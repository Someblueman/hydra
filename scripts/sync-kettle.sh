#!/bin/sh
# Copy the terminal library between Hydra and a checkout of its own repository,
# https://github.com/Someblueman/kettle. Only the files both hold are copied:
# the library with its guides, the examples and their tests. The Kettle
# repository's README, Makefile and CI are its own. Commits nothing.
set -eu
case "$#:${1:-}" in
    2:to|2:from) ;;
    *) echo 'Usage: scripts/sync-kettle.sh to|from <kettle-checkout>' >&2; exit 2 ;;
esac
_sync_hydra=$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)
_sync_kettle=$(CDPATH='' cd -- "$2" && pwd)
if [ ! -d "$_sync_kettle/.git" ] || [ "$_sync_kettle" = "$_sync_hydra" ]; then
    echo "$2 is not a checkout of Kettle" >&2
    exit 1
fi
if [ "$1" = to ]; then
    _sync_source=$_sync_hydra _sync_dest=$_sync_kettle
else
    _sync_source=$_sync_kettle _sync_dest=$_sync_hydra
    [ -f "$_sync_source/src/kettle/kettle.h" ] || { echo "$2 has no src/kettle/kettle.h" >&2; exit 1; }
fi
mkdir -p "$_sync_dest/src/kettle" "$_sync_dest/examples" "$_sync_dest/tests/c" "$_sync_dest/tests/kettle"
# The library directory is replaced whole, apart from tools/, which is Hydra's.
for _sync_file in "$_sync_dest"/src/kettle/*; do
    if [ -f "$_sync_file" ]; then rm -f "$_sync_file"; fi
done
for _sync_file in "$_sync_source"/src/kettle/*; do
    if [ -f "$_sync_file" ]; then cp "$_sync_file" "$_sync_dest/src/kettle/"; fi
done
for _sync_name in kettle workspace workspace_view workspace_input counter counter_test themes themes_test \
    components components_test gallery gallery_test; do
    cp "$_sync_source/examples/$_sync_name.c" "$_sync_dest/examples/"
done
cp "$_sync_source/examples/workspace_demo.h" "$_sync_dest/examples/"
cp "$_sync_source"/tests/c/test_kettle*.[ch] "$_sync_source/tests/c/test_workspace_child.c" "$_sync_dest/tests/c/"
for _sync_name in pty_support.h pty_support.c screen_support.c fixture_support.c test_pty.c \
    program_fixture.c test_program_pty.c; do
    cp "$_sync_source/tests/kettle/$_sync_name" "$_sync_dest/tests/kettle/"
done
printf 'Copied Kettle %s %s\n' "$1" "$_sync_kettle"
