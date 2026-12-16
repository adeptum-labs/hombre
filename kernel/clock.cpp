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

#include "clock.hpp"

#include "../common/port_io.hpp"
#include "../common/serial.hpp"
#include "../common/tsc_sync.hpp"
#include "acpi.hpp"
#include "apic.hpp"
#include "mmio.hpp"
#include "nx.hpp"

namespace hombre {

namespace {

constexpr u16 kPitChannel2Port = 0x42;
constexpr u16 kPitCommandPort = 0x43;
// NMI status and control: bit 0 gates timer 2, bit 1 enables the speaker,
// bit 5 reads the timer 2 output.
constexpr u16 kPitStatusPort = 0x61;

constexpr u8 kPitGateOn = 1u << 0;
constexpr u8 kPitSpeakerOn = 1u << 1;
constexpr u8 kPitOutputHigh = 1u << 5;

// Channel 2, lobyte then hibyte, mode 0 (interrupt on terminal count).
constexpr u8 kPitOneShotCommand = 0xB0;

// 11932 counts of the 1193182 Hz input take a hair over 10 ms.
constexpr u16 kCalibrationTicks = 11932;

constexpr u64 kMinKhz = 100000;
constexpr u64 kMaxKhz = 10000000;

// A poll is a port read, slow enough to cover the 10 ms one-shot many times
// over while still ending on a timer that never fires.
constexpr u64 kOutputPollLimit = 1ull << 20;

constexpr u64 kHpetMapBytes = 0x400;
constexpr u32 kHpetCapabilities = 0x00;
constexpr u32 kHpetGeneralConfig = 0x10;
constexpr u32 kHpetMainCounter = 0xF0;
constexpr u32 kHpetEnable = 1u << 0;
constexpr u32 kHpetLegacyRoute = 1u << 1;
constexpr u64 kReferencePollLimit = 1ull << 22;
// 35795 ticks of the 3579545 Hz PM timer last a hair over 10 ms.
constexpr u32 kPmTimerCalibrationTicks = 35795;

constinit u64 tsc_khz = 0;
constinit u64 tsc_start = 0;
constinit clock_source::Source measured_source = clock_source::Source::None;
constinit bool start_attempted = false;
constinit bool pit_failed = false;
// Set when the processors' counters differ: clock_us then gives no value
// below one it has given before.
constinit bool keep_monotonic = false;
constinit MonotonicReading latest_us{};

u64 rdtsc() {
    u32 low, high;
    asm volatile("rdtsc" : "=a"(low), "=d"(high));
    return (static_cast<u64>(high) << 32) | low;
}

void set_pit_gate(bool open) {
    const u8 value = inb(kPitStatusPort);
    const u8 gate = open ? kPitGateOn : 0;
    outb(kPitStatusPort, static_cast<u8>((value & ~kPitSpeakerOn) | gate));
}

void start_pit_one_shot() {
    set_pit_gate(false);
    outb(kPitCommandPort, kPitOneShotCommand);
    outb(kPitChannel2Port, static_cast<u8>(kCalibrationTicks));
    outb(kPitChannel2Port, static_cast<u8>(kCalibrationTicks >> 8));
    set_pit_gate(true);
}

bool wait_for_pit_output() {
    for (u64 i = 0; i < kOutputPollLimit; ++i) {
        if ((inb(kPitStatusPort) & kPitOutputHigh) != 0) {
            return true;
        }
    }
    return false;
}

bool calibrate_once(u64& khz) {
    start_pit_one_shot();
    const u64 start = rdtsc();
    if (!wait_for_pit_output()) {
        return false;
    }
    khz = tsc_khz_from(kCalibrationTicks, rdtsc() - start);
    return true;
}

bool measure_pit(u64& khz) {
    u64 lower = 0;
    // Each reading overshoots by up to one poll, so the lower one is closer.
    for (u32 attempt = 0; attempt < 2; ++attempt) {
        u64 reading = 0;
        if (!calibrate_once(reading)) {
            return false;
        }
        lower = (attempt == 0 || reading < lower) ? reading : lower;
    }
    khz = lower;
    return true;
}

u32 read32(const volatile u8* base, u32 offset) {
    return *reinterpret_cast<const volatile u32*>(base + offset);
}

u64 read64(const volatile u8* base, u32 offset) {
    return *reinterpret_cast<const volatile u64*>(base + offset);
}

void write32(volatile u8* base, u32 offset, u32 value) {
    *reinterpret_cast<volatile u32*>(base + offset) = value;
}

u64 hpet_counter(const volatile u8* hpet, bool counter_64bit) {
    return counter_64bit ? read64(hpet, kHpetMainCounter)
                         : read32(hpet, kHpetMainCounter);
}

bool hpet_once(const volatile u8* hpet, u64 hz, bool counter_64bit, u64& khz) {
    const u64 target = hz / 100;
    const u64 start_counter = hpet_counter(hpet, counter_64bit);
    const u64 start_tsc = rdtsc();
    bool advanced = false;
    for (u64 i = 0; i < kReferencePollLimit && !advanced; ++i) {
        const u64 now = hpet_counter(hpet, counter_64bit);
        const u64 delta = counter_64bit ? now - start_counter
                                        : static_cast<u32>(now - start_counter);
        advanced = delta >= target;
    }
    if (!advanced) {
        return false;
    }
    const u64 end_tsc = rdtsc();
    const u64 end_counter = hpet_counter(hpet, counter_64bit);
    const u64 ticks = counter_64bit ? end_counter - start_counter
                                    : static_cast<u32>(end_counter - start_counter);
    khz = clock_source::tsc_khz_from_reference(ticks, hz, end_tsc - start_tsc);
    return true;
}

u64 calibrate_hpet(const AcpiTimers& timers, MmioMapper& mmio) {
    if (timers.hpet_base == 0) {
        return 0;
    }
    volatile u8* hpet = static_cast<volatile u8*>(mmio.map(timers.hpet_base, kHpetMapBytes));
    if (hpet == nullptr) {
        return 0;
    }
    const u64 capabilities = read64(hpet, kHpetCapabilities);
    const u64 hz = clock_source::hpet_hz(capabilities);
    if (hz == 0) {
        return 0;
    }
    const u32 config = read32(hpet, kHpetGeneralConfig);
    write32(hpet, kHpetGeneralConfig, (config | kHpetEnable) & ~kHpetLegacyRoute);
    const bool counter_64bit = clock_source::hpet_counter_64bit(capabilities);
    u64 lower = 0;
    for (u32 attempt = 0; attempt < 2; ++attempt) {
        u64 reading = 0;
        if (!hpet_once(hpet, hz, counter_64bit, reading)) {
            return 0;
        }
        lower = (attempt == 0 || reading < lower) ? reading : lower;
    }
    return lower;
}

bool pm_timer_once(u16 port, bool counter_32bit, u64& khz) {
    const u32 start_counter = inl(port);
    const u64 start_tsc = rdtsc();
    bool advanced = false;
    for (u64 i = 0; i < kReferencePollLimit && !advanced; ++i) {
        const u32 now = inl(port);
        advanced = clock_source::pm_timer_delta(start_counter, now, counter_32bit) >=
                   kPmTimerCalibrationTicks;
    }
    if (!advanced) {
        return false;
    }
    const u64 end_tsc = rdtsc();
    const u32 end_counter = inl(port);
    const u32 ticks = clock_source::pm_timer_delta(start_counter, end_counter, counter_32bit);
    khz = clock_source::tsc_khz_from_reference(ticks, clock_source::kPmTimerHz,
                                               end_tsc - start_tsc);
    return true;
}

u64 calibrate_pm_timer(const AcpiTimers& timers) {
    if (timers.pm_timer_port == 0) {
        return 0;
    }
    u64 lower = 0;
    for (u32 attempt = 0; attempt < 2; ++attempt) {
        u64 reading = 0;
        if (!pm_timer_once(timers.pm_timer_port, timers.pm_timer_32bit, reading)) {
            return 0;
        }
        lower = (attempt == 0 || reading < lower) ? reading : lower;
    }
    return lower;
}

u64 cpuid_rate() {
    if (!nx::genuine_intel()) {
        return 0;
    }
    u32 eax = 0;
    u32 ebx = 0;
    u32 ecx = 0;
    u32 edx = 0;
    nx::cpuid(0x80000000, eax, ebx, ecx, edx);
    if (eax < 0x80000007) {
        return 0;
    }
    nx::cpuid(0x80000007, eax, ebx, ecx, edx);
    if ((edx & (1u << 8)) == 0) {
        return 0;
    }
    u32 max_leaf = 0;
    nx::cpuid(0, max_leaf, ebx, ecx, edx);
    nx::cpuid(1, eax, ebx, ecx, edx);
    const u32 base_family = (eax >> 8) & 0xFu;
    const u32 extended_family = (eax >> 20) & 0xFFu;
    const u32 family = base_family == 0xFu ? base_family + extended_family : base_family;
    const u32 base_model = (eax >> 4) & 0xFu;
    const u32 extended_model = (eax >> 16) & 0xFu;
    const u32 model = (base_family == 6u || base_family == 0xFu)
                          ? base_model | (extended_model << 4)
                          : base_model;
    u32 eax15 = 0;
    u32 ebx15 = 0;
    u32 ecx15 = 0;
    if (max_leaf >= 0x15) {
        nx::cpuid(0x15, eax15, ebx15, ecx15, edx);
    }
    u32 eax16 = 0;
    if (max_leaf >= 0x16) {
        nx::cpuid(0x16, eax16, ebx, ecx, edx);
    }
    return clock_source::tsc_khz_from_cpuid(family, model, max_leaf, eax15, ebx15, ecx15,
                                           eax16);
}

void log_clock(u64 khz, clock_source::Source source) {
    if (khz == 0) {
        serial::write("clock: no source measured the tsc\n");
        return;
    }
    serial::write("clock: tsc ");
    serial::write_dec(khz);
    serial::write(" kHz from ");
    serial::write(clock_source::name(source));
    serial::write_char('\n');
}

}

bool clock_start(MmioMapper& mmio) {
    if (start_attempted) {
        return tsc_khz != 0;
    }
    start_attempted = true;
    if (tsc_khz != 0) {
        log_clock(tsc_khz, measured_source);
        return true;
    }
    const u64 flags = irq_save();
    u64 khz = 0;
    clock_source::Source source = clock_source::Source::None;
    // Whether the rate a source measured, 0 for none, is taken.
    const auto accept = [&](u64 rate, clock_source::Source from) {
        if (rate < kMinKhz || rate > kMaxKhz) {
            return false;
        }
        khz = rate;
        source = from;
        return true;
    };
    u64 rate = 0;
    pit_failed = pit_failed || !measure_pit(rate);
    const AcpiTimers& timers = acpi_timers();
    if (!accept(rate, clock_source::Source::Pit) &&
        !accept(calibrate_hpet(timers, mmio), clock_source::Source::Hpet) &&
        !accept(calibrate_pm_timer(timers), clock_source::Source::PmTimer)) {
        accept(cpuid_rate(), clock_source::Source::Cpuid);
    }
    if (khz != 0) {
        tsc_khz = khz;
        tsc_start = rdtsc();
        measured_source = source;
    }
    irq_restore(flags);
    log_clock(khz, source);
    return khz != 0;
}

clock_source::Source clock_source_used() {
    return measured_source;
}

bool clock_init() {
    if (tsc_khz != 0) {
        return true;
    }
    if (start_attempted || pit_failed) {
        return false;
    }
    const u64 flags = irq_save();
    u64 khz = 0;
    if (!measure_pit(khz) || khz < kMinKhz || khz > kMaxKhz) {
        pit_failed = true;
        irq_restore(flags);
        return false;
    }
    tsc_khz = khz;
    tsc_start = rdtsc();
    measured_source = clock_source::Source::Pit;
    irq_restore(flags);
    return true;
}

u64 clock_us() {
    if (tsc_khz == 0) {
        return 0;
    }
    // A processor whose counter lags may read below the start.
    const u64 now = rdtsc();
    const u64 us = now > tsc_start ? (now - tsc_start) * 1000 / tsc_khz : 0;
    return __atomic_load_n(&keep_monotonic, __ATOMIC_RELAXED) ? latest_us.advance(us) : us;
}

u64 clock_ticks_to_us(u64 ticks) {
    return tsc_khz == 0 ? 0 : ticks * 1000 / tsc_khz;
}

u64 clock_ticks_per_ms() {
    return tsc_khz;
}

void clock_keep_monotonic() {
    latest_us.advance(clock_us());
    __atomic_store_n(&keep_monotonic, true, __ATOMIC_RELEASE);
}

LocalDeadline local_deadline_in_us(u64 us) {
    return local_deadline_from(rdtsc(), us, tsc_khz);
}

bool expired(LocalDeadline d) {
    return expired_at(d, rdtsc());
}

u64 left_us(LocalDeadline d) {
    const u64 passed = rdtsc() - d.start;
    if (passed >= d.ticks) {
        return 0;
    }
    return clock_ticks_to_us(d.ticks - passed);
}

void delay_us(u64 us) {
    if (tsc_khz == 0) {
        return;
    }
    // Counted on this processor's counter alone, which the readings other
    // processors take cannot move on.
    const LocalDeadline end = local_deadline_in_us(us);
    while (!expired(end)) {
        asm volatile("pause");
    }
}

}
