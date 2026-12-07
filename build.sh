#!/bin/bash
# Build the host tests and the Pico firmware, with defaults for two Pico 2 +
# Core1262-868M HF boards.
#
#   ./build.sh [tests|firmware|all]        (default: all)
#
# Output:
#   build/tests                         host tests (run them with ./test.sh)
#   build/pico-rnode/pico-rnode.uf2     RNode firmware for Reticulum
#   build/pico-rnode-test/pico-rnode.uf2  the same with test commands on the
#                                       log port (cw), for ./test.sh channel
#   build/pico-rnode-multi/pico-rnode.uf2  two radios, multi-interface
#                                       protocol (RNodeMultiInterface); runs
#                                       with only the first module fitted
#   build/sx1262-ping/sx1262-ping.uf2   bring-up apps
#   build/sx1262-ping/sx1262-listen.uf2
#   build/sx1262-ping/sx1262-noise.uf2  noise measurement (receive only)
#
# Settings (environment):
#   PICO_SDK_PATH      default ../pico/pico-sdk
#   PICO_BOARD         default pico2
#   PING_TXPOWER_DBM   TX power of the bring-up apps, default -9 (low power)
#   RNODE_ROOT         pico-rnode-protocol checkout, default ../pico-rnode-protocol
#   KISS_ROOT          pico-kiss-protocol checkout, default ../pico-kiss-protocol
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
what=${1:-all}

export PICO_SDK_PATH=${PICO_SDK_PATH:-$(cd "$here/../pico/pico-sdk" 2>/dev/null && pwd || true)}
PICO_BOARD=${PICO_BOARD:-pico2}
PING_TXPOWER_DBM=${PING_TXPOWER_DBM:--9}
RNODE_ROOT=${RNODE_ROOT:-$here/../pico-rnode-protocol}
KISS_ROOT=${KISS_ROOT:-$here/../pico-kiss-protocol}
jobs=$(nproc)

build_tests() {
    cmake -S "$here/tests" -B "$here/build/tests" -DRNODE_ROOT="$RNODE_ROOT"
    cmake --build "$here/build/tests" -j"$jobs"
}

build_firmware() {
    if [ ! -d "$PICO_SDK_PATH" ]; then
        echo "error: Pico SDK not found; set PICO_SDK_PATH" >&2
        exit 1
    fi
    cmake -S "$here/apps/pico-rnode" -B "$here/build/pico-rnode" \
        -DPICO_BOARD="$PICO_BOARD" -DRNODE_ROOT="$RNODE_ROOT" -DKISS_ROOT="$KISS_ROOT"
    cmake --build "$here/build/pico-rnode" -j"$jobs"
    cmake -S "$here/apps/pico-rnode" -B "$here/build/pico-rnode-test" \
        -DPICO_BOARD="$PICO_BOARD" -DRNODE_ROOT="$RNODE_ROOT" -DKISS_ROOT="$KISS_ROOT" \
        -DPICO_RNODE_TEST_COMMANDS=ON
    cmake --build "$here/build/pico-rnode-test" -j"$jobs"
    cmake -S "$here/apps/pico-rnode" -B "$here/build/pico-rnode-multi" \
        -DPICO_BOARD="$PICO_BOARD" -DRNODE_ROOT="$RNODE_ROOT" -DKISS_ROOT="$KISS_ROOT" \
        -DPICO_RNODE_RADIOS=2
    cmake --build "$here/build/pico-rnode-multi" -j"$jobs"
    cmake -S "$here/apps/sx1262-ping" -B "$here/build/sx1262-ping" \
        -DPICO_BOARD="$PICO_BOARD" -DPING_TXPOWER_DBM="$PING_TXPOWER_DBM"
    cmake --build "$here/build/sx1262-ping" -j"$jobs"
}

case $what in
    tests)    build_tests ;;
    firmware) build_firmware ;;
    all)      build_tests; build_firmware ;;
    *)        echo "usage: $0 [tests|firmware|all]" >&2; exit 2 ;;
esac
