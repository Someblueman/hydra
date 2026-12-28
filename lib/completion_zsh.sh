#!/bin/sh
# Zsh completion generator for Hydra.

# Generate zsh completion script
# Usage: generate_zsh_completion
# Returns: Zsh completion script on stdout
generate_zsh_completion() {
    cat <<'EOF'
#compdef hydra
# Zsh completion for hydra

_hydra() {
    local context state line
    typeset -A opt_args
    
    _arguments -C \
        '1: :_hydra_commands' \
        '*::arg:->args' \
        && return 0
    
    case $state in
        args)
            case $words[1] in
                admission)
                    _arguments '1:action:(status configure request inspect claim cancel unknown release)' '--json[Output versioned status JSON]' '--summary[Omit individual records]' '--confirmed[Confirm execution termination]'
                    ;;
                remote)
                    case $words[2] in
                        setup)
                            _arguments '1:action:(setup)' '2:name, status, list or remove:' '3:destination:' '--ssh-config[Trusted OpenSSH config]:file:_files' '--binary[Fleet helper built for the remote platform]:file:_files' '--project[Local repository to put on the host]:directory:_directories' '--approve[Exact plan_sha256]:SHA256:' '--timeout[SSH connect timeout, 1-300 seconds]:seconds:' '--json[Versioned JSON output]'
                            ;;
                        project)
                            _arguments '1:action:(project)' '2:name:' '--from[Local repository]:directory:_directories' '--to[Absolute path on the host]:path:' '--approve[Exact plan_sha256]:SHA256:' '--skip[Leave the host without the waiting project]' '--timeout[SSH connect timeout, 1-300 seconds]:seconds:' '--json[Versioned JSON output]'
                            ;;
                        trust-key)
                            _arguments '1:action:(trust-key)' '2:name:' '--fingerprint[Approve exactly this SHA256 host key]:fingerprint:' '--timeout[SSH connect timeout, 1-300 seconds]:seconds:' '--json[Versioned JSON output]'
                            ;;
                        preflight|provision|agents|install-agent|sign-in)
                            _arguments '1:action:(preflight provision agents install-agent sign-in)' '2:name:' '--approve[Exact plan_sha256]:SHA256:' '--binary[Fleet helper built for the remote platform]:file:_files' '--record[EXECUTABLE=/absolute/path]:record:' '--agent[Agent]:agent:(claude codex opencode cursor agy pi)' '--timeout[SSH connect timeout, 1-300 seconds]:seconds:' '--json[Versioned JSON output]'
                            ;;
                        *)
                            _arguments '1:action:(add remove list setup trust-key preflight provision agents install-agent sign-in project)' '*:argument:'
                            ;;
                    esac
                    ;;
                agent)
                    if [[ $words[2] == locate ]]; then
                        _arguments '1:action:(locate)' '--json[Versioned agent-inventory JSON]' '--record[Record EXECUTABLE at an absolute path]:executable:(claude codex cursor-agent agy opencode pi copilot aider gemini):path:_files' '--forget[Forget a recorded location]:executable:(claude codex cursor-agent agy opencode pi copilot aider gemini)'
                    else
                        _arguments '1:action:(list show default doctor init locate contract probe import)' '*:argument:'
                    fi
                    ;;
                fleet)
                    if [[ $words[2] == discover || $words[2] == qualify ]]; then
                        _arguments '1:action:(discover qualify)' '*--ssh[Select OpenSSH alias]:alias:' '--inventory[Static JSON inventory]:file:_files' '*--select[Select inventory or source record]:name:' '*--source[Live source: ssh-config\[:FILE\], ansible-inventory:FILE, dns-sd\[:DOMAIN\]]:selector:' '--diff[List added, removed and changed records against the previous snapshot]' '--ssh-config[Trusted OpenSSH config]:file:_files' '--timeout[Per-process deadline, 1-30 seconds]:seconds:' '--require[Advertised capability, qualify only]:capability:' '--progress[Absolute progress export, qualify only]:file:_files' '--json[Versioned JSON output]'
                    elif [[ $words[2] == enroll ]]; then
                        _arguments '1:action:(enroll)' '2:enroll action:(review apply status)' '--input[Qualification result or reviewed intent]:file:_files' '--output[New intent file]:file:_files' '*--candidate[Candidate ID]:candidate:' '--project[Absolute remote project]:path:_files -/' '--package[Pinned package]:file:_files' '--sha256[Package digest]:SHA256:' '--prefix[Exact install prefix]:path:' '--alias[Alias for one candidate]:alias:' '--confirm[Intent digest]:SHA256:' '--timeout[Transport deadline]:seconds:' '--json[Versioned JSON output]'
                    elif [[ $words[2] == revoke ]]; then
                        _arguments '1:action:(revoke)' '2:scope:(candidate source transport package project list)' '3:identity:' '--reason[Retained reason, required]:text:' '--scope[Filter list by scope]:scope:(candidate source transport package project)' '--json[Versioned JSON output]'
                    elif [[ $words[2] == auth ]]; then
                        _arguments '1:action:(auth)' '2:auth action:(status preview copy login help)' '--agent[Agent]:agent:(codex pi opencode claude agy cursor)' '--provider[Credential provider]:provider:' '--source[Private credential file]:file:_files' '--approve[Exact preview hash]:SHA256:' '--executable[Remote login executable]:path:'
                    elif [[ $words[2] == placement ]]; then
                        _arguments '1:action:(placement)' '2:placement action:(explain replay withdraw drain undrain policy help)' '3:subject:' '--timeout[Withdrawal transport deadline]:seconds:' '--json[Versioned JSON output]'
                    elif [[ $words[2] == task ]]; then
                        _arguments '1:action:(task)' '2:task action:(prepare inspect announce submit start resume requests decide status observe cancel withdraw logs result inspect-result collect collected help)' '--placement[Automatic or pinned host placement]:placement:(auto)' '*--separate-from[Keep away from this task'"'"'s host]:task ID:' '--source[Repository for prepare or owner/work for logs]:source:' '--spec[Task specification]:file:_files' '--input[Prepared package]:file:_files' '--output[New package file]:file:_files' '--key[Stable submission key]:key:' '--id[Accepted task ID]:task ID:' '--request[Approval request ID]:request:' '--decision[Decision]:decision:(approve reject)' '--by[Actor label]:label:' '--trust-spec[Authorize exact task digest]:SHA256:' '--stream[Log stream]:stream:(stdout stderr)' '--offset[Byte offset]:offset:' '--limit[Page bytes]:limit:' '--step[Workflow log step]:step:' '--attempt[Workflow attempt]:attempt:' '--timeout[Result or cancellation transport deadline]:seconds:' '--into[Collection repository]:directory:_files -/' '--format[Collection output]:format:(candidates)'
                    else
                        _arguments '1:action:(handshake discover qualify enroll revoke list overview doctor admission bootstrap package task auth placement init spawn signal cancel send tail reply workflow attach export import reconcile watch tui)' '*:argument:'
                    fi
                    ;;
                spawn)
                    _arguments \
                        '(-l --layout)'{-l,--layout}'[Layout to use]:layout:(default dev full)' \
                        '(-n --count)'{-n,--count}'[Number of sessions to spawn]:count:(1 2 3 4 5 6 7 8 9 10)' \
                        '--ai[AI tool to use]:ai:(claude aider codex cursor agy opencode copilot gemini)' \
                        '--profile[Agent profile to use]:profile:(none claude codex cursor agy opencode copilot aider gemini)' \
                        '--no-agent[Create a plain shell head]' \
                        '--headless[Create a terminal-free execution head]' \
                        '--dry-run[Print plan without mutation]' \
                        '--attach[Attach to the new session instead of staying here]' \
                        '--resume[Resume a stopped head of the same branch]' \
                        '--prompt[Task text]:task:' \
                        '--prompt-file[Read task from file]:file:_files' \
                        '--issue-body[Use issue body as task]' \
                        '*--scope-read[Read-only repository-relative scope]:pattern:' \
                        '*--scope-write[Writable repository-relative scope]:pattern:' \
                        '--agents[Mixed agents specification]:agents:' \
                        '(-i --issue)'{-i,--issue}'[Create from GitHub issue]:issue:' \
                        '--pr[Create from GitHub PR]:pr:' \
                        '--pr-new[Create new draft PR after spawn]' \
                        '--after[Wait for dependencies]:deps:_hydra_sessions' \
                        '(-t --template)'{-t,--template}'[Apply session template]:template:_hydra_templates' \
                        '1:branch:_hydra_branches'
                    ;;
                list)
                    _arguments \
                        '--json[Output in JSON format]' \
                        '--verbose[Show the detailed session fields]' \
                        '--deps[Show dependency tree]' \
                        '--git[Show Git evidence from the recorded base]' \
                        '--no-pr-status[Skip fetching PR status]' \
                        '--refresh-pr-status[Force refresh PR status cache]'
                    ;;
                exec)
                    _arguments \
                        '*--branch[Select a head]:branch:_hydra_sessions' \
                        '--group[Select a group]:group:' \
                        '--all[Select all heads]' \
                        '--profile[Headless profile]:profile:' \
                        '--prompt-file[Task prompt]:file:_files' \
                        '--resume-run[Exact prior exec run]:run:' \
                        '--result-file[New answer artifact]:file:_files' \
                        '--require[Required capabilities]:capabilities:' \
                        '--unattended[Let the agent work without asking, with its guard on]' \
                        '--retain-raw[Retain bounded provider payloads]' \
                        '--exit-code[Return command status for one head]' \
                        '--jobs[Maximum parallel commands]:jobs:(1 2 4 8 16)' \
                        '--timeout[Per-command timeout in seconds]:seconds:' \
                        '--json[Output versioned JSON]' \
                        '--shell[Execute an explicitly trusted shell string]:command:' \
                        '--allow-shell[Acknowledge shell-string execution]'
                    ;;
                diff)
                    _arguments '--stat[Show diff statistics]' '--name-only[Show changed paths]' '--json[Output versioned JSON]' '1:branch:_hydra_sessions'
                    ;;
                review|provenance)
                    _arguments '--json[Output versioned JSON]' '1:branch:_hydra_sessions'
                    ;;
                claim)
                    _arguments '1:subcommand:(add list remove)' '--path[Path pattern]:pattern:' '--access[Access mode]:access:(read write)' '--reason[Claim reason]:text:' '--expires-at[Expiry epoch]:epoch:' '--json[Output versioned JSON]'
                    ;;
                scope)
                    _arguments '1:subcommand:(set show check)' '*--read[Read-only path pattern]:pattern:' '*--write[Writable path pattern]:pattern:' '--json[Output versioned JSON]'
                    ;;
                collision)
                    _arguments '--json[Output versioned JSON]' '1:left head:_hydra_sessions' '2:right head:_hydra_sessions'
                    ;;
                resource)
                    _arguments '1:subcommand:(allocate status env release)' '*--port[Port allocation NAME=START-END]:range:' '--compose-project[Compose project name]:name:' '--database[Database name]:name:' '--json[Output versioned JSON]'
                    ;;
                gate)
                    _arguments '1:subcommand:(run approve status)' '--name[Gate name]:name:' '--by[Approval actor]:actor:' '--reason[Approval reason]:text:' '--json[Output versioned JSON]'
                    ;;
                context)
                    _arguments '1:subcommand:(create)' '--diff[Include selected diff]' '*--file[Add a manifest file]:file:_files' '--note[Add a note]:text:' '--history[Include bounded history]:count:' '*--artifact[Add an artifact reference]:artifact:_files' '--json[Output versioned JSON]'
                    ;;
                workflow)
                    if [[ ${words[2]} == plan ]]; then
                        _arguments '2:planning action:(schema propose proposal validate compile show obligations checks explain compare evaluate observed decision expand run result)' '--accept[Accept exact compiled digest]:sha256:' '--run[Base run to expand]:run ID:' '--proposal[Expansion proposal]:file:_files' '--json[Output resolved JSON]' '--branch[Head that owns the proposal]:branch:' '--local-policy[Write the local policy preset]' '--return[Return the proposal with requested changes]:feedback:' '*--asset[Publish a proposal asset NAME=FILE]:asset:' '--head[Head whose plan this is]:head:_hydra_sessions' '--assets-dir[Directory holding the plan assets]:directory:_files -/' '*:file:_files'
                        return
                    fi
                    _arguments '1:subcommand:(list show validate dry-run run status cancel resume replay requests decide statistics-data statistics-json statistics-compare plan)' '--json[Output versioned status JSON]' '2:workflow or run:'
                    ;;
                plan)
                    _arguments '1:subcommand:(show approve status decide review hosts policy schema propose)' '2:head, run, answer or file:_files' '--technical[Technical view]' '--accept[Digest to approve]:SHA256:' '--allow-agent-environment[Approve from an agent session]' '--allow-tool[Allow a tool]:tool:' '--remove-tool[Remove a tool]:tool:' '--steps[Steps at a time]:count:' '--minutes[Minutes per plan]:minutes:' '--heads[Heads per plan]:count:' '--review[Profile that reviews every plan, or off]:profile:' '--rounds[How often rejected work goes back to its author]:count:' '--protect[Ask before a change to a path lands]:path:_files' '--unprotect[Stop asking about a path]:path:_files' '--push[Branches that plans may push to, or off]:branch:' '--reset[Restore the default policy]' '--step[Step whose question to answer]:step:' '--branch[Head that proposes]:head:_hydra_sessions' '*--asset[NAME=FILE]:asset:' '--json[Output versioned JSON]'
                    ;;
                epic)
                    _arguments '1:subcommand:(new list show approve status pause continue retry replan done measure notes decide steer land remove schema propose)' '2:epic, part, goal or file:_files' '--profile[Agent that divides the goal]:profile:' '--branch[Head that proposes]:head:_hydra_sessions' '--accept[Digest to approve]:SHA256:' '--parallel[Parts at a time]:count:' '--retries[Tries again for a failed part]:count:' '--plans[Plans that may start without you]:count:' '--epic[Epic of the part]:epic:' '--so-far[Land the parts that are done]' '--keep-head[Keep the epic head]' '--json[Output versioned JSON]'
                    ;;
                goal)
                    _arguments '1:subcommand:(add list status check remove)' '2:goal:' '3:file:_files' '--every[How often it is measured: Nm, Nh or Nd]:every:' '--install[Install the host timer too]' '--profile[Agent that starts when it fails]:profile:' '--json[Output versioned JSON]'
                    ;;
                pool)
                    _arguments '1:subcommand:(create add seal claim complete cancel status list run)' '2:pool:' '--max-tasks[Sealed task bound]:count:' '--max-outstanding[Claimed tasks at once]:count:' '--max-expansions[Sealed expansion bound]:count:' '--max-artifact-bytes[Task definition byte bound]:bytes:' '--max-repair-rounds[Operator retry bound]:count:' '--lease[Claim lease seconds]:seconds:' '--retry[Retries for idempotent tasks]:count:' '--workflow[Workflow ID or path]:workflow:' '--exec[Head that runs the argv]:head:_hydra_sessions' '--id[Task ID]:task:' '--idempotent[Task may retry]' '--seal[Seal the expansion after adding]' '--worker[Worker label]:label:' '--owner-pid[Worker process ID]:pid:' '--token[Claim token]:token:' '--by[Operator label]:label:' '--outcome[Reported outcome]:outcome:(succeeded failed retry)' '--run[Workflow run ID]:run:' '--max[Tasks to execute]:count:' '--json[Output versioned JSON]'
                    ;;
                schedule)
                    _arguments '1:subcommand:(add install uninstall list remove run-now status)' '2:schedule:' '--every[Cadence: Nm, Nh or Nd]:every:' '--workflow[Workflow ID or path]:workflow:' '--pool[Pool to add to or run]:pool:' '--wake[Wake to run]:wake:' '--missed[Missed-run policy]:policy:(skip catch-up)' '--catch-up-limit[Missed slots to catch up]:count:' '--reboot-recovery[Opt into reboot entries]' '--format[Timer entry format]:format:(crontab systemd launchd all)' '--token[Explicit dedup token]:token:' '--json[Output versioned JSON]'
                    ;;
                wake)
                    _arguments '1:subcommand:(add send run list status retry dismiss remove)' '2:wake:' '--do[What the agent has to do]:instructions:' '--github[Pull requests and issues]:kind:(pull-requests issues all)' '--check[Command that prints events]:command:' '--every[Cadence: Nm, Nh or Nd]:every:' '--install[Install the host timer too]' '--profile[Agent profile]:profile:' '--per-day[Agents started in a day]:count:' '--at-once[Agents open at once]:count:' '--id[Event ID]:id:' '--title[Event title]:title:' '--url[Event address]:url:' '--text[Event text]:text:' '--from[Whose pull requests and issues count]:from:(members everyone)' '--about[What the event is about]:about:' '--kind[Kind of event]:kind:' '--author[Who wrote it]:author:' '--json[Output versioned JSON]'
                    ;;
                sync)
                    _arguments '--from[Source ref]:ref:' '--gate[Approved gate]:name:' '--dry-run[Simulate without mutation]' '1:head:_hydra_sessions'
                    ;;
                land)
                    _arguments '--into[Current target branch]:branch:_hydra_branches' '--gate[Approved gate]:name:' '--dry-run[Simulate without mutation]' '--keep-head[Keep source head after landing]' '1:head:_hydra_sessions'
                    ;;
                integrate)
                    _arguments '1:selector or subcommand:(train status report cancel resume approve promote cleanup)' '--base[Explicit base ref]:ref:' '--target[Local target ref]:ref:' '--into[Local target ref]:ref:' '--dry-run[Preview without mutation]' '--execute[Create and verify an isolated integration]' '*--gate[Verification command]:command:' '--by[Approval actor]:actor:' '--apply[Apply cleanup]'
                    ;;
                du)
                    _arguments '--json[Output versioned JSON]'
                    ;;
                gc)
                    _arguments '--policy[Cleanup policy]:policy:(orphaned stopped archives)' '--apply[Apply selected policy]' '--dry-run[Report without mutation]' '--include-dirty[Allow explicit dirty removal]' '--older-than[Archive age in days]:days:' '--path[One orphaned worktree]:worktree:_files -/'
                    ;;
                worktree)
                    _arguments '1:subcommand:(doctor)' '2:action:(status lock unlock move repair prune)' '--reason[Lock reason]:text:' '--dry-run[Report without mutation]' '--apply[Apply repair or prune]'
                    ;;
                snapshot)
                    _arguments '--native[Say on stderr why the native helper was not used]' '--shell[Use the shell implementation, never the native helper]' '--json[Output canonical JSON]'
                    ;;
                doctor)
                    _arguments '--fix[Auto-fix detected issues]' '--fix-permissions[Remove group/other write from your own Hydra state]'
                    ;;
                tui)
                    _arguments '--capabilities[Show TUI capability diagnostics]'
                    ;;
                template)
                    _arguments '1:subcommand:(list create show edit delete)'
                    ;;
                state)
                    _arguments '1:subcommand:(verify backup rollback)'
                    ;;
                events)
                    _arguments '1:subcommand:(verify tail filter retain repair)'
                    ;;
                dashboard)
                    _arguments \
                        '(-p --panes-per-session)'{-p,--panes-per-session}'[Panes to collect per session]:value:(1 2 3 4 5 6 7 8 9 10 all)'
                    ;;
                kill)
                    _arguments \
                        '--all[Kill all hydra sessions]' \
                        '--dry-run[Preview selected heads without changes]' \
                        '(-g --group)'{-g,--group}'[Select a group]:group:' \
                        '--protect-untracked[Refuse untracked worktree files]' \
                        '--force[Skip confirmation prompt]' \
                        '1:branch:_hydra_branches'
                    ;;
                switch)
                    _arguments '1:session:_hydra_sessions'
                    ;;
                pr)
                    _arguments '1:branch:_hydra_sessions' \
                        '--status[Show the pull request as last read]' \
                        '--refresh[Read it from GitHub]' \
                        '--all[With --refresh: every head]' \
                        '--feedback[Print what --send would send]' \
                        '--send[Send new feedback to the waiting agent]' \
                        '--seen[Put new feedback away]' \
                        '--unseen[Make feedback new again]' \
                        '--group[Which feedback]:group:(checks review outside)' \
                        '--revision[Only if this is still what is new]:revision:' \
                        '--json[Output in JSON format]'
                    ;;
            esac
            ;;
    esac
}

_hydra_commands() {
    local commands; commands=(
        'remote:Manage OpenSSH aliases'
        'fleet:Inspect trusted remote installations'
        'spawn:Create a new worktree and tmux session'
        'init:Initialize project identity, trust, profile, and worktree root'
        'agent:Manage agent profiles'
        'capabilities:Print machine-readable capabilities'
        'admission:Inspect or configure host-wide execution reservations'
        'workflow:Run or inspect a finite trusted workflow DAG'
        'plan:Review, approve and follow a plan an agent proposed'
        'epic:Work towards a bigger goal with several plans'
        'goal:Keep something true, and start an agent when it fails'
        'path:Print a stored worktree path'
        'lifecycle:Show declared, observed, and live head state'
        'outcome:Declare an instance-scoped outcome'
        'wait:Wait for durable lifecycle evidence'
        'adapter:Ingest provider-neutral lifecycle events'
        'resume:Resume a head as a new instance'
        'notify:Configure lifecycle notifications'
        'exec:Run a bounded command across selected worktrees'
        'diff:Show changes from the recorded base reference'
        'review:Summarize Git review evidence'
        'provenance:Show recorded head provenance'
        'claim:Manage expiring path intent claims'
        'scope:Set or check per-head read/write scopes'
        'collision:Classify possible cross-head conflicts'
        'resource:Manage per-head ports and environment names'
        'gate:Capture and explicitly approve verification evidence'
        'context:Create a typed context pack'
        'sync:Safely merge a named ref into a head'
        'land:Safely merge an approved head into the current branch'
        'integrate:Verify and promote ordered candidates in an isolated worktree'
        'du:Report worktree and state disk usage'
        'gc:Apply a named cleanup policy'
        'worktree:Run worktree doctor actions'
        'snapshot:Emit canonical state JSON'
        'list:List all active Hydra heads'
        'switch:Switch to a different head'
        'kill:Remove a worktree and its tmux session'
        'regenerate:Restore tmux sessions for existing worktrees'
        'state:Verify, back up, or roll back durable state'
        'events:Verify, tail, filter, retain, or repair head events'
        'status:Show health status of all heads'
        'doctor:Check system performance'
        'dashboard:View all sessions in a single dashboard'
        'dashboard-exit:Exit the dashboard session'
        'cycle-layout:Cycle through tmux pane layouts'
        'tui:Interactive terminal UI for session management'
        'cleanup:Remove orphaned worktrees and mappings'
        'pr:Create or show GitHub PR for a session'
        'template:Manage session templates'
        'completion:Generate shell completion scripts'
        'version:Show version information'
        'help:Show help message'
        'group:Show or set session groups'
        'send:Queue a message to a session inbox'
        'reply:Show or answer what a waiting agent asks'
        'recv:Read messages for the current session'
        'tail:View output from a session'
        'broadcast:Send a command to sessions'
        'wait-idle:Wait for sessions to become idle'
        'pool:File-backed task pools with sealed bounded expansions'
        'schedule:Host-timer schedules that submit work with a dedup token'
        'wake:Start agents on outside events, or now and then'
    )
    _describe 'command' commands
}

_hydra_branches() {
    local branches
    branches=(${(f)"$(git branch 2>/dev/null | sed 's/^[ *]*//' | grep -v '^(')"})
    _describe 'branch' branches
}

_hydra_sessions() {
    local sessions
    sessions=(${(f)"$(command hydra list --json 2>/dev/null | tr '{' '\n' | sed -n 's/.*"branch": "\([^"]*\)".*/\1/p')"})
    _describe 'head' sessions
}

_hydra_templates() {
    local templates template_dir
    template_dir="${HYDRA_HOME:-$HOME/.hydra}/templates"
    if [[ -d "$template_dir" ]]; then
        templates=(${(f)"$(ls -1 "$template_dir"/*.yml "$template_dir"/*.yaml 2>/dev/null | xargs -n1 basename | sed 's/\.ya\?ml$//')"})
        _describe 'template' templates
    fi
}

_hydra "$@"
EOF
}
