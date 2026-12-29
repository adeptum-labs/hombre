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

#include "gadtools_internal.hpp"

#include "../utility/utility.hpp"

namespace hombre {

using namespace gadtools_detail;

namespace {

// struct NewMenu and its types and flags.
constexpr u32 nm_Type = 0;
constexpr u32 nm_Label = 2;
constexpr u32 nm_CommKey = 6;
constexpr u32 nm_Flags = 10;
constexpr u32 nm_MutualExclude = 12;
constexpr u32 nm_UserData = 16;
constexpr u32 NewMenu_SIZEOF = 20;
constexpr u8 NM_END = 0;
constexpr u8 NM_TITLE = 1;
constexpr u8 NM_ITEM = 2;
constexpr u8 NM_SUB = 3;
constexpr u8 MENU_IMAGE = 0x80;
constexpr u32 NM_BARLABEL = 0xFFFFFFFF;
constexpr u16 NM_MENUDISABLED = 0x0001;
constexpr u16 NM_ITEMDISABLED = 0x0010;

// gadtools' gated functions.
constexpr FunctionDef kCreateMenusA{gadtools_lvo::CreateMenusA, "CreateMenusA",
                                    GadToolsNatives::create_menus, 2, {Reg::A0, Reg::A1}, false,
                                    0, false};
constexpr FunctionDef kLayoutMenusA{gadtools_lvo::LayoutMenusA, "LayoutMenusA",
                                    GadToolsNatives::layout_menus, 3,
                                    {Reg::A0, Reg::A1, Reg::A2}, false, 0, true};
constexpr FunctionDef kFreeMenus{gadtools_lvo::FreeMenus, "FreeMenus",
                                 GadToolsNatives::free_menus, 1, {Reg::A0}, false, 0, true};

// struct Menu, with the user data gadtools keeps after it.
constexpr u32 mu_NextMenu = 0;
constexpr u32 mu_LeftEdge = 4;
constexpr u32 mu_TopEdge = 6;
constexpr u32 mu_Width = 8;
constexpr u32 mu_Height = 10;
constexpr u32 mu_Flags = 12;
constexpr u32 mu_MenuName = 14;
constexpr u32 mu_FirstItem = 18;
constexpr u32 Menu_SIZEOF = 30;
constexpr u16 MENUENABLED = 0x0001;

// struct MenuItem, with the user data gadtools keeps after it.
constexpr u32 mi_NextItem = 0;
constexpr u32 mi_LeftEdge = 4;
constexpr u32 mi_TopEdge = 6;
constexpr u32 mi_Width = 8;
constexpr u32 mi_Height = 10;
constexpr u32 mi_Flags = 12;
constexpr u32 mi_MutualExclude = 14;
constexpr u32 mi_ItemFill = 18;
constexpr u32 mi_Command = 26;
constexpr u32 mi_SubItem = 28;
constexpr u32 MenuItem_SIZEOF = 34;
constexpr u16 CHECKIT = 0x0001;
constexpr u16 ITEMTEXT = 0x0002;
constexpr u16 COMMSEQ = 0x0004;
constexpr u16 MENUTOGGLE = 0x0008;
constexpr u16 ITEMENABLED = 0x0010;
constexpr u16 HIGHCOMP = 0x0040;
constexpr u16 CHECKED = 0x0100;

// struct IntuiText and struct Image.
constexpr u32 it_FrontPen = 0;
constexpr u32 it_DrawMode = 2;
constexpr u32 it_LeftEdge = 4;
constexpr u32 it_TopEdge = 6;
constexpr u32 it_ITextFont = 8;
constexpr u32 it_IText = 12;
constexpr u32 IntuiText_SIZEOF = 20;
constexpr u32 im_Width = 4;
constexpr u32 im_Height = 6;
constexpr u32 Image_SIZEOF = 20;

// Every menu strip gadtools makes lives in one block: its size first,
// then the structures. FreeMenus frees the block from the first Menu.
constexpr u32 kMenuBlockHeader = 8;
constexpr u32 kMenuBlockMagic = 0x474D4E55;  // "GMNU"
constexpr u32 kMaxNewMenus = 512;
constexpr u32 kItemLeading = 2;  // a text item: the font and a row of space above and below
constexpr u32 kBarItemHeight = 6;  // a separator bar
constexpr u32 kItemPadding = 8;  // columns around an item's label
constexpr u32 kTitlePadding = 8;  // columns on either side of a title's name
// Beside the two cells a shortcut takes: its key glyph and the gaps.
constexpr u32 kShortcutSpace = 16;
constexpr u32 kCheckSpace = 16;  // the column of the check marks
constexpr u32 GTMN_TextAttr = 0x80080031;

}

u32 GadToolsNatives::label_length(Bus& b, u32 label) {
    u32 n = 0;
    while (label != 0 && n < 255 && b.r8(label + n) != 0 && b.ok()) {
        ++n;
    }
    return n;
}

void GadToolsNatives::create_menus(void* ctx, Machine& m) {
    GadTools& g = of(ctx);
    const u32 menu = g.create_menus_body(m.cpu.a[0]);
    // The strip is one block, which exec alone gives back.
    if (menu != 0) {
        u32 bytes = 0;
        if (m.mem.read32(menu - kMenuBlockHeader + 4, bytes)) {
            g.exec_->claim_for_program(menu - kMenuBlockHeader, bytes);
        }
    }
    native::set_result(m, menu);
}

void GadToolsNatives::free_menus(void* ctx, Machine& m) { of(ctx).free_menus_body(m.cpu.a[0]); }

void GadTools::free_menus(u32 menu) {
    const FunctionSlot& s = slots_[slot_of(gadtools_lvo::FreeMenus)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kFreeMenus, base_, args_of<kFreeMenus>(menu)).state !=
            CallState::Refused) {
        return;
    }
    free_menus_body(menu);
}

// body of: FreeMenus free_menus
void GadTools::free_menus_body(u32 menu) {
    if (menu == 0 || machine_ == nullptr || exec_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    const u32 block = menu - kMenuBlockHeader;
    if (b.r32(block) != kMenuBlockMagic || !b.ok()) {
        LogLine().text("gadtools: FreeMenus of a strip it did not make").send();
        return;
    }
    exec_->free_mem(block, b.r32(block + 4));
}

// The width in pixels of the guest string at label in the font.
u32 GadToolsNatives::label_width(GadTools& g, Bus& b, u32 label, u32 font) {
    u8 chars[255];
    const u32 length = label_length(b, label);
    for (u32 i = 0; i < length; ++i) {
        chars[i] = static_cast<u8>(b.r8(label + i));
    }
    return b.ok() ? g.graphics_->text_width(font, chars, length) : 0;
}

// Lays out items (and their subitems) in a column below their title,
// as wide as their widest label in the font and two rows higher than
// it. An item's IntuiText names the font's TextAttr when it has one.
u32 GadToolsNatives::layout_items(GadTools& g, Bus& b, u32 first, i32 left, i32 top,
                                  const MenuFont& font) {
    u32 widest = 0;
    u32 count = 0;
    bool checks = false;
    for (u32 it = first; it != 0 && count < kMaxNewMenus && b.ok();
         it = b.r32(it + mi_NextItem), ++count) {
        const u16 flags = static_cast<u16>(b.r16(it + mi_Flags));
        u32 w = 0;
        if ((flags & ITEMTEXT) != 0) {
            const u32 fill = b.r32(it + mi_ItemFill);
            w = label_width(g, b, b.r32(fill + it_IText), font.font) + kItemPadding;
            if (font.text_attr != 0) {
                b.w32(fill + it_ITextFont, font.text_attr);
            }
        }
        if ((flags & COMMSEQ) != 0) {
            w += 2 * font.cell + kShortcutSpace;
        }
        if (b.r32(it + mi_SubItem) != 0) {
            w += 2 * font.cell;
        }
        checks = checks || (flags & CHECKIT) != 0;
        widest = w > widest ? w : widest;
    }
    // One CHECKIT item gives every item of the column room for a check
    // mark, so the labels line up.
    if (checks) {
        widest += kCheckSpace;
    }
    widest = widest < 4 * font.cell ? 4 * font.cell : widest;
    i32 y = top;
    count = 0;
    for (u32 it = first; it != 0 && count < kMaxNewMenus && b.ok();
         it = b.r32(it + mi_NextItem), ++count) {
        const u16 flags = static_cast<u16>(b.r16(it + mi_Flags));
        const u32 h = (flags & ITEMTEXT) != 0 ? font.height + kItemLeading : kBarItemHeight;
        b.w16(it + mi_LeftEdge, static_cast<u16>(left));
        b.w16(it + mi_TopEdge, static_cast<u16>(y));
        b.w16(it + mi_Width, static_cast<u16>(widest));
        b.w16(it + mi_Height, static_cast<u16>(h));
        if ((flags & ITEMTEXT) == 0) {
            const u32 image = b.r32(it + mi_ItemFill);
            b.w16(image + im_Width, static_cast<u16>(widest - 4));
            b.w16(image + im_Height, 2);
        }
        const u32 sub = b.r32(it + mi_SubItem);
        if (sub != 0) {
            layout_items(g, b, sub, static_cast<i32>(widest) - 2 * static_cast<i32>(font.cell),
                         0, font);
        }
        y += static_cast<i32>(h);
    }
    return widest;
}

// The font a strip is laid out for: the one GTMN_TextAttr names when
// it is in memory, which the caller closes, else the VisualInfo's.
GadToolsNatives::MenuFont GadToolsNatives::menu_font(GadTools& g, Bus& b, u32 vi, u32 tags,
                                                     u32& opened) {
    u32 attr = 0;
    u32 budget = tags::kMaxTagItems;
    while (const u32 item = tags::next(b, tags, budget)) {
        attr = b.r32(item) == GTMN_TextAttr ? b.r32(item + 4) : attr;
    }
    opened = attr != 0 && b.ok() ? g.graphics_->open_font(attr) : 0;
    return g.menu_font(opened != 0 ? opened : g.visual_font(b, vi),
                       opened != 0 ? attr : 0);
}

// LayoutMenusA(menu A0, vi A1, tags A2).
void GadToolsNatives::layout_menus(void* ctx, Machine& m) {
    GadTools& g = of(ctx);
    Bus b(m);
    u32 opened = 0;
    const MenuFont font = menu_font(g, b, m.cpu.a[1], m.cpu.a[2], opened);
    native::set_result(m, g.layout_strip(m.cpu.a[0], font) ? 1 : 0);
    g.graphics_->close_font(opened);
}

// LayoutMenuItemsA(first item A0, vi A1, tags A2).
void GadToolsNatives::layout_menu_items(void* ctx, Machine& m) {
    GadTools& g = of(ctx);
    Bus b(m);
    u32 opened = 0;
    const MenuFont font = menu_font(g, b, m.cpu.a[1], m.cpu.a[2], opened);
    if (m.cpu.a[0] != 0) {
        layout_items(g, b, m.cpu.a[0], 0, 0, font);
    }
    g.graphics_->close_font(opened);
    native::set_result(m, b.ok() ? 1 : 0);
}

u32 GadTools::create_menus(u32 array) {
    const FunctionSlot& s = slots_[slot_of(gadtools_lvo::CreateMenusA)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c =
            exec_->call_patched(s, kCreateMenusA, base_, args_of<kCreateMenusA>(array, 0));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return create_menus_body(array);
}

// body of: CreateMenusA create_menus
u32 GadTools::create_menus_body(u32 array) {
    if (machine_ == nullptr || exec_ == nullptr || array == 0) {
        return 0;
    }
    Bus b(*machine_);
    u32 count = 0;
    u32 bytes = kMenuBlockHeader;
    for (; count < kMaxNewMenus; ++count) {
        const u8 type = static_cast<u8>(b.r8(array + count * NewMenu_SIZEOF + nm_Type));
        if (!b.ok()) {
            return 0;
        }
        if (type == NM_END) {
            break;
        }
        const u8 kind = type & ~MENU_IMAGE;
        bytes += kind == NM_TITLE ? Menu_SIZEOF + 4
                                  : MenuItem_SIZEOF + 4 + IntuiText_SIZEOF + Image_SIZEOF;
    }
    if (count == kMaxNewMenus) {
        return 0;
    }
    const u32 block = exec_->alloc_mem(bytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (block == 0) {
        return 0;
    }
    b.w32(block, kMenuBlockMagic);
    b.w32(block + 4, bytes);
    u32 at = block + kMenuBlockHeader;
    u32 first_menu = 0;
    u32 menu = 0;
    u32 item = 0;
    u32 last_item = 0;
    u32 last_sub = 0;
    for (u32 i = 0; i < count && b.ok(); ++i) {
        const u32 nm = array + i * NewMenu_SIZEOF;
        const u8 kind = static_cast<u8>(b.r8(nm + nm_Type)) & ~MENU_IMAGE;
        const u32 label = b.r32(nm + nm_Label);
        const u32 comm = b.r32(nm + nm_CommKey);
        const u16 flags = static_cast<u16>(b.r16(nm + nm_Flags));
        const u32 exclude = b.r32(nm + nm_MutualExclude);
        const u32 user = b.r32(nm + nm_UserData);
        if (kind == NM_TITLE) {
            const u32 mu = at;
            at += Menu_SIZEOF + 4;
            b.w16(mu + mu_Flags, (flags & NM_MENUDISABLED) != 0 ? 0 : MENUENABLED);
            b.w32(mu + mu_MenuName, label);
            b.w32(mu + Menu_SIZEOF, user);
            if (menu != 0) {
                b.w32(menu + mu_NextMenu, mu);
            } else {
                first_menu = mu;
            }
            menu = mu;
            item = 0;
            last_item = 0;
            continue;
        }
        if (menu == 0 || (kind == NM_SUB && last_item == 0)) {
            continue;  // an item before any title, or a subitem before any item
        }
        const u32 mi = at;
        at += MenuItem_SIZEOF + 4;
        const u32 fill = at;
        at += IntuiText_SIZEOF + Image_SIZEOF;
        u16 item_flags = HIGHCOMP | ((flags & NM_ITEMDISABLED) != 0 ? 0 : ITEMENABLED);
        item_flags |= flags & (CHECKIT | CHECKED | MENUTOGGLE);
        if (label == NM_BARLABEL) {
            b.w32(mi + mi_ItemFill, fill + IntuiText_SIZEOF);
            item_flags &= static_cast<u16>(~ITEMENABLED);
        } else {
            item_flags |= ITEMTEXT;
            b.w8(fill + it_FrontPen, 0);
            b.w8(fill + it_DrawMode, ndk::JAM1);
            b.w16(fill + it_LeftEdge, 2);
            b.w16(fill + it_TopEdge, 1);
            b.w32(fill + it_IText, label);
            b.w32(mi + mi_ItemFill, fill);
        }
        if (comm != 0) {
            const u32 key = b.r8(comm);
            if (key != 0) {
                item_flags |= COMMSEQ;
                b.w8(mi + mi_Command, key);
            }
        }
        b.w16(mi + mi_Flags, item_flags);
        b.w32(mi + mi_MutualExclude, exclude);
        b.w32(mi + MenuItem_SIZEOF, user);
        if (kind == NM_ITEM) {
            if (item == 0) {
                b.w32(menu + mu_FirstItem, mi);
            } else {
                b.w32(item + mi_NextItem, mi);
            }
            item = mi;
            last_item = mi;
            last_sub = 0;
        } else {
            if (last_sub == 0) {
                b.w32(last_item + mi_SubItem, mi);
            } else {
                b.w32(last_sub + mi_NextItem, mi);
            }
            last_sub = mi;
        }
    }
    if (!b.ok() || first_menu == 0) {
        exec_->free_mem(block, bytes);
        return 0;
    }
    return first_menu;
}

u32 GadTools::visual_font(Bus& b, u32 vi) const {
    if (vi != 0 && (vi & 1) == 0 && b.r32(vi + vi_Magic) == kVisualInfoMagic && b.ok()) {
        return b.r32(vi + vi_Font);
    }
    return intuition_ != nullptr ? intuition_->font_of_screen(intuition_->default_screen()) : 0;
}

GadTools::MenuFont GadTools::menu_font(u32 font, u32 text_attr) const {
    const Graphics::FontMetrics cell = graphics_->font_metrics(font);
    return MenuFont{font, text_attr, static_cast<u32>(cell.y_size),
                    static_cast<u32>(cell.x_size)};
}

bool GadTools::layout_menus(u32 menu, u32 font) {
    // LayoutMenusA names the font through a VisualInfo, which a TextFont
    // of the caller's is not: such a call is Hombre's own.
    const FunctionSlot& s = slots_[slot_of(gadtools_lvo::LayoutMenusA)];
    if (font == 0 && exec_ != nullptr && exec_->patched(s)) {
        const CallResult c =
            exec_->call_patched(s, kLayoutMenusA, base_, args_of<kLayoutMenusA>(menu, 0, 0));
        if (c.state != CallState::Refused) {
            return c.d0 != 0;
        }
    }
    return layout_menus_body(menu, font);
}

// body of: LayoutMenusA layout_menus
bool GadTools::layout_menus_body(u32 menu, u32 font) {
    if (machine_ == nullptr) {
        return false;
    }
    Bus b(*machine_);
    return layout_strip(menu, menu_font(font != 0 ? font : visual_font(b, 0), 0));
}

// Lays the titles of the strip out side by side, a title's name with
// kTitlePadding columns on either side, and every item column below its
// title.
bool GadTools::layout_strip(u32 menu, const MenuFont& font) {
    if (machine_ == nullptr) {
        return false;
    }
    Bus b(*machine_);
    i32 left = 0;
    u32 count = 0;
    for (u32 mu = menu; mu != 0 && count < kMaxNewMenus && b.ok();
         mu = b.r32(mu + mu_NextMenu), ++count) {
        const u32 width =
            GadToolsNatives::label_width(*this, b, b.r32(mu + mu_MenuName), font.font) +
            2 * kTitlePadding;
        b.w16(mu + mu_LeftEdge, static_cast<u16>(left));
        b.w16(mu + mu_TopEdge, 0);
        b.w16(mu + mu_Width, static_cast<u16>(width));
        b.w16(mu + mu_Height, static_cast<u16>(font.height + kItemLeading));
        GadToolsNatives::layout_items(*this, b, b.r32(mu + mu_FirstItem), 0, 0, font);
        left += static_cast<i32>(width);
    }
    return b.ok();
}

}
