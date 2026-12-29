# Native independent PTY observers and fixtures.
$(BUILD_DIR)/fixture-lock: tests/fixture/lock.c
	@mkdir -p "$(@D)"
	$(Q)$(CC) -std=c99 -Wall -Wextra $(WERROR) -pedantic $(DEPFLAGS) $< -o $@

$(BUILD_DIR)/fixture-bundle $(BUILD_DIR)/fixture-epic: $(BUILD_DIR)/fixture-%: tests/fixture/%.c $(BUILD_DIR)/libhydra-fleet.a
	$(Q)$(CC) $(CORE_CFLAGS) $(FLEET_JSON_CFLAGS) $(DEPFLAGS) $< $(BUILD_DIR)/libhydra-fleet.a $(FLEET_JSON_LIB) -lm -o $@

# Support shared by many cases is compiled once (test_objects in the Makefile).
PTY_SUPPORT_OBJECTS = $(call test_objects,tests/kettle/pty_support.c tests/kettle/screen_support.c tests/kettle/fixture_support.c)
PTY_HYDRA_FIXTURE = $(call test_objects,tests/kettle/hydra_fixture.c)
PTY_NAMES = pty tui-panes program-pty statistics-pty fleet-controls fleet-recovery attached-pty attach-cycles output-fidelity terminal-restore interactive-loop plan-workspace plan-launch plan-conversation plan-assets workflow-controls runs-heads first-entry head-removal sign-in-recovery head-changes remote-setup responsive-reads refresh-cost onboarding typed-target
PTY_HYDRA = attached-pty attach-cycles output-fidelity terminal-restore interactive-loop plan-workspace plan-launch plan-conversation plan-assets workflow-controls runs-heads first-entry head-removal sign-in-recovery head-changes
PTY_BINS = $(addprefix $(BUILD_DIR)/native-tests/pty-,$(PTY_NAMES))
$(BUILD_DIR)/native-tests:
	$(Q)mkdir -p $@
$(foreach n,$(PTY_NAMES),$(eval $(BUILD_DIR)/native-tests/pty-$(n): $(call test_objects,tests/kettle/test_$(subst -,_,$(n)).c)))
$(addprefix $(BUILD_DIR)/native-tests/pty-,$(PTY_HYDRA)): $(PTY_HYDRA_FIXTURE)
$(BUILD_DIR)/native-tests/pty-fleet-recovery: $(call test_objects,tests/kettle/fleet_recovery_support.c)
$(addprefix $(BUILD_DIR)/native-tests/pty-,onboarding remote-setup): $(call test_objects,tests/kettle/fake_cli_support.c)
$(addprefix $(BUILD_DIR)/native-tests/pty-,tui-panes statistics-pty responsive-reads): $(call test_objects,tests/kettle/store_fixture.c)
$(addprefix $(BUILD_DIR)/native-tests/pty-,plan-workspace plan-launch plan-conversation plan-assets fleet-recovery): PTY_JSON_LIB = $(FLEET_JSON_LIB)
$(PTY_BINS): $(PTY_SUPPORT_OBJECTS) | $(BUILD_DIR)/native-tests
	$(Q)$(CC) $(CORE_CFLAGS) $(filter %.o,$^) $(PTY_JSON_LIB) -o $@
PTY_ATTACHED = attach-cycles attached-pty interactive-loop output-fidelity terminal-restore
PTY_PLAN = workflow-controls plan-launch runs-heads plan-conversation head-removal sign-in-recovery plan-workspace plan-assets first-entry head-changes
PTY_TUI = refresh-cost typed-target remote-setup onboarding responsive-reads
test-attached-pty: $(addprefix $(BUILD_DIR)/native-tests/pty-,$(PTY_ATTACHED))
test-plan-workspace: $(addprefix $(BUILD_DIR)/native-tests/pty-,$(PTY_PLAN))
test-tui-pty: $(addprefix $(BUILD_DIR)/native-tests/pty-,$(PTY_TUI))

# One program, through scripts/run-test.sh like every case that runs beside
# others: one line per case, and the log of one that fails. The lists above are
# longest first. A program run directly needs the UTF-8 locale its target sets.
.PHONY: $(addprefix pty-case-,$(PTY_NAMES))
# Every case but the two about the terminal library runs the control centre, and
# those with tests/kettle/hydra_fixture.c run Hydra itself, so that one case
# started alone neither lacks a program nor runs an old one.
$(addprefix pty-case-,$(filter-out pty program-pty,$(PTY_NAMES))): build-tui
$(addprefix pty-case-,$(PTY_HYDRA)): build-fleet
$(addprefix pty-case-,$(PTY_NAMES)): pty-case-%: $(BUILD_DIR)/native-tests/pty-%
	@BUILD_DIR="$(abspath $(BUILD_DIR))" sh scripts/run-test.sh "$(BUILD_DIR)/test-logs" "$@" "$<"

NATIVE_TEST_NAMES = statistics-export task-announce retention workflow-task-metrics workflow-task-cohorts plan-inspection plan-evaluate plan-reuse-invalidation retention-accepted discovery enrollment enrollment-receiver enrollment-ssh plan-patterns plan-manifest plan-staged research-outcome performance-outcome plan-staged-public remote-setup-ssh
NATIVE_TEST_BINS = $(addprefix $(BUILD_DIR)/native-tests/test-,$(NATIVE_TEST_NAMES)) $(BUILD_DIR)/native-tests/workflow-contract-cases
native_objects = $(call test_objects,$(addprefix tests/native/,$(1)))
$(foreach n,$(NATIVE_TEST_NAMES),$(eval $(BUILD_DIR)/native-tests/test-$(n): $(call native_objects,test_$(subst -,_,$(n)).c)))
$(addprefix $(BUILD_DIR)/native-tests/test-,plan-reuse-invalidation retention-accepted): $(call native_objects,accepted_fixture.c)
$(addprefix $(BUILD_DIR)/native-tests/test-,plan-inspection plan-evaluate): $(call native_objects,plan_fixture.c)
$(BUILD_DIR)/native-tests/workflow-contract-cases: $(call native_objects,workflow_contract_cases.c contracts_data.c contracts_plan.c contracts_runtime.c)
$(NATIVE_TEST_BINS): $(call native_objects,support.c) $(BUILD_DIR)/libhydra-fleet.a | $(BUILD_DIR)/native-tests
	$(Q)$(CC) $(CORE_CFLAGS) $(filter %.o,$^) $(BUILD_DIR)/libhydra-fleet.a $(FLEET_JSON_LIB) -lm -o $@
test-statistics-export: $(BUILD_DIR)/native-tests/test-statistics-export
test-workflow-contracts: $(BUILD_DIR)/native-tests/workflow-contract-cases
test-task-announce: $(BUILD_DIR)/native-tests/test-task-announce
test-retention: $(BUILD_DIR)/native-tests/test-retention
test-workflow-metrics: $(BUILD_DIR)/native-tests/test-workflow-task-metrics
test-workflow-metrics: $(BUILD_DIR)/native-tests/test-workflow-task-cohorts
test-workflow-metrics: $(BUILD_DIR)/native-tests/test-statistics-export
test-plan-inspection: $(BUILD_DIR)/native-tests/test-plan-inspection $(BUILD_DIR)/native-tests/test-plan-evaluate
test-plan-reuse: $(BUILD_DIR)/native-tests/test-plan-reuse-invalidation $(BUILD_DIR)/native-tests/test-retention-accepted

$(BUILD_DIR)/native-tests/test-discovery: $(call native_objects,discovery_progress.c discovery_live.c)
$(BUILD_DIR)/native-tests/test-enrollment: $(call native_objects,enrollment_batch.c enrollment_packages.c enrollment_revocation.c)
NATIVE_FIXTURES = $(addprefix $(BUILD_DIR)/native-tests/,discovery-ssh-fixture enrollment-ssh-fixture enrollment-loopback-fixture)
$(BUILD_DIR)/native-tests/discovery-ssh-fixture: $(call native_objects,discovery_ssh_fixture.c)
$(BUILD_DIR)/native-tests/enrollment-ssh-fixture: $(call native_objects,enrollment_ssh_fixture.c)
$(NATIVE_FIXTURES): $(call native_objects,support.c) $(BUILD_DIR)/libhydra-fleet.a | $(BUILD_DIR)/native-tests
	$(Q)$(CC) $(CORE_CFLAGS) $(filter %.o,$^) $(BUILD_DIR)/libhydra-fleet.a $(FLEET_JSON_LIB) -lm -o $@
$(BUILD_DIR)/native-tests/enrollment-receiver-fixture: tests/native/enrollment_receiver_fixture.c | $(BUILD_DIR)/native-tests
	$(Q)$(CC) $(CORE_CFLAGS) $(DEPFLAGS) $< -o $@
test-discovery: $(BUILD_DIR)/native-tests/test-discovery $(BUILD_DIR)/native-tests/discovery-ssh-fixture
test-enrollment: $(BUILD_DIR)/native-tests/test-enrollment $(BUILD_DIR)/native-tests/test-enrollment-receiver $(BUILD_DIR)/native-tests/enrollment-ssh-fixture $(BUILD_DIR)/native-tests/enrollment-receiver-fixture

$(BUILD_DIR)/native-tests/enrollment-loopback-fixture: $(call native_objects,enrollment_loopback_fixture.c)
test-enrollment-ssh: $(BUILD_DIR)/native-tests/test-enrollment-ssh $(BUILD_DIR)/native-tests/enrollment-loopback-fixture $(BUILD_DIR)/native-tests/enrollment-receiver-fixture
test-remote-setup-ssh: $(BUILD_DIR)/native-tests/test-remote-setup-ssh

OUTCOME_TEST_BINS = $(addprefix $(BUILD_DIR)/native-tests/test-,plan-patterns plan-manifest plan-staged research-outcome performance-outcome plan-staged-public)
$(OUTCOME_TEST_BINS): $(call native_objects,outcome_support.c)
test-plan-outcomes: build-plan-example $(addprefix $(BUILD_DIR)/native-tests/test-,plan-patterns performance-outcome research-outcome plan-manifest)
test-plan-staged: build-plan-example $(BUILD_DIR)/native-tests/test-plan-staged
test-plan-staged-public: build-plan-example $(BUILD_DIR)/native-tests/test-plan-staged-public
$(BUILD_DIR)/native-tests/test-performance-outcome: $(call native_objects,performance_fixture.c)
