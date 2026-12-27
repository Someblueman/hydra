<p align="center">
  <a href="https://github.com/Someblueman/hydra">
    <img width="300" height="200" src="assets/hydra.png" alt="Hydra Logo">
  </a>
</p>

# Hydra

**Native mission control for coding agents, worktrees, and remote fleets.**

Hydra coordinates coding agents across local projects and remote SSH hosts. Give
each task its own branch, working directory, and terminal session, monitor work
from the native TUI, and bring changes together through review and verification.

It runs on macOS and Linux without a daemon, database, or cloud account. Git holds
your code, tmux keeps sessions running, and SSH connects your hosts. You can also
use ordinary shell sessions alongside agents.

[![CI](https://github.com/Someblueman/hydra/workflows/CI/badge.svg)](https://github.com/Someblueman/hydra/actions)
[![Release](https://img.shields.io/github/v/release/Someblueman/hydra)](https://github.com/Someblueman/hydra/releases)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

![hydra tui: the Work screen with heads, workflow runs and a remote head beside an agent's live conversation, then talking to the agent, the diff page with a note, the Plan page, a run at work drawn as step cards, an Inbox approval dialog, Hosts, Stats with tokens and account limits, and help](assets/demos/quick-tour.gif)

A tour of the main screens of `hydra tui`, recorded from this checkout against a
throwaway repository: real heads, plan and workflow runs, a scripted stand-in for
the agent and a recorded remote-host observation.
[What it shows and how to re-record it](assets/demos/README.md)

**v5.2.0** installs with one command, lets plans ask you, be reviewed, push and run on your
other computers, adds epics, and lets you answer waiting agents from Inbox. Some plans that
passed before are refused, and some keys changed; see the
[upgrade notes](CHANGELOG.md#520---2026-12-27).

**v5.0.0** makes Hydra faster and harder to break: `hydra list` and `status`
answer in milliseconds, the control centre stays light at dozens of heads, state
and fleet records survive a full disk, and a lock left by a dead process no
longer blocks work. The native helpers now do the work: snapshots come from
`hydra-core` and workflow runs from `hydra-fleet`. This is a major release:
`hydra queue`, `HYDRA_MAX_SESSIONS`, the shell workflow driver and the 1.x
compatibility paths are removed, so see the changelog's compatibility notes
before upgrading scripts.
Install the
[latest release](https://github.com/Someblueman/hydra/releases/latest) and see the
[changelog](CHANGELOG.md) for features and upgrade notes. Next work is tracked in
[the roadmap](docs/ROADMAP.md#next-target-live-and-human-acceptance)
and the [TUI review guide](docs/TUI-REVIEW.md).

## What you can do

- **Lead from native mission control.** Four screens in the native C TUI: Work
  (your heads beside each agent's conversation and its details, plan and run),
  Inbox (everything waiting for you, acted on in place), Hosts and Stats.
- **Run coding agents across your fleet.** Select agent profiles and task prompts,
  bootstrap trusted SSH hosts, launch remote heads and workflows, and attach to
  their sessions. Inspect host-qualified heads in the native fleet view.
- **Work in parallel.** Create isolated heads with named agent profiles, task
  prompts, and terminal layouts. Switch between them without changing directories
  or disturbing another task's working tree.
- **See what is happening.** Inspect sessions from native mission control, a tmux
  dashboard, or the CLI. Query structured state and retain lifecycle history.
- **Coordinate work.** Run finite workflows with named inputs, sealed outputs,
  durable approval waits and bounded retries. Exchange messages, declare file
  scopes, and detect collisions between heads.
- **Deliver an objective.** Let an agent propose a short plan, read and approve it
  in one step, and land the commit its checks verified. For a bigger goal, approve
  an [epic](docs/workflows.md#epics): several plans, side by side where they can be.
- **Review and integrate.** Inspect diffs and provenance, run verification gates,
  and use guarded integration commands to assemble changes.

Hydra coordinates processes and records evidence. Agent activity does not imply
that a task is complete or that its changes are correct.

## Installation

```sh
curl -fsSL https://github.com/Someblueman/hydra/releases/latest/download/get-hydra.sh | sh
```

This downloads a ready-built Hydra for macOS or Linux (Intel or ARM), checks it against
the release's checksums and installs it in `~/.local`. It needs no compiler and no
root, and tells you if Git, tmux or a `PATH` entry is missing. Works with v5.2.0 and
later; [build](#build-from-source) older versions from source.

- **Upgrade:** run the same command again.
- **Choose a version or place:** end the command with `| sh -s -- --version X.Y.Z --prefix DIR`.
- **Remove:** `sh ~/.local/share/hydra/uninstall.sh`. It asks before it deletes your Hydra data.

Hydra needs Git, and tmux 3.0 or newer for interactive heads; headless execution
works without tmux. `hydra doctor` checks your setup.

Headless agents: **Antigravity (`agy`), Cursor Agent, OpenCode, Claude Code,
Codex, and Pi**. See [agent profiles and inputs](docs/USAGE.md#agent-profiles-and-inputs) for interactive
launch support, executable names, capabilities, and live qualification limits.
Cursor requires `cursor-agent`. Cursor local/remote and Antigravity remote live
qualification await sign-in; Claude remote qualification remains deferred.
GitHub CLI, `fzf`, and coding agents are optional integrations.

Upgrading from 2.5 or earlier? If `hydra init` stops on `.hydra/local.yml`, see
[project registration](docs/USAGE.md#project-registration-and-shared-config).

### Build from source

You need Git, Make, a C99 compiler, `pkg-config` and JSON-C development files
(`brew install json-c pkg-config` on macOS, or
`apt install build-essential libjson-c-dev pkg-config` on Ubuntu).

```sh
git clone https://github.com/Someblueman/hydra.git
cd hydra
make build-fleet
PREFIX="$HOME/.local" ./install.sh
export PATH="$HOME/.local/bin:$PATH"
hydra version
hydra doctor
```

Add `$HOME/.local/bin` to your shell's `PATH` to keep the command available in new
terminals. You can also run `bin/hydra` directly from a checkout without installing.

To install only the shell commands, skip `make build-fleet` and set `HYDRA_INSTALL_TUI=never` when
running the installer. `hydra tui` is then unavailable; `hydra list` and
`hydra switch` work without the native helper. Workflows are unavailable too:
`hydra workflow run` and plans need the `hydra-fleet` helper that
`make build-fleet` builds (there is no shell fallback), so the installer says
so when it installs none, and `hydra doctor` reports "workflows unavailable".
`hydra send` and `hydra recv` need it too. Every other command works without it.

## Start a task

From a Git repository with an initial commit:

```sh
hydra init --no-agent --trust
HYDRA_NO_SWITCH=1 hydra spawn feature/search --no-agent
hydra list
hydra switch feature/search
```

A *head* is a branch with its own worktree and tmux session. `spawn` normally
prints where the head lives and stays in your terminal; `hydra spawn <branch> --attach`
attaches immediately and `HYDRA_NO_SWITCH=1` always keeps you where you are.
`switch` attaches to the named session. Detach with `Ctrl-b`, then `d`, to return to your original terminal.
`init --trust` accepts the current repository-controlled Hydra configuration;
review existing configuration before accepting it.

To use a coding agent, select an installed profile explicitly:

```sh
hydra agent list
hydra spawn feature/tests --profile codex --prompt "Add tests for search"
```

Agents run in the head's worktree. Choose `--no-agent` whenever you want a regular
shell. [Agent profiles and inputs](docs/USAGE.md#agent-profiles-and-inputs) describes selection and setup.

## Inspect and finish

```sh
hydra tui                         # native mission control
hydra diff feature/search --stat
hydra exec --branch feature/search -- make test # use your project's test command
hydra review feature/search --json
```

To steer an agent, queue an inbox message with `hydra send feature/search "Review
the failing test"`; read it with `hydra recv --peek` inside that head. A queued
message is not evidence of consumption or completion.

In the native control centre `1`-`5` switch between Work, Inbox, Hosts, Stats and
Settings, `Tab` moves between a screen's panes, `[` / `]` between a pane's pages,
arrows select, `Enter` opens and `Esc` steps back. In Work `n` starts a task,
Enter (or `a`) talks to the selected agent, `x` removes heads after an in-app
confirmation; Inbox is where approvals, failed checks and results to review wait,
and where you answer an agent's question without opening its terminal.
`:` searches every action, `?` shows the keys for where you are and `q` exits.
See [TUI](docs/USAGE.md#tui) for each screen.

After reviewing and preserving the work you need, stop the head from your original
terminal:

```sh
hydra kill feature/search
```

Stopping a head removes its session and worktree and retains lifecycle history.
Its Git branch remains available. See [workflows](docs/workflows.md) for review,
recovery, and landing changes.

## Manage a fleet

Register trusted SSH hosts, bootstrap a pinned Hydra package, and coordinate work
across their existing repositories. Fleet supports remote agent-backed heads,
workflow execution and cancellation, interactive attach, and explicit transfers of
configuration and workflow history.

```sh
hydra remote add build ubuntu@build-host
# Bootstrap a matching package as described in the fleet setup guide.
hydra fleet list --json
hydra fleet spawn build --project /srv/project -- feature/search --profile codex \
  --prompt "Implement search and run the project tests"
hydra fleet tui
```

Remote heads and tasks then appear in `hydra tui` beside local work, with their
host and observation age; `L` filters by location, `a` attaches and `x`
interrupts through the fleet commands, and `hydra fleet tui` opens the same
screens with the location filter set to remote work. Agent executables and repositories live
on the host that runs the work. See [fleet setup](docs/FLEET.md) for pinned
bootstrap, host requirements, remote workflows, and recovery behavior.
`hydra fleet discover --source ssh-config|
ansible-inventory:FILE|dns-sd` lists candidates from your own inventories with a
diff against the previous snapshot, and `hydra fleet revoke` records a final,
local revocation of a candidate, source, alias, package or project decision.
`O` on the control centre's Hosts tab reviews those candidates, their
qualification and per-host enrollment progress, and runs `hydra fleet enroll
apply` only after you type the reviewed intent's digest.
New remote tasks can be placed automatically across eligible hosts
(`hydra fleet task submit --placement auto`), with every decision recorded and
replayable (`hydra fleet placement explain|replay`); explicit host pinning is the
default. 
## Plan an objective

Ask an agent in a head to plan the work with you. It writes a short plan
(`hydra plan schema` prints the format on one screen): the objective, the
steps, the command that checks the work and what counts as done, and publishes
it with `hydra plan propose plan.json`. Hydra checks it against the project's
plan policy at once and tells the agent what to fix. Then, from your own
terminal:

```sh
hydra plan show       # the plan in words: steps, instructions, commands, limits
hydra plan approve    # shows it again and asks once; runs exactly that revision
hydra plan status     # follow the run
hydra plan review     # the result: verdict, the worker's commit and diff, checks
hydra land <worker>   # merge the verified commit into your current branch
```

Every step runs on one new worker branch; Hydra commits the agent's changes
there and a check passes when its command exits 0 on that commit. Nothing runs
without your approval of the exact revision shown, a republished plan needs
approving again, and landing is a local merge you confirm, never a push.
Approving from inside an agent's head is refused. See
[workflows](docs/workflows.md#objective-planning) for the flow and its advanced
plans (`hydra workflow plan`: the full schema, custom checks, schema 2,
obligations, repair and reuse) and the [planning examples](examples/planning/README.md).

For comparing and growing plans, `hydra workflow plan evaluate` compares two
compiled alternatives by decomposition, fixed-graph scheduling and placement with
ranges and explicit unknowns, `plan decision` records why one was selected and
replays that comparison from its recorded inputs, and `make test-plan-eval`
checks the independent held-out oracle and a scheduling comparison. `hydra workflow plan expand` admits a bounded
expansion of a finished run as a new version compiled under the same policy, with
retries kept apart from new claims; each round runs with its own exact digest and
its steps pass the same per-step guard as any approved plan. Use `hydra workflow
replay <run-id>` to check recorded scheduling choices. Planning does not call a
model itself; an ordinary agent authors the proposal through the CLI.

## Documentation

| Topic | Guide |
| --- | --- |
| Commands, layouts, hooks, configuration, and TUI keys | [Usage](docs/USAGE.md) |
| Remote hosts, bootstrap, and fleet operations | [Fleet](docs/FLEET.md) |
| Agent profiles and prompts | [Usage: agent profiles and inputs](docs/USAGE.md#agent-profiles-and-inputs) |
| Workflows and guarded integration | [Workflows](docs/workflows.md) |
| Agent-authored objectives and staged plans | [Workflows](docs/workflows.md) |
| Task pools and host-timer schedules | [Workflows: pools and schedules](docs/workflows.md#pools-and-schedules) |
| Agents that start on pull requests, issues or other events | [Wakes](docs/wakes.md) |
| State, trust, and public interfaces | [Contracts](docs/CONTRACTS.md) |
| Reviewing the TUI: flicker, first use, screen captures | [TUI review](docs/TUI-REVIEW.md) |
| Releases and upcoming work | [Changelog](CHANGELOG.md) · [Roadmap](docs/ROADMAP.md) |

## Development

The CLI and lifecycle orchestration use POSIX shell; optional native helpers use C.
Source qualification needs GNU Make, ShellCheck, dash, Git, tmux, and a C compiler.
The fleet build additionally needs pkg-config and JSON-C development files.

Fleet C code is grouped under `src/fleet/{agent,auth,plan,task,workflow,transport,support}`.
Domain headers expose their own contracts; support headers cover bounded files,
JSON and subprocess capture. The native TUI lives in `src/tui/`, with independently
compiled model, adapter, selection, rendering, input and terminal modules, one
binding table for every key (`keys.c`, `bindings.c`) and a module per screen
(`work*.c`, `inbox*.c`, `hosts*.c`, `statistics*.c`). Work's panes hold attached
tmux clients, the plan with its approval, and the selected run's graph and
evidence. Dialogs, help, the palette, toasts, statistics and graph rendering use
the reusable `src/kettle/` components; see its [standalone library guide](src/kettle/STANDALONE.md).

Testing requires a C99 compiler, JSON-C development files and pkg-config in
addition to Git, tmux, dash and ShellCheck. Python is not required; Make builds
the native test fixtures and example programs.

```sh
make lint       # ShellCheck, shell syntax, ruff (Python) and actionlint (workflows)
make test-all   # Complete acceptance suite, including native and PTY checks
make sanitize   # All native sanitizer checks
make sanitize-fleet # Focused fleet, agent and planning sanitizer checks
make help       # Build, package, and focused test targets
```

Fleet acceptance runs four independent cases at a time after building shared
fixtures. Use `make test-fleet TEST_JOBS=1` for a serial run or set `TEST_JOBS`
to another worker count. Case timings appear in the console; complete output
is retained in `build/test-logs/` (under the selected `BUILD_DIR` for sanitizer
builds). Failed cases print their output and fail the target.
CI splits the same case list between `FLEET_SHARD=odd` and `FLEET_SHARD=even`,
with four workers per runner;
the default `FLEET_SHARD=all` retains the complete local suite.

Contributions should include checks appropriate to their scope. Versions are
chosen at release time from compatibility impact and documented in the changelog.

## Uninstall

Use the same prefix as installation:

```sh
PREFIX="$HOME/.local" ./uninstall.sh
```

The uninstaller prompts about removing user data. See `./uninstall.sh --help` for
options before choosing a non-interactive purge.

## License

[MIT](LICENSE)
