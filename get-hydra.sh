#!/bin/sh
# Install Hydra from a ready-built release package. No compiler, no root.
#
#   curl -fsSL https://github.com/Someblueman/hydra/releases/latest/download/get-hydra.sh | sh
#
# Options go after `sh -s --`:
#   --version X.Y.Z  that release instead of the latest
#   --prefix DIR     where to install (default: ~/.local)
#
# Run it again to upgrade. The package is checked against the release's
# SHA256SUMS before anything in it runs.
set -eu

RELEASES="${HYDRA_RELEASES_URL:-https://github.com/Someblueman/hydra/releases}"

die() {
    echo "Error: $1" >&2
    [ -z "${2:-}" ] || echo "Next: $2" >&2
    exit 1
}
has() { command -v "$1" >/dev/null 2>&1; }

fetch() { # URL FILE
    if has curl; then
        curl -fsSL --retry 2 -o "$2" "$1"
    elif has wget; then
        wget -q -O "$2" "$1"
    else
        die 'curl or wget is needed to download Hydra' 'install one of them and run this again'
    fi
}
sha256_of() {
    if has sha256sum; then
        sha256sum "$1" | awk '{print $1}'
    elif has shasum; then
        shasum -a 256 "$1" | awk '{print $1}'
    else
        die 'sha256sum or shasum is needed to check the download'
    fi
}
detect_platform() {
    machine="$(uname -m)"
    case "$(uname -s)" in
        Linux)
            case "$machine" in
                x86_64) echo linux-x86_64 ;;
                aarch64) echo linux-aarch64 ;;
            esac ;;
        Darwin)
            case "$machine" in
                arm64) echo macos-arm64 ;;
                x86_64) echo macos-x86_64 ;;
            esac ;;
    esac
}
# How this computer installs the named packages, or nothing when unknown.
package_command() {
    if has brew; then echo "brew install $*"
    elif has apt-get; then echo "sudo apt-get install -y $*"
    elif has dnf; then echo "sudo dnf install -y $*"
    elif has pacman; then echo "sudo pacman -S $*"
    elif has zypper; then echo "sudo zypper install $*"
    elif has apk; then echo "apk add $*"
    fi
}
# The one line that puts DIR on PATH in new terminals of the user's shell.
path_command() {
    case "${SHELL:-}" in
        */fish) printf 'fish_add_path "%s"\n' "$1"; return ;;
        */zsh) rc="$HOME/.zshrc" ;;
        */bash) if [ "$(uname -s)" = Darwin ]; then rc="$HOME/.bash_profile"; else rc="$HOME/.bashrc"; fi ;;
        *) rc="$HOME/.profile" ;;
    esac
    # shellcheck disable=SC2016
    printf "echo 'export PATH=\"%s:\$PATH\"' >> \"%s\" && export PATH=\"%s:\$PATH\"\n" "$1" "$rc" "$1"
}

# Everything runs from here, so a download cut short runs nothing.
main() {
    version='' prefix=''
    while [ "$#" -gt 0 ]; do
        case "$1" in
            --version|--prefix)
                [ -n "${2:-}" ] || die "$1 needs a value"
                if [ "$1" = --version ]; then version="${2#v}"; else prefix="$2"; fi
                shift 2 ;;
            -h|--help)
                echo 'Usage: get-hydra.sh [--version X.Y.Z] [--prefix DIR]'
                exit 0 ;;
            *) die "unknown option $1" 'use --version X.Y.Z or --prefix DIR' ;;
        esac
    done
    [ -n "$prefix" ] || prefix="${HOME:?HOME is not set}/.local"
    case "$prefix" in /*) ;; *) prefix="$(pwd)/$prefix" ;; esac

    platform="$(detect_platform)"
    [ -n "$platform" ] || die "there is no ready-built Hydra for $(uname -s) $(uname -m)" \
        'build it from source: https://github.com/Someblueman/hydra#build-from-source'

    if [ -n "$version" ]; then base="$RELEASES/download/v$version"; else base="$RELEASES/latest/download"; fi
    work="$(mktemp -d "${TMPDIR:-/tmp}/get-hydra.XXXXXX")"
    trap 'rm -rf "$work"' 0
    trap 'exit 130' INT
    trap 'exit 143' HUP TERM

    fetch "$base/SHA256SUMS" "$work/SHA256SUMS" ||
        die "could not download $base/SHA256SUMS" 'check your connection and the version, then run this again'
    # "<digest>  hydra-<version>-<platform>.tar.gz" also names the version.
    row="$(awk -v p="$platform" '$2 ~ ("^hydra-[0-9][0-9.]*-" p "[.]tar[.]gz$") { print $1, $2; exit }' "$work/SHA256SUMS")"
    [ -n "$row" ] || die "this release has no ready-built package for $platform" \
        'build it from source: https://github.com/Someblueman/hydra#build-from-source'
    digest="${row%% *}" file="${row#* }"
    name="${file%.tar.gz}"
    release="${name#hydra-}"; release="${release%"-$platform"}"

    echo "Downloading Hydra $release for $platform..."
    fetch "$base/$file" "$work/$file" || die "could not download $base/$file" 'run this again'
    [ "$(sha256_of "$work/$file")" = "$digest" ] ||
        die "$file does not match the release's checksum; nothing was installed" 'run this again'
    tar -xzf "$work/$file" -C "$work"

    if ! (unset DESTDIR HYDRA_ROOT HYDRA_BUILD_CORE HYDRA_BUILD_TUI HYDRA_CORE_ARTIFACT HYDRA_TUI_ARTIFACT
        PREFIX="$prefix" HYDRA_INSTALL_CORE=required HYDRA_INSTALL_TUI=required HYDRA_INSTALL_FLEET=required \
            sh "$work/$name/install.sh") > "$work/install.log" 2>&1; then
        cat "$work/install.log" >&2
        die 'Hydra was not installed'
    fi
    echo "Installed Hydra $release in $prefix"

    missing=''
    has git || missing='git'
    has tmux || missing="${missing:+$missing }tmux"
    if [ -n "$missing" ]; then
        echo ''
        # shellcheck disable=SC2086
        install_missing="$(package_command $missing)"
        echo "Hydra also needs: $missing"
        [ -z "$install_missing" ] || echo "  $install_missing"
    fi

    found="$(command -v hydra 2>/dev/null || true)"
    if [ "$found" != "$prefix/bin/hydra" ]; then
        echo ''
        if [ -n "$found" ]; then
            echo "Another hydra comes first on your PATH: $found"
            echo "To use this one, run:"
        else
            echo "To use the hydra command, run:"
        fi
        echo "  $(path_command "$prefix/bin")"
    fi
    echo ''
    echo "Then, in a Git repository: hydra init, and hydra tui."
    echo "To remove Hydra: sh \"$prefix/share/hydra/uninstall.sh\""
}

main "$@"
