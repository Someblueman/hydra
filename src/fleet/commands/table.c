#include "fleet/commands/commands.h"

#define AGENTS "claude codex cursor agy opencode pi copilot aider gemini"
#define JSON OPTION("-j --json", "Output in JSON format")
#define DRY_RUN OPTION("--dry-run", "Show what would happen, and change nothing")

static const struct command_option json_only[] = {JSON, OPTIONS_END};

static const struct command_option spawn_options[] = {
    OPTION_TAKES("-l --layout", "layout", "default dev full", "Apply tmux layout"),
    OPTION_TAKES("-n --count", "number", "1 2 3 4 5 6 7 8 9 10", "Spawn multiple sessions (1-10)"),
    OPTION_TAKES("--profile", "name", "none " AGENTS, "Select an agent profile"),
    OPTION_TAKES("--ai", "tool", AGENTS, "Override the AI executable"),
    OPTION("--no-agent", "Create a first-class plain shell head"),
    OPTION("--headless", "Create a terminal-free execution head"),
    OPTION("--dry-run", "Print the resolved plan without mutation"),
    OPTION("--attach", "Attach to the new session (default: stay here)"),
    OPTION("--resume", "Resume a stopped head of the same branch"),
    OPTION_TAKES("--prompt", "text", NULL, "Record and inject task text at launch"),
    OPTION_TAKES("--prompt-file", "path", "@files", "Read task text from a file"),
    OPTION("--issue-body", "Use --issue body as task text"),
    OPTION_TAKES("--completion-policy", "p", "declared-done observed-exit-zero either", "What counts as done: declared-done, observed-exit-zero, or either"),
    OPTION_MANY("--scope-read", "pattern", NULL, "Inject and record a read-only path scope"),
    OPTION_MANY("--scope-write", "pattern", NULL, "Inject and record a writable path scope"),
    OPTION_TAKES("--agents", "spec", "claude:2,aider:1", "Mixed agents (e.g., \"claude:2,aider:1\")"),
    OPTION_TAKES("-g --group", "name", NULL, "Assign to a group for bulk operations"),
    OPTION_TAKES("--after", "heads", "@heads", "Wait for sessions to complete (e.g., \"branch1,branch2\")"),
    OPTION_TAKES("-i --issue", "number", NULL, "Create a head from a GitHub issue"),
    OPTION_TAKES("--pr", "number", NULL, "Create a head from an existing GitHub PR"),
    OPTION("--pr-new", "Create a draft PR after spawning"),
    OPTION_TAKES("-t --template", "name", "@templates", "Apply session template"),
    OPTIONS_END};
static const struct command_option init_options[] = {
    OPTION_TAKES("--profile", "name", AGENTS, "Default agent profile for new heads"),
    OPTION("--no-agent", "Default to plain shell heads"),
    OPTION("--trust", "Approve the exact current .hydra/ content"),
    OPTION_TAKES("--worktree-root", "path", "@directories", "Where this host creates worktrees"),
    OPTION("--write-shared-config", "Preview and write a committed .hydra/config.yml"),
    OPTION("--force", "Replace an existing .hydra/config.yml"),
    JSON, OPTIONS_END};

static const struct command_option agent_default_options[] = {
    OPTION("--steps", "The agent for plan steps"), OPTION("--project", "Only in this project"), OPTIONS_END};
static const struct command_option agent_locate_options[] = {
    JSON, OPTION_TAKES("--record", "executable", NULL, "Record EXECUTABLE at the absolute path that follows"),
    OPTION_TAKES("--forget", "executable", NULL, "Forget a recorded location"), OPTIONS_END};
static const struct command_option agent_init_options[] = {
    OPTION_TAKES("--executable", "path", "@files", "Absolute path of the agent"),
    OPTION_TAKES("--prompt-mode", "mode", "none task-file", "How the task reaches the agent"), OPTIONS_END};
static const struct command_entry agent_commands[] = {
    {.name = "default", .first = AGENTS " off", .options = agent_default_options},
    {.name = "locate", .options = agent_locate_options},
    {.name = "init", .options = agent_init_options},
    {.name = "import", .first = "@files"},
    {.name = "show", .first = AGENTS}, {.name = "contract", .first = AGENTS}, {.name = "probe", .first = AGENTS},
    {.name = NULL}};

static const struct command_option admission_options[] = {
    OPTION("--json", "Versioned status JSON"), OPTION("--summary", "Leave out the single records"),
    OPTION("--confirmed", "Confirm that the execution ended"), OPTIONS_END};

static const struct command_option outcome_options[] = {
    OPTION_TAKES("--actor", "kind", "human agent", "Who declares it"),
    OPTION_TAKES("--summary", "text", NULL, "What to remember about it"), OPTIONS_END};
static const struct command_option wait_options[] = {
    OPTION_TAKES("--for", "condition", "complete outcome= observed= liveness=", "complete, outcome=<outcome>, observed=<status> or liveness=<state>"),
    OPTION_TAKES("--timeout", "seconds", NULL, "How long to wait (default 300)"), JSON, OPTIONS_END};
static const struct command_option resume_options[] = {
    OPTION("--terminal", "Restart only a stopped interactive terminal"), OPTIONS_END};
static const struct command_option notify_enable_options[] = {
    OPTION_TAKES("--sink", "sink", "terminal desktop", "Where it is shown"),
    OPTION_TAKES("--interval", "seconds", NULL, "Shortest time between two of them"), OPTIONS_END};
static const struct command_option notify_phone_options[] = {
    OPTION("--new", "Send alerts to a new address"),
    OPTION("--token-stdin", "Read the server's access token from standard input"),
    OPTION_TAKES("--command", "program", "@files", "Send alerts with a program of yours, given a title and a text"),
    OPTION_TAKES("--turns", "yes|no", "yes no", "Also when an agent finished its turn"),
    OPTION_TAKES("--after", "seconds", NULL, "How long an agent waits first (default 20)"), OPTIONS_END};
static const struct command_option phone_start_options[] = {
    OPTION_TAKES("--port", "number", NULL, "Where it listens on this computer (default 4750)"),
    OPTION_TAKES("--url", "address", "tailscale", "Where your own proxy shows it, instead of Tailscale"), OPTIONS_END};
static const struct command_entry phone_commands[] = {
    {.name = "start", .options = phone_start_options}, {.name = "stop"}, {.name = "pair"}, {.name = "remove"}, {.name = NULL}};
static const struct command_entry notify_commands[] = {
    {.name = "enable", .options = notify_enable_options}, {.name = "phone", .first = "on off", .options = notify_phone_options},
    {.name = "test", .first = "terminal desktop phone"}, {.name = NULL}};

static const struct command_option exec_options[] = {
    OPTION_MANY("--branch", "head", "@heads", "Select one head (repeatable)"),
    OPTION_TAKES("--group", "name", NULL, "Select one group"),
    OPTION("--all", "Select all active project heads"),
    OPTION("--exit-code", "Return command status (one head only)"),
    OPTION_TAKES("--profile", "name", AGENTS, "Run a declared headless agent"),
    OPTION_TAKES("--prompt-file", "file", "@files", "Deliver a bounded task prompt"),
    OPTION_TAKES("--resume-run", "run", NULL, "Resume its exact recorded session"),
    OPTION_TAKES("--result-file", "file", "@files", "Capture a new answer artifact"),
    OPTION_TAKES("--require", "caps", NULL, "Required comma-separated capabilities"),
    OPTION("--unattended", "Let the agent edit and run commands without asking, with its own guard on"),
    OPTION("--retain-raw", "Retain bounded provider stdout/stderr"),
    OPTION_TAKES("--jobs", "1-16", "1 2 4 8 16", "Bounded parallelism (default 4)"),
    OPTION_TAKES("--timeout", "seconds", NULL, "Per-command timeout (default 300)"),
    OPTION("--json", "Versioned results"),
    OPTION_TAKES("--shell", "text", NULL, "Trusted shell-string mode"),
    OPTION("--allow-shell", "Explicit shell execution acknowledgement"), OPTIONS_END};
static const struct command_option diff_options[] = {
    OPTION("--stat", "Show diff statistics"), OPTION("--name-only", "Show changed paths"), JSON, OPTIONS_END};

static const struct command_option claim_options[] = {
    OPTION_TAKES("--path", "pattern", NULL, "Path pattern"), OPTION_TAKES("--access", "mode", "read write", "Access mode"),
    OPTION_TAKES("--reason", "text", NULL, "Why the paths are claimed"), OPTION_TAKES("--expires-at", "epoch", NULL, "When the claim ends"),
    OPTION("--json", "Output versioned JSON"), OPTIONS_END};
static const struct command_entry claim_commands[] = {{.name = "add", .first = "@heads"}, {.name = NULL}};
static const struct command_option scope_options[] = {
    OPTION_MANY("--read", "pattern", NULL, "Read-only path pattern"), OPTION_MANY("--write", "pattern", NULL, "Writable path pattern"),
    OPTION("--json", "Output versioned JSON"), OPTIONS_END};
static const struct command_entry head_scope_commands[] = {
    {.name = "set", .first = "@heads"}, {.name = "show", .first = "@heads"}, {.name = "check", .first = "@heads"}, {.name = NULL}};
static const struct command_option resource_options[] = {
    OPTION_MANY("--port", "NAME=START-END", NULL, "Port allocation"), OPTION_TAKES("--compose-project", "name", NULL, "Compose project name"),
    OPTION_TAKES("--database", "name", NULL, "Database name"), OPTION("--json", "Output versioned JSON"), OPTIONS_END};
static const struct command_entry resource_commands[] = {
    {.name = "allocate", .first = "@heads"}, {.name = "status", .first = "@heads"}, {.name = "env", .first = "@heads"},
    {.name = "release", .first = "@heads"}, {.name = NULL}};
static const struct command_option gate_options[] = {
    OPTION_TAKES("--name", "name", NULL, "Gate name"), OPTION_TAKES("--by", "actor", NULL, "Who approves"),
    OPTION_TAKES("--reason", "text", NULL, "Why it is approved"), OPTION("--json", "Output versioned JSON"), OPTIONS_END};
static const struct command_entry gate_commands[] = {
    {.name = "run", .first = "@heads"}, {.name = "approve", .first = "@heads"}, {.name = "status", .first = "@heads"}, {.name = NULL}};
static const struct command_option context_options[] = {
    OPTION("--diff", "Include the head's diff"), OPTION_MANY("--file", "path", "@files", "Add a file"),
    OPTION_TAKES("--note", "text", NULL, "Add a note"), OPTION_TAKES("--history", "count", NULL, "Include this many earlier entries"),
    OPTION_MANY("--artifact", "path", "@files", "Add an artifact reference"), OPTION("--json", "Output versioned JSON"), OPTIONS_END};
static const struct command_entry context_commands[] = {{.name = "create", .first = "@heads"}, {.name = NULL}};
static const struct command_option sync_options[] = {
    OPTION_TAKES("--from", "ref", "@branches", "Source ref"), OPTION_TAKES("--gate", "name", NULL, "Approved gate"), DRY_RUN, OPTIONS_END};
static const struct command_option land_options[] = {
    OPTION_TAKES("--into", "branch", "@branches", "Current target branch"), OPTION_TAKES("--gate", "name", NULL, "Approved gate"), DRY_RUN,
    OPTION("--keep-head", "Keep the head after landing"), OPTIONS_END};

static const struct command_option integrate_options[] = {
    OPTION_TAKES("--base", "ref", "@branches", "Explicit base ref"), OPTION_TAKES("--target", "ref", "@branches", "Local target ref"),
    OPTION_TAKES("--into", "ref", "@branches", "Local target ref"), DRY_RUN,
    OPTION("--execute", "Create and verify an isolated integration"), OPTION_MANY("--gate", "command", NULL, "Verification command"), OPTIONS_END};
static const struct command_option integrate_approve_options[] = {OPTION_TAKES("--by", "actor", NULL, "Who approves"), OPTIONS_END};
static const struct command_option integrate_cleanup_options[] = {OPTION("--apply", "Remove it, instead of showing it"), OPTIONS_END};
static const struct command_entry integrate_commands[] = {
    {.name = "train"}, {.name = "approve", .options = integrate_approve_options}, {.name = "cleanup", .options = integrate_cleanup_options}, {.name = NULL}};

static const struct command_option gc_options[] = {
    OPTION_TAKES("--policy", "policy", "orphaned stopped archives", "What to clean up"), OPTION("--apply", "Remove what the policy selects"), DRY_RUN,
    OPTION("--include-dirty", "Also worktrees with uncommitted changes"), OPTION_TAKES("--older-than", "days", NULL, "Age of the archives"),
    OPTION_TAKES("--path", "worktree", "@directories", "Only this orphaned worktree"), OPTIONS_END};
static const struct command_option worktree_options[] = {
    OPTION_TAKES("--reason", "text", NULL, "Why it is locked"), DRY_RUN, OPTION("--apply", "Repair or prune"), OPTIONS_END};
static const struct command_entry worktree_commands[] = {{.name = "doctor", .first = "status lock unlock move repair prune", .rest = "@heads"}, {.name = NULL}};
static const struct command_option snapshot_options[] = {
    OPTION("--json", "Output canonical JSON"), OPTIONS_END};

static const struct command_option list_options[] = {
    OPTION_TAKES("-g --group", "name", NULL, "Filter by group"),
    OPTION("--groups", "List all groups with session counts"), JSON,
    OPTION("--verbose", "Show session names and full lifecycle fields"),
    OPTION("--deps", "Show dependency tree"),
    OPTION("--git", "Show recorded-base Git evidence"),
    OPTION("--no-pr-status", "Skip fetching PR status (faster)"),
    OPTION("--refresh-pr-status", "Force refresh PR status cache"), OPTIONS_END};
static const struct command_option kill_options[] = {
    OPTION("--all", "Kill all hydra sessions"), OPTION_TAKES("-g --group", "name", NULL, "Kill all sessions in a group"),
    OPTION("--dry-run", "Preview selected heads without changes"), OPTION("--force", "Skip confirmation prompt"),
    OPTION("--protect-untracked", "Refuse ordinary untracked worktree files"),
    OPTION_TAKES("--transcript", "policy", "none redacted full", "How much of the terminal's text is kept"), OPTIONS_END};
static const struct command_option group_wait_options[] = {
    OPTION_TAKES("-t --timeout", "seconds", NULL, "How long to wait"), OPTION_TAKES("-p --poll", "seconds", NULL, "How often to look"), OPTIONS_END};
static const struct command_entry group_commands[] = {
    {.name = "create", .rest = "@heads"}, {.name = "wait", .options = group_wait_options}, {.name = "status", .options = json_only}, {.name = NULL}};
static const struct command_option group_options[] = {OPTION("--clear", "Remove from group"), OPTIONS_END};

static const struct command_option send_options[] = {
    OPTION_TAKES("--type", "type", NULL, "Kind of message (default note)"),
    OPTION_TAKES("--delivery", "delivery", "inbox safe-point", "Where it arrives"), OPTIONS_END};
static const struct command_option reply_options[] = {
    OPTION("--allow", "Allow what it asks permission for"),
    OPTION("--deny", "Refuse it; a reason after -- goes to the agent"),
    OPTION_MANY("--answer", "answer", NULL, "Answer a question: an option's number or your own words; once for each question"),
    OPTION("--stdin", "Write to an agent that finished its turn, as with -- <text>"),
    OPTION_TAKES("--wait", "id", NULL, "Answer only this wait"),
    OPTION_TAKES("--kind", "kind", "permission question turn", "Only a permission, question or turn"), JSON, OPTIONS_END};
static const struct command_option recv_options[] = {
    OPTION("--peek", "Don't remove messages"), OPTION("--receipts", "Show what became of the messages to a head"), JSON, OPTIONS_END};
static const struct command_option pr_options[] = {
    OPTION("--refresh", "Read its checks and comments from GitHub"), OPTION("--all", "With --refresh: every head"),
    OPTION("--status", "Show what was read last"), OPTION("--feedback", "Print what --send would send"),
    OPTION("--send", "Send what is new to the waiting agent"), OPTION("--seen", "Put it away"), OPTION("--unseen", "Make it new again"),
    OPTION_TAKES("--group", "group", "checks review outside", "Which feedback"),
    OPTION_TAKES("--revision", "revision", NULL, "Only if this is still what is new"), JSON, OPTIONS_END};
static const struct command_option template_delete_options[] = {OPTION("-f --force", "Do not ask"), OPTIONS_END};
static const struct command_entry template_commands[] = {
    {.name = "show", .first = "@templates"}, {.name = "edit", .first = "@templates"},
    {.name = "delete", .first = "@templates", .options = template_delete_options}, {.name = NULL}};
static const struct command_option tail_options[] = {
    OPTION_TAKES("-n --lines", "count", NULL, "Number of lines (default: 50)"), OPTION("-f --follow", "Continuously watch output"), OPTIONS_END};
static const struct command_option broadcast_options[] = {
    OPTION_TAKES("-g --group", "name", NULL, "Target specific group"),
    OPTION_TAKES("--pane", "target", NULL, "Explicit tmux pane (window.pane or session:window.pane)"),
    OPTION("--force", "Send to :0.0 even if that pane is the agent"), OPTIONS_END};
static const struct command_option wait_idle_options[] = {
    OPTION_TAKES("-g --group", "name", NULL, "Wait for specific group"),
    OPTION_TAKES("-s --seconds", "count", NULL, "Idle threshold (default: 10)"),
    OPTION_TAKES("-t --timeout", "seconds", NULL, "Max wait time (default: 300)"), OPTIONS_END};

static const struct command_option events_options[] = {
    OPTION_TAKES("--project", "id", NULL, "Another project"), OPTION_TAKES("--head", "id", NULL, "Another head than the one checked out here"), OPTIONS_END};
static const struct command_option events_filter_options[] = {
    OPTION_TAKES("--project", "id", NULL, "Another project"), OPTION_TAKES("--head", "id", NULL, "Another head than the one checked out here"),
    OPTION_TAKES("--type", "type", NULL, "Only events of this type"), OPTIONS_END};
static const struct command_option events_tail_options[] = {
    OPTION_TAKES("--project", "id", NULL, "Another project"), OPTION_TAKES("--head", "id", NULL, "Another head than the one checked out here"),
    OPTION_TAKES("--max-events", "count", NULL, "How many events"), OPTIONS_END};
static const struct command_option events_retain_options[] = {
    OPTION_TAKES("--project", "id", NULL, "Another project"), OPTION_TAKES("--head", "id", NULL, "Another head than the one checked out here"),
    OPTION_TAKES("--max-events", "count", NULL, "How many events stay"),
    OPTION_TAKES("--archive-max-count", "count", NULL, "How many archives stay"),
    OPTION_TAKES("--archive-max-bytes", "bytes", NULL, "How large the archives may be together"),
    OPTION_TAKES("--archive-keep-seconds", "seconds", NULL, "How long archives stay"), DRY_RUN, OPTION("--apply", "Do it"), OPTIONS_END};
static const struct command_entry events_commands[] = {
    {.name = "filter", .options = events_filter_options}, {.name = "tail", .options = events_tail_options},
    {.name = "retain", .options = events_retain_options}, {.name = NULL}};
static const struct command_entry state_commands[] = {{.name = "rollback", .first = "@directories"}, {.name = NULL}};

static const struct command_option doctor_options[] = {
    OPTION("-f --fix", "Auto-fix detected issues"), OPTION("--fix-permissions", "Remove group/other write from your own Hydra state"), OPTIONS_END};
static const struct command_option cleanup_options[] = {OPTION("--include-dirty", "Also remove leftover worktrees with uncommitted changes"), OPTIONS_END};
static const struct command_option dashboard_options[] = {
    OPTION_TAKES("-p --panes-per-session", "N|all", "1 2 3 4 5 6 7 8 9 10 all", "Collect multiple panes per session"), OPTIONS_END};
static const struct command_option tui_options[] = {
    OPTION("--capabilities", "Show TUI availability and dispatch policy"), OPTION("--json", "With --capabilities: in JSON format"), OPTIONS_END};

const struct command_entry command_table[] = {
    {.name = "spawn", .argument = "<branch>", .about = "Create a new worktree (tmux session unless --headless)", .first = "@branches", .options = spawn_options},
    {.name = "init", .about = "Register this repository on this host (identity, profile, worktree root, trust)", .options = init_options,
     .more = "Writes nothing into the source tree unless --write-shared-config is given\n"},
    {.name = "agent", .about = "Inspect, probe, or import agent profiles", .first = "list show default doctor init locate contract probe import", .commands = agent_commands,
     .more = "Headless: agy (Antigravity), cursor (Cursor Agent), opencode,\n"
             "          claude, codex, pi; inspect with agent contract NAME\n"
             "show NAME: what Hydra knows of it; doctor: the version of each\n"
             "init NAME --executable PATH [--prompt-mode none|task-file]: a\n"
             "profile of your own\n"
             "default [<name>|off] [--steps] [--project]: the agent for new\n"
             "heads or for plan steps, in every project or this one\n"
             "locate [--json] [--record EXECUTABLE PATH] [--forget EXECUTABLE]\n"
             "          find agents outside PATH (~/.local/bin, ...) and\n"
             "          record where one lives; PATH still wins\n"},
    {.name = "remote", .about = "Manage OpenSSH aliases: add NAME [USER@]SSH_ALIAS, remove NAME, list",
     .first = "add remove list setup trust-key preflight provision agents install-agent sign-in project", .commands = remote_commands,
     .more = "Guided setup: setup [NAME] [USER@]HOST [--ssh-config FILE] [--binary FILE]\n"
             "              [--project DIR]\n"
             "              setup status NAME, setup list, setup remove NAME;\n"
             "              resumes from saved state\n"
             "Steps: trust-key NAME [--fingerprint SHA256:...], preflight NAME,\n"
             "       provision NAME [--approve SHA256] [--binary FILE],\n"
             "       agents NAME [--record EXE=/path], install-agent NAME --agent A\n"
             "       [--approve SHA256], sign-in NAME --agent A,\n"
             "       project NAME [--from DIR] [--to PATH] [--approve SHA256] | --skip\n"
             "       (all accept --json)\n"},
    {.name = "admission", .about = "Inspect or configure host-wide execution reservations and FIFO admission", .own_help = true,
     .first = "status configure request inspect claim cancel unknown release", .options = admission_options,
     .more = "Usage: hydra admission --help\n"},
    {.name = "fleet", .about = "Bootstrap, inspect, attach, and operate trusted remote Hydra hosts", .options_in_more = true,
     .first = "handshake discover qualify enroll revoke list overview doctor admission bootstrap package task auth placement init spawn signal cancel send tail reply workflow attach export import reconcile watch tui help",
     .commands = fleet_commands,
     .more = "Commands: list, doctor, admission, handshake, bootstrap, package, init, spawn,\n"
             "          signal, cancel, send, tail, reply, workflow, attach, export, import,\n"
             "          overview, reconcile, watch, tui, task, placement (see fleet help)\n"
             "Placement: fleet task submit --placement auto|HOST --input PACKAGE --key KEY\n"
             "           [--separate-from TASK_ID]; fleet placement explain|replay|withdraw\n"
             "           TASK_ID; fleet placement drain|undrain HOST; fleet placement policy\n"
             "Options: --project PATH, --instance ID, --jobs 1-16, --timeout 1-300\n"
             "Onboarding: discover|qualify --ssh ALIAS | --inventory FILE --select NAME\n"
             "            | --source ssh-config[:FILE]|ansible-inventory:FILE|dns-sd[:DOMAIN]\n"
             "              [--select NAME] [--diff]; enroll review|apply|status (see fleet help)\n"
             "Revocation: revoke candidate|source|transport|package|project ID --reason TEXT\n"
             "            revoke list [--scope SCOPE]; final, local, never edits known_hosts\n"},
    {.name = "capabilities", .about = "Print machine-readable Hydra and agent capabilities"},
    {.name = "plan", .about = "Review, approve and follow a plan an agent proposed",
     .first = "show approve status decide review hosts policy schema propose", .commands = plan_commands,
     .more = "Usage: hydra plan show [<head>] [--technical | --json]\n"
             "       hydra plan approve [<head>] [--accept <sha256>] [--allow-agent-environment]\n"
             "       hydra plan status [<run-id>]\n"
             "       hydra plan decide approve|reject [<run-id>] [--step <step>]\n"
             "       hydra plan review [<run-id>] [--json]\n"
             "       hydra plan hosts [--json]\n"
             "       hydra plan policy [--json | --allow-tool <tool> | --remove-tool <tool> | [--steps <n>] [--minutes <n>] [--heads <n>] | --review <profile>|off | --rounds <n> | --protect <path> | --unprotect <path> | --push <branch>|off | --reset]\n"
             "       hydra plan schema\n"
             "       hydra plan propose <plan.json> [--branch <head>] [--asset NAME=FILE]...\n"
             "With no <head>, the plan is the current head's, or the only head's with a proposal.\n"
             "With no <run-id>, the run is the most recent one a plan started.\n"
             "propose exits 0 when the revision it published passes the plan policy, 3 when that\n"
             "revision is published but fails it, 4 when it is published but could not be checked;\n"
             "any other failure (1, or 2 for usage) published nothing and kept the previous draft.\n"
             "Expert planning (full schema, compile, explain and compare): hydra workflow plan --help\n"},
    {.name = "epic", .about = "Work towards a bigger goal with several plans that build on each other",
     .first = "new list show approve status pause continue retry replan done measure notes decide steer land remove schema propose", .commands = epic_commands,
     .more = "Usage: hydra epic new <goal> [--profile <profile>] [--branch <head>]\n"
             "       hydra epic list\n"
             "       hydra epic show [<epic>]\n"
             "       hydra epic approve [<epic>] [--accept <sha256>] [--parallel <n>] [--retries <n>] [--plans <n>]\n"
             "       hydra epic status [<epic>] [--json]\n"
             "       hydra epic pause|continue [<epic>]\n"
             "       hydra epic retry|replan|done <part> [--epic <epic>]\n"
             "       hydra epic measure [<epic>]\n"
             "       hydra epic notes [<epic>]\n"
             "       hydra epic decide <text> [--epic <epic>]\n"
             "       hydra epic steer <milestone> --on-course|--off-course <text> [--epic <epic>]\n"
             "       hydra epic land [<epic>] [--so-far] [--keep-head]\n"
             "       hydra epic remove <epic>\n"
             "       hydra epic schema\n"
             "       hydra epic propose <epic.json> [--branch <head>]\n"
             "With no <epic>, the one epic that is not landed is meant.\n"
             "new starts an agent that divides the goal into parts with you. approve shows every\n"
             "plan and starts the parts; two at a time unless --parallel says otherwise (1 to 8).\n"
             "A part whose plan fails is tried once more by itself, then an agent plans it anew\n"
             "with you; --retries sets how often it is tried again (0 to 3, 0 leaves it to you).\n"
             "A part without a plan waits until you approved the plan its agent wrote; --plans lets\n"
             "up to that many such plans (0 to 32) start without you when they pass the plan policy\n"
             "and push nothing.\n"
             "replan has an agent plan a part with you when its turn comes, instead of the plan\n"
             "it carries; done takes a part as done whatever happened to its plan.\n"
             "measure runs the commands of the goal's criteria (done_when) now; Hydra does it by\n"
             "itself after every merge, and status shows which pass.\n"
             "Every agent of a part hears the goal, its criteria, what the parts it needs left for\n"
             "it and the decisions so far: notes shows those, and decide adds one of your own.\n"
             "At a milestone an agent reviews whether the epic is on course and gives its verdict\n"
             "with steer. Off course, the parts that need the milestone wait: done lets them go on\n"
             "as planned, retry has it reviewed again.\n"
             "propose exits 0 when the epic it published passes the plan policy, 3 when it is\n"
             "published but fails it; any other failure published nothing.\n"},
    {.name = "goal", .about = "Keep something true: measure it on a timer, and start an agent when it fails",
     .first = "add list status check remove", .commands = goal_commands,
     .more = "Usage: hydra goal add <name> <goal.json> --every <N>m|<N>h|<N>d [--install] [--profile <profile>]\n"
             "       hydra goal list\n"
             "       hydra goal status <name> [--json]\n"
             "       hydra goal check <name>          measure now, and wait for it\n"
             "       hydra goal remove <name>\n"
             "\n"
             "A standing goal is something that has to stay true of the project. goal.json says what,\n"
             "and how to tell:\n"
             "  {\"goal\": \"The app builds and its tests pass\",\n"
             "   \"done_when\": [{\"id\": \"tests\", \"criterion\": \"The tests pass\", \"run\": [\"make\", \"test\"]}]}\n"
             "done_when is as in an epic (hydra epic schema): 1 to 32 criteria, each with a command\n"
             "that the plan policy allows, and optionally a timeout in seconds.\n"
             "\n"
             "Hydra runs the commands at that interval on the commit your checkout is at, in a\n"
             "checkout of its own. When one fails, an agent starts in a head of its own, finds out\n"
             "why and publishes a plan or an epic that makes the goal hold again; you approve it.\n"
             "The same criteria failing on the same commit start one agent, and one works at a time.\n"
             "--every needs a timer: --install sets it up, or see hydra schedule status wake-goal-<name>.\n"
             "hydra wake status goal-<name> shows the agents it started.\n"},
    {.name = "workflow", .about = "Run or inspect finite, recoverable workflow definitions", .own_help = true,
     .first = "list show validate dry-run run status cancel resume replay requests decide statistics-data statistics-json statistics-compare plan", .commands = workflow_commands,
     .more = "Usage: hydra workflow list\n"
             "       hydra workflow <show|validate|dry-run|run> <id|path>\n"
             "       hydra workflow <status|cancel|resume> <run-id>\n"
             "       hydra workflow plan --help\n"},
    {.name = "path", .argument = "[<branch>]", .about = "Print the stored worktree path for a head", .first = "@heads"},
    {.name = "lifecycle", .argument = "<head>", .about = "Show declared outcome, observed status, and liveness", .first = "@heads", .options = json_only},
    {.name = "outcome", .argument = "<head>", .about = "Declare an instance-scoped outcome", .first = "@heads", .rest = "done failed blocked abandoned canceled", .options = outcome_options},
    {.name = "wait", .argument = "<head>", .about = "Wait for durable lifecycle evidence", .first = "@heads", .options = wait_options},
    {.name = "adapter", .about = "Ingest canonical provider-neutral lifecycle events", .first = "ingest activity watch",
     .more = "ingest: a canonical provider-neutral adapter event\n"
             "activity: an observer's inferred activity change (JSON on stdin)\n"
             "watch: an observer is watching this project's heads\n"},
    {.name = "resume", .argument = "<head>", .about = "Create a new instance using durable resume metadata", .first = "@heads", .options = resume_options,
     .more = "--terminal requires the existing worktree and never recreates it\n"},
    {.name = "notify", .about = "Tell you what your agents need, here or on your phone", .first = "enable disable list phone test", .commands = notify_commands,
     .more = "such as notify enable lifecycle.waiting (an agent needs you)\n"
             "or lifecycle.turn-ended (an agent finished its turn)\n"
             "notify phone on sends an alert to your phone when an agent of any project waits for you\n"},
    {.name = "phone", .about = "Answer your agents from your phone, on a private page", .first = "start stop pair remove", .commands = phone_commands,
     .more = "start serves the page to this computer only; Tailscale carries it to your phone\n"
             "pair shows a code for a new phone, and remove <name> takes a phone away\n"},
    {.name = "exec", .about = "Run an out-of-band command in selected worktrees", .options = exec_options},
    {.name = "diff", .argument = "<head>", .about = "Show changes from the recorded base reference", .first = "@heads", .options = diff_options},
    {.name = "review", .argument = "<head>", .about = "Summarize Git review evidence from the recorded base", .first = "@heads", .options = json_only},
    {.name = "provenance", .argument = "<head>", .about = "Show recorded task, profile, version, and trust provenance", .first = "@heads", .options = json_only},
    {.name = "claim", .about = "Add, list, or remove expiring path intent claims", .first = "add list remove", .options = claim_options, .commands = claim_commands,
     .more = "Usage: hydra claim add <head> --path <pattern> --access read|write --reason <text> --expires-at <epoch>\n"
             "       hydra claim list [--json]\n"
             "       hydra claim remove <claim-id>\n"},
    {.name = "scope", .about = "Set, show, or check read/write head scopes", .first = "set show check", .options = scope_options, .commands = head_scope_commands,
     .more = "Usage: hydra scope set <head> [--read <pattern>] [--write <pattern>]\n"
             "       hydra scope show <head>\n"
             "       hydra scope check <head> [--json]\n"},
    {.name = "collision", .about = "Classify claim, overlap, predicted, and observed conflicts", .first = "@heads", .rest = "@heads", .options = json_only,
     .more = "Usage: hydra collision <left-head> <right-head> [--json]\n"},
    {.name = "resource", .about = "Allocate, inspect, export, or release per-head resources", .first = "allocate status env release", .options = resource_options, .commands = resource_commands,
     .more = "Usage: hydra resource allocate <head> [--port NAME=START-END] [--compose-project <name>] [--database <name>]\n"
             "       hydra resource status <head> [--json]\n"
             "       hydra resource env <head>\n"
             "       hydra resource release <head>\n"},
    {.name = "gate", .about = "Run verification gates and record explicit approvals", .first = "run approve status", .options = gate_options, .commands = gate_commands,
     .more = "Usage: hydra gate run <head> --name <name> -- <command> [args...]\n"
             "       hydra gate approve <head> --name <name> --by <actor> [--reason <text>]\n"
             "       hydra gate status <head> [--json]\n"},
    {.name = "context", .about = "Create typed, explicit context packs without implicit files", .first = "create", .options = context_options, .commands = context_commands,
     .more = "Usage: hydra context create <head> [--diff] [--file <path>]... [--note <text>] [--history <count>] [--artifact <path>]... [--json]\n"},
    {.name = "sync", .argument = "<head>", .about = "Safely merge a named ref into a clean, approved head", .first = "@heads", .options = sync_options,
     .more = "Usage: hydra sync <head> --from <ref> --gate <name> [--dry-run]\n"},
    {.name = "land", .argument = "<worker>", .about = "Merge a plan's verified result (or a gated head) into your current branch", .first = "@heads", .options = land_options,
     .more = "Usage: hydra land <worker> [--into <branch>] [--dry-run] [--keep-head]\n"
             "       hydra land <head> --gate <name> [--into <branch>] [--dry-run] [--keep-head]\n"
             "Without --gate, lands the commit a plan run verified on its worker branch.\n"
             "--into defaults to the current branch of your checkout. Nothing is pushed.\n"},
    {.name = "integrate", .about = "Assemble, verify, approve, and promote completed heads",
     .first = "train status report cancel resume approve promote cleanup", .options = integrate_options, .commands = integrate_commands,
     .more = "Usage: hydra integrate <run-or-group> --base <ref> --target <ref> --dry-run\n"
             "       hydra integrate <run-or-group> --base <ref> --target <ref> --execute [--gate <command>]...\n"
             "       hydra integrate train <run-or-group> --base <ref> --target <ref> --dry-run\n"
             "       hydra integrate train <run-or-group> --base <ref> --target <ref> --execute [--gate <command>]...\n"
             "       hydra integrate task:<collection-id> --base <ref> --target <ref> --execute [--gate <command>]...\n"
             "       hydra integrate status <integration-run>\n"
             "       hydra integrate cancel <integration-run>\n"
             "       hydra integrate resume <integration-run>\n"
             "       hydra integrate approve <integration-run> --by <actor>\n"
             "       hydra integrate promote <integration-run>\n"
             "       hydra integrate cleanup <integration-run> --apply\n"
             "Use \"integrate train\" for per-candidate guarded gates\n"},
    {.name = "du", .about = "Report per-head worktree and durable-state disk usage", .options = json_only,
     .more = "Lists head worktrees, then leftover worktrees from removed tasks (KIND leftover).\n"},
    {.name = "gc", .about = "Apply explicit orphaned, stopped, or archive cleanup policies", .options = gc_options,
     .more = "Usage: hydra gc --policy orphaned|stopped|archives [--dry-run|--apply] [--include-dirty] [--older-than <days>] [--path <worktree>]\n"
             "Without --apply it only says what it would remove.\n"},
    {.name = "worktree", .argument = "doctor", .about = "Inspect, lock, unlock, move, repair, or prune Git worktrees", .first = "doctor", .options = worktree_options, .commands = worktree_commands,
     .more = "Usage: hydra worktree doctor status\n"
             "       hydra worktree doctor lock <head> [--reason <text>] [--dry-run]\n"
             "       hydra worktree doctor unlock <head> [--dry-run]\n"
             "       hydra worktree doctor move <head> <path> [--dry-run]\n"
             "       hydra worktree doctor repair [--dry-run|--apply]\n"
             "       hydra worktree doctor prune [--apply]\n"},
    {.name = "snapshot", .about = "Emit canonical state JSON", .options = snapshot_options},
    {.name = "list", .about = "List all active Hydra heads (branch, agent, session state, reported outcome, age)", .options = list_options},
    {.name = "switch", .argument = "[branch]", .about = "Switch to a head directly, or choose interactively", .first = "@heads"},
    {.name = "kill", .argument = "<branch>", .about = "Remove a worktree and its tmux session", .first = "@heads", .options = kill_options},
    {.name = "group", .argument = "<branch>", .about = "Show or set group for a session", .first = "create wait status @heads", .options = group_options, .commands = group_commands,
     .more = "Usage:\n"
             "  group <branch>           Show current group\n"
             "  group <branch> <name>    Set group\n"
             "  group <branch> --clear   Remove from group\n"
             "  group create <name> <branch> [branch...]\n"
             "                           Create group with sessions\n"
             "  group wait <name> [-t <seconds>] [-p <seconds>]\n"
             "                           Wait for group to complete\n"
             "  group status <name> [--json]\n"
             "                           Show group health status\n",
     .options_in_more = true},
    {.name = "send", .argument = "<branch> <msg>", .about = "Queue a message to another session's inbox", .first = "@heads", .options = send_options},
    {.name = "reply", .argument = "<branch>", .about = "Show what a waiting agent asks, or answer it without its terminal", .first = "@heads", .options = reply_options},
    {.name = "recv", .about = "Read and clear messages for current session", .options = recv_options},
    {.name = "pr", .argument = "[<branch>]", .about = "Create or show GitHub PR for a session", .first = "@heads", .options = pr_options, .options_in_more = true,
     .more = "If no branch specified, uses current session\n"
             "Following it (reads GitHub through gh; never merges):\n"
             "  <branch> --refresh        Read its checks and comments from GitHub\n"
             "  --refresh --all           The same for every head\n"
             "  <branch> --status [--json] Show what was read last\n"
             "  <branch> --feedback --group checks|review|outside\n"
             "                            Print what --send would send\n"
             "  <branch> --send --group G [--revision R]\n"
             "                            Send what is new to the waiting agent\n"
             "  <branch> --seen|--unseen --group G  Put it away, or back\n"},
    {.name = "template", .about = "Manage session templates", .own_help = true, .first = "list create show edit delete", .commands = template_commands},
    {.name = "tail", .argument = "<branch>", .about = "View output from a session", .first = "@heads", .options = tail_options},
    {.name = "broadcast", .about = "Expert utility: type text into tmux panes", .options = broadcast_options},
    {.name = "wait-idle", .about = "Expert utility: wait for terminal inactivity", .options = wait_idle_options},
    {.name = "regenerate", .about = "Restore tmux sessions for existing worktrees"},
    {.name = "state", .about = "Verify, back up, or roll back durable state", .first = "verify backup rollback", .commands = state_commands},
    {.name = "events", .about = "Verify, tail, filter, retain, or repair head events", .first = "verify tail filter retain repair", .options = events_options, .commands = events_commands},
    {.name = "status", .about = "Show health status of all heads", .options = json_only},
    {.name = "doctor", .about = "Check install, dependencies, and first-run readiness", .options = doctor_options},
    {.name = "cleanup", .about = "Stop dead heads, remove stale locks, offer to remove leftover worktrees", .options = cleanup_options},
    {.name = "dashboard", .about = "View all sessions in a single dashboard", .options = dashboard_options},
    {.name = "dashboard-exit", .about = "Close the dashboard and put its panes back"},
    {.name = "tui", .about = "Native mission control (needs the hydra-tui helper)", .options = tui_options},
    {.name = "cycle-layout", .about = "Cycle through tmux pane layouts"},
    {.name = "pool", .about = "File-backed task pools with sealed bounded expansions", .own_help = true,
     .first = "create add seal claim complete cancel status list run", .options = json_only, .commands = pool_commands,
     .more = "Usage: hydra pool create|add|seal|claim|complete|cancel|status|list|run\n"
             "       hydra pool --help\n"},
    {.name = "schedule", .about = "Host-timer schedules that submit work with a dedup token", .own_help = true,
     .first = "add install uninstall list remove run-now status", .options = json_only, .commands = schedule_commands,
     .more = "Usage: hydra schedule add|install|uninstall|list|remove|run-now|status\n"
             "       hydra schedule --help\n"},
    {.name = "wake", .about = "Start agents on outside events, or now and then (needs hydra-fleet)", .own_help = true,
     .first = "add send run list status retry dismiss remove", .options = json_only, .commands = wake_commands,
     .more = "Usage: hydra wake add|send|run|list|status|retry|dismiss|remove\n"
             "       hydra wake --help\n"},
    {.name = "completion", .argument = "<shell>", .about = "Generate the completion script of bash, zsh or fish", .first = "bash zsh fish"},
    {.name = "version", .about = "Show version information", .own_help = true},
    {.name = "help", .about = "Show this help message", .own_help = true},
    {.name = NULL}};
