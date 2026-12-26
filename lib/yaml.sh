#!/bin/sh
# Minimal YAML support for Hydra session configuration
# Supports a tiny subset:
# config.(yml|yaml):
# windows:
#   - name: editor
#     panes:
#       - nvim
#       - bash
#   - name: server
#     panes:
#       - npm run dev
# startup:
#   - echo hello

# Find YAML config file in precedence order
# Usage: locate_yaml_config <worktree> <repo_root>
locate_yaml_config() {
    wt="$1"; repo="$2"
    for base in "$wt/.hydra" "$repo/.hydra" "${HYDRA_HOME:-}"; do
        [ -z "$base" ] && continue
        if [ -f "$base/config.yml" ]; then
            echo "$base/config.yml"; return 0
        fi
        if [ -f "$base/config.yaml" ]; then
            echo "$base/config.yaml"; return 0
        fi
    done
    return 1
}

# Emit the restricted WIN/WATTR/PANE/START tab-separated records consumed below.
# An empty field is "-", because `read` takes consecutive tabs for one. WIN
# comes with the window's directory, so it waits for the window's attributes.
yaml_config_records() {
    awk '
      function ltrim(s){ sub(/^[[:space:]]+/,"",s); return s }
      function rtrim(s){ sub(/[[:space:]]+$/,"",s); return s }
      function trim(s){ return rtrim(ltrim(s)) }
      function indent(s){ match(s,/^[ ]*/); return RLENGTH }
      function flush_pane(){
        flush_window();
        if(p_cmd!=""){ printf("PANE\t%s\t%s\t%s\t%s\n", p_cmd, field(p_split), field(p_dir), field(p_env)); p_cmd=""; p_split=""; p_dir=""; p_env="" }
      }
      function field(s){ return s=="" ? "-" : s }
      function flush_window(){
        if(w_open){ printf("WIN\t%s\t%s\n%s", field(w_name), field(w_dir), w_attrs); w_open=0 }
      }
      BEGIN{ ctx=""; subctx=""; penv_mode=0; wenv_mode=0 }
      /^[[:space:]]*#/ { next }
      /^[[:space:]]*$/ { next }
      { i=indent($0) }
      /^windows:/ { flush_pane(); ctx="windows"; next }
      /^startup:/ { flush_pane(); ctx="startup"; wenv_mode=0; penv_mode=0; next }

      # Windows entries
      ctx=="windows" && i>=2 && $0 ~ /- name:/ {
        flush_pane();
        w_name=$0; sub(/.*- name:[[:space:]]*/,"",w_name); w_name=trim(w_name);
        w_dir=""; w_attrs=""; w_open=1; subctx="window"; penv_mode=0; wenv_mode=0;
        next
      }
      ctx=="windows" && subctx=="window" && i>=4 && $0 ~ /^[[:space:]]*dir:/ {
        w_dir=$0; sub(/.*dir:[[:space:]]*/,"",w_dir); w_dir=trim(w_dir);
        next
      }
      ctx=="windows" && subctx=="window" && i>=4 && $0 ~ /^[[:space:]]*layout:/ {
        w_layout=$0; sub(/.*layout:[[:space:]]*/,"",w_layout); w_layout=trim(w_layout);
        w_attrs=w_attrs "WATTR\tLAYOUT\t" w_layout "\n";
        next
      }
      ctx=="windows" && subctx=="window" && i>=4 && $0 ~ /^[[:space:]]*env:/ {
        wenv_mode=1; next
      }
      ctx=="windows" && wenv_mode==1 && i>=6 && $0 ~ /:/ {
        kv=$0; sub(/^[[:space:]]*/,"",kv); k=kv; sub(/:.*/,"",k); sub(/^[^:]*:[[:space:]]*/,"",kv);
        w_attrs=w_attrs "WATTR\tENV\t" k "=" kv "\n";
        next
      }
      ctx=="windows" && i>=4 && $0 ~ /^[[:space:]]*panes:/ {
        # Enter panes section; stop collecting window-level env
        subctx="panes"; wenv_mode=0; penv_mode=0; next
      }
      ctx=="windows" && subctx=="panes" && i>=6 && $0 ~ /^[[:space:]]*-/ {
        # Flush previous pane if any
        flush_pane();
        ent=$0; sub(/^[[:space:]]*-[[:space:]]*/,"",ent); ent=trim(ent);
        if(ent ~ /^cmd:/){ sub(/^cmd:[[:space:]]*/,"",ent) }
        p_cmd=ent; p_split=""; p_dir=""; p_env=""; penv_mode=0;
        next
      }
      ctx=="windows" && subctx=="panes" && i>=8 && $0 ~ /^[[:space:]]*split:/ {
        p_split=$0; sub(/.*split:[[:space:]]*/,"",p_split); p_split=trim(p_split);
        next
      }
      ctx=="windows" && subctx=="panes" && i>=8 && $0 ~ /^[[:space:]]*dir:/ {
        p_dir=$0; sub(/.*dir:[[:space:]]*/,"",p_dir); p_dir=trim(p_dir);
        next
      }
      ctx=="windows" && subctx=="panes" && i>=8 && $0 ~ /^[[:space:]]*env:/ {
        penv_mode=1; next
      }
      ctx=="windows" && subctx=="panes" && penv_mode==1 && i>=10 && $0 ~ /:/ {
        kv=$0; sub(/^[[:space:]]*/,"",kv); k=kv; sub(/:.*/,"",k); sub(/^[^:]*:[[:space:]]*/,"",kv);
        if(p_env!=""){ p_env=p_env ";" }
        p_env=p_env k "=" kv;
        next
      }
      # Startup commands list
      ctx=="startup" && i>=2 && $0 ~ /^[[:space:]]*-/ {
        scmd=$0; sub(/^[[:space:]]*-[[:space:]]*/,"",scmd); scmd=trim(scmd);
        print "START\t" scmd;
        next
      }
      END{ flush_pane() }
    ' "$1"
}

# Resolve a configured directory. Usage: yaml_dir <dir> <worktree>
yaml_dir() {
    case "$1" in
        '') printf '%s\n' "$2" ;;
        /*) printf '%s\n' "$1" ;;
        *) printf '%s\n' "$2/$1" ;;
    esac
}

# Type one line into the active pane of a window or pane.
# Usage: yaml_type <target> <line>
yaml_type() {
    # tmux takes a trailing ";" for its own command separator.
    case "$2" in *';') set -- "$1" "${2%;}\\;" ;; esac
    tmux send-keys -t "$1" "$2" Enter 2>/dev/null || true
}

# Apply YAML config: create windows/panes and send startup commands
# Supports window dir and env, pane split/dir/env
# The primary pane is session:0.0. Without an agent the first configured window
# takes its place. With an agent the session's own window stays: startup commands
# and the agent are typed there, never into a program that a pane runs.
# Usage: apply_yaml_config <config_path> <session> <worktree> <repo_root> <source> <agent>
# source is repository or user-template; agent is a profile, or none.
apply_yaml_config() {
    cfg="$1"; session="$2"; wt="$3"; repo="$4"; config_source="${5:-repository}"; config_agent="${6:-none}"
    [ -f "$cfg" ] || return 0
    if [ "$config_source" != user-template ]; then
        case "$cfg" in
            "$HYDRA_HOME"/*) ;;
            *)
                config_root="$(dirname "$(dirname "$cfg")")"
                if command -v project_is_trusted >/dev/null 2>&1 && ! project_is_trusted "$config_root"; then
                    echo "Error: repository YAML config is not trusted or changed" >&2
                    echo "Next: review .hydra/config.yml and run 'hydra init --trust'" >&2
                    return 1
                fi
                ;;
        esac
    fi

    # Startup commands go to the primary pane.
    first_pane="$(tmux list-panes -t "$(tmux_exact_target "$session")" -F '#{pane_id}' 2>/dev/null | sed -n '1p')"

    yaml_config_records "$cfg" | while IFS=$(printf '\t') read -r kind f1 f2 f3 f4; do
        [ "$f2" != - ] || f2=""
        [ "$f3" != - ] || f3=""
        [ "$f4" != - ] || f4=""
        # Accumulate session-wide env seen so far so later windows/panes inherit it
        session_env="${session_env:-}"
        case "$kind" in
          WIN)
            [ "$f1" != - ] || f1=""
            window_name="$f1"; window_dir="$f2"; window_env=""; window_layout=""
            if [ -z "${window_count:-}" ]; then window_count=0; else window_count=$((window_count+1)); fi
            base_dir="$(yaml_dir "$window_dir" "$wt")"
            # Create a new window and capture its index
            current_window_id="$(tmux new-window -P -F '#{window_id}' -t "$(tmux_exact_target "$session")" -n "${window_name:-win$window_count}" -c "$base_dir" 2>/dev/null || true)"
            # Fallback: get the last-created window id
            if [ -z "${current_window_id:-}" ]; then
                current_window_id="$(tmux list-windows -t "$(tmux_exact_target "$session")" -F '#{window_id}' 2>/dev/null | tail -n1)"
            fi
            # The first configured window replaces the session's own
            if [ "$config_agent" = none ] && [ -z "${original_windows_cleaned:-}" ]; then
                tmux list-windows -t "$(tmux_exact_target "$session")" -F '#{window_id}' 2>/dev/null | while IFS= read -r wid; do
                    [ "$wid" = "$current_window_id" ] && continue
                    tmux kill-window -t "$wid" 2>/dev/null || true
                done
                # It is there already when tmux renumbers windows.
                tmux move-window -s "$current_window_id" -t "$(tmux_exact_target "$session:0")" 2>/dev/null || true
                original_windows_cleaned=1
                first_pane="$(tmux list-panes -t "$current_window_id" -F '#{pane_id}' 2>/dev/null | sed -n '1p')"
            fi
            current_pane_index=0
            ;;
          WATTR)
            case "$f1" in
              ENV)
                # Accumulate window-level env and also set it at the tmux session level
                if [ -n "$window_env" ]; then window_env="$window_env;$f2"; else window_env="$f2"; fi
                if [ -n "$session_env" ]; then session_env="$session_env;$f2"; else session_env="$f2"; fi
                # Propagate to tmux session so subsequent windows/panes inherit
                k="${f2%%=*}"; v="${f2#*=}"
                if [ -n "$k" ]; then
                    tmux set-environment -t "$(tmux_exact_target "$session")" "$k" "$v" 2>/dev/null || true
                fi
                ;;
              LAYOUT)
                window_layout="$f2"
                # Tag the window layout early for verification (window must exist by now)
                if [ -n "${current_window_id:-}" ]; then
                  tmux set-window-option -t "$current_window_id" "@hydra_layout" "$window_layout" 2>/dev/null || true
                fi
                ;;
            esac
            ;;
          PANE)
            pane_cmd="$f1"; pane_split="$f2"; pane_dir="$f3"; pane_env="$f4" # $f4 may be empty
            # Determine dir and env
            run_dir="$(yaml_dir "${pane_dir:-$window_dir}" "$wt")"
            prefix=""
            # Compose env prefix as exports to persist in shell (session -> window -> pane)
            for yaml_env in "$session_env" "$window_env" "$pane_env"; do
                IFS=';'
                for kv in $yaml_env; do
                    unset IFS
                    [ -z "$kv" ] && continue
                    prefix="$prefix${prefix:+; }export $kv"
                done
                unset IFS
            done
            tmux select-window -t "$current_window_id" 2>/dev/null || true
            if [ "$current_pane_index" -eq 0 ]; then
                # This pane came with the window, so it is in the window's directory.
                [ -z "$pane_dir" ] || prefix="cd $(tmux_shell_quote "$run_dir")${prefix:+; }$prefix"
            else
                split_flag="-h"
                [ "$pane_split" = "v" ] && split_flag="-v"
                tmux split-window $split_flag -t "$current_window_id" -c "$run_dir" 2>/dev/null || true
            fi
            [ -z "$prefix" ] || yaml_type "$current_window_id" "$prefix"
            yaml_type "$current_window_id" "$pane_cmd"
            current_pane_index=$((current_pane_index+1))
            tmux select-layout -t "$current_window_id" tiled 2>/dev/null || true
            if [ -n "$window_layout" ]; then
                tmux select-layout -t "$current_window_id" "$window_layout" 2>/dev/null || true
            fi
            ;;
          START)
            [ -z "$first_pane" ] || yaml_type "$first_pane" "$f1"
            ;;
        esac
      done
    [ "$config_agent" = none ] || tmux select-window -t "$(tmux_exact_target "$session:0")" 2>/dev/null || true
    return 0
}
