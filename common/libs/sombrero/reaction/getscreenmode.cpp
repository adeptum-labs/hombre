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

#include "getscreenmode.hpp"

#include "../../graphics/graphics_lvo.hpp"
#include "library_use.hpp"

#include <iterator>

namespace hombre::reaction {

using namespace ndk;
using native::Bus;

namespace {

constexpr u32 ASL_ScreenModeRequest = 2;
constexpr u32 ASLSM_Dummy = 0x80080000;
constexpr u32 OSCAN_TEXT = 1;
constexpr u32 DIPF_IS_WB = 0x20;

constexpr u32 kGraphicsVersion = 36;
constexpr u32 DTAG_NAME = 0x80003000;
constexpr u32 nif_Name = 16;        // struct NameInfo
constexpr u32 NameInfo_SIZEOF = 56;
constexpr u32 dm_DisplayID = 18;    // struct DisplayMode, in its DimensionInfo

constexpr u32 row_of(u32 attr) { return attr - GETSCREENMODE_Dummy; }

}

constexpr RequesterGadget::Item GetScreenMode::kItems[] = {
    {},
    {kText, ASLSM_Dummy + 1},                          // TitleText
    {kPlace | kGet, ASLSM_Dummy + 6, ~0u, 32, 2},      // Height
    {kPlace | kGet, ASLSM_Dummy + 5, ~0u, 30, 2},      // Width
    {kPlace | kGet, ASLSM_Dummy + 3, ~0u, 26, 2},      // LeftEdge
    {kPlace | kGet, ASLSM_Dummy + 4, ~0u, 28, 2},      // TopEdge
    {kGet | kNotify, ASLSM_Dummy + 100, 0, 0, 4},      // DisplayID
    {kGet | kNotify, ASLSM_Dummy + 101, 640, 4, 4},    // DisplayWidth
    {kGet | kNotify, ASLSM_Dummy + 102, 200, 8, 4},    // DisplayHeight
    {kGet | kNotify, ASLSM_Dummy + 103, 2, 12, 2},     // DisplayDepth
    {kGet | kNotify, ASLSM_Dummy + 104, OSCAN_TEXT, 14, 2},   // OverscanType
    {kSwitch | kGet | kNotify, ASLSM_Dummy + 105, 1, 16, 2},  // AutoScroll
    {kSwitch, ASLSM_Dummy + 106, 0, 34, 2},            // InfoOpened
    {kPlace | kGet, ASLSM_Dummy + 107, 30, 36, 2},     // InfoLeftEdge
    {kPlace | kGet, ASLSM_Dummy + 108, 20, 38, 2},     // InfoTopEdge
    {kSwitch, ASLSM_Dummy + 109},                      // DoWidth
    {kSwitch, ASLSM_Dummy + 110},                      // DoHeight
    {kSwitch, ASLSM_Dummy + 111},                      // DoDepth
    {kSwitch, ASLSM_Dummy + 112},                      // DoOverscanType
    {kSwitch, ASLSM_Dummy + 113},                      // DoAutoScroll
    {kNumber, ASLSM_Dummy + 114, DIPF_IS_WB},          // PropertyFlags
    {kNumber, ASLSM_Dummy + 115, DIPF_IS_WB},          // PropertyMask
    {kNumber, ASLSM_Dummy + 116, 16},                  // MinWidth
    {kNumber, ASLSM_Dummy + 117, 16368},               // MaxWidth
    {kNumber, ASLSM_Dummy + 118, 16},                  // MinHeight
    {kNumber, ASLSM_Dummy + 119, 16368},               // MaxHeight
    {kNumber, ASLSM_Dummy + 120, 1},                   // MinDepth
    {kNumber, ASLSM_Dummy + 121, 24},                  // MaxDepth
    {kPointer, ASLSM_Dummy + 122},                     // FilterFunc
    {kPointer, ASLSM_Dummy + 123},                     // CustomSMList
};

constexpr RequesterGadget::Kind GetScreenMode::kKind{GETSCREENMODE_Dummy,   kItems,
                                                     std::size(kItems),     GSM_REQUEST,
                                                     ASL_ScreenModeRequest, BAG_POPSCREEN};

bool GetScreenMode::init(const Host& host) {
    static constexpr ClassDef kClasses[] = {{kLeaf, "gadgetclass", 0, dispatch}};
    static constexpr NativeVector kFunctions[] = {{get_class_vector, "GETSCREENMODE_GetClass"}};
    start();
    return offer(host, kLeaf, "gadgets/", kClasses, std::size(kClasses), kFunctions,
                 std::size(kFunctions));
}

void GetScreenMode::get_class_vector(void* ctx, m68k::Machine& m) {
    native::set_result(m, owner<GetScreenMode>(ctx).get_class_body());
}

u32 GetScreenMode::GETSCREENMODE_GetClass() {
    static constexpr FunctionDef kDef{
        kGetClassLvo, "GETSCREENMODE_GetClass", get_class_vector, 0, {}, false, 0, true};
    u32 result = 0;
    return patched(kDef, {}, result) ? result : get_class_body();
}

Chars GetScreenMode::label(u32 object) {
    const Record* r = records_.find(object);
    if (r == nullptr) {
        return {};
    }
    const u32 id = r->values[row_of(GETSCREENMODE_DisplayID)].number;
    const u32 list = r->values[row_of(GETSCREENMODE_CustomSMList)].number;
    Bus b(*machine_);
    Chars name;
    ListLoop loop;
    for (u32 node = list != 0 ? b.r32(list) : 0; node != 0 && !loop.met(node);) {
        const u32 next = b.r32(node);
        if (next == 0 || !b.ok()) {
            break;
        }
        if (b.r32(node + dm_DisplayID) == id && read_text(b, b.r32(node + LN_NAME), name) &&
            !name.empty()) {
            return name;
        }
        node = next;
    }
    const u32 buffer = exec_->alloc_vec(NameInfo_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    if (buffer == 0) {
        return {};
    }
    Bus own(*machine_);
    const LibraryUse graphics(*exec_, "graphics.library", kGraphicsVersion);
    if (graphics.call(graphics_lvo::GetDisplayInfoData,
                      {.d = {NameInfo_SIZEOF, DTAG_NAME, id}, .a = {0, buffer}}) > nif_Name) {
        (void)read_text(own, buffer + nif_Name, name);
    }
    exec_->free_vec(buffer);
    if (name.empty()) {
        u8 digits[10] = {'0', 'x'};
        for (u32 i = 0; i < 8; ++i) {
            digits[2 + i] = static_cast<u8>("0123456789ABCDEF"[id >> (28 - i * 4) & 15]);
        }
        (void)name.copy(digits, sizeof digits);
    }
    return name;
}

}
