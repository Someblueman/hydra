#!/bin/sh
# Test-only fault. Hydra asks Git about the commit of a plan before it accepts
# the result. Once the verifier is done, that call leaves old timing records in
# the run, and a directory in the place of one of them: Hydra can then neither
# remove nor write that one.
set -eu
if [ ! -f "$HYDRA_TEST_STATS_MARKER" ]; then
    for stats_done in "$HYDRA_TEST_STATS_RUNS"/*/steps/verify/attempt-1/completed-at; do
        stats_run=${stats_done%/steps/verify/attempt-1/completed-at}
        # Runs that ended before have their timing.
        [ -f "$stats_done" ] && [ "$(cat "$stats_run/state")" = running ] || continue
        printf '1\n' > "$stats_run/verified-at"
        cp "$stats_run/plan-accepted" "$stats_run/verification-plan-sha256"
        rm "$stats_run/$HYDRA_TEST_STATS_FIELD"
        mkdir "$stats_run/$HYDRA_TEST_STATS_FIELD"
        : > "$HYDRA_TEST_STATS_MARKER"
    done
fi
exec "$HYDRA_TEST_REAL_GIT" "$@"
