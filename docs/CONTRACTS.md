# Hydra public contracts

Hydra 3.0.0 retains state v2, core protocol 1, TUI protocol 2, Fleet protocol 1
and task protocol 1. It adds one control centre for local and remote work
(`hydra tui --location`, internal `--remote-data`, `hydra fleet tui` as a
remote-filtered entry), automatic placement with `fleet-placement` records,
assignment generations and the receiver capability `task-withdraw`, task pools and
schedules, live discovery sources, scoped revocation and `fleet enroll status`,
bounded plan expansion, plan evaluation and decision records, and fleet task
telemetry. Statistics data is schema 5 and its export schema 3, with earlier
versions still read; a headless receipt may carry `diagnostic.observation`, and the
fleet coordinator accepts Hydra 2.x and 3.x receivers. Since 2.9.0, guided remote
setup, `hydra agent locate`, platform-bound packages with pinned static release
helpers and `hydra doctor --fix-permissions` are available and Hydra's own state is
private under any umask; since 2.8.0, plans carry their own prompts and assets, with
the policy write scope `@spawned:*`, proposal send-back, `hydra resume --terminal`,
`hydra kill --dry-run` and attention data version 3; since 2.7.0, head-associated
planning proposals and the opt-in `kill --protect-untracked` are available; since
2.6.0, `hydra init` stays out of the source tree and the head environment is
delivered through the tmux session and a per-instance launcher.
See the [3.0.0 changelog](../CHANGELOG.md#300---2026-10-17).
Interactive Codex restore retains cwd-scoped latest-session selection; headless
resume binds an exact recorded session.
Internal shell function names,
module layout, renderer details, caches, and on-disk temporary files are not public
contracts.

## Compatibility and negotiation

- `hydra version` and `--version` print `Hydra version <semver>`.
- CLI syntax documented by `hydra help` is public. An incompatible removal requires
  a major release and the deprecation policy in the changelog.
- Machine interfaces reject unsupported schema or protocol versions. They do not
  guess, silently downgrade, or accept a different format as a fallback.
- Readers ignore unknown JSON output fields within a supported schema version.
  Input formats with a closed schema, including planning documents, reject unknown
  fields rather than silently discarding requested behavior.
- The shell CLI is the only mutation authority. Native processes receive bounded,
  versioned input and invoke public shell commands with an argument vector.

## JSON envelope v1

Every documented `--json` command emits exactly one JSON object and exits nonzero on
failure. Success has:

```json
{"schema_version":1,"ok":true,"command":"list","data":{}}
```

Failure has:

```json
{"schema_version":1,"ok":false,"command":"list","error":{"code":"invalid_input","message":"...","recovery":"..."}}
```

`schema_version`, `ok`, `command`, and the matching `data` or `error` member are
required. Error `code`, `message`, and `recovery` are required strings. Envelope v1 is
used by `init`, `capabilities`, `list`, `status`, `group status`, `recv`, `receipts`,
`lifecycle`, `wait`, `exec`, `diff`, `review`, `provenance`, `workflow`,
`collision`, `resource`, `gate`, `du`, `snapshot`, `pool`, `schedule`, `wake`, and `reply` where their
help documents `--json`.

`json_escape` accepts POSIX C strings (there is no NUL). It escapes JSON syntax and
C0 controls and preserves other UTF-8 bytes.

## Durable state v2

`$HYDRA_HOME/state/v2` with `schema-version` equal to `2` is the only runtime state
authority. Projects, heads, instances, workflow runs, integration reports, messages,
claims, resources, gates, and provenance use validated opaque IDs as path keys.
Human labels are scalar values, never path identity. See [Durable state v2](#durable-state-v2).
`$HYDRA_HOME/cache` holds disposable derived data, such as recent leftover-worktree
sizes for Recovery, and is never an authority.
`$HYDRA_HOME/tui/keys.conf` is the user's optional key configuration for the native
TUI ([TUI keys](USAGE.md#tui-keys)). Hydra reads it at startup, never writes it, and
starts with its default keys when the file is absent or unusable.
`$HYDRA_HOME/tui/theme`, `motion` and `pull-requests` each hold one line: a setting
of the control centre that its Settings screen or `hydra tui --set NAME VALUE` saved
(`dark`, `light` or `terminal`; `on` or `off`; seconds up to 86400). It is read at
startup, after the option and the environment variable that go before it; an
unusable value is passed over.

A leftover (orphaned) worktree is a registered `head_<id>` worktree directly under
the project's recorded worktree root whose head record is gone. `hydra gc --policy
orphaned` is the only detector; doctor, cleanup, `du` and Recovery reuse it. Other
worktrees, including `hydra-<branch>` siblings, are never candidates.

`hydra state backup` copies `$HYDRA_HOME/state` to
`$HYDRA_HOME/backups/state-<timestamp>-<pid>.<unique>/state` and prints that
directory. It also writes an empty `map.absent` there, which only Hydra 4.0.0
looks for: 4.0.0 refuses to roll back a backup without it. `hydra state
rollback <that directory>` replaces the state tree with the copy while it holds
the rollback, project, state and event locks, and fails without changing
anything when a writer is active or the backup has no `state` directory.
Rollback restores records only; it does not replay commands or restore active
owners. Run `hydra state verify` afterwards.

Hydra 1.x kept sessions in `$HYDRA_HOME/map`, and 1.9 kept a `compat-map`
projection in each project record. No release since 2.0 reads either, and they
are ignored wherever they remain: beside or inside a store, and in a backup,
whose `map` copy (4.0.0 made one) is not restored. `hydra state migrate`, which
deleted them in 2.0 to 4.0.0, is removed; delete the files by hand to be rid of
them.

Writers use project- or record-scoped directory locks and adjacent-file rename.
A writer waits about five seconds for a lock that is held (`HYDRA_LOCK_RETRIES`, in steps of
0.05 seconds, default 100; some records wait less or longer).
Failure to acquire a lock is a failed mutation; there is no unlocked write path.
A lock under `$HYDRA_HOME/locks` records the host and the process that holds it,
which for a section run in a subshell is that subshell. A lock whose holder died
on this host is taken over by the next writer, one at a time; a lock held by a
live process, by another host, or without that record is never broken.
Head history remains after teardown with `desired-state=stopped`.

### Snapshot

`hydra snapshot [--json]` prints one line and exits 0:

```json
{"schema_version":1,"ok":true,"command":"snapshot","data":{"state_schema":2,"projects":1,"heads":[{"project_id":"project_…","head_id":"head_…","branch":"feature-x","desired_state":"running","current_instance":"instance_…"}]}}
```

`projects` counts the project records; `heads` holds every head of every project,
ordered by project ID and then head ID. A snapshot is printed only for a store
whose schema, project, head and current-instance records pass the record checks of
`hydra state verify` (event logs are not read). For any other store the command
prints the verifier's diagnostics on stderr, nothing on stdout, and exits 1.

Two implementations produce this output, byte for byte: the read-only `hydra-core`
helper and the shell. The command uses the helper when one qualifies and the shell
implementation otherwise, without saying so. A helper qualifies when all of these
hold:

- It is the file `HYDRA_CORE` names or, with `HYDRA_CORE` unset, `build/hydra-core`
  or `libexec/hydra/hydra-core` beside the directory that holds `hydra`, and it is
  executable.
- A scratch directory can be created under `TMPDIR` (default `/tmp`).
- `hydra-core --protocol-version` prints exactly `1`, and `hydra-core --version`
  prints exactly `Hydra core <version> protocol 1` with the CLI's own version.
- `hydra-core snapshot <state root>` exits 0 and prints exactly one line of the
  shape above.
- Each of those three calls ends within `HYDRA_CORE_TIMEOUT_SECONDS` (default `2`).
  A call that overruns is terminated together with its process tree.

In every other case the shell implementation runs, and its output, diagnostics and
exit status are the command's. That includes a store the helper refuses: the helper
refuses every store the shell verifier refuses, so the fallback changes how long
the command takes and never its verdict.

`--native` does the same and also writes `hydra: native snapshot fallback: <reason>`
to stderr when the helper was not used. The reasons are `helper-unavailable`,
`helper-not-executable`, `scratch-unavailable`, `protocol-timeout`,
`protocol-failure`, `protocol-skew`, `version-timeout`, `version-failure`,
`version-skew`, `snapshot-timeout`, `snapshot-failure` and `malformed-output`.
`--shell` uses the shell implementation and never runs the helper. The two options
cannot be combined.

## Events, lifecycle, and completion

- Events are append-only JSON Lines schema v1 with ordered sequence numbers,
  correlated project/head/instance IDs, and repair/retention under the event lock.
  A head's lifecycle events are in `heads/<head>/events/events.jsonl` (and its
  archives); an interactive instance's `activity.changed` events are in its own
  activity log, `heads/<head>/instances/<instance>/activity.jsonl`, a stream
  with its own sequence numbers and `.next-sequence` cursor that
  `hydra events verify`, `hydra-core validate-events` and `hydra state verify`
  check the same way. `hydra-fleet` (`src/fleet/events`) writes both. An archive holds one contiguous run of sequence numbers,
  so it cannot hold lifecycle events apart from activity; activity therefore has
  its own log, whose events are removed (not archived) once a session summary
  or checkpoint represents them (see the statistics feed below), while
  lifecycle events keep the retention `hydra events retain` gives them.
- A workflow run's `events.jsonl` is appended under the directory lock
  `runs/<run>/.events.lock`, created with `mkdir`, whose `owner-pid` is the
  process ID of the process that writes the event (not of the shell that
  started it). A writer that finds the lock held retries once a second and
  gives up after 30 tries, leaving its event unrecorded; a lock released in
  the meantime is retried at once.
  It breaks the lock only when the lock is stale: its owner is no longer alive
  (an unreaped zombie counts as gone), or it has no owner record and has
  stayed unmodified, still without one, over five one-second polls after the
  writer first saw it (its writer died between creating the lock and
  recording itself). Two waiting writers cannot both break one stale lock,
  nor can the slower one delete the lock the faster one has taken since: a
  breaker announces itself in `.events.lock.breaking.<pid>` beside the lock,
  gives way to any other live process's announcement, checks again that the
  lock is still the stale one, renames it to `.events.lock.dead.<pid>` and
  deletes it under that name. A shell writer that is watching a lock without
  an owner record keeps `.events.lock.watch.<pid>` meanwhile. A writer that is
  killed can leave one of these entries behind; the announcement of a dead
  process does not count and other writers never delete it.
- A run is driven only by the native driver, `hydra-fleet workflow-drive`,
  which follows this lock protocol and writes the run files. `hydra workflow
  run` needs the `hydra-fleet` that Hydra finds to answer
  `workflow-drive --capability` with `workflow-drive 1`; otherwise, and under
  `HYDRA_NATIVE_DRIVER=0` (the switch that once selected the removed shell
  driver; no other value has an effect), it exits 1 with one error before any
  run record exists, and `resume` and `cancel` of a run that needs a driver
  refuse the same way and change nothing. The driver's own PID is the run's
  `owner-pid`. Each drive appends one `run.running` event whose `detail` is
  `driver=native`; a run that a release with the shell driver started carries
  `driver=shell` events, which stay readable: `hydra workflow status` reports
  the latest (`driver` in the JSON data, `unknown` when no drive recorded one)
  and `resume` and `cancel` hand such a run to `hydra-fleet`. Step workers,
  approvals and the other shell parts of a drive are started by the driver
  through `hydra workflow --driver-hook`, an internal interface.
- Declared outcome, observed provider status, and tmux liveness are independent.
- Completion policies are `declared-done`, `observed-exit-zero`, and `either`.
  Session disappearance alone is not task completion.
- Resume retains the head ID, creates a new instance, and marks the old instance as
  superseded. Stale-instance adapter input is rejected.
- Provider status in a supervised headless run is a heuristic observation, never
  authoritative. The supervisor records a status only when it differs from the
  last one recorded in that run (`observed-source=adapter`,
  `observed-confidence=reported`), through `hydra adapter ingest` bounded at 5 s,
  whose lock wait on the project state is bounded at about 2 s by default
  (`HYDRA_LOCK_RETRIES` overrides it). A status that cannot be recorded never
  stops the worker or changes the run's result: it is retried with the next
  status line no sooner than 1 s later and once after the provider exits, and the
  receipt keeps why (below). A changed current instance still stops the run as
  `stale_instance`. The ingest reports an unsupported status, a busy project state
  lock and a failed write as distinct errors.
- Teardown defaults to no transcript. `redacted` and `full` are explicit policies;
  retained transcripts are bounded and instance-scoped.
- `activity.changed` records that an interactive head's terminal started or
  stopped producing output: payload
  `{"state":"active"|"quiet","since":<epoch>,"source":"tmux","confidence":"inferred"}`,
  actor `observer`/`tmux`. `since` is when the state began (the first output of a
  burst, or the last output before the silence), not when it was noticed. It is
  an inference from tmux window activity, never a statement about what an agent
  is waiting for. It is independent of observed status: it does not change
  `observed-status`, `hydra wait`, completion or liveness, and it is not a
  notification event. In the instance's activity log each such event also
  carries `"head_next_sequence":<n>` after its `sequence`: the head log's next
  sequence number when it was recorded. It follows every head event numbered
  below `n` and precedes the others, so the two logs read back in the order
  they were written whatever the clock did.
- `hydra adapter activity <branch>` appends that event to the current
  instance's activity log from canonical JSON on stdin,
  `{"schema_version":1,"instance_id":"instance_...","kind":"activity","state":"active"|"quiet","since":<epoch>}`
  (at most 1024 bytes). Malformed input, a non-current instance, a `since` in the
  future, and headless or stopped heads are rejected; a `since` before the
  instance started is moved to its start. Under the head's activity lock a state
  equal to the last recorded one (`instances/<instance>/activity-state`) is
  dropped and reported as unchanged, so several observers record one change once,
  and a head that teardown has marked `stopped` records nothing more.
- `lifecycle.waiting` records that an interactive head's agent stopped at a
  permission prompt or a question: payload
  `{"kind":"permission"|"question","tool":<name>|null}`, actor `adapter` and the
  profile's name; only Claude Code names the tool.
  `lifecycle.turn-ended` (payload `{}`) records that it finished its turn with no
  background task left; stopping an agent by hand records none. Both are
  notification events, rate limited per head. They hold no question, command or
  path, and do not change `observed-status`, `hydra wait`, completion or liveness.
- What an agent waits for now is `instances/<instance>/waiting`, private to the
  user: one line `since<TAB>kind<TAB>key<TAB>detail` for each open wait, absent when
  there is none. `kind` is `permission`, `question` or `turn`; `detail` is one line
  of at most 160 bytes, or `-`. Readers take the first permission or question, else
  the turn unless an outcome was declared, and nothing when the terminal is gone or
  `agent-exit` exists. `since` differs between any two waits of an instance (it moves
  one second on when they begin together; `last-wait` holds the latest). `list --json`, `status --json` and `lifecycle --json` give it
  as `waiting`: `null` or `{"kind":...,"since":<epoch>,"detail":<text>|null,"id":<wait ID>,"reply":...}`.
  `id` is `<instance-id>:<since>:<key>` and names this wait alone. `reply` says how
  `hydra reply` can answer it: `decision` (allow or deny), `answers` (one for each
  question), `prompt` (a text) or `terminal` (not at all). A host adds the same object to
  a waiting head in its fleet `list` answer and leaves the member out otherwise; an
  older host never sends it.
- `hydra adapter claude-hook <project-id> <head-id> <instance-id> [request]` (internal) is
  what writes it, from one Claude Code hook's JSON on stdin of any length. An
  instance that is not the head's current one is refused. Interactive heads with
  the built-in `claude` profile are started with
  `--settings instances/<instance>/claude-settings.json`, which adds these hooks for
  versions 2.1.0 and newer and `Interrupt` for 2.1.335 and newer, since Claude Code
  stops at a warning when a settings file names an event it does not know. A hook
  always succeeds, and prints nothing except the answer below, so it decides nothing
  of its own for the agent.
  A wait begins with `PermissionRequest`, or a `Notification` about a question; it
  ends when the same tool call finishes, the agent's turn ends, or a prompt is sent.
- `hydra adapter agent-output <profile> <project-id> <head-id> <instance-id>` and
  `hydra adapter agent-status` with the same arguments (both internal) write the same
  record for the other agents, with keys `status/<id>` (`status/turn` for a finished
  turn), so their waits have the reply `terminal`. `agent-output` reads the
  pane's output from `tmux pipe-pane -O`, set by the launcher before the agent starts,
  or before the agent is typed, for `codex`, `copilot`, `agy`, `gemini` and custom
  profiles. It takes OSC 7501 reports (`state`, `kind`, `id` and `msg`), and Gemini CLI's
  fixed titles. `agent-status` takes lines `state<TAB>kind<TAB>id<TAB>detail` from
  `instances/<instance>/opencode-plugin.js`. States are `blocked`, `working`, `done`,
  `idle` (stopped by the user; a turn without an event) and `clear`. `error` counts as
  `done`, and `kind=auth` as a question. When the input ends, the record is removed; a
  line for an instance that is not current, or whose agent has exited, ends the reader.
  Neither sends anything to the agent.
- With `request` the hook also records what the agent asks, and for a permission or a
  question it stays until that is answered. Claude Code shows its own prompt meanwhile
  and takes the answer that comes first. The record is
  `instances/<instance>/requests/<since>-<last part of key>/`, private to the user:
  `text` (what people read, with control and direction characters as `?`), `input` (the
  tool's input as JSON), `questions` (one line each: `1` when several options may be
  chosen, the question and its options, escaped as in JSON) and `listener`, the process
  ID of the hook. It is removed when the hook ends. `requests/turn/text` is what the
  agent said at the end of its turn. No request is recorded for a subagent or for an
  input of more than 131072 bytes.
- `hydra reply <branch> [--wait <id>] [--kind permission|question|turn] [--json]`
  without an answer gives `data` `{id, kind, since, reply, text,
  questions[{question, multiple, options}]}`. With one of `--allow`,
  `--deny [-- <why>|--stdin]`, `--answer <text>` (repeated, one for each question) or
  `-- <text>`/`--stdin` it hands the answer over and gives `{id, kind, delivered}`,
  where `delivered` is `true`: the hook took the answer, or the agent confirmed the
  prompt that was typed. A text is at most 32768 bytes. Without `--wait` the answer
  goes to what the agent waits for now; with it, to that wait or nowhere. Error codes
  are `unknown_head`, `invalid_input`, `stale_instance` (the agent was restarted),
  `wait_ended`, `wait_mismatch` (another kind of answer is asked for),
  `terminal_only`, `not_delivered` and `unconfirmed`. Nothing was sent for any of
  them but `unconfirmed`, where the answer was handed over or typed and nothing
  confirmed that the agent got it.
- A head's pull request, as last read from GitHub, is `pull-request/status` in the head's
  directory: tab-separated rows `HYDRA_PR 1`, `PR`, `CHECKS`, `ITEM`, `GROUP` and `END`,
  replaced whole and documented in `lib/pull_requests.sh`. `pull-request/error` holds one
  line while the latest read failed; the last good record stays. Only `hydra pr` writes
  them. A `GROUP` row's revision is a checksum of the group's new items: `--send`, `--seen`
  and `--feedback` with `--revision` fail with `changed` when it is no longer that.
- `hydra pr --send` hands its text to `hydra reply --kind turn`, and marks the items as sent
  only when that succeeded. No Hydra command merges, approves or comments on a pull
  request.
- `hydra adapter watch` records that an observer is watching the project's
  interactive heads now; recording a change does the same. Coverage is kept in
  `projects/<project>/activity/coverage`: a first line
  `HYDRA_ACTIVITY_COVERAGE<TAB>1<TAB>unknown-before` and up to 512
  `start<TAB>last` epoch intervals. A report within 45 seconds of the newest
  interval extends it; a later one starts a new interval. When the oldest
  interval is dropped, or a damaged file is set aside as `coverage.corrupt.<epoch>`,
  `unknown-before` moves forward: time before it is unknown, not unobserved.
- The control centre started by `hydra tui` is the observer (the fleet entry,
  `hydra fleet tui`, is not). Its 2-second refresh already runs one `tmux list-sessions` for the
  head snapshot; that call also names every session's window activity times
  (`#{W:#{window_activity} }`), so observing adds no process. A local
  interactive head is quiet after 10 seconds without output and active once
  output has continued for 4 seconds. Only a change starts a recorder (at most
  two at a time, retried with backoff when refused), and `adapter watch` runs
  every 10 seconds while it observes. A state equal to the instance's
  `activity-state` is not a change: the observer reads that record itself, so
  a control centre that opens on heads observed before starts a recorder only
  for those whose state differs from the recorded one. A head with no recorded
  state gets its first record at most one head per refresh; `since` says when
  the state began, so the wait does not move it. A head therefore records at most two
  changes per 14 seconds (about 35 an hour for a working agent, 514 at worst).
  `adapter activity` and `adapter watch` also maintain the project's sessions
  at most once every 600 seconds (64 heads per pass, taken in turn), which keeps
  each activity log to its last hour or so; see the statistics feed below.
  Headless, remote and fleet heads are never observed
  (their owners report exact status), and nothing is observed while no control
  centre is running.

Lifecycle, event, and message records follow the schemas described in this guide.

## Profiles, tasks, adapters, and scopes

- Built-in profiles are `agy`, `cursor`, `opencode`, `claude`, `codex`, and `pi`.
  `--profile` selects one explicitly; `--no-agent` selects a shell, and multiple
  detected providers require an explicit choice. Custom profiles are private,
  schema-versioned literal declarations. Headless prompt transport, provider
  translations, exact recorded-session resume, and capability requirements are
  bounded by the rules in [workflows](workflows.md).
- A relative profile executable resolves from PATH first (executable regular
  files), then from a recorded location `$HYDRA_HOME/agents/locations/EXECUTABLE`
  (one absolute path; a private file owned by the user). A record is used only when
  its path ends in `/EXECUTABLE`, is an executable file whose entry and target belong
  to the user or root, and whose target is not group- or world-writable; shell and
  native resolvers apply the same rules and headless runs execute the resolved path.
  `hydra agent locate --json` reports `agent-inventory` schema 1:
  `{search_dirs, agents:[{profile, executable, on_path, candidates:[{path, source:
  path|record|search, version, recordable}], recorded, status: on_path|recorded|
  found_off_path|ambiguous|missing}]}`. Receivers expose it as the read-only
  `agent-inventory` action (args `[]`, or `["probe", PROFILE, PATH?]` for the
  profile's help probe of one valid candidate) and `agent-locate-record`
  (`[EXECUTABLE, PATH]`); the handshake additively reports `platform {os, arch}`.
- Remote installers come only from local recipes, `agent-recipes` schema 1:
  `{"schema":"agent-recipes","schema_version":1,"recipes":[{agent, executable,
  command, requires[], expected_dirs[], login_args[], auth_status_argv[]?, docs_url,
  verified_on}]}`. Built-in recipes are compiled in; an optional private (0600, owned,
  not a symlink) `$HYDRA_HOME/fleet/agent-recipes.json` with exactly these members
  replaces built-in recipes per agent, and an unsafe or invalid file disables
  installs (`recipe_unavailable`) rather than falling back silently.
- The built-in `cursor` recipes pass `--trust` after `--print` for new and resumed
  runs, and its help probe requires that flag. Cursor Agent otherwise refuses a
  directory it has not trusted, and every head is a fresh Hydra-created worktree.
  Selecting the head is the operator's trust decision, and Hydra's repository trust
  (`hydra init --trust`) still governs repository-controlled configuration. `--trust`
  only skips Cursor's workspace prompt; Hydra never passes `--force` or `--yolo`.
- A headless run receipt (`agent-run` data and `exec/RUN/HEAD/agent.json`, schema 1)
  whose `exit_status` is nonzero adds an optional `diagnostic` object,
  `{"stdout":EXCERPT|null,"stderr":EXCERPT|null}`. `stdout` is provider output the
  adapter did not decode, from the first rejected line or the unread tail (never
  for adapter `none`); `stderr` is provider stderr. `EXCERPT` is
  `{"text":string,"bytes":integer,"truncated":boolean}`: `text` is at most 4096
  bytes of the start of that output, cut at a character boundary, with invalid UTF-8
  and NUL bytes replaced by `?`; `bytes` counts the whole source and `truncated` is
  true when `text` is shorter. Without a lost observation it is absent from
  completed runs and when both streams are empty. A receipt of any run in which a
  status observation could not be recorded adds `diagnostic.observation`,
  `{"failures":integer,"exit_status":integer,"timed_out":boolean,
  "stderr":EXCERPT|null,"unrecorded_status":string|null}`: the number of failed
  ingests, the last one's exit status (124 at its deadline), its stderr, and the
  latest provider status never recorded (null when a retry recorded it); on a
  completed run `stdout` and `stderr` are then null. It is diagnostic text, never
  an answer, event or verification.
- A headless run is `completed` only when the provider exits with 0 and the last thing
  it said about its work is good. An error it got over (Codex's `error` before a
  `turn.completed`, a failed Pi message before a good one) does not fail the run. A
  provider with a final event (every adapter but `none` and `canonical-jsonl`) that
  exits with 0 without it ends `failed` with exit status 1 and
  `diagnostic.unfinished` true. `usage` covers the whole run: input includes what was
  read from and written to the provider's cache, `cached_input_tokens` is the part
  read, and `cost_usd` is what the provider reported, else null.
- The receipt additively records `configuration` when a provider's own
  configuration decides the model: `{"model":{"value","source"},
  "reasoning_effort":{"value","source"},"scope"}` with either member optional.
  For `codex` it is read at launch from literal `-m`/`--model` or `-c
  model[_reasoning_effort]=...` recipe arguments, else from
  `$CODEX_HOME/config.toml` (default `~/.codex/config.toml`, honouring its
  `profile`). It is configuration, never an observation. Optional
  `observed_model` and `observed_reasoning_effort` strings hold the first value a
  provider event names itself (Claude Code's `system/init` carries `model`).
  Readers keep either absent value unknown.
- While a provider runs, its stdout is copied (at most 1 MiB, mode 0600) beside
  the receipt as `.provider-stdout` for a read-only live view, and removed when
  the step ends; keeping provider output remains the explicit `--retain-raw` choice.
- A provider may print any amount. Events are decoded as they arrive, and what was
  decoded is not kept, so the length of the output neither fails the step nor grows
  the helper. Only starts are stored: 1 MiB of each stream with `--retain-raw`, where
  `raw_truncated` says that there was more, 1024 events (`events_truncated`) and the
  excerpts of `diagnostic`. Still refused with exit status 125 are one event line over
  32 KiB and, with `--result-file`, an answer over 1 MiB: a cut answer is never
  published as the whole one.
- Task text is resolved before launch, stored privately, and delivered as one quoted
  argument. Events contain only its hash and byte count.
- Adapter input is bounded canonical JSON schema v1 and must name the current
  instance. Capability confidence never upgrades an observation into authority.
- Read/write scopes and expiring claims are advisory coordination constraints. Gate
  approval is a separate exact binding to verification evidence.

## Workflows and integration

Objective planning schema v1 and schema v2 are optional, closed JSON authoring
contracts exposed by `hydra workflow plan schema`. The additive 9A `obligations`
array keeps those plan versions and the compiled-artifact wrapper unchanged:
legacy plans remain byte-compatible, while explicit obligations are included in
the canonical plan and therefore in the compiled SHA-256/acceptance binding.
Each obligation names its intent reference, exact deliverable/step/output subject,
criterion, evaluation method/check, required report evidence, applicable
environment, supported completion rule, and limitations. Multiple obligations
may share one requirement. `workflow plan obligations --json` is a read-only
projection; legacy rows are marked `derived` with unknown intent/semantic
evidence. Compilation rejects orphan or circular evidence and unreachable
evaluation joins with field paths and counterexamples. Structural satisfiability,
runtime evidence, and semantic adequacy remain separate; coverage alone is not
semantic proof.
See [workflows](workflows.md) for planner limits and report format.
Policy envelopes additively accept the exact write scope `@spawned:*`. It
authorizes a plan write scope only when its head is the branch of one of that
plan's own spawn steps; plans still declare concrete `<head>:<path>` scopes, and
`@spawned:*` in a plan envelope is invalid. Admission already refuses spawn
branches that exist, so the form never reaches the source checkout or an
existing head. Earlier releases reject such a policy as `invalid_policy`.
Plan schema 1 additively accepts an inline agent-step `prompt` (1 byte to 32 KiB
of UTF-8 without NUL; exactly one of `prompt` or `prompt_input`) and asset input
declarations `{"asset", "type", "max_bytes"}` in `data.inputs`. Earlier releases
reject both as unknown fields. The compiler lowers them to data inputs with
`"source": "bundle"` (paths `prompts/<step>` and `assets/<name>`, generated input
`prompt-<step>`); workflow data manifests accept that source and read it from
`bundle/` beside the definition. The compiled wrapper stays version 1 and adds an
optional `assets` object (asset name to text) only when a plan uses assets, so
existing artifacts and digests are unchanged; prompt and asset bytes are part of
the acceptance digest. `validate` and `compile` accept an optional trailing
`--assets-dir <dir>`; diagnostics add `missing_asset`, `invalid_asset`,
`unsupported_asset` (schema 2), `prompt_conflict` and `invalid_input_reference`.
In a compiled plan run, an exec argv element `@input/<name>` becomes the path of
that step's materialized input; plain workflow definitions pass it unchanged.
`invalid_source` diagnostics name the checkout and add optional `source`,
`condition` (`missing_directory`, `not_repository`, `no_commit`,
`tracked_changes` or `unreadable_content`) and `recovery` fields; tracked changes
also carry `changed_paths` (at most ten) and `changed_count`. The envelope's
`error.recovery` repeats the first diagnostic's recovery when one is present.
`workflow plan run` admission reports why it refused before anything runs:
`digest_mismatch` (the `--accept` value is not a full 64-character digest, or is
not this artifact's; the expected digest is not printed), `source_changed` (the
artifact recompiles to another digest, with the moved source commit named when
that is the cause, or no longer compiles, with the compile `diagnostics` in
`data`), `branch_exists` (a spawn branch already exists locally or on `origin`,
named), `invalid_source` (spawn branches cannot be checked), `materialize_failed`
(the admitted definition cannot be staged) and `invalid_or_stale_plan` (the
artifact cannot be read or is not a supported compilation). The shell's
`head_exists` (durable head state) is unchanged. Every planning error carries a
`recovery` for its own command; `invalid_or_stale_plan` remains the catch-all of
commands that fail without a specific reason.
Structured v3 reports require each obligation's `measurements` evidence to contain
at least one finite JSON integer or floating-point observation. Narrative strings,
nulls, objects, arrays, and non-finite numeric values do not satisfy that evidence
requirement. The human-readable delivery view separately prints v3 execution,
evidence, and domain statuses plus per-obligation counts; legacy report views retain
their existing fields.
Assessment checks use their accepted definition as rubric text rather than an
executable predicate. Each obligation contributes one observation keyed by its
obligation ID, with a `verdict` of `pass`, `fail`, or `inconclusive`; assessment
records also require nonempty rubric, source locators, disagreement, and authority
review fields. Assessment records bind the same definition-and-arguments recipe
digest, but do not claim machine verification of rubric correctness.

`workflow plan evaluate` (schema 1, `analysis` `hydra-plan-evaluate-1`) adds
to the `compare` fields three sections, `decomposition`, `scheduling` and
`placement`, each with `left`, `right`, `modeled_preference` (`left`, `right`,
`unresolved`, or `not_assessed` for placement) and `reason`. Decomposition rows
carry `nodes`, `edges`, `required_nodes`, `unconnected_nodes`,
`validation_effort` (`checks`, `obligations`, `verify_steps`,
`verify_milliseconds`, `verify_cost_microunits`), `transfers` (`artifact_inputs`,
`cross_head_inputs`, `declared_max_bytes`, `observed_bytes`) and `rework_risk`
(`retry_budget`, `repair_budget`, `repair_scope`, `probability`, `basis`).
Scheduling rows carry `depth_nodes`, `max_level_width`, `hard_budgets`
(`parallelism`, `timeout_seconds`, `max_heads`, copied from the envelope),
`critical_path_milliseconds`, `total_work_milliseconds`, `cost_microunits`,
`time_to_verified_result_milliseconds`, `cost_to_verified_result_microunits`,
`estimate_budget_conflict` and the supplied `estimates`. Placement rows carry
`hosts` and `heads_created`. Range fields are `[low, high]` integer arrays or
`null`; `observed_bytes` and `probability` are always `null`. `evaluate` accepts
an estimates file that names only one of the two digests. `workflow plan
observed <run-id>` prints an estimates document (schema 1) bound to the run's
compiled digest with one `milliseconds` range per step that has a completed
attempt and no cost rows.

A planning decision record (`planning/decisions/<id>/decision.json`, schema 1,
`record` `hydra-plan-decision-1`) is canonical JSON with `recorded_at`,
`compiler`, `analysis`, `policy` (`schema_version`, `sha256`), `hard_budgets`
(the selected plan's envelope), `estimates` (`sha256`, `input`, both null without
estimates), `selected` (`sha256`, `reason`, `input`, `estimate_budget_conflict`),
`rejected` (rows with `sha256`, `reason`, `input`, `evaluation_sha256` and the
full `evaluation`) and `limits`. `<id>` is the first sixteen hex characters of
the record file's SHA-256; `inputs/<sha256>.json` holds each alternative's
canonical compiled artifact and `inputs/estimates.json` the canonical estimates.
`decision show --json` returns `decision_id`, `record` and `replay` (`status`
`reproduced` or `diverged`, `comparisons` rows with `rejected_sha256`,
`recorded_sha256`, `replayed_sha256`, `reproduced`, and `method`); a record whose
bytes or ID changed fails with `invalid_decision`. `decision list --json` returns
`decisions` rows (`decision_id`, `recorded_at`, `selected_sha256`, `rejected`,
`replay`). Recording refuses `estimate_budget_conflict`, `duplicate_alternative`,
`invalid_alternative`, `invalid_reason` and `invalid_estimates`.

The planning evaluation report (`build/plan-eval/report.json`, schema 1,
`report` `hydra-plan-eval-1`) records `source_commit`, `archive` (`commit`,
`files` digests, `verified`), `matched_contract`, `case_set`,
`validation` (`false_rejections`, `false_acceptances`, `incorrect_rejected`,
`incorrect_total`, `by_class`, `controls`),
`scheduling` (`structural`, `executed`, `calibration`),
`calibration`, `human_corrections`, `stochastic_variability`, `failures`,
`status` and `limits`. Unobserved quantities are `null` or `unknown` strings,
never estimates.

A policy may additively declare `expansion` bounds (`max_nodes` 1-256,
`max_work_seconds` 1-864000, `max_artifact_bytes` 1-33554432, `max_rounds` 1-16,
`max_repairs_per_claim` 0-10, all required when present); earlier releases
reject the member as `invalid_policy`, and the bounds are part of the compiled
artifact and its digest. An expansion proposal (`hydra-plan-expansion-1`) is a
closed object: `schema_version` 1, `expansion`, `base_sha256`, `claims` (rows
`{id, kind: new}` or `{id, kind: retry, of}`, one per requirement),
`dependencies` (at most 16 rows `{input, deliverable}`), `joins` (1 to 64 step
IDs), `steps`, `deliverables`, `requirements`, `checks`, optional `obligations`,
`data.steps` and optional `envelope`. The expansion record
(`round-N/expansion.json`, schema 1, `record` `hydra-plan-expansion-record-1`)
is canonical JSON with `round`, `recorded_at`, `compiler`, `base_run_id`,
`base_sha256`, `previous_sha256` (the version it extends),
`previous_record_sha256` (the previous record file, `null` for round 1),
`policy_sha256`, `compiled_sha256`, `proposal_sha256` (the proposal file),
`claims` (with `repair_attempt` on retries), `dependencies` (rows with `input`,
`deliverable`, `version`, `sha256`, `bytes`, `effects`), `joins` (step to
frozen member list), `bounds` (`used`/`max` per bound and per retried claim)
and `limits`. `expand --json` returns `base_run_id`, `base_sha256`,
`latest_sha256`, `rounds`, `integrity` (`intact` or `invalid`), `diagnostics`
(chain rows with `path` `round-N` and codes `invalid_run`, `unsupported_base`,
`expansion_not_authorized`, `expansion_changed`, `run_mismatch`), `policy`,
`bounds` and `versions` (per version `round`, `compiled_sha256`, `run_id`,
`run_state` among `not_executed`, `absent`, `unknown`, `succeeded`, `failed`,
`cancelled`, `claims` with `status`, `dependencies` with `status`, `joins`,
`compiled` and `recorded_at` for rounds). An admission returns `round`,
`compiled_sha256`, `proposal_sha256`, `compiled`, `record`, `resolved` and
`acceptance`. Refusals are typed `invalid_chain`, `invalid_expansion`,
`stale_base`, `duplicate_id`, `claim_restated`, `claim_changed`,
`duplicate_work`, `unknown_claim`, `retry_of_retry`, `unknown_outcome`,
`unknown_dependency`, `dependency_failed`, `unsupported_artifact`,
`authority_enlarged`, `invalid_joins`, `expansion_bound_exceeded` (with
`data.bound`, `used`, `max`), `invalid_plan` (compiler diagnostics) and
`source_changed`; execution of a round adds `acceptance_mismatch`,
`dependency_changed` and `round_executed`. A round's run records
`plan-expansion.json` (the admitting record) and the round records `run-id`.

Workflow definition schema v1 is the stable finite-DAG contract. Definitions use the
documented restricted YAML subset, every step declares idempotency, argv is the
default execution form, and shell strings require both `allow_shell: true` and a
current repository trust decision. Durable manifests bind resolved definitions,
inputs, attempts, outputs, events, cancellation, and recovery.

A compiled plan run records its step roles and heads (`plan-roles.tsv`). When it
reaches `succeeded`, `failed` or `cancelled`, each head its spawn steps created on
which only verify-role steps ran is retired through `hydra kill
--protect-untracked` once every succeeded step on it has sealed its outputs; the
branch is kept. A head with uncommitted or untracked changes is kept. Each outcome
is recorded as `retirement/<spawn-step>/{state,detail}` (`retired`, `kept` or
`failed`) and a run event `head.retired`, `head.retire_skipped` or
`head.retire_failed`, after the terminal run event; retirement never changes the
run result. Heads of work and compose steps are never retired automatically.

A compiled plan is compiled once, at admission. Its run then records
`plan-guard.json` (schema 1: the SHA-256 of `resolved.yml`, `graph.tsv`,
`data.json`, `parallelism`, `disk-mb` and `max-heads`) once the definition is
checked against the compiled projection. Before every step, at the finish and
on resume, `workflow-plan guard <run-dir>` (in process, without child processes
except one `git rev-parse`) requires that `compiled.json` still has the digest
in `plan-accepted`, that `data.json` equals its `data`, that those digests are
unchanged, and that every copied input under `artifacts/` still has the digest
of its `inputs.json` receipt and of the plan's declaration; otherwise the step
is `recovery-required` with `stale_plan`. The source checkout is not compared:
untracked or changed files there never fail a run, and a moved `HEAD` is
recorded once in `plan-warnings` as `source_moved<TAB>compiled-commit<TAB>head`.
Resuming a compiled plan run likewise no longer requires the checkout to be at
`base-commit`. Plan digests are computed in process with identical bytes.

A compiled plan run also records `plan-repair-budget`, the repair rounds its
plan may run (`workflow-plan repair-budget <compiled.json>`: the envelope's
`repair_budget` for schema 2, `0` for schema 1). When it is `0` the driver does
not call `workflow-plan repair` or `repair-resume` at all; a run without the
record, admitted by an earlier release, still calls them. Repair rounds and
sealed-artifact reuse are frozen expert features (see [workflows](workflows.md)):
unchanged, maintained only for fixes, and never reached from `hydra plan` or the
project's plan policy, whose repair budget is 0.

A compiled plan run also records `plan-hooks.tsv`, one line per exec step on a
head its spawn steps create: `step<TAB>agent<TAB>head` for an agent step
(with a last field `changes` when it declares `writes`, its role is not `verify` and it
does not fix a review's findings),
`step<TAB>merge<TAB>head<TAB>step,step` for a merge step,
`step<TAB>command<TAB>head<TAB>check` for a step that owns a command check and
`step<TAB>run<TAB>head` for any other command. After an agent step succeeds,
the driver commits everything it left in that worktree (`git add -A`, so
`.gitignore` applies; no commit hooks or signing; author from the repository's
Git configuration, else `Hydra <hydra@localhost>`) with the subject
`Hydra plan <plan-id>: <step>`, and records the head commit in
`attempt-N/commit` (also offered as the step's `commit` output unless the
command wrote that file). A failed commit fails the step with
`step.commit_failed`. A step marked `changes` whose commit has the same files as the
commit its first attempt started on (`steps/STEP/start-commit`) fails with
`step.no_changes`, and the attempt has the file `no-changes`. Commands record `attempt-N/head-commit` before and
`head-commit-after` after they run. `workflow-plan head-commit <run-dir>
<branch>` prints the last succeeded agent or merge step's commit on that branch when every
later command on it started and ended there. The result review then shows the
diff of that commit as `verified_commit`, with `tip_moved` when the branch has
moved since, `checks_on_commit: false` when a command ran elsewhere or a check on
uncommitted changes, or `unchecked_commit: true` when no check covers that commit:
a covering check runs after the agent step and, on another head, examines the
output of that step or of a later one on the same branch. A check of a branch
that merged this one covers only the merging branch.

Plan schema 1 additively accepts the check method `command` (earlier releases
reject it as `unsupported_evaluation`). Its step must be an argv exec step on a
head the plan spawns, and its subject the `commit` output of an agent step on
that head. After the command exits 0, Hydra itself writes the report (a version
1 report whose `subject_sha256` is the digest of that commit output, claiming
every requirement the check owns, with the evidence `<argv> exited 0 on commit
<sha>`), first removing whatever the command wrote at that path. It refuses,
failing the step with `step.check_unbound`, unless the command started and ended
on the commit its subject names. When tracked files already differ from that
commit, the command is not run: the step fails with `step.check_unbound`, detail
`uncommitted_changes`, and the attempt lists the files in `head-changes`.
Untracked files do not fail it; the evidence then ends with `; untracked files
not in that commit were present: <count>`.

Plan schema 1 also additively accepts an exec step whose `args` have `merge` (step
IDs, each once) instead of `argv` or `profile`; it needs the `worktree` effect. Each
listed step is an agent or merge step on another head of the plan and its `commit`
output is an input of the merge step under that step's ID; otherwise the plan is refused as
`invalid_merge`. Hydra runs the step itself, not a command: for each listed commit,
in order, `git merge --no-ff` into the step's head, with hooks, signing and recorded
conflict resolutions off. It leaves the head's commit as `attempt-N/commit` and the
`commit` output, which a command check can take as its subject. A conflict is undone
and fails the step with the event `step.merge_conflict` (detail: the step whose commit
conflicted) and the files in the attempt's `stderr`; merges before it stay on the
branch. The YAML projection shows the step as `hydra-plan-merge <step>...`, which is
not a program. In the result review a failed merge step, or a check that did not run
because of uncommitted changes, has a `reason`.

A run whose deliverables are commits of exactly one head records that head in
`result-head`; a run without the file has no single result branch.

The short plan form `{"plan": "simple-1", ...}` (`hydra plan schema` prints it)
is accepted wherever a draft is: `propose` checks its shape, and `validate` and
`compile` lower it, before validation, to an ordinary schema 1 plan that the
compiled artifact holds, so digests, admission, runtime, evidence and review are
those of schema 1. Lowering is a function of the draft and the policy envelope:
one headless spawn step `spawn-worker` creating the worker branch (`worker`, else
`<id>-work`, where `id` defaults to the objective's first words) and one
`spawn-branch-N` for each other `branch` steps name, an exec step
per agent step (the policy's single `profile:` tool unless the step names one;
inline prompt; outputs `summary` and `commit`), per run step (argv) and per merge
step (`merge`, always on the worker branch and always needing the steps it lists),
each needing the previous step, or with `branch` the previous step on that branch,
unless it lists `needs`; a command check for every run
step `done_when` names, whose subject is the commit of the last agent or merge step on the worker branch it
depends on (`invalid_merge` when `merge` names anything but an earlier agent step with
a branch, `unmerged_dependency` when a step needs another branch's work before it is
merged, `unmerged_step` when an agent step's branch work is never merged; an agent step no such check follows is refused as `unchecked_step`); requirements `done-1`, `done-2`, ...; and an envelope with exactly
the tools used, writes `<branch>:*` for each branch, as many heads, a parallelism of
the lowest of the policy's (2 without a policy) and the number of branches, the summed step
timeouts (default 1800 seconds per agent step, 600 per run step and 300 per merge) and the
policy's artifact and disk bounds.

Integration manifests bind the target, initial target ref, ordered immutable
candidates, gates, merge output, verification result, approval, and recovery action.
Promotion revalidates those bindings under a project lock, updates only a local ref,
and never pushes. See [workflows.md](workflows.md).

## Pools and schedules

Task pools and schedules (since 3.0.0) are project-scoped state v2 records
beneath `$HYDRA_HOME/state/v2/projects/<project>/pools/<pool>/` and
`.../schedules/<schedule>/`, created with private modes and inspectable as
plain files. Pool and task names are validated workflow-style identifiers
used as path keys. A pool holds `schema-version` (`1`), the sealed bounds
manifest `manifest.json` (`{"schema_version":1,"pool","project_id",
"created_at","bounds":{"max_tasks","max_outstanding","max_expansions",
"max_artifact_bytes","max_repair_rounds","lease_seconds","retry"}}`) with its
Git blob digest in `manifest-digest`, scalar counters (`task-count`,
`expansion-count`, `expansion-open`, `artifact-bytes`, `repair-rounds`), the
task `order`, `expansions/<n>/{state,tasks,manifest.json,manifest-digest}`
(`manifest.json` is `{"schema_version":1,"pool","expansion","sealed_at",
"task_count","artifact_bytes","tasks":[...]}`, written once at seal),
`tasks/<id>/` and an append-only `events.jsonl` (schema 1 lines with
`sequence`, `occurred_at`, `pool`, `task_id`, `type`, `detail`). Bounds and
sealed manifests never change. A task directory holds `state` (`pending`,
`ready`, `claimed`, `succeeded`, `failed`, `cancelled`, `recovery-required`),
`kind` (`workflow` or `exec`), `definition` (an absolute workflow path or a
head branch), `argv` (one element per line), `idempotent`, `retry`,
`attempts`, `expansion`, `bytes`, `cancel-requested` when requested, the live
`claim/` record (`pid`, `host`, `created_at`, `operation`, `worker`, `token`,
`attempt`, `expires-at`) and `attempt-<n>/` evidence (`worker`, `claimed-at`,
`outcome`, `source` of `worker`, `workflow-record` or `operator`, `decision`,
`stale-at`, `run-id`, `exit-code`, `stdout`, `stderr`, `completed-at`).

Claims are issued only under the pool lock (`pool_<project>_<pool>`), one
task per claim, never above `max_outstanding`, and only from sealed
expansions. A claim is stale when its lease expired or its owner pid is dead
on the recording host; stale claims are resolved from recorded evidence
alone. A terminal workflow run bound to the attempt is authoritative; an
unknown outcome re-queues an idempotent task within its retry budget and
otherwise yields `recovery-required` with no new attempt. Completion requires
the live token (`stale_owner` otherwise) or, for `recovery-required` tasks, an
explicit `--by` decision; operator `retry` consumes a repair round. Tasks are
executed by the public `hydra workflow run` and `hydra exec` commands, so
admission applies unchanged; pools add no scheduler.

`pool create|status --json` return `data` with `pool`, `state`,
`created_at`, `manifest_digest`, `bounds`, `usage` (`tasks`, `expansions`,
`open_expansion`, `artifact_bytes`, `repair_rounds`, `outstanding`), `counts`
per state, `drained`, `cancel_requested`, `expansions[]` (`number`, `state`,
`task_count`, `manifest_digest`) and `tasks[]` (`task_id`, `state`, `kind`,
`definition`, `argv`, `idempotent`, `retry`, `attempts`, `expansion`,
`cancel_requested`, `claim` with `worker`, `host`, `pid`, `claimed_at`,
`expires_at`, `stale` or null, `run_id`, `last_outcome`, `outcome_source`).
`pool add` returns `pool`, `task_id`, `state`, `expansion`,
`sealed_expansion`; `pool seal` returns `expansion`, `task_count`,
`manifest_digest`; `pool claim` returns `claimed`, `reason` (`none`,
`unsealed`, `outstanding_limit`, `pool_cancelled`), `token`, `lease_seconds`,
`reconciled` and the claimed `task`; `pool complete` returns `task_id`,
`outcome`, `state`; `pool cancel` returns `result` (`cancelled`, `signalled`,
`terminal`) for one task or `cancelled` and `signalled` counts for the pool;
`pool list` returns `pools[]`; `pool run` returns `worker`, `executed`,
`stopped` and `results[]`. Error codes include `not_initialized`,
`not_found`, `already_exists`, `growth_exhausted`,
`artifact_bytes_exhausted`, `nothing_to_seal`, `not_claimed`,
`stale_owner`, `invalid_state`, `repair_exhausted`, `pool_cancelled`,
`head_not_found` and `busy`.

A schedule holds `schema-version` (`1`), `manifest.json`
(`{"schema_version":1,"schedule","project_id","created_at","every",
"interval_seconds","submission":{"kind","workflow","pool"[,"wake"]},"missed_policy",
"catch_up_limit","reboot_recovery"}`) with `manifest-digest`, the same
values as scalars, `last-slot`, `missed-total`, `path` (the directories of `PATH` at `add` or the last
`install` that an entry can quote), `timer-installed` (empty, `launchd`,
`systemd` or `crontab`), `firings/<token>/` (`slot`,
`fired-at`, `trigger` of `run-now` or `catch-up`, `state` of `submitting`,
`finished` or `failed`, `owner-pid`, `exit-code`, `run-id` or `task-id`,
`stdout`, `stderr`, `completed-at`) and `events.jsonl`. Kinds are
`workflow`, `pool-add`, `pool-run` and `wake`. The dedup token of a firing is
`<schedule>-<slot>` with `slot = now - now mod interval_seconds`, where `now` is
UTC, plus the local offset from UTC when the interval is two hours or more, or an
explicit `--token`; the firing directory is created under the schedule lock
before submission, so a token submits at most once. Missed slots are the
slots strictly between `last-slot` and the current slot; `skip` fires only
the current slot, `catch-up` also fires the newest `catch_up_limit` missed
slots in order. Timer text is a pure function of the schedule record,
`HYDRA_HOME`, the repository root and the hydra binary path; paths with
quotes, `%`, `\`, `<`, `>`, `&`, `$`, backquotes or whitespace are refused
(`unsupported_path`). `schedule add|status --json` return `schedule`,
`state`, `created_at`, `manifest_digest`, `every`, `interval_seconds`,
`submission`, `execution_owner` (`timer-process` or `pool-worker`),
`missed_policy`, `catch_up_limit`, `reboot_recovery`, `last_slot`,
`next_slot`, `missed_total`, `timer_installed` (null or the kind), `firings[]` and `timer` (`crontab`, `systemd`,
`launchd` text). `schedule run-now --json` returns `schedule`, `slot`,
`fired[]`, `deduplicated[]` and `missed` (`policy`, `detected`,
`caught_up`, `skipped`), exiting nonzero when a submission failed.

A wake is `.../wakes/<wake>/` with `wake.json` (`schema_version` (`1`), `wake`,
`created_at`, `source` of `github`, `command`, `time` or `sent`, `argument`, `do`,
`profile`, `every`, `per_day`, `at_once`, `from` of `members`, `everyone` or null), `status.json` (the last check),
`lock` and `events/<sha256 of the event ID>.json` (`event`, `state`, `recorded_at`,
`started_at`, `tries`, `branch`, `problem`). States are `known` (existed when the wake was added),
`ready` (for a free place), `started`, `failed`, `dismissed`
and `replaced`. An event is marked `started` before its agent starts, so it starts at
most one. The [event format](wakes.md#events) is a public interface. `wake
add|run|send|retry|dismiss --json` return `wake`, `new`, `started[]`, `ready`
and `failed`; `wake status --json` returns `wake`, `config`, `last_check`, the counts and
`events[]`; `wake list --json` returns `wakes[]`.

Hydra has no daemon, and installs a timer only for `schedule install` or `add
--install`: one launchd agent, systemd user timer or crontab entry, which
`uninstall` and `remove` take away. A timer file of another project's schedule
is never replaced (`timer_failed`). Unattended scheduling requires an
always-on execution owner outside Hydra: the host timer service starts the
firing process, which owns a `workflow` run or `pool-run` loop until it exits;
a `pool-add` firing only enqueues and its owner is whoever runs `hydra pool
run`. Reboot recovery is opt-in (`--reboot-recovery`: `@reboot`,
`Persistent=true`, `RunAtLoad`) and only starts a new firing of the current
slot; a service restart never replays in-flight work, an interrupted run is
resumed only by an explicit `hydra workflow resume`, and a restarted
coordinator reconciles unknown pool outcomes from evidence instead of
inventing completion. Live cron, systemd and launchd installations are not
qualified by Hydra's own tests; the generated text is.

## TUI protocols and parity

The internal native adapter begins with `HYDRA_TUI<TAB>2`, followed by bounded `H`
head and `R` recovery rows whose fields contain no tabs or newlines. The fleet
overview adapter uses `HYDRA_FLEET_TUI<TAB>3`: `T` host rows carry connection and
freshness fields, `F` rows heads and bounded `O` rows tasks. Two optional
trailing fields of an `F` row say what the agent waits for, `-` or
`<kind> <epoch> <detail>`, and how that can be answered, `-` or `<reply> <key>`. A host
answers an overview with at most 512 tasks: the unfinished ones, then the newest.
`tasks_truncated` says that it left some out, which `fleet attention` reports as
`truncated`; tasks whose evidence expired are only counted (`expired_task_count`). Version-1 fleet fixtures
remain readable. Unsupported protocol
versions fail closed. This adapter is not a general automation API.

The control centre has one reader of the local snapshot: `hydra-tui` reads the
state v2 records in its own process, writes them as the rows above and parses
those, at every start (`hydra tui`, bare `hydra` and `hydra fleet tui` alike).
The shell reader `hydra tui --data` and the helper option `--store`, which chose
between the two readers, were removed: `hydra tui --data` is an unknown option
(exit 2) and `hydra-tui --store` is refused with a message that says so (exit
2). `hydra-tui --hydra PATH --data` prints the read, and `make test-parity`
(`tests/test_tui_store_rows.sh`) requires it to equal, byte for byte, the rows
recorded in `tests/fixtures/tui/store-rows` for records of every kind; those
rows were written from the shell reader while the two readers agreed. Three facts
are not in the store. Live sessions come from one `tmux list-sessions` per refresh;
its answer also carries each session's window activity times, which the snapshot
rows do not use and the activity observer does (see `activity.changed`).
Uncommitted-file counts come from `git --no-optional-locks status --short`, for the
one count that is on screen: the head Work shows. The other heads keep the count they
had, or none (`-`, "not counted yet"), and are read at once when they are selected.
The worktree on screen is read again at the next refresh when its index or `HEAD`, its
head's records, or the output of its terminal changed, while a `hydra exec` run is at
work, for a headless head at every refresh, and after `ctrl+r` or any action. When none of
these shows anything done it is read at every third refresh, so a change made silently
from outside (a file saved in an editor) can take about six seconds to show.
`--data` counts every head's files. Leftover
worktrees are described by the private `hydra tui --orphan-rows`, which prints only
those `R` rows and is run only while a `head_<id>` directory under the project's
worktree root has no head record. A refresh whose commands do not answer within
ten seconds keeps the last good snapshot, marked `state read timed out`; a CLI
that fails does not fail the snapshot. The helper also answers
the workflow projection and the workspace links itself when the project records no
run, keeps the workspace links while no run was added or removed and no recorded
graph changed, and keeps the workflow projection while every run has ended and its
state, step and retirement records are unchanged (asking again every 30 seconds
regardless); a run that has not ended is read at every refresh.

Version-2 `H` rows may add a trailing terminal mode (`interactive` or
`headless`) and, after it, the agent exit status (one to three digits, or `-`)
read from the current instance's `agent-exit` record (see the launcher in
[Process, install, and platform contracts](#process-install-and-platform-contracts));
`-` stands for no record or one not of its form. A third trailing field is what the
agent waits for, `<kind> <epoch> <detail>` from the instance's `waiting` record, or
`-`. A fourth is how `hydra reply` can answer that and the key of its wait ID,
`<reply> <key>`, or `-`. Readers accept rows without these fields. `hydra tui` reads both streams and
composes one model: local heads first, then remote heads, with the hosts and
remote tasks of the latest remote observation. `hydra tui --remote-data`
(internal) is the remote source: the fleet visual stream when the optional
helper and at least one registered remote alias exist, an empty
`HYDRA_FLEET_TUI<TAB>3` stream when no alias is registered, and that stream plus
an `R` `fleet-unavailable` recovery row when aliases exist but the helper is not
built. `--now` (also `fleet tui-visual-data --now`) waits for every host; without it a
host that was off or slow the last time is asked by a detached process bounded by the
request deadline, and its row comes from the private record
`$HYDRA_HOME/fleet/standing/ALIAS.json` (schema 1). That record is only a cache: it
is bound to the alias's destination, and it may be deleted at any time.
A receiver that advertises the capability `refresh` answers the read-only request
`{"protocol":1,"action":"refresh","known":DIGEST?}` with `fleet-refresh` data
`{handshake, listed, observed, digest, receiver_observed_at, changed:true}`: its versions
and capabilities (without `tmux`), the answer to `list` without `admission`, and the answer
to `overview`. `digest` is the SHA-256 of the first three with every
`receiver_observed_at` at 0; when it equals `known` the data is only
`{digest, receiver_observed_at, changed:false}`. The requester judges `handshake` like any
other, takes the host key from its own SSH client only, and keeps the answer in the private
`$HYDRA_HOME/fleet/standing/ALIAS.answer` (schema 1). Any other answer, as from an older
Hydra put in place there, makes it ask `list` and `overview` again in the same refresh.
The composed model keeps a host that stops answering (`T` state `failed`, or
connection `unreachable`)
with the heads and tasks of its previous observation marked retained, with the
age of that observation; retained, stale or unknown observations are displayed
as such and never authorize `fleet attach`, `fleet cancel` or `fleet task`.
`hydra fleet tui` (compatibility) opens the same control centre with the location
filter set to remote and reads the helper's own `tui-visual-data` and
`attention-data` streams. `hydra tui --location all|local|remote|HOST` sets the
filter; `--headless-fixture FILE --remote-fixture FILE` composes two fixtures. The workflow projection (`workflow
tui-data`) is internal protocol `HYDRA_WORKFLOW_TUI<TAB>2`: version 1 `W` and `N`
fields keep their positions and gain trailing fields (run kind, planning branch,
created and completed times, accepted digest prefix; step role, head, profile,
started and completed times), with `E` agent receipt summaries and `R` rows for
heads a run's spawn steps created (class `result` for the `result-head`, otherwise
worker, verifier or run, and retirement). Version-1
workflow fixtures remain readable. `hydra tui --head-output <branch>` is a private,
bounded, read-only text view of the step running (or last run) on a headless head.

The onboarding view (the Onboarding page of Hosts, `]` or `O`, since 3.0.0) reads CLI envelopes only:
`fleet-discovery` (candidate schema 1, with `sources[]`), `fleet-enrollment-review`,
`fleet-enrollment-status` and `fleet-enrollment`, parsed within the CLI's own
bounds (100 candidates and records, four sources, 100 intent hosts). `hydra tui
--onboarding-home` (internal) creates `$HYDRA_HOME/fleet/onboarding` owner-only
and prints its path; the view writes there only through `fleet qualify
--progress DIR/qualification-N.json` and `fleet enroll review --output
DIR/intent-N.json`. The only mutation it runs is exactly `hydra fleet enroll apply
--input INTENT --confirm DIGEST --json` for the intent and digest displayed,
after a confirmation dialog that names the intent's full digest and that exact
command and defaults to Cancel (3.0.0 asked for at least 12 leading digest
characters to be typed). Headless,
`hydra-tui --headless-fixture FILE --onboarding-fixture ENVELOPE
[--onboarding-intent ENVELOPE] [--onboarding-screen
list|detail|changes|intent|select|review]` renders recorded envelopes, and
`--onboarding-dump` prints the model as `HYDRA_ONBOARDING<TAB>1`, then
`C<TAB>candidate_id<TAB>target<TAB>status<TAB>typed<TAB>source<TAB>platform<TAB>alias<TAB>apply_status`
per candidate (`-` without an intent row), `N<TAB>name<TAB>target<TAB>reason<TAB>conflicting|revoked<TAB>source`
per reported record and `END<TAB>count`. Typed states are `new`, `qualified`,
`failed`, `conflicting`, `revoked`, `reviewed`, `unknown` and `enrolled`; they
are a display of the CLI's statuses, not new state. This dump is a test
projection, not an automation API.

Plain `hydra tui` runs the native control centre and has no fallback interface.
Without a qualified `hydra-tui` helper it prints how to obtain one and exits 1;
an unexpected helper exit status is reported on one line and returned after the
terminal is restored. An option `hydra tui` does not know, such as the `--basic`
and `--native` of earlier releases, is a usage error (exit 2).
`hydra tui --capabilities --json` keeps its fields and reports
`"fallback_mode":"none"` and `"basic":false`. The control centre has five
screens, Work, Inbox, Hosts, Stats and Settings; `hydra tui --view
work|inbox|hosts|stats|settings` opens one, and `--view detail` and `--view overview` open Work on its Details
and Run page. The view names of earlier releases that only stood for one of
these (`heads`, `workspace`, `coordination`, `workflows`, `attention`,
`recovery`, `statistics`) are refused (exit 2) with the name to use, as in
`hydra-tui: --view heads was removed; use --view work`; any other name is refused
with the list of names. Settings reads the private `hydra tui --settings-data`
(tab-separated rows between `HYDRA_SETTINGS<TAB>1` and `END`, not an automation
API) and changes a setting only through the public command for it. Keys files (`HYDRA_TUI_KEYS`, `$HYDRA_HOME/tui/keys.conf`)
keep the action names of the current table. A line that names an action of an
earlier release that no longer exists (the ones `--print-keys` marked "no longer
used": `statistics.page`, `workspace.attach`, `heads.attach`, `remote.approve`,
`views.next`, `view.5` to `view.9`, `view.cycle` and the like) is refused with
the action that does its job now, as in `line 12: statistics.page was removed;
use statistics.page-previous and statistics.page-next (and 3 more removed
actions; --print-keys lists the current ones)`; the file's other lines apply.
The old screen letters (`view.workspace`, `view.attention`, `view.hosts`,
`view.stats`) are gone too. Native mutations execute
the public shell CLI with explicit argv and never write Hydra state directly. Native
attention consumes `hydra tui --attention-data` (internal), which merges `workflow
attention-data` with `fleet attention-data` (when remote aliases are registered)
into one `HYDRA_ATTENTION<TAB>3` stream whose `END` counts the merged items and
whose partial flag is set when either producer failed; `hydra fleet tui` consumes
`fleet attention-data` alone. While Inbox is shown the stream is read at every
refresh, except that a project whose workflow runs have all ended, on a machine
without remote aliases, is read again when a run's records change, on `ctrl+r`, and
every 30 seconds: a mark made in another window can take that long to show. Reading Inbox (screen 2) and its `r` exact review
is read-only client interaction; Inbox's decisions and repairs run the public CLI
with explicit argv after a confirmation dialog, like every native mutation.
Review selection carries the complete attention identity, requested revision, and
identity hash. `review-data` is a bounded framed projection of the public workflow
or Fleet review command; opening a review or supplied reference cannot change
durable state or confer approval. Stale or ambiguous selections remain unavailable
until a fresh exact identity is established. Native UI behavior is covered by the
public CLI and protocol rules in this guide.

The public routes are `hydra workflow attention --json`, `workflow attention-data`,
`fleet attention --json` and `fleet attention-data`, which take no selection, and
`hydra workflow review-data` and `hydra fleet review-data`, the only two that take the
13 positional selection fields (`KIND PROJECT HOST TASK RUN STEP ATTEMPT HEAD
INSTANCE REQUEST BINDING REVISION_SHA256 IDENTITY_SHA256`) and an optional 14th
argument, a bounded JSON array of explicit references (transcript, log or PR
locators). A local reference preview is capped at
4096 bytes; the producer never opens a URL, and in the native review Enter on a web
reference passes its locator to `open` (macOS) or `xdg-open` without reading it.

Attention data is `HYDRA_ATTENTION<TAB>3`: each `ITEM` keeps the 19 version-1
fields and appends a presentation `label` (the workflow name, or `-`; version 2)
and a presentation `detail` (version 3: for a failed check, the IDs of the
requirements it decides, comma separated; for an approval request, the question
it asks, cut with `...`; both bounded to 255 bytes; otherwise `-`). Neither is part of the identity or revision hashes. Readers accept versions
1 to 3. A succeeded step whose data manifest declares no outputs, and whose
receipt names no files, is not a result and produces no item; declared outputs
that do not match their receipt stay explicit `unknown` items.

Kind `failure` (route `workflow-evidence`) is a recorded failure that needs the
user's decision. Reasons: `check_failed` (a failed step that the compiled plan
names as a check's step; the JSON item carries `requirements`), `step_failed`,
`step_recovery_required`, and, for a run in state `failed` or
`recovery-required` with no failed step (for example a rejected delivery),
`run_failed` or `run_recovery_required` with step and attempt `-`. The revision
covers the step and run states, the attempt's exit code, failure class and
completion time, and the checks and requirements. A failure is resolved, and no
longer produced, when its step succeeds or when a later run (by `created-at`) of
the same `workflow-id` from the same planning head succeeds; a run cancelled on
request is the user's own decision and is not a failure. Fleet attention reports
a remote task whose receiver recorded `execution_state` `failed` as kind
`failure`, reason `task_failed`, with its step and attempt when both are valid;
cancelled and `outcome_unknown` tasks are never claimed as failures. A failure's
review has readiness `failed` (`candidate_state` `failed_needs_decision`) and
the plan's result section; a run-level failure is reviewed from the run's own
records.

Seen markers are a per-user client preference, not workflow state. They live in the
`HYDRA_HOME`, so clients sharing one `HYDRA_HOME` share them: marking an item seen in
one marks it seen in the others.
`hydra workflow attention-seen list | mark IDENTITY REVISION | clear IDENTITY`
(64-hex digests) keeps them in `$HYDRA_HOME/attention/seen.tsv`, one
`identity<TAB>revision<TAB>seen-at` row per identity, at most 512 rows (oldest
dropped), replaced atomically under the `attention-seen` lock. Every call prints
`HYDRA_ATTENTION_SEEN<TAB>1`, `SEEN<TAB>identity<TAB>revision` rows and
`END<TAB>count`. A marker matches only its exact revision, so a changed item is
unseen again. Marking an approval seen never approves, rejects or dismisses it;
marking a failure seen never resolves it, and both stay listed and counted as
needing the user.

A review of an item belonging to a compiled plan run adds a read-only `result`
object: the plan name and objective, verdict (`pass` only from the verified
delivery; `pending`, `fail` or `not_verified` otherwise), deliverables with a
bounded text excerpt, requirements with their check state (`pass`, `fail`,
`pending`, `unverified` or `not_reported`), checks with the exact argv, head, exit
code, report evidence and a filtered output summary and log path, steps with
duration, attempts and exec-receipt agent evidence, the worker branch's commits,
files and bounded diff as observed at review time (not sealed with the run), and
the land and cleanup commands. Hydra never runs them. The text projection shows
this first and offers each check log as a local `REF log`. Plan checks of a run
that is not terminal are `pending`; a step without deliverables reports
`inventory_state` and `readiness` `not_applicable`.

`workflow statistics-data` is `HYDRA_STATISTICS<TAB>7`. Schema 4 added
`U<TAB>run<TAB>step<TAB>profile<TAB>executable-version<TAB>model<TAB>effort<TAB>tokens-in<TAB>tokens-cached<TAB>tokens-out<TAB>cost-microusd`
after a run's `S` rows, one per listed step with an exec receipt; `-` is unknown,
never zero. Schema 5 (3.0.0) adds
`T<TAB>run<TAB>step<TAB>host<TAB>transport<TAB>placement<TAB>generation<TAB>state<TAB>wall-seconds<TAB>cpu-microseconds<TAB>peak-rss-bytes<TAB>transport-calls<TAB>transport-bytes<TAB>reason`,
one per listed step whose latest attempt was dispatched as a remote task, read
only from the records the fleet protocol wrote (`tasks.json` destination,
`attempt-N/remote/receipt.json` and `observation.json`, the receipt runtime's
[telemetry block 1](FLEET.md#task-telemetry), `transport-metrics.json`, and
`$HYDRA_HOME/fleet/placements/TASK_ID/placement.json`): `host` is the alias or
`local`, `transport` is `ssh` or `local`, `placement` is `auto` only when a
digest-valid placement record says so and otherwise `pinned` (a workflow binding
pins its destination), `generation` is the receipt's `assignment_generation`, else
the placement record's generation, else `-`, `state` is the receiver's runtime
state, CPU is user plus system time, transport bytes are request plus response
bytes of a complete transport record, and `reason` is `no_telemetry_block`,
`receipt_unverified`, the owner's `field=reason` list for fields it could not
measure, or `-`. A step with a remote exec receipt collected in `result.json`
also gets a `U` row when it has no local one.

One `hydra-fleet` process reads the rows of the runs. A field whose file is
missing, a link, unreadable, longer than 255 bytes or holds a tab or carriage
return is `-`; the other fields and runs are still there. A feed without a `Z` row
is not whole. Without `hydra-fleet` the feed has an `X` row that says so, no runs,
and the sessions.

Schema 6 adds, after the runs, one row per head session of the project and a
fourth field on the closing row, `Z<TAB>runs<TAB>steps<TAB>sessions`. Schema 5
was released in 3.0.0 with the `T` rows and a three-field `Z` row; a schema 5
reader refuses `H` rows and the four-field `Z`, so the feed that carries both is
schema 6. Readers accept schemas 2 to 7, and an earlier feed reads as it did.

Schema 7 adds, after the `H` rows, the tokens of the sessions that have any on
record: `K<TAB>instance<TAB>days-ago<TAB>tokens-in<TAB>tokens-cached<TAB>tokens-out`.
Days ago `-` is the session's sum, `0` to `13` its part in that 24-hour period
before the feed was made; input includes the cached part. A session without a
`K` row has no tokens on record, which is not zero. The rows come from
`projects/<project>/usage/<instance>.<agent-session>`, one file per session of
the agent with `D<TAB>hour<TAB>in<TAB>cached<TAB>out` lines, written again from
the agent's own session files each time a turn ends. `$HYDRA_HOME/limits/claude`
and `codex` hold `L<TAB>observed<TAB>window-minutes<TAB>percent<TAB>resets`,
the account limits the agent last reported. All times are epoch seconds.

A head session is one instance of a head: it starts at `lifecycle.started` or
`lifecycle.resumed` and ends at `lifecycle.torn-down`, or when a resume
supersedes it. `hydra cleanup`, which marks a head whose tmux session is gone
`stopped`, appends `lifecycle.torn-down` with payload `{"reconciled":true}`
for its instance, so that session ends when it was found ended. Its row is
`H<TAB>head<TAB>instance<TAB>branch<TAB>profile<TAB>terminal<TAB>state<TAB>started<TAB>ended<TAB>outcome<TAB>active<TAB>quiet<TAB>unobserved<TAB>reported`:
`terminal` is `interactive` or `headless`, `state` is `open`, `ended` or
`superseded`, `started` and `ended` are epochs, `outcome` is the declared
outcome, and the last four are seconds. `-` is unknown, never zero. Within the
session (up to the sample time while it is open), `reported` seconds are those
for which an adapter reported `running` (counted as active) or `idle` (quiet)
through `hydra adapter ingest`: they are exact, need no observer and override
inferred activity until the instance's next observation. Otherwise time is
active or quiet only where an observer was watching and an `activity.changed`
state was in force; all other time is `unobserved`. A session nobody observed
has `-` for active and quiet, and one that began before the coverage history
(`unknown-before`), or whose start is no longer in the log, has `-` for all four.
A branch name longer than 120 bytes is shortened.

Rows are newest first (by start, then instance) and bounded: at most 256
sessions (the newest; an `X` warning row says so when there are more). A
finished session is read from its summary; any other is derived from its
head's `events/events.jsonl`, unexpired archives and instance activity logs,
starting from its session checkpoint, for at most 512 heads. Symbolic links are
not followed, torn and malformed lines are discarded, and an event file over
8 MiB is skipped with an `X` row. The feed only reads Hydra state. What a head's
events older than 120 seconds add up to is also kept as a disposable checkpoint
under `$HYDRA_HOME/cache/sessions/<project>/` (private, replaced atomically,
ignored when it does not validate), so polling interprets only newer events.

A session summary, `projects/<project>/sessions/<instance>` (private, written
beside and renamed over), is `HYDRA_SESSION_SUMMARY<TAB>1` followed by one
`key<TAB>value` line each for `head`, `instance`, `branch`, `profile`,
`terminal`, `state` (`ended` or `superseded`), `started`, `ended`, `outcome`,
`active`, `quiet`, `unobserved`, `reported` (the row's fields, `-` where
unknown), `coverage` (`observed` when active and quiet are known,
`unobserved` when nobody observed the session, `unknown` when its times are
not known) and `summarised` (epoch). The feed prints it as the session's row,
so the row is the same whether or not the session's events still exist and
does not change when coverage history later moves past the session; an outcome
declared after the summary is written is copied into it. A summary is written
by the pass described next once the session has ended and its coverage can no
longer change: when the newest coverage interval reaches past the session's
end, or its last report is more than 45 seconds old. Teardown therefore
summarises at once when nobody is watching, and otherwise a later pass does. Sessions that ended
before summaries existed are derived from their events and are summarised by
the next pass over their head. A session checkpoint,
`heads/<head>/instances/<instance>/session-checkpoint`, holds what an
unfinished session's events add up to through a head event and an activity
event (`HYDRA_SESSION_CHECKPOINT<TAB>2<TAB>head-sequence`, one row, `Z<TAB>1`);
activity older than 3600 seconds is folded into it. Once a summary or
checkpoint is in place, the activity events it covers are removed from the
instance's activity log; lifecycle events are never removed by this. A
session whose checkpoint is unreadable or missing while its activity log has
lost events has `-` for all four times and an `X` row, never a partial count.

The pass, for one head, runs under the head's activity lock and then its event
lock, so no recorder or event writer appends meanwhile. It runs after
`lifecycle.torn-down` (teardown and `hydra cleanup`), after a resume, after
`hydra events retain` (not `--dry-run`), and from the observer's recorder as
described for `activity.changed`. It never runs on the control centre's refresh
path. A head with an event file over 8 MiB is not summarised. A realistic
observed head therefore keeps about an hour of activity (35 events, 15 KB) in
its live log instead of 14 KB per hour of its life, and its event log holds
only lifecycle events.

At most 4096 summaries are read, the most recently written first; when there
are more an `X` row says so, and the sessions not read are not derived again
from what is left of their events. A malformed summary is skipped with an `X`
row. Summaries are kept with the project, not the head: `hydra kill` keeps
head history (`desired-state=stopped`), no `hydra gc` policy removes head or
project state (they remove worktrees, context packs and integration archives),
and a summary stays countable even if a head's state directory is deleted by
hand. Hydra does not prune summaries; each is a few hundred bytes per finished
session and goes only with the project's state.

`workflow statistics-json` and `statistics-compare` export schema 1 for a schema
2 feed, 2 for schemas 3 and 4, 3 for schema 5, 4 for schema 6 and 5 for schema 7; a comparison
uses the newer of its two feeds. Schema 3 is additive: `filter`
gains `location` (`""`, `local`, `remote` or a host alias; a run is remote when any
recorded step ran as a remote task), `remote` keeps its scalar keys and fills
`transfer_bytes`, `cpu_seconds` and `memory_bytes` only when every remote step in
scope reported them (`state` `unavailable`, `unknown`, `partial` or `known`), and
two sections are added. `cohorts` groups the scope's steps by `location`, `host`,
`placement`, `generation` and `provider` (at most 32 cohorts per grouping;
`truncated` is `true` once that capacity is full, and steps of further cohorts
are then not listed); each cohort carries runs, steps, succeeded and failed counts, a duration
measurement, `remote_steps`, `telemetry_steps`, five telemetry measurements
(`wall_seconds`, `cpu_microseconds`, `peak_rss_bytes` as a maximum,
`transport_calls`, `transport_bytes`), four usage measurements, `unmeasured_steps`
and the first recorded `unmeasured_reason`. `telemetry` names the contract
(`fleet task telemetry 1`, `measured_by` `task_owner`, `scope`
`execution_phase`), counts local, remote and telemetry-carrying steps, repeats the
five measurements for the whole scope and lists what is not measured and why.
Every measurement is `{state, eligible, known, sum|max}` and carries a number only
when every eligible step reported it; a partly reported measurement is `null`
with `state` `partial`, never a sum that silently omits steps. Older readers skip
the new sections.

Export schema 4 (schema 6 feeds) is the schema 3 document plus `sessions` with `count`, `open`, `undated`,
`length_seconds`, `active_seconds`, `quiet_seconds`, `unobserved_seconds` and
`reported_seconds` (each with `state`, `eligible`, `known` and `sum`, `null`
when nothing is known), `observed_fraction`, `quiet_fraction_of_observed`,
`started_daily` (seven 24-hour buckets) and
`inference` (`source` `tmux`, `confidence` `inferred`). Earlier feeds export
exactly as before.

Export schema 5 (schema 7 feeds) adds `tokens_in`, `tokens_cached` and
`tokens_out` to `sessions`, in the same form as its other sums. Cost of
interactive sessions is not collected.

## Process, install, and platform contracts

Startup and agent launch target `session:0.0`. Broadcast automatically selects only
a recognized shell pane; `--force` or `--pane` is required to target anything else.
An interactive head's `HYDRA_PROJECT_ID`, `HYDRA_HEAD_ID`, `HYDRA_INSTANCE_ID`,
`HYDRA_BRANCH`, `HYDRA_WORKTREE`, `HYDRA_STATE_DIR`, and `HYDRA_TASK_FILE` are
delivered through the tmux session environment and a per-instance launcher that
`session:0.0` runs; the launcher starts the agent by the absolute executable path
recorded in provenance and then hands the pane to the interactive shell. When it
starts the agent the launcher removes the instance's
`heads/<head>/instances/<instance>/agent-exit`; when the agent exits it writes
that file, one line `<status> <epoch>` (the agent's exit status and the time in
seconds), to an adjacent temporary file and renames it into place, before
printing its exit line in the pane. A resume starts a new instance and so a new
record. The file is an observation for the control centre, not observed status:
it does not change `observed-status`, completion or liveness. Bootstrap
exports and the agent launch are never typed into the shell or its history; only
configured startup and YAML pane commands, and an agent launch that must follow
them, remain typed keys. `hydra provenance` exposes the exact identity, paths, and
launcher.

Source and prefix installs provide `bin/hydra`, `lib/hydra/*.sh`, and an optional
qualified `hydra-tui`. Core shell operation requires POSIX `sh` and Git on supported
macOS and Linux systems. tmux 3.0 or newer is required only for interactive
terminal operations (interactive spawn and resume, attach, switch, broadcast,
dashboard, TUI, and workflow steps that request a terminal); headless heads, exec,
workflows, remote tasks, bootstrap, install, and doctor run without it. A tmux on
PATH that cannot report a version is unusable, never "old enough". The root README
lists supported tools; [Execution hosts without tmux](FLEET.md#execution-hosts-without-tmux) describes the
reproducible execution-without-tmux cases.

## Fleet coordination (since v2.1.0)

[Fleet protocol 1](FLEET.md) is an optional C/OpenSSH coordinator. Its one-request
stdin JSON boundary negotiates capabilities before mutations, transports argv
without shell interpolation, and delegates head/workflow mutations to the local
shell CLI. Fleet's alias, package, and inert bundle stores are distinct from live
state v2. Lost mutation responses never cause automatic replay.

Install package schema 1 carries `bin/hydra`, `lib/hydra/*.sh`, the fleet helper
and licenses, bound by the package SHA-256, and installs only into one exact prefix
(default `~/.local/share/hydra/fleet/DIGEST`); an existing prefix is verified, never
overwritten, and the staged shell and handshake must report exactly the helper's
version. Since 2.9.0 an optional `platform` (`{"os":"linux"|"darwin","arch":
"x86_64"|"aarch64"}`) makes bootstrap refuse a different remote `uname` before the
package helper runs, and the installer refuses it again; packages without it still
install. Release helpers `hydra-fleet-X.Y.Z-linux-{x86_64,aarch64}` are static,
reproducibly built, and pinned in `release/fleet-assets.tsv`, installed as
`share/hydra/fleet-assets.tsv`; that local table is the only trust anchor for
provisioning downloads. Helpers from `--binary` or the local build are labelled
unpinned in the reviewed plan.

Guided remote setup (since 2.9.0) keeps private per-NAME state in
`$HYDRA_HOME/fleet/setup/NAME.json`; `status`, `list` and `remove` are reserved names.
Every `remote-setup*`/`remote-*` step envelope adds `data.setup_schema` 1,
`data.steps[]` (`{id, status, detail}`, plus `error{code,message}` while an
installer or sign-in that ran on a terminal is `failed` or `outcome_unknown`) and
`data.next` (`{step, argv, approval_sha256}` or null). `remote-setup-list` returns
`data.setups[]` of `{name, destination, ssh_config, status, remote_changed,
complete, next}` (`status` is the first unfinished step's status, `done`, or
`unreadable` with `error`), read without locks. `remote-setup-remove` deletes the
local record after a `remove` plan is approved (`{removed, name, destination,
record, summary, remote_left[], local_left[]}`); it never contacts the remote and
fails with `setup_busy` or `setup_complete`. A step whose SSH connection failed
adds OpenSSH's own reason as `data.ssh_error`. Since 3.0.0 (additive), when the
provision step recorded a Hydra version other than the running one, envelopes add
`data.upgrade` and list rows `upgrade`: `{from_version, to_version, relation
older|newer|different, previous_hydra, previous_prefix|null, summary}`; while the
step is finished it is reported as the view-only status `upgrade_available`
(never persisted), so `complete` is false and `next` names `remote provision`.
That provision plan adds `upgrade` (`{from_version, to_version, previous_hydra,
previous_prefix, previous_install, alias?{name, old_hydra, new_hydra, when}}`),
which the provision step detail keeps; after the exact-version handshake the
verify step reruns and the alias's `hydra` switches to `alias.new_hydra`.
`remote-preflight` requirements are `{name, status, blocking,
detail}` with an optional `suggestion` (an example command; Hydra never runs it).
Plans are `remote-setup-plan` schema 1 approved by their SHA-256; exit statuses
are 0, 1, 3 (approval required), 4 (outcome unknown) and 128+n. Since 3.0.0,
`remote setup DEST` with one argument names a new setup after DEST's host when
DEST is not a name, and binds a name without setup state or alias to itself
(previously `invalid_input` and `setup_not_started`); a name with state resumes
it unchanged. An `install_agent` step whose probed executable lies directly in
one of the approved plan's `expected_dirs` (`~` being preflight's `home`) records
that location itself: its detail has `recorded: true` and the envelope no
`next` for `agents NAME --record` (previously a terminal question, or that
`next`, for every off-PATH location). Unreleased (additive): a `project` step follows
`alias` in setups that chose one (`remote setup --project DIR`, `remote project NAME`,
envelope `remote-project`; `remote project NAME --skip` turns a waiting or failed one into
`skipped` without contacting the host). Its plan is `{host, repository, branch, commit, path, method
clone|send, origin?, changes, stays, notes[]?}`; once the step is done, envelopes add
`data.project` `{repository, path, branch, commit, hydra_config}`. Error codes:
`project_invalid`, `project_exists`, `project_too_large`, `project_failed`.

Host discovery (`fleet discover|qualify`) returns candidate schema 1:
`data.{candidate_schema_version, observed_at, required_capability, partial_failure,
revoked_count, candidates[]}` where a candidate carries `candidate_id` (`cand_` plus
hex of the exact target), `target`, `deduplication`, `sources[]` (`{kind, locator,
name, observed_at, age_seconds, freshness, labels}`, plus `scope` and `client` for
snapshot and live sources), `resolution`, `qualification`, `qualified_at` and
`status` (`discovered`, `resolution_failed`, `not_qualified`, `compatible`,
`qualification_failed` or `revoked`, the last with `revocation`). Inventories are
schema 1 (`{schema_version, observed_at, hosts[{name, target, labels}]}`) or schema
2 with a closed `source_snapshot` (`kind` `mdns|vpn|cloud-tags|config-management`,
`locator`, `scope`, `observed_at`, `freshness`, up to 100 `records`). Since 3.0.0,
`--source KIND[:LOCATOR]` (`ssh-config`, `ansible-inventory`, `dns-sd`; at most four,
each acquired once per invocation within `--timeout`, 1 MiB and 100 records) adds
`data.sources[]`: `{kind, locator, scope, client, source_id, status
acquired|partial|unavailable|revoked, reason, observed_at, bytes, record_count,
credentials_omitted, skipped[{name, reason}], cache {observed_at, age_seconds,
record_count, status}|null, diff {diff_schema_version 1, first_observation,
added_count, removed_count, changed_count, conflicting_count, conflicting[{name,
target, reason duplicate_name|duplicate_target|target_reassigned}], and with --diff
added[], removed[], changed[{name, previous_target, target, previous_labels,
labels}]}, revoked[{name, target, revocation}]}` and `data.diff_requested`. An
unavailable or revoked source fails the command with `source_unavailable` or
`revoked` while retaining every report. Each source's previous acquisition is a
private snapshot `{schema_version 1, kind "fleet-discovery-source-snapshot", source,
status, observed_at, records}` under `$HYDRA_HOME/fleet/discovery/sources/`, keyed by
the SHA-256 of `KIND:LOCATOR`; qualification progress binds `sources[{kind, locator,
records_sha256}]`. A `host_key_changed` qualification adds `error.host_key`
(`presented_fingerprint`, `key_type`, `known_hosts`, `known_hosts_line`,
`observation`, `observed_at`, `recorded[{fingerprint, source}]`, `acceptance`);
an enrollment apply row with that status adds `host_key {reviewed_fingerprint,
reviewed_source, presented_fingerprint, observation, acceptance,
presented_key_revoked?}`. Enrollment intent schema 2 and progress schema 1 are
unchanged; a row may now have status `revoked` with `revocation`.
`fleet enroll status --input INTENT` (since 3.0.0, additive, read-only: no
connection, no apply lock, no write) returns `fleet-enrollment-status` with
`data.{enrollment_status_schema 1, intent_sha256, intent, reviewed_at,
progress_recorded, progress (path)|null, partial_failure|null, hosts[]}`. Each
host keeps the intent's `alias, candidate_id, target, principal, project,
fingerprint, required_capability, package_sha256, prefix, ssh_config` in intent
order, adds the recorded progress row's `operation_id, status, phase, host_key,
revocation` and `attempted`; a host never attempted is `{operation_id
"DIGEST:ALIAS", status "not_started", phase "preflight", attempted false}`, and a
host not `enrolled` whose binding has since been revoked reads `revoked` with
`revocation`, as apply would mark it before any connection. A recorded
`outcome_unknown` is reported as recorded, never resolved by reading. Failures:
`invalid_input` (any option besides `--input`), `invalid_intent` (not a complete
schema-2 intent whose digest verifies) and `state_unavailable` (progress
unreadable or bound to another digest). `enroll` also accepts `--json`, as
`discover` does; output is always the envelope.

Revocation (`fleet revoke SCOPE ID --reason TEXT`, since 3.0.0) writes one private
record `{schema_version 1, kind "fleet-revocation", scope candidate|source|
transport|package|project, id, requested_id?, reason, revoked_at, revoked_by {user,
uid, host}, superseded, effect}` at `$HYDRA_HOME/fleet/revocations/SCOPE/<sha256 of
id>.json` (0600 inside 0700 directories, never replaced; a repeat fails with
`already_revoked`). Identities are canonical: a candidate target becomes its
`cand_` ID, a source is `KIND:LOCATOR`, a transport is the alias name, a package its
64-hex digest, a project its absolute path. `superseded` retains the alias record
(with `target`, `principal`, `project`, `accepted_host_key`), the candidate target,
the source's cached snapshot summary, or the aliases mapped to a project. For an alias
it also has `same_key_aliases` (other unrevoked aliases with the same key) and, when no
key was recorded, `warning`. `remote add` returns `data.accepted_host_key` when it saw
the key; while any alias is revoked, enrolling a host whose key cannot be seen fails with
`host_key_unknown`.
`fleet-revoke-list` returns `data.{revocation_schema_version 1, count,
revocations[]}`. Blocked operations fail with code `revoked` and `data` holding the
record's `{scope, id, reason, revoked_at, revoked_by}`; `fleet list` reports a
revoked alias as a row with that error. A record that exists but cannot be used (not
a regular file, not 0600 and owned by the user, or not valid) blocks like the decision
it may hold: it is listed, and returned as `data`, as `{scope, id, reason, unreadable:
true, record: PATH}`, with `id` null in the list. Revocation records are decisions, not
remote state: they cancel nothing, uninstall nothing and never modify
`known_hosts` or an alias record.

Task package schema 1 binds an
exact Git bundle, selected inputs, work, destination, completion policy, and limits
for local preparation and validation. Task protocol 1 advertises `task-accept`
and `task-status`: receiver-owned receipts and pending launch intent are published
durably, and keys deduplicate across projects in one receiving-host state directory.
`task-start` adds an explicitly authorized detached owner, permanent launch claim,
and existing shell exec/workflow attempt identity. Loss of the owner is unknown,
never permission to replay. `task-cancel` records cancellation independently from
transport acknowledgment; `task-logs` returns bounded byte ranges from owner or
recorded worker streams with stable run/step/attempt selectors. Cancellation
confirmation is scoped to managed commands; missing owner evidence stays unknown.
`task-result` returns an immutable receiver-completion snapshot with checksummed
artifacts/evidence and an exact source/result Git bundle. Both endpoints validate
the result envelope before use; downloads never recapture changed worktrees.
A receiver advertises `tmux` only when a working tmux 3.x answers `tmux -V` and
always advertises `execution-headless`; a task requiring `tmux` on a receiver
without it is refused before acceptance with `capability_unavailable`, and a
compiled plan admits only `exec` plus `execution-headless` recipes
(`invalid_task_policy`). A workflow task step whose first submission is refused
with a final receiver code (`capability_unavailable`, `unmapped_project`,
`submission_conflict`, `missing_dependency`, `placement_mismatch`) records that
code in its `remote-response.json` and fails instead of waiting for
reconciliation; transport failures still wait. Alias records may bind an OpenSSH
client configuration (`remote add --ssh-config`, or a finished guided setup), and
recorded workflow destinations carry `ssh_config` and `principal` when bound. An alias
record with `"separate_connections": true` (`remote add --no-multiplex`) logs in for
every call; otherwise its calls share one SSH connection. The field is absent by default
and is not part of a recorded destination.
Collection installs verified snapshots beneath the common Git directory and uses
compare-and-set direct refs under `refs/hydra/tasks/collection_ID/`. Repeated
collection preserves checkout/index/ordinary refs; changed private bindings fail.
`integrate task:collection_ID` consumes successful clean commits through the existing
local gate, approval, and promotion flow without restoring remote live state.
Fleet stdin rejects embedded NUL bytes
and input beyond its 8 MiB bound instead of accepting a truncated JSON prefix.

Automatic placement (since 3.0.0, [FLEET.md](FLEET.md#automatic-placement)) adds
to task protocol 1, additively: receivers advertise `task-withdraw`; a `submit`,
`start` or `resume` request may carry `assignment_generation` (integer
1..1000000), which acceptance records as `assignment_generation` (1 when absent)
and which a later request must match (`stale_generation`); the `withdraw`
operation moves an accepted task without a launch claim to the durable runtime
state `withdrawn` (refusing work with a launch claim, whatever its state and
whether or not its owner still runs, with `execution_owned`, and other
unlaunched states with `invalid_state`), after which start and resume fail
with `withdrawn`; spec capabilities `role.NAME` are recorded placement classes and `platform.OS-ARCH`
must equal the receiver's handshake platform. `fleet task submit --placement
auto|HOST [--separate-from TASK_ID]` and `fleet placement explain|replay|
withdraw TASK_ID`, `drain|undrain HOST` and `policy` are the submitter surface.
`fleet-placement` schema 1 is the digest-sealed record at
`$HYDRA_HOME/fleet/placements/TASK_ID/placement.json`: `{schema_version, task_id,
submission_key, mode: auto|explicit, prepared_spec_sha256, prepared_host, inputs
{project, work_kind, task_class, required_labels[], required_labels_key,
adapter_capabilities[], platform, disk_bytes_required}, policy {policy_version,
max_observation_age_seconds, max_queued, validator_reserve_slots}, generation,
assigned_host, reservation: none|accepted|refused|unknown|withdrawn,
bound_spec_sha256, generations[] {generation, host, reservation,
bound_spec_sha256, withdrawal: null|{state: requested|confirmed|unknown|refused,
code?, requested_at, confirmed_at?}, rounds[] {decided_at, mode, excluded_hosts[],
separation_hosts[], observations[], candidates[] {host, eligible, reasons[],
observation_age_seconds, score {capacity, reserved, queued, class_reserved,
load_milli}|null, estimates {schema_version: 1, queue_delay_seconds,
measured_duration_seconds, transfer_cost_bytes, used_in_ranking: false}, rank},
decision {host|null, reason: ranked|explicit|no_eligible_host, policy_version},
attempts[] {host, outcome: in_flight|accepted|refused|unknown|error, code?,
receiver_record, requested_at, spec_sha256, task_state?}}}, sha256}`. `fleet
placement replay` re-derives every automatic round's candidates and decision from
its recorded observations, excluded and separation hosts, `decided_at` and the
recorded policy and reports `identical: true` or `replay_mismatch`. Successful
`--placement` submissions add `data.placement {task_id, generation,
assigned_host, reservation, bound_spec_sha256, mode, record_directory}`. Each attempt
is written before its request leaves, as `in_flight` with `receiver_record: true`,
its host assigned and the reservation `unknown`; the reply replaces them. Result
collection refuses a snapshot whose receipt generation or host differs from the
record (`stale_generation`). The fence covers Hydra's records only: external side
effects need their own idempotency contract, and no deadline or lease expiry
authorizes duplicate execution. The policy file is
`$HYDRA_HOME/fleet/placement-policy.json` (closed schema, integer knobs; an invalid
file fails every automatic submission with `policy_invalid`).

## Durable state, trust, and execution boundaries

State v2 is project-scoped beneath `$HYDRA_HOME/state/v2`. Records are replaced
atomically under locks; malformed, linked, oversized, or partially written records
fail closed. Identity, branch, worktree, instance, and profile bindings are checked
on resume and collection. A missing owner, stale observation, timeout, or lost
transport is an unknown outcome and never authorizes replay. Release or cancellation
of a reservation requires confirmed termination and is scoped to the owning task.

Hydra creates its own state, lock, run, cache, and evidence entries beneath
`$HYDRA_HOME` and the repository's `<git-common-dir>/hydra` without group or other
write permission, whatever the caller's umask (such as Ubuntu's default `002`).
Readers still refuse group- or other-writable and foreign-owned state; the checks
are never relaxed. Worktrees, agents, hooks, tmux sessions, and the commands run by
exec, gate, and workflow steps keep the caller's umask; outputs a step writes into
its run record are made private when the step ends. `hydra doctor` reports writable
state. `hydra doctor --fix-permissions` removes group and other write from the
current user's own regular files and directories only, never follows symbolic
links, and reports foreign-owned or special entries without changing them.

Repository-controlled configuration is inert until `hydra init --trust` records an
approval. Trust covers regular files and symlink-safe paths under `.hydra`; linked,
special, or changed configuration invalidates the approval. Submitted workflows use
the restricted YAML subset, explicit argv, declared inputs/outputs, and exact
digests. Shell strings require both `allow_shell: true` and a current trust decision.

Review and landing run Git without configuration injected through the
environment: `hydra review`, `hydra diff`, `hydra plan review`, `hydra
workflow review`, `hydra workflow review-data`, `hydra land` and the native
review commands (`workflow-review`, `workflow-review-data`, `fleet review`,
`fleet review-data`, the plan result review) remove `GIT_CONFIG_COUNT` with
its `GIT_CONFIG_KEY_<n>`/`GIT_CONFIG_VALUE_<n>` pairs and
`GIT_CONFIG_PARAMETERS` from their own environment first, so the repository's,
the user's and the system's Git configuration apply and the injected values
neither change their output nor make them refuse. Earlier releases refused
review with `git_environment_redirect` when either variable was set. Repository
and configuration-file redirects (`GIT_DIR`, `GIT_WORK_TREE`,
`GIT_COMMON_DIR`, `GIT_INDEX_FILE`, `GIT_OBJECT_DIRECTORY`,
`GIT_ALTERNATE_OBJECT_DIRECTORIES`, `GIT_SHALLOW_FILE`, `GIT_GRAFT_FILE`,
`GIT_CONFIG`, `GIT_CONFIG_SYSTEM`, `GIT_CONFIG_GLOBAL`, `GIT_EXEC_PATH`) are
still refused with `git_environment_redirect`. Commands that run user or agent
work (exec, gates, workflow steps) keep the caller's environment.

Headless agent profiles are literal, schema-versioned declarations. Prompt and resume
slots are bounded and cannot contain shell templates; an exact recorded session,
head, instance, worktree, and profile are required for resume. Provider completion
is an observation, not verification or approval. Remote task packages bind an exact
source commit, selected regular-file inputs, output declarations, capabilities, and
deadlines; checksums detect changes but do not replace SSH authentication.

Admission is enforced by the receiving host's shell authority under one lock. FIFO
queue deadlines, host/project limits, labels, disk floors, and retained unknown
reservations apply to exec, gates, heads, resume, workflows, and remote tasks. A
capacity snapshot is observational and never grants a slot; a reservation is not an
execution deduplication lock. An execution owner (exec, gates, heads, resume, and
workflow steps through them) waits for a busy admission lock up to its queue deadline
(`HYDRA_ADMISSION_QUEUE_SECONDS`, default 60, or the task's queue seconds) for its
request, claims, and release; other callers, such as `hydra admission status`, give
up after about 2 seconds with `state_unavailable`. The lock
(`$HYDRA_HOME/admission/lock`) records the process and host that hold it. A lock
whose holder died on this host is taken over by the next admission command, one
waiter at a time; a lock held by a live process, by another host, or without
that record is never broken, and waiting for it ends as above.

Admission records are `$HYDRA_HOME/admission/<id>.request`. Every admission
command that scans them (status, request, inspect, claim, cancel, unknown,
release) also prunes finished records, those `released`, `cancelled`, `expired`
or `refused`, under the admission lock and with the retention shape of head
event archives: a finished record unchanged for 30 days is removed, and of the
rest at most the 256 most recently changed are kept. Records that are
`queued`, `reserved` or `unknown` are never removed, however old, nor is the
record the running command names or the one holding the highest sequence
number, so sequence numbers keep increasing. Once its record is pruned an ID
is unknown to the authority (`not_found`); execution owners use a fresh ID for
every execution, and a pruned ID is never one an owner still holds.

## Compatibility and release policy

The public surface includes CLI syntax, machine-readable JSON, durable state and
event schemas, installation layout, and documented shell behavior. Patch releases
fix defects, minor releases add compatible capabilities, and major releases remove
or replace incompatible contracts. After 2.0, versions are selected at release time
from compatibility impact. Public interfaces remain functional for at least one
minor-release window before removal, except where a security or integrity fix
requires immediate removal with migration guidance. Releases are cut only from the
exact qualified commit; local checks do not publish or grant release-write access.

## Head-associated planning proposals

`hydra workflow plan propose <draft.json> [--branch <head>]` atomically publishes a
strict, bounded JSON draft under the selected head's `planning/draft.json`. Without
`--branch`, the current Git branch identifies the head. Head and instance identity
from an agent launcher must match the current recorded owner. The head lock
serializes replacement; malformed input preserves the previous draft. A draft that
lacks a member `workflow plan schema` requires of every plan is refused with
`invalid_proposal`, naming the missing members, so publication and validation agree
on it. A proposal is durable input, not a validation, approval, or execution receipt.
Repeatable `--asset NAME=FILE` publishes at most 16 private asset copies (regular
UTF-8 text files of at most 64 KiB, no symlinks) in `planning/assets/` beside the
draft; each publication replaces the whole set, and a draft whose asset
references differ from the published files is refused with `asset_mismatch`.

`hydra workflow plan proposal <head>` is read-only and fails if the draft or policy
is absent. Explicit `--local-policy` writes the guided local policy: host
`local`; tools `sh`, `git`, `make` and `profile:<name>` for the head's recorded
profile when it is a plan ID other than `none` (otherwise no agent tool, noted on
a terminal's stderr only); effects `execute` and `worktree`; writes `@spawned:*`;
parallelism 2; 7200 seconds; 1 MiB of artifacts; four heads; a 1024 MiB free-space
floor; no retries or repairs. Success emits
`HYDRA_PLAN_PROPOSAL<TAB>1`, followed by
`P<TAB>absolute-draft-path<TAB>absolute-policy-path`, each newline terminated.
Paths containing tabs/newlines are refused. Native validation snapshots both files
and compiles with the draft's sibling `assets/` directory; changed draft, policy
or asset bytes invalidate the compiled revision and its exact-digest approval.

`hydra workflow plan proposal <head> --return <feedback>` records, under the head
lock, `planning/returned` (the SHA-256 of the current draft) and `planning/feedback`
(at most 4096 bytes). While the draft still has that digest, `proposal` (with or
without `--local-policy`) refuses, and so does a launch associated with the head.
A successful `propose` removes both files. The TUI types the feedback into the
agent's attached pane without submitting it.

`hydra workflow plan decision record <head> ...` writes, under the head lock,
one private `planning/decisions/<id>/` directory per decision (see the decision
record schema above); `decision list` and `decision show` are read-only and
create no planning state. A decision is a recorded reason, not a validation,
approval or execution receipt.

`hydra workflow plan expand <head> --run <run-id> --proposal <file>` admits,
under the head lock, one private round directory
`planning/expansions/<run-id>/round-N/` holding `proposal.json`,
`compiled.json` and, written last, `expansion.json`; directories are created
`0700` and files `0600` independent of the caller's umask. The round is built in
a scratch `.round.XXXXXX` directory and renamed into place only after every
check passed, so an interrupted admission leaves only scratch that no later
admission counts and nothing is replayed. Without `--proposal` the command is
read-only and creates no planning state. Executing a round through `hydra
workflow plan run round-N/compiled.json --accept <sha256>` records the run ID in
`round-N/run-id` (created exclusively, so a round never gets two runs; a link to
a run that was never published is cleared) and the record in the run's
`plan-expansion.json`. Admission is neither approval nor execution.

The private launch owner `hydra workflow plan --workspace-owner <sha256>
[<head-id> <instance-id>]` reads the compiled snapshot on stdin. The optional pair
binds the launch to the planning head instance; it is refused unless that instance
is current and its draft is not returned. The run records `planning-head`,
`planning-instance` and `planning-branch`. Its `run.created`, `approval.requested`,
`step.failed`, `step.recovery-required` and terminal run events then queue at most
one inbox note each (keyed by event and step under `planning-notices/`, at most 64
per run) for that branch only while it still names the same head and instance. A
queued note is not evidence that the agent read it. While open, the TUI also
submits the run receipt and those state changes into the attached planning pane.
One launch record exists per digest under `workflows/launches/<sha256>/`, and a
digest is launched at most once while its record shows a run receipt or an
uncertain outcome. A record that ended without a run receipt (state `failed`, or
`finished` with a non-zero exit) also holds `failure`, and `--workspace-status`
adds `F<TAB>code<TAB>message<TAB>recovery` after its `L` record (`-` for an absent
field), taken from the owner's last error. Launching that digest again, which only
the user's approval does, moves the old record to `<sha256>.failed-*/launch` and
starts afresh; nothing is retried automatically.

Each `propose` increments `planning/revision` and then checks the draft, under
the head lock, against the project's plan policy (shape, policy, graph and
assets; not the source checkout) with `workflow-plan check <draft> <policy>
[--assets-dir <dir>]`. It prints whether the revision passes or each diagnostic
as `  <path>: <message>` with its recovery. A tool the policy lacks is named in
the diagnostic with the command that allows it. The exit status of `propose`
(and of `hydra plan propose`) says whether a revision was published and how it
checked:

| Status | Published | Meaning |
|---|---|---|
| 0 | yes, as revision N | It passes the project's plan policy. |
| 3 | yes, as revision N | It fails the policy; the diagnostics say what to fix. It cannot be approved until a later revision passes. |
| 4 | yes, as revision N | Hydra could not check it (unreadable policy, or the checker failed without diagnostics); review shows any problem. |
| 1 | no | Refused (malformed draft, asset, ownership or lock); the previous draft, assets and revision are unchanged. |
| 2 | no | Usage error. |

Before this release `propose` exited 0 for statuses 3 and 4; tooling that
treated any non-zero status as "not published" must now treat 3 and 4 as
published.

The project's plan policy is `projects/<project>/plan-policy.json`, written
once with the guided policy above (without an agent profile) the first time a
planning command needs it. A planning head plans under it plus
`profile:<name>` for the head's own recorded profile (`workflow-plan
policy-for`); `proposal --local-policy` now writes exactly that, which equals
the guided policy until the user edits the project policy. `hydra plan policy`
shows it in words (`--json` prints the file); `--allow-tool <tool>`,
`--remove-tool <tool>`, `--review <profile>|off` and `--reset` edit it. The optional
policy member `review` names the profile that has to review the last commit of the
result: a short plan gets the step `final-review` when it has none, and any other plan
fails with `review_required`. `--rounds <n>` edits the optional member `rounds` (0 to 5,
absent means 1), the default of `rounds` on a short plan's reviews. `--protect <path>` and `--unprotect <path>` edit the optional
member `protected`, 1 to 32 Git pathspecs without magic, without `.`, `..` or empty components, each at most 200 bytes: a short
plan gets the last step `protected-paths`, and any other plan fails with
`protection_required` unless a gate on the result's head lists them all after its last
commit. `--push <pattern>|off` edits the optional member `push`, a branch name or one that
ends in `*`; a plan that pushes anywhere else, or at all without it, fails with
`push_not_allowed`. The optional member `agent` names the profile that does the agent steps
of short plans that name none.

A plan's optional member `host` (short form and schema 1) is a registered alias or `any`;
`local` means what leaving it out means. A plan with a push step, or without one result
head, fails with `not_movable`. When the launch owner starts such a plan it chooses a host
(`workflow-plan away-place <compiled> <host> <source> <runs> [<host left out>...]` prints the alias, or
`local<TAB>why`) and runs a plan of its own here: a worker head with the approved plan's
result branch, the step `elsewhere`, and the check `checked-elsewhere`, which passes when
that head is the commit in `refs/hydra/away/<digest>`. The run records under `away/`: `host`,
`plan` (the approved digest), `compiled.json` (the approved plan), `run` (the run there) and,
while the plan asks something, `question`, `question-step`, `about` and `review`; `decision`
is the user's answer until it was passed on. A plan for any host that stayed here records
why in `placed`. `workflow-plan plan-host <compiled>` prints the host, or `-`.
`hydra plan hosts --json` returns `hosts[]` with `host`, `usable`, `problem`, `free`,
`project`, `platform`, `agents` and `load` (`capacity`, `busy`, `disk_free_kb`,
`disk_floor_kb`, `processors`).

The receiver advertises `plan-away` and answers the action `away`, whose `args` name an
operation `op`, the `project` path and an `id` (`away_` and 32 hex digits, the start of the
SHA-256 of the sender's run ID): `facts` (`roots`, `tools`), `have` (`commits`), `put`
(`offset`, `hex`, at most 1 MiB), `start` (`commit`, `compiled`, `bundle_sha256`), `status`,
`decide` (`decision`, `step`), `result`, `get` (`offset`), `cancel` and `done`. Each can be
sent again without harm. The receiver keeps what it got in `$HYDRA_HOME/fleet/away/<id>/`
and runs the plan from a detached worktree there; it accepts only registered projects.

`hydra plan show [<head>] [--technical | --json]`, `approve [<head>] [--accept
<sha256>] [--allow-agent-environment]`, `status [<run-id>]` and `review
[<run-id>] [--json]` need no copied values. Without `<head>` the proposal is
the current branch's head's, or the only head's that has one; without
`<run-id>` the run is the most recent plan run. `show` and `approve` compile the
current revision afresh, against the project policy and the project's checkout
(`repo-root`), into a private directory under the head's `planning/`.
`approve` shows the plan and asks `Run revision N of this plan? [y/N]` on a
terminal; without one it requires `--accept` with the digest `show --json`
printed and refuses any other. `HYDRA_NONINTERACTIVE` never approves. Before
launching it refuses if the draft changed or was returned meanwhile, and if
that digest already has a run receipt. It then starts the launch owner
detached (ignoring hangups and interrupts, without terminal descriptors) and
prints the run ID once the receipt exists. `review` prints the result review
through `workflow-plan review-text <run-dir> <project-dir> [--json]`.

The readable plan is `workflow-plan summary <compiled.json> [--json]` (`hydra
plan show`; `--technical` keeps the earlier preview, `--json` the projection).
The projection, for the TUI and automation, is the envelope's `data` object,
schema 1, for a valid compiled artifact only: `plan`, `objective`, `sha256` (the
acceptance digest), `questions`, `context`, `host` when the plan names one; `steps[]` in plan order, each with
`id`, `kind` (`worker`, `agent`, `command`, `merge`, `human`, `review`, `verdict`, `protected`, `push`, `checks`, `away`, or the plan kind otherwise),
`head`, `needs`, `minutes` (timeout rounded up), `text` (one line), `checks`
(the requirement IDs it proves) and, for an agent step, `profile`,
`instructions` (the full inline prompt) or `instructions_input`, and `commits`
(whether Hydra commits after it), for a command step `argv`,
for a human step `question`, for a review the step it is about in `review`, with `profile`
and `instructions`, for its verdict the review step in `review`, and for a step of a review
round `fixes` or `repeats`; `done_when[]`
(`id`, `criterion`, `check`); `checks[]` (`id`, `method`, `step`,
`definition`); `changes` (`branches` the plan creates, declared `writes`,
`only_new_branches`); `limits` (`minutes`, `heads`, `parallel_steps`,
`retries`, `repairs`, `tools`, and `policy` with the granted `tools`, `writes`,
`minutes` and `heads`); `scripts[]` (`name`, `path`, and `text` for proposal
assets) and `repository_files[]` (`name`, `path`). Members may be added.

`hydra land <worker> [--into <branch>] [--dry-run] [--keep-head]` without
`--gate` lands a plan result: it finds the latest plan run whose spawn step
created `<worker>` and requires `workflow-plan verified-commit <run-dir>
<branch>` (the run succeeded, its delivery verifies now, and the commit is the
one `head-commit` binds; printed as `commit<TAB>plan-id`, otherwise
`not_verified`, `checks_elsewhere`, `unchecked_commit` or `no_commit`). `--into` defaults to the
current branch of the project's checkout. Under the source and target locks it
refuses `worker_moved` when `refs/heads/<worker>` is not that commit,
`dirty_target` when the checkout has staged or unstaged changes to tracked
files (untracked files are left to Git), `target_changed` and `agent_environment`
as above; asks `Merge ... into <branch>? [y/N]` on a terminal unless
`HYDRA_NONINTERACTIVE` is set; archives the target; and merges exactly that
commit with `git merge --no-ff -m "Land <worker> (Hydra plan <id>, run <run>)"`,
aborting a conflict with the checkout restored. It never pushes. The run records
`landed` (`commit<TAB>branch<TAB>merge`), which the result review reports.
Afterwards the worker head is removed with `--protect-untracked` semantics and its
branch kept, unless `--keep-head` or its worktree holds changes not on the
branch, in which case it is kept and the output says so. The heads its merge steps
merged are removed or kept in the same way. With `--gate`, landing
is the head-gate integration as before, and `--into` now also defaults to the
current branch. The result review's `next.land` is `hydra land <worker>`, and
`next.cleanup` lists the plan's other spawned heads; `next.lands_merged_heads` is
true when landing removes merged heads, which are then not listed.

The archive of a land or sync, `archives/{land,sync}/<run>/` of the head, has
`pre-head`, the commit checked out before the merge, and `pre-operation.bundle`,
whose one ref `HEAD` is that commit. The bundle leaves out the merge base with the
merged commit, or the parents of `pre-head` when that is the merge base, and
`refs/hydra/archive/<run>` then points at `pre-head`. It is a complete bundle, without
such a ref, when there is no merge base, the ref cannot be written, or the repository
is shallow, partial or has alternates. `git bundle verify` passes on it and names
`pre-head` before the merge starts; otherwise nothing is merged. `hydra gc --policy
archives` removes both. See
[workflows](workflows.md#getting-back-the-commit-from-before-a-land-or-sync).

`hydra plan approve` starts the owner through `workflow-plan detach
<stdin-file> <program> [<argument>...]`, which runs it in a session of its own
with hangups ignored and prints its PID.

A run of a compiled plan takes up a decision without `hydra workflow resume`.
`hydra plan decide`, `hydra workflow decide` and Inbox record it and leave
`approval-wake` in the run directory; a working driver removes the file and applies
the decision, and when the run has stopped at `waiting-approval` a detached owner
resumes it. A decision that is refused because the code changed does the same, so
the step asks again. Other workflows wait for an explicit resume. A request records the
`commit` of its head, also in `workflow requests --json` and the result review's step
rows (`question`, `commit`, `decision`, `decided_by`). The seconds a plan's run spent
at `waiting-approval` add up in `plan-waited` and move its deadline by as much.
`hydra plan decide` fails with `no_question`, `ambiguous_question` or
`question_changed`.

A review is an exec step with a `profile` and the argument `review`, the ID of an agent
or merge step on another head. It has a spawned head that no other step uses, takes that
step's `commit` as its input `subject`, and declares an object output `verdict`. An
`approval-wait` step with `head` and `review` has to name it. Otherwise the plan fails
with `invalid_review`, `unused_review`, or `review_not_independent` when an author among
the steps it depends on has the same profile. Hydra resets the review's head to `subject`
before and after the agent runs, so nothing the reviewer changes is kept. Its answer (up
to 32 KiB) is the output `review`. The output `verdict` holds `schema_version` 1,
`reviewer`, `model` (or null), `commit`, `subject` (the step), `verdict` (`approve`,
`reject` or `none`), `independent` (false when an author reported the same model, null
when a model is unknown) and `reason` (the first line of the review). The verdict is
`approve` or `reject` only when the last line that is not empty reads `VERDICT: APPROVE`
or `VERDICT: REJECT`. A reviewer that fails or runs out of time gives `none`, and its step
still succeeds. The gate passes without a request, with the event `review.approved`, when
the verdict is `approve` for the commit its head is on and `independent` is not false.
Otherwise it asks the user like any `approval-wait` step. An `approval-wait` step with
`head` and `protect` passes the same way, with the event `protected.unchanged`, when
`git diff` between the run's `base-commit` and the head's commit names no file that matches
(renames count as a deletion and an addition; case is ignored), and otherwise asks and
names the files. A diff that fails never passes.

An agent step on the reviewed head may name in `fixes` a review it waits for, whose output
`review` is its input `review`. A command may name in `repeats` a command it waits for,
with the same `head` and `argv`, and a review a review with the same `head` and `profile`,
whose output `review` is its input `previous`; those reviews share one head, and only the
last needs a gate. Anything else fails with `invalid_round`. Before such a step runs Hydra
decides whether it is needed: a fix only when the verdict is `reject`; a command unless the
earlier one started and ended on the commit the head is on, with no uncommitted changes to
tracked files; a review unless the earlier one approved the same commit. A step that is not
needed succeeds with the event `step.skipped` and the reason in `skipped` in its attempt
directory. A skipped fix offers the unchanged commit, a skipped command check reports on
that commit, and a skipped review copies the earlier `review` and `verdict`. A short plan's
review with `rounds` lowers to these steps. The result review's step rows have the reason
in `skipped` (or null).

An exec step with `head`, `push` (a branch), `timeout` and optionally `pull_request` pushes
its input `subject`, the last commit on the head of the plan's result, to `origin`. It is
refused with `invalid_push`, or with `early_push` when a step that makes, checks, reviews or
guards the work does not come before it, or a second push exists. The compiled plan binds
the address in `remote` (`name`, `url`, without credentials), so another address changes the
digest, and the push fails when the address differs then. The output `pushed` holds
`schema_version` 1, `commit`, `remote`, `url`, `branch`, `pull_request` (or null) and
`pull_request_url` (or null). An exec step with `head`, `checks` (the push step) and
`timeout` takes `pushed` as its input and declares the object output `verdict`:
`schema_version` 1, `commit`, `verdict`, `passed`, `failed`, `unfinished` and `failing` (at
most 20 names). `verdict` is `pass`, `fail`, `pending` (out of time), `none` (no checks) or
`unread` (GitHub could not be read). It counts check runs, commit statuses and GitHub
Actions suites that have no runs yet. Success, neutral and skipped pass; every other
conclusion, cancelled too, fails; and `pass` needs two equal readings. An `approval-wait`
step with `head` and `checks` has to name that step, or the plan fails with
`invalid_checks`; it passes with the event `checks.passed` when the verdict is `pass` for
the commit its head is on, and otherwise asks. The result review's step rows carry `pushed`
and `github_checks`. The result review's step rows
carry the verdict as `review`.

`hydra plan approve`, `hydra workflow plan run`, the launch owner, `hydra plan decide`
and `hydra workflow decide` refuse with `agent_environment` when `HYDRA_HEAD_ID` or
`HYDRA_INSTANCE_ID` is set, as it is inside an agent's head, or `HYDRA_WORKFLOW_STEP`
(`<run>/<step>`), as it is for agent steps of a workflow and every exec step of a plan,
unless `HYDRA_PLAN_ALLOW_AGENT=1` (or `approve
--allow-agent-environment`). So do the policy edits. This guards against an
obedient agent approving its own plan; it is not a security boundary, since an
agent runs as the same user with the same files. The override is not passed on to the run
it starts. The test runner unsets the three variables for every case.

The private attachment helper accepts an optional absolute tmux socket after the
head and instance IDs. Nested native clients carry their observed server selection
explicitly across the PTY boundary. Session, head and instance checks run against
that same server before attachment; closing the client preserves the session.
