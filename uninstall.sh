#!/bin/sh
# Uninstall script for hydra
# Removes $PREFIX/bin/hydra and $PREFIX/lib/hydra (default PREFIX=/usr/local).

set -e

usage() {
    echo "Usage: [PREFIX=/usr/local] [DESTDIR=] ./uninstall.sh [--purge]" >&2
    echo "  PREFIX    installation prefix (default: the one this copy is installed in, or /usr/local)" >&2
    echo "  DESTDIR   optional staging directory prepended to PREFIX" >&2
    echo "  --purge   Remove user data non-interactively (HYDRA_HOME and ~/.hydra)" >&2
    echo "" >&2
    echo "Non-root example:" >&2
    echo "  PREFIX=\$HOME/.local ./uninstall.sh" >&2
}

PURGE=false

while [ $# -gt 0 ]; do
    case "$1" in
        --purge)
            PURGE=true
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "Error: Unknown option '$1'" >&2
            echo "Next: run ./uninstall.sh --help for usage" >&2
            usage
            exit 1
            ;;
    esac
done

# The copy that install.sh puts in PREFIX/share/hydra removes that installation.
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
if [ -z "${PREFIX:-}" ] && [ -z "${DESTDIR:-}" ]; then
    case "$SCRIPT_DIR" in
        */share/hydra) PREFIX="${SCRIPT_DIR%/share/hydra}" ;;
    esac
fi
PREFIX="${PREFIX:-/usr/local}"
DESTDIR="${DESTDIR:-}"

case "$PREFIX" in
    /*) ;;
    *)
        PREFIX="$(pwd)/$PREFIX"
        ;;
esac

BIN_DIR="${DESTDIR}${PREFIX}/bin"
LIB_DIR="${DESTDIR}${PREFIX}/lib/hydra"
CORE_DIR="${DESTDIR}${PREFIX}/libexec/hydra"
SHARE_DIR="${DESTDIR}${PREFIX}/share"

echo "Uninstalling hydra from $PREFIX..."

if [ -f "$BIN_DIR/hydra" ]; then
    if [ ! -w "$BIN_DIR" ] && [ ! -w "$BIN_DIR/hydra" ]; then
        echo "Error: PREFIX is not writable: $BIN_DIR" >&2
        echo "Next: PREFIX=\$HOME/.local $0   or   sudo env PREFIX=$PREFIX $0" >&2
        exit 1
    fi
    echo "Removing hydra binary..."
    rm -f "$BIN_DIR/hydra"
else
    echo "Hydra binary not found at $BIN_DIR/hydra"
fi

if [ -d "$CORE_DIR" ]; then
    echo "Removing native helper files..."
    rm -rf "$CORE_DIR"
fi

# Remove Hydra's own shared files; share/ and share/licenses stay for others.
for shared_dir in "$SHARE_DIR/hydra" "$SHARE_DIR/licenses/hydra"; do
    if [ -d "$shared_dir" ]; then
        echo "Removing $shared_dir..."
        rm -rf "$shared_dir"
    fi
done

if [ -d "$LIB_DIR" ]; then
    if [ ! -w "$LIB_DIR" ] && [ ! -w "$(dirname "$LIB_DIR")" ]; then
        echo "Error: PREFIX is not writable: $LIB_DIR" >&2
        echo "Next: PREFIX=\$HOME/.local $0   or   sudo env PREFIX=$PREFIX $0" >&2
        exit 1
    fi
    echo "Removing library files..."
    rm -rf "$LIB_DIR"
else
    echo "Library directory not found at $LIB_DIR"
fi

# Resolve the invoking user's home directory (not root's) when run via sudo
TARGET_HOME="$HOME"
if [ -n "${SUDO_USER:-}" ]; then
    # A quoted name after ~ is not expanded, so eval, for a plain name only.
    case "$SUDO_USER" in
        -*|*[!A-Za-z0-9._-]*) ;;
        *)
            if TARGET_HOME_TMP="$(eval "cd ~$SUDO_USER" 2>/dev/null && pwd)"; then
                TARGET_HOME="$TARGET_HOME_TMP"
            fi
            ;;
    esac
fi

remove_user_data() {
    USER_DATA="$1"
    if [ -d "$USER_DATA" ]; then
        echo ""
        echo "User data found at $USER_DATA"
        echo "This may contain session mappings, layouts, and dashboard state."
        if [ "$PURGE" = true ]; then
            echo "--purge specified: removing user data at $USER_DATA..."
            rm -rf "$USER_DATA"
        else
            printf "Do you want to remove user data at this location? (y/N): "
            # No terminal and no answer: keep the data.
            read -r response || response=
            case "$response" in
                [yY][eE][sS]|[yY])
                    echo "Removing user data at $USER_DATA..."
                    rm -rf "$USER_DATA"
                    ;;
                *)
                    echo "Keeping user data at $USER_DATA"
                    ;;
            esac
        fi
    fi
}

if [ -n "${HYDRA_HOME:-}" ]; then
    remove_user_data "$HYDRA_HOME"
fi
if [ "${HYDRA_HOME:-}" != "$TARGET_HOME/.hydra" ]; then
    remove_user_data "$TARGET_HOME/.hydra"
fi

echo ""
echo "Hydra has been uninstalled."
echo "Binary removed from: $BIN_DIR/hydra"
echo "Libraries removed from: $LIB_DIR"
echo "Native helper removed from: $CORE_DIR"
echo "Shared files removed from: $SHARE_DIR/hydra and $SHARE_DIR/licenses/hydra"
