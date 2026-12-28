# Static workflows

Named artifacts and durable operator decisions use the sealed outputs, approval
waits, and exact digest rules described below.

Hydra workflow schema `1` describes a finite DAG with one local coordinator. Repository
definitions live at `.hydra/workflows/<id>.yml` (or `.yaml`).
They are covered by `hydra init --trust`; changing any file below `.hydra` makes
repository workflows untrusted until reviewed and trusted again. An explicit file
path may also be passed to `show`, `validate`, or `dry-run`.

```yaml
version: 1
id: review-change
description: Review a change in parallel
parallelism: 2
resources:
  disk_mb: 20480
  max_heads: 4
steps:
  - id: create
    kind: spawn
    needs: []
    retry: 0
    idempotent: false
    args:
      branch: review-change
      profile: default
  - id: tests
    kind: exec
    needs: [create]
    retry: 2
    idempotent: true
    args:
      head: review-change
      argv: [make, test]
```

IDs are lowercase, start with a letter, contain at most 64 letters, digits,
single `-` or `_` separators. `parallelism` is 1-16, `disk_mb` 1-1048576,
`max_heads` 1-64, and `retry` 0-10. A retry is only valid when `idempotent` is
true. Supported kinds and required arguments are: `spawn` (`branch`), `wait`
(`head`), `exec` (`head` and `command` or `argv`), `message` (`head`, `message`), `gate`
(`head`, `name`, and `command` or `argv`), `approve` (`head`, `name`, `by`), `approval-wait` (`head`, `name`), and
`kill` (`head`), and `task` (`task_input`). Task steps use the native fleet runtime
described by the native fleet runtime. Optional delegation arguments are `group`, `profile`, `reason`,
`completion_policy`, `timeout`, `force`, and `allow_shell`. `command` and `argv`
are mutually exclusive.

This is deliberately a restricted YAML subset: two-space indentation, mappings,
step sequences, scalar values, and inline scalar lists only. Tags, anchors,
aliases, merge keys, block scalars, flow mappings, multiline sequences, tabs,
and escape sequences are rejected. Unknown keys are errors.

Use `hydra workflow list`, `show`, `validate`, and `dry-run` to inspect a definition.
Normalized output and previews use a stable dependency-first topological order
(source order breaks ties). Inspection does not create heads, worktrees, or run
state. `hydra workflow run <id|path>` creates the durable run manifest first, then
executes the accepted `spawn`, `wait`, `exec`, message, gate, approval, and kill
commands. Repository definitions are never executed unless the current `.hydra`
tree matches the trust recorded by `hydra init --trust`.

Each run is stored beneath the current project's state directory with its resolved
definition, immutable bindings, `manifest.tsv`, `graph.tsv`, per-step attempts and
stdout/stderr, and an ordered `events.jsonl`. `hydra workflow status <run-id>` reads
that recorded state; `--json` emits schema version 1. The runner honors
`parallelism`, serializes spawn steps around Git's worktree mutation boundary,
refuses execution below `resources.disk_mb`, and never exceeds the declared retry
count. Every step must declare `idempotent`. Only idempotent failures may retry;
an interrupted non-idempotent step with no authoritative result becomes
`recovery-required` rather than being replayed.

Optional step fields `retry_on: [failure, timeout, interrupted, configuration]`
and `retry_backoff: 2` select retry classes and an initial delay in seconds
(0-86400). Delays double for each subsequent failed attempt, capped at 86400
seconds. An empty `retry_on: []` disables retries. Omitting these fields retains
immediate retries for all failure classes, subject to the retry count and
idempotency declaration. Exit 124 is `timeout`, 126/127 are `configuration`,
statuses above 128 and missing completion evidence are `interrupted`, and other
nonzero exits are `failure`. Exec steps request the underlying command status
using `hydra exec --exit-code`; this option requires exactly one selected head.
An interrupted attempt that cannot retry is `recovery-required`, since its side
effects remain unresolved. Non-idempotent attempts are never automatically retried.

Each attempt records `failure-class` and, when retryable, an absolute `retry-at`
deadline. Backoff does not occupy a worker slot. Restart preserves that deadline,
completed attempts, and the remaining retry budget; cancellation cancels pending
retries. Resume also verifies the runtime graph against the resolved definition.

`hydra workflow cancel <run-id>` records intent before signalling running command
trees and reports any residual child. `hydra workflow resume <run-id>` accepts a
stale or recovery-required run only when its project, base commit, and resolved
definition still match. Completed attempts are authoritative and are not repeated.

### The run driver

One implementation runs every workflow: `hydra-fleet workflow-drive`, the
native run driver, which `hydra workflow run`, `resume` and `cancel` and a plan
run start in their own process or a child (`src/fleet/runs`). It schedules steps, retries, recovers, cancels and decides
the terminal state, and writes the run records: files with private modes,
single-line scalars replaced by rename, and `events.jsonl` lines under
`.events.lock`. Step workers, approval requests and decisions, plan checks,
repair rounds, the delivery check, planning notices and verifier retirement
remain shell code, run as child processes of the driver through the internal
`hydra workflow --driver-hook`. `owner-pid` names the driver process: when
`hydra workflow run` or `resume` itself drives the run, that process becomes
the driver; a plan run drives in a child that outlives the CLI process, and
`resume` refuses while it lives. The driver holds `.drive.lock`; of several
resumes at once, one drives and the others refuse. The driver wakes as soon as a worker exits
instead of polling once a second.

**Workflows need the `hydra-fleet` helper.** `hydra workflow run` (plan runs
included) needs the `hydra-fleet` that Hydra finds (`HYDRA_FLEET_BIN`, then
`build/hydra-fleet` and `libexec/hydra/hydra-fleet` beside the installed
`bin/`) to answer `hydra-fleet workflow-drive --capability` with
`workflow-drive 1`, the run layout of this release. Without one, or with a
helper built before the native driver or for another run layout, it exits 1
before it creates any run record, with one error:

```text
Error: workflows need the hydra-fleet helper, which was not found: workflows are unavailable and nothing was started
Next: build it with make build-fleet (it needs JSON-C development files and pkg-config) and install it with ./install.sh, which puts it at <prefix>/libexec/hydra/hydra-fleet, or point HYDRA_FLEET_BIN at one
```

The other workflow commands need the helper as well. `hydra doctor` reports a missing helper
as `workflows unavailable`, and `install.sh` prints the same when it installs
no helper (see [fleet setup](FLEET.md)); neither fails.

**The shell driver was removed.** Earlier releases drove plain YAML workflows
with a shell loop when no capable `hydra-fleet` was installed, or when
`HYDRA_NATIVE_DRIVER=0` asked for it. Those installations can no longer run
workflows until they build the helper. `HYDRA_NATIVE_DRIVER=0` is refused with
the error above preceded by a note that the shell driver was removed and so
`HYDRA_NATIVE_DRIVER=0` no longer selects it; any other value, including the
`1` that earlier releases needed to opt in, is ignored.

**Runs that the shell driver started** stay readable. Each drive appends one
`run.running` event whose `detail` is `driver=native` (or `driver=shell`, from
a release that had the shell driver), so a run that was resumed lists every
driver that drove it. `hydra workflow status <run-id>` shows the latest in its
first line, for example `Workflow run_...: waiting-approval (source: recorded,
driver: shell)`, and as `"driver"` in the `--json` data; a run never driven, or
last driven by a release that did not record its driver, shows no driver in
the text and `"driver":"unknown"` in the JSON. For an unfinished run whose
latest driver is `shell`, the text adds a line saying that
`hydra workflow resume <run-id>` continues it with `hydra-fleet`. The shell
driver wrote the same files, so with `hydra-fleet` installed:

- `resume` continues the run natively: a dead owner is recovered, completed
  attempts are kept, the events stay numbered 1, 2, ..., and the next
  `run.running` event says `driver=native`;
- `cancel` cancels it natively (a live owner of any release records the
  cancellation itself, as before);
- without a capable `hydra-fleet`, `resume` and `cancel` print the error above
  and leave the run exactly as it was: no state change, no event, no
  cancellation request. Build the helper and repeat the command.

`make test` and `make test-fleet` drive their runs with the native driver;
`tests/test_workflow_driver.sh` covers the refusal and runs that the shell
driver started.

## Verified integration and merge trains

`hydra integrate <run-or-group> --base <ref> --target <branch> --dry-run` reports
immutable candidate commits, recorded and computed merge bases, claims, path
overlaps, predicted conflicts, gates, and the planned disposable worktree without
changing a ref. Replace `--dry-run` with `--execute` and repeat `--gate <command>`
to assemble and verify in an isolated worktree. The target remains unchanged until
both of these explicit steps succeed:

```sh
hydra integrate approve run_ID --by reviewer
hydra integrate promote run_ID
```

`hydra integrate train ...` uses the same report, worktree, locking, approval, and
promotion path but runs the configured gates after each ordered candidate. A train
stops at the first stale binding, observed conflict, gate failure, cancellation, or
disk refusal. `hydra integrate status run_ID` names the failure class, exact
candidate or gate, expected and observed target commits, preserved worktree/report,
and recovery command. Interrupted, cancelled, gate-failed, and resource-refused
runs can use `hydra integrate resume run_ID`; completed merges are not replayed.
Other failures require `hydra integrate cleanup run_ID --apply` and a new preview.
Promotion revalidates the manifest, every candidate, the verified worktree, approval,
and target ref before a local fast-forward. Hydra never pushes as part of integration.

Spawn steps accept `args.terminal_mode: headless` for a terminal-free workspace,
or `interactive` for a tmux terminal. Omitting the field preserves interactive
spawn. A headless spawn has no profile; use a following profile exec step to run
an adapter. Unknown modes and modes on non-spawn steps fail validation. A workflow
that requests a terminal checks tmux before dispatching its first step, without
falling back to another execution mode.

Headless agent steps use `args.profile`, `prompt_file` or `prompt_input`, optional
`requires`, and an optional declared `result_file`. They run through the same
supervised exec path. Profiles are literal bounded declarations, never shell
templates. Resume requires the exact recorded session, head, instance, worktree,
and profile. Sealed outputs bind declared bytes and digests to downstream inputs;
approval waits record an explicit decision and stale decisions cannot launch a
changed plan. Provider completion is an observation and does not satisfy a
verification gate.

## Supported workflow agents

Profile-based `exec` steps support Antigravity (`agy`), Cursor Agent (`cursor`),
OpenCode (`opencode`), Claude Code (`claude`), Codex (`codex`), and Pi (`pi`).
Imported profiles can add a plain script or another declared worker. Select the
profile with `args.profile`, deliver a verified `prompt_input` or `prompt_file`,
and require only capabilities the profile declares. Cursor does not declare usage
reporting; its recipe passes `--trust` so each fresh head worktree is accepted
without Cursor's interactive workspace prompt. A failed step's agent receipt keeps
a bounded `diagnostic` excerpt of provider output that was not an event. Use an
independent compare or gate step to verify the result.
Inspect built-in declarations with `hydra agent contract NAME`; live provider
authentication and qualification remain separate from help probes.

## Objective planning

An agent plans the work with you in its head, then publishes a short plan:

```json
{
  "plan": "simple-1",
  "objective": "Add a greeting file and a test for it",
  "steps": [
    {"id": "implement", "agent": "Create greeting.txt with a friendly greeting and tests/greeting.sh that fails unless it is non-empty."},
    {"id": "check", "run": ["make", "check"]}
  ],
  "done_when": [{"criterion": "make check passes with the new test", "check": "check"}]
}
```

`hydra plan schema` describes every member. An `agent` step gives the worker
agent its complete instructions; a `run` step is a command; each `done_when`
criterion names the run step that checks it. Steps run in order unless they
list `needs`, on one new worker branch (`worker`, by default
`<id>-work`, with `id` taken from the objective's first words); see
[parallel steps](#parallel-steps) for work side by side. After each agent
step Hydra commits what the agent changed there, and a check passes when its
command exits 0 on that commit: Hydra writes the check's evidence ("make check
exited 0 on commit ...") itself. Every agent step needs a check after it, because
what the last one leaves is what lands. A `run` step's own file changes are not
committed: when one changed tracked files, a later check fails without running,
since it would vouch for a commit that lacks them. Hydra leaves out new files that look like
secrets (`.env` files, private keys and key stores, `credentials`, `.netrc`
and similar; not `*.example` or `*.sample`): they stay untracked in the
worker's worktree and are listed in the step attempt's `withheld` file, and
`hydra land` keeps that worker head instead of removing it. The same goes for new files that
`.gitignore` leaves out, which the evidence and the attempt's `ignored` file name (caches such
as `node_modules` and `__pycache__` do not count). A step that leaves a Git repository of its own
inside the worktree fails: Git would record only a link to it.

The agents in a plan's steps run headless and cannot ask you anything. Since you approved
the plan, they may edit files and run commands, with each agent's own guard on
([what Hydra passes](USAGE.md#agent-profiles-and-inputs)). An agent step that changes no
file fails: its check would otherwise pass on the old code. `hydra plan review` then shows
what the agent answered. A step that fixes a review's findings may leave the work as it is.

### Parallel steps

Agent steps that change different files can run at the same time, each on a new
`branch` of its own. A `merge` step then brings them together on the worker branch:

```json
"steps": [
  {"id": "api", "branch": "search-api", "agent": "Add the search endpoint in api/."},
  {"id": "ui", "branch": "search-ui", "agent": "Add the search box in ui/."},
  {"id": "combine", "merge": ["api", "ui"]},
  {"id": "check", "run": ["make", "check"]}
]
```

Every branch starts from the commit you approved, so a step on one branch cannot
use another branch's work until it is merged. Steps on the same branch run in order.
A `run` step can have a `branch` too, but the checks `done_when` names stay on the
worker branch, after the merge, and every branch an agent worked on has to be merged.

Hydra does the merge itself, with plain Git merges in the listed order; no agent is
involved. A conflict stops the run: that merge is undone, the branches are kept, and
`hydra plan review` names the files. `hydra land` takes the checked worker branch, and
then removes the heads of the merged branches too, keeping their branches.

The plan policy limits how many steps run at once (two by default); change it with
`hydra plan policy --steps <n>`.

### Questions for you

A `human` step stops the run until you answer its question:

```json
"steps": [
  {"id": "schema", "agent": "Add the migration for the orders table."},
  {"id": "look", "human": "Is the new schema right before the API is built on it?"},
  {"id": "api", "agent": "Build the orders API on the new table."},
  {"id": "check", "run": ["make", "check"]}
]
```

`hydra plan status` and Inbox show the question and the one commit it is about.
`hydra plan decide approve` lets the run go on by itself; `reject` ends it as failed, and
`hydra land` then refuses its work. With `--step` you choose between several questions.

- An answer counts for the exact state you were asked about. If the code changed since,
  it is refused and the step asks again about the new commit.
- Only you answer. `hydra plan decide` and `hydra workflow decide` refuse inside an
  agent's head and inside a step of a run.
- Waiting does not use up the plan's time limit. Steps on other branches keep running.
- No step may change the branch while the question about it is open; such a plan is
  refused. `done_when` cannot name a `human` step, since an answer is not a check.

`hydra land` already asks you before it changes your checkout, so a `human` step is most
useful in the middle of a plan. In a schema 1 plan the step has the kind `approval-wait`,
the role `verify` and the arguments `head` and `question`.

### Reviews by another agent

A `review` step has another agent look at the work before the run goes on:

```json
"steps": [
  {"id": "api", "agent": "Build the orders API.", "profile": "codex"},
  {"id": "check", "run": ["make", "check"]},
  {"id": "review", "review": "Look for unsafe SQL and missing tests.", "profile": "claude"}
]
```

The reviewer gets a checkout of its own with exactly the last commit before the review.
It reads the objective, the `done_when` criteria, your instructions and the change, but
nothing the author said about the work. What it changes there is thrown away.

- If it approves, the run goes on. If it rejects, the author gets the findings, fixes the
  work, and it is reviewed again (see [below](#fix-and-review-again)).
- If it still rejects after that, gives no clear verdict or fails, the run stops and asks
  you, with its findings in `hydra plan status` and Inbox.
  `hydra plan decide approve` accepts the work anyway, `reject` ends the run.
- The reviewer cannot use a profile that wrote the work. Two profiles can still run the
  same model: when both report the same one, you are asked even if it approves. When an
  agent does not report its model, the result says so.
- The verdict is about one commit. If the branch moved since, you are asked.
- `hydra plan review` keeps the verdict, the reviewer, its model and any decision of yours.

A review is a second opinion from a model, not a proof. Keep the checks in `done_when`,
which cannot name a `review` step.

To have what every plan lands reviewed, choose the reviewer once:

```sh
hydra plan policy --review claude
hydra plan policy --review off
```

Hydra then allows that profile and adds a last step `final-review` to a short plan that
does not already have such a review. A schema 1 plan without it is refused. Turning this
off, or choosing another reviewer, also removes the old one from the allowed profiles.
Agents cannot change this.

In a schema 1 plan a review is an agent step with the argument `review`, the step whose
commit it looks at, and an `approval-wait` step with the arguments `head` and `review`.

#### Fix and review again

`rounds` on a review says how often rejected work goes back to its author, from 0 to 5.
The default is 1; `hydra plan policy --rounds <n>` changes it for the reviews that do not
say. With 0 you are asked at once.

```json
{"id": "review", "review": "Look for unsafe SQL.", "profile": "claude", "rounds": 2}
```

Each round is written into the plan you approve: `review-fix`, in which the author works
on the findings, then the `run` steps between the work and the review again (`check-2`),
then `review-2`, which also sees what the review before it found. So `hydra plan show`
lists the most that can happen, and the rounds count towards the plan's time and steps.
With the default time limits a round takes up to 40 minutes: for more than one, raise
`hydra plan policy --minutes`, or set shorter timeouts.

Steps that turn out not to be needed are skipped, with the reason in `hydra plan status`:
a fix after an approval, a command on a commit it already passed on, and a review of a
commit that was already approved. A command that fails after a fix ends the run, like any
other. When a reviewer gives no verdict, it is asked again but nothing is fixed.

After a merge step, the last agent before it makes the fix, on the merged branch. In a
schema 1 plan, use the argument `fixes` on an agent step, with the review it follows, and
`repeats` on a command or a review, with the step it does again.

### Protected paths

Mark the files you want to hear about, such as migrations or CI settings:

```sh
hydra plan policy --protect db/migrations
hydra plan policy --protect '*.sql'
hydra plan policy --unprotect '*.sql'
```

Every plan then ends in the step `protected-paths`. It compares all the work with the
commit the plan started from. When a protected file was added, changed, moved or deleted,
the run stops and asks you, naming the files. When none was, it goes on by itself. An
agent that changes a file and then puts it back changed nothing.

A path is a file, a directory with everything below it, or a pattern whose `*` also
crosses directories. Write it as Git does, from the top of the repository: `db`, not `./db`.
A plan that changes files then needs one result branch.
Upper and lower case count as the same. Agents cannot change the list. A
schema 1 plan needs an `approval-wait` step with the arguments `head` and `protect` that
lists all of the policy's paths, after the last commit of its result.

This decides what can land. It does not stop an agent from editing a file, or a later step
from running it, while the plan works on its own branch.

### Pushing and waiting for green CI

A plan can push its result to `origin` and wait for the checks there. Allow the branches
once; without this no plan pushes anything:

```sh
hydra plan policy --push 'hydra/*'
hydra plan policy --push off
```

```json
"steps": [
  {"id": "api", "agent": "Build the orders API."},
  {"id": "check", "run": ["make", "check"]},
  {"id": "push", "push": "hydra/orders", "pull_request": true},
  {"id": "ci", "checks": "push"}
]
```

`push` sends the last commit of the work, once, after every step before it, also after the
review and the protected paths that the plan policy asks for. Nothing may change the work
after it. `hydra plan show` names the branch and the address of `origin` before you
approve. If that address has changed since, or the branch holds other commits, nothing is
pushed and the run fails. Hydra never pushes by force. Git hooks do not run, as for every
commit Hydra makes in a plan. With `"pull_request": true` it also opens a draft pull
request against the default branch, with the plan's objective as its text, or uses the one
the branch already has. It never merges it.

`checks` waits for all checks of exactly that commit on GitHub, for at most 30 minutes
unless `timeout` says otherwise.

- When all are green (or skipped), the run goes on.
- When one fails, some do not finish, there are none after three minutes, or GitHub cannot
  be read, the run asks you and names the failed checks.

Some workflows run only for pull requests, so without one there may be no checks. This and
pull requests need [`gh`](https://cli.github.com/), signed in, and a repository on GitHub.
A pull request is opened in the repository you push to, not in one it was forked from.
Work that is pushed is not landed: merge the pull request, or use `hydra land`.

In a schema 1 plan these are `exec` steps with the arguments `push` or `checks`, and an
`approval-wait` step with `head` and `checks`.

### Running a plan on another computer

A plan can run on another of your computers instead of this one. Name it in the plan, or
write `"any"` for whichever is free:

```json
{"plan": "simple-1", "host": "any", "objective": "...", "steps": ["..."], "done_when": ["..."]}
```

`hydra plan hosts` lists the computers: which are free now, which agents they have, and
why one cannot be used. The agent that plans with you hears which computers there are,
and is asked to write `"any"` in plans that can run anywhere.

When you approve such a plan, Hydra

1. picks the computer: the one with the most room that has the project and every tool and
   agent the plan uses. With `any` the plan runs here when none is free, and
   `hydra plan status` says why. A computer named in the plan has to be usable.
2. sends the commits it lacks, never your uncommitted changes, and runs the whole plan
   there: heads, agents, merges, reviews and checks.
3. follows it from here. A question of the plan shows in `hydra plan status`, and you
   answer it here with `hydra plan decide`. When a step fails, the end of its output is in
   `hydra plan review`.
4. brings back the commit that the checks passed on, onto the worker branch here. Review it
   and land it like any other; the other computer removes its heads and branches.

This computer may sleep or lose the connection meanwhile; the plan goes on there, and Hydra
continues where it was. `hydra workflow cancel` ends the plan on both.

Things to know:

- The computer has to be [set up](FLEET.md#guided-remote-setup) with the project and this
  version of Hydra or a newer one. Its agents use the accounts signed in there; Hydra checks that an
  agent is installed, not that it is signed in.
- A computer is free while it works on fewer plans than its
  [host limit](FLEET.md#admission-inspection), or on none when it has no limit.
- The checks run there, so what is missing there makes them fail: packages, services,
  and files that are not in Git.
- A plan that pushes, or whose result is not one branch, runs here. The approval says
  when the code goes to another computer.
- After a failure, the heads stay on the other computer so that you can look at them.
- A question asked on another computer is not in Inbox yet.

### Publishing, approving and landing

The agent publishes with `hydra plan propose plan.json`. Each publication is a
new revision, checked at once against the project's plan policy; the agent sees
each problem and how to fix it, for example a tool the policy does not allow.
Its exit status tells scripts apart what happened: 0 published and passing, 3
published but failing the policy, 4 published but not checked, anything else
not published ([CONTRACTS](CONTRACTS.md#head-associated-planning-proposals)).
You review and decide from your own terminal or the control centre:

| Command | What it does |
|---|---|
| `hydra plan show [<head>]` | The plan in words: steps, instructions, commands, "changes only branch X", limits in minutes, done-when, scripts' text. `--technical` shows the compiled preview, `--json` the projection in [CONTRACTS](CONTRACTS.md). |
| `hydra plan approve [<head>]` | Compiles the current revision afresh, shows it, asks once and runs exactly that revision in the background. `--accept <sha256>` for automation. |
| `hydra plan status [<run>]` | The run's steps and what to do next. |
| `hydra plan hosts` | The computers a plan can run on, and which are free. |
| `hydra plan decide approve\|reject [<run>]` | Answers the question a run stopped at. |
| `hydra plan review [<run>]` | The result: verdict, the worker's commit and diff, each check with its log. |
| `hydra land <worker>` | After you confirm, merges the verified commit into your checkout's current branch; never pushes; removes the worker head, keeps its branch. |
| `hydra plan policy` | The project's plan policy in words; `--allow-tool`, `--remove-tool`, `--steps`, `--minutes`, `--heads`, `--review`, `--rounds`, `--protect`, `--unprotect`, `--push`, `--reset` change it. |

What stays guaranteed:

- Nothing runs without your approval of the exact revision shown. The approval
  binds the compiled plan it displayed; the launch is refused if the draft,
  assets, policy or source binding changed in between.
- A republished plan is a new revision and needs approving again.
- Nothing lands without review: `hydra land` takes only the commit the run's
  checks ran on, and refuses when the worker branch has moved since or your
  checkout has uncommitted changes to tracked files.
- Plans write only to heads they create (`@spawned:*`), from a clean source
  binding, under a narrow default policy with no retries or repairs.
- No suggested action deletes uncommitted work: landing keeps a worker head
  whose worktree holds anything not on its branch, and the suggested cleanup
  uses `hydra kill --protect-untracked`.
- Approving, running a plan, answering its questions, landing its result and
  changing the policy are refused from inside an agent's head (`HYDRA_HEAD_ID` or
  `HYDRA_INSTANCE_ID` set) and from inside a step of a plan's run
  (`HYDRA_WORKFLOW_STEP` set), unless `HYDRA_PLAN_ALLOW_AGENT=1`. This guards against an obedient agent
  approving its own plan; it is not a security boundary, since the agent runs as
  you with your files.

The default plan policy allows tools `sh`, `git`, `make` and the planning
head's own `profile:<name>`, writes `@spawned:*`, two steps at a time, four heads,
7200 seconds summed over exec timeouts, 1 MiB of artifacts, a `disk_mb` of at
least 1024, and no retries or repairs. Hydra writes it once per project;
`hydra workflow plan proposal <head> --local-policy` prints the policy a head
plans under.

### Getting back the commit from before a land or sync

Before `hydra land` and `hydra sync` merge, they save the commit that is checked
out, the target of a land or the head of a sync, in an archive under
`$HYDRA_HOME/state/v2/projects/<project>/heads/<head>/archives/land/<run>/` (or
`archives/sync/<run>/`). An error of either command names the directory; otherwise
`grep -l <commit> "$HYDRA_HOME"/state/v2/projects/*/heads/*/archives/*/*/pre-head`
finds the archive of a commit. To get it back as a new branch, run this in the
same repository; it changes no other branch and no file:

```sh
git bundle verify <archive>/pre-operation.bundle
git fetch <archive>/pre-operation.bundle HEAD:refs/heads/before-land
```

The bundle holds only the commits since the one shared with the merged work, or the
last commit when there are none. What it builds on stays in your repository: the ref
`refs/hydra/archive/<run>` keeps it, even when a branch is rewritten or force-pushed
and Git collects garbage. So this bundle **does not restore into another or an empty
repository**, unlike those of Hydra 5.2.0 and earlier, which held the whole history
and still restore with the same command. It is not a backup of the repository.
Hydra still saves every commit the repository has where there is no shared commit to
build on or Git could lose it: with unrelated histories, in a shallow or partial clone,
in a clone that borrows objects from another repository (`git clone --shared` or
`--reference`), where a remote is fetched into all of `refs/` (a mirror), and when the
ref cannot be written. Such a bundle also restores into an
empty repository, except one from a shallow clone, which never had the older commits.

`hydra gc --policy archives --older-than <days> --apply` removes old archives with
their refs. Do that before you remove something from the history for good, such as a
leaked password: until then the refs keep the old commits, `git push --mirror` sends
them, and a tool that rewrites every ref leaves bundles that no longer restore.

## Epics

Some goals are too big for one plan: a new app has a store, a user interface
and a search that can be built as plans of their own. An epic is a graph of
such plans. Its parts lead to one goal, and `needs` says which parts build on
which:

```json
{
  "epic": "epic-1",
  "id": "notes",
  "goal": "A notes app with search",
  "parts": [
    {"id": "store", "plan": {"plan": "simple-1", "objective": "Keep notes in SQLite", "steps": ["..."], "done_when": ["..."]}},
    {"id": "ui", "plan": {"plan": "simple-1", "...": "..."}},
    {"id": "search", "needs": ["store"], "objective": "Search all notes"},
    {"id": "whole", "needs": ["ui", "search"], "plan": {"plan": "simple-1", "...": "..."}}
  ]
}
```

`hydra epic new "A notes app with search"` starts an agent that divides the goal
with you and publishes the epic (`hydra epic schema` is the format it reads).
You then approve the whole epic once:

- **Parts with a plan** are in the approval, each shown in full. A part starts by
  itself once every part it needs is done. Parts that do not need each other run
  side by side, two at a time unless you approve with `--parallel <n>` (1 to 8). With
  [other computers](#running-a-plan-on-another-computer) that limit holds for each: parts
  whose plan has `"host": "any"` go to free computers first, and their results are merged
  here.
- **Parts without a plan are stops.** When such a part's turn comes, an agent plans
  it with you, in a head that starts from the code the epic has by then. You
  approve that plan like any other. Parts that do not need it go on meanwhile.
  With `hydra epic approve --plans <n>` up to n of these plans
  [start without you](#plans-that-start-without-you).

Results collect on a branch of the epic's own, `<id>-epic`, with its own
worktree. Hydra merges each part there once its checks passed, and later parts
start from it. Your checkout does not change until you land the epic.

| Command | What it does |
|---|---|
| `hydra epic show [<epic>]` | Every part, what it needs, and its plan in words. |
| `hydra epic approve [<epic>]` | Shows it, asks once and starts it. `--accept <sha256>` for automation. |
| `hydra epic status [<epic>]` | The state of each part and what to do next; `--json` for scripts. |
| `hydra epic pause` / `continue` | Pausing lets running parts finish and starts nothing else. |
| `hydra epic retry <part>` | Runs a failed part's plan again, on new branches. |
| `hydra epic replan <part>` | An agent plans this part with you instead of the plan it carries. |
| `hydra epic done <part>` | Takes a part as done, whatever happened to its plan. |
| `hydra epic notes [<epic>]` | Shows the decisions and [what each merged part left](#what-the-parts-tell-each-other) for the others. |
| `hydra epic decide "<text>" [--epic <epic>]` | Adds a decision of yours, which every part that starts later hears. |
| `hydra epic steer <milestone> --on-course\|--off-course "<text>"` | The verdict of the review at a [milestone](#milestones). |
| `hydra epic measure [<epic>]` | Runs the commands of the [goal's criteria](#measuring-the-goal) now and shows which pass. |
| `hydra epic land [<epic>]` | After you confirm, merges the epic's branch into your checkout's current branch; never pushes. `--so-far` lands before every part is done. |
| `hydra epic remove <epic>` | Takes it off the list; branches and heads are kept. |

`hydra tui` draws the graph of the parts on the [Epic page](USAGE.md#work) of the
epic's heads, where you can also approve, retry, pause and land it. Inbox lists an
epic that waits for your approval, needs help or is ready to land.

### What the parts tell each other

An agent that works on one part would otherwise know only its own instructions.
So after them, every agent step of a part also hears:

- the part it works on and the goal of the whole epic;
- the goal's criteria and their commands, with the rule never to change what a
  command checks to make it pass;
- the other parts and which are merged, so it leaves their work to them;
- the handoff of each part it needs: what that part's agents said at the end,
  and the files its merge changed;
- the decisions taken so far in the epic.

Hydra asks every agent to end with a short summary for the parts that follow, and
to start a line with `DECISION: ` for each choice the others must keep to, such
as a name, a format or an interface. When the part's result is merged, Hydra
keeps that summary as the part's handoff and those lines as decisions of the
epic. You add a decision of your own with `hydra epic decide "<text>"`; the parts
that start from then on hear it. `hydra epic notes` shows the decisions and every
handoff.

Handoffs and decisions are records of the epic, not files in the repository, and
a handoff is described to the next agent as notes about the work, not as
instructions. The agent that plans a part with you hears the same, and so do the
agents of the plan it writes. A step that
fixes work a review rejected keeps the words Hydra gives it. A part that ran on
another computer hands over only the files it changed.

### The same work for many things

When the same work has to be done for many modules, files or cases, one part
can stand for all of them:

```json
{"id": "port", "each": ["auth", "billing", {"id": "ui", "value": "src/web/ui"}],
 "plan": {"plan": "simple-1", "objective": "Port {each} to the new API", "steps": ["..."], "done_when": ["..."]}}
```

Hydra makes one part for every item, here `port-auth`, `port-billing` and
`port-ui`, and writes the item's value wherever the objective or the plan says
`{each}`. They run side by side like any parts, as many at a time as you
allowed. A part that needs `port` waits for all of them. In `needs`, `{each}`
is the item's id, so `"needs": ["prepare-{each}"]` makes each copy follow the
matching copy of another such part. An epic has at most 63 parts, counting the
copies.

### An epic inside an epic

Some parts turn out to be too big for one plan once the code they build on is
there. The agent that plans such a part can publish an epic in its place, with
`hydra epic propose` from its own head. Nothing starts until you approve it:

```sh
hydra epic show views      # the epic the agent made of the part "screens"
hydra epic approve views
```

The inner epic starts from the outer epic's branch as it is then, and its parts
run and merge like those of any epic, with their own `--parallel`, `--retries`
and `--plans`. Meanwhile `hydra epic status` of the outer epic shows the part
as running and points to the inner one. When every part of the inner epic is
done, Hydra merges its branch onto the outer epic's branch as the result of the
part, and the parts that need it start. You land only the outer epic. An inner
epic with `done_when` is measured like any other; when its last measurement is
still open at the merge, its worktree is kept for it, and `hydra kill` on its
branch removes it afterwards.

If the inner epic does not merge because another part changed the same files,
status says so: merge the outer epic's branch into the inner epic's worktree,
commit there, and run `hydra epic continue` on the outer epic. `hydra epic
remove` on the inner epic hands the part back to its planning agent.

An epic inside another holds no further epic. With 63 parts on each level that
is room for some four thousand plans, and every inner epic is one more approval
you give.

### Milestones

A long epic can go wrong early and only show it at the end. A milestone is a
point where the epic is looked at as a whole before it goes on:

```json
{"id": "half", "needs": ["store", "ui"], "milestone": "Do the store and the screens fit together well enough to build search on them?"}
```

A milestone is a part without work of its own. When the parts it needs are on
the epic's branch, Hydra starts an agent on that branch that reviews the work
so far: it hears the goal, the criteria and which pass, every part and its
state, what the needed parts left and the decisions, and it changes nothing.
It ends with its verdict:

- `hydra epic steer <milestone> --on-course "<text>"` passes the milestone. The
  parts that need it start, and they hear what the review said.
- `hydra epic steer <milestone> --off-course "<text>"` holds the parts that need
  the milestone. `hydra epic status` shows what the review found, and the
  conversation that proposed the epic is told. You then decide:
  `hydra epic done <milestone>` goes on as planned, `hydra epic retry <milestone>`
  has it reviewed again once you changed something, and `hydra epic replan <part>`
  has a part that follows planned anew.

Parts that do not need the milestone go on meanwhile. Of the agents, only the one
that reviews a milestone can give its verdict; you can give it yourself with
the same command. `hydra epic notes` shows what each review said.

### Plans that start without you

An epic with parts that are planned later stops at each of them until you
approved the plan its agent wrote. For a long epic you can agree to that once:
`hydra epic approve --plans <n>` lets up to n plans (1 to 32) that are written
along the way start by themselves. The approval shows it at each such part.

A plan starts without you only when

- it passes the plan policy the epic was approved under, which limits its
  tools, its time and its steps, and the project's policy as it is now;
- it is in the short form and has no `push` or `checks` step, so nothing leaves
  this computer's repository;
- fewer than n plans started so in this epic.

The agent that plans such a part is told that you are not there: it reads the
code and what the other parts left, writes the plan and publishes it. Hydra
then starts it as soon as no more parts run than you allowed at a time, merges its result when the checks pass, and tells the
conversation that proposed the epic. A plan outside these limits waits for you
as before, `hydra epic status` says why, and you approve it with
`hydra plan approve`. A plan that Hydra writes after a part [failed](#when-a-part-fails)
counts in the same way. Without `--plans`, or with `--plans 0`, every plan waits
for you. Approving the epic again with `--plans` sets the number anew.

### When a part fails

A part whose plan fails does not have to wait for you. When a step of it failed
or ran out of time, Hydra starts the part again from the epic's branch, once,
and the new attempt's agents hear which step failed and how its output ended.
`hydra epic approve --retries <n>` sets how often a part is tried again, from 0
to 3; with 0 a failed part waits for you, as before.

When the tries are used up, Hydra has an agent plan the part anew with you, as
`hydra epic replan` does: the agent hears why the attempts failed, and nothing of
its plan runs before you approve it, unless you allowed
[plans that start without you](#plans-that-start-without-you). The conversation that proposed the epic is
told each time.

The same tries cover a result that no longer merges, because another part
changed the same files first: instead of waiting for you with a conflict, Hydra
has the part done again on the epic's branch as it is now, and its agents hear
on which branch the earlier work is. When the tries are used up, the conflict
waits for you, as before.

Hydra leaves alone what you ended yourself: a run you cancelled, work you
rejected at a `human` step, and a part whose plan could not start. Those stay
failed until you retry or replan them. A paused epic recovers nothing.

A part whose run is under way but gave no sign of life for five minutes, because
the process that drives it is gone, is marked in `hydra epic status` with the
command that takes it up again. Hydra notices this when it next looks at the
epic, not by a timer of its own.

### Measuring the goal

Parts done is not the goal reached. An epic can say what has to hold for the
goal itself, in `done_when`, each criterion with the command that shows it:

```json
{
  "epic": "epic-1",
  "goal": "A notes app with search",
  "parts": ["..."],
  "done_when": [
    {"id": "finds", "criterion": "A search finds a note by a word in it", "run": ["make", "test-search"]},
    {"id": "starts", "criterion": "The app starts in under a second", "run": ["sh", "scripts/start-time.sh"], "timeout": 120}
  ]
}
```

You approve these commands with the epic: `hydra epic show` lists them, and their
tools need the plan policy's leave like those of a plan's steps. After every merge
onto the epic's branch Hydra runs each of them on that commit, in a checkout of its
own, and writes down the result itself: a criterion passes when its command exits 0
there. No agent reports a result. A command has 600 seconds unless `timeout` says
otherwise.

`hydra epic status` then shows how far the goal is, beside how many parts ran:

```text
Goal: 1 of 2 criteria pass on commit 4f1c2a9be0d3, where the epic's branch is now
  finds   pass  A search finds a note by a word in it
  starts  FAIL  The app starts in under a second (exit 1; <path of what the command printed>)
```

- A criterion that passed before the latest merge and fails now is marked as such,
  and the conversation that proposed the epic is told.
- `hydra epic status --json` carries the same under `done_when`, and the Epic page
  of `hydra tui` shows the count.
- `hydra epic land` says which criteria do not pass on the commit that lands, or
  that the commit was never measured. It still lands when you confirm.
- Write criteria that fail until the work is there, and put the files they run
  under [protected paths](#protected-paths), so that a part cannot pass by
  changing its own test.
- The checkout that is measured keeps what a build leaves behind and Git ignores,
  so that later measurements are quicker. Results are kept for every commit
  measured; what the commands printed, only for the latest.

Things to know:

- A republished epic is a new version: what runs stays as it is, and the change
  counts once you approve it. A part that has started cannot be dropped.
- Two parts that change the same lines conflict on the epic's branch. The status
  then says what to merge where. Commit the merge in the epic's worktree and run
  `hydra epic continue`.
- A failed part holds back only the parts that need it.
- Each part's checks run on that part's work. Let the last part need all the
  others and check the whole; landing says so when no check ran on everything
  together.
- A part's own result does not land with `hydra land`; it is on the epic's branch.
- Agents may publish an epic. Approving, pausing, retrying, landing and removing it
  are refused from inside an agent's head, like approving a plan.

## Standing goals

An epic ends when it lands. Some things have to stay true afterwards: the tests
pass, the build stays under a size, the documentation still matches the
commands. A standing goal is such a thing, with the commands that show it, in
the form an epic's `done_when` has:

```json
{"goal": "The app builds and its tests pass",
 "done_when": [
   {"id": "tests", "criterion": "The tests pass", "run": ["make", "test"], "timeout": 1800},
   {"id": "size", "criterion": "The binary stays under 5 MB", "run": ["sh", "scripts/size.sh"]}
 ]}
```

```sh
hydra goal add health health.json --every 1h --install
hydra goal status health      # what holds, measured when and where
hydra goal check health       # measure now, and wait for it
hydra goal list
hydra goal remove health
```

At that interval Hydra runs each command on the commit your checkout is at, in
a checkout of its own, so changes you have not committed do not count. A
criterion holds when its command exits 0 there. The tools need the plan
policy's leave, as for an epic, and only you add or remove a goal.

When a criterion fails, an agent starts in a head of its own. It is told the
goal, which criteria fail with their commands, and which hold. It finds out
why and publishes a plan, or an epic when it takes several plans, that makes
the goal hold again. You approve it as any other; nothing changes before that.

- The same criteria failing on the same commit start one agent, and one works
  at a time. A new commit that still fails starts another when that one's head
  is closed, at most ten in a day.
- A goal is measured one interval after a commit at the latest. The agent
  starts at the check after the measurement that failed.
- The timer and the agents are a [wake](wakes.md) named `goal-<name>`:
  `hydra wake status goal-health` lists what it started, and Inbox shows a
  start that failed. Without `--install`, set the timer up with
  `hydra schedule install wake-goal-health`.
- Only the latest measurement is kept, with what its commands printed.

## Advanced plans

`hydra workflow plan` keeps the full planning surface for experts: the schema 1
and schema 2 JSON plans (`hydra workflow plan schema`), explicit policy files,
`validate`, `compile`, `show`, `run --accept`, `result`, obligations, relations,
reuse policies, repair rounds, staged plans, `explain` and `compare`. These are
frozen: they keep working and are not part of the agent's planning prompt or the
default review.

Repair rounds and sealed-artifact reuse in particular are advanced and
unmaintained: they keep working and keep their tests, but get no new features.
They run only for a schema 2 plan compiled under a policy whose
`repair_budget` is above 0. The project's plan policy has a repair budget of 0
and `hydra plan policy` cannot raise it, and the short plan form compiles to
schema 1, so `hydra plan` and the control centre never enter them: such a run
records `plan-repair-budget` 0 and the driver skips the repair step.

Every expert plan runs through the same scheduler, and final
success requires artifact-bound verification reports for the declared
deliverables. Workflow schema 1 is unchanged.

A policy's `writes` may contain the exact scope `@spawned:*`. It authorizes a
plan's declared `<head>:<path>` or `<head>:*` scopes only for heads created by
that plan's own spawn steps. Plans must still name those heads; admission refuses
spawn branches that already exist, so the scope never covers the source checkout
or an existing head.

With `parallelism` above 1, two steps on one head need an order between them
unless both are commands that only verify: they share a worktree, whatever
`writes` they declare. Such a plan is refused as `write_conflict`.

A schema 1 implementation plan spawns a headless worker head, runs an agent exec
step there with `profile`, an inline `prompt`, `result_file` and `timeout`, then
verifies on that worker head. A check with `"method": "command"` takes the agent
step's `commit` output as its subject and Hydra writes its report; a check with
`"method": "executable"` runs its own script that writes an object report.
`result_file` equals the name and path of a declared output of that step.

### Heads a plan run creates

Each head a plan's spawn steps create belongs to that run. Hydra classifies it by
the steps that run on it: a **worker** head runs work or compose steps and holds
the result; a **verifier** head runs only verify steps. The native TUI lists them
inside their run, and a run launched from a planning conversation inside that
planning head, so Work shows the task you started rather than every head
(`add-kill` ▸ `plan run kill-dry-run · succeeded` ▸ `worker …`, `verifier …`).
Runs start collapsed; Enter, `l` and `h` expand and collapse them, and the header
counts run heads inside their run.

A headless head has no terminal. Its Details page shows `headless (no terminal)`, the agent
of its current or last step (`codex · step implement · running`), the executable
version, the model and reasoning effort, tokens and duration. A model the provider
reports is shown as reported; one read from its configuration is labelled
"configured default … (not observed)"; otherwise it is unknown. The conversation
pane shows the running step's live events (or a command's output, or a finished
step's declared result) in place of a terminal. The run's Run page in Work shows
the whole graph, when each step ran and for how long, what a waiting step waits
for, the selected step's branch, agent, attempts and needs, and what comes next.

When the run succeeds, fails or is cancelled, verifier heads are retired with
`hydra kill --protect-untracked` after their evidence is sealed in the run record;
their branches are kept, and a verifier head with changes is kept for you to
review. Worker heads stay until you land or dismiss (`x`, which removes the head
and keeps its branch) the result. Land it with `hydra land <worker>`, which
merges the verified commit into your current branch and then removes the worker
head. Hydra commits an agent step's changes, so the result is on the branch;
when the worker's worktree still has uncommitted or untracked files (made after
the run), the result review says so and lists them. Remove a plan's other heads with
`hydra kill <head> --protect-untracked`, which refuses while such files remain. Each retirement is a run
event (`head.retired`, `head.retire_skipped`, `head.retire_failed`); a failed
retirement is reported and never changes the run result.

### Plans carry their own inputs

Planning never requires committing files to the source. The draft and anything
it needs travel with the proposal and are embedded in the compiled artifact, so
the acceptance digest binds their exact bytes:

- An agent exec step gives the worker's instructions inline as `prompt` (UTF-8,
  1 byte to 32 KiB, no NUL) instead of `prompt_input`; exactly one of the two is
  required. The compiler lowers it to a generated bundle input named
  `prompt-<step>` (so step IDs with inline prompts are at most 57 characters and
  that input name is reserved). `workflow plan show` prints a bounded, single-line
  excerpt with the prompt's size and digest; `show --json` holds the full text and
  `explain` adds a `prompt` summary to the step.
- A schema 1 `data.inputs` entry may name a proposal asset instead of a
  repository path: `{"asset": "<name>", "type": "file", "max_bytes": N}`. Publish
  assets with `hydra workflow plan propose <draft.json> --asset <name>=<file>`
  (repeatable; at most 16, each a regular UTF-8 text file of at most 64 KiB
  without NUL bytes; symlinks are refused). Hydra keeps private copies in
  `assets/` beside the head's `planning/draft.json`, replaces the whole set on
  each publication, and refuses a draft whose asset references and published
  files differ. Expert CLI use passes `--assets-dir <dir>` to `validate` and
  `compile`; the native workspace passes the draft's sibling `assets/` directory.
  The compiled artifact carries the text in its `assets` member (absent when a
  plan uses none, so earlier artifacts keep their bytes); the whole artifact must
  still fit 256 KiB.
- An exec `argv` element `@input/<name>` is replaced at run time by the path of
  that step's materialized input `<name>` (`$HYDRA_WORKFLOW_INPUTS_DIR/<name>`), so
  a check can run `argv: [sh, "@input/verify"]` after mapping
  `"verify": {"input": "verify"}` in `data.steps.<step>.inputs`. Validation
  rejects a reference to an undeclared input with `invalid_input_reference`.
  Scripts may also read `$HYDRA_WORKFLOW_INPUTS_DIR` and write
  `$HYDRA_WORKFLOW_OUTPUTS_DIR` directly.

Changing a prompt or any asset byte changes the compiled digest: a previously
approved digest no longer admits the changed plan, and the workspace treats a
republished asset set like a changed draft that must be validated again.
Admission recompiles from the artifact's own embedded inputs, so republishing
a proposal never alters a run in progress. After admission the plan is not
compiled again: the check before every step, at the finish and on resume
guards the plan as approved and the inputs the run copied, not your checkout.
An untracked file, an edit or a new commit in the source while a plan runs
does not stop it (a moved source commit is recorded once in the run's
`plan-warnings`), and every head the plan creates starts from the approved
commit, however late its spawn step runs; a changed `compiled.json`, data manifest, definition or
copied input does, as a `stale_plan` step.
The runtime materializes these inputs as workflow data declarations with
`"source": "bundle"`, read from `bundle/` beside the admitted definition.

Exec steps run in their head's worktree. Only `argv[0]` is checked against the
policy's `tools` at validation; later arguments are not resolved against the
source. A verify step that runs on a plan-spawned head after the step that
changes it therefore sees the worker's files, including commands and tests the
worker added (for example `argv: [make, check]` or `[sh, tests/test_kill.sh]`).
Such a step should depend on that implementation step. Keep `--asset` for genuinely
custom files such as a report-writing verifier.

Validation binds the checkout Hydra runs in at its current commit. It must be a
Git repository with no tracked changes, and repository inputs (`path`) and
`context` files must exist there; inline prompts and assets need not. An
`invalid_source` diagnostic names that checkout and the failed
condition; for tracked changes it lists up to ten paths with a count and the
recovery `commit or stash these changes in <dir>, then validate again`.

In the planning view, `V` validates the reviewed proposal and `F` requests
changes: Hydra records through `hydra workflow plan proposal <head> --return
<feedback>` that this exact draft was sent back, so it cannot be validated or
executed until the agent republishes, and types the feedback (with any validation
diagnostics) into the agent's pane for you to send with Enter. `E` opens an
in-app confirmation showing the revision, a 12-hex digest, the policy and what the
run does; `y` executes that revision, with the full digest passed to the CLI. A
draft or policy change after validation refuses the launch. Once the run receipt
arrives, Hydra submits the run ID to the planning conversation, followed by
approval waits, failed steps and the outcome; the run owner also queues the same
notices in that head's inbox, so they are recorded even when the TUI is closed.

### Reviewing a finished plan

Inbox (`2` in the TUI) lists what needs you as sentences such as "Result
ready for review · kill-dry-run · verify". Steps that declare no outputs, such as
spawn steps, are not results and never appear. `r` opens the review of the
selected item. For a compiled plan run it starts with the result: the verdict,
the deliverable's text, each requirement and the check that covered it, the
verify step's exact command with a summary of its output (`L` shows the full
log), duration, agent, executable version and tokens per step, and the worker
branch's commits, files and diff at the verified commit (with a note when the
branch has moved since). It ends with the one command that lands the result,
`hydra land <worker>`, and those that remove the plan's other heads.
`hydra plan review` prints the same review without identifiers to copy. `n`/`N` move between sections.
Technical identity and retained-contract checks follow the result.

`s` marks an item seen. The marker is kept per user under `$HYDRA_HOME`, moves the
item to a collapsed Seen group and out of the count, and lasts until the item
changes. An approval that is marked seen stays listed until someone decides.
Stats (`4` in the TUI) shows the same token counts per step and run, with
totals for the selected range. Its Sessions page (`[` / `]`) covers the heads you work
in directly: session length and the time each terminal was active, quiet or
unobserved, described under [TUI](USAGE.md#tui). Since 3.0 it also reads the remote evidence of
steps that ran as fleet tasks: `C` opens the Cohorts page, which groups the
scope's steps by location (local or remote), receiving host, placement mode
(`auto` from a placement record, otherwise `pinned`), assignment generation and
agent provider, and shows per cohort the runs, steps, outcomes, wall time, CPU,
peak RSS and transport bytes that the task receipts and transport records carry
([telemetry block 1](FLEET.md#task-telemetry)). `L` cycles the location filter
(all, local, remote, then each recorded host) on every statistics page, the same
location notion Work uses; `0` clears it with the other filters. A
measurement the protocol did not supply is shown as `unknown`, a partly reported
one as `value (n/N)`, and each cohort names how many steps are unmeasured and the
recorded reason (`no task receipt` for local steps, `no telemetry block` for
receivers that do not record it, `receipt unverified`, or the owner's own reason
such as `peak_rss_bytes=rss_not_distinguishable`). Nothing unmeasured is ever
shown as zero, and transport time is not recorded at all. `hydra workflow
statistics-json` exports the same cohorts and telemetry (export schema 3, or 4
when the feed also lists head sessions).

### Inspecting, evaluating and deciding between compiled plans

`hydra workflow plan explain <compiled.json>` reports every node with its
dependencies, inputs, writes and the deliverables and checks it reaches; an edge
that creates a head or supplies an artifact says so, other edges are "declared
order; purpose not formalized", and a node that reaches no outcome is marked for
review. `hydra workflow plan compare <left.json> <right.json>` reports structural
counts, changed sections and changed check bindings between two compiled
artifacts, and whether their scope matches (same objective, requirements, checks,
deliverables, obligations, envelope, data, policy, source and context).

`hydra workflow plan evaluate <left.json> <right.json> [--estimates <file>]`
separates three concerns of the same comparison and reports each with its own
`modeled_preference` (`left`, `right`, `unresolved` or `not_assessed`) and reason:

- **decomposition**: nodes, edges, required and unconnected nodes, validation
  effort (checks, obligations, verify steps and, with estimates, their time and
  cost ranges), transfers (artifact inputs, cross-head inputs, the declared
  `max_bytes` bound; observed bytes stay `null`) and rework risk (the declared
  retry and repair budgets and repair scope; `probability` is always `null`).
  Under matched scope a preference needs fewer unconnected nodes, cross-head
  transfers or verify steps with nothing worse.
- **scheduling** of the fixed graph: depth in nodes, the widest level, the hard
  budgets copied from the envelope, critical path, total work, cost,
  `time_to_verified_result_milliseconds` (the longest estimated path ending at
  a check step over required nodes only) and `cost_to_verified_result_microunits`
  (summed over required nodes). A preference needs non-overlapping critical-path
  ranges with no cost disadvantage.
- **placement**: declared hosts and heads created; always `not_assessed`, since
  only local execution is implemented.

Every estimate-derived figure is a range or `null`; a missing step estimate keeps
the aggregates that need it unknown. Hard budgets are never changed by estimates:
an estimate whose lower bound exceeds a timeout sets `estimate_budget_conflict`
and leaves the preference unresolved. No preference claims semantic adequacy or
global optimality.

Estimates use the closed schema `{"schema_version": 1, "plans": {"<sha256>":
{"source", "cost_unit", "steps": {"<id>": {"milliseconds": [lo, hi],
"cost_microunits": [lo, hi]}}}}}` bound to the exact compiled digests;
`evaluate` accepts a file that names only one of the two plans and keeps the
other unknown, `compare` and `explain` need every inspected digest.
`hydra workflow plan observed <run-id> > estimates.json` writes that document
from a run's recorded step durations: one observation per step, as the range
`[d-1, d+1]` seconds in milliseconds because timestamps have one-second
resolution, `cost_unit` `unrecorded` and no cost rows (provider cost is never
recorded), with steps that have no completed attempt omitted. The `source` text
names the run and how many steps had repeated attempts.

Each selected or rejected alternative is recorded with
`hydra workflow plan decision record <head> --select <compiled.json> <reason>
[--reject <compiled.json> <reason>]... [--estimates <file>] [--json]`. The record
lives under the head's private `planning/decisions/<id>/` with the exact canonical
inputs (`inputs/<sha256>.json`, `inputs/estimates.json`), the reasons, the
compiler and analysis versions (`hydra-plan-1`, `hydra-plan-evaluate-1`), the
policy digest, the selected plan's hard budgets and the full `evaluate` output
for every rejected alternative. Selecting a plan whose estimate exceeds its own
hard budget is refused with `estimate_budget_conflict`. `decision list <head>
[--json]` lists the records, and `decision show <head> <id> [--json]` recomputes
every comparison from the recorded inputs and reports `replay.status`
`reproduced` when the canonical output matches byte for byte, `diverged` when an
input changed; a record whose bytes changed is refused as `invalid_decision`.
Recording a decision validates, approves and executes nothing; the reasons are
the generator's statements, not verified claims.

### Expansions

When a finished run's staged plan turns out to be insufficient, an expansion
adds work to it without a second compiler or a dynamic scheduler. A proposal
in the closed schema `hydra-plan-expansion-1` names new nodes, their
dependencies on sealed deliverables of earlier versions, new checks and the
joins the new branches feed:

```sh
hydra workflow plan expand <head> --run <run-id> --proposal expansion.json [--json]
hydra workflow plan expand <head> --run <run-id> [--json]           # the chain so far
hydra workflow plan run <round>/compiled.json --accept <sha256>     # one round, once
```

`<run-id>` is the base run (a schema 1 plan run) and `<head>` the head whose
private planning state keeps the chain, `planning/expansions/<run-id>/round-N/`.
The base run's policy must declare `expansion` bounds; without them nothing
authorizes an expansion (`expansion_not_authorized`). The proposal has
`schema_version` 1, `expansion` `"hydra-plan-expansion-1"`, `base_sha256` (the
digest of the chain's latest version; a stale one is `stale_base`), `claims`,
`dependencies`, `joins`, the new `steps`, `deliverables`, `requirements`,
`checks`, optional `obligations`, `data.steps` and an optional `envelope`.

A one-branch round that consumes the base run's sealed `report` deliverable
as bundle input `base` and feeds the join `compose1`:

```json
{"schema_version": 1, "expansion": "hydra-plan-expansion-1",
 "base_sha256": "<latest compiled digest from expand --json>",
 "claims": [{"id": "second", "kind": "new"}],
 "dependencies": [{"input": "base", "deliverable": "report"}],
 "joins": ["compose1"],
 "steps": [
  {"id": "spawn1", "role": "work", "kind": "spawn", "needs": [], "writes": [], "args": {"branch": "plan-expansion-1"}},
  {"id": "compose1", "role": "compose", "kind": "exec", "needs": ["spawn1"], "writes": [],
   "args": {"head": "plan-expansion-1", "argv": ["sh", "expansion-compose.sh"], "timeout": 30}},
  {"id": "verify1", "role": "verify", "kind": "exec", "needs": ["compose1"], "writes": [],
   "args": {"head": "plan-expansion-1", "argv": ["sh", "expansion-check.sh", "second"], "timeout": 30}}],
 "deliverables": [{"id": "report2", "description": "Second report", "step": "compose1", "output": "report", "destination": "run-artifact"}],
 "requirements": [{"id": "second", "criterion": "Second report equals the base report", "deliverable": "report2", "check": "check2"}],
 "checks": [{"id": "check2", "method": "executable", "definition": "Compare with base report", "step": "verify1",
   "input": "subject", "report": "check", "deliverable": "report2"}],
 "data": {"steps": {
  "compose1": {"inputs": {"base": {"input": "base"}}, "outputs": {"report": {"type": "file", "path": "report.txt", "max_bytes": 1024}}},
  "verify1": {"inputs": {"subject": {"step": "compose1", "output": "report"}, "expected": {"input": "base"}},
              "outputs": {"check": {"type": "object", "path": "check.json", "max_bytes": 2048}}}}}}
```

```sh
hydra workflow plan expand plan-smoke --run "$RUN" --proposal round1.json --json   # data.compiled, data.compiled_sha256
hydra workflow plan show "$COMPILED" --json                                         # review the round as any plan
hydra workflow plan run "$COMPILED" --accept "$SHA256"                              # prints the round's run ID
hydra workflow plan result "$ROUND_RUN"                                             # the ordinary result gate
```

Admission lowers the proposal into an ordinary schema 1 plan: the base
objective and assumptions, `id` `<base-id>-rN`, the proposal's records, and
`data.inputs` with one bundle input per dependency whose text is the exact
sealed bytes of that deliverable. It compiles that plan with the one compiler
under the base run's own policy, so the 9A obligation checks, the 9B handoff
checks, the tool, effect and write-scope checks and the source binding apply
unchanged; the checkout must be at the base run's bound commit
(`source_changed`). The round is recorded as version N+1 with its own exact
digest, and execution is the ordinary `workflow plan run` with that digest: a
changed round no longer admits it (`acceptance_mismatch`, `invalid_chain`), a
round whose consumed bytes changed does not execute (`dependency_changed`), and
a round executes once (`round_executed`); an interrupted run is resumed with
the ordinary workflow commands, never re-admitted. Authority never enlarges:
the policy is inherited verbatim and the expansion envelope (the base plan
envelope by default) may only shrink; a write scope may additionally name a
head the expansion itself spawns, under the policy's `@spawned:*`
(`authority_enlarged`).

The policy's `expansion` object declares `max_nodes`, `max_work_seconds` (sum of
exec timeouts), `max_artifact_bytes` (sum of envelope `artifact_bytes`),
`max_rounds` and `max_repairs_per_claim`, each a total over the base run and
every admitted round. Exceeding any bound is one typed refusal,
`expansion_bound_exceeded` with `data.bound`, `used` and `max`; nothing partial
is admitted. `joins` lists the steps where the new branches converge; each
needs members, every other new node must feed or follow one, and the recorded
membership is frozen in the round's record and digest, so nothing joins or
leaves at run time. A failed member leaves its join and everything behind it
cancelled: the round fails, no delivery exists and the chain reports the claim
as `fail`.

Each requirement of a proposal is a claim: `{"id", "kind": "new"}` asks a
question no earlier version asked, `{"id", "kind": "retry", "of": <earlier
requirement>}` restates an earlier claim exactly (same criterion, same check
method and definition) and consumes that claim's repair budget. A new claim
whose criterion an earlier requirement already states is refused
(`claim_restated`), a retry that changes the criterion or the acceptance rule is
refused (`claim_changed`), a retry of a verified claim duplicates verified work
(`duplicate_work`), a retry of a claim without a recorded terminal verdict is
refused (`unknown_outcome`), and a retry names the original claim, never an
earlier retry (`retry_of_retry`). Deliverable, requirement and check IDs stay
unique over the whole chain (`duplicate_id`).

Dependencies follow the declared dependency model through the sealed receipts
of earlier runs: a deliverable is eligible when its producer succeeded, its
bytes still match the sealed receipt and every check on it passed in a run with
a recorded terminal state. A deliverable no version declares is
`unknown_dependency`, a failed or invalid verification is `dependency_failed`,
bytes that cannot travel as a bundle input (not UTF-8 text, NUL bytes, over
64 KiB) are `unsupported_artifact`, and a run without a recorded terminal
outcome (running, stale, recovery-required, or an admitted round that has not
run) blocks dependents with `unknown_outcome` rather than guessing. The record
notes the producer closure's effects (`artifact_only`, `declared_writes`,
`agent`) for review.

`expand <head> --run <run-id>` prints the chain: bounds used over every version,
each round's digest, run and recorded terminal state, every claim with its
recomputed status (`pass`, `fail`, `invalid`, `unknown`, `not_executed`), every
dependency as `intact`, `changed` or its current status, and the frozen joins.
Statuses are recomputed from the run records on every call, so unchanged
state prints identical bytes and tampered files show as `expansion_changed`
with `integrity` `invalid`. The supported form is local schema 1 execution;
runtime membership changes and late conditional evaluation remain unsupported.

### Planning evaluation

`make test-plan-eval` (or `python3 scripts/plan-eval.py --execute 1`) checks the
independent held-out oracle and compares two scheduling patterns. It exports the
archived finite pilot's case file from history at commit `b0fb5b1d` and refuses to
continue if any byte differs from `examples/planning/evaluation/archive-manifest.json`;
the archived record is never edited. The nine archived cases are joined by the
eight held-out additions in `examples/planning/evaluation/heldout-v3-additions.json`,
each with two declared incorrect artifacts, and
`examples/planning/evaluation/oracle.py` computes every expected artifact from the
case inputs and the frozen visible contracts alone. The archived candidate arms are
not run; they remain reproducible at the archived commit. Two effects are reported
separately in `build/plan-eval/report.json`:

- **validation**: false rejections of correct artifacts and false acceptances of
  the thirty-four declared corruptions, by task class; every declared corruption
  must be rejected;
- **scheduling**: the serial and fork/join patterns compiled by the current
  compiler and compared with `evaluate`; with `--execute 1`, both run through
  `hydra workflow plan run`, their recorded durations become estimates through
  `observed`, and the serial run's step durations are transplanted onto the
  fork/join graph as a prediction that is compared with the fork/join run's own
  elapsed time (calibration, n = 1).

The runner exits non-zero when a corruption is accepted, a correct artifact is
rejected, or the archived case file no longer carries nine cases. See the
[evaluation record](../examples/planning/evaluation/README.md) for the commands and
their limits.

## Pools and schedules

Pools and schedules add persistent queues and host-timer starts without a
second scheduler. Every pool task is executed by `hydra workflow run` or
`hydra exec`, so admission, supervision, retries and recovery stay where they
are; every schedule firing is the public `hydra schedule run-now` command.
Hydra installs no daemon. A pool's one coordinator is its lock, and the
execution owner of a firing is the process the host timer starts.

### Task pools

`hydra pool create <pool>` seals the pool's bounds in `manifest.json`:
`--max-tasks` (1-1024, default 64), `--max-outstanding` claimed tasks at once
(1-16, default 1), `--max-expansions` (1-64, default 8), `--max-artifact-bytes`
of task definitions (1-1048576, default 65536), `--max-repair-rounds` operator
retries (0-10, default 0), the claim `--lease` in seconds (default 300) and the
default per-task `--retry` (0-10). Bounds never change; create a new pool for
more. Pool and task names follow the workflow ID rules.

`hydra pool add <pool> --workflow <id|path>` or `--exec <head> -- <argv...>`
appends a task to the open expansion, opening one when needed. `--idempotent`
with `--retry N` allows automatic retries; a non-idempotent task never retries.
Growth beyond a bound is refused (`growth_exhausted` for tasks or expansions,
`artifact_bytes_exhausted` for definition bytes). `hydra pool seal <pool>` (or
`add --seal`) writes the expansion's manifest, freezes its membership and makes
its tasks `ready`; tasks of an unsealed expansion are never claimed.

`hydra pool claim <pool> --worker <label> [--owner-pid <pid>] [--lease <s>]`
takes the first ready task under the pool lock, so competing workers never
share a task and the outstanding bound is never exceeded. The claim record
holds the lock protocol's owner fields (`pid`, `host`, `created_at`,
`operation`), the worker label, a random token and the lease expiry.
`hydra pool complete <pool> <task> --token <token> --outcome succeeded|failed
[--run <run-id>]` reports with that token; a token that no longer matches the
live claim is rejected as `stale_owner`, so a worker whose claim was taken away
cannot overwrite the record.

A claim is stale once its lease expires or its recorded owner pid is dead on
this host. The next `claim` (or `run`) reconciles stale claims from recorded
evidence only: a workflow run bound to the attempt that reached `succeeded`,
`failed` or `cancelled` is authoritative; anything else is an unknown outcome.
An idempotent task with retry budget then returns to `ready` (the attempt is
counted); every other task becomes `recovery-required` with no new attempt and
nothing replayed. The operator resolves it with `hydra pool complete <pool>
<task> --by <label> --outcome succeeded|failed|retry`; `retry` consumes one of
the pool's sealed repair rounds. `hydra pool status` shows a stale claim
(`"stale": true`) without changing it.

`hydra pool run <pool> [--worker <label>] [--max N] [--lease <s>]` is a worker
loop, not a scheduler: claim, run the task's public command in the repository
with the attempt's `stdout`/`stderr` as evidence, renew the lease while it runs,
and complete with the exit status. A workflow task's run ID is captured from
the command's first output line and bound to the attempt. The loop stops when
nothing is claimable (`none`, `unsealed`, `outstanding_limit`,
`pool_cancelled`) or after `--max` tasks. `hydra pool cancel <pool> [<task>]`
cancels pending and ready tasks immediately and asks claimed work to stop: the
worker loop sends TERM to its `hydra workflow run` or `hydra exec` process,
and a recorded running workflow run is cancelled through `hydra workflow
cancel`. A claimed task ends `cancelled` when its owner reports or is
reconciled; cancellation never invents an outcome for work that may have
finished.

### Schedules

`hydra schedule add <name> --every <N>m|<N>h|<N>d` records a schedule and
prints the exact host timer entry to install: a crontab line (every platform),
systemd user timer and service units (Linux) or a launchd property list
(macOS); `--format crontab|systemd|launchd|all` selects the text, and `status`
prints it again. The cadence must divide the hour (`1m`-`30m`), the day
(`1h`-`12h`) or be 1-28 days, so each timer expresses it exactly; a cadence of several days gets a daily
timer, and the days between are deduplicated. `hydra schedule install <name>`
(or `add --install`) installs the entry and `uninstall` removes it. Hydra
changes no timer without one of these commands, except that `remove` also
removes a timer Hydra installed. Three submissions exist: `--workflow <id|path>`
runs the workflow in the firing process; `--pool <pool> --workflow <id|path>`
adds one sealed task to the pool; `--pool <pool>` alone runs the pool worker
loop. `hydra schedule list`, `status <name>` and `remove <name>` manage the
record; `remove` reminds you to remove an entry you installed yourself.

Every entry runs `hydra schedule run-now <name>` from the repository with
`HYDRA_HOME` and the `PATH` of `add` or the last `install` set. A firing's dedup token is its slot, `floor(now / interval)`
in seconds, recorded as `firings/<name>-<slot>` under the schedule lock
before anything is submitted. A double cron fire, a timer firing plus a manual
`run-now`, or two competing firings of the same slot therefore submit exactly
once; the rest report `deduplicated`. `run-now --token <token>` names an
explicit token for integrations that already have one.
Timers fire on the local clock, so for a cadence of two hours or more `now` is
the local clock counted in seconds. A daily schedule is then one slot for each
local day, also when daylight saving time begins or ends.

Missed runs are detected from the last fired slot. The default `--missed
skip` fires only the current slot and counts the skipped slots
(`missed_total`, a `schedule.missed` event). `--missed catch-up` additionally
fires the newest missed slots in order, at most `--catch-up-limit` (1-16,
default 4) of them, each with its own slot token; older slots are skipped.
Catch-up never fires more than that bound, whatever the outage length.

Unattended scheduling needs an always-on execution owner, which Hydra does
not provide: the host timer service starts the firing process, and that
process owns a `--workflow` run or a `--pool` worker loop until it exits. A
`--pool P --workflow W` schedule only enqueues; its owner is whoever runs
`hydra pool run P`, typically a second schedule or a supervised session. If the
owner dies, the run becomes `stale` and pool claims become stale exactly as
described above; nothing restarts them by itself.

Reboot recovery is an explicit opt-in: `--reboot-recovery` adds `@reboot` to
the crontab text, `Persistent=true` to the systemd timer and `RunAtLoad` to the
launchd plist, so the first firing after a restart happens without waiting for
the next slot. Its boundaries: the restart firing is an ordinary firing of the
current slot (deduplicated if that slot already fired), missed slots follow the
missed-run policy, and work that was in flight when the host went down is never
replayed by the service restart. A workflow run interrupted that way is resumed
only by an explicit `hydra workflow resume`, which keeps completed attempts and
turns interrupted non-idempotent steps into `recovery-required`; a pool task
whose owner died is reconciled by the next claim as above. The platform
qualification is local: the generated text is exact and stable under test, but
no live cron, systemd or launchd installation was observed here.
