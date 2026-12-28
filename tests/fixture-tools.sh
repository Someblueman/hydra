#!/bin/sh
# Test-only native helpers; no helper is installed with the shell CLI.
# _fixture_tool ROOT NAME builds build/NAME once per test process and sets
# _ft_binary. Make tracks every source dependency; the targets that run tests
# build these first, so parallel cases find them up to date.
_fixture_tool() {
    _ft_build=${BUILD_DIR:?BUILD_DIR is required: run via make test or make test-one T=<name>}
    case $_ft_build in /*) ;; *) _ft_build="$1/$_ft_build" ;; esac
    _ft_binary="$_ft_build/$2"
    case " ${_ft_ready:-} " in *" $_ft_binary "*) return 0 ;; esac
    make -s -C "$1" BUILD_DIR="$_ft_build" "$_ft_binary" >&2 || return 1
    _ft_ready="${_ft_ready:-} $_ft_binary"
}

fixture_json() {
    _fixture_tool "$(CDPATH='' cd -- "${HYDRA_TEST_ROOT:-${root:?}}" && pwd)" native-tests/fixture-json || return 1
    "$_ft_binary" "$@"
}

fixture_lock() {
    _fixture_tool "$(CDPATH='' cd -- "${HYDRA_TEST_ROOT:-${root:?}}" && pwd)" fixture-lock || return 1
    "$_ft_binary" "$@"
}

fixture_bundle() {
    _fixture_tool "$(CDPATH='' cd -- "${HYDRA_TEST_ROOT:-${root:?}}" && pwd)" fixture-bundle || return 1
    "$_ft_binary" "$@"
}

fixture_epic() {
    _fixture_tool "$(CDPATH='' cd -- "${HYDRA_TEST_ROOT:-${root:?}}" && pwd)" fixture-epic || return 1
    "$_ft_binary" "$@"
}

statistics_evidence() {
    _fixture_tool "$(CDPATH='' cd -- "$(dirname "$1")/.." && pwd)" native-tests/statistics-evidence || return 1
    BUILD_DIR="$_ft_build" "$_ft_binary" "$@"
}
