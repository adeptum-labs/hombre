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

#include "gdt.hpp"

namespace hombre {

namespace {

// The boot CPU's GDT, TSS and IST stacks live in .bss in the higher half, so
// they stay valid after the lower half is unmapped.
constinit GdtCpu bsp_gdt{};

}

void gdt_init_bsp() {
    gdt_init_cpu(bsp_gdt);
}

void gdt_init_cpu(GdtCpu& state) {
    Tss& tss = state.tss;
    for (u32 i = 0; i < kIstStackCount; ++i) {
        tss.ist[i] = reinterpret_cast<u64>(&state.ist_stacks[i][kIstStackBytes]);
    }
    tss.iomap_base = sizeof(Tss);

    Gdt& gdt = state.gdt;
    gdt.null_entry = GdtEntry{};
    gdt.code = make_code_segment64();
    gdt.data = make_data_segment();
    gdt.tss = make_tss_descriptor(reinterpret_cast<u64>(&tss), sizeof(Tss) - 1);

    const DescriptorTablePointer pointer{sizeof(Gdt) - 1, reinterpret_cast<u64>(&gdt)};
    asm volatile("lgdt %0" : : "m"(pointer) : "memory");

    // CS only changes through a far transfer: push the new selector and the
    // address of the next instruction, then return across them.
    asm volatile(
        "pushq %[code]\n\t"
        "leaq 1f(%%rip), %%rax\n\t"
        "pushq %%rax\n\t"
        "lretq\n"
        "1:"
        :
        : [code] "i"(kKernelCodeSelector)
        : "rax", "memory");

    // FS and GS are left alone: loading a selector into GS would clear its
    // base. SS must be reloaded: iretq after an exception loads SS and
    // faults with #GP (error 0x30) when it holds a selector outside this GDT.
    const u16 data_selector = kKernelDataSelector;
    asm volatile(
        "mov %0, %%ds\n\t"
        "mov %0, %%es\n\t"
        "mov %0, %%ss"
        :
        : "r"(data_selector)
        : "memory");

    // ltr marks the TSS descriptor busy, so a second load would fault.
    const u16 tss_selector = kTssSelector;
    asm volatile("ltr %0" : : "r"(tss_selector) : "memory");
}

}
