#!/usr/bin/env bash
# The Hombre Operating System.
# Copyright © 2026 Adam Waldenberg and Adeptum AB.
#
# SPDX-License-Identifier: GPL-3.0-or-later
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <https://www.gnu.org/licenses/>.
#
# Website: https://www.adeptum.se
# Contact: info@adeptum.se

# Boots the image in a machine whose only input devices are the PS/2
# keyboard and mouse of QEMU's i8042 (no USB controller at all), types and
# moves the mouse through the QEMU monitor, and succeeds only when every
# expected line shows up on the serial console and the screen shows more
# than a blank frame. It checks the driver of kernel/ps2.cpp.
#
# usage: check_ps2.sh [build-dir]    (default: build next to tools/)
set -euo pipefail

tools_dir="$(cd "$(dirname "$0")" && pwd)"
build_dir="${1:-$tools_dir/../build}"
ovmf_dir=/usr/share/OVMF
image=$build_dir/hombre.img
disk=$build_dir/disk.img
timeout_seconds=60

for f in "$image" "$disk"; do
    [[ -f $f ]] || { echo "missing $f (run make image disk-image)" >&2; exit 1; }
done
command -v socat > /dev/null || { echo "$0: needs socat" >&2; exit 1; }
command -v python3 > /dev/null || { echo "$0: needs python3" >&2; exit 1; }

work=$(mktemp -d "$build_dir/check-ps2.XXXXXX")
serial_log=$work/serial.log
monitor_socket=$work/monitor.sock
vars=$work/OVMF_VARS.fd
screen=$work/screen.ppm
qemu_pid=
monitor_fd=

cleanup() {
    [[ -n $monitor_fd ]] && exec {monitor_fd}>&- 2> /dev/null || true
    [[ -n $qemu_pid ]] && kill "$qemu_pid" 2> /dev/null || true
    [[ -n $qemu_pid ]] && wait "$qemu_pid" 2> /dev/null || true
    rm -f "$monitor_socket" "$vars"
    # The serial log and the screendumps stay for a look.
}
trap cleanup EXIT
trap '' PIPE

monitor_send() {
    if [[ -z $monitor_fd ]]; then
        exec {monitor_fd}> >(exec socat - "UNIX-CONNECT:$monitor_socket" > /dev/null)
    fi
    echo "$1" >&"$monitor_fd" || { echo "$0: monitor connection gone: $1" >&2; exit 1; }
    sleep 0.25
}

has() { grep -qF -- "$1" "$serial_log"; }

wait_for() {
    local marker=$1 i
    for ((i = 0; i < timeout_seconds * 4; i++)); do
        has "$marker" && return 0
        kill -0 "$qemu_pid" 2> /dev/null || break
        sleep 0.25
    done
    echo "FAIL: '$marker' not on the serial console ($serial_log)" >&2
    exit 1
}

start_qemu() {
    : > "$serial_log"
    rm -f "$monitor_socket"
    cp "$ovmf_dir/OVMF_VARS_4M.fd" "$vars"
    monitor_fd=
    # No USB devices: the keyboard and mouse are the i8042's.
    qemu-system-x86_64 -enable-kvm -cpu host,-pdpe1gb -machine "$1" -m 1G -smp "$2" \
        -display none -no-reboot -serial "file:$serial_log" \
        -monitor "unix:$monitor_socket,server,nowait" \
        -drive if=pflash,format=raw,readonly=on,file="$ovmf_dir/OVMF_CODE_4M.fd" \
        -drive if=pflash,format=raw,file="$vars" \
        -drive format=raw,snapshot=on,file="$image" \
        -drive "if=none,id=disk0,format=raw,readonly=on,file=$disk" \
        -device virtio-blk-pci,disable-legacy=on,drive=disk0,addr=0x10 &
    qemu_pid=$!
    local i
    for ((i = 0; i < 100; i++)); do
        [[ -S $monitor_socket ]] && break
        sleep 0.1
    done
}

stop_qemu() {
    exec {monitor_fd}>&- 2> /dev/null || true
    kill "$qemu_pid" 2> /dev/null || true
    wait "$qemu_pid" 2> /dev/null || true
    qemu_pid=
}

send_keys() {
    local key
    for key in "$@"; do
        monitor_send "sendkey $key"
    done
}

# The screen must show something: a blank or one-colour frame fails.
check_screen() {
    local name=$1
    monitor_send "screendump $work/$name.ppm"
    sleep 0.5
    python3 -I - "$work/$name.ppm" << 'PY'
import sys
with open(sys.argv[1], "rb") as f:
    data = f.read()
parts = data.split(b"\n", 3)
if parts[0] != b"P6":
    sys.exit("screendump is not a PPM")
w, h = map(int, parts[1].split())
pixels = parts[3] if len(parts) > 3 else b""
colours = {pixels[i:i + 3] for i in range(0, min(len(pixels), w * h * 3), 3 * 97)}
if len(colours) < 3:
    sys.exit("screen shows only %d colours" % len(colours))
print("screen ok: %dx%d, %d sampled colours" % (w, h, len(colours)))
PY
}

for machine in q35 pc; do
    echo "== $machine, 1 cpu: keyboard"
    start_qemu "$machine" 1
    wait_for "ps2: keyboard ok"
    wait_for "ps2: mouse id"
    wait_for "shell: ready"
    # Letters, Return, shifted letters, and a key the Swedish layout types
    # as a letter of its own.
    send_keys v e r s i o n ret e c h o spc shift-h shift-e shift-j ret \
        bracket_left apostrophe semicolon ret
    wait_for "m68k: C:version returned 0"
    wait_for "shell: line: echo HEJ"
    wait_for "shell: line: \\xe5\\xe4\\xf6"
    # Backspace, a cursor key through the history, and an F key: F12 opens
    # the system monitor and closes it again.
    send_keys e c h o spc x y backspace z ret
    wait_for "shell: line: echo xz"
    send_keys up ret
    send_keys f12
    wait_for "monitor: open"
    check_screen "$machine-monitor"
    send_keys f12
    wait_for "monitor: closed"
    check_screen "$machine-shell"
    stop_qemu

    echo "== $machine, 2 cpus: Ctrl combination and the mouse"
    start_qemu "$machine" 2
    wait_for "shell: ready"
    send_keys m o u s e t e s t ret
    wait_for "mousetest: ready"
    monitor_send "mouse_move 10 10"
    monitor_send "mouse_button 1"
    monitor_send "mouse_button 0"
    wait_for "mousetest: select up at 130,110"
    wait_for "mouse: down 1 at 330,210"
    wait_for "mouse: up 1 at 330,210"
    send_keys ctrl-c
    wait_for "mousetest: break"
    wait_for "m68k: C:mousetest returned 0"
    check_screen "$machine-mouse"
    stop_qemu
done

# A machine whose input is USB only has no i8042 reply to a USB-free boot
# check here; the missing controller case is a QEMU machine without one.
echo "== no i8042: the boot goes on"
: > "$serial_log"
rm -f "$monitor_socket"
cp "$ovmf_dir/OVMF_VARS_4M.fd" "$vars"
monitor_fd=
qemu-system-x86_64 -enable-kvm -cpu host,-pdpe1gb -machine q35,i8042=off -m 1G \
    -display none -no-reboot -serial "file:$serial_log" \
    -monitor "unix:$monitor_socket,server,nowait" \
    -drive if=pflash,format=raw,readonly=on,file="$ovmf_dir/OVMF_CODE_4M.fd" \
    -drive if=pflash,format=raw,file="$vars" \
    -drive format=raw,snapshot=on,file="$image" \
    -drive "if=none,id=disk0,format=raw,readonly=on,file=$disk" \
    -device virtio-blk-pci,disable-legacy=on,drive=disk0,addr=0x10 \
    -device qemu-xhci -device usb-kbd &
qemu_pid=$!
wait_for "ps2: no controller"
wait_for "usb: keyboard ready"
wait_for "shell: ready"
stop_qemu

echo "PASS"
