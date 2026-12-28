#!/bin/sh
# Fish completion generator for Hydra.

# Generate fish completion script
# Usage: generate_fish_completion
# Returns: Fish completion script on stdout
generate_fish_completion() {
    cat <<'EOF'
# Fish completion for hydra
complete -c hydra -f -n '__fish_use_subcommand' -a 'admission' -d 'Inspect or configure host-wide execution reservations'
complete -c hydra -f -n '__fish_seen_subcommand_from admission' -a 'status configure request inspect claim cancel unknown release'
complete -c hydra -f -n '__fish_seen_subcommand_from admission' -l json
complete -c hydra -f -n '__fish_seen_subcommand_from admission' -l summary
complete -c hydra -f -n '__fish_seen_subcommand_from admission' -l confirmed
complete -c hydra -f -n '__fish_seen_subcommand_from exec' -l profile -r
complete -c hydra -f -n '__fish_seen_subcommand_from exec' -l prompt-file -r
complete -c hydra -f -n '__fish_seen_subcommand_from exec' -l resume-run -r
complete -c hydra -f -n '__fish_seen_subcommand_from exec' -l result-file -r
complete -c hydra -f -n '__fish_seen_subcommand_from exec' -l require -r
complete -c hydra -f -n '__fish_seen_subcommand_from exec' -l unattended
complete -c hydra -f -n '__fish_seen_subcommand_from exec' -l retain-raw

# Complete commands
complete -c hydra -f -n '__fish_use_subcommand' -a 'remote' -d 'Manage OpenSSH aliases'
complete -c hydra -f -n '__fish_use_subcommand' -a 'fleet' -d 'Inspect trusted remote installations'
complete -c hydra -f -n '__fish_seen_subcommand_from remote; and not __fish_seen_subcommand_from add remove list setup trust-key preflight provision agents install-agent sign-in project' -a 'add remove list setup trust-key preflight provision agents install-agent sign-in project'
complete -c hydra -f -n '__fish_seen_subcommand_from remote; and __fish_seen_subcommand_from setup' -a 'status list remove'
complete -c hydra -n '__fish_seen_subcommand_from remote; and __fish_seen_subcommand_from setup' -l ssh-config -r -d 'Trusted OpenSSH config'
complete -c hydra -n '__fish_seen_subcommand_from remote; and __fish_seen_subcommand_from setup provision' -l binary -r -d 'Fleet helper for the remote platform'
complete -c hydra -f -n '__fish_seen_subcommand_from remote; and __fish_seen_subcommand_from trust-key' -l fingerprint -r -d 'Approve exactly this SHA256 host key'
complete -c hydra -f -n '__fish_seen_subcommand_from remote; and __fish_seen_subcommand_from setup provision install-agent project' -l approve -r -d 'Exact plan_sha256'
complete -c hydra -f -n '__fish_seen_subcommand_from remote; and __fish_seen_subcommand_from agents' -l record -r -d 'EXECUTABLE=/absolute/path'
complete -c hydra -f -n '__fish_seen_subcommand_from remote; and __fish_seen_subcommand_from install-agent sign-in' -l agent -r -a 'claude codex opencode cursor agy pi' -d 'Agent'
complete -c hydra -n '__fish_seen_subcommand_from remote; and __fish_seen_subcommand_from setup' -l project -r -d 'Local repository to put on the host'
complete -c hydra -n '__fish_seen_subcommand_from remote; and __fish_seen_subcommand_from project' -l from -r -d 'Local repository'
complete -c hydra -f -n '__fish_seen_subcommand_from remote; and __fish_seen_subcommand_from project' -l to -r -d 'Absolute path on the host'
complete -c hydra -f -n '__fish_seen_subcommand_from remote; and __fish_seen_subcommand_from project' -l skip -d 'Leave the host without the waiting project'
complete -c hydra -f -n '__fish_seen_subcommand_from remote; and __fish_seen_subcommand_from setup trust-key preflight provision agents install-agent sign-in project' -l timeout -r -d 'SSH connect timeout, 1-300 seconds'
complete -c hydra -f -n '__fish_seen_subcommand_from remote; and __fish_seen_subcommand_from setup trust-key preflight provision agents install-agent sign-in project' -l json -d 'Versioned JSON output'
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and not __fish_seen_subcommand_from task auth enroll revoke placement' -a 'handshake discover qualify enroll revoke list overview doctor admission bootstrap package task auth placement init spawn signal cancel send tail reply workflow attach export import reconcile watch tui'
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from task' -a 'prepare inspect announce submit start resume requests decide status observe cancel withdraw logs result inspect-result collect collected help'
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from task; and __fish_seen_subcommand_from submit' -l placement -xa 'auto'
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from task; and __fish_seen_subcommand_from submit' -l separate-from -r
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from placement' -a 'explain replay withdraw drain undrain policy help'
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from placement; and __fish_seen_subcommand_from withdraw' -l timeout -r
complete -c hydra -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from task' -l source -r
complete -c hydra -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from task' -l spec -r
complete -c hydra -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from task' -l input -r
complete -c hydra -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from task' -l output -r
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from task' -l key -r
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from task' -l id -r
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from task' -l trust-spec -r
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from decide' -l request -r
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from decide' -l decision -xa 'approve reject'
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from decide' -l by -r
complete -c hydra -f -n '__fish_seen_subcommand_from fleet' -l json
complete -c hydra -f -n '__fish_seen_subcommand_from fleet' -l jobs -r
complete -c hydra -f -n '__fish_seen_subcommand_from fleet' -l timeout -r
complete -c hydra -f -n '__fish_use_subcommand' -a 'spawn' -d 'Create a new worktree and tmux session'
complete -c hydra -f -n '__fish_use_subcommand' -a 'init' -d 'Initialize project identity, trust, profile, and worktree root'
complete -c hydra -f -n '__fish_use_subcommand' -a 'agent' -d 'Manage agent profiles'
complete -c hydra -f -n '__fish_use_subcommand' -a 'capabilities' -d 'Print machine-readable capabilities'
complete -c hydra -f -n '__fish_use_subcommand' -a 'workflow' -d 'Run or inspect a finite trusted workflow DAG'
complete -c hydra -f -n '__fish_use_subcommand' -a 'path' -d 'Print a stored worktree path'
complete -c hydra -f -n '__fish_use_subcommand' -a 'lifecycle' -d 'Show declared, observed, and live head state'
complete -c hydra -f -n '__fish_use_subcommand' -a 'outcome' -d 'Declare an instance-scoped outcome'
complete -c hydra -f -n '__fish_use_subcommand' -a 'wait' -d 'Wait for durable lifecycle evidence'
complete -c hydra -f -n '__fish_use_subcommand' -a 'adapter' -d 'Ingest provider-neutral lifecycle events'
complete -c hydra -f -n '__fish_use_subcommand' -a 'resume' -d 'Resume a head as a new instance'
complete -c hydra -f -n '__fish_use_subcommand' -a 'notify' -d 'Configure lifecycle notifications'
complete -c hydra -f -n '__fish_use_subcommand' -a 'exec' -d 'Run a bounded command across selected worktrees'
complete -c hydra -f -n '__fish_use_subcommand' -a 'diff' -d 'Show changes from the recorded base reference'
complete -c hydra -f -n '__fish_use_subcommand' -a 'review' -d 'Summarize Git review evidence'
complete -c hydra -f -n '__fish_use_subcommand' -a 'provenance' -d 'Show recorded head provenance'
complete -c hydra -f -n '__fish_use_subcommand' -a 'claim' -d 'Manage expiring path intent claims'
complete -c hydra -f -n '__fish_use_subcommand' -a 'scope' -d 'Set or check per-head read/write scopes'
complete -c hydra -f -n '__fish_use_subcommand' -a 'collision' -d 'Classify possible cross-head conflicts'
complete -c hydra -f -n '__fish_use_subcommand' -a 'resource' -d 'Manage per-head resources'
complete -c hydra -f -n '__fish_use_subcommand' -a 'gate' -d 'Capture and approve verification evidence'
complete -c hydra -f -n '__fish_use_subcommand' -a 'context' -d 'Create a typed context pack'
complete -c hydra -f -n '__fish_use_subcommand' -a 'sync' -d 'Safely merge a named ref into a head'
complete -c hydra -f -n '__fish_use_subcommand' -a 'land' -d 'Safely merge an approved head into the current branch'
complete -c hydra -f -n '__fish_use_subcommand' -a 'integrate' -d 'Verify and promote ordered candidates in an isolated worktree'
complete -c hydra -f -n '__fish_use_subcommand' -a 'du' -d 'Report per-head disk usage'
complete -c hydra -f -n '__fish_use_subcommand' -a 'gc' -d 'Apply a named cleanup policy'
complete -c hydra -f -n '__fish_use_subcommand' -a 'worktree' -d 'Run worktree doctor actions'
complete -c hydra -f -n '__fish_use_subcommand' -a 'snapshot' -d 'Emit canonical state JSON'
complete -c hydra -f -n '__fish_use_subcommand' -a 'list' -d 'List all active Hydra heads'
complete -c hydra -f -n '__fish_use_subcommand' -a 'switch' -d 'Switch to a different head'
complete -c hydra -f -n '__fish_use_subcommand' -a 'kill' -d 'Remove a worktree and its tmux session'
complete -c hydra -f -n '__fish_use_subcommand' -a 'regenerate' -d 'Restore tmux sessions for existing worktrees'
complete -c hydra -f -n '__fish_use_subcommand' -a 'state' -d 'Verify, back up, or roll back durable state'
complete -c hydra -f -n '__fish_use_subcommand' -a 'events' -d 'Verify, tail, filter, retain, or repair head events'
complete -c hydra -f -n '__fish_use_subcommand' -a 'status' -d 'Show health status of all heads'
complete -c hydra -f -n '__fish_use_subcommand' -a 'doctor' -d 'Check system performance'
complete -c hydra -f -n '__fish_use_subcommand' -a 'dashboard' -d 'View all sessions in a single dashboard'
complete -c hydra -f -n '__fish_use_subcommand' -a 'dashboard-exit' -d 'Exit the dashboard session'
complete -c hydra -f -n '__fish_use_subcommand' -a 'cycle-layout' -d 'Cycle through tmux pane layouts'
complete -c hydra -f -n '__fish_use_subcommand' -a 'tui' -d 'Interactive terminal UI for session management'
complete -c hydra -f -n '__fish_seen_subcommand_from tui' -l capabilities -d 'Show TUI capability diagnostics'
complete -c hydra -f -n '__fish_use_subcommand' -a 'cleanup' -d 'Remove orphaned worktrees and mappings'
complete -c hydra -f -n '__fish_use_subcommand' -a 'pr' -d 'Create or show GitHub PR for a session'
complete -c hydra -f -n '__fish_use_subcommand' -a 'template' -d 'Manage session templates'
complete -c hydra -f -n '__fish_use_subcommand' -a 'completion' -d 'Generate shell completion scripts'
complete -c hydra -f -n '__fish_use_subcommand' -a 'version' -d 'Show version information'
complete -c hydra -f -n '__fish_use_subcommand' -a 'help' -d 'Show help message'
complete -c hydra -f -n '__fish_use_subcommand' -a 'group' -d 'Show or set session groups'
complete -c hydra -f -n '__fish_use_subcommand' -a 'send' -d 'Queue a message to a session inbox'
complete -c hydra -f -n '__fish_use_subcommand' -a 'reply' -d 'Show or answer what a waiting agent asks'
complete -c hydra -f -n '__fish_use_subcommand' -a 'recv' -d 'Read messages for the current session'
complete -c hydra -f -n '__fish_use_subcommand' -a 'tail' -d 'View output from a session'
complete -c hydra -f -n '__fish_use_subcommand' -a 'broadcast' -d 'Send a command to sessions'
complete -c hydra -f -n '__fish_use_subcommand' -a 'wait-idle' -d 'Wait for sessions to become idle'
complete -c hydra -f -n '__fish_use_subcommand' -a 'plan' -d 'Review, approve and follow a plan an agent proposed'
complete -c hydra -f -n '__fish_use_subcommand' -a 'epic' -d 'Work towards a bigger goal with several plans'
complete -c hydra -f -n '__fish_use_subcommand' -a 'goal' -d 'Keep something true, and start an agent when it fails'
complete -c hydra -f -n '__fish_seen_subcommand_from goal; and not __fish_seen_subcommand_from add list status check remove' -a 'add list status check remove'
complete -c hydra -f -n '__fish_seen_subcommand_from goal; and __fish_seen_subcommand_from add' -l every -r -d 'How often it is measured: Nm, Nh or Nd'
complete -c hydra -f -n '__fish_seen_subcommand_from goal; and __fish_seen_subcommand_from add' -l install -d 'Install the host timer too'
complete -c hydra -f -n '__fish_seen_subcommand_from goal; and __fish_seen_subcommand_from add' -l profile -r -d 'Agent that starts when it fails'
complete -c hydra -f -n '__fish_seen_subcommand_from goal; and __fish_seen_subcommand_from status list' -l json -d 'Output versioned JSON'
complete -c hydra -f -n '__fish_use_subcommand' -a 'pool' -d 'File-backed task pools with sealed bounded expansions'
complete -c hydra -f -n '__fish_use_subcommand' -a 'schedule' -d 'Host-timer schedules that submit work with a dedup token'
complete -c hydra -f -n '__fish_use_subcommand' -a 'wake' -d 'Start agents on outside events, or now and then'

# Complete flags
complete -c hydra -f -n '__fish_use_subcommand' -s h -l help -d 'Show help message'
complete -c hydra -f -n '__fish_use_subcommand' -s v -l version -d 'Show version information'

# Complete spawn command
complete -c hydra -f -n '__fish_seen_subcommand_from spawn' -s l -l layout -d 'Layout to use' -a 'default dev full'
complete -c hydra -f -n '__fish_seen_subcommand_from spawn' -s n -l count -d 'Number of sessions to spawn' -a '1 2 3 4 5 6 7 8 9 10'
complete -c hydra -f -n '__fish_seen_subcommand_from spawn' -l ai -d 'AI tool to use' -a 'claude aider codex cursor agy opencode copilot gemini'
complete -c hydra -f -n '__fish_seen_subcommand_from spawn' -l profile -d 'Agent profile' -a 'none claude codex cursor agy opencode copilot aider gemini'
complete -c hydra -f -n '__fish_seen_subcommand_from spawn' -l no-agent -d 'Create a plain shell head'
complete -c hydra -f -n '__fish_seen_subcommand_from spawn' -l attach -d 'Attach to the new session instead of staying here'
complete -c hydra -f -n '__fish_seen_subcommand_from spawn' -l resume -d 'Resume a stopped head of the same branch'
complete -c hydra -f -n '__fish_seen_subcommand_from spawn' -l dry-run -d 'Print plan without mutation'
complete -c hydra -f -n '__fish_seen_subcommand_from spawn' -l prompt -d 'Task text'
complete -c hydra -f -n '__fish_seen_subcommand_from spawn' -l prompt-file -d 'Read task from file'
complete -c hydra -f -n '__fish_seen_subcommand_from spawn' -l issue-body -d 'Use issue body as task'
complete -c hydra -f -n '__fish_seen_subcommand_from spawn' -l completion-policy -d 'Completion evidence policy' -a 'declared-done observed-exit-zero either'
complete -c hydra -f -n '__fish_seen_subcommand_from spawn' -l scope-read -d 'Record a read-only path pattern'
complete -c hydra -f -n '__fish_seen_subcommand_from spawn' -l scope-write -d 'Record a writable path pattern'
complete -c hydra -f -n '__fish_seen_subcommand_from spawn' -l agents -d 'Mixed agents specification (e.g., claude:2,aider:1)'
complete -c hydra -f -n '__fish_seen_subcommand_from spawn' -s i -l issue -d 'Create from GitHub issue number'
complete -c hydra -f -n '__fish_seen_subcommand_from spawn' -l pr -d 'Create from GitHub PR number'
complete -c hydra -f -n '__fish_seen_subcommand_from spawn' -l pr-new -d 'Create new draft PR after spawn'
complete -c hydra -f -n '__fish_seen_subcommand_from spawn' -l after -d 'Wait for dependencies (comma-separated branches)'
complete -c hydra -f -n '__fish_seen_subcommand_from spawn' -s t -l template -d 'Apply session template'
complete -c hydra -f -n '__fish_seen_subcommand_from spawn; and not __fish_seen_subcommand_from -l --layout -n --count --ai --agents -i --issue --pr --pr-new --after -t --template' -a '(git branch 2>/dev/null | sed "s/^[ *]*//" | grep -v "^(")'

# Complete headless spawn option
complete -c hydra -n '__fish_seen_subcommand_from spawn' -l headless -d 'Create a terminal-free execution head'

# Complete list command
complete -c hydra -f -n '__fish_seen_subcommand_from list' -l json -d 'Output in JSON format'
complete -c hydra -f -n '__fish_seen_subcommand_from list' -l verbose -d 'Show the detailed session fields'
complete -c hydra -f -n '__fish_seen_subcommand_from list' -l deps -d 'Show dependency tree'
complete -c hydra -f -n '__fish_seen_subcommand_from list' -l git -d 'Show Git evidence from the recorded base'
complete -c hydra -f -n '__fish_seen_subcommand_from list' -l no-pr-status -d 'Skip fetching PR status'
complete -c hydra -f -n '__fish_seen_subcommand_from list' -l refresh-pr-status -d 'Force refresh PR status cache'

# Complete exec and Git evidence commands
complete -c hydra -f -n '__fish_seen_subcommand_from exec' -l branch -d 'Select a head'
complete -c hydra -f -n '__fish_seen_subcommand_from exec' -l group -d 'Select a group'
complete -c hydra -f -n '__fish_seen_subcommand_from exec' -l all -d 'Select all heads'
complete -c hydra -f -n '__fish_seen_subcommand_from exec' -l jobs -d 'Maximum parallel commands' -a '1 2 4 8 16'
complete -c hydra -f -n '__fish_seen_subcommand_from exec' -l exit-code -d 'Return command status for one head'
complete -c hydra -f -n '__fish_seen_subcommand_from exec' -l timeout -d 'Per-command timeout in seconds'
complete -c hydra -f -n '__fish_seen_subcommand_from exec' -l json -d 'Output versioned JSON'
complete -c hydra -f -n '__fish_seen_subcommand_from exec' -l shell -d 'Execute an explicitly trusted shell string'
complete -c hydra -f -n '__fish_seen_subcommand_from exec' -l allow-shell -d 'Acknowledge shell-string execution'
complete -c hydra -f -n '__fish_seen_subcommand_from diff' -l stat -d 'Show diff statistics'
complete -c hydra -f -n '__fish_seen_subcommand_from diff' -l name-only -d 'Show changed paths'
complete -c hydra -f -n '__fish_seen_subcommand_from diff review provenance' -l json -d 'Output versioned JSON'

# Complete template command
complete -c hydra -f -n '__fish_seen_subcommand_from template' -a 'list create show edit delete'
complete -c hydra -f -n '__fish_seen_subcommand_from agent' -a 'list show default doctor init locate contract probe import'
complete -c hydra -f -n '__fish_seen_subcommand_from agent; and __fish_seen_subcommand_from default' -l steps -d 'The agent steps of plans'
complete -c hydra -f -n '__fish_seen_subcommand_from agent; and __fish_seen_subcommand_from default' -l project -d 'Only this project'
complete -c hydra -f -n '__fish_seen_subcommand_from agent; and __fish_seen_subcommand_from locate' -l json -d 'Versioned agent-inventory JSON'
complete -c hydra -f -n '__fish_seen_subcommand_from agent; and __fish_seen_subcommand_from locate' -l record -r -d 'Record EXECUTABLE at an absolute path'
complete -c hydra -f -n '__fish_seen_subcommand_from agent; and __fish_seen_subcommand_from locate' -l forget -r -a 'claude codex cursor-agent agy opencode pi copilot aider gemini' -d 'Forget a recorded location'
complete -c hydra -f -n '__fish_seen_subcommand_from state' -a 'verify backup rollback'
complete -c hydra -f -n '__fish_seen_subcommand_from events' -a 'verify tail filter retain repair'
complete -c hydra -f -n '__fish_seen_subcommand_from adapter' -a 'ingest activity watch'
complete -c hydra -f -n '__fish_seen_subcommand_from notify' -a 'enable disable list test'
complete -c hydra -f -n '__fish_seen_subcommand_from claim' -a 'add list remove'
complete -c hydra -f -n '__fish_seen_subcommand_from scope' -a 'set show check'
complete -c hydra -f -n '__fish_seen_subcommand_from resource' -a 'allocate status env release'
complete -c hydra -f -n '__fish_seen_subcommand_from gate' -a 'run approve status'
complete -c hydra -f -n '__fish_seen_subcommand_from context' -a 'create'
complete -c hydra -f -n '__fish_seen_subcommand_from workflow; and not __fish_seen_subcommand_from plan' -a 'list show validate dry-run run status cancel resume replay requests decide statistics-data statistics-json statistics-compare plan'
complete -c hydra -f -n '__fish_seen_subcommand_from integrate' -a 'train status report cancel resume approve promote cleanup'
complete -c hydra -f -n '__fish_seen_subcommand_from worktree' -a 'doctor'
complete -c hydra -f -n '__fish_seen_subcommand_from snapshot' -l native -d 'Say on stderr why the native helper was not used'
complete -c hydra -f -n '__fish_seen_subcommand_from snapshot' -l shell -d 'Use the shell implementation, never the native helper'
complete -c hydra -f -n '__fish_seen_subcommand_from doctor; and not __fish_seen_subcommand_from worktree fleet agent' -l fix -d 'Auto-fix detected issues'
complete -c hydra -f -n '__fish_seen_subcommand_from doctor; and not __fish_seen_subcommand_from worktree fleet agent' -l fix-permissions -d 'Remove group/other write from your own Hydra state'
complete -c hydra -f -n '__fish_seen_subcommand_from claim' -l path -d 'Path pattern'
complete -c hydra -f -n '__fish_seen_subcommand_from claim' -l access -d 'Access mode' -a 'read write'
complete -c hydra -f -n '__fish_seen_subcommand_from claim' -l reason -d 'Claim reason'
complete -c hydra -f -n '__fish_seen_subcommand_from claim' -l expires-at -d 'Expiry epoch'
complete -c hydra -f -n '__fish_seen_subcommand_from scope' -l read -d 'Read-only path pattern'
complete -c hydra -f -n '__fish_seen_subcommand_from scope' -l write -d 'Writable path pattern'
complete -c hydra -f -n '__fish_seen_subcommand_from resource' -l port -d 'Port allocation NAME=START-END'
complete -c hydra -f -n '__fish_seen_subcommand_from resource' -l compose-project -d 'Compose project name'
complete -c hydra -f -n '__fish_seen_subcommand_from resource' -l database -d 'Database name'
complete -c hydra -f -n '__fish_seen_subcommand_from gate' -l name -d 'Gate name'
complete -c hydra -f -n '__fish_seen_subcommand_from gate' -l by -d 'Approval actor'
complete -c hydra -f -n '__fish_seen_subcommand_from gate' -l reason -d 'Approval reason'
complete -c hydra -f -n '__fish_seen_subcommand_from context' -l diff -d 'Include selected diff'
complete -c hydra -f -n '__fish_seen_subcommand_from context' -l file -d 'Add a manifest file'
complete -c hydra -f -n '__fish_seen_subcommand_from context' -l note -d 'Add a note'
complete -c hydra -f -n '__fish_seen_subcommand_from context' -l history -d 'Include bounded history'
complete -c hydra -f -n '__fish_seen_subcommand_from context' -l artifact -d 'Add an artifact reference'
complete -c hydra -f -n '__fish_seen_subcommand_from sync' -l from -d 'Source ref'
complete -c hydra -f -n '__fish_seen_subcommand_from sync land' -l gate -d 'Approved gate'
complete -c hydra -f -n '__fish_seen_subcommand_from sync land' -l dry-run -d 'Simulate without mutation'
complete -c hydra -f -n '__fish_seen_subcommand_from land' -l into -d 'Current target branch'
complete -c hydra -f -n '__fish_seen_subcommand_from land' -l keep-head -d 'Keep source head after landing'
complete -c hydra -f -n '__fish_seen_subcommand_from workflow; and __fish_seen_subcommand_from plan' -a 'schema propose proposal validate compile show obligations checks explain compare evaluate observed decision expand run result'
complete -c hydra -f -n '__fish_seen_subcommand_from workflow; and __fish_seen_subcommand_from plan' -l accept -r -d 'Accept exact compiled digest'
complete -c hydra -f -n '__fish_seen_subcommand_from workflow; and __fish_seen_subcommand_from plan' -l branch -r -d 'Head that owns the proposal'
complete -c hydra -f -n '__fish_seen_subcommand_from workflow; and __fish_seen_subcommand_from plan' -l local-policy -d 'Write the local policy preset'
complete -c hydra -f -n '__fish_seen_subcommand_from workflow; and __fish_seen_subcommand_from plan' -l return -r -d 'Return the proposal with requested changes'
complete -c hydra -f -n '__fish_seen_subcommand_from workflow; and __fish_seen_subcommand_from plan' -l asset -r -d 'Publish a proposal asset NAME=FILE'
complete -c hydra -f -n '__fish_seen_subcommand_from workflow; and __fish_seen_subcommand_from plan' -l head -r -d 'Head whose plan this is'
complete -c hydra -f -n '__fish_seen_subcommand_from workflow; and __fish_seen_subcommand_from plan' -l assets-dir -r -d 'Directory holding the plan assets'
complete -c hydra -f -n '__fish_seen_subcommand_from workflow; and __fish_seen_subcommand_from plan' -l run -r -d 'Base run to expand'
complete -c hydra -f -n '__fish_seen_subcommand_from workflow; and __fish_seen_subcommand_from plan' -l proposal -r -d 'Expansion proposal file'
complete -c hydra -f -n '__fish_seen_subcommand_from workflow' -l json -d 'Output versioned status JSON'
complete -c hydra -f -n '__fish_seen_subcommand_from epic; and not __fish_seen_subcommand_from new list show approve status pause continue retry replan done measure notes decide steer land remove schema propose' -a 'new list show approve status pause continue retry replan done measure notes decide steer land remove schema propose'
complete -c hydra -f -n '__fish_seen_subcommand_from epic; and __fish_seen_subcommand_from new' -l profile -r -d 'Agent that divides the goal'
complete -c hydra -f -n '__fish_seen_subcommand_from epic; and __fish_seen_subcommand_from new propose' -l branch -r -d 'Head that proposes'
complete -c hydra -f -n '__fish_seen_subcommand_from epic; and __fish_seen_subcommand_from approve' -l accept -r -d 'Digest to approve'
complete -c hydra -f -n '__fish_seen_subcommand_from epic; and __fish_seen_subcommand_from approve' -l parallel -r -d 'Parts at a time'
complete -c hydra -f -n '__fish_seen_subcommand_from epic; and __fish_seen_subcommand_from retry replan done' -l epic -r -d 'Epic of the part'
complete -c hydra -f -n '__fish_seen_subcommand_from epic; and __fish_seen_subcommand_from land' -l so-far -d 'Land the parts that are done'
complete -c hydra -f -n '__fish_seen_subcommand_from epic; and __fish_seen_subcommand_from land' -l keep-head -d 'Keep the epic head'
complete -c hydra -f -n '__fish_seen_subcommand_from epic; and __fish_seen_subcommand_from status' -l json -d 'Versioned JSON'
complete -c hydra -f -n '__fish_seen_subcommand_from plan; and not __fish_seen_subcommand_from workflow; and not __fish_seen_subcommand_from show approve status decide review hosts policy schema propose' -a 'show approve status decide review hosts policy schema propose'
complete -c hydra -f -n '__fish_seen_subcommand_from plan; and not __fish_seen_subcommand_from workflow; and __fish_seen_subcommand_from show' -l technical -d 'Technical view'
complete -c hydra -f -n '__fish_seen_subcommand_from plan; and not __fish_seen_subcommand_from workflow; and __fish_seen_subcommand_from approve' -l accept -r -d 'Digest to approve'
complete -c hydra -f -n '__fish_seen_subcommand_from plan; and not __fish_seen_subcommand_from workflow; and __fish_seen_subcommand_from approve' -l allow-agent-environment -d 'Approve from an agent session'
complete -c hydra -f -n '__fish_seen_subcommand_from plan; and not __fish_seen_subcommand_from workflow; and __fish_seen_subcommand_from decide' -a 'approve reject' -d 'Answer'
complete -c hydra -f -n '__fish_seen_subcommand_from plan; and not __fish_seen_subcommand_from workflow; and __fish_seen_subcommand_from decide' -l step -r -d 'Step whose question to answer'
complete -c hydra -f -n '__fish_seen_subcommand_from plan; and not __fish_seen_subcommand_from workflow; and __fish_seen_subcommand_from policy' -l allow-tool -r -d 'Allow a tool'
complete -c hydra -f -n '__fish_seen_subcommand_from plan; and not __fish_seen_subcommand_from workflow; and __fish_seen_subcommand_from policy' -l remove-tool -r -d 'Remove a tool'
complete -c hydra -f -n '__fish_seen_subcommand_from plan; and not __fish_seen_subcommand_from workflow; and __fish_seen_subcommand_from policy' -l review -r -d 'Profile that reviews every plan, or off'
complete -c hydra -f -n '__fish_seen_subcommand_from plan; and not __fish_seen_subcommand_from workflow; and __fish_seen_subcommand_from policy' -l rounds -r -d 'How often rejected work goes back to its author'
complete -c hydra -f -n '__fish_seen_subcommand_from plan; and not __fish_seen_subcommand_from workflow; and __fish_seen_subcommand_from policy' -l protect -r -d 'Ask before a change to a path lands'
complete -c hydra -f -n '__fish_seen_subcommand_from plan; and not __fish_seen_subcommand_from workflow; and __fish_seen_subcommand_from policy' -l unprotect -r -d 'Stop asking about a path'
complete -c hydra -f -n '__fish_seen_subcommand_from plan; and not __fish_seen_subcommand_from workflow; and __fish_seen_subcommand_from policy' -l push -r -d 'Branches that plans may push to, or off'
complete -c hydra -f -n '__fish_seen_subcommand_from plan; and not __fish_seen_subcommand_from workflow; and __fish_seen_subcommand_from policy' -l steps -r -d 'Steps at a time'
complete -c hydra -f -n '__fish_seen_subcommand_from plan; and not __fish_seen_subcommand_from workflow; and __fish_seen_subcommand_from policy' -l minutes -r -d 'Minutes per plan'
complete -c hydra -f -n '__fish_seen_subcommand_from plan; and not __fish_seen_subcommand_from workflow; and __fish_seen_subcommand_from policy' -l heads -r -d 'Heads per plan'
complete -c hydra -f -n '__fish_seen_subcommand_from plan; and not __fish_seen_subcommand_from workflow; and __fish_seen_subcommand_from policy' -l reset -d 'Restore the default policy'
complete -c hydra -f -n '__fish_seen_subcommand_from plan; and not __fish_seen_subcommand_from workflow; and __fish_seen_subcommand_from propose' -l branch -r -d 'Head that proposes'
complete -c hydra -f -n '__fish_seen_subcommand_from plan; and not __fish_seen_subcommand_from workflow; and __fish_seen_subcommand_from propose' -l asset -r -d 'NAME=FILE'
complete -c hydra -f -n '__fish_seen_subcommand_from plan; and not __fish_seen_subcommand_from workflow; and __fish_seen_subcommand_from show review hosts policy' -l json -d 'Output versioned JSON'
complete -c hydra -f -n '__fish_seen_subcommand_from pool; and not __fish_seen_subcommand_from create add seal claim complete cancel status list run' -a 'create add seal claim complete cancel status list run'
complete -c hydra -f -n '__fish_seen_subcommand_from pool; and __fish_seen_subcommand_from create' -l max-tasks -r -d 'Sealed task bound'
complete -c hydra -f -n '__fish_seen_subcommand_from pool; and __fish_seen_subcommand_from create' -l max-outstanding -r -d 'Claimed tasks at once'
complete -c hydra -f -n '__fish_seen_subcommand_from pool; and __fish_seen_subcommand_from create' -l max-expansions -r -d 'Sealed expansion bound'
complete -c hydra -f -n '__fish_seen_subcommand_from pool; and __fish_seen_subcommand_from create' -l max-artifact-bytes -r -d 'Task definition byte bound'
complete -c hydra -f -n '__fish_seen_subcommand_from pool; and __fish_seen_subcommand_from create' -l max-repair-rounds -r -d 'Operator retry bound'
complete -c hydra -f -n '__fish_seen_subcommand_from pool; and __fish_seen_subcommand_from create claim run' -l lease -r -d 'Claim lease seconds'
complete -c hydra -f -n '__fish_seen_subcommand_from pool; and __fish_seen_subcommand_from create add' -l retry -r -d 'Retries for idempotent tasks'
complete -c hydra -f -n '__fish_seen_subcommand_from pool; and __fish_seen_subcommand_from add' -l workflow -r -d 'Workflow ID or path'
complete -c hydra -f -n '__fish_seen_subcommand_from pool; and __fish_seen_subcommand_from add' -l exec -r -d 'Head that runs the argv'
complete -c hydra -f -n '__fish_seen_subcommand_from pool; and __fish_seen_subcommand_from add' -l id -r -d 'Task ID'
complete -c hydra -f -n '__fish_seen_subcommand_from pool; and __fish_seen_subcommand_from add' -l idempotent -d 'Task may retry'
complete -c hydra -f -n '__fish_seen_subcommand_from pool; and __fish_seen_subcommand_from add' -l seal -d 'Seal the expansion after adding'
complete -c hydra -f -n '__fish_seen_subcommand_from pool; and __fish_seen_subcommand_from claim run' -l worker -r -d 'Worker label'
complete -c hydra -f -n '__fish_seen_subcommand_from pool; and __fish_seen_subcommand_from claim' -l owner-pid -r -d 'Worker process ID'
complete -c hydra -f -n '__fish_seen_subcommand_from pool; and __fish_seen_subcommand_from complete' -l token -r -d 'Claim token'
complete -c hydra -f -n '__fish_seen_subcommand_from pool; and __fish_seen_subcommand_from complete' -l by -r -d 'Operator label'
complete -c hydra -f -n '__fish_seen_subcommand_from pool; and __fish_seen_subcommand_from complete' -l outcome -r -d 'Reported outcome' -a 'succeeded failed retry'
complete -c hydra -f -n '__fish_seen_subcommand_from pool; and __fish_seen_subcommand_from complete' -l run -r -d 'Workflow run ID'
complete -c hydra -f -n '__fish_seen_subcommand_from pool; and __fish_seen_subcommand_from run' -l max -r -d 'Tasks to execute'
complete -c hydra -f -n '__fish_seen_subcommand_from pool' -l json -d 'Output versioned JSON'
complete -c hydra -f -n '__fish_seen_subcommand_from schedule; and not __fish_seen_subcommand_from add install uninstall list remove run-now status' -a 'add install uninstall list remove run-now status'
complete -c hydra -f -n '__fish_seen_subcommand_from schedule; and __fish_seen_subcommand_from add' -l every -r -d 'Cadence: Nm, Nh or Nd'
complete -c hydra -f -n '__fish_seen_subcommand_from schedule; and __fish_seen_subcommand_from add' -l workflow -r -d 'Workflow ID or path'
complete -c hydra -f -n '__fish_seen_subcommand_from schedule; and __fish_seen_subcommand_from add' -l pool -r -d 'Pool to add to or run'
complete -c hydra -f -n '__fish_seen_subcommand_from schedule; and __fish_seen_subcommand_from add' -l wake -r -d 'Wake to run'
complete -c hydra -f -n '__fish_seen_subcommand_from schedule; and __fish_seen_subcommand_from add' -l missed -r -d 'Missed-run policy' -a 'skip catch-up'
complete -c hydra -f -n '__fish_seen_subcommand_from schedule; and __fish_seen_subcommand_from add' -l catch-up-limit -r -d 'Missed slots to catch up'
complete -c hydra -f -n '__fish_seen_subcommand_from schedule; and __fish_seen_subcommand_from add' -l reboot-recovery -d 'Opt into reboot entries'
complete -c hydra -f -n '__fish_seen_subcommand_from schedule; and __fish_seen_subcommand_from add' -l install -d 'Install the host timer too'
complete -c hydra -f -n '__fish_seen_subcommand_from schedule; and __fish_seen_subcommand_from add install status' -l format -r -d 'Timer entry format' -a 'crontab systemd launchd all'
complete -c hydra -f -n '__fish_seen_subcommand_from schedule; and __fish_seen_subcommand_from run-now' -l token -r -d 'Explicit dedup token'
complete -c hydra -f -n '__fish_seen_subcommand_from schedule' -l json -d 'Output versioned JSON'
complete -c hydra -f -n '__fish_seen_subcommand_from wake; and not __fish_seen_subcommand_from add send run list status retry dismiss remove' -a 'add send run list status retry dismiss remove'
complete -c hydra -f -n '__fish_seen_subcommand_from wake; and __fish_seen_subcommand_from add' -l do -r -d 'What the agent has to do'
complete -c hydra -f -n '__fish_seen_subcommand_from wake; and __fish_seen_subcommand_from add' -l github -r -d 'Pull requests and issues' -a 'pull-requests issues all'
complete -c hydra -f -n '__fish_seen_subcommand_from wake; and __fish_seen_subcommand_from add' -l check -r -d 'Command that prints events'
complete -c hydra -f -n '__fish_seen_subcommand_from wake; and __fish_seen_subcommand_from add' -l every -r -d 'Cadence: Nm, Nh or Nd'
complete -c hydra -f -n '__fish_seen_subcommand_from wake; and __fish_seen_subcommand_from add' -l install -d 'Install the host timer too'
complete -c hydra -f -n '__fish_seen_subcommand_from wake; and __fish_seen_subcommand_from add' -l profile -r -d 'Agent profile'
complete -c hydra -f -n '__fish_seen_subcommand_from wake; and __fish_seen_subcommand_from add' -l per-day -r -d 'Agents started in a day'
complete -c hydra -f -n '__fish_seen_subcommand_from wake; and __fish_seen_subcommand_from add' -l at-once -r -d 'Agents open at once'
complete -c hydra -f -n '__fish_seen_subcommand_from wake; and __fish_seen_subcommand_from add' -l from -r -d 'Whose pull requests and issues count' -a 'members everyone'
complete -c hydra -f -n '__fish_seen_subcommand_from wake; and __fish_seen_subcommand_from send' -l id -r -d 'Event ID'
complete -c hydra -f -n '__fish_seen_subcommand_from wake; and __fish_seen_subcommand_from send' -l title -r -d 'Event title'
complete -c hydra -f -n '__fish_seen_subcommand_from wake; and __fish_seen_subcommand_from send' -l url -r -d 'Event address'
complete -c hydra -f -n '__fish_seen_subcommand_from wake; and __fish_seen_subcommand_from send' -l text -r -d 'Event text'
complete -c hydra -f -n '__fish_seen_subcommand_from wake; and __fish_seen_subcommand_from send' -l about -r -d 'What the event is about'
complete -c hydra -f -n '__fish_seen_subcommand_from wake; and __fish_seen_subcommand_from send' -l kind -r -d 'Kind of event'
complete -c hydra -f -n '__fish_seen_subcommand_from wake; and __fish_seen_subcommand_from send' -l author -r -d 'Who wrote it'
complete -c hydra -f -n '__fish_seen_subcommand_from wake' -l json -d 'Output versioned JSON'
complete -c hydra -f -n '__fish_seen_subcommand_from integrate' -l base -d 'Explicit base ref'
complete -c hydra -f -n '__fish_seen_subcommand_from integrate' -l target -d 'Local target ref'
complete -c hydra -f -n '__fish_seen_subcommand_from integrate' -l into -d 'Local target ref'
complete -c hydra -f -n '__fish_seen_subcommand_from integrate' -l dry-run -d 'Preview without mutation'
complete -c hydra -f -n '__fish_seen_subcommand_from integrate' -l execute -d 'Create and verify an isolated integration'
complete -c hydra -f -n '__fish_seen_subcommand_from integrate' -l gate -d 'Verification command'
complete -c hydra -f -n '__fish_seen_subcommand_from integrate' -l by -d 'Approval actor'
complete -c hydra -f -n '__fish_seen_subcommand_from integrate' -l apply -d 'Apply cleanup'
complete -c hydra -f -n '__fish_seen_subcommand_from gc' -l policy -d 'Cleanup policy' -a 'orphaned stopped archives'
complete -c hydra -f -n '__fish_seen_subcommand_from gc' -l apply -d 'Apply selected policy'
complete -c hydra -f -n '__fish_seen_subcommand_from gc worktree' -l dry-run -d 'Report without mutation'
complete -c hydra -f -n '__fish_seen_subcommand_from gc' -l include-dirty -d 'Allow explicit dirty removal'
complete -c hydra -f -n '__fish_seen_subcommand_from gc' -l older-than -d 'Archive age in days'
complete -c hydra -r -n '__fish_seen_subcommand_from gc' -l path -d 'Limit orphaned policy to one worktree'
complete -c hydra -f -n '__fish_seen_subcommand_from worktree' -l reason -d 'Lock reason'
complete -c hydra -f -n '__fish_seen_subcommand_from worktree' -l apply -d 'Apply repair or prune'
complete -c hydra -f -n '__fish_seen_subcommand_from claim scope collision resource gate context du snapshot' -l json -d 'Output versioned JSON'

# Complete dashboard flags
complete -c hydra -f -n '__fish_seen_subcommand_from dashboard' -s p -l panes-per-session -d 'Panes to collect per session' -a '1 2 3 4 5 6 7 8 9 10 all'

# Complete kill command with git branches
complete -c hydra -f -n '__fish_seen_subcommand_from kill' -a '(git branch 2>/dev/null | sed "s/^[ *]*//" | grep -v "^(")'
complete -c hydra -f -n '__fish_seen_subcommand_from kill' -l protect-untracked -d 'Refuse untracked worktree files'
complete -c hydra -f -n '__fish_seen_subcommand_from kill' -l all -d 'Kill all hydra sessions'
complete -c hydra -f -n '__fish_seen_subcommand_from kill' -l dry-run -d 'Preview selected heads without changes'
complete -c hydra -f -n '__fish_seen_subcommand_from kill' -s g -l group -r -d 'Select a group'
complete -c hydra -f -n '__fish_seen_subcommand_from kill' -l force -d 'Skip confirmation prompt'
complete -c hydra -f -n '__fish_seen_subcommand_from kill' -l transcript -d 'Transcript policy' -a 'none redacted full'

# Complete switch command with active Hydra heads
complete -c hydra -f -n '__fish_seen_subcommand_from switch' -a '(hydra list --json 2>/dev/null | tr "{" "\n" | sed -n "s/.*\\\"branch\\\": \\\"\\([^\\\"]*\\)\\\".*/\\1/p")'

# Complete pr command with hydra sessions
complete -c hydra -f -n '__fish_seen_subcommand_from pr' -l status -d 'Show the pull request as last read'
complete -c hydra -f -n '__fish_seen_subcommand_from pr' -l refresh -d 'Read it from GitHub'
complete -c hydra -f -n '__fish_seen_subcommand_from pr' -l all -d 'With --refresh: every head'
complete -c hydra -f -n '__fish_seen_subcommand_from pr' -l feedback -d 'Print what --send would send'
complete -c hydra -f -n '__fish_seen_subcommand_from pr' -l send -d 'Send new feedback to the waiting agent'
complete -c hydra -f -n '__fish_seen_subcommand_from pr' -l seen -d 'Put new feedback away'
complete -c hydra -f -n '__fish_seen_subcommand_from pr' -l unseen -d 'Make feedback new again'
complete -c hydra -f -n '__fish_seen_subcommand_from pr' -l group -r -a 'checks review outside' -d 'Which feedback'
complete -c hydra -f -n '__fish_seen_subcommand_from pr' -a '(hydra list --json 2>/dev/null | tr "{" "\n" | sed -n "s/.*\\\"branch\\\": \\\"\\([^\\\"]*\\)\\\".*/\\1/p")'
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from task; and __fish_seen_subcommand_from logs' -l stream -r
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from task; and __fish_seen_subcommand_from logs' -l offset -r
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from task; and __fish_seen_subcommand_from logs' -l limit -r
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from task; and __fish_seen_subcommand_from logs' -l step -r
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from task; and __fish_seen_subcommand_from logs' -l attempt -r
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from task; and __fish_seen_subcommand_from result cancel' -l timeout -r
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from task' -l into -r
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from task' -l format -r

complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from auth' -a 'status preview copy login help'
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from auth' -l agent -r -a 'codex pi opencode claude agy cursor'
complete -c hydra -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from auth' -l provider -r
complete -c hydra -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from auth' -l source -r
complete -c hydra -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from auth' -l approve -r
complete -c hydra -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from auth' -l executable -r
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from discover qualify' -l ssh -r
complete -c hydra -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from discover qualify' -l inventory -r
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from discover qualify' -l select -r
complete -c hydra -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from discover qualify' -l ssh-config -r
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from qualify' -l require -r
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from discover qualify' -l source -r -d 'Live source: ssh-config[:FILE], ansible-inventory:FILE, dns-sd[:DOMAIN]'
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from discover qualify' -l diff -d 'List added, removed and changed records against the previous snapshot'
complete -c hydra -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from qualify' -l progress -r
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from enroll' -a 'review apply status'
complete -c hydra -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from enroll' -l input -r
complete -c hydra -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from enroll' -l output -r
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from enroll' -l candidate -r
complete -c hydra -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from enroll' -l project -r
complete -c hydra -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from enroll' -l package -r
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from enroll' -l sha256 -r
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from enroll' -l prefix -r
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from enroll' -l alias -r
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from enroll' -l confirm -r
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from revoke' -a 'candidate source transport package project list'
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from revoke' -l reason -r -d 'Retained reason (required)'
complete -c hydra -f -n '__fish_seen_subcommand_from fleet; and __fish_seen_subcommand_from revoke' -l scope -r -a 'candidate source transport package project'

EOF
}
