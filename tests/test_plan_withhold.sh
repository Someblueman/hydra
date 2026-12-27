#!/bin/sh
# Hydra commits what an agent step leaves on its worker head, but never a new
# file that looks like a secret: those stay untracked in the worktree and are
# listed in the attempt's "withheld" file.
set -u
REPO="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
root="$(mktemp -d "${TMPDIR:-/tmp}/hydra-test.XXXXXX")"
export HYDRA_HOME="$root/home"
# shellcheck source=/dev/null
. "$REPO/tests/helpers.sh"
for library in locks state_v2 workflow_runtime workflow_plan; do
    # shellcheck source=/dev/null
    . "$REPO/lib/$library.sh"
done
trap 'rm -rf "$root"' EXIT

echo "Testing what Hydra leaves out of an agent step's commit"

for name in .env .env.local config/.env.production deploy.pem server.KEY id_rsa id_ed25519.pub \
    credentials credentials.json .netrc keys/store.p12; do
    if workflow_plan_secret_path "$name"; then status=0; else status=1; fi
    assert_success "$status" "'$name' looks like a secret"
done
for name in tokenizer.c src/secret_sharing.md .env.example config/credentials.example \
    keyboard.c tests/token_test.sh docs/keys.md; do
    if workflow_plan_secret_path "$name"; then status=1; else status=0; fi
    assert_success "$status" "'$name' is ordinary work"
done

tree="$root/worker" run="$root/run" attempt="$root/run/steps/implement/attempt-1"
mkdir -p "$tree" "$run" "$attempt"
# An empty excludes file keeps a developer's global gitignore (which often lists
# .env and *.pem) from hiding the secret-looking fixtures from `git add`.
(cd "$tree" && git init -q && git config user.name Test && git config user.email test@example.invalid &&
    git config core.excludesFile /dev/null &&
    printf 'base\n' > README && printf 'old\n' > .env.tracked && git add . &&
    git -c commit.gpgSign=false commit -qm base) || exit 1
printf 'plan-1\tadd-greeting\n' > "$run/graph.tsv"
printf 'run_1\n' > "$run/run-id"
mkdir -p "$tree/src" "$tree/config"
printf 'hello\n' > "$tree/src/greeting.c"
printf 'tokens\n' > "$tree/src/tokenizer.c"
printf 'API_KEY=1\n' > "$tree/.env"
printf 'private\n' > "$tree/config/deploy.pem"
printf 'new\n' > "$tree/.env.tracked"

unset HYDRA_WORKFLOW_OUTPUTS_DIR
if workflow_plan_commit "$run" implement "$tree" "$attempt"; then status=0; else status=1; fi
assert_success "$status" "the agent step is committed"
assert_equal 'Hydra plan add-greeting: implement' "$(git -C "$tree" log -1 --format=%s)" "the commit is Hydra's"
committed="$(git -C "$tree" show --name-only --format= HEAD | sort | tr '\n' ' ')"
assert_equal '.env.tracked src/greeting.c src/tokenizer.c ' "$committed" \
    "ordinary new files and changes to tracked files are committed"
assert_equal "$(printf '.env\nconfig/deploy.pem')" "$(sed -n '1,$p' "$attempt/withheld")" \
    "new files that look like secrets are listed as withheld"
assert_equal "$(printf '?? .env\n?? config/')" "$(git -C "$tree" status --porcelain)" \
    "withheld files stay in the worktree, untracked"
assert_equal "$(git -C "$tree" rev-parse HEAD)" "$(sed -n '1p' "$attempt/commit")" \
    "the attempt records the commit"

# A step that leaves only a secret commits nothing and records the head.
attempt2="$root/run/steps/implement/attempt-2"
mkdir -p "$attempt2"
before="$(git -C "$tree" rev-parse HEAD)"
printf 'more\n' > "$tree/id_ed25519"
if workflow_plan_commit "$run" implement "$tree" "$attempt2"; then status=0; else status=1; fi
assert_success "$status" "a step that left only a secret still succeeds"
assert_equal "$before" "$(git -C "$tree" rev-parse HEAD)" "nothing is committed for it"
if grep -qx 'id_ed25519' "$attempt2/withheld"; then status=0; else status=1; fi
assert_success "$status" "the secret is listed as withheld"

# A tracked example that became a real secret, and a name git would quote.
attempt3="$root/run/steps/implement/attempt-3"
mkdir -p "$attempt3"
printf 'KEY=\nHOST=example\nPORT=1\nUSER=x\nMODE=y\n' > "$tree/.env.example"
(cd "$tree" && git add .env.example && git -c commit.gpgSign=false commit -qm example && rm .env && git mv .env.example .env &&
    printf 'KEY=real\nHOST=example\nPORT=1\nUSER=x\nMODE=y\n' > .env) || exit 1
printf 'private\n' > "$tree/a \"quoted\" name.pem"
if workflow_plan_commit "$run" implement "$tree" "$attempt3"; then status=0; else status=1; fi
assert_success "$status" "a step that renamed a file to a secret succeeds"
assert_equal 'D .env.example' "$(git -C "$tree" show --name-status --format= HEAD | tr '\t' ' ')" "only the removal of the old name is committed"
assert_equal '1 1' "$(grep -cx '.env' "$attempt3/withheld") $(grep -cx 'a "quoted" name.pem' "$attempt3/withheld")" \
    "the renamed file and the quoted name are withheld"

# A repository the agent made inside the worktree would be committed as a bare
# link, its files lost with the worktree.
attempt4="$root/run/steps/implement/attempt-4"
mkdir -p "$attempt4" "$tree/dep"
(cd "$tree/dep" && git init -q && printf 'lib\n' > lib.txt && git add . &&
    git -c user.name=x -c user.email=x@example.invalid -c commit.gpgSign=false commit -qm lib) || exit 1
before="$(git -C "$tree" rev-parse HEAD)"
if workflow_plan_commit "$run" implement "$tree" "$attempt4" > "$root/nested.out" 2>&1; then status=0; else status=1; fi
assert_failure "$status" "a step that leaves a nested repository fails"
grep -q 'dep' "$root/nested.out"
assert_success $? "and names it"
assert_equal "$before" "$(git -C "$tree" rev-parse HEAD)" "nothing is committed for it"
rm -rf "$tree/dep"

# Files .gitignore keeps out of the commit are named, if they are new and no
# tool's cache.
attempt5="$root/run/steps/implement/attempt-5"
mkdir -p "$attempt5" "$tree/build" "$tree/lib" "$tree/node_modules/x"
printf 'old\n' > "$tree/build/old"
printf 'build/\nlib/\nnode_modules/\n' > "$tree/.gitignore"
workflow_plan_ignored "$tree" | grep -v '^lib/' > "$root/run/steps/implement/ignored-before"
printf 'code\n' > "$tree/lib/m.py"
printf 'code\n' > "$tree/lib/n.py"
printf 'result\n' > "$tree/build/new"
printf 'x\n' > "$tree/node_modules/x/index.js"
if workflow_plan_commit "$run" implement "$tree" "$attempt5"; then status=0; else status=1; fi
assert_success "$status" "a step whose work is ignored is committed"
assert_equal 'build/new
lib/' "$(cat "$attempt5/ignored")" "the attempt names the ignored files the agent made, also in a directory that was there"

test_summary
