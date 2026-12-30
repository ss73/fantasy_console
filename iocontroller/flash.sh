#!/bin/bash
# Builds the I/O controller firmware and flashes it onto the Pico 2 W over USB.
#
#   ./flash.sh          build, then flash
#   ./flash.sh --wifi   build, then update it over Wi-Fi (tools/fwpush io)
#
# If the running firmware is ours, it is rebooted into BOOTSEL by opening its USB serial port at
# 1200 baud; otherwise hold BOOTSEL while plugging the Pico 2 W in. The .uf2 is then copied to the
# RP2350 drive.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
. "$HOME/pico/env.sh"

[ -d "$HERE/build" ] || cmake -S "$HERE" -B "$HERE/build" -G Ninja -DPICOTOOL_FETCH_FROM_GIT_PATH="$HOME/pico/picotool-src" > /dev/null
ninja -C "$HERE/build"
[ "${1:-}" = --wifi ] && exec "$HERE/../tools/fwpush" io

if [ ! -d /Volumes/RP2350 ]; then
    # the I/O controller by its USB name, never the console
    port="$("$HERE/../tools/pico-port" "Retro IO")"
    if [ -n "$port" ]; then
        echo "rebooting $port into BOOTSEL"
        stty -f "$port" 1200 || true
    fi
    for _ in $(seq 1 50); do
        [ -d /Volumes/RP2350 ] && break
        sleep 0.2
    done
fi
if [ ! -d /Volumes/RP2350 ]; then
    echo "no RP2350 drive: hold BOOTSEL while plugging the Pico 2 W in, then run this again" >&2
    exit 1
fi
# the drive can appear a moment before it accepts writes
for _ in $(seq 1 20); do
    cp "$HERE/build/iocontroller.uf2" /Volumes/RP2350/ 2>/dev/null && { echo "flashed"; exit 0; }
    sleep 0.5
done
echo "could not write to the RP2350 drive" >&2
exit 1
