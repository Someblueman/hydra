#!/bin/sh
# Lock management functions for Hydra
# POSIX-compliant shell script
#
# Provides the shared v1 lock protocol: atomic mkdir acquisition, owner metadata,
# evidence-based local stale-lock cleanup, and same-filesystem replacement helpers.

if [ -n "${_LOCKS_MODULE_LOADED:-}" ]; then
    return 0
fi
_LOCKS_MODULE_LOADED=1

# Hydra's own state, lock and run entries are private whatever the caller's
# umask is (Ubuntu defaults to 002). Readers refuse group- or other-writable
# state, so these helpers scope umask 077 to the creation itself; worktrees,
# agents, tmux and hooks keep inheriting the user's umask. The umask alone is
# not enough: below a directory that carries a default POSIX ACL the kernel
# ignores it and a new directory takes its group bits from that ACL, so each
# directory created here is also set to 0700 explicitly.
# Usage: hydra_private_mkdir <directory>...
hydra_private_mkdir() (
    umask 077
    for _hpm_dir in "$@"; do
        hydra_private_mkdir_one "$_hpm_dir" || exit 1
    done
)

# Creates a directory and its missing parents like mkdir -p; only the
# components it creates are set to 0700, existing ones keep their mode.
# Usage: hydra_private_mkdir_one <directory>
hydra_private_mkdir_one() {
    # macOS chmod takes no "--" (a mode may start with "-"), so a relative
    # name that starts with "-" is passed as ./NAME instead.
    case "$1" in -*) set -- "./$1" ;; esac
    [ -d "$1" ] && return 0
    case "$1" in
        */*) set -- "$1" "${1%/*}" ;;
        *) set -- "$1" . ;;
    esac
    [ -n "$2" ] || set -- "$1" /
    [ "$2" = "$1" ] || hydra_private_mkdir_one "$2" || return 1
    if mkdir "$1" 2>/dev/null; then
        chmod 700 "$1"
    elif [ ! -d "$1" ]; then
        # Repeat the attempt so mkdir reports why it failed.
        mkdir "$1"
    fi
}

# Remove group and other write from your own regular files and directories
# under a Hydra-owned directory, such as outputs a step command wrote with the
# user's umask. Symbolic links are never followed; other owners' entries are
# left unchanged.
# Usage: hydra_private_tree <directory>...
hydra_private_tree() {
    _hptr_uid="$(id -u)"
    _hptr_status=0
    for _hptr_root in "$@"; do
        if [ ! -d "$_hptr_root" ] || [ -L "$_hptr_root" ]; then continue; fi
        find "$_hptr_root" \( -type f -o -type d \) -user "$_hptr_uid" \
            \( -perm -0020 -o -perm -0002 \) -exec chmod go-w {} + 2>/dev/null || _hptr_status=1
    done
    return "$_hptr_status"
}

# Create missing regular files empty and private; existing files keep their
# content and mode, so later redirections into them stay private.
# Usage: hydra_private_touch <file>...
hydra_private_touch() (
    umask 077
    for _hpt_file in "$@"; do
        [ -e "$_hpt_file" ] || [ -L "$_hpt_file" ] || : > "$_hpt_file" || exit 1
    done
)

# Creates directory $1 for this caller alone: false when it exists or when
# another process creates it at the same moment. mkdir's exit status cannot
# decide that: the Rust coreutils Ubuntu ships from 25.10 (0.10.0 in 26.04)
# report success when the directory appears between their own existence
# check and mkdir(2), so two racing callers both "created" it. The shell's
# noclobber creates the claim file with O_EXCL, and exactly one caller gets
# it; a caller that does not must leave the directory to its owner, who
# removes the claim with the rest of it.
hydra_exclusive_mkdir() {
    mkdir "$1" 2>/dev/null || return 1
    (set -C; : > "$1/.claim") 2>/dev/null
}

# Sets _LOCK_HOST_NAME to this host's name as lock owner records carry it.
# The name is asked for once per process.
_LOCK_HOST_NAME=
lock_load_host_name() {
    [ -n "$_LOCK_HOST_NAME" ] ||
        _LOCK_HOST_NAME="$(hostname 2>/dev/null || uname -n 2>/dev/null || echo unknown)"
}

# Sets _LOCK_PROC_PID to this process's PID as /proc gives it, without
# starting a process: /proc/self belongs to the process that looks at it, and
# the one entry of its task directory, the main thread, carries the PID.
# Returns 1, with _LOCK_PROC_PID empty, without such a /proc.
lock_read_proc_pid() {
    _LOCK_PROC_PID=
    for _lock_task in /proc/self/task/*; do
        # A shell is one thread; with more entries this is not the PID.
        [ -z "$_LOCK_PROC_PID" ] || { _LOCK_PROC_PID=; return 1; }
        _LOCK_PROC_PID="${_lock_task##*/}"
    done
    case "$_LOCK_PROC_PID" in
        ''|*[!0-9]*) _LOCK_PROC_PID=; return 1 ;;
    esac
}

# Set when /proc is trusted for that. Libraries are loaded by the top-level
# shell, where the PID is $$: /proc has to give the same here. Where it does
# not (no /proc, one that belongs to another PID namespace, or a library
# loaded by a subshell), a process is asked for the PID instead.
_LOCK_PROC_SELF=
if lock_read_proc_pid && [ "$_LOCK_PROC_PID" = "$$" ]; then
    _LOCK_PROC_SELF=1
fi

# Sets _LOCK_SELF_PID to the PID of the shell process that calls this, which
# in a subshell is not $$: $$ stays the top-level shell's PID. Call it as a
# plain command; inside a command substitution it would name that
# substitution's process. Returns 1, with _LOCK_SELF_PID empty, when the PID
# cannot be found.
lock_load_self_pid() {
    _LOCK_SELF_PID=
    if [ -n "$_LOCK_PROC_SELF" ] && lock_read_proc_pid; then
        _LOCK_SELF_PID="$_LOCK_PROC_PID"
        return 0
    fi
    # The parent of a process started here is this shell.
    _LOCK_SELF_PID="$(exec sh -c 'echo "$PPID"' 2>/dev/null)" || _LOCK_SELF_PID=
    case "$_LOCK_SELF_PID" in
        ''|*[!0-9]*) _LOCK_SELF_PID=; return 1 ;;
    esac
}

# Try once to take a lock, recording the top-level shell ($$) as its owner.
# Usage: try_lock <name> [operation]
# Returns: 0 if the lock was taken, 1 if not
# The owner is $$ because callers of try_lock reserve a name for the whole
# command: generate_session_name runs in a command substitution, and the lock
# it takes is kept by the command after that substitution has ended. A lock
# that guards a section of code is taken with acquire_lock, which records the
# process that runs the section.
try_lock() {
    lock_take "$1" "${2:-$1}" "$$"
}

# Usage: lock_take <name> <operation> <owner-pid>
lock_take() {
    candidate="$1"
    operation="$2"
    _lock_owner="$3"
    # Only lock if HYDRA_HOME is set
    if [ -z "${HYDRA_HOME:-}" ]; then
        return 0
    fi
    lock_dir="$HYDRA_HOME/locks"
    hydra_private_mkdir "$lock_dir" 2>/dev/null || true
    lock_path="$lock_dir/$candidate.lock"

    # The directory is the lock. Metadata is diagnostic and enables safe local
    # recovery; a partially written owner record still remains a held lock.
    # No signal ends the subshell between the two: a lock without an owner is
    # never broken, so an interrupt there would block the project for good.
    lock_load_host_name
    _lock_host="$_LOCK_HOST_NAME"
    _lock_taken=0
    (
        trap '' HUP INT TERM
        umask 077
        hydra_exclusive_mkdir "$lock_path" 2>/dev/null || exit 2
        printf '%s\n' "$_lock_owner" > "$lock_path/pid" &&
        printf '%s\n' "$_lock_host" > "$lock_path/host" &&
        printf '%s\n' "$(date +%s)" > "$lock_path/created_at" &&
        printf '%s\n' "$operation" > "$lock_path/operation"
    ) || _lock_taken=$?
    [ "$_lock_taken" -ne 2 ] || return 1
    if [ "$_lock_taken" -ne 0 ]; then
        rm -f "$lock_path/pid" "$lock_path/host" "$lock_path/created_at" "$lock_path/operation" "$lock_path/.claim"
        rmdir "$lock_path" 2>/dev/null || true
        return 1
    fi
    return 0
}

# Release a lock this process holds.
# Usage: release_lock <name>
# Returns: 0 always (best-effort cleanup)
# The lock is removed when its owner record names this process: $$ for a lock
# of try_lock or of acquire_lock in the top-level shell, or the PID of this
# subshell for a lock acquire_lock took here. Another process's lock is left
# alone. A subshell asks for its own PID only when the record is not $$.
release_lock() {
    candidate="$1"
    if [ -n "${HYDRA_HOME:-}" ] && [ -d "$HYDRA_HOME/locks/$candidate.lock" ]; then
        _rl_path="$HYDRA_HOME/locks/$candidate.lock"
        _rl_pid=
        { IFS= read -r _rl_pid < "$_rl_path/pid"; } 2>/dev/null || :
        if [ -n "$_rl_pid" ] && [ "$_rl_pid" != "$$" ]; then
            # Not the top-level shell's: this subshell's, or somebody else's.
            lock_load_self_pid || :
            [ "$_rl_pid" != "$_LOCK_SELF_PID" ] || _rl_pid="$$"
        fi
        # Empty PID supports pre-v1 metadata-free locks acquired by this process.
        if [ -z "$_rl_pid" ] || [ "$_rl_pid" = "$$" ]; then
            rm -f "$_rl_path/pid" "$_rl_path/host" \
                "$_rl_path/created_at" "$_rl_path/operation" \
                "$_rl_path/head_id" "$_rl_path/run_id" "$_rl_path/.claim" 2>/dev/null || true
            rmdir "$_rl_path" 2>/dev/null || true
        fi
    fi
}

# Acquire a lock with retries, then fail closed.
# Usage: acquire_lock <name> [operation] [tries]
# Tries default to HYDRA_LOCK_RETRIES (default 100, about five seconds: on a
# busy computer another head's change can hold a lock for a second). Sleep 0.05s between tries when supported.
# The operation is recorded in the lock for diagnostics. A lock whose recorded
# owner is a dead process on this host (a holder that was interrupted or
# killed never releases) is broken and the try repeated at once. A lock owned
# by a live process, by another host, or without a complete owner record is
# never broken, however long it has been held.
#
# The owner recorded is the shell process that calls this, which runs the
# locked section and releases the lock. In a subshell that is not $$: with $$
# a subshell that still held the lock after the command that started it was
# killed would own a lock that names a dead process, and the next caller
# would break it and run the same section beside it. The lock must therefore
# be released by the process that acquired it, before that process ends.
# Returns: 0 if acquired, 1 if not
acquire_lock() {
    _al_name="$1"
    _al_operation="${2:-$1}"
    _al_retries="${3:-${HYDRA_LOCK_RETRIES:-100}}"
    _al_i=0
    case "$_al_retries" in
        ''|*[!0-9]*) _al_retries=100 ;;
    esac
    lock_load_self_pid || _LOCK_SELF_PID="$$"
    _al_owner="$_LOCK_SELF_PID"
    while [ "$_al_i" -lt "$_al_retries" ]; do
        if lock_take "$_al_name" "$_al_operation" "$_al_owner"; then
            return 0
        fi
        if [ -n "${HYDRA_HOME:-}" ] &&
            remove_stale_lock_dir "$HYDRA_HOME/locks/$_al_name.lock" 2>/dev/null &&
            lock_take "$_al_name" "$_al_operation" "$_al_owner"; then
            return 0
        fi
        _al_i=$((_al_i + 1))
        if [ "$_al_i" -lt "$_al_retries" ]; then
            sleep 0.05 2>/dev/null || sleep 1
        fi
    done
    return 1
}

# Create a temporary file in the same directory as dest (same filesystem).
# Usage: mktemp_adjacent <dest>
# Returns: temp path on stdout
# The file is private (0600) whatever the caller's umask: mktemp creates it
# with mode 0600 less the umask, and it runs here under umask 077. Callers
# therefore need no chmod before renaming it into place.
mktemp_adjacent() {
    _ma_dest="$1"
    if [ -z "$_ma_dest" ]; then
        return 1
    fi
    # The directory of an ordinary path, without a dirname process. dirname
    # still answers for the forms it treats specially.
    case "$_ma_dest" in
        */|*//*) _ma_dir="$(dirname "$_ma_dest")" ;;
        */*) _ma_dir="${_ma_dest%/*}"; [ -n "$_ma_dir" ] || _ma_dir=/ ;;
        *) _ma_dir=. ;;
    esac
    if [ ! -d "$_ma_dir" ]; then
        hydra_private_mkdir "$_ma_dir" || return 1
    fi
    (umask 077; mktemp "$_ma_dir/.hydra-tmp.XXXXXX")
}

# Atomically replace dest with tmpfile via rename. tmpfile must be same-FS.
# Usage: atomic_replace <dest> <tmpfile>
# Returns: 0 on success, 1 on failure
atomic_replace() {
    _ar_dest="$1"
    _ar_tmp="$2"
    if [ -z "$_ar_dest" ] || [ -z "$_ar_tmp" ] || [ ! -f "$_ar_tmp" ]; then
        return 1
    fi
    mv "$_ar_tmp" "$_ar_dest"
}

# True while a process runs. Usage: process_alive <pid>
process_alive() {
    case "$1" in ''|*[!0-9]*) return 1 ;; esac
    kill -0 "$1" 2>/dev/null || return 1
    # A killed worker whose parent died stays a zombie until init reaps it,
    # which some container inits do late or never; it still answers kill -0
    # but runs nothing, so recovery must not wait on it. An unreadable state
    # keeps the process counted as alive.
    case "$(ps -o stat= -p "$1" 2>/dev/null)" in *Z*) return 1 ;; esac
}

# When a process started, which tells it from a later one with its number.
# Sets PROCESS_START to "<pid> <start>", or to nothing when the system does not
# say; the native driver writes the same (wdr_process_start).
# Usage: process_start <pid>
process_start() {
    PROCESS_START="" _pst_text=""
    if { IFS= read -r _pst_text < "/proc/$1/stat"; } 2>/dev/null; then
        # The command name in parentheses can hold any character.
        _pst_text="${_pst_text##*) }"
        _pst_field=1
        while [ "$_pst_field" -lt 20 ]; do _pst_text="${_pst_text#* }"; _pst_field=$((_pst_field + 1)); done
        _pst_text="${_pst_text%% *}"
    else
        _pst_text="$(LC_ALL=C TZ=UTC0 ps -o lstart= -p "$1" 2>/dev/null | sed 's/^ *//; s/ *$//')" || _pst_text=""
    fi
    [ -z "$_pst_text" ] || PROCESS_START="$1 $_pst_text"
}

# True while the process a record names runs. After a restart of the computer
# the number can belong to another program. A record without a start, or about
# another process, does not tell: then a running process counts.
# Usage: process_same <pid> <start-file>
process_same() {
    process_alive "$1" || return 1
    _psa_recorded=""
    { IFS= read -r _psa_recorded < "$2"; } 2>/dev/null || :
    case "$_psa_recorded" in "$1 "*) ;; *) return 0 ;; esac
    process_start "$1"
    [ -z "$PROCESS_START" ] || [ "$PROCESS_START" = "$_psa_recorded" ]
}

# Return success only for a lock owned by a dead process on this host.
# Usage: lock_dir_is_stale <lock-directory>
lock_dir_is_stale() {
    _ldis_path="$1"
    [ -d "$_ldis_path" ] || return 1
    _ldis_pid=
    _ldis_owner_host=
    { IFS= read -r _ldis_pid < "$_ldis_path/pid"; } 2>/dev/null || :
    { IFS= read -r _ldis_owner_host < "$_ldis_path/host"; } 2>/dev/null || :
    lock_load_host_name
    _ldis_host="$_LOCK_HOST_NAME"
    case "$_ldis_pid" in ''|*[!0-9]*) return 1 ;; esac
    [ "$_ldis_owner_host" = "$_ldis_host" ] || return 1
    ! process_alive "$_ldis_pid"
}

# True when another live process on this host has announced that it is
# breaking this lock.
# Usage: lock_breaker_active <lock-directory> <own-claim-file>
lock_breaker_active() {
    for _lba_claim in "$1".breaking.*; do
        [ "$_lba_claim" != "$2" ] || continue
        [ -f "$_lba_claim" ] || continue
        _lba_pid="${_lba_claim##*.breaking.}"
        if process_alive "$_lba_pid"; then return 0; fi
    done
    return 1
}

# Break a lock whose owner is a dead process on this host.
# Usage: remove_stale_lock_dir <lock-directory>
# Returns: 0 when this caller removed the lock, 1 otherwise
#
# Checking the owner and then deleting the directory is not enough: of two
# callers that both saw the dead owner, the slower one would delete the lock
# the faster one, or anybody else, acquired in between. As the .claim of
# hydra_exclusive_mkdir decides who created a lock, a claim decides who may
# break one:
#   1. Announce: create <lock>.breaking.<pid of this process> next to the lock.
#   2. Look for other announcements. One from a live process means that
#      process may be at step 3 or 4, so withdraw and report failure. Of two
#      breakers at least one sees the other, because each announces before it
#      looks; when both withdraw, their callers retry.
#   3. Check the owner again. No other breaker is past step 2 and a dead owner
#      releases nothing, so a lock that is stale now stays this one until
#      step 4. A lock acquired since the first look has a live owner and is
#      left alone.
#   4. Rename the directory out of the way, which frees the name in one step,
#      and delete it under its new name.
# The claim lies beside the lock, never in it, so a live owner's record and
# its release are not touched. A breaker that dies leaves its claim behind;
# a claim counts only while its process is alive, and a dead one is harmless
# and is never deleted by others (its PID may belong to a new process that
# has just announced under the same name). Only a lock whose recorded host is
# this one gets as far as a claim, so the PID in a claim's name is a local one.
#
# Besides the locks of acquire_lock this accepts the admission lock
# ($HYDRA_HOME/admission/lock, lib/admission.sh), which keeps the same owner
# record in a directory of its own.
remove_stale_lock_dir() {
    _rsld_path="$1"
    [ -n "${HYDRA_HOME:-}" ] || return 1
    case "$_rsld_path" in
        "$HYDRA_HOME"/locks/*.lock|"$HYDRA_HOME"/admission/lock) ;;
        *) return 1 ;;
    esac
    lock_dir_is_stale "$_rsld_path" || return 1
    lock_load_self_pid || return 1
    _rsld_self="$_LOCK_SELF_PID"
    _rsld_claim="$_rsld_path.breaking.$_rsld_self"
    (umask 077; : > "$_rsld_claim") 2>/dev/null || return 1
    _rsld_status=1
    if ! lock_breaker_active "$_rsld_path" "$_rsld_claim" && lock_dir_is_stale "$_rsld_path"; then
        _rsld_grave="$_rsld_path.dead.$_rsld_self"
        if mv -f "$_rsld_path" "$_rsld_grave" 2>/dev/null; then
            _rsld_status=0
            # A leftover directory of that name received the lock as a
            # subdirectory; both levels are emptied of what a lock holds.
            for _rsld_dir in "$_rsld_grave/${_rsld_path##*/}" "$_rsld_grave"; do
                [ -d "$_rsld_dir" ] || continue
                rm -f "$_rsld_dir/pid" "$_rsld_dir/host" "$_rsld_dir/created_at" "$_rsld_dir/operation" \
                    "$_rsld_dir/head_id" "$_rsld_dir/run_id" "$_rsld_dir/.claim" 2>/dev/null || true
                rmdir "$_rsld_dir" 2>/dev/null || true
            done
        fi
    fi
    rm -f "$_rsld_claim"
    return "$_rsld_status"
}

# Remove lock directories with dead same-host owner evidence.
# Usage: clean_stale_locks
# Returns: Number removed on stdout
clean_stale_locks() {
    if [ -z "${HYDRA_HOME:-}" ] || [ ! -d "$HYDRA_HOME/locks" ]; then
        printf '%s' "0"
        return 0
    fi
    _cleaned=0
    # Collect paths first; removal rechecks owner evidence to avoid a race.
    _stale_list="$(find "$HYDRA_HOME/locks" -name "*.lock" -type d 2>/dev/null || true)"
    if [ -n "$_stale_list" ]; then
        while IFS= read -r _lock_dir; do
            [ -n "$_lock_dir" ] || continue
            if remove_stale_lock_dir "$_lock_dir" 2>/dev/null; then
                _cleaned=$((_cleaned + 1))
            fi
        done <<EOF
$_stale_list
EOF
    fi
    printf '%s' "$_cleaned"
}
