#!/bin/sh
# Path utility functions for Hydra

# Get the repository root directory
# Usage: get_repo_root
# Returns: Repository root path on stdout, exits 1 if not in a repo
get_repo_root() {
    if ! git rev-parse --git-dir >/dev/null 2>&1; then
        echo "Error: Not in a git repository" >&2
        echo "Next: cd into an existing git repo, or create a throwaway repo (see README Quick Start)" >&2
        return 1
    fi
    git rev-parse --show-toplevel
}

# Physical form of an existing directory, or the path unchanged.
worktree_physical_path() {
    (CDPATH='' cd -- "$1" 2>/dev/null && pwd -P) || printf '%s\n' "$1"
}
