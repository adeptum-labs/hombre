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

#include "getfont.hpp"

#include "../../dos/dos_lvo.hpp"
#include "../../dos/dos_ndk.hpp"
#include "library_use.hpp"

#include <algorithm>
#include <iterator>

namespace hombre::reaction {

using namespace ndk;
using native::Bus;

namespace {

constexpr u32 ASL_FontRequest = 1;
constexpr u32 ASLFO_Dummy = 0x80080000;
constexpr u32 ASLFO_InitialName = ASLFO_Dummy + 10;
constexpr u32 ASLFO_InitialSize = ASLFO_Dummy + 11;
constexpr u32 ASLFO_InitialStyle = ASLFO_Dummy + 12;
constexpr u32 ASLFO_InitialFlags = ASLFO_Dummy + 13;
constexpr u32 ASLFO_FilterFunc = ASLFO_Dummy + 49;
constexpr u32 kOutlineVersion = 46;
// struct FontRequester
constexpr u32 fo_Attr = 8;
constexpr u32 fo_TAttr = 32;

// struct TextAttr and TTextAttr
constexpr u32 ta_Name = 0;
constexpr u32 ta_YSize = 4;
constexpr u32 ta_Style = 6;
constexpr u32 ta_Flags = 7;
constexpr u32 tta_Tags = 8;
constexpr u32 TextAttr_SIZEOF = 8;
constexpr u32 TA_CharSet = 0x80000003;

constexpr u32 row_of(u32 attr) { return attr - GETFONT_Dummy; }

// A TextAttr's size, style and flags in a row's number.
constexpr u32 size_of(u32 number) { return number >> 16; }
constexpr u32 style_of(u32 number) { return number >> 8 & 0xFF; }
constexpr u32 flags_of(u32 number) { return number & 0xFF; }

constexpr char kSuffix[] = ".font";
constexpr u32 kSuffixLength = sizeof kSuffix - 1;

// The length of the name without its suffix.
u32 stem(const Chars& name) {
    if (name.size() < kSuffixLength) {
        return name.size();
    }
    const u32 length = name.size() - kSuffixLength;
    for (u32 i = 0; i < kSuffixLength; ++i) {
        if (key_fold(name[length + i]) != static_cast<u8>(kSuffix[i])) {
            return name.size();
        }
    }
    return length;
}

}

constexpr RequesterGadget::Item GetFont::kItems[] = {
    {},
    {kGet | kNotify},                                  // TextAttr
    {kSwitch, ASLFO_Dummy + 44},                       // DoFrontPen
    {kSwitch, ASLFO_Dummy + 45},                       // DoBackPen
    {kSwitch, ASLFO_Dummy + 46},                       // DoStyle
    {kSwitch, ASLFO_Dummy + 47},                       // DoDrawMode
    {kNumber, ASLFO_Dummy + 16, 6},                     // MinHeight
    {kNumber, ASLFO_Dummy + 17, 20},                    // MaxHeight
    {kSwitch, ASLFO_Dummy + 48},                       // FixedWidthOnly
    {kText, ASLFO_Dummy + 1},                          // TitleText
    {kPlace | kGet, ASLFO_Dummy + 6, 200, 30, 2},      // Height
    {kPlace | kGet, ASLFO_Dummy + 5, 300, 28, 2},      // Width
    {kPlace | kGet, ASLFO_Dummy + 3, 30, 24, 2},       // LeftEdge
    {kPlace | kGet, ASLFO_Dummy + 4, 20, 26, 2},       // TopEdge
    {kGet | kNotify, ASLFO_Dummy + 14, 1, 16, 1},      // FrontPen
    {kGet | kNotify, ASLFO_Dummy + 15, 0, 17, 1},      // BackPen
    {kGet | kNotify, ASLFO_Dummy + 59, 0, 18, 1},      // DrawMode
    {kNumber, ASLFO_Dummy + 66, 255},             // MaxFrontPen
    {kNumber, ASLFO_Dummy + 67, 255},             // MaxBackPen
    {kPointer, ASLFO_Dummy + 21},                      // ModeList
    {kPointer, ASLFO_Dummy + 64},                      // FrontPens
    {kPointer, ASLFO_Dummy + 65},                      // BackPens
    {kGet | kNotify},                                  // SoftStyle
    {kText, ASLFO_Dummy + 133},                        // SampleText
    {kSwitch, ASLFO_Dummy + 135},                      // DoCharSet
    {kPointer | kGet | kNotify, ASLFO_Dummy + 134},    // CharSet
    {kSwitch, ASLFO_Dummy + 136},                      // OTagOnly
    {kSwitch, ASLFO_Dummy + 137},                      // ScalableOnly
};

constexpr RequesterGadget::Kind GetFont::kKind{
    GETFONT_Dummy, kItems, std::size(kItems), GFONT_REQUEST, ASL_FontRequest, BAG_POPFONT};

bool GetFont::init(const Host& host) {
    static constexpr ClassDef kClasses[] = {{kLeaf, "gadgetclass", 0, dispatch},
                                            {"getfont.filter", "rootclass", 0, filter}};
    static constexpr NativeVector kFunctions[] = {{get_class_vector, "GETFONT_GetClass"}};
    start();
    return offer(host, kLeaf, "gadgets/", kClasses, std::size(kClasses), kFunctions,
                 std::size(kFunctions));
}

void GetFont::get_class_vector(void* ctx, m68k::Machine& m) {
    native::set_result(m, owner<GetFont>(ctx).get_class_body());
}

u32 GetFont::GETFONT_GetClass() {
    static constexpr FunctionDef kDef{kGetClassLvo, "GETFONT_GetClass", get_class_vector, 0,
                                      {},           false,              0,                true};
    u32 result = 0;
    return patched(kDef, {}, result) ? result : get_class_body();
}

bool GetFont::take(Bus& b, u32 row, u32 data, Value& to) {
    if (row != row_of(GETFONT_TextAttr)) {
        return RequesterGadget::take(b, row, data, to);
    }
    if (data != 0) {
        to.number = b.r16(data + ta_YSize) << 16 | b.r8(data + ta_Style) << 8 |
                    b.r8(data + ta_Flags);
    }
    return read_text(b, data != 0 ? b.r32(data + ta_Name) : 0, to.text);
}

u32 GetFont::value_of(u32 object, u32 row, bool asked) {
    const Record* r = records_.find(object);
    if (r == nullptr || (row != row_of(GETFONT_TextAttr) && row != row_of(GETFONT_SoftStyle))) {
        return RequesterGadget::value_of(object, row, asked);
    }
    const u32 number = r->values[row_of(GETFONT_TextAttr)].number;
    const Chars name = r->values[row_of(GETFONT_TextAttr)].text;
    if (row == row_of(GETFONT_SoftStyle)) {
        return style_of(number);
    }
    const u32 at = name.empty() ? 0 : copy_room(object, row, TextAttr_SIZEOF + name.size());
    if (at != 0) {
        Bus b(*machine_);
        b.w32(at + ta_Name, at + TextAttr_SIZEOF);
        b.w16(at + ta_YSize, size_of(number));
        b.w8(at + ta_Style, style_of(number));
        b.w8(at + ta_Flags, flags_of(number));
        write_text(b, at + TextAttr_SIZEOF, name.data(), name.size());
    }
    return at;
}

Chars GetFont::label(u32 object) {
    const Record* r = records_.find(object);
    const Chars name = r != nullptr ? r->values[row_of(GETFONT_TextAttr)].text : Chars();
    if (name.empty()) {
        return name;
    }
    const u32 length = stem(name);
    u32 size = size_of(r->values[row_of(GETFONT_TextAttr)].number);
    u8 digits[6];
    u32 first = sizeof digits;
    do {
        digits[--first] = static_cast<u8>('0' + size % 10);
        size /= 10;
    } while (size != 0);
    digits[--first] = ' ';
    Chars made;
    u8* to = nullptr;
    if (made.start(length + static_cast<u32>(sizeof digits) - first, to)) {
        std::copy(digits + first, digits + sizeof digits, std::copy_n(name.data(), length, to));
    }
    return made;
}

void GetFont::prepare(u32 object, u32, Request& to) {
    const Record* r = records_.find(object);
    if (r == nullptr) {
        return;
    }
    const bool outlines = r->values[row_of(GETFONT_OTagOnly)].number != 0 ||
                          r->values[row_of(GETFONT_ScalableOnly)].number != 0;
    const Value& font = r->values[row_of(GETFONT_TextAttr)];
    if (!font.text.empty()) {
        const u32 number = font.number;
        const u32 at = put_text(*exec_, font.text);
        to.ok = at != 0 && to.texts.push_back(at) && to.ok;
        to.add(ASLFO_InitialName, at);
        to.add(ASLFO_InitialSize, size_of(number));
        to.add(ASLFO_InitialStyle, style_of(number));
        to.add(ASLFO_InitialFlags, flags_of(number));
    }
    if (outlines && to.version < kOutlineVersion) {
        to.add(ASLFO_FilterFunc, class_ptr(1));
    }
}

u32 GetFont::filter(void* ctx, u32, u32, u32 font) {
    GetFont& self = owner<GetFont>(ctx);
    Bus b(*self.machine_);
    Chars name;
    if (!read_text(b, b.r32(font + ta_Name), name)) {
        return 0;
    }
    constexpr char kDrawer[] = "FONTS:";
    constexpr char kOutline[] = ".otag";
    Chars path;
    u8* to = nullptr;
    const u32 length = stem(name);
    if (!path.start(sizeof kDrawer - 1 + length + sizeof kOutline - 1, to)) {
        return 0;
    }
    to = std::copy_n(kDrawer, sizeof kDrawer - 1, to);
    std::copy_n(kOutline, sizeof kOutline - 1, std::copy_n(name.data(), length, to));
    const GuestText text(*self.exec_, path);
    const LibraryUse dos(*self.exec_, "dos.library");
    const u32 lock =
        text.at() != 0 ? dos.call(dos_lvo::Lock, {.d = {0, text.at(), SHARED_LOCK}}) : 0;
    if (lock != 0) {
        dos.call(dos_lvo::UnLock, {.d = {0, lock}});
    }
    return lock != 0 ? 1 : 0;
}

u32 GetFont::chosen(u32 object, u32 requester, u16 version) {
    Bus b(*machine_);
    Value font;
    if (!take(b, row_of(GETFONT_TextAttr), requester + fo_Attr, font)) {
        return 0;
    }
    const u32 tags = version >= kOutlineVersion &&
                             (b.r8(requester + fo_TAttr + ta_Style) & FSF_TAGGED) != 0
                         ? b.r32(requester + fo_TAttr + tta_Tags)
                         : 0;
    const u32 set = tags::data(b, TA_CharSet, tags, 0);
    Record* r = records_.find(object);
    if (r == nullptr || !b.ok()) {
        return 0;
    }
    Value& to = r->values[row_of(GETFONT_TextAttr)];
    to.number = font.number;
    to.text = std::move(font.text);
    if (set != 0) {
        r->values[row_of(GETFONT_CharSet)].number = set;
    }
    return 1;
}

}
