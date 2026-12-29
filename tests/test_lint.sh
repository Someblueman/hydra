#!/bin/sh
# Exercise the shared checker through its real file discovery and installed hook.
set -eu
root="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
fixture="$(mktemp -d "${TMPDIR:-/tmp}/hydra-test.XXXXXX")"
trap 'rm -rf "$fixture"' 0
trap 'exit 130' INT
trap 'exit 143' TERM
trap 'exit 129' HUP
cd "$fixture"
git init -q
mkdir scripts
cp "$root/scripts/lint-shell.sh" scripts/
printf 'lint:\n\t@sh scripts/lint-shell.sh\n' > Makefile
sh "$root/scripts/install-hooks.sh" >/dev/null
printf '#!/bin/sh\nprintf "ok\\n"\n' > 'space name.sh'
printf '#!/bin/sh\nprintf "ok\\n"\n' > 'line
break.sh'
.git/hooks/pre-commit > valid.log 2>&1
# Both ordinary and unusual filenames must reach the same rejecting policy.
for file in 'space name.sh' 'line
break.sh'; do
    printf '#!/bin/sh\n[[ bad ]]\n' > "$file"
    if .git/hooks/pre-commit > invalid.log 2>&1; then
        echo 'lint accepted a bashism in a quoted filename' >&2
        exit 1
    fi
    grep -q SC3010 invalid.log
    printf '#!/bin/sh\nprintf "ok\\n"\n' > "$file"
done
.git/hooks/pre-commit > valid.log 2>&1

# A file that passed is not checked again until its content changes; a file
# that failed is checked every time.
.git/hooks/pre-commit > again.log 2>&1
if ! grep -q ' pass, 0 of them checked now' again.log; then
    echo 'lint rechecked a file that had not changed since it passed' >&2
    exit 1
fi
printf '#!/bin/sh\nprintf "changed\\n"\n' > 'space name.sh'
.git/hooks/pre-commit > changed.log 2>&1
if ! grep -q ' pass, 1 of them checked now' changed.log; then
    echo 'a change to one file did not recheck exactly that file' >&2
    exit 1
fi
printf '#!/bin/sh\n[[ bad ]]\n' > 'space name.sh'
for attempt in first second; do
    if .git/hooks/pre-commit > invalid.log 2>&1; then
        echo "lint accepted a failing file on the $attempt run" >&2
        exit 1
    fi
done
printf '#!/bin/sh\nprintf "ok\\n"\n' > 'space name.sh'

# A pass outside tests/ does not cover the mktemp rule, which applies only there.
# (The command is put together here so that this file passes the rule itself.)
# shellcheck disable=SC2016 # The fixture holds the literal command.
printf '#!/bin/sh\nprintf "%%s\\n" "$(%s)"\n' mktemp > temporary.sh
.git/hooks/pre-commit > valid.log 2>&1
mkdir tests
cp temporary.sh tests/temporary.sh
if .git/hooks/pre-commit > invalid.log 2>&1; then
    echo 'lint accepted a bare mktemp under tests/' >&2
    exit 1
fi
rm -r tests

# A pass that relied on a setting beside the script does not outlive the setting.
mkdir nested
# shellcheck disable=SC2016 # The fixture holds the literal expansion.
printf '#!/bin/sh\nprintf "%%s\\n" $1\n' > nested/unquoted.sh
printf 'disable=SC2086\n' > nested/.shellcheckrc
.git/hooks/pre-commit > valid.log 2>&1
mv nested/.shellcheckrc nested/unused
if .git/hooks/pre-commit > invalid.log 2>&1; then
    echo 'lint reused a pass from a removed ShellCheck setting' >&2
    exit 1
fi
grep -q SC2086 invalid.log
rm -r nested

HYDRA_LINT_NO_CACHE=1 .git/hooks/pre-commit > uncached.log 2>&1
grep -Eq 'Shell files: ([0-9]+) pass, \1 of them checked now' uncached.log
printf 'Shared shell lint and installed hook handle spaces/newlines and reject invalid POSIX scripts; unchanged passing files are skipped\n'
