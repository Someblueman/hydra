#!/bin/sh
# hydra help and the completions of bash, zsh and fish, all written from one
# table of commands (src/fleet/commands).

# shellcheck source=./helpers.sh
# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"

root="$(cd "$(dirname "$0")/.." && pwd)"
hydra="$root/bin/hydra"
work="$(mktemp -d "${TMPDIR:-/tmp}/hydra-completion.XXXXXX")" || exit 1
trap 'rm -rf "$work"' EXIT
HYDRA_HOME="$work/home"; export HYDRA_HOME
mkdir -p "$HYDRA_HOME/templates" "$work/bin" "$work/repo"
: > "$HYDRA_HOME/templates/web.yml"

for shell in bash zsh fish; do "$hydra" completion "$shell" > "$work/$shell" || : > "$work/$shell"; done

# The completions ask hydra for its heads.
printf '#!/bin/sh\nprintf %s\n' "'{\"heads\":[{\"branch\": \"head-a\"},{\"branch\": \"head-b\"}]}\n'" > "$work/bin/hydra"
chmod +x "$work/bin/hydra"
git -C "$work/repo" init -q -b trunk
git -C "$work/repo" -c user.name=t -c user.email=t@example.invalid commit -q --allow-empty -m start
: > "$work/repo/notes.txt"
PATH="$work/bin:$PATH"; export PATH

# What a shell offers at the end of these words, sorted, in one line.
bash_offers() {
    # shellcheck disable=SC2016 # bash reads it
    (cd "$work/repo" && bash -c '. "$1"; shift; COMP_WORDS=("$@"); COMP_CWORD=$(($# - 1)); _hydra_completion; printf "%s\n" "${COMPREPLY[@]}"' bash "$work/bash" "$@" | sort | tr '\n' ' ')
}
fish_offers() {
    # shellcheck disable=SC2016 # fish reads it
    (cd "$work/repo" && fish --no-config -c 'source $argv[1]; complete -C "$argv[2..-1]"' "$work/fish" "$@" | cut -f1 | sort | tr '\n' ' ')
}
offers() {
    _expected="$1"; shift
    assert_equal "$_expected " "$(bash_offers "$@")" "bash: $*"
    if command -v fish >/dev/null 2>&1; then assert_equal "$_expected " "$(fish_offers "$@")" "fish: $*"; fi
}

test_offers() {
    echo "Testing what is offered..."
    offers "plan" hydra pla
    offers "policy" hydra plan pol
    offers "backup rollback verify" hydra state ""
    offers "filter repair retain tail verify" hydra events ""
    offers "all" hydra dashboard --panes-per-session a
    offers "bash fish zsh" hydra completion ""
    offers "default dev full" hydra spawn -l ""
    offers "--layout" hydra spawn --lay
    offers "web" hydra spawn --template ""
    offers "trunk" hydra spawn ""
    offers "head-a head-b" hydra kill ""
    offers "--dry-run" hydra kill --group red --dry
    offers "head-a head-b" hydra diff --stat ""
    offers "list remove status" hydra remote setup ""
    offers "--agent --approve" hydra remote install-agent --a
    offers "stderr stdout" hydra fleet task logs --stream ""
    offers "approve reject" hydra fleet task decide --id t1 --decision ""
    offers "abandoned blocked canceled done failed" hydra outcome head-a ""
    offers "notes.txt" hydra workflow run no
    offers "notes.txt" hydra workflow plan compile a.json no
    offers "create head-a head-b status wait" hydra group ""
}

test_scripts_parse() {
    echo "Testing that each shell reads its script..."
    for shell in bash zsh fish; do
        assert_test "the script of $shell is not empty" -s "$work/$shell"
        command -v "$shell" >/dev/null 2>&1 || { echo "[SKIP] $shell is not installed"; continue; }
        "$shell" -n "$work/$shell"
        assert_success $? "$shell parses its script"
    done
    assert_equal '#compdef hydra' "$(sed -n 1p "$work/zsh")" "zsh finds the script by its first line"
}

# What the dispatcher runs, the table names, and the other way round.
test_table_is_complete() {
    echo "Testing that the table and the dispatcher agree..."
    awk '/^    case "\$\{1:-\}" in/ { inside++ } inside == 2 && /^        [a-z][a-z|-]*\)/ { sub(/\).*/, ""); gsub(/[ ]/, ""); gsub(/\|/, "\n"); print }' "$root/lib/cli.sh" |
        grep -v -e '^fleet-local$' -e '^-' > "$work/run"
    printf 'completion\nhelp\n' >> "$work/run"
    "$hydra" help | awk '/^Commands:/ { inside = 1; next } /^Options:/ { inside = 0 } inside && /^  [^ ]/ { print $1 }' > "$work/named"
    sort -o "$work/run" "$work/run"; sort -o "$work/named" "$work/named"
    assert_test "the dispatcher's commands were read" "$(wc -l < "$work/run")" -gt 50
    assert_equal "" "$(comm -3 "$work/run" "$work/named")" "the same commands are run and named"
    # An option that no code reads is a leftover.
    sed -n "s/.* options='\([^']*\)'.*/\1/p" "$work/bash" | tr ' ' '\n' | grep '^--' | sort -u > "$work/options"
    find "$root/lib" "$root/src" -type f ! -path '*/src/fleet/commands/*' -exec cat {} + | grep -oE -e '--[a-z][a-z0-9-]*' | sort -u > "$work/read"
    assert_equal "" "$(comm -23 "$work/options" "$work/read")" "every option of the table is one that the code reads"
}

test_help() {
    echo "Testing help..."
    while IFS= read -r command; do
        "$hydra" "$command" --help > "$work/help" 2>&1 < /dev/null
        assert_success $? "hydra $command --help"
        assert_test "hydra $command --help says something" -s "$work/help"
    done < "$work/named"
    help="$("$hydra" kill --help)"
    assert_contains "$help" "Usage: hydra kill" "kill --help starts with its usage"
    assert_contains "$help" "-g, --group <name>" "kill --help lists its options"
    assert_not_contains "$help" "Work towards" "kill --help is about kill only"
    help="$(HYDRA_HOME=/dev/null/nowhere "$hydra" spawn --help 2>&1)"
    assert_contains "$help" "--headless" "help needs no state"
    assert_contains "$("$hydra" integrate --help)" "integrate train" "integrate gives its own help"
    output="$("$hydra" nonsense --help 2>&1)"
    assert_failure $? "an unknown command has no help"
    assert_contains "$output" "Unknown command 'nonsense'" "and is named"
}

test_shells() {
    echo "Testing the shell argument..."
    assert_equal "$(cat "$work/bash")" "$("$hydra" completion)" "bash is the shell when none is given"
    output="$("$hydra" completion csh 2>&1)"
    assert_failure $? "another shell is refused"
    assert_contains "$output" "Supported shells: bash, zsh, fish" "and the supported ones are named"
}

echo "=== Help and completion ==="
test_offers
test_scripts_parse
test_table_is_complete
test_help
test_shells
test_summary
