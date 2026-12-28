#!/bin/sh
# Hydra usage text and top-level command dispatcher.

# Display usage information
usage() {
    cat <<EOF
hydra - Manage parallel AI coding sessions with optional tmux and git worktrees

Usage: hydra <command> [options]

Commands:
  spawn <branch>    Create a new worktree (tmux session unless --headless)
                    Options:
                      -l, --layout <layout>    Apply tmux layout
                      -n, --count <number>     Spawn multiple sessions (1-10)
                      --profile <name>         Select an agent profile
                      --ai <tool>              Override the AI executable
                      --no-agent              Create a first-class plain shell head
                      --headless              Create a terminal-free execution head
                      --dry-run               Print the resolved plan without mutation
                      --attach                Attach to the new session (default: stay here)
                      --resume                Resume a stopped head of the same branch
                      --prompt <text>          Record and inject task text at launch
                      --prompt-file <path>     Read task text from a file
                      --issue-body             Use --issue body as task text
                      --completion-policy <p>  declared-done, observed-exit-zero, or either
                      --scope-read <pattern>   Inject and record a read-only path scope
                      --scope-write <pattern>  Inject and record a writable path scope
                      --agents <spec>          Mixed agents (e.g., "claude:2,aider:1")
                      -g, --group <name>       Assign to a group for bulk operations
                      --after <deps>           Wait for sessions to complete (e.g., "branch1,branch2")
                      --pr-new                 Create a draft PR after spawning
                      -t, --template <name>    Apply session template
  spawn --issue <#> Create a head from a GitHub issue
  spawn --pr <#>    Create a head from an existing GitHub PR
  init              Register this repository on this host (identity, profile, worktree root, trust)
                    Writes nothing into the source tree unless --write-shared-config is given
                    Options:
                      --profile <name>         Default agent profile for new heads
                      --no-agent               Default to plain shell heads
                      --trust                  Approve the exact current .hydra/ content
                      --worktree-root <path>   Where this host creates worktrees
                      --write-shared-config    Preview and write a committed .hydra/config.yml
                      --force                  Replace an existing .hydra/config.yml
                      -j, --json               Output in JSON format
  agent             Inspect, probe, or import agent profiles
                    Headless: agy (Antigravity), cursor (Cursor Agent), opencode,
                              claude, codex, pi; inspect with agent contract NAME
                    default [<name>|off] [--steps] [--project]: the agent for new
                    heads or for plan steps, in every project or this one
                    locate [--json] [--record EXECUTABLE PATH] [--forget EXECUTABLE]
                              find agents outside PATH (~/.local/bin, ...) and
                              record where one lives; PATH still wins
  remote            Manage OpenSSH aliases: add NAME [USER@]SSH_ALIAS, remove NAME, list
                    Guided setup: setup [NAME] [USER@]HOST [--ssh-config FILE] [--binary FILE]
                                  [--project DIR]
                                  setup status NAME, setup list, setup remove NAME;
                                  resumes from saved state
                    Steps: trust-key NAME [--fingerprint SHA256:...], preflight NAME,
                           provision NAME [--approve SHA256] [--binary FILE],
                           agents NAME [--record EXE=/path], install-agent NAME --agent A
                           [--approve SHA256], sign-in NAME --agent A,
                           project NAME [--from DIR] [--to PATH] [--approve SHA256] | --skip
                           (all accept --json)
  admission         Inspect or configure host-wide execution reservations and FIFO admission
                    Usage: hydra admission --help
  fleet             Bootstrap, inspect, attach, and operate trusted remote Hydra hosts
                    Commands: list, doctor, admission, handshake, bootstrap, package, init, spawn,
                              signal, cancel, send, tail, reply, workflow, attach, export, import,
                              overview, reconcile, watch, tui, task, placement (see fleet help)
                    Placement: fleet task submit --placement auto|HOST --input PACKAGE --key KEY
                               [--separate-from TASK_ID]; fleet placement explain|replay|withdraw
                               TASK_ID; fleet placement drain|undrain HOST; fleet placement policy
                    Options: --project PATH, --instance ID, --jobs 1-16, --timeout 1-300
                    Onboarding: discover|qualify --ssh ALIAS | --inventory FILE --select NAME
                                | --source ssh-config[:FILE]|ansible-inventory:FILE|dns-sd[:DOMAIN]
                                  [--select NAME] [--diff]; enroll review|apply|status (see fleet help)
                    Revocation: revoke candidate|source|transport|package|project ID --reason TEXT
                                revoke list [--scope SCOPE]; final, local, never edits known_hosts
  capabilities      Print machine-readable Hydra and agent capabilities
  plan              Review, approve and follow a plan an agent proposed
                    Usage: hydra plan --help (the short plan format: hydra plan schema)
  epic              Work towards a bigger goal with several plans that build on each other
                    Usage: hydra epic --help (the format of an epic: hydra epic schema)
  goal              Keep something true: measure it on a timer, and start an agent when it fails
                    Usage: hydra goal --help
  workflow          Run or inspect finite, recoverable workflow definitions
                    Usage: hydra workflow list
                           hydra workflow <show|validate|dry-run|run> <id|path>
                           hydra workflow <status|cancel|resume> <run-id>
                           hydra workflow plan --help
  path [<branch>]   Print the stored worktree path for a head
  lifecycle <head>  Show declared outcome, observed status, and liveness
  outcome <head>    Declare an instance-scoped outcome
  wait <head>       Wait for durable lifecycle evidence
  adapter ingest    Ingest a canonical provider-neutral adapter event
  adapter activity  Record an observer's inferred activity change (JSON on stdin)
  adapter watch     Record that an observer is watching this project's heads
  resume <head>     Create a new instance using durable resume metadata
                    --terminal: restart only a stopped interactive terminal;
                    requires the existing worktree and never recreates it
  notify            Configure rate-limited local lifecycle notifications, such as
                    notify enable lifecycle.waiting (an agent needs you) or
                    lifecycle.turn-ended (an agent finished its turn)
  exec              Run an out-of-band command in selected worktrees
                    Options:
                      --branch <head>          Select one head (repeatable)
                      --group <name>           Select one group
                      --all                    Select all active project heads
                      --exit-code             Return command status (one head only)
                      --profile <name>         Run a declared headless agent
                      --prompt-file <file>     Deliver a bounded task prompt
                      --resume-run <run>       Resume its exact recorded session
                      --result-file <file>     Capture a new answer artifact
                      --require <caps>         Required comma-separated capabilities
                      --unattended             Let the agent edit and run commands without
                                               asking, with its own guard on
                      --retain-raw             Retain bounded provider stdout/stderr
                      --jobs <1-16>            Bounded parallelism (default 4)
                      --timeout <seconds>      Per-command timeout (default 300)
                      --json                   Versioned results
                      --shell <text>           Trusted shell-string mode
                      --allow-shell            Explicit shell execution acknowledgement
  diff <head>       Show changes from the recorded base reference
  review <head>     Summarize Git review evidence from the recorded base
  provenance <head> Show recorded task, profile, version, and trust provenance
  claim             Add, list, or remove expiring path intent claims
  scope             Set, show, or check read/write head scopes
  collision         Classify claim, overlap, predicted, and observed conflicts
  resource          Allocate, inspect, export, or release per-head resources
  gate              Run verification gates and record explicit approvals
  context           Create typed, explicit context packs without implicit files
  sync <head>       Safely merge a named ref into a clean, approved head
  land <worker>     Merge a plan's verified result (or a gated head) into your current branch
  integrate         Assemble, verify, approve, and promote completed heads
                    Use "integrate train" for per-candidate guarded gates
  du                Report per-head worktree and durable-state disk usage
  gc                Apply explicit orphaned, stopped, or archive cleanup policies
  worktree doctor   Inspect, lock, unlock, move, repair, or prune Git worktrees
  snapshot          Emit canonical state JSON; --native says why the core was
                    not used, --shell never runs it
  list              List all active Hydra heads (branch, agent, session state, reported outcome, age)
                    Options:
                      -g, --group <name>       Filter by group
                      --groups                 List all groups with session counts
                      -j, --json               Output in JSON format
                      --verbose                Show session names and full lifecycle fields
                      --deps                   Show dependency tree
                      --git                    Show recorded-base Git evidence
                      --no-pr-status           Skip fetching PR status (faster)
                      --refresh-pr-status      Force refresh PR status cache
  switch [branch]   Switch to a head directly, or choose interactively
  kill <branch>     Remove a worktree and its tmux session
  kill --all        Kill all hydra sessions
  kill -g|--group <name>  Kill all sessions in a group
                    Options:
                      --dry-run        Preview selected heads without changes
                      --force          Skip confirmation prompt
                      --protect-untracked  Refuse ordinary untracked worktree files
  group <branch>    Show or set group for a session
                    Usage:
                      group <branch>           Show current group
                      group <branch> <name>    Set group
                      group <branch> --clear   Remove from group
                      group create <name> <branch> [branch...]
                                               Create group with sessions
                      group wait <name>        Wait for group to complete
                      group status <name>      Show group health status
                    Options for subcommands:
                      -t, --timeout <N>        Wait timeout in seconds
                      -j, --json               JSON output for status
  send <branch> <msg> Queue a message to another session's inbox
  reply <branch>    Show what a waiting agent asks, or answer it without its terminal
                    Options:
                      --allow                  Allow what it asks permission for
                      --deny [-- <why>]        Refuse it; the reason goes to the agent
                      --answer <answer>        Answer a question: an option's number or
                                               your own words; repeat it for each question
                      -- <text>, --stdin       Write to an agent that finished its turn
                      --wait <id>              Answer only this wait
                      --kind <kind>            Only a permission, question or turn
                      -j, --json               Output in JSON format
  recv              Read and clear messages for current session
                    Options:
                      --peek                   Don't remove messages
                      -j, --json               Output in JSON format
  pr [<branch>]     Create or show GitHub PR for a session
                    If no branch specified, uses current session
                    Following it (reads GitHub through gh; never merges):
                      <branch> --refresh        Read its checks and comments from GitHub
                      --refresh --all           The same for every head
                      <branch> --status [--json] Show what was read last
                      <branch> --feedback --group checks|review|outside
                                                Print what --send would send
                      <branch> --send --group G [--revision R]
                                                Send what is new to the waiting agent
                      <branch> --seen|--unseen --group G  Put it away, or back
  tail <branch>     View output from a session
                    Options:
                      -n, --lines <N>          Number of lines (default: 50)
                      -f, --follow             Continuously watch output
  broadcast         Expert utility: type text into tmux panes
                    Options:
                      -g, --group <name>       Target specific group
                      --pane <target>          Explicit tmux pane (window.pane or session:window.pane)
                      --force                  Send to :0.0 even if that pane is the agent
  wait-idle         Expert utility: wait for terminal inactivity
                    Options:
                      -g, --group <name>       Wait for specific group
                      -s, --seconds <N>        Idle threshold (default: 10)
                      -t, --timeout <N>        Max wait time (default: 300)
  regenerate        Restore tmux sessions for existing worktrees
  state             Verify, back up, or roll back durable state
  events            Verify, tail, filter, retain, or repair head events
  status            Show health status of all heads
                    Options:
                      -j, --json               Output in JSON format
  doctor            Check install, dependencies, and first-run readiness
                    Options:
                      -f, --fix                Auto-fix detected issues
                      --fix-permissions        Remove group/other write from your own Hydra state
  cleanup           Stop dead heads, remove stale locks, offer to remove leftover worktrees
                    Options:
                      --include-dirty          Also remove leftover worktrees with uncommitted changes
  dashboard         View all sessions in a single dashboard
                    Options:
                      -p, --panes-per-session <N|all>  Collect multiple panes per session
  tui               Native mission control (needs the hydra-tui helper)
                    Options:
                      --capabilities [--json]  Show TUI availability and dispatch policy
  cycle-layout      Cycle through tmux pane layouts
  pool              File-backed task pools with sealed bounded expansions
                    Usage: hydra pool create|add|seal|claim|complete|cancel|status|list|run
                           hydra pool --help
  schedule          Host-timer schedules that submit work with a dedup token
                    Usage: hydra schedule add|install|uninstall|list|remove|run-now|status
                           hydra schedule --help
  wake              Start agents on outside events, or now and then (needs hydra-fleet)
                    Usage: hydra wake add|send|run|list|status|retry|dismiss|remove
                           hydra wake --help
  completion        Generate shell completion scripts
  version           Show version information

Options:
  -h, --help        Show this help message

Examples:
  hydra init --no-agent --trust            # After reviewing repository configuration
  hydra spawn feature-x --profile codex --prompt "Add tests"
  hydra spawn scratch --no-agent          # Plain shell head
  hydra list                              # Inspect active heads
  hydra exec --branch feature-x -- make test
  hydra send feature-x "Please review the failing test"  # Queue an inbox message
  hydra recv --peek                        # Read from inside the receiving head
  hydra diff feature-x --stat
  hydra gate run feature-x --name tests -- make test
  hydra kill feature-x                    # After preserving the work you need

Terminal inactivity is an observation, not task completion. Use lifecycle/outcome
records for declared outcomes and exec/gate results for command verification.
See docs/USAGE.md for grouped command recipes and expert terminal utilities.

Environment:
  HYDRA_HOME        Directory for runtime files (default: ~/.hydra)
  HYDRA_SKIP_AI     Non-interactive shell-only default
  HYDRA_NO_AGENT_HOOKS  Set to 1 to start agents without what makes them
                      report when they wait for you
  HYDRA_ROOT        Override hydra installation path (for library discovery)
  HYDRA_DASHBOARD_PANES_PER_SESSION  Panes per session for dashboard (1, N, or all)
  HYDRA_ADMISSION_QUEUE_SECONDS  Admission wait deadline (default: 60); also
                      bounds an execution's wait for the busy admission lock
  HYDRA_ADMISSION_LABELS  Comma-separated required host labels
  HYDRA_SKIP_SETUP  Set to 1 to skip environment setup commands
  HYDRA_SETUP_CONTINUE  Set to 1 to continue spawn even if setup fails
  HYDRA_CORE        Explicit optional hydra-core executable
  HYDRA_CORE_TIMEOUT_SECONDS  Native handshake/command timeout (default: 2)
  HYDRA_TUI_BIN     Explicit optional hydra-tui executable
EOF
}

# Short first-use usage for a bare 'hydra' outside a repository or without a terminal.
usage_short() {
    cat <<EOF
hydra — run coding agents on isolated branches from one control centre.
Run 'hydra' inside a repository to start.

Usage: hydra <command> [options]

Common commands:
  init              Prepare this repository (identity, trust, agent profile)
  spawn <branch>    Start an agent on a new branch in its own worktree
  list              Show heads: branch, agent, session state, reported outcome, age
  status            Show health of every head
  switch [branch]   Attach to a head's terminal
  kill <branch>     Remove a head (closes its terminal and worktree; keeps the branch)
  tui               Open the control centre
  doctor            Check the install, dependencies, and first-run readiness
  agent             Inspect or probe coding-agent profiles
  workflow          Run or inspect finite, recoverable workflows

Run 'hydra help' for the full command list, or 'hydra <command> --help'.
EOF
}

# Print the usage block for one command from the full usage text.
# Usage: usage_command <command>
# Returns: 0 when a block was printed, 1 when the command has no block
usage_command() {
    _uc_block="$(usage | awk -v cmd="$1" '
        /^Commands:/ { in_commands = 1; next }
        /^Options:/ { in_commands = 0 }
        !in_commands { next }
        /^  [^ ]/ { active = ($1 == cmd) }
        active { print }
    ')"
    [ -n "$_uc_block" ] || return 1
    printf 'Usage: hydra %s [options]\n\n%s\n\n' "$1" "$_uc_block"
    printf "Run 'hydra help' for the full command list.\n"
}

# Commands whose -h/--help is answered from the shared usage text.
# Commands with their own richer help (workflow, admission, claim, ...) keep it.
usage_command_handles() {
    case "$1" in
        spawn|init|agent|remote|fleet|capabilities|path|lifecycle|outcome|wait|adapter|resume|notify|exec|diff|review|provenance|integrate|list|switch|kill|group|send|reply|recv|pr|tail|broadcast|wait-idle|regenerate|state|events|status|doctor|cleanup|dashboard|tui|cycle-layout|completion)
            return 0 ;;
    esac
    return 1
}

# Main command dispatcher
main() {
    if [ -z "${1:-}" ]; then
        # A bare 'hydra' in a repository with a terminal opens the control centre.
        if [ -t 0 ] && [ -t 1 ] && git rev-parse --is-inside-work-tree >/dev/null 2>&1; then
            set -- tui
        else
            usage_short
            return 0
        fi
    fi
    case "${2:-}" in
        -h|--help)
            if usage_command_handles "$1"; then
                usage_command "$1"
                return $?
            fi
            ;;
    esac
    HYDRA_JSON_REQUESTED=0
    case "${1:-}" in
        remote|fleet|init|capabilities|workflow|lifecycle|wait|exec|diff|review|provenance|claim|scope|collision|resource|gate|context|du|snapshot|list|status|group|reply|recv|pr|pool|schedule|wake)
            for _main_arg in "$@"; do
                case "$_main_arg" in
                    --) break ;;
                    -j|--json) HYDRA_JSON_REQUESTED=1 ;;
                esac
            done
            ;;
    esac
    export HYDRA_JSON_REQUESTED
    init_hydra_home

    # Load only the libraries needed for this command
    _load_libs_for_cmd "${1:-}" "${2:-}"

    case "${1:-}" in
        spawn) shift; cmd_spawn "$@" ;;
        init) shift; cmd_init "$@" ;;
        agent) shift; cmd_agent "$@" ;;
        admission) shift; cmd_admission "$@" ;;
        fleet-local) shift; cmd_fleet_local "$@" ;;
        fleet-away) shift; cmd_fleet_away "$@" ;;
        remote|fleet) cmd_fleet_dispatch "$@" ;;
        capabilities) shift; cmd_capabilities "$@" ;;
        path) shift; cmd_path "$@" ;;
        workflow) shift; cmd_workflow "$@" ;;
        plan) shift; cmd_plan "$@" ;;
        epic) shift; cmd_epic "$@" ;;
        goal) shift; cmd_goal "$@" ;;
        lifecycle) shift; cmd_lifecycle "$@" ;;
        outcome) shift; cmd_outcome "$@" ;;
        wait) shift; cmd_wait "$@" ;;
        adapter) shift; cmd_adapter "$@" ;;
        resume) shift; cmd_resume "$@" ;;
        notify) shift; cmd_notify "$@" ;;
        exec) shift; cmd_exec "$@" ;;
        diff) shift; cmd_diff "$@" ;;
        review) shift; cmd_review "$@" ;;
        provenance) shift; cmd_provenance "$@" ;;
        claim) shift; cmd_claim "$@" ;;
        scope) shift; cmd_scope "$@" ;;
        collision) shift; cmd_collision "$@" ;;
        resource) shift; cmd_resource "$@" ;;
        gate) shift; cmd_gate "$@" ;;
        context) shift; cmd_context "$@" ;;
        sync) shift; cmd_sync "$@" ;;
        land) shift; cmd_land "$@" ;;
        integrate) shift; cmd_integrate "$@" ;;
        du) shift; cmd_du "$@" ;;
        gc) shift; cmd_gc "$@" ;;
        worktree) shift; cmd_worktree "$@" ;;
        snapshot) shift; cmd_snapshot "$@" ;;
        list) shift; cmd_list "$@" ;;
        switch) shift; cmd_switch "$@" ;;
        kill) shift; cmd_kill "$@" ;;
        group) shift; cmd_group "$@" ;;
        send) shift; cmd_send "$@" ;;
        reply) shift; cmd_reply "$@" ;;
        recv) shift; cmd_recv "$@" ;;
        pr) shift; cmd_pr "$@" ;;
        template) shift; cmd_template "$@" ;;
        tail) shift; cmd_tail "$@" ;;
        broadcast) shift; cmd_broadcast "$@" ;;
        wait-idle) shift; cmd_wait_idle "$@" ;;
        regenerate) shift; cmd_regenerate "$@" ;;
        state) shift; cmd_state "$@" ;;
        events) shift; cmd_events "$@" ;;
        status) shift; cmd_status "$@" ;;
        doctor) shift; cmd_doctor "$@" ;;
        cleanup) shift; cmd_cleanup "$@" ;;
        dashboard) shift; cmd_dashboard "$@" ;;
        dashboard-exit) shift; cmd_dashboard_exit "$@" ;;
        tui) shift; cmd_tui "$@" ;;
        cycle-layout) shift; cmd_cycle_layout "$@" ;;
        completion) shift; generate_completion "$@" ;;
        pool) shift; cmd_pool "$@" ;;
        schedule) shift; cmd_schedule "$@" ;;
        wake) shift; cmd_wake "$@" ;;
        version|-v|--version)
            echo "Hydra version $HYDRA_VERSION"
            ;;
        help|-h|--help)
            usage
            ;;
        *)
            echo "Error: Unknown command '$1'" >&2
            echo "Run 'hydra help' for usage information" >&2
            exit 1
            ;;
    esac
}
