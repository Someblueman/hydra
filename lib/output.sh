#!/bin/sh
# Output formatting functions for Hydra

# Print success message with [OK] prefix
# Usage: print_success <message>
print_success() {
    echo "  [OK] $1"
}

# Print warning message with [WARN] prefix
# Usage: print_warning <message>
print_warning() {
    echo "  [WARN] $1"
}

# Print info message with [INFO] prefix
# Usage: print_info <message>
print_info() {
    echo "  [INFO] $1"
}

# Ask a yes/no question. No answer, as at the end of input, means no.
# Usage: confirm <question>
confirm() {
    printf '%s [y/N] ' "$1"
    read -r _confirm_answer || _confirm_answer=""
    case "$_confirm_answer" in
        [yY][eE][sS]|[yY]) return 0 ;;
        *) return 1 ;;
    esac
}

# =============================================================================
# JSON Output Helpers
# =============================================================================
# POSIX-compliant JSON formatting without external dependencies

# Escape a string for safe use in JSON
# Usage: json_escape <string>
# Returns: Escaped string on stdout
json_escape() {
    # Identifiers, timestamps and key=value details need no escaping: print
    # them as they are. The set is spelled out, never a range, because a
    # range in a bracket expression depends on the locale's collation.
    case "$1" in
        *[!abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.:=/@,+\ -]*) ;;
        *) printf '%s' "$1"; return 0 ;;
    esac
    # json_escape operates on POSIX C strings (NUL cannot appear in $1).
    # Named JSON escapes for ", \, and common C0; remaining C0 as \u00XX.
    # One awk pass: exec and diff escape up to a megabyte at a time.
    # Bytes >= 32 (including UTF-8 payload bytes) are emitted unchanged, which
    # needs the C locale: a UTF-8 awk refuses or recodes stray bytes.
    printf '%s\n' "$1" | LC_ALL=C awk '
        BEGIN {
            for (i = 1; i < 32; i++) escape[sprintf("%c", i)] = sprintf("\\u%04x", i)
            escape["\b"] = "\\b"; escape["\t"] = "\\t"; escape["\f"] = "\\f"; escape["\r"] = "\\r"
        }
        NR > 1 { printf "\\n" }
        {
            gsub(/[\\"]/, "\\\\&")
            while (match($0, /[\001-\037]/)) {
                printf "%s%s", substr($0, 1, RSTART - 1), escape[substr($0, RSTART, 1)]
                $0 = substr($0, RSTART + 1)
            }
            printf "%s", $0
        }'
}

json_string_or_null() {
    if [ -n "${1:-}" ]; then
        printf '"%s"' "$(json_escape "$1")"
    else
        printf 'null'
    fi
}

# The same for a state field, where '-' also means unset.
json_field_or_null() {
    if [ "${1:-}" = - ]; then printf 'null'; else json_string_or_null "${1:-}"; fi
}

# Print the lines of a file as the elements of a JSON array.
# Usage: json_join_lines <file>
json_join_lines() {
    _jjl_separator=""
    while IFS= read -r _jjl_line; do
        printf '%s%s' "$_jjl_separator" "$_jjl_line"
        _jjl_separator=,
    done < "$1"
}

# Stable automation envelope for successful commands.
# Usage: json_success <command> <data-json>
json_success() {
    _js_data="${2:-}"
    [ -n "$_js_data" ] || _js_data='{}'
    printf '{"schema_version":1,"ok":true,"command":"%s","data":%s}\n' \
        "$(json_escape "$1")" "$_js_data"
}

# Stable automation envelope for command failures.
# Usage: json_error <command> <code> <message> <recovery>
json_error() {
    printf '{"schema_version":1,"ok":false,"command":"%s","error":{"code":"%s","message":"%s","recovery":"%s"}}\n' \
        "$(json_escape "$1")" "$(json_escape "$2")" \
        "$(json_escape "$3")" "$(json_escape "${4:-}")"
}

# Emit one stable JSON error when --json/-j was requested, otherwise a concise
# human diagnostic. Callers return a nonzero status after invoking this helper.
cli_error() {
    _cli_command="$1"
    _cli_code="$2"
    _cli_message="$3"
    _cli_recovery="${4:-}"
    if [ "${HYDRA_JSON_REQUESTED:-0}" -eq 1 ]; then
        json_error "$_cli_command" "$_cli_code" "$_cli_message" "$_cli_recovery"
    else
        echo "Error: $_cli_message" >&2
        [ -z "$_cli_recovery" ] || echo "Next: $_cli_recovery" >&2
    fi
}

# Refuse one command's arguments. Always fails, so a check reads
# `[ -n "$value" ] || cli_invalid pool "--by requires a value" || return 1`.
# Usage: cli_invalid <command> <message>
cli_invalid() {
    cli_error "$1" invalid_input "$2" "run hydra $1 --help"
    return 1
}
