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
#include "g80/g80_evo.hpp"
#include "g80_fake.hpp"

#include <utility>
#include <vector>

using namespace hombre;
using namespace hombre::g80;
using g80_test::FakeG84;

namespace {

using Write = std::pair<u32, u32>;

bool contains_write(const FakeG84& fake, u32 offset, u32 value) {
    for (const Write& write : fake.writes()) {
        if (write.first == offset && write.second == value) {
            return true;
        }
    }
    return false;
}

void expect_writes(const FakeG84& fake, const std::vector<Write>& expected) {
    CHECK_EQ(fake.writes().size(), expected.size());
    for (u32 i = 0; i < expected.size() && i < fake.writes().size(); ++i) {
        CHECK_EQ(fake.writes()[i].first, expected[i].first);
        CHECK_EQ(fake.writes()[i].second, expected[i].second);
    }
}

}

int main() {
    {
        FakeG84 fake;
        fake.clear_writes();
        EvoCore core(fake, 0);
        CHECK_EQ(core.acquire(), Refusal::None);
        expect_writes(fake, {{0x610024, 0x00000100},
                             {0x6194e8, 0x00000002},
                             {0x610200, 0x00002b00},
                             {0x610300, 0x00000001},
                             {0x610200, 0x01000b03}});
        CHECK_EQ(fake.illegal_write(), 0u);
    }
    {
        FakeG84 fake;
        fake.handover_never = true;
        EvoCore core(fake, 0);
        CHECK_EQ(core.acquire(), Refusal::HandoverTimeout);
    }
    {
        FakeG84 fake;
        fake.acquire_stuck = true;
        EvoCore core(fake, 0);
        CHECK_EQ(core.acquire(), Refusal::AcquireTimeout);
    }
    {
        FakeG84 fake;
        fake.acquire_first_state = 0x020000;
        fake.clear_writes();
        EvoCore core(fake, 0);
        CHECK_EQ(core.acquire(), Refusal::None);
        CHECK(contains_write(fake, 0x610200, 0x00820000));
        CHECK_EQ(fake.illegal_write(), 0u);
    }
    {
        FakeG84 fake;
        fake.acquire_first_state = 0x030000;
        fake.clear_writes();
        EvoCore core(fake, 0);
        CHECK_EQ(core.acquire(), Refusal::None);
        CHECK(contains_write(fake, 0x610200, 0x00230000));
        CHECK_EQ(fake.illegal_write(), 0u);
    }
    {
        FakeG84 fake;
        EvoCore core(fake, 0);
        CHECK_EQ(core.acquire(), Refusal::None);
        fake.clear_writes();
        CHECK_EQ(core.method(0x0814, 0x039E0640), Refusal::None);
        CHECK_EQ(fake.method_assembly(0x0814), 0x039E0640u);
        expect_writes(fake, {{0x610304, 0x039E0640}, {0x610300, 0x80010815}});
        CHECK_EQ(fake.illegal_write(), 0u);
    }
    {
        FakeG84 fake;
        fake.method_never = true;
        EvoCore core(fake, 0);
        CHECK_EQ(core.method(0x0814, 0x039E0640), Refusal::MethodTimeout);
    }
    {
        FakeG84 fake;
        fake.error_on_method = 0x0814;
        EvoCore core(fake, 0);
        CHECK_EQ(core.method(0x0814, 0x039E0640), Refusal::ChannelError);
        CHECK_EQ(core.trap_address(), 0x00000050u);
        CHECK_EQ(core.trap_data(), 0x039E0640u);
        CHECK(contains_write(fake, 0x610020, 0x00010000));
        CHECK(contains_write(fake, 0x610080, 0x90000000));
        CHECK_EQ(fake.illegal_write(), 0u);
    }
    {
        FakeG84 fake;
        fake.method_never = true;
        EvoCore core(fake, 0);
        CHECK_EQ(core.method(0x0814, 0), Refusal::MethodTimeout);
        fake.method_never = false;
        fake.poke(0x610300, 0x80000000);
        CHECK_EQ(core.method(0x0814, 0), Refusal::MethodBusy);
    }
    {
        FakeG84 fake;
        fake.supervisors_always = true;
        EvoCore core(fake, 0);
        CHECK_EQ(core.acquire(), Refusal::None);
        fake.clear_writes();
        CHECK_EQ(core.update(), Refusal::None);
        CHECK_EQ(fake.peek(0x610300) & 0x80000000u, 0u);
        CHECK_EQ(core.supervisor().count, 3u);
        CHECK_EQ(core.supervisor().stages[0].stage, 1u);
        CHECK_EQ(core.supervisor().stages[1].stage, 2u);
        CHECK_EQ(core.supervisor().stages[2].stage, 3u);
        CHECK_EQ(core.supervisor().stages[0].mask, 0x000000A0u);
        CHECK_EQ(core.supervisor().stages[1].mask, 0x00000080u);
        CHECK_EQ(core.supervisor().stages[2].mask, 0x00000080u);
        CHECK(core.supervisor().modeset);
        CHECK(!core.supervisor().clock_request);
        const std::vector<Write> expected = {
            {0x610304, 0x00000000}, {0x610300, 0x80010081},
            {0x610024, 0x00000010}, {0x610030, 0x80000000},
            {0x610024, 0x00000020}, {0x610030, 0x80000000},
            {0x610024, 0x00000040}, {0x610030, 0x80000000}};
        expect_writes(fake, expected);
        for (const Write& write : fake.writes()) {
            CHECK(write.first < 0x614100 || write.first > 0x614108);
            CHECK(write.first < 0x61c000 || write.first > 0x61c008);
            CHECK(write.first != 0x610b70 && write.first != 0x610b74);
            CHECK(write.first != 0x614200);
        }
        CHECK_EQ(fake.illegal_write(), 0u);
    }
    {
        FakeG84 fake;
        fake.clear_writes();
        EvoCursor cursor(fake, 0);
        CHECK_EQ(cursor.acquire(), Refusal::None);
        CHECK(cursor.available());
        expect_writes(fake, {{0x610270, 0x00002000}, {0x610270, 0x00000001}});
        CHECK_EQ(fake.illegal_write(), 0u);
    }
    {
        FakeG84 fake;
        fake.cursor_never = true;
        EvoCursor cursor(fake, 0);
        CHECK_EQ(cursor.acquire(), Refusal::CursorChannelTimeout);
        CHECK(!cursor.available());
    }
    {
        FakeG84 fake;
        EvoCursor cursor(fake, 0);
        CHECK_EQ(cursor.acquire(), Refusal::None);
        fake.clear_writes();
        cursor.move(100, 50, 1440, 900);
        expect_writes(fake, {{0x647084, 0x00320064}, {0x647080, 0x00000000}});
        CHECK_EQ(fake.cursor_positions.size(), 1u);
        CHECK_EQ(fake.cursor_positions[0], 0x00320064u);
        cursor.move(-100, 10000, 1440, 900);
        CHECK_EQ(fake.cursor_positions.size(), 2u);
        CHECK_EQ(fake.cursor_positions[1], 0x03C3FFC1u);
        CHECK_EQ(fake.illegal_write(), 0u);
    }

    return check::finish("test_g80_evo");
}
