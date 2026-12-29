# Contributing to Hydra

## Build and verify

Hydra is C: `src/fleet` is the program behind every command and `bin/hydra` only
starts it. Runtime state is project-scoped state v2 under `$HYDRA_HOME/state/v2`.
See [contracts](docs/CONTRACTS.md) before changing CLI, JSON, or durable records.

Development needs Git, tmux 3.0+, Make, dash, and ShellCheck; `make lint`
also runs ruff and actionlint when installed (`pipx install ruff`,
`brew install actionlint`). The build
needs a C99 compiler, pkg-config and JSON-C development files. Run from source with `bin/hydra`; no installation is necessary.

```sh
make test-fast                         # first local PR check
make lint test                         # shell checks
make build-core build-tui build-fleet   # the program and its helpers
make test-tui test-tui-pty sanitize-tui # focused native UI checks
make test-fleet sanitize-fleet         # focused fleet checks
make test-all                          # combined, parity, install and onboarding
make sanitize                          # supported core/TUI/fleet sanitizers
make -j4 check-opt-levels              # warnings at -O0, -Og, -O1, -O2, -O3 and -Os
```

Choose focused checks for a localized change; run applicable broader acceptance for
contract, lifecycle, security, or native-memory changes. Expected error-path tests
may print errors: use exit codes and failure summaries. Exercise spawn/kill examples
in a disposable Git repository with isolated `HYDRA_HOME`, preserving real work.
For the first-run path, use `make smoke-onboarding`.

`make test` and `make test-fleet` use four workers by default. Set `TEST_JOBS=1`
for serial diagnosis or choose another bounded worker count. The terminal
programs wait more than they compute and run `PTY_JOBS` (8) at a time; one runs
alone as `make pty-case-<name>`. `make test-all` builds, lints and then runs
everything in one pool of `TEST_ALL_JOBS` (8). Recursive runs
share an existing Make jobserver rather than starting another worker pool.
Shell cases have private temporary directories and tmux sockets and start
slowest first. Full per-case output is retained under `build/test-logs/` (or the
selected `BUILD_DIR`), with failures also printed to the terminal. Run one file
with `make test-one T=<name>` (for `tests/test_<name>.sh`); see `AGENTS.md`.
Tests create temporary paths with `test_mktemp_dir`/`test_mktemp_file` (or
`mktemp -d "${TMPDIR:-/tmp}/..."`) and wait for asynchronous state with
`wait_for` from `tests/helpers.sh`, never a fixed `sleep`.

Start with `make test-fast` for the selected fast subset. Use focused targets for
localized edits and `make test-all`, `make sanitize`, and `make quality-c` for the
full local qualification set when a change crosses those boundaries. CI runs the
fast subset as `pr-gate` on pull requests targeting `main`, `develop`, or
`release/**`, beside a macOS native build and test lane, `check-opt-levels` and
the core and TUI sanitizer lanes; pushes to those branches and manual dispatch
run the full `release-gate`.

Sanitizer lanes build in `$(BUILD_DIR)/sanitize` (one tree for every lane), so
`make sanitize SANITIZE_LANES="core tui"` runs a subset without rebuilding.
Native builds treat warnings as errors; `make WERROR= ...` reports them without
failing, which is what a build on a user's machine should use.

Keep changes cohesive and source/test files under 500 lines. Document behavior under
Unreleased in the changelog. Versions are assigned at release time from compatibility
impact; passing local checks is not a release.

## Where to add functionality

Start with the owning domain and its public contract. Native sources under
`src/fleet/` and `src/tui/` are discovered recursively by the build and C analysis;
private headers are tracked through compiler dependency files. `make command-index`
lists the code and the tests of every command.

In `src/tui`, `internal.h` holds the application state that every part reads; what one
part offers the others is declared in that part's own header (`work.h`, `plan_view.h`,
`terminals.h`). What several files of one part share is in its `*_internal.h`. A new
declaration in `internal.h` rebuilds the whole control centre, so put it there last.

| Change | Entry point and implementation | Focused verification |
|---|---|---|
| Command, option or help text | the command's entry in `src/fleet/commands/table*.c`; help and the bash, zsh and fish completions are written from it | `tests/test_completion.sh` |
| New command | its name in `src/fleet/front.c`, its function in a table of `src/fleet/main.c`, and its code in the domain's directory of `src/fleet/` | `make lint` and the affected `tests/test_*.sh` |
| Native TUI action | `src/tui/actions.c` palette table: label, literal command/subcommand, and selection scope; interactive prompts stay in action code | `make test-tui test-tui-pty`; argv cases in `tests/c/test_tui_palette.inc` |
| Native TUI data or presentation | `model.c` parses records, `store_*.c` read the local state, `adapter.c` fetches snapshots, `selection.c` selects heads, `render.c` draws, and `input.c` handles keys | TUI fixture and PTY suites; `make sanitize-tui` for native changes |
| Plan operation | `src/fleet/plan/plan_cli.c` operation table and the corresponding plan module | `make test-fleet`, especially workflow plan/approval acceptance |
| Agent provider | `src/fleet/agent/`: profile/probe, decode, stream observation, and run coordination have separate owners | `make test-fleet`, especially agent execution/auth acceptance |
| Remote task | `src/fleet/task/`: CLI parsing, acceptance, launch/control, execution, collection, and result verification | `make test-fleet sanitize-fleet` |
| Anything asked of tmux | `src/hydra_tmux.c`: every tmux command, format and environment variable, as calls that `src/fleet/support/tmux.c` waits for and the control centre runs beside its loop; `make lint` refuses a tmux command elsewhere | `make test-c` and the affected `tests/test_*.sh` |
| Transport or subprocess behavior | `src/fleet/transport/` owns SSH/protocol operations; `support/process.c` owns process capture and deadlines | Fleet and sanitizer suites; preserve cancellation and uncertainty semantics |

Keep one owner for resource cleanup and state transitions. Put new work beside
that owner; extract a helper when it has a clear input/output contract. Add private
headers only for interfaces used across translation units. Ordinary palette
actions need a table entry and an argv test, without a new dispatch branch.

Run `make quality-c` for native changes. Its reviewed per-function ceilings catch
increases; after a simplification `make quality-c-lower` lowers the allowances to the
measured scores.
Sources are analysed in parallel, and a clean result is reused until the source, what
it includes, the flags or the tool change (`HYDRA_QUALITY_NO_CACHE=1` starts afresh).
The quality baseline is retained in `docs/quality/cognitive-complexity.tsv`; it records
reviewed per-function ceilings and is consumed by `make quality-c`. Passing this gate
does not replace behavioral tests. Prefer the next concrete feature to another blanket
decomposition pass.

Text, errors and waiting in C:

- Build text with `struct hydra_text` (`src/hydra_text.h`), which grows. Fill a fixed
  field that a person reads with `hydra_text_show`, which marks a cut, and one that is
  compared with `hydra_text_copy`, which refuses what does not fit.
- In `src/fleet`, ask several hosts or do several slow things with `f_parallel`
  (`src/fleet/support/parallel.h`). Do not loop over hosts or write another `fork`.
- Describe a JSON record once with `struct f_shape` (`src/fleet/support/shape.h`). It
  checks the record, reads it into a C struct, writes it, and names the member that is
  wrong. Do not write another chain of type and length checks.
- Read a record that may be absent with `f_load_json`. It tells a missing file from a
  broken one; a broken one must never be handled as if nothing were there.
- `make lint` holds the number of older calls per file at or below
  `docs/quality/c-calls.tsv`. After removing some, run `make quality-c-calls-update`.
  `src/kettle` cannot use the shared text type, because it stands alone; look at the
  result of `snprintf` there.

## POSIX Compliance

Hydra's runtime shell scripts use POSIX `/bin/sh` and pass ShellCheck and dash
validation. Native helpers use C99; generated Bash, Zsh, and Fish completions use
their target shell syntax.

### Shebang

Always use:
```sh
#!/bin/sh
```

Never use `#!/bin/bash`, `#!/usr/bin/env bash`, `#!/bin/zsh`, etc.

### Forbidden Constructs

The following are **NOT** allowed in POSIX shell:

#### Arrays
```sh
# FORBIDDEN
x=(one two three)
echo ${x[0]}

# POSIX alternative
set -- one two three
echo "$1"
```

#### Double Brackets
```sh
# FORBIDDEN
if [[ $var == pattern* ]]; then

# POSIX alternative
case "$var" in
    pattern*) ;;
esac
```

#### Process Substitution
```sh
# FORBIDDEN
diff <(command1) <(command2)

# POSIX alternative
command1 > tmp1
command2 > tmp2
diff tmp1 tmp2
rm -f tmp1 tmp2
```

#### Non-POSIX Parameter Expansions
```sh
# FORBIDDEN
${var,,}       # lowercase
${var^^}       # uppercase
${var/old/new} # substitution

# POSIX alternatives
echo "$var" | tr '[:upper:]' '[:lower:]'  # lowercase
echo "$var" | tr '[:lower:]' '[:upper:]'  # uppercase
echo "$var" | sed 's/old/new/'            # substitution
```

#### Other Forbidden Features
- `select` loops
- `let` arithmetic
- `(( ))` arithmetic expressions
- `&>` redirection
- `|&` pipe
- `function` keyword
- `local` variables (use subshells instead)
- `source` (use `.` instead)
- `which` (use `command -v` instead)

### Required Practices

#### String Comparison
```sh
# Always quote variables
if [ "$var" = "value" ]; then

# For existence checks
if [ -n "$var" ]; then  # not empty
if [ -z "$var" ]; then  # empty
```

#### Command Substitution
```sh
# Use $() not backticks
result="$(command)"
```

#### Error Handling
```sh
# Use set -eu at script start
set -eu

# Check command existence
if command -v tool >/dev/null 2>&1; then
    tool --version
fi
```

#### Loops
```sh
# Iterate over arguments
for arg in "$@"; do
    echo "$arg"
done

# Read lines
while IFS= read -r line; do
    echo "$line"
done < file.txt
```

### Testing

Before committing:

1. Run `make lint` (ShellCheck and dash syntax checks, plus ruff on Python and
   actionlint on the workflows).
2. Run the affected shell tests under `/bin/sh`.
3. Use the broader checks above when the changed boundary requires them.

### Validation Tools

- **ShellCheck**: `shellcheck --shell=sh --severity=style script.sh`
- **dash**: `dash -n script.sh`
- **ruff**: `ruff check` lints every Python file with the rules in `ruff.toml` (the
  defaults plus flake8-bugbear; formatting is not enforced)
- **actionlint**: `actionlint` checks `.github/workflows/*.yml`, including the embedded shell
- **Makefile**: `make lint` runs all four checks. ruff and actionlint are optional
  locally (a missing one is skipped with a warning) and required in CI, which sets
  `HYDRA_LINT_STRICT=1`; `quality.json` pins their versions, as it does ShellCheck's

### Common Patterns

#### Parsing Arguments
```sh
while [ $# -gt 0 ]; do
    case "$1" in
        -h|--help)
            usage
            exit 0
            ;;
        -v|--verbose)
            verbose=1
            shift
            ;;
        --)
            shift
            break
            ;;
        -*)
            echo "Unknown option: $1" >&2
            exit 1
            ;;
        *)
            break
            ;;
    esac
done
```

#### Default Values
```sh
# Use parameter expansion
var="${VAR:-default}"
```

#### Temporary Files
```sh
# Create the temp file on the same filesystem as the destination, then rename.
# Bare mktemp usually lands in /tmp; mv across devices is not atomic.
tmpfile="$(mktemp_adjacent "$dest")" || exit 1
# write to "$tmpfile"...
atomic_replace "$dest" "$tmpfile" || { rm -f "$tmpfile"; exit 1; }
```

### Resources

- [POSIX Shell Command Language](https://pubs.opengroup.org/onlinepubs/9699919799/utilities/V3_chap02.html)
- [Dash as /bin/sh](https://wiki.ubuntu.com/DashAsBinSh)
- [ShellCheck Wiki](https://www.shellcheck.net/wiki/)
