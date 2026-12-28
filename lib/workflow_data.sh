#!/bin/sh
# The shell owns workflow sequencing; the optional helper handles bounded data.

workflow_data_tool() (
    cmd_fleet_dispatch workflow-data "$@"
)

workflow_data_definition_matches() {
    _wdb_dir="$1"
    _wdb_ref="$(workflow_parse "$_wdb_dir/resolved.yml" data)" || return 1
    [ -n "$_wdb_ref" ] || return 0
    [ -f "$_wdb_dir/data.json" ] && [ ! -L "$_wdb_dir/data.json" ] &&
        [ "$(git hash-object "$_wdb_dir/data.json")" = "$(sed -n '1p' "$_wdb_dir/data-hash")" ]
}
