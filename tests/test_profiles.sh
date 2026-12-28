#!/bin/sh
# Agent profiles: those Hydra knows and those the user registers.
root="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
# shellcheck disable=SC1091
. "$root/tests/helpers.sh"
fixture="$(test_mktemp_dir)"
trap 'rm -rf "$fixture"' EXIT
test_exit_on_signals
export HYDRA_HOME="$fixture/home"
mkdir "$HYDRA_HOME"
hydra() { "$root/bin/hydra" "$@"; }
# Usage: field <profile> <field>
field() { hydra agent show "$1" 2>/dev/null | sed -n "s/^  $2: //p"; }
listed() { hydra agent list | grep -c "^$1 "; }

hydra agent show none > /dev/null
assert_success $? "none is a first-class profile"
assert_equal task-file "$(field claude prompt_mode)" "Claude task transport is declared"
assert_equal session-id "$(field claude resume_mode)" "Claude resume recipe is declared"
assert_equal cwd-last "$(field codex resume_mode)" "Codex interactive resume remains cwd-scoped"
assert_equal cursor-agent "$(field cursor executable)" "Cursor profile selects the agent CLI"
for builtin in agy cursor opencode; do
    assert_equal task-file "$(field "$builtin" prompt_mode)" "$builtin declares task delivery"
    assert_equal none "$(field "$builtin" resume_mode)" "$builtin interactive launch does not invent a recorded session"
done

agent="$fixture/fake agent"
printf '#!/bin/sh\necho "fake 1.0"\n' > "$agent"
chmod +x "$agent"
hydra agent init fixture --executable "fake agent" > /dev/null 2>&1
assert_failure $? "a profile needs an absolute path"
hydra agent init claude --executable "$agent" > /dev/null 2>&1
assert_failure $? "and a name that Hydra does not use"
hydra agent init Bad/name --executable "$agent" > /dev/null 2>&1
assert_failure $? "which is safe as a file name"
hydra agent init fixture --executable "$agent" --prompt-mode task-file > /dev/null
assert_success $? "a profile takes an executable with a space in its path"
hydra agent doctor | grep -Fx '[OK] fixture: fake 1.0; prompt=task-file; resume=none; adapter=none' > /dev/null
assert_success $? "hydra agent doctor asks it for its version"
hydra capabilities --json | grep -F '{"name":"fixture","available":true,"tier":1,"prompt_mode":"task-file","resume_mode":"none","adapter":"none","confidence":"user-declared"}' > /dev/null
assert_success $? "and hydra capabilities has it"

# A formerly custom name must not silently switch executables after an upgrade.
cp -R "$HYDRA_HOME/profiles/fixture" "$HYDRA_HOME/profiles/agy"
assert_equal "$agent" "$(field agy executable)" "a registered agy keeps its executable"
assert_equal 1 "$(listed agy)" "and is listed once"
assert_equal task-file "$(field agy prompt_mode)" "and so is how it takes a task"
printf '{}\n' > "$HYDRA_HOME/profiles/agy/adapter.json"
hydra agent show agy > /dev/null 2>&1
assert_failure $? "a headless profile of that name is no interactive one"
assert_equal 0 "$(listed agy)" "and is not listed as one"
test_summary
