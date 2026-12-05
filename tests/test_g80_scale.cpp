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
#include "gfx/g80/g80_scale.hpp"

using namespace hombre;
using namespace hombre::gfx::g80;

namespace {

i64 floor_shift(i64 value, u32 bits) {
    if (value >= 0) {
        return value >> bits;
    }
    return -(((-value) + (i64{1} << bits) - 1) >> bits);
}

u32 reference(u32 source, u32 box, u32 j) {
    return static_cast<u32>((u64{j} * source) / box);
}

u64 expected_step(ScaleConvention convention, u32 source, u32 box) {
    if (convention == ScaleConvention::Center) {
        return 2 * (((u64{source} << 19) + box - 1) / box);
    }
    return ((u64{source} << 20) + box - 1) / box;
}

void check_plan(ScaleConvention convention, u32 source, u32 box, u32 first, u32 count) {
    const ScalePlan plan = plan_scaled_blit(convention, source, box, first, count);
    CHECK(plan.valid);
    CHECK(plan.count > 0);
    const u64 step = expected_step(convention, source, box);
    u32 covered = 0;
    u32 expected_first = first;
    for (u32 i = 0; i < plan.count; ++i) {
        const ScaleTile& tile = plan.tiles[i];
        CHECK_EQ(tile.first, expected_first);
        CHECK(tile.count > 0);
        CHECK(tile.count <= count - covered);
        CHECK_EQ(tile.du, step);
        const i64 src32 = tile.src * 4096;
        const i64 du32 = static_cast<i64>(tile.du) * 4096;
        for (u32 k = 0; k < tile.count; ++k) {
            const u32 want = reference(source, box, tile.first + k);
            i64 at = tile.src + i64{k} * static_cast<i64>(tile.du);
            i64 at32 = src32 + i64{k} * du32;
            if (convention == ScaleConvention::Center) {
                at += static_cast<i64>(tile.du) / 2;
                at32 += du32 / 2;
            }
            CHECK_EQ(static_cast<u32>(floor_shift(at, 20)), want);
            CHECK_EQ(static_cast<u32>(floor_shift(at32, 32)), want);
        }
        covered += tile.count;
        expected_first += tile.count;
    }
    CHECK_EQ(covered, count);
}

void every_ratio_and_start() {
    for (u32 source = 1; source <= 64; ++source) {
        for (u32 box = 1; box <= 64; ++box) {
            for (u32 first = 0; first < box; ++first) {
                check_plan(ScaleConvention::Center, source, box, first, box - first);
                check_plan(ScaleConvention::Corner, source, box, first, box - first);
            }
        }
    }
}

void large_samples() {
    struct Pair {
        u32 source;
        u32 box;
    };
    const Pair pairs[] = {{1, 8192},   {8192, 1},   {8191, 8192}, {8192, 8191},
                          {640, 1913}, {1913, 640}, {3, 7},       {7, 3},
                          {5, 13},     {13, 5},     {1, 9},       {9, 1},
                          {2, 8192},   {8192, 2},   {4096, 8192}, {8192, 4096}};
    for (const Pair& pair : pairs) {
        const u32 starts[] = {0, pair.box / 2, pair.box - 1};
        for (u32 first : starts) {
            check_plan(ScaleConvention::Center, pair.source, pair.box, first,
                       pair.box - first);
            check_plan(ScaleConvention::Corner, pair.source, pair.box, first,
                       pair.box - first);
            if (first != 0) {
                check_plan(ScaleConvention::Center, pair.source, pair.box, first, 1);
                check_plan(ScaleConvention::Corner, pair.source, pair.box, first, 1);
            }
        }
    }
}

void fixed_point_split() {
    u32 fraction = 0;
    u32 integer = 0;
    split_fixed(0, fraction, integer);
    CHECK_EQ(fraction, 0u);
    CHECK_EQ(integer, 0u);
    split_fixed(i64{1} << 32, fraction, integer);
    CHECK_EQ(fraction, 0u);
    CHECK_EQ(integer, 1u);
    split_fixed(-(i64{1} << 32), fraction, integer);
    CHECK_EQ(fraction, 0u);
    CHECK_EQ(integer, 0xffffffffu);

    const ScalePlan plan = plan_scaled_blit(ScaleConvention::Center, 1, 2, 0, 2);
    CHECK(plan.valid);
    CHECK_EQ(plan.count, 1u);
    CHECK_EQ(plan.tiles[0].du, 524288u);
    CHECK_EQ(plan.tiles[0].src, -262144);
    split_fixed(plan.tiles[0].src * 4096, fraction, integer);
    CHECK_EQ(fraction, 0xc0000000u);
    CHECK_EQ(integer, 0xffffffffu);

    const ScalePlan center = plan_scaled_blit(ScaleConvention::Center, 1920, 1920, 0, 1920);
    CHECK(center.valid);
    CHECK_EQ(center.tiles[0].count, 273u);
    const ScalePlan corner = plan_scaled_blit(ScaleConvention::Corner, 1920, 1920, 0, 1920);
    CHECK(corner.valid);
    CHECK_EQ(corner.tiles[0].count, 546u);
}

void empty_and_refused() {
    CHECK(plan_scaled_blit(ScaleConvention::Center, 4, 4, 0, 0).valid);
    CHECK_EQ(plan_scaled_blit(ScaleConvention::Center, 4, 4, 0, 0).count, 0u);
    CHECK(!plan_scaled_blit(ScaleConvention::Center, 4, 0, 0, 1).valid);
    CHECK(!plan_scaled_blit(ScaleConvention::Center, 4, 4, 4, 1).valid);
    CHECK(!plan_scaled_blit(ScaleConvention::Center, 4, 4, 2, 3).valid);
    CHECK(!plan_scaled_blit(ScaleConvention::Center, 1, 1u << 20, 0, 1).valid);
    CHECK(!plan_scaled_blit(ScaleConvention::Corner, 1, 1u << 20, 0, 1).valid);
    CHECK(plan_scaled_blit(ScaleConvention::Center, 1, (1u << 20) - 1, 0, 1).valid);
}

}

int main() {
    every_ratio_and_start();
    large_samples();
    fixed_point_split();
    empty_and_refused();
    return check::finish("test_g80_scale");
}
