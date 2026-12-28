#!/bin/sh
# hydra state verify over a store in which every head is damaged in its own
# way. The check in hydra-fleet and state_v2_verify, which a snapshot without a
# native helper still uses, have to report the same faults in the same words.
# shellcheck disable=SC2016,SC2034 # damage evaluates its text later.
set -u
REPO="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
HYDRA_BIN="$REPO/bin/hydra"
HYDRA_LIB_DIR="$REPO/lib"
root="$(mktemp -d "${TMPDIR:-/tmp}/hydra-test.XXXXXX")"
root="$(cd "$root" && pwd -P)"
export HYDRA_HOME="$root/home" HYDRA_LIB_DIR HYDRA_NONINTERACTIVE=1
# shellcheck source=/dev/null
. "$REPO/tests/helpers.sh"
cleanup() { cd / && rm -rf "$root"; }
trap cleanup EXIT
test_exit_on_signals
mkdir -p "$HYDRA_HOME" "$root/repo"
for library in output locks identity state_v2 cmd_fleet events; do
    # shellcheck source=/dev/null
    . "$HYDRA_LIB_DIR/$library.sh"
done
test_git_repo "$root/repo"
cd "$root/repo" || exit 1
git commit -q --allow-empty -m base
project="$(hydra_ensure_project_id)"
first="$(state_v2_create_head "$project" first first claude - 100 - - "$root/repo")"
projects="$HYDRA_STATE_V2_ROOT/projects"
heads="$projects/$project/heads"
instance="$(cat "$heads/$first/current-instance")"
event_emit "$project" "$first" "$instance" head.created >/dev/null
event_emit "$project" "$first" "$instance" head.started >/dev/null
event_emit "$project" "$first" "$instance" head.stopped >/dev/null

# Usage: compare <name>
# Leaves what hydra state verify said in $root/new.
compare() {
    (state_v2_verify && echo 'State is valid') > "$root/old.out" 2> "$root/old"
    status=$?
    "$HYDRA_BIN" state verify > "$root/new.out" 2> "$root/new"
    assert_equal "$status" "$?" "$1: the same exit status"
    # The utilities of the shell version also say what they could not read.
    grep -E '^(state v2|events):' "$root/old" > "$root/old.said"
    diff "$root/old.said" "$root/new" > "$root/differs"
    assert_equal '' "$(cat "$root/differs")" "$1: the same words"
    cmp -s "$root/old.out" "$root/new.out"
    assert_success $? "$1: the same answer"
}
compare 'a sound store'
assert_equal 'State is valid' "$(cat "$root/new.out")" 'which is valid'

# Each line of damage is a command run in a new copy of the head, where i is
# the directory of its instance.
number=0
: > "$root/sound"
damage() {
    number=$((number + 1))
    head="head_$(printf '%04x' "$number")"
    cp -R "$heads/$first" "$heads/$head"
    (
        cd "$heads/$head" || exit 1
        echo "$head" > head-id; echo "branch $number" > branch
        i="instances/$instance"
        eval "$1"
    )
    [ "${2:-}" != sound ] || echo "$head" >> "$root/sound"
}
damage : sound
for file in head-id branch session profile group created-at dependencies pr current-instance desired-state \
    completion-policy worktree base-ref terminal-mode; do
    damage "rm -f $file"
    damage ": > $file"
    damage "echo > $file"
    damage "printf 'x\ny\n' > $file"
    damage "printf '%s\r\n' \"\$(cat $file)\" > $file"
    damage "rm -f $file; mkdir $file"
done
for file in instance-id session started-at observed-status observed-source observed-confidence observed-at \
    observed-exit-code provider-session-id terminal-mode; do
    damage "rm -f \$i/$file"
    damage ": > \$i/$file"
    damage "printf 'x\ny\n' > \$i/$file"
    damage "echo - > \$i/$file"
done
damage 'printf %s "$(cat session)" > session' sound
damage 'rm terminal-mode "$i/terminal-mode"' sound
damage 'for f in terminal-mode "$i/terminal-mode"; do echo headless > "$f"; done; for f in session "$i/session"; do echo - > "$f"; done' sound
damage 'for f in terminal-mode "$i/terminal-mode"; do printf "other\nheadless\n" > "$f"; done' sound
damage 'for f in terminal-mode "$i/terminal-mode"; do echo other > "$f"; done'
damage 'echo headless > terminal-mode'
damage 'echo headless > "$i/terminal-mode"'
damage 'echo headless > terminal-mode; echo - > session'
damage 'echo zz > desired-state'
damage 'echo "running " > desired-state'
damage 'echo zz > completion-policy'
damage 'for s in running headless stopping stopped; do echo "$s" > desired-state; done; echo either > completion-policy' sound
damage 'rm task'
damage 'rm scopes'
damage 'rm task; mkdir task'
damage ': > task' sound
damage 'rm -r "$i"'
damage 'rm -r instances'
damage 'echo ../../x > current-instance'
damage 'mv "$i" instances/instance_zz; echo instance_zz > current-instance; echo instance_zz > instances/instance_zz/instance-id'
damage 'echo "branch 1" > branch'
damage 'echo "a*[c" > branch' sound
damage 'echo "a*[b" > branch'
damage 'echo "a*[b" > branch'
e=events/events.jsonl
damage "rm $e"
damage "rm -r events"
damage ": > $e" sound
damage "echo >> $e"
damage "echo garbage >> $e"
damage "printf '{}' >> $e"
damage "sed -n 1p $e >> $e"
damage "sed 2d $e > e; mv e $e"
damage "sed 1d $e > e; mv e $e" sound
damage "printf %s \"\$(cat $e)\" > e; mv e $e" sound
damage "printf '%s\r\n' \"\$(cat $e)\" > e; mv e $e"
damage "sed 's/^/ /' $e > e; mv e $e"
damage "sed 's/\"sequence\":2/\"sequence\":02/' $e > e; mv e $e"
damage "sed 's/\"sequence\":1,/\"sequence\":0,/' $e > e; mv e $e"
damage "sed 's/\"sequence\":2,/\"sequence\":2 ,/' $e > e; mv e $e"
damage "sed 's/\"sequence\":2,/\"sequence\":x,\"sequence\":2,/' $e > e; mv e $e" sound
damage "sed 's/\"sequence\":1,/\"sequence\":4294967293,/; s/\"sequence\":2,/\"sequence\":4294967294,/; 3d' $e > e; mv e $e" sound
damage "sed 's/\"sequence\":2,/\"sequence\":4294967295,/' $e > e; mv e $e"
damage "sed 's/\"sequence\":2,/\"sequence\":18446744073709551618,/' $e > e; mv e $e"
for member in schema_version event_id project_id head_id instance_id; do
    damage "sed '2s/\"$member\":/\"other\":/' $e > e; mv e $e"
done
damage "sed '2s/\"project_id\":\"project_/\"project_id\":\"p/' $e > e; mv e $e"
# A record of 32768 bytes is the longest one.
for size in 32768 32769; do
    damage "line=\"\$(sed -n 1p $e)\"; line=\"\${line%?}\"; fill=\$(($size - \${#line} - 7)); { printf '%s,\"x\":\"' \"\$line\"; awk -v n=\$fill 'BEGIN { while (n-- > 0) printf \"x\" }'; printf '\"}\n'; } > e; mv e $e"
done
damage "cp $e \"\$i/activity.jsonl\"" sound
damage 'echo "{}" > "$i/activity.jsonl"'
damage 'mkdir instances/instance_old; echo "{}" > instances/instance_old/activity.jsonl'
damage "rm $e; echo '{}' > \"\$i/activity.jsonl\"; echo x > head-id; echo 'branch 1' > branch"
damage 'mkdir "$i/activity.jsonl"' sound
damage "chmod 755 ." sound
: > "$heads/head_ffff"
cp -R "$heads/$first" "$heads/head_odd"
cp -R "$heads/$first" "$heads/head_"
compare "$number damaged heads"
assert_equal 1 "$status" 'the store is not valid'
wrong=''
while read -r head; do ! grep -q "/$head\(/.*\)\{0,1\}\$" "$root/new" || wrong="$wrong $head"; done < "$root/sound"
assert_equal '' "$wrong" 'no sound head is reported'
# events: faults inside a log name the line, not the head.
assert_equal "$(grep -c 'at line' "$root/old.said")" "$(grep -c 'at line' "$root/new")" 'every fault inside a log is reported'
reached=0; [ "$(wc -l < "$root/new")" -gt 130 ] || reached=1
assert_success "$reached" 'the corpus does reach the checks'
rm -rf "$heads"

mkdir -p "$projects/project_odd" "$projects/project_ab/heads"
echo project_ab > "$projects/project_ab/project-id"; echo /x > "$projects/project_ab/repo-root"
compare 'projects without heads, one of them with a wrong name'
echo x >> "$projects/project_ab/repo-root"
compare 'a project with two roots'
: > "$projects/project_ab/repo-root"; compare 'a project without its root'
rm -rf "$projects"; compare 'no projects'
version="$HYDRA_STATE_V2_ROOT/schema-version"
echo 3 > "$version"; compare 'another schema version'
printf '2\n2\n' > "$version"; compare 'two schema versions'
rm "$version"; compare 'no schema version'

# One head or many, the same programs are started.
test_log_programs "$root/programs" sed awk grep basename cat
PATH="$root/programs:$PATH" "$HYDRA_BIN" state verify >/dev/null 2>&1
assert_equal 0 "$(grep -c . "$root/programs/calls")" 'no program is started to read the records'
test_summary
