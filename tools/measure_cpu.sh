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

# Measures how much host CPU a headless Hombre machine uses. For each core
# count and scenario it boots the image under KVM with the devices make run
# gives it (USB keyboard and mouse, the boot disk on virtio, the HD Audio
# controller with -audiodev none), brings the machine into the scenario,
# lets it settle and then samples the QEMU process: the CPU time of each of
# its threads from /proc/<pid>/task/*/schedstat, the voluntary switches of
# the processor threads from status, and KVM's own counters (exits, MMIO
# exits, time spent polling before a halt) from QMP's query-stats.
#
# usage: tools/measure_cpu.sh [--disk <file>] [--workbench <file>] [--no-sound]
#            [--settle <s>] [--interval <s>] [--samples <n>]
#            <build dir | image> <cores>[,<cores>...] <scenario>...
#
# <build dir> means <dir>/hombre.img. --disk is DF0: for every scenario but
# workbench and saddisk; it must hold C:spintest, as the test disk does, and
# defaults to test-disk.dms next to the image. --workbench is a Workbench disk
# (.dms or .adf) that boots into the Workbench. Disks are copied, never written.
# --no-sound leaves the HD Audio controller out.
#
# Scenarios:
#   shell      the boot shell waits at its prompt
#   shells     a second shell (NewShell) waits at its prompt too
#   workbench  the Workbench disk's Startup-Sequence has opened the Workbench
#   saddisk    a blank floppy in DF0: leaves the boot at the sad disk
#   bootkey    the boot log is shown and the boot waits for a key
#   busy       "run spintest n" spins without Forbid
#   forbid     "run spintest" spins under Forbid
#   system     "run spintest s" spins in a program started by System()
#   contend    three "run spintest n", then "run spintest": the three wait
#              while the fourth spins under Forbid
#
# Figures are per cent of one host thread, averaged over the samples:
#   total    the whole QEMU process (min-max over the samples)
#   cpu0     the thread of the first processor
#   others   the threads of the other processors together
#   rest     every other QEMU thread (main loop, I/O, sound)
#   poll     the part of the processor threads' time KVM spent polling
#            before a halt (halt_poll_ns), all processors together
#   wakes/s  voluntary switches of the processor threads: halts that slept
#   exits/s  VM exits of all processors; mmio/s the MMIO exits among them
#   us/wake  processor thread time per wake

set -euo pipefail

usage="usage: $0 [--disk <file>] [--workbench <file>] [--no-sound] [--settle <s>] [--interval <s>] [--samples <n>] <build dir | image> <cores>[,<cores>...] <scenario>..."
settle=10
interval=10
samples=3
disk_source=
workbench_source=
sound_args=(-audiodev none,id=snd0 -device ich9-intel-hda -device hda-output,audiodev=snd0)
while [[ ${1:-} == --* ]]; do
    if [[ $1 == --no-sound ]]; then
        sound_args=()
        shift
        continue
    fi
    [[ $# -ge 2 ]] || { echo "$usage" >&2; exit 2; }
    case $1 in
        --disk) disk_source=$2 ;;
        --workbench) workbench_source=$2 ;;
        --settle) settle=$2 ;;
        --interval) interval=$2 ;;
        --samples) samples=$2 ;;
        *) echo "$usage" >&2; exit 2 ;;
    esac
    shift 2
done
[[ $# -ge 3 ]] || { echo "$usage" >&2; exit 2; }
[[ $settle =~ ^[0-9]+$ && $interval =~ ^[1-9][0-9]*$ && $samples =~ ^[1-9][0-9]*$ ]] ||
    { echo "$usage" >&2; exit 2; }
target=$1
cores_list=$2
shift 2
[[ $cores_list =~ ^[1-9][0-9]*(,[1-9][0-9]*)*$ ]] || { echo "$usage" >&2; exit 2; }
scenarios=("$@")
for scenario in "${scenarios[@]}"; do
    case $scenario in
        shell | shells | busy | forbid | system | contend | saddisk | bootkey) ;;
        workbench)
            [[ -n $workbench_source ]] || { echo "$0: workbench needs --workbench <disk>" >&2; exit 2; }
            ;;
        *) echo "$0: unknown scenario $scenario" >&2; exit 2 ;;
    esac
done
command -v socat > /dev/null || { echo "$0: needs socat" >&2; exit 2; }

if [[ -d $target ]]; then
    image=$target/hombre.img
else
    image=$target
fi
[[ -f $image ]] || { echo "$0: missing $image (run make image)" >&2; exit 2; }
[[ -n $disk_source ]] || disk_source=$(dirname -- "$image")/test-disk.dms
ovmf_dir=/usr/share/OVMF
tools_dir=$(dirname -- "$0")

work=$(mktemp -d)
qemu_pid=
stop_qemu() {
    if [[ -n $qemu_pid ]]; then
        kill "$qemu_pid" 2> /dev/null || true
        wait "$qemu_pid" 2> /dev/null || true
        qemu_pid=
    fi
}
cleanup() {
    stop_qemu
    rm -f -- "$work"/*
    rmdir -- "$work" 2> /dev/null || true
}
trap cleanup EXIT
trap '' PIPE

needs_test_disk=false
blank_disk=false
for scenario in "${scenarios[@]}"; do
    if [[ $scenario == saddisk ]]; then
        blank_disk=true
    fi
    [[ $scenario == workbench || $scenario == saddisk ]] || needs_test_disk=true
done
if [[ $needs_test_disk == true ]]; then
    [[ -f $disk_source ]] || { echo "$0: missing $disk_source (make $disk_source, or give --disk)" >&2; exit 2; }
    "$tools_dir/make_disk.sh" "$disk_source" "$work/disk.img"
fi
if [[ -n $workbench_source ]]; then
    "$tools_dir/make_disk.sh" "$workbench_source" "$work/workbench.img"
fi
if [[ $blank_disk == true ]]; then
    head -c 901120 /dev/zero > "$work/blank.img"
fi

# The QEMU key names that type one character of a command line.
key_of() {
    case $1 in
        [a-z0-9]) echo "$1" ;;
        ' ') echo spc ;;
        *) echo "$0: cannot type '$1'" >&2; return 1 ;;
    esac
}

# Every HMP command goes over one connection, opened by the first, as in
# boot_check.sh.
monitor_fd=
monitor_send() {
    if [[ -z $monitor_fd ]]; then
        exec {monitor_fd}> >(exec socat - "UNIX-CONNECT:$work/monitor.sock" > /dev/null)
    fi
    echo "$1" >&"$monitor_fd"
    sleep 0.1
}
monitor_close() {
    if [[ -n $monitor_fd ]]; then
        exec {monitor_fd}>&-
        monitor_fd=
    fi
}

type_line() {
    local line=$1 i
    for ((i = 0; i < ${#line}; i++)); do
        monitor_send "sendkey $(key_of "${line:i:1}")"
    done
    monitor_send "sendkey ret"
}

# Waits until <marker> shows up <count> times on the serial console.
wait_for() {
    local marker=$1 count=$2 limit=$3 i
    for ((i = 0; i < limit * 4; i++)); do
        [[ $(grep -acF -- "$marker" "$work/serial.log" 2> /dev/null || true) -ge $count ]] && return 0
        kill -0 "$qemu_pid" 2> /dev/null || return 1
        sleep 0.25
    done
    return 1
}

# One line per QEMU thread: tid, name, nanoseconds on a host processor,
# voluntary and involuntary switches.
snapshot_threads() {
    local task name run rest voluntary involuntary
    # A thread that ends meanwhile is left out.
    for task in /proc/"$qemu_pid"/task/*; do
        name=$(cat -- "$task/comm" 2> /dev/null) || continue
        read -r run rest 2> /dev/null < "$task/schedstat" || continue
        voluntary=$(awk '/^voluntary_ctxt_switches/ { print $2 }' "$task/status" 2> /dev/null) || continue
        involuntary=$(awk '/^nonvoluntary_ctxt_switches/ { print $2 }' "$task/status" 2> /dev/null) || continue
        printf '%s\t%s\t%s\t%s\t%s\n' "${task##*/}" "$name" "$run" "$voluntary" "$involuntary"
    done
}

# KVM's counters summed over the processors: exits, MMIO exits and the
# nanoseconds spent polling before halts.
snapshot_kvm() {
    printf '%s\n' '{"execute":"qmp_capabilities"}' \
        '{"execute":"query-stats","arguments":{"target":"vcpu"}}' |
        socat -t0.5 - "UNIX-CONNECT:$work/qmp.sock" 2> /dev/null |
        grep -oE '"name": "(exits|mmio_exits|halt_poll_success_ns|halt_poll_fail_ns)", "value": [0-9]+' |
        awk -F'[":, ]+' '
            { sum[$3] += $5 }
            END { printf "%d\t%d\t%d\n", sum["exits"], sum["mmio_exits"],
                         sum["halt_poll_success_ns"] + sum["halt_poll_fail_ns"] }'
}

# Prints one sample from two snapshots taken <ns> apart: total, cpu0,
# others, rest, poll (per cent), wakes/s, exits/s, mmio/s.
sample_figures() {
    local before=$1 after=$2 kvm_before=$3 kvm_after=$4 ns=$5
    awk -F'\t' -v ns="$ns" -v kb="$kvm_before" -v ka="$kvm_after" '
        FNR == NR { run[$1] = $3; vol[$1] = $4; next }
        {
            d = $3 - run[$1]
            total += d
            if ($2 ~ /^CPU [0-9]+\/KVM$/) {
                wakes += $4 - vol[$1]
                if ($2 == "CPU 0/KVM") cpu0 += d; else others += d
            } else {
                rest += d
            }
        }
        END {
            split(kb, b, " "); split(ka, a, " ")
            s = ns / 1e9
            printf "%.2f %.2f %.2f %.2f %.2f %.0f %.0f %.0f\n",
                100 * total / ns, 100 * cpu0 / ns, 100 * others / ns, 100 * rest / ns,
                100 * (a[3] - b[3]) / ns, wakes / s, (a[1] - b[1]) / s, (a[2] - b[2]) / s
        }' "$before" "$after"
}

# Boots, brings the machine into <scenario> and prints its table row.
measure() {
    local cores=$1 scenario=$2 boot_disk=$work/disk.img ready="shell: ready" limit=120
    local marker= count=1 line= first=0
    case $scenario in
        shell) marker="shell: ready" ;;
        shells) line="newshell"; marker="shell: new shell 2" ;;
        workbench) boot_disk=$work/workbench.img; marker="intuition: window Workbench opened" ;;
        saddisk) boot_disk=$work/blank.img; marker="halting" ;;
        bootkey) ready="usb: keyboard ready"; marker="hw: framebuffer"; limit=60 ;;
        busy) line="run spintest n"; marker="spintest: spinning" ;;
        forbid) line="run spintest"; marker="spintest: spinning" ;;
        system) line="run spintest s"; marker="spintest: spinning"; count=2 ;;
        contend) first=3; line="run spintest"; marker="spintest: spinning"; count=4 ;;
    esac

    : > "$work/serial.log"
    cp "$ovmf_dir/OVMF_VARS_4M.fd" "$work/vars.fd"
    # -pdpe1gb: with 1 GiB pages exposed, KVM fails with an internal error
    # while the firmware is still in 32-bit mode. debug-threads names the
    # processor threads "CPU <n>/KVM".
    qemu-system-x86_64 -enable-kvm -cpu host,-pdpe1gb -machine q35 -m 1G \
        -name hombre,debug-threads=on -smp "$cores" \
        -display none -no-reboot -serial "file:$work/serial.log" \
        -monitor "unix:$work/monitor.sock,server,nowait" \
        -qmp "unix:$work/qmp.sock,server,nowait" \
        -drive if=pflash,format=raw,readonly=on,file="$ovmf_dir/OVMF_CODE_4M.fd" \
        -drive if=pflash,format=raw,file="$work/vars.fd" \
        -drive format=raw,snapshot=on,file="$image" \
        -drive "if=none,id=disk0,format=raw,readonly=on,file=$boot_disk" \
        -device virtio-blk-pci,disable-legacy=on,drive=disk0,addr=0x10 \
        -device qemu-xhci -device usb-kbd -device usb-mouse \
        "${sound_args[@]}" > /dev/null 2>&1 &
    qemu_pid=$!

    [[ $scenario == workbench || $scenario == saddisk ]] && ready=$marker
    if ! wait_for "$ready" 1 "$limit"; then
        printf '%-5s %-9s  (did not reach "%s")\n' "$cores" "$scenario" "$ready"
        monitor_close
        stop_qemu
        return
    fi
    if [[ $scenario == bootkey ]]; then
        monitor_send "sendkey shift"
        if ! wait_for "$marker" 1 60; then
            printf '%-5s %-9s  (did not reach "%s")\n' "$cores" "$scenario" "$marker"
            monitor_close
            stop_qemu
            return
        fi
    fi
    if [[ -n $line ]]; then
        sleep 1
        local spinner
        for ((spinner = 1; spinner <= first; spinner++)); do
            type_line "run spintest n"
            wait_for "$marker" "$spinner" 60 || break
        done
        type_line "$line"
        if ! wait_for "$marker" "$count" 60; then
            printf '%-5s %-9s  (did not reach "%s")\n' "$cores" "$scenario" "$marker"
            monitor_close
            stop_qemu
            return
        fi
    fi
    sleep "$settle"

    local i start end kvm_start kvm_end
    snapshot_threads > "$work/threads.0"
    kvm_start=$(snapshot_kvm)
    start=$(date +%s%N)
    : > "$work/samples"
    for ((i = 1; i <= samples; i++)); do
        sleep "$interval"
        snapshot_threads > "$work/threads.$i"
        kvm_end=$(snapshot_kvm)
        end=$(date +%s%N)
        sample_figures "$work/threads.$((i - 1))" "$work/threads.$i" \
            "${kvm_start//$'\t'/ }" "${kvm_end//$'\t'/ }" $((end - start)) >> "$work/samples"
        kvm_start=$kvm_end
        start=$end
    done
    monitor_close
    stop_qemu

    awk -v cores="$cores" -v scenario="$scenario" '
        {
            for (f = 1; f <= 8; f++) sum[f] += $f
            if (NR == 1 || $1 < low) low = $1
            if (NR == 1 || $1 > high) high = $1
        }
        END {
            for (f = 1; f <= 8; f++) mean[f] = sum[f] / NR
            # A processor that never halts has no time per wake to speak of.
            per_wake = mean[6] >= 50 ? sprintf("%.1f", 1e4 * (mean[2] + mean[3]) / mean[6]) : "-"
            printf "%-5s %-9s %7.1f %13s %6.1f %6.1f %5.1f %5.1f %8.0f %8.0f %7.0f %7s\n",
                cores, scenario, mean[1], sprintf("%.1f-%.1f", low, high), mean[2], mean[3],
                mean[4], mean[5], mean[6], mean[7], mean[8], per_wake
        }' "$work/samples"
}

echo "image $image; host: $(nproc) threads, load $(cut -d' ' -f1-3 /proc/loadavg)," \
     "halt_poll_ns $(cat /sys/module/kvm/parameters/halt_poll_ns 2> /dev/null || echo '?')"
echo "settle $settle s, $samples samples of $interval s; per cent of one host thread"
printf '%-5s %-9s %7s %13s %6s %6s %5s %5s %8s %8s %7s %7s\n' \
    cores scenario total min-max cpu0 others rest poll wakes/s exits/s mmio/s us/wake
IFS=',' read -ra cores_counts <<< "$cores_list"
for cores in "${cores_counts[@]}"; do
    for scenario in "${scenarios[@]}"; do
        measure "$cores" "$scenario"
    done
done
