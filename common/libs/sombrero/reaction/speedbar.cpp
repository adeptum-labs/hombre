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

#include "speedbar.hpp"

#include "../../graphics/graphics.hpp"
#include "../../intuition/intuition.hpp"
#include "bevel.hpp"
#include "input.hpp"

#include <algorithm>
#include <iterator>

namespace hombre::reaction {

using namespace ndk;
using native::Bus;
using sombrero::Edges;
using sombrero::Role;

namespace {

constexpr u32 kAllocNodeLvo = 36;
constexpr u32 kFreeNodeLvo = 42;
constexpr u32 kSetNodeLvo = 48;
constexpr u32 kGetNodeLvo = 54;

// A node: struct Node, then what is the library's own.
constexpr u32 kMagicAt = 16;
constexpr u32 kUserAt = 20;
constexpr u32 kImageAt = 24;
constexpr u32 kSelImageAt = 28;
constexpr u32 kHelpAt = 32;
constexpr u32 kTextAt = 36;
constexpr u32 kHintAt = 40;
constexpr u32 kNumberAt = 44;
constexpr u32 kGroupAt = 48;
constexpr u32 kSpacingAt = 52;
constexpr u32 kHighlightAt = 54;
constexpr u32 kLeftAt = 56;
constexpr u32 kTopAt = 58;
constexpr u32 kWidthAt = 60;
constexpr u32 kHeightAt = 62;
constexpr u32 kFlagsAt = 64;
constexpr u32 kNodeBytes = 68;
constexpr u32 kNodeMagic = 0x53424E31;

constexpr u32 kEnabled = 1;
constexpr u32 kToggle = 2;
constexpr u32 kSelected = 4;
constexpr u32 kDisabled = 8;
constexpr u32 kSpacer = 16;
constexpr u32 kSeparator = 32;
constexpr u32 kDrawnPressed = 64;  // as the display has it

constexpr u32 kDetached = 0xFFFFFFFF;
constexpr u32 kNoGroup = 0xFFFFFFFF;
constexpr u32 kNoSlot = 0xFFFFFFFF;
constexpr u32 kKeepTitle = 0xFFFFFFFF;
constexpr i32 kArrow = 12;
constexpr i32 kGapLength = 8;
constexpr i32 kMostLength = 1 << 30;
constexpr Rect kNothing{0, 0, -1, -1};

bool empty(const Rect& r) { return r.x1 < r.x0 || r.y1 < r.y0; }

bool holds(const Rect& r, i32 x, i32 y) {
    return x >= r.x0 && x <= r.x1 && y >= r.y0 && y <= r.y1;
}

// Calls with(node) for each of the library's nodes in the list, until it
// returns false. Nothing with does may run a program's code.
template <typename F>
void each_node(Bus& b, u32 list, F with) {
    ListLoop loop;
    for (u32 node = list != 0 ? b.r32(list + LH_HEAD) : 0; node != 0 && b.ok();) {
        const u32 next = b.r32(node);
        if (next == 0 || loop.met(node)) {
            return;
        }
        if ((node & 1) == 0 && b.r32(node + kMagicAt) == kNodeMagic && !with(node)) {
            return;
        }
        node = next;
    }
}

bool holds_node(Bus& b, u32 list, u32 wanted) {
    bool found = false;
    each_node(b, list, [&](u32 node) {
        found = node == wanted;
        return !found;
    });
    return found;
}

void put_flag(Bus& b, u32 node, u32 flag, bool on) {
    const u32 flags = b.r16(node + kFlagsAt);
    b.w16(node + kFlagsAt, on ? flags | flag : flags & ~flag);
}

// What a long attribute of a node is kept in, 0 for the others.
u32 long_at(u32 tag) {
    switch (tag) {
    case SBNA_UserData:
        return kUserAt;
    case SBNA_Image:
        return kImageAt;
    case SBNA_SelImage:
        return kSelImageAt;
    case SBNA_Help:
        return kHelpAt;
    case SBNA_Text:
        return kTextAt;
    case SBNA_HintInfo:
    case GA_GadgetHelpText:
        return kHintAt;
    case SBNA_MXGroup:
        return kGroupAt;
    default:
        return 0;
    }
}

u32 word_at(u32 tag) {
    switch (tag) {
    case SBNA_Left:
        return kLeftAt;
    case SBNA_Top:
        return kTopAt;
    case SBNA_Width:
        return kWidthAt;
    case SBNA_Height:
        return kHeightAt;
    case SBNA_Spacing:
        return kSpacingAt;
    case SBNA_Highlight:
        return kHighlightAt;
    default:
        return 0;
    }
}

u32 flag_of(u32 tag) {
    switch (tag) {
    case SBNA_Enabled:
        return kEnabled;
    case SBNA_Toggle:
        return kToggle;
    case SBNA_Selected:
        return kSelected;
    case SBNA_Disabled:
        return kDisabled;
    case SBNA_Spacer:
        return kSpacer;
    case SBNA_Separator:
        return kSeparator;
    default:
        return 0;
    }
}

}

bool SpeedBar::init(const Host& host) {
    static constexpr ClassDef kClasses[] = {{kLeaf, "gadgetclass", 0, dispatch}};
    static constexpr NativeVector kFunctions[] = {
        {get_class_vector, "SPEEDBAR_GetClass"},
        {alloc_node_vector, "AllocSpeedButtonNodeA"},
        {free_node_vector, "FreeSpeedButtonNode"},
        {set_node_vector, "SetSpeedButtonNodeAttrsA"},
        {get_node_vector, "GetSpeedButtonNodeAttrsA"},
    };
    records_.clear();
    return offer(host, kLeaf, "gadgets/", kClasses, std::size(kClasses), kFunctions,
                 std::size(kFunctions));
}

// --- the library's functions ------------------------------------------------------

void SpeedBar::get_class_vector(void* ctx, m68k::Machine& m) {
    native::set_result(m, owner<SpeedBar>(ctx).get_class_body());
}

void SpeedBar::alloc_node_vector(void* ctx, m68k::Machine& m) {
    native::set_result(m, owner<SpeedBar>(ctx).alloc_node_body(m.cpu.d[0], m.cpu.a[0]));
}

void SpeedBar::free_node_vector(void* ctx, m68k::Machine& m) {
    owner<SpeedBar>(ctx).free_node_body(m.cpu.a[0]);
}

void SpeedBar::set_node_vector(void* ctx, m68k::Machine& m) {
    owner<SpeedBar>(ctx).set_node_body(m.cpu.a[0], m.cpu.a[1]);
}

void SpeedBar::get_node_vector(void* ctx, m68k::Machine& m) {
    owner<SpeedBar>(ctx).get_node_body(m.cpu.a[0], m.cpu.a[1]);
}

u32 SpeedBar::SPEEDBAR_GetClass() {
    static constexpr FunctionDef kDef{kGetClassLvo, "SPEEDBAR_GetClass", get_class_vector, 0,
                                      {},           false,               0,                true};
    u32 result = 0;
    return patched(kDef, {}, result) ? result : get_class_body();
}

u32 SpeedBar::AllocSpeedButtonNodeA(u32 number, u32 tags) {
    static constexpr FunctionDef kDef{kAllocNodeLvo, "AllocSpeedButtonNodeA", alloc_node_vector, 2,
                                      {Reg::D0, Reg::A0}, false, 0, true};
    u32 result = 0;
    return patched(kDef, {number, tags}, result) ? result : alloc_node_body(number, tags);
}

void SpeedBar::FreeSpeedButtonNode(u32 node) {
    static constexpr FunctionDef kDef{kFreeNodeLvo, "FreeSpeedButtonNode", free_node_vector, 1,
                                      {Reg::A0}, false, 0, true};
    u32 result = 0;
    if (!patched(kDef, {node}, result)) {
        free_node_body(node);
    }
}

void SpeedBar::SetSpeedButtonNodeAttrsA(u32 node, u32 tags) {
    static constexpr FunctionDef kDef{kSetNodeLvo, "SetSpeedButtonNodeAttrsA", set_node_vector, 2,
                                      {Reg::A0, Reg::A1}, false, 0, true};
    u32 result = 0;
    if (!patched(kDef, {node, tags}, result)) {
        set_node_body(node, tags);
    }
}

void SpeedBar::GetSpeedButtonNodeAttrsA(u32 node, u32 tags) {
    static constexpr FunctionDef kDef{kGetNodeLvo, "GetSpeedButtonNodeAttrsA", get_node_vector, 2,
                                      {Reg::A0, Reg::A1}, false, 0, true};
    u32 result = 0;
    if (!patched(kDef, {node, tags}, result)) {
        get_node_body(node, tags);
    }
}

bool SpeedBar::node_ok(Bus& b, u32 node) {
    return node != 0 && (node & 1) == 0 && b.r32(node + kMagicAt) == kNodeMagic && b.ok();
}

u32 SpeedBar::alloc_node_body(u32 number, u32 tags) {
    const u32 node = exec_->alloc_mem(kNodeBytes, MEMF_PUBLIC | MEMF_CLEAR);
    if (node == 0) {
        return 0;
    }
    Bus b(*machine_);
    b.w32(node + kMagicAt, kNodeMagic);
    b.w32(node + kNumberAt, number & 0xFFFF);
    b.w8(node + LN_PRI, number & 0xFF);
    b.w32(node + kGroupAt, kNoGroup);
    b.w16(node + kHighlightAt, SBH_RECESS);
    b.w16(node + kFlagsAt, kEnabled);
    set_node_body(node, tags);
    return node;
}

void SpeedBar::free_node_body(u32 node) {
    Bus b(*machine_);
    if (node_ok(b, node)) {
        b.w32(node + kMagicAt, 0);
        exec_->free_mem(node, kNodeBytes);
    }
}

void SpeedBar::set_node_body(u32 node, u32 list) {
    Bus b(*machine_);
    if (!node_ok(b, node)) {
        return;
    }
    for (Tags t(b, list); t.next();) {
        if (const u32 at = long_at(t.tag); at != 0) {
            b.w32(node + at, t.data);
            if (t.tag == SBNA_MXGroup && t.data != kNoGroup) {
                put_flag(b, node, kToggle, true);
            }
        } else if (const u32 word = word_at(t.tag); word != 0) {
            b.w16(node + word, t.data & 0xFFFF);
        } else if (const u32 flag = flag_of(t.tag); flag != 0) {
            put_flag(b, node, flag, t.data != 0);
        } else if (t.tag == SBNA_ButtonID) {
            b.w32(node + kNumberAt, t.data & 0xFFFF);
            b.w8(node + LN_PRI, t.data & 0xFF);
        }
    }
}

void SpeedBar::get_node_body(u32 node, u32 list) {
    Bus b(*machine_);
    if (!node_ok(b, node)) {
        return;
    }
    for (Tags t(b, list); t.next();) {
        if (const u32 at = long_at(t.tag); at != 0) {
            b.w32(t.data, b.r32(node + at));
        } else if (const u32 word = word_at(t.tag); word != 0) {
            b.w32(t.data, static_cast<u32>(reaction::word(b, node + word)));
        } else if (const u32 flag = flag_of(t.tag); flag != 0) {
            b.w32(t.data, (b.r16(node + kFlagsAt) & flag) != 0 ? 1 : 0);
        } else if (t.tag == SBNA_ButtonID) {
            b.w32(t.data, b.r32(node + kNumberAt));
        }
    }
}

// --- the class ----------------------------------------------------------------------

u32 SpeedBar::dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    SpeedBar& self = owner<SpeedBar>(ctx);
    Bus b(*self.machine_);
    const u32 method = b.r32(msg);
    if (!b.ok()) {
        return 0;
    }
    Boopsi& boopsi = self.boopsi();
    switch (method) {
    case OM_NEW: {
        const u32 made = boopsi.call_super(cl, object, msg);
        if (made == 0) {
            return 0;
        }
        if (self.records_.add(made) == nullptr) {
            boopsi.dispose_object(made);
            return 0;
        }
        self.set(b, made, b.r32(msg + 4));
        return made;
    }
    case OM_SET:
    case OM_UPDATE: {
        const u32 info = b.r32(msg + 8);
        const u32 flags = b.r16(object + gg_Flags);
        u32 count = boopsi.call_super(cl, object, msg);
        const u32 own = self.set(b, object, b.r32(msg + 4));
        count += own;
        if (self.records_.find(object) == nullptr) {
            return count;
        }
        // A list taken off for a while leaves its buttons on display.
        const bool detaches =
            own == 1 && tags::data(b, SPEEDBAR_Buttons, b.r32(msg + 4), 0) == kDetached;
        if (info != 0 && !detaches && (own != 0 || b.r16(object + gg_Flags) != flags)) {
            self.update(b, object, info, GREDRAW_REDRAW);
            self.tell_place(b, object, info);
        }
        return count;
    }
    case OM_GET: {
        u32 value = 0;
        // A list that cannot be read is an empty one.
        Bus probe(*self.machine_);
        if (!self.get(probe, object, b.r32(msg + 4), value)) {
            return boopsi.call_super(cl, object, msg);
        }
        b.w32(b.r32(msg + 8), value);
        return b.ok() ? 1 : 0;
    }
    case OM_DISPOSE: {
        self.show_help(b, object, false);
        const Record* r = self.records_.find(object);
        const u32 font = r != nullptr ? r->common.font : 0;
        self.records_.remove(object);
        self.gone(object);
        if (font != 0) {
            self.graphics_->close_font(font);
        }
        return boopsi.call_super(cl, object, msg);
    }
    case GM_DOMAIN:
        self.domain(b, cl, object, msg);
        return b.ok() ? 1 : 0;
    case GM_LAYOUT:
        self.tell_place(b, object, b.r32(msg + gpi_GInfo));
        return 0;
    case GM_RENDER:
        self.render(b, object, msg);
        return 0;
    case GM_HITTEST: {
        const Record* r = self.records_.find(object);
        return r != nullptr && !r->common.read_only ? GMR_GADGETHIT : 0;
    }
    case GM_HELPTEST: {
        const u32 info = b.r32(msg + gpi_GInfo);
        const Rect box = gadget_box(b, object, info);
        const Strip strip = self.strip_now(b, object, info);
        const u32 slot = slot_at(strip, box.x0 + word(b, msg + gpht_MouseX),
                                 box.y0 + word(b, msg + gpht_MouseY));
        Record* r = self.records_.find(object);
        if (r == nullptr) {
            return 0;
        }
        r->hinted = slot != kNoSlot ? strip.slots[slot].node : 0;
        // The upper byte tells one button's help from the next one's.
        return GMR_HELPCODE | b.r16(object + gg_GadgetID) | ((slot + 1) & 0x7F) << 24;
    }
    case GM_GOACTIVE:
        return self.go_active(b, object, msg);
    case GM_HANDLEINPUT:
        return self.input(b, object, msg);
    case GM_GOINACTIVE:
        self.show_help(b, object, false);
        if (Record* r = self.records_.find(object); r != nullptr && r->held != Held::None) {
            const bool button = r->held == Held::Button;
            r->held = Held::None;
            r->node = 0;
            self.update(b, object, b.r32(msg + gpi_GInfo),
                        button ? GREDRAW_UPDATE : GREDRAW_REDRAW);
        }
        return 0;
    case GM_HANDLESCROLL:
        return self.wheel(b, object, msg);
    case SBM_SETNODEATTRS: {
        const u32 info = b.r32(msg + 4);
        const u32 node = b.r32(msg + 8);
        const Record* r = self.records_.find(object);
        if (r == nullptr || !holds_node(b, r->buttons, node)) {
            return 0;
        }
        self.set_node_body(node, b.r32(msg + 12));
        self.update(b, object, info, GREDRAW_REDRAW);
        self.tell_place(b, object, info);
        return 1;
    }
    default:
        return boopsi.call_super(cl, object, msg);
    }
}

bool SpeedBar::take(Record& r, u32 tag, u32 data) {
    const i32 number = static_cast<__INT16_TYPE__>(data & 0xFFFF);
    switch (tag) {
    case SPEEDBAR_Buttons:
        r.buttons = data != kDetached ? data : 0;
        r.held = Held::None;
        r.node = 0;
        r.hinted = 0;
        return true;
    case SPEEDBAR_Orientation:
        r.upright = data == SBORIENT_VERT;
        return true;
    case SPEEDBAR_Background:
        r.ground = data != 0 ? pen_value(data) : -1;
        return true;
    case SPEEDBAR_Window:
        r.window = data;
        return true;
    case SPEEDBAR_ScrollLeft:
        r.top -= data != 0 && r.top != 0 ? 1 : 0;
        return true;
    case SPEEDBAR_ScrollRight:
        r.top += data != 0 ? 1 : 0;
        return true;
    case SPEEDBAR_Top:
        r.top = static_cast<u32>(std::max(0, number));
        return true;
    case SPEEDBAR_BevelStyle:
        r.bevel = data;
        return true;
    case SPEEDBAR_ButtonBevelStyle:
        r.button_bevel = data;
        return true;
    case SPEEDBAR_EvenSize:
        r.even = data != 0;
        return true;
    case SPEEDBAR_Font:
        r.font = data;
        return true;
    case SPEEDBAR_ButtonType:
        r.type = data;
        return true;
    case SPEEDBAR_HorizPadding:
        r.pad_x = std::max(0, number);
        return true;
    case SPEEDBAR_VertPadding:
        r.pad_y = std::max(0, number);
        return true;
    default:
        return false;
    }
}

u32 SpeedBar::set(Bus& b, u32 object, u32 list) {
    u32 count = 0;
    for (Tags t(b, list); t.next(); ++count) {
        u32 font = open_font_for(t);
        Record* r = records_.find(object);
        if (r == nullptr) {
            break;
        }
        switch (t.tag) {
        case SPEEDBAR_OnButton:
        case SPEEDBAR_OffButton:
            each_node(b, r->buttons, [&](u32 node) {
                if (b.r32(node + kNumberAt) == (t.data & 0xFFFF)) {
                    put_flag(b, node, kEnabled, t.tag == SPEEDBAR_OnButton);
                }
                return true;
            });
            break;
        case SPEEDBAR_TopNode: {
            u32 at = 0;
            each_node(b, r->buttons, [&](u32 node) {
                if (node == t.data) {
                    r->top = at;
                    return false;
                }
                at += b.r16(node + kFlagsAt) & kEnabled;
                return true;
            });
            break;
        }
        default:
            if (!take(*r, t.tag, t.data)) {
                --count;
                r->common.set(t.tag, t.data, font);
            }
            break;
        }
        if (font != 0) {
            graphics_->close_font(font);
        }
    }
    return count;
}

bool SpeedBar::get(Bus& b, u32 object, u32 attr, u32& value) const {
    const Record* r = records_.find(object);
    if (r == nullptr) {
        return false;
    }
    switch (attr) {
    case SPEEDBAR_Buttons:
        value = r->buttons;
        return true;
    case SPEEDBAR_Orientation:
        value = r->upright ? SBORIENT_VERT : SBORIENT_HORIZ;
        return true;
    case SPEEDBAR_Background:
        value = r->ground >= 0 ? static_cast<u32>(r->ground) : 0;
        return true;
    case SPEEDBAR_Window:
        value = r->window;
        return true;
    case SPEEDBAR_Top:
        value = r->top;
        return true;
    case SPEEDBAR_Visible:
        value = r->told_shown;
        return true;
    case SPEEDBAR_Total:
        value = 0;
        each_node(b, r->buttons, [&](u32 node) {
            value += b.r16(node + kFlagsAt) & kEnabled;
            return true;
        });
        return true;
    case SPEEDBAR_TopNode: {
        u32 left = r->top;
        value = 0;
        each_node(b, r->buttons, [&](u32 node) {
            if ((b.r16(node + kFlagsAt) & kEnabled) == 0 || left-- != 0) {
                return true;
            }
            value = node;
            return false;
        });
        return true;
    }
    case SPEEDBAR_Help:
        value = r->held == Held::Button && node_ok(b, r->node) ? b.r32(r->node + kHelpAt) : 0;
        return true;
    case SPEEDBAR_BevelStyle:
        value = r->bevel;
        return true;
    case SPEEDBAR_ButtonBevelStyle:
        value = r->button_bevel;
        return true;
    case SPEEDBAR_Selected:
        value = static_cast<u32>(r->chosen);
        return true;
    case SPEEDBAR_SelectedNode:
        value = node_ok(b, r->chosen_node) ? r->chosen_node : 0;
        return true;
    case SPEEDBAR_EvenSize:
        value = r->even ? 1 : 0;
        return true;
    case SPEEDBAR_Font:
        value = r->font;
        return true;
    case SPEEDBAR_ButtonType:
        value = r->type;
        return true;
    case SPEEDBAR_HorizPadding:
        value = static_cast<u32>(r->pad_x);
        return true;
    case SPEEDBAR_VertPadding:
        value = static_cast<u32>(r->pad_y);
        return true;
    case GA_GadgetHelpText:
        value = r->hinted != 0 && holds_node(b, r->buttons, r->hinted)
                    ? b.r32(r->hinted + kHintAt)
                    : 0;
        return true;
    case GA_ReadOnly:
        value = r->common.read_only ? 1 : 0;
        return true;
    default:
        return false;
    }
}

// --- where the buttons are -----------------------------------------------------------

void SpeedBar::measure(Bus& b, const Record& r, u32 node, const sombrero::Font& font, i32& width,
                       i32& height) const {
    const u32 flags = b.r16(node + kFlagsAt);
    if ((flags & (kSpacer | kSeparator)) != 0) {
        width = kGapLength;
        height = kGapLength;
        return;
    }
    const u32 image = b.r32(node + kImageAt);
    const u32 text = b.r32(node + kTextAt);
    width = 0;
    height = 0;
    if (image != 0 && r.type != SBTYPE_TEXT) {
        width = std::max(0, word(b, image + ig_Width));
        height = std::max(0, word(b, image + ig_Height));
        if (const u32 other = b.r32(node + kSelImageAt); other != 0) {
            width = std::max(width, word(b, other + ig_Width));
            height = std::max(height, word(b, other + ig_Height));
        }
    }
    Chars chars;
    if (text != 0 && r.type != SBTYPE_IMAGE && read_text(b, text, chars)) {
        width = std::max(width, static_cast<i32>(graphics_->text_width(font.id, chars.data(),
                                                                       chars.size())));
        height += font.height;
    }
    const Edges edges = frame_edges(bevel_frame(r.button_bevel));
    width = std::min(width + edges.left + edges.right + 2 * r.pad_x, sombrero::kNoLimit);
    height = std::min(height + edges.top + edges.bottom + 2 * r.pad_y, sombrero::kNoLimit);
}

SpeedBar::Strip SpeedBar::strip_of(Bus& b, const Record& r, const Rect& box,
                                   u32 draw_info) const {
    Strip out;
    out.upright = r.upright;
    const sombrero::Font font =
        font_of(b, *graphics_, r.font != 0 ? r.font : r.common.font, draw_info);
    i32 longest = 0;
    each_node(b, r.buttons, [&](u32 node) {
        if ((b.r16(node + kFlagsAt) & kEnabled) == 0) {
            return true;
        }
        i32 width = 0;
        i32 height = 0;
        measure(b, r, node, font, width, height);
        out.thick = std::max(out.thick, r.upright ? width : height);
        const i32 length = r.upright ? height : width;
        longest = std::max(longest, length);
        return out.slots.push_back(Slot{node, 0, length});
    });
    for (Slot& slot : out.slots) {
        const u32 flags = b.r16(slot.node + kFlagsAt);
        slot.length = r.even && (flags & (kSpacer | kSeparator)) == 0 ? longest : slot.length;
        slot.at = std::min(out.length + std::max(0, word(b, slot.node + kSpacingAt)), kMostLength);
        out.length = std::min(slot.at + slot.length, kMostLength);
    }
    out.room = inside(box, bevel_frame(r.bevel));
    if (empty(out.room) || out.slots.empty()) {
        return out;
    }
    i32 room = r.upright ? height_of(out.room) : width_of(out.room);
    if (out.length > room && room >= 3 * kArrow) {
        out.less = out.room;
        out.more = out.room;
        if (r.upright) {
            out.less.y1 = out.room.y0 + kArrow - 1;
            out.more.y0 = out.room.y1 - kArrow + 1;
            out.room.y0 += kArrow;
            out.room.y1 -= kArrow;
        } else {
            out.less.x1 = out.room.x0 + kArrow - 1;
            out.more.x0 = out.room.x1 - kArrow + 1;
            out.room.x0 += kArrow;
            out.room.x1 -= kArrow;
        }
        room -= 2 * kArrow;
    }
    const u32 count = out.slots.size();
    out.last_top = count - 1;
    while (out.last_top > 0 && out.length - out.slots[out.last_top - 1].at <= room) {
        --out.last_top;
    }
    out.top = std::min(r.top, out.last_top);
    while (out.top + out.shown < count) {
        const Slot& slot = out.slots[out.top + out.shown];
        if (out.shown != 0 && slot.at + slot.length - out.slots[out.top].at > room) {
            break;
        }
        ++out.shown;
    }
    return out;
}

SpeedBar::Strip SpeedBar::strip_now(Bus& b, u32 object, u32 info) const {
    const Record* r = records_.find(object);
    return r != nullptr ? strip_of(b, *r, gadget_box(b, object, info),
                                   info != 0 ? b.r32(info + gi_DrInfo) : 0)
                        : Strip{};
}

Rect SpeedBar::place_of(const Strip& strip, u32 at) {
    const Slot& slot = strip.slots[at];
    const i32 from = slot.at - strip.slots[strip.top].at;
    Rect r = strip.room;
    if (strip.upright) {
        r.y0 += from;
        r.y1 = std::min(r.y1, r.y0 + slot.length - 1);
        r.x0 += std::max(0, (width_of(r) - strip.thick) / 2);
        r.x1 = std::min(r.x1, r.x0 + strip.thick - 1);
    } else {
        r.x0 += from;
        r.x1 = std::min(r.x1, r.x0 + slot.length - 1);
        r.y0 += std::max(0, (height_of(r) - strip.thick) / 2);
        r.y1 = std::min(r.y1, r.y0 + strip.thick - 1);
    }
    return r;
}

u32 SpeedBar::slot_at(const Strip& strip, i32 x, i32 y) {
    for (u32 i = strip.top; i < strip.top + strip.shown; ++i) {
        if (holds(place_of(strip, i), x, y)) {
            return i;
        }
    }
    return kNoSlot;
}

void SpeedBar::domain(Bus& b, u32 cl, u32 object, u32 msg) {
    Record fresh;
    const Record* r = object != cl ? records_.find(object) : nullptr;
    if (r == nullptr) {
        for (Tags t(b, b.r32(msg + gpd_Attrs)); t.next();) {
            take(fresh, t.tag, t.data);
        }
        r = &fresh;
    }
    const u32 info = b.r32(msg + gpi_GInfo);
    u32 draw_info = info != 0 ? b.r32(info + gi_DrInfo) : 0;
    if (draw_info == 0) {
        draw_info = tags::data(b, GA_DrawInfo, b.r32(msg + gpd_Attrs), 0);
    }
    const Strip strip = strip_of(b, *r, kNothing, draw_info);
    const Edges edges = frame_edges(bevel_frame(r->bevel));
    i32 longest = 0;
    for (const Slot& slot : strip.slots) {
        longest = std::max(longest, slot.length);
    }
    const u32 which = b.r32(msg + gpd_Which);
    // At its least it shows one button between the arrows.
    i32 along = which == GDOMAIN_MAXIMUM   ? sombrero::kNoLimit
                : which == GDOMAIN_NOMINAL ? strip.length
                                           : std::min(strip.length, longest + 2 * kArrow);
    i32 width = r->upright ? strip.thick : along;
    i32 height = r->upright ? along : strip.thick;
    width = std::min(width + edges.left + edges.right, sombrero::kNoLimit);
    height = std::min(height + edges.top + edges.bottom, sombrero::kNoLimit);
    b.w32(msg + gpd_Domain, 0);
    b.w16(msg + gpd_Domain + 4, static_cast<u32>(width));
    b.w16(msg + gpd_Domain + 6, static_cast<u32>(height));
}

// --- drawing -------------------------------------------------------------------------

bool SpeedBar::pressed(Bus& b, const Record& r, u32 node) {
    const u32 flags = b.r16(node + kFlagsAt);
    if (b.r16(node + kHighlightAt) == SBH_NONE) {
        return false;
    }
    return (r.held == Held::Button && r.node == node && r.over) ||
           (flags & (kToggle | kSelected)) == (kToggle | kSelected);
}

void SpeedBar::render(Bus& b, u32 object, u32 msg) {
    const Record* r = records_.find(object);
    const u32 info = b.r32(msg + gpi_GInfo);
    const u32 rp = b.r32(msg + gpr_RPort);
    const u32 draw_info = info != 0 ? b.r32(info + gi_DrInfo) : 0;
    const bool changes = b.r32(msg + gpr_Redraw) == GREDRAW_UPDATE;
    const Rect box = gadget_box(b, object, info);
    if (r == nullptr || !b.ok() || empty(box)) {
        return;
    }
    const Strip strip = strip_of(b, *r, box, draw_info);
    const u32 buttons = r->buttons;
    if (!changes) {
        Painter painter(b, *intuition_, *graphics_, rp, draw_info);
        if (!painter.ok()) {
            return;
        }
        const sombrero::Canvas& canvas = painter.canvas();
        const sombrero::Frame frame = bevel_frame(r->bevel);
        paint_fill(canvas, box,
                   r->ground >= 0 ? static_cast<u8>(r->ground) : pen_of(canvas, Role::Ground));
        paint_frame(canvas, frame, box, {}, false);
        const auto arrow = [&](const Rect& at, chrome::Arrow way, Held held, bool can) {
            if (!empty(at)) {
                paint_arrow_button(canvas, at, way, sombrero::State{r->held == held, !can, false});
            }
        };
        arrow(strip.less, strip.upright ? chrome::Arrow::Up : chrome::Arrow::Left, Held::Less,
              strip.top != 0);
        arrow(strip.more, strip.upright ? chrome::Arrow::Down : chrome::Arrow::Right, Held::More,
              strip.top != strip.last_top);
    }
    for (u32 i = strip.top; i < strip.top + strip.shown; ++i) {
        // Drawing an image may run a program's code, which may do away with
        // the bar or its buttons.
        const u32 node = strip.slots[i].node;
        r = records_.find(object);
        if (r == nullptr || r->buttons != buttons || !node_ok(b, node)) {
            return;
        }
        const bool was = (b.r16(node + kFlagsAt) & kDrawnPressed) != 0;
        if (changes && was == pressed(b, *r, node)) {
            continue;
        }
        const Rect place = place_of(strip, i);
        b.w16(node + kLeftAt, static_cast<u32>(place.x0 - box.x0));
        b.w16(node + kTopAt, static_cast<u32>(place.y0 - box.y0));
        b.w16(node + kWidthAt, static_cast<u32>(width_of(place)));
        b.w16(node + kHeightAt, static_cast<u32>(height_of(place)));
        render_button(b, object, rp, draw_info, node, place, strip.room);
    }
}

void SpeedBar::render_button(Bus& b, u32 object, u32 rp, u32 draw_info, u32 node,
                             const Rect& place, const Rect& room) {
    const Record* const found = records_.find(object);
    if (found == nullptr) {
        return;
    }
    const Record r = *found;
    const u32 flags = b.r16(node + kFlagsAt);
    const u32 highlight = b.r16(node + kHighlightAt);
    const bool down = pressed(b, r, node);
    const bool disabled =
        (flags & kDisabled) != 0 || (b.r16(object + gg_Flags) & GFLG_DISABLED) != 0;
    const sombrero::Font font =
        font_of(b, *graphics_, r.font != 0 ? r.font : r.common.font, draw_info);
    const u32 own = r.type != SBTYPE_TEXT ? b.r32(node + kImageAt) : 0;
    const u32 other = b.r32(node + kSelImageAt);
    const u32 image = down && highlight == SBH_IMAGE && other != 0 && own != 0 ? other : own;
    Chars chars;
    if (r.type != SBTYPE_IMAGE) {
        (void)read_text(b, b.r32(node + kTextAt), chars);
    }
    put_flag(b, node, kDrawnPressed, down);
    if (!b.ok() || empty(place) || (flags & kSpacer) != 0) {
        return;
    }
    const sombrero::State state{down, disabled, false};
    const bool fills = down && (highlight == SBH_BACKFILL || r.button_bevel == BVS_NONE);
    const Edges edges = frame_edges(bevel_frame(r.button_bevel));
    Rect inner = inside(place, edges);
    {
        Painter painter(b, *intuition_, *graphics_, rp, draw_info);
        if (!painter.ok()) {
            return;
        }
        const sombrero::Canvas& canvas = painter.canvas();
        if ((flags & kSeparator) != 0) {
            Rect line = place;
            if (r.upright) {
                line.y0 = line.y1 = (place.y0 + place.y1) / 2;
            } else {
                line.x0 = line.x1 = (place.x0 + place.x1) / 2;
            }
            paint_fill(canvas, line, pen_of(canvas, Role::Line));
            return;
        }
        const u8 ground =
            fills ? pen_of(canvas, Role::Selected)
                  : r.ground >= 0 ? static_cast<u8>(r.ground) : pen_of(canvas, Role::Ground);
        const bool plain = r.button_bevel == BVS_NONE;
        if (plain) {
            paint_fill(canvas, place, ground);
        } else {
            paint_frame(canvas, bevel_frame(r.button_bevel), place, state, true,
                        fills ? static_cast<i32>(ground) : sombrero::kSkinFill);
        }
        if (down && highlight == SBH_RECESS && !themed(canvas)) {
            ++inner.x0;
            ++inner.x1;
            ++inner.y0;
            ++inner.y1;
        }
        if (!chars.empty()) {
            Rect line = inner;
            line.y0 = own != 0 ? line.y1 - r.pad_y - font.height + 1 : line.y0;
            paint_text(canvas, font, line, {chars.data(), chars.size(), -1},
                       sombrero::Align::Centre,
                       fills    ? pen_of(canvas, Role::SelectedText)
                       : !plain ? text_pen(canvas, state)
                                : pen_of(canvas, disabled ? Role::GhostText : Role::Text));
        }
    }
    if (image != 0) {
        const i32 bottom = chars.empty() ? inner.y1 : inner.y1 - font.height;
        const i32 x = inner.x0 + (width_of(inner) - word(b, image + ig_Width)) / 2;
        const i32 y = inner.y0 + (bottom - inner.y0 + 1 - word(b, image + ig_Height)) / 2;
        // An image wider than all the room there is would run over the bar.
        if (x >= room.x0 && x + word(b, image + ig_Width) - 1 <= room.x1) {
            intuition_->draw_image_state(rp, image, x - word(b, image + ig_LeftEdge),
                                         y - word(b, image + ig_TopEdge),
                                         disabled ? IDS_DISABLED
                                         : down   ? IDS_SELECTED
                                                  : IDS_NORMAL,
                                         draw_info);
        }
    }
    if (disabled && !ghosts_itself(image)) {
        Painter painter(b, *intuition_, *graphics_, rp, draw_info);
        if (painter.ok() && (!themed(painter.canvas()) || image != 0)) {
            paint_ghost(painter.canvas(), inner);
        }
    }
}

void SpeedBar::update(Bus& b, u32 object, u32 info, u32 how) {
    const u32 rp = info != 0 ? b.r32(info + gi_RastPort) : 0;
    if (!b.ok() || rp == 0 || !shown(object)) {
        return;
    }
    const u32 msg[] = {GM_RENDER, info, rp, how};
    boopsi().send(boopsi().class_of(object), object, msg, 4);
}

// --- input -----------------------------------------------------------------------------

void SpeedBar::tell_place(Bus& b, u32 object, u32 info) {
    Record* r = records_.find(object);
    if (r == nullptr || r->buttons == 0 || info == 0) {
        return;
    }
    const Strip strip = strip_now(b, object, info);
    const u32 total = strip.slots.size();
    r->top = strip.top;
    if (!b.ok() ||
        (r->told_top == strip.top && r->told_shown == strip.shown && r->told_total == total)) {
        return;
    }
    r->told_top = strip.top;
    r->told_shown = strip.shown;
    r->told_total = total;
    const u32 pairs[] = {GA_ID,           b.r16(object + gg_GadgetID),
                         SPEEDBAR_Top,    strip.top,
                         SPEEDBAR_Visible, strip.shown,
                         SPEEDBAR_Total,  total};
    boopsi().notify_attrs(object, pairs, 4, info, 0);
}

void SpeedBar::scroll(Bus& b, u32 object, u32 info, i64 top) {
    const Strip strip = strip_now(b, object, info);
    Record* r = records_.find(object);
    const u32 to = static_cast<u32>(std::clamp<i64>(top, 0, strip.last_top));
    if (r == nullptr || strip.slots.empty() || to == strip.top) {
        return;
    }
    r->top = to;
    update(b, object, info, GREDRAW_REDRAW);
    tell_place(b, object, info);
}

void SpeedBar::show_help(Bus& b, u32 object, bool on) {
    Record* r = records_.find(object);
    if (r == nullptr) {
        return;
    }
    if (on) {
        const u32 help = node_ok(b, r->node) ? b.r32(r->node + kHelpAt) : 0;
        if (help == 0 || r->titled != 0 || !intuition_->window_open(r->window)) {
            return;
        }
        const u32 window = r->window;
        r->titled = window;
        r->title = b.r32(window + wd_Title);
        intuition_->set_window_titles(window, help, kKeepTitle, false);
    } else if (r->titled != 0) {
        const u32 window = r->titled;
        r->titled = 0;
        intuition_->set_window_titles(window, r->title, kKeepTitle, false);
    }
}

void SpeedBar::choose(Bus& b, u32 object, u32 info, u32 node) {
    Record* r = records_.find(object);
    const u32 flags = b.r16(node + kFlagsAt);
    if (r == nullptr) {
        return;
    }
    if ((flags & kToggle) != 0) {
        const u32 group = b.r32(node + kGroupAt);
        put_flag(b, node, kSelected, group != kNoGroup || (flags & kSelected) == 0);
        each_node(b, group != kNoGroup ? r->buttons : 0, [&](u32 other) {
            if (other != node && b.r32(other + kGroupAt) == group) {
                put_flag(b, other, kSelected, false);
            }
            return true;
        });
    }
    r->chosen = static_cast<i32>(b.r32(node + kNumberAt));
    r->chosen_node = node;
    r->held = Held::None;
    r->node = 0;
    const u32 number = static_cast<u32>(r->chosen);
    update(b, object, info, GREDRAW_UPDATE);
    const u32 pairs[] = {GA_ID,             b.r16(object + gg_GadgetID),
                         SPEEDBAR_Selected, number,
                         SPEEDBAR_SelectedNode, node};
    if (records_.find(object) != nullptr && b.ok()) {
        boopsi().notify_attrs(object, pairs, 3, info, 0);
    }
}

u32 SpeedBar::go_active(Bus& b, u32 object, u32 msg) {
    const Input in(b, msg);
    const Rect box = gadget_box(b, object, in.info);
    const Strip strip = strip_now(b, object, in.info);
    Record* r = records_.find(object);
    if (r == nullptr || in.event == 0 || r->common.read_only || !b.ok() ||
        (b.r16(object + gg_Flags) & GFLG_DISABLED) != 0) {
        return GMR_NOREUSE;
    }
    const i32 x = box.x0 + in.x;
    const i32 y = box.y0 + in.y;
    r->ticks = 0;
    if (holds(strip.less, x, y) || holds(strip.more, x, y)) {
        const bool less = holds(strip.less, x, y);
        r->held = less ? Held::Less : Held::More;
        update(b, object, in.info, GREDRAW_REDRAW);
        scroll(b, object, in.info, i64{strip.top} + (less ? -1 : 1));
        return GMR_MEACTIVE;
    }
    if ((in.qualifier & kShiftKeys) != 0 && strip.last_top != 0) {
        r->held = Held::Drag;
        r->grab = r->upright ? y : x;
        r->grab_top = strip.top;
        return GMR_MEACTIVE;
    }
    const u32 slot = slot_at(strip, x, y);
    if (slot == kNoSlot ||
        (b.r16(strip.slots[slot].node + kFlagsAt) & (kDisabled | kSpacer | kSeparator)) != 0) {
        return GMR_NOREUSE;
    }
    r->held = Held::Button;
    r->node = strip.slots[slot].node;
    r->over = true;
    show_help(b, object, true);
    update(b, object, in.info, GREDRAW_UPDATE);
    return GMR_MEACTIVE;
}

u32 SpeedBar::input(Bus& b, u32 object, u32 msg) {
    const Input in(b, msg);
    const Rect box = gadget_box(b, object, in.info);
    const Strip strip = strip_now(b, object, in.info);
    Record* r = records_.find(object);
    if (r == nullptr || !b.ok() || r->held == Held::None) {
        return GMR_NOREUSE;
    }
    const i32 x = box.x0 + in.x;
    const i32 y = box.y0 + in.y;
    if (in.tick()) {
        if (r->held == Held::Less || r->held == Held::More) {
            const bool less = r->held == Held::Less;
            if (++r->ticks > kTicksBeforeRepeat && holds(less ? strip.less : strip.more, x, y)) {
                scroll(b, object, in.info, i64{strip.top} + (less ? -1 : 1));
            }
        }
        return GMR_MEACTIVE;
    }
    if (!in.pointer()) {
        return GMR_MEACTIVE;
    }
    if (in.code == IECODE_RBUTTON) {
        return GMR_NOREUSE;
    }
    if (r->held == Held::Drag && r->grab_top < strip.slots.size()) {
        // The buttons come along with the pointer.
        const i64 wanted = i64{strip.slots[r->grab_top].at} - ((r->upright ? y : x) - r->grab);
        u32 top = 0;
        while (top < strip.last_top && strip.slots[top].at + strip.slots[top].length / 2 < wanted) {
            ++top;
        }
        scroll(b, object, in.info, top);
        return in.released() ? GMR_NOREUSE : GMR_MEACTIVE;
    }
    if (r->held == Held::Button) {
        const u32 slot = slot_at(strip, x, y);
        const bool over = slot != kNoSlot && strip.slots[slot].node == r->node;
        if (over != r->over) {
            r->over = over;
            update(b, object, in.info, GREDRAW_UPDATE);
            r = records_.find(object);
        }
        if (in.released() && over && r != nullptr && holds_node(b, r->buttons, r->node)) {
            const u32 number = b.r32(r->node + kNumberAt);
            choose(b, object, in.info, r->node);
            b.w32(b.r32(msg + gpi_Termination), number & 0xFFFF);
            return GMR_NOREUSE | GMR_VERIFY;
        }
    }
    return in.released() ? GMR_NOREUSE : GMR_MEACTIVE;
}

u32 SpeedBar::wheel(Bus& b, u32 object, u32 msg) {
    const Input in(b, msg);
    const Strip strip = strip_now(b, object, in.info);
    const i32 turn = in.wheel_down() != 0 ? in.wheel_down() : in.wheel_right();
    if (strip.last_top == 0 || turn == 0 || !b.ok()) {
        return GMR_REUSE;
    }
    scroll(b, object, in.info, i64{strip.top} + turn);
    return GMR_NOREUSE;
}

}
