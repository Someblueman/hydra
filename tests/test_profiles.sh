#!/bin/sh
# Agent profile and safe task-injection tests.

test_root="$(mktemp -d "${TMPDIR:-/tmp}/hydra-test.XXXXXX")"
HYDRA_HOME="$test_root/home"
HYDRA_LIB_DIR="$(cd "$(dirname "$0")/../lib" && pwd)"
export HYDRA_HOME HYDRA_LIB_DIR
mkdir -p "$HYDRA_HOME"

# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"
for library in locks identity state_v2 profiles; do
    # shellcheck source=/dev/null
    . "$HYDRA_LIB_DIR/$library.sh"
done

cleanup() {
    rm -rf "$test_root"
}
trap cleanup EXIT
test_exit_on_signals

echo "Running agent profile tests..."
echo "=============================="

assert_equal none "$(profile_resolve none)" "none is a first-class profile"
assert_equal task-file "$(profile_field claude prompt_mode)" "Claude task transport is declared"
assert_equal session-id "$(profile_field claude resume_mode)" "Claude resume recipe is declared"
assert_equal cwd-last "$(profile_field codex resume_mode)" "Codex interactive resume remains cwd-scoped"
assert_equal cursor-agent "$(profile_field cursor executable)" "Cursor profile selects the agent CLI"
for builtin in agy cursor opencode; do
    profile_exists "$builtin"
    assert_success $? "$builtin is an interactive profile"
    assert_equal task-file "$(profile_field "$builtin" prompt_mode)" "$builtin declares task delivery"
    assert_equal none "$(profile_field "$builtin" resume_mode)" "$builtin interactive launch does not invent a recorded session"
done

fake_agent="$test_root/fake agent"
printf '#!/bin/sh\n' > "$fake_agent"
chmod +x "$fake_agent"

profile_create_custom fixture -- "$fake_agent" >/dev/null 2>&1
assert_failure $? "custom profile rejects malformed executable arguments"
profile_create_custom fixture "$fake_agent" task-file
assert_success $? "custom profile accepts an explicit executable path"
# A formerly custom name must not silently switch executables after an upgrade.
cp -R "$HYDRA_HOME/profiles/fixture" "$HYDRA_HOME/profiles/agy"
assert_equal "$fake_agent" "$(profile_field agy executable)" "registered custom agy executable is preserved"
assert_equal 1 "$(profile_list | grep -c '^agy$')" "a previously custom builtin name is listed once"
assert_equal task-file "$(profile_field agy prompt_mode)" "and so is how it takes a task"
printf '{}\n' > "$HYDRA_HOME/profiles/agy/adapter.json"
profile_executable_path agy >/dev/null 2>&1
assert_failure $? "a stored headless profile cannot resolve to the builtin launch executable"
assert_equal 0 "$(profile_list | grep -c '^agy$')" "headless-only names stay out of the interactive list"
profile_exists agy
assert_failure $? "a stored headless name is not an interactive profile"

test_summary
