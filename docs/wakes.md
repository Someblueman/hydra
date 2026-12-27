# Wakes

A wake starts an agent when something happens outside Hydra, such as a new pull request
or a Jira issue, or now and then to check something.

```sh
# Pull requests and issues of the repository, looked at every 10 minutes
hydra wake add triage --github all --every 10m --install \
    --do 'Review it. If it needs work, propose a plan.'

# Whatever a command prints, here Jira issues
hydra wake add jira --every 15m --install --do 'Propose a plan for this issue.' \
    --check "$PWD/examples/wakes/jira-events.sh https://example.atlassian.net 'project = APP'"

# No event: start an agent once a day
hydra wake add stale --every 1d --install --do 'Look for branches nobody works on.'

# Only what other programs send
hydra wake add alerts --do 'Find out what caused the alert.'
hydra wake send alerts --id 4711 --title 'Error rate above 5%'
```

What exists when you add the wake starts nothing; `add` checks the source once and
remembers it. After that each event starts one agent, in a head of its own named
`wake-<name>-<digits>`. It gets your `--do` text and the event. It is told to change
nothing by itself, unless you ask for that in `--do`: when something has to be done it
publishes a plan, which you find in Inbox.

Hydra runs no daemon. `--every` checks from a timer of your computer, a
[schedule](USAGE.md#pools-and-schedules) named `wake-<name>`. `--install` sets the timer
up; without it, run `hydra schedule install wake-<name>`. The timer does not run while
the computer sleeps, and catches up with the events at its next check.

## Events

An event is one JSON object on one line:

```json
{"id":"APP-12","title":"Login fails","url":"https://example.atlassian.net/browse/APP-12","text":"Steps: ...","about":"APP-12","kind":"issue","author":"Ada"}
```

| Member | Meaning |
| --- | --- |
| `id` | Required, up to 200 bytes. The same ID starts an agent only once. To wake on each change too, put the time or version of the change in it: `APP-12@2026-12-27T10:00` |
| `title`, `url`, `text` | What the agent is told, up to 300, 1,000 and 16,384 bytes. Longer text is cut |
| `kind`, `author` | What it is and who wrote it, up to 100 and 200 bytes, so that your `--do` text can tell events apart |
| `about` | What the event is about. A newer event replaces one about the same thing that has not started yet |

Other members are ignored. There are two ways in, and both can feed the same wake:

- **A check command** (`--check`) prints the events that exist now, old ones included;
  Hydra finds the new ones. It runs with `sh` in the repository, at most 120 seconds and
  512 events. When it exits with an error, `hydra wake status` shows the first line it
  wrote. A timer passes on only `PATH`, so read credentials from a file.
- **`hydra wake send`** takes events on standard input, or one with `--id` and the other
  members as options. Use it from a Git hook, a CI job on your computer or a program that
  receives webhooks. Hydra opens no port itself.

So anything with an API is a source in a few lines.
[`examples/wakes/jira-events.sh`](../examples/wakes/jira-events.sh) does it for Jira, and
this wakes an agent on every comment on GitHub:

```sh
hydra wake add comments --every 5m --install --do 'Answer questions about the code.' --check \
  "gh api 'repos/{owner}/{repo}/issues/comments?sort=created&direction=desc' --jq \
   '.[] | {id: \"comment-\(.id)\", kind: \"comment\", author: .user.login, url: .html_url, text: .body}'"
```

`--github` is a built-in check for the most common case and uses `gh`: `pull-requests`,
`issues` or `all`. An open pull request is an event when it is new and again for each new
commit, an issue when it is new. `--from members`, the default, counts those by owners,
members and collaborators of the repository, `--from everyone` those by anybody, bots too.
Drafts and pull requests of Hydra's own heads are left out. It reads up to 1,000 open pull
requests and 1,000 open issues.

## Who can start an agent

Adding a wake is the permission: every event of its source starts an agent, within the
limits below, and nothing else does. So the source decides who can reach your agent.

- On a private board or repository that is your team.
- In a public repository anyone can open an issue. `--github` therefore ignores what people
  outside the repository open, unless you add `--from everyone`.
- For `--check` and `hydra wake send` you decide what counts as an event. Leave out what
  strangers can write, such as service desk tickets, or accept that they can start an agent.

The agent always gets the event as a quotation, marked as text from outside that gives no
orders, and without control or invisible characters. That lowers the risk that a text
misleads the agent; it does not remove it. Agents in a head cannot add or remove wakes.

## Limits

`--at-once` is the number of heads of this wake that may be open (3; 1 for a wake without
events), and `--per-day` the number of agents it starts in 24 hours (10). Other events
wait and start at a later check, oldest first. Close a head with `hydra kill` when you are
done with it, or the wake stops at `--at-once`.

An agent that could not start is not tried again by itself. Inbox in `hydra tui` lists it under
Failed, where `R` tries again and `s` puts it away; `hydra wake retry` and `dismiss` do the
same. A wake whose check fails is listed there too. `hydra wake status <name>` shows both.
`hydra wake remove <name>` removes the wake, its timer and its list of events. Heads stay.
