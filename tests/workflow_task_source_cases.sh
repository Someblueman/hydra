#!/bin/sh
# The record of the producer's dispatch changes before the consumer uses it:
# the producer itself changes it, once Hydra has read it.
workflow_source_fault_setup() {
    : "${fixture:?}"
    cat > "$fixture/change-dispatch" <<FAULT
#!/bin/sh
set -eu
for dispatch in "$HYDRA_HOME"/state/v2/projects/*/workflows/runs/*/steps/produce/attempt-1/remote/dispatch.json; do
    sed 's/"submission_key":"[a-f0-9]*"/"submission_key":"0000000000000000000000000000000000000000000000000000000000000000"/' "\$dispatch" > "\$dispatch.changed"
    ! cmp -s "\$dispatch" "\$dispatch.changed"
    mv "\$dispatch.changed" "\$dispatch"
    if command -v sha256sum >/dev/null 2>&1; then digest="\$(sha256sum "\$dispatch")"; else digest="\$(shasum -a 256 "\$dispatch")"; fi
    printf '%s' "\${digest%% *}" > "\${dispatch%/*}/dispatch-sha256"
done
FAULT
    printf 'sh "%s"\n' "$fixture/change-dispatch" >> produce.sh
}
workflow_source_fault_assert() {
    : "${run_code:?}" "${run_dir:?}"
    [ "$run_code" != 0 ]
    [ "$(cat "$run_dir/state")" = recovery-required ]
    [ ! -d "$run_dir/steps/consume/attempt-1/remote" ]
    [ "$(find "$HYDRA_HOME/fleet/tasks" -name acceptance.json | wc -l | tr -d ' ')" = 1 ]
    passed=1
    export passed
    printf 'Task Git handoff: altered producer dispatch key blocks consumer before acceptance\n'
}
