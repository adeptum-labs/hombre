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

#include "../common/types.hpp"
#include "descriptors.hpp"

namespace hombre {

inline constexpr u16 kKernelCodeSelector = 0x08;
inline constexpr u16 kKernelDataSelector = 0x10;
inline constexpr u16 kTssSelector = 0x18;

// IST slots, numbered from 1 as in an IDT gate.
inline constexpr u8 kIstDoubleFault = 1;
inline constexpr u8 kIstNmi = 2;
inline constexpr u8 kIstMachineCheck = 3;
// The timer's own stack, so that what it does takes no room from the stack
// it interrupts.
inline constexpr u8 kIstTimer = 4;
// Shared by the interrupts other CPUs send. A handler on it keeps interrupts
// off, so no second one starts on the same stack.
inline constexpr u8 kIstIpi = 5;

inline constexpr u64 kIstStackBytes = 32 * 1024;
inline constexpr u32 kIstStackCount = 5;

// The kernel's GDT: a null entry, the 64-bit code and data segments, and the
// TSS descriptor.
struct Gdt {
    GdtEntry null_entry;
    GdtEntry code;
    GdtEntry data;
    TssDescriptor tss;
};

static_assert(sizeof(Gdt) == 40);
static_assert(__builtin_offsetof(Gdt, code) == kKernelCodeSelector);
static_assert(__builtin_offsetof(Gdt, data) == kKernelDataSelector);
static_assert(__builtin_offsetof(Gdt, tss) == kTssSelector);

// One CPU's GDT, TSS and IST stacks; a PerCpu can hold or point to one.
struct GdtCpu {
    Gdt gdt;
    Tss tss;
    alignas(16) u8 ist_stacks[kIstStackCount][kIstStackBytes];
};

// Replaces the calling CPU's GDT with that in state and loads its TSS.
// Segment registers are reloaded except FS and GS, so a GS base set before
// the call survives. Call with interrupts off.
void gdt_init_cpu(GdtCpu& state);

// Replaces the firmware's GDT with the kernel's own and loads the TSS on the
// boot CPU, whose GDT, TSS and IST stacks are static in gdt.cpp.
void gdt_init_bsp();

inline u16 read_cs() {
    u16 selector;
    asm volatile("mov %%cs, %0" : "=r"(selector));
    return selector;
}

inline u16 read_tr() {
    u16 selector;
    asm volatile("str %0" : "=r"(selector));
    return selector;
}

}
