# Native CLI and evidence tests

These C99 programs exercise the real Hydra binaries and public commands, using JSON-C (already a
fleet build dependency) for test data. `scripts/native-tests.mk` builds them under
`$(BUILD_DIR)/native-tests`; existing Make targets invoke them. Run Make from the
repository root. Assertions must remain enabled.

`support.c` owns subprocess capture, disposable Git fixtures, JSON assertions and
bounded child waits. `outcome_support.c` copies the actual `plan-example` binary
and `payload.sh` into each example source before its first Git commit. The tests
specify expected outcomes independently; they do not call the implementation's
analyzer or checker to derive expected answers. `test_plan_staged` uses a fixed
double of a public result and makes no claim about public acceptance.

## Running and evidence

Typical focused commands are `make test-plan-outcomes test-plan-staged`,
`make test-plan-inspection test-task-announce test-workflow-metrics`,
`make test-discovery test-enrollment`, and `make test-enrollment-ssh`.
`make test-workflow-contracts` runs the supervised contract cases. These tests use
throwaway repositories; operational project heads and hosts are not test targets.

The public staged runner retains its fixture, exact command log, stdout/stderr,
accepted run IDs, plan hashes and copied executable hashes:

```sh
make build/native-tests/test-plan-staged-public build-plan-example build-fleet build-plan-precompile
build/native-tests/test-plan-staged-public --case maximum --output build/staged-maximum.json
```

Other staged cases use the same `--case` option. Public runtime tests should be
coordinated with other Hydra qualification runs. Performance tests use synthetic
timings and a deliberately invalid-output measurement run; they do not establish
a speedup.

Accepted-fixture reuse and retention drivers require a real retained accepted
fixture. They copy it before mutation; their results distinguish accepted,
preserved, expired and rejected evidence. Discovery/enrollment test doubles are
native executables. The loopback SSH suite requires an available `sshd`,
`ssh-keygen` and permission to bind a local socket. Missing executables are
reported as a skip, not a successful real-SSH qualification; socket or server
setup failures fail the test.
