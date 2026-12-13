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


#include "libs/display_modes.hpp"
#include "check.hpp"

#include <initializer_list>
#include <cstring>

using namespace hombre;
using namespace hombre::display_modes;

namespace {

constexpr u64 kMiB = 1024 * 1024;
constexpr u32 kAmigaModes = 54;

void amiga_modes_unchanged() {
    configure_hombre(0, 0, 0);
    CHECK_EQ(count(), kAmigaModes);
    CHECK_EQ(at(0).id, 0u);
    CHECK(std::strcmp(at(0).name, "NTSC:Low Res") == 0);
    CHECK(!at(0).deep);
    CHECK(!is_hombre(0x29004));
}

void hombre_modes_listed_after_amiga() {
    configure_hombre(1280, 800, 512 * kMiB);
    CHECK_EQ(count(), kAmigaModes + 60);
    // Each size is listed once, up to 24 bits deep; the depth a screen
    // asks for picks its format.
    const Mode& listed = at(kAmigaModes);
    CHECK_EQ(listed.id, hombre_id(0, kAnyDepth));
    CHECK_EQ(listed.width, 800u);
    CHECK_EQ(listed.height, 600u);
    CHECK_EQ(listed.max_depth, 24u);
    CHECK(listed.deep);
    CHECK(listed.listed);
    CHECK(listed.any_depth);
    CHECK(std::strcmp(listed.name, "HOMBRE:800x600 (4:3)") == 0);
    CHECK_EQ(listed.flags, kIsForeign | kIsWb);
    // The modes of one format each follow it, known but not listed.
    const Mode& first = at(kAmigaModes + 1);
    CHECK_EQ(first.id, kHombreMonitorId);
    CHECK_EQ(first.width, 800u);
    CHECK_EQ(first.height, 600u);
    CHECK_EQ(first.max_depth, 8u);
    CHECK(first.deep);
    CHECK(first.square);
    CHECK(!first.listed);
    CHECK(!first.any_depth);
    CHECK(first.pixfmt == PixFmt::Lut8);
    CHECK(std::strcmp(first.name, "HOMBRE:800x600 8bit") == 0);
    CHECK_EQ(first.flags, kIsForeign | kIsWb);

    const u32 id1080 = kHombreMonitorId | (12u << 4) | 2u;
    const Mode* fhd = find(id1080);
    CHECK(fhd != nullptr);
    CHECK_EQ(fhd->width, 1920u);
    CHECK_EQ(fhd->height, 1080u);
    CHECK_EQ(fhd->max_depth, 24u);
    CHECK(fhd->pixfmt == PixFmt::Argb32);
    CHECK(std::strcmp(fhd->name, "HOMBRE:1920x1080 24bit") == 0);
    CHECK(is_hombre(id1080));
    const Mode* hd16 = find(kHombreMonitorId | (9u << 4) | 1u);
    CHECK(hd16 != nullptr);
    CHECK_EQ(hd16->width, 1280u);
    CHECK_EQ(hd16->height, 720u);
    CHECK(hd16->pixfmt == PixFmt::Rgb16);
    CHECK_EQ(hd16->max_depth, 16u);
    configure_hombre(0, 0, 0);
}

void native_mode_added_for_unlisted_size() {
    configure_hombre(1920, 1080, 512 * kMiB);
    CHECK_EQ(count(), kAmigaModes + 60);
    configure_hombre(1360, 768, 512 * kMiB);
    CHECK_EQ(count(), kAmigaModes + 64);
    CHECK(find(hombre_id(15, kAnyDepth)) != nullptr);
    const Mode* native = find(kHombreMonitorId | (15u << 4) | 2u);
    CHECK(native != nullptr);
    CHECK_EQ(native->width, 1360u);
    CHECK_EQ(native->height, 768u);
    CHECK(std::strcmp(native->name, "HOMBRE:1360x768 24bit") == 0);
    configure_hombre(0, 0, 0);
}

void large_modes_dropped_when_fast_is_small() {
    // A quarter of 64 MiB is 16 MiB: 3840x2160 at 4 bytes is 33 MB.
    configure_hombre(1280, 800, 64 * kMiB);
    CHECK(find(kHombreMonitorId | (14u << 4) | 2u) == nullptr);
    CHECK(find(kHombreMonitorId | (14u << 4) | 0u) != nullptr);
    CHECK(find(kHombreMonitorId | (12u << 4) | 2u) != nullptr);
    // The listed 4K mode goes only as deep as the formats that fit.
    const Mode* uhd = find(hombre_id(14, kAnyDepth));
    CHECK(uhd != nullptr);
    CHECK_EQ(uhd->max_depth, 16u);
    CHECK_EQ(resolve(hombre_id(14, kAnyDepth), 24), hombre_id(14, 1));
    configure_hombre(0, 0, 0);
}

// A listed mode's name carries its aspect ratio; a size near a common one,
// as 1366x768, takes that one.
void listed_names_carry_the_aspect_ratio() {
    configure_hombre(1360, 768, 512 * kMiB);
    const struct {
        u32 size;
        const char* name;
    } names[] = {{0, "HOMBRE:800x600 (4:3)"},     {3, "HOMBRE:1280x1024 (5:4)"},
                 {4, "HOMBRE:1280x800 (16:10)"},  {10, "HOMBRE:1366x768 (16:9)"},
                 {12, "HOMBRE:1920x1080 (16:9)"}, {14, "HOMBRE:3840x2160 (16:9)"},
                 {15, "HOMBRE:1360x768 (16:9)"}};
    for (const auto& n : names) {
        const Mode* mode = find(hombre_id(n.size, kAnyDepth));
        CHECK(mode != nullptr);
        if (mode != nullptr) {
            CHECK(std::strcmp(mode->name, n.name) == 0);
        }
    }
    CHECK(std::strcmp(find(hombre_id(12, 2))->name, "HOMBRE:1920x1080 24bit") == 0);
    configure_hombre(0, 0, 0);
}

// The depth asked of a listed HOMBRE mode picks the mode of one format: up
// to 8 bits 8-bit, up to 16 bits 16-bit, deeper 24-bit. Any other mode is
// itself.
void depth_picks_the_format() {
    configure_hombre(1280, 800, 512 * kMiB);
    const u32 fhd = hombre_id(12, kAnyDepth);
    CHECK_EQ(resolve(fhd, 0), hombre_id(12, 0));
    CHECK_EQ(resolve(fhd, 1), hombre_id(12, 0));
    CHECK_EQ(resolve(fhd, 8), hombre_id(12, 0));
    CHECK_EQ(resolve(fhd, 9), hombre_id(12, 1));
    CHECK_EQ(resolve(fhd, 16), hombre_id(12, 1));
    CHECK_EQ(resolve(fhd, 17), hombre_id(12, 2));
    CHECK_EQ(resolve(fhd, 24), hombre_id(12, 2));
    CHECK_EQ(resolve(hombre_id(12, 1), 24), hombre_id(12, 1));
    CHECK_EQ(resolve(0x29004, 4), 0x29004u);
    configure_hombre(0, 0, 0);
}

// Limits the Amiga modes for one test, and lifts the limit after it.
struct LimitFor {
    explicit LimitFor(ChipLimit limit) { set_chip_limit(limit); }
    ~LimitFor() { set_chip_limit(ChipLimit::Aa); }
};

void the_chip_limit_holds_the_amiga_modes_only() {
    configure_hombre(1280, 800, 512 * kMiB);
    CHECK(count() > kAmigaModes);
    const Mode& hombre = at(kAmigaModes);
    struct Row {
        u32 id;
        u32 ocs;
        u32 ecs;
        u32 aa;
    };
    const Row rows[] = {
        {kLores, 5, 5, 8},
        {kLoresLace, 5, 5, 8},
        {kHires, 4, 4, 8},
        {kHiresLace, 4, 4, 8},
        {kSuper, 0, 2, 8},
        {kSuperLace, 0, 2, 8},
        {kHam, 6, 6, 8},
        {kHamLace, 6, 6, 8},
        {kHiresHam, 0, 0, 8},
        {kSuperHam, 0, 0, 8},
        {kExtraHalfBrite, 6, 6, 6},
        {kHiresEhb, 0, 0, 6},
        {kSuperEhb, 0, 0, 6},
        {kPalMonitorId | kLores, 5, 5, 8},
        {kPalMonitorId | kSuper, 0, 2, 8},
        {kNtscMonitorId | kHiresHam, 0, 0, 8},
    };
    for (const ChipLimit limit : {ChipLimit::Ocs, ChipLimit::Ecs, ChipLimit::Aa}) {
        const LimitFor held(limit);
        for (const Row& row : rows) {
            const Mode* mode = find(row.id);
            CHECK(mode != nullptr);
            if (mode == nullptr) {
                continue;
            }
            const u32 wanted = limit == ChipLimit::Ocs   ? row.ocs
                               : limit == ChipLimit::Ecs ? row.ecs
                                                         : row.aa;
            CHECK_EQ(depth_limit(*mode), wanted);
            CHECK(available(*mode) == (wanted != 0));
        }
        CHECK_EQ(depth_limit(hombre), static_cast<u32>(hombre.max_depth));
        CHECK_EQ(property_flags(hombre), hombre.flags);
    }
    {
        const LimitFor held(ChipLimit::Ecs);
        CHECK_EQ(property_flags(*find(kHiresLace)), kIsWb | kIsLace);
        CHECK_EQ(property_flags(*find(kPalMonitorId | kLores)), kIsWb | kIsPal);
    }
    CHECK_EQ(property_flags(*find(kHiresLace)), kIsAa | kIsWb | kIsLace);
    configure_hombre(0, 0, 0);
}

}

// The listed HOMBRE mode of width by height.
u32 find_size(u32 width, u32 height) {
    for (u32 i = 0; i < count(); ++i) {
        const Mode& mode = at(i);
        if (mode.listed && is_hombre(mode.id) && mode.width == width && mode.height == height) {
            return mode.id;
        }
    }
    return 0;
}

void a_picture_beside_a_hombre_screen_takes_a_mode_holding_it() {
    configure_hombre(1280, 800, 512 * kMiB);
    CHECK_EQ(hombre_holding(kDefaultMonitorId | kHiresLace, 640, 480), ~u32{0});

    // The smallest size that holds the picture, in the screen's format.
    const u32 wb = resolve(find_size(1280, 800), 24);
    const Mode* mode = find(hombre_holding(wb, 640, 480));
    CHECK(mode != nullptr);
    CHECK_EQ(mode->width, 800u);
    CHECK_EQ(mode->height, 600u);
    CHECK_EQ(mode->id & 0xFu, wb & 0xFu);

    const Mode* between = find(hombre_holding(wb, 700, 500));
    CHECK(between != nullptr && between->width >= 700 && between->height >= 500);

    // A picture no mode holds takes the largest.
    const Mode* largest = find(hombre_holding(wb, 30000, 30000));
    CHECK(largest != nullptr && largest->deep);
    configure_hombre(0, 0, 0);
}

int main() {
    amiga_modes_unchanged();
    a_picture_beside_a_hombre_screen_takes_a_mode_holding_it();
    hombre_modes_listed_after_amiga();
    native_mode_added_for_unlisted_size();
    large_modes_dropped_when_fast_is_small();
    depth_picks_the_format();
    listed_names_carry_the_aspect_ratio();
    the_chip_limit_holds_the_amiga_modes_only();
    return check::finish("test_display_modes");
}
