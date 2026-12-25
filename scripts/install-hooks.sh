#!/bin/sh
# Install Git hooks for Hydra development
set -e

# Where Git looks: also right in a linked worktree and with core.hooksPath.
hooks="$(git rev-parse --git-path hooks)"
mkdir -p "$hooks"

cat > "$hooks/pre-push" << 'EOF'
#!/bin/sh
# Pre-push hook to check if branch is up-to-date with main

current_branch=$(git rev-parse --abbrev-ref HEAD)

if [ "$current_branch" = "main" ]; then
    exit 0
fi

printf "Checking if branch is up-to-date with main..."

git fetch origin main --quiet

behind=$(git rev-list --count HEAD..origin/main)

if [ "$behind" -gt 0 ]; then
    printf "\n⚠️  Your branch is %d commits behind main.\n" "$behind"
    printf "Consider running: git rebase origin/main\n\n"
    # Git feeds the hook its list of refs on standard input, so the answer
    # comes from the terminal; without one this is only a warning.
    if ! (: < /dev/tty) 2>/dev/null; then exit 0; fi
    printf "Push anyway? (y/N) "
    response=
    read -r response < /dev/tty || response=
    case "$response" in
        [yY][eE][sS]|[yY]) 
            exit 0
            ;;
        *)
            printf "Push cancelled.\n"
            exit 1
            ;;
    esac
else
    printf " ✓\n"
fi
EOF

chmod +x "$hooks/pre-push"

# Reuse the repository policy instead of maintaining another filename/parser path.
cat > "$hooks/pre-commit" << 'EOF'
#!/bin/sh
set -eu
exec make lint
EOF

chmod +x "$hooks/pre-commit"

echo "✅ Git hooks installed successfully!"
echo "- pre-push: warns if branch is behind main."
echo "- pre-commit: runs the repository shell lint policy."
