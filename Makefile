# Makefile for Hydra
# POSIX-compliant build and lint tasks

.PHONY: all lint test test-fast test-all clean install uninstall test-install test-native-install smoke-onboarding \
	dev-setup bench-tui build-core build-tui test-c test-tui test-tui-pty test-parity sanitize-core sanitize-tui \
	sanitize package-core package-tui help

CC ?= cc
AR ?= ar
CFLAGS ?= -O2
# Warnings are errors for developers and CI. A build on a user's machine
# (install.sh) passes WERROR= so a newer compiler's new warning cannot break it.
WERROR ?= -Werror
CORE_CFLAGS = $(CFLAGS) -std=c99 -Wall -Wextra $(WERROR) -pedantic -Isrc
BUILD_DIR ?= build
# One spelling for one directory. The dependency files name their targets as they
# were built, so with `build` and its absolute path in turn make would take each
# other's programs for up to date.
override BUILD_DIR := $(patsubst $(CURDIR)/%,%,$(abspath $(BUILD_DIR)))
# $(call run_parallel,<jobs>,<goals>): the goals side by side in a sub-make. Under
# a caller's own `make -j` they take their workers from it.
run_parallel = case "$(MAKEFLAGS)" in \
	*jobserver*) $(MAKE) --no-print-directory $(2) ;; \
	*) $(MAKE) --no-print-directory -j$(1) $(2) ;; \
	esac
# Compile commands are shown with V=1; a failing one shows its diagnostics and
# its target either way.
Q = $(if $(V),,@)
# $(RUN_CASE) <name> <command>...: one line per case, and the end of the log of one
# that fails. All its output stays in $(BUILD_DIR)/test-logs/<name>.log.
RUN_CASE = sh scripts/run-test.sh "$(BUILD_DIR)/test-logs"
# Writes the headers a compile read to <target>.d, which make reads at its next
# start: no header list is kept by hand. For a recipe that compiles one source.
DEPFLAGS = -MMD -MP -MF $@.d -MT $@
# Test and example sources that are linked with others compile to an object of
# their own, since one compile writes one dependency file.
test_objects = $(patsubst %.c,$(BUILD_DIR)/test-support/%.o,$(1))
# Terminal cases wait on timers far more than they compute, so more of them run
# at once than there are processors.
PTY_JOBS ?= 8
# Build and analysis share recursive discovery so domain directories cannot
# silently omit native sources from the quality gate.
# Expanded here, once: with `=` make would run the search at every use.
NATIVE_SOURCES := $(shell find src -type f -name '*.c' | LC_ALL=C sort)
# Named in prerequisite lists below, which make expands as it reads them.
# src/kettle/tools holds standalone programs with their own main(); they
# link the library but are never part of it.
KETTLE_SOURCES = $(filter-out src/kettle/tools/%,$(filter src/kettle/%.c,$(NATIVE_SOURCES)))
# Shared code is compiled once per BUILD_DIR. Tests and examples link these
# objects (kettle through its archive) instead of recompiling the sources.
KETTLE_HEADERS = $(wildcard src/kettle/*.h src/kettle/*.inc)
KETTLE_OBJECTS = $(patsubst src/kettle/%.c,$(BUILD_DIR)/kettle/%.o,$(KETTLE_SOURCES))
KETTLE_LIB = $(BUILD_DIR)/libkettle.a
CORE_STATS_SOURCES = src/hydra_statistics.c src/hydra_statistics_metrics.c src/hydra_statistics_cohorts.c src/hydra_statistics_export.c src/hydra_statistics_export_cohorts.c src/hydra_statistics_cli.c src/hydra_usage.c
CORE_STATS_OBJECTS = $(patsubst src/%.c,$(BUILD_DIR)/%.o,$(CORE_STATS_SOURCES))
TUI_DATA_OBJECTS = $(BUILD_DIR)/hydra_statistics.o $(BUILD_DIR)/hydra_statistics_metrics.o $(BUILD_DIR)/hydra_statistics_cohorts.o
STATS_EXPORT_OBJECTS = $(TUI_DATA_OBJECTS) $(BUILD_DIR)/hydra_statistics_export.o $(BUILD_DIR)/hydra_statistics_export_cohorts.o
SANITIZER_FLAGS ?= $(shell if [ "$$(uname -s)" = Darwin ]; then printf '%s' '-fsanitize=undefined'; else printf '%s' '-fsanitize=address,undefined'; fi)

# Sanitizer diagnostics must fail a case even when its output is captured.
export UBSAN_OPTIONS ?= halt_on_error=1

# hydra-tui draws Unicode only when the locale's character set is UTF-8 and
# falls back to ASCII glyphs otherwise; the TUI and PTY suites compare the
# Unicode frames. A caller's UTF-8 locale is kept. Under any other locale these
# targets run with LC_ALL set to the first installed of C.UTF-8 and en_US.UTF-8
# (macOS releases without C.UTF-8); with neither installed nothing changes.
TUI_TEST_LOCALE := $(shell if [ "$$(locale charmap 2>/dev/null)" != UTF-8 ]; then locale -a 2>/dev/null | awk '{ name = tolower($$0); sub(/utf-8$$/, "utf8", name) } name == "c.utf8" { c = $$0 } name == "en_us.utf8" { e = $$0 } END { print (c != "" ? c : e) }'; fi)
TUI_TEST_TARGETS = test-tui test-tui-pty test-tui-smoke test-statistics test-program-pty test-workspace-pty \
	test-attached-pty test-plan-workspace test-fleet-controls test-fleet-recovery test-visualization
ifneq ($(TUI_TEST_LOCALE),)
$(TUI_TEST_TARGETS): export LC_ALL := $(TUI_TEST_LOCALE)
endif

# Installation prefix (no root required when writable)
PREFIX ?= /usr/local
DESTDIR ?=

all: lint

lint:
	@sh scripts/lint-shell.sh
	@sh scripts/lint-extra.sh
	@sh scripts/lint-function-env.sh $(wildcard tests/*.sh scripts/*.sh) install.sh uninstall.sh get-hydra.sh
	@sh scripts/check-fleet-assets.sh release/fleet-assets.tsv
	@$(MAKE) --no-print-directory quality-c-calls
	@sh tests/check_tmux_calls_cases.sh
	@sh scripts/check-tmux-calls.sh src
	@echo "All checks passed!"

# The limit on C calls that lose text or a reason in silence; needs no compiler.
C_CALLS_BASELINE = docs/quality/c-calls.tsv
.PHONY: quality-c-calls quality-c-calls-update
quality-c-calls:
	@sh tests/quality_c_calls_cases.sh
	@sh scripts/quality-c-calls.sh $(C_CALLS_BASELINE) $(NATIVE_SOURCES)

quality-c-calls-update:
	@sh scripts/quality-c-calls.sh --update $(C_CALLS_BASELINE) $(NATIVE_SOURCES)

# Run CLI shell tests with their native structured-data fixture helpers.
# Every shell case runs through scripts/run-shell-test.sh, which exports these
# binaries from BUILD_DIR (never ./build) and gives the case private temp/tmux dirs.
SHELL_TEST_PREREQS = build-fleet build-tui build-core build-test-fixture $(BUILD_DIR)/fixture-lock $(BUILD_DIR)/fixture-bundle $(BUILD_DIR)/fixture-epic $(BUILD_DIR)/native-tests/statistics-evidence $(BUILD_DIR)/test-statistics $(BUILD_DIR)/test-shell-exec
test: $(SHELL_TEST_PREREQS)
	@echo "Running tests..."
	+@$(call run_parallel,$(TEST_JOBS),shell-tests)

# Run one shell test file the way make test does: make test-one T=kill
# (T may also be test_kill or tests/test_kill.sh). The case log is printed.
.PHONY: test-one
test-one: $(SHELL_TEST_PREREQS)
	@name="$(T)"; name="$${name#tests/}"; name="$${name#test_}"; name="$${name%.sh}"; \
	if [ -z "$$name" ] || [ ! -f "tests/test_$$name.sh" ]; then \
		echo "usage: make test-one T=<name>   (runs tests/test_<name>.sh)" >&2; exit 2; \
	fi; \
	BUILD_DIR="$(abspath $(BUILD_DIR))" sh scripts/run-shell-test.sh "$(BUILD_DIR)/test-logs" "test-one-$$name" "tests/test_$$name.sh" && \
		cat "$(BUILD_DIR)/test-logs/test-one-$$name.log"

# Where a command is: its function and the tests that run it. All commands, or
# with C=<name> that one with each of its words.
.PHONY: command-index
command-index:
	@sh scripts/command-index.sh $(C)

# Group-writable umask lane (Ubuntu's default 002): Hydra state stays private
# and readers keep refusing shared state, while worktrees follow the umask.
UMASK_FLEET_CASES = dag-crash-2 dag-parallelism-1
.PHONY: test-umask
test-umask: fleet-test-build
	@umask 002 && $(MAKE) test-fast
	@umask 002 && $(MAKE) $(addprefix fleet-case-,$(UMASK_FLEET_CASES))
	@umask 002 && $(MAKE) test-one T=umask_state

# The token usage helper. It only reads.
build-core: $(BUILD_DIR)/hydra-core

build-tui: $(BUILD_DIR)/hydra-tui

.PHONY: test-kettle example-kettle example-workspace example-counter example-themes example-components example-gallery test-workspace-pty test-program-pty test-visualization sanitize-workspace
test-visualization: build-tui test-kettle $(BUILD_DIR)/test-statistics
	BUILD_DIR="$(abspath $(BUILD_DIR))" sh tests/test_visualization.sh
# Kettle is compiled once (the $(BUILD_DIR)/kettle/%.o rule below) and archived.
# Its tests and examples link the archive, so each takes only the members it
# references; hydra-tui does the same.
$(KETTLE_LIB): $(KETTLE_OBJECTS)
	$(Q)rm -f $@
	$(Q)$(AR) rcs $@ $(KETTLE_OBJECTS)

# One translation unit per binary (an example's test #includes its example).
# The compiler writes $@.d, so every header, .inc and included .c is tracked;
# the recipe therefore compiles only the first .c prerequisite, the source named
# on the lines below (the $@.d files are read after them).
KETTLE_UNIT_TESTS = kettle kettle-present kettle-style kettle-draw kettle-effects kettle-markdown kettle-unicode kettle-terminal kettle-input kettle-keymap kettle-program kettle-components kettle-widgets kettle-textarea
KETTLE_EXAMPLE_TESTS = $(addprefix $(BUILD_DIR)/test-kettle-,counter themes components-example gallery)
KETTLE_EXAMPLE_BINS = $(addprefix $(BUILD_DIR)/kettle-,example counter themes components gallery)
KETTLE_LINKED_BINS = $(addprefix $(BUILD_DIR)/test-,$(KETTLE_UNIT_TESTS)) $(KETTLE_EXAMPLE_TESTS) $(KETTLE_EXAMPLE_BINS) $(BUILD_DIR)/kettle-program-fixture
KETTLE_TEST_BINS = $(addprefix $(BUILD_DIR)/test-,$(KETTLE_UNIT_TESTS)) $(BUILD_DIR)/test-kettle-workspace $(KETTLE_EXAMPLE_TESTS)

$(foreach n,$(KETTLE_UNIT_TESTS),$(eval $(BUILD_DIR)/test-$(n): tests/c/test_$(subst -,_,$(n)).c))
# The counter, themes and components examples' own tests, written with the headless driver.
$(BUILD_DIR)/test-kettle-counter: examples/counter_test.c
$(BUILD_DIR)/test-kettle-themes: examples/themes_test.c
$(BUILD_DIR)/test-kettle-components-example: examples/components_test.c
$(BUILD_DIR)/kettle-example: examples/kettle.c
$(BUILD_DIR)/kettle-counter: examples/counter.c
$(BUILD_DIR)/kettle-themes: examples/themes.c
$(BUILD_DIR)/kettle-components: examples/components.c
$(BUILD_DIR)/test-kettle-gallery: examples/gallery_test.c
$(BUILD_DIR)/kettle-gallery: examples/gallery.c
# A runtime application driven on real PTYs by tests/kettle/test_program_pty.c.
$(BUILD_DIR)/kettle-program-fixture: tests/kettle/program_fixture.c
$(KETTLE_EXAMPLE_TESTS) $(KETTLE_EXAMPLE_BINS): KETTLE_INCLUDES = -Isrc/kettle

$(KETTLE_LINKED_BINS): $(KETTLE_LIB) | $(BUILD_DIR)
	$(Q)$(CC) $(CORE_CFLAGS) $(KETTLE_INCLUDES) -MMD -MP -MF $@.d -MT $@ $(firstword $(filter %.c,$^)) $(KETTLE_LIB) -o $@

# workspace.c stands alone: this case links that one object, not the archive.
$(BUILD_DIR)/test-kettle-workspace: tests/c/test_kettle_workspace.c $(BUILD_DIR)/kettle/workspace.o
	$(Q)$(CC) $(CORE_CFLAGS) -MMD -MP -MF $@.d -MT $@ tests/c/test_kettle_workspace.c $(BUILD_DIR)/kettle/workspace.o -o $@

$(BUILD_DIR)/kettle-workspace: $(call test_objects,examples/workspace.c examples/workspace_view.c examples/workspace_input.c) $(KETTLE_LIB)
	$(Q)$(CC) $(CORE_CFLAGS) $^ -o $@

-include $(KETTLE_EXAMPLE_BINS:%=%.d) $(BUILD_DIR)/kettle-program-fixture.d

test-kettle: $(KETTLE_TEST_BINS)
	@for test in $^; do $(RUN_CASE) "$${test##*/}" "$$test" || exit 1; done

test-program-pty pty-case-program-pty: $(BUILD_DIR)/kettle-program-fixture $(BUILD_DIR)/kettle-components
test-program-pty: pty-case-program-pty

$(BUILD_DIR)/test-workspace-child: tests/c/test_workspace_child.c | $(BUILD_DIR)
	$(Q)$(CC) $(CORE_CFLAGS) $(DEPFLAGS) tests/c/test_workspace_child.c -o $@

pty-case-pty: example-workspace $(BUILD_DIR)/test-workspace-child
pty-case-tui-panes: build-tui
test-workspace-pty: pty-case-program-pty pty-case-pty pty-case-tui-panes

$(BUILD_DIR)/test-statistics: tests/c/test_statistics.c $(TUI_DATA_OBJECTS) | $(BUILD_DIR)
	$(Q)$(CC) $(CORE_CFLAGS) $(DEPFLAGS) tests/c/test_statistics.c $(TUI_DATA_OBJECTS) -o $@

.PHONY: test-statistics
pty-case-statistics-pty: build-tui
test-statistics: $(BUILD_DIR)/test-statistics pty-case-statistics-pty
	@$(RUN_CASE) test-statistics $(BUILD_DIR)/test-statistics

.PHONY: examples
examples: example-kettle example-counter example-themes example-components example-gallery example-workspace
example-workspace: $(BUILD_DIR)/kettle-workspace

example-kettle: $(BUILD_DIR)/kettle-example

example-counter: $(BUILD_DIR)/kettle-counter

example-themes: $(BUILD_DIR)/kettle-themes
example-gallery: $(BUILD_DIR)/kettle-gallery

example-components: $(BUILD_DIR)/kettle-components

$(BUILD_DIR):
	$(Q)mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/libhydra.o: src/libhydra.c | $(BUILD_DIR)
	$(Q)$(CC) $(CORE_CFLAGS) $(DEPFLAGS) -c src/libhydra.c -o $@

$(BUILD_DIR)/libhydra.a: $(BUILD_DIR)/libhydra.o
	$(Q)$(AR) rcs $@ $<

# The statistics sources are compiled once and shared by hydra-core, hydra-tui
# and both statistics tests.
$(CORE_STATS_OBJECTS): $(BUILD_DIR)/%.o: src/%.c | $(BUILD_DIR)
	$(Q)$(CC) $(CORE_CFLAGS) -MMD -MP -c $< -o $@

$(BUILD_DIR)/hydra-core: src/hydra_core.c $(CORE_STATS_OBJECTS) $(BUILD_DIR)/libhydra.a
	$(Q)$(CC) $(CORE_CFLAGS) $(DEPFLAGS) src/hydra_core.c $(CORE_STATS_OBJECTS) $(BUILD_DIR)/libhydra.a -o $@

$(BUILD_DIR)/test-statistics-export: tests/c/test_statistics_export.c $(STATS_EXPORT_OBJECTS) $(BUILD_DIR)/libhydra.a | $(BUILD_DIR)
	$(Q)$(CC) $(CORE_CFLAGS) $(DEPFLAGS) tests/c/test_statistics_export.c $(STATS_EXPORT_OBJECTS) $(BUILD_DIR)/libhydra.a -o $@

.PHONY: test-statistics-export
test-statistics-export: build-core $(BUILD_DIR)/test-statistics-export
	@$(RUN_CASE) test-statistics-export $(BUILD_DIR)/test-statistics-export
	@$(RUN_CASE) test-statistics-export-native "$(BUILD_DIR)/native-tests/test-statistics-export" $(BUILD_DIR)/hydra-core

# Sources of test programs and examples that are linked with others. Those that
# read JSON-C name it here, so the others build without pkg-config.
TEST_JSON_SOURCES = tests/native/% tests/fixture/% examples/planning/% \
	tests/kettle/fleet_recovery_support.c $(addprefix tests/kettle/test_,plan_workspace.c plan_launch.c plan_conversation.c plan_assets.c fleet_recovery.c)
$(BUILD_DIR)/test-support/%.o: %.c
	@mkdir -p "$(@D)"
	$(Q)$(CC) $(CORE_CFLAGS) $(if $(filter examples/workspace%,$<),-Isrc/kettle) $(if $(filter $(TEST_JSON_SOURCES),$<),$(FLEET_JSON_CFLAGS)) $(DEPFLAGS) -c $< -o $@
-include $(wildcard $(BUILD_DIR)/test-support/*/*.d $(BUILD_DIR)/test-support/*/*/*.d $(BUILD_DIR)/test-support/*/*/*/*.d)
# Objects and programs built with DEPFLAGS.
-include $(wildcard $(BUILD_DIR)/libhydra.o.d $(BUILD_DIR)/hydra-core.d $(BUILD_DIR)/test-*.d $(BUILD_DIR)/kettle-cells.d $(BUILD_DIR)/fixture-*.d $(BUILD_DIR)/native-tests/*.d)

TUI_SOURCES = $(filter src/tui/%.c,$(NATIVE_SOURCES))
# What hydra-tui and hydra-fleet share: text helpers and the tmux commands.
TEXT_OBJECT = $(BUILD_DIR)/hydra_text.o
TMUX_OBJECT = $(BUILD_DIR)/hydra_tmux.o
TUI_OBJECTS = $(patsubst src/tui/%.c,$(BUILD_DIR)/tui/%.o,$(TUI_SOURCES)) $(TEXT_OBJECT) $(TMUX_OBJECT)

$(TEXT_OBJECT) $(TMUX_OBJECT): $(BUILD_DIR)/%.o: src/%.c | $(BUILD_DIR)
	$(Q)$(CC) $(CORE_CFLAGS) -MMD -MP -c $< -o $@

$(BUILD_DIR)/tui/%.o: src/tui/%.c
	@mkdir -p "$(@D)"
	$(Q)$(CC) $(CORE_CFLAGS) -MMD -MP -c $< -o $@

$(BUILD_DIR)/kettle/%.o: src/kettle/%.c
	@mkdir -p "$(@D)"
	$(Q)$(CC) $(CORE_CFLAGS) -MMD -MP -c $< -o $@

# Linking the archive rather than every object leaves out kettle code the app
# never references (unused components, the headless test driver).
$(BUILD_DIR)/hydra-tui: $(TUI_OBJECTS) $(TUI_DATA_OBJECTS) $(KETTLE_LIB)
	$(Q)$(CC) $(CORE_CFLAGS) $(TUI_OBJECTS) $(TUI_DATA_OBJECTS) $(KETTLE_LIB) -o $@

-include $(TUI_OBJECTS:.o=.d) $(KETTLE_OBJECTS:.o=.d) $(CORE_STATS_OBJECTS:.o=.d)

$(BUILD_DIR)/test-libhydra: tests/c/test_libhydra.c $(BUILD_DIR)/libhydra.a
	$(Q)$(CC) $(CORE_CFLAGS) $(DEPFLAGS) tests/c/test_libhydra.c $(BUILD_DIR)/libhydra.a -o $@

$(BUILD_DIR)/test-tui-pty: tests/c/test_tui_pty.c $(KETTLE_OBJECTS) | $(BUILD_DIR)
	$(Q)$(CC) $(CORE_CFLAGS) $(DEPFLAGS) tests/c/test_tui_pty.c $(KETTLE_OBJECTS) -o $@

$(BUILD_DIR)/test-hydra-text: tests/c/test_hydra_text.c $(TEXT_OBJECT)
	$(Q)$(CC) $(CORE_CFLAGS) $(DEPFLAGS) tests/c/test_hydra_text.c $(TEXT_OBJECT) -o $@

$(BUILD_DIR)/test-hydra-tmux: tests/c/test_hydra_tmux.c $(TMUX_OBJECT) $(TEXT_OBJECT)
	$(Q)$(CC) $(CORE_CFLAGS) $(DEPFLAGS) tests/c/test_hydra_tmux.c $(TMUX_OBJECT) $(TEXT_OBJECT) -o $@

test-c: $(BUILD_DIR)/test-libhydra $(BUILD_DIR)/test-hydra-text $(BUILD_DIR)/test-hydra-tmux
	@$(RUN_CASE) test-libhydra $(BUILD_DIR)/test-libhydra
	@$(RUN_CASE) test-hydra-text $(BUILD_DIR)/test-hydra-text
	@$(RUN_CASE) test-hydra-tmux $(BUILD_DIR)/test-hydra-tmux

# The loop runs over a model the test builds by hand: no state store is read
# (tests/c/tui_no_snapshot.c takes the place of the snapshot).
$(BUILD_DIR)/test-tui-input: $(call test_objects,tests/c/test_tui_input.c tests/c/tui_no_snapshot.c) $(KETTLE_OBJECTS) $(TUI_DATA_OBJECTS) $(filter-out $(BUILD_DIR)/tui/main.o $(BUILD_DIR)/tui/snapshot.o,$(TUI_OBJECTS))
	$(Q)$(CC) $(CORE_CFLAGS) $^ -o $@

$(BUILD_DIR)/test-tui-epics: $(call test_objects,tests/c/test_tui_epics.c tests/c/tui_no_snapshot.c) $(KETTLE_OBJECTS) $(TUI_DATA_OBJECTS) $(filter-out $(addprefix $(BUILD_DIR)/tui/,main.o snapshot.o epics.o),$(TUI_OBJECTS))
	$(Q)$(CC) $(CORE_CFLAGS) $^ -o $@

$(BUILD_DIR)/test-tui-wakes: $(call test_objects,tests/c/test_tui_wakes.c tests/c/tui_no_snapshot.c) $(KETTLE_OBJECTS) $(TUI_DATA_OBJECTS) $(filter-out $(addprefix $(BUILD_DIR)/tui/,main.o snapshot.o wakes.o),$(TUI_OBJECTS))
	$(Q)$(CC) $(CORE_CFLAGS) $^ -o $@

# Includes the sources whose dialogs and commands it stands in for.
TUI_HELD = actions inbox inbox_repairs commands task_start plan_decide
$(BUILD_DIR)/test-tui-held: $(call test_objects,tests/c/test_tui_held.c tests/c/tui_no_snapshot.c) $(KETTLE_OBJECTS) $(TUI_DATA_OBJECTS) $(filter-out $(addprefix $(BUILD_DIR)/tui/,main.o snapshot.o $(TUI_HELD:%=%.o)),$(TUI_OBJECTS))
	$(Q)$(CC) $(CORE_CFLAGS) $^ -o $@

$(BUILD_DIR)/test-tui-actions: tests/c/test_tui_actions.c $(KETTLE_OBJECTS) $(TUI_DATA_OBJECTS) $(filter-out $(BUILD_DIR)/tui/main.o $(BUILD_DIR)/tui/actions.o $(BUILD_DIR)/tui/action_capture.o,$(TUI_OBJECTS))
	$(Q)$(CC) $(CORE_CFLAGS) $(DEPFLAGS) $< $(filter %.o,$^) -o $@

# These two link only the named app objects, already compiled for hydra-tui.
TUI_PLANNING_OBJECTS = $(addprefix $(BUILD_DIR)/tui/,task_name.o plan_diagnostics.o plan_summary.o plan_draft.o setup_json.o) $(TEXT_OBJECT)
$(BUILD_DIR)/test-tui-planning: tests/c/test_tui_planning.c $(TUI_PLANNING_OBJECTS)
	$(Q)$(CC) $(CORE_CFLAGS) -MMD -MP -MF $@.d -MT $@ tests/c/test_tui_planning.c $(TUI_PLANNING_OBJECTS) -o $@

$(BUILD_DIR)/test-tui-transcript: tests/c/test_tui_transcript.c $(BUILD_DIR)/tui/transcript.o $(KETTLE_OBJECTS)
	$(Q)$(CC) $(CORE_CFLAGS) -MMD -MP -MF $@.d -MT $@ tests/c/test_tui_transcript.c $(BUILD_DIR)/tui/transcript.o $(KETTLE_OBJECTS) -o $@

TUI_APP_TESTS = setup keymap setup-upgrade onboarding step-graph diff settings
$(foreach n,$(TUI_APP_TESTS),$(eval $(BUILD_DIR)/test-tui-$(n): tests/c/test_tui_$(subst -,_,$(n)).c))
$(addprefix $(BUILD_DIR)/test-tui-,$(TUI_APP_TESTS)): $(KETTLE_OBJECTS) $(TUI_DATA_OBJECTS) $(filter-out $(BUILD_DIR)/tui/main.o,$(TUI_OBJECTS))
	$(Q)$(CC) $(CORE_CFLAGS) $(DEPFLAGS) $(firstword $(filter tests/%.c,$^)) $(filter %.o,$^) -o $@

TUI_TEST_BINS = $(addprefix $(BUILD_DIR)/test-tui-,input keymap epics wakes actions held planning step-graph diff settings transcript setup setup-upgrade onboarding)
test-tui: build-tui $(TUI_TEST_BINS)
	@$(RUN_CASE) test-tui-input $(BUILD_DIR)/test-tui-input
	@$(RUN_CASE) test-tui-keymap $(BUILD_DIR)/test-tui-keymap
	@$(RUN_CASE) test-tui-epics $(BUILD_DIR)/test-tui-epics
	@$(RUN_CASE) test-tui-wakes $(BUILD_DIR)/test-tui-wakes
	@$(RUN_CASE) test-tui-actions $(BUILD_DIR)/test-tui-actions
	@$(RUN_CASE) test-tui-held $(BUILD_DIR)/test-tui-held
	@$(RUN_CASE) test-tui-planning $(BUILD_DIR)/test-tui-planning
	@$(RUN_CASE) test-tui-step-graph $(BUILD_DIR)/test-tui-step-graph
	@$(RUN_CASE) test-tui-diff $(BUILD_DIR)/test-tui-diff tests/fixtures/tui/diff-v1.txt
	@$(RUN_CASE) test-tui-settings $(BUILD_DIR)/test-tui-settings
	@$(RUN_CASE) test-tui-transcript $(BUILD_DIR)/test-tui-transcript
	@$(RUN_CASE) test-tui-setup $(BUILD_DIR)/test-tui-setup tests/fixtures/tui/setup
	@$(RUN_CASE) test-tui-setup-upgrade $(BUILD_DIR)/test-tui-setup-upgrade tests/fixtures/tui/setup
	@$(RUN_CASE) test-tui-onboarding $(BUILD_DIR)/test-tui-onboarding tests/fixtures/tui/onboarding
	@HYDRA_TUI_BIN="$(abspath $(BUILD_DIR))/hydra-tui" $(RUN_CASE) test-native-tui sh tests/test_native_tui.sh
	@HYDRA_TUI_BIN="$(abspath $(BUILD_DIR))/hydra-tui" $(RUN_CASE) test-native-tui-i4 sh tests/test_native_tui_i4.sh

# The cases wait on timers far more than they compute and share no files, so
# they run side by side, longest first. scripts/run-test.sh prints one line per
# case and the log of one that fails; every log stays in $(BUILD_DIR)/test-logs.
TUI_PTY_PARTS = review screens failures endings workspace
# Naming a group of cases (HYDRA_TEST_ONLY=layout and the like) runs that alone.
ifneq ($(HYDRA_TEST_ONLY)$(HYDRA_TEST_LIFECYCLE_ONLY),)
TUI_PTY_PARTS = selected
endif
REFRESH_COST_CASES = activity rationing quiet inbox workflow-reads slow-read slow-git cost empty-output
TUI_PTY_CASES = $(addprefix tui-pty-refresh-cost-,$(REFRESH_COST_CASES)) $(addprefix tui-pty-part-,$(TUI_PTY_PARTS))
test-tui-pty: build-tui $(BUILD_DIR)/test-tui-pty
	+@$(call run_parallel,$(PTY_JOBS),test-tui-pty-cases)

.PHONY: test-tui-pty-cases $(TUI_PTY_CASES)
test-tui-pty-cases: $(TUI_PTY_CASES) pty-case-remote-setup pty-case-onboarding pty-case-responsive-reads

# A part must leave its state directory as it found it, native crash included.
$(addprefix tui-pty-part-,$(TUI_PTY_PARTS)): tui-pty-part-%: build-tui $(BUILD_DIR)/test-tui-pty
	@home="$(abspath $(BUILD_DIR))/test-tui-home/$*"; mkdir -p "$$home"; echo sentinel > "$$home/sentinel"; \
	before="$$(find "$$home" -type f -exec cksum {} \; | sort | cksum)"; status=0; \
	HYDRA_HOME="$$home" HYDRA_TEST_PART="$*" \
		HYDRA_TEST_BIN="$(CURDIR)/bin/hydra" \
		HYDRA_TUI_BIN="$(CURDIR)/tests/fixtures/tui/crash-native.sh" \
		HYDRA_TEST_CRASH_DISPATCH="$(CURDIR)/tests/fixtures/tui/crash-dispatch.sh" \
		HYDRA_TEST_SLOW_HYDRA="$(CURDIR)/tests/fixtures/tui/slow-hydra.sh" \
		HYDRA_TEST_EOF_HYDRA="$(CURDIR)/tests/fixtures/tui/eof-hydra.sh" \
		sh scripts/run-test.sh "$(BUILD_DIR)/test-logs" "$@" $(BUILD_DIR)/test-tui-pty "$(abspath $(BUILD_DIR))/hydra-tui" \
		"$(CURDIR)/tests/fixtures/tui/fake-hydra.sh" "$(CURDIR)/tests/fixtures/tui/fake-bin" || status=$$?; \
	after="$$(find "$$home" -type f -exec cksum {} \; | sort | cksum)"; \
	if [ "$$before" != "$$after" ]; then echo "$@: the cases changed Hydra state" >&2; exit 1; fi; \
	exit $$status

$(addprefix tui-pty-refresh-cost-,$(REFRESH_COST_CASES)): tui-pty-refresh-cost-%: build-tui $(BUILD_DIR)/native-tests/pty-refresh-cost
	@BUILD_DIR="$(abspath $(BUILD_DIR))" sh scripts/run-test.sh "$(BUILD_DIR)/test-logs" "$@" "$(BUILD_DIR)/native-tests/pty-refresh-cost" $*

test-parity: build-core build-tui
	@HYDRA_CORE="$(abspath $(BUILD_DIR))/hydra-core" $(RUN_CASE) test-core sh tests/test_core.sh
	@HYDRA_TUI_BIN="$(abspath $(BUILD_DIR))/hydra-tui" $(RUN_CASE) test-tui-store-rows sh tests/test_tui_store_rows.sh

# Sanitizer lanes. Every lane compiles with the same flags, so they share one
# tree, $(BUILD_DIR)/sanitize, and each object is built once. A lane is the
# ordinary test goals below run by a sub-make with that BUILD_DIR and CFLAGS.
# `make sanitize` runs the lanes in SANITIZE_LANES, in order, in one sub-make;
# `make sanitize-<lane>` runs one. Because the tree is shared, do not run
# several sanitize-<lane> goals under one `make -j`; use
# `make sanitize SANITIZE_LANES="core tui"` instead.
SANITIZE_DIR = $(BUILD_DIR)/sanitize
SANITIZE_CFLAGS = -O1 -g $(SANITIZER_FLAGS) -fno-omit-frame-pointer
SANITIZE_ARGS = BUILD_DIR="$(SANITIZE_DIR)" CFLAGS="$(SANITIZE_CFLAGS)"
SANITIZE_LANES ?= core tui fleet workspace attached plan-workspace statistics
SANITIZE_GOALS_core = test-c
SANITIZE_GOALS_tui = test-tui-smoke
SANITIZE_GOALS_fleet = test-fleet
SANITIZE_GOALS_workspace = test-kettle test-workspace-pty
SANITIZE_GOALS_attached = test-attached-pty
SANITIZE_GOALS_plan-workspace = test-plan-workspace
SANITIZE_GOALS_statistics = test-statistics
# Fleet cases package the deployable helper from the ordinary build: sanitizer
# debug data exceeds the wire limit. Only fleet cases read this variable.
SANITIZE_FLEET_ENV = HYDRA_TEST_PACKAGE_BINARY="$(abspath $(BUILD_DIR))/hydra-fleet"

# The TUI subset the sanitizer lane runs: two unit suites and a headless render.
.PHONY: test-tui-smoke
test-tui-smoke: build-tui $(BUILD_DIR)/test-tui-input $(BUILD_DIR)/test-tui-actions
	@$(BUILD_DIR)/test-tui-input
	@$(BUILD_DIR)/test-tui-actions
	@$(BUILD_DIR)/hydra-tui --headless-fixture tests/fixtures/tui/native-v2.tsv --size 80x24 --frames 2 >/dev/null

.PHONY: sanitize-fleet sanitize-attached sanitize-plan-workspace sanitize-statistics
sanitize-core sanitize-tui sanitize-workspace sanitize-attached sanitize-plan-workspace sanitize-statistics: sanitize-%:
	@$(MAKE) $(SANITIZE_ARGS) $(SANITIZE_GOALS_$*)

sanitize-fleet: build-fleet
	$(SANITIZE_FLEET_ENV) $(MAKE) $(SANITIZE_ARGS) test-fleet

# The tests of a sanitizer lane without running them, for `make -j`.
.PHONY: sanitize-build
SANITIZE_BUILD_GOALS ?= build-native-tests fleet-test-build
sanitize-build: build-fleet
	@$(MAKE) $(SANITIZE_ARGS) $(SANITIZE_BUILD_GOALS)

sanitize: $(if $(filter fleet,$(SANITIZE_LANES)),build-fleet)
	@$(if $(filter fleet,$(SANITIZE_LANES)),$(SANITIZE_FLEET_ENV)) $(MAKE) $(SANITIZE_ARGS) $(foreach lane,$(SANITIZE_LANES),$(if $(SANITIZE_GOALS_$(lane)),$(SANITIZE_GOALS_$(lane)),$(error unknown sanitizer lane '$(lane)')))

.PHONY: bench-i1 test-bench-i1
bench-i1: build-core build-tui build-fleet $(BUILD_DIR)/test-tui-pty
	@python3 scripts/bench-i1.py --build "$(abspath $(BUILD_DIR))" $(BENCH_I1_ARGS)

test-bench-i1: build-core build-tui build-fleet $(BUILD_DIR)/test-tui-pty
	@HYDRA_ITEM10_BUILD="$(abspath $(BUILD_DIR))" sh tests/test_bench_i1.sh

bench-tui: build-tui $(BUILD_DIR)/test-tui-pty
	@sh scripts/bench-tui.sh

# Annotated attention corpus: real `hydra workflow attention` rows scored
# against tests/fixtures/perf/attention-cases.json. Exits 1 on any missed signal
# or false positive; tests/test_attention_corpus.sh runs it under make test.
# Example: make perf-attention PERF_ATTENTION_ARGS="--out /tmp/hydra-attention"
.PHONY: perf-attention
perf-attention: build-fleet
	@LANG=C.UTF-8 LC_ALL=C.UTF-8 PYTHONDONTWRITEBYTECODE=1 python3 scripts/attention_corpus.py --build "$(abspath $(BUILD_DIR))" $(PERF_ATTENTION_ARGS)

package-core: build-core
	@BUILD_DIR="$(abspath $(BUILD_DIR))" sh scripts/package-native.sh core

package-tui: build-tui
	@BUILD_DIR="$(abspath $(BUILD_DIR))" sh scripts/package-native.sh tui

clean:
	@echo "Cleaning temporary files..."
	@find . -path ./.git -prune -o \( -name '*~' -o -name '*.swp' \) -type f -exec rm -f {} +
	@dir="$(abspath $(BUILD_DIR))"; \
	case "$(CURDIR)/" in "$${dir%/}/"*) \
		echo "Error: refusing to remove BUILD_DIR='$(BUILD_DIR)': it is or contains this checkout" >&2; exit 1 ;; \
	esac; \
	rm -rf "$$dir"
	@echo "Clean complete"

# Install hydra to $(PREFIX)/bin and $(PREFIX)/libexec/hydra
# Same layout and verification as ./install.sh
install:
	PREFIX="$(PREFIX)" DESTDIR="$(DESTDIR)" sh ./install.sh

uninstall:
	PREFIX="$(PREFIX)" DESTDIR="$(DESTDIR)" sh ./uninstall.sh

# Fresh-prefix install, verify, and uninstall
test-install:
	@HYDRA_INSTALL_CORE=never HYDRA_INSTALL_TUI=never sh tests/test_install.sh

test-native-install: build-core build-tui
	@BUILD_DIR="$(abspath $(BUILD_DIR))" sh tests/test_native_install.sh

# Throwaway-repository, no-agent first-head path
smoke-onboarding:
	@sh tests/test_onboarding.sh

dev-setup:
	@echo "Setting up development environment..."
	@sh scripts/install-hooks.sh
	@echo "Development environment setup complete"

help:
	@echo "Hydra Makefile targets (outputs go to BUILD_DIR, default ./build):"
	@echo "  make lint      - Run ShellCheck and dash syntax validation, ruff (Python) and actionlint (workflows)"
	@echo "  make test      - Build the three native helpers and test fixtures, then run the shell test suite (workflow runs are driven by hydra-fleet)"
	@echo "  make test-fast - Run the fixed PR feedback test selection (lint, fast shell cases, native unit tests)"
	@echo "  make test-one T=<name> - Run tests/test_<name>.sh like make test does"
	@echo "  make test-umask - Run test-fast, umask state and DAG fleet cases under umask 002"
	@echo "  make test-t2-headless - Qualify remote execution with tmux absent on the receiver"
	@echo "  make test-t3-distributed - Qualify the two-host plan with tmux absent (plus loopback SSH)"
	@echo "  make build-core - Build the optional read-only native helper"
	@echo "  make build-tui - Build the optional native mission-control TUI"
	@echo "  make build-fleet - Build the optional fleet coordinator (needs JSON-C development files and pkg-config)"
	@echo "  make test-c    - Run native library unit tests"
	@echo "  make test-kettle - Run the kettle terminal library unit tests"
	@echo "  make test-fleet - Run fleet acceptance (TEST_JOBS workers, FLEET_SHARD=all|odd|even)"
	@echo "  make build-plan-precompile - Build native finite-example planner"
	@echo "  make test-tui  - Run deterministic native TUI acceptance"
	@echo "  make test-tui-pty - Run real pseudo-terminal safety and input acceptance"
	@echo "  make test-parity - Verify shell/native core parity and the control centre's rows from the state store"
	@echo "  make test-all  - Run shell/native, fleet, install, parity, and onboarding acceptance"
	@echo "  make sanitize  - Run the sanitizer lanes in BUILD_DIR/sanitize (SANITIZE_LANES=\"core tui ...\" selects)"
	@echo "  make sanitize-<lane> - One lane: core, tui, fleet, workspace, attached, plan-workspace or statistics"
	@echo "  make check-opt-levels - Compile every native source at -O0, -Og, -O1, -O2, -O3 and -Os with warnings as errors"
	@echo "  make quality-c - Run clang-tidy analysis and the complexity ceiling (test-quality-c checks the policy)"
	@echo "  make quality-c-calls - Check the limit on C calls that lose text or a reason in silence (part of lint)"
	@echo "  make bench-tui - Measure bounded native adapter/render at 5, 20, and 100 heads"
	@echo "  make bench-i1  - Measure real-worktree readiness and one workload (BENCH_I1_ARGS=\"...\")"
	@echo "  make perf-attention - Score the annotated attention corpus (PERF_ATTENTION_ARGS=\"--out DIR\")"
	@echo "  make clean     - Remove editor temporary files and BUILD_DIR"
	@echo "  make install   - Install hydra to \$$PREFIX/bin (default /usr/local)"
	@echo "  make uninstall - Remove hydra from \$$PREFIX"
	@echo "  make test-install - Fresh-prefix install/uninstall tests"
	@echo "  make test-native-install - Offline native install, handshake, and rollback tests"
	@echo "  make package-core - Create a checksummed platform-qualified core artifact"
	@echo "  make package-tui - Create a checksummed platform-qualified native TUI artifact"
	@echo "  make build-fleet-static [ARCH=x86_64|aarch64] - Reproducible static Linux helpers (Docker)"
	@echo "  make smoke-onboarding - Throwaway-repo no-agent first-head smoke"
	@echo "  make visual-review [VISUAL_REVIEW_FULL=1] [VISUAL_BASELINE=dir] - Capture, render and lint the native TUI screens into one contact sheet (focused: Work, Inbox, Hosts in dark and light; FULL adds every flow and no-colour)"
	@echo "  make test-visual-lint - Run the bounded layout lint over the visual-review captures"
	@echo "  make test-u10-loopback - Guided remote setup of a throwaway account over loopback SSH through the control centre"
	@echo "  make dev-setup - Set up development environment (git hooks)"
	@echo "  make help      - Show this help message"

# Optional fleet coordinator; JSON-C is statically linked into this executable.
FLEET_SOURCES = $(filter src/fleet/%.c,$(NATIVE_SOURCES))
# Asked once, at the first use, so that targets without JSON-C need no pkg-config.
FLEET_JSON_CFLAGS = $(eval FLEET_JSON_CFLAGS := $$(shell pkg-config --cflags json-c))$(FLEET_JSON_CFLAGS)
FLEET_JSON_LIB = $(eval FLEET_JSON_LIB := $$(shell pkg-config --variable=libdir json-c)/libjson-c.a)$(FLEET_JSON_LIB)

.PHONY: build-fleet test-fleet test-workflow-contracts build-fleet-static
build-fleet: $(BUILD_DIR)/hydra-fleet
# Link flags for the helper only (the static release build passes -static).
FLEET_LDFLAGS ?=

# Reproducible static musl helper for a Linux release asset (Docker; CI uses
# the same script). Writes $(BUILD_DIR)/static/hydra-fleet-linux-$(ARCH).
ARCH ?= $(shell uname -m | sed -e 's/^arm64$$/aarch64/' -e 's/^amd64$$/x86_64/')
build-fleet-static:
	sh scripts/build-fleet-static.sh "$(ARCH)" "$(abspath $(BUILD_DIR))/static"

# Pinned release digests: header, row syntax, names and duplicates.
.PHONY: build-test-fixture
build-test-fixture: $(BUILD_DIR)/native-tests/fixture-json
FIXTURE_JSON_SOURCES = $(filter-out tests/fixture/lock.c tests/fixture/bundle.c tests/fixture/epic.c,$(wildcard tests/fixture/*.c))
$(BUILD_DIR)/native-tests/fixture-json: $(call test_objects,$(FIXTURE_JSON_SOURCES)) $(BUILD_DIR)/libhydra-fleet.a
	@mkdir -p "$(@D)"
	$(Q)$(CC) $(CORE_CFLAGS) $^ $(FLEET_JSON_LIB) -lm -o $@

$(BUILD_DIR)/native-tests/statistics-evidence: tests/native/statistics_evidence.c
	@mkdir -p "$(@D)"
	$(Q)$(CC) $(CORE_CFLAGS) $(DEPFLAGS) $< -o $@

# Compile shared fleet code once. Compiler dependency files track the actual
# header/.inc closure for each object and test, including sanitizer builds.
FLEET_OBJECTS = $(patsubst src/fleet/%.c,$(BUILD_DIR)/fleet/%.o,$(filter-out src/fleet/main.c,$(FLEET_SOURCES))) $(TEXT_OBJECT) $(TMUX_OBJECT) $(BUILD_DIR)/libhydra.o $(CORE_STATS_OBJECTS)
FLEET_TEST_NAMES = fleet task-package task-result workflow-data workflow-schedule workflow-drive workflow-steps agent-profile agent-auth plan plan-expansion remote-setup agent-recipes fleet-assets fleet-edges placement parallel shape locks schedule-slots activity-coverage
FLEET_TEST_BINS = $(addprefix $(BUILD_DIR)/test-,$(FLEET_TEST_NAMES))

$(BUILD_DIR)/fleet/%.o: src/fleet/%.c
	@mkdir -p "$(@D)"
	$(Q)$(CC) $(CORE_CFLAGS) $(FLEET_JSON_CFLAGS) -MMD -MP -c $< -o $@

$(BUILD_DIR)/libhydra-fleet.a: $(FLEET_OBJECTS)
	$(Q)rm -f $@
	$(Q)$(AR) rcs $@ $(FLEET_OBJECTS)

$(BUILD_DIR)/hydra-fleet: $(BUILD_DIR)/fleet/main.o $(BUILD_DIR)/libhydra-fleet.a
	$(Q)$(CC) $(CORE_CFLAGS) $(FLEET_LDFLAGS) $^ $(FLEET_JSON_LIB) -lm -o $@

.PHONY: build-plan-precompile
build-plan-precompile: $(BUILD_DIR)/plan-precompile

# Shared native precompiler for the finite planning examples; not installed.
PLAN_PRECOMPILE_SOURCES = examples/planning/native/precompile.c examples/planning/native/lower.c examples/planning/native/staged.c examples/planning/native/example_support.c
$(BUILD_DIR)/plan-precompile: $(call test_objects,$(PLAN_PRECOMPILE_SOURCES)) $(BUILD_DIR)/libhydra-fleet.a
	$(Q)$(CC) $(CORE_CFLAGS) $^ $(FLEET_JSON_LIB) -lm -o $@

.PHONY: build-plan-example
build-plan-example: $(BUILD_DIR)/plan-example
PLAN_EXAMPLE_SOURCES = $(wildcard examples/planning/native/example*.c)
$(BUILD_DIR)/plan-example: $(call test_objects,$(PLAN_EXAMPLE_SOURCES)) $(BUILD_DIR)/libhydra-fleet.a
	$(Q)$(CC) $(CORE_CFLAGS) $^ $(FLEET_JSON_LIB) -lm -o $@

$(foreach t,$(FLEET_TEST_BINS),$(eval $(t): tests/c/$(subst -,_,$(notdir $(t))).c))
$(FLEET_TEST_BINS): $(BUILD_DIR)/libhydra-fleet.a
	$(Q)$(CC) $(CORE_CFLAGS) $(FLEET_JSON_CFLAGS) -MMD -MP -MF $@.d -MT $@ $(filter %.c,$^) $(BUILD_DIR)/libhydra-fleet.a $(FLEET_JSON_LIB) -lm -o $@

-include $(FLEET_OBJECTS:.o=.d) $(BUILD_DIR)/fleet/main.d

# Local names for fleet cases of scripts/fleet-tests.mk: the recipe lives there.
test-workflow-contracts: build-fleet $(BUILD_DIR)/native-tests/workflow-contract-cases
	+@$(MAKE) fleet-case-native-workflow-contract-cases

.PHONY: test-fleet-controls test-fleet-recovery
pty-case-fleet-controls: build-tui
test-fleet-controls: pty-case-fleet-controls

pty-case-fleet-recovery: build-core build-fleet build-tui
pty-case-fleet-recovery: export HYDRA_FLEET_BIN = $(abspath $(BUILD_DIR))/hydra-fleet
pty-case-fleet-recovery: export HYDRA_CORE = $(abspath $(BUILD_DIR))/hydra-core
test-fleet-recovery: pty-case-fleet-recovery

.PHONY: test-plan-outcomes test-task-announce test-plan-reuse test-retention test-workflow-metrics test-plan-staged test-plan-staged-public
test-plan-outcomes: build-fleet build-plan-precompile
	HYDRA_PLAN_EXAMPLE_BIN="$(abspath $(BUILD_DIR))/plan-example" HYDRA_PLAN_PRECOMPILE_BIN="$(abspath $(BUILD_DIR))/plan-precompile" HYDRA_FLEET_BIN="$(abspath $(BUILD_DIR))/hydra-fleet" "$(BUILD_DIR)/native-tests/test-plan-patterns"
	HYDRA_PLAN_EXAMPLE_BIN="$(abspath $(BUILD_DIR))/plan-example" HYDRA_PLAN_PRECOMPILE_BIN="$(abspath $(BUILD_DIR))/plan-precompile" HYDRA_FLEET_BIN="$(abspath $(BUILD_DIR))/hydra-fleet" "$(BUILD_DIR)/native-tests/test-performance-outcome"
	HYDRA_PLAN_EXAMPLE_BIN="$(abspath $(BUILD_DIR))/plan-example" HYDRA_PLAN_PRECOMPILE_BIN="$(abspath $(BUILD_DIR))/plan-precompile" HYDRA_FLEET_BIN="$(abspath $(BUILD_DIR))/hydra-fleet" "$(BUILD_DIR)/native-tests/test-research-outcome"
	HYDRA_PLAN_EXAMPLE_BIN="$(abspath $(BUILD_DIR))/plan-example" HYDRA_PLAN_PRECOMPILE_BIN="$(abspath $(BUILD_DIR))/plan-precompile" HYDRA_FLEET_BIN="$(abspath $(BUILD_DIR))/hydra-fleet" "$(BUILD_DIR)/native-tests/test-plan-manifest"

test-task-announce: build-fleet
	"$(BUILD_DIR)/native-tests/test-task-announce" "$(abspath $(BUILD_DIR))/hydra-fleet"

test-plan-reuse: build-fleet
	HYDRA_TEST_PLAN_REPAIR=combine HYDRA_TEST_PLAN_REUSE=1 HYDRA_TEST_PLAN_REPAIR_FAULT=1 BUILD_DIR="$(abspath $(BUILD_DIR))" HYDRA_FLEET_BIN="$(abspath $(BUILD_DIR))/hydra-fleet" sh tests/test_workflow_plan_task.sh

test-retention: build-fleet
	HYDRA_FLEET_BIN="$(abspath $(BUILD_DIR))/hydra-fleet" "$(BUILD_DIR)/native-tests/test-retention"

test-workflow-metrics: build-fleet build-core
	HYDRA_FLEET_BIN="$(abspath $(BUILD_DIR))/hydra-fleet" "$(BUILD_DIR)/native-tests/test-workflow-task-metrics"
	HYDRA_FLEET_BIN="$(abspath $(BUILD_DIR))/hydra-fleet" "$(BUILD_DIR)/native-tests/test-workflow-task-cohorts"
	"$(BUILD_DIR)/native-tests/test-statistics-export" "$(abspath $(BUILD_DIR))/hydra-core"

test-plan-staged: build-fleet build-plan-precompile
	HYDRA_PLAN_EXAMPLE_BIN="$(abspath $(BUILD_DIR))/plan-example" HYDRA_PLAN_PRECOMPILE_BIN="$(abspath $(BUILD_DIR))/plan-precompile" HYDRA_FLEET_BIN="$(abspath $(BUILD_DIR))/hydra-fleet" "$(BUILD_DIR)/native-tests/test-plan-staged"

test-plan-staged-public: build-fleet build-plan-precompile
	HYDRA_PLAN_EXAMPLE_BIN="$(abspath $(BUILD_DIR))/plan-example" HYDRA_PLAN_PRECOMPILE_BIN="$(abspath $(BUILD_DIR))/plan-precompile" HYDRA_FLEET_BIN="$(abspath $(BUILD_DIR))/hydra-fleet" "$(BUILD_DIR)/native-tests/test-plan-staged-public" --output "$(BUILD_DIR)/staged-public.json"

# Planning-quality evaluation (roadmap 9E): archived pilot cases plus held-out
# additions through the independent oracle, and the serial/fork-join scheduling
# patterns, each run once. The report lands in build/plan-eval/.
.PHONY: test-plan-eval
test-plan-eval: build-fleet build-plan-example
	python3 scripts/plan-eval.py --execute 1 --fleet "$(abspath $(BUILD_DIR))/hydra-fleet" --plan-example "$(abspath $(BUILD_DIR))/plan-example" --output "$(abspath $(BUILD_DIR))/plan-eval/report.json"

.PHONY: test-plan-inspection
test-plan-inspection: build-fleet
	HYDRA_FLEET_BIN="$(abspath $(BUILD_DIR))/hydra-fleet" "$(BUILD_DIR)/native-tests/test-plan-inspection"
	HYDRA_FLEET_BIN="$(abspath $(BUILD_DIR))/hydra-fleet" "$(BUILD_DIR)/native-tests/test-plan-evaluate"


# C analysis and reviewed complexity ceiling; use the native build flags.
CLANG_TIDY ?= scripts/clang-tidy.sh
QUALITY_C_SYSROOT = $(shell if [ "$$(uname -s)" = Darwin ]; then xcrun --show-sdk-path; fi)
# System headers write some functions as macros with branches, which would count:
# tolower in glibc, snprintf and its like in macOS. These flags take those away; the
# end of the baseline has the functions that still score higher on macOS.
QUALITY_C_FLAGS = $(CORE_CFLAGS) -D__NO_CTYPE -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 $(FLEET_JSON_CFLAGS) $(if $(QUALITY_C_SYSROOT),-isysroot $(QUALITY_C_SYSROOT))
.PHONY: quality-c quality-c-lower test-quality-c
.PHONY: quality-c-flags
quality-c-flags:
	@printf '%s\n' $(QUALITY_C_FLAGS)

quality-c quality-c-lower:
	@pkg-config --exists json-c
	@sh scripts/quality-c.sh $(if $(filter quality-c-lower,$@),--lower) docs/quality/cognitive-complexity.tsv $(CLANG_TIDY) $(NATIVE_SOURCES) $(wildcard tests/c/*.c tests/native/*.c tests/fixture/*.c tests/kettle/*.c examples/planning/native/*.c examples/planning/feature/*.c) -- $(QUALITY_C_FLAGS)

test-quality-c:
	@sh tests/quality_c_cases.sh "$(CLANG_TIDY)"

# Compile-only check of every native source at each optimisation level. Some
# warnings (uninitialised use, truncation, bounds) depend on the optimiser, and
# sanitizer, debug and packager builds do not use the default -O2. Warnings are
# always errors here. Nothing is linked or kept: a unit leaves only the
# diagnostics of a failed compile under $(BUILD_DIR)/opt-levels, and every
# failure is reported before the target fails. Run it with -j.
OPT_LEVELS ?= O0 Og O1 O2 O3 Os
OPT_CHECK_DIR = $(BUILD_DIR)/opt-levels
OPT_CHECK_UNITS = $(foreach level,$(OPT_LEVELS),$(addprefix opt-check/$(level)/,$(NATIVE_SOURCES)))
# A unit is opt-check/<level>/<source>.
OPT_CHECK_LEVEL = $(word 2,$(subst /, ,$@))
OPT_CHECK_SOURCE = $(patsubst opt-check/$(OPT_CHECK_LEVEL)/%,%,$@)
.PHONY: check-opt-levels opt-check-reset $(OPT_CHECK_UNITS)
# Diagnostics left by an earlier run must not be reported again.
opt-check-reset:
	@mkdir -p "$(OPT_CHECK_DIR)"
	@find "$(OPT_CHECK_DIR)" -type f -name '*.err' -exec rm -f {} +

$(OPT_CHECK_UNITS): | opt-check-reset
	@out="$(OPT_CHECK_DIR)/$(OPT_CHECK_LEVEL)/$(OPT_CHECK_SOURCE)"; mkdir -p "$${out%/*}"; \
	if $(CC) $(CORE_CFLAGS) -Werror $(FLEET_JSON_CFLAGS) -$(OPT_CHECK_LEVEL) -c $(OPT_CHECK_SOURCE) -o "$$out.o" 2>"$$out.err"; then \
		rm -f "$$out.err"; \
	fi; \
	rm -f "$$out.o"

check-opt-levels: $(OPT_CHECK_UNITS)
	@failed="$$(find "$(OPT_CHECK_DIR)" -type f -name '*.err' | LC_ALL=C sort)"; \
	if [ -z "$$failed" ]; then \
		echo "check-opt-levels: $(words $(NATIVE_SOURCES)) sources compile without warnings at $(addprefix -,$(OPT_LEVELS))"; \
		exit 0; \
	fi; \
	for log in $$failed; do \
		unit="$${log#$(OPT_CHECK_DIR)/}"; unit="$${unit%.err}"; \
		echo "== -$${unit%%/*} $${unit#*/}"; cat "$$log"; \
	done; \
	echo "check-opt-levels: failing sites ($(CC), warnings as errors):"; \
	for log in $$failed; do \
		unit="$${log#$(OPT_CHECK_DIR)/}"; unit="$${unit%.err}"; \
		grep -E '^[^ :]+:[0-9]+:[0-9]+: (fatal error|error|warning):' "$$log" | \
			awk -v level="$${unit%%/*}" -v source="$${unit#*/}" ' \
				{ found = 1; printf "  -%s %s%s\n", level, (index($$0, source ":") == 1 ? "" : source ": in "), $$0 } \
				END { if (!found) printf "  -%s %s: failed without a located diagnostic (see above)\n", level, source }'; \
	done; \
	exit 1

.PHONY: test-attached-pty
test-attached-pty: build-tui
	+@$(call run_parallel,$(PTY_JOBS),$(addprefix pty-case-,$(PTY_ATTACHED)))

.PHONY: test-plan-workspace
test-plan-workspace: build-tui build-fleet
	+@$(call run_parallel,$(PTY_JOBS),$(addprefix pty-case-,$(PTY_PLAN)))

# Read-only discovery acceptance uses real OpenSSH config expansion and a
# controlled SSH executable; it does not use tmux or contact network hosts.
.PHONY: test-discovery
test-discovery: build-fleet
	HYDRA_FLEET_BIN="$(abspath $(BUILD_DIR))/hydra-fleet" "$(BUILD_DIR)/native-tests/test-discovery" "$(abspath $(BUILD_DIR))/native-tests/discovery-ssh-fixture"

.PHONY: test-enrollment
test-enrollment: build-fleet
	HYDRA_FLEET_BIN="$(abspath $(BUILD_DIR))/hydra-fleet" "$(BUILD_DIR)/native-tests/test-enrollment" "$(abspath $(BUILD_DIR))/native-tests/enrollment-ssh-fixture" "$(abspath $(BUILD_DIR))/native-tests/enrollment-receiver-fixture"
	HYDRA_FLEET_BIN="$(abspath $(BUILD_DIR))/hydra-fleet" "$(BUILD_DIR)/native-tests/test-enrollment-receiver" "$(abspath $(BUILD_DIR))/native-tests/enrollment-receiver-fixture"

.PHONY: test-enrollment-ssh
test-enrollment-ssh: build-fleet
	HYDRA_FLEET_BIN="$(abspath $(BUILD_DIR))/hydra-fleet" "$(BUILD_DIR)/native-tests/test-enrollment-ssh" "$(abspath $(BUILD_DIR))/native-tests/enrollment-loopback-fixture" "$(abspath $(BUILD_DIR))/native-tests/enrollment-receiver-fixture"

# Host key trust and preflight against a private loopback sshd (skips without one).
.PHONY: test-remote-setup-ssh
test-remote-setup-ssh: build-fleet
	HYDRA_FLEET_BIN="$(abspath $(BUILD_DIR))/hydra-fleet" "$(BUILD_DIR)/native-tests/test-remote-setup-ssh"

# One shared connection per alias over a private loopback sshd (skips without one).
.PHONY: test-shared-connection-ssh
test-shared-connection-ssh: fleet-test-build
	@BUILD_DIR="$(abspath $(BUILD_DIR))" sh scripts/run-shell-test.sh "$(BUILD_DIR)/test-logs" shared-connection-ssh tests/test_fleet_shared_connection.sh
	@grep -E '^(SKIP fleet shared connection|Fleet shared connection over loopback SSH passed)' "$(BUILD_DIR)/test-logs/shared-connection-ssh.log"

# T2/T3 qualification with tmux absent on the execution hosts (the coordinator
# keeps its PATH). See docs/FLEET.md (Execution hosts without tmux). The loopback SSH variant
# prints SKIP and exits 0 without an OpenSSH server, like test-remote-setup-ssh.
.PHONY: test-t2-headless test-t3-distributed test-t3-distributed-ssh
test-t2-headless: fleet-test-build
	@BUILD_DIR="$(abspath $(BUILD_DIR))" sh scripts/run-shell-test.sh "$(BUILD_DIR)/test-logs" t2-headless tests/test_t2_headless.sh
test-t3-distributed: fleet-test-build
	@BUILD_DIR="$(abspath $(BUILD_DIR))" sh scripts/run-shell-test.sh "$(BUILD_DIR)/test-logs" t3-distributed tests/test_t3_distributed.sh
	@$(MAKE) test-t3-distributed-ssh
test-t3-distributed-ssh: fleet-test-build
	@HYDRA_TEST_T3_TRANSPORT=ssh BUILD_DIR="$(abspath $(BUILD_DIR))" sh scripts/run-shell-test.sh "$(BUILD_DIR)/test-logs" t3-distributed-ssh tests/test_t3_distributed.sh
	@grep -E '^(SKIP T3 distributed SSH|T3 distributed over loopback SSH passed)' "$(BUILD_DIR)/test-logs/t3-distributed-ssh.log"

include scripts/native-tests.mk

include scripts/fleet-tests.mk
include scripts/shell-tests.mk

# Fixed PR feedback lane. Keep the shell and native selection explicit so this
# target remains useful for every change and does not depend on changed-file
# heuristics. Shared prerequisites are built before any stateful test starts.
FAST_SHELL_TESTS = foundation state json_output git_simple project_trust spawn_settings lifecycle
# test-task-result only decodes what the shell cases hand it.
FAST_NATIVE_TESTS = $(filter-out task-result,$(FLEET_TEST_NAMES))
FAST_NATIVE_CASES = $(addprefix fleet-case-native-,$(FAST_NATIVE_TESTS))
# Make expands prerequisites as it reads them, so a list named above its own
# definition is empty there and its tests are skipped without a word. This block
# stands after the includes for that reason. A test program that no case runs is
# an error too.
UNRUN_FLEET_TESTS = $(filter-out $(FLEET_CASES),$(addprefix native-,$(FAST_NATIVE_TESTS)))
ifneq ($(strip $(UNRUN_FLEET_TESTS)),)
$(error no case in FLEET_CASES runs: $(UNRUN_FLEET_TESTS))
endif
.PHONY: test-fast-native
test-fast:
	+@$(call run_parallel,$(TEST_JOBS),build-fast-tests)
	+@$(call run_parallel,$(TEST_JOBS),lint $(addprefix shell-case-,$(FAST_SHELL_TESTS)) test-fast-native)

# What test-fast runs beside lint and the shell cases.
test-fast-native: test-c test-tui test-parity test-kettle $(FAST_NATIVE_CASES) $(BUILD_DIR)/test-statistics
	@$(RUN_CASE) test-statistics $(BUILD_DIR)/test-statistics

# Everything test-all runs beside lint is built first, so no case is timed
# against the compiler, and then runs in one pool of TEST_ALL_JOBS workers.
.PHONY: build-tests build-native-tests
build-native-tests: build-core build-tui build-fleet example-workspace $(BUILD_DIR)/test-workspace-child \
	$(BUILD_DIR)/kettle-program-fixture $(BUILD_DIR)/kettle-components $(BUILD_DIR)/test-libhydra \
	$(BUILD_DIR)/test-statistics $(KETTLE_TEST_BINS) $(TUI_TEST_BINS) $(PTY_BINS)
.PHONY: build-fast-tests
build-fast-tests: $(SHELL_TEST_PREREQS) $(FLEET_TEST_BINS) $(BUILD_DIR)/test-libhydra $(TUI_TEST_BINS) $(KETTLE_TEST_BINS)
build-tests: build-native-tests $(BUILD_DIR)/test-tui-pty fleet-test-build $(SHELL_TEST_PREREQS) $(NATIVE_TEST_BINS) $(BUILD_DIR)/test-statistics-export

TEST_ALL_JOBS ?= 8
TEST_ALL_GOALS = test-fleet test test-tui-pty test-attached-pty test-plan-workspace test-plan-reuse test-parity \
	test-native-install test-workspace-pty test-fleet-recovery test-tui test-fleet-controls \
	test-statistics test-visualization test-plan-outcomes test-install test-plan-inspection test-c \
	test-statistics-export test-task-announce
test-all:
	+@$(call run_parallel,$(TEST_JOBS),build-tests)
	@$(MAKE) lint
	+@$(call run_parallel,$(TEST_ALL_JOBS),$(TEST_ALL_GOALS))

# Installed-build first-use and planning walkthrough (scripts/usability/): a
# fresh prefix, a repository nobody initialized, a conversation to a proposal,
# one approval of the exact revision and its checked delivery, at 80x24 and
# 140x40. USABILITY_ARGS="--journey planning --columns 80" narrows it.
.PHONY: test-usability
USABILITY_OUTPUT ?= $(BUILD_DIR)/usability-$(shell date +%Y%m%d-%H%M%S)
test-usability: build-core build-tui build-fleet $(BUILD_DIR)/test-tui-pty
	PYTHONPATH=scripts python3 -m usability --output "$(USABILITY_OUTPUT)" $(USABILITY_ARGS)

# Replays captured terminal bytes through the product's own terminal
# interpreter (src/kettle) and prints exact cells; see docs/TUI-REVIEW.md.
$(BUILD_DIR)/kettle-cells: src/kettle/tools/cells.c $(KETTLE_OBJECTS)
	$(Q)$(CC) $(CORE_CFLAGS) $(DEPFLAGS) src/kettle/tools/cells.c $(KETTLE_OBJECTS) -o $@

# Visual review without manual runs (U4, I4, 2.9.0 Hosts screens): drives the
# prefix-installed native TUI over a PTY through fixture states at 80x24 and
# 140x40, renders each capture to HTML/SVG with exact colours, lints the
# layouts and writes one contact sheet to $(VISUAL_REVIEW_OUTPUT)/index.html.
# The default is focused: the work flow (Work, Inbox, Stats, review) and the
# hosts flow in the dark and light themes. VISUAL_REVIEW_FULL=1 (only the
# value 1 turns it on) captures every flow in the dark, light and no-colour
# themes. VISUAL_BASELINE=dir adds before/after columns from an earlier output
# directory.
VISUAL_REVIEW_OUTPUT ?= $(BUILD_DIR)/visual-review
.PHONY: visual-review test-visual-lint
visual-review: build-core build-tui build-fleet $(BUILD_DIR)/kettle-cells
	python3 scripts/visual_review/run.py --output "$(abspath $(VISUAL_REVIEW_OUTPUT))" \
		--cells "$(abspath $(BUILD_DIR))/kettle-cells" $(if $(VISUAL_BASELINE),--baseline "$(VISUAL_BASELINE)") \
		$(if $(filter 1,$(VISUAL_REVIEW_FULL)),--full)

# The bounded, deterministic layout lint over the captures. It captures first
# when the output directory has none, and again when VISUAL_REVIEW_FULL=1 asks
# for the full sweep but the captures there are the focused default.
test-visual-lint: $(BUILD_DIR)/kettle-cells
	@manifest="$(VISUAL_REVIEW_OUTPUT)/manifest.json"; \
	if [ ! -f "$$manifest" ] || { [ "$(VISUAL_REVIEW_FULL)" = 1 ] && ! grep -q '"full": true' "$$manifest"; }; then \
		$(MAKE) visual-review VISUAL_REVIEW_OUTPUT="$(VISUAL_REVIEW_OUTPUT)" VISUAL_REVIEW_FULL="$(VISUAL_REVIEW_FULL)"; \
	fi
	python3 scripts/visual_review/lint.py "$(abspath $(VISUAL_REVIEW_OUTPUT))"

# U10 loopback acceptance: a private sshd on a loopback port serves a fresh
# throwaway account (root or sudo -n needed; otherwise the case prints SKIP),
# and the control centre's Hosts tab is driven over a PTY through the whole
# guided setup, a real fixture-agent task, reconnection and the existing
# installation, missing prerequisites, failed sign-in and interrupted cases.
.PHONY: test-u10-loopback
test-u10-loopback: build-fleet build-tui build-core $(BUILD_DIR)/kettle-cells
	@BUILD_DIR="$(abspath $(BUILD_DIR))" HYDRA_FLEET_BIN="$(abspath $(BUILD_DIR))/hydra-fleet" \
		HYDRA_TUI_BIN="$(abspath $(BUILD_DIR))/hydra-tui" sh tests/test_u10_loopback.sh

# Installed-build flicker acceptance (U6, docs/TUI-REVIEW.md): one HTML+JSON
# report mapping each U6 bullet to its checks and retained recordings.
.PHONY: test-acceptance
ACCEPTANCE_OUTPUT ?= $(BUILD_DIR)/acceptance-$(shell date +%Y%m%d-%H%M%S)
test-acceptance: build-core build-tui build-fleet $(BUILD_DIR)/test-tui-pty
	PYTHONPATH=scripts python3 -m acceptance --output "$(ACCEPTANCE_OUTPUT)" $(ACCEPTANCE_ARGS)

# A test names a program by its whole path: the rules know the relative one.
ABSOLUTE_GOALS := $(filter $(CURDIR)/%,$(MAKECMDGOALS))
ifneq ($(ABSOLUTE_GOALS),)
.PHONY: $(ABSOLUTE_GOALS)
$(ABSOLUTE_GOALS): $(CURDIR)/%: %
endif
