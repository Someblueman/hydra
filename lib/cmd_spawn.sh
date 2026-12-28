#!/bin/sh
# hydra spawn is native (src/fleet/head/spawn_cli.c).
cmd_spawn() {
    cmd_fleet_dispatch spawn "$@"
}
