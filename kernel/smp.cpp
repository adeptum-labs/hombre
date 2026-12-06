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
#include "../common/tsc_sync.hpp"
#include "acpi.hpp"
#include "apic.hpp"
#include "clock.hpp"
#include "gdt.hpp"
#include "idt.hpp"
#include "nx.hpp"
#include "panic.hpp"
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
    # A firmware that left Execute Disable off keeps IA32_MISC_ENABLE's XD
    # disable set and reports no NX, so EFER.NXE would fault. On a
    # GenuineIntel processor, clear the disable and ask CPUID again. EBP
    # holds the code's base while CPUID clobbers EBX; ESI becomes the answer.
    movl %ebx, %ebp
    xorl %esi, %esi
    xorl %edi, %edi
    xorl %eax, %eax
    cpuid
    cmpl $0x756E6547, %ebx
    jne .Lap_vendor_done
    cmpl $0x49656E69, %edx
    jne .Lap_vendor_done
    cmpl $0x6C65746E, %ecx
    jne .Lap_vendor_done
    movl $1, %edi
.Lap_vendor_done:
    movl $0x80000000, %eax
    cpuid
    cmpl $0x80000001, %eax
    jb .Lap_nx_done
    movl $0x80000001, %eax
    xorl %ecx, %ecx
    cpuid
    testl $0x00100000, %edx
    jnz .Lap_nx
    testl %edi, %edi
    jz .Lap_nx_done
    movl $0x000001A0, %ecx
    rdmsr
    btrl $2, %edx
    jnc .Lap_nx_done
    wrmsr
    movl $0x80000001, %eax
    xorl %ecx, %ecx
    cpuid
    testl $0x00100000, %edx
    jz .Lap_nx_done
.Lap_nx:
    movl $1, %esi
.Lap_nx_done:
    movl %ebp, %ebx
    movl $0xC0000080, %ecx
    rdmsr
    orl $0x00000100, %eax
    testl %esi, %esi
    jz .Lap_efer_done
    orl $0x00000800, %eax
.Lap_efer_done:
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
constexpr u32 kMsrTscAdjust = 0x3B;
constexpr u64 kCr4Osfxsr = 1ull << 9;
constexpr u32 kCpuidTscAdjust = 1u << 1;
constexpr u32 kTscProbeRounds = 1000;
constexpr u64 kTscSkewLimitUs = 2;
constexpr u64 kTickWaitUs = 1000000;
// So many ticks show that a timer repeats.
constexpr u64 kTicksSeen = 2;

// What an idle application processor has been asked to run; fn is null when
// it has nothing left to do.
struct Call {
    void (*fn)(void*);
    void* arg;
};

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
// The PerCpu of each online CPU, written before its bit is set.
constinit PerCpu* cpu_table[kMaxCpus]{};
constinit Call calls[kMaxCpus]{};
constinit bool boot_has_tsc_adjust = false;
constinit u64 boot_tsc_adjust = 0;
// The round of the counter comparison: odd while the boot core waits for the
// processor being started to answer with its counter.
constinit u32 tsc_turn = 0;
constinit u64 tsc_answer = 0;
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
// The boot core's floating point control words, the second where it has SSE.
constinit u16 boot_fpu_control = 0;
constinit u32 boot_mxcsr = 0;

// Has the calling CPU's x87 and SSE control words as the boot core's are, so
// that code finds the same arithmetic on whichever runs it. The kernel itself
// uses neither.
void adopt_boot_fpu_control() {
    asm volatile("fninit; fldcw %0" : : "m"(boot_fpu_control));
    if ((boot_cr4 & kCr4Osfxsr) != 0) {
        asm volatile("ldmxcsr %0" : : "m"(boot_mxcsr));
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

void cpuid(u32 leaf, u32& eax, u32& ebx, u32& ecx, u32& edx) {
    asm volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(leaf), "c"(0));
}

bool has_tsc_adjust() {
    u32 eax = 0;
    u32 ebx = 0;
    u32 ecx = 0;
    u32 edx = 0;
    cpuid(0, eax, ebx, ecx, edx);
    if (eax < 7) {
        return false;
    }
    cpuid(7, eax, ebx, ecx, edx);
    return (ebx & kCpuidTscAdjust) != 0;
}

void read_boot_registers() {
    boot_cr0 = read_cr0();
    boot_cr4 = read_cr4();
    boot_efer = read_msr(kMsrEfer);
    boot_pat = read_msr(kMsrPat);
    asm volatile("fnstcw %0" : "=m"(boot_fpu_control));
    if ((boot_cr4 & kCr4Osfxsr) != 0) {
        asm volatile("stmxcsr %0" : "=m"(boot_mxcsr));
    }
    boot_has_tsc_adjust = has_tsc_adjust();
    boot_tsc_adjust = boot_has_tsc_adjust ? read_msr(kMsrTscAdjust) : 0;
}

// The counter, read neither before the instructions ahead of it have run nor
// after those behind it have started.
u64 read_tsc_in_order() {
    u32 low = 0;
    u32 high = 0;
    asm volatile("lfence; rdtsc; lfence" : "=a"(low), "=d"(high) : : "memory");
    return static_cast<u64>(high) << 32 | low;
}

// Takes over what the firmware or the boot core did to its counter.
void adopt_boot_tsc_adjust() {
    if (boot_has_tsc_adjust && read_msr(kMsrTscAdjust) != boot_tsc_adjust) {
        write_msr(kMsrTscAdjust, boot_tsc_adjust);
    }
}

// The started processor's side of compare_tsc. It waits as long as it takes:
// a boot core that gives up resets it.
void answer_tsc_probes() {
    for (u32 round = 0; round < kTscProbeRounds; ++round) {
        while (__atomic_load_n(&tsc_turn, __ATOMIC_ACQUIRE) != 2 * round + 1) {
            asm volatile("pause");
        }
        tsc_answer = read_tsc_in_order();
        __atomic_store_n(&tsc_turn, 2 * round + 2, __ATOMIC_RELEASE);
    }
}

// Measures how far the started processor's counter is from the boot core's.
// False when it stops answering.
bool compare_tsc(TscSkew& skew) {
    const LocalDeadline end = local_deadline_in_us(kOnlineWaitUs);
    for (u32 round = 0; round < kTscProbeRounds; ++round) {
        const u64 sent = read_tsc_in_order();
        __atomic_store_n(&tsc_turn, 2 * round + 1, __ATOMIC_RELEASE);
        while (__atomic_load_n(&tsc_turn, __ATOMIC_ACQUIRE) != 2 * round + 2) {
            if (__atomic_load_n(&ap_mismatch, __ATOMIC_ACQUIRE) != 0 || expired(end)) {
                return false;
            }
            asm volatile("pause");
        }
        const u64 received = read_tsc_in_order();
        skew.add(sent, tsc_answer, received);
    }
    return true;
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
    const LocalDeadline end = local_deadline_in_us(kAliveWaitUs);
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
    const LocalDeadline end = local_deadline_in_us(kOnlineWaitUs);
    while ((__atomic_load_n(&online_mask, __ATOMIC_ACQUIRE) & bit) == 0) {
        if (__atomic_load_n(&ap_mismatch, __ATOMIC_ACQUIRE) != 0 || expired(end)) {
            return false;
        }
        asm volatile("pause");
    }
    return true;
}

// A processor that did not come up goes back to waiting for a STARTUP, so
// that a late one cannot run on the next one's parameters. Whatever it
// entered in the registry meanwhile comes out again.
void give_up_on(const Ap& ap) {
    apic_send_init(ap.apic_id);
    delay_us(kInitWaitUs);
    __atomic_fetch_and(&online_mask, ~(1ull << ap.cpu_id), __ATOMIC_SEQ_CST);
    cpu_table[ap.cpu_id] = nullptr;
}

bool start_ap(const Ap& ap, TscSkew& skew) {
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
    __atomic_store_n(&tsc_turn, 0u, __ATOMIC_RELEASE);
    // The kernel's tables may have gained entries since the last start.
    ap_trampoline_build_tables(trampoline, trampoline_phys, kernel_pml4);

    const u32 vector = ap_trampoline_sipi_vector(trampoline_phys);
    apic_send_startup(ap.apic_id, vector);
    delay_us(kStartupWaitUs);
    if (__atomic_load_n(&ap_params->alive, __ATOMIC_ACQUIRE) == 0) {
        apic_send_startup(ap.apic_id, vector);
    }

    if (wait_for_alive() && compare_tsc(skew) && wait_for_online(ap.cpu_id)) {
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
    give_up_on(ap);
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

// Enters the calling processor in the registry. From then on others interrupt
// it, and every shootdown includes it. One that did not count it yet may have
// changed the tables since it loaded them, so it drops what it has cached.
void go_online(PerCpu& cpu) {
    cpu_table[cpu.cpu_id] = &cpu;
    __atomic_fetch_or(&online_mask, 1ull << cpu.cpu_id, __ATOMIC_SEQ_CST);
    asm volatile("mov %0, %%cr3" : : "r"(kernel_cr3) : "memory");
}

// Where an application processor stays: halted until an interrupt, and
// running what the boot core asks for.
[[noreturn]] void idle(Call& call) {
    for (;;) {
        irq_disable();
        void (*const fn)(void*) = __atomic_load_n(&call.fn, __ATOMIC_ACQUIRE);
        if (fn == nullptr) {
            // Interrupts come on only as it halts, so a wake sent after the
            // look above still ends the halt.
            idle_wait();
            continue;
        }
        irq_enable();
        fn(call.arg);
        __atomic_store_n(&call.fn, nullptr, __ATOMIC_RELEASE);
    }
}

}  // namespace

extern "C" [[noreturn]] void ap_main(PerCpu& cpu) {
    const ApTrampolineParams boot = *ap_params;
    write_cr4(boot.cr4 & ~kCr4La57);
    write_cr0(boot.cr0);
    // The kernel's tables mark device memory no-execute, so this CPU must
    // turn NX on as the boot core did, clearing a firmware's XD disable
    // first. One that cannot must not run them.
    if (!nx::supported()) {
        __atomic_store_n(&ap_mismatch, 1u, __ATOMIC_RELEASE);
        for (;;) {
            asm volatile("cli; hlt");
        }
    }
    // LMA is read-only and set by the CPU; the trampoline's LME and NXE stay
    // set while every other boot-core bit is copied.
    write_msr(kMsrEfer, (boot.efer | kEferLme | kEferNxe) & ~kEferLma);
    write_msr(kMsrPat, boot.pat);
    // Its caches and TLB may hold pages as the table it started with typed
    // them, the framebuffer's among them.
    asm volatile("wbinvd" : : : "memory");
    asm volatile("mov %0, %%cr3" : : "r"(read_cr3()) : "memory");

    if (apic_cpu_id() != boot.apic_id) {
        __atomic_store_n(&ap_mismatch, 1u, __ATOMIC_RELEASE);
        halt_cpu();
    }

    const u32 cpu_id = cpu.cpu_id;
    GdtCpu* gdt = gdt_for(cpu_id);
    if (gdt == nullptr) {
        halt_cpu();
    }
    gdt_init_cpu(*gdt);
    // Before the first exception can be taken: what reports one asks which
    // CPU it is on.
    percpu_init(cpu, cpu_id);
    cpu.apic_id = boot.apic_id;
    idt_load();
    adopt_boot_fpu_control();
    if (!apic_init_ap()) {
        halt_cpu();
    }
    adopt_boot_tsc_adjust();
    answer_tsc_probes();
    go_online(cpu);
    idle(calls[cpu_id]);
}

void smp_register_boot_cpu(PerCpu& cpu) {
    cpu_table[0] = &cpu;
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
    TscSkew skew;
    for (u32 i = 0; i < ap_count; ++i) {
        if (start_ap(aps[i], skew)) {
            ++started;
        }
    }
    const u64 apart_us = clock_ticks_to_us(skew.ticks());
    if (apart_us > kTscSkewLimitUs) {
        serial::write("tsc: cores differ by ");
        serial::write_dec(apart_us);
        serial::write(" us\n");
        clock_keep_monotonic();
    }
    log_online_count(started);
}

u64 smp_online_mask() {
    return __atomic_load_n(&online_mask, __ATOMIC_ACQUIRE);
}

PerCpu* smp_cpu(u32 cpu_id) {
    if (cpu_id >= kMaxCpus || (smp_online_mask() >> cpu_id & 1) == 0) {
        return nullptr;
    }
    return cpu_table[cpu_id];
}

// The CPU is known by its APIC id, which CPUID gives also where a CPU has no
// PerCpu yet.
void smp_take_offline() {
    const u32 apic_id = apic_cpu_id();
    for (u32 cpu_id = 0; cpu_id < kMaxCpus; ++cpu_id) {
        const PerCpu* cpu = smp_cpu(cpu_id);
        if (cpu != nullptr && cpu->apic_id == apic_id) {
            __atomic_fetch_and(&online_mask, ~(1ull << cpu_id), __ATOMIC_SEQ_CST);
        }
    }
}

void smp_wake(u32 cpu_id) {
    const PerCpu* cpu = smp_cpu(cpu_id);
    if (cpu != nullptr && cpu_id != this_cpu().cpu_id) {
        apic_send_ipi(cpu->apic_id, kIpiWakeVector);
    }
}

bool smp_start_call(u32 cpu_id, void (*fn)(void*), void* arg) {
    if (cpu_id == this_cpu().cpu_id || smp_cpu(cpu_id) == nullptr ||
        __atomic_load_n(&calls[cpu_id].fn, __ATOMIC_ACQUIRE) != nullptr) {
        return false;
    }
    calls[cpu_id].arg = arg;
    __atomic_store_n(&calls[cpu_id].fn, fn, __ATOMIC_RELEASE);
    smp_wake(cpu_id);
    return true;
}

bool smp_wait_calls(u64 timeout_us) {
    const LocalDeadline end = local_deadline_in_us(timeout_us);
    for (const Call& call : calls) {
        while (__atomic_load_n(&call.fn, __ATOMIC_ACQUIRE) != nullptr) {
            if (expired(end)) {
                return false;
            }
            asm volatile("pause");
        }
    }
    return true;
}

void smp_reset_aps() {
    const u32 self = this_cpu().apic_id;
    for (u32 i = 0; i < ap_count; ++i) {
        if (aps[i].apic_id != self) {
            apic_send_init(aps[i].apic_id);
        }
    }
    if (ap_count != 0) {
        delay_us(kInitWaitUs);
    }
    __atomic_store_n(&online_mask, 1ull << this_cpu().cpu_id, __ATOMIC_SEQ_CST);
}

void smp_check_timers() {
    u64 before[kMaxCpus]{};
    for (u32 cpu_id = 0; cpu_id < kMaxCpus; ++cpu_id) {
        if (const PerCpu* cpu = smp_cpu(cpu_id); cpu != nullptr) {
            before[cpu_id] = __atomic_load_n(&cpu->ticks, __ATOMIC_RELAXED);
        }
    }
    const LocalDeadline end = local_deadline_in_us(kTickWaitUs);
    u32 ticking = 0;
    for (u32 cpu_id = 0; cpu_id < kMaxCpus; ++cpu_id) {
        const PerCpu* cpu = smp_cpu(cpu_id);
        if (cpu == nullptr) {
            continue;
        }
        while (__atomic_load_n(&cpu->ticks, __ATOMIC_RELAXED) - before[cpu_id] < kTicksSeen) {
            if (expired(end)) {
                serial::write("smp: cpu ");
                serial::write_dec(cpu_id);
                serial::write(": no timer ticks\n");
                return;
            }
            asm volatile("pause");
        }
        ++ticking;
    }
    serial::write("smp: timers run on ");
    serial::write_dec(ticking);
    serial::write(" cpus\n");
}

}
