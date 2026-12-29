#!/bin/sh
# hydra template: templates are files of HYDRA_HOME/templates.
HYDRA_BIN="$(cd "$(dirname "$0")/.." && pwd)/bin/hydra"
# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"
test_dir="$(test_mktemp_dir)"
trap 'rm -rf "$test_dir"' EXIT
test_exit_on_signals
export HYDRA_HOME="$test_dir/home" HYDRA_NONINTERACTIVE=1
unset TMUX TMUX_PANE
templates="$HYDRA_HOME/templates"
template() { "$HYDRA_BIN" template "$@"; }

echo "Running template tests..."
echo "========================="
assert_contains "$(template list)" "No templates found" "an empty list says how to make one"
assert_equal 700 "$(test_file_mode "$templates")" "the directory is private"

for name in my-template my_template Template123; do
    template create "$name" >/dev/null
    assert_success $? "a template can be called $name"
done
for name in "" "my template" my.template my/template ../etc/passwd; do
    template create "$name" >/dev/null 2>&1
    assert_failure $? "a template cannot be called '$name'"
done
assert_contains "$(cat "$templates/my-template.yml")" "layout: default" "a new one has the usual settings"
assert_equal 600 "$(test_file_mode "$templates/my-template.yml")" "and is private"

printf '# Comment\nlayout: dev\ndescription: "My test template"\nnested:\n  - item1\n' > "$templates/beta.yaml"
printf 'layout: full\n' > "$templates/gamma.yml"
printf 'no template\n' > "$templates/notes.txt"
list="$(template list)"
assert_contains "$list" "  beta - My test template" "the list has names and descriptions"
assert_contains "$list" "  gamma" "also of one without a description"
assert_not_contains "$list" ".yml" "without the ending"
assert_not_contains "$list" notes "and without other files"

assert_contains "$(template show beta)" "layout: dev" "show prints a template"
for action in show edit delete; do
    template "$action" missing >/dev/null 2>&1
    assert_failure $? "$action fails for one that is not there"
done
(export EDITOR=cat; template edit gamma) | grep -q "layout: full"
assert_success $? "edit opens it in EDITOR"
template delete gamma --force >/dev/null
assert_success $? "delete succeeds"
assert_test "and removes the file" ! -e "$templates/gamma.yml"
echo n | test_with HYDRA_NONINTERACTIVE='' template delete beta >/dev/null 2>&1
assert_failure $? "delete asks first"
assert_test "and a no keeps it" -e "$templates/beta.yaml"

# =============================================================================
# Test: "hydra template create" from a head's session copies that head's config
# =============================================================================
test_template_create_from_head_session() {
    echo ""
    echo "Testing template create from a head's session..."
    _tcs_root="$(test_mktemp_dir)"
    _tcs_bin="$(cd "$(dirname "$0")/.." && pwd)/bin/hydra"
    (
        HYDRA_HOME="$_tcs_root/home"
        export HYDRA_HOME HYDRA_NONINTERACTIVE=1 HYDRA_SKIP_AI=1
        unset HYDRA_TEMPLATES_DIR TMUX TMUX_PANE
        mkdir -p "$_tcs_root/repo" && cd "$_tcs_root/repo" || exit 1
        test_git_repo .
        git commit --allow-empty -qm init
        "$_tcs_bin" init --no-agent >/dev/null 2>&1 || exit 1
        "$_tcs_bin" spawn tpl-head --no-agent >/dev/null 2>&1 || exit 1
        _tcs_worktree="$("$_tcs_bin" path tpl-head)" || exit 1
        mkdir -p "$_tcs_worktree/.hydra"
        printf 'layout: dev\n# from-head-config\n' > "$_tcs_worktree/.hydra/config.yml"
        # Run as the head's pane would: inside its tmux session and worktree.
        _tcs_pane="$(tmux display-message -p -t '=tpl-head:0.0' '#{pane_id}')" || exit 1
        _tcs_socket="$(tmux display-message -p -t '=tpl-head:0.0' '#{socket_path}')" || exit 1
        cd "$_tcs_worktree" || exit 1
        TMUX="$_tcs_socket,0,0" TMUX_PANE="$_tcs_pane" \
            "$_tcs_bin" template create from-head >/dev/null 2>&1 || exit 1
        grep -q 'from-head-config' "$HYDRA_HOME/templates/from-head.yml"
    )
    assert_success $? "template create copies the config of the head it runs in"
    (
        cd "$_tcs_root/repo" 2>/dev/null &&
            env HYDRA_HOME="$_tcs_root/home" HYDRA_NONINTERACTIVE=1 "$_tcs_bin" kill tpl-head >/dev/null 2>&1
    )
    tmux kill-session -t '=tpl-head:' 2>/dev/null || true
    rm -rf "$_tcs_root"
}

test_template_create_from_head_session

test_summary
