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

#include "smp.hpp"

#include "../common/ap_trampoline.hpp"
#include "../common/paging.hpp"
#include "../common/serial.hpp"
#include "acpi.hpp"
#include "apic.hpp"
#include "clock.hpp"
#include "gdt.hpp"
#include "idt.hpp"
#include "percpu.hpp"

#include <new>

#define STRINGIFY(x) #x
#define EXPAND_TO_STRING(x) STRINGIFY(x)

// The offsets into page 0 that the startup code below uses. The header's
// static_asserts tie them to the structures the C++ side writes.
#define AP_GDT_OFFSET 0x600
#define AP_GDT_POINTER_OFFSET 0x620
#define AP_FAR_POINTER_OFFSET 0x630
#define AP_PARAM_OFFSET 0x800
#define AP_PARAM_STACK_TOP (AP_PARAM_OFFSET + 0x00)
#define AP_PARAM_PER_CPU (AP_PARAM_OFFSET + 0x08)
#define AP_PARAM_KERNEL_CR3 (AP_PARAM_OFFSET + 0x10)
#define AP_PARAM_ALIVE (AP_PARAM_OFFSET + 0x1C)

// The code the loader's page holds: it leaves real mode, turns on PAE, long
// mode and paging on the temporary tables, and reaches ap_entry in the kernel
// with the stack and the per-CPU pointer from the parameter block. It runs
// where the SIPI put it, so it takes its own base from CS rather than naming
// absolutes. EBX carries that base across all three modes.
asm(R"(
    .pushsection .text
    .global ap_trampoline_code
    .global ap_trampoline_code_end

    .set ap_gdt_offset, )" EXPAND_TO_STRING(AP_GDT_OFFSET) R"(
    .set ap_gdt_pointer_offset, )" EXPAND_TO_STRING(AP_GDT_POINTER_OFFSET) R"(
    .set ap_gdt_pointer_base, )" EXPAND_TO_STRING(AP_GDT_POINTER_OFFSET + 2) R"(
    .set ap_far_pointer_offset, )" EXPAND_TO_STRING(AP_FAR_POINTER_OFFSET) R"(
    .set ap_far_pointer_selector, )" EXPAND_TO_STRING(AP_FAR_POINTER_OFFSET + 4) R"(
    .set ap_param_stack_top, )" EXPAND_TO_STRING(AP_PARAM_STACK_TOP) R"(
    .set ap_param_per_cpu, )" EXPAND_TO_STRING(AP_PARAM_PER_CPU) R"(
    .set ap_param_kernel_cr3, )" EXPAND_TO_STRING(AP_PARAM_KERNEL_CR3) R"(
    .set ap_param_alive, )" EXPAND_TO_STRING(AP_PARAM_ALIVE) R"(

ap_trampoline_code:
.Lap_start:
    .code16
    cli
    cld
    xorl %eax, %eax
    movw %cs, %ax
    movw %ax, %ds
    shll $4, %eax
    movl %eax, %ebx
    movw $0x001F, ap_gdt_pointer_offset
    addl $ap_gdt_offset, %eax
    movl %eax, ap_gdt_pointer_base
    lgdtl ap_gdt_pointer_offset
    movl %cr0, %eax
    orl $0x00000001, %eax
    movl %eax, %cr0
    movl %ebx, %eax
    addl $(.Lap_protected - .Lap_start), %eax
    movl %eax, ap_far_pointer_offset
    movw $0x0008, ap_far_pointer_selector
    ljmpl *ap_far_pointer_offset

.Lap_protected:
    .code32
    movw $0x0010, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movw %ax, %fs
    movw %ax, %gs
    movl %cr4, %eax
    orl $0x00000020, %eax
    movl %eax, %cr4
    leal 0x1000(%ebx), %eax
    movl %eax, %cr3
    movl $0xC0000080, %ecx
    rdmsr
    orl $0x00000900, %eax
    wrmsr
    movl $0x80000031, %eax
    movl %eax, %cr0
    movl %ebx, %eax
    addl $(.Lap_long - .Lap_start), %eax
    movl %eax, ap_far_pointer_offset(%ebx)
    movw $0x0018, ap_far_pointer_selector(%ebx)
    ljmpl *ap_far_pointer_offset(%ebx)

.Lap_long:
    .code64
    movl %ebx, %ebx
    movl $1, ap_param_alive(%rbx)
    movq ap_param_stack_top(%rbx), %rsp
    movq ap_param_per_cpu(%rbx), %rdi
    movq ap_param_kernel_cr3(%rbx), %rsi
    movq $ap_entry, %rax
    jmp *%rax
ap_trampoline_code_end:
    .code64
    .popsection
)");

// Entered in 64-bit mode on the temporary tables. RSI holds the kernel's
// CR3 and RDI the processor's PerCpu, both from the parameter block.
asm(R"(
    .pushsection .text
    .code64
    .global ap_entry
    .type ap_entry, @function
ap_entry:
    mov %rsi, %cr3
    call ap_main
    cli
1:  hlt
    jmp 1b
    .popsection
)");

namespace hombre {

extern "C" const u8 ap_trampoline_code[];
extern "C" const u8 ap_trampoline_code_end[];

static_assert(kApTrampolineGdtOffset == AP_GDT_OFFSET);
static_assert(kApTrampolineGdtPointerOffset == AP_GDT_POINTER_OFFSET);
static_assert(kApTrampolineFarPointerOffset == AP_FAR_POINTER_OFFSET);
static_assert(kApTrampolineParamOffset == AP_PARAM_OFFSET);
static_assert(kApTrampolineCodeSelector32 == 0x08);
static_assert(kApTrampolineDataSelector == 0x10);
static_assert(kApTrampolineCodeSelector64 == 0x18);
static_assert(__builtin_offsetof(ApTrampolineParams, stack_top) ==
              AP_PARAM_STACK_TOP - AP_PARAM_OFFSET);
static_assert(__builtin_offsetof(ApTrampolineParams, per_cpu) ==
              AP_PARAM_PER_CPU - AP_PARAM_OFFSET);
static_assert(__builtin_offsetof(ApTrampolineParams, kernel_cr3) ==
              AP_PARAM_KERNEL_CR3 - AP_PARAM_OFFSET);
static_assert(__builtin_offsetof(ApTrampolineParams, alive) ==
              AP_PARAM_ALIVE - AP_PARAM_OFFSET);

namespace {

constexpr u32 kIdleStackBytes = 64 * 1024;
constexpr u32 kMaxAps = kMaxCpus - 1;
constexpr u32 kXApicMaxId = 254;
constexpr u64 kInitWaitUs = 10000;
constexpr u64 kStartupWaitUs = 200;
constexpr u64 kAliveWaitUs = 100000;
constexpr u64 kOnlineWaitUs = 1000000;
constexpr u64 kEferLme = 1ull << 8;
constexpr u64 kEferLma = 1ull << 10;
constexpr u64 kEferNxe = 1ull << 11;
constexpr u64 kCr4La57 = 1ull << 12;
constexpr u32 kMsrEfer = 0xC0000080;
constexpr u32 kMsrPat = 0x277;

struct Ap {
    u32 cpu_id;
    u32 apic_id;
    PerCpu* per_cpu;
    u8* stack;
    GdtCpu* gdt;
};

constinit Ap aps[kMaxAps]{};
constinit u32 ap_count = 0;
// Bit n names the CPU that is online; the boot core is cpu 0.
constinit u64 online_mask = 1;
constinit ApTrampolineParams* ap_params = nullptr;
constinit u32 ap_mismatch = 0;
constinit u8* trampoline = nullptr;
constinit u64 trampoline_phys = 0;
constinit const u64* kernel_pml4 = nullptr;
constinit u64 kernel_cr3 = 0;
constinit u64 boot_cr0 = 0;
constinit u64 boot_cr4 = 0;
constinit u64 boot_efer = 0;
constinit u64 boot_pat = 0;

[[noreturn]] void halt() {
    for (;;) {
        asm volatile("cli; hlt");
    }
}

u64 read_cr0() {
    u64 value;
    asm volatile("mov %%cr0, %0" : "=r"(value));
    return value;
}

u64 read_cr3() {
    u64 value;
    asm volatile("mov %%cr3, %0" : "=r"(value));
    return value;
}

u64 read_cr4() {
    u64 value;
    asm volatile("mov %%cr4, %0" : "=r"(value));
    return value;
}

void write_cr0(u64 value) {
    asm volatile("mov %0, %%cr0" : : "r"(value) : "memory");
}

void write_cr4(u64 value) {
    asm volatile("mov %0, %%cr4" : : "r"(value) : "memory");
}

u64 read_msr(u32 msr) {
    u32 low = 0;
    u32 high = 0;
    asm volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(msr));
    return static_cast<u64>(high) << 32 | low;
}

void write_msr(u32 msr, u64 value) {
    asm volatile("wrmsr"
                 :
                 : "c"(msr), "a"(static_cast<u32>(value)), "d"(static_cast<u32>(value >> 32))
                 : "memory");
}

void read_boot_registers() {
    boot_cr0 = read_cr0();
    boot_cr4 = read_cr4();
    boot_efer = read_msr(kMsrEfer);
    boot_pat = read_msr(kMsrPat);
}

// Copies the startup code and fills the GDT and the page tables. False when
// the code grew into the GDT's place in page 0.
bool install_trampoline(const BootInfo& info) {
    trampoline_phys = info.ap_trampoline_phys;
    trampoline = reinterpret_cast<u8*>(info.direct_map_base + trampoline_phys);
    const u64 code_bytes =
        static_cast<u64>(ap_trampoline_code_end - ap_trampoline_code);
    if (code_bytes > kApTrampolineGdtOffset) {
        return false;
    }
    __builtin_memset(trampoline, 0, kApTrampolineBytes);
    __builtin_memcpy(trampoline, ap_trampoline_code, code_bytes);
    ap_trampoline_build_gdt(trampoline);
    ap_params = &ap_trampoline_params(trampoline);
    kernel_cr3 = read_cr3() & paging_detail::table_addr_mask;
    kernel_pml4 = reinterpret_cast<const u64*>(info.direct_map_base + kernel_cr3);
    ap_trampoline_build_tables(trampoline, trampoline_phys, kernel_pml4);
    return true;
}

void collect_aps(u32 boot_apic_id) {
    const AcpiProcessorList& processors = acpi_processors();
    u32 cpu_id = 1;
    for (u32 i = 0; i < processors.count && cpu_id < kMaxCpus; ++i) {
        const AcpiProcessor& processor = processors.processors[i];
        if (processor.apic_id == boot_apic_id || !acpi_processor_enabled(processor)) {
            continue;
        }
        if (!apic_x2apic() && processor.apic_id > kXApicMaxId) {
            continue;
        }
        PerCpu* per_cpu = new (std::align_val_t{64}) PerCpu{};
        u8* stack = new u8[kIdleStackBytes];
        GdtCpu* gdt = new GdtCpu{};
        per_cpu->cpu_id = cpu_id;
        aps[ap_count++] = Ap{cpu_id, processor.apic_id, per_cpu, stack, gdt};
        ++cpu_id;
    }
}

bool wait_for_alive() {
    const Deadline end = deadline_in_us(kAliveWaitUs);
    while (__atomic_load_n(&ap_params->alive, __ATOMIC_ACQUIRE) == 0) {
        if (__atomic_load_n(&ap_mismatch, __ATOMIC_ACQUIRE) != 0 || expired(end)) {
            return false;
        }
        asm volatile("pause");
    }
    return true;
}

bool wait_for_online(u32 cpu_id) {
    const u64 bit = 1ull << cpu_id;
    const Deadline end = deadline_in_us(kOnlineWaitUs);
    while ((__atomic_load_n(&online_mask, __ATOMIC_ACQUIRE) & bit) == 0) {
        if (__atomic_load_n(&ap_mismatch, __ATOMIC_ACQUIRE) != 0 || expired(end)) {
            return false;
        }
        asm volatile("pause");
    }
    return true;
}

bool start_ap(const Ap& ap) {
    ApTrampolineParams values{};
    values.stack_top = reinterpret_cast<u64>(ap.stack + kIdleStackBytes);
    values.per_cpu = reinterpret_cast<u64>(ap.per_cpu);
    values.kernel_cr3 = kernel_cr3;
    values.apic_id = ap.apic_id;
    values.cr0 = boot_cr0;
    values.cr4 = boot_cr4;
    values.efer = boot_efer;
    values.pat = boot_pat;
    ap_trampoline_fill(trampoline, values);
    __atomic_store_n(&ap_mismatch, 0u, __ATOMIC_RELEASE);
    // The kernel's tables may have gained entries since the last start.
    ap_trampoline_build_tables(trampoline, trampoline_phys, kernel_pml4);

    const u32 vector = ap_trampoline_sipi_vector(trampoline_phys);
    apic_send_startup(ap.apic_id, vector);
    delay_us(kStartupWaitUs);
    if (__atomic_load_n(&ap_params->alive, __ATOMIC_ACQUIRE) == 0) {
        apic_send_startup(ap.apic_id, vector);
    }

    if (wait_for_alive() && wait_for_online(ap.cpu_id)) {
        serial::write("smp: cpu ");
        serial::write_dec(ap.cpu_id);
        serial::write(" apic ");
        serial::write_dec(ap.apic_id);
        serial::write(" online\n");
        return true;
    }
    serial::write("smp: cpu ");
    serial::write_dec(ap.cpu_id);
    serial::write(" apic ");
    serial::write_dec(ap.apic_id);
    serial::write(" did not start\n");
    apic_send_init(ap.apic_id);
    return false;
}

void log_online_count(u32 started) {
    serial::write("smp: ");
    serial::write_dec(started + 1);
    serial::write(" cpus online\n");
}

GdtCpu* gdt_for(u32 cpu_id) {
    for (u32 i = 0; i < ap_count; ++i) {
        if (aps[i].cpu_id == cpu_id) {
            return aps[i].gdt;
        }
    }
    return nullptr;
}

}  // namespace

extern "C" [[noreturn]] void ap_main(PerCpu& cpu) {
    const ApTrampolineParams boot = *ap_params;
    write_cr4(boot.cr4 & ~kCr4La57);
    write_cr0(boot.cr0);
    // LMA is read-only and set by the CPU; the trampoline's LME and NXE stay
    // set while every other boot-core bit is copied.
    write_msr(kMsrEfer, (boot.efer | kEferLme | kEferNxe) & ~kEferLma);
    write_msr(kMsrPat, boot.pat);

    if (apic_cpu_id() != boot.apic_id) {
        __atomic_store_n(&ap_mismatch, 1u, __ATOMIC_RELEASE);
        halt();
    }

    const u32 cpu_id = cpu.cpu_id;
    GdtCpu* gdt = gdt_for(cpu_id);
    if (gdt == nullptr) {
        halt();
    }
    gdt_init_cpu(*gdt);
    idt_load();
    percpu_init(cpu, cpu_id);
    cpu.apic_id = boot.apic_id;
    if (!apic_init_ap()) {
        halt();
    }
    __atomic_fetch_or(&online_mask, 1ull << cpu_id, __ATOMIC_RELEASE);
    for (;;) {
        asm volatile("sti; hlt" : : : "memory");
    }
}

void smp_start_aps(const BootInfo& info) {
    if (!ap_trampoline_usable(info.ap_trampoline_phys)) {
        serial::write(info.ap_trampoline_phys == 0
                          ? "smp: no trampoline page\n"
                          : "smp: trampoline outside the first MiB\n");
        log_online_count(0);
        return;
    }
    read_boot_registers();
    if (!install_trampoline(info)) {
        serial::write("smp: startup code does not fit page 0\n");
        log_online_count(0);
        return;
    }

    collect_aps(this_cpu().apic_id);
    for (u32 i = 0; i < ap_count; ++i) {
        apic_send_init(aps[i].apic_id);
    }
    delay_us(kInitWaitUs);

    u32 started = 0;
    for (u32 i = 0; i < ap_count; ++i) {
        if (start_ap(aps[i])) {
            ++started;
        }
    }
    log_online_count(started);
}

bool smp_cpu_online(u32 apic_id) {
    for (u32 i = 0; i < ap_count; ++i) {
        if (aps[i].apic_id == apic_id) {
            return (__atomic_load_n(&online_mask, __ATOMIC_ACQUIRE) &
                    (1ull << aps[i].cpu_id)) != 0;
        }
    }
    return false;
}

}
