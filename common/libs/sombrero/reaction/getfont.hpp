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

// gadgets/getfont.gadget: a font, chosen with asl.library's font requester.
//
// The field shows the font's name, without its .font, and its size. A
// GETFONT_TextAttr without a name, or none, is read as NULL. What it gives
// is the object's own struct TextAttr; a program may write to it.
//
// GETFONT_OTagOnly and GETFONT_ScalableOnly need a requester of version 46.
// For an older one the class leaves out the fonts that have no .otag file
// itself, for either of the two. GETFONT_DoCharSet does nothing there.
//
// The attributes of later systems, from GETFONT_Dummy + 28 on, are ignored.

namespace hombre::reaction {

inline constexpr u32 GETFONT_Dummy = 0x85040000;
inline constexpr u32 GETFONT_TextAttr = GETFONT_Dummy + 1;
inline constexpr u32 GETFONT_DoFrontPen = GETFONT_Dummy + 2;
inline constexpr u32 GETFONT_DoBackPen = GETFONT_Dummy + 3;
inline constexpr u32 GETFONT_DoStyle = GETFONT_Dummy + 4;
inline constexpr u32 GETFONT_DoDrawMode = GETFONT_Dummy + 5;
inline constexpr u32 GETFONT_MinHeight = GETFONT_Dummy + 6;
inline constexpr u32 GETFONT_MaxHeight = GETFONT_Dummy + 7;
inline constexpr u32 GETFONT_FixedWidthOnly = GETFONT_Dummy + 8;
inline constexpr u32 GETFONT_TitleText = GETFONT_Dummy + 9;
inline constexpr u32 GETFONT_Height = GETFONT_Dummy + 10;
inline constexpr u32 GETFONT_Width = GETFONT_Dummy + 11;
inline constexpr u32 GETFONT_LeftEdge = GETFONT_Dummy + 12;
inline constexpr u32 GETFONT_TopEdge = GETFONT_Dummy + 13;
inline constexpr u32 GETFONT_FrontPen = GETFONT_Dummy + 14;
inline constexpr u32 GETFONT_BackPen = GETFONT_Dummy + 15;
inline constexpr u32 GETFONT_DrawMode = GETFONT_Dummy + 16;
inline constexpr u32 GETFONT_MaxFrontPen = GETFONT_Dummy + 17;
inline constexpr u32 GETFONT_MaxBackPen = GETFONT_Dummy + 18;
inline constexpr u32 GETFONT_ModeList = GETFONT_Dummy + 19;
inline constexpr u32 GETFONT_FrontPens = GETFONT_Dummy + 20;
inline constexpr u32 GETFONT_BackPens = GETFONT_Dummy + 21;
inline constexpr u32 GETFONT_SoftStyle = GETFONT_Dummy + 22;
inline constexpr u32 GETFONT_SampleText = GETFONT_Dummy + 23;
inline constexpr u32 GETFONT_DoCharSet = GETFONT_Dummy + 24;
inline constexpr u32 GETFONT_CharSet = GETFONT_Dummy + 25;
inline constexpr u32 GETFONT_OTagOnly = GETFONT_Dummy + 26;
inline constexpr u32 GETFONT_ScalableOnly = GETFONT_Dummy + 27;

inline constexpr u32 GFONT_REQUEST = 0x600001;

class GetFont : public RequesterGadget {
public:
    static constexpr const char* kLeaf = "getfont.gadget";

    // helper: sets Hombre up
    constexpr GetFont() : RequesterGadget(kKind) {}
    // helper: sets Hombre up
    bool init(const Host&);

    u32 GETFONT_GetClass();  // gate: GETFONT_GetClass

private:
    static const Item kItems[];
    static const Kind kKind;

    static void get_class_vector(void* ctx, m68k::Machine& m);
    u32 get_class_body() const { return class_ptr(); }
    // The hook of a requester that cannot leave out fonts itself: whether
    // the font in A1 has an outline.
    static u32 filter(void* ctx, u32 hook, u32 requester, u32 font);

    bool take(native::Bus& b, u32 row, u32 data, Value& to) override;
    u32 value_of(u32 object, u32 row, bool asked) override;
    Chars label(u32 object) override;
    void prepare(u32 object, u32 requester, Request&) override;
    u32 chosen(u32 object, u32 requester, u16 version) override;
};

}
