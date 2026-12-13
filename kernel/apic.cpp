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

#include "apic.hpp"

#include "../common/apic_calc.hpp"
#include "../common/port_io.hpp"
#include "../common/serial.hpp"
#include "clock.hpp"
#include "percpu.hpp"

namespace hombre {

namespace {

enum class ApicMode {
    None,
    XApic,
    X2Apic,
};

// 8259 PIC ports and initialization commands.
constexpr u16 kPic1Cmd = 0x20;
constexpr u16 kPic1Data = 0x21;
constexpr u16 kPic2Cmd = 0xA0;
constexpr u16 kPic2Data = 0xA1;
constexpr u8 kPicIcw1Init = 0x11;
constexpr u8 kPicIcw4_8086 = 0x01;
constexpr u8 kPic1Offset = 0x20;
constexpr u8 kPic2Offset = 0x28;

// IA32_APIC_BASE MSR and its bits.
constexpr u32 kMsrApicBase = 0x1B;
constexpr u64 kApicBaseX2Apic = 1ull << 10;
constexpr u64 kApicBaseEnable = 1ull << 11;
constexpr u64 kApicBaseAddrMask = 0x000FFFFFFFFFF000ull;
constexpr u64 kApicPageBytes = 4096;

// xAPIC register byte offsets (x2APIC MSR = 0x800 + (reg >> 4)).
constexpr u32 kRegId = 0x020;
constexpr u32 kRegTpr = 0x080;
constexpr u32 kRegEoi = 0x0B0;
constexpr u32 kRegSvr = 0x0F0;
constexpr u32 kRegEsr = 0x280;
constexpr u32 kRegIcr = 0x300;
constexpr u32 kRegLvtTimer = 0x320;
constexpr u32 kRegLvtPerf = 0x340;
constexpr u32 kRegLvtLint0 = 0x350;
constexpr u32 kRegLvtLint1 = 0x360;
constexpr u32 kRegLvtError = 0x370;
constexpr u32 kRegTimerInitial = 0x380;
constexpr u32 kRegTimerCurrent = 0x390;
constexpr u32 kRegTimerDivide = 0x3E0;
// The in-service register: eight 32-bit words, 16 bytes apart.
constexpr u32 kRegIsr = 0x100;
constexpr u32 kIsrWords = 8;
// The interrupt request register, laid out the same way.
constexpr u32 kRegIrr = 0x200;

constexpr u32 kIcrDeliveryPending = 1u << 12;

constexpr u32 kMsrX2ApicBase = 0x800;
constexpr u32 kMsrX2ApicIcr = kMsrX2ApicBase + (kRegIcr >> 4);

constexpr u32 kSvrEnable = 1u << 8;
constexpr u32 kLvtDeliverNmi = 0x400;

// Architectural performance monitoring: the first general counter, set to
// count the processor's unhalted core cycles and to interrupt as it wraps.
constexpr u32 kCpuidPerfmon = 0x0A;
constexpr u32 kMsrPerfEventSelect0 = 0x186;
constexpr u32 kMsrPerfCounter0 = 0x0C1;
constexpr u32 kMsrPerfGlobalStatus = 0x38E;
constexpr u32 kMsrPerfGlobalControl = 0x38F;
constexpr u32 kMsrPerfGlobalOverflowControl = 0x390;
constexpr u64 kEventUnhaltedCycles = 0x3C;
constexpr u64 kEventUser = 1ull << 16;
constexpr u64 kEventKernel = 1ull << 17;
constexpr u64 kEventInterrupt = 1ull << 20;
constexpr u64 kEventEnable = 1ull << 22;
// A write to a counter sets its low 32 bits and extends their sign, so it
// counts at most 2^31 cycles up to the wrap.
constexpr u32 kCyclesBeforeWrap = 0x7FFFFFFFu;
constexpr u32 kLvtMask = 1u << 16;
constexpr u32 kLvtTimerPeriodic = 1u << 17;
constexpr u32 kTimerDivide16 = 0x3;

constexpr u64 kCalibrationUs = 10000;
constexpr u64 kIcrPollUs = 1000;

constinit ApicMode mode = ApicMode::None;
constinit volatile u32* mmio_base = nullptr;
constinit bool timer_running = false;
// What the boot CPU's calibration found, for every CPU's timer.
constinit u32 calibrated_initial_count = 0;
// The version of the performance monitoring that interrupts by cycles, 0
// while none does, and the bits its counters have.
constinit u32 cycle_nmi_version = 0;
constinit u64 cycle_counter_mask = 0;

void io_wait() {
    outb(0x80, 0);
}

u64 rdmsr(u32 msr) {
    u32 lo = 0;
    u32 hi = 0;
    asm volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return (static_cast<u64>(hi) << 32) | lo;
}

void wrmsr(u32 msr, u64 value) {
    asm volatile("wrmsr"
                 :
                 : "c"(msr), "a"(static_cast<u32>(value)), "d"(static_cast<u32>(value >> 32))
                 : "memory");
}

void cpuid(u32 leaf, u32 subleaf, u32& eax, u32& ebx, u32& ecx, u32& edx) {
    asm volatile("cpuid"
                 : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
                 : "a"(leaf), "c"(subleaf));
}

u32 read_reg(u32 reg) {
    if (mode == ApicMode::X2Apic) {
        return static_cast<u32>(rdmsr(kMsrX2ApicBase + (reg >> 4)));
    }
    return mmio_base[reg / sizeof(u32)];
}

void write_reg(u32 reg, u32 value) {
    if (mode == ApicMode::X2Apic) {
        wrmsr(kMsrX2ApicBase + (reg >> 4), value);
        return;
    }
    mmio_base[reg / sizeof(u32)] = value;
}

void send_eoi() {
    if (mode != ApicMode::None) {
        write_reg(kRegEoi, 0);
    }
}

// The registers every CPU sets up before it takes an interrupt: the spurious
// vector, task priority 0 and the LINT and error lines masked.
void init_lapic() {
    write_reg(kRegSvr, kSvrEnable | kApicSpuriousVector);
    write_reg(kRegTpr, 0);
    write_reg(kRegLvtLint0, read_reg(kRegLvtLint0) | kLvtMask);
    write_reg(kRegLvtLint1, read_reg(kRegLvtLint1) | kLvtMask);
    write_reg(kRegLvtError, read_reg(kRegLvtError) | kLvtMask);
    write_reg(kRegEsr, 0);
}

// The calling CPU's timer, as its TickPace changes it.
struct LapicTimer {
    u32 left() const { return read_reg(kRegTimerCurrent); }
    bool pending() const {
        return (read_reg(kRegIrr + (kApicTimerVector / 32) * 0x10) >>
                (kApicTimerVector % 32) & 1) != 0;
    }
    void periodic(u32 count) const { start(kLvtTimerPeriodic, count); }
    void once(u32 count) const { start(0, count); }

private:
    static void start(u32 lvt_mode, u32 count) {
        write_reg(kRegLvtTimer, lvt_mode | kApicTimerVector);
        write_reg(kRegTimerInitial, count);
    }
};

// The calling CPU's timer, at the rate the boot CPU's calibration gave.
void start_timer() {
    write_reg(kRegTimerDivide, kTimerDivide16);
    LapicTimer{}.periodic(calibrated_initial_count);
}

bool wait_for_ipi_delivery() {
    const LocalDeadline end = local_deadline_in_us(kIcrPollUs);
    while ((read_reg(kRegIcr) & kIcrDeliveryPending) != 0) {
        if (expired(end)) {
            return false;
        }
    }
    return true;
}

void send_ipi(u64 x2apic_value, const ApicIcrWords& xapic_words) {
    if (mode == ApicMode::X2Apic) {
        asm volatile("mfence; lfence" : : : "memory");
        wrmsr(kMsrX2ApicIcr, x2apic_value);
        return;
    }
    if (mode != ApicMode::XApic) {
        return;
    }
    // Interrupts would break the high and low halves of the command apart.
    const u64 flags = irq_save();
    wait_for_ipi_delivery();
    write_reg(kRegIcr + 0x10, xapic_words.high);
    write_reg(kRegIcr, xapic_words.low);
    wait_for_ipi_delivery();
    irq_restore(flags);
}

}  // namespace

void pic_mask_all() {
    outb(kPic1Cmd, kPicIcw1Init);
    io_wait();
    outb(kPic2Cmd, kPicIcw1Init);
    io_wait();

    outb(kPic1Data, kPic1Offset);
    io_wait();
    outb(kPic2Data, kPic2Offset);
    io_wait();

    // Master has slave on IRQ2 (bit 2); slave cascade identity is 2.
    outb(kPic1Data, 0x04);
    io_wait();
    outb(kPic2Data, 0x02);
    io_wait();

    outb(kPic1Data, kPicIcw4_8086);
    io_wait();
    outb(kPic2Data, kPicIcw4_8086);
    io_wait();

    outb(kPic1Data, 0xFF);
    io_wait();
    outb(kPic2Data, 0xFF);
    io_wait();
}

bool apic_init_machine(MmioMapper& mmio) {
    mode = ApicMode::None;
    mmio_base = nullptr;
    timer_running = false;
    calibrated_initial_count = 0;

    u32 eax = 0;
    u32 ebx = 0;
    u32 ecx = 0;
    u32 edx = 0;
    cpuid(0, 0, eax, ebx, ecx, edx);
    if (eax < 1) {
        serial::write("apic: none\n");
        return false;
    }
    cpuid(1, 0, eax, ebx, ecx, edx);
    const bool has_apic = (edx & (1u << 9)) != 0;
    if (!has_apic) {
        serial::write("apic: none\n");
        return false;
    }
    const bool has_x2apic = (ecx & (1u << 21)) != 0;

    u64 apic_base = rdmsr(kMsrApicBase);
    if ((apic_base & kApicBaseEnable) == 0) {
        apic_base |= kApicBaseEnable;
        wrmsr(kMsrApicBase, apic_base);
    }

    if (has_x2apic) {
        if ((apic_base & kApicBaseX2Apic) == 0) {
            apic_base |= kApicBaseX2Apic;
            wrmsr(kMsrApicBase, apic_base);
        }
        mode = ApicMode::X2Apic;
        serial::write("apic: x2apic\n");
    } else {
        const u64 phys_base = apic_base & kApicBaseAddrMask;
        if (phys_base == 0) {
            serial::write("apic: none\n");
            return false;
        }
        volatile void* mapped = mmio.map(phys_base, kApicPageBytes);
        if (mapped == nullptr) {
            serial::write("apic: none\n");
            return false;
        }
        mmio_base = static_cast<volatile u32*>(mapped);
        mode = ApicMode::XApic;
        serial::write("apic: xapic\n");
    }

    // Measure the LAPIC counter decrease over a TSC-timed interval with the
    // timer masked in one-shot mode.
    write_reg(kRegTimerDivide, kTimerDivide16);
    write_reg(kRegLvtTimer, kLvtMask);
    const u64 start_us = clock_us();
    write_reg(kRegTimerInitial, 0xFFFFFFFFu);
    delay_us(kCalibrationUs);
    const u32 remaining = read_reg(kRegTimerCurrent);
    const u64 end_us = clock_us();
    write_reg(kRegTimerInitial, 0);

    const u64 elapsed_us = end_us - start_us;
    if (remaining == 0 || remaining >= 0xFFFFFFFFu || elapsed_us == 0) {
        serial::write("apic: timer calibration failed\n");
        return false;
    }

    const u64 elapsed_ticks = 0xFFFFFFFFu - remaining;
    calibrated_initial_count =
        apic_timer_initial_count(elapsed_ticks, elapsed_us, kApicTimerHz);
    if (calibrated_initial_count == 0) {
        serial::write("apic: timer calibration failed\n");
        return false;
    }
    return true;
}

bool apic_init_cpu() {
    if (mode == ApicMode::None || calibrated_initial_count == 0) {
        return false;
    }

    init_lapic();
    this_cpu().apic_id = mode == ApicMode::X2Apic ? read_reg(kRegId) : (read_reg(kRegId) >> 24);

    start_timer();
    timer_running = true;
    serial::write("apic: timer 1000 Hz\n");
    return true;
}

bool apic_init_ap() {
    if (mode == ApicMode::None || calibrated_initial_count == 0) {
        return false;
    }
    // The APIC base and its x2APIC enable are per CPU: the boot core's own
    // settings do not reach an application processor.
    const u64 base = rdmsr(kMsrApicBase) | kApicBaseEnable;
    wrmsr(kMsrApicBase, base);
    // A disabled APIC faults when asked to go straight to x2APIC mode.
    if (mode == ApicMode::X2Apic) {
        wrmsr(kMsrApicBase, base | kApicBaseX2Apic);
    }
    init_lapic();
    start_timer();
    return true;
}

bool apic_x2apic() {
    return mode == ApicMode::X2Apic;
}

u32 apic_cpu_id() {
    u32 eax = 0;
    u32 ebx = 0;
    u32 ecx = 0;
    u32 edx = 0;
    cpuid(0, 0, eax, ebx, ecx, edx);
    const u32 max_leaf = eax;
    if (max_leaf >= 0x0000000B) {
        u32 topology_eax = 0;
        u32 topology_ebx = 0;
        u32 topology_ecx = 0;
        u32 topology_edx = 0;
        cpuid(0x0000000B, 0, topology_eax, topology_ebx, topology_ecx, topology_edx);
        if (topology_ebx != 0) {
            return topology_edx;
        }
    }
    cpuid(1, 0, eax, ebx, ecx, edx);
    return ebx >> 24;
}

void apic_send_init(u32 apic_id) {
    send_ipi(apic_icr_init_x2apic(apic_id), apic_icr_init_xapic(apic_id));
}

void apic_send_startup(u32 apic_id, u32 page) {
    if (page >= kIcrStartupPages) {
        return;
    }
    send_ipi(apic_icr_startup_x2apic(apic_id, page), apic_icr_startup_xapic(apic_id, page));
}

void apic_send_ipi(u32 apic_id, u8 vector) {
    send_ipi(apic_icr_fixed_x2apic(apic_id, vector), apic_icr_fixed_xapic(apic_id, vector));
}

void apic_send_nmi(u32 apic_id) {
    send_ipi(apic_icr_nmi_x2apic(apic_id), apic_icr_nmi_xapic(apic_id));
}

void apic_eoi() {
    send_eoi();
}

void apic_quiesce() {
    if (mode == ApicMode::None) {
        return;
    }
    // The next kernel would take its NMIs for a failure.
    apic_cycle_nmi_stop();
    write_reg(kRegLvtTimer, kLvtMask);
    write_reg(kRegTimerInitial, 0);
    timer_running = false;
    // Each EOI ends the highest vector in service; at most one per vector.
    for (u32 round = 0; round < 32 * kIsrWords; ++round) {
        bool in_service = false;
        for (u32 word = 0; word < kIsrWords; ++word) {
            in_service = in_service || read_reg(kRegIsr + word * 0x10) != 0;
        }
        if (!in_service) {
            break;
        }
        send_eoi();
    }
}

static void arm_cycle_counter() {
    // Only the bits the counter has: a processor may refuse a value with
    // more.
    wrmsr(kMsrPerfCounter0,
          static_cast<u64>(-static_cast<i64>(kCyclesBeforeWrap)) & cycle_counter_mask);
    write_reg(kRegLvtPerf, kLvtDeliverNmi);
}

bool apic_cycle_nmi_start() {
    if (mode == ApicMode::None) {
        return false;
    }
    u32 eax = 0;
    u32 ebx = 0;
    u32 ecx = 0;
    u32 edx = 0;
    cpuid(0, 0, eax, ebx, ecx, edx);
    if (eax < kCpuidPerfmon) {
        return false;
    }
    cpuid(kCpuidPerfmon, 0, eax, ebx, ecx, edx);
    const u32 version = eax & 0xFF;
    const u32 counters = (eax >> 8) & 0xFF;
    const u32 width = (eax >> 16) & 0xFF;
    const u32 events = (eax >> 24) & 0xFF;
    // Bit 0 of EBX set means the core cycle event is not there.
    if (version == 0 || counters == 0 || events == 0 || (ebx & 1) != 0 || width < 32 ||
        width > 64) {
        return false;
    }
    cycle_counter_mask = width == 64 ? ~u64{0} : (u64{1} << width) - 1;
    wrmsr(kMsrPerfEventSelect0, 0);
    arm_cycle_counter();
    wrmsr(kMsrPerfEventSelect0, kEventUnhaltedCycles | kEventUser | kEventKernel |
                                    kEventInterrupt | kEventEnable);
    if (version >= 2) {
        wrmsr(kMsrPerfGlobalOverflowControl, 1);
        wrmsr(kMsrPerfGlobalControl, rdmsr(kMsrPerfGlobalControl) | 1);
    }
    cycle_nmi_version = version;
    return true;
}

bool apic_cycle_nmi_taken() {
    if (cycle_nmi_version == 0) {
        return false;
    }
    bool wrapped = false;
    if (cycle_nmi_version >= 2) {
        wrapped = (rdmsr(kMsrPerfGlobalStatus) & 1) != 0;
        if (wrapped) {
            wrmsr(kMsrPerfGlobalOverflowControl, 1);
        }
    } else {
        // It was set far below the wrap; past it, it counts from 0 again.
        wrapped = static_cast<u32>(rdmsr(kMsrPerfCounter0)) < (1u << 30);
    }
    if (wrapped) {
        // The delivery masked the entry.
        arm_cycle_counter();
    }
    return wrapped;
}

void apic_cycle_nmi_stop() {
    if (cycle_nmi_version == 0) {
        return;
    }
    wrmsr(kMsrPerfEventSelect0, 0);
    write_reg(kRegLvtPerf, kLvtMask);
    cycle_nmi_version = 0;
}

bool apic_restart_timer() {
    if (mode == ApicMode::None || calibrated_initial_count == 0 || !timer_running) {
        return false;
    }
    write_reg(kRegLvtTimer, kLvtMask);
    // What failed may have been inside an interrupt handler, before its EOI.
    for (u32 round = 0; round < 32 * kIsrWords; ++round) {
        bool in_service = false;
        for (u32 word = 0; word < kIsrWords; ++word) {
            in_service = in_service || read_reg(kRegIsr + word * 0x10) != 0;
        }
        if (!in_service) {
            break;
        }
        send_eoi();
    }
    start_timer();
    return true;
}

bool apic_active() {
    return timer_running;
}

TimerIrq apic_handle_timer_irq() {
    PerCpu& cpu = this_cpu();
    LapicTimer timer;
    const bool tick = cpu.pace.tick(timer, calibrated_initial_count);
    bool slice_end = false;
    if (tick) {
        ++cpu.ticks;
        slice_end = (cpu.ticks % kApicReschedTicks) == 0;
        if (slice_end) {
            cpu.need_resched = true;
        }
    }
    send_eoi();
    return {tick, slice_end};
}

void apic_slow_timer_to(u32 hz) {
    if (!timer_running || calibrated_initial_count == 0 || hz == 0 || hz > kApicTimerHz) {
        return;
    }
    const u32 slowness = kApicTimerHz / hz;
    const u32 slow_count = calibrated_initial_count > kApicMaxInitialCount / slowness
                               ? kApicMaxInitialCount
                               : calibrated_initial_count * slowness;
    // The timer's interrupt changes its pace too.
    const u64 flags = irq_save();
    LapicTimer timer;
    this_cpu().pace.slow(timer, calibrated_initial_count, slow_count);
    irq_restore(flags);
}

void apic_slow_timer() {
    apic_slow_timer_to(kApicSlowTimerHz);
}

void apic_resume_timer() {
    const u64 flags = irq_save();
    LapicTimer timer;
    this_cpu().pace.resume(timer);
    irq_restore(flags);
}

bool apic_wake_within_us(u64 us) {
    if (!timer_running || calibrated_initial_count == 0) {
        return false;
    }
    // calibrated_initial_count counts one period of 1000 us.
    const u64 counts = us * calibrated_initial_count / (1000000 / kApicTimerHz);
    LapicTimer timer;
    return this_cpu().pace.wake_in(timer,
                                   static_cast<u32>(counts > 0xFFFFFFFFull ? 0xFFFFFFFFull : counts));
}

void apic_cancel_wake() {
    LapicTimer timer;
    this_cpu().pace.wake_off(timer);
}

bool apic_us_to_tick(u64& us) {
    if (!timer_running || calibrated_initial_count == 0 || this_cpu().pace.slowed()) {
        return false;
    }
    LapicTimer timer;
    us = u64{this_cpu().pace.to_tick(timer)} * (1000000 / kApicTimerHz) /
         calibrated_initial_count;
    return true;
}

u64 timer_ticks() {
    PerCpu& cpu = this_cpu();
    asm volatile("" : : "m"(cpu.ticks));
    return cpu.ticks;
}

bool take_need_resched() {
    PerCpu& cpu = this_cpu();
    if (!__atomic_load_n(&cpu.need_resched, __ATOMIC_RELAXED)) {
        return false;
    }
    const u64 flags = irq_save();
    const bool pending = cpu.need_resched;
    cpu.need_resched = false;
    irq_restore(flags);
    return pending;
}

void idle_wait() {
    if (!timer_running) {
        asm volatile("pause");
        return;
    }
    PerCpu& cpu = this_cpu();
    cpu.halted = true;
    asm volatile("sti; hlt" : : : "memory");
    cpu.halted = false;
}

bool cpu_halted() {
    return this_cpu().halted;
}

}
