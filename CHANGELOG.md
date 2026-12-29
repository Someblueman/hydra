# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.0.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added
- **Alerts on your phone.** `hydra notify phone on` sends an alert when an agent of any
  project needs you and nobody answered for 20 seconds. It goes through ntfy, a server of
  your own or a program of yours, and names the project and the branch, never the command
  or the question. Settings has a switch for it. See
  [Alerts on your phone](docs/USAGE.md#alerts-on-your-phone).
- **Answer agents from your phone.** `hydra phone start` serves a private page with every
  agent that waits for you, in any project: allow or refuse, answer its question, write the
  next message, or look at its terminal first. Tailscale carries it to your own devices, and
  each phone is paired with a code. With phone alerts on, a tap on an alert opens it. See
  [Answer from your phone](docs/USAGE.md#answer-from-your-phone).
- The terminal library behind `hydra tui` has its own repository,
  [Kettle](https://github.com/Someblueman/kettle), under the MIT license.
  `scripts/sync-kettle.sh` copies changes between it and `src/kettle`; it replaces
  `scripts/package-kettle.sh` and `make test-kettle-export`.
- `hydra wake` starts an agent when something happens outside Hydra: new or updated pull
  requests and issues, what a command of yours prints, events another program sends, or
  simply at an interval. Each event starts one agent, with limits on how many run. On GitHub
  only items by members of the repository count unless you say otherwise. Inbox lists agents
  that did not start and checks that stopped working. The event format and a Jira example are in
  `docs/wakes.md`.
- `hydra schedule install` and `uninstall`, and `add --install`: Hydra sets up the launchd,
  systemd or crontab timer of a schedule and takes it away again.
- **An epic can measure its goal.** `done_when` in an epic lists what has to hold for the
  goal itself, each criterion with a command. Hydra runs these commands on the epic's
  branch after every merge and `hydra epic status`, the Epic page and `hydra epic land`
  say which pass. `hydra epic measure` runs them at once. See
  [Measuring the goal](docs/workflows.md#measuring-the-goal).
- **Standing goals.** `hydra goal add <name> <goal.json> --every 1h` keeps something true
  after the work has landed: Hydra runs the goal's commands at that interval on the commit
  your checkout is at, and when one fails an agent starts, finds out why and publishes a
  plan or an epic that mends it, for you to approve. `hydra goal status`, `check`, `list`
  and `remove`. See `docs/workflows.md`.
- **An epic inside an epic.** The agent that plans a part of an epic can publish an epic
  in the part's place when the part is too big for one plan. You approve it with
  `hydra epic approve`; it starts from the outer epic's branch, and Hydra merges its result
  there as the result of the part when its parts are done. One level deep. See
  `docs/workflows.md`.
- **One part of an epic can stand for many.** `"each": [...]` on a part makes a copy of it
  for every item of the list, with `{each}` in its plan naming the item, and a part that
  needs it waits for all the copies. An epic now holds up to 63 parts instead of 32. See
  [The same work for many things](docs/workflows.md#the-same-work-for-many-things).
- **An epic can have milestones.** A part with `milestone` is a point where an agent
  reviews, on the epic's branch, whether the work so far leads to the goal and whether the
  parts that remain still fit. On course, the parts that need the milestone start and hear
  what the review said; off course, they wait for you. See
  [Milestones](docs/workflows.md#milestones).
- **An epic can go on without you at the parts that are planned later.**
  `hydra epic approve --plans <n>` lets up to n plans that agents write along the way start
  by themselves, when they pass the plan policy and push nothing. Any other plan waits for
  you as before, and `hydra epic status` says why. See
  [Plans that start without you](docs/workflows.md#plans-that-start-without-you).
- **The parts of an epic tell each other what they did.** Every agent of a part hears
  the goal of the epic, its criteria, what the parts it needs left for it and the
  decisions so far. `hydra epic notes` shows them and `hydra epic decide` adds one of
  yours. See [What the parts tell each other](docs/workflows.md#what-the-parts-tell-each-other).
- **An epic recovers from a failed part.** A part whose step failed or ran out of time is
  tried again by itself, once unless `hydra epic approve --retries` says otherwise, and
  the new attempt hears why the one before failed. After that an agent plans the part
  anew with you. A result that conflicts with what another part merged is done again on
  the epic's branch as it is now. `hydra epic status` marks a part whose run stopped moving. See
  [When a part fails](docs/workflows.md#when-a-part-fails).

### Fixed
- `hydra plan status` and `hydra plan review` without a run could show an earlier one when two
  plans started within the same second.
- `retry_on` in a workflow no longer loses its last class when the list is at its size limit.
- Two processes could hold the same lock for a moment. One that checked for a dead owner while
  the owner let go and ended took the next owner for dead.
- A host whose tmux names a development version, such as `tmux next-3.6`, now offers
  terminals to other hosts. It already ran heads of its own.
- Kettle: a line of a graph that runs straight on through a corner point no longer stops there.
- Of several `hydra workflow resume` at the same moment after a driver was killed, two could
  drive the run, and its steps ran twice.
- `hydra tui` no longer reads the project's ended runs again at every refresh. It compared
  their state with a word no run has, so one successful run cost a CLI start every two
  seconds for as long as the control centre was open. They are read again when their
  records change, and every 30 seconds.
- The approval text of a plan shows a command that runs again in a review round in full;
  one longer than about 1,000 characters was cut without a word.
- The approval dialog counts tools and declared writes that do not fit. It could say
  "writes only inside heads it spawns" when a long write path outside them was left out.
- Checks on GitHub that Hydra could not read completely no longer count as green.
- A damaged placement record stops a submission (`record_damaged`). Hydra took it for a
  missing one, wrote a new record over it and could send the task to a second host.
- A policy, agent profile, alias or enrollment record that exists but cannot be reached is
  an error, not a missing file.
- The Plan page shows profile names of 64 characters and every dependency of a large merge
  step in a draft.
- A schedule whose workflow starts an agent now starts it. The timer entries told Hydra to
  skip agents, so the head came up without one and the run still reported success.
- Timer entries carry your `PATH`, so a firing finds tmux and agents outside the system
  directories, such as those of Homebrew.
- Starting a head no longer fails when macOS has no terminal device to give for a moment
  ("fork failed: Device not configured"); Hydra tries again.
- An agent step no longer fails because its agent printed more than 8 MB. Hydra reads the
  output as it comes and keeps only what the receipt needs.
- `hydra fleet retention` works with thousands of runs and tasks. Above about 1,000 it
  answered `incomplete_inventory` and could clean up nothing.
- What a firing starts, such as a tmux server, is no longer stopped with it by systemd or launchd.
- The printed launchd entry is valid XML: its comment came before the XML declaration.
- A host that is off keeps its heads in the control centre and reads `disconnected`. Its
  heads disappeared and it still counted as connected.

If you installed a timer entry before, install it again to get these fixes.

### Changed
- **Large projects are faster.** Measured on the same machine before and after: filtering
  a long event log takes 11 milliseconds instead of 1,137, `hydra group create` with 100 heads 59
  instead of 1,136, `hydra spawn --after` with 100 dependencies 34 instead of 932,
  `hydra workflow list` with 40 files 22 instead of 564, and `hydra workflow validate` with
  3,000 steps 36 instead of 813. The remote side of a project transfer asks Git once about
  all commits, scrolling a long log in the control centre no longer wraps it from the start,
  and an agent without a terminal that has nothing to say is looked at less often.
- A check on a command too long to quote says in its evidence that the command was cut.
- Every tmux command Hydra runs is written in one file, `src/hydra_tmux.c`, for the command
  line and the control centre alike. `make lint` refuses one anywhere else.
- **Hydra is one C program.** Every command now runs in `hydra-fleet`; `bin/hydra` is a short
  script that starts it, and the shell libraries in `lib` are gone. An upgrade removes them
  from `PREFIX/lib/hydra`. Building from source needs a C compiler, JSON-C and pkg-config, and
  `install.sh` builds the program when it can and refuses to install without it, so
  `HYDRA_INSTALL_FLEET` is gone. So are `HYDRA_ROOT` and `HYDRA_CORE_TIMEOUT_SECONDS`: there is
  no library to find and no second program to wait for. `hydra doctor` names the program where
  it named the libraries.
- `hydra snapshot` answers in 3 milliseconds instead of 35. `--native` and `--shell`, which chose
  between two implementations, are accepted and change nothing. A project without any head no
  longer makes it slower, and `hydra state verify` refuses a head whose current instance has an
  ID of another kind, as `hydra snapshot` does.
- `hydra state rollback` puts the state back with two renames, while no command can write it.
- `hydra help`, `hydra COMMAND --help` and the completions of bash, zsh and fish are written
  from one table, so they no longer differ from each other. Help lists every option of a
  command, the completions know the subcommands and options of every command, the values an
  option can take, and offer files where a file is meant. Generate your completion script
  again to get this. `hydra dashboard-exit --help` no longer closes the dashboard, and
  `hydra integrate --help` shows its full usage.
- `hydra exec`, `diff`, `review` and `provenance` run in `hydra-fleet` and need it. A
  command in one head costs 0.03 seconds instead of 0.1. With `--jobs`, the next head starts
  when any one is done; before, all of a batch had to finish. An unknown option is refused
  instead of being run as the command. A command that ignores its timeout and is then killed
  gives its place on the computer back.
- `hydra plan` and `hydra workflow plan` run in `hydra-fleet`. Refusals that printed nothing,
  such as a tool name with a space for `hydra plan policy --allow-tool` or a plan that
  another command is changing, now say what was wrong and what to do.
- `hydra init`, `agent`, `capabilities` and `path` run in `hydra-fleet`. `hydra agent locate
  --json` and `hydra agent doctor` ask all agents for their version at once and not one after
  the other. An option that lacks its value is refused: `hydra init --worktree-root --json`
  put worktrees into a directory called `--json`.
- `hydra doctor`, `cleanup`, `gc`, `du` and `worktree` run in `hydra-fleet`. `hydra doctor`
  fails when the helper is missing, because next to nothing works without it, and says how to
  get it. Refusals say what to do next. A stopped head whose worktree Git cannot read counts
  as having changes, so `hydra gc` keeps it, and `--dry-run` wins over `--apply`.
- `hydra epic` and `hydra goal` run in `hydra-fleet`. A refusal says what to do next, and an
  epic whose goal has no criteria no longer gets a checkout to measure it in. The parts of an
  epic inside another stay done once it is merged; they could look unfinished.
- `hydra land`, `sync`, `integrate` and `context` run in `hydra-fleet` and need it. A refusal
  says what to do next. A sync takes 0.2 seconds instead of 0.4. When an `integrate train`
  is interrupted right after a merge, `integrate resume` runs the checks of that merge first;
  they could be left out. The approver of an integration can no longer hold a tab or line break.
- `hydra workflow`, `hydra tui`, `hydra events` and `hydra adapter` go straight to
  `hydra-fleet`, and the control centre reads its runs, attention items, evidence and session
  statistics there. The list of runs takes 0.01 seconds instead of 0.17. The output of a head
  used by two steps that started in the same second is that of the later step of the run. A
  run with one damaged step no longer hides its other steps.
- `hydra init` refuses a repository whose path holds a line break and says so.
- `hydra claim`, `scope`, `collision`, `resource`, `gate` and `admission` run in `hydra-fleet`
  and need it. A refusal says what was wrong, such as the option, the port range or the head,
  where one message stood for all of them. `collision` no longer deletes expired claims; it
  passes over them, and `claim add` and `claim list` delete them.
- Inbox no longer starts programs at every refresh when every workflow run has
  ended and nothing was recorded since; a mark made in another window can take 30
  seconds to show there. Runs that have not ended are still read every time.
- The control centre counts uncommitted files only in the worktree of the head
  Work shows, at once when it is selected, instead of in up to five worktrees at
  every refresh. A worktree in which neither the agent nor Hydra did anything is
  read at every third refresh, so a file changed from outside while the agent is
  silent can take about six seconds to show; `ctrl+r` counts now.
- Landed epics no longer cost `hydra tui` time every four seconds.
- A very long line in the diff page (a minified or lock file) no longer slows down every key.
- `hydra tui` reads the agent's output shown in Work once and not again for every frame.
- `--placement auto`, `hydra plan hosts` and plans for `"any"` host ask all computers at
  once. They asked one after another, so eight that each took a second took eight.
- `hydra send` and `hydra recv` run in `hydra-fleet` and need it. A message is taken from
  the queue only once it was printed, and a failed send says why.
- `hydra list` and `hydra status` run in `hydra-fleet` and need it. With 49 heads and 300
  stopped ones the list took 4.8 seconds and now takes 0.03. Git and GitHub are asked about
  all heads at once. When GitHub cannot be
  asked, the last known state of a pull request is shown.
- `hydra lifecycle` and `hydra wait` run in `hydra-fleet` and need it. A wait notices an outcome
  within a fifth of a second instead of one, and refuses an unknown condition as JSON too.
- Recording an event and `hydra events` run in `hydra-fleet`, so starting, resuming and
  finishing a head need it. Recording one took 40 milliseconds and now takes 3.
- `hydra outcome`, `hydra notify` and `hydra adapter ingest`, `activity` and `watch` run in
  `hydra-fleet`. A status that an agent reports is recorded in 18 milliseconds instead of 88.
  You are notified of an event whichever command recorded it; `hydra doctor` and
  `hydra cleanup` told nobody.
  `hydra events repair` no longer takes seconds on a long log.
- `hydra admission` runs in `hydra-fleet`. Commands that wait for a place cost almost
  nothing: four of them used 11 seconds of processor time in a minute, now 0.03.
- `hydra schedule` runs in `hydra-fleet` and needs it. Its status shows `-` for a firing
  without a run or task, as meant.
- `hydra pool` runs in `hydra-fleet` and needs it. A worker notices the end of a task within
  hundredths of a second instead of one second, and with `--json` a command that names an unknown pool
  says so instead of printing nothing.
- A workflow run that ends right after its last steps no longer leaves their
  `step.succeeded` out of its events.
- Hydra checks files against their digests more than twice as fast, and nine times with the SHA
  instructions of recent Intel, AMD and Apple processors. Inbox gains most in projects
  whose steps write large outputs; every output is still checked in full at each read.
- A run with many short parallel steps no longer stands still for a second when its event
  log is locked for a moment.
- `hydra group status` runs in `hydra-fleet` and needs it. It asks tmux once and not twice for
  each head.
- `hydra claim list` runs in `hydra-fleet` and needs it. It started six processes for each claim.
- `hydra plan status` and `hydra workflow status` run whole in `hydra-fleet`, however many
  runs there are. A run whose `state` or `graph.tsv` is missing is now said to be damaged,
  with exit status 1; JSON output stays whole.
- `hydra state verify` runs in `hydra-fleet` and needs it. It reports the same faults in the
  same words; it started more than 60 processes for each head.
- `hydra gc --policy archives` runs in `hydra-fleet` and needs it. It and `--policy stopped`
  lock only a head that has something to remove; a dry run of the archives policy takes no
  lock.
- `hydra du` measures in `hydra-fleet` and needs it. The sizes are the same: a file that two
  worktrees share still counts for both.
- When a host answers with a status Hydra cannot use, the error names the part that is wrong.
- Stats loads however many runs a project has: `hydra-fleet` reads their records in one
  process. From about 24 runs on the page gave up before the read was done; 50 runs took 7.9
  seconds and now take 0.06. One unreadable file in a run no longer stops the whole page.
  Without `hydra-fleet` the feed says that it cannot show runs.
- Stats reads its figures again every 30 seconds instead of every two, and at once when you
  open it, change a filter or the range, or a run starts, waits or ends. The status line says
  how old they are.
- The end of a Codex turn reads only the end of the session files of other heads, where the
  account's limits are. With 25 sessions of 10 MB it took 84 ms and now takes 7.
- `hydra land` and `hydra sync` save only the new commits before they merge. They saved the
  whole history, 34 MB each time in Hydra's own repository. The saved commits restore in the
  same repository, where a ref keeps what they build on, but no longer into an empty one. See
  [getting back the commit](docs/workflows.md#getting-back-the-commit-from-before-a-land-or-sync).
- One host that is off no longer slows the control centre down. Every refresh waited three
  seconds for it; now only the first one does, and the host is asked again in the
  background. A host that is back shows within 30 seconds, or at once with `r`.
- The list, details and logs of tasks on a host no longer read each task's whole source
  package. With 25 tasks of 1.5 MB the list took 64 ms on the host and now takes 4.
- The control centre asks each host one question every two seconds instead of three, and a
  host where nothing changed answers only that: a seventeenth of the work on the host. Over a
  line of 25 ms a refresh takes 80 ms instead of 135. An older Hydra is asked as before.
- `hydra switch`, `tail`, `broadcast`, `wait-idle`, `group`, `dashboard` and `cycle-layout`
  are part of the native program. `hydra tail -f` ends when the session ends, `broadcast`
  accepts `--` before its text, and `group wait` refuses an interval of 0.
- `hydra pr` and `hydra template` are part of the native program. `hydra pr --refresh --all`
  asks GitHub about up to six heads at once, and a refresh that failed says what to do.
- `hydra reply`, and what records that an agent waits for you, are part of the native
  program. A report in an agent's terminal no longer needs a particular `awk` or `stdbuf`.

## [5.2.0] - 2026-12-27

Hydra 5.2.0 installs with one command and no compiler. Plans can ask you, be reviewed by
another agent, push, wait for CI and run on your other computers; epics join several plans
to one goal. Hydra shows when an agent waits for you and lets you answer from Inbox, and the
control centre has a new look, a diff page and a settings screen. It also fixes many
defects, among them cases where work could be lost or land unchecked. The fleet protocol
is the same as in 5.1.0. It is a minor release because some commands
behave differently; read the upgrade notes first.

The automated tests use stand-in agents and hosts on one machine. Reviews and questions in
plans, epics, plans on a real second computer and the account limits in Stats have not yet
been used for real work with live agents.

### Upgrade notes
- **Agents in plan steps may now edit files and run commands**, each under its own agent's
  guard. Before, Codex and Claude Code could not write unless your own settings allowed it.
- **Some plans are refused or fail that passed before.** A short plan needs a run step after
  its last agent step, an agent step that changes no file fails, and an expert plan
  may not run two steps at the same time in one worktree.
- **Keys of the control centre changed.** `1` to `5` open Work, Inbox, Hosts, Stats and
  Settings; `W`, `I`, `H` and `D` are gone. `d` in Work opens the diff page, and `i` the
  technical details it used to show.
- **Existing projects keep their plan limits.** Run `hydra plan policy --steps 2 --minutes 120`
  for the new ones.
- **Resume running heads, and upgrade your other hosts**, to see when their agents wait
  for you: only agents started from this version report it.

### Security
- An agent step of a plan can no longer approve, answer, land or change the policy of a
  plan. The check for "inside an agent" only knew interactive heads, and a run started
  with `hydra plan approve` also passed its own override on to its agents. `hydra workflow
  decide` had no such check. As before, this stops an obedient agent; it is not a security
  boundary.
- A revoked host can no longer return under another name. `hydra remote setup` and
  `hydra remote add` compared only the alias name; they now refuse a host that presents
  a revoked alias's key, as `fleet enroll review` already did. `remote add` records the
  host key, a host trusted through an SSH certificate authority gets one recorded too,
  and `fleet revoke transport` names the other aliases of the same host.
  For a host behind a `ProxyJump`, Hydra now reads the host's own key; it could take the
  jump host's.

### Added
- **A settings screen.** `5` in the control centre opens Settings: the agents for new tasks
  and for plan steps, notifications, a project's plan limits, tools, reviewer and protected
  files, how many runs work at once, colours, animation and how often pull requests are
  checked. Each setting says what it does, and `Enter` changes it, so nothing of this needs
  the command line any more; the commands still work. Colours and the other
  settings of the control centre are now kept (`hydra tui --set`), where before only an
  environment variable or option could do that. See [Settings](docs/USAGE.md#settings).
- **Install with one command, without a compiler.**
  `curl -fsSL https://github.com/Someblueman/hydra/releases/latest/download/get-hydra.sh | sh`
  downloads a ready-built Hydra for macOS or Linux (Intel or ARM), checks it and installs it
  in `~/.local`, with the control centre and workflows. Run it again to upgrade. Each
  installation now carries its own `share/hydra/uninstall.sh`. See
  [Installation](README.md#installation).
- **Plans can run on your other computers.** Write `"host": "any"` in a plan, or in the plan
  of an epic's part, and it goes to a computer that is free: Hydra sends the commits it
  lacks, runs the whole plan there and brings back the commit its checks passed on. You
  answer its questions and land it from here. `hydra plan hosts` shows the computers, and
  the agents that plan with you take them into account. See
  [Running a plan on another computer](docs/workflows.md#running-a-plan-on-another-computer).
- **Epics: several plans that lead to one goal.** `hydra epic new "A notes app"` starts an
  agent that divides a goal into parts, each a plan of its own, and says which build on
  which. You approve the epic once. Parts that do not need each other run side by side,
  and the others start by themselves when their turn comes. A part can also be left
  without a plan: the epic stops there, and an agent plans it with you on the code written
  so far. Results collect on one branch, which `hydra epic land` merges when you say so.
  The control centre draws the graph of the parts on Work's new Epic page, and Inbox says
  when an epic needs you.
  See [Epics](docs/workflows.md#epics).
- **One default agent for every project, and another for plan steps.** `hydra agent default
  claude` sets the agent of new tasks in every project on this computer, and
  `hydra agent default --steps codex` the one that does the steps of plans. Add `--project`
  to set it for one project. See [Default agents](docs/USAGE.md#default-agents).
- **Read what an agent changed, and answer on the line.** `d` in Work opens a page with the
  files and coloured changes of a head since its branch began, new files included. `c`
  writes a note on a line and `S` sends the notes to the agent. `Space` marks a file seen,
  and `L` lands a finished run's result. The technical details that `d` showed are now `i`.
  See [The diff page](docs/USAGE.md#the-diff-page).
- **Stats shows tokens and your account's limits.** Heads with Claude Code or Codex have
  their tokens counted, per session and per day. Beside them stand the 5-hour and weekly
  limits of your subscription, and the fullest one is in the top bar. For this a head's
  Claude Code gets a status line from Hydra, which runs your own if you have one. See
  [Stats](docs/USAGE.md#stats).
- **Inbox, Hosts and the command list say what you can do.** Inbox shows the whole command or
  question of an agent that waits, and the answers as a list you can click. A host's page
  says whether it answers and lists its heads and tasks. `:` describes every command in
  words and names what it would act on. "This machine" no longer says that Enter adds a
  host: it opens the machine's work.
- **A plan can stop and ask you.** A `human` step in a short plan holds a question, such as
  "Is the new schema right before the API is built on it?". The run waits there, Inbox and
  `hydra plan status` show the question and the commit it is about, and
  `hydra plan decide approve` or `reject` (or `Y` and `N` in Inbox) answers it. The run
  then goes on by itself. If the code changed since you were asked, the answer is refused
  and the step asks again. Waiting does not use up the plan's time limit. See
  [Questions for you](docs/workflows.md#questions-for-you).
- **Another agent can review a plan's work.** A `review` step gives one exact commit to an
  agent with another profile than the author's, in a checkout of its own. The run goes on
  when it approves. When it rejects, gives no clear verdict or fails, you are asked, with
  its findings. `hydra plan policy --review <profile>` makes such a review mandatory for
  what every plan lands. See
  [Reviews by another agent](docs/workflows.md#reviews-by-another-agent).
- **Rejected work goes back to its author.** When a review rejects, the author fixes the
  findings, the checks run again and the work is reviewed again. `rounds` on a review, or
  `hydra plan policy --rounds <n>`, caps how often (0 to 5, once by default); after that you
  are asked. The plan you approve lists every round, and steps that are not needed are
  skipped. See [Fix and review again](docs/workflows.md#fix-and-review-again).
- **Plans can push, and wait for green CI.** A `push` step sends the finished work to a
  branch on `origin`, after every check, review and question, and can open a draft pull
  request. A `checks` step waits for that commit's checks on GitHub, goes on when all are
  green, and otherwise asks you. Nothing is pushed until you allow the branch with
  `hydra plan policy --push <branch>`, and the plan you approve names the branch and the
  address. See [Pushing and waiting for green CI](docs/workflows.md#pushing-and-waiting-for-green-ci).
- **Protected paths.** `hydra plan policy --protect <path>` marks files, such as migrations
  or CI settings. A plan whose work changes one stops and asks you, naming the files,
  before it can land; other plans go on without asking. See
  [Protected paths](docs/workflows.md#protected-paths).
- Host setup can put your repository on the host. Run inside a repository, `hydra remote
  setup` offers it as the last step, and `hydra remote project NAME` does it for a host
  that is already set up. The host clones the branch itself when it can read it, else the
  history goes over SSH. No credential is copied, no existing path is written, and the
  repository's `.hydra` commands still need your trust there.
- **A host that finished setup offers what to do next.** In the control centre, "NAME is
  ready" lets you put the repository you are in on the host (you approve the plan first),
  start a task there with one of the agents the host has, or show its work. Before, it
  gave a command with blanks to retype in a terminal. The finished steps fold to one line
  (`d` shows them). `hydra remote project NAME --skip` records that a host stays without
  the waiting project.
- **Hydra tells you when an agent is waiting for you.** It works for Claude Code, Codex,
  OpenCode, Antigravity (`agy`), GitHub Copilot, Gemini CLI, and custom agents that send
  OSC 7501 status reports. A head whose agent stopped
  at a permission prompt or a question is `needs you` in `hydra list`, in Work and
  under Decisions in Inbox, with the question; one that finished its turn is
  `your turn`. `hydra notify enable lifecycle.waiting` (or `lifecycle.turn-ended`)
  adds a notification. Heads started or resumed from this version on report it.
  Claude Code is started with an extra settings file that only adds hooks beside
  yours, OpenCode with an extra plugin, and the output of the others is read for their
  status reports; `HYDRA_NO_AGENT_HOOKS=1` turns that off. Cursor and aider do not say
  when they wait, so their heads stay `running`.
  `list`, `status` and `lifecycle --json` have a new `waiting` member. See
  [When an agent needs you](docs/USAGE.md#when-an-agent-needs-you).
- **Waiting agents on other hosts.** Work, Inbox and `hydra fleet list` also show when
  the agent of a remote head needs you. The host needs this version too.
- `hydra fleet tail` prints the last lines of a remote head's terminal without attaching,
  and `hydra fleet send` leaves a message in a remote head's inbox.
- **Answer a waiting agent without opening its terminal.** Inbox shows what Claude Code
  asks, and `Y` allows it, `N` refuses it with an optional reason and `a` answers its
  questions or writes to an agent that finished its turn. `hydra reply <branch>` does
  the same from a script. An answer reaches only the question it was written for: when
  that one is gone, nothing is sent. `waiting` in `list`, `status` and
  `lifecycle --json` has two new members, `id` and `reply`. Agents on other hosts are
  answered the same way, from Inbox or with `hydra fleet reply`.
- **Pull requests are followed from Hydra.** A head whose branch has a pull request on
  GitHub shows its checks and review in Work. Failed checks and new comments are Inbox
  items, and `F` sends them to a head's Claude Code, checks with the end of their logs.
  Comments by people outside the repository and by bots are kept apart and are sent only
  after a question. `hydra pr <branch> --refresh`, `--status`, `--feedback`, `--send` and
  `--seen` do the same from the command line. It needs `gh`, signed in; the control centre
  asks GitHub once a minute while a head has a pull request or a pushed branch
  (`HYDRA_PR_REFRESH_SECONDS`, `0` for never). Hydra never merges a pull request. See
  [Pull requests](docs/USAGE.md#pull-requests).
- **Agents can work side by side in a short plan.** Agent steps with a `branch` of their
  own run at the same time, and a `merge` step brings them together on the worker branch,
  where the checks run. Hydra does the merge with plain Git; a conflict stops the run and
  names the files. See [parallel steps](docs/workflows.md#parallel-steps).
- `hydra plan policy --steps`, `--minutes` and `--heads` change a project's plan limits.
- The terminal library (`src/kettle`) can draw blended colours and gradients, shadows,
  lines that join where they meet, graph node cards, Markdown and coloured source, and has
  a text box of several lines and one shared clock for motion that stops when nothing
  works. `make example-gallery` shows them.

### Changed
- **The control centre has a new look.** Its dark and light themes are 24-bit palettes
  (the nearest colours on a 256-colour terminal). The top bar, the footer and lists sit
  a shade below the page and dialogs a shade above it. A dialog darkens the page behind
  it and keeps its colours. The selected row is a quiet tint with a bright bar, and its
  status keeps its own colour. Failures are red; before, they looked like warnings. The
  `terminal` theme, 16 colours and `NO_COLOR` still work.
- **A selected run takes the centre of Work.** From 120 columns its page has the wide pane
  and the conversation of its step stands beside it, so one Tab from the list reaches the
  run. Steps are cards with their agent where there is room. The list says under each name
  what the agent does and how far a run is. Marks move while a step works;
  `hydra tui --no-motion` or `HYDRA_TUI_MOTION=off` keeps the screen still.
- **The Plan and Run pages of the control centre show the whole graph.** Steps that can
  run at the same time share a row, and lines run down to what depends on them, small
  enough to fit the side pane; before, about one step fitted. The Plan page keeps each
  step's agent, branch and full instructions after validation, says how many steps run at
  once and names the branch that will hold the result; `d` shows the compiled preview. The
  Run page shows when each step ran and what a waiting step waits for, opens on the step
  that failed, waits for you or runs, and `Enter` opens that step's conversation. The keys
  that panned the old graph (`h`, `l`, `J`, `K`) are gone from the Run page.
- Fleet commands reach a host faster: the calls for one alias share one SSH connection
  instead of logging in each time. The connection closes after 60 seconds without use, is
  replaced when it stops answering, and is closed when the alias is revoked, removed or
  replaced. `hydra remote add --no-multiplex` keeps a separate login for every call.
- A new project's plan policy allows two steps at a time and 120 minutes per plan, up from
  one and 60. Projects that already have a policy keep it until you run
  `hydra plan policy --steps 2 --minutes 120`.
- A short plan whose last agent step has no check after it is refused. Add a run step after
  it and name that step in `done_when`.
- An expert plan with `parallelism` above 1 is refused when two steps can run at the same
  time in one worktree, whether or not they declare what they write.
- A run started by a Hydra before 2.8 keeps its verifier heads until they are removed
  with `hydra kill`.
- A headless process that has exited but was not collected is reported as unavailable
  rather than running.
- The fields of the host onboarding form take the same editing keys as other text fields.
- Guided setup shows `-` for a value a host did not report.

### Removed
- The control centre keys `W`, `I`, `H` and `D`, announced in 4.0 as staying for one
  release. `1`, `2`, `3` and `4` open Work, Inbox, Hosts and Stats. A keys file that still
  names their actions is told which action to use now.
- `hydra fleet tui-data`, which only the control centre before 2.6 read.
- `HYDRA_TRANSCRIPT_MAX_BYTES`, `HYDRA_TRANSCRIPT_KEEP` and `HYDRA_GATE_MAX_BYTES`; the
  defaults they changed are fixed limits.
- Records Hydra wrote and never read again, the reader of a fleet stream version no
  release wrote, and `command` in the rows of `hydra review --json`, which was always null.
- `scripts/bench-attention.py`, which had not worked since 2.6.

### Fixed
- **Work is no longer lost without a word.** An agent step that leaves a Git repository of its
  own inside the worktree fails and says so, instead of committing an empty link. Files the
  agent made that `.gitignore` leaves out are named in the evidence, and landing keeps the
  worktree that holds them. `hydra kill` and the clean-up commands refuse a worktree with commits on no
  branch, a rebase or merge half done, or submodule commits that are on no remote, and look at
  the files once more after the agent stopped.
- **Hydra never acts on another project's terminal.** After tmux restarts, a head's session name could
  be taken by a head of another repository, and `kill`, `broadcast` or `tail` then reached that one.
- **Typed text reaches the agent on screen.** With several agents attached, keys could go to
  the one attached last. When the head you type to leaves the list, keys go back to Hydra.
- `hydra spawn --pr` fetches the pull request and starts from its commits. Before, a branch
  that was not fetched yet became a new, empty one.
- A revoked project stays revoked however its path is written (`/srv/app/`, `/srv//app`).
- With more than 32 runs the control centre shows the unfinished and newest ones, and says
  how many it leaves out.
- Starting several heads at once no longer fails now and then on a busy computer.
- `hydra land` says what happened: a result that is merged already is not "landed" again, a
  merge that Git refused is not called a conflict, and a second landing names the process it
  waits for. `--dry-run` works with Git older than 2.38.
- An expert plan whose steps run in listed order can be landed; Hydra took the wrong step for
  the last one.
- A step that never ran no longer counts as success after `hydra workflow resume`. If the
  interrupted step before it did finish, it runs now.
- After a restart of the computer `hydra workflow cancel` could stop an unrelated program that
  got the run's process number, and `resume` refused for ever.
- The time a project's setup takes no longer counts against a plan's time limit (up to half an
  hour for each head), and `hydra plan status` says when a plan ran out of time.
- Every timer of a schedule of two hours or more counts, also when the clocks change.
- `hydra pr` pushes new local commits, tells a closed draft from an open one, and keeps the
  states of two projects apart. Cancelled checks count as failed, and text that GitHub
  hides in link definitions does not reach the agent.
- A spawn whose setup command failed can be tried again: Hydra removes the branch it made, so
  the next try has the fixed setup.
- `hydra kill` works when typed in the head's own terminal, in repositories below a directory
  such as `José` or `app (1)`, and does not keep other heads from reporting while it deletes.
- `hydra spawn` runs in `hydra-fleet`. A head without an agent starts in 0.19 s instead of
  0.54 s. A branch name git does not allow is refused before a place is taken. Startup
  commands written above `windows:` in `.hydra/config.yml` reach the first configured
  window; without an agent they were typed into a window that was then closed.
- `hydra resume` and `hydra regenerate` run in `hydra-fleet`. Resuming a head without an agent
  takes 0.12 seconds instead of 0.28. When the computer's limit is reached they say so in words.
- A head on an older branch shows only its own changes, not what others added to main since.
- Heads that lost their terminal, and spawns whose setup failed, give their place in the host's
  limit back.
- An interrupted command no longer leaves a lock that blocks the project, and `hydra doctor`
  names such a lock if there is one.
- `hydra broadcast` presses Enter after a line that ends in `;`, and types a word such as
  `Space` instead of pressing that key.
- A headless agent step counts by how it ended: an error that Codex or Pi got over no longer
  fails it, and an agent that stops without finishing its turn no longer passes.
- Token counts of headless steps cover the whole run with OpenCode and Pi, include Claude
  Code's cache, and carry the cost where the agent reports it. Codex heads below a linked
  worktree root are counted too, and Stats keeps working with thousands of old sessions.
- Messages sent within one second arrive in the order they were sent.
- A task placed automatically runs once, also when the connection breaks and a login script
  of the host printed "Permission denied".
- `hydra remote setup` no longer calls a host's key trusted when only its jump host answered,
  and adds a host again that was removed.
- A host that took more than 512 tasks still shows the unfinished and newest ones, and
  `hydra fleet retention` works with more than 1,024 records.
- Upgrading with `install.sh` no longer breaks Hydra commands that are running.
- On macOS a revoked host stays revoked when its name is typed in other letter case.
- What you confirm is what happens: a refresh while a question is on screen no longer turns
  "Interrupt" or "Remove" on another head or worktree.
- What you wrote is kept when a task does not start or feedback cannot be returned; the
  form opens with it again.
- A worktree in which `git status` takes long no longer keeps all heads off the screen.
- The steps of a run whose owner is gone show as `interrupted`, not as working. `r` and `s` on the
  Plan page act on the selected head's own run, and Hosts keeps its selection when hosts
  come and go.
- `hydra tui` puts the terminal back in order, and says so, when its helper is killed.
- `hydra worktree doctor repair` works after heads were removed, `hydra scope check` knows file
  names outside ASCII, and two first commands in a new repository no longer give it two identities.
- **Choosing an agent for one task no longer changes the default.** New task in the control
  centre recorded the chosen agent as the project's default. Projects now keep a default only
  when you set one, and `hydra init` no longer needs an agent when several are installed.
- `HYDRA_AI_COMMAND` had no effect any more; the help and messages no longer name it.
- **Agents in plan steps can do their work.** Steps run headless, where Codex is read-only
  and Claude Code refuses to write unless your own settings say otherwise. Hydra now starts
  them with permission to edit and run commands, with each agent's own guard on: Codex's
  sandbox, Claude Code's auto mode and Cursor's auto-review. `hydra exec --unattended` does
  the same for an agent you start yourself.
- **A plan no longer passes when its agent did nothing.** An agent step that changes no file
  now fails and shows what the agent answered. Before, its checks could pass on the old code
  and the result said PASS with no commits.
- Two heads started at the same moment in one project: the second waits for the first
  one's worktree and setup commands, and says so. It used to give up after a quarter of a
  second, without a message.
- What a workflow step's command prints shows on the run's page while it runs. It appeared
  only after the command had ended.
- With several workers in one plan, the control centre named the first worker's branch as
  the result, also for `L` (land). It now names the branch the check looked at, or says that
  there is no single one. A failed run no longer suggests landing.
- Closing a terminal on macOS also stops background jobs of its shell, as on Linux. A
  shell that was too slow to pass the hangup on left them running.
- `hydra spawn` failed for a head with an agent when `.hydra/config.yml` or a template
  defines `windows:`. The agent now has the head's first window, and yours follow it.
- An alias added with `--multiplex` no longer waits an extra second on its first call, no
  longer keeps timing out after the network drops, and names the host key on every call.
- `hydra land` could land work as verified that no check had tested: an agent step after the
  plan's last check, or a branch that another, checked branch had merged. It now refuses.
- A plan's check could pass on file changes that were not in the commit it vouched for, when
  an earlier command had edited tracked files. The check now fails and names the files.
- A branch a plan created after your checkout had moved on started from the new commit. It
  now starts from the commit you approved.
- `hydra integrate resume` could leave a gate command running when Hydra had been killed just
  after starting it.
- With more workflow runs than the attention list indexes, all changed within one second,
  the newest could be left out.
- Exported statistics escape control characters as JSON requires.
- `scripts/plan-eval.py` counts false rejections against the declared artifact; it compared
  each value with itself.

## [5.1.0] - 2026-12-25

Hydra 5.1.0 is a fix release, and upgrading is recommended: in 5.0.1 a revoked host
could work again if its revocation record became unreadable. It fixes that and
many other defects, most of them found in an audit of the code base, in approvals, fleet
tasks, workflow runs, the shell commands and the control centre. The state and event schemas,
the fleet protocol and the installation layout are the same as in 5.0.1. It is a minor
release because some commands behave differently; read the upgrade notes first.

### Upgrade notes
- **Run existing gates again.** A gate approval now covers the content of the worktree,
  not only the names of its changed files, so an approval given before this version no
  longer matches. Run `hydra gate run` again for each head that needs one.
- **Templates that set `ai_tool:` now start that agent.** A template's `layout:` and
  `ai_tool:` were read and ignored. Remove the `ai_tool:` line from a template that
  should not choose an agent; a choice made on the command line still wins.
- **Scripts may see new failures.** `hydra cleanup` and `hydra doctor` refuse options
  they do not know, `hydra fleet task submit --separate-from` needs `--placement`, and a
  bulk `hydra spawn` exits 1 when a head could not be started.

### Security
- Plan text written by an agent can no longer hide itself from the person approving it.
  `hydra plan show`, `approve` and `review` and `workflow plan show` replace terminal
  control bytes and text-direction marks with `?`, and a line break inside a one-line
  field with a space.
- A revocation record that exists but cannot be read (wrong mode or owner, damaged
  content) blocks its identity instead of being ignored, and `fleet revoke list` shows
  it as `unreadable` with its path.

### Changed
- The test suite runs its independent cases side by side. The programs of `make
  test-tui-pty`, `test-attached-pty` and `test-plan-workspace` run `PTY_JOBS` (8) at a
  time, each through `scripts/run-test.sh` with its own log and by name as `make
  pty-case-<name>`; `test_tui_pty.c` and `test_refresh_cost.c` are split into groups.
  `make test-all` builds everything, lints, then runs every goal in one pool of
  `TEST_ALL_JOBS` (8), and `make test-fast` runs lint, the shell cases and the native
  unit tests together. `make -j4 build-tests` and `sanitize-build` build without running.
- CI starts every job at once instead of after lint, builds in parallel before it tests,
  and uses at most the five macOS runners the repository gets at a time: the fleet cases
  run there once, in the sanitizer build, and the shell syntax check is a step of the
  native job (`scripts/check-shell-compat.sh`).
- Every fleet command follows `HYDRA_STATE_V2_ROOT`.
- The control centre does not approve a remote setup plan that is too long to show.
- `install.sh` brings an earlier local build of the native programs up to date before it
  installs them, and only names the current commit as the source of programs it built.
- `make bench-core` no longer prints `cold_ms`, which was a warm run.

### Removed
- Test checks that could not fail, repeated another check or only looked for a feature
  that is gone, among them `tests/test_session_limit_removed.sh`; the live
  `HYDRA_MAX_SESSIONS` warning is now checked in `tests/test_spawn_ux.sh`.
- Skips that hid a missing tool or a failed step: those now fail. Each refused workflow
  definition in `tests/test_workflow_schema.sh` must name the rule that refused it.
- About 8,300 lines that did nothing or said the same thing twice, with no change to what
  Hydra does: unused functions, options, fields and recordings, wrappers around one call,
  handling for cases that cannot happen, comments that repeat the code, and helpers and
  checks copied between files, which now share one copy.

### Fixed
- `hydra dashboard` takes every head in a small window, stays open inside tmux, and a
  second one leaves the first alone.
- Failures of `recv`, `kill --group`, bulk `spawn`, `gc --policy stopped` and `scope check`
  are no longer reported as success, and a refused argument always says why.
- YAML pane environments, directories and startup commands apply, and layouts split on
  tmux 3.4.
- Pools, schedules, locks and temporary directories survive an interruption at any step.
- The secret filters cover renamed and quoted file names.
- Plans: a step's default order reaches past the previous step, the approval text shows
  whole commands in the order they run, and a workflow step waits for all of its
  dependencies.
- A long opencode run is no longer stopped after 1024 events, and reviews and statistics
  read the model and effort an agent reported.
- An interrupted withdrawal of a fleet task can be completed, and the task never starts.
- Workflows run on file systems that cannot sync a directory.
- The control centre keeps whole pastes and whole characters in its forms, wraps text by
  columns, opens remote hosts with Ctrl+R, and reports background commands that failed.
- The terminal view handles insert mode, wide characters and erased cells as terminals do.
- `uninstall.sh` under sudo finds the invoking user's data, and without a terminal keeps it.
- The Git hooks install in a linked worktree, and the pre-push question can be answered.
- The planning examples say how to build the program that they run.
- A fleet task that ends while its status is being read is no longer reported as
  `outcome_unknown` or its result as `unknown`. A workflow waiting for that task stopped
  as `waiting-remote` and had to be resumed.
- Opening a head whose terminal has gone no longer restarts it twice. When the remote
  observation finished just after the restart, the control centre still held the rows
  from before it, ran `hydra resume --terminal` again and showed "already live".
- Flaky terminal tests. `test_tui_pty.c` waited for a capture to start without reading
  the control centre's output, so on macOS, where a terminal holds about 1 KiB, the
  control centre could block on its first frame and never start it ("early quit observes
  a live capture owner"). `test_attached_pty.c` looked for output that an open form
  covered whenever the shell prompt was short. These and other fixed waits now wait for
  the screen or the file itself. `test_tui_pty.c` took the "0 heads" of the first frame
  for the list and pressed keys before there was a head to select. `test_schedule.sh` no
  longer starts just before a 15-minute slot ends. Waits longer than a second in the
  terminal harnesses last at least ten seconds before they fail; they still end as soon
  as the text appears. The kettle harness never returns from a wait in the middle of a
  frame, so no case checks a screen that is half drawn.
- The multi-pane case of `tests/test_dashboard.sh` worked out what to expect after the
  panes had moved, and so passed only when panes had been left behind; it now expects two
  panes from every head.
- The control centre's account of a draft plan no longer leaves out long instructions,
  arguments and write paths; text that does not fit ends in how much is missing.
- `fleet task submit --placement auto`: a submitter killed after sending a task no
  longer sends the same key to a second host when it is run again.
- A workflow run that waits for approval or remote work is no longer recorded as
  succeeded when the event log cannot be written, and a run with a step in an unknown
  state ends as `recovery-required`.
- The workflow driver no longer spins, fills `events.jsonl` and ignores SIGTERM when a
  step's state cannot be written; it tries again on the next poll.
- `hydra pr` works again (`parameter not set`), and it and `spawn --pr-new` record the PR
  number when the branch has to be pushed first.
- `hydra regenerate` works again (`provenance_capture_instance: not found`).
- The bash completion script loads again (a missing `fi`).
- `hydra group <branch> <name>` and `spawn --group` refuse the names `group create`
  refuses; a name with a space used to break `list --json`.
- `q` in `hydra dashboard` returns the panes to their sessions. A pane that cannot be
  returned keeps running in the dashboard session, which is then kept, instead of being
  killed with it.
- `integrate` refuses a run or group with a candidate that is not ready instead of
  integrating only the candidates before it.
- `kill --all` and `kill --group` read the answer to the untracked-files question from the
  user, not from the list of heads, and `kill --group` shows its errors.
- `hydra collision` reports files with several conflicts and files git cannot merge, no
  longer reports files that merge cleanly, and prints only the path.
- `uninstall.sh --purge` treats a data directory with a space in its path as one path. It
  used to delete the directories its words named.

## [5.0.1] - 2026-11-26

Hydra 5.0.1 is a maintenance release with no change to how Hydra behaves: CLI
syntax, JSON output, state and event schemas, the fleet protocol and the
installation layout are the same as in 5.0.0. It removes retired tooling, old
evidence and unused files, consolidates the review and qualification guides,
adds Python and workflow linting, moves the manual control-centre acceptance
checks into tests CI runs, and makes the test suite independent of the
developer's own git and tmux configuration.

### Changed
- `make lint` also runs `ruff check` over every Python file (rules in `ruff.toml`:
  the defaults plus flake8-bugbear) and `actionlint` over `.github/workflows`, and CI
  requires both at the versions pinned in `quality.json`. Locally a missing tool is
  skipped with a warning unless `HYDRA_LINT_STRICT=1` is set. The harness scripts
  were fixed to pass; no behaviour changes.
- `make visual-review` captures a focused set by default: the Work flow (with Inbox,
  Stats and review) and the Hosts flow at 80x24 and 140x40 in the dark and light
  themes. `VISUAL_REVIEW_FULL=1` (`run.py --full`) captures every flow in every theme,
  including no-colour, as before.
- `make test-usability` runs the `planning` first-use walkthrough and writes `report.json`.
- The five palette exceptions in `scripts/visual_review/lint-known.tsv` name the flows
  and theme they cover instead of every capture; `lint.py` accepts comma-separated globs.
- Assertions moved from the removed journeys into tests CI runs. In `make
  test-plan-workspace`: `tests/kettle/test_first_entry.c` opens the control centre on a
  repository Hydra has never seen and checks that no project is registered or trusted, no
  tmux session starts, the committed workflow is still refused and git status, the tree and
  `.git/info/exclude` are unchanged, also on a reopen after `hydra init --trust`;
  `test_head_removal.c` drives the real removal dialog (cancel keeps the head, an active head's
  terminal process is stopped, a bulk removal removes the clean head and refuses the dirty one,
  keeping its draft, with no "Press Enter to return") and checks the Work selection survives
  a visit to Stats; `test_sign_in_recovery.c` checks a machine with no agent (the new-task
  form offers only `none`, Hosts names the missing agents, no head is created), an
  interactive `hydra spawn --profile --prompt` (agent beside the top bar, Ctrl-] and `q`
  keep the task), a provider that exits needing a login (its instruction on screen, a typed
  command runs in the worktree), a scrollback with no bootstrap export and a one-line banner,
  and Tab and Esc reaching an attached agent as typed; `test_head_changes.c` checks that two
  committed files are not shown as zero in Work, are labelled apart from uncommitted
  changes and are both in `:diff`, and that Tab and Shift-Tab walk the panes and return;
  `test_plan_conversation.c` checks the approval dialog says a changed draft or policy runs
  nothing; `test_terminal_restore.c` checks the Details and the Inbox item for a head whose
  terminal is gone use plain words and offer restart and Open in Work but no removal.
  Also: init keeps a dirty repository's edits and the contents of its untracked, ignored
  and excluded files (`tests/test_init_source_tree.sh`); the new-task form lists only
  available agents (`tests/c/test_tui_pty.c`); an unregistered repository's statistics say
  the project identity is unavailable (`tests/test_workflow_statistics.sh`,
  `tests/test_native_tui.sh`); the planning walkthrough and
  `tests/kettle/test_plan_workspace.c` check git status after entry.
- Dropped with the journeys, not moved: the shell-history file check after a provider exit,
  reattaching at another terminal width and reading the agent process's `/proc` environment
  (U2; `tests/test_spawn_bootstrap.sh` still checks the session environment and the spawn
  transcript); Work or Details saying the agent exited after a failed login (U3; Work
  still reports the session as running); Details of a stopped head, the raw kind and
  confidence appearing only on the Inbox Technical page, and the launch objective in Details
  (U7); the end-to-end two-head approval, resume and handoff run and Stats listing one run
  as `waiting-approval` (U9; `tests/kettle/test_workflow_controls.c` still drives approval
  and resume of a waiting run and `tests/test_native_tui.sh` the handoff Details); empty-state
  and single-agent wording beyond the existing `tests/test_native_tui.sh` fixtures (U9, U13,
  U15); the help text and 80-column footer hints (U8); a dirty head refused on its own and a
  stopped head's removal (U12; the bulk case covers the refusal); and the independent
  digest comparison and the no-user-command ledger of the plan journey (U17).
- `make visual-review VISUAL_REVIEW_FULL=0` no longer captures the full sweep (only `1`
  does), `make test-visual-lint VISUAL_REVIEW_FULL=1` recaptures when the existing captures
  are the focused default, `lint.py` strips whitespace around comma-separated globs, and a
  known row that no capture of the run matches is reported as "not captured" instead of
  "resolved".
- `docs/ROADMAP.md` lists prioritized open work only: open items with their
  requirement and acceptance, the design constraints, and the release checklist. The
  delivery tables, dated provider transcripts, delivered-item narratives and
  references to removed acceptance journeys are gone (git history and this changelog
  keep them); the version header names the current release.
- `docs/TUI-REVIEW.md` describes the flicker measurement, the planning walkthrough,
  the focused visual review and the layout lint (including comma-separated globs in
  `lint-known.tsv`) as they are now, and what still needs a person.

### Removed
- Unused repository files: five TUI headers nothing includes
  (`src/tui/{actions,adapter,input,render,selection}.h`), the provider-driven
  scripts and prompts the feature and research planning examples no longer call,
  an unreferenced dashboard screenshot and two empty `.gitkeep` placeholders.
- The 72 pre-pass I4 screen captures (`docs/evidence/i4/*-before.txt`); the
  after captures that `tests/test_native_tui_i4.sh` compares stay.
- **Perf matrix.** `make perf-matrix`, `make test-perf-matrix` and
  `scripts/perf-matrix.py` with its `perf_matrix_*` modules are gone, as is the
  October 2026 evidence bundle under `docs/evidence/performance/`, which measured
  the shell data reader that 5.0 removed. `make perf-attention` stays, now run
  as `scripts/attention_corpus.py`; it exits 1 on any missed signal or false
  positive, and `tests/test_attention_corpus.sh` runs it under `make test`. To
  reproduce the study, check out commit `c82547c`.
- **`make bench`** and `scripts/bench.sh` (one-shot `list`, `status` and `doctor`
  timings), the `benchmark-core` alias of `bench-core` and the `sanitizer` alias
  of `sanitize-core`. Use `make bench-core`, `make bench-tui` and
  `make sanitize-core`. `scripts/bench-i1.sh` is folded into the `bench-i1`
  recipe (`make bench-i1` is unchanged), and `scripts/quality-c-incremental.sh`
  and its `quality.json` registrations are deleted; `make quality-c` remains.
- **`make test-plan-eval` no longer runs the archived candidate arms.** It
  checks the independent held-out oracle and the serial/fork-join scheduling
  comparison; the `--repeat` option and the `planning` and `execution` sections
  of `build/plan-eval/report.json` are gone. The archived candidates remain
  reproducible at commit `b0fb5b1d9220189ad2498a244274ae498a3c7d0c`.
- **`assets/demos/quick-tour.mp4`.** `assets/demos/record.sh` now writes only
  `quick-tour.gif` and no longer needs libx264.
- The `update-notification` workflow (a daily branch-behind reminder), and
  `smoke-onboarding` from `make test-all`, where `make test` already runs it.
- **The installed-build acceptance journeys other than the flicker measurement.**
  `make test-acceptance` now runs only `u6-flicker`; `--item` and `--case` are gone
  from `ACCEPTANCE_ARGS`, and so are the U-number report matrix beyond U6, the
  `scripts/acceptance/` modules `entry`, `terminal`, `details`, `navigation`,
  `overview`, `removal`, `journeys` and `ptyrun`, and `tests/fixtures/acceptance/`.
  Their assertions are covered by existing tests (`tests/test_init_source_tree.sh`,
  `tests/test_onboarding.sh`, `tests/test_project_trust.sh` for U1;
  `tests/test_spawn_bootstrap.sh`, `tests/test_tmux.sh` for U2; `tests/test_spawn_ux.sh`,
  `tests/c/test_tui_pty.c` for U3; `tests/test_native_tui.sh`, `tests/test_native_tui_i4.sh`
  for U7, U9, U13 and U15; `tests/kettle/test_attach_cycles.c` for U8; `tests/test_kill.sh`
  for U12; `tests/kettle/test_plan_conversation.c`, `test_plan_launch.c`,
  `test_workflow_controls.c` for U9 and U17), by the tests added under "Changed" above, or
  were dropped; the dropped ones are listed there.
- **The simulated-discoverability layer of `make test-usability`:** the goal-driven
  trials, the comprehension trials, the scripted journeys other than `planning`, the
  HTML report and the `--trial` option (`scripts/usability/policy.py`, `trials.py`,
  `comprehension.py`, `report.py`, `journeys_core.py`, `journeys_review.py`, the
  greeting plan helpers and `tests/fixtures/usability/greeting-repo`, `verify-summary.sh`).
  `tests/fixtures/usability/provider.py`, which the U10 loopback test copies, stays.
- Process-scaffolding documents: `docs/T2_T3_QUALIFICATION.md` (its prerequisites,
  commands and real-host checklist are now the "Execution hosts without tmux"
  section of `docs/FLEET.md`), `docs/attention-review-acceptance.md` (a dated
  September record; the attention and review routes and the `review-data` argument
  list are in `docs/CONTRACTS.md`), and `docs/ACCEPTANCE.md`,
  `docs/USABILITY-TESTING.md` and `docs/VISUAL-REVIEW.md`, merged into
  `docs/TUI-REVIEW.md`.

### Fixed
- The 9B fixture README names the native contract runner, `docs/workflows.md`
  no longer mentions shell-only workflow execution, and `make help` no longer
  lists TUI timings under `make bench` (use `make bench-tui`).
- Documentation corrected where it described removed or superseded behaviour:
  the roadmap's U2, U12 and change-locality passages and the research planning
  example's `plan-example` step. `docs/FLEET.md` no longer says cross-host DAG
  coordination is only on the roadmap: the two-host scenario is qualified over
  loopback receivers, and real hosts remain open.
- Tests no longer read the developer's own configuration: every shell and fleet
  case and every native PTY lane runs with an empty private `HOME` and
  `XDG_CONFIG_HOME` and `GIT_CONFIG_NOSYSTEM=1`, and `scripts/test-env/tmux` starts
  each test tmux server with `-f /dev/null`. A tmux plugin such as tmux-continuum
  no longer restores sessions inside test servers (which kept them running and
  failed the leak check), and global git settings such as `diff.mnemonicPrefix` or
  a global ignore list no longer change fixture results. New native test recipes
  run through `$(TEST_ENV)` (see `AGENTS.md`).
- The shell suite passes on macOS: shell cases start from the physical temporary
  directory (`/tmp` is a symlink there), file modes are read with a helper that
  falls back to BSD `stat`, the plan CLI cases pass environment through `env`
  rather than a prefix on a shell function (which bash 3.2's `sh` keeps after the
  call), and the workflow-review fixtures start tmux without a user configuration.
- `scripts/bench-attention.py --local-corpus` exits 1 when the corpus reports an
  error, a missed signal or a false positive; it checked only that the run was
  complete. `make test-bench-i1` gives its readiness case a state store to read
  heads from (it had timed out since the control centre stopped reading heads
  from the CLI).
- Two PTY cases that failed intermittently on slow CI runners wait for the state
  they assert on: the Inbox land case waits for the default selection to settle
  before choosing the item, and the review cancellation fixture's producer
  finishes its cleanup well inside the control centre's capture kill grace.

## [5.0.0] - 2026-11-21

Hydra 5.0.0 is a reliability and performance release. It fixes defects that
could end the wrong head's session, replace state with an empty file on a full
disk, or leave a lock held by a dead process, and it makes the native helpers
the paths that run: `hydra snapshot` answers from `hydra-core`, workflow runs
are driven by `hydra-fleet`, and the control centre has one reader of local
head data. With five heads `hydra list` and `hydra status` answer in about
25 ms instead of about 700 ms, a snapshot of 60 heads takes about 50 ms
instead of about 4 s, and opening the control centre no longer starts a shell
process for every head. Fleet records are written durably, and read-only
remote operations open one SSH connection instead of two. Hosts running Hydra
2.x to 5.x keep speaking the same fleet protocol. This is a major release:
compatibility paths for Hydra 1.x and 2.5 data, the shell workflow driver,
`HYDRA_MAX_SESSIONS` and `hydra queue`, old view names and unbound key action
names are removed. The entries marked **Breaking** below say what to change.

### Breaking
- **`hydra state migrate` is removed.** It only deleted the Hydra 1.x session
  map (`~/.hydra/map`) and the 1.9 `compat-map` files, which no release since
  2.0 reads. They are still ignored wherever they remain; delete them by hand
  to be rid of them. The command now prints the `hydra state` usage and exits 1.
- **`hydra state rollback` no longer restores a 1.x map** from a backup that
  holds a copy of one; it restores the state tree only. Backups made by 4.0.0
  restore, and 4.0.0 can roll back a backup made by this release.
- **`hydra init` no longer imports `.hydra/local.yml`** (written by 2.5 and
  earlier). Where this host has a worktree root recorded, or you pass
  `--worktree-root`, the file is ignored. Otherwise init exits 1 with `Error:
  .hydra/local.yml is a host-local record from Hydra 2.5 or earlier, which this
  release does not read`: run `hydra init` with 4.0.0 first, or delete the
  file. The generated `.hydra/config.yml` stub is no longer deleted: approve it
  with `hydra init --trust` or delete it.
- **`hydra` no longer falls back to `/usr/local/lib/hydra`.** A binary copied
  away from its libraries fails with `Cannot find hydra library directory`;
  reinstall, or set `HYDRA_ROOT`. Installs made by `install.sh`, including the
  default prefix, are unaffected.
- `hydra tui --basic` reports `unknown TUI option '--basic'`; it still exits 2.
- **Workflows need the `hydra-fleet` helper.** The shell workflow run driver is
  removed. Without a helper, or with one too old to drive runs, `hydra
  workflow run` exits 1 before creating a run record, with one error that says
  how to get it (`make build-fleet`, which needs JSON-C and pkg-config, then
  `./install.sh`). Other commands are unaffected. `HYDRA_NATIVE_DRIVER=0` is
  refused with the same error; other values are ignored. Runs an earlier
  release's shell driver started can still be read with `hydra workflow
  status`; `resume` and `cancel` finish them with `hydra-fleet`, and without it
  refuse and leave the run unchanged.
- **`HYDRA_MAX_SESSIONS` and `hydra queue` are removed.** Use `hydra admission
  configure` for a host-wide limit; it also covers resume, exec and gates, and
  is enforced under a lock. `hydra spawn` prints one warning when
  `HYDRA_MAX_SESSIONS` is set (and not 0) and ignores it. `hydra queue` fails
  like any unknown command. Spawns queued by an earlier release are not run and
  `hydra kill` no longer starts them; spawn those branches again, and delete
  `<HYDRA_HOME>/state/v2/projects/<project>/queue` if you want the files gone.
  The control centre's command palette no longer offers "queue".
- **The control centre has one reader of local head data**, the native read
  of the state store. `hydra tui --data` is removed (`unknown TUI option`,
  exit 2); use `hydra list`, or `hydra-tui --data` for the same rows.
  `hydra-tui --store` is refused, since the store is always read: drop the
  option.
- **Old view names are refused.** `hydra-tui --view heads|workspace` (use
  `work`), `coordination` (use `detail`), `workflows` (use `overview`),
  `attention|recovery` (use `inbox`) and `statistics` (use `stats`) exit 2
  with an error naming the current view. An unknown view name now lists the
  valid ones instead of exiting silently.
- **Key actions that bound nothing are removed** (34 of them, for example
  `statistics.page`, `workspace.attach`, `heads.attach`, `remote.approve`,
  `views.next`, `view.5` to `view.9`, `view.cycle`, `head.output`). A keys file
  that names one shows a notice at start-up naming the action to use, or
  saying nothing replaces it; its other lines still apply. A keys file written
  by `hydra tui --print-keys` of 3.0 or 4.0 contains these names: delete those
  lines.

### Fixed
- **Head names that begin another head's name:** `hydra kill`, `hydra
  lifecycle`, the control centre's pane preview and every other tmux call now
  match a head's session by its exact name. Before, with heads `zed` and
  `zed-two` and `zed`'s terminal gone, `hydra kill zed` ended `zed-two`'s
  session and `hydra lifecycle zed` reported it live.
- **State writes that fail:** a state record that cannot be written (full
  disk, quota, I/O error) now reports failure and keeps its previous value, in
  the shell writers and in the native workflow driver. Before, the record was
  replaced by an empty file and the write reported success.
- **Locks left by a dead process:** commands take over a lock whose owner died
  on this host instead of failing until `hydra cleanup`. Locks held by a live
  process or by another host are never broken.
- **Commands started from the control centre** no longer run with SIGPIPE
  ignored, so their pipelines end quietly instead of reporting broken pipes.
- **Quitting the control centre** no longer hangs when a command it started
  left a background process holding its output open; stopping is bounded at
  about two seconds.
- `hydra-tui` no longer crashes at startup under a low stack limit, and waiting
  for Enter after a command that took the terminal no longer spins when
  terminal reads fail.
- `hydra template create` run inside a head's session copies that head's
  `.hydra/config.yml`. Before, it always wrote the generic template.
- **Workflow event locks:** a lock left without an owner record no longer
  causes every later event of that run to be dropped; it is recovered after
  five seconds without change. Two writers can no longer both break one stale
  lock and write the same sequence number.
- **Fleet records that cannot be written:** `hydra remote add`, enrollment,
  revocations, placement drain markers, guided setup state and task records
  are written through one path that also syncs the directory. A record
  reported as saved survives a crash, and one that cannot be written (full
  disk, quota, I/O error) reports failure and keeps its previous value.
- `hydra fleet auth copy` no longer reports success when the credential could
  not be completely written and closed.
- A collected task result that could not be written no longer leaves a partial
  file that made every later collection of that result fail.
- A workflow event or schedule entry that cannot be written whole is no longer
  left as a torn line in `events.jsonl` or `schedule.jsonl`.
- A pinned fleet helper download that could not be moved into the cache no
  longer leaves its `.partial` file behind.
- `hydra send` no longer fails for a head after an earlier send to it was
  killed part-way; before, every send failed until `hydra cleanup`.
- An admission command that was killed no longer blocks the host: before,
  `hydra admission status` failed after 2 s and every spawn, exec, gate and
  resume waited out its queue deadline (60 s by default) and failed, until
  `~/.hydra/admission/lock` was removed by hand.
- A command killed while one of its background steps still held a lock no
  longer lets the next command take that lock and write the same state beside
  it. Locks, including the pool and schedule locks, now name the process that
  holds them.
- `hydra` started through a relative symbolic link finds its libraries on
  systems whose `readlink` has no `-f`.
- `hydra fleet handshake HOST` works again. It always failed with
  `capability_unavailable`; it now prints the host's handshake and exits 0,
  and still reports an unreachable host as `offline`, a host without Hydra as
  `remote_failed` and an incompatible one as `version_mismatch`.
- Installing a fleet package, importing a bundle, retaining agent output,
  `hydra remote remove` and `hydra placement undrain` now sync the directory
  they changed, and report a failed sync (`outcome_unknown` for install and
  import, `io_failed` otherwise) instead of reporting success.
- Task acceptance and collection no longer fail on file systems that do not
  support syncing a directory.
- A workflow cancellation no longer leaves a torn line in its residual-children
  record, and the event lock is released when its owner record cannot be
  written.
- In the control centre, approving or sending back a published plan (Inbox
  `Y`/`F`, Work `E`/`F`) no longer does nothing when the plan cannot be
  opened: if its head is no longer listed or its draft cannot be read, the
  status line says which plan, and that nothing was approved or sent back.
- In the control centre, a plan key the Plan page offers (`E` approve, `F`
  request changes, ...) pressed while the list or another pane has focus now
  says it works in the Plan pane and that Tab moves there. Before, it did
  nothing.
- `hydra-fleet` exits non-zero when its output cannot be written.
- Short Git and remote commands run by `hydra-fleet` no longer occasionally
  stall for 50 ms after the command has finished.

### Changed
- **`hydra snapshot` answers from `hydra-core` by default** when the helper is
  installed, and from the shell otherwise, with the same output either way
  (60 heads: about 50 ms instead of several seconds). The fleet host listing
  uses the same path. The helper now refuses every state the shell verifier
  refuses, so a store the shell rejects is rejected by both. `--native`
  reports on stderr why the helper was not used; the new `--shell` never runs
  it.
- **Workflow runs are driven by `hydra-fleet`** (see Breaking). `hydra
  workflow status` and each `run.running` event name the driver that ran: the
  first line of `workflow status` changes and its JSON gains a `driver`
  member.
- The native driver numbers a new event from the bytes appended since its last
  one instead of re-reading `events.jsonl` each time.
- **Fewer SSH connections for remote operations.** `hydra fleet list`,
  `overview`, `attention`, `doctor` and `watch` open one connection per host
  instead of two, and the control centre's remote views one per host per
  refresh instead of four. `hydra fleet list|doctor|admission HOST`, `hydra
  fleet task status|observe|logs|requests|result` and `hydra fleet auth
  status|preview` open one instead of two; `hydra fleet auth copy` two instead
  of three; automatic placement one per candidate host instead of two.
  Operations that change a host still check it first in a connection of their
  own. For the combined operations `--timeout` bounds the single connection,
  and the host's login shell must run a `A | B && C` command line.
- Multi-host fleet commands no longer wait up to 20 ms after the last host
  has answered.
- `./install.sh` no longer skips `hydra-fleet` silently: it warns that
  workflows are unavailable without it, and `hydra doctor` reports whether
  workflows are available.
- The control centre reads each head's record files once per refresh instead
  of several times: about a third fewer file reads per head and about 20% less
  time per refresh at 100 heads.
- The once-per-10-minutes session upkeep pass no longer locks and re-examines
  heads that have nothing to record. With idle heads it uses about a fifth of
  the CPU and a sixth of the processes it did (100 heads: 1.8 s to 0.4 s); a
  pass where every head has work costs about 10% more.
- A task queued for host admission retries after a short, growing pause (20 ms
  up to 1 s) instead of every 200 ms, starting about a quarter as many
  admission processes while it waits. The queue deadline is still honoured; a
  freed slot is taken within about a second instead of about 0.2 s.
- `hydra state verify` finds duplicate branches in one pass per project
  instead of comparing every head with every other.
- **`hydra list`, `status` and `switch` are much faster:** with five heads,
  `hydra list` takes about 25 ms instead of about 670 ms and starts about 10
  processes instead of about 380. State records are read by the shell itself,
  the project id is resolved once per process, and each row loads its head
  once. Output is unchanged.
- State record writes start two processes instead of four; admission scans no
  longer run `wc` and `tr` per record.
- An unknown command fails without loading any library.
- The native helpers compile without warnings at every GCC optimisation level
  (`-O0` to `-O3`, `-Os`, `-Og`); `make check-opt-levels` checks this.
  `install.sh` no longer treats compiler warnings as errors when it builds on
  your machine.
- `hydra-tui` links kettle as a static library, so components it does not use
  and the test driver are no longer in the installed binary. Building it now
  needs `ar`.
- Enrollment and placement digests are computed in memory, without temporary
  files; the digests are unchanged.
- Build: kettle and shared test support are compiled once, sanitizer lanes
  share `$(BUILD_DIR)/sanitize`, `make clean` removes `$(BUILD_DIR)`, and the
  TUI test targets set a UTF-8 locale themselves.
- CI: every job has a timeout; pull requests also run a macOS native lane, a
  sanitizer lane and the optimisation-level check; a release branch without a
  pinned helper digest prints a notice instead of failing.
- `make bench-core` runs again and reports 5, 20 and 60 heads; `make
  bench-tui` measures stores that contain heads (its fixture had none).
- **Opening the control centre no longer starts one `hydra adapter activity`
  process per head.** A head whose recorded activity state still holds starts
  none, and heads never observed before are recorded one per refresh instead
  of all at once (100 such heads: about a fifth of one core for the first two
  seconds instead of two cores; all recorded after about 200 seconds instead
  of about 20). A changed state is recorded at once, as before.
- `make bench-tui` measures what `hydra tui` runs: the control centre's own
  state read (`hydra-tui --data`) and an interactive session started as
  `hydra`. It used to time the shell reader `hydra tui --data` and a helper
  started without `--store`, neither of which `hydra tui` uses.

### Removed
- `hydra-core capabilities`, `hydra-core json-string` and `hydra-core
  validate-state`, which nothing called.
- The shell reader of the control centre's head snapshot (`lib/tui_native.sh`
  shrinks from about 500 to 240 lines); `make test-parity` now checks the
  store reader against recorded rows.
- The shell workflow run driver and its test lanes (`make test-shell-driver`,
  `test-native-driver`, `test-driver-differential`,
  `test-driver-differential-fast`) and the CI jobs that ran them.
- 39 shell functions nothing called, `scripts/bench-tmux-control.sh`, and four
  unreferenced screenshots under `assets/`.

## [4.0.0] - 2026-11-15

Hydra 4.0.0 rebuilds the control centre on kettle, a C runtime for terminal
applications in the Elm style (formerly the termviz drawing library). `hydra
tui` becomes four screens:
- **Work:** heads beside the selected head's live conversation, with Details,
  Plan and Run pages.
- **Inbox:** everything that needs a human, acted on in place behind a
  confirmation.
- **Hosts:** this machine, remote hosts and their setup.
- **Stats:** sessions and runs.

It draws each frame in one write and does not wake when idle. Every key comes
from one configurable table that also generates the footer and help, and the
agent pane's chords no longer collide with tmux. Planning is a shorter
propose, approve, review and land flow, and plan checks run about three times
faster. An experimental native run driver is available behind
`HYDRA_NATIVE_DRIVER=1`. Remote setup leads straight into work on the new
host, and `hydra tui` observes registered hosts again. This is a major
release: the shell TUI is removed, keys moved, and `hydra plan propose`
reports a failing check in its exit status. The entries marked
**Breaking** below, and "What moved" in `docs/USAGE.md`, say what to change.

### Added

- An experimental native workflow run driver, selected with
  `HYDRA_NATIVE_DRIVER=1` (off by default; without the native helper the
  shell driver runs as before). It writes the same run files and events as
  the shell driver, and the two give identical runs on every fixture
  compared. It saves about 0.12 s and 16-20% CPU per step. See
  `docs/workflows.md`.
- A shorter planning flow. An agent writes a one-screen plan (`hydra plan
  schema` prints the short `simple-1` form: objective, worker instructions,
  commands, what "done" means) and publishes it with `hydra plan propose`;
  each publication is a numbered revision, checked at once against the
  project's plan policy, with diagnostics the agent can act on. You then run
  `hydra plan show` (a readable summary: the steps in words, the worker's full
  instructions, the commands and the text of any script that will run, "changes
  only branch X", the time limit in minutes, what done means, the policy),
  `hydra plan approve` (compiles that revision afresh, shows it, asks once and
  starts it; `--accept <digest>` remains for automation), `hydra plan status`
  and `hydra plan review`. Nothing needs to be copied between commands. The
  guided policy is the project's standing default (`hydra plan policy` shows
  and edits it). The technical preview is behind `--technical`, and every
  existing `hydra workflow plan ...` command still works; expert features
  (obligations, relations, reuse, repair, staged and schema 2 plans) are
  documented under "Advanced plans".
- After each agent step on a worker head a plan created, Hydra commits what
  the agent left there (without hooks or signing), so the checks, the review
  and landing all refer to one commit. New files that look like secrets
  (`.env` files, private keys, credentials) are left out and listed. A new
  `command` check passes when its command exits 0 on that commit, and Hydra
  writes the evidence itself ("make check exited 0 on commit ...").
- `hydra land <worker>` lands a plan's verified commit: a local merge of
  exactly the commit the checks ran on into the checkout's current branch (or
  `--into`), never a push. It refuses a worker that moved since the checks or
  a checkout with tracked changes, asks for confirmation on a terminal, records
  the landing in the run, and retires the worker head (keeping its branch, and
  keeping the head if it still has work not on the branch). The review's NEXT
  section and the control centre now give this one command.
- Approving, running or landing a plan, and editing the plan policy, are
  refused from inside an agent's head (`HYDRA_HEAD_ID`/`HYDRA_INSTANCE_ID`
  set) unless `HYDRA_PLAN_ALLOW_AGENT=1`. This guards against an agent
  approving its own plan; it is not a security boundary.
- `hydra-fleet workflow-plan summary [--json]`: the readable plan as text or
  as a stable JSON projection for the control centre (`docs/CONTRACTS.md`).

- kettle (the terminal library under `src/kettle/`, formerly termviz) gains an
  application runtime, `kt_program`: the application supplies `init`, `update`
  and `view` over its own model; input, resizes, timers, watched descriptors,
  child processes and signals arrive as messages; effects are queued as
  commands (`kt_cmd_timer`, `kt_cmd_watch`, `kt_cmd_spawn`, `kt_cmd_exec`,
  `kt_cmd_quit`, ...) and performed by the runtime. The runtime owns the event
  loop, terminal modes and restoration on every exit path. A burst of input
  costs one frame, each frame leaves as one write inside a synchronized update,
  a repaint never erases the display, and an idle program does not wake.
  `testing.h` runs the same loop without a terminal under a virtual clock.
  `examples/counter.c` is a complete application in about 100 lines; see
  "Writing an application" in `src/kettle/README.md`.
- kettle key events carry modifiers and named keys (`Ctrl`, `Alt`, `Shift`;
  Tab, Enter, Escape, Backspace, Delete, Insert, F1 to F12), and `keymap.h`
  adds chord bindings: one table drives matching, hints and a text
  configuration format.
- The control centre's commands while you type to an attached agent are
  configurable. Write `$HYDRA_HOME/tui/keys.conf` (or name a file in
  `HYDRA_TUI_KEYS`); `hydra tui --print-keys` prints the keys in effect in the
  file's syntax and reports a file it cannot read. A partly entered chord is
  shown in the status line with what may follow, and a key that does not
  continue it is reported instead of being dropped silently. See "TUI keys" in
  `docs/USAGE.md`.

- kettle programs can wait for an answer from inside `update` by running the
  loop themselves (`kt_program_next`, `kt_program_dispatch`,
  `kt_program_render`), and can lend the terminal to a foreground child and
  take it back (`kt_program_release`, `kt_program_reclaim`). SIGQUIT ends a
  program with the terminal restored, like SIGINT. `sequence_ms` lets a key
  split by a slow link arrive whole while a lone Escape stays prompt.

- kettle has a styling layer (`style.h`, "Styling" in `src/kettle/README.md`,
  `examples/themes.c`). A style is a value (`struct kt_style`: foreground,
  background, attributes); a colour is the terminal default, an RGB value, a
  palette index or a theme token, and `KT_KEEP` draws over whatever surface is
  already there. Themes are data (`kt_theme_dark`, `kt_theme_light`,
  `kt_theme_terminal`, or an application's own) and are set through the
  runtime; changing one repaints every cell without erasing the screen. The
  presenter emits the colour and attribute sequences itself and converts to
  what the terminal can show (24-bit, 256, 16 or no colour, detected from
  `NO_COLOR`, `COLORTERM`, `TERM` and `CLICOLOR_FORCE`, or set in
  `kt_options`).
- kettle drawing and layout helpers: `kt_fill`, borders as data (light,
  rounded, heavy, double, left bar, each with an ASCII form) with titles,
  titled rules, text measured in display columns with alignment and ellipsis
  truncation, and rectangle helpers (inset, cut from an edge, centre, split by
  fixed, percentage, minimum and flexible constraints).

- kettle components (`components.h`, "Components" in `src/kettle/README.md`,
  `examples/components.c`): a footer and full help generated from keymaps
  (the short form drops lower-priority keys to fit and says so), list (with
  filter-as-you-type, sections and match highlighting), table, viewport,
  single-line text input, confirmation dialog, form, modal stack with a
  dimmed backdrop, tabs, spinner, progress bar, toasts and a command palette
  with fuzzy matching. Each is a caller-owned struct with `init`, `update` and
  `view`, draws with theme tokens, takes its keys from a rebindable binding
  table, and wakes the program only while it animates. `struct kt_binding`
  gains `group` and `priority` for the generated help.
- Statistics covers interactive work, not only recorded workflow runs. While
  a control centre is open it notes, from tmux's record of each head's last
  output, when a head starts and stops producing terminal output, and records
  each change as an `activity.changed` event in the head's event log (`hydra
  adapter activity`; inferred, labelled as such, and overridden by an
  adapter's exact report for the same time). Time when no control centre was
  watching is counted as unobserved, never as quiet. The Statistics view
  opens on head sessions: how many, how long, time active and quiet, the share
  of session time observed, sessions started per day, and each session's
  breakdown; `s` switches to workflow runs. `hydra workflow statistics-data`
  is schema 6: the `H` session rows beside 3.0.0's `T` remote rows, and a
  closing `Z` row with the session count. Schema 5 (3.0.0) feeds are read as
  before and readers accept 2 to 6. `statistics-json` and `statistics-compare`
  export schema 4 for such feeds (schema 3 plus `sessions`). Head sessions are
  local work: a remote or host location filter leaves none. Tokens and cost
  are not measured for interactive sessions.
- Activity events live in a separate, bounded per-session log
  (`instances/<id>/activity.jsonl`) instead of the head's lifecycle log. When
  a session ends Hydra writes a small summary of it under the project
  (`projects/<p>/sessions/`), which Statistics reads instead of replaying
  events, so finished sessions stay countable after `hydra kill`; an open
  session's older activity is folded into a checkpoint. A head observed for
  100 hours keeps about 15 KB of activity instead of 1.5 MB, and the feed for
  20 such heads takes about 35 ms instead of 0.5 s. `hydra cleanup` now
  records `lifecycle.torn-down` for a session it finds dead.

### Changed

- Setting up a remote host is shorter, and leads straight to work:
  - **Finishing setup:** the finished setup ("NAME is ready") hands off to
    Work. Enter follows the host there, Esc comes back, and the host is
    observed at once. The done screen, the host's detail and the CLI all
    name the `hydra fleet spawn` command that starts work on it.
  - **Unreachable hosts:** a host that can't be reached or refuses the
    login shows the exact `ssh` command to try. `e` on that screen opens
    the edit form.
  - **Host key:** the host-key question says how to compare the
    fingerprint (`ssh-keygen -lf`).
  - **Agent install:** an agent that the approved installer put in a
    directory named by its plan is recorded without a second question.
  - **CLI:** `hydra remote setup DEST` works with one argument, naming the
    host after the destination. On a terminal, setup prints each step as it
    starts and shows its plans as titled, labelled rows; `--json` is
    unchanged.
  - **Hosts screen:** "Last confirmed" reads as an age. Agent rows align
    for any name length. A finished setup no longer counts as unfinished.
  - **Agents step:** while no agent on the host can run, the setup's agents
    step starts on the recommended agent instead of "Continue setup". An
    installer is still a plan that needs `y`. The step's summary counts
    agents as they are chosen and installed.
  - **Work and Details:** Work, filtered to a ready host with no heads,
    says how to start one there. Details give a remote head's confirmation
    times as ages.
- **Breaking:** `hydra plan propose` (and `hydra workflow plan propose`)
  says in its exit status whether the revision it published passes the
  project's plan policy: 0 passes, 3 fails (the diagnostics say what to
  fix), 4 could not be checked. 1 and 2 still mean nothing was published.
  Tooling that took any non-zero status as "not published" must treat 3 and
  4 as published.
- Validating and compiling a plan is about three times faster: hashing is
  built in instead of a `shasum` process per file, output buffers grow with
  the output, each digest is computed once, and the critical path and
  reachability are computed in one pass.
- Finished admission records are pruned: those unchanged for 30 days, and
  all but the 256 most recent. `hydra admission inspect` on a pruned ID
  answers `not_found`.
- Repair rounds and reuse are frozen as advanced, unmaintained features of
  schema 2 plans. A run whose plan allows no repair (every guided plan) no
  longer starts the repair helpers at all.
- **Breaking (control centre):** `hydra tui` has four screens instead of ten
  tabs: 1 Work, 2 Inbox, 3 Hosts and 4 Stats (the keys `1` to `4`, or the
  configurable `screen.*` chords while you type to an agent). The old
  `--view` names open the screen or page that replaced them, and key names
  from earlier keys files still load. Tab no longer changes screens: it
  moves between a screen's panes. For one release the old screen letters
  `W`, `I`, `H` and `D` still open Work, Inbox, Hosts and Stats, with a note
  naming the new key. "What moved" in `docs/USAGE.md` lists every key whose
  meaning changed.
  - **Work** replaces Heads, Details, Coordination, Overview, Workflows and
    the Workspace layouts. The list of heads, their runs, remote tasks and
    retired run heads sits beside the selected head's latest output, shown
    read-only and captured once per refresh. Enter or `a` talks to the agent,
    and `ctrl+]` leaves input with the conversation still drawn. A side pane
    has three pages, switched with `[` and `]`; Tab moves between panes.
    Details shows the head: its task's objective, the workflow step that
    targets it, and whether its agent has exited. Plan approves (`E`),
    requests changes (`F`),
    lands the worker (`L`), reviews and shows the run's status. Run shows the
    graph, the steps and the selected step's evidence, paged with PgUp/PgDn.
    A plan an agent published but Hydra has not yet validated is shown in
    words, not as its JSON. Below 120 columns the conversation and the
    pages share one pane. The
    new-task form asks whether to plan first (the default) or just do it:
    the objective then becomes the agent's first prompt on its own branch.
  - **Inbox** replaces Attention and Recovery. One list holds everything
    waiting for you, in sections ordered by what blocks work: Decisions,
    Failed, Ready for review, Agents, Repairs, Your actions, and a collapsed
    Seen group. Each item is acted on where it is listed, after a
    confirmation:
    - `Y`/`N` decide a request (on a remote host only while its observation
      is fresh);
    - `R` resumes a run or restarts a stopped terminal;
    - `F` sends a failure or plan back;
    - `L` lands a finished plan's worker;
    - `c` runs a finding's check, and `x` removes a leftover worktree;
    - `o` opens the item in Work, and Esc comes back.

    The Inbox tab carries a badge with the number of items.
  - **Hosts** is a list beside a detail pane:
    - The list shows This machine (its heads, tmux and Hydra versions and
      the agents on its PATH, read when Hosts opens), the hosts Hydra
      observes, unfinished setups and "+ Add a host".
    - Enter on a host opens Work filtered to it, and Esc comes back.
    - A setup's steps and the current step show in the detail pane. A
      running step has a spinner and its elapsed time; `c` cancels it and
      Esc leaves it running.
    - The add-host form, the host-key trust and every plan open as dialogs.
      Trusting a host key needs a typed `yes`. A plan is approved with `y`
      only; Enter never approves it.
    - `[` and `]` switch between Hosts and the Onboarding page (`O` still
      opens it). The Onboarding page's keys are in the keys file and its
      footer and help, like every other screen's.
  - **Stats** shows its pages (Sessions, Runs and, when the sample records
    remote steps, Cohorts) on one frame. Four tiles sit above the charts and
    tables, and Enter opens a row's evidence. `/` filters as you type, `w`
    cycles the workflow filter and `L` the location filter. `g` opens a
    session's head or a run in Work. An empty sample is told apart from one
    the filters hide.
- The control centre has a new frame: a dark theme by default (`--theme`,
  `HYDRA_TUI_THEME` and the palette still choose the terminal or light theme),
  a top bar with `◆ hydra`, numbered tabs and the view's title, titled rules
  instead of boxes around panes, a status chip (`● live`, `▲ stale`, ...) and
  a filled selection bar in the Work list and Recovery.
- A running plan no longer compiles the plan again before every step. It is
  compiled once when the run is admitted; before each step, at the finish and
  on resume, Hydra checks the compiled plan against the approved digest and
  the run's copied inputs against digests recorded at the start. An untracked
  file or a new commit in your checkout no longer stops a running plan (a
  moved HEAD is recorded once as a warning), while a changed compiled plan or
  copied input still does. Steps start about a quarter of a second sooner and
  a run uses about 20% less CPU. Plan digests use a built-in SHA-256 (same
  values). A 3.0.0 expansion round is admitted the same way: its run records
  its own digests and every new step passes the same guard.
- **Breaking (keys):** the control centre has one key table. Its footer and
  `?` help are generated from it, and duplicate keys in a view are refused.
  `I` always opens Attention: plan import moved to the `:` palette ("import
  plan files") and refresh moved to `ctrl+r`. `--print-keys` and the keys
  file list every action by group; keys files from earlier versions still
  load. The letters A, B, `[` and `]` no longer move the Attention selection
  (arrows do), and `ctrl+]` gives focus back to the navigation while keeping
  the conversation on screen below 120 columns. 3.0.0's keys are bindings of
  the table and keep their meaning: `L` (location), `r` (observe a host again),
  `x` on a remote head (interrupt), `a` on a remote head (attach), `Y`/`N`/`R`/`X`
  on a remote task row, `O` and `r` in Hosts, `C` and `L` in Statistics,
  Space/b in an attention item's detail. What differs from 3.0.0: the agent-pane
  chords (below); `I` no longer imports plan files in the workspace; help is
  generated from the table (two columns where they fit) instead of 3.0.0's
  fixed list, and scrolls with j/k, the arrows, PgUp/PgDn and Space/b; the
  keys-file rows `heads.attach` and `heads.interrupt` of the fleet keymap are
  no longer used (`heads.talk` and `head.remove` do both jobs, as `a` and `x`
  did in 3.0.0), and `hydra fleet tui` has the one keymap, without the local
  statistics pages.
- Every question, form and result in the control centre opens over a dimmed
  view. Confirmations default to Cancel, `y` accepts, and nothing asks you to
  type a word or a request ID. This covers 3.0.0's typed confirmations too:
  a remote task decision, interrupting a remote head and `fleet enroll apply`
  from the onboarding view confirm a dialog that names the exact task and
  host, head and host, or intent digest and command, instead of typing
  `approve`, `yes` or 12 digest characters. New task is one form (task name showing its
  branch, agent chosen from the available agents, objective). The `:` palette
  searches as you type over the actions that apply and Hydra's commands;
  read-only commands open in an output viewer. Outcomes show as toasts, and
  failed actions stay listed for the session ("Your failed actions" in the
  palette). Help scrolls.
- Approving a plan in the control centre is one action: `E` on a revision
  that has not been validated validates exactly that revision and runs it
  when validation is ready. If the draft changes first or validation finds a
  problem, nothing runs. Approve and reject in the run monitor confirm the
  exact request (the one Attention lists for the run, or the run's one
  undecided request in its evidence, as in 3.0.0), and send nothing if the
  run or request changed while the dialog was open.
- Attention in a project with no workflow runs says so instead of
  "unavailable".

- The control centre's three themes are unchanged in 24-bit and 256-colour
  terminals. With `NO_COLOR` it now marks titles, muted text and the selection
  with bold, dim and reverse instead of showing plain text only; in a
  16-colour terminal it uses the terminal's sixteen colours instead of sending
  256-colour sequences. Agent output in attached panes keeps palette colours
  as palette colours, so it shows in your terminal's own palette, and an
  agent's 24-bit colours are converted when the terminal does not announce
  24-bit support (set `COLORTERM=truecolor` if yours supports it but does not
  say so).
- **Breaking (library):** `enum kt_style` and per-application style callbacks
  (`kt_app.style`, the callback arguments of `kt_write_row` and `kt_present`)
  are replaced by `struct kt_style`, themes and `struct kt_paint`. The nine
  stock names (`KT_BASE` to `KT_FOCUS`) remain as styles; compare styles with
  `kt_style_equal`. `KT_EXPLICIT` and `KT_COLOR_DEFAULT` are gone
  (`KT_DEFAULT` is zero).
- The control centre (`hydra tui`) runs on the kettle runtime instead of a
  40 ms polling loop. Typing to an attached agent echoes as the agent answers
  (about 1 ms in the loop, where every key used to wait for the next tick);
  agent output and finished background reads are drawn when they arrive; a
  burst of keys or a paste costs one frame; each frame is a single write
  inside a synchronized update; and resizing, switching theme or layout, and
  opening or closing a prompt or confirmation repaint without erasing the
  screen. An idle control centre writes nothing and wakes only for its
  2-second refresh. Agent panes keep updating while an action runs. It draws
  on the alternate screen, so the terminal's previous contents return on exit.
- The control centre reads the head snapshot from Hydra's state store in its
  own process instead of running `hydra tui --data` every two seconds. A
  refresh costs one `tmux` call and a few `git status` calls whatever the
  number of heads (with 20 heads: about 10 ms and 6 processes, where it took
  about 2 s and 2000). Uncommitted-file counts are re-read for the selected
  head and any worktree whose index or `HEAD` changed at every refresh, and
  for the rest four at a time, so the count for an unselected head can lag an
  edit by a few refreshes. `hydra tui --data` is unchanged and remains the
  reference; `make test-parity` requires the two readers to agree byte for
  byte.
- Running a workflow costs far less engine overhead per step: the run driver
  reads every step's state in one pass per scheduling question instead of one
  process per step, wakes when a step finishes instead of waiting for its
  next one-second poll, `workflow status` reads its run in one pass, and JSON
  strings that need no escaping are written without forking. A 64-step chain
  of empty steps went from about 150 s to about 60 s, a 20-step chain from 35 s
  to 19 s; event order and recorded state are unchanged.
- No key in the control centre waits for a subprocess. Opening Workflows or
  Statistics, refreshing them, opening a run's graph, the output preview and
  an attached agent's history start their read in the background and show
  what is known (or a "Loading..." line) until it arrives; they used to block
  input for up to two seconds.
- Arrow and page keys no longer act as commands behind an open overlay: over a
  result they scroll it, and over help they only close it.
- A large paste to an attached agent is delivered in full instead of being cut
  at the client's queue.
- **Breaking:** `Ctrl-]` now returns input from an attached agent to Hydra, and
  the other agent-pane commands moved from the `Ctrl-B` prefix to `Ctrl-\`
  (`Ctrl-\ x` close view, `Ctrl-\ n` next agent, `Ctrl-\ [` scroll, ...).
  `Ctrl-B` reaches the agent, so the tmux it runs in answers its usual prefix
  and an outer tmux no longer collides with Hydra. `docs/USAGE.md` shows a keys
  file that restores the previous chords. A remote agent pane (3.0.0) uses the
  same chords: 3.0.0's `Ctrl-B Tab`, `Ctrl-B x`, `Ctrl-B r`, `Ctrl-B n` and
  `Ctrl-B q` are `Ctrl-]`, `Ctrl-\ x`, `Ctrl-\ r`, `Ctrl-\ n` and `Ctrl-\ q`,
  and the history chord (`Ctrl-\ [`, 3.0.0's `Ctrl-B [`) still forwards the host
  tmux's own `Ctrl-B [`, with `Ctrl-\ ]` (3.0.0's `Ctrl-B ]`) leaving it.
- **Breaking (library):** the termviz library is renamed kettle: `src/kettle/`,
  `kettle.h`, the `kt_`/`KT_` prefixes, and the `test-kettle`, `example-kettle`
  and `test-kettle-export` targets. Style callbacks receive the output stream
  (`void (*)(void *, FILE *, enum kt_style)`); `kt_terminal_begin`/`_end` are
  replaced by the runtime; control keys decode as a letter with `KT_MOD_CTRL`
  rather than as their byte value.

### Removed

- **Breaking:** the basic shell TUI (`hydra tui --basic`) and the silent
  fallback to it. Without the native helper, `hydra tui` says what is needed
  and that `hydra list` and `hydra switch` work without it, and exits 1; if the
  helper exits unexpectedly, the terminal is restored and its status is
  reported and returned. `hydra tui --basic` is a usage error. 3.0.0's wording
  of the basic TUI's empty list goes with it.

### Fixed

- Cancelling a workflow can no longer signal an unrelated process. A step
  kept its command's pid on record after the command had ended, while it
  committed and sealed the result. A cancel in that window sent SIGTERM to
  whatever process had been given that pid since.
- `hydra-fleet` refuses to withdraw launched work with `execution_owned`
  whether or not the launch owner still holds its lock. It used to answer
  `invalid_state` once the owner had exited.
- `hydra tui` observes registered hosts again. It asked the fleet helper
  for remote data in a way the helper refuses, so with any host registered,
  only `hydra fleet tui` showed remote hosts and their heads.
- The add-host form's empty name takes the default it names (for example
  "empty: buildbox") instead of failing with "Enter a name for this host".
- Review, `diff`, `land` and result review no longer refuse, or change
  their output, when Git configuration is injected through the environment
  (`GIT_CONFIG_COUNT` and its `GIT_CONFIG_KEY_n`/`GIT_CONFIG_VALUE_n`, or
  `GIT_CONFIG_PARAMETERS`). They ignore it; true redirects such as `GIT_DIR`
  are still refused.
- A workflow's event lock records the process that writes the event, not
  its parent shell. A step worker's lock could otherwise be broken while it
  was writing, or a dead writer's lock could be kept for up to 30 seconds.
- Details say an agent has exited even after later output scrolls the
  launcher's exit line away: the launcher records the exit status beside the
  head's instance.
- Approving a plan in the control centre runs only the revision its dialog
  named. If the agent published a newer revision while the dialog was open,
  nothing is approved.
- `q` in the control centre's output viewer closes it instead of quitting
  Hydra.
- `hydra-fleet` reads JSON with non-ASCII text again when built against
  json-c 0.18 (Ubuntu 26.04), whose strict parser rejected every character
  from U+0080: receipts, plans and records with an accented letter or a
  symbol failed to load. Hydra now checks UTF-8 itself (RFC 3629, so overlong
  forms and encoded surrogates are refused on every json-c version) and parses
  the same text on 0.17 and 0.18.
- The control centre opens on the first local head when a remote observation
  answers before the local one, instead of selecting the first remote head.
- Keys that arrive in one burst can no longer scroll the onboarding view past
  its last row, and `G` in an attention review reaches the end even right after
  a change of view.
- Workflow steps run in parallel no longer fail with `state_unavailable` when
  the admission lock is busy for more than two seconds: execution owners now
  wait up to their queue deadline (`HYDRA_ADMISSION_QUEUE_SECONDS`, default
  60) before giving up.
- A workflow run records its own driver as its owner, so a run whose CLI
  process died is no longer shown as stale while its driver works, and
  `workflow resume` can no longer start a second driver on it.
  `workflow cancel` now signals the driver itself.
- A failed workflow run no longer prints `find: 'sed' terminated by signal 13`.
- `hydra workflow plan validate` and `compile` report a draft with missing or
  wrongly typed members as a validation error instead of aborting (several
  shapes crashed `hydra-fleet`), and `plan propose` refuses a draft that lacks
  a member every plan requires.
- Plan admission names its failure (`digest_mismatch`, `branch_exists`,
  `source_changed`, `materialize_failed`) instead of one generic
  `invalid_or_stale_plan`, and every planning error carries recovery text for
  its own command.
- A plan launch that started no run says why in the control centre and can
  be launched again; the planning dependencies pane follows the launched
  run's state; the plan review shows the text of a script the plan carries.
- A plan result whose worker left uncommitted or untracked work says it is
  not landable as is, lists the paths and how to commit them; the review,
  the Work panel and the docs give one land command, and the suggested
  cleanup uses `--protect-untracked` so it cannot delete the verified work.
- On macOS, spawns and fleet tasks are admitted again once a host has
  finished work. Pruning finished admission records stopped `/bin/sh`
  (bash 3.2) with a syntax error, so every later admission failed.
- Inbox says its seen markers are unavailable for as long as the seen store
  fails. The next refresh used to drop the notice, and the rows below it
  moved up a line until the store was read again.
- Hydra's locks hold under contention on Ubuntu 25.10 and later. A lock is
  a directory made with `mkdir`, and the Rust coreutils these releases ship
  report success when another process creates the same directory at the
  same moment, so two commands could take one lock: two resource
  allocations got the same port, two pool workers overlapped and two
  conflicting approval decisions were recorded. A lock is now decided by a
  claim file the shell creates exclusively.
- Two different decisions on one approval request no longer both report
  success. When a second `hydra workflow decide` arrived while the first was
  being recorded, its record was moved inside the first and it said it had
  been recorded. Now the first decision stands and the second is refused
  unless it is the same decision.

## [3.0.0] - 2026-10-17

Hydra 3.0.0 makes the control centre one workspace for local and remote work:
`hydra tui` lists the heads and tasks of registered hosts beside local heads,
with their host and observation age, and attaches to, interrupts and decides
remote work with the same keys, while stale or disconnected observations never
authorize an action. New remote tasks can be placed automatically across
eligible hosts with a sealed, replayable placement record, and accepted work
that has not started can be withdrawn and placed again under fenced assignment
generations. Task pools and host-timer schedules run work through the existing
`hydra workflow run` and `hydra exec` paths. Fleet onboarding gains live
inventory sources, scoped revocation, an enrollment status read and an operator
view; plans gain bounded expansion, three-concern evaluation and replayable
decision records; statistics gain remote cohorts from per-task telemetry. The
acceptance sentences of the user-reported roadmap items now run as an automated
installed-build matrix (`make test-acceptance`), alongside goal-driven usability
trials, a visual-review contact sheet, tmux-less T2/T3 qualification and a first
Linux performance baseline. All of this is qualified locally (fixtures, local
receivers and loopback SSH); live multi-host use, real provider sign-in, macOS
and the user's visual review have not been observed and remain open in the
[roadmap](docs/ROADMAP.md).

### Compatibility

3.0.0 is a major release because documented behaviours and machine-readable
formats change in ways a 2.9 user or script can notice. State v2, core protocol
1, TUI protocol 2, fleet protocol 1 and task protocol 1 are unchanged; 2.9 state
is read in place without migration, and older statistics feeds and exports are
still read.

Changed behaviour and contracts:

- `hydra fleet tui` opens the unified control centre filtered to remote work.
  Its own tab order, `REMOTE HEADS / DESIRED` Work list, separate `REMOTE TASKS`
  panel and keymap are gone: `x` interrupts a remote head (formerly `c`), and
  `c` is coordination everywhere.
- `hydra tui` and its attention view now observe every registered remote alias
  through the fleet helper (over SSH) and show that work beside local work; with
  no alias registered nothing changes, and with aliases but no helper built a
  `fleet-unavailable` recovery finding is shown. The Hosts tab lists observed
  hosts before unfinished setups, and Enter on a host follows its work.
- `hydra workflow statistics-data` emits `HYDRA_STATISTICS<TAB>5` (new `T` rows
  for remote steps), and `statistics-json` and `statistics-compare` export schema
  3 for such feeds (`filter.location`, a filled `remote` block, `cohorts` and
  `telemetry`). A reader that accepts only feed schema 4 or export schema 2 must
  be updated; within those schemas the additions are additive.
- A workflow task step whose first submission a receiver refuses before
  acceptance with a final code (`capability_unavailable`, `unmapped_project`,
  `submission_conflict`, `missing_dependency`, `placement_mismatch`) now fails
  and records the code in `remote-response.json`, instead of waiting as
  `waiting-remote`; transport failures still wait.
- A supervised headless run no longer ends `observation_unavailable` (exit 125)
  when a provider status cannot be recorded: the worker continues, and the
  receipt then carries `diagnostic` even on a completed run, with
  `diagnostic.observation` and null `stdout` and `stderr` excerpts. Status is
  recorded only when it changes within a run. `hydra adapter ingest` reports an
  unsupported status, a busy state lock and a failed write as distinct errors
  instead of "unsupported adapter status".
- The monitor's `Y` / `N` bind the decision to the selected run's single
  pending, current input request without asking for its ID; with several, none
  or stale evidence the ID is still asked for.
- `hydra workflow attention` returns an empty list for a registered project
  that has never recorded a workflow run, instead of failing with `workflow run
  storage is unavailable`.
- A tmux on `PATH` whose `tmux -V` fails or prints no parsable version is now
  unusable rather than accepted as new enough. tmux is documented as required
  only for interactive terminal operations.
- Fleet version gate: a 3.0 coordinator accepts 2.x and 3.x receivers on fleet
  protocol 1, but a 2.x coordinator refuses a 3.x receiver with
  `version_mismatch`. Automatic placement considers only receivers that
  advertise `task-withdraw` (3.0), and guided setup verifies the exact Hydra
  version it provisioned.
- Additions a strict reader may meet: the task runtime state `withdrawn`, the
  request and receipt field `assignment_generation`, the error codes
  `stale_generation`, `withdrawn`, `revoked` and `expansion_bound_exceeded`, the
  receiver capability `task-withdraw`, the optional `ssh_config` and `principal`
  in alias records and recorded workflow destinations, and the policy member
  `expansion`, which 2.9 rejects as `invalid_policy`. No other key, flag or
  command was removed or renamed.

Upgrade the shell CLI and the native helpers (`hydra-core`, `hydra-tui`,
`hydra-fleet`) together: the shell uses a native core or TUI only when it
reports exactly the CLI's version, and otherwise falls back to the shell
snapshot and the basic TUI. Upgrade a coordinator with or before its fleet
hosts, then install the 3.0.0 runtime on each host before relying on placement
or withdrawal there: for a host set up with `hydra remote setup`, run `hydra
remote provision NAME` and approve the upgrade plan (`--approve PLAN_SHA256`
without a terminal); for a manually enrolled alias, run `hydra remote setup
NAME` (or `hydra fleet bootstrap NAME` with a reviewed 3.0.0 package). See
[Upgrading a host](docs/FLEET.md#upgrading-a-host).

### Added

- One workspace across local and remote execution (U11). `hydra tui` now
  observes registered remote hosts beside the local project: remote heads
  (`host/branch`) and receiver-owned remote tasks (`task ID`) are rows of the
  same Work and Overview lists as local heads, with a `WHERE` column from 95
  columns, the host in every summary and detail, and the host's connection and
  observation age (`fresh, 3s old`, `stale, 300s old`, `unknown`) wherever a
  remote row is described. `L` cycles the location filter (all, local, remote,
  then each host) and `hydra tui --location local|remote|HOST` opens with one;
  Esc shows all work again. Details, attention (`I`) and review (`r`) use the
  same navigation and keys for remote work; a remote task's Details shows its
  receiver state, waiting reason, next action, result and cancellation, and
  `Y`/`N`/`R`/`X` on a selected task row dispatch its decisions through
  `hydra fleet task` after a typed confirmation, only from a fresh observation.
  `a` on a remote head attaches through `hydra fleet attach` in the workspace
  with the same leave (`Ctrl-B Tab`), close (`Ctrl-B x`), reconnect (`Ctrl-B r`)
  and resize behaviour as a local pane; `Ctrl-B [` forwards the host tmux's
  default prefix and `[` so the remote pane scrolls the host's own history
  (`q` or `Ctrl-B ]` leaves it; a host tmux with another prefix receives the
  keys instead, which Hydra cannot verify). `x` on a remote head interrupts
  its agent through `hydra fleet cancel` after a confirmation that names the
  host and branch; `:` offers `interrupt remote head`. The Hosts tab lists the
  observed hosts with their connection, head count and observation age before
  the unfinished setups; Enter follows a host's work (the Work list filtered to
  it) and `r` asks for a fresh observation of it. The Overview gains a REMOTE
  card (remote heads and tasks, hosts, disconnected hosts) and, when filtered
  to remote work, a hosts panel; the header counts local and remote work
  separately.
- Remote observations never authorize an action or make work look finished:
  a host that stops answering is shown as `disconnected`, keeps its heads and
  tasks from the last observation as retained rows (status `disconnected`,
  "retained from an observation Ns old; host disconnected") and refuses attach,
  interrupt and task controls until it answers again; a remote observation that
  fails altogether keeps every remote row and shows `Remote: STALE, last good
  observation Ns ago` with the reason, every remote status becomes `stale`, and
  `r` retries explicitly. A host with no observation is `unknown`, never live.
  Remote liveness stays unobserved: a remote head shows its desired state only
  while its observation is fresh and is never counted as running.
- `hydra tui --remote-data` (internal) answers with the fleet visual stream,
  with an empty `HYDRA_FLEET_TUI 3` stream when no remote host is registered,
  and with a `fleet-unavailable` recovery finding when hosts are registered but
  the `hydra-fleet` helper is not built; `hydra tui --attention-data` merges
  `workflow attention-data` with `fleet attention-data` into one
  `HYDRA_ATTENTION 3` stream (a failed producer marks it partial).
  `hydra-tui --headless-fixture FILE --remote-fixture FILE` composes a local
  and a remote fixture the way the live adapters do.
- Automatic placement of new remote tasks across eligible hosts: `hydra fleet
  task submit --placement auto --input PACKAGE --key KEY [--separate-from
  TASK_ID]` observes every registered alias (handshake and admission status),
  excludes drained, offline, incompatible, unmapped, wrong-platform,
  label-unsupported, stale, queue-full or disk-starved hosts and hosts that must
  stay separate from a named task, ranks the rest by capacity-normalized load
  with comparable-class, queue-depth and alias-order tie-breaks, and dispatches
  to the first host; a definitive receiver refusal moves on to the next host and
  an ambiguous dispatch stays assigned for reconciliation. `--placement HOST`
  records an explicit pin; submissions without `--placement` are unchanged.
- `hydra fleet placement explain TASK_ID` prints the digest-sealed
  `fleet-placement` schema 1 record (observations with ages, candidates with
  reasons, scores and ranks, policy version, every dispatch attempt and its
  reservation outcome); `replay` re-derives the decision from the recorded
  observations and must match; `policy` shows the effective knobs
  (`max_observation_age_seconds`, `max_queued`, `validator_reserve_slots`, all
  with conservative defaults in `fleet/placement-policy.json`); `drain|undrain
  HOST` keeps new automatic work off a host.
- Rebalancing of accepted, not-started work: `hydra fleet placement withdraw
  TASK_ID` asks the current receiver for a durable withdrawal (new `task-withdraw`
  capability and `withdrawn` task state) and a later `--placement auto`
  submission opens the next assignment generation elsewhere; a lost withdrawal
  response blocks transfer until confirmed, and running or claimed work is never
  moved. Receivers record `assignment_generation` at acceptance and reject stale
  starts, resumes and re-submissions (`stale_generation`); result collection
  admits only the current generation and host.
- Spec capabilities `role.producer`/`role.validator` (placement class) and
  `platform.OS-ARCH` (checked by the receiver against its own platform).
  Help and bash, zsh and fish completions cover the new commands and options.
- `hydra pool create|add|seal|claim|complete|cancel|status|list|run`: file-backed
  task pools under `$HYDRA_HOME/state/v2/projects/<project>/pools/<pool>` with
  private modes. `create` seals the bounds (tasks, outstanding claims,
  expansions, definition bytes, repair rounds, lease, default retry) in a
  digest-bound manifest; `add` appends workflow or exec tasks to the open
  expansion and `seal` freezes its membership before any task can be claimed.
  Claims are unique under the pool lock, carry the lock protocol's owner record
  and a token, and never exceed the outstanding bound. A stale claim (expired
  lease or dead owner) is reconciled from recorded evidence only: a terminal
  workflow run decides, an idempotent task with budget is re-queued, and any
  other unknown outcome becomes `recovery-required` for an explicit
  `complete --by` decision (`retry` consumes a repair round). `run` is a worker
  loop around the public `hydra workflow run` and `hydra exec` commands, so
  admission is unchanged and no second scheduler exists; `cancel` stops queued
  tasks and asks claimed work to stop through those commands.
- `hydra schedule add|list|remove|run-now|status`: host-timer schedules that
  print the exact crontab line, systemd user timer/service units and launchd
  plist for you to install; Hydra never installs a daemon. Every firing is
  `hydra schedule run-now <name>`, whose dedup token is the current slot, so a
  double cron fire, a timer plus a manual run or competing firings submit once.
  Submissions are a workflow run in the firing process, one sealed pool task,
  or the pool worker loop. Missed slots are skipped by default or caught up
  within `--catch-up-limit`; `--reboot-recovery` opts into `@reboot`,
  `Persistent=true` and `RunAtLoad` entries that start a new firing after a
  restart without replaying in-flight work. Help, bash/zsh/fish completions,
  `--json` envelopes and `docs/CONTRACTS.md` schemas cover both commands.
- Fleet task telemetry block 1: the task owner records in the task's `state.json`,
  and therefore in every receipt, observation and sealed result, what it measured
  about the execution phase (`hydra workflow run`/`hydra exec` and the descendants
  it waited for): wall seconds on the monotonic clock, user and system CPU from
  `getrusage(RUSAGE_CHILDREN)`, and peak RSS when the child raised the owner's
  children maximum, with `measured_by`, `scope`, `clock` and source provenance. A
  field the owner could not measure is absent and named under `unmeasured` with
  its reason (`rss_not_distinguishable`, `execution_not_started`,
  `child_not_reaped`, ...); nothing is recorded as zero in its place. No poller or
  daemon is added. Provider tokens and cost stay in the exec receipt the result
  collects; transport metrics record bytes and calls, not time.
- Remote workflow cohorts in statistics. `hydra workflow statistics-data` is
  schema 5 and adds one `T` row per listed step whose latest attempt was
  dispatched as a remote task (host, transport, placement `auto`/`pinned`,
  assignment generation, receiver state, telemetry, transport calls and bytes,
  unmeasured reasons), read only from the dispatch binding, receipt and
  observation, telemetry block, transport metrics and placement record through
  the read-only `workflow-task remote-tsv` helper; a remote exec receipt collected
  with the result supplies the step's `U` row. `hydra workflow statistics-json`
  and `statistics-compare` export schema 3 with `filter.location`, a filled
  `remote` block and new `cohorts` (by location, host, placement, generation and
  provider) and `telemetry` sections; every measurement is a number only when
  every eligible step reported it and `null` with `state` `partial`, `unknown` or
  `unavailable` otherwise. The native Statistics view gains the `C` remote cohorts
  page (runs, steps, outcomes, wall, CPU, peak RSS, transport bytes and the
  unmeasured count with its recorded reason per cohort, at 140x40, 80x24 and
  40x10), the `L` location filter (all, local, remote, each recorded host) and a
  scope note that says which remote receipts measured CPU and memory; local steps
  are a cohort of their own and are never measured as zero.
- `hydra fleet discover|qualify --source KIND[:LOCATOR]` acquires one explicitly
  selected live inventory and feeds the existing candidate importer: `ssh-config`
  scans the literal `Host` names of `~/.ssh/config` (or a file) and its literal
  includes, `ansible-inventory:FILE` reads an INI hosts file (groups become labels,
  secret-looking variables are counted and dropped, `vars`/`children` sections are
  ignored), and `dns-sd[:DOMAIN]` runs one terminating `avahi-browse` for
  `_ssh._tcp` and reports `unavailable` without the client. Each source runs once
  per invocation within `--timeout`, 1 MiB and 100 records, records its account or
  network scope and client, and is diffed against its previous private snapshot
  (`$HYDRA_HOME/fleet/discovery/sources/`): cache age and added, removed, changed
  and conflicting records are reported before selection (`--diff` lists them).
  Stale caches, missing files or clients, timeouts, partial output, identity
  conflicts and revoked identities are reported with provenance and never widen
  the selection; `qualify` over a source requires `--select`.
- `hydra fleet revoke candidate|source|transport|package|project ID --reason TEXT`
  records a final local revocation (private, with who/when/reason and the
  superseded binding) and `hydra fleet revoke list [--scope SCOPE]` shows them.
  Revoked identities show as `revoked` in discovery, re-import and resumed
  qualification, are refused by `fleet enroll review`, invalidate pending `fleet
  enroll apply` rows before any connection, and block every operation, task
  submission, alias reuse, setup and enrollment publication for a revoked alias;
  a revoked package or project is refused by bootstrap, review and `--project`
  operations. A changed host key now reports the presented and the recorded
  fingerprints with where each was observed (`qualify`, `enroll apply`, `remote
  trust-key`); acceptance stays with the operator's `ssh-keygen -R` and a fresh
  review. Revocation never cancels a task, uninstalls a package, deletes remote
  state or edits `known_hosts`. Help and bash, zsh and fish completions include
  the new commands and options.
- `hydra fleet enroll status --input INTENT [--json]` reads an intent's reviewed
  hosts with the progress `enroll apply` recorded for its digest
  (`fleet-enrollment-status`, `enrollment_status_schema` 1): never-attempted hosts
  are `not_started`, recorded rows keep their status (including
  `outcome_unknown`) and phase, and bindings revoked since review read `revoked`.
  It connects nowhere and writes nothing. `fleet enroll` now accepts `--json`.
- The control centre's Hosts tab opens an onboarding operator view with `O`:
  discovered and qualified candidates with filters by state (new, qualified,
  failed, conflicting, revoked, reviewed, unknown, enrolled), source, platform,
  label and text; a candidate detail with provenance, observation age,
  qualification result, presented and recorded fingerprints on a key change and
  revocation; the source changes of `discover --diff`; and the reviewed intent
  with per-host apply status, phase and operation ID. Every action is a
  `hydra fleet` child: `Q` runs `qualify --progress` and `r` runs `enroll review`
  into the private `$HYDRA_HOME/fleet/onboarding/`, and `a` shows the intent
  digest, project, package digest, prefix and the exact `fleet enroll apply
  --input INTENT --confirm DIGEST` command, which runs once only after the
  operator types at least 12 leading digest characters. Revoked, failed and
  conflicting rows are inspect-only; nothing is retried automatically, an
  interrupted apply is followed by a read-only status read, and the view never
  bootstraps a host or writes state. Qualified with recorded fixtures only
  (`tests/test_onboarding_view.sh`, `test-tui-onboarding`, `pty-onboarding`);
  no live multi-host onboarding was observed.
- `hydra workflow plan expand <head> --run <run-id> --proposal <file> [--json]`
  admits a bounded expansion of a finished schema 1 plan run (roadmap 9F). The
  closed `hydra-plan-expansion-1` proposal names new nodes, dependencies on
  sealed deliverables of earlier versions, new checks and the joins they feed;
  it is lowered into an ordinary static plan whose bundle inputs are the exact
  sealed bytes, compiled by the one compiler under the base run's own policy
  (obligation, handoff, source, tool and scope checks unchanged) and recorded
  as version N+1 under the head's private `planning/expansions/<run-id>/round-N/`
  with its own digest. Each round runs once through `hydra workflow plan run
  <round>/compiled.json --accept <sha256>`; a changed round, a changed sealed
  dependency or a second execution is refused. The policy's new `expansion`
  member bounds total nodes, work seconds, artifact bytes, rounds and repairs
  per claim over the whole chain; exceeding any is one typed
  `expansion_bound_exceeded` refusal, never a partial admission. The envelope
  may only shrink (`authority_enlarged`). A retry restates an earlier claim
  exactly and consumes its repair budget; restating a claim as new, changing a
  claim while calling it a retry, retrying verified work, retrying or depending
  on an outcome without a recorded terminal verdict, depending on failed or
  untransportable bytes and skipped branches are all refused or reported rather
  than completed. `expand <head> --run <run-id> [--json]` prints the chain with
  recomputed claim, dependency, run and integrity states. Help and bash, zsh and
  fish completions include the command; `make test-plan-expansion` runs the
  native and public-CLI cases.
- `hydra workflow plan evaluate <left> <right> [--estimates FILE]` compares two
  compiled alternatives in three separate concerns: decomposition quality
  (required and unconnected nodes, validation effort, declared transfers, declared
  rework budgets), fixed-graph scheduling (depth, width, critical path, time and
  cost to a verified result, hard budgets copied from the envelope) and host
  placement (declared only, never assessed). Estimate-derived figures are ranges
  or `null`; an estimate above a hard budget marks a conflict and never relaxes
  the budget; no preference claims semantic adequacy or global optimality.
- `hydra workflow plan observed <run-id>` prints an estimates document from a
  run's recorded step durations (one-second resolution ranges, no cost rows).
- `hydra workflow plan decision record|list|show` keeps, under the head's private
  planning state, which compiled alternative was selected and which were
  rejected, each reason, the compiler, analysis and policy versions and the exact
  analysis inputs; `show --json` replays every comparison from the recorded
  inputs and reports whether it matches byte for byte. Selecting a plan whose
  estimate exceeds its own hard budget is refused.
- `make test-plan-eval` (`scripts/plan-eval.py`) revives the archived finite
  planner pilot from Git history without editing it, adds eight held-out cases
  with sixteen incorrect artifacts, and reports planning, validation and
  scheduling effects separately: candidate acceptance per arm and interface,
  false acceptances and rejections, executed verified outcomes, elapsed times,
  repeated work, unknown cost and human corrections, a one-run scheduling
  calibration and the determinism check. Every declared corruption must be
  rejected for the target to pass. Help text and completions cover the new
  planning commands.
- `hydra remote add NAME DEST --ssh-config /absolute/file` binds an alias to one
  OpenSSH client configuration, as a finished guided setup records.
- The control centre passes `--binary FILE` to `hydra remote setup` when
  `HYDRA_REMOTE_SETUP_BINARY` names a helper, so a development build can
  provision from the Hosts tab with the unpinned helper the CLI's
  `asset_unavailable` recovery asks for; the plan shows it as not a release
  build, and only the provisioning command naming that same file is rerun.
- `make test-acceptance` runs the installed-build acceptance for the roadmap
  items whose source has shipped but whose acceptance had to be observed by hand
  (U1, U2, U3, U6, U7, U8, U9, U12, U13, U15, U17). The stdlib package
  `scripts/acceptance/` installs a fresh prefix and reuses the usability runner's
  journey and PTY observer helpers; each item's Acceptance sentences are checks,
  and the HTML and JSON report is an acceptance matrix (item, bullet, check,
  result, evidence) with retained snapshots, styled screens re-derived from the
  raw bytes, `/proc` and Git/tmux inspections and PTY recordings. It covers
  byte-identical repositories across open/configure/reopen, bootstrap-free
  transcripts, scrollback and shell history at 80 and 140 columns with the agent's
  `/proc/<pid>/environ` checked, conversations from an uninitialized repository
  from the UI and from an interactive `hydra spawn`, measured flicker (raw PTY
  bytes idle for 30 s, streaming, polling, pane switches and resizes replayed
  through a bounded VT emulator: full clears, identical-cell repaints, blinks,
  cursor moves), Details and Recovery wording for running, stopped and
  terminal-gone heads, hinted keys delivered as real key events, empty,
  single-agent and blocked multi-agent overview and coordination, in-app removal
  including a partial bulk action, Statistics round trips and the
  conversation-to-plan flow with exact revision and digest. `docs/ACCEPTANCE.md`
  documents the cases, thresholds and the gates that still need a human; the
  roadmap's delivery boundary table cites each item's automated acceptance.
- Reproducible T2/T3 qualification with tmux absent on the execution hosts:
  `make test-t2-headless` (remote command and headless-adapter tasks, reconnect,
  exact collection and dependent consumption, the local compiled plan, duplicate
  submission, lost start, owner death, cancellation, bounded logs and retained
  reservations) and `make test-t3-distributed` (the two-host fan-out, cross-host
  validation, join, composition and final check over two tmux-less loopback
  receivers, with lost acknowledgment, coordinator restart and stale results over
  the controlled transport and the same scenario over two private loopback OpenSSH
  daemons; `make test-t3-distributed-ssh` prints SKIP without sshd). The receiver
  side runs with a private PATH without tmux and a tmux stand-in that refuses
  terminal operations loudly (`headless_receiver_path` in `tests/headless_path.sh`);
  the coordinator keeps its own PATH. Both controlled cases run in `make test-fleet`,
  and CI requires the loopback SSH pass line next to `test-remote-setup-ssh`.
  `docs/T2_T3_QUALIFICATION.md` records the commands, evidence, the tmux
  dependency audit and the remaining operator step on a real host.
- `make test-u10-loopback` (gated in CI) onboards a fresh throwaway account
  behind a private loopback sshd through the control centre's Hosts tab over a
  PTY: typed-`yes` host-key trust, preflight, provisioning from this checkout's
  helper, the deterministic agent fixture installed as `codex` by the real
  recipe machinery from a private `agent-recipes.json`, a sign-in killed
  mid-way and resumed without being repeated, a sign-in whose verification
  fails and is retried, a real fixture-agent task launched on the host and found
  again after reconnecting, a second setup of the same account reusing the pin,
  a host whose sshd hides `git`, unrelated files byte-identical and no local
  credential copied. The case prints SKIP without root (or passwordless sudo)
  and sshd. Evidence lands in `build/u10-loopback-evidence/`.
- `make test-usability` runs goal-driven screen-only trials beside the scripted
  journeys: a deterministic rule-based evaluator (`scripts/usability/policy.py`,
  no model) is given only a goal in plain words and each screen, reads the
  controls the screen offers (footer and inline key hints, "Press n to ..."
  sentences, prompts, the tab bar once the screen says how tabs are reached) and
  presses the one whose label matches the goal's vocabulary, within a step bound.
  Six goals (`start-task`, `why-stopped`, `find-attention`, `leave-return`,
  `remove-stopped`, `approve-plan`) are verified independently against Git, tmux
  and Hydra state, and each gets a discoverability score (steps, dead ends, help
  opened, controls read, fit, completed). A control whose label matched the goal
  but did nothing fails its check; nothing is special-cased.
- Comprehension trials (`--trial comprehension`) reach each concept's entry point
  or empty state (head, shell TUI head, workflow, plan versus approved workflow,
  workflow run, gate and check, coordination, Fleet and host, statistics, live
  session versus completed work, interruption, removal) and assert that the
  visible text states purpose, when it helps, a concrete example and the next
  action in plain language within 80x24 and 140x40, that consequences precede
  approval, interruption and removal, and that mentioned commands exist in
  `hydra help`. `--trial NAME` selects one trial; `USABILITY_ARGS` passes options
  through make. The runner is now the package `scripts/usability/`; the report
  lists the live-provider, visual, human first-use and remote-onboarding gates
  as explicitly unexecuted.
- `make visual-review` installs this checkout into a private prefix, drives the
  installed native TUI over a pseudo-terminal through the planning, running,
  finished and failed, waiting-for-input, details, recovery, workflows,
  statistics, attention, review, identity, Fleet and 2.9.0 Hosts screens at
  80x24 and 140x40 in the dark, light and no-colour themes, keeps every state's
  raw bytes, renders each through the product's own terminal interpreter
  (`build/termviz-cells`, from `src/termviz/tools/cells.c`) with exact colours
  to HTML and SVG, and writes one contact sheet, `build/visual-review/index.html`,
  with before/after columns when `VISUAL_BASELINE=dir` names an earlier output.
  `make test-visual-lint` fails on text clipped at the edge or cut at the end of
  its area, overlapping panels, a missing focus indicator, colours outside the
  theme's declared palette or a status word in a contradicting tone, raw
  identifiers in headings or more than three outside detail and diagnostic
  screens, repeated keyboard hints and contrast below 4.5 (3.0 for muted text
  and borders); findings in `scripts/visual_review/lint-known.tsv` are reported
  as known. See `docs/VISUAL-REVIEW.md`.
- `hydra-tui --headless-fixture` accepts `--attention-fixture FILE` (given
  twice, the second is a failed refresh over a last good snapshot),
  `--review-fixture FILE` (the exact review of the selected attention item,
  validated as a public answer is) and `--keys KEYS` (replayed through the
  interactive dispatcher before the frame), so every attention, review, run,
  result, failure and recovery state renders deterministically.
  `scripts/capture-i4.sh` captures each of those states at 80x24 and 140x40;
  the before and after captures of the I4 visual pass are in
  `docs/evidence/i4/`, and `tests/test_native_tui_i4.sh` (run by `make
  test-tui`) checks each screen's content and compares a fresh capture with
  every committed after capture.
- The native PTY observer (`test-tui-pty`) writes a timestamped read index
  (`terminal.index`) beside the flushed raw stream so phases of a recording can
  be replayed and styled snapshots re-derived.
- `make perf-matrix` runs the item 10 measurement matrix over the existing I1
  fixture (`scripts/perf-matrix.py`, standard-library Python): 1/10/50 real
  worktrees with deterministic stand-in agents across quiescent, one-changing,
  all-changing and sustained-output cases, one or three attached native clients,
  local interactive and local headless workers, and preview closed or open.
  Cells record idle cost per role (CPU, wakeups, memory, descriptors), helper
  launches counted and attributed by PATH shims, scheduled interaction latency
  (PTY frame completion, never input-to-pixel), selected-head update latency,
  per-worktree change locality, output pressure, startup and result retention,
  with unsupported cells and unknown counters kept explicit. The evidence bundle
  (`hydra-perf-matrix/1`) stores revisions, hashes, seeds, tool versions, clock
  calibration, observer overhead and raw samples; `--evidence-dir` publishes a
  compact gzipped copy (`bundle.json.gz`), a Markdown summary, provisional
  budgets and gzipped raw samples within a byte budget. `--fixture-env KEY=VALUE`
  runs a fixture under a declared non-default configuration.
- `make perf-attention` (`scripts/perf_matrix_attention.py`, also
  `scripts/bench-attention.py --local-corpus`) scores `hydra workflow attention`
  against thirteen annotated local cases (blocked/approval, question, working,
  done-but-unseen, idle, unknown, failed step), reporting false positives and
  missed signals separately.
- `make test-perf-matrix` runs the unit checks, the attention corpus, the
  smallest interactive and headless cells and the bundle schema validation.
- `scripts/perf_matrix_merge.py` joins several runner invocations (a retried
  fixture, the 50-head cells run on their own) into one validated bundle and
  summary; fixtures keep their errors, cells carry the run label, and cells
  measured under a non-default configuration are flagged and left out of the
  proposed budgets.
- First Linux x86_64 container baseline under
  `docs/evidence/performance/2026-10-17-linux-x86_64/` (one trial, shared 4-core
  container, load recorded per fixture): 45 measured cells covering 1 and 10
  worktrees in all four cases with one and three clients, interactive and
  headless, preview closed and open, and 50 interactive worktrees quiescent and
  one-changing; Linux-container provisional (not frozen) idle, tail-latency,
  memory, recovery and locality budgets. The 10-head headless sustained-output
  cells and the 50-head headless cells could not be measured and are recorded
  as findings: concurrent supervised runs ending `observation_unavailable`,
  fixed in this release (see Fixed), after which the README's addendum measures
  the 10-head headless sustained-output cells with every run completed; and the
  native client never receiving a first snapshot at 50 headless heads, still
  open. The addendum also records that the host admission lock refused 1 of 10
  and 14 of 20 simultaneous `exec` starts. Remote headless and macOS cells are
  recorded as unmeasured.
- An upgrade path for hosts set up with `hydra remote setup` by an older Hydra.
  When the provision step recorded another Hydra version, `hydra remote setup
  status NAME` and `hydra remote setup list` report that step as
  `upgrade_available` ("older Hydra (2.9.0) on this host; upgrade to 3.0.0")
  with `data.upgrade` / `setups[].upgrade`, read-only, and name `hydra remote
  provision NAME` as the next command instead of reporting the setup done.
  Provisioning then plans the new pinned install (release asset checked against
  `fleet-assets.tsv`, or the unpinned `--binary FILE`) beside the old prefix,
  with a plan member `upgrade` naming both versions, the previous install,
  which stays, and the alias's switch from the old to the new `bin/hydra`.
  After approval and the exact-version handshake the verify step runs again and
  only the alias's `hydra` path changes; a lost install response or a failed
  re-verification reconciles on rerun without installing twice, and a finished
  upgrade reruns as a no-op. `hydra remote setup remove` still refuses a
  finished, published setup. The Hosts tab of `hydra tui` lists such a setup
  with the same text and runs the same plan and approval flow. A preflight
  snapshot that an older Hydra marked reusable is no longer reused as this
  version when an enrolled alias is upgraded. See
  [Upgrading a host](docs/FLEET.md#upgrading-a-host).

### Changed

- `hydra fleet tui` remains as a compatibility entry: it opens the same control
  centre filtered to remote work (`L` or Esc widens it) and reads the fleet
  helper's own `tui-visual-data` and `attention-data` streams. It no longer has
  its own tab order, its own Work list (`REMOTE HEADS / DESIRED`), a separate
  `REMOTE TASKS` panel or a separate keymap (`c` interrupt): remote heads and
  tasks use the one Work list, `x` interrupts, `c` is coordination everywhere.
  Host statistics (`D`) are unchanged.
- A workflow task step whose first submission a receiver refuses before acceptance
  (`capability_unavailable`, `unmapped_project`, `submission_conflict`,
  `missing_dependency`, `placement_mismatch`) now records that code in
  `remote-response.json` and fails, instead of reporting `waiting-remote` for a
  dispatch that can never be reconciled; transport failures still wait.
- The fleet handshake accepts receivers that report Hydra 2.x or 3.x on fleet
  protocol 1 (it required 2.x), so 3.0 receivers and a coordinator's own staged
  3.0 install qualify; a 2.x coordinator still refuses a 3.x receiver.
- The statistics feed header is `HYDRA_STATISTICS<TAB>5` and the JSON export
  schema is 3 for such feeds (1 and 2 remain for older feeds); readers accept
  feed schemas 2 to 5 and the additions are additive, so older export consumers
  skip the new sections. The statistics footer and side panel name the `C` and
  `L` keys; the "CPU and memory: not measured" note now reports what remote task
  receipts measured and says that local steps remain unmeasured.
- The monitor's `Y` / `N` bind the decision to the selected run's one
  pending, undecided input request when its evidence is loaded and current,
  instead of asking for the request ID; with several, none or stale evidence
  the ID is still asked for. The typed confirmation names the run and request,
  and a decision still never resumes the run (`R` does).
- tmux is documented as required only for interactive terminal operations; headless
  heads, exec, workflows, remote tasks, bootstrap, install and doctor run without it.
- Visual pass over the attention queue and detail, the exact review, Details,
  Recovery and the run panels (roadmap I4, source pass; acceptance is the
  user's review of the `make visual-review` contact sheet). Attention leads
  with who needs the user and lists items in aligned WHAT / TASK / STATE
  columns with one wrapped reason line each, dropping a subject's host and
  then its step before eliding a name; its detail opens with the item, the
  seen state (separate from any decision), why it needs the user and the next
  action, then an IDENTITY group with the full digests (Space/b scroll it);
  loading, empty, stale and unavailable states say what is known and that
  `I` refreshes. The exact review leads with the task, step and read-only
  binding, keeps its key hints in the footer, lists each reference with its
  state and a middle-elided locator and labels the identity and full-log
  views. Details lead with the reason for attention and wrap long values;
  Recovery explains the selected finding in full under the list and its
  detail ends with a NEXT group after the DIAGNOSTICS; run panels end a cut
  head or Next sentence with an ellipsis between words and drop "so far"
  from a running time too long for its cell; Overview cards wrap a caption
  over two rows at a clause or word; dependency graphs join edges with
  box-drawing junctions and use rounded node corners in Unicode. A remote
  head's desired state is muted and kept apart from its observed status, and
  its card says liveness is unobserved instead of repeating the footer keys.
- Keyboard help (`?`) lists one "key  what it does" entry per row (two side
  by side from 110 columns), wraps long descriptions instead of cutting them,
  adds an ATTENTION AND REVIEW group (Enter, r, s, n/N, Space/b, L, f, i, I)
  and scrolls with j/k and Space/b; any other key still closes it.
- Footers below 100 columns carry a compact set of hints that fits whole
  (`? help` lists the rest), and a footer that still does not fit drops whole
  hints from its right, keeping `? help` and `q quit`, instead of cutting a
  hint in half. Details' footer keeps `a`, `p` and `Esc back`; its NEXT group
  lists coordination, removal, more actions and technical details. Work's footer
  under 100 columns leads with `j/k select` for local work and keeps `? help`
  for a remote head.
- Recovery rows say what a finding offers (`files kept`, `safe to clear`,
  `cleanup preview`, `review first`) instead of its raw kind, and the finding's
  kind, source path and confidence sit under a DIAGNOSTICS heading after the
  plain-language account.
- Details explain a stopped head in plain words: a head whose agent reported
  its exit (or failure) and whose terminal is closed says so and that the
  worktree's files are kept with `a` restarting the terminal, as the
  terminal-gone account already did. Both accounts are two rows and the NEXT
  group is two rows, so the account and every action fit 80x24 (the
  terminal-gone Details previously pushed `x remove` below the panel).
- The narrow (under 100 columns) Workspace plan footers name `Tab pane`, the
  hinted way back to the agent pane after Ctrl-B Tab leaves its input.
- Explanations where users meet each feature: Work's empty state gives an example
  of two heads; Workflows wraps its explanation at 80 columns and names the plan
  review (E) as the usual way a run starts; Overview's run panel and the
  statistics empty state wrap instead of clipping; Attention's empty state says
  what the view lists (approval requests, failed checks, results to review,
  stopped terminals) and what Enter and r do; the plan pane says a proposal runs
  nothing until validated and its exact revision approved; Coordination says when
  it matters with an example and no longer clips its last line; Hosts says when a
  remote machine helps; Details says `Session` is the live terminal and `Reported`
  the outcome the agent declares; the attached status row says leaving or closing
  the view keeps the agent running. The shell TUI's empty list explains a head the
  same way.
- The I1 stand-in worker accepts an `interval_ns` override per phase and waits a
  bounded 120 s for a slow supervised sink before retaining its final result,
  recording the wait; `phase_proof` validates a named phase; the native PTY
  observer honours `HYDRA_ITEM10_PATH_PREFIX`; Linux process samples add
  reaped-children CPU, thread and context-switch counters. The I1 readiness
  check accepts the 3.0 Work list's WHERE column; the perf matrix waits 15 s
  plus 0.5 s per head for a client to show every owned head.

### Fixed

- On macOS, which has no `setsid(1)`, a timed-out native helper
  (`hydra snapshot --native` and its probes) could still leave a descendant
  running when that descendant's parent had already exited: the helper shared
  the CLI's process group, so only the process-table walk was left, and no
  parent chain led to the orphan. The helper now gets its own session through
  `setsid(1)`, else the `setsid` call through `perl` (shipped with macOS), else
  `python3`, each replacing itself with the helper so its pid is unchanged; the
  process-table walk remains the last resort. `make test-parity` also runs the
  tree and orphan cases with those tools hidden from `PATH`.
- Hydra state stays private below a directory that carries a default POSIX
  ACL. There the kernel ignores the umask, so `umask 077` alone created
  `HYDRA_HOME`, `admission/`, `locks/` and `state/` group-writable, and
  admission then refused its own storage: every `hydra spawn` failed with
  `state_unavailable`. A new `HYDRA_HOME`, the admission directory and every
  directory `hydra_private_mkdir` creates are now also set to 0700 explicitly;
  existing directories keep their mode, and a shared home Hydra did not create
  is still refused. Covered by `tests/test_acl_state.sh`, which skips where
  default ACLs cannot be set.
- The admission `state_unavailable` message names the precondition that
  failed (home or admission directory ownership and mode, the lock, the
  policy, or free disk space); the error code is unchanged.
- Concurrent supervised headless runs no longer stop healthy workers when a
  provider status observation cannot be recorded (item 10 finding 1: ten heads
  with sustained output lost 8 to 10 runs as `observation_unavailable`, exit
  125). The cause was the shared project state lock: every status line ran a
  synchronous `hydra adapter ingest` whose lock wait gave up after 5 tries of
  50 ms, and the failure was reported as "unsupported adapter status". The
  supervisor now records a status only when it changes within the run, retries a
  failed one no sooner than 1 s later and once after the provider exits, and
  never stops the worker for it; the receipt's new `diagnostic.observation`
  keeps the failure count, the last ingest's exit status, deadline flag and
  stderr, and any final status never recorded. Observed status waits up to about
  2 s for the state lock (as declared outcomes do), holds it only to recheck the
  head and replace five small files, and an ingest stopped at its deadline releases the
  locks it owns. `hydra adapter ingest` now reports an unsupported status, a busy
  state lock and a failed write distinctly. The `observation_unavailable` end
  state is no longer produced. A new case,
  `make test-one T=concurrent_headless_observation`, runs ten concurrent
  supervised heads (`HYDRA_TEST_OBSERVATION_HEADS` scales it).
- Workflow task dispatch ignored an alias's recorded `ssh_config` and `principal`
  (honoured by `hydra fleet task` and `fleet list`), so a setup-created alias could
  not reach its host through its own client configuration; recorded destinations
  now carry both when bound, and existing records without them stay valid.
- `hydra workflow attention` and the control centre's Attention reported a
  registered project that had never recorded a workflow run as unavailable
  (`workflow run storage is unavailable`); an absent run store under an
  existing project is now an exact empty list. A run store that is not a
  directory, or a missing project, is still unavailable.
- The bounded native-helper runner (`hydra snapshot --native` and the protocol
  and version probes before it) no longer lets part of a timed-out helper's
  subtree outlive the call. It signalled the helper's descendants from one
  process-table walk, so a descendant that had already been reparented, or was
  forked after the walk, was never signalled, and the parent stopped the
  watchdog as soon as the helper itself exited, before its KILL pass. The helper
  now runs in its own session (`setsid` where available) so a timeout signals
  the whole subtree as one process group, with the process-table walk kept as the
  fallback; after a timeout the call waits for the TERM, then KILL pass to finish
  and until nothing of the subtree still runs. Exit codes, the `124` timeout
  status and the named fallback reasons are unchanged.
- `check_tmux_version` accepted a tmux on PATH whose `tmux -V` failed or printed no
  parsable version, because the numeric comparison error was taken as "new enough";
  such a tmux is now reported as unusable.
- Enter in the Workspace opens Details for the selected head from whichever
  pane holds focus, as the SELECTED WORK pane says.
- An in-app removal of the selected head moves the selection to the nearest
  surviving head at once instead of leaving the removed row selected until the
  next snapshot; a refused or skipped head keeps the selection.
- `make test-bench-i1` always failed its cancel stimulus: the I1 gate waited
  for a "Current snapshot" status line that the native client now shows as
  "Live".
- `make test-parity` and `make test-tui-pty` no longer fail on a host whose init
  reaps orphans on a schedule instead of at once (such as a container's PID 1):
  the cases that check that a terminated owner's descendants are gone treated an
  already-dead descendant that still awaited init as alive. They now allow a
  bounded reaping grace, and the parity case also covers a helper whose
  descendant was orphaned before the timeout.
- `hydra workflow resume` after a coordinator crash now reconciles a remote
  task step whose observer was killed with it, instead of stopping at
  `waiting-remote` (exit 3) without observing the task. Workflow recovery
  counted a killed worker as alive while it was an unreaped zombie, which lasts
  until init reaps it (late or never with some container inits), so the step
  was left `running` past the point where recovery restarts remote
  observations. A zombie now counts as exited for workflow owners and workers.

## [2.9.0] - 2026-09-28

### Added

- `hydra remote setup NAME [USER@]HOST` guides a fresh SSH account to a verified
  fleet alias and resumes from private state when rerun; `hydra remote setup status
  NAME` shows progress, and each step has its own command (`trust-key`, `preflight`,
  `provision`, `agents`, `install-agent`, `sign-in`). Every change shows a plan and
  needs approval: interactive `y` (typed `yes` for a host key), or with `--json`, CI
  or no terminal an `approval_required` result (exit 3) naming the exact approving
  command. `trust-key` never accepts a changed or ambiguous host key and only appends
  the approved line to known_hosts; `preflight` reports platform, tools and existing
  installs read-only and without sudo. macOS remotes pass preflight with a
  warning when an unpinned helper will be installed (`--binary FILE`, or this
  host's own helper for exactly the same platform); other platforms fail with
  `platform_unsupported`. Help and bash, zsh and fish completions include the new
  commands.
- The control centre adds remote hosts: the Hosts tab (`H`, now also in local
  work) lists unfinished setups (from `hydra remote setup list --json`) and `A`
  starts one from an SSH destination. Hydra runs the same `hydra remote setup`
  commands, shows each step, requirement (with its suggested fix) and plan, needs
  a typed `yes` for a new host key and `y` for other plans, pauses on a missing or
  pre-3.0 tmux (heads cannot run there; Enter continues anyway) while other
  preflight warnings only show in the step list, and never offers to
  accept a changed key. After provisioning it shows the agent inventory so you can
  pick agents to install (after reviewing the installer plan) or sign in to; both
  run on your terminal, and a failure is explained from the error the CLI recorded.
  While a step runs it shows what it is doing and for how long (`Checking the
  host key… 12s`); Esc or `c` cancels it (Hydra stops the step's processes and
  shows the recorded setup status, so continuing later is safe) and `b` keeps it
  running in the background. The form's SSH config file field accepts `~/...`
  (expanded to your home directory; nothing else is expanded). On Hosts, `e`
  edits an unfinished setup that has not changed the remote (the form opens
  prefilled; the same name replaces the old record after you approve its
  removal) and `x` removes a setup's record after showing what stays on the
  remote. A name that already has an unfinished setup is caught in the form,
  which offers to continue, edit or remove that setup instead.
  Below 100 columns the tab bar uses short labels (`Coord`, `Flows`, `Stats`) so
  every tab, Hosts included, stays visible at 80 columns.
- `hydra remote setup list [--json]` lists every setup with its destination,
  status and next step, read-only. `setup status NAME --json` reports a failed
  installer or sign-in's recorded `steps[].error{code,message}`, and preflight
  requirements gain an additive `suggestion` (an example install command on Linux)
  beside `detail`. `hydra remote setup remove NAME [--approve PLAN_SHA256]`
  deletes a setup's local record and lock so a setup bound to the wrong
  destination or SSH config can start again (`setup_binding_changed` now names
  it). It never connects to the remote: its plan, approved like any other, lists
  what earlier steps left there (Hydra install, agents, sign-ins) and in
  known_hosts, none of which is undone; it fails with `setup_busy` while a step
  runs and with `setup_complete` for a finished setup whose alias is published.
  `setup list` rows gain `ssh_config` and `remote_changed`. `status`, `list` and
  `remove` are reserved setup names.
- `hydra agent locate [--json] [--record EXECUTABLE PATH] [--forget EXECUTABLE]`
  finds agents outside PATH (`~/.local/bin`, `~/.opencode/bin`, nvm, mise, ...)
  as `agent-inventory` schema 1 and records a private per-executable location.
  Resolution is PATH first, then a valid record, in both the shell and native
  resolvers, so `spawn`, `agent list`, headless `exec --profile` and `agent
  probe` find installer-placed agents on hosts whose non-interactive PATH omits
  them. Records must be absolute, named after the executable, owned by you or
  root and not group- or world-writable. Help and completions include it.
- `hydra remote agents NAME [--record EXECUTABLE=/abs/path]` shows each agent's
  status on the remote (receiver inventory, else the preflight scan), records
  off-PATH locations and selects agents to install or sign in (interactively, or
  by running the listed `install-agent`/`sign-in` commands). `hydra remote
  install-agent NAME --agent A` runs the provider's own official installer
  (built-in recipes for claude, cursor, opencode, codex, agy and pi, each checked
  against the provider's docs on 2026-09-28) over `ssh -t` as your user, only after
  approval of a plan binding the exact command, which runs the installer under
  `umask 022` so a group-writable remote umask cannot leave an agent executable
  that Hydra then refuses; no sudo, and Hydra adds no symlinks or PATH changes. It checks prerequisites first, verifies the result by `--version`
  and the help probe, offers to record an off-PATH location, and reconciles an
  interrupted install by inventory instead of re-running it. A private
  `$HYDRA_HOME/fleet/agent-recipes.json` can replace recipes (plans say
  `source: local`); recipes never come from the remote. `hydra remote sign-in NAME
  --agent A` runs the provider's sign-in with the resolved absolute executable and
  verifies it by the provider's documented status command or credential file, else
  asks you to confirm; failures are recorded and can be retried, and credentials
  are never copied.
- Fleet receivers advertise `agent-inventory` (read-only; also a headless probe
  of one candidate) and `agent-locate-record`, and the handshake additively
  reports `platform: {os, arch}`.
- `hydra remote provision NAME` installs Hydra into a private pinned prefix
  (`~/.local/share/hydra/fleet/DIGEST`) on the remote, never changing PATH or
  other installs. The plan names the platform, exact version, helper digest and
  whether it is pinned (release asset) or unpinned (`--binary FILE`, or this
  host's helper for an identical platform). Release assets are downloaded with
  `curl -fL`, checked against the digests shipped in `fleet-assets.tsv` and
  cached privately; a mismatching download is discarded. A same-version install
  or an identical pin is reused without changes, and an interrupted install is
  reconciled on rerun instead of repeated, rebuilding a deleted local package
  when this Hydra reproduces its recorded digest.
- Releases carry static Linux `hydra-fleet` helpers for x86_64 and aarch64,
  reproduced by CI (`make build-fleet-static`) and listed in `SHA256SUMS`.
- `hydra fleet package --platform OS-ARCH` binds a package to a platform and
  checks the helper's executable header; packages can also be built from an
  installed prefix. Bootstrap refuses a remote with a different `uname` before
  running the package helper (`platform_mismatch`).
- `install.sh` installs `share/licenses/hydra/` and
  `share/hydra/fleet-assets.tsv`; `uninstall.sh` removes them.
- `hydra doctor` reports group- or other-writable Hydra state in `$HYDRA_HOME`
  and the repository's `.git/hydra`, and `hydra doctor --fix-permissions` repairs
  it: it removes group and other write from your own regular files and
  directories, never follows symbolic links, and only reports entries owned by
  someone else or that are not files or directories. Help and bash, zsh and fish
  completions include it.
- `make test-umask` runs the fast checks, a umask state acceptance test and the
  DAG fleet cases under umask `002`; CI runs it with the shell suite on Ubuntu.

### Changed

- The fleet installer requires the packaged `bin/hydra` and its handshake to
  report exactly the helper's own version instead of any 2.x release.
- Test suite (contributors): `make test-one T=<name>` runs one `tests/test_<name>.sh`
  the way `make test` does. Shell cases, including Fleet shell cases, take native
  binaries only from `BUILD_DIR` and fail with a clear message instead of using a
  stale `./build`. Each case gets private `TMPDIR`/`TMUX_TMPDIR`, runs detached
  from any caller's tmux (so checks no longer skip inside tmux), and leaves no
  temporary files or tmux sockets behind. Shell cases start longest-first, the
  dashboard case runs in parallel, fixed sleeps that raced asynchronous work now
  poll, and the loopback-SSH enrollment and accepted-run retention tests run in CI.

### Fixed

- Hydra creates its own state, locks, workflow runs, event archives, exec and
  gate evidence, caches and the repository's `.git/hydra` records without group
  or other write permission, whatever your umask. Under a group-writable umask
  such as Ubuntu's default `002`, workflow `steps/` directories, run records and
  other entries were group-writable, so Hydra's own readers refused them: run
  statistics and remote transport metrics were reported as unknown, and a
  pre-created home was refused by admission. The ownership checks are unchanged.
  Worktrees, agents, hooks, tmux sessions and the commands run by exec, gate and
  workflow steps keep following your umask; outputs a step writes into its run
  record are made private when the step ends.
- Planning launch and workspace workflow controls no longer pass their private
  umask to the heads, agents and step commands of the runs they start.
- `hydra fleet auth login` returns after the provider's sign-in instead of
  replacing Hydra with `ssh`, reports its exit status, and runs the remote
  agent by its resolved absolute path.
- Headless runs execute the exact executable the profile probe resolved.
- An `exec` worker's timeout watchdog no longer outlives a worker that was
  killed: it stopped only with the worker, so after a `SIGKILL` it kept running
  (with a `sleep` for the whole timeout) and at the deadline signalled a command
  PID the lost worker could no longer vouch for. It now leaves as soon as its
  worker is gone and signals only processes that are still that worker's
  unreaped children.
- An attached agent pane no longer types stray text such as `1;0c` into the
  agent. Hydra answered tmux's terminal queries through the agent's input; when
  Hydra was held up (for example by a terminal that stopped reading its output)
  and an answer reached tmux after its 5-second query window, tmux passed it on
  as keys. Hydra no longer answers them; tmux learned nothing from the answers.
- Fleet SSH no longer hangs when `~/.ssh/config` enables `ControlMaster auto`
  with `ControlPersist` (a common `Host *` setup). The first connection started a
  background master that kept Hydra's captured output open, so `hydra remote
  setup` (the host-key check), preflight and fleet requests waited until the
  master exited, up to its whole `ControlPersist` time, even past `--timeout`.
  Hydra now never starts or reuses your own SSH masters: every Hydra SSH
  connection passes `ControlMaster=no` and `ControlPath=none` unless the alias
  uses Hydra's own `--multiplex`, so host-key checks always verify the host
  itself. A command's own exit now also ends its output capture shortly after,
  even when a background process still holds the output open.
- The control centre footer no longer shows `Current snapshot · age Ns`, whose
  age restarted with every two-second refresh. It shows `Live` while refreshes
  succeed and `Updated Ns ago`, counting up, once the data is older than two
  refresh intervals (plus one remote request in fleet mode); a failed refresh
  shows `STALE: last good snapshot, updated Ns ago`.
- A failed SSH connection during remote setup says why: the error message ends
  with OpenSSH's own reason (also in `data.ssh_error`), such as `ssh: Could not
  resolve hostname ...`, `Permission denied (publickey)` or `Connection timed
  out`, and the recovery names the likely fix (for an unresolvable name: check
  the destination or pass the SSH config file that defines it). The control
  centre shows it on the error screen.

## [2.8.0] - 2026-09-27

### Added

- `hydra kill --dry-run` previews a branch, `--all` or `-g/--group` selection:
  each active head's session, worktree, tracked and untracked changes, and that
  its branch is kept. It never prompts or changes state; `--force` stays a
  preview. Help and bash, zsh and fish completions include it.
- Policies accept the write scope `@spawned:*`, authorizing writes only to heads
  created by the plan's own spawn steps; plans still name concrete heads.
- Plans carry their own inputs, so planning never requires committing files to
  your checkout. Agent steps accept an inline `prompt` (up to 32 KiB) instead of
  `prompt_input`; `workflow plan propose --asset NAME=FILE` publishes up to 16
  custom files (such as a verifier) that `data.inputs` reference as
  `{"asset": NAME, ...}`, and `validate`/`compile` accept `--assets-dir`. Prompts
  and assets are embedded in the compiled plan and bound by its digest, so any
  change requires fresh approval. `show` and `explain` preview inline prompts.
- Exec `argv` in a compiled plan can pass a step's materialized input as
  `@input/<name>`.
- `hydra gc --policy orphaned --path <worktree>` limits a run to one leftover
  worktree. Doctor, `hydra du` and Recovery show leftover worktree sizes, measured
  with a time bound and reported as unknown rather than zero.
- The plan view's `F` requests changes: `hydra workflow plan proposal <head> --return
  <feedback>` records that the exact draft was sent back, so it cannot be reviewed,
  validated or launched until the agent republishes, and the feedback is typed into
  the agent's pane for the user to send with Enter.
- Plans launched from an agent proposal are bound to that head instance. The TUI
  submits the run ID into the planning conversation, then approval waits, failed
  steps and the outcome; the run owner also records deduplicated inbox notices for
  that exact instance, including when the TUI is closed.
- Overview centres on the run: a run panel lists each step with its kind and role,
  state, attempts, duration and the head it ran on, and says what happens next or
  what the run needs from you ("Worker branch … holds the result: review · land ·
  dismiss"). With no run it explains how one starts; the queue chart appears only
  when work has been queued.
- Headless heads describe their steps: Details and the workspace show
  `headless (no terminal)` and the agent of the current or last step
  (`codex · step implement · running`) with its executable version, model and
  reasoning effort, tokens (in, cached, out), cost and duration. A model or effort
  the provider reports is shown as reported; one read from the provider's
  configuration (such as `~/.codex/config.toml`) is labelled "configured default …
  (not observed)"; anything else stays unknown, never zero.
- `p` on a headless head shows a bounded, read-only view of its step: the running
  agent's events (assistant messages, commands, file changes, usage) with a raw
  fallback, a command's output, or a finished step's declared result. Provider
  output is copied privately only while the step runs and removed when it ends.
- When a plan run succeeds, fails or is cancelled, Hydra retires the heads it
  created for verification steps with `hydra kill --protect-untracked` once their
  evidence is sealed in the run record; their branches are kept. A verifier head
  with changes is kept for review, every outcome is recorded as a run event, and
  a failed retirement never changes the run result. Worker heads stay until you
  land or dismiss their result.
- Reviewing a result of a compiled plan run shows what the run produced and how it
  was checked: the verdict, the deliverable's text, each requirement with its check,
  the verify step's exact command with a filtered summary of its output (full log
  with `L`), duration, agent, executable version and token use per step, the worker
  branch's commits, files and bounded diff as currently observed, and the `git` and
  `hydra` commands that would land and clean up. Hydra never runs them.
- Attention items can be marked seen with `s` from the list or detail view. The
  marker is kept per user in `$HYDRA_HOME/attention/seen.tsv` (512 entries, keyed by
  identity and revision) through `hydra workflow attention-seen`, survives restarts,
  moves the item to a collapsed Seen group and out of the count; a new revision
  shows it again. A seen approval stays listed until someone decides.
- Attention lists failures that need your decision: a failed check reads "Check
  failed · ux-greeting · repo-check — greeting-committed; review the log and send
  the plan back or retry", and a failed agent step, a step or run needing recovery
  and a run whose delivery was rejected get their own item (kind `failure`). They
  lead the list, count as needing you ("1 failed check or step needs a decision"),
  and stay listed when marked seen until the step succeeds or a later run of the
  same plan from the same planning head succeeds. `r` opens the run's result
  review with the failed requirement and the log summary (readiness `failed`).
  Fleet attention reports a remote task that failed as the same kind; cancelled
  and unknown outcomes are never claimed as failures.
- `hydra resume --terminal <branch>` restarts only the terminal of an interactive
  head whose tmux session is gone. It requires the existing worktree and never
  creates, resets or cleans it, starts what the head's profile resumes (Codex
  `resume --last`, a shell for `none`), and refuses clearly when the worktree is
  missing.
- The Statistics view shows agent tokens (in, cached, out), cost only when reported,
  agent, executable version, model and effort per step and per run, with totals for
  the selected scope. Workflow statistics data is schema 4 with one `U` row per agent
  step from its exec receipt; schemas 2 and 3 remain readable.
- `Ctrl-B [` in a local attached pane opens the agent's own tmux history (copy
  mode on that exact session): PgUp/PgDn or arrows scroll and `q`, Esc or
  `Ctrl-B ]` return to live output. The attached client draws on tmux's alternate
  screen, which keeps no scrollback of its own.
- When another, smaller client of the same tmux session typed last, tmux sizes the
  window to it and fills the rest of Hydra's view with dots; the attached pane now
  says it is "sized by another client" and that typing there takes the size back.
- `make test-usability` adds three installed journeys at 80 and 140 columns.
  `result-review` drives an in-app plan through a headless worker's two-file commit,
  a repository check on the worker head and a verifier head, then checks Overview's
  run panel, the grouped worker with land/dismiss, the retired verifier, the task
  diff and the result review (verdict, requirements, command, files and diff).
  `recovery` fails the repository check, checks the run panel, Attention and the
  review, then recovers through the planning agent's corrected revision, validated
  and executed with `y`. `recovery-terminal` removes an interactive head's terminal
  and checks that Hydra neither infers failure nor loss and that the offered action
  restores access. The provider fixture is installed as `codex` on a private PATH
  and reached only through the built-in profile's launch and headless contracts.
  Reports list every failed desired-behaviour check of a journey.

### Changed

- Execution approval is an in-app confirmation (`y`; `n`/Esc cancels) showing the
  revision, a 12-hex digest, the policy and what the run does, instead of typing the
  64-hex digest. The TUI still passes the full digest, and a changed draft or policy
  still refuses launch.
- The planning workspace gives the agent conversation full height and most of the
  width beside the plan review. At 80 columns navigation stays and the focused side
  gets the rest; `B` (Ctrl-B B from the agent) shows the review.
- Attached panes read "codex · session running" instead of "AGENT UNKNOWN": the
  agent and observable session state, never a claim that the agent awaits input.
- Heads a workflow run creates are grouped under their run, and a run launched
  from a planning conversation under that planning head, in Work, Overview and the
  workspace navigation (`add-kill` ▸ `plan run kill-dry-run · succeeded` ▸ `worker
  …`, `verifier …`). Runs start collapsed; Enter or `l`/`h` expands and collapses
  them. Header and Overview counts describe the heads you started, with run heads
  counted inside their run ("1 head (+2 in runs)").
- A headless head never needs attention merely for having no terminal; attention
  comes from failed steps, approval waits, runs needing recovery and approval
  requests. A planning head's details show its plan approval ("plan … approved …
  · run … · succeeded") instead of `Approvals 0 of 0`; gate counts are labelled
  "Approval requests".
- Technical details are grouped into identity, lifecycle, adapter and sources.
- Attention rows read as sentences with the workflow and step, for example "Result
  ready for review · kill-dry-run · verify", followed by why it needs you; long rows
  wrap instead of being cut, and a partial snapshot is explained in plain words only
  when it applies. `workflow attention-data` and `fleet attention-data` are wire
  version 3: version 2 appended the workflow name as a presentation label and
  version 3 appends a presentation detail (the requirements a failed check
  decides). The native TUI reads versions 1 to 3.
- Review navigation styles headings, check results and diff lines, jumps between
  sections with `n`/`N` and pages with space/`b`.
- Captured agent output reads as a faithful transcript. The Details terminal
  excerpt captures the pane's colors and joined lines (`capture-pane -e -J`, 40
  lines of history) and keeps the newest output instead of failing when large;
  headless step output keeps color. Each line is interpreted by the same termviz
  terminal model as the attached pane, so Unicode, emoji, colors, tabs and
  carriage-return progress lines match it, while screen erasure, cursor movement
  and OSC/DCS payloads are dropped. Long lines wrap at the view width with a `↪`
  continuation marker instead of being clipped, action results and review logs
  wrap the same way, and unified diffs without their own colors get theme tones
  (added, removed, hunk and file header); with `NO_COLOR` or `--no-color` the
  `+`/`-` markers remain. The excerpt is labelled a read-only transcript that
  PgUp/PgDn scroll (result overlays page the same way), and key
  hints printed by the provider ("esc to interrupt", "← for agents") are named as
  belonging to live input.
- termviz lays out emoji like tmux 3.5: ZWJ sequences, skin-tone modifiers and flag
  pairs occupy one two-column cell, VS16 widens a narrow symbol, and invisible
  format characters (zero-width space, bidirectional controls) are dropped instead
  of shown as `?`, so attached panes stay aligned with tmux. ASCII mode (a non-UTF-8
  locale or `--ascii`) approximates box drawing, arrows, bullets, quotes and Latin-1
  letters in the same columns instead of turning them into runs of `?`, and says so
  in the Details transcript.
- Attached panes always name how to leave agent input and close the view, fitted
  to the width down to 40 columns (`Ctrl-B Tab leave  Ctrl-B x close`); Esc and Tab
  still go to the agent. Leaving input and closing the view say that the agent keeps
  running and how to reopen it.

- The guided local policy now allows `sh`, `git`, `make` and the head's own agent
  profile, writes inside plan-spawned heads, 3600 seconds and a 1 GiB free-space
  floor, so agent-implemented plans can validate. Its approval flow is unchanged.
- The planning handoff explains how to express a spawned worker, an agent step
  with its instructions inline, and verification with the repository's own
  checks on the worker head under that policy. It tells the planning agent never
  to commit while planning or change your checkout, and to use `--asset` only for
  genuinely custom files. The `P` policy prompt notes that the plan carries its
  own prompts and assets.

### Fixed

- Opening a head whose terminal is gone from Work (`a`, as Details and Recovery
  offer) restarts its terminal in the same worktree through `hydra resume
  --terminal` and then attaches, instead of showing an empty pane or "CLIENT
  DISCONNECTED". Committed and uncommitted work are untouched; when the worktree
  itself is missing the restart is refused and nothing is recreated. Details,
  Work and the workspace offer "a restart its terminal" for such a head.
- A disconnected attach client no longer captures keys: Tab, Esc and `a` work in
  Hydra again (previously every key reported "Input not delivered" until `Ctrl-B`
  was used), and `a` or `Ctrl-B r` reattaches.
- At 80 columns and in the compact layout the attached footer no longer cuts off
  `Ctrl-B x close`; the notice after closing a view no longer says input is still
  attached.
- Headless step output no longer shows fragments such as `[31m` where escape
  characters were deleted, and a byte-bounded tail never starts inside a character
  or escape sequence.
- Review text wraps by display width instead of bytes, so multi-byte characters
  are no longer split into `?` at the wrap point.
- New tasks whose names contain spaces or other invalid characters start on a
  derived branch (`add kill dry run` becomes `add-kill-dry-run`) instead of failing.
- `invalid_source` names the checkout and the failed condition, lists tracked
  changes with a commit-or-stash recovery, and the TUI shows readable diagnostics.
- Doctor, cleanup, `doctor --fix` and TUI Recovery now use the `hydra gc --policy
  orphaned` detector: only `head_<id>` worktrees under the recorded worktree root
  whose head record is gone. User-created sibling worktrees such as
  `hydra-<branch>` are no longer flagged or offered for removal, and current
  leftover head worktrees are no longer missed.
- Cleanup removes leftover worktrees through gc, keeps worktrees with uncommitted
  changes unless `--include-dirty` is passed, and keeps branches.
- The Recovery finding runs `hydra gc --policy orphaned --dry-run` instead of an
  invalid command, reads "Leftover worktree from a removed task", and `x` removes
  a clean one after confirmation. Failed checks are reported as failed.
- `hydra gc` explains missing option values; orphan GC no longer treats other
  worktrees under the root, such as integration worktrees, as orphans.
- Spawning shell tests run only inside throwaway repositories, so standalone runs
  no longer leave head worktrees beside the source checkout or in `$TMPDIR`.
- Pass `--trust` in the built-in Cursor headless run and resume recipes so Cursor
  Agent accepts fresh head worktrees instead of refusing with a plain-text prompt.
  The help probe now requires the flag; `--force`/`--yolo` are never passed.
- Keep a bounded, character-safe excerpt (4096 bytes per stream) of provider stderr
  and undecoded stdout in failed headless receipts as optional `diagnostic`;
  completed receipts are unchanged.
- Details no longer shows `Full diff : ...` with a stray colon and no value;
  headless heads are no longer listed as `Agent shell`, `Session unknown`, or offered
  a terminal preview that could only report `preview unavailable`.
- Succeeded spawn and plain exec steps no longer appear in attention as unknown
  `result_binding_unknown` items that also marked the snapshot partial: a step that
  declares no outputs has nothing to review. Declared outputs that do not match
  their receipt remain explicit unknowns.
- Reviews no longer report a step without deliverables as revoked with malformed
  declarations; it is not applicable. Plan checks of a run that has not finished are
  pending instead of failed, and a sealed result waiting for them is in progress.
- Statistics word unmeasured CPU and memory in full instead of truncating
  "not measured", and no longer claim tokens are unmeasured when receipts record them.
- A result review marks the requirements of a check whose step failed as FAIL
  instead of PENDING after the run failed, and says "1 commit, 1 file" rather than
  "1 commits".
- Text-field prompts, decision panels and result reviews wrap between words instead
  of splitting them at the row end ("No e / xecution yet"); a long prompt may use up
  to half the terminal height instead of being cut after five rows. Plain review
  lines, such as a check's summary output, wrap between words with a hanging indent
  at 80 columns instead of splitting a word behind a `>` marker.
- Native PTY drivers no longer leave private tmux servers running: a guardian
  process kills the fixture's server and removes its directory on every exit path,
  including failed checks and signals, and a successful driver checks that no
  server remains. `pty-runs-heads` previously removed its fixture directory, and
  with it the socket, before stopping the server.
- `n` in a result review stops at "CHANGES ON <branch>" instead of skipping from the
  checks to the diff.
- The launch owner of a plan run that fails now records that it finished and its
  exit code; under `set -e` it exited early, so `--workspace-status` and the TUI
  reported the launch as still starting.
- The spawn bootstrap and workspace controls tests wait for the pane state, footer
  and run-list state they check, within deadlines, instead of reading after fixed
  delays; both failed under heavy load.

## [2.7.0] - 2026-09-24

### Added

- Start a conversation inside Hydra with task name, available agent profile and
  optional objective; project registration and agent input stay in the workspace.
- Publish head-associated agent drafts with `workflow plan propose`. Review with
  `B` then `P`, choose a bounded local policy, validate with `V`, and approve an exact
  revision with `E`. Draft replacement invalidates validation; `I` imports files.
- `make test-usability` installs a fresh prefix and runs five bounded journeys at
  two terminal widths, retaining HTML, actions, raw output and independent checks.

### Changed

- Interactive spawn and resume open the task's input inside Hydra when the native
  TUI is available; shell-only installs stay in the terminal with the context
  block. Explicit `--attach`, non-TTY, headless and `HYDRA_NO_SWITCH` behavior is
  preserved.
- Label Details output as a read-only, clipped plain-text excerpt and preserve its
  blank lines; open the attached pane for live terminal styling and input.
- Run independent shell tests with bounded parallelism and private temporary
  files/tmux sockets, preserving per-case logs and serializing shared fixtures.
  Nested shell and Fleet suites share Make's jobserver to avoid oversubscription.

### Fixed

- Let simultaneous agent outcome declarations wait through brief project-state
  lock contention, retaining a bounded wait and explicit retry overrides.
- Refuse untracked worktree files during UI removal; expose the same opt-in CLI
  behavior with `kill --protect-untracked`.
- Keep plan/monitor focus in Hydra and preserve the tmux server when opening an
  attached client from a nested control centre.
- Render DEC special graphics in attached terminal output instead of repeated
  letters, including split sequences, shifts and saved character sets.
- Preserve real untracked configuration during init's generated-stub migration.
- Bound captured TUI actions across pipe EOF, continuous output and termination;
  report interrupted actions as unknown instead of success.
- Report failed broadcast sends and skipped current-head removal accurately.
- Resolve moved worktrees and project identity consistently from subdirectories;
  explicit worktree repair normalizes legacy relative move records.
- Exclude retired heads from bulk execution and label idle headless workspaces
  accurately in the human-readable session list.
- Keep the exec deadline active through output completion. Inherited streams that
  cannot be drained return timeout and retain unknown admission rather than
  claiming confirmed descendant termination.
- Refresh benchmark readiness screens and semantic predicates for the control
  centre, including actual search cancellation rather than an already-visible tab.
- Complete `workflow plan propose`/`proposal` and their flags in bash, zsh and
  fish.

## [2.6.0] - 2026-09-14

### Added

- A bare `hydra` inside a repository opens the control centre; elsewhere it
  prints a short usage. `hydra <command> --help` works for every command.
- `hydra spawn --attach` attaches to the new session directly, and
  `hydra spawn --resume` resumes a stopped head of the same branch.
- `hydra init --write-shared-config` writes the optional shared repository
  configuration explicitly; `hydra list --verbose` restores the detailed fields.

### Changed

- Redraw the native TUI through one frame canvas and presenter so every view
  shares the same title, tab bar, panel and footer, and only changed cells are
  repainted; idle refreshes and view switches no longer clear the screen.
- Use one interaction model across views: `Tab`/`Shift-Tab` move between tabs
  or workspace panes, arrows select, `Enter` opens and `Esc` steps back one
  level; `n` starts a task and `1`-`9` jump to tabs.
- Restrain the palette to cyan chrome, amber attention, green running and a
  muted tone for hints; the focused workspace pane is shown by its border.
- Describe sessions, details, coordination, overview and recovery findings in
  plain language, with raw identifiers and finding kinds kept under technical
  details; empty states explain what a head or workflow is and offer the next
  action.
- Confirm head removal inside the UI, run `hydra kill` with captured output,
  report the result in place and show the full output only when a head was
  kept; recovery checks run the same way. Statistics and Workspace keep the
  shared tab bar.
- `hydra init` no longer writes `.hydra/config.yml`, `.hydra/local.yml` or
  `.git/info/exclude`; registration is host-local and a clean repository stays
  clean. Generated leftovers from earlier releases are migrated once and real
  or tracked configuration is never removed. Init prints a two-line `Ready:`
  summary; `init --json` is unchanged.
- Interactive `hydra spawn` stays in the current terminal and prints where the
  head lives with `hydra tui` / `hydra switch` as next actions. `spawn` and
  `spawn --dry-run` refuse an existing durable head with the same message.
  `HYDRA_NO_SWITCH`, `--headless`, non-interactive behavior, `--json` and exit
  codes are unchanged.
- Spawn and resume deliver the head environment through the tmux session
  environment and a per-instance launcher: bootstrap exports and the agent
  launch are no longer typed into the shell or its history, the pane opens
  with a short `Hydra head ... / agent ... / repo ...` banner, and the agent runs
  by the absolute executable path that `hydra agent list` and `hydra provenance`
  report (tmux 3.2+ uses `new-session -e`; 3.0 and 3.1 fall back to
  `set-environment`). While an agent runs in the head pane, Ctrl-Z is ignored;
  a failed session creation leaves a retired head record.
- `hydra kill` says the branch is kept, and `hydra list` prints an aligned
  BRANCH / AGENT / SESSION / REPORTED / AGE table (`--json` is unchanged).

### Fixed

- `hydra doctor` detects installed agents correctly and names the no-agent path.
- `hydra status` reports the tmux version even when no heads exist.

## [2.5.0] - 2026-09-12

### Added

- Native attention views for bound workflow approvals, task results and Fleet
  observations, with explicit freshness and coverage information.
- Exact workflow and Fleet review routes, with native evidence navigation and
  identity checks that keep review separate from approval and execution.
- Remote head attachment in the native workspace, using the existing Fleet
  transport and preserving terminal input during background observations.
- Bounded interaction benchmark tools and semantic terminal observers. These
  tools do not establish the outstanding performance budgets or live-host gates.

### Fixed

- Keep startup responsive during snapshot loading and resolve head directories
  once per snapshot.
- Initialize the workspace before attaching from a fresh Fleet view.
- Cancel read-only captures across nested process groups and wait for actual
  output closure, including TERM-resistant helpers and orphaned stdout.
- Validate attention snapshots, preserve attachment client state, and handle
  Linux path bounds and portability correctly.
- Include the correct README in standalone termviz source exports.

### Changed

- Run a fixed fast PR lane with attachment and capture-cleanup regressions;
  retain the full release gate for release qualification.
- Consolidate documentation and retain explicit provider, remote-host,
  performance and visual-polish follow-ups in the roadmap.

## [2.4.0] - 2026-09-11

### Added

- Add terminal-independent headless workspaces, structured outcome obligations
  and handoff contracts, subject-bound evidence and independent validator controls.
- Inspect and compare compiled plans, use finite patterns and maps, reuse sealed
  artifacts with fresh affected checks, and admit staged plans separately.
- Observe task freshness, resume event/log collection and recover the original
  attempt; use exact-target controls, saved-event views and protected evidence expiry.
- Discover selected hosts, review explicit enrollment intent and apply bounded
  source-snapshot batches. Current qualification limits are recorded in the release notes.

- Native statistics now include queue delay, total run duration, recorded independent
  verification time and owner recovery counts, with coverage, percentiles, trends
  and contributing evidence. Minimal lifecycle scalars preserve unknown historical
  values; press `M` in statistics to cycle metrics.

- Optional two-agent splits in A/B/C with distinct existing tmux clients,
  independent scrollback, input focus and preserved drafts across layout changes.

- Local project/head/run navigation from recorded branch references, with
  preserved expansion, unmatched runs at project level and direct evidence access.

- Native draft/policy loading, asynchronous validation and complete compiled plan
  previews with revision invalidation, reversible A/B/C layouts, and text dialogs
  that preserve attached terminal I/O. Exact-digest approval launches through the
  existing workflow engine with durable run receipts, duplicate launch refusal and
  execution that survives UI closure.

- C monitoring now follows selected-run step output, input requests and freshly
  verified artifact evidence. Native approve/reject/resume/cancel controls retain
  the existing engine's binding checks and explicit decision/resume boundary;
  owners and attached shell drafts survive UI closure.

- Focus zoom for native workspace panes and compact single-pane rendering at
  narrow sizes, preserving terminal drafts, saved splits and statistics navigation.

- Local standalone termviz source export with a portable static-library build,
  optional POSIX examples, independent component/PTY tests and documented
  ownership, compatibility and license boundaries. No repository or publication
  is created by the exporter.

- Deterministic local objective planning with validation, bound compilation,
  comprehensive preview, exact-digest execution approval and artifact-bound final
  verification. The native workspace branch reuses the existing planning engine;
  see the workflow planning guide.

- Native workspace attachment clients for up to four existing local tmux heads,
  with identity checks, direct terminal input, explicit focus routing, preserved
  drafts, client-only detach and reconnect. Periodic observations now run without
  blocking terminal I/O.

- Dedicated native statistics view (`D`) with workflow/time/search filters,
  recorded outcomes, retries, latest-attempt timing, run creation trends and
  run/step/graph drill-down. Fleet mode exposes host response coverage and known
  head counts. Missing measurements and failed refreshes remain explicit.
  Qualification limits are recorded in the release notes.
- Workspace selected-work summaries and an `a` shortcut to the existing head
  session, preserving workspace context on return.

- Dependency-free termviz workspace with incremental rendering, nested draggable
  panes, independent scrolling, focus routing, navigation trees, and bounded
  UTF-8 wide/combining text. The native Hydra UI opens this workspace by default.
- Standalone workspace demo with one real shell through a separate POSIX PTY
  adapter, bounded screen/parser and scrollback, alternate-screen support, resize
  propagation and explicit child cleanup. Hydra heads retain tmux ownership.
  See the [supported terminal subset](src/termviz/TERMINAL.md).

- Antigravity (`agy`) and Cursor Agent headless profiles with bounded event
  translation, explicit recorded-session resume, and native fleet sign-in.
- Interactive Antigravity and OpenCode profiles; Cursor now starts `cursor-agent`.
  Agent discovery, completions, and documentation distinguish interactive launch,
  headless capabilities, and completed live qualifications.

- Named workflow file and structured inputs, sealed output manifests, and exact
  artifact references that block dependents on missing or changed output.
- Durable workflow approval waits with bound evidence, explicit decisions and
  resume, stale-decision rejection, and remote task suspension and recovery.
- Failure-class retry policies and durable backoff deadlines, preserving completed
  attempts and reporting uncertain non-idempotent work for recovery.
- Versioned declarative headless agent profiles, bounded event translation,
  capability evidence, exact recorded-session resume, safe-point prompt delivery,
  supervised cancellation, and opt-in bounded provider payload retention.

- Fleet host authentication through native provider sign-in or preview-bound
  copying of private credentials, with selected-provider merges for Pi/OpenCode.

### Fixed

- Avoid an empty-record `qsort` sanitizer diagnostic, preserve split UTF-8 and
  escape decoding across PTY resize, and harden event-rotation recovery and task
  cancellation races.

- Standalone export qualification uses its own build directory when Hydra is
  invoked with a custom build path.
- Closing a standalone PTY on Linux also stops ordinary background jobs in its
  owned session, while leaving external tmux sessions outside that boundary.
- Workspace execution approval now reports an already submitted revision before
  opening another dialog. Finished launch receipts stop polling; unavailable
  owner observations retain known run evidence. Run switching clears stale action
  notices, and narrow evidence headers retain the complete waiting state.

### Changed

- Remove Python from the active build, tests, planning examples, standalone export
  and CI. Native producers, independent checkers, fixtures and PTY observers retain
  the covered behavior; native builds and tests have no Python dependency.
- Run fleet CI in bounded parallel shards to reduce per-runner process contention.

- Fleet task cancellation allows 30 seconds per transport phase and accepts a
  bounded `--timeout` override so suspended approval result sealing can finish.
- Interactive Codex restore retains worktree-scoped `codex resume --last`.
  Headless resume requires the exact recorded provider session and matching head,
  instance, worktree and profile; see the public contracts guide.

Workflow-data acceptance is complete. Claude Code remote qualification is deferred
until native host sign-in is available and remains on the outstanding roadmap.
The local and remote provider matrix remains a qualification concern tracked by
the roadmap; dated evidence is intentionally not stored in the repository.
## [2.3.0] - 2026-09-08

### Added

- Run finite workflows across explicitly selected hosts with durable coordinator
  ownership, stable task receipts, and verified file and collected Git handoffs.
- Compile distributed schema-2 plans with artifact-bound validation joins and
  version-2 reports tied to accepted check definitions. Required checks gate
  composition, and the combined candidate requires its own validation.
- Repair rejected candidates within an accepted whole-graph budget and replay
  scheduling decisions from recorded observations. Unknown remote execution is
  reconciled under its original identity rather than retried or reassigned.
- Share shell-authoritative FIFO admission across local exec, gates, head startup
  and resume, queued spawns, and remote tasks and workflows. Receiver policy
  controls host/project concurrency, disk floors, required labels, and queue
  bounds. Isolated remote task clones count against their original mapped project.
- Retain reservations after uncertain execution or owner loss; confirmed teardown
  and managed-command cancellation release only the corresponding claims. Initial
  remote admission uses the original acceptance deadline and precedes workspace
  creation.
- Inspect capacity, queue reasons and age, reservation ownership, and observation
  timestamps with `hydra admission` and read-only `hydra fleet admission HOST`.
  Bounded capacity summaries are included in initialized-host fleet snapshots;
  cached observations never grant execution authority.

### Fixed

- Count uncertain remote work against workflow parallelism and resume result
  collection after transport loss using the original task identity. Corrupt
  results still require recovery.
- Reject incomplete admission policies instead of treating omitted limits as
  unlimited capacity.
- Reject plans containing a check with no assigned requirement before execution;
  such checks cannot produce a valid report. Multiple requirements per check
  remain supported in both local and distributed plans.

## [2.2.1] - 2026-09-08

### Security

- Fix repository trust hashing that omitted nested `local.yml` files and symbolic
  links, allowing unapproved workflow changes to retain a previous approval.
  Only root `.hydra/local.yml` remains exempt. Linked configuration, special files,
  and newline-bearing paths now fail closed; replace links with regular files,
  review `.hydra`, and rerun `hydra init --trust` as needed.

- Reject a linked `.hydra` root before initialization writes configuration.
- Keep oversized or interrupted terminal paste/CSI input inert until its
  terminator, and enable bracketed paste while the native TUI is active.

### Changed

- Native modules and command handlers have clearer ownership, shared dependency
  loading, and regression-gated C complexity ceilings.
- Native TUI palette actions now declare commands and selection requirements in
  one table, preserving search order, prompts, and literal argument handling.

## [2.2.0] - 2026-09-07

### Added

- Bounded JSON objective plans with public schema discovery, structured validation,
  requirement coverage, deterministic compilation and readable previews.
- Exact-digest accepted local plan execution bound to source, inputs, context,
  policy and adapter definitions through the existing workflow runtime. Final
  results require passing verification reports bound to sealed deliverable bytes.
- Agent-facing planner recipe and live-qualified feature/research examples, with
  independent executable checks and assessment of the completed outputs.
  Distributed DAG execution, automatic placement and dynamic expansion remain
  outside this implementation.

- Antigravity (`agy`) and Cursor Agent headless profiles with bounded event
  translation, explicit recorded-session resume, and native fleet sign-in.
- Interactive Antigravity and OpenCode profiles; Cursor now starts `cursor-agent`.
  Agent discovery, completions, and documentation distinguish interactive launch,
  headless capabilities, and completed live qualifications.

- Named workflow file and structured inputs, sealed output manifests, and exact
  artifact references that block dependents on missing or changed output.
- Durable workflow approval waits with bound evidence, explicit decisions and
  resume, stale-decision rejection, and remote task suspension and recovery.
- Failure-class retry policies and durable backoff deadlines, preserving completed
  attempts and reporting uncertain non-idempotent work for recovery.
- Versioned declarative headless agent profiles, bounded event translation,
  capability evidence, exact recorded-session resume, safe-point prompt delivery,
  supervised cancellation, and opt-in bounded provider payload retention.

- Fleet host authentication through native provider sign-in or preview-bound
  copying of private credentials, with selected-provider merges for Pi/OpenCode.

### Changed

- Contributor quality-hook pilot includes local shell checks and native C analysis.
- Fleet task cancellation allows 30 seconds per transport phase and accepts a
  bounded `--timeout` override so suspended approval result sealing can finish.

### Fixed

- Workflow cancellation refreshes residual worker evidence before publishing terminal
  state, avoiding stale residuals and false cancellation failures.
- Agent cancellation reaches the native supervisor before its children so receipts
  preserve the observed cancellation; deadline signals remain timeouts.
- Git fingerprints reject failed or truncated probes. Agent result decoding rejects
  malformed terminal records and embedded NUL data.
- Shell lint remains compatible with ShellCheck 0.9.
- Restore the Hydra logo in the README.

### Compatibility

- Interactive Codex heads preserve cwd-scoped `codex resume --last`, including
  heads without a recorded provider session ID. Headless `hydra exec --resume-run`
  uses only the exact session bound to the selected successful run receipt.
- State v2 and existing core, TUI, fleet, event, and JSON protocol versions remain
  unchanged. Upgrade the shell CLI and native helpers together.

### Qualification

Workflow-data and local planning acceptance are complete. Cursor local/remote,
Antigravity remote, and Claude Code remote live qualification remain outstanding;
Claude remote sign-in is explicitly deferred. These are qualification limits,
not claims that the implemented profiles have passed on those hosts.
The local and remote provider matrix remains a qualification concern tracked by
the roadmap; dated evidence is intentionally not stored in the repository.

## [2.1.0] - 2026-09-05

### Added

- Local remote-task package preparation and inspection, binding an exact Git
  commit/bundle, selected binary inputs, destination, work, outputs, and limits.
  Preview includes transfer size and checksums; unsafe paths, symlinked inputs,
  submodules, and LFS pointers fail preflight.
- Durable receiving-host task acceptance with pending launch intent, immutable
  receipts, project/dependency preflight, and submission-key deduplication across
  concurrent clients and lost acknowledgments. Task status preserves transport
  failures and corrupt-state uncertainty.
- Explicit digest-authorized detached task execution through the existing shell
  exec/workflow engine, preserving real run/provenance evidence and selected inputs.
  Durable launch claims prevent replay after owner loss; queue, startup, and
  execution deadlines remain distinct.
- Durable remote-task cancellation with requested/delivered/confirmed/unknown
  outcomes and a separate grace deadline. Bounded paginated logs expose real owner
  and exec/workflow output, preserve exact bytes, and retain work after cancellation.
- Immutable receiver-completion task result snapshots with checksummed declared
  artifacts, real commit/attempt/gate evidence, and independent client verification.
  Downloads preserve binary bytes and refuse unsafe paths or mismatched digests;
  collection installs isolated refs/artifacts without changing dirty checkout work.
  Successful committed results feed the existing local integration, gate, approval,
  and promotion flow, with stale-ref and symbolic-ref protection.
- Optional C fleet coordinator with OpenSSH host aliases, pinned bootstrap,
  capability negotiation, bounded parallel list/doctor observations, and explicit
  reconcile/watch after connection loss. Partial results retain reachable hosts;
  reconnect does not replay mutations.
- Instance-checked remote interrupts, spawn, workflow operations, and interactive
  attach through the public shell CLI. Configuration and terminal workflow-history
  bundles transfer only explicitly selected records; imported configuration remains
  untrusted and imported history stays outside live runtime state.
- Native fleet view with host-qualified heads, recorded desired state, recovery
  findings, attach, and confirmed interrupt actions. Desired state does not imply
  observed activity or task completion.
- Prebuilt fleet-helper installation with `HYDRA_INSTALL_FLEET=auto|required|never`,
  native fleet CI coverage, and real-host acceptance documentation. JSON-C is linked
  statically into the optional helper; core shell operation has no added dependency.
- Native terminal, dark, and light palettes with live `t` switching and
  `HYDRA_TUI_THEME` startup selection. Direct `hydra-tui` invocation also accepts
  `--theme`; explicit dark/light palettes use fixed 256-color entries, while
  `NO_COLOR` and `--no-color` remain authoritative.
- Native mouse navigation: click visible head/recovery rows and wide-screen view
  tabs, or move selection with the wheel. Filtered and scrolled lists retain correct
  row targets; keyboard controls remain complete and clicks never mutate heads.

### Changed

- Simplified everyday CLI examples around profiles, supervised `exec`, inbox
  steering, and verification gates. Terminal broadcast and inactivity tools remain
  available as expert utilities; inactivity is no longer described as completion.
- Aligned contributor guidance with the C99 helpers, state-v2 contracts, focused
  native checks, and combined installation/onboarding acceptance.
- Simplified native mission control with branch-first lists, focused details,
  on-demand diagnostics, bordered panels, fixed table columns, a title bar,
  full-row selection highlighting, a selected-head summary, and a fixed action footer.
  Head and recovery lists follow selection in short terminals; Escape returns to
  heads and clears search.
- Refreshed the real-agent and fleet demo with theme switching, neutral host labels,
  and a private SSH recording alias. Simplified the README and moved detailed
  command recipes into `docs/USAGE.md`.
- Documented rolling delivery, release-time SemVer, draft-first publication, and
  public deprecation windows. Versions remain assigned at release time.

### Fixed

- Render native TUI action feedback before idle model refreshes can clear it,
  and retain paired theme markers in terminal interaction checks.

- Clarified the task-test cleanup guard for CI ShellCheck compatibility and added
  fleet installation acceptance for modes, helper identity, rejection safety, and
  uninstall.
- New Hydra homes are private even with a group-writable login umask; remote task
  storage still refuses existing shared directories without changing permissions.
- Result-head ref formatting checks truncation explicitly, including strict GCC
  builds on Linux.
- Mouse reporting is disabled for prompts, delegated commands, normal/signal exit,
  and basic-TUI fallback after a native crash. Malformed, overlong, legacy, release,
  drag, and modified mouse reports cannot select rows; resize invalidates old targets.
- Explicit dark/light selection colors remain readable when a terminal remaps its
  base ANSI palette, including pastel palettes and bold-black rendering.

### Security

- Fleet enforces strict SSH host-key checks, negotiated capabilities, bounded
  transport, and instance-bound interrupts. Remote arguments travel as JSON argv
  rather than shell-interpolated strings; bootstrap validates hashes and allowed
  paths before publishing an immutable installation. Host-local trust, live state,
  and locks are not copied between hosts.

### Removed

- Dated per-release checklists and the superseded regenerate demo. Release guidance
  now points to the roadmap's release definition of done.

## [2.0.0] - 2026-09-04

### Added

- Native TUI keyboard help, a dashboard palette action, and structured spawn prompts
  for branch, profile, template, and layout, all delegated to the shell CLI
- Native TUI branch-stable multi-selection, select-all, and bulk group assignment
  through explicit shell CLI arguments
- Native TUI bulk kill through the public confirming shell command, with a bounded
  tmux lookup that excludes the current session

### Changed

- `hydra tui` now launches native mission control by default when available and falls
  back visibly to `hydra tui --basic`
- Source installation auto-builds the native TUI when a C99 toolchain is available;
  `HYDRA_INSTALL_TUI=never` preserves a compiler-free shell-only install
- Hydra, native core, and native TUI version handshakes now report 2.0.0; protocol
  versions remain unchanged
- State-v2 per-head scalar records are now the only runtime authority for list,
  status, group, dependency, messaging, limits, maintenance, dashboard, completion,
  basic TUI, and native TUI readers
- The stable 2.0 contracts now define JSON/error negotiation, lifecycle and workflow
  evidence, native/basic parity, supported platforms, upgrades, deprecation windows,
  and the consolidated local trust model

### Removed

- Basic TUI tag mutation and filtering, including its separate non-authoritative tag
  store
- The basic TUI's one-key kill-all shortcut; select-all plus confirmed bulk kill and
  the public `hydra kill --all` command remain available
- The redundant preview-follow toggle; preview content continues to update on the
  normal bounded refresh cycle
- The redundant `hydra tui --native` mode now that native mission control is the
  default
- Runtime dual-writing and reading of the seven-field project `compat-map`, the
  global map fallback, and the in-process state-map cache

### Migration

- `hydra state migrate --dry-run` verifies state v2 and every retained 1.9
  compatibility projection without mutation
- `hydra state migrate` backs up the full state tree, removes only verified 1.9
  projections and the inactive global map, then verifies state again
- `hydra state rollback` fails closed around active state/event writers and restores
  1.9 projections only for an intentional downgrade

## [1.9.0] - 2026-09-02

### Added

- Strict static workflow schema v1 with trusted lookup, validation, dry-run, durable
  run manifests, bounded fan-out/join execution, cancellation, and crash recovery
- Explicit idempotency and retry policy, per-run parallelism, stable scheduling,
  resource bounds, disk safeguards, correlated events, and authoritative attempts
- Isolated verified integration worktrees with candidate/base bindings, conflict
  preview, verification reports, explicit approval, local promotion, and cleanup
- Guarded local merge trains with per-candidate gates, exact failure reports,
  cancellation/resume, and all-or-nothing target promotion
- Bash, Zsh, and Fish completion plus an offline local workflow example and
  workflow-to-integration acceptance coverage

### Changed

- Hydra, native core, and native TUI release handshakes now report 1.9.0; protocol
  versions remain unchanged
- Completed candidate groups and workflow runs can feed the same verified integration
  path; no integration or workflow operation pushes a branch

### Security

- Repository workflow execution is bound to the existing `.hydra` trust hash
- Shell-string workflow commands require explicit `allow_shell: true`; argv remains
  the default
- Promotion revalidates the immutable manifest, candidates, verified result,
  approval, clean worktree, and target ref under a project lock

## [1.8.0] - 2026-08-30

### Added

- Optional C99 `hydra-tui` mission control with list, detail, coordination, recovery,
  search, sanitized pane preview, resize handling, and explicit source/confidence
  rendering
- Distinct declared, observed, liveness, stale, and unavailable states plus event,
  signal, message, gate, claim, scope, queue, resource, diff, and approval summaries
- Searchable fixed-action palette whose spawn, switch, kill, and regenerate actions
  delegate to the shell CLI with argv-safe process execution
- Recovery board for malformed state, stale locks, dead sessions, orphan worktrees,
  interrupted transitions, and teardown failures
- `hydra tui --native`, `--basic`, capability diagnostics, and a deterministic
  headless fixture renderer with explicit frame and terminal-size bounds
- Checksummed platform-qualified native TUI packaging, offline/source installation,
  sanitizer coverage, and Linux/macOS hosted build/test configuration
- Native/basic behavior, fallback, keymap, accessibility, terminal safety, and
  recovery documentation

### Changed

- The basic shell TUI remains the default for 1.8.0; native dispatch is opt-in
- Native observation uses measured bounded polling because the control-mode prototype
  did not yet qualify reconnect and flow-control reliability
- Hydra/core/TUI release handshakes now report 1.8.0 while protocol v1 remains stable

### Security

- Pane and fixture bytes are treated as untrusted and cannot emit terminal controls
  or feed the action parser
- Bracketed paste, unknown escape sequences, terminal dimensions, record counts, and
  preview capture are bounded
- Native code performs no state mutation or notification delivery

## [1.7.0] - 2026-08-30

### Added

- Expiring path claims, injected read/write scopes, four-category collision analysis,
  locked per-head resource allocation, and evidence-bearing verification gates with
  separate human approval
- Explicit typed context packs and guarded `sync`/`land` integration with merge
  simulation, pre-operation archives, dry runs, exact gate binding, teardown, and
  clean recovery from conflicts
- Per-head `du`, policy-driven `gc`, and worktree doctor lock, unlock, move, repair,
  and prune operations that preserve dirty/untracked work by default
- Optional read-only C99 `hydra-core` protocol v1 for capabilities, state/event
  validation, canonical JSON strings, and snapshot aggregation
- Strict native build, unit, parity, sanitizer, benchmark, packaging, and macOS/Linux
  CI lanes, including absent, skewed, crashing, timing-out, malformed, and
  non-executable helper fixtures
- Offline/source native installation with SHA-256, platform, dependency, exact
  version/protocol verification, atomic replacement, and rollback preservation
- Reproducible tmux control-mode prototype and published parallel-safety, native
  architecture/distribution, and versioning guidance

### Changed

- Shell remains the only mutation authority; native snapshot dispatch is explicit
  with `hydra snapshot --native` and deterministically falls back to canonical shell
- Completions and CLI help cover all 1.7 coordination, integration, disk, worktree,
  and snapshot commands

### Security

- Context packs include only selected typed inputs, hash file manifests instead of
  copying file contents, and reject likely secret-bearing paths
- Gate approval is invalidated by any commit or worktree-status change
- Resource, claim, archive, and teardown records remain project-scoped and locked

## [1.6.0] - 2026-08-29

### Added

- Project-, head-, and instance-scoped state v2 with reversible migration, backups,
  verification, opaque IDs, cross-project isolation, and versioned JSONL events
- Independent declared outcome, observed status, and liveness channels; explicit
  completion policies; durable waits; stale-instance rejection; resume history
- Agent profiles, capability reporting, trusted project initialization, task-aware
  spawn/dry-run/no-agent paths, and safe task-file injection
- Provider-neutral adapter ingest with bounded canonical JSON v1 validation and a
  dated capability matrix that makes absent adapters explicit
- Typed inbox/safe-point messages and receipts, rate-limited local lifecycle
  notifications, bounded transcripts, and trusted teardown hooks
- `hydra exec` with bounded parallelism, timeouts, private captured results, argv-safe
  execution, and separately authorized trusted shell-string mode
- Recorded-base `hydra diff`, `hydra review`, `hydra list --git`, and per-head
  `hydra provenance` views
- Versioned JSON success/error envelopes across automation-relevant `--json` commands
- State, lifecycle, adapter, automation, security, operations, provenance, and release
  evidence documentation

### Changed

- Dependencies require named durable evidence instead of treating a missing tmux
  session as success
- Repository configuration and hooks execute only while their exact content hash is
  trusted; a change invalidates trust
- Regenerate and resume create a new instance and preserve prior instance history
- State and message mutations use evidence-bearing shared locks and atomic replacement

### Fixed

- Timeout watchdogs now terminate the command process tree without retaining output
  pipes for the full timeout
- Shell integration fixtures isolate `HYDRA_HOME`, tmux state, branches, and worktrees
  and clean only resources they own
- State cache keys, sender identity, worktree paths with spaces, optional PR input,
  and tmux `:0.0` pane targeting are handled literally and reliably

## [1.5.2] - 2026-08-26

### Added
- Non-root `PREFIX` install: `$PREFIX/bin/hydra` and `$PREFIX/lib/hydra` (`install.sh` and `make install`)
- Matching `uninstall.sh` / `make uninstall` for the same prefix; optional `DESTDIR` staging
- Install verification runs `hydra version` and prints exact binary and library paths
- `hydra doctor` reports install layout, git/tmux versions, writable `HYDRA_HOME`, repo/worktree readiness, detected agents, and a `Next:` recovery for every failure
- Fresh-prefix `make test-install` and throwaway-repo `make smoke-onboarding` tests
- README five-minute Quick Start (run-from-source or prefix install, `HYDRA_SKIP_AI=1`, completions)

### Changed
- Library discovery: `HYDRA_ROOT`, source `../lib`, PREFIX `../lib/hydra`, then legacy `/usr/local/lib/hydra`
- First-run errors name the failed precondition and the next command or doc action
- Spawn fails if the selected agent is not on `PATH` unless `HYDRA_SKIP_AI=1`

### Fixed
- Installer and Make no longer require root or hard-code `/usr/local` as the only layout

## [1.5.1] - 2026-08-25

### Added
- Public contract snapshot in `docs/CONTRACTS.md` (map fields, JSON, locks, TUI rows, send-keys targets)
- Supported-platform statement (Linux and macOS, POSIX `sh`, `tmux >= 3.0`)
- `make bench` / `scripts/bench.sh` for list, status, doctor, and TUI refresh timings at 5 and 20 heads
- `tests/bin/tmux` stub for deterministic send-keys and pane-target tests
- Broadcast `--pane` and `--force` for explicit pane targeting

### Changed
- State map writers share the `state_map` mkdir lock and fail closed if it cannot be acquired
- Replacement files are created next to their destination before `mv`
- Queue filenames sort by priority (high first) then request time, with a monotonic seq for FIFO
- `json_escape` emits `\n` / `\r` / `\b` / `\f` and `\u00XX` for remaining C0 controls, and passes UTF-8 bytes through unchanged
- Startup and agent launch always send keys to `session:0.0`
- TUI list readers consume the eight-field tab row contract
- TUI activity prefers `window_activity` from a batched pane snapshot; capture-pane hashing is fallback
- `hydra list` / `status` use a tmux session snapshot instead of per-head `has-session` where loaded
- Shell completion covers every command dispatched by `bin/hydra`

### Fixed
- `hydra status` no longer treats deps/PR as part of the duration timestamp (`Illegal number`)
- Kill preflights dirty/untracked worktrees before tearing down tmux or mappings
- `hydra spawn` rolls back the session and worktree if the state map cannot be written
- `hydra kill` acquires the state-map lock before destroying tmux, and does not delete the worktree if mapping removal cannot be committed
- Send-keys and spawn live-probe tmux instead of a stale TUI/list snapshot
- `hydra broadcast` only auto-selects recognized shell panes; non-shell panes require `--pane` or `--force`
- `hydra broadcast` skips a live agent on `:0.0` (even when the map stores `-`) and may use `:0.0` again after that process exits
- Session-qualified `broadcast --pane session:target` applies only to that session
- `make bench` runs spawn/kill from a throwaway repo and does not sweep unrelated `bench-*` tmux sessions
- Message inboxes are removed from kill and dead-mapping cleanup
- Doctor/cleanup stale-lock detection matches empty `*.lock` directories
- `hydra regenerate` preserves group, deps, PR, and timestamp
- Malformed `.gitignore` entry; runtime `.hydra/` is no longer tracked

## [1.5.0] - 2026-08-24

### Added
- **TUI redesign**: Two-panel detail sidebar on wide terminals, context footer, spawn wizard
- **TUI key aliases**: `Enter` switches (same as `s`), `A` select-all, `D` dashboard, `f` preview follow
- **TUI config**: `HYDRA_TUI_REFRESH_MS`, `HYDRA_TUI_ACTIVITY_INTERVAL`, wired `HYDRA_TUI_PREVIEW_LINES`
- **Refactor**: Split god files into modules (`lib/cmd_*.sh`, `lib/tui_*.sh`, `lib/state_cache.sh`, `lib/maintenance.sh`)
- **Worktree helpers**: `list_hydra_worktrees`, `branch_from_hydra_worktree_path` in `lib/paths.sh`

### Changed
- **TUI**: Expanded search filters session name, group, and AI tool
- **TUI**: Activity detection uses cached pane hashes to reduce tmux load
- **TUI**: Terminal resize handling; honors `HYDRA_NONINTERACTIVE` for kill confirmations
- **Architecture**: `bin/hydra` slimmed to dispatcher (~470 lines); commands in `lib/cmd_*.sh`

### Fixed
- **Doctor/cleanup**: Orphan worktree detection uses `hydra-*` prefix (not repo basename)
- **Regenerate**: Slash-containing branch names (e.g. `feature/test-1`) discovered correctly
- **Spawn**: Rollback session/worktree/mapping when AI tool validation fails
- **Queue**: Mixed `--agents` spawn queue entries use correct branch names and AI tools
- **Queue**: Failed queue processing retains entry for retry
- **Limits**: Active session count excludes dead mappings
- **Limits**: Queue JSON output uses `json_escape`
- **Messages**: Lock retry instead of unsafe fallback write on contention
- **Switch**: fzf uses tab-separated fields; empty selection handled safely
- **Dashboard**: Configurable pane join retries (`HYDRA_DASHBOARD_JOIN_RETRIES`)
- **TUI**: Bulk group assignment calls `set_group`

## [1.4.2] - 2025-12-30

### Added
- **Doctor**: Auto-fix mode with `hydra doctor --fix`
  - Automatically runs `regenerate` for dead sessions
  - Automatically runs `cleanup` for stale locks and dead mappings
  - Orphaned worktrees require manual confirmation for safety
- **Tests**: Added comprehensive test coverage for template.sh (41 tests)
  - Covers all 11 template functions: init, list, get, exists, show, validate, create, delete, get_field, expand_vars, apply
- **Tests**: Added comprehensive test coverage for hooks.sh (16 tests)
  - Covers locate_config_dir, run_hook, apply_custom_layout_or_default, run_startup_commands

### Changed
- **Code Quality**: Refactored nested function in deps.sh to module scope
  - `_check_circular_recursive()` moved to `_check_circular_helper()` at module level
  - Uses module-level `_DEPS_VISITED` variable instead of closure semantics
  - Improves POSIX shell clarity and maintainability

## [1.4.1] - 2025-12-29

### Added
- **TUI**: Spawn with inline options support
  - Enter `my-branch --ai codex --template dev` when spawning
  - Supports `--ai`, `--template`/`-t`, `--layout`/`-l` flags
  - Shows parsed options before spawning

### Fixed
- **TUI**: Fixed incorrect "(current)" session detection when running outside tmux
  - `tmux display-message` could return stale session names from server state
  - Now checks `$TMUX` env var to confirm actually inside tmux
- **TUI**: Fixed spawn from TUI not attaching when outside tmux
  - After spawning a session via TUI, now automatically attaches to it
- **TUI**: Fixed switch from TUI not working when outside tmux
  - `switch-client` only works inside tmux; now uses `attach-session` when outside
- **Dashboard**: Fixed pane collection failing with non-zero tmux base-index
  - Removed hardcoded `:0` window references that assumed base-index=0

## [1.4.0] - 2025-12-28

### Added

#### Multi-Agent Workflows
- Session Dependencies for staged workflows
  - `hydra spawn feature-tests --after feature-impl` waits for dependencies
  - `hydra list --deps` shows dependency tree visualization
  - Circular dependency detection prevents infinite waits
  - Configurable timeout and polling intervals
- Resource Limits to prevent system overload
  - `HYDRA_MAX_SESSIONS` environment variable sets global session limit
  - Priority queue for pending spawns when limit is reached
  - `hydra queue` command to view/manage pending spawns
  - Queue automatically processed when sessions are killed
- Environment Setup Automation
  - `setup:` section in `.hydra/config.yml` runs commands before session creation
  - Commands execute blocking in worktree directory
  - `HYDRA_SKIP_SETUP=1` bypasses setup; `HYDRA_SETUP_CONTINUE=1` continues on failure
- Cross-Session Messaging for loose agent coordination
  - `hydra send <branch> "<message>"` queues message to session's inbox
  - `hydra recv [--peek] [--json]` reads messages for current session
  - File-based message queue at `~/.hydra/messages/`

#### GitHub Integration
- PR Integration
  - `hydra spawn --pr <#>` creates a head from an existing GitHub PR
  - `hydra spawn --pr-new` creates a draft PR after spawning
  - `hydra pr [<branch>]` creates or shows PR for a session
  - PR numbers stored in state file and displayed in `list`
- PR Status Display
  - `hydra list` shows `[PR #42 OPEN]` with status (open/merged/closed)
  - Cached status with configurable TTL (`HYDRA_PR_CACHE_TTL`, default 5 min)
  - `--no-pr-status` skips lookup; `--refresh-pr-status` forces refresh
  - JSON output includes `pr_status` field

#### Session Management
- Session Templates for reusable configurations
  - `hydra template list|create|show|delete|edit` commands
  - `hydra spawn <branch> --template <name>` applies template on spawn
  - Templates stored in `~/.hydra/templates/`
  - Variable expansion: `${BRANCH}`, `${SESSION}`, `${WORKTREE}`, `${REPO_ROOT}`
  - Merges with session-level `.hydra/config.yml` overrides
- Enhanced Group Workflows
  - `hydra group create <name> <branch> [branch...]` bulk creates groups
  - `hydra group wait <name>` blocks until all sessions in group are killed
  - `hydra group status <name> [--json]` shows group health

#### TUI Enhancements
- Session Preview panel
  - Press `p` to toggle preview panel showing session output
  - Displays last N lines (configurable via `HYDRA_TUI_PREVIEW_LINES`)
  - Auto-hides on small terminals

#### Testing
- New test suites: `test_kill.sh` (12 tests), `test_deps.sh` (15 tests)

### Fixed
- **Critical**: Undefined `require` function broke `--pr`, `--issue`, and `--after` spawn options
- **Bug**: Missing numeric validation in limits.sh could cause silent failures
- **Test**: `test_layout.sh` now properly tests with `HYDRA_DISABLE_HOTKEYS`
- **Test**: `test_json_output.sh` improved JSON structure validation

### Changed
- State file format extended to 7 fields (backward compatible):
  `branch session ai group timestamp deps pr`
- Kill command now loads limits library for queue processing
- Performance: Added tmux session caching to reduce subprocess calls

## [1.3.3] - 2025-12-27

### Added
- TUI Multi-Select for bulk operations
  - `SPACE` - Toggle selection on current session
  - `x` - Bulk kill all selected sessions
  - `G` - Bulk assign group to selected sessions
  - `Esc` - Clear selection (first press) or filters (second press)
  - Visual `[x]` markers for selected items
  - Selection count displayed in header
- New test suites
  - `test_switch.sh` - Input validation tests for cmd_switch
  - `test_json_output.sh` - JSON escaping and output validity tests

### Fixed
- **Security**: Unvalidated input in `cmd_switch` now validates numeric input and range
- **Bug**: `cmd_broadcast` count always showed 0 due to subshell variable loss (now uses temp file)
- **Bug**: `spawn_bulk` off-by-one error caused switch to wrong session (fixed leading space in concatenation)
- **Bug**: `json_escape` didn't handle newlines (now converts to spaces)

### Changed
- Performance: Cache tmux sessions list in `cmd_list` instead of per-entry `tmux has-session`
- Performance: Cache timestamp at command start instead of repeated `date +%s` calls
- Performance: Replace AWK field counting with POSIX shell word splitting in state.sh
- Documentation: Updated README with cleanup, tail, broadcast, wait-idle, group commands
- Documentation: Added missing environment variables to README table
- Documentation: Added `--json` flag to list/status help text

## [1.3.2] - 2025-12-27

### Added
- Session duration tracking
  - Spawn timestamp stored in state file (5th field)
  - `list` and `status` display duration (e.g., "2h 15m")
  - Backward compatible with old state file format
- JSON output mode for scripting/automation
  - `hydra list --json` - machine-readable session list
  - `hydra status --json` - system and session info
  - `hydra list --groups --json` - group summary
- Consistency checks in `hydra doctor`
  - Detects dead sessions (mapping exists, tmux session gone)
  - Detects orphaned worktrees (worktree exists, no mapping)
  - Detects stale locks (older than 60 seconds)
- New `hydra cleanup` command
  - Removes stale locks
  - Cleans dead session mappings
  - Offers to remove orphaned worktrees (interactive)
- State file auto-repair
  - Validates state file on load
  - Backs up and repairs malformed entries automatically

### Fixed
- Fixed `kill --all` not killing tmux sessions due to extra state file fields
- Fixed spacing in list output when AI tool present but no duration

## [1.3.1] - 2025-12-26

### Added
- TUI activity status indicators for sessions

### Changed
- Performance optimizations
  - Lazy library loading reduces startup time
  - In-memory state caching provides O(1) lookups
  - Git worktree list caching with 5-second TTL

## [1.3.0] - 2025-12-23

### Added
- TUI Enhancements
  - Help overlay (`?`): shows all keyboard shortcuts in a centered modal
  - Session tags (`t`): cycle through wip/review/priority tags for selected session
  - Tag filter (`T`): filter sessions by tag
  - Search/filter (`/`): real-time session search by branch name
  - Escape key clears all active filters
  - Progress indicators: visual feedback during spawn/kill/regenerate operations
  - Tags persisted in `~/.hydra/tags` file
- Shell completion dispatcher (`hydra completion <shell>`)
  - New `generate_completion()` function routes to bash/zsh/fish generators
  - Fixes: `hydra completion bash` now works correctly

### Fixed
- Bug #34: Missing `generate_completion` dispatcher caused completion command to fail
- Bug #39: Worktree cleanup now works when invoked outside the main repository
  - Added fallback to `git worktree list --porcelain` for locating worktrees
  - `kill` and `kill --all` now work from any directory

### Changed
- TUI header updated to show new keybindings
- Improved empty state messages in TUI to guide users based on active filters

## [1.2.0] - 2025-08-30

### Added
- Dashboard: configurable multi-pane collection
  - New env `HYDRA_DASHBOARD_PANES_PER_SESSION` controls panes per session:
    - `1` (default): collect first pane only (previous behavior)
    - `N`: collect up to N panes per session
    - `all`: collect all panes from each session (leaves one pane behind)
  - New CLI flag for `dashboard`: `-p, --panes-per-session <N|all>`
  - Pane titles set to branch names for clarity
- Per-head AI persistence in mapping file
  - `spawn` now stores the selected AI tool per head in `~/.hydra/map` (third column)
  - `list` and `status` annotate entries with `[ai: <tool>]`
  - `regenerate` auto-launches the stored AI tool for each restored session
- Concurrency mitigation for session naming
  - Reserve session names using best-effort lock directories under `~/.hydra/locks` during creation
  - Added stale lock cleanup to remove `.lock` dirs older than 24 hours
- Uninstall improvements
  - `uninstall.sh` now detects both default `~/.hydra` and custom `HYDRA_HOME` user data locations
  - New `--purge` flag removes user data non-interactively
 - Safer layout hotkeys
   - `setup_layout_hotkeys` binds `cycle-layout` via absolute hydra path or direct library invocation, reducing PATH injection risk
 - New environment flags for demos/automation
   - `HYDRA_SKIP_AI`: skip AI command launch on spawn
   - `HYDRA_DASHBOARD_NO_ATTACH`: create dashboard without attaching
   - `HYDRA_NO_SWITCH`: create sessions without auto-attaching on spawn

### Changed
- Documentation updated to describe per-head AI persistence and regenerate behavior
- Hardened validation in Git helpers (lib/git.sh): stricter branch and worktree path checks to prevent traversal and injection
 - Layout behavior: new panes inherit the current working directory using tmux `-c`
 - Fallback layouts: splits are anchored to the worktree path (`-c "$wt"`)
 - Dashboard workflow: support non-attaching mode via `HYDRA_DASHBOARD_NO_ATTACH`

### Fixed
- Inconsistent pane directories causing mismatched git branches across panes

### Notes
- Backward compatible with existing two-column map files; missing AI column is handled gracefully
- No changes required for users relying solely on `HYDRA_AI_COMMAND` or `--agents`
- Optional: Set `HYDRA_ALLOW_ADVANCED_REFS=1` to relax conservative charset checks for Git refs while retaining core safety guards

## [1.1.0] - 2025-07-03

### Added
- GitHub Issue Integration (`hydra spawn --issue <#>`)
  - Create heads directly from GitHub issues
  - Automatically generates branch names from issue titles
  - Validates issue numbers and fetches issue details via GitHub CLI
- Bulk spawn capability for multi-agent workflows
  - `hydra spawn <branch> -n <count>` creates multiple numbered sessions
  - `hydra spawn <branch> --agents "claude:2,aider:1"` for mixed AI agents
  - Automatic rollback on failure with confirmation prompts
- Kill all sessions command (`hydra kill --all`)
  - Optional `--force` flag to skip confirmation
  - Safely removes all sessions with proper cleanup
- Support for Google Gemini CLI as an AI tool option
  - Users can now spawn sessions with `--ai gemini`
  - Gemini provides free access with generous limits (60 req/min, 1000 req/day)
  - Added gemini to mixed agents support (e.g., `--agents "claude:2,gemini:1"`)
  - Requires Node.js 18+ and Google account authentication

### Changed
- Enhanced library path resolution for better reliability
  - Support for running hydra from inside hydra-managed sessions
  - Multiple fallback paths with HYDRA_ROOT environment variable
- Updated AI tool validation to include gemini
- Enhanced shell completions for all supported shells (bash, zsh, fish)
- Updated documentation with gemini requirements and examples
- Version bumped to 1.1.0-dev during development cycle

### Fixed
- Library path resolution when running hydra inside sessions
- Non-interactive mode handling in delete_worktree
- Test cleanup to prevent HYDRA_NONINTERACTIVE state leak
- ShellCheck compliance improvements (removed grep|wc -l patterns)

## [0.2.0] - 2025-06-18

### Added
- Multi-AI tool support with `HYDRA_AI_COMMAND` environment variable
  - Support for claude, codex, cursor, copilot, aider, and custom commands
  - Whitelist-based command validation for security
- Security hardening for branch names and paths
  - Protection against command injection
  - Path traversal prevention
  - Option injection protection in git commands
- Install and uninstall scripts with root permission checks
- MIT License file

### Changed
- Updated documentation to reflect multi-AI support
- Improved test robustness for non-terminal environments
- Enhanced error handling for missing command arguments

### Fixed
- Dashboard test failures with branch names containing slashes
- Git branch existence check using incorrect rev-parse syntax
- Test assertion checking for shell-specific error messages
- Race condition awareness documented for session naming

## [0.1.0] - 2025-06-18

### Added
- Initial release of Hydra
- Core POSIX-compliant shell CLI wrapping tmux ≥ 3.0 and git worktree
- Main commands:
  - `spawn` - Create new branch with dedicated tmux session and worktree
  - `list` - Show all active Hydra heads with their status
  - `switch` - Interactive session switching with fzf or numeric selection
  - `kill` - Remove session and worktree for a branch
  - `regenerate` - Recreate missing sessions from saved mappings
  - `status` - Quick status overview
  - `doctor` - System health diagnostics and performance testing
  - `cycle-layout` - Cycle through tmux pane layouts (Ctrl-L hotkey)
- Dashboard command for unified session monitoring
- Three built-in layouts: default, dev, and full
- Session state persistence in `~/.hydra/map`
- Layout persistence and restoration
- Shell completion support for bash, zsh, and fish
- Comprehensive test suite with 107 tests
- Full documentation including README and CLAUDE.md

### Fixed
- Library path resolution for installed executable
- POSIX compliance issues in initial implementation
- Critical unbound variable errors

[0.2.0]: https://github.com/yourusername/hydra/compare/v0.1.0...v0.2.0
[0.1.0]: https://github.com/yourusername/hydra/releases/tag/v0.1.0
[1.2.0]: https://github.com/yourusername/hydra/compare/release/v1.1.0...release/v1.2.0

[Unreleased]: https://github.com/Someblueman/hydra/compare/v5.2.0...HEAD
[5.2.0]: https://github.com/Someblueman/hydra/compare/v5.1.0...v5.2.0
[5.1.0]: https://github.com/Someblueman/hydra/compare/v5.0.1...v5.1.0
[5.0.1]: https://github.com/Someblueman/hydra/compare/v5.0.0...v5.0.1
[5.0.0]: https://github.com/Someblueman/hydra/compare/v4.0.0...v5.0.0
[4.0.0]: https://github.com/Someblueman/hydra/compare/v3.0.0...v4.0.0
[3.0.0]: https://github.com/Someblueman/hydra/compare/v2.9.0...v3.0.0
[2.9.0]: https://github.com/Someblueman/hydra/compare/v2.8.0...v2.9.0
[2.8.0]: https://github.com/Someblueman/hydra/compare/v2.7.0...v2.8.0
[2.7.0]: https://github.com/Someblueman/hydra/compare/v2.6.0...v2.7.0
[2.6.0]: https://github.com/Someblueman/hydra/compare/v2.5.0...v2.6.0
[2.5.0]: https://github.com/Someblueman/hydra/compare/v2.4.0...v2.5.0
[2.4.0]: https://github.com/Someblueman/hydra/compare/v2.3.0...v2.4.0
[2.3.0]: https://github.com/Someblueman/hydra/compare/v2.2.1...v2.3.0
[2.2.1]: https://github.com/Someblueman/hydra/compare/v2.2.0...v2.2.1
[2.2.0]: https://github.com/Someblueman/hydra/compare/v2.1.0...v2.2.0
