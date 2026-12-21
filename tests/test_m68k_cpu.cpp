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

#include "check.hpp"
#include "m68k_cpu.hpp"

#include <atomic>
#include <string_view>
#include <thread>

using namespace hombre;
using namespace hombre::m68k;

namespace {

void reads_are_big_endian() {
    u8 memory[64] = {0x12, 0x34, 0x56, 0x78};
    GuestMemory guest{memory, 64};
    u32 value = 0;
    CHECK(guest.read32(0, value));
    CHECK_EQ(value, 0x12345678u);
    CHECK(guest.read16(0, value));
    CHECK_EQ(value, 0x1234u);
}

void writes_are_big_endian() {
    u8 memory[64] = {};
    GuestMemory guest{memory, 64};
    CHECK(guest.write16(2, 0xABCD));
    CHECK_EQ(memory[2], 0xABu);
    CHECK_EQ(memory[3], 0xCDu);
    CHECK(guest.write32(4, 0xDEADBEEF));
    CHECK_EQ(memory[4], 0xDEu);
    CHECK_EQ(memory[5], 0xADu);
    CHECK_EQ(memory[6], 0xBEu);
    CHECK_EQ(memory[7], 0xEFu);
}

void misaligned_accesses_fail_without_touching_anything() {
    u8 memory[64] = {};
    GuestMemory guest{memory, 64};
    u32 value = 0xDEADBEEFu;
    CHECK(!guest.read16(1, value));
    CHECK_EQ(value, 0xDEADBEEFu);
    CHECK(!guest.read32(3, value));
    CHECK_EQ(value, 0xDEADBEEFu);
    CHECK(!guest.write16(3, 1));
    CHECK(!guest.write32(7, 1));
    for (u32 i = 0; i < 64; ++i) {
        CHECK_EQ(memory[i], 0u);
    }
}

void longs_at_any_even_address_are_big_endian() {
    // The pointer a long is accessed through is only known to be even.
    static_assert(alignof(GuestMemory::HostLong) == 2);
    alignas(4) u8 memory[64] = {};
    GuestMemory guest{memory, 64};
    CHECK(guest.write32(10, 0x01020304));
    for (u32 i = 0; i < 4; ++i) {
        CHECK_EQ(memory[10 + i], i + 1);
    }
    CHECK_EQ(memory[9], 0u);
    CHECK_EQ(memory[14], 0u);
    u32 value = 0;
    CHECK(guest.read32(10, value));
    CHECK_EQ(value, 0x01020304u);
}

// One thread stores all zeros and all ones in turn while another loads: a
// word or long that is part one store and part the other is never seen.
void another_thread_never_sees_half_a_word_or_long() {
    alignas(64) u8 memory[64] = {};
    GuestMemory guest{memory, 64};
    std::atomic<bool> writing{false};
    std::atomic<bool> done{false};
    std::thread writer([&] {
        for (u32 v = 0; !done.load(std::memory_order_relaxed); v = ~v) {
            guest.write16(2, v);
            guest.write32(4, v);
            guest.write32(10, v);  // even, though not a multiple of four
            writing.store(true, std::memory_order_relaxed);
        }
    });
    while (!writing.load(std::memory_order_relaxed)) {
    }
    u32 torn_words = 0;
    u32 torn_longs = 0;
    u32 torn_halfway = 0;
    for (u32 i = 0; i < 2000000; ++i) {
        u32 word = 0;
        u32 aligned = 0;
        u32 halfway = 0;
        guest.read16(2, word);
        guest.read32(4, aligned);
        guest.read32(10, halfway);
        torn_words += word != 0 && word != 0xFFFF;
        torn_longs += aligned != 0 && aligned != 0xFFFFFFFF;
        torn_halfway += halfway != 0 && halfway != 0xFFFFFFFF;
    }
    done.store(true, std::memory_order_relaxed);
    writer.join();
    CHECK_EQ(torn_words, 0u);
    CHECK_EQ(torn_longs, 0u);
    CHECK_EQ(torn_halfway, 0u);
}

void accesses_stop_at_the_end_of_memory() {
    u8 memory[64] = {};
    GuestMemory guest{memory, 64};
    u32 value = 0;
    CHECK(guest.read8(63, value));
    CHECK(!guest.read8(64, value));
    CHECK(!guest.read32(62, value));
    CHECK(guest.read16(62, value));
}

void ranges_are_checked_without_wrapping() {
    u8 memory[64] = {};
    GuestMemory guest{memory, 64};
    CHECK(!guest.range_ok(0xFFFFFFFEu, 4));
    CHECK(guest.range_ok(0, 64));
    CHECK(!guest.range_ok(0, 65));
    CHECK(guest.range_ok(64, 0));
}

void user_stack_pointer_is_its_own_register() {
    CpuState cpu{};
    CHECK_EQ(cpu.usp, 0u);
    cpu.a[7] = 0x8000;
    cpu.usp = 0x4000;
    CHECK_EQ(cpu.a[7], 0x8000u);
    CHECK(&cpu.usp != &cpu.a[7]);
    CHECK(reinterpret_cast<const u8*>(&cpu.usp) >= reinterpret_cast<const u8*>(cpu.a + 8) ||
          reinterpret_cast<const u8*>(&cpu.usp + 1) <= reinterpret_cast<const u8*>(cpu.a));
}

void exit_reasons_have_names() {
    static_assert(exit_reason_name(ExitReason::BusError)[0] == 'B');
    CHECK(std::string_view(exit_reason_name(ExitReason::None)) == "None");
    CHECK(std::string_view(exit_reason_name(ExitReason::Budget)) == "Budget");
    CHECK(std::string_view(exit_reason_name(ExitReason::AddressError)) == "AddressError");
    CHECK(std::string_view(exit_reason_name(ExitReason::Unimplemented)) == "Unimplemented");
    CHECK(std::string_view(exit_reason_name(ExitReason::Break)) == "Break");
    CHECK(std::string_view(exit_reason_name(static_cast<ExitReason>(99))) == "?");
}

void only_chip_ram_and_the_custom_registers_are_on_the_chip_bus() {
    CHECK(!on_chip_bus(0x407));
    CHECK(on_chip_bus(0x408));
    CHECK(on_chip_bus(0x9FFFFF));
    CHECK(!on_chip_bus(0xBFE001));
    CHECK(on_chip_bus(0xDFF180));
    CHECK(!on_chip_bus(0xF80000));
    CHECK(on_chip_bus(0x1000000));
    CHECK(on_chip_bus(kChipBytes - 1));
    CHECK(!on_chip_bus(kChipBytes));
}

}

int main() {
    reads_are_big_endian();
    writes_are_big_endian();
    misaligned_accesses_fail_without_touching_anything();
    longs_at_any_even_address_are_big_endian();
    another_thread_never_sees_half_a_word_or_long();
    accesses_stop_at_the_end_of_memory();
    ranges_are_checked_without_wrapping();
    user_stack_pointer_is_its_own_register();
    exit_reasons_have_names();
    only_chip_ram_and_the_custom_registers_are_on_the_chip_bus();
    return check::finish("test_m68k_cpu");
}
