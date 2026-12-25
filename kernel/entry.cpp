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

#include "../common/boot_info.hpp"
#include "../common/serial.hpp"
#include "acpi.hpp"
#include "apic.hpp"
#include "boot_disk.hpp"
#include "boot_framebuffer.hpp"
#include "boot_log.hpp"
#include "build_commit.hpp"
#include "clock.hpp"
#include "entropy.hpp"
#include "failsafe.hpp"
#include "framebuffer.hpp"
#include "gdt.hpp"
#include "idt.hpp"
#include "kheap.hpp"
#include "mem_init.hpp"
#include "mmio.hpp"
#include "page_alloc.hpp"
#include "panel_light.hpp"
#include "panic.hpp"
#include "percpu.hpp"
#include "smp.hpp"
#include "splash.hpp"
#include "task_switch.hpp"
#include "tlb.hpp"
#include "warm_boot.hpp"
#include "watchdog.hpp"

#include <vector>

using namespace hombre;

namespace {

PerCpu bsp_cpu;

// Constant initialised, so they sit in .bss without a constructor run.
constinit PhysAllocator phys_pages;
constinit MmioMapper mmio;

u64 usable_mib(const BootInfo& info) {
    u64 pages = 0;
    for (u32 i = 0; i < info.region_count; ++i) {
        if (info.regions[i].type == MemType::Usable) {
            pages += info.regions[i].pages;
        }
    }
    return pages / 256;  // 256 pages of 4 KiB per MiB
}

bool kernel_heap_works() {
    constexpr u32 count = 1000;
    std::vector<u32> values;
    for (u32 i = 0; i < count; ++i) {
        values.push_back(i);
    }
    u64 sum = 0;
    for (u32 value : values) {
        sum += value;
    }
    return sum == u64{count} * (count - 1) / 2;
}

// The loader's identity map is still in the page tables. Clearing the lower
// half of the PML4 removes it, and reloading CR3 flushes the TLB. Nothing may
// use a lower-half address afterwards.
void unmap_lower_half(u64 direct_map_base) {
    u64 cr3;
    asm volatile("mov %%cr3, %0" : "=r"(cr3));
    volatile u64* pml4 =
        reinterpret_cast<volatile u64*>(direct_map_base + (cr3 & 0x000FFFFFFFFFF000));
    for (u32 i = 0; i < 256; ++i) {
        pml4[i] = 0;
    }
    asm volatile("mov %0, %%cr3" : : "r"(cr3) : "memory");
}

#if defined(HOMBRE_FAULT_TEST) && HOMBRE_FAULT_TEST < 4
// Provokes one deliberate CPU fault so the boot check can look for its dump.
// The exception handler halts, so this never returns.
[[noreturn]] void fault_test() {
    serial::write("fault test: ");
    serial::write_dec(HOMBRE_FAULT_TEST);
    serial::write("\n");
#if HOMBRE_FAULT_TEST == 1
    // The lower half is unmapped, so this read raises a page fault.
    *reinterpret_cast<volatile u64*>(0x1000);
#elif HOMBRE_FAULT_TEST == 2
    // Delivering the breakpoint pushes its frame onto the unmapped stack,
    // which faults; that escalates to a double fault on its own IST stack.
    asm volatile("mov %0, %%rsp; int3" : : "r"(u64{0x1000}) : "memory");
#elif HOMBRE_FAULT_TEST == 3
    // Vector 128 is not an exception, so it gets the unexpected-interrupt dump.
    asm volatile("int $0x80");
#else
#error "HOMBRE_FAULT_TEST must be 1, 2, 3, 4 or 5"
#endif
    panic();
}
#endif

#if defined(HOMBRE_FAULT_TEST) && HOMBRE_FAULT_TEST == 5
constexpr u32 kFaultTestCpu = 2;
constexpr u64 kFaultTestWaitUs = 1000000;

// Has another CPU raise an unexpected interrupt. Its dump stops this one, so
// the wait ends only when that went wrong.
[[noreturn]] void other_cpu_fault_test() {
    serial::write("fault test: 5\n");
    if (smp_start_call(kFaultTestCpu, [](void*) { asm volatile("int $0x80"); }, nullptr)) {
        smp_wait_calls(kFaultTestWaitUs);
    }
    serial::write("fault test: cpu 2 did not stop the machine\n");
    panic();
}
#endif

#if defined(HOMBRE_FAULT_TEST) && HOMBRE_FAULT_TEST == 4
constinit TaskStacks guard_test_stacks{};

// Pushes at the lowest address of its task stack, so the write lands on
// the unmapped guard page below it. The page fault cannot be delivered on
// the same stack either, which escalates to a double fault on its IST
// stack.
void overflow_task(void*) {
    const u64 bottom = guard_test_stacks.stack_bottom(1);
    serial::write("fault test: guard page 0x");
    serial::write_hex(guard_test_stacks.guard_page(1));
    serial::write("\n");
    asm volatile("mov %0, %%rsp; pushq $0" : : "r"(bottom) : "memory");
}

[[noreturn]] void guard_fault_test(PhysAllocator& pages) {
    serial::write("fault test: 4\n");
    if (!guard_test_stacks.init_kernel(pages) ||
        !guard_test_stacks.create(1, &overflow_task, nullptr)) {
        serial::write("fault test: no task stack\n");
        panic();
    }
    guard_test_stacks.switch_to(0, 1);
    panic();
}
#endif

}

extern "C" [[noreturn]] void kmain(BootInfo* info) {
    // Before anything can fail: what reports a failure asks which CPU it is
    // on.
    percpu_init(bsp_cpu, 0);
    smp_register_boot_cpu(bsp_cpu);

    serial::init();
    boot_log::start();
    serial::write("kernel: built from ");
    serial::write(kBuildCommit);
    serial::write("\n");
    if (info == nullptr || !boot_info_accepted(*info)) {
        serial::write("kernel: unexpected boot info\n");
        panic();
    }
    // Before anything changes the page tables: a warm restart puts them back
    // as they are now.
    warm_boot_capture(*info);
    failsafe_init(*info);

    if (info->fb.phys != 0) {
        Framebuffer fb = make_framebuffer(*info);
        boot_log::set_screen(fb);
        if (!splash_show(fb)) {
            fb.fill(0x000000);
        }
    }

    // The firmware's IDT gates use selectors outside the new GDT, so no
    // exception can be taken between loading the GDT and loading the IDT.
    gdt_init_bsp();
    idt_build();
    idt_load();

    if (read_cs() != kKernelCodeSelector || read_tr() != kTssSelector) {
        serial::write("gdt failed\n");
        panic();
    }
    serial::write("gdt loaded\n");

    if (!idt_loaded()) {
        serial::write("idt failed\n");
        panic();
    }
    serial::write("idt loaded\n");

    asm volatile("int3" : : : "memory");
    if (trap_breakpoint_count() != 1) {
        serial::write("breakpoint failed\n");
        panic();
    }
    serial::write("breakpoint ok\n");

    unmap_lower_half(info->direct_map_base);
    serial::write("lower half unmapped\n");

    if (this_cpu().cpu_id == 0) {
        serial::write("cpu0 percpu ok\n");
    }

#if defined(HOMBRE_FAULT_TEST) && HOMBRE_FAULT_TEST < 4
    fault_test();
#endif

    serial::write("Hombre kernel booted\n");
    serial::write("usable memory: ");
    serial::write_dec(usable_mib(*info));
    serial::write(" MiB\n");
    if ((info->boot_volume_flags & kBootVolumeSerialKnown) != 0) {
        char serial_text[10];
        boot_volume_serial_text(serial_text, info->boot_volume_serial);
        serial::write("boot volume: serial ");
        serial::write(serial_text);
        serial::write("\n");
    } else {
        serial::write("boot volume: serial unknown\n");
    }
    if (info->rsdp_phys == 0) {
        serial::write("rsdp: none\n");
    } else {
        serial::write("rsdp: 0x");
        serial::write_hex(info->rsdp_phys);
        serial::write("\n");
    }
    acpi_init(*info);
    panel_light_init(*info);
    if (info->fb.phys != 0) {
        serial::write("framebuffer: ");
        serial::write_dec(info->fb.width);
        serial::write("x");
        serial::write_dec(info->fb.height);
        serial::write("\n");
    } else {
        serial::write("no framebuffer\n");
    }
    if (mem_init(*info, phys_pages, mmio)) {
        kheap_init(phys_pages, info->direct_map_base);
        if (!kernel_heap_works()) {
            serial::write("kernel heap failed\n");
            panic();
        }
        serial::write("kernel heap ok\n");
        warm_boot_init(*info, phys_pages);
#if defined(HOMBRE_FAULT_TEST) && HOMBRE_FAULT_TEST == 4
        guard_fault_test(phys_pages);
#endif
        splash_progress(1, kSplashKernelSteps);
        pic_mask_all();
        clock_start(mmio);
        // Before anything draws a random number, and before the timer and
        // the other CPUs start, so that the samples run undisturbed.
        entropy_init(*info);
        if (apic_init_machine(mmio) && apic_init_cpu()) {
            irq_enable();
            splash_progress(2, kSplashKernelSteps);
            smp_start_aps(*info);
            smp_check_timers();
            watchdog_arm();
            tlb_self_test(phys_pages, info->direct_map_base);
#if defined(HOMBRE_FAULT_TEST) && HOMBRE_FAULT_TEST == 5
            other_cpu_fault_test();
#endif
        }
        boot_disk_run(*info, phys_pages, mmio);
    }
    // The machine stops here: the log the ring holds stays on screen, with
    // the monitor on F12.
    failsafe_note_reason();
    serial::write("halting\n");
    Failure failure;
    failure.kind = FailureKind::Stopped;
    panic_with(failure);
}
