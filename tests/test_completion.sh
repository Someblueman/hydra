#!/bin/sh
# Unit tests for lib/completion.sh
# POSIX-compliant test framework

# Source the library under test
# shellcheck source=../lib/completion_bash.sh
# shellcheck disable=SC1091
. "$(dirname "$0")/../lib/completion_bash.sh"
# shellcheck source=../lib/completion_zsh.sh
# shellcheck disable=SC1091
. "$(dirname "$0")/../lib/completion_zsh.sh"
# shellcheck source=../lib/completion_fish.sh
# shellcheck disable=SC1091
. "$(dirname "$0")/../lib/completion_fish.sh"
# shellcheck source=../lib/completion.sh
# shellcheck disable=SC1091
. "$(dirname "$0")/../lib/completion.sh"

# Common test helpers
# shellcheck source=./helpers.sh
# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"

# Test generate_completion dispatcher with bash
test_generate_completion_bash() {
    echo "Testing generate_completion bash..."

    output=$(generate_completion bash)
    assert_success $? "generate_completion bash should succeed"

    # Check for bash completion header
    assert_contains "$output" "Bash completion for hydra" "Bash output contains expected header"

    # Check for function definition
    assert_contains "$output" "_hydra_completion" "Bash output contains completion function"
}

# Test generate_completion dispatcher with zsh
# Ask the bash completion for replies, where bash is installed.
bash_replies() {
    bash -c 'eval "$1"; shift; COMP_WORDS=("$@"); COMP_CWORD=$(($# - 1)); _hydra_completion; echo "${COMPREPLY[*]}"' \
        bash "$(generate_bash_completion)" "$@"
}

test_bash_completion_replies() {
    command -v bash >/dev/null 2>&1 || return 0
    assert_equal "verify backup rollback" "$(bash_replies hydra state "")" "state subcommands complete"
    assert_equal "verify tail filter retain repair" "$(bash_replies hydra events "")" "events subcommands complete"
    assert_equal "all" "$(bash_replies hydra dashboard --panes-per-session a)" "dashboard pane counts complete"
    assert_equal "plan" "$(bash_replies hydra pla)" "plan is offered"
    assert_equal "policy" "$(bash_replies hydra plan pol)" "plan subcommands complete"
}

test_generate_completion_zsh() {
    echo "Testing generate_completion zsh..."

    output=$(generate_completion zsh)
    assert_success $? "generate_completion zsh should succeed"

    # Check for zsh completion header
    assert_contains "$output" "#compdef hydra" "Zsh output contains compdef header"

    # Check for function definition
    assert_contains "$output" "_hydra()" "Zsh output contains _hydra function"
}

# Test generate_completion dispatcher with fish
test_generate_completion_fish() {
    echo "Testing generate_completion fish..."

    output=$(generate_completion fish)
    assert_success $? "generate_completion fish should succeed"

    # Check for fish completion header
    assert_contains "$output" "Fish completion for hydra" "Fish output contains expected header"

    # Check for complete command
    assert_contains "$output" "complete -c hydra" "Fish output contains complete command"
}

# Test generate_completion with default (no argument)
test_generate_completion_default() {
    echo "Testing generate_completion with no argument (default to bash)..."

    output=$(generate_completion)
    assert_success $? "generate_completion with no args should succeed"

    # Should default to bash
    assert_contains "$output" "Bash completion for hydra" "Default output is bash completion"
}

# Test generate_completion with unknown shell
test_generate_completion_unknown() {
    echo "Testing generate_completion with unknown shell..."

    output=$(generate_completion unknown 2>&1)
    exit_code=$?
    assert_failure $exit_code "generate_completion unknown should fail"

    # Check for error message
    assert_contains "$output" "Unknown shell" "Error message mentions unknown shell"

    # Check for supported shells list
    assert_contains "$output" "bash, zsh, fish" "Error message lists supported shells"
}

test_completion_includes_shipped_commands() {
    echo "Testing completion lists shipped commands..."

    bash_out=$(generate_completion bash)
    zsh_out=$(generate_completion zsh)
    fish_out=$(generate_completion fish)

    for cmd in spawn init agent capabilities workflow path lifecycle outcome wait adapter resume notify exec diff review provenance claim scope collision resource gate context sync land integrate du gc worktree snapshot list switch kill regenerate state events status doctor dashboard dashboard-exit cycle-layout tui cleanup pr template completion version help group send reply recv tail broadcast wait-idle pool schedule wake goal; do
        assert_contains "$bash_out" "$cmd" "bash completion includes $cmd"
        assert_contains "$zsh_out" "$cmd" "zsh completion includes $cmd"
        assert_contains "$fish_out" "$cmd" "fish completion includes $cmd"
    done

    option_status=0
    for mapping in \
        claim:path claim:access claim:reason claim:expires-at claim:json \
        scope:read scope:write scope:json collision:json \
        resource:port resource:compose-project resource:database resource:json \
        gate:name gate:by gate:reason gate:json \
        context:diff context:file context:note context:history context:artifact context:json \
        sync:from sync:gate sync:dry-run land:into land:gate land:dry-run land:keep-head \
        workflow:json integrate:base integrate:target integrate:into integrate:dry-run \
        integrate:execute integrate:gate integrate:by integrate:apply \
        du:json gc:policy gc:apply gc:dry-run gc:include-dirty gc:older-than \
        worktree:reason worktree:dry-run worktree:apply snapshot:native snapshot:shell snapshot:json; do
        command="${mapping%%:*}"
        option="${mapping#*:}"
        printf '%s\n' "$bash_out" | awk -v start="=~ $command ]]" -v needle="--$option" '
            index($0, start) { block = 1 }
            block && index($0, needle) { found = 1 }
            block && /^    fi$/ { exit }
            END { exit found ? 0 : 1 }
        ' || option_status=1
        printf '%s\n' "$zsh_out" | awk -v start="                $command)" -v needle="--$option" '
            index($0, start) { block = 1 }
            block && index($0, needle) { found = 1 }
            block && /                    ;;/ { exit }
            END { exit found ? 0 : 1 }
        ' || option_status=1
        printf '%s\n' "$fish_out" | awk -v command="$command" -v option="-l $option" '
            index($0, "__fish_seen_subcommand_from") && index($0, command) && index($0, option) { found = 1 }
            END { exit found ? 0 : 1 }
        ' || option_status=1
    done
    assert_success "$option_status" "all completion generators map shipped options to their commands"

    HYDRA_BIN="$(cd "$(dirname "$0")/.." && pwd)/bin/hydra"
    cli_status=0
    for shell in bash zsh fish; do
        case "$shell" in fish) needle='-l dry-run' ;; *) needle='--dry-run' ;; esac
        "$HYDRA_BIN" completion "$shell" | grep -Fq -- "$needle" || cli_status=1
    done
    assert_success "$cli_status" "real CLI emits kill dry-run completion for every shell"

    kill_option_status=0
    bash_kill_block="$(printf '%s\n' "$bash_out" | awk '/^        kill\)/ { block = 1; next } block && /^            ;;/ { exit } block { print }')"
    zsh_kill_block="$(printf '%s\n' "$zsh_out" | awk '/^                kill\)/ { block = 1; next } block && /^                    ;;/ { exit } block { print }')"
    for option in dry-run all group force; do
        case "$bash_kill_block" in *"--$option"*) ;; *) kill_option_status=1 ;; esac
        case "$zsh_kill_block" in *"--$option"*) ;; *) kill_option_status=1 ;; esac
        printf '%s\n' "$fish_out" | grep '__fish_seen_subcommand_from kill' | grep -Eq -- "-l $option([[:space:]]|$)" || kill_option_status=1
    done
    assert_success "$kill_option_status" "kill completion includes selectors and dry-run in every shell"

    short_group_status=0
    case "$bash_out" in *'--force -g --group'*) ;; *) short_group_status=1 ;; esac
    case "$zsh_out" in *"'{-g,--group}'"*) ;; *) short_group_status=1 ;; esac
    case "$fish_out" in *'-s g -l group'*) ;; *) short_group_status=1 ;; esac
    assert_success "$short_group_status" "kill completions include short -g group selector"

    remote_setup_status=0
    for word in setup trust-key preflight provision agents install-agent sign-in project; do
        for generated in "$bash_out" "$zsh_out" "$fish_out"; do
            case "$generated" in *"$word"*) ;; *) remote_setup_status=1 ;; esac
        done
    done
    for option in fingerprint approve record agent ssh-config binary project from to skip; do
        case "$bash_out" in *"--$option"*) ;; *) remote_setup_status=1 ;; esac
        case "$zsh_out" in *"--$option"*) ;; *) remote_setup_status=1 ;; esac
        printf '%s\n' "$fish_out" | grep '__fish_seen_subcommand_from remote' | grep -Eq -- "-l $option([[:space:]]|$)" || remote_setup_status=1
    done
    assert_success "$remote_setup_status" "remote setup commands and options complete in every shell"

    # tui offers its diagnostics option.
    tui_option_status=0
    printf '%s\n' "$bash_out" | grep '^        tui)' | grep -q -- '--capabilities' || tui_option_status=1
    printf '%s\n' "$zsh_out" | awk '
        index($0, "                tui)") { block = 1 }
        block && index($0, "--capabilities") { found = 1 }
        block && /                    ;;/ { exit }
        END { exit found ? 0 : 1 }
    ' || tui_option_status=1
    printf '%s\n' "$fish_out" | grep '__fish_seen_subcommand_from tui' | grep -Eq -- '-l capabilities([[:space:]]|$)' || tui_option_status=1
    assert_success "$tui_option_status" "tui completion offers --capabilities in every shell"
}

# Each shell reads its own script without a syntax error. A shell that is not
# installed is skipped; bash is on every CI host.
test_completion_scripts_parse() {
    echo "Testing completion scripts parse..."

    parse_file="$(test_mktemp_file)"
    for shell in bash zsh fish; do
        command -v "$shell" >/dev/null 2>&1 || { echo "[SKIP] $shell is not installed"; continue; }
        generate_completion "$shell" > "$parse_file"
        "$shell" -n "$parse_file"
        assert_success $? "$shell parses its completion script"
    done
    rm -f "$parse_file"
}

# Run all tests
echo "=== Completion Tests ==="
echo ""

test_generate_completion_bash
echo ""
test_bash_completion_replies
echo ""
test_generate_completion_zsh
echo ""
test_generate_completion_fish
echo ""
test_generate_completion_default
echo ""
test_generate_completion_unknown
echo ""
echo ""
test_completion_includes_shipped_commands
echo ""
test_completion_scripts_parse
test_summary
