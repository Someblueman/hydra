#!/bin/sh
# Typed context packs and recoverable sync/land helpers.

integration_require_clean() {
    _irc_worktree="$1"
    _irc_label="$2"
    [ -d "$_irc_worktree" ] || { echo "Error: $_irc_label worktree is unavailable" >&2; return 1; }
    if ! _irc_dirty="$(git -C "$_irc_worktree" status --porcelain=v1)"; then
        echo "Error: $_irc_label status cannot be read; nothing was changed" >&2
        return 1
    fi
    if [ -n "$_irc_dirty" ]; then
        echo "Error: $_irc_label has dirty or untracked work; nothing was changed" >&2
        return 1
    fi
}

# True for a worktree with changes, or whose status cannot be read.
integration_worktree_dirty() {
    if ! _iwd_status="$(git -C "$1" status --porcelain=v1 2>/dev/null)"; then return 0; fi
    [ -n "$_iwd_status" ]
}

integration_gate_approved() {
    _iga_branch="$1"
    _iga_name="$2"
    parallel_validate_name "$_iga_name" || return 1
    parallel_head_load "$_iga_branch" || return 1
    _iga_dir="$LIFECYCLE_HEAD_DIR/gates/$_iga_name"
    [ -n "$(sed -n '1p' "$_iga_dir/approved-by" 2>/dev/null || true)" ] && parallel_gate_current "$_iga_dir"
}

# Broader than what Hydra leaves out of its own commits (secret in
# src/fleet/steps/commit.c), which it includes: a refused file can be renamed,
# but a leaked one cannot be taken back.
integration_sensitive_path() {
    _isp_path="$(printf '%s' "$1" | tr '[:upper:]' '[:lower:]')"
    case "${_isp_path##*/}" in
        *.example|*.sample|*.template|*.dist) ;;
        *.jks|*.keystore|id_dsa*|id_ecdsa*|id_ed25519*|.netrc|.npmrc|.pypirc) return 0 ;;
    esac
    case "$_isp_path" in
        .env|*/.env|.env.*|*/.env.*|*.pem|*.key|*credentials*|*secret*|*token*|*id_rsa*|*.p12|*.pfx) return 0 ;;
        *) return 1 ;;
    esac
}

# Usage: integration_manifest_row <kind> <file in the pack being written>
integration_manifest_row() {
    printf '%s\t%s\t%s\t%s\n' "$1" "$2" \
        "$(LC_ALL=C wc -c < "$_icc_tmp/$2" | tr -d ' ')" \
        "$(git hash-object "$_icc_tmp/$2")" >> "$_icc_tmp/manifest.tsv"
}

integration_context_create() {
    _icc_branch="$1"
    _icc_diff="$2"
    _icc_files="$3"
    _icc_notes="$4"
    _icc_history="$5"
    _icc_artifacts="$6"
    parallel_head_load "$_icc_branch" || return 1
    _icc_head="$PARALLEL_HEAD_ID"
    _icc_worktree="$PARALLEL_WORKTREE"
    _icc_base="$PARALLEL_BASE_REF"
    _icc_pack="$(hydra_new_id pack "$_icc_head|context")" || return 1
    _icc_root="$PARALLEL_HEAD_DIR/context-packs"
    _icc_lock="context_${_icc_head}"
    acquire_lock "$_icc_lock" "typed context pack" || return 1
    hydra_private_mkdir "$_icc_root" || { release_lock "$_icc_lock"; return 1; }
    _icc_tmp="$(mktemp -d "$_icc_root/.pack.XXXXXX")" || {
        release_lock "$_icc_lock"; return 1;
    }
    if ! state_v2_write_scalar "$_icc_tmp/pack-id" "$_icc_pack" || \
       ! state_v2_write_scalar "$_icc_tmp/schema-version" 1 || \
       ! state_v2_write_scalar "$_icc_tmp/head-id" "$_icc_head" || \
       ! state_v2_write_scalar "$_icc_tmp/created-at" "$(date +%s)"; then
        rm -rf "$_icc_tmp"; release_lock "$_icc_lock"; return 1
    fi

    hydra_private_touch "$_icc_tmp/manifest.tsv" || { rm -rf "$_icc_tmp"; release_lock "$_icc_lock"; return 1; }
    if [ -n "$_icc_files" ]; then
        while IFS= read -r _icc_file; do
            [ -n "$_icc_file" ] || continue
            parallel_validate_path_pattern "$_icc_file" || { rm -rf "$_icc_tmp"; release_lock "$_icc_lock"; return 1; }
            integration_sensitive_path "$_icc_file" && {
                echo "Error: refusing sensitive manifest path '$_icc_file'" >&2
                rm -rf "$_icc_tmp"; release_lock "$_icc_lock"; return 1
            }
            [ -f "$_icc_worktree/$_icc_file" ] || { rm -rf "$_icc_tmp"; release_lock "$_icc_lock"; return 1; }
            _icc_bytes="$(LC_ALL=C wc -c < "$_icc_worktree/$_icc_file" | tr -d ' ')"
            _icc_hash="$(git hash-object "$_icc_worktree/$_icc_file")"
            printf 'file\t%s\t%s\t%s\n' "$_icc_file" "$_icc_bytes" "$_icc_hash" >> "$_icc_tmp/manifest.tsv"
        done <<EOF
$_icc_files
EOF
    fi
    if [ "$_icc_diff" -eq 1 ]; then
        _icc_changed="$(parallel_changed_files "$_icc_worktree" "$_icc_base")" || {
            rm -rf "$_icc_tmp"; release_lock "$_icc_lock"; return 1;
        }
        while IFS= read -r _icc_path; do
            [ -n "$_icc_path" ] || continue
            integration_sensitive_path "$_icc_path" && {
                echo "Error: refusing diff containing sensitive path '$_icc_path'" >&2
                rm -rf "$_icc_tmp"; release_lock "$_icc_lock"; return 1
            }
        done <<EOF
$_icc_changed
EOF
        hydra_private_touch "$_icc_tmp/diff.patch" || { rm -rf "$_icc_tmp"; release_lock "$_icc_lock"; return 1; }
        git -C "$_icc_worktree" diff --binary "$_icc_base" -- > "$_icc_tmp/diff.patch" || {
            rm -rf "$_icc_tmp"; release_lock "$_icc_lock"; return 1;
        }
        integration_manifest_row diff diff.patch
    fi
    if [ -n "$_icc_notes" ]; then
        state_v2_write_text "$_icc_tmp/notes.txt" "$_icc_notes
" || { rm -rf "$_icc_tmp"; release_lock "$_icc_lock"; return 1; }
        integration_manifest_row notes notes.txt
    fi
    case "$_icc_history" in ''|*[!0-9]*) rm -rf "$_icc_tmp"; release_lock "$_icc_lock"; return 1 ;; esac
    if [ "$_icc_history" -gt 0 ]; then
        [ "$_icc_history" -le 100 ] || { rm -rf "$_icc_tmp"; release_lock "$_icc_lock"; return 1; }
        hydra_private_touch "$_icc_tmp/history.tsv" || { rm -rf "$_icc_tmp"; release_lock "$_icc_lock"; return 1; }
        git -C "$_icc_worktree" log -n "$_icc_history" --format='%H%x09%aI%x09%s' > "$_icc_tmp/history.tsv" || {
            rm -rf "$_icc_tmp"; release_lock "$_icc_lock"; return 1;
        }
        integration_manifest_row history history.tsv
    fi
    if [ -n "$_icc_artifacts" ]; then
        hydra_private_touch "$_icc_tmp/artifacts.tsv" || { rm -rf "$_icc_tmp"; release_lock "$_icc_lock"; return 1; }
        while IFS= read -r _icc_artifact; do
            [ -n "$_icc_artifact" ] || continue
            case "$_icc_artifact" in *'	'*|*'
'*) rm -rf "$_icc_tmp"; release_lock "$_icc_lock"; return 1 ;; esac
            if [ -f "$_icc_artifact" ]; then
                printf '%s\t%s\t%s\n' "$_icc_artifact" \
                    "$(LC_ALL=C wc -c < "$_icc_artifact" | tr -d ' ')" \
                    "$(git hash-object "$_icc_artifact")" >> "$_icc_tmp/artifacts.tsv"
            else
                printf '%s\t-\t-\n' "$_icc_artifact" >> "$_icc_tmp/artifacts.tsv"
            fi
        done <<EOF
$_icc_artifacts
EOF
        integration_manifest_row artifact-references artifacts.tsv
    fi
    if ! mv "$_icc_tmp" "$_icc_root/$_icc_pack"; then
        rm -rf "$_icc_tmp"; release_lock "$_icc_lock"; return 1
    fi
    release_lock "$_icc_lock"
    printf '%s\n' "$_icc_root/$_icc_pack"
}

integration_release_locks() {
    for _irl_lock in "$@"; do
        [ -z "$_irl_lock" ] || release_lock "$_irl_lock"
    done
}

# True when Git may hold only a part of the history here, or borrows it from a
# repository or server that can drop it: a shallow or partial clone, or one with
# alternates. The same when a fetch may prune the ref that keeps commits, because
# a remote's fetch writes to refs/hydra or to all of refs. A bundle that builds on commits kept here is not safe there.
# Usage: integration_history_borrowed <worktree>
integration_history_borrowed() {
    # Two lines: whether it is shallow, and its objects as a path from there.
    _ihb_facts="$(git -C "$1" rev-parse --is-shallow-repository --git-path objects 2>/dev/null)" || return 0
    case "$_ihb_facts" in 'false
'?*) ;; *) return 0 ;; esac
    _ihb_objects="${_ihb_facts#*
}"
    case "$_ihb_objects" in /*) ;; *) _ihb_objects="$1/$_ihb_objects" ;; esac
    [ -d "$_ihb_objects" ] && [ ! -s "$_ihb_objects/info/alternates" ] || return 0
    # Git marks the packs that a partial clone receives.
    for _ihb_pack in "$_ihb_objects"/pack/*.promisor; do
        [ ! -e "$_ihb_pack" ] || return 0
    done
    git -C "$1" config --get-regexp '^remote\..*\.fetch$' ':refs/(\*|hydra)' >/dev/null 2>&1
}

# Usage: integration_bundle_write <worktree> <commit> <file> [<commit to leave out>]
# True when the file is a valid bundle here whose HEAD is that commit.
integration_bundle_write() {
    if [ -n "${4:-}" ]; then
        (umask 077; git --no-replace-objects -C "$1" bundle create "$3" HEAD --not "$4") >/dev/null 2>&1 || return 1
    else
        (umask 077; git -C "$1" bundle create "$3" HEAD) >/dev/null 2>&1 || return 1
    fi
    _ibw_text="$(git -C "$1" bundle verify "$3" 2>/dev/null)" || return 1
    printf '%s\n' "$_ibw_text" | grep -Fqx "$2 HEAD"
}

# The ref that keeps what the bundle of one archive builds on.
# Usage: integration_archive_ref <run-id>
integration_archive_ref() { printf 'refs/hydra/archive/%s\n' "$1"; }

# Save the checked-out commit before a merge, to be fetched back into this
# repository. The bundle holds the commits since the one shared with the merged
# work, at least the last one, and a ref keeps the older ones it builds on, even
# when every branch is rewritten and Git collects garbage. Where that is not
# safe or not possible, the bundle holds the whole history.
# Usage: integration_bundle <worktree> <commit> <merged commit> <file> <ref>
integration_bundle() {
    if ! integration_history_borrowed "$1" && \
       _ib_base="$(git --no-replace-objects -C "$1" merge-base "$2" "$3" 2>/dev/null)"; then
        # Git refuses an empty bundle, so nothing new still saves one commit.
        [ "$_ib_base" != "$2" ] || _ib_base="$2^@"
        if git -C "$1" update-ref "$5" "$2" 2>/dev/null; then
            ! integration_bundle_write "$1" "$2" "$4" "$_ib_base" || return 0
            git -C "$1" update-ref -d "$5" 2>/dev/null || true
        fi
    fi
    integration_bundle_write "$1" "$2" "$4"
}

# Caller holds the per-head integration lock.
integration_archive_locked() {
    _ia_branch="$1"
    _ia_kind="$2"
    _ia_source="$3"
    _ia_worktree="$4"
    parallel_head_load "$_ia_branch" || return 1
    _ia_run="$(hydra_new_id run "$PARALLEL_HEAD_ID|$_ia_kind")" || return 1
    _ia_root="$PARALLEL_HEAD_DIR/archives/$_ia_kind/$_ia_run"
    hydra_private_mkdir "$_ia_root" || return 1
    _ia_pre="$(git -C "$_ia_worktree" rev-parse HEAD)" || return 1
    # The bundle and merge transcripts are archive evidence, not worktree files.
    if ! state_v2_write_scalar "$_ia_root/run-id" "$_ia_run" || \
       ! state_v2_write_scalar "$_ia_root/pre-head" "$_ia_pre" || \
       ! state_v2_write_scalar "$_ia_root/source" "$_ia_source" || \
       ! state_v2_write_scalar "$_ia_root/created-at" "$(date +%s)" || \
       ! hydra_private_touch "$_ia_root/merge.stdout" "$_ia_root/merge.stderr" || \
       ! integration_bundle "$_ia_worktree" "$_ia_pre" "$_ia_source" "$_ia_root/pre-operation.bundle" "$(integration_archive_ref "$_ia_run")"; then
        return 1
    fi
    INTEGRATION_ARCHIVE_DIR="$_ia_root"
    INTEGRATION_RUN_ID="$_ia_run"
    export INTEGRATION_ARCHIVE_DIR INTEGRATION_RUN_ID
}

# True when Git predicts that merging two commits conflicts.
# Usage: integration_merge_conflicts <worktree> <left> <right>
integration_merge_conflicts() {
    _imc_status=0
    git -C "$1" merge-tree --write-tree "$2" "$3" >/dev/null 2>&1 || _imc_status=$?
    case "$_imc_status" in 0) return 1 ;; 1) return 0 ;; esac
    # Git before 2.38 has no --write-tree: its trial merge prints the markers.
    _imc_base="$(git -C "$1" merge-base "$2" "$3" 2>/dev/null)" || return 0
    git -C "$1" merge-tree "$_imc_base" "$2" "$3" 2>/dev/null | LC_ALL=C grep -q '^+<<<<<<< '
}

integration_merge_dry_run() {
    _imdr_worktree="$1"
    _imdr_left="$2"
    _imdr_right="$3"
    git -C "$_imdr_worktree" merge-base "$_imdr_left" "$_imdr_right" >/dev/null || return 1
    if integration_merge_conflicts "$_imdr_worktree" "$_imdr_left" "$_imdr_right"; then
        echo "Merge simulation predicts a conflict"
        return 1
    fi
    echo "Merge simulation completed without a predicted conflict"
}

integration_sync() {
    _is_branch="$1"
    _is_source="$2"
    _is_gate="$3"
    _is_dry="$4"
    parallel_head_load "$_is_branch" || return 1
    _is_worktree="$PARALLEL_WORKTREE"
    _is_integration_lock="integration_${PARALLEL_HEAD_ID}"
    _is_gate_lock="gate_${PARALLEL_HEAD_ID}_${_is_gate}"
    acquire_lock "$_is_integration_lock" "sync operation" || return 1
    acquire_lock "$_is_gate_lock" "sync gate barrier" || {
        release_lock "$_is_integration_lock"
        return 1
    }
    _is_status=0
    integration_sync_locked || _is_status=$?
    integration_release_locks "$_is_gate_lock" "$_is_integration_lock"
    return "$_is_status"
}

# The part of integration_sync that runs under its locks, on its variables.
integration_sync_locked() {
    integration_require_clean "$_is_worktree" "head '$_is_branch'" || return 1
    integration_gate_approved "$_is_branch" "$_is_gate" || {
        echo "Error: gate '$_is_gate' is not both passing and explicitly approved" >&2
        return 1
    }
    _is_source_commit="$(git -C "$_is_worktree" rev-parse --verify "$_is_source^{commit}" 2>/dev/null)" || {
        echo "Error: source ref '$_is_source' is unavailable" >&2
        return 1
    }
    if [ "$_is_dry" -eq 1 ]; then
        integration_merge_dry_run "$_is_worktree" HEAD "$_is_source_commit"
        return
    fi
    if ! integration_require_clean "$_is_worktree" "head '$_is_branch'" || \
       ! integration_gate_approved "$_is_branch" "$_is_gate"; then
        echo "Error: sync preflight changed before merge; nothing was changed" >&2
        return 1
    fi
    integration_archive_locked "$_is_branch" sync "$_is_source_commit" "$_is_worktree" || return 1
    _is_pre="$(git -C "$_is_worktree" rev-parse HEAD)"
    if git -C "$_is_worktree" merge --no-edit "$_is_source_commit" \
        > "$INTEGRATION_ARCHIVE_DIR/merge.stdout" 2> "$INTEGRATION_ARCHIVE_DIR/merge.stderr"; then
        if ! state_v2_write_scalar "$PARALLEL_HEAD_DIR/base-ref" "$_is_source_commit" || \
           ! state_v2_write_scalar "$INTEGRATION_ARCHIVE_DIR/result" success; then
            echo "Error: sync merged but durable result recording requires recovery; archive: $INTEGRATION_ARCHIVE_DIR" >&2
            return 1
        fi
        printf '%s\n' "$INTEGRATION_RUN_ID"
        return 0
    fi
    git -C "$_is_worktree" merge --abort >/dev/null 2>&1 || true
    if [ "$(git -C "$_is_worktree" rev-parse HEAD)" != "$_is_pre" ] || \
       integration_worktree_dirty "$_is_worktree"; then
        state_v2_write_scalar "$INTEGRATION_ARCHIVE_DIR/result" recovery-required || true
        echo "Error: sync failed and automatic recovery is incomplete; archive: $INTEGRATION_ARCHIVE_DIR" >&2
        return 1
    fi
    state_v2_write_scalar "$INTEGRATION_ARCHIVE_DIR/result" recovered || true
    echo "Error: sync conflict was aborted; head restored; archive: $INTEGRATION_ARCHIVE_DIR" >&2
    return 1
}

integration_land() {
    _il_branch="$1"
    _il_target="$2"
    _il_gate="$3"
    _il_dry="$4"
    _il_keep="$5"
    parallel_head_load "$_il_branch" || return 1
    _il_source_worktree="$PARALLEL_WORKTREE"
    _il_target_worktree="$(get_repo_root)" || return 1
    _il_integration_lock="integration_${PARALLEL_HEAD_ID}"
    _il_target_lock="integration_target_${LIFECYCLE_PROJECT_ID}"
    _il_gate_lock="gate_${PARALLEL_HEAD_ID}_${_il_gate}"
    acquire_lock "$_il_integration_lock" "land source operation" || return 1
    acquire_lock "$_il_target_lock" "land target operation" || {
        release_lock "$_il_integration_lock"
        return 1
    }
    acquire_lock "$_il_gate_lock" "land gate barrier" || {
        integration_release_locks "$_il_target_lock" "$_il_integration_lock"
        return 1
    }
    _il_status=0
    integration_land_locked || _il_status=$?
    integration_release_locks "$_il_gate_lock" "$_il_target_lock" "$_il_integration_lock"
    if [ "$_il_status" -ne 0 ] || [ "$_il_dry" -eq 1 ]; then return "$_il_status"; fi
    if [ "$_il_keep" -eq 0 ]; then
        _il_session="$(sed -n '1p' "$PARALLEL_HEAD_DIR/session")"
        kill_single_head "$_il_branch" "$_il_session" || {
            echo "Error: land succeeded but head teardown requires recovery" >&2
            return 1
        }
    fi
    printf '%s\n' "$INTEGRATION_RUN_ID"
}

# The part of integration_land that runs under its locks, on its variables.
integration_land_locked() {
    _il_current="$(git -C "$_il_target_worktree" branch --show-current)"
    [ "$_il_current" = "$_il_target" ] || {
        echo "Error: land target '$_il_target' is not the current branch '$_il_current'" >&2
        return 1
    }
    integration_require_clean "$_il_source_worktree" "source head '$_il_branch'" || return 1
    integration_require_clean "$_il_target_worktree" "target branch '$_il_target'" || return 1
    integration_gate_approved "$_il_branch" "$_il_gate" || {
        echo "Error: gate '$_il_gate' is not both passing and explicitly approved" >&2
        return 1
    }
    _il_source_ref="$(git -C "$_il_source_worktree" rev-parse HEAD)" || return 1
    if [ "$_il_dry" -eq 1 ]; then
        integration_merge_dry_run "$_il_target_worktree" HEAD "$_il_source_ref"
        return
    fi
    _il_current="$(git -C "$_il_target_worktree" branch --show-current)"
    if [ "$_il_current" != "$_il_target" ] || \
       ! integration_require_clean "$_il_source_worktree" "source head '$_il_branch'" || \
       ! integration_require_clean "$_il_target_worktree" "target branch '$_il_target'" || \
       ! integration_gate_approved "$_il_branch" "$_il_gate" || \
       [ "$(git -C "$_il_source_worktree" rev-parse HEAD)" != "$_il_source_ref" ]; then
        echo "Error: land preflight changed before merge; nothing was changed" >&2
        return 1
    fi
    integration_archive_locked "$_il_branch" land "$_il_source_ref" "$_il_target_worktree" || return 1
    _il_pre="$(git -C "$_il_target_worktree" rev-parse HEAD)"
    if ! git -C "$_il_target_worktree" merge --no-ff --no-edit "$_il_source_ref" \
        > "$INTEGRATION_ARCHIVE_DIR/merge.stdout" 2> "$INTEGRATION_ARCHIVE_DIR/merge.stderr"; then
        git -C "$_il_target_worktree" merge --abort >/dev/null 2>&1 || true
        if [ "$(git -C "$_il_target_worktree" rev-parse HEAD)" != "$_il_pre" ] || \
           integration_worktree_dirty "$_il_target_worktree"; then
            state_v2_write_scalar "$INTEGRATION_ARCHIVE_DIR/result" recovery-required || true
            echo "Error: land failed and automatic recovery is incomplete; archive: $INTEGRATION_ARCHIVE_DIR" >&2
            return 1
        fi
        state_v2_write_scalar "$INTEGRATION_ARCHIVE_DIR/result" recovered || true
        echo "Error: land conflict was aborted; target restored; archive: $INTEGRATION_ARCHIVE_DIR" >&2
        return 1
    fi
    if ! state_v2_write_scalar "$INTEGRATION_ARCHIVE_DIR/result" success; then
        echo "Error: land merged but durable result recording requires recovery; archive: $INTEGRATION_ARCHIVE_DIR" >&2
        return 1
    fi
}
