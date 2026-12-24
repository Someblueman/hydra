#!/bin/sh
# Real CLI compilation, admission, execution and final artifact acceptance.
set -u
REPO="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
HYDRA_BIN="$REPO/bin/hydra"
export HYDRA_TEST_ROOT="$REPO"
# shellcheck source=/dev/null
. "$REPO/tests/fixture-tools.sh"
ROOT="$(mktemp -d "${TMPDIR:-/tmp}/hydra-test.XXXXXX")"
export HYDRA_HOME="$ROOT/home" HYDRA_NONINTERACTIVE=1 HYDRA_SKIP_AI=1 HYDRA_NO_SWITCH=1
# shellcheck disable=SC1091
. "$REPO/tests/helpers.sh"
# shellcheck source=/dev/null
. "$REPO/tests/tmux_fixture_cleanup.sh"
test_count=0 pass_count=0 fail_count=0
cleanup() {
    for head in plan-smoke plan-negative plan-obligation plan-guard-graph plan-guard-limits plan-timing-verified-at plan-timing-verification-plan-sha256; do
        (cd "$ROOT/repo" && "$HYDRA_BIN" kill "$head" --force >/dev/null 2>&1) || true
    done
    test_tmux_fixture_cleanup "$ROOT" || return 1
    if [ "$fail_count" -ne 0 ]; then printf 'Failure evidence: %s\n' "$ROOT"; return; fi
    rm -rf "$ROOT"
}
test_code=0
trap 'test_code=$?; cleanup || test_code=1; exit "$test_code"' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
trap 'exit 129' HUP
# Parallel plan variants reuse head names; keep every tmux command on this fixture's socket.
if [ "${HYDRA_TEST_HEADLESS:-0}" != 1 ]; then
    HYDRA_PLAN_TEST_TMUX="$(command -v tmux)" || exit 1
    HYDRA_PLAN_TEST_TMUX_SOCKET="$ROOT/tmux.sock"
    export HYDRA_PLAN_TEST_TMUX HYDRA_PLAN_TEST_TMUX_SOCKET
    mkdir "$ROOT/bin" || exit 1
    cat > "$ROOT/bin/tmux" <<'EOF'
#!/bin/sh
exec "$HYDRA_PLAN_TEST_TMUX" -S "$HYDRA_PLAN_TEST_TMUX_SOCKET" -f /dev/null "$@"
EOF
    chmod +x "$ROOT/bin/tmux" || exit 1
    PATH="$ROOT/bin:$PATH"
    export PATH
fi
mkdir "$ROOT/repo"
cp "$REPO/tests/fixtures/plan/repo/"* "$ROOT/repo/"
if [ "${HYDRA_TEST_REPORT_V2:-0}" = 1 ]; then
    cp "$ROOT/repo/check-v2.sh" "$ROOT/repo/check.sh"
fi
cp "$REPO/tests/fixtures/plan/plan.json" "$ROOT/plan.json"
cp "$REPO/tests/fixtures/plan/policy.json" "$ROOT/policy.json"
if [ "${HYDRA_TEST_HEADLESS:-0}" = 1 ]; then
    # shellcheck source=/dev/null
    . "$REPO/tests/headless_path.sh"
    headless_path "$ROOT/no-tmux"
    fixture_json headless-plan "$ROOT/plan.json"
fi
merge_obligations() {
    fixture_json merge-obligations "$1" "$2" "$3" "$4"
}
merge_obligations "$ROOT/plan.json" "$REPO/tests/fixtures/plan-9a/feature-obligations.json" "$ROOT/feature-plan.json" feature
merge_obligations "$ROOT/plan.json" "$REPO/tests/fixtures/plan-9a/performance-misleading.json" "$ROOT/performance-plan.json" performance
merge_obligations "$ROOT/plan.json" "$REPO/tests/fixtures/plan-9a/research-valid.json" "$ROOT/research-plan.json" research
cd "$ROOT/repo" || exit 1
git init -q && git config user.name Test && git config user.email test@example.com
git add . && git commit -qm fixture
"$HYDRA_BIN" init --no-agent --trust >/dev/null
"$HYDRA_BIN" workflow plan schema > "$ROOT/schema.json"
assert_success $? 'planning schema is discoverable through the public CLI'
for case in feature performance research; do
    "$HYDRA_BIN" workflow plan validate "$ROOT/${case}-plan.json" "$ROOT/policy.json" > "$ROOT/${case}-validate.json"
    assert_success $? "9A $case obligation plan validates"
    "$HYDRA_BIN" workflow plan compile "$ROOT/${case}-plan.json" "$ROOT/policy.json" "$ROOT/${case}-compiled.json" > "$ROOT/${case}-compile.json"
    assert_success $? "9A $case obligation plan compiles"
    grep -q '"obligations":' "$ROOT/${case}-validate.json"
    assert_success $? "9A $case validation exposes obligation projection"
done
grep -q 'semantic_review_required' "$ROOT/performance-validate.json"
assert_success $? 'performance text check remains a semantic review, not structural proof'
grep -q 'semantic_review_required' "$ROOT/research-validate.json"
assert_success $? 'research obligation remains a semantic review, not structural proof'
"$HYDRA_BIN" workflow plan obligations "$ROOT/feature-compiled.json" --json > "$ROOT/obligations.json"
assert_success $? 'public CLI exposes the versioned obligation projection'
grep -q '"structural_proof":"satisfiable"' "$ROOT/obligations.json"
assert_success $? 'explicit obligation projection reports structural satisfiability only'
"$HYDRA_BIN" workflow plan validate "$ROOT/plan.json" "$ROOT/policy.json" > "$ROOT/validate.json"
assert_success $? 'complete plan validates with structured coverage'
grep -q '"coverage":' "$ROOT/validate.json"
assert_success $? 'validation includes requirement coverage'
"$HYDRA_BIN" workflow plan compile "$ROOT/plan.json" "$ROOT/policy.json" "$ROOT/compiled.json" > "$ROOT/compile.json"
assert_success $? 'compile resolves a source and input bound artifact'
"$HYDRA_BIN" workflow plan check-definition "$ROOT/compiled.json" check > "$ROOT/check-definition.json"
assert_success $? 'public CLI exposes the bound validator digest'
"$HYDRA_BIN" workflow plan check-definition "$ROOT/compiled.json" absent >/dev/null 2>&1
assert_failure $? 'validator digest lookup rejects unknown check IDs'
"$HYDRA_BIN" workflow plan compile "$ROOT/plan.json" "$ROOT/policy.json" "$ROOT/repeated.json" >/dev/null
cmp -s "$ROOT/compiled.json" "$ROOT/repeated.json"
assert_success $? 'identical inputs compile to identical bytes'
"$HYDRA_BIN" workflow plan show "$ROOT/compiled.json" > "$ROOT/preview.txt"
assert_success $? 'compiled plan has a readable scope preview'
"$HYDRA_BIN" workflow plan tui-data "$ROOT/compiled.json" > "$ROOT/plan-tui.tsv"
assert_success $? 'native plan projection succeeds without executing work'
awk 'index($0,"T\t")==1 {print substr($0,3)}' "$ROOT/plan-tui.tsv" > "$ROOT/projected-preview.txt"
cmp -s "$ROOT/preview.txt" "$ROOT/projected-preview.txt"
assert_success $? 'native preview preserves the full public approval scope'
awk -F '\t' '$1=="N" && $2=="verify" && $3=="exec" && $4=="verify" && $5=="compose" {found=1} END {exit !found}' "$ROOT/plan-tui.tsv"
assert_success $? 'native graph includes the recorded verification dependency'
awk -F '\t' '$1=="N" {nodes++} $1=="T" {lines++} $1=="Z" {valid=($2==nodes && $3==lines)} END {exit !valid}' "$ROOT/plan-tui.tsv"
assert_success $? 'native projection has a complete record-count trailer'
sed 's/"inputs":{/"inputs":[],"invalid_inputs":{/' "$ROOT/compiled.json" > "$ROOT/bad-preview.json"
"$HYDRA_BIN" workflow plan show "$ROOT/bad-preview.json" > "$ROOT/bad-preview.out" 2>&1
assert_failure $? 'malformed compiled input declarations fail preview safely'
"$HYDRA_BIN" workflow plan tui-data "$ROOT/bad-preview.json" > "$ROOT/bad-tui.out" 2>&1
assert_failure $? 'malformed plans cannot produce native approval previews'
if grep -q '^HYDRA_PLAN_TUI' "$ROOT/bad-tui.out"; then assert_failure 0 'invalid projection must not emit a partial handshake'
else assert_success 0 'invalid projection emits no partial handshake'; fi
reject() {
    sed "$1" "$ROOT/plan.json" > "$ROOT/bad.json"
    cmp -s "$ROOT/plan.json" "$ROOT/bad.json"
    mutation_status=$?
    assert_equal 1 "$mutation_status" "$2 mutation changes fixture bytes"
    [ "$mutation_status" -eq 1 ] || return
    "$HYDRA_BIN" workflow plan validate "$ROOT/bad.json" "$ROOT/policy.json" > "$ROOT/rejection.json" 2>&1
    assert_failure $? "$2"
    grep -q "\"code\":\"$3\"" "$ROOT/rejection.json"
    assert_success $? "$2 gives a structured diagnostic"
}
reject 's/"objective":/"unknown":/' 'unknown fields rejected' invalid_plan
reject 's/"criterion":/"unknown":/' 'missing acceptance criteria rejected' invalid_record
reject 's/"id": "verify"/"id": "compose"/' 'duplicate IDs rejected' duplicate_id
reject 's/"criterion": "[^"]*"/"criterion": ""/' 'empty criteria rejected' uncovered_requirement
reject 's/"check": "check"/"check": "absent"/' 'uncovered requirements rejected' uncovered_requirement
reject 's/"role": "compose"/"role": "work"/' 'final composition required' missing_composition
reject 's/"kind": "exec"/"kind": "remote"/' 'unsupported operations rejected' unsupported_operation
reject 's/"retry_budget": 0/"retry_budget": 1/' 'untrusted retry assertions rejected' invalid_policy
reject 's/"timeout_seconds": 180/"timeout_seconds": 1/' 'execution budgets enforced' over_budget
reject 's/"local"/"remote"/' 'remote placement rejected' unsupported_host
reject 's/"sh"/"unauthorized-tool"/' 'tool policy enforced' unauthorized
reject 's/^        "compose"$/        "absent-producer"/' 'missing dependencies rejected' missing_dependency
reject 's/"report.txt"/"..\/escape"/' 'unsafe artifact paths rejected' invalid_handoff
reject 's/"max_bytes": 1024/"max_bytes": 524288/' 'artifact budgets enforced' invalid_inputs_or_budget
# Plans carry their own inputs: an inline agent prompt needs no source file.
grep -q '"assets"' "$ROOT/compiled.json"
assert_failure $? 'plans without assets keep the legacy compiled artifact shape'
inline="$REPO/tests/fixtures/plan-bundle"
"$HYDRA_BIN" workflow plan compile "$inline/inline-plan.json" "$inline/inline-policy.json" "$ROOT/inline.json" > "$ROOT/inline-compile.json"
assert_success $? 'an inline agent prompt compiles without a source prompt file'
inline_digest="$(sed -n 's/.*"sha256":"\([a-f0-9]*\)".*/\1/p' "$ROOT/inline-compile.json")"
grep -q '"prompt-compose":{[^}]*"source":"bundle"' "$ROOT/inline.json"
assert_success $? 'the inline prompt becomes a digest-bound bundle input'
"$HYDRA_BIN" workflow plan show "$ROOT/inline.json" | grep -q 'prompt text: Write the delivered report. Keep it to one line.'
assert_success $? 'the approval preview shows a bounded single-line prompt excerpt'
sed 's/Keep it to one line/Keep it to two lines/' "$inline/inline-plan.json" > "$ROOT/inline-changed.json"
"$HYDRA_BIN" workflow plan compile "$ROOT/inline-changed.json" "$inline/inline-policy.json" "$ROOT/inline-changed-out.json" > "$ROOT/inline-changed-compile.json"
changed_digest="$(sed -n 's/.*"sha256":"\([a-f0-9]*\)".*/\1/p' "$ROOT/inline-changed-compile.json")"
if [ "${#changed_digest}" -eq 64 ] && [ "$changed_digest" != "$inline_digest" ]; then check=0; else check=1; fi
assert_success "$check" 'changing the inline prompt changes the acceptance digest'
sed 's/"prompt": "Write/"prompt_input": "expected", "prompt": "Write/' "$inline/inline-plan.json" > "$ROOT/inline-both.json"
"$HYDRA_BIN" workflow plan validate "$ROOT/inline-both.json" "$inline/inline-policy.json" > "$ROOT/inline-both.out" 2>&1
assert_failure $? 'prompt and prompt_input together are rejected'
grep -q '"code":"invalid_step"' "$ROOT/inline-both.out"
assert_success $? 'the prompt conflict gives a structured diagnostic'
sed 's/"check.sh"/"@input\/absent"/' "$ROOT/plan.json" > "$ROOT/input-reference.json"
"$HYDRA_BIN" workflow plan validate "$ROOT/input-reference.json" "$ROOT/policy.json" > "$ROOT/input-reference.out" 2>&1
assert_failure $? 'argv input references must name a declared step input'
grep -q '"code":"invalid_input_reference"' "$ROOT/input-reference.out"
assert_success $? 'undeclared input references give a structured diagnostic'
"$HYDRA_BIN" workflow plan validate "$ROOT/plan.json" "$ROOT/policy.json" --assets-dir > "$ROOT/assets-usage.out" 2>&1
assert_failure $? 'an assets directory flag without a directory is rejected'
"$HYDRA_BIN" workflow plan validate "$ROOT/plan.json" "$ROOT/policy.json" --assets-dir "$ROOT/no-such-assets" > /dev/null
assert_success $? 'an assets directory is optional for plans without assets'
printf '{"schema_version":1,"schema_version":1}\n' > "$ROOT/bad.json"
"$HYDRA_BIN" workflow plan validate "$ROOT/bad.json" "$ROOT/policy.json" > "$ROOT/rejection.json"
assert_failure $? 'duplicate JSON members rejected'
digest="$(sed -n 's/.*"sha256":"\([a-f0-9]*\)".*/\1/p' "$ROOT/compile.json")"
"$HYDRA_BIN" workflow plan run "$ROOT/compiled.json" --accept 0000000000000000000000000000000000000000000000000000000000000000 > /dev/null 2> "$ROOT/admit.err"
assert_failure $? 'execution rejects a different accepted digest'
if grep -q '"code":"digest_mismatch","message":"the accepted digest is not this artifact' "$ROOT/admit.err" && ! grep -q "$digest" "$ROOT/admit.err"; then check=0; else check=1; fi
assert_success "$check" 'a different digest is reported as a mismatch without revealing the expected one'
"$HYDRA_BIN" workflow plan run "$ROOT/compiled.json" --accept "$(printf '%.12s' "$digest")" > /dev/null 2> "$ROOT/admit.err"
assert_failure $? 'execution rejects a shortened digest'
grep -q '"code":"digest_mismatch","message":"--accept takes the full 64-character lowercase hex digest; the 12-character value' "$ROOT/admit.err"
assert_success $? 'a shortened digest is reported as such'
compiled_commit="$(git rev-parse HEAD | cut -c1-12)"
git -c commit.gpgSign=false commit -q --allow-empty -m 'moved source'
"$HYDRA_BIN" workflow plan run "$ROOT/compiled.json" --accept "$digest" > /dev/null 2> "$ROOT/admit.err"
assert_failure $? 'a moved source commit is rejected before execution'
grep -q "\"code\":\"source_changed\",\"message\":\"the source checkout moved from commit $compiled_commit to $(git rev-parse HEAD | cut -c1-12)" "$ROOT/admit.err" &&
    grep -q '"recovery":"compile the plan again from this checkout' "$ROOT/admit.err"
assert_success $? 'admission names the moved source commit and how to recover'
git reset -q --hard HEAD~1
printf 'changed\n' >> expected.txt
"$HYDRA_BIN" workflow plan run "$ROOT/compiled.json" --accept "$digest" > /dev/null 2> "$ROOT/admit.err"
assert_failure $? 'stale source and inputs rejected before execution'
grep -q '"code":"source_changed"' "$ROOT/admit.err" && grep -q '"condition":"tracked_changes"' "$ROOT/admit.err" &&
    grep -q '"recovery":"commit or stash these changes in ' "$ROOT/admit.err"
assert_success $? 'admission of a changed checkout carries the compile diagnostics and their recovery'
"$HYDRA_BIN" workflow plan validate "$ROOT/plan.json" "$ROOT/policy.json" > "$ROOT/dirty-source.json"
assert_failure $? 'tracked source changes block validation'
grep -q '"condition":"tracked_changes"' "$ROOT/dirty-source.json" &&
    grep -q '"changed_paths":\["expected.txt"\]' "$ROOT/dirty-source.json" &&
    grep -q 'has 1 tracked change: expected.txt; .*commit or stash these changes in ' "$ROOT/dirty-source.json"
assert_success $? 'invalid source names the checkout, changed paths and recovery'
git checkout -- expected.txt
"$HYDRA_BIN" workflow plan run "$ROOT/compiled.json" --accept "$digest" > "$ROOT/run.out" 2> "$ROOT/run.err"
assert_success $? 'accepted plan completes through the existing workflow runtime'
run="$(sed -n '1p' "$ROOT/run.out")"
run_dir="$(find "$HYDRA_HOME/state/v2/projects" -type d -path "*/workflows/runs/$run" -print)"
"$HYDRA_BIN" workflow status "$run" --json > "$ROOT/status.json"
grep -q '"state":"succeeded"' "$ROOT/status.json"
assert_success $? 'existing status command reports completed plan'
grep -q '"verdict":"pass"' "$run_dir/delivery.json"
assert_success $? 'delivery has passing artifact-bound assessment'
cmp -s "$run_dir/steps/compose/attempt-1/artifacts/report" expected.txt
assert_success $? 'delivered bytes match independently checked expected contents'
"$HYDRA_BIN" workflow plan result "$run" > "$ROOT/result.json"
assert_success $? 'public result command verifies and returns the final deliverable'
# shellcheck source=/dev/null
. "$(dirname "$HYDRA_BIN")/../tests/fixture-tools.sh"
statistics_evidence "$HYDRA_BIN" "$run_dir" 0 verified
assert_success $? "independently verified timing reconciles with the native aggregate"
printf 'tampered\n' > "$run_dir/steps/compose/attempt-1/artifacts/report"
"$HYDRA_BIN" workflow plan result "$run" >/dev/null 2>&1
assert_failure $? 'result retrieval refuses corrupted sealed bytes despite recorded success'
cp expected.txt "$run_dir/steps/compose/attempt-1/artifacts/report"
"$HYDRA_BIN" workflow plan run "$ROOT/compiled.json" --accept "$digest" > /dev/null 2> "$ROOT/admit.err"
assert_failure $? 'new execution cannot reuse existing heads'
grep -q '"code":"branch_exists","message":"the spawn branch plan-smoke already exists in ' "$ROOT/admit.err" &&
    grep -q '"recovery":"give the spawn step an unused branch name' "$ROOT/admit.err"
assert_success $? 'admission names the spawn branch that already exists'
"$HYDRA_BIN" kill plan-smoke --force >/dev/null 2>&1
git branch -D plan-smoke >/dev/null 2>&1 || true
"$HYDRA_BIN" workflow plan run "$ROOT/compiled.json" --accept "$digest" > "$ROOT/durable.out" 2>/dev/null
assert_failure $? 'admission rejects retained durable head state after branch deletion'
if [ ! -s "$ROOT/durable.out" ]; then empty_status=0; else empty_status=1; fi
assert_success "$empty_status" 'durable head rejection creates no workflow run'
# shellcheck disable=SC1091
. "$REPO/tests/workflow_plan_statistics_cases.sh"
sed 's/"verdict":"pass"/"verdict":"fail"/' check.sh > "$ROOT/check.sh"
cp "$ROOT/check.sh" check.sh
git add check.sh && git commit -qm 'negative assessment fixture'
sed 's/plan-smoke/plan-negative/g' "$ROOT/plan.json" > "$ROOT/negative-plan.json"
"$HYDRA_BIN" workflow plan compile "$ROOT/negative-plan.json" "$ROOT/policy.json" "$ROOT/negative.json" > "$ROOT/compile.json"
digest="$(sed -n 's/.*"sha256":"\([a-f0-9]*\)".*/\1/p' "$ROOT/compile.json")"
"$HYDRA_BIN" workflow plan run "$ROOT/negative.json" --accept "$digest" > "$ROOT/negative.out" 2> "$ROOT/negative.err"
assert_failure $? 'zero-exit steps with a negative verdict do not count as delivery'
run="$(sed -n '1p' "$ROOT/negative.out")"
"$HYDRA_BIN" workflow status "$run" --json > "$ROOT/negative-status.json"
grep -q '"state":"failed"' "$ROOT/negative-status.json"
assert_success $? 'negative assessment makes the overall run fail'
negative_dir="$(find "$HYDRA_HOME/state/v2/projects" -type d -path "*/workflows/runs/$run" -print)"
# shellcheck source=/dev/null
. "$(dirname "$HYDRA_BIN")/../tests/fixture-tools.sh"
statistics_evidence "$HYDRA_BIN" "$negative_dir" 0 unverified
assert_success $? "negative verification remains missing in the eligible plan cohort"
grep -q '"step_id":"verify","state":"succeeded"' "$ROOT/negative-status.json"
assert_success $? 'negative verdict is evaluated after all child steps succeeded'
{
    printf '#!/bin/sh\nset -eu\n'
    printf 'touch "%s/compose-ready"\n' "$ROOT"
    printf 'while [ ! -f "%s/release" ]; do sleep 0.1; done\n' "$ROOT"
    # The generated script expands its own workflow environment at execution.
    # shellcheck disable=SC2016
    printf 'printf "Delivered report\\n" > "$HYDRA_WORKFLOW_OUTPUTS_DIR/report.txt"\n'
} > compose.sh
git add compose.sh && git commit -qm 'hold composition for projection integrity test'
for guard in graph limits; do
    rm -f "$ROOT/guard.json" "$ROOT/compose-ready" "$ROOT/release"
    sed "s/plan-smoke/plan-guard-$guard/g" "$ROOT/plan.json" > "$ROOT/guard-plan.json"
    "$HYDRA_BIN" workflow plan compile "$ROOT/guard-plan.json" "$ROOT/policy.json" "$ROOT/guard.json" > "$ROOT/compile.json"
    digest="$(sed -n 's/.*"sha256":"\([a-f0-9]*\)".*/\1/p' "$ROOT/compile.json")"
    "$HYDRA_BIN" workflow plan run "$ROOT/guard.json" --accept "$digest" > "$ROOT/guard.out" 2> "$ROOT/guard.err" &
    guard_pid=$!
    tries=0
    while [ ! -f "$ROOT/compose-ready" ] && [ "$tries" -lt 300 ]; do sleep 0.1; tries=$((tries + 1)); done
    if [ -f "$ROOT/compose-ready" ]; then barrier_status=0; else barrier_status=1; fi
    assert_success "$barrier_status" "composition reached the live $guard test barrier"
    run="$(sed -n '1p' "$ROOT/guard.out")"
    run_dir="$(find "$HYDRA_HOME/state/v2/projects" -type d -path "*/workflows/runs/$run" -print)"
    if [ "$guard" = graph ]; then
        sed 's/check.sh/unauthorized.sh/' "$run_dir/graph.tsv" > "$ROOT/graph.tsv"
        cp "$ROOT/graph.tsv" "$run_dir/graph.tsv"
    else
        printf '0\n' > "$run_dir/disk-mb"
    fi
    touch "$ROOT/release"
    wait "$guard_pid"
    assert_failure $? "runtime refuses $guard projections changed after admission"
    assert_equal recovery-required "$(cat "$run_dir/steps/verify/state")" "changed $guard cannot dispatch verification"
done
printf '\nTests: %s; Passed: %s; Failed: %s\n' "$test_count" "$pass_count" "$fail_count"
[ "$fail_count" -eq 0 ]
