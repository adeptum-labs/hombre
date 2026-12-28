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

// Public screens as programs see them through intuition.library: their list
// and names, the default one, and the windows and locks that visit them.

#include "gfx_rig.hpp"

#include <initializer_list>
#include <string>
#include <utility>

using namespace hombre;
using namespace hombre::ndk;
using hombre::m68k::ExitReason;
using gfx_test::Base;
using gfx_test::GfxRig;
using gfx_test::kData;

namespace {

using Tags = std::initializer_list<std::pair<u32, u32>>;

constexpr u32 TAG_DONE = 0;
constexpr u32 TAG_MORE = 2;

constexpr u32 kTagList = kData;
constexpr u32 kNewWindow = kData + 0x200;
constexpr u32 kName = kData + 0x300;
constexpr u32 kBuffer = kData + 0x500;
constexpr u32 kErrorCode = kData + 0x700;

// The machine with the Workbench's screen open.
struct Rig : GfxRig {
    u32 workbench = 0;

    Rig() {
        workbench = open_screen({});
        CHECK(workbench != 0);
        intuition.set_default_screen(workbench);
    }

    u32 lib(u32 lvo) { return result(Base::Intuition, lvo); }

    u32 tag_list(Tags items) {
        tags(kTagList, items);
        put32(kTagList + static_cast<u32>(items.size()) * 8, TAG_DONE);
        return kTagList;
    }

    // A screen of 320x200 in four colours with the tags given as well.
    u32 open_screen(Tags items) {
        put32(kErrorCode, 0xFFFFFFFF);
        const u32 more = tag_list(items);
        const u32 all = tags(kTagList + 0x100, {{SA_Width, 320}, {SA_Height, 200},
                                                {SA_Depth, 2}, {SA_ErrorCode, kErrorCode},
                                                {TAG_MORE, more}});
        cpu().a[0] = 0;
        cpu().a[1] = all;
        return lib(intuition_lvo::OpenScreenTagList);
    }

    u32 close_screen(u32 screen) {
        cpu().a[0] = screen;
        return lib(intuition_lvo::CloseScreen);
    }

    u32 screen_flags(u32 screen) const { return get16(screen + sc_Flags); }
};

void a_screen_tells_its_type() {
    Rig r;
    CHECK_EQ(r.screen_flags(r.workbench), WBENCHSCREEN | SHOWTITLE);
    const u32 custom = r.open_screen({});
    CHECK_EQ(r.screen_flags(custom), CUSTOMSCREEN | SHOWTITLE);
    const u32 untitled = r.open_screen({{SA_ShowTitle, 0}});
    CHECK_EQ(r.screen_flags(untitled), CUSTOMSCREEN);
    // Only a name makes a screen public, whatever type SA_Type asks for.
    const u32 unnamed = r.open_screen({{SA_Type, PUBLICSCREEN}});
    CHECK_EQ(r.screen_flags(unnamed), CUSTOMSCREEN | SHOWTITLE);
}

}

int main() {
    a_screen_tells_its_type();
    return check::finish("test_public_screens");
}