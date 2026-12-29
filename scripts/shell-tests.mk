# Independent shell acceptance cases. Each case receives a private tmux
# socket so fixed session names cannot collide across parallel workers.
SHELL_TEST_EXCLUDES = \
	tests/test_core.sh \
	tests/test_visualization.sh \
	tests/test_native_install.sh \
	tests/test_native_tui.sh \
	tests/test_native_tui_i4.sh \
	tests/test_fleet.sh \
	tests/test_fleet_shared_connection.sh \
	tests/test_fleet_install.sh \
	tests/test_task_package.sh \
	tests/test_task_acceptance.sh \
	tests/test_placement.sh \
	tests/test_workflow_plan_task.sh \
	tests/test_workflow_plan_v3.sh \
	tests/test_headless_plan_adapter.sh \
	tests/test_workflow_task.sh \
	tests/test_workflow_data.sh \
	tests/test_workflow_plan.sh \
	tests/test_workflow_plan_expansion.sh \
	tests/test_workflow_approval.sh \
	tests/test_agent_execution.sh \
	tests/test_agent_auth.sh \
	tests/test_agent_locate.sh \
	tests/test_remote_agents.sh \
	tests/test_remote_setup.sh \
	tests/test_remote_provision.sh \
	tests/test_remote_project.sh \
	tests/test_t2_headless.sh \
	tests/test_t3_distributed.sh \
	tests/test_bench_i1.sh \
	tests/test_u10_loopback.sh

SHELL_TEST_FILES = $(filter-out $(SHELL_TEST_EXCLUDES),$(wildcard tests/test_*.sh))
SHELL_TEST_NAMES = $(patsubst tests/test_%.sh,%,$(SHELL_TEST_FILES))
# Make starts prerequisites in order, so list the slowest cases first (as
# FLEET_CASES does) and let the short cases fill the remaining workers.
# Keep roughly ordered by measured duration; unlisted cases follow.
SHELL_TEST_SLOW = kill fleet_review workflow_run_heads workflow_runtime \
	admission_heads group_messaging plan_conversation workflow_result_review \
	plan_proposal plan_away_trouble plan_away epic_away epic epic_trouble agent_default plan_parallel plan_human plan_status plan_review plan_protect plan_permissions plan_rounds plan_push spawn_ux workflow_review_plan workflow_review operations \
	kill_all workflow_e2e verified_integration spawn_bootstrap merge_train \
	orphan_worktrees admission_execution integration_safety parallel \
	fixture_cleanup workflow_attention lifecycle workflow_review_bindings \
	json_output init_source_tree dashboard admission concurrent_headless_observation
SHELL_TEST_ORDER = $(filter $(SHELL_TEST_NAMES),$(SHELL_TEST_SLOW)) \
	$(filter-out $(SHELL_TEST_SLOW),$(SHELL_TEST_NAMES))

.PHONY: shell-tests $(addprefix shell-case-,$(SHELL_TEST_NAMES))
shell-tests: $(addprefix shell-case-,$(SHELL_TEST_ORDER))

$(BUILD_DIR)/test-shell-exec: tests/c/test_shell_exec.c | $(BUILD_DIR)
	$(Q)$(CC) $(CORE_CFLAGS) $(DEPFLAGS) $< -o $@

$(addprefix shell-case-,$(SHELL_TEST_NAMES)): shell-case-%: $(SHELL_TEST_PREREQS)
	@BUILD_DIR="$(abspath $(BUILD_DIR))" sh scripts/run-shell-test.sh "$(BUILD_DIR)/test-logs" "$@" "tests/test_$*.sh"

# The sh of macOS is bash 3.2, and its tools are not GNU's. These cases have
# failed there and passed on Linux; CI runs them on a Mac.
SHELL_TEST_MACOS = agent_reply agent_status agent_waiting epic_milestone goal lint phone_alerts phone_page plan_protect shell_runner wake
.PHONY: test-shell-macos
test-shell-macos: $(addprefix shell-case-,$(SHELL_TEST_MACOS))
