#!/bin/sh
# hydra send and hydra recv: src/fleet/messages/messages_cli.c.
cmd_send() { _messages_native send "$@"; }
cmd_recv() { _messages_native recv "$@"; }
