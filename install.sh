#!/bin/sh
# POSIX-compliant installation script
# Installs to $PREFIX/bin/hydra and $PREFIX/libexec/hydra (default PREFIX=/usr/local).
# No root required when PREFIX is writable. DESTDIR is optional staging.

set -e

usage() {
    echo "Usage: [PREFIX=/usr/local] [DESTDIR=] ./install.sh" >&2
    echo "  PREFIX    installation prefix (default: /usr/local)" >&2
    echo "  DESTDIR   optional staging directory prepended to PREFIX" >&2
    echo "  HYDRA_INSTALL_CORE  auto (default), never, or required" >&2
    echo "  HYDRA_BUILD_CORE=1  build the optional core from this checkout" >&2
    echo "  HYDRA_CORE_ARTIFACT offline hydra-core path with adjacent metadata" >&2
    echo "  HYDRA_INSTALL_TUI   auto-build when possible (default), never, or required" >&2
    echo "  HYDRA_BUILD_TUI=1   require building the native TUI from this checkout" >&2
    echo "  HYDRA_TUI_ARTIFACT  offline hydra-tui path with adjacent metadata" >&2
    echo "" >&2
    echo "Non-root example:" >&2
    echo "  PREFIX=\$HOME/.local ./install.sh" >&2
    echo "See README Quick Start." >&2
}

if [ "${1:-}" = "-h" ] || [ "${1:-}" = "--help" ]; then
    usage
    exit 0
fi

if [ $# -gt 0 ]; then
    echo "Error: Unexpected argument '$1'" >&2
    echo "Next: pass PREFIX and DESTDIR as environment variables, not flags" >&2
    usage
    exit 1
fi

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
SRC_BIN="$SCRIPT_DIR/bin/hydra"
HYDRA_VERSION="$(sed -n 's/^HYDRA_VERSION="\([^"]*\)"$/\1/p' "$SRC_BIN" | sed -n '1p')"

PREFIX="${PREFIX:-/usr/local}"
DESTDIR="${DESTDIR:-}"

case "$PREFIX" in
    /*) ;;
    *)
        PREFIX="$(pwd)/$PREFIX"
        ;;
esac

BIN_DIR="${DESTDIR}${PREFIX}/bin"
# Shell libraries of a release up to 5.2, which nothing reads any more.
OLD_LIB_DIR="${DESTDIR}${PREFIX}/lib/hydra"
CORE_DIR="${DESTDIR}${PREFIX}/libexec/hydra"
SHARE_DIR="${DESTDIR}${PREFIX}/share"

# A release package (scripts/package-release.sh) carries its helpers ready
# built in native/: use those instead of building.
FLEET_SOURCE="$SCRIPT_DIR/build/hydra-fleet"
if [ -d "$SCRIPT_DIR/native" ]; then
    package_platform="$(sed -n '1p' "$SCRIPT_DIR/native/hydra-core.platform")"
    if [ "$package_platform" != "$(uname -s) $(uname -m)" ]; then
        echo "Error: this package is for $package_platform, and this computer is $(uname -s) $(uname -m)" >&2
        exit 1
    fi
    FLEET_SOURCE="$SCRIPT_DIR/native/hydra-fleet"
    HYDRA_CORE_ARTIFACT="${HYDRA_CORE_ARTIFACT:-$SCRIPT_DIR/native/hydra-core}"
    HYDRA_TUI_ARTIFACT="${HYDRA_TUI_ARTIFACT:-$SCRIPT_DIR/native/hydra-tui}"
fi
CORE_MODE="${HYDRA_INSTALL_CORE:-auto}"
TUI_MODE="${HYDRA_INSTALL_TUI:-auto}"

case "$CORE_MODE" in
    auto|never|required) ;;
    *)
        echo "Error: HYDRA_INSTALL_CORE must be auto, never, or required" >&2
        exit 1
        ;;
esac
case "$TUI_MODE" in
    auto|never|required) ;;
    *)
        echo "Error: HYDRA_INSTALL_TUI must be auto, never, or required" >&2
        exit 1
        ;;
esac

if [ ! -f "$SRC_BIN" ]; then
    echo "Error: This script must be run from a hydra source checkout" >&2
    echo "Precondition: bin/hydra must exist next to install.sh" >&2
    echo "Next: cd to the hydra directory and run: PREFIX=\$HOME/.local ./install.sh" >&2
    exit 1
fi

if [ -z "$HYDRA_VERSION" ]; then
    echo "Error: cannot determine Hydra version from bin/hydra" >&2
    exit 1
fi

if ! grep -q "Hydra - POSIX-compliant CLI" "$SRC_BIN" 2>/dev/null; then
    echo "Error: bin/hydra does not appear to be the hydra binary" >&2
    echo "Next: cd to the hydra source checkout and retry ./install.sh" >&2
    exit 1
fi

ensure_writable() {
    target="$1"
    if [ -d "$target" ]; then
        if [ -w "$target" ]; then
            return 0
        fi
    elif mkdir -p "$target" 2>/dev/null; then
        return 0
    fi
    echo "Error: PREFIX is not writable: $target" >&2
    echo "Next: PREFIX=\$HOME/.local $0   or   sudo env PREFIX=$PREFIX $0" >&2
    echo "See README Quick Start." >&2
    return 1
}

can_build() {
    _cb_compiler="${CC:-cc}"
    command -v make >/dev/null 2>&1 && command -v "${_cb_compiler%% *}" >/dev/null 2>&1
}

# One compiler for each processor: compiling one file at a time takes most of the
# time of an installation from source.
build_jobs="$(getconf _NPROCESSORS_ONLN 2>/dev/null)" || build_jobs=2

# hydra-fleet is Hydra: bin/hydra only starts it. So it is there, and of this
# version, before anything is written.
if [ -f "$SCRIPT_DIR/Makefile" ] && can_build; then
    # make skips a build that is up to date with the sources.
    make -j"$build_jobs" -C "$SCRIPT_DIR" WERROR= build-fleet || echo "Warning: hydra-fleet build failed" >&2
fi
if [ ! -x "$FLEET_SOURCE" ]; then
    echo "Error: hydra-fleet is missing: $FLEET_SOURCE" >&2
elif ! "$FLEET_SOURCE" fleet handshake --json 2>/dev/null | grep -Fq "\"hydra_version\":\"$HYDRA_VERSION\""; then
    echo "Error: $FLEET_SOURCE is not hydra-fleet $HYDRA_VERSION" >&2
else
    fleet_ready=yes
fi
if [ "${fleet_ready:-no}" != yes ]; then
    echo "Next: install a C compiler, JSON-C development files and pkg-config, run make build-fleet, then ./install.sh again" >&2
    exit 1
fi

# A shell reads its script piece by piece. One that runs keeps the file it
# started with, because a new file takes the name.
install_program() {
    cp "$1" "$2.tmp.$$" && chmod 755 "$2.tmp.$$" && mv -f "$2.tmp.$$" "$2" && return 0
    rm -f "$2.tmp.$$"
    echo "Error: cannot install $2" >&2
    return 1
}

echo "Installing hydra to $PREFIX..."

ensure_writable "$BIN_DIR"
ensure_writable "$CORE_DIR"

echo "Installing hydra..."
install_program "$FLEET_SOURCE" "$CORE_DIR/hydra-fleet"
install_program "$SRC_BIN" "$BIN_DIR/hydra"
if [ -d "$OLD_LIB_DIR" ]; then
    rm -f "${OLD_LIB_DIR:?}"/*.sh
    rmdir "$OLD_LIB_DIR" 2>/dev/null || true
fi

# Licenses and the pinned fleet release digests (the local trust anchor for
# remote provisioning) ship with the installed prefix.
install_shared() {
    source_file="$1" destination="$2"
    [ -f "$source_file" ] || return 0
    mkdir -p "$(dirname "$destination")"
    cp "$source_file" "$destination.tmp"
    chmod 644 "$destination.tmp"
    mv -f "$destination.tmp" "$destination"
}
echo "Installing licenses and fleet asset digests..."
install_shared "$SCRIPT_DIR/LICENSE" "$SHARE_DIR/licenses/hydra/LICENSE"
install_shared "$SCRIPT_DIR/docs/licenses/json-c.txt" "$SHARE_DIR/licenses/hydra/json-c.txt"
install_shared "$SCRIPT_DIR/docs/licenses/json-c.txt" "$CORE_DIR/hydra-fleet.LICENSE"
install_shared "$SCRIPT_DIR/release/fleet-assets.tsv" "$SHARE_DIR/hydra/fleet-assets.tsv"
install_shared "$SCRIPT_DIR/uninstall.sh" "$SHARE_DIR/hydra/uninstall.sh"

core_hash() {
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum "$1" | awk '{print $1}'
    elif command -v shasum >/dev/null 2>&1; then
        shasum -a 256 "$1" | awk '{print $1}'
    else
        echo "Error: native installation requires sha256sum or shasum" >&2
        return 1
    fi
}

# Install one native helper with its checksum, platform, dependency and source
# records, or leave what was installed before in place.
# Usage: install_native <file> <version line> <label> <description> <source> <artifact|built|local>
install_native() {
    name="$1" version_line="$2" label="$3" description="$4" native_source="$5" origin="$6"
    if [ "$origin" = artifact ]; then
        for metadata in sha256 platform dependencies source; do
            if [ ! -f "$native_source.$metadata" ]; then
                echo "Error: offline $label artifact metadata is missing: $native_source.$metadata" >&2
                exit 1
            fi
        done
    fi
    [ -x "$native_source" ] || {
        echo "Error: $label artifact is not executable: $native_source" >&2
        exit 1
    }
    ensure_writable "$CORE_DIR"
    expected_platform="$(uname -s) $(uname -m)"
    actual_hash="$(core_hash "$native_source")"
    if [ "$origin" = artifact ]; then
        artifact_platform="$(sed -n '1p' "$native_source.platform")"
        if [ "$artifact_platform" != "$expected_platform" ]; then
            echo "Error: $label artifact platform does not match this host" >&2
            echo "Expected: $expected_platform" >&2
            echo "Artifact: $artifact_platform" >&2
            exit 1
        fi
        expected_hash="$(awk 'NR == 1 {print $1}' "$native_source.sha256")"
        if [ -z "$expected_hash" ] || [ "$actual_hash" != "$expected_hash" ]; then
            echo "Error: $label artifact checksum verification failed" >&2
            exit 1
        fi
    fi
    if [ "$("$native_source" --protocol-version 2>/dev/null || true)" != "${version_line##* }" ] || \
       [ "$("$native_source" --version 2>/dev/null || true)" != "$version_line" ]; then
        echo "Error: $label artifact version handshake failed" >&2
        exit 1
    fi

    stage="$(mktemp "$CORE_DIR/.$name.XXXXXX")"
    cp "$native_source" "$stage"
    chmod +x "$stage"
    printf '%s  %s\n' "$actual_hash" "$name" > "$stage.sha256"
    printf '%s\n' "$expected_platform" > "$stage.platform"
    if [ "$origin" = artifact ]; then
        cp "$native_source.source" "$stage.source"
    elif [ "$origin" = local ]; then
        printf 'hydra-%s-local-build\n' "$HYDRA_VERSION" > "$stage.source"
    elif source_commit="$(git -C "$SCRIPT_DIR" rev-parse HEAD 2>/dev/null)"; then
        printf '%s\n' "$source_commit" > "$stage.source"
    else
        printf 'hydra-%s-source-tree\n' "$HYDRA_VERSION" > "$stage.source"
    fi
    if [ "$origin" = artifact ]; then
        cp "$native_source.dependencies" "$stage.dependencies"
    elif command -v otool >/dev/null 2>&1; then
        otool -L "$stage" > "$stage.dependencies"
    elif command -v ldd >/dev/null 2>&1; then
        ldd "$stage" > "$stage.dependencies"
    else
        printf 'dependency inspection unavailable on %s\n' "$expected_platform" > "$stage.dependencies"
    fi

    for installed in "$name" "$name.sha256" "$name.platform" "$name.dependencies" "$name.source"; do
        if [ -e "$CORE_DIR/$installed" ]; then
            mv -f "$CORE_DIR/$installed" "$CORE_DIR/$installed.rollback"
        fi
    done
    if mv "$stage" "$CORE_DIR/$name" && \
       mv "$stage.sha256" "$CORE_DIR/$name.sha256" && \
       mv "$stage.platform" "$CORE_DIR/$name.platform" && \
       mv "$stage.source" "$CORE_DIR/$name.source" && \
       mv "$stage.dependencies" "$CORE_DIR/$name.dependencies"; then
        echo "Installed $description for $expected_platform"
    else
        echo "Error: $label artifact replacement failed; restoring prior ${description##* }" >&2
        for installed in "$name" "$name.sha256" "$name.platform" "$name.dependencies" "$name.source"; do
            rm -f "${CORE_DIR:?}/${installed:?}"
            [ ! -e "$CORE_DIR/$installed.rollback" ] || mv -f "$CORE_DIR/$installed.rollback" "$CORE_DIR/$installed"
        done
        exit 1
    fi
}

CORE_SOURCE=""
# Where the source came from: artifact, built (from these sources) or local
# (an earlier build).
CORE_ORIGIN=local
if [ "$CORE_MODE" != never ]; then
    if [ "${HYDRA_BUILD_CORE:-0}" = 1 ]; then
        echo "Building optional read-only native helper..."
        make -j"$build_jobs" -C "$SCRIPT_DIR" WERROR= build-core
        CORE_ORIGIN=built
    fi
    if [ -n "${HYDRA_CORE_ARTIFACT:-}" ]; then
        CORE_SOURCE="$HYDRA_CORE_ARTIFACT"
        CORE_ORIGIN=artifact
    elif [ -x "$SCRIPT_DIR/build/hydra-core" ]; then
        # An earlier build may be of older sources; make knows.
        if can_build; then
            if make -j"$build_jobs" -C "$SCRIPT_DIR" WERROR= build-core; then
                CORE_ORIGIN=built
            else
                echo "Warning: native helper build failed" >&2
            fi
        fi
        if [ "$CORE_MODE" = required ] || \
           [ "$("$SCRIPT_DIR/build/hydra-core" --version 2>/dev/null || true)" = "Hydra core $HYDRA_VERSION protocol 1" ]; then
            CORE_SOURCE="$SCRIPT_DIR/build/hydra-core"
        else
            echo "Warning: ignoring stale local native helper; installing without it" >&2
        fi
    fi
fi

if [ "$CORE_MODE" = required ] && [ -z "$CORE_SOURCE" ]; then
    echo "Error: native helper is required but no artifact is available" >&2
    echo "Next: set HYDRA_BUILD_CORE=1 or HYDRA_CORE_ARTIFACT=/path/to/hydra-core" >&2
    exit 1
fi

if [ -n "$CORE_SOURCE" ]; then
    install_native hydra-core "Hydra core $HYDRA_VERSION protocol 1" native "optional native helper" "$CORE_SOURCE" "$CORE_ORIGIN"
fi

TUI_SOURCE=""
TUI_ORIGIN=local
if [ "$TUI_MODE" = never ] && [ -d "$CORE_DIR" ]; then
    ensure_writable "$CORE_DIR"
    for installed in hydra-tui hydra-tui.sha256 hydra-tui.platform hydra-tui.dependencies hydra-tui.source; do
        rm -f "$CORE_DIR/$installed" "$CORE_DIR/$installed.rollback" || {
            echo "Error: could not remove installed native TUI: $CORE_DIR/$installed" >&2
            exit 1
        }
    done
fi
if [ "$TUI_MODE" != never ]; then
    if [ "${HYDRA_BUILD_TUI:-0}" = 1 ]; then
        echo "Building native mission-control TUI..."
        make -j"$build_jobs" -C "$SCRIPT_DIR" WERROR= build-tui
        TUI_ORIGIN=built
    elif [ -z "${HYDRA_TUI_ARTIFACT:-}" ] && can_build; then
        # make skips a build that is up to date with the sources.
        echo "Building native mission-control TUI by default..."
        if make -j"$build_jobs" -C "$SCRIPT_DIR" WERROR= build-tui; then
            TUI_ORIGIN=built
        else
            echo "Warning: native TUI build failed" >&2
        fi
    fi
    if [ -n "${HYDRA_TUI_ARTIFACT:-}" ]; then
        TUI_SOURCE="$HYDRA_TUI_ARTIFACT"
        TUI_ORIGIN=artifact
    elif [ -x "$SCRIPT_DIR/build/hydra-tui" ] && \
         [ "$("$SCRIPT_DIR/build/hydra-tui" --version 2>/dev/null || true)" = "Hydra TUI $HYDRA_VERSION protocol 2" ]; then
        TUI_SOURCE="$SCRIPT_DIR/build/hydra-tui"
    elif [ -x "$SCRIPT_DIR/build/hydra-tui" ]; then
        echo "Warning: ignoring stale local native TUI; installing without it ('hydra tui' will not be available)" >&2
    else
        echo "Warning: no native TUI to install; 'hydra tui' will not be available" >&2
    fi
fi

if [ "$TUI_MODE" = required ] && [ -z "$TUI_SOURCE" ]; then
    echo "Error: native TUI is required but no artifact is available" >&2
    echo "Next: set HYDRA_BUILD_TUI=1 or HYDRA_TUI_ARTIFACT=/path/to/hydra-tui" >&2
    exit 1
fi

if [ -n "$TUI_SOURCE" ]; then
    install_native hydra-tui "Hydra TUI $HYDRA_VERSION protocol 2" "native TUI" "native TUI" "$TUI_SOURCE" "$TUI_ORIGIN"
fi

# The installed command starts, and finds the program beside it.
if ! ver_out="$("$BIN_DIR/hydra" version)" || ! HYDRA_FLEET_BIN='' "$BIN_DIR/hydra" help >/dev/null; then
    echo "Error: Installed hydra could not run" >&2
    echo "Next: run $BIN_DIR/hydra help to see why, and see README Quick Start" >&2
    exit 1
fi

echo ""
echo "Installation complete!"
echo ""
echo "$ver_out"
echo "Binary: $BIN_DIR/hydra"
echo "Program: $CORE_DIR/hydra-fleet"
[ -z "$CORE_SOURCE" ] || echo "Native core: $CORE_DIR/hydra-core"
[ -z "$TUI_SOURCE" ] || echo "Native TUI: $CORE_DIR/hydra-tui"
echo ""
echo "Run 'hydra doctor' to verify readiness, or see README Quick Start."
echo ""

case ":$PATH:" in
    *":$PREFIX/bin:"*)
        ;;
    *)
        echo "WARNING: $PREFIX/bin is not in your PATH"
        echo "Next: add it to your shell configuration:"
        echo "  export PATH=\"$PREFIX/bin:\$PATH\""
        ;;
esac
