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
#include "high_pool.hpp"

#include <vector>

using namespace hombre;

namespace {

constexpr u64 kMiB = 1ull << 20;

// Four blocks of fake memory at the physical addresses the runs name.
struct FakeHigh {
    std::vector<u64> blocks{0x40000000ull, 0x100000000ull, 0x100200000ull, 0x200000000ull};
    std::vector<std::vector<u8>> data =
        std::vector<std::vector<u8>>(4, std::vector<u8>(HighPool::kBlockBytes, 0xAA));

    static u8* at(void* ctx, u64 phys) {
        FakeHigh& f = *static_cast<FakeHigh*>(ctx);
        for (usize i = 0; i < f.blocks.size(); ++i) {
            if (f.blocks[i] == phys) {
                return f.data[i].data();
            }
        }
        CHECK(false);
        return nullptr;
    }
};

// One block, two adjacent ones, and a run of one block and a part.
const PhysRun kRuns[3] = {{0x40000000ull, 512}, {0x100000000ull, 1024}, {0x200000000ull, 700}};

void blocks_come_from_the_top() {
    FakeHigh fake;
    u64 table[8]{};
    HighPool pool;
    CHECK(!pool.ready());
    pool.init(kRuns, 3, table, 8, &FakeHigh::at, &fake);
    CHECK(pool.ready());
    CHECK_EQ(pool.total_blocks(), 4u);
    CHECK_EQ(pool.free_blocks(), 4u);
    CHECK_EQ(pool.take(false), 0x200000000ull);
    CHECK_EQ(pool.take(false), 0x100200000ull);
    CHECK_EQ(pool.take(false), 0x100000000ull);
    CHECK_EQ(pool.take(false), 0x40000000ull);
    CHECK_EQ(pool.take(false), 0ull);
    CHECK_EQ(pool.free_blocks(), 0u);
}

void a_block_comes_cleared_when_asked() {
    FakeHigh fake;
    u64 table[8]{};
    HighPool pool;
    pool.init(kRuns, 3, table, 8, &FakeHigh::at, &fake);
    CHECK_EQ(pool.take(false), 0x200000000ull);
    CHECK_EQ(fake.data[3][0], 0xAAu);
    CHECK_EQ(pool.take(true), 0x100200000ull);
    CHECK_EQ(fake.data[2][0], 0u);
    CHECK_EQ(fake.data[2][HighPool::kBlockBytes - 1], 0u);
}

void a_block_given_back_comes_out_next() {
    FakeHigh fake;
    u64 table[8]{};
    HighPool pool;
    pool.init(kRuns, 3, table, 8, &FakeHigh::at, &fake);
    const u64 first = pool.take(false);
    const u64 second = pool.take(false);
    pool.give(first);
    CHECK_EQ(pool.free_blocks(), 3u);
    CHECK_EQ(pool.take(false), first);
    pool.give(second);
    pool.give(first);
    CHECK_EQ(pool.free_blocks(), 4u);
    // More back than went out is ignored.
    pool.give(0x300000000ull);
    CHECK_EQ(pool.free_blocks(), 4u);
}

void the_table_bounds_the_pool() {
    FakeHigh fake;
    u64 table[2]{};
    HighPool pool;
    pool.init(kRuns, 3, table, 2, &FakeHigh::at, &fake);
    CHECK_EQ(pool.total_blocks(), 2u);
    CHECK_EQ(pool.take(false), 0x100000000ull);
}

void disks_share_an_eighth() {
    CHECK_EQ(disk_cache_share(5800 * kMiB, 1), 512 * kMiB);
    CHECK_EQ(disk_cache_share(850 * kMiB, 1), 106 * kMiB);
    CHECK_EQ(disk_cache_share(850 * kMiB, 2), 52 * kMiB);
    CHECK_EQ(disk_cache_share(100 * kMiB, 1), 0ull);
    CHECK_EQ(disk_cache_share(5800 * kMiB, 0), 0ull);
}

}  // namespace

int main() {
    blocks_come_from_the_top();
    a_block_comes_cleared_when_asked();
    a_block_given_back_comes_out_next();
    the_table_bounds_the_pool();
    disks_share_an_eighth();
    return check::finish("test_high_pool");
}
