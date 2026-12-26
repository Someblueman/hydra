#!/bin/sh
# Public auth protocol with synthetic credentials and a real receiver.
set -eu
umask 077
root="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
fixture="$(mktemp -d "${TMPDIR:-/tmp}/hydra-test.XXXXXX")"
fixture="$(cd "$fixture" && pwd -P)"
trap 'rm -rf "$fixture"' 0
trap 'exit 130' INT
trap 'exit 143' TERM HUP
export HYDRA_HOME="$fixture/hydra" HYDRA_FLEET_BIN="${HYDRA_FLEET_BIN:?HYDRA_FLEET_BIN is required: run via make test or make test-one T=<name>}"
export AUTH_TEST_HOME="$fixture/remote" AUTH_TEST_ROOT="$fixture"
mkdir "$fixture/bin" "$fixture/remote" "$fixture/local"
cat > "$fixture/bin/ssh" <<'SSH'
#!/bin/sh
set -eu
if [ "$1" = -t ]; then
    for arg do printf '%s\n' "$arg"; done > "$AUTH_TEST_ROOT/login-argv"
    exit "${AUTH_TEST_LOGIN_EXIT:-0}"
fi
# The remote side sees a minimal non-interactive PATH, like sshd's default.
export PATH="$AUTH_TEST_ROOT/remote-path:/usr/bin:/bin"
while [ $# -gt 2 ]; do shift; done
printf '%s\n' "$1" >> "$AUTH_TEST_ROOT/sessions"
request="$(cat)"
case "$request" in
    *'"operation":"copy"'*)
        case "${AUTH_TEST_MODE:-}" in
            echo) printf '%s' "$request" >&2; exit 1 ;;
            success-echo) printf '{"schema_version":1,"command":"fleet-auth","ok":true,"data":%s}' "$request"; exit 0 ;;
            partial) printf '{'; exit 1 ;;
        esac ;;
esac
# A receiver from before agent authentication: its handshake advertises
# nothing, and it refuses the status request that arrives in the same session
# (the handshake is asked for on the command line, the request on standard
# input).
if [ "${AUTH_TEST_MODE:-}" = old ]; then
    case "$2$request" in *'"action":"handshake"'*)
        printf '%s\n' '{"schema_version":1,"command":"fleet-handshake","ok":true,"data":{"hydra_version":"2.1.0","fleet_protocol":1,"state_schema":2,"event_schema":1,"json_schema":1,"capabilities":[]}}'
        case "$request" in *'"action":"handshake"'*) exit 0 ;; esac
        printf '%s\n' '{"schema_version":1,"command":"fleet","ok":false,"error":{"code":"invalid_project","message":"an existing absolute remote project path is required","recovery":"none"}}'
        exit 1 ;;
    esac
fi
unset CODEX_HOME PI_CODING_AGENT_DIR XDG_DATA_HOME CLAUDE_CONFIG_DIR
export HOME="$AUTH_TEST_HOME"
printf '%s' "$request" | /bin/sh -c "$2"
SSH
chmod +x "$fixture/bin/ssh"
export PATH="$fixture/bin:$PATH"
hydra() { "$root/bin/hydra" "$@"; }
hydra remote add test test --hydra "$root/bin/hydra" >/dev/null
: > "$fixture/sessions"
preview() { hydra fleet auth preview test --agent "$1" --source "$fixture/local/$1.json" ${2:+--provider} ${2:+"$2"} > "$fixture/preview"; }
approval() { sed -n 's/.*"approval_sha256":"\([a-f0-9]*\)".*/\1/p' "$fixture/preview"; }
reject() { if "$@" > "$fixture/error" 2>&1; then echo "Expected rejection: $*" >&2; exit 1; fi; }
printf '%s' '{"auth_mode":"apikey","OPENAI_API_KEY":"synthetic-codex-secret"}' > "$fixture/local/codex.json"
hydra fleet auth status test --agent codex > "$fixture/status"
grep -q '"credential_state":"absent"' "$fixture/status"
# Status carries no secret and only reads, so it shares the handshake's SSH
# session; a preview is that status and nothing more on the host.
[ "$(wc -l < "$fixture/sessions")" -eq 1 ] || { echo 'auth status is not one SSH session' >&2; exit 1; }
preview codex
[ "$(wc -l < "$fixture/sessions")" -eq 2 ] || { echo 'auth preview is not one SSH session' >&2; exit 1; }
hash="$(approval)"
[ "${#hash}" -eq 64 ]
reject hydra fleet auth copy test --agent codex --source "$fixture/local/codex.json" --approve "$(printf '%064d' 0)"
[ ! -e "$fixture/remote/.codex/auth.json" ]
printf ' ' >> "$fixture/local/codex.json"
reject hydra fleet auth copy test --agent codex --source "$fixture/local/codex.json" --approve "$hash"
preview codex
hash="$(approval)"
for mode in echo partial success-echo; do
    export AUTH_TEST_MODE="$mode"
    if [ "$mode" = success-echo ]; then
        hydra fleet auth copy test --agent codex --source "$fixture/local/codex.json" --approve "$hash" > "$fixture/error"
    else
        reject hydra fleet auth copy test --agent codex --source "$fixture/local/codex.json" --approve "$hash"
    fi
    if grep -q synthetic-codex-secret "$fixture/error"; then exit 1; fi
    [ ! -e "$fixture/remote/.codex/auth.json" ]
done
export AUTH_TEST_MODE=old
reject preview codex
unset AUTH_TEST_MODE
preview codex
approved="$(approval)"
: > "$fixture/sessions"
hydra fleet auth copy test --agent codex --source "$fixture/local/codex.json" --approve "$approved" > "$fixture/copy"
# The credential travels in a session of its own, after the handshake.
[ "$(wc -l < "$fixture/sessions")" -eq 2 ] || { echo 'auth copy is not a status session and a copy session' >&2; exit 1; }
grep -q synthetic-codex-secret "$fixture/remote/.codex/auth.json"
if grep -q synthetic-codex-secret "$fixture/copy"; then exit 1; fi
# Existing destination rotation invalidates approval.
preview codex
printf ' ' >> "$fixture/remote/.codex/auth.json"
reject hydra fleet auth copy test --agent codex --source "$fixture/local/codex.json" --approve "$(approval)"
for agent in pi opencode; do
    if [ "$agent" = pi ]; then directory=.pi/agent; kind=api_key; else directory=.local/share/opencode; kind=api; fi
    mkdir -p "$fixture/remote/$directory"
    printf '{"unrelated":{"type":"%s","key":"keep-me"}}' "$kind" > "$fixture/remote/$directory/auth.json"
    printf '{"anthropic":{"type":"oauth","access":"synthetic-access","refresh":"synthetic-refresh","expires":999999},"other":{"type":"%s","key":"do-not-copy"}}' "$kind" > "$fixture/local/$agent.json"
    reject preview "$agent"
    preview "$agent" anthropic
    hydra fleet auth copy test --agent "$agent" --provider anthropic --source "$fixture/local/$agent.json" --approve "$(approval)" > "$fixture/copy"
    grep -q keep-me "$fixture/remote/$directory/auth.json"
    grep -q synthetic-refresh "$fixture/remote/$directory/auth.json"
    if grep -q do-not-copy "$fixture/remote/$directory/auth.json"; then exit 1; fi
    printf '{"anthropic":{"type":"%s","key":"!touch %s/executed"}}' "$kind" "$fixture" > "$fixture/local/$agent.json"
    reject preview "$agent" anthropic
    [ ! -e "$fixture/executed" ]
    printf '{"anthropic":{"type":"%s","key":"%s"}}' "$kind" "\$ENV_KEY" > "$fixture/local/$agent.json"
    reject preview "$agent" anthropic
done
printf '%s' '{"claudeAiOauth":{"accessToken":"synthetic-access","refreshToken":"synthetic-refresh"}}' > "$fixture/local/claude.json"
preview claude
hydra fleet auth copy test --agent claude --source "$fixture/local/claude.json" --approve "$(approval)" >/dev/null
# Private sources, regular files and safe destination directories are enforced.
chmod 644 "$fixture/local/codex.json"
reject preview codex
chmod 600 "$fixture/local/codex.json"
mv "$fixture/local/codex.json" "$fixture/local/real.json"
ln -s real.json "$fixture/local/codex.json"
reject preview codex
rm "$fixture/local/codex.json"
ln "$fixture/local/real.json" "$fixture/local/codex.json"
reject preview codex
rm "$fixture/local/codex.json"
mv "$fixture/local/real.json" "$fixture/local/codex.json"
chmod 777 "$fixture/remote/.codex"
reject preview codex
grep -q unsafe_store "$fixture/preview"
chmod 700 "$fixture/remote/.codex"
mv "$fixture/remote/.codex" "$fixture/remote/real"
ln -s real "$fixture/remote/.codex"
reject preview codex
rm "$fixture/remote/.codex"
mv "$fixture/remote/real" "$fixture/remote/.codex"
printf '%s\000' '{"OPENAI_API_KEY":"bad"}' > "$fixture/local/codex.json"
reject preview codex
# Login runs the bare executable unless the receiver resolves it off PATH. The
# search includes system directories, so an agent the host itself has installed
# there (such as /usr/local/bin/claude) is resolved too; fixture paths never are.
system_dirs='/usr/local/bin/|/opt/homebrew/bin/|/home/linuxbrew/[.]linuxbrew/bin/|/snap/bin/'
login_execs() { grep -Eq "exec '($system_dirs)?$1'$2" "$fixture/login-argv"; }
for agent in codex pi opencode claude agy cursor; do
    hydra fleet auth login test --agent "$agent"
    grep -q -- '-t' "$fixture/login-argv"
    case "$agent" in cursor) login_execs cursor-agent ' login' ;; *) login_execs "$agent" '' ;; esac
done
for agent in agy cursor; do
    if hydra fleet auth preview test --agent "$agent" > "$fixture/unsupported-copy"; then exit 1; fi
    grep -q invalid_input "$fixture/unsupported-copy"
done
hydra fleet auth login test --agent codex --executable '/private/with space/codex'
grep -q "exec '/private/with space/codex' login --device-auth" "$fixture/login-argv"
# Login returns (fork and wait) and reports the provider's exit status.
if env AUTH_TEST_LOGIN_EXIT=1 "$root/bin/hydra" fleet auth login test --agent claude > "$fixture/login-failed"; then exit 1; fi
grep -q '"code":"login_failed"' "$fixture/login-failed"
if env AUTH_TEST_LOGIN_EXIT=130 "$root/bin/hydra" fleet auth login test --agent claude > "$fixture/login-cancelled"; then exit 1; fi
grep -q '"code":"cancelled"' "$fixture/login-cancelled"
# An installer's ~/.local/bin is off the non-interactive PATH: login resolves it.
# Use an agent the host has not installed in a system search directory, where
# a second candidate would make the resolution ambiguous.
off_path_agent=''
for candidate in claude codex opencode pi; do
    host_copy=0
    for dir in /usr/local/bin /opt/homebrew/bin /home/linuxbrew/.linuxbrew/bin /snap/bin; do
        [ ! -e "$dir/$candidate" ] || host_copy=1
    done
    if [ "$host_copy" = 0 ]; then off_path_agent=$candidate; break; fi
done
if [ -z "$off_path_agent" ]; then
    printf 'SKIP off-PATH login: this host installs every candidate agent in a system directory\n'
else
    mkdir -p "$fixture/remote/.local/bin"
    printf '#!/bin/sh\necho fixture-%s 1.0\n' "$off_path_agent" > "$fixture/remote/.local/bin/$off_path_agent"
    chmod 755 "$fixture/remote/.local/bin/$off_path_agent"
    hydra fleet auth login test --agent "$off_path_agent" > "$fixture/login-ok"
    grep -q '"command":"fleet-auth-login"' "$fixture/login-ok"
    grep -q "exec '$fixture/remote/.local/bin/$off_path_agent'" "$fixture/login-argv"
    # A group-writable candidate is never used.
    chmod 775 "$fixture/remote/.local/bin/$off_path_agent"
    hydra fleet auth login test --agent "$off_path_agent" >/dev/null
    grep -q "exec '$off_path_agent'" "$fixture/login-argv"
    chmod 755 "$fixture/remote/.local/bin/$off_path_agent"
fi
printf 'Agent authentication acceptance passed\n'
