#!/bin/bash
# Run the tests, with defaults for the current setup: two Pico 2 +
# Core1262-868M HF boards on USB.
#
#   ./test.sh                 host tests only
#   ./test.sh hw [RUNS]       also flash pico-rnode onto both boards and run
#                             Reticulum's end-to-end test over the air RUNS
#                             times (default 1)
#   ./test.sh hw-only [RUNS]  the hardware test without the host tests
#   ./test.sh rnodeconf       flash board A and run Reticulum's rnodeconf on it:
#                             provision the EEPROM (with a throwaway key), TNC
#                             mode, reset, normal mode, then wipe it again.
#                             Board A must start unprovisioned.
#   ./test.sh multi [RUNS]    flash the two-radio, multi-interface build onto
#                             both boards and run Reticulum's end-to-end test
#                             through RNodeMultiInterface RUNS times (default
#                             1), then put the normal build back. Radio 0
#                             carries the traffic; RNODE_E2E_RADIOS=2 also
#                             configures radio 1 (which fails to start if its
#                             module is not fitted; the test still passes)
#   ./test.sh channel         flash both boards and test channel activity
#                             sampling: noise floor, channel load, and
#                             interference (a 3 s carrier from board B, twice)
#                             with and without interference avoidance.
#                             Uses the test build (cw command on the log
#                             port), and puts the normal build back after.
#
# Settings (environment):
#   BOARD_A, BOARD_B    USB serial numbers of the two boards
#                       (default 9998931D76FC3184 and 8B346BF3A4D267FD)
#   FLASH=0             use the firmware already on the boards
#   RETICULUM_PYTHON    Python that can import RNS,
#                       default ~/reticulum-env/bin/python3
#   RNODE_E2E_TXPOWER   TX power in dBm, default 0 (Reticulum's minimum)
#   RNODE_E2E_KEEP=1    keep the Reticulum logs even when a run passes
#   plus the build.sh settings.
#
# Flashing: opening a board's serial port at 1200 baud reboots it into
# BOOTSEL; the UF2 is then copied to the RP2350 drive that appears under
# /run/media/$USER (or /media/$USER).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
mode=${1:-host}
runs=${2:-1}

BOARD_A=${BOARD_A:-9998931D76FC3184}
BOARD_B=${BOARD_B:-8B346BF3A4D267FD}
FLASH=${FLASH:-1}
RETICULUM_PYTHON=${RETICULUM_PYTHON:-$HOME/reticulum-env/bin/python3}
export RNODE_E2E_TXPOWER=${RNODE_E2E_TXPOWER:-0}
RNODE_ROOT=${RNODE_ROOT:-$here/../pico-rnode-protocol}

host_tests() {
    "$here/build.sh" tests
    ctest --test-dir "$here/build/tests" --output-on-failure
}

# The board's first serial port, whatever firmware it runs.
port_of() {
    local p
    for p in /dev/serial/by-id/*_"$1"-if00; do
        [ -e "$p" ] && { echo "$p"; return 0; }
    done
    return 0
}

mount_bootsel() {
    local dev
    dev=$(lsblk -rno NAME,LABEL 2>/dev/null | awk '$2 ~ /^RP2350/ { print "/dev/" $1; exit }')
    [ -n "$dev" ] && udisksctl mount -b "$dev" >/dev/null 2>&1 || true
}

bootsel_drives() {
    ls -d /run/media/"$USER"/RP2350* /media/"$USER"/RP2350* 2>/dev/null || true
}

flash() {   # flash SERIAL UF2
    local serial=$1 uf2=$2 port before drive
    port=$(port_of "$serial")
    if [ -z "$port" ]; then
        echo "error: board $serial not found under /dev/serial/by-id" >&2
        exit 1
    fi
    # Wait for the previous board's drive to go away: every board's drive
    # has the same name, so it would hide this one's.
    for _ in $(seq 50); do
        [ -z "$(bootsel_drives)" ] && break
        sleep 0.2
    done
    before=$(bootsel_drives)
    stty -F "$port" 1200 2>/dev/null || true
    for i in $(seq 100); do         # up to 20 s for the drive to mount
        # If the desktop does not mount it, mount it ourselves.
        [ "$i" -gt 15 ] && [ -z "$(bootsel_drives)" ] && mount_bootsel
        for drive in $(bootsel_drives); do
            grep -qxF "$drive" <<<"$before" && continue
            if cp "$uf2" "$drive"/ 2>/dev/null; then
                sync
                echo "flashed $(basename "$uf2") to board $serial"
                return 0
            fi
        done
        sleep 0.2
    done
    echo "error: board $serial did not appear as a BOOTSEL drive" >&2
    exit 1
}

wait_for_rnode() {   # wait_for_rnode SERIAL: the RNode port, once it is back
    local port=/dev/serial/by-id/usb-fruit-bat_Pico_RNode_$1-if00
    for _ in $(seq 100); do
        [ -e "$port" ] && { echo "$port"; return 0; }
        sleep 0.2
    done
    echo "error: board $1 did not come back as a Pico RNode" >&2
    exit 1
}

hw_test() {
    if ! "$RETICULUM_PYTHON" -c "import RNS" 2>/dev/null; then
        echo "error: $RETICULUM_PYTHON cannot import RNS; set RETICULUM_PYTHON" >&2
        exit 1
    fi
    if [ "$FLASH" = 1 ]; then
        "$here/build.sh" firmware
        local uf2=$here/build/pico-rnode/pico-rnode.uf2
        flash "$BOARD_A" "$uf2"
        flash "$BOARD_B" "$uf2"
    fi
    local a b passed=0
    a=$(wait_for_rnode "$BOARD_A")
    b=$(wait_for_rnode "$BOARD_B")
    sleep 1
    for i in $(seq "$runs"); do
        echo "=== hardware end-to-end run $i of $runs (${RNODE_E2E_TXPOWER} dBm)"
        if "$RETICULUM_PYTHON" -u "$RNODE_ROOT/tests/e2e/run_e2e.py" --ports "$a" "$b"; then
            passed=$((passed + 1))
        fi
    done
    echo "hardware end-to-end: $passed of $runs passed"
    [ "$passed" = "$runs" ]
}

rnodeconf_test() {
    if [ "$FLASH" = 1 ]; then
        "$here/build.sh" firmware
        flash "$BOARD_A" "$here/build/pico-rnode/pico-rnode.uf2"
    fi
    local a
    a=$(wait_for_rnode "$BOARD_A")
    sleep 1
    "$RETICULUM_PYTHON" -u "$RNODE_ROOT/tests/e2e/run_rnodeconf.py" --port "$a"
}

multi_test() {
    if [ "$FLASH" = 1 ]; then
        "$here/build.sh" firmware
        flash "$BOARD_A" "$here/build/pico-rnode-multi/pico-rnode.uf2"
        flash "$BOARD_B" "$here/build/pico-rnode-multi/pico-rnode.uf2"
    fi
    local a b passed=0
    a=$(wait_for_rnode "$BOARD_A")
    b=$(wait_for_rnode "$BOARD_B")
    sleep 1
    for i in $(seq "$runs"); do
        echo "=== multi-interface end-to-end run $i of $runs (${RNODE_E2E_TXPOWER} dBm)"
        if "$RETICULUM_PYTHON" -u "$RNODE_ROOT/tests/e2e/run_e2e.py" --ports "$a" "$b" multi; then
            passed=$((passed + 1))
        fi
    done
    echo "multi-interface end-to-end: $passed of $runs passed"
    if [ "$FLASH" = 1 ]; then       # back to the normal build
        flash "$BOARD_A" "$here/build/pico-rnode/pico-rnode.uf2"
        flash "$BOARD_B" "$here/build/pico-rnode/pico-rnode.uf2"
        wait_for_rnode "$BOARD_A" >/dev/null
        wait_for_rnode "$BOARD_B" >/dev/null
    fi
    [ "$passed" = "$runs" ]
}

channel_test() {
    if [ "$FLASH" = 1 ]; then
        "$here/build.sh" firmware
        flash "$BOARD_A" "$here/build/pico-rnode-test/pico-rnode.uf2"
        flash "$BOARD_B" "$here/build/pico-rnode-test/pico-rnode.uf2"
    fi
    local a b status=0
    a=$(wait_for_rnode "$BOARD_A")
    b=$(wait_for_rnode "$BOARD_B")
    sleep 1
    "$RETICULUM_PYTHON" -u "$RNODE_ROOT/tests/e2e/run_channel.py" --ports "$a" "$b" || status=$?
    if [ "$FLASH" = 1 ]; then       # back to the normal build
        flash "$BOARD_A" "$here/build/pico-rnode/pico-rnode.uf2"
        flash "$BOARD_B" "$here/build/pico-rnode/pico-rnode.uf2"
        wait_for_rnode "$BOARD_A" >/dev/null
        wait_for_rnode "$BOARD_B" >/dev/null
    fi
    return $status
}

case $mode in
    host)    host_tests ;;
    hw)      host_tests; hw_test ;;
    hw-only) hw_test ;;
    rnodeconf) rnodeconf_test ;;
    multi)   multi_test ;;
    channel) channel_test ;;
    *)       echo "usage: $0 [host|hw [RUNS]|hw-only [RUNS]|multi [RUNS]|rnodeconf|channel]" >&2; exit 2 ;;
esac
