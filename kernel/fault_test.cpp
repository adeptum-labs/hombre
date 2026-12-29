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

#include "fault_test.hpp"

#if defined(HOMBRE_FAULT_TEST) && HOMBRE_FAULT_TEST == 6

#include "../common/per_core.hpp"
#include "../common/serial.hpp"
#include "apic.hpp"
#include "clock.hpp"
#include "panic.hpp"
#include "percpu.hpp"
#include "smp.hpp"
#include "usb_keyboard.hpp"

namespace hombre {

namespace {

enum class TickFault : u32 { None, PageFault, Spin, NmiSpin, Stall, Held };

constinit PerCore<TickFault> armed;
constinit PerCore<bool> nmi_armed;
// How long the NMI spins, 0 for good.
constinit PerCore<u64> nmi_spin_us;

// The spot armed, whether it hangs rather than faults, and how many more
// times it fails.
constinit FaultSpot spot_armed = FaultSpot::None;
constinit bool spot_hangs = false;
constinit u32 spot_times = 0;

constexpr u64 kStallUs = 5000000;
// Longer than a hang takes to be found.
constexpr u64 kHeldUs = 7000000;

struct SpotCommand {
    const char* word;
    FaultSpot spot;
    bool hangs;
    u32 times;
};

constexpr SpotCommand kSpotCommands[] = {
    {"warm", FaultSpot::Restart, false, ~u32{0}},
    {"warmhang", FaultSpot::Restart, true, ~u32{0}},
    {"report", FaultSpot::Report, false, 1},
    {"report2", FaultSpot::Report, false, ~u32{0}},
    {"monitor", FaultSpot::Monitor, false, ~u32{0}},
    {"monhang", FaultSpot::Monitor, true, 1},
    {"usb", FaultSpot::Usb, false, ~u32{0}},
    {"round", FaultSpot::Round, false, ~u32{0}},
};

[[noreturn]] void hang_with_interrupts_off() {
    asm volatile("cli");
    for (;;) {
        asm volatile("pause");
    }
}

void page_fault() {
    // The lower half is unmapped.
    (void)*reinterpret_cast<volatile u64*>(0x1000);
}

// The next word of text, which then starts after it.
bool next_word(const char*& text, char (&word)[16]) {
    while (*text == ' ') {
        ++text;
    }
    u32 length = 0;
    while (*text != '\0' && *text != ' ' && length + 1 < sizeof word) {
        word[length++] = *text++;
    }
    word[length] = '\0';
    return length != 0;
}

bool same(const char* a, const char* b) {
    for (; *a != '\0' && *a == *b; ++a, ++b) {
    }
    return *a == *b;
}

bool parse_cpu(const char* word, u32& cpu) {
    cpu = 0;
    if (*word == '\0') {
        return false;
    }
    for (; *word != '\0'; ++word) {
        if (*word < '0' || *word > '9') {
            return false;
        }
        cpu = cpu * 10 + static_cast<u32>(*word - '0');
    }
    return cpu < smp_cpu_count();
}

void announce(const char* kind, u32 cpu) {
    serial::write("fault test: ");
    serial::write(kind);
    serial::write(" on cpu ");
    serial::write_dec(cpu);
    serial::write("\n");
}

}

bool fault_test_reserve(u32 count) {
    return armed.reserve(count) && nmi_armed.reserve(count) && nmi_spin_us.reserve(count);
}

bool fault_test_command(const char* args, u64 stack_bottom) {
    char kind[16];
    char where[16];
    if (!next_word(args, kind)) {
        return false;
    }
    const bool has_cpu = next_word(args, where);
    if (same(kind, "irq") || same(kind, "spin") || same(kind, "nmi") || same(kind, "stall") ||
        same(kind, "held")) {
        u32 cpu = 0;
        if (!has_cpu || !parse_cpu(where, cpu)) {
            return false;
        }
        announce(kind, cpu);
        const TickFault fault = same(kind, "irq")    ? TickFault::PageFault
                                : same(kind, "spin") ? TickFault::Spin
                                : same(kind, "nmi")  ? TickFault::NmiSpin
                                : same(kind, "held") ? TickFault::Held
                                                     : TickFault::Stall;
        __atomic_store_n(&armed[cpu], fault, __ATOMIC_RELEASE);
        return true;
    }
    const u32 self = this_cpu().cpu_id;
    for (const SpotCommand& command : kSpotCommands) {
        if (same(kind, command.word)) {
            announce(kind, self);
            spot_hangs = command.hangs;
            spot_times = command.times;
            __atomic_store_n(&spot_armed, command.spot, __ATOMIC_RELEASE);
            page_fault();
            return true;
        }
    }
    if (same(kind, "xlock")) {
        announce(kind, self);
        usb_fault_test_hold_lock();
        page_fault();
    } else if (same(kind, "pf")) {
        announce(kind, self);
        page_fault();
    } else if (same(kind, "gp")) {
        announce(kind, self);
        // Not a canonical address.
        (void)*reinterpret_cast<volatile u64*>(0x8000000000000000ull);
    } else if (same(kind, "ud")) {
        announce(kind, self);
        asm volatile("ud2");
    } else if (same(kind, "panic")) {
        announce(kind, self);
        serial::write("fault test: a panic asked for\n");
        panic();
    } else if (same(kind, "stack") && stack_bottom != 0) {
        announce(kind, self);
        // The push lands on the guard page below the stack, and the page
        // fault cannot be delivered on that stack either: a double fault.
        asm volatile("mov %0, %%rsp; pushq $0" : : "r"(stack_bottom) : "memory");
    } else if (same(kind, "loop")) {
        announce(kind, self);
        for (;;) {
            asm volatile("pause");
        }
    } else {
        return false;
    }
    return true;
}

void fault_test_tick() {
    const u32 self = this_cpu().cpu_id;
    const TickFault fault = __atomic_exchange_n(&armed[self], TickFault::None, __ATOMIC_ACQ_REL);
    if (fault == TickFault::PageFault) {
        (void)*reinterpret_cast<volatile u64*>(0x1000);
    } else if (fault == TickFault::Spin) {
        for (;;) {
            asm volatile("pause");
        }
    } else if (fault == TickFault::NmiSpin || fault == TickFault::Held) {
        // Held: no NMI gets through until this one returns, as when a host
        // does not run the processor, and interrupts stay off after it.
        nmi_spin_us[self] = fault == TickFault::Held ? kHeldUs : 0;
        __atomic_store_n(&nmi_armed[self], true, __ATOMIC_RELEASE);
        apic_send_nmi(this_cpu().apic_id);
    } else if (fault == TickFault::Stall) {
        // Interrupts on, and the task priority keeping every one out.
        const u64 until = clock_us() + kStallUs;
        asm volatile("mov %0, %%cr8; sti" : : "r"(u64{15}) : "memory");
        while (clock_us() < until) {
            asm volatile("pause");
        }
        asm volatile("cli; mov %0, %%cr8" : : "r"(u64{0}) : "memory");
    }
}

void fault_test_spot(FaultSpot spot) {
    if (spot == FaultSpot::None || __atomic_load_n(&spot_armed, __ATOMIC_ACQUIRE) != spot ||
        spot_times == 0) {
        return;
    }
    --spot_times;
    serial::write_line_from_interrupt("fault test: the failsafe fails");
    if (spot_hangs) {
        hang_with_interrupts_off();
    }
    page_fault();
}

bool fault_test_nmi() {
    const u32 self = this_cpu().cpu_id;
    if (!__atomic_exchange_n(&nmi_armed[self], false, __ATOMIC_ACQ_REL)) {
        return false;
    }
    const u64 from = clock_us();
    while (nmi_spin_us[self] == 0 || clock_us() - from < nmi_spin_us[self]) {
        asm volatile("pause");
    }
    return true;
}

}

#endif
