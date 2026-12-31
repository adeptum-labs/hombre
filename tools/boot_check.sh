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

# Boots build/hombre.img headless under KVM and succeeds only when every
# marker given on the command line shows up on the serial console. With
# --fault-test <n> it boots build/hombre-fault<n>.img instead, and with
# --image <name> build/<name>, under OVMF or with --bios under SeaBIOS.
#
# --bios boots build/hombre-bios.img, or with --no-kernel
# build/hombre-bios-nokernel.img, under QEMU's own legacy BIOS (SeaBIOS)
# instead of OVMF. --machine q35|pc picks the machine, q35 by default.
# HOMBRE_BUILD in the environment names the build directory, build/ by
# default.
#
# --smp <n>[,<option>...] gives the machine n processors, as -smp does to
# QEMU; for example --smp 4,maxcpus=8 lists eight processors but enables four.
#
# --memory <size> gives the machine <size> of memory, as -m does to QEMU;
# 1G when not given. --cpu <model> gives its processor model, as -cpu does;
# host,-pdpe1gb when not given.
#
# --no-pit and --no-hpet leave out the machine's 8254 PIT and HPET, as a PC
# whose firmware gates the PIT has none. --no-pit needs OVMF: SeaBIOS needs
# the PIT.
#
# --net gives the machine a virtio network card on QEMU's user-mode network,
# in PCI slot 0x9, in place of the card it otherwise has:
# -nic none -netdev user,id=net0 -device
# virtio-net-pci,disable-legacy=on,netdev=net0,addr=0x9,mac=52:54:00:12:34:56.
#
# --hostfwd <spec>, which may be given more than once, appends
# ,hostfwd=<spec> to that network, so a client on the host reaches a port of
# the machine. It implies --net.
#
# --net-echo is --net with an echo peer at 10.0.2.100 port 7, which takes one
# connection a boot.
#
# build/disk.img (made by make disk-image) is attached as a read-only
# virtio-blk drive. --disk <file> attaches a copy of that file padded to
# whole sectors instead, and --no-disk attaches no drive.
# --disk1, --disk2 and --disk3 <file> attach copies of more disks as DF1:,
# DF2: and DF3:. --disk1-rw <file> attaches the file itself, writable, as
# DF1:, so what the boot writes stays in it. --hdf <file> attaches that hard disk image itself, writable, as
# the first hard disk, so what the boot writes stays in the file.
# --hdf-bus ahci|ide|nvme|nvme4k attaches it to the SATA controller; to a
# PIIX3 IDE controller, as the slave of its secondary channel behind an
# empty CD-ROM drive (the pc machine's own controller, or one added to the
# q35 machine in PCI slot 0xb); to an NVMe controller; or to one with
# 4096-byte sectors, instead of virtio-blk.
# --hdf-bootindex <n> gives it bootindex n, which makes OVMF connect it
# even when it boots from another disk, as the loader's installer needs.
#
# --swappable gives the four floppy drives devices of their own that keep
# their place when the disk in them changes: a drive with no disk gets an
# empty one, and every disk is held in 1 MiB so they trade places. A --mouse
# command "swap <n> <file>" then puts the disk in the file, an image as
# --disk takes, in DF<n>: at that point in the command list; "swap <n>" with
# no file takes the disk out. It needs socat.
#
# --no-ps2 leaves out the machine's PS/2 controller, which otherwise gives
# every boot a keyboard: a boot without --usb-kbd then has none.
#
# --usb-kbd attaches an xHCI controller with a USB keyboard (id kbd0).
# --usb-device <spec>, which may be given more than once, attaches another
# USB device to that controller with -device <spec>; it creates the
# controller when nothing else does. --keys "<names>"
# implies --usb-kbd, unless an EHCI stick is attached (see --usb-storage-ehci),
# and, once "shell: ready" shows on the serial console, types the
# space-separated QEMU key names (for example "v e r s i o n ret") through
# the QEMU monitor, which needs socat. Key names are key positions: on the
# Swedish layout the keys to the right of p, l and the apostrophe key are
# bracket_left (å), semicolon (ö) and apostrophe (ä).
#
# --no-startup implies --usb-kbd, as --keys does, and types Ctrl+D from QEMU's start until
# the Startup-Sequence ends, which stops the disk's S:Startup-Sequence and
# leaves the boot shell open.
#
# --absent <marker>, which may be given more than once, fails the check
# when that marker shows up on the serial console before the others are
# all there.
#
# --usb-storage <file> implies --usb-kbd and also attaches a copy of the file,
# $build_dir/boot-check-stick.img, as a USB stick (-device usb-storage) on
# the same xHCI controller, writable, so a check can look at what the boot
# wrote to it afterwards. The file itself is never changed.
# --usb-storage-4k <file> does the same with a stick of 4096-byte blocks.
# --usb-storage-ehci <file> attaches a copy of the file,
# $build_dir/boot-check-stick-ehci.img, as a USB stick on a USB 2.0 (EHCI)
# controller of its own, writable like the other. It does not imply
# --usb-kbd: unless another option asks for the xHCI keyboard, --keys and
# --no-startup type on the PS/2 keyboard.
#
# --boot-usb implies --usb-kbd and boots the boot image, whichever --bios,
# --no-kernel or --image picks, from a USB stick instead of the snapshot
# drive: a copy of it, $build_dir/boot-check-boot-stick.img, is attached
# writable on the xHCI controller, as usb-storage with bootindex 0, and stays
# after the run. --boot-usb-file <file> copies <file> instead of the boot
# image.
#
# --boot-hdf <file> boots from that file itself, attached writable as the
# first SATA disk, or on the pc machine the primary IDE master, with
# bootindex 0, instead of the snapshot drive, so what the boot writes stays
# in it: a hard disk Hombre was installed on. It cannot be given with
# --boot-usb.
#
# --boot-usb-ehci boots the boot image the same way from a stick on an
# Intel ICH9 USB 2.0 controller with its three UHCI companions, as a PC of
# that age has them, and implies no USB keyboard: the firmware drives the
# stick through that controller before the kernel takes it over.
#
# --after <marker> counts the markers only where they show up after the
# first line that holds <marker>: --after "warm: restart" checks what the
# kernel logs once more after a restart. Given again, each one is looked
# for after the line the one before matched, so two --after "warm: restart"
# check what follows the second restart.
#
# --usb-ehci attaches a USB 2.0 (EHCI) controller, ehci.0, with nothing on
# it, for a --hmp-after command to plug a stick into. The xHCI controller
# of --usb-kbd is xhci.0; the sticks of --usb-storage and
# --usb-storage-ehci are the devices stick and stickehci.
#
# --hmp-after <marker> "<commands>", which may be given more than once,
# sends the ';'-separated HMP commands to the QEMU monitor 0.25 s apart once
# <marker> shows on the serial console, after any --keys were sent. Commands
# joined by '&' go in one write, with no pause for the guest between them. Each
# one waits for its turn, and for its marker on a line after the one the
# marker of the one before matched, so
#   --hmp-after "shell: ready" "drive_add 0 if=none,id=hp0,file=stick.img,format=raw;device_add usb-storage,id=hp0dev,drive=hp0,bus=xhci.0"
#   --hmp-after "usb: storage 0 ready" "device_del hp0dev"
# plugs a stick in once the shell runs and pulls it out once it is up.
#
# --run-after <marker> "<command>", which may be given more than once, starts
# the command with bash -c in the background once <marker> shows on the
# serial console, with its output in build/run-after-<n>.log. Each step
# keeps its marker as --hmp-after does. The check fails when a command exits
# non-zero or still runs 30 s after the last marker; it is then killed by
# its PID only, and its log is echoed. The path of the serial log is in
# BOOT_CHECK_LOG for the commands.
#
# --qmp: a QMP socket the --run-after commands reach as $BOOT_CHECK_QMP, for
# tools/qmp_screendump.py. The HMP socket allows one client and boot_check
# holds it, so a second client needs its own socket.
#
# --host-waits <file> notes in <file>, for as long as the machine runs, how
# long the host kept each of its processors waiting for one to run on, for
# tools/host_waits.py waited: what tells a processor that the host held up
# from one that the kernel did.
#
# --reboot lets a machine reset start the machine again, where QEMU otherwise
# stops at it (-no-reboot), so a check can follow the boot after a reset.
# --timeout <seconds> gives a run that boots several times longer than the
# 60 s it gets otherwise, counted from the loader's first line.
#
# --mouse-after <marker> and --mouse "<commands>" must be given together.
# --sound <wav> attaches an Intel HD Audio controller with an output codec
# whose sound QEMU writes to the WAV file <wav>.
# --vram asks the kernel for a window onto the Bochs adapter's video memory
# through fw_cfg and gives the adapter 64 MiB of it.
# --res <W>x<H> makes the adapter name that size as the monitor's preferred
# one, which the firmware takes as the framebuffer size (the default is 1280x800).
# --mouse implies the USB devices of --usb-kbd and also attaches a USB mouse
# (-device usb-mouse,id=mouse0); once <marker> shows on the serial console and any
# --keys have been sent, the ';'-separated HMP commands (for example
# "mouse_move 10 10;mouse_button 1") are sent to the QEMU monitor 0.25 s
# apart.
set -euo pipefail

usage="usage: $0 [--bios] [--machine q35|pc] [--memory <size>] [--cpu <model>] [--no-pit] [--no-hpet] [--no-ps2] [--no-kernel] [--no-gop] [--net | --net-echo] [--hostfwd <spec>]... [--boot-usb | --boot-usb-file <file> | --boot-usb-ehci | --boot-hdf <file>] [--fault-test <n>] [--image <name>] [--smp <n>[,<option>...]] [--disk <file> | --no-disk] [--disk1 <file> | --disk1-rw <file>] [--disk2 <file>] [--disk3 <file>] [--swappable] [--qmp] [--hdf <file> [--hdf-bus ahci|ide|nvme|nvme4k] [--hdf-bootindex <n>]] [--usb-kbd] [--usb-device <spec>]... [--usb-storage <file> | --usb-storage-4k <file>] [--usb-storage-ehci <file>] [--usb-ehci] [--no-startup] [--keys <names>] [--mouse-after <marker> --mouse <commands>] [--hmp-after <marker> <commands>]... [--run-after <marker> <command>]... [--sound <wav>] [--vram] [--res <W>x<H>] [--host-waits <file>] [--reboot] [--timeout <seconds>] [--absent <marker>]... [--after <marker>]... <marker>..."
timeout_seconds=60
ovmf_dir=/usr/share/OVMF
tools_dir="$(dirname "$0")"
build_dir=${HOMBRE_BUILD:-"$tools_dir/../build"}

image_name=hombre.img
image_override=
bios=false
no_kernel=false
machine=q35
memory=1G
machine_options=
cpu_model=host,-pdpe1gb
no_pit=false
smp_args=()
vga_args=()
usb_args=()
usb_devices=()
sound_args=()
usb_kbd=false
usb_mouse=false
keys=
mouse_after=
mouse=
disk_mode=default
disk_source=
disk1_source=
disk1_rw=
disk2_source=
disk3_source=
swappable=false
qmp=false
hdf=
hdf_bus=virtio
hdf_device_options=
usb_storage=
usb_storage_block=
usb_storage_ehci=
usb_ehci=false
boot_usb=false
boot_usb_file=
boot_hdf=
boot_usb_ehci=false
net=false
net_echo=false
hostfwds=()
hmp_markers=()
hmp_commands=()
run_markers=()
run_commands=()
run_pids=()
run_logs=()
run_done=()
# --keys and --no-startup want a keyboard: the xHCI one unless an EHCI stick
# is attached and nothing else asks for USB devices.
keys_want_usb=false
no_startup=false
vram=false
res=
no_gop=false
reboot_args=(-no-reboot)
host_waits=
absent=()
after=()
while [[ ${1:-} == --* ]]; do
    case $1 in
        --disk)
            [[ $# -ge 2 && $2 != --* ]] || { echo "$usage" >&2; exit 2; }
            disk_mode=file
            disk_source=$2
            shift
            ;;
        --no-disk) disk_mode=none ;;
        --disk1)
            [[ $# -ge 2 && $2 != --* ]] || { echo "$usage" >&2; exit 2; }
            disk1_source=$2
            shift
            ;;
        --disk1-rw)
            [[ $# -ge 2 && $2 != --* ]] || { echo "$usage" >&2; exit 2; }
            disk1_rw=$2
            shift
            ;;
        --disk2)
            [[ $# -ge 2 && $2 != --* ]] || { echo "$usage" >&2; exit 2; }
            disk2_source=$2
            shift
            ;;
        --disk3)
            [[ $# -ge 2 && $2 != --* ]] || { echo "$usage" >&2; exit 2; }
            disk3_source=$2
            shift
            ;;
        --swappable) swappable=true ;;
        --qmp) qmp=true ;;
        --hdf)
            [[ $# -ge 2 && $2 != --* ]] || { echo "$usage" >&2; exit 2; }
            hdf=$2
            shift
            ;;
        --hdf-bus)
            [[ $# -ge 2 && $2 != --* ]] || { echo "$usage" >&2; exit 2; }
            hdf_bus=$2
            shift
            ;;
        --hdf-bootindex)
            [[ ${2:-} =~ ^[0-9]+$ ]] || { echo "$usage" >&2; exit 2; }
            hdf_device_options=,bootindex=$2
            shift
            ;;
        --no-ps2) machine_options+=,i8042=off ;;
        --no-pit)
            no_pit=true
            machine_options+=,pit=off
            ;;
        --no-hpet) machine_options+=,hpet=off ;;
        --cpu)
            [[ $# -ge 2 && $2 != --* && -n $2 ]] || { echo "$usage" >&2; exit 2; }
            cpu_model=$2
            shift
            ;;
        --usb-kbd) usb_kbd=true ;;
        --usb-device)
            [[ $# -ge 2 && $2 != --* && -n $2 ]] || { echo "$usage" >&2; exit 2; }
            usb_devices+=("$2")
            shift
            ;;
        --usb-storage|--usb-storage-4k)
            [[ $# -ge 2 && $2 != --* ]] || { echo "$usage" >&2; exit 2; }
            usb_kbd=true
            usb_storage=$2
            [[ $1 == --usb-storage-4k ]] && usb_storage_block=4096
            shift
            ;;
        --usb-storage-ehci)
            [[ $# -ge 2 && $2 != --* ]] || { echo "$usage" >&2; exit 2; }
            usb_storage_ehci=$2
            shift
            ;;
        --usb-ehci) usb_ehci=true ;;
        --net) net=true ;;
        --net-echo) net=true; net_echo=true ;;
        --hostfwd)
            [[ $# -ge 2 && $2 != --* && -n $2 ]] || { echo "$usage" >&2; exit 2; }
            net=true
            hostfwds+=("$2")
            shift
            ;;
        --boot-usb)
            usb_kbd=true
            boot_usb=true
            ;;
        --boot-usb-ehci)
            boot_usb=true
            boot_usb_ehci=true
            ;;
        --boot-usb-file)
            [[ $# -ge 2 && $2 != --* ]] || { echo "$usage" >&2; exit 2; }
            usb_kbd=true
            boot_usb=true
            boot_usb_file=$2
            shift
            ;;
        --boot-hdf)
            [[ $# -ge 2 && $2 != --* ]] || { echo "$usage" >&2; exit 2; }
            boot_hdf=$2
            shift
            ;;
        --hmp-after)
            [[ $# -ge 3 && $2 != --* && -n $2 && -n $3 ]] || { echo "$usage" >&2; exit 2; }
            hmp_markers+=("$2")
            hmp_commands+=("$3")
            shift 2
            ;;
        --run-after)
            [[ $# -ge 3 && $2 != --* && -n $2 && -n $3 ]] || { echo "$usage" >&2; exit 2; }
            run_markers+=("$2")
            run_commands+=("$3")
            shift 2
            ;;
        --no-startup)
            keys_want_usb=true
            no_startup=true
            ;;
        --keys)
            [[ $# -ge 2 && $2 != --* ]] || { echo "$usage" >&2; exit 2; }
            keys_want_usb=true
            keys=$2
            shift
            ;;
        --mouse-after)
            [[ $# -ge 2 && $2 != --* && -n $2 ]] || { echo "$usage" >&2; exit 2; }
            mouse_after=$2
            shift
            ;;
        --mouse)
            [[ $# -ge 2 && $2 != --* && -n $2 ]] || { echo "$usage" >&2; exit 2; }
            usb_kbd=true
            usb_mouse=true
            mouse=$2
            shift
            ;;
        --absent)
            [[ $# -ge 2 && $2 != --* && -n $2 ]] || { echo "$usage" >&2; exit 2; }
            absent+=("$2")
            shift
            ;;
        --after)
            [[ $# -ge 2 && $2 != --* && -n $2 ]] || { echo "$usage" >&2; exit 2; }
            after+=("$2")
            shift
            ;;
        --sound)
            [[ $# -ge 2 && $2 != --* && -n $2 ]] || { echo "$usage" >&2; exit 2; }
            sound_args=(-audiodev "wav,id=snd0,path=$2" -device ich9-intel-hda
                        -device hda-output,audiodev=snd0)
            shift
            ;;
        --vram) vram=true ;;
        --res)
            [[ $# -ge 2 && $2 =~ ^[1-9][0-9]*x[1-9][0-9]*$ ]] || { echo "$usage" >&2; exit 2; }
            res=$2
            shift
            ;;
        --host-waits)
            [[ $# -ge 2 && $2 != --* && -n $2 ]] || { echo "$usage" >&2; exit 2; }
            host_waits=$2
            shift
            ;;
        --reboot) reboot_args=() ;;
        --timeout)
            [[ $# -ge 2 && $2 =~ ^[1-9][0-9]*$ ]] || { echo "$usage" >&2; exit 2; }
            timeout_seconds=$2
            shift
            ;;
        --smp)
            [[ ${2:-} =~ ^[0-9]+(,[a-z]+=[0-9]+)*$ ]] || { echo "$usage" >&2; exit 2; }
            smp_args=(-smp "$2")
            shift
            ;;
        --no-kernel) no_kernel=true ;;
        --bios) bios=true ;;
        --machine)
            [[ ${2:-} == q35 || ${2:-} == pc ]] || { echo "$usage" >&2; exit 2; }
            machine=$2
            shift
            ;;
        --memory)
            [[ ${2:-} =~ ^[1-9][0-9]*[MG]$ ]] || { echo "$usage" >&2; exit 2; }
            memory=$2
            shift
            ;;
        # Without a display adapter the q35 machine has no GOP, or no VBE
        # under the BIOS, so the loader hands over a BootInfo without a
        # framebuffer.
        --no-gop) vga_args=(-vga none); no_gop=true ;;
        --fault-test)
            [[ ${2:-} =~ ^[0-9]+$ ]] || { echo "$usage" >&2; exit 2; }
            image_name=hombre-fault$2.img
            shift
            ;;
        --image)
            [[ ${2:-} =~ ^[A-Za-z0-9._-]+$ ]] || { echo "$usage" >&2; exit 2; }
            image_override=$2
            shift
            ;;
        *) echo "$usage" >&2; exit 2 ;;
    esac
    shift
done
[[ $# -gt 0 ]] || { echo "$usage" >&2; exit 2; }
[[ (-z $mouse_after && -z $mouse) || (-n $mouse_after && -n $mouse) ]] || { echo "$usage" >&2; exit 2; }
if [[ $no_pit == true && $bios == true ]]; then
    echo "$0: --no-pit needs OVMF" >&2
    exit 2
fi
if [[ $bios == true ]]; then
    [[ $image_name == hombre.img ]] || { echo "$0: --bios has no fault-test images" >&2; exit 2; }
    image_name=hombre-bios.img
    if [[ $no_kernel == true ]]; then
        image_name=hombre-bios-nokernel.img
    fi
elif [[ $no_kernel == true && $image_name == hombre.img ]]; then
    image_name=hombre-nokernel.img
fi
if [[ -n $image_override ]]; then
    image_name=$image_override
fi

if [[ $keys_want_usb == true && -z $usb_storage_ehci && $boot_usb_ehci == false ]]; then
    usb_kbd=true
fi
keyboard_marker="ps2: keyboard ok"
if [[ $usb_kbd == true ]]; then
    keyboard_marker="usb: keyboard ready"
fi
if [[ $usb_kbd == true || $usb_mouse == true || ${#usb_devices[@]} -gt 0 ]]; then
    usb_args=(-device qemu-xhci,id=xhci)
    if [[ $usb_kbd == true ]]; then
        usb_args+=(-device usb-kbd,id=kbd0)
    fi
    if [[ $usb_mouse == true ]]; then
        usb_args+=(-device usb-mouse,id=mouse0)
    fi
    for spec in "${usb_devices[@]}"; do
        usb_args+=(-device "$spec")
    done
fi
if [[ -n $usb_storage ]]; then
    [[ -f $usb_storage ]] || { echo "missing USB stick image $usb_storage" >&2; exit 1; }
    stick=$build_dir/boot-check-stick.img
    cp -- "$usb_storage" "$stick"
    usb_args+=(-drive "if=none,id=stick,format=raw,file=${stick//,/,,}")
    # usb-storage leaves its disk at 512-byte blocks whatever it is told, so
    # the 4096-byte stick is a Bulk-Only device with a SCSI disk of its own.
    if [[ -n $usb_storage_block ]]; then
        usb_args+=(-device usb-bot,id=stickbot
                   -device "scsi-hd,bus=stickbot.0,drive=stick,logical_block_size=$usb_storage_block,physical_block_size=$usb_storage_block")
    else
        usb_args+=(-device usb-storage,id=stick,drive=stick)
    fi
fi
if [[ -n $usb_storage_ehci ]]; then
    [[ -f $usb_storage_ehci ]] || { echo "missing USB stick image $usb_storage_ehci" >&2; exit 1; }
    stick_ehci=$build_dir/boot-check-stick-ehci.img
    cp -- "$usb_storage_ehci" "$stick_ehci"
    usb_args+=(-device usb-ehci,id=ehci
               -drive "if=none,id=stickehci,format=raw,file=${stick_ehci//,/,,}"
               -device usb-storage,id=stickehci,bus=ehci.0,drive=stickehci)
elif [[ $usb_ehci == true ]]; then
    usb_args+=(-device usb-ehci,id=ehci)
fi
# -global VGA.vgamem_mb would leave the machine without its default adapter,
# so an adapter with properties is named, in the slot of the default one, which
# the network card would otherwise take.
vga_props=()
if [[ $vram == true ]]; then
    vga_args+=(-fw_cfg name=opt/hombre/vram,string=force)
    vga_props+=(vgamem_mb=64)
fi
[[ -z $res ]] || vga_props+=("xres=${res%x*}" "yres=${res#*x}")
if (( ${#vga_props[@]} > 0 )); then
    [[ $no_gop == false ]] || { echo "--no-gop cannot be combined with --vram or --res" >&2; exit 2; }
    vga_props_joined=$(IFS=,; echo "${vga_props[*]}")
    vga_args+=(-vga none -nic none -device "VGA,addr=0x1,$vga_props_joined")
fi

# The network card sits in PCI slot 0x9; -nic none keeps the machine from
# adding one of its own beside it.
net_args=()
if [[ $net == true ]]; then
    netdev=user,id=net0
    if [[ $net_echo == true ]]; then
        netdev+=,guestfwd=tcp:10.0.2.100:7-cmd:cat
    fi
    if ((${#hostfwds[@]})); then
        for spec in "${hostfwds[@]}"; do
            netdev+=,hostfwd=$spec
        done
    fi
    net_args=(-nic none -netdev "$netdev"
              -device virtio-net-pci,disable-legacy=on,netdev=net0,addr=0x9,mac=52:54:00:12:34:56)
fi

image=$build_dir/$image_name
[[ -z $boot_hdf || $boot_usb == false ]] || { echo "$usage" >&2; exit 2; }
if [[ -n $boot_hdf ]]; then
    [[ -f $boot_hdf ]] || { echo "missing boot hard disk $boot_hdf" >&2; exit 1; }
elif [[ -n $boot_usb_file ]]; then
    [[ -f $boot_usb_file ]] || { echo "missing boot image $boot_usb_file" >&2; exit 1; }
else
    [[ -f $image ]] || { echo "missing $image (run make image, image-nokernel, image-bios or image-fault<n>)" >&2; exit 1; }
fi
# --boot-usb boots from a USB stick instead of the snapshot drive; the copy
# is writable, so what the boot writes stays in it.
boot_args=(-drive "format=raw,snapshot=on,file=$image")
# An IDE controller added to the q35 machine comes before its SATA one, so
# the image says it boots.
if [[ $hdf_bus == ide && $machine == q35 ]]; then
    boot_args=(-drive "if=none,id=bootimage,format=raw,snapshot=on,file=$image"
               -device ide-hd,drive=bootimage,bus=ide.0,bootindex=0)
fi
if [[ $boot_usb == true ]]; then
    boot_stick=$build_dir/boot-check-boot-stick.img
    cp -- "${boot_usb_file:-$image}" "$boot_stick"
    boot_args=(-drive "if=none,id=bootstick,format=raw,file=${boot_stick//,/,,}")
    if [[ $boot_usb_ehci == true ]]; then
        usb_args+=(-device ich9-usb-ehci1,id=bootehci,addr=1d.7,multifunction=on
                   -device ich9-usb-uhci1,masterbus=bootehci.0,firstport=0,addr=1d.0,multifunction=on
                   -device ich9-usb-uhci2,masterbus=bootehci.0,firstport=2,addr=1d.1
                   -device ich9-usb-uhci3,masterbus=bootehci.0,firstport=4,addr=1d.2
                   -device usb-storage,id=bootstick,bus=bootehci.0,drive=bootstick,bootindex=0)
    else
        usb_args+=(-device usb-storage,id=bootstick,bus=xhci.0,drive=bootstick,bootindex=0)
    fi
fi
if [[ -n $boot_hdf ]]; then
    boot_args=(-drive "if=none,id=boothd,format=raw,file=${boot_hdf//,/,,}"
               -device ide-hd,drive=boothd,bus=ide.0,bootindex=0)
fi

disk_args=()
case $disk_mode in
    default)
        disk=$build_dir/disk.img
        [[ -f $disk ]] || { echo "missing $disk (run make disk-image)" >&2; exit 1; }
        ;;
    file)
        disk=$build_dir/boot-check-disk.img
        "$tools_dir/make_disk.sh" "$disk_source" "$disk"
        ;;
    none) disk= ;;
esac
# Drive n sits in PCI slot 0x10 + n: DF0: the boot disk, DF1: the second.
if [[ -n $disk ]]; then
    disk_args=(-drive "if=none,id=disk0,format=raw,readonly=on,file=$disk"
               -device virtio-blk-pci,disable-legacy=on,drive=disk0,addr=0x10)
fi
if [[ -n $disk1_source ]]; then
    disk1=$build_dir/boot-check-disk1.img
    "$tools_dir/make_disk.sh" "$disk1_source" "$disk1"
    disk_args+=(-drive "if=none,id=disk1,format=raw,readonly=on,file=$disk1"
                -device virtio-blk-pci,disable-legacy=on,drive=disk1,addr=0x11)
fi
if [[ -n $disk1_rw ]]; then
    [[ -z $disk1_source && $swappable == false ]] || { echo "$usage" >&2; exit 2; }
    disk_args+=(-drive "if=none,id=disk1,format=raw,file=${disk1_rw//,/,,}"
                -device virtio-blk-pci,disable-legacy=on,drive=disk1,addr=0x11)
fi
if [[ -n $disk2_source ]]; then
    disk2=$build_dir/boot-check-disk2.img
    "$tools_dir/make_disk.sh" "$disk2_source" "$disk2"
    disk_args+=(-drive "if=none,id=disk2,format=raw,readonly=on,file=$disk2"
                -device virtio-blk-pci,disable-legacy=on,drive=disk2,addr=0x12)
fi
if [[ -n $disk3_source ]]; then
    disk3=$build_dir/boot-check-disk3.img
    "$tools_dir/make_disk.sh" "$disk3_source" "$disk3"
    disk_args+=(-drive "if=none,id=disk3,format=raw,readonly=on,file=$disk3"
                -device virtio-blk-pci,disable-legacy=on,drive=disk3,addr=0x13)
fi
# Swappable floppy drives: every drive has a device, in a block graph of
# its own that the monitor can reopen on another file.
qmp_socket=
if [[ $swappable == true ]]; then
    command -v socat > /dev/null || { echo "$0: --swappable needs socat" >&2; exit 1; }
    floppy_sources=("${disk:-}" "${disk1:-}" "${disk2:-}" "${disk3:-}")
    disk_args=()
    for n in 0 1 2 3; do
        img=$build_dir/boot-check-swap$n.img
        if [[ -n ${floppy_sources[n]} ]]; then
            cp -- "${floppy_sources[n]}" "$img"
        else
            : > "$img"
        fi
        [[ $(stat -c %s -- "$img") -le 1048576 ]] || { echo "$0: disk of DF$n: is over 1 MiB" >&2; exit 1; }
        truncate -s 1M "$img"
        disk_args+=(-blockdev "driver=file,node-name=file$n,filename=$img,read-only=on"
                    -blockdev "driver=raw,node-name=disk$n,file=file$n,read-only=on"
                    -device "virtio-blk-pci,disable-legacy=on,drive=disk$n,addr=0x1$n")
    done
fi
if [[ $swappable == true || $qmp == true ]]; then
    qmp_socket=$build_dir/qmp.$$.sock
fi
# A virtio hard disk sits in PCI slot 0x18; the others go on the q35
# machine's SATA controller, an IDE controller or an NVMe controller of
# their own.
if [[ -n $hdf ]]; then
    [[ -f $hdf ]] || { echo "missing hard disk image $hdf" >&2; exit 1; }
    disk_args+=(-drive "if=none,id=hd0,format=raw,file=${hdf//,/,,}")
    case $hdf_bus in
        virtio) disk_args+=(-device "virtio-blk-pci,disable-legacy=on,drive=hd0,addr=0x18$hdf_device_options") ;;
        ahci) disk_args+=(-device "ide-hd,drive=hd0,bus=ide.1$hdf_device_options") ;;
        ide)
            ide_bus=ide.1
            if [[ $machine == q35 ]]; then
                disk_args+=(-device piix3-ide,id=pide,addr=0xb)
                ide_bus=pide.1
            fi
            disk_args+=(-device "ide-cd,id=idecd,bus=$ide_bus,unit=0"
                        -device "ide-hd,drive=hd0,bus=$ide_bus,unit=1$hdf_device_options") ;;
        nvme) disk_args+=(-device "nvme,serial=hombre0,drive=hd0$hdf_device_options") ;;
        nvme4k) disk_args+=(-device nvme,id=nvme0,serial=hombre0
                            -device "nvme-ns,drive=hd0,bus=nvme0,logical_block_size=4096,physical_block_size=4096$hdf_device_options") ;;
        *) echo "$usage" >&2; exit 2 ;;
    esac
fi

serial_log=$build_dir/serial.log
monitor_socket=
monitor_args=()
if [[ -n $keys || -n $mouse || $no_startup == true || ${#hmp_markers[@]} -gt 0 ]]; then
    command -v socat > /dev/null || { echo "$0: --keys, --mouse, --hmp-after and --no-startup need socat" >&2; exit 1; }
    monitor_socket=$build_dir/monitor.$$.sock
    monitor_args=(-monitor "unix:$monitor_socket,server,nowait")
fi
if [[ -n $qmp_socket ]]; then
    monitor_args+=(-qmp "unix:$qmp_socket,server,nowait")
fi
: > "$serial_log"
export BOOT_CHECK_LOG="$serial_log"
if [[ -n $qmp_socket ]]; then
    export BOOT_CHECK_QMP="$qmp_socket"
fi
# Firmware variables of this boot's own, and the boot image as a snapshot,
# so that make run can boot beside it. Without pflash QEMU starts its
# SeaBIOS.
firmware_args=()
ovmf_vars=
if [[ $bios == false ]]; then
    ovmf_vars=$build_dir/OVMF_VARS.$$.fd
    cp "$ovmf_dir/OVMF_VARS_4M.fd" "$ovmf_vars"
    firmware_args=(-drive if=pflash,format=raw,readonly=on,file="$ovmf_dir/OVMF_CODE_4M.fd"
                   -drive if=pflash,format=raw,file="$ovmf_vars")
fi

# -pdpe1gb: with 1 GiB pages exposed, KVM on this host fails with an internal
# error while the firmware is still in 32-bit mode.
#
# -mem-prealloc: the host finds the machine's memory before it starts.
# Otherwise the kernel's first touch of a page waits for the host to find one,
# and a host short of whole 2 MiB pages may take over two seconds to make one
# free, in which the processor stands still and the watchdog tells of it.
# keep_memory.py: nor does the host move that memory while the machine runs.
python3 -I "$tools_dir/keep_memory.py" qemu-system-x86_64 -name hombre,debug-threads=on -enable-kvm -cpu "$cpu_model" -machine "$machine$machine_options" -m "$memory" -mem-prealloc \
    "${smp_args[@]}" "${vga_args[@]}" "${net_args[@]}" -display none "${reboot_args[@]}" -serial "file:$serial_log" \
    "${firmware_args[@]}" \
    "${boot_args[@]}" "${disk_args[@]}" "${usb_args[@]}" \
    "${sound_args[@]}" "${monitor_args[@]}" &
qemu_pid=$!
trap 'kill "$qemu_pid" 2>/dev/null || true; wait "$qemu_pid" 2>/dev/null || true; if declare -F kill_run_steps > /dev/null; then kill_run_steps; fi; rm -f "$monitor_socket" "$qmp_socket" "$ovmf_vars"' EXIT

# It ends by itself once QEMU has.
if [[ -n $host_waits ]]; then
    python3 -I "$tools_dir/host_waits.py" record "$qemu_pid" "$serial_log" "$host_waits" &
fi

# Sends HMP commands, one a line, waits until QEMU has run them, then waits
# 0.25 s. QEMU shows its prompt again once a command is done. A pause alone
# does not keep commands apart: on a busy host QEMU's main loop may stand
# still for seconds, as while it writes a screen dump to a slow disk, and it
# then runs all that came meanwhile at once. Its USB mouse sums moves the
# guest has not read yet, so that a move into a corner and one out of it end
# in the corner, and its keyboard drops keys the guest has no time to read.
#
# Every command goes over one connection to the monitor, opened by the first:
# a connection per command can be accepted only after its client gave up and
# closed it, when QEMU's main loop stalls, and QEMU then drops the command
# unread.
monitor_in=
monitor_out=
monitor_send() {
    local line lines
    if [[ -z $monitor_in ]]; then
        coproc MONITOR { exec socat - "UNIX-CONNECT:$monitor_socket"; }
        exec {monitor_out}<&"${MONITOR[0]}" {monitor_in}>&"${MONITOR[1]}"
        monitor_wait_prompt
    fi
    # A command the monitor cannot take fails the check here, loudly,
    # rather than leaving the boot to wait for keys that never come.
    if ! echo "$1" >&"$monitor_in"; then
        echo "$0: the QEMU monitor connection is gone; not sent: $1" >&2
        exit 1
    fi
    mapfile -t lines <<< "$1"
    for line in "${lines[@]}"; do
        monitor_wait_prompt "$line"
    done
    sleep 0.25
}

# Reads what the monitor shows up to its next prompt. A QEMU that ended shows
# none: the next command then fails.
monitor_wait_prompt() {
    local shown status=0
    while IFS= read -r -t "$timeout_seconds" -d ')' -u "$monitor_out" shown || { status=$?; false; }; do
        [[ $shown != *"(qemu" ]] || return 0
    done
    if ((status > 128)); then
        echo "$0: no answer from the QEMU monitor in $timeout_seconds s${1:+ to: $1}" >&2
        exit 1
    fi
}
trap '' PIPE

# Puts the disk in a file in a floppy drive, or takes the disk out when there
# is no file: a new image of 1 MiB opens as a block node of its own, and the
# drive's node is reopened on it. The device sees the new medium; the kernel
# notices it at its next look at the drive.
swap_count=0
qmp_swap() {
    local n=$1 source=${2:-} img node=swapfile$1x$swap_count
    img=$build_dir/boot-check-swap$n.$swap_count.img
    swap_count=$((swap_count + 1))
    if [[ -n $source ]]; then
        "$tools_dir/make_disk.sh" "$source" "$img"
    else
        : > "$img"
    fi
    [[ $(stat -c %s -- "$img") -le 1048576 ]] || return 1
    truncate -s 1M "$img"
    {
        echo '{"execute":"qmp_capabilities"}'
        printf '{"execute":"blockdev-add","arguments":{"driver":"file","node-name":"%s","filename":"%s","read-only":true}}\n' "$node" "$img"
        printf '{"execute":"blockdev-reopen","arguments":{"options":[{"driver":"raw","node-name":"disk%s","file":"%s","read-only":true}]}}\n' "$n" "$node"
        sleep 1
    } | socat - "UNIX-CONNECT:$qmp_socket" > "$build_dir/qmp.$$.log"
}

# Types the keys once the shell reads the keyboard.
send_keys() {
    local key
    for key in $keys; do
        monitor_send "sendkey $key"
    done
}
keys_sent=false

# Sends the ';'-separated HMP mouse commands once --mouse-after shows up.
send_mouse() {
    local cmds cmd rest drive_n file
    IFS=';' read -ra cmds <<< "$mouse"
    for cmd in "${cmds[@]}"; do
        [[ -n $cmd ]] || continue
        if [[ $cmd == swap\ * ]]; then
            rest=${cmd#swap }
            drive_n=${rest%% *}
            file=
            [[ $rest == *\ * ]] && file=${rest#* }
            if ! qmp_swap "$drive_n" "$file"; then
                echo "$0: could not swap the disk in DF$drive_n:" >&2
                exit 1
            fi
            continue
        fi
        monitor_send "$cmd"
    done
}
mouse_sent=false

# The --hmp-after step whose marker is looked for next, and the log line the
# marker of the step before matched.
hmp_next=0
hmp_line=0
run_hmp_steps() {
    local marker line cmds cmd
    while ((hmp_next < ${#hmp_markers[@]})); do
        marker=${hmp_markers[hmp_next]}
        line=$(awk -v start="$hmp_line" -v m="$marker" \
                   'NR > start && index($0, m) { print NR; exit }' "$serial_log")
        [[ -n $line ]] || return 0
        hmp_line=$line
        IFS=';' read -ra cmds <<< "${hmp_commands[hmp_next]}"
        hmp_next=$((hmp_next + 1))
        for cmd in "${cmds[@]}"; do
            [[ -n $cmd ]] && monitor_send "${cmd//&/$'\n'}"
        done
    done
}

# The --run-after step whose marker is looked for next, and the log line the
# marker of the step before matched: as --hmp-after keeps them.
run_next=0
run_line=0
start_run_steps() {
    local marker line
    while ((run_next < ${#run_markers[@]})); do
        marker=${run_markers[run_next]}
        line=$(awk -v start="$run_line" -v m="$marker" \
                   'NR > start && index($0, m) { print NR; exit }' "$serial_log")
        [[ -n $line ]] || return 0
        run_line=$line
        run_logs[run_next]=$build_dir/run-after-$((run_next + 1)).log
        bash -c "${run_commands[run_next]}" > "${run_logs[run_next]}" 2>&1 &
        run_pids[run_next]=$!
        run_next=$((run_next + 1))
    done
}

# Notes the commands that ended and their exit statuses.
reap_run_steps() {
    local i status
    for ((i = 0; i < ${#run_pids[@]}; ++i)); do
        [[ -n ${run_done[i]:-} ]] && continue
        if ! kill -0 "${run_pids[i]}" 2>/dev/null; then
            status=0
            wait "${run_pids[i]}" || status=$?
            run_done[i]=$status
        fi
    done
}

run_steps_failed() {
    local i
    for ((i = 0; i < ${#run_pids[@]}; ++i)); do
        [[ -n ${run_done[i]:-} ]] || continue
        ((run_done[i] == 0)) || return 0
    done
    return 1
}

all_run_steps_done() {
    local i
    for ((i = 0; i < ${#run_pids[@]}; ++i)); do
        [[ -n ${run_done[i]:-} ]] || return 1
    done
    return 0
}

fail_run_steps() {
    local i
    for ((i = 0; i < ${#run_pids[@]}; ++i)); do
        if [[ -z ${run_done[i]:-} ]] || ((run_done[i] != 0)); then
            echo "$0: --run-after command $((i + 1)) failed" >&2
            cat "${run_logs[i]}" >&2 || true
        fi
    done
}

kill_run_steps() {
    local i
    for ((i = 0; i < ${#run_pids[@]}; ++i)); do
        [[ -z ${run_done[i]:-} ]] || continue
        kill "${run_pids[i]}" 2>/dev/null || true
        wait "${run_pids[i]}" 2>/dev/null || true
    done
}

# Gives the commands 30 s after the last marker, then ends those still
# running by their PIDs. False when one failed or was still running.
finish_run_steps() {
    local deadline=$((SECONDS + 30))
    while :; do
        reap_run_steps
        if run_steps_failed; then
            fail_run_steps
            kill_run_steps
            return 1
        fi
        if all_run_steps_done; then
            return 0
        fi
        if ((SECONDS >= deadline)); then
            fail_run_steps
            kill_run_steps
            return 1
        fi
        sleep 0.25
    done
}

# The part of the serial log the markers are looked for in: all of it, or
# what follows the lines the --after markers matched, one after the other.
checked_log() {
    local IFS=$'\x1f'
    awk -v list="${after[*]}" '
        BEGIN { count = split(list, wanted, "\x1f"); seen = 0 }
        seen >= count { print; next }
        index($0, wanted[seen + 1]) { seen++ }
    ' "$serial_log"
}

all_markers_present() {
    local marker
    for marker in "$@"; do
        grep -qF -- "$marker" < <(checked_log) || return 1
    done
}

# Fails the check at once when a marker that must not show up has.
fail_on_absent() {
    local marker
    for marker in "${absent[@]}"; do
        if grep -qF -- "$marker" "$serial_log"; then
            echo "unwanted marker in $serial_log: $marker" >&2
            exit 1
        fi
    done
}

loader_marker="Hombre loader"
loader_seen=false
for ((i = 0; i < timeout_seconds * 4; i++)); do
    # On a busy host the firmware alone may take most of the time given, so
    # the time counts from the loader's first line.
    if [[ $loader_seen == false ]] && grep -qF -- "$loader_marker" "$serial_log"; then
        loader_seen=true
        i=0
    fi
    fail_on_absent
    all_markers_present "$@" && { fail_on_absent; finish_run_steps || exit 1; exit 0; }
    # Ctrl+D again and again from the moment the kernel has its keyboard
    # until the Startup-Sequence is over: the kernel waits a moment for it
    # before the script starts, and it breaks the script too. No key goes
    # before then: one that comes while the kernel sets up its USB devices
    # is no use to it.
    if [[ $no_startup == true && -S $monitor_socket ]] &&
       grep -qF -- "$keyboard_marker" "$serial_log" &&
       ! grep -qF -- "startup: ended" "$serial_log"; then
        monitor_send "sendkey ctrl-d"
    fi
    if [[ -n $keys && $keys_sent == false ]] && grep -qF -- "shell: ready" "$serial_log"; then
        keys_sent=true
        send_keys
    fi
    if [[ -n $mouse && $mouse_sent == false && ( -z $keys || $keys_sent == true ) ]] &&
       grep -qF -- "$mouse_after" "$serial_log"; then
        mouse_sent=true
        send_mouse
    fi
    if [[ -z $keys || $keys_sent == true ]]; then
        run_hmp_steps
    fi
    start_run_steps
    reap_run_steps
    if run_steps_failed; then
        fail_run_steps
        kill_run_steps
        exit 1
    fi
    kill -0 "$qemu_pid" 2>/dev/null || break
    sleep 0.25
done

fail_on_absent
if all_markers_present "$@"; then
    finish_run_steps || exit 1
    exit 0
fi
echo "markers missing from $serial_log:" >&2
for marker in "$@"; do
    grep -qF -- "$marker" < <(checked_log) || echo "  $marker" >&2
done
echo "the end of it:" >&2
tail -n 12 -- "$serial_log" | cut -c1-200 >&2
kill_run_steps
exit 1
