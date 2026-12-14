/*
 * The Hombre Operating System.
 * Copyright © 2026 Adam Waldenberg and Adeptum AB.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 *
 * Website: https://www.adeptum.se
 * Contact: info@adeptum.se
 */

#pragma once

#include "../common/boot_info.hpp"
#include "../common/warm_boot.hpp"
#include "page_alloc.hpp"
#include "trap_frame.hpp"

// The warm restart: Hombre starts again without a machine reset, so no
// firmware runs and it behaves the same on every machine, and the disks the
// monitor put in the floppy drives are still there afterwards, as is the
// master volume.
//
// The kernel redoes what the loader did, from what the loader left behind
// (see common/warm_boot.hpp for the plan and its checks):
//
//   1. The other CPUs stop (NMI, as for a panic) and then get INIT, so they
//      wait for a STARTUP as at power-on and the next kernel starts them.
//   2. The boot CPU's LAPIC timer stops and every interrupt in service ends.
//   3. Every driver that makes a device read or write memory stops it: the
//      xHCI controllers are halted and reset, the virtio-blk devices reset,
//      the AHCI ports stopped, the IDE controllers' bus master engines
//      stopped, the NVMe controllers disabled and the HD Audio controller
//      put in reset. A device that does not stop makes the
//      restart a machine reset. A G84 that took the panel over puts the
//      firmware's mode back; the Bochs adapter goes back to the loader's
//      mode. Nothing else in the kernel runs a bus master.
//   4. The next kernel's BootInfo, memory map, boot file list and stack are
//      written into a block set aside at boot. The map is the one this
//      kernel was given, so every page this kernel allocated is free again,
//      except the block and the floppy images carried over, which become
//      Loader regions of their own.
//   5. The page tables go back to what the loader handed over: the leaves'
//      attributes now, the root (whose upper entries the kernel extended and
//      whose lower half it cleared) by the copy code, from a copy taken at
//      the first instruction of kmain.
//   6. Copy code in the AP trampoline pages, which the loader reserved below
//      1 MiB and which lie outside the kernel image, copies the segments of
//      the kept KERNEL.ELF (or a kernel the dev link received) into the
//      kernel window, over the running kernel, zeroes .bss and enters
//      the kernel on the new stack with the new BootInfo in RDI, as the
//      loader did. It runs through the direct map, which maps the same
//      memory before and after the root is put back.
//
// Assumptions, each checked at boot or before the first step that cannot be
// undone, the restart falling back to a machine reset where one fails:
//   - The loader kept KERNEL.ELF in Loader memory, outside the kernel
//     window, and the kernel in it fits the window. It need not be the
//     kernel that runs: one the dev link started keeps its own file.
//   - The four AP trampoline pages exist, are Loader memory and lie outside
//     the kernel's pages. After step 1 no CPU runs from them.
//   - The upper half of the loader's tables holds only tables the loader
//     built and leaves that map what the loader mapped.
//   - The monitor runs the restart on the boot CPU, from its timer
//     interrupt, so interrupts are off throughout.
// What is not checked, and cannot be under QEMU: that a real device stops
// when its driver says so, and the state a G84 is left in.
namespace hombre {

// Keeps a copy of the BootInfo and of the loader's root table. Call first
// thing in kmain, before the lower half is unmapped.
void warm_boot_capture(const BootInfo& info);

// The drives' saved files a restart left, as captured; nullptr without any.
const warm_boot::WarmTargets* warm_boot_targets();

// Checks what a restart needs and sets its block aside, logging one line:
// "warm: ready" or why a reboot will reset the machine instead. Call once
// the page allocator runs.
void warm_boot_init(const BootInfo& info, PhysAllocator& pages);

// Restarts Hombre, keeping the disks in the floppy drives. Returns false at
// once, having changed nothing, when a restart cannot be made (see
// warm_boot_init) or when not called on the boot CPU. Once it has begun to
// stop the machine it does not return: a step that fails then calls
// `reset`, which must reset the machine and not return. Call with interrupts
// off.
bool warm_boot_restart(void (*reset)());

// Plans a restart into the kernel file of elf_bytes bytes at physical
// elf_phys, pages the dev link received and keeps, in place of the kept KERNEL.ELF: the file
// goes into the kernel window, which may hold a kernel larger than this
// one, and its pages stay out of the next kernel's allocator, as the next
// kernel restarts and saves from them. Returns nullptr when the restart can
// be made, else why not. Call from normal context, while nothing changes
// the file; the plan holds until the next call.
const char* warm_boot_check_into(u64 elf_phys, u64 elf_bytes);

// Restarts into the file warm_boot_check_into last accepted, as
// warm_boot_restart restarts into KERNEL.ELF; false at once when none was
// accepted or when not called on the boot CPU.
bool warm_boot_restart_into(void (*reset)());

// True on the CPU that runs a restart, once it has begun to stop the machine.
bool warm_boot_restarting();

// trap_dispatch asks this first while warm_boot_restarting: an exception, or
// a step that runs on for seconds, resets the machine with the restart's
// `reset`, as the machine is past saving; other interrupts and NMIs are
// dropped. True when the trap was taken care of.
bool warm_boot_restart_trap(const TrapFrame& frame);

}
