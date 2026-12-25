#!/bin/sh
# Sourced by the admission tests, which set TEST_DIR and define admit.
# The lock wait is a deliberately short fail-closed budget (about 2s). Under a
# loaded host a racer can exhaust it and get state_unavailable before it wrote
# anything; that caller resubmits, which keeps every caller contending.
race_request() {
    _race_try=0
    while :; do
        admit request "race_$1" "project_$1" 60 - > "$TEST_DIR/race_$1" 2>&1 || :
        grep -q '"code":"state_unavailable"' "$TEST_DIR/race_$1" || return 0
        _race_try=$((_race_try + 1))
        [ "$_race_try" -lt 20 ] || return 0
        sleep 0.1
    done
}

# admission_race COUNT: that many callers contend for one slot. One is granted,
# the rest are queued, and every request has its own sequence number.
admission_race() {
    _race_caller=0
    while [ "$_race_caller" -lt "$1" ]; do
        race_request "$_race_caller" &
        _race_caller=$((_race_caller + 1))
    done
    wait
    _race_reserved="$(cat "$TEST_DIR"/race_* | grep -c '"state":"reserved"')" || :
    _race_queued="$(cat "$TEST_DIR"/race_* | grep -c '"state":"queued"')" || :
    _race_sequences="$(sed -n 's/.*"sequence":\([0-9]*\).*/\1/p' "$TEST_DIR"/race_* | sort -u | wc -l | tr -d ' ')"
    if [ "$_race_reserved $_race_queued $_race_sequences" != "1 $(($1 - 1)) $1" ]; then
        cat "$TEST_DIR"/race_* >&2
        printf 'FAIL: %s callers got %s reservations, %s queued and %s sequence numbers\n' \
            "$1" "$_race_reserved" "$_race_queued" "$_race_sequences" >&2
        exit 1
    fi
}
