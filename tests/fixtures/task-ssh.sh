#!/bin/sh
# Fake ssh for the task tests: runs the remote command here. Files in
# $HYDRA_TEST_TRANSPORT take the host offline, lose one acknowledgement or slow a
# cancellation. HYDRA_TEST_RECEIVER_PATH gives the receiver its own PATH.
set -eu
receiver_path="${HYDRA_TEST_RECEIVER_PATH:-$PATH}"
while [ "$#" -gt 2 ]; do shift; done
if [ -f "$HYDRA_TEST_TRANSPORT/offline" ]; then exit 255; fi
request="$(mktemp "$HYDRA_TEST_TRANSPORT/request.XXXXXX")"
trap 'rm -f "$request"' 0
cat > "$request"
if [ -f "$HYDRA_TEST_TRANSPORT/lose-ack" ] && grep -Eq '"operation":"(submit|start|cancel|resume|decide)"' "$request"; then
    env PATH="$receiver_path" /bin/sh -c "$2" < "$request" > "$HYDRA_TEST_TRANSPORT/lost-response"
    rm "$HYDRA_TEST_TRANSPORT/lose-ack"
    exit 255
fi
if [ -f "$HYDRA_TEST_TRANSPORT/slow-cancel" ] && grep -q '"operation":"cancel"' "$request"; then
    sleep 6
fi
exec env PATH="$receiver_path" /bin/sh -c "$2" < "$request"
