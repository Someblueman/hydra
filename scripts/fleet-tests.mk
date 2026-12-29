# Independent fleet acceptance cases. Build shared helpers before starting workers.
TEST_JOBS ?= 4
# Start the longest scenarios early so workers do not leave a long serial tail.
FLEET_CASES = shell-task-acceptance \
	t3-distributed \
	t2-headless \
	shell-placement \
	shell-workflow-plan-v3 \
	enrollment \
	plan-repair-combine \
	shell-agent-execution \
	plan-repair-pass \
	plan-repair-pass-plan-source-1-plan-repair-fault-1 \
	report-v2-1 \
	shell-workflow-plan \
	shell-workflow-plan-expansion \
	headless-1 \
	plan-repair-exhaust \
	plan-repair-same \
	plan-source-1 \
	plan-task-verdict-pass \
	dag-parallelism-1 \
	dag-crash-2 \
	shell-workflow-approval \
	discovery \
	dag-result-lost-1 \
	plan-source-dirty \
	plan-task-verdict-inconclusive \
	plan-task-verdict-stale-subject \
	plan-task-verdict-missing-coverage \
	native-workflow-contract-cases \
	plan-task-verdict-fail \
	plan-task-verdict-stale-validator \
	plan-repair-crash \
	dag-replay-1 \
	dag-lost-ack-1 \
	plan-task-verdict-crash \
	plan-task-verdict-bad-artifact \
	plan-task-verdict-changed-harness \
	dag-lost-ack-1-dag-fault-cancel \
	shell-workflow-data \
	dag-source-1-dag-source-tamper-1 \
	dag-lost-ack-1-dag-fault-dispatch \
	shell-headless-plan-adapter \
	dag-result-bad-1 \
	dag-lost-ack-1-dag-fault-key \
	dag-lost-ack-1-dag-fault-attempt \
	dag-lost-ack-1-dag-fault-placement \
	dag-lost-ack-1-dag-fault-cancel-offline \
	shell-fleet \
	shell-agent-auth \
	shell-agent-locate \
	shell-remote-agents \
	native-agent-recipes \
	native-plan \
	native-plan-expansion \
	shell-fleet-install \
	shell-task-package \
	native-fleet \
	native-workflow-schedule \
	native-agent-auth \
	native-agent-profile \
	native-workflow-data \
	plan-repair-pass-plan-repair-budget-1 \
	retention \
	workflow-metrics \
	plan-staged \
	native-task-package \
	native-remote-setup \
	shell-remote-setup \
	native-fleet-assets \
	native-fleet-edges \
	native-placement \
	shell-remote-provision \
	shell-remote-project \
	native-workflow-drive \
	native-workflow-steps \
	native-parallel \
	native-locks \
	native-schedule-slots \
	native-activity-coverage \
	native-shape

# Shell cases run through scripts/run-shell-test.sh like make test: private
# TMPDIR/TMUX_TMPDIR, no inherited TMUX, and native binaries from BUILD_DIR.
# These are also used by the shell cases; none may compile concurrently with a case.
FLEET_NATIVE_CASE_BINS = $(addprefix $(BUILD_DIR)/native-tests/,test-discovery test-enrollment test-enrollment-receiver test-retention test-workflow-task-metrics test-workflow-task-cohorts test-statistics-export test-plan-staged workflow-contract-cases discovery-ssh-fixture enrollment-ssh-fixture enrollment-receiver-fixture statistics-evidence)
.PHONY: fleet-test-build
fleet-test-build: build-fleet build-core build-tui build-test-fixture $(BUILD_DIR)/test-shell-exec build-plan-example build-plan-precompile $(FLEET_TEST_BINS) $(FLEET_NATIVE_CASE_BINS) $(BUILD_DIR)/test-statistics $(BUILD_DIR)/fixture-lock

test-fleet: fleet-test-build
	+@$(call run_parallel,$(TEST_JOBS),test-fleet-cases)

.PHONY: test-fleet-cases $(addprefix fleet-case-,$(FLEET_CASES))
# CI divides this same ordered inventory across two runners; local runs keep all cases.
FLEET_SHARD ?= all
ifeq ($(FLEET_SHARD),all)
FLEET_SELECTED_CASES = $(FLEET_CASES)
else ifeq ($(FLEET_SHARD),odd)
FLEET_SELECTED_CASES = $(shell printf '%s\n' $(FLEET_CASES) | awk 'NR % 2')
else ifeq ($(FLEET_SHARD),even)
FLEET_SELECTED_CASES = $(shell printf '%s\n' $(FLEET_CASES) | awk '!(NR % 2)')
else
$(error FLEET_SHARD must be all, odd or even)
endif
test-fleet-cases: $(addprefix fleet-case-,$(FLEET_SELECTED_CASES))

# t2-headless and t3-distributed run with tmux absent on the execution hosts; the
# loopback SSH variant is a separate make target (test-t3-distributed-ssh)
# because it needs an OpenSSH server.
fleet_case_shell = @$(FLEET_ENV) BUILD_DIR="$(abspath $(BUILD_DIR))" sh scripts/run-shell-test.sh "$(BUILD_DIR)/test-logs" "$@"
fleet_case_run = sh scripts/run-test.sh "$(BUILD_DIR)/test-logs" "$@"

$(addprefix fleet-case-,$(filter-out native-workflow-contract-cases,$(filter native-%,$(FLEET_CASES)))): fleet-case-native-%: $(BUILD_DIR)/test-%
	@$(fleet_case_run) env $(BUILD_DIR)/test-$*

fleet-case-native-workflow-contract-cases: build-fleet $(BUILD_DIR)/native-tests/workflow-contract-cases
	@$(fleet_case_run) env HYDRA_FLEET_BIN="$(abspath $(BUILD_DIR))/hydra-fleet" "$(BUILD_DIR)/native-tests/workflow-contract-cases" --runtime

FLEET_MAKE_CASES = discovery enrollment retention workflow-metrics plan-staged
$(addprefix fleet-case-,$(FLEET_MAKE_CASES)): fleet-case-%: fleet-test-build
	+@$(fleet_case_run) $(MAKE) test-$*

# Every other case is a shell suite: shell-<name> runs tests/test_<name>.sh,
# and the variants below name their suite and what they set for it.
$(addprefix fleet-case-,$(filter-out native-% $(FLEET_MAKE_CASES),$(FLEET_CASES))): fleet-case-%: fleet-test-build
	$(fleet_case_shell) tests/test_$(or $(FLEET_SUITE),$(subst -,_,$(patsubst shell-%,%,$*))).sh

fleet-case-dag-%: FLEET_SUITE = workflow_task
fleet-case-plan-%: FLEET_SUITE = workflow_plan_task
fleet-case-headless-1 fleet-case-report-v2-1: FLEET_SUITE = workflow_plan

fleet-case-dag-replay-1: FLEET_ENV = HYDRA_TEST_DAG_REPLAY=1
fleet-case-dag-lost-ack-1: FLEET_ENV = HYDRA_TEST_DAG_LOST_ACK=1
fleet-case-dag-result-lost-1: FLEET_ENV = HYDRA_TEST_DAG_RESULT_LOST=1
fleet-case-dag-result-bad-1: FLEET_ENV = HYDRA_TEST_DAG_RESULT_BAD=1
fleet-case-dag-parallelism-1: FLEET_ENV = HYDRA_TEST_DAG_PARALLELISM=1
fleet-case-dag-crash-2: FLEET_ENV = HYDRA_TEST_DAG_CRASH=2
fleet-case-dag-source-1-dag-source-tamper-1: FLEET_ENV = HYDRA_TEST_DAG_SOURCE=1 HYDRA_TEST_DAG_SOURCE_TAMPER=1
fleet-case-plan-source-1: FLEET_ENV = HYDRA_TEST_PLAN_SOURCE=1
fleet-case-plan-source-dirty: FLEET_ENV = HYDRA_TEST_PLAN_SOURCE=dirty
fleet-case-dag-lost-ack-1-dag-fault-dispatch: FLEET_ENV = HYDRA_TEST_DAG_LOST_ACK=1 HYDRA_TEST_DAG_FAULT="dispatch"
fleet-case-dag-lost-ack-1-dag-fault-key: FLEET_ENV = HYDRA_TEST_DAG_LOST_ACK=1 HYDRA_TEST_DAG_FAULT="key"
fleet-case-dag-lost-ack-1-dag-fault-attempt: FLEET_ENV = HYDRA_TEST_DAG_LOST_ACK=1 HYDRA_TEST_DAG_FAULT="attempt"
fleet-case-dag-lost-ack-1-dag-fault-placement: FLEET_ENV = HYDRA_TEST_DAG_LOST_ACK=1 HYDRA_TEST_DAG_FAULT="placement"
fleet-case-dag-lost-ack-1-dag-fault-cancel: FLEET_ENV = HYDRA_TEST_DAG_LOST_ACK=1 HYDRA_TEST_DAG_FAULT="cancel"
fleet-case-dag-lost-ack-1-dag-fault-cancel-offline: FLEET_ENV = HYDRA_TEST_DAG_LOST_ACK=1 HYDRA_TEST_DAG_FAULT="cancel-offline"
fleet-case-headless-1: FLEET_ENV = HYDRA_TEST_HEADLESS=1
fleet-case-plan-task-verdict-pass: FLEET_ENV = HYDRA_TEST_PLAN_TASK_VERDICT="pass"
fleet-case-plan-task-verdict-fail: FLEET_ENV = HYDRA_TEST_PLAN_TASK_VERDICT="fail"
fleet-case-plan-task-verdict-inconclusive: FLEET_ENV = HYDRA_TEST_PLAN_TASK_VERDICT="inconclusive"
fleet-case-plan-task-verdict-stale-subject: FLEET_ENV = HYDRA_TEST_PLAN_TASK_VERDICT="stale-subject"
fleet-case-plan-task-verdict-stale-validator: FLEET_ENV = HYDRA_TEST_PLAN_TASK_VERDICT="stale-validator"
fleet-case-plan-task-verdict-missing-coverage: FLEET_ENV = HYDRA_TEST_PLAN_TASK_VERDICT="missing-coverage"
fleet-case-plan-task-verdict-crash: FLEET_ENV = HYDRA_TEST_PLAN_TASK_VERDICT="crash"
fleet-case-plan-task-verdict-bad-artifact: FLEET_ENV = HYDRA_TEST_PLAN_TASK_VERDICT="bad-artifact"
fleet-case-plan-task-verdict-changed-harness: FLEET_ENV = HYDRA_TEST_PLAN_TASK_VERDICT="changed-harness"
fleet-case-plan-repair-pass-plan-repair-budget-1: FLEET_ENV = HYDRA_TEST_PLAN_REPAIR=pass HYDRA_TEST_PLAN_REPAIR_BUDGET=1
fleet-case-plan-repair-pass: FLEET_ENV = HYDRA_TEST_PLAN_REPAIR="pass"
fleet-case-plan-repair-exhaust: FLEET_ENV = HYDRA_TEST_PLAN_REPAIR="exhaust"
fleet-case-plan-repair-same: FLEET_ENV = HYDRA_TEST_PLAN_REPAIR="same"
fleet-case-plan-repair-crash: FLEET_ENV = HYDRA_TEST_PLAN_REPAIR="crash"
fleet-case-plan-repair-combine: FLEET_ENV = HYDRA_TEST_PLAN_REPAIR="combine"
fleet-case-plan-repair-pass-plan-source-1-plan-repair-fault-1: FLEET_ENV = HYDRA_TEST_PLAN_REPAIR=pass HYDRA_TEST_PLAN_SOURCE=1 HYDRA_TEST_PLAN_REPAIR_FAULT=1
fleet-case-report-v2-1: FLEET_ENV = HYDRA_TEST_REPORT_V2=1
