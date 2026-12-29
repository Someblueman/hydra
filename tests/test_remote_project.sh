#!/bin/sh
# The project step of guided remote setup over a fake SSH boundary: a plan
# before any change, the host cloning from origin or the history sent over
# SSH, no credential or uncommitted file travelling, existing paths kept, a
# lost answer looked up instead of repeated, and `remote setup --project`.
# Every case runs under umask 022 and 002.
set -eu
root="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
# shellcheck disable=SC1091
. "$root/tests/helpers.sh"
fixture="$(test_mktemp_dir)"
fixture="$(cd "$fixture" && pwd -P)"
trap 'rm -rf "$fixture"' 0
test_exit_on_signals
fleet="${HYDRA_FLEET_BIN:?HYDRA_FLEET_BIN is required: run via make test-fleet or make test-one T=remote_project}"
unset CI HYDRA_NONINTERACTIVE

# The fake host is this machine with its own HOME. Git on the host reaches
# origin through the same fake, unless PROJECT_NO_ACCESS is set.
# PROJECT_DROP names a file: before, after or down loses that answer.
mkdir "$fixture/bin"
cat > "$fixture/bin/ssh" <<'SSH'
#!/bin/sh
while [ $# -gt 1 ]; do shift; done
printf '%s\n' "$1" >> "$PROJECT_SSH_LOG"
HOME="$PROJECT_REMOTE_HOME"; export HOME
unset HYDRA_HOME
# The https origin of these cases must fail without a lookup.
GIT_ALLOW_PROTOCOL=ssh:file; export GIT_ALLOW_PROTOCOL
drop="$(cat "$PROJECT_DROP" 2>/dev/null || true)"
[ "$drop" != down ] || { echo 'ssh: connect to host h port 22: Connection refused' >&2; exit 255; }
case "$1" in
    git-upload-pack*) [ -z "${PROJECT_NO_ACCESS:-}" ] || { echo 'Permission denied (publickey).' >&2; exit 255; } ;;
    *mktemp*)
        case "$drop" in
            before) cat >/dev/null; exit 255 ;;
            after) /bin/sh -c "$1" >/dev/null 2>&1 || true; exit 255 ;;
            taken) mkdir "$PROJECT_REMOTE_HOME/late" ;;
        esac ;;
esac
exec /bin/sh -c "$1"
SSH
chmod +x "$fixture/bin/ssh"
PATH="$fixture/bin:$PATH" PROJECT_SSH_LOG="$fixture/ssh.log" PROJECT_DROP="$fixture/drop"
GIT_AUTHOR_NAME=t GIT_AUTHOR_EMAIL=t@example.invalid GIT_COMMITTER_NAME=t GIT_COMMITTER_EMAIL=t@example.invalid
export PATH PROJECT_SSH_LOG PROJECT_DROP GIT_AUTHOR_NAME GIT_AUTHOR_EMAIL GIT_COMMITTER_NAME GIT_COMMITTER_EMAIL

export remote_command="$fleet"
# shellcheck source=/dev/null
. "$root/tests/remote_helpers.sh"
plan_hash() { sed -n 's/.*"plan_sha256":"\([0-9a-f]*\)".*/\1/p' "$1"; }
# json TEXT: the envelope in $out holds TEXT, whose slashes JSON may escape.
json() { sed 's,\\/,/,g' "$out" | grep -Fq -- "$1" || { cat "$out" >&2; fail "the result lacks $1"; }; }
placements() { grep -c 'mktemp' "$PROJECT_SSH_LOG" || true; }
# seed NAME [ALIAS_STATUS]: a set-up host, as the setup core records it.
seed() {
    for dir in "$HYDRA_HOME" "$HYDRA_HOME/fleet" "$HYDRA_HOME/fleet/setup"; do [ -d "$dir" ] || mkdir -m 700 "$dir"; done
    printf '{"schema_version":1,"kind":"remote-setup","name":"%s","destination":"%s-host","ssh_config":"","steps":{"host_key":{"status":"done"},"preflight":{"status":"done","detail":{"home":"%s"}},"provision":{"status":"done"},"agents":{"status":"done"},"verify":{"status":"done"},"alias":{"status":"%s"}},"remote":{"target":"%s-host","ssh_config":"","hydra":"/opt/hydra","home":"","principal":"","project":"","accepted_host_key":"SHA256:fixture","multiplex":false}}' \
        "$1" "$1" "$PROJECT_REMOTE_HOME" "${2:-done}" "$1" > "$(state "$1")"
    chmod 600 "$(state "$1")"
    if [ "${2:-done}" = "done" ]; then
        [ -d "$HYDRA_HOME/fleet/remotes" ] || mkdir -m 700 "$HYDRA_HOME/fleet/remotes"
        printf '{"schema_version":1,"target":"%s-host","hydra":"/opt/hydra","home":"","accepted_host_key":"SHA256:fixture","multiplex":false}' "$1" > "$HYDRA_HOME/fleet/remotes/$1.json"
        chmod 600 "$HYDRA_HOME/fleet/remotes/$1.json"
    fi
    : > "$PROJECT_SSH_LOG"
}
# approve NAME ARGS...: review the plan in $out, then run exactly it.
approve() {
    name=$1; shift
    run 3 "$out" project "$name" "$@" --json; has "$out" '"code":"approval_required"'
    run 0 "$out" project "$name" "$@" --approve "$(plan_hash "$out")" --json; has "$out" '"id":"project","status":"done"'
}
no_leftovers() { [ -z "$(find "$PROJECT_REMOTE_HOME" -name '.hydra-project.*')" ] || fail "a private work directory was left on the host"; }

send_cases() {
    git init -q -b trunk "$repo"
    git -C "$repo" remote add origin 'https://user:sekrit@example.invalid/team/widget.git'
    seed p1
    run 1 "$out" project p1 --from "$fixture" --json; has "$out" '"code":"project_invalid"'
    run 1 "$out" project p1 --from "$repo" --json; has "$out" 'no commit yet'
    mkdir "$repo/.hydra"; printf 'startup:\n' > "$repo/.hydra/config.yml"; echo one > "$repo/file"
    git -C "$repo" add -A; git -C "$repo" commit -qm one
    echo private > "$repo/uncommitted"
    [ ! -s "$PROJECT_SSH_LOG" ] || fail "an unusable repository contacted the host"

    # The plan is shown before anything changes and holds no credential.
    run 3 "$out" project p1 --from "$repo" --json
    has "$out" '"command":"remote-project"'; has "$out" '"method":"send"'; has "$out" '"branch":"trunk"'
    json "\"path\":\"$PROJECT_REMOTE_HOME/widget\""; json '"origin":"https://example.invalid/team/widget.git"'
    json "\"next\":{\"step\":\"project\",\"argv\":[\"hydra\",\"remote\",\"project\",\"p1\",\"--from\",\"$repo\",\"--to\",\"$PROJECT_REMOTE_HOME/widget\",\"--approve\""
    # Only an origin that means the same on the host is named, never its secret.
    while read -r given named; do
        git -C "$repo" config remote.origin.url "$given"
        run 3 "$out" project p1 --from "$repo" --to /nowhere/widget --json
        if [ "$named" = none ]; then lacks "$out" '"origin":'; else json "\"origin\":\"$named\""; fi
        lacks "$out" sekrit
    done <<'ORIGINS'
https://sekrit@forge.invalid/a.git https://forge.invalid/a.git
https://u:sekrit@x@forge.invalid/a@b.git https://forge.invalid/a@b.git
https://forge.invalid/a.git?token=sekrit none
ssh://git@forge.invalid:22/a.git ssh://git@forge.invalid:22/a.git
ssh://git:sekrit@forge.invalid/a.git none
ssh://-oProxyCommand=x/a.git none
git@forge.invalid:team/a.git git@forge.invalid:team/a.git
-x@forge.invalid:a.git none
work:team/a.git none
/srv/a@b:c.git none
file:///srv/a.git none
ext::sekrit none
ORIGINS
    git -C "$repo" remote set-url origin 'https://user:sekrit@example.invalid/team/widget.git'
    run 3 "$out" project p1 --from "$repo" --to "$PROJECT_REMOTE_HOME/widget" --json
    [ "$(placements)" = 0 ] || fail "the checkout was made before approval"
    [ ! -e "$PROJECT_REMOTE_HOME/widget" ] || fail "the path exists before approval"
    hash="$(plan_hash "$out")"
    # A rerun without options is about the project still waiting.
    run 3 "$out" project p1 --json; [ "$(plan_hash "$out")" = "$hash" ] || fail "the waiting project was not found again"
    # A new commit is a new plan.
    echo two > "$repo/file"; git -C "$repo" commit -qam two
    run 1 "$out" project p1 --approve "$hash" --json; has "$out" '"code":"approval_mismatch"'
    [ "$(placements)" = 0 ] || fail "a changed plan ran"
    run 0 "$out" project p1 --approve "$(plan_hash "$out")" --json
    json "\"project\":{\"repository\":\"$repo\",\"path\":\"$PROJECT_REMOTE_HOME/widget\",\"branch\":\"trunk\""
    has "$out" '"hydra_config":true'; has "$out" '"next":null'
    copy="$PROJECT_REMOTE_HOME/widget"
    [ "$(git -C "$copy" rev-parse HEAD)" = "$(git -C "$repo" rev-parse HEAD)" ] || fail "the host has another commit"
    [ "$(git -C "$copy" symbolic-ref --short HEAD)" = trunk ] || fail "the host is on another branch"
    [ "$(git -C "$copy" config --get remote.origin.url)" = https://example.invalid/team/widget.git ] || fail "origin is wrong on the host"
    [ ! -e "$copy/uncommitted" ] || fail "an uncommitted file travelled"
    if grep -rq sekrit "$HYDRA_HOME" "$PROJECT_REMOTE_HOME" "$PROJECT_SSH_LOG"; then fail "the credential in origin travelled"; fi
    no_leftovers

    # The final text names the real path and says that .hydra is not trusted.
    run 0 "$out" project p1 --from "$repo"
    has "$out.err" "hydra fleet spawn p1 --project $copy -- BRANCH --no-agent"; has "$out.err" "hydra fleet init p1 --project $copy -- --trust"
    [ "$(placements)" = 1 ] || fail "a finished project was put there again"
}

path_cases() {
    seed p2
    # A path with spaces and quotes, below a directory that does not exist yet.
    approve p2 --from "$repo" --to "$PROJECT_REMOTE_HOME/a b/it's"
    [ -d "$PROJECT_REMOTE_HOME/a b/it's/.git" ] || fail "the quoted path was not used"
    # Anything else at the path is kept.
    mkdir "$PROJECT_REMOTE_HOME/taken"; echo mine > "$PROJECT_REMOTE_HOME/taken/file"; ln -s nowhere "$PROJECT_REMOTE_HOME/link"
    git init -q "$PROJECT_REMOTE_HOME/other"; mkdir "$PROJECT_REMOTE_HOME/widget/sub"
    for taken in taken link other widget/sub; do
        run 1 "$out" project p2 --from "$repo" --to "$PROJECT_REMOTE_HOME/$taken" --json; has "$out" '"code":"project_exists"'
    done
    [ "$(cat "$PROJECT_REMOTE_HOME/taken/file")" = mine ] || fail "an existing directory changed"
    # A path that appears while the checkout is made is kept too.
    run 3 "$out" project p2 --from "$repo" --to "$PROJECT_REMOTE_HOME/late" --json; hash="$(plan_hash "$out")"
    has "$out" '"id":"project","status":"done"'
    echo taken > "$PROJECT_DROP"
    run 1 "$out" project p2 --from "$repo" --to "$PROJECT_REMOTE_HOME/late" --approve "$hash" --json; has "$out" '"code":"project_exists"'
    : > "$PROJECT_DROP"
    [ -z "$(ls -A "$PROJECT_REMOTE_HOME/late")" ] || fail "a path that appeared meanwhile was written"
    no_leftovers
    run 1 "$out" project p2 --to relative --json; has "$out" '"code":"invalid_input"'
    # A checkout of the same origin that lacks the commit is used as it is.
    git clone -q "$repo" "$PROJECT_REMOTE_HOME/behind"; git -C "$PROJECT_REMOTE_HOME/behind" remote set-url origin https://example.invalid/team/widget.git
    before="$(git -C "$PROJECT_REMOTE_HOME/behind" rev-parse HEAD)"
    echo three > "$repo/file"; git -C "$repo" commit -qam three
    run 0 "$out" project p2 --from "$repo" --to "$PROJECT_REMOTE_HOME/behind" --json; has "$out" 'without your latest commit'
    [ "$(git -C "$PROJECT_REMOTE_HOME/behind" rev-parse HEAD)" = "$before" ] || fail "an existing checkout changed"
    # A revoked project stays out, and an unfinished host has no project step.
    "$fleet" fleet revoke project "$PROJECT_REMOTE_HOME/gone" --reason test --json > /dev/null
    run 1 "$out" project p2 --from "$repo" --to "$PROJECT_REMOTE_HOME/gone" --json; has "$out" '"code":"revoked"'
    # A project that waits can be left out, without contacting the host; one that is there stays.
    seed p4
    run 3 "$out" project p4 --from "$repo" --to "$PROJECT_REMOTE_HOME/left-out" --json; has "$out" '"id":"project","status":"approval_required"'
    : > "$PROJECT_SSH_LOG"
    run 0 "$out" project p4 --skip --json; has "$out" '"id":"project","status":"skipped"'; has "$out" '"next":null'
    run 0 "$out" project p1 --skip --json; has "$out" '"id":"project","status":"done"'
    [ ! -s "$PROJECT_SSH_LOG" ] || fail "leaving a project out contacted the host"
    run 1 "$out" preflight p4 --skip --json; has "$out" '"code":"invalid_input"'
    seed p3 pending
    run 1 "$out" project p3 --from "$repo" --json; has "$out" '"code":"prerequisite_missing"'
    [ ! -s "$PROJECT_SSH_LOG" ] || fail "an unfinished host was contacted"
}

clone_cases() {
    git clone -q --bare "$repo" "$fixture/origin-$mask/widget.git"
    git -C "$repo" remote set-url origin "git@forge:$fixture/origin-$mask/widget.git"
    seed c1
    run 3 "$out" project c1 --from "$repo" --to "$PROJECT_REMOTE_HOME/cloned" --json; has "$out" '"method":"clone"'
    # Without access the same request sends the history instead.
    test_with PROJECT_NO_ACCESS=1 run 3 "$out" project c1 --from "$repo" --to "$PROJECT_REMOTE_HOME/cloned" --json; has "$out" '"method":"send"'
    approve c1 --from "$repo" --to "$PROJECT_REMOTE_HOME/cloned"
    [ "$(git -C "$PROJECT_REMOTE_HOME/cloned" rev-parse HEAD origin/trunk | sort -u)" = "$(git -C "$repo" rev-parse HEAD)" ] || fail "the clone has another commit"
    # A commit that origin does not have is sent.
    echo four > "$repo/file"; git -C "$repo" commit -qam four
    run 3 "$out" project c1 --from "$repo" --to "$PROJECT_REMOTE_HOME/ahead" --json; has "$out" '"method":"send"'
    # History that is not here cannot be sent.
    git clone -q --depth 1 "file://$repo" "$fixture/shallow-$mask"; git -C "$fixture/shallow-$mask" remote remove origin
    run 1 "$out" project c1 --from "$fixture/shallow-$mask" --to "$PROJECT_REMOTE_HOME/shallow" --json; has "$out" 'git fetch --unshallow'
    git -C "$repo" checkout -q --detach
    run 1 "$out" project c1 --from "$repo" --json; has "$out" 'not on a branch'
    git -C "$repo" checkout -q trunk
}

lost_cases() {
    # The answer is lost after the checkout was placed: the rerun finds it.
    seed l1
    run 3 "$out" project l1 --from "$repo" --to "$PROJECT_REMOTE_HOME/lost" --json; hash="$(plan_hash "$out")"
    echo after > "$PROJECT_DROP"
    run 4 "$out" project l1 --from "$repo" --to "$PROJECT_REMOTE_HOME/lost" --approve "$hash" --json
    has "$out" '"code":"outcome_unknown"'; has "$out" '"id":"project","status":"outcome_unknown"'
    echo down > "$PROJECT_DROP"
    run 4 "$out" project l1 --json; has "$out" '"code":"outcome_unknown"'
    : > "$PROJECT_DROP"
    run 0 "$out" project l1 --json; has "$out" '"id":"project","status":"done"'
    [ "$(placements)" = 1 ] || fail "a lost answer was replayed"
    # It is lost before anything ran: nothing is there, and a fresh plan follows.
    seed l2
    run 3 "$out" project l2 --from "$repo" --to "$PROJECT_REMOTE_HOME/lost2" --json; hash="$(plan_hash "$out")"
    echo before > "$PROJECT_DROP"
    run 4 "$out" project l2 --from "$repo" --to "$PROJECT_REMOTE_HOME/lost2" --approve "$hash" --json
    : > "$PROJECT_DROP"
    run 1 "$out" project l2 --json; has "$out" '"code":"project_failed"'; has "$out" '"id":"project","status":"failed"'
    run 3 "$out" project l2 --json; json "\"path\":\"$PROJECT_REMOTE_HOME/lost2\""
    run 0 "$out" project l2 --approve "$(plan_hash "$out")" --json; [ -d "$PROJECT_REMOTE_HOME/lost2/.git" ] || fail "the retry put nothing there"
    no_leftovers
}

guided_cases() {
    rm -rf "$PROJECT_REMOTE_HOME/widget"
    # Without --project a finished setup stays finished and has no project step.
    seed g1
    run 0 "$out" setup g1 --json; has "$out" '"complete":true'; lacks "$out" '"id":"project"'
    run 0 "$out" setup g1; has "$out.err" 'hydra remote project g1'
    # With it the step is the last one, and its approval completes the setup.
    run 1 "$out" setup g1 --project "$fixture" --json; has "$out" '"code":"project_invalid"'
    run 3 "$out" setup g1 --project "$repo" --json; has "$out" '"id":"project","status":"approval_required"'
    has "$out" '"argv":\["hydra","remote","project","g1"'
    run 0 "$out" setup status g1 --json; has "$out" '"next":{"step":"project","argv":\["hydra","remote","project","g1","--json"\]'
    run 3 "$out" setup g1 --json; json "\"repository\":\"$repo\""
    run 0 "$out" project g1 --approve "$(plan_hash "$out")" --json; has "$out" '"next":null'
    run 0 "$out" setup g1 --json; has "$out" '"complete":true'; has "$out" '"id":"project","status":"done"'
    # A relative directory is the one the command runs in.
    rm -rf "$PROJECT_REMOTE_HOME/widget"
    seed g2
    (cd "$repo" && run 3 "$out" setup g2 --project . --json)
    json "\"repository\":\"$repo\""
}

for mask in 022 002; do
    (
        umask "$mask"
        HYDRA_HOME="$fixture/home-$mask" PROJECT_REMOTE_HOME="$fixture/remote-$mask"; export HYDRA_HOME PROJECT_REMOTE_HOME
        mkdir "$PROJECT_REMOTE_HOME" "$fixture/origin-$mask"
        : > "$PROJECT_DROP"
        out="$fixture/out" repo="$fixture/repo-$mask"
        send_cases
        path_cases
        clone_cases
        lost_cases
        guided_cases
    )
done
printf 'Remote project acceptance passed\n'
