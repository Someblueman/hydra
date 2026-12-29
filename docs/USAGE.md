# Command and configuration guide

See `hydra help` for complete command syntax. Fleet and remote tasks shipped in
v2.1.0; workflow data, approval waits, headless adapters and local objective
planning in v2.2.0. Version 2.6.0 changes the interactive `spawn` default, keeps
`init` out of the source tree and reworks the native TUI; 2.7.0 adds in-app task
launch and agent plan proposals. See the [changelog](../CHANGELOG.md) for upgrade
notes.

## Starting out

Open `hydra` in your repository and press `n`.
Each screen explains its concept where you meet it, in its empty state: Work says
what a head is (one task with its own branch, worktree, terminal and agent, which
you talk to and whose actions you approve), Inbox what needs a decision (an
approval request, a failed check, a result to review, a stopped terminal, a
repair), Hosts when a remote machine helps, and the Plan page that nothing runs
until you approve the exact revision shown. While typing to an agent the status
line says that leaving or closing the view keeps the agent running; removal and
plan approval state their consequences in a dialog before `y`.
Enter a task name, choose an available agent profile (`none` opens a shell), then
enter an objective or leave it blank to start a conversation, and choose how it
starts: "Plan first" (the agent plans with you before it changes anything) or
"Just do it" (the objective is the agent's first instruction, in its own
worktree and branch). A task name that is
not already a valid branch, such as `add kill dry run`, starts on a derived branch
(`add-kill-dry-run`); the agent still sees the task name. Hydra registers the
project, creates the head and opens agent input in the same workspace. Opening
Hydra alone does not start work. Provider sign-in and permission prompts remain
visible in the agent pane; existing repository trust checks still apply.

For a plan, the agent started for a task is asked to plan with you first. It
writes a short plan (`hydra plan schema`) and publishes it from its head with
`hydra plan propose plan.json`; Hydra checks it against the project's plan
policy at once and prints anything the agent must fix. You then review and
approve it yourself:

1. `hydra plan show` prints the plan in words: each step, the worker's full
   instructions, the commands that run, "changes only branch X", the limits in
   minutes, what counts as done and the text of any script the plan carries.
2. `hydra plan approve` shows it again and asks `Run revision N of this plan?`.
   One `y` runs exactly that revision; a republished plan is a new revision that
   needs approving again. Automation passes `--accept` with the digest
   `hydra plan show --json` prints; `HYDRA_NONINTERACTIVE` never approves.
3. `hydra plan status` follows the run. The worker agent works on its own new
   branch, Hydra commits what it changed, and each check passes when its
   command exits 0 on that commit. A plan can stop at a question for you
   (a `human` step): `hydra plan status` and Inbox show it, and `hydra plan decide
   approve` or `reject` answers it. The run then goes on by itself. A
   [`review` step](workflows.md#reviews-by-another-agent) has another agent review the
   work, and asks you unless it approves.
4. `hydra plan review` shows the verdict, the worker's commits and diff, and the
   checks with their logs.
5. `hydra land <worker>` merges exactly the verified commit into your checkout's
   current branch after you confirm. It refuses while your checkout has
   uncommitted changes to tracked files or when the worker branch has moved
   since its checks ran, never pushes, then removes the worker head and keeps
   its branch.

None of these needs a value copied: without a head or run ID they use the
current or only proposal and the most recent plan run. Approving, running a
plan and changing the policy are refused from inside an agent's head (where
`HYDRA_HEAD_ID` or `HYDRA_INSTANCE_ID` is set); this guards against an obedient
agent approving its own plan and is not a security boundary, since the agent
runs as you. `hydra plan policy` shows the project's plan policy (by default sh,
git, make and the planning head's own agent profile, writes only inside branches
the plan creates, two steps at a time, at most 120 minutes and four heads, 1 MiB of
artifacts, a 1 GiB free-space floor, no retries or repairs) and
`--allow-tool <tool>`, `--remove-tool <tool>`, `--steps <n>`, `--minutes <n>`,
`--heads <n>`, `--review <profile>|off`, `--rounds <n>`,
`--protect <path>`, `--unprotect <path>`, `--push <branch>|off` and `--reset` change it. With `--review` that agent
reviews what every plan lands; `--rounds` is how often rejected work goes back to its
author before you are asked; with `--protect` you are asked before a change to that path
can land. Without `--push` no plan pushes anything. A project keeps the policy it was first given:
one from before parallel steps still allows one step at a time and 60 minutes until
you run `hydra plan policy --steps 2 --minutes 120`. Approval
reads the checkout Hydra runs in at its current commit; commit or stash tracked
changes there first. Once a plan runs, changes to your checkout do not affect
it. The policy governs the compiled workflow, not the agent process's OS
permissions. The control centre shows the same plan and approval; expert plans
are described under [Advanced plans](workflows.md#advanced-plans).

Interactive `spawn` and `spawn --resume` now open agent input inside the native
control centre; without the optional native TUI they print the head's context and
stay in the terminal. `--attach` selects direct tmux attachment; `HYDRA_NO_SWITCH`, headless and
non-TTY invocations retain their existing behavior. `Ctrl-]` returns input to
Hydra, `Ctrl-\ x` closes only the attached client, and `Ctrl-\ q` exits the UI;
[TUI keys](#tui-keys) lists these chords and how to change them.

UI removal refuses ordinary untracked files as well as tracked changes. The CLI
exposes the same protection as `hydra kill <branch> --protect-untracked`; existing
noninteractive CLI cleanup behavior is unchanged when that flag is omitted.
Every removal refuses a worktree whose work would be lost although `git status` is
clean: commits on no branch (a detached HEAD), a rebase, merge or pick in progress,
and submodule commits that are on none of the submodule's remotes.
Ignored files retain the existing Git removal semantics.

`hydra kill <branch> --dry-run`, `hydra kill --all --dry-run`, and `hydra kill
-g <name> --dry-run` preview active heads without confirmation or teardown.
Each preview shows the recorded session and worktree path, separate tracked
(staged or unstaged) and ordinary untracked change indicators, and that the
branch is kept. An unavailable worktree has unknown change indicators.
`--force` is accepted with `--dry-run` but does not change the preview.

- `hydra` with no arguments opens the control centre (`hydra tui`) when you run it
  from a terminal inside a Git repository. Outside a repository, or without a
  terminal, it prints a short usage with the most common commands.
- `hydra help` (or `hydra --help`) prints the full command reference.
- `hydra <command> --help` (or `-h`) prints that command's usage and exits 0, for
  example `hydra spawn --help` or `hydra kill --help`.
- `hydra doctor` reports the coding agents found on PATH. With none installed it
  suggests Claude Code or Codex, or a plain terminal task with
  `hydra spawn <branch> --no-agent`.
- `hydra doctor` also fails when Hydra's own state (`$HYDRA_HOME` and the
  repository's `.git/hydra`) is group- or other-writable, because Hydra refuses
  shared state. Hydra creates its state privately under any umask; entries left by
  earlier releases run under a group-writable umask such as Ubuntu's `002` are
  listed. `hydra doctor --fix-permissions` removes group and other write from your
  own files and directories there, never follows symbolic links, and only reports
  entries owned by someone else. Your worktrees keep following your umask.
- `hydra list` prints one aligned row per head: `BRANCH`, `AGENT`, `SESSION`
  (`needs you`, `your turn`, `running`, `terminal gone`, `stopped`, or `unknown`),
  `REPORTED` (the declared outcome or `-`), and `AGE`. The current head is marked
  with `*`. Add `--verbose` for the session name and the full
  `[declared]`/`[observed]`/`[live]` fields. See
  [When an agent needs you](#when-an-agent-needs-you) for the first two.

```sh
# Create a new head (tmux + worktree); opens agent input inside Hydra
hydra spawn feature-branch [-l default|dev|full]
hydra spawn feature-branch --dry-run --no-agent
hydra spawn feature-branch --profile claude --prompt "Implement the task"
hydra spawn feature-branch --profile codex --prompt-file task.md
hydra spawn feature-branch --attach          # expert: take over this terminal
hydra spawn feature-branch --resume          # start again after `hydra kill`

# From a GitHub issue
hydra spawn --pr 45                          # fetches the pull request, starts from its commits
hydra spawn --issue 123

# Bulk and mixed agents
hydra spawn feature -n 3 --profile aider
hydra spawn exp --agents "claude:2,aider:1"

# Inspect & switch
hydra list              # table: BRANCH AGENT SESSION REPORTED AGE
hydra list --verbose    # session names plus full lifecycle fields
hydra list --json       # JSON output for scripting (unchanged by --verbose)
hydra list --git        # add recorded-base Git evidence
hydra list -g mygroup   # filter by group
hydra switch feature/ui # enter a named head directly
hydra switch            # interactive (fzf if available)

# Manage
hydra kill feature-branch
hydra kill feature-branch --dry-run       # preview only; never prompts or changes state
hydra kill --all --dry-run                # preview every active head
hydra kill -g backend --dry-run           # preview an active group
hydra kill --all [--force]
hydra cleanup           # stop dead heads; remove stale locks; offer to remove leftover worktrees (branches kept)

# Group operations
hydra group feature-x backend    # assign to group
hydra group feature-x            # show group
hydra group feature-x --clear    # remove from group

# Session output
hydra tail feature-x             # view last 50 lines of session output
hydra tail feature-x -f          # follow session output continuously

# Commands and inbox steering
hydra exec --branch feature-x --timeout 300 -- make test
hydra exec --group backend --timeout 300 -- make test
hydra send feature-x "Please review the failing test"
hydra recv --peek               # run inside the receiving head

# Durable lifecycle and review evidence
hydra lifecycle feature-x --json
hydra outcome feature-x done --actor agent
hydra wait feature-x --for outcome=done --timeout 300
hydra diff feature-x --stat
hydra review feature-x --json
hydra provenance feature-x --json

# Finite trusted workflows
hydra workflow validate examples/workflows/local-review.yml
hydra workflow dry-run examples/workflows/local-review.yml
hydra workflow run examples/workflows/local-review.yml
hydra workflow review PROJECT RUN STEP ATTEMPT REVISION [REFERENCES_JSON]
hydra workflow status run_ID --json
hydra workflow attention --json
hydra workflow attention-data
hydra workflow cancel run_ID
hydra workflow requests run_ID --json
hydra workflow decide run_ID step_REQUEST_ID approve --by reviewer
hydra workflow resume run_ID
hydra workflow statistics-json                      # recorded runs, remote cohorts and telemetry (schema 5)
hydra workflow statistics-compare left.tsv right.tsv --format text

# Plans an agent proposes (optional native helper)
hydra plan schema                     # the short plan format
hydra plan show [HEAD] [--technical | --json]
hydra plan approve [HEAD]             # one y on the revision shown
hydra plan status [RUN_ID]
hydra plan decide approve|reject [RUN_ID] [--step STEP]   # answer a question of the plan
hydra plan review [RUN_ID] [--json]
hydra plan hosts [--json]              # computers a plan can run on ("host" in the plan)
hydra land WORKER [--into BRANCH] [--dry-run] [--keep-head]
hydra plan policy [--allow-tool TOOL | --remove-tool TOOL | [--steps N] [--minutes N] [--heads N] | --review PROFILE|off | --rounds N | --protect PATH | --unprotect PATH | --push BRANCH|off | --reset]

# Epics: several plans that lead to one goal (docs/workflows.md#epics)
hydra epic new "A notes app with search" [--profile AGENT] [--branch HEAD]
hydra epic schema                     # the format an agent publishes
hydra epic list
hydra epic show [EPIC]                # every part with its plan
hydra epic approve [EPIC] [--parallel N] [--retries N]   # one y for the whole epic; a failed part is tried again N times (default 1)
hydra epic approve [EPIC] --plans N       # up to N plans written along the way start without you, inside the plan policy and without a push
hydra epic steer MILESTONE --on-course|--off-course "TEXT"   # the verdict of the review at a milestone; off course holds the parts that need it
hydra epic status [EPIC] [--json]
hydra epic pause|continue [EPIC]
hydra epic retry|replan|done PART [--epic EPIC]
hydra epic measure [EPIC]             # run the commands of the goal's criteria now
hydra epic notes [EPIC]               # decisions, and what each merged part left for the others
hydra epic decide "TEXT" [--epic EPIC] # a decision every part that starts later hears
hydra epic land [EPIC] [--so-far] [--keep-head]
hydra epic remove EPIC

# Advanced plans: the full schema, explicit policies and compiled artifacts
hydra workflow plan schema
hydra workflow plan validate ../plan.json ../policy.json [--assets-dir ../assets]
hydra workflow plan compile ../plan.json ../policy.json ../compiled.json [--head HEAD] [--assets-dir ../assets]
hydra workflow plan show ../compiled.json
hydra workflow plan run ../compiled.json --accept SHA256_FROM_PREVIEW
hydra workflow plan result run_ID
hydra workflow plan explain ../compiled.json [--estimates ../estimates.json]
hydra workflow plan evaluate ../left.json ../right.json [--estimates ../estimates.json]
hydra workflow plan observed run_ID > ../estimates.json
hydra workflow plan decision record HEAD --select ../left.json 'reason' --reject ../right.json 'reason'
hydra workflow plan decision show HEAD DECISION_ID --json
hydra workflow plan expand HEAD --run run_ID --proposal ../expansion.json   # version N+1 of a finished run
hydra workflow plan expand HEAD --run run_ID --json                         # the chain, bounds and claim states

# Parallel safety and guarded integration
hydra claim add feature-x --path 'lib/*' --access write --reason refactor --expires-at 1790000000
hydra scope check feature-x --json
hydra collision feature-x feature-y --json
hydra resource allocate feature-x --port http=3000-3999
hydra gate run feature-x --name acceptance -- make test
hydra context create feature-x --diff --history 5
hydra sync feature-x --from main --gate acceptance --dry-run
hydra land feature-x --into main --gate acceptance --dry-run
hydra integrate release-group --base main --target main --dry-run
hydra integrate release-group --base main --target main --execute --gate 'make test'
hydra integrate train release-group --base main --target main --execute --gate 'make test'
hydra integrate status run_ID
hydra integrate resume run_ID
hydra integrate approve run_ID --by reviewer
hydra integrate promote run_ID       # local promotion; never pushes
hydra integrate cleanup run_ID --apply
hydra du
hydra gc --policy orphaned --dry-run   # leftover head_<id> worktrees whose head record is gone
hydra gc --policy orphaned --apply --path /path/to/head_ID   # remove one; dirty needs --include-dirty
hydra worktree doctor status

# System
hydra init --profile claude --trust      # host-local registration; source tree unchanged
hydra init --write-shared-config         # opt-in committed .hydra/config.yml
hydra agent list
hydra capabilities --json
hydra state verify
hydra events tail
hydra regenerate   # restore sessions after restart
hydra status       # per-head health
hydra status --json # JSON output
hydra doctor       # install, dependencies, and first-run readiness
hydra doctor --fix-permissions # remove group/other write from your own Hydra state
hydra snapshot     # canonical state JSON

# Dashboard & TUI
hydra dashboard                                    # multi-session overview
hydra tui                                          # native mission control
hydra tui --location remote                        # the same, opened on remote work (L cycles the filter)
hydra tui --capabilities                           # native TUI availability diagnostics
```

The control centre shows local and remote work together: heads on registered
remote hosts (`host/branch`) and remote tasks are rows of the same Work list,
with the host and the age of the observation they come from. `L` filters by
location, `a` talks to a local or remote agent, `x` removes a local head or
interrupts a remote agent, and remote rows whose observation is stale,
retained from a host that stopped answering, or unknown refuse every action.
See [fleet](FLEET.md#remote-work-in-the-control-centre).

## Launching heads and attaching

An interactive `hydra spawn` creates the head and leaves you in your current
terminal. It prints a short context block (branch, agent, worktree location, tmux
session) with the two next actions: `hydra tui` to follow the head in the control
centre, or `hydra switch <branch>` to attach to its terminal. Pass `--attach` to
take over the terminal immediately instead; this is the expert path and is never
the default. `HYDRA_NO_SWITCH=1` still creates the head without attaching and
overrides `--attach`. Non-terminal invocations (pipes, automation) and `--headless`
heads keep their existing messages and never attach.

An interactive head whose tmux session is gone (for example after a reboot) keeps
its worktree and files. `hydra resume --terminal <branch>` restarts only its
terminal: it requires the recorded worktree, never creates, resets or cleans it,
and starts what the head's profile resumes (Codex `resume --last`, a shell for
`none`). It refuses a headless head, a head whose terminal is still live, and a
head whose worktree is missing. Opening such a head from Work in `hydra tui`
(`a`) runs exactly this command and then attaches.

Durable head state outlives `hydra kill`, so `hydra spawn` and `hydra spawn --dry-run`
both refuse a branch whose head still exists and name the way forward: `hydra resume
<branch>` (or `hydra spawn <branch> --resume`, which takes the same resume path and
ignores spawn-only options such as `--prompt`) or a new branch name. A live head is
never given a second execution owner; `--resume` on a branch without a head simply
spawns it.

Attention results are immutable run/step/attempt evidence. A sealed result remains
inspectable when its execution head is no longer live; missing recorded head or
instance identity is reported as `identity_provenance: not_recorded` and never
grants attachment or action authority.

`hydra workflow review PROJECT RUN STEP ATTEMPT REVISION` returns a read-only
JSON review of the selected attempt. `REVISION` is the SHA-256 of its attention
revision. For an exact native selection, both `review` (JSON) and `review-data`
(framed text) accept `KIND PROJECT HOST TASK RUN STEP ATTEMPT HEAD INSTANCE
REQUEST BINDING REVISION_SHA256 IDENTITY_SHA256`; copy those fields from
`workflow attention-data`, using `-` for absent fields. The requested identity
and revision remain separate from the observed revision and computed readiness.

Review checks retained recipe, Git blob data hashes, graph, resource scalars,
sealed artifacts, and any accepted compiled plan and verification reports.
Historical inspection does not require the original recipe path or current
checkout HEAD. A planless base commit is recorded provenance; review does not
independently verify its source contents. A current approval reports `pending`,
its request state and evidence path, and explicit approve/reject argv with the
project working directory. Stale or expired context revokes those decision
routes. Opening review never records a decision; `accepted` remains false.

An optional final `REFERENCES_JSON` argument contains up to 16 objects with
`kind` (`transcript`, `log`, or `pr`) and `locator` (an absolute local path or
HTTP(S) URL). Local regular files get a bounded 4096-byte preview; URLs remain
supplied and unopened. References do not establish result readiness.

## Agent profiles and inputs

`--profile` selects an agent; `--no-agent` selects a plain shell. `spawn --headless`
creates a terminal-free workspace head (use `hydra exec --branch <branch> -- ...`
to run a command). Interactive
profiles include `agy` (Antigravity), `cursor` (Cursor Agent), `opencode`, `claude`,
and `codex`, plus launch-only integrations. Headless execution also supports `pi`.
See the complete profile and execution contract in [Contracts](CONTRACTS.md). `exec` runs a
command through Hydra's supervision and records its result. `send` queues steering
in the head's inbox, and `recv` reads it from that head. Queuing a message does not
prove the agent consumed it. Provider safe-point delivery requires the capability
and receipt described in [Contracts](CONTRACTS.md).

| Profile | Headless executable and mode | Interactive launch |
| --- | --- | --- |
| `agy` | `agy`, print/stream JSON | `agy` prompt mode |
| `cursor` | `cursor-agent --print --trust`, stream JSON | `cursor-agent` positional prompt |
| `opencode` | `opencode run --format json` | `opencode --prompt` |
| `claude` | `claude --print`, stream JSON | `claude` positional prompt |
| `codex` | `codex exec --json`, stdin prompt | `codex` positional prompt; interactive `resume --last` |
| `pi` | `pi --print --mode json` | Headless only; use a custom launch profile for an interactive head |
| `copilot`, `aider`, `gemini` | Launch-only integrations | Matching executable, no declared delivery contract |

Use `hydra agent list`, `hydra agent contract NAME`, and `hydra agent probe NAME` to
inspect availability. Resolution is explicit CLI profile, project default, default for every project,
one detected built-in executable, or `none`; multiple detected agents require an
explicit choice. Import custom declarations with `hydra agent import NAME adapter.json`.
Imports cannot replace reserved built-in names. Headless `exec --resume-run RUN_ID`
requires the exact successful recorded session, head, instance, worktree, and profile;
it never selects the provider's latest session. Interactive Codex restore is the
separate cwd-scoped `resume --last` convenience.

### Default agents

```sh
hydra agent default                     # what is set
hydra agent default claude              # new heads, in every project on this computer
hydra agent default --steps codex       # the agent steps of plans
hydra agent default codex --project     # only this project; it goes before the other
hydra agent default off --project       # back to the default for every project
```

An agent chosen for one task, with `--profile` or under New task, does not change these.
`hydra init --profile <name>` sets this project's default for new heads. Without a default
for steps, the agent that wrote a plan also does its steps. A step can always name another
one with `profile`, when the [plan policy](workflows.md#objective-planning) allows it; the
default for steps is always allowed. If it is also the policy's reviewer it is not used,
since a reviewer never writes the work. Defaults belong to this computer, and only you can
change them, not an agent in a head.

### Agents outside PATH

A built-in profile's executable (`claude`, `codex`, `cursor-agent`, `agy`,
`opencode`, `pi`, ...) resolves from PATH first, then from a location you
recorded. Provider installers usually write to `~/.local/bin`, which a
non-interactive SSH session's PATH often omits, so a fleet receiver would
otherwise report the agent as missing.

```sh
hydra agent locate                  # status per agent: on_path, recorded, found_off_path, ambiguous, missing
hydra agent locate --json           # agent-inventory schema 1
hydra agent locate --record claude ~/.local/bin/claude
hydra agent locate --forget claude
```

`locate` searches PATH plus `~/.local/bin`, `~/bin`, `~/.claude/local`,
`~/.opencode/bin`, `~/.pi/agent/bin`, `~/.npm-global/bin`, `~/.bun/bin`,
`~/.volta/bin`, `~/.local/share/pnpm`, `~/.cargo/bin`, `~/.local/share/mise/shims`,
`~/.asdf/shims`, `~/.nvm/versions/node/*/bin` (several versions are `ambiguous`),
`/usr/local/bin`, `/opt/homebrew/bin`, `/home/linuxbrew/.linuxbrew/bin` and `/snap/bin`.
It never sources a login shell and runs only `--version` of candidates it could
record. A record is a private scalar file,
`$HYDRA_HOME/agents/locations/EXECUTABLE` (0600 in a 0700 directory whatever the
umask), keyed by executable rather than profile. Hydra accepts and uses a record only
when the path is absolute, its file name equals the executable, it is an executable
file (a symlink keeps its invoked name), the entry and its target belong to you or
root, and the target is not group- or world-writable. A record never shadows PATH
and cannot create a profile: custom profiles still cannot reuse built-in names.
`spawn`, `agent list/show/doctor`, headless `exec --profile` and `agent probe` share
this resolution, and headless runs execute the probed absolute path.
`hydra fleet auth login HOST --agent A` resolves the remote executable the same way
and waits for the provider's sign-in to finish.

Headless Cursor passes `--trust` so Cursor Agent accepts each fresh head worktree;
it only skips Cursor's workspace prompt and never auto-approves commands (`--force`).

`exec --profile` starts an agent with its own permission settings. A headless agent can
ask nobody, so on default settings Codex is read-only and Claude Code refuses to write.
`--unattended` lets it edit and run commands without asking and keeps its own guard on:

| Profile | What `--unattended` adds |
| --- | --- |
| `codex` | `--sandbox workspace-write`: writes stay in the worktree and temporary directories, and commands have no network unless your Codex configuration allows it |
| `claude` | `--permission-mode auto`: a classifier refuses risky actions. Where auto mode is not available, Claude Code starts in its manual mode and refuses to write |
| `cursor` | `--auto-review`: a classifier refuses risky actions (not tried with a signed-in Cursor) |
| `agy`, `opencode`, `pi` | nothing: they work headless by default |

Imported profiles get nothing added; put the options in their `argv`. The receipt lists
what was added as `permission_options`. Steps of an approved plan always run this way.

A failed headless run keeps a 4096-byte, character-safe excerpt of provider stderr
and of stdout the adapter could not decode in its receipt's `diagnostic` field; see
[Contracts](CONTRACTS.md#profiles-tasks-adapters-and-scopes).
Provider status reported by a headless run is a heuristic: Hydra records only
changes, and when the project state is too busy to record one (for example many
heads finishing together) the run continues and its receipt's
`diagnostic.observation` says why and which status, if any, was never recorded.

A declared `done` outcome is separate from verification: use `exec` or a named
`gate` to record whether a command passed, then review before integration.

For plan/policy authoring, scope review, report formats and disposable examples,
see [workflows](workflows.md). An accepted digest binds execution
scope; it does not establish that a natural-language objective was interpreted
correctly. Inspect the final deliverable and its checks.

## Fleet discovery sources and revocation

`hydra fleet discover` and `hydra fleet qualify` take explicit selections only.
Besides `--ssh ALIAS` and `--inventory FILE --select NAME`, an opt-in live source
reads the operator's own inventory through its normal client or files:

```sh
hydra fleet discover --source ssh-config --diff --json            # ~/.ssh/config Host names
hydra fleet discover --source ansible-inventory:/etc/ansible/hosts --json
hydra fleet discover --source dns-sd --json                       # avahi-browse, or unavailable
hydra fleet qualify --source ssh-config --select build --require list
```

Each report names the scope the records belong to, the cache age, and the
added/removed/changed/conflicting records against the previous private snapshot.
A missing file or client, a timeout, partial output, a conflicting identity or a
revoked identity is reported and never widens the selection. Credentials found in
an inventory are counted and dropped.

```sh
hydra fleet enroll status --input enrollment.json --json   # read-only per-host progress
```

`enroll status` lists an intent's reviewed hosts with what `enroll apply` recorded
for each (`not_started`, `enrolled`, `outcome_unknown`, `revoked`, ...) without
connecting or writing anything. The control centre's onboarding view (`O` on Hosts)
shows the same records.

```sh
hydra fleet revoke transport build --reason "host key rotated"
hydra fleet revoke candidate cand_6275696c64 --reason "retired"
hydra fleet revoke list --json
```

A revocation is final for that identity, keeps who/when/reason and the superseded
binding, blocks new operations and pending enrollment intents, and never cancels a
task, uninstalls a package, deletes remote state or edits `known_hosts`. See
[fleet](FLEET.md#discover-qualify-and-enroll-hosts) and
[revocation](FLEET.md#revoke-decisions).

## Expert terminal utilities

These operate on tmux panes and terminal activity. `broadcast` does not provide
`exec`'s command-result contract, and terminal inactivity does not establish task
completion. Use them for interactive terminal work rather than workflow gates.

```sh
hydra broadcast -g backend "git status" # type text into the group's target panes
hydra wait-idle -g backend -s 10        # wait for ten seconds of terminal inactivity
```

## Pools and schedules

A pool is a file-backed queue of tasks that run through the ordinary
`hydra workflow run` and `hydra exec` commands. Bounds are sealed when the
pool is created; tasks become claimable once their expansion is sealed.

```sh
hydra pool create review --max-outstanding 2 --max-tasks 32   # seal the bounds
hydra pool add review --workflow review-change                 # queue a workflow
hydra pool add review --exec feature-x --idempotent --retry 1 -- make test
hydra pool seal review                                         # freeze membership
hydra pool run review --worker laptop                          # claim, run, report
hydra pool status review --json                                # inspect the record
hydra pool cancel review                                       # stop queued and claimed work
```

A worker that dies leaves a stale claim. The next `claim` or `run` reconciles
it from evidence: a recorded workflow run decides, an idempotent task with
budget is re-queued, and anything else waits as `recovery-required` for
`hydra pool complete review <task> --by you --outcome succeeded|failed|retry`.
Expert workers call `hydra pool claim review --worker w --owner-pid $$` and
`hydra pool complete review <task> --token <token> --outcome succeeded`
themselves; a token that no longer matches is refused as `stale_owner`.

A schedule starts work from a timer of your computer: launchd on macOS, a systemd user
timer or crontab on Linux. `hydra schedule install` sets it up, or you install the entry
that Hydra prints. Hydra runs no daemon.

```sh
hydra schedule add nightly --every 1d --workflow review-change   # prints the timer entry
hydra schedule install nightly                                   # set up the timer; or add --install
hydra schedule uninstall nightly                                 # take the timer away, keep the schedule
hydra schedule add inbox --every 15m --pool review --workflow review-change
hydra schedule add drain --every 15m --pool review               # worker loop by timer
hydra schedule status nightly --format systemd                   # reprint the units
hydra schedule run-now nightly                                   # fire this slot by hand
hydra schedule remove nightly                                    # also removes a timer Hydra installed
```

The entry keeps the `PATH` of the terminal where you ran `add` or `install`, so that it
finds tmux and your agents. Run `install` again after you move them. Timers do not run
while the computer sleeps, and a systemd user timer stops when you log out unless you run
`loginctl enable-linger`.

Each firing is `hydra schedule run-now <name>` with the current slot as its
dedup token, so a double timer fire or a manual run in the same slot submits
once. Missed slots are skipped by default; `--missed catch-up --catch-up-limit
N` fires the newest N missed slots. `--reboot-recovery` adds the `@reboot`,
`Persistent=true` or `RunAtLoad` entry; it starts a new firing after a
restart and never replays work that was in flight. See
[workflows](workflows.md#pools-and-schedules) for the owner contract.

## Wakes

A wake starts an agent when something happens outside Hydra, or now and then to check
something. [Wakes](wakes.md) describes the sources, the event format and the limits.

```sh
hydra wake add triage --github all --every 10m --install --do 'Review it.'
hydra wake add jira --check './jira-events.sh' --every 15m --install --do 'Propose a plan.'
hydra wake add stale --every 1d --install --do 'Look for branches nobody works on.'
hydra wake send alerts --id 4711 --title 'Error rate above 5%'
hydra wake status triage                 # events that started an agent, wait for a place or failed
hydra wake retry triage issue-12         # try a failed one again
hydra wake remove triage
```

## Standing goals

A standing goal is something that has to stay true of the project. Hydra measures it on
a timer and starts an agent when it fails. See
[standing goals](workflows.md#standing-goals).

```sh
hydra goal add health health.json --every 1h --install
hydra goal status health
hydra goal check health                  # measure now
hydra goal remove health
```

## Shell completions

```sh
# Bash
hydra completion bash >> ~/.bashrc

# Zsh: ensure this directory is on fpath before compinit
mkdir -p ~/.zsh/completions
hydra completion zsh > ~/.zsh/completions/_hydra

# Fish
mkdir -p ~/.config/fish/completions
hydra completion fish > ~/.config/fish/completions/hydra.fish
```

## When an agent needs you

A terminal looks the same whether its agent works or has stopped at a question.
Most agents can say which, so for a head that runs one of
[these](#which-agents-report-it) Hydra shows:

- **needs you**: it asks for permission or has a question. The head is under
  Decisions in Inbox with the question or the tool, and `needs you` in Work and
  `hydra list`.
- **your turn**: it finished its turn, or you stopped it, and it does nothing until
  you write to it. The head is under Agents in Inbox until it reports an outcome.

You can answer Claude Code without opening its terminal. In Inbox, select the agent and
read what it asks beside the list; then:

- `Y` allows what it asks permission for, once, and `N` refuses it. A refusal can
  carry what to do instead: the agent goes on with that. Without it the agent stops,
  as it does when you choose No in its terminal.
- `a` answers its questions, by an option's number or in your own words, or writes the
  next message to an agent that finished its turn.

The command does the same, from another terminal or a script:

```sh
hydra reply feature-x                         # what it asks, and how to answer
hydra reply feature-x --allow
hydra reply feature-x --deny -- "Use make check instead"
hydra reply feature-x --answer 2 --answer 1,3 # one for each question, in order
hydra reply feature-x -- "Now open a pull request"
```

An answer reaches only the question it was written for. If the agent was answered in
its terminal, stopped or asks something else by then, Hydra sends nothing and says
so. In a script, pass the wait ID that `hydra reply feature-x` prints with
`--wait ID`, so that the question you read is the one you answer.

Claude Code tells Hydra about a permission you gave in its terminal only when the tool
has finished. While that tool runs, a reply is still handed over but changes nothing:
the first answer holds. So `hydra reply` and Inbox say that your answer was sent, not
that the agent obeyed it; to stop a command that runs, open the terminal.

Some waits can only be answered in the terminal, where `o` in Inbox takes you:

- every agent other than Claude Code;
- a permission that a subagent asks for, because Claude Code shows that
  prompt only once Hydra stops waiting for an answer;
- a request too long to show (128 KiB);
- an agent that was started before this version, until it is resumed.

A message to a finished turn is typed into the agent's prompt, so Hydra sends it only
while that prompt is empty: a draft you left there stays as it is. A message that
starts with `/` or `!` is refused, because the agent would run it as a command.

`s` puts the item away until the agent's next wait. `hydra lifecycle <branch>` prints
the question too, and `hydra list --json` has it as `waiting`. Heads on other hosts show
and answer their waits the same way.

To be told outside Hydra, turn on a notification (off by default, for this
repository, at most one a minute for each head):

```sh
hydra notify enable lifecycle.waiting        # an agent needs you
hydra notify enable lifecycle.turn-ended     # an agent finished its turn
hydra notify test desktop
```

The notification names the branch and what it needs, never the command or question.

### Alerts on your phone

```sh
hydra notify phone on      # prints the address to subscribe to
hydra notify test phone
hydra notify phone         # what is set, and why the last alert failed if it did
hydra notify phone off     # keeps the address for the next time
```

This is one setting for the agents of every project on this computer; in the control
centre it is under Settings. Alerts go through [ntfy](https://ntfy.sh): install its app on your phone (iPhone or Android)
and subscribe to the address that `on` prints. When an agent asks something and nobody
has answered for 20 seconds, wherever, your phone gets an alert. An agent that you answer
sooner at your computer sends none.

- An alert holds the project, the branch and what the agent needs, never the command or
  the question. It passes through the ntfy server and your phone maker's service, and
  whoever knows the address can read it, so Hydra makes one that nobody can guess.
- `--after SECONDS` changes how long an agent waits first, `--turns yes` adds an alert when
  an agent finished its turn, and `--new` makes a new address.
- To use a server of your own, give its topic: `hydra notify phone on
  https://ntfy.example.org/hydra`, with `--token-stdin` when it wants an access token.
- `--command PROGRAM` sends alerts with a program of yours, which is given a title and a
  text, for any other service.
- It needs `curl`, and works for the agents [listed below](#which-agents-report-it). A
  computer that sleeps sends its alerts when it wakes. On another host, turn it on there.

### Answer from your phone

`hydra phone` serves a page to your phone with every agent that waits for you, in any
project on this computer. There you allow or refuse, answer a question, write the next
message, or look at the agent's terminal first. The page reaches your phone through
[Tailscale](https://tailscale.com), a private network between your own devices, so install
that on both and sign in as the same user.

```sh
hydra phone start          # says what is left to do
tailscale serve --bg http://127.0.0.1:4750   # once: carries the page to your devices
hydra phone pair           # shows the address and a code to type on the phone
hydra phone                # where the page is, and the paired phones
hydra phone remove iphone  # a lost phone gets nothing more
hydra phone stop
```

With [alerts](#alerts-on-your-phone) on too, a tap on an alert opens the page. The address
of the page then passes through the ntfy server, but only your own devices can open it.

- The page listens to this computer only. Through Tailscale it answers only you, not other
  users of your tailnet, and only a phone that you paired. A code works once, for 10 minutes.
- A phone can do what is described above and nothing else: it cannot start agents or run
  commands. An answer belongs to the question it was given for, and one that comes too late
  reaches nobody. But whoever holds a paired phone can allow what an agent asks for, and
  tell it what to do.
- It answers what `hydra reply` can answer: Claude Code for now. Other agents that wait are
  shown, to be answered in their terminal.
- It runs until you stop it or the computer restarts, and needs the computer awake.
  Start it again with `hydra phone start`; phones stay paired.
- `--port N` listens elsewhere, for `tailscale serve` too. `--url https://HOST` is for a proxy of
  your own instead of Tailscale, which must pass the `Host` header on; then only pairing
  protects the page, so do not put it on the open internet. `--url tailscale` goes back.

### Which agents report it

Hydra only uses what an agent says itself. It never guesses from the text on the
screen, so an agent that says nothing shows as `running` while it waits.

| Agent | How it reports | What the head shows |
|---|---|---|
| Claude Code 2.1.0 or newer | hooks | the question, or the tool and its command |
| OpenCode | a plugin | the question, or the tool and its command |
| Antigravity (`agy`) 1.4.0 or newer | status reports in its output | the question or the command; also sign-in and trusting a folder |
| Codex | status reports in its output | that it needs you, without the question; also trusting a folder |
| GitHub Copilot | status reports in its output | that it needs you, without the question |
| Gemini CLI | its window title | that it needs you, without the question; a question reads as a permission |
| A custom profile | status reports, if its agent sends them | what the agent sends |
| Cursor, aider | nothing reliable | always `running` |

Tested with Claude Code 2.1.358, OpenCode 1.19.6, agy 1.6.4, Codex 0.180.0, Copilot
1.0.129 and Gemini CLI 0.74.1. An older version that does not report yet shows as
`running`. Cursor has no event for its approval prompt, and aider's notification
command cannot tell a question from a finished turn or say that you answered.

How it works: `hydra spawn` and `hydra resume` start Claude Code with
`--settings <file>`, a file of the instance that only adds hooks, and OpenCode with
one more plugin in `OPENCODE_CONFIG_CONTENT`. They run beside your own hooks and
plugins, and your settings are neither read nor changed. For the other agents tmux
hands Hydra a copy of the pane's output (`tmux pipe-pane`); Hydra reads the status
reports (OSC 7501) or titles in it and keeps nothing else. `agy` is started with
`AGY_CLI_OSC7501=on`. Set `HYDRA_NO_AGENT_HOOKS=1` to turn all of this off.

Limits:

- A tool you approved in Claude Code stays `needs you` until it finishes, because
  Claude Code reports nothing when you answer. The other agents report it at once.
  One that you refused with a remark stays until the agent's turn ends.
- Whether to trust a folder, asked before the agent starts working, is reported by
  Codex and `agy` only.
- Heads started before this version show as `running` while they wait.
- If your own Claude Code settings contain `disableAllHooks`, these hooks are off as
  well. If you set `OPENCODE_CONFIG_CONTENT` or `AGY_CLI_OSC7501` yourself, Hydra
  leaves it as it is. Gemini CLI says nothing with its window title turned off.
- A tmux pane has one pipe: your own `tmux pipe-pane` on the agent's pane ends these
  reports.

## Pull requests

When a head's branch has an open pull request on GitHub, Hydra shows its checks and
review, and helps its agent finish it. It needs [`gh`](https://cli.github.com/), signed
in. A pull request the agent opened itself is found by the head's branch once the branch
was pushed; one opened with `hydra pr` is known already.

- **Work** shows the state beside the head: `PR 12 2 checks failed`.
- **Inbox** lists what is new: failed checks under Failed, comments under Decisions.
  `r` shows exactly what the agent would get, `F` sends it, `s` puts it away. What you
  sent is not listed again; a check that fails again, a new comment and an edited one are.
- A failed GitHub Actions check comes with the end of its log.

`F` works for Claude Code, when its turn is over. In any other case, such as another agent
or an open permission prompt, nothing is sent, Hydra says why, and the item stays.

Merging stays with you: Hydra has no command for it and tells the agent not to do it.

Comments are text by other people, and an agent may act on what it reads. So:

- Comments by people of the repository (owner, members, collaborators) are one item.
  Comments by anyone else, and by bots, are another, and `F` asks before it sends them.
- Every quoted line starts with `| `, and the agent is told that quotes are not
  instructions from you. This lowers the risk. It does not remove it: read what you send.
- Comments hidden from readers on GitHub, control characters and invisible characters are
  left out. Resolved threads and minimised comments are not listed.

```sh
hydra pr feature-x --refresh                    # read GitHub now and show the result
hydra pr --refresh --all                        # for every head
hydra pr feature-x --status --json              # what was read last
hydra pr feature-x --feedback --group checks    # print what --send would send
hydra pr feature-x --send --group checks        # or review, or outside
hydra pr feature-x --seen --group review        # put away; --unseen takes it back
```

The control centre asks GitHub once a minute, and only while some head has a pull request
or a pushed branch. Set `HYDRA_PR_REFRESH_SECONDS` to change that, `0` for never.

Limits: only heads on this machine; the newest 50 threads, 30 reviews and 50 comments, and
the first 100 checks. A reply your agent posts with your account counts as your comment,
unless it carries Claude Code's footer.

## Layouts

- `default`: Single full-screen pane
- `dev`: Two panes (editor ~70% left, terminal right)
- `full`: Three panes (editor top-left, terminal top-right, logs bottom)
- Cycle in-session with `hydra cycle-layout`.

## Configuration

### Environment Variables

| Variable | Description |
|----------|-------------|
| `HYDRA_NO_SWITCH` | Set to `1` to never attach on spawn, even with `--attach` (demos, automation) |
| `HYDRA_HOME` | Runtime dir (default `~/.hydra`) |
| `HYDRA_PR_REFRESH_SECONDS` | How often the control centre reads [pull requests](#pull-requests) from GitHub (default 60, `0` for never) |
| `HYDRA_NO_AGENT_HOOKS` | Set to `1` to start agents without what makes them report [when they need you](#when-an-agent-needs-you) |
| `HYDRA_DASHBOARD_PANES_PER_SESSION` | `1`, `N`, or `all` |
| `HYDRA_SKIP_AI` | Non-interactive shell-only default; `spawn --no-agent` is explicit |
| `HYDRA_DASHBOARD_NO_ATTACH` | Create dashboard without attaching |
| `HYDRA_NONINTERACTIVE` | Skip all confirmation prompts (for CI/automation) |
| `HYDRA_ALLOW_ADVANCED_REFS` | Relax branch charset validation (use with care) |
| `HYDRA_DISABLE_YAML` | Disable YAML config parsing |
| `HYDRA_CORE` | `hydra-core` executable to use for token usage and statistics instead of the one installed beside the CLI |
| `HYDRA_TUI_BIN` | Explicit optional `hydra-tui` executable for qualification |
| `HYDRA_TUI_THEME`, `HYDRA_TUI_MOTION` | Colours (`dark`, `light` or `terminal`) and `off` for a still screen; like `HYDRA_PR_REFRESH_SECONDS`, each goes before what [Settings](#settings) saved |
| `HYDRA_TUI_KEYS` | Keys file for the native TUI instead of `$HYDRA_HOME/tui/keys.conf` (see [TUI keys](#tui-keys)) |

Per-head profile, task, identity, worktree path, instance, and lifecycle event are
stored in project-scoped state v2. The durable state, security, out-of-band
execution, provenance, and parallel coordination rules are in
[Contracts](CONTRACTS.md) and [workflows](workflows.md). Native dispatch, terminal safety,
keymaps, accessibility, and recovery are documented in
the native helpers.

Supported systems and upgrade policy are in the root README and [Contracts](CONTRACTS.md).
Files that Hydra 1.x left in `$HYDRA_HOME` are ignored;
[Contracts](CONTRACTS.md#durable-state-v2) names them.

### TUI keys

While you type to an attached agent every key goes to the agent, except Hydra's
own chords. A chord is one to four keys pressed in order. `Ctrl-]` alone leaves
agent input; the other commands follow `Ctrl-\`:

| Action | Default chords | Effect |
|--------|----------------|--------|
| `terminal.leave` | `ctrl+]`, `ctrl+\ tab` | Leave input: keys go to Hydra, the view stays open |
| `terminal.close` | `ctrl+\ x` | Close the view; the agent keeps running (`a` reopens it) |
| `terminal.next` | `ctrl+\ n` | Next open agent view |
| `terminal.reconnect` | `ctrl+\ r` | Reattach a disconnected client |
| `terminal.history` | `ctrl+\ [` | The agent's tmux history (PgUp/PgDn; `q` returns) |
| `terminal.live` | `ctrl+\ ]` | Back to live output |
| `terminal.literal` | `ctrl+\ ctrl+\`, `ctrl+\ ctrl+]` | Send the chord's last key to the agent |
| `app.quit` | `ctrl+\ q` | Quit Hydra; agents keep running |
| `screen.work` ... `screen.stats` | `ctrl+\ 1` ... `ctrl+\ 4` | Work, Inbox, Hosts, Stats |
| `view.statistics` | `ctrl+\ D` | Stats |
| `workspace.layout.conversation` | `ctrl+\ A` | Work's Details page |
| `workspace.layout.plan` | `ctrl+\ B` | Work's Plan page |
| `workspace.layout.monitor` | `ctrl+\ C` | Work's Run page |
| `workspace.zoom` | `ctrl+\ z` | Zoom the focused pane |
| `workspace.split` | `ctrl+\ S` | Two agents side by side |

After the first key of a chord the status line shows the chord so far and what
may follow (`Ctrl-\ ...  Tab leave input / x close view / ...`). A key that completes
nothing is named (`Ctrl-\ k is not bound`) and the whole chord is dropped: no part
of it reaches the agent. Letters match by case, so `ctrl+\ D` and `ctrl+\ d` differ.
Chords that start with a Ctrl key also work when no agent pane holds input, from
every view; other chords work only while you type to the agent. Hints, notices and
`?` help always name the chords in effect.

`Ctrl-B` is not Hydra's: it reaches the agent, so the tmux the agent runs in
answers its usual prefix. `Ctrl-\` and `Ctrl-]` are single control bytes that
terminals send without special settings; a shell normally turns `Ctrl-\` into a quit
signal for the running program, and Hydra takes the key before that happens. The
two `terminal.literal` chords type either key to the agent. On a keyboard layout
where `\` or `]` needs AltGr, choose other keys.

Every other key of the control centre is a binding of the same table, named by
screen: `output.*` (a command's output), `help.*`, `review.*` and `inbox.*`,
`statistics.*`, `hosts.*`, `setup.*` (a host's setup), `onboarding.*` (the
Onboarding page), `heads.*`, `head.*`, `workspace.*`, `work.*`, `workflows.*`
(the Run page), `settings.*`, `plan.*`, `run.*`, `task.new`, `view.*`, `views.*` and `app.*`. The footer
and `?` help are generated from it, so they always name the keys in effect.
The table holds
only actions that do something: the names of earlier releases whose job moved
(`statistics.page`, `workspace.attach`, `heads.attach`, `remote.approve`,
`views.next`, `view.5` to `view.9`, `view.workspace` and the like, which `--print-keys` used to
mark "no longer used") are gone. A keys file that still names one starts with a
notice that names the first such line and the action to use instead, for
example `keys.conf line 12: statistics.page was removed; use
statistics.page-previous and statistics.page-next (and 3 more removed actions;
--print-keys lists the current ones); other lines applied`. Delete those lines
(or start again from `hydra tui --print-keys`) to clear it.

To change the keys, write a keys file at `$HYDRA_HOME/tui/keys.conf` (default
`~/.hydra/tui/keys.conf`), or name one in `HYDRA_TUI_KEYS`. `hydra tui --print-keys`
prints the keys in effect in the file's own syntax, so this is a valid start:

```sh
mkdir -p ~/.hydra/tui && hydra tui --print-keys > ~/.hydra/tui/keys.conf
```

- One `action = chord[, chord]` per line, at most two chords per action; `none`
  unbinds the action; `#` starts a comment; actions a file does not name keep
  their defaults.
- A chord's keys are separated by spaces. A key is a single character, written as
  typed (`D` is Shift-d), or a name: `tab`, `enter`, `esc`, `space`, `backspace`,
  `delete`, `insert`, `up`, `down`, `left`, `right`, `home`, `end`, `pageup`,
  `pagedown`, `f1` to `f12`, and `comma`, `hash`, `plus`, `minus` for those characters.
- Modifiers are `ctrl`, `alt` and `shift`, joined with `+` (or `-`): `ctrl+]`,
  `alt+enter`, `shift+tab`, `ctrl+alt+x`. A terminal sends some combinations as
  another key, and they are read that way: `ctrl+i` is `tab`, `ctrl+m` is `enter`,
  `ctrl+[` is `esc`; `ctrl+B` is `ctrl+b`.
- Two actions that are live in the same place (one screen's focused pane, a
  dialog, typing to an agent) cannot share a chord, and there a chord cannot be
  the beginning of another; the same key may mean different things on different
  screens (`x` removes a head in Work and a leftover worktree in Inbox).
  The agent-input chords are live everywhere, so no screen key may start one.
- `terminal.leave` cannot be unbound: without it input could never return to Hydra.

A keys file never stops Hydra from starting. A line it cannot read keeps that
action's default while the other lines apply; conflicting chords put every key back
to its default. Either way a notice (and the `?` help) names the file, the line and
the reason. `hydra tui --print-keys` reports the same on stderr and exits 1, so it
also checks a file. This file brings back the `Ctrl-B` prefix of earlier releases:

```
terminal.leave = ctrl+b tab
terminal.close = ctrl+b x
terminal.next = ctrl+b n
terminal.reconnect = ctrl+b r
terminal.history = ctrl+b [
terminal.live = ctrl+b ]
terminal.literal = ctrl+b ctrl+b
app.quit = ctrl+b q
view.statistics = ctrl+b D
workspace.layout.conversation = ctrl+b A
workspace.layout.plan = ctrl+b B
workspace.layout.monitor = ctrl+b C
workspace.zoom = ctrl+b z
workspace.split = ctrl+b S
screen.work = ctrl+b 1
screen.inbox = ctrl+b 2
screen.hosts = ctrl+b 3
screen.stats = ctrl+b 4
```

With it `Ctrl-B` is Hydra's again: the agent's tmux receives its prefix only through
`ctrl+b ctrl+b`.

## Project registration and shared config

`hydra init` registers the repository on the current host only. Its identity,
default agent profile, worktree root, and trust decision live under the
repository's Git common directory (`.git/hydra/`), so the source tree and
`git status` stay unchanged. Rerunning `hydra init` keeps the stored profile and
worktree root unless you pass `--profile`, `--no-agent`, or `--worktree-root`.

Shared repository configuration is an explicit opt-in:
`hydra init --write-shared-config` previews and writes a commented
`.hydra/config.yml` template meant to be committed; `--force` replaces an
existing file. The template runs nothing by itself, and every host still has to
approve the exact content with `hydra init --trust` before setup commands,
startup commands, or repository workflows execute.

Hydra 2.5 and earlier kept the worktree root in `.hydra/local.yml`, and releases
up to 4.0.0 imported it. This release does not read that file. Where the host
already has a worktree root recorded, or `--worktree-root` gives one, the file
changes nothing and is ignored. Only where neither is the case does `hydra init`
exit 1, before it registers anything:

```
Error: .hydra/local.yml is a host-local record from Hydra 2.5 or earlier, which this release does not read
Next: run 'hydra init' with Hydra 4.0.0 first, which imports its worktree root, or delete the file
```

The file is never part of the approved configuration, tracked or not. The
`.hydra/config.yml` stub those releases generated (`version`, `profile`, an
empty `setup:`) is ordinary configuration now: `hydra init` keeps it, and it
needs `hydra init --trust` like any other configuration under `.hydra/`.

## YAML Config (optional)

Place `.hydra/config.yml` in the worktree or repo root to declare windows/panes and optional startup commands:

```yaml
windows:
  - name: editor
    panes:
      - cmd: nvim
      - cmd: bash
        split: v
  - name: server
    panes:
      - cmd: npm run dev
startup:
  - echo "Project ready"
```

- Repository-controlled setup is inert until its exact config hash is accepted with
  `hydra init --trust`; changing the file requires renewed trust.
- Windows, panes and `startup` are applied on spawn. `hydra regenerate` restores each head with a single terminal and runs none of them.
- A head with an agent keeps its first window for the agent, and your windows are added
  after it. Without an agent your first window takes that place.
- Minimal parser supports the fields above; values are plain strings.

## Hooks (optional)

Add `.hydra/` scripts to customize lifecycle:

- `hooks/pre-spawn`: runs before tmux session; env: `HYDRA_WORKTREE`, `HYDRA_BRANCH`.
- `hooks/layout`: override built‑in layouts; env: `HYDRA_SESSION`, `HYDRA_WORKTREE`.
- `startup`: one command per line; sent to the main pane after spawn.
- `hooks/post-spawn`: after layout/startup; env: `HYDRA_SESSION`, `HYDRA_WORKTREE`, `HYDRA_BRANCH`.

## Head session bootstrap

An interactive head receives `HYDRA_PROJECT_ID`, `HYDRA_HEAD_ID`,
`HYDRA_INSTANCE_ID`, `HYDRA_BRANCH`, `HYDRA_WORKTREE`, `HYDRA_STATE_DIR`, and
`HYDRA_TASK_FILE` without anything being typed into its shell or shell history:

- The values are set in the tmux session environment before the first pane
  starts (`new-session -e` on tmux 3.2 or newer; `set-environment` on 3.0/3.1),
  so every window and pane created later inherits them.
- The first pane runs a generated launcher, recorded at
  `<state-dir>/instances/<instance>/launcher`, which exports the same values,
  prints a short banner (`Hydra head <branch> · agent <profile> · repo <name>`
  plus a `hydra provenance` pointer), starts the agent by the absolute path that
  `hydra agent list` and `hydra provenance` report, and then execs your login
  shell so the pane stays usable after the agent exits. While the agent runs it
  owns the terminal: Ctrl-C reaches only the agent, and Ctrl-Z is ignored. When
  the agent exits, the launcher records its status and the time in
  `<state-dir>/instances/<instance>/agent-exit`, so the control centre's Details
  keep saying the agent exited after its line has scrolled away.
- Exact identities and paths stay out of the transcript; `hydra provenance
  <branch>` prints them, together with the launcher path. `hydra resume` uses
  the same mechanism with its resume recipe.
- `startup` lines and YAML `startup`, window, or pane entries are still typed
  keys. When such entries apply, the agent command is typed after them, exactly
  as before, so it keeps following those commands.

## Dashboard

- Shows panes from all heads in one tmux window; exits with `q` and restores everything.
- Collect more than one pane per head with `--panes-per-session <N|all>` or `HYDRA_DASHBOARD_PANES_PER_SESSION`.

## TUI

`hydra tui` is native mission control: the `hydra-tui` helper renders Hydra's
state and runs every action through the `hydra` command. There is no other interface
behind it. Without a qualified helper (missing, or built for another Hydra
version) `hydra tui` prints how to get one and exits with status 1; `hydra list`
and `hydra switch` work without it. If the helper exits with an unexpected status,
Hydra restores the terminal, reports that status on one line and returns it.

The source installer builds the native TUI automatically when a C99 toolchain is
available; `make build-tui` builds it in a checkout. Set `HYDRA_INSTALL_TUI=never`
for a compiler-free install without `hydra tui`.

```sh
hydra tui                  # native mission control
hydra tui --capabilities   # availability and observation diagnostics
```

### The screens

The control centre has five screens: **1 Work** (your heads, their agents,
plans and runs), **2 Inbox** (everything waiting for you), **3 Hosts** (this
machine and remote machines), **4 Stats** (head sessions and workflow runs) and
**5 Settings** (everything you can choose).
Every screen shares one frame: a top bar with the screens as numbered tabs
(Inbox carries how many items need you; the Settings tab shows from 100 columns) and a summary at the right (local and
remote heads counted apart, disconnected hosts, what is running), the screen
itself with titled rules over its panes, and a two-line footer: a status line
whose chip says how fresh the snapshot is (`live`, `stale`, remote stale) next
to the last notice, and the keys that apply to what is focused, generated from
the binding table. `?` lists every key of the place you are in, `:` searches
every action, and `hydra tui --print-keys` prints them all. The theme is dark by
default; `t` (or "Theme" in `:`) cycles dark, light and your terminal's colours
until you quit, Settings keeps one, and `--theme` and `--ascii` choose at start. Only changed cells are repainted, so
idle refreshes do not flicker.

The screen refreshes every two seconds. The number of uncommitted files is
counted for the selected head only, at once when you select it. Work done by
its agent or through Hydra shows at the next refresh; a file you change from
outside while the agent is silent can take about six seconds (`ctrl+r` counts
now).

`--view` opens a screen by name (`work`, `inbox`, `hosts`, `stats`, `settings`), or Work on
one of its pages: `detail` (Details) and `overview` (Run). The other names of
earlier releases were removed and are refused with the name to use: `heads` and
`workspace` are `work`, `coordination` is `detail`, `workflows` is `overview`,
`attention` and `recovery` are `inbox`, `statistics` is `stats`. Session states use plain words (`needs you`, `your turn`, `running`, `terminal gone`,
`stopped`, `unknown`); internal tokens stay behind `i` (technical details).

One interaction model applies everywhere Hydra has the keys:

| Key | Action |
|-----|--------|
| `1`-`5` | Work, Inbox, Hosts, Stats, Settings (`ctrl+\ 1`-`4` for the first four while typing to an agent) |
| `Tab` / `Shift-Tab` | Next / previous pane of this screen |
| `[` / `]` | Previous / next page of the focused pane (Work's side pane, Inbox's detail, Hosts and Onboarding, Stats' pages) |
| `Up` / `Down`, `j` / `k` | Select, or scroll a pane that scrolls; PgUp/PgDn page |
| `Enter` | Open or activate the selection, in Settings change it; it never approves, removes or runs anything |
| `Esc` | One step back: close the top dialog, clear the filter, give focus back to the list, return to the screen a jump came from; it never quits |
| `:` | Command list: everything the keys here can do, in words and naming what is selected, and the other Hydra commands (claims, approvals...). Type to search, Enter does it |
| `ctrl+r` | Read everything again now |
| `?`, `q` | Help for where you are, quit (agents keep running) |
| `t` | Theme |

Actions that change something ask first in a dialog whose default is Cancel:
`y` (or the named button) confirms, `n` or Esc cancels, and nothing is ever
typed to confirm except a new host key, which takes the word `yes`. A key that
does not apply to the selection is left out of the footer and help and does
nothing. A jump (`o` in Inbox, `g` in Stats, Enter on a host) opens another
screen on one thing; Esc there comes back. The screen letters of earlier
releases (`W`, `I`, `H`, `D`) still open Work, Inbox, Hosts and Stats for this
release, as jumps, with a toast naming the number to use; `?` lists them as old
keys.

### Work

Work is the list of heads beside the selected head's conversation and a side
pane with its pages: **Details**, **Plan** (when the head has a plan),
**Run** (when a run is selected or the head belongs to one) and **Epic** (when
the head belongs to an [epic](workflows.md#epics)). From 120 columns
the three sit side by side; narrower, the conversation and the side pane share
one pane whose pages begin with Conversation; below 70 columns (or 12 rows) one
pane fills the screen and Tab changes it. A `WHERE` column names the machine
from 95 columns. The list's rule names a location filter while one is set.

A selected run takes the wide pane in the centre: its page changes places with
the conversation, which shows the step's head beside it. Tab goes through the
panes from left to right as they stand. From 120 columns, when every row has
room for two lines, the second line of a row says which agent it is and what it
is doing, and for a run which step works and how far the run is.

The Epic page shows how far the epic is and the graph of its parts: which can
run side by side, which wait for which, and the state of each. When the epic
has [criteria for its goal](workflows.md#measuring-the-goal), the first line also
says how many of them pass. Below it stands
one part with what comes next for it: the one you select, or until then the one
that needs you. The head that holds the epic's results (`<id>-epic`) shows this
page in the wide pane, and the head that proposed the epic beside its
conversation. Hydra asks for the state again every few seconds.

While an agent step runs its marks move. The screen is redrawn for that only
while something works; `--no-motion` or `HYDRA_TUI_MOTION=off` keeps it still,
and it is still without colours and in the `terminal` theme.

Heads a workflow run created sit inside their run, and a run launched from a
planning conversation sits inside that planning head; runs start collapsed and
the top bar counts their heads separately. The conversation shows the selected
head's latest output, read-only, as you move through the list (one capture of
that head per refresh); Enter or `a` talks to it: input goes to the agent, a
stopped terminal is restarted in the same worktree first, and a remote head
attaches through `hydra fleet attach`. A headless head is described by the step
that runs on it (agent, model and effort, tokens, duration), and the
conversation shows that step's live output. See
[workflows](workflows.md#heads-a-plan-run-creates).

| Key | Where | Action |
|-----|-------|--------|
| `Enter`, `a` | list | Talk to the selected agent; on a run, expand or collapse it |
| `l` / `h` (`Right` / `Left`) | list | Expand / collapse a run, or go to its row |
| `n` | Work | Start a task: branch, worktree, terminal and agent; choose "Plan first" (the agent proposes a plan) or "Just do it" |
| `x` | list | Remove the selected or marked heads (confirmed); on a remote head, interrupt its agent |
| `Space`, `A`, `G` | list | Mark one head, mark all shown, group the marked heads |
| `/`, `L`, `r` | list | Filter as you type; location filter (all, local, remote, each host); observe the remote host again |
| `Y` / `N` / `R` / `X` | Work | On a run or remote task row: approve or reject its waiting request, resume, cancel (each confirmed) |
| `d` | Work | What the head changed since its branch began, or what the run's result holds: [the diff page](#the-diff-page) |
| `i` | Work | Technical details (identities, sources) on the Details page; on the Plan page, the compiled preview below the plan |
| `z`, `S` | Work | Zoom the focused pane (`z` restores); two agents side by side |
| `E` / `F` / `L` | Plan page | Approve and run exactly this revision; request changes with your feedback; land the finished worker (confirmed) |
| `r` / `s`, `P` / `V` | Plan page | Result review, run status; review the agent's published proposal, validate a revision |
| `j` / `k` | Run page | Select a step: the graph lights up what it depends on and what waits for it, and its evidence shows below |
| `Enter`, PgUp/PgDn | Run page | Open the conversation of the step's head; page through its evidence |
| `j` / `k`, `Enter` | Epic page | Select a part; open the conversation that plans it, its plan to approve, or its run |
| `E` / `v` / `L` | Epic page | Approve the epic and start it (confirmed); read every plan in it; land the finished epic in your branch (confirmed) |
| `T` / `c` | Epic page | Run the failed part's plan again (confirmed); pause the epic, or go on with it |

The Plan and Run pages start with the whole graph of the plan or run. Steps on
one row can run at the same time, and lines run down to the steps that depend on
them. Where the pane has room the Run page draws each step as a card with its
agent; otherwise a step is one line, and steps one after another read as a
sentence (`implement → check`). A step
that only makes the branch another step works on is folded into that step. The
Plan page then says for each step which agent or command runs it, on which
branch, what it needs and its full instructions, and names the branch that will
hold the result. The Run page shows when each step ran and what a waiting step
waits for; it follows the run until you select a step. In a pane too narrow for
the graph, `z` zooms it.

`ctrl+\ A`, `ctrl+\ B` and `ctrl+\ C` show the Details, Plan and Run pages from
anywhere, typing included; a notice says when the selection has no such page,
and it goes when the selection or the page changes. Removal confirms the exact
targets, runs `hydra kill` per head with its output captured, reports a short
result and opens the full output only when something was kept (for example
uncommitted changes); the current tmux session is always skipped.

While typing to an agent every key goes to it, Esc, Tab and `Ctrl-B` included,
except Hydra's chords: `Ctrl-]` leaves input and the conversation stays where it
is, `Ctrl-\ x` closes the view while the agent keeps running in its tmux session
(`a` reopens it), `Ctrl-\ n` switches agent, `Ctrl-\ r` reconnects and `Ctrl-\ [`
opens the agent's tmux history (PgUp/PgDn, `q` returns). A client that
disconnects never holds input. After `Ctrl-\` the status line lists what may
follow. These chords are yours to change: see [TUI keys](#tui-keys). The
conversation keeps the agent's colours and wraps long lines (PgUp/PgDn scroll it
once it has focus); key hints the agent prints there only work in live input.
The palette (`:`) still hands interactive commands such as `switch` and
`dashboard` to the `hydra` command with argument-vector execution.

### The diff page

`d` on a head in Work shows everything it changed since its branch began:
commits, changes not yet committed and new files. On a run it shows the branch
that holds the result, on the Run page the branch of the selected step. While
the page is open it follows the agent every few seconds, and your place stays on
the line you were reading. Files that git ignores are left out, and the agent's
own index is never touched. The first 6 MB are shown. The status line names new
files Git cannot compare, such as a repository of their own without a commit.

A note you write on a line goes to the agent with the file, the line and its
text. Notes are kept with the head until you send or remove them. `S` sends them
together: an agent that finished its turn gets them as its next message; for any
other agent they are typed into its prompt, and you press Enter there. The notes
of a plan's worker go to the head that planned the run. While an agent waits for
a permission or an answer nothing is sent.

| Key | Action |
|-----|--------|
| `Up` / `Down`, PgUp/PgDn | Move by a line or a page |
| `n` / `p` | Next or previous change, on into the next file |
| `Tab` / `Shift+Tab` (`]` / `[`) | Next or previous file |
| `c`, `Enter` | Write a note on the line, or change the one there: `Enter` keeps it, `ctrl+j` starts a new line, `Esc` drops the draft |
| `x` | Remove the note on the line |
| `S` | Send the notes to the agent |
| `Space` | Mark the file seen and go to the next one not seen; a file that changes again is no longer seen |
| `L` | Land the result of a finished run (confirmed) |
| `a` | Talk to the agent |
| `Esc` | Back to Work |

Heads on other hosts have no diff page yet; `a` attaches to them.

### Inbox

Inbox (`2`) lists what needs you, in sections: Decisions (agents that ask for
permission or have a question, comments on a pull request, approval requests and gates, remote task decisions naming their host, plans and epics ready to approve),
Failed (also an epic with a part that could not go on, and a [wake](wakes.md) that cannot check or start its agent), Ready for review (results, plan workers and epics ready to land), Agents (stopped
terminals, unknown states, agents that finished their turn), Repairs (leftover locks and worktrees, removals that
did not finish, hosts that did not answer), Your actions (what only you can
fix, such as building `hydra-fleet`, and actions that failed in this session)
and Seen. Beside the list (in its place below 120 columns) the
selected item's detail has four pages: Summary (what it is, and what you can do
about it as a list, each with its key; a click on one does it), Review,
References and Technical (the exact identity, route and source). The Summary of
an agent that waits shows the whole command or question it asks about.
Nothing is approved, rejected or removed without a confirmation that names it.

| Key | Action |
|-----|--------|
| `Enter` | Open the item's detail; for an agent that waits, all it asks |
| `Y` / `N` | Approve / reject the request, or approve an epic (confirmed); allow or refuse what an agent asks permission for |
| `a` | Answer an agent's question, or write to one that finished its turn |
| `R` | Resume the run, or restart the stopped terminal (`hydra resume --terminal`) |
| `F` | Send a failed plan back to its planning agent with your feedback, or a pull request's failed checks or comments to the head's agent |
| `L` | Land a finished plan worker (`hydra land`) or epic (`hydra epic land`), confirmed |
| `r` | The exact read-only review of the result or failure, on the Review page; for a pull request, the text `F` sends |
| `s` | Mark seen for this client (again: new); never approves or resolves. An agent's wait is put away until its next one |
| `o` | Show the head or run in Work (Esc comes back) |
| `c`, `x` | Run a repair's recorded check (output opens here); remove a leftover worktree, keeping its branch |

On the Review page `j`/`k`, Space/`b` and PgUp/PgDn scroll, `g`/`G` go to the
top and end, `n`/`N` move between sections, Enter opens the selected reference,
`L` the full log, `r` reads the review again and `+` supplies one log,
transcript or PR reference to the public review producer. A stale attention
snapshot cannot be reviewed until it is read again. Seen state is client-local
and does not approve, accept or change a workflow.

### Hosts

Hosts (`3`) lists the machines Hydra can run agents on beside a detail pane: This
machine (its heads, tmux and Hydra versions and the agents `hydra agent list`
finds, read when Hosts opens), the observed remote hosts with their connection,
head count and observation age, the setups not finished yet, and "+ Add a host".
A host's detail says whether it answers, how old what is shown is, and lists the
heads and tasks on it with what each waits for. What you can do with the
selected row is listed under it, each with its key; a click on one does it.
From 90 columns the list and the detail sit side by side, from 70 the detail is
below the list, and narrower Tab opens it in the list's place. Enter on a host
(or on This machine) opens its work in Work, filtered to it; Esc comes back to
Hosts. `r` observes the hosts again and `/` filters the list. `A` opens a form
for the SSH destination and a name (empty takes the destination's host; the
field's hint names it), then walks through the guided `hydra remote setup`
steps (host key, requirements, installing Hydra, agents and sign-in) in the
detail pane, showing each plan before anything changes: the host key is trusted
only by typing `yes` (the dialog names the `ssh-keygen -lf` command that prints
the same fingerprint on the machine), and a plan is approved with `y` (Enter
never approves; `n` or Esc declines). A running step shows its elapsed time; `c`
cancels it and `b` or Esc leaves it running. A host SSH cannot reach or log in
to before anything changed on it shows the `ssh` command to try, and `e` there
changes its destination or SSH config. When setup finishes, "NAME is
ready" asks what is next: put the repository you are in on the host (you see
its plan first), start a task in that project with one of the host's own
agents, or show the host in Work (Esc comes back). `d` there shows the finished
steps. The host moves to Observed at its first observation; the detail of a
host without work names the command that starts a head there, `hydra fleet
spawn NAME --project /path/on/host -- BRANCH`. Enter continues an unfinished setup, `e` edits one
that has not changed the remote yet and `x` removes its record after showing
what stays. See [guided remote setup](FLEET.md#guided-remote-setup).

The Onboarding page of Hosts (`]`, or `O`) is for hosts found through `hydra
fleet discover`: candidates with filters for state, source, platform and label
(`s`, `S`, `P`, `l`, `/`; `x` clears them), a detail with provenance,
observation age, qualification result, fingerprints and revocation, the source
changes (`c`) and the reviewed intent (`i`) with per-host apply progress. `f`
names a selection to discover, `Q` qualifies, `r` reviews a compatible candidate
into an intent, and `a` on the intent shows the exact `hydra fleet enroll apply
--confirm DIGEST` command and runs it once you confirm the dialog that names that
digest (it defaults to Cancel). Its keys are in the footer and `?` like every
other screen's; Esc steps back to the list, then to Hosts. Revoked identities can
be inspected, not reviewed. See
[onboarding in the control centre](FLEET.md#onboarding-in-the-control-centre).

### Stats

Stats (`4`) reads recorded sessions and runs. It has up to three pages,
Sessions, Runs and Cohorts; `[` and `]` go between them. Head sessions lists
every start or resume of a head in this project, newest first, with its agent,
state (`open`, `ended`, or `replaced` when a resume took over), start, length
and how long its terminal was active or quiet; a project without workflow runs
opens on this page. Active and quiet are inferred from terminal output: while a
control centre is open it notes when each interactive head's tmux window stops
or resumes producing output (quiet after 10 seconds of silence, active once
output has continued for 4 seconds). They say what the terminal did, not what
the agent was waiting for, and the page labels them as inferred. Time nobody
watched (no control centre open) is shown as unobserved, never as quiet,
together with the share of session time that was observed; a value that is not
known is `--`. Headless and remote heads are not observed: their owners report
exact status, which counts where it exists. A finished session is kept as a
small summary with the project, so it stays listed after `hydra kill` and its
terminal activity does not accumulate in the head's records.

The page also shows the tokens that heads with Claude Code or Codex used: in
all, per day over the last 14 days, and per session. Both agents write each
answer's tokens in their own session files; when a turn ends Hydra adds up the
part that belongs to the head and keeps only the sums, nothing of the
conversation. Input counts include what came from the cache, which is also
named apart. A headless step's own record counts the same way, with the calls of
OpenCode and Pi added up. Other agents, remote heads and sessions from before this version
have no recorded tokens and show `--`; cost is not estimated.

Beside it stand the limits of your Claude and ChatGPT subscriptions, as far as
the agents last reported them: how much of the 5-hour and the weekly window is
used and when it resets. The fullest one is also in the top bar of every view
when there is room; from 80% it goes before the project and the number of
heads. Accounts that pay per token have
no such limits. Claude Code tells them only to a status line, so Hydra gives
the Claude Code of a head one. It runs the status line of your own settings, if
you have one, and otherwise prints nothing, which hides Claude Code's
"? for shortcuts" hint. `HYDRA_NO_AGENT_HOOKS=1` starts heads without it, and
without the signals described in "When an agent needs you".

`T` changes the range, `/` filters by branch, agent or head as you type (Enter
keeps the filter, Esc clears it), `!` keeps only what failed, is blocked or was
declared failed, `0` resets every filter, and Enter shows one session's or run's
evidence: beside the list when the terminal is wide enough (Tab moves between
the two), in its place otherwise. `g` shows a session's head on Work's Details
page, or a run on its Run page, and Esc comes back. A filter that hides
everything says so ("Nothing matches the filters"), which is not the same as
nothing recorded. The Runs page shows recorded runs with their steps, timing,
retries and tokens: `M` cycles the metric pages and `w` the workflow filter.
When steps ran as remote tasks the Cohorts page (`C` also opens it) groups them
by host, placement, generation and provider, with the receipts' wall, CPU, peak
RSS and transport bytes, and `L` cycles the location filter, which the page
strip shows as a chip. Unmeasured values read `unknown` with their reason, never
zero; see [workflows](workflows.md#reviewing-a-finished-plan). The sample is read
when you open Stats, change a filter or the range, when a run starts, waits or
ends, and otherwise every 30 seconds; the status line says how old it is.
`ctrl+r` reads it again; `hydra workflow statistics-json` exports both pages.

### Settings

Settings (`5`) shows what Hydra does by itself and what you chose, and changes
it. The arrows select a setting; what it does, where it applies and its value
stand beside the list (below it under 90 columns). `Enter` turns it on or off, or
opens a small form with the choices. A value you chose is coloured; one Hydra
came with is not.

| Group | Settings | In a terminal |
|-------|----------|---------------|
| Agents | The agent of new tasks and of the steps of plans, for every project | `hydra agent default` |
| Runs on this computer | How many agent runs work at once, in all and in one project, and the disk space to keep free | `hydra admission configure` |
| Control centre | Colours, animation, how often pull requests are checked | `hydra tui --set` |
| Your phone | Alerts when an agent needs you, and the address they go to | `hydra notify phone` |
| Your phone | The page to answer agents from, and its address | `hydra phone start`, `stop` |
| Agents in this project | The same two agents for this project only | `hydra agent default --project` |
| Notifications in this project | When an agent needs you, and when it is done | `hydra notify` |
| Plans in this project | Reviewer, rounds after a rejection, steps at once, minutes, branches, tools, protected files, branches a plan may push | `hydra plan policy` |

A change is made by the command in the last column, so both ways always agree, and
what a command refuses is shown with its reason. The groups of a project
are there when you start Hydra inside its repository; the first change registers
it, as a new task does. `ctrl+r` reads the settings again after a change made
elsewhere.

`hydra tui --set theme dark|light|terminal`, `--set motion on|off` and
`--set pull-requests SECONDS` keep a setting of the control centre in
`$HYDRA_HOME/tui/`; the value `default` forgets it. An option
(`--theme`, `--no-motion`) goes first, then the environment variable, then what was
saved. Keys are still changed in a [keys file](#tui-keys), and trust in a
repository's `.hydra` commands is still given with `hydra init --trust`.

### What moved

Earlier releases had up to ten tabs: Work, Details, Coordination, Overview,
Workflows and Workspace are now **1 Work**, Attention and Recovery **2 Inbox**,
Hosts **3**, Statistics **4 Stats**. Workspace layouts are gone: the conversation
is always beside the list, and the details, the plan and the run are pages of
the pane next to it. Approvals, failed checks, results to review, stopped
terminals and leftover worktrees are all in Inbox, and you act on them there
without typing a request ID. Read-only commands from `:` (diff, claims,
scopes...) open inside Hydra.

| Key | Was | Now |
|-----|-----|-----|
| `Tab` / `Shift-Tab` | next / previous tab | next / previous pane (screens are `1`-`5`) |
| `Left` / `Right` | previous / next tab | collapse / expand a run (in Stats they still change screens) |
| `Enter` on a head | open Details | talk to its agent (also `a`) |
| `1`-`9` | jump to tab 1-9 | `1`-`5` screens; `6`-`9` do nothing |
| `[` / `]` | previous / next run (Workflows, monitor); workflow filter (Statistics) | previous / next page of a pane; runs are selected in the list; the Stats workflow filter is `w` |
| `A` / `B` / `C` | workspace layouts (and mark all in Work) | `A` marks all (Work) and adds a host (Hosts); `B`, `C` free; `ctrl+\ A`/`B`/`C` show the Details, Plan and Run pages |
| `I` | Attention; refresh attention; import plan files | Inbox is `2` (`I` still jumps there for this release, with a toast); refresh is `ctrl+r`; import is in `:` |
| `W`, `H` | Workspace, Hosts | `1`, `3` (both still jump there for this release, with a toast) |
| `D` | Statistics toggle | `4` (`D` still opens Stats for this release, with a toast, and on Stats goes back); `ctrl+\ D` unchanged |
| `v` | next tab | `Tab` moves between panes, `1`-`5` between screens |
| `o` | Overview | Inbox: open the item's head or run in Work |
| `w` | Workflows | Stats: workflow filter |
| `c` | Coordination; fleet interrupt | Inbox: run a repair's check; a remote head is interrupted with `x`, a remote task cancelled with `X` |
| `p` | terminal or step output | free: the latest output is always in the conversation |
| `d` | technical details; explain (Recovery) | the diff page; technical details are `i` in Work, and Inbox has its Technical page |
| `r` | review (Attention); refresh (Statistics) | review (Inbox); observe a host again (Work, Hosts); refresh everywhere is `ctrl+r` |
| `s` | mark seen (Attention); sessions / runs (Statistics) | mark seen (Inbox); Stats pages are `[` / `]` |
| `x` in Recovery | remove a leftover worktree | the same, in Inbox |
| `Y` / `N` | approve / reject after typing the request ID and the word | approve / reject from a dialog (`y` confirms) |
| `i` `f` `l` `t` `p` `o` in review | IDs, references, supply a log, transcript or PR, follow a reference | Technical and References pages; `+` adds a reference; Enter opens the selected one |

A `keys.conf` of an earlier release keeps its current actions: the three
`workspace.layout.*` actions keep their chords with the new page meaning. The
actions whose job moved no longer exist; a line that names one is reported at
start-up with the action that replaced it, and the other lines apply (see
[TUI keys](#tui-keys)).
