#!/bin/sh
# Template management functions for Hydra

# Templates directory
HYDRA_TEMPLATES_DIR="${HYDRA_HOME:-$HOME/.hydra}/templates"

# Ensure templates directory exists
# Usage: init_templates_dir
init_templates_dir() {
    # Hydra state is private whatever the caller's umask.
    (umask 077; mkdir -p "$HYDRA_TEMPLATES_DIR")
}

# List all available templates
# Usage: list_templates
# Returns: Template names (one per line) on stdout
list_templates() {
    init_templates_dir
    for f in "$HYDRA_TEMPLATES_DIR"/*.yml "$HYDRA_TEMPLATES_DIR"/*.yaml; do
        [ -f "$f" ] || continue
        basename "$f" | sed 's/\.ya\{0,1\}ml$//'
    done | sort -u
}

# Get template path by name
# Usage: get_template_path <name>
# Returns: Full path on stdout, 1 if not found
get_template_path() {
    _name="$1"
    init_templates_dir

    # Try .yml first, then .yaml
    if [ -f "$HYDRA_TEMPLATES_DIR/${_name}.yml" ]; then
        printf '%s' "$HYDRA_TEMPLATES_DIR/${_name}.yml"
        return 0
    elif [ -f "$HYDRA_TEMPLATES_DIR/${_name}.yaml" ]; then
        printf '%s' "$HYDRA_TEMPLATES_DIR/${_name}.yaml"
        return 0
    fi
    return 1
}

# Show template contents
# Usage: show_template <name>
# Returns: Template contents on stdout
show_template() {
    _name="$1"
    _path="$(get_template_path "$_name")" || {
        echo "Error: Template '$_name' not found" >&2
        return 1
    }
    cat "$_path"
}

# Validate template name
# Usage: validate_template_name <name>
# Returns: 0 if valid, 1 if invalid
validate_template_name() {
    _name="$1"

    if [ -z "$_name" ]; then
        echo "Error: Template name is required" >&2
        return 1
    fi

    # Only allow alphanumeric, dash, underscore
    case "$_name" in
        *[!a-zA-Z0-9_-]*)
            echo "Error: Template name must be alphanumeric, dash, or underscore only" >&2
            return 1
            ;;
    esac

    return 0
}

# Create template from current config or generate minimal
# Usage: create_template <name> [source_config_path]
# Returns: 0 on success, 1 on failure
create_template() {
    _name="$1"
    _source="${2:-}"

    init_templates_dir

    if ! validate_template_name "$_name"; then
        return 1
    fi

    _dest="$HYDRA_TEMPLATES_DIR/${_name}.yml"

    # Check for overwrite (only in interactive mode)
    if [ -f "$_dest" ] && [ -z "${HYDRA_NONINTERACTIVE:-}" ]; then
        confirm "Template '$_name' already exists. Overwrite?" || { echo "Aborted" >&2; return 1; }
    fi
    (umask 077; [ -e "$_dest" ] || : > "$_dest") || return 1

    if [ -n "$_source" ] && [ -f "$_source" ]; then
        {
            echo "# Template: $_name"
            echo "# Created: $(date '+%Y-%m-%d %H:%M:%S')"
            echo "# Source: $_source"
            echo ""
            cat "$_source"
        } > "$_dest"
    else
        {
            echo "# Template: $_name"
            echo "# Created: $(date '+%Y-%m-%d %H:%M:%S')"
            echo "description: \"Template description\""
            echo ""
            echo "layout: default"
            echo "# ai_tool: claude"
            echo ""
            echo "# setup:"
            echo "#   - npm install"
            echo "#   - cp .env.example .env"
            echo ""
            echo "# startup:"
            echo "#   - git status"
        } > "$_dest"
    fi

    echo "Created template: $_dest"
    return 0
}

# Delete a template
# Usage: delete_template <name> [--force]
# Returns: 0 on success, 1 on failure
delete_template() {
    _name="$1"
    _force="${2:-}"

    _path="$(get_template_path "$_name")" || {
        echo "Error: Template '$_name' not found" >&2
        return 1
    }

    if [ "$_force" != "--force" ] && [ "$_force" != "-f" ] && [ -z "${HYDRA_NONINTERACTIVE:-}" ]; then
        confirm "Delete template '$_name'?" || { echo "Aborted" >&2; return 1; }
    fi

    rm "$_path"
    echo "Deleted template: $_name"
    return 0
}

# Get a field from template YAML
# Usage: get_template_field <template_path> <field>
# Returns: Field value on stdout
get_template_field() {
    _tpl="$1"
    _field="$2"

    [ -f "$_tpl" ] || return 1

    # Extract top-level field value (handles quoted and unquoted)
    awk -v field="$_field" '
        /^[[:space:]]*#/ { next }
        $0 ~ "^" field ":" {
            sub(/^[^:]+:[[:space:]]*/, "")
            gsub(/^["'\''"]|["'\''"]$/, "")
            print
            exit
        }
    ' "$_tpl"
}
