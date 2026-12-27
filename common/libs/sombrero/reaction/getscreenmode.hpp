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

#pragma once

#include "requester_gadget.hpp"

// gadgets/getscreenmode.gadget: a screen mode, chosen with asl.library's
// screen mode requester.
//
// The field shows the mode's name: that of GETSCREENMODE_CustomSMList, else
// graphics.library's. A mode without a name is shown by its number.
//
// GETSCREENMODE_AutoScroll can be read too, though it need not be.

namespace hombre::reaction {

inline constexpr u32 GETSCREENMODE_Dummy = 0x85041000;
inline constexpr u32 GETSCREENMODE_TitleText = GETSCREENMODE_Dummy + 1;
inline constexpr u32 GETSCREENMODE_Height = GETSCREENMODE_Dummy + 2;
inline constexpr u32 GETSCREENMODE_Width = GETSCREENMODE_Dummy + 3;
inline constexpr u32 GETSCREENMODE_LeftEdge = GETSCREENMODE_Dummy + 4;
inline constexpr u32 GETSCREENMODE_TopEdge = GETSCREENMODE_Dummy + 5;
inline constexpr u32 GETSCREENMODE_DisplayID = GETSCREENMODE_Dummy + 6;
inline constexpr u32 GETSCREENMODE_DisplayWidth = GETSCREENMODE_Dummy + 7;
inline constexpr u32 GETSCREENMODE_DisplayHeight = GETSCREENMODE_Dummy + 8;
inline constexpr u32 GETSCREENMODE_DisplayDepth = GETSCREENMODE_Dummy + 9;
inline constexpr u32 GETSCREENMODE_OverscanType = GETSCREENMODE_Dummy + 10;
inline constexpr u32 GETSCREENMODE_AutoScroll = GETSCREENMODE_Dummy + 11;
inline constexpr u32 GETSCREENMODE_InfoOpened = GETSCREENMODE_Dummy + 12;
inline constexpr u32 GETSCREENMODE_InfoLeftEdge = GETSCREENMODE_Dummy + 13;
inline constexpr u32 GETSCREENMODE_InfoTopEdge = GETSCREENMODE_Dummy + 14;
inline constexpr u32 GETSCREENMODE_DoWidth = GETSCREENMODE_Dummy + 15;
inline constexpr u32 GETSCREENMODE_DoHeight = GETSCREENMODE_Dummy + 16;
inline constexpr u32 GETSCREENMODE_DoDepth = GETSCREENMODE_Dummy + 17;
inline constexpr u32 GETSCREENMODE_DoOverscanType = GETSCREENMODE_Dummy + 18;
inline constexpr u32 GETSCREENMODE_DoAutoScroll = GETSCREENMODE_Dummy + 19;
inline constexpr u32 GETSCREENMODE_PropertyFlags = GETSCREENMODE_Dummy + 20;
inline constexpr u32 GETSCREENMODE_PropertyMask = GETSCREENMODE_Dummy + 21;
inline constexpr u32 GETSCREENMODE_MinWidth = GETSCREENMODE_Dummy + 22;
inline constexpr u32 GETSCREENMODE_MaxWidth = GETSCREENMODE_Dummy + 23;
inline constexpr u32 GETSCREENMODE_MinHeight = GETSCREENMODE_Dummy + 24;
inline constexpr u32 GETSCREENMODE_MaxHeight = GETSCREENMODE_Dummy + 25;
inline constexpr u32 GETSCREENMODE_MinDepth = GETSCREENMODE_Dummy + 26;
inline constexpr u32 GETSCREENMODE_MaxDepth = GETSCREENMODE_Dummy + 27;
inline constexpr u32 GETSCREENMODE_FilterFunc = GETSCREENMODE_Dummy + 28;
inline constexpr u32 GETSCREENMODE_CustomSMList = GETSCREENMODE_Dummy + 29;

inline constexpr u32 GSM_REQUEST = 0x610001;

class GetScreenMode : public RequesterGadget {
public:
    static constexpr const char* kLeaf = "getscreenmode.gadget";

    // helper: sets Hombre up
    constexpr GetScreenMode() : RequesterGadget(kKind) {}
    // helper: sets Hombre up
    bool init(const Host&);

    u32 GETSCREENMODE_GetClass();  // gate: GETSCREENMODE_GetClass

private:
    static const Item kItems[];
    static const Kind kKind;

    static void get_class_vector(void* ctx, m68k::Machine& m);
    u32 get_class_body() const { return class_ptr(); }

    Chars label(u32 object) override;
};

}
