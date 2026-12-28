#!/bin/sh
# Sourced by test_workflow_plan.sh after its positive and durable-head checks.
mkdir "$ROOT/timing-bin"
cp "$REPO/tests/fixtures/statistics/refuse-timing-git.sh" "$ROOT/timing-bin/git"
chmod +x "$ROOT/timing-bin/git"
timing_real_git="$(command -v git)"
timing_runs="$(dirname "${run_dir:?}")"
for timing_field in verified-at verification-plan-sha256; do
    sed "s/plan-smoke/plan-timing-$timing_field/g" "$ROOT/plan.json" > "$ROOT/timing-plan.json"
    "$HYDRA_BIN" workflow plan compile "$ROOT/timing-plan.json" "$ROOT/policy.json" "$ROOT/timing-$timing_field.json" > "$ROOT/timing-compile.json"
    assert_success $? "compile plan for optional $timing_field failure"
    timing_digest="$(sed -n 's/.*"sha256":"\([a-f0-9]*\)".*/\1/p' "$ROOT/timing-compile.json")"
    PATH="$ROOT/timing-bin:$PATH" HYDRA_TEST_REAL_GIT="$timing_real_git" \
        HYDRA_TEST_STATS_FIELD="$timing_field" HYDRA_TEST_STATS_RUNS="$timing_runs" \
        HYDRA_TEST_STATS_MARKER="$ROOT/timing-$timing_field.fault" \
        "$HYDRA_BIN" workflow plan run "$ROOT/timing-$timing_field.json" --accept "$timing_digest" \
        > "$ROOT/timing-$timing_field.out" 2> "$ROOT/timing-$timing_field.err"
    assert_success $? "optional $timing_field persistence failure preserves verified delivery"
    if [ -f "$ROOT/timing-$timing_field.fault" ]; then timing_marker_status=0; else timing_marker_status=1; fi
    assert_success "$timing_marker_status" "injected $timing_field write failure after seeding old timing"
    timing_run="$(sed -n '1p' "$ROOT/timing-$timing_field.out")"
    timing_dir="$(find "$HYDRA_HOME/state/v2/projects" -type d -path "*/workflows/runs/$timing_run" -print)"
    # A directory still there was in the way of the record.
    rmdir "$timing_dir/$timing_field"
    assert_success $? "$timing_field could not be written"
    assert_equal succeeded "$(cat "$timing_dir/state")" "verified plan succeeds without $timing_field"
    "$HYDRA_BIN" workflow plan result "$timing_run" > "$ROOT/timing-$timing_field.result"
    assert_success $? "fresh result verification succeeds without $timing_field"
    statistics_evidence "$HYDRA_BIN" "$timing_dir" 0 unverified
    assert_success $? "partial $timing_field persistence leaves old verification timing unknown"
done
