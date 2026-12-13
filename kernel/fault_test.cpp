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

#include "../common/serial.hpp"
#include "apic.hpp"
#include "clock.hpp"
#include "panic.hpp"
#include "percpu.hpp"
#include "smp.hpp"

namespace hombre {

namespace {

enum class TickFault : u32 { None, PageFault, Spin, NmiSpin, Stall };

constinit TickFault armed[kMaxCpus]{};
constinit bool nmi_armed[kMaxCpus]{};

constexpr u64 kStallUs = 5000000;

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
    return cpu < kMaxCpus;
}

void announce(const char* kind, u32 cpu) {
    serial::write("fault test: ");
    serial::write(kind);
    serial::write(" on cpu ");
    serial::write_dec(cpu);
    serial::write("\n");
}

}

bool fault_test_command(const char* args, u64 stack_bottom) {
    char kind[16];
    char where[16];
    if (!next_word(args, kind)) {
        return false;
    }
    const bool has_cpu = next_word(args, where);
    if (same(kind, "irq") || same(kind, "spin") || same(kind, "nmi") || same(kind, "stall")) {
        u32 cpu = 0;
        if (!has_cpu || !parse_cpu(where, cpu)) {
            return false;
        }
        announce(kind, cpu);
        const TickFault fault = same(kind, "irq")    ? TickFault::PageFault
                                : same(kind, "spin") ? TickFault::Spin
                                : same(kind, "nmi")  ? TickFault::NmiSpin
                                                     : TickFault::Stall;
        __atomic_store_n(&armed[cpu], fault, __ATOMIC_RELEASE);
        return true;
    }
    const u32 self = this_cpu().cpu_id;
    if (same(kind, "pf")) {
        announce(kind, self);
        // The lower half is unmapped.
        (void)*reinterpret_cast<volatile u64*>(0x1000);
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
    } else if (fault == TickFault::NmiSpin) {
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

void fault_test_nmi() {
    if (__atomic_exchange_n(&nmi_armed[this_cpu().cpu_id], false, __ATOMIC_ACQ_REL)) {
        for (;;) {
            asm volatile("pause");
        }
    }
}

}

#endif
