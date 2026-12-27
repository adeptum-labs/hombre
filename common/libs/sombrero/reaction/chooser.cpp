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

#include "chooser.hpp"

#include "../../graphics/graphics.hpp"
#include "../../input_device/input_device.hpp"
#include "../../intuition/intuition.hpp"
#include "../core/choice.hpp"
#include "layout.hpp"
#include "reaction_ndk.hpp"

#include <algorithm>
#include <iterator>

namespace hombre::reaction {

using namespace ndk;
using native::Bus;
using sombrero::Align;
using sombrero::Canvas;
using sombrero::Edges;
using sombrero::Frame;
using sombrero::kNoRow;
using sombrero::Popup;
using sombrero::Shared;

namespace {

constexpr u32 kAllocNodeLvo = 36;
constexpr u32 kFreeNodeLvo = 42;
constexpr u32 kSetNodeLvo = 48;
constexpr u32 kGetNodeLvo = 54;
constexpr u32 kShowLvo = 60;
constexpr u32 kHideLvo = 66;

constexpr i32 kLeastWidth = 36;
constexpr i32 kLeastHeight = 10;
constexpr i32 kImageGap = 4;
// What of a popup's width is not its rows': as Popup has it.
constexpr i32 kListPad = 6;
// A press let go this soon and this near leaves the list open.
constexpr u64 kClickUs = 400000;
constexpr i32 kClickRoom = 4;

bool disabled(Bus& b, u32 object) { return (b.r16(object + gg_Flags) & GFLG_DISABLED) != 0; }

Align align_of(u32 justification) {
    return justification == CHJ_CENTER  ? Align::Centre
           : justification == CHJ_RIGHT ? Align::End
                                        : Align::Start;
}

}

bool Chooser::init(const Host& host) {
    static constexpr ClassDef kClasses[] = {{kLeaf, "gadgetclass", 0, dispatch}};
    static constexpr NativeVector kFunctions[] = {
        {get_class_vector, "CHOOSER_GetClass"}, {alloc_vector, "AllocChooserNodeA"},
        {free_vector, "FreeChooserNode"},       {set_vector, "SetChooserNodeAttrsA"},
        {get_vector, "GetChooserNodeAttrsA"},   {show_vector, "ShowChooser"},
        {hide_vector, "HideChooser"}};
    records_.clear();
    covers_ = [](void* ctx, u32 object) {
        const Record* r = owner<Chooser>(ctx).records_.find(object);
        return r != nullptr && !r->hidden;
    };
    return offer(host, kLeaf, "gadgets/", kClasses, std::size(kClasses), kFunctions,
                 std::size(kFunctions));
}

// --- its functions --------------------------------------------------------------

void Chooser::get_class_vector(void* ctx, m68k::Machine& m) {
    native::set_result(m, owner<Chooser>(ctx).get_class_body());
}

void Chooser::alloc_vector(void* ctx, m68k::Machine& m) {
    native::set_result(m, make_node(m, *owner<Chooser>(ctx).exec_, kChooserNode, 0, m.cpu.a[0]));
}

void Chooser::free_vector(void* ctx, m68k::Machine& m) {
    free_node(m, *owner<Chooser>(ctx).exec_, kChooserNode, m.cpu.a[0]);
}

void Chooser::set_vector(void* ctx, m68k::Machine& m) {
    set_node(m, *owner<Chooser>(ctx).exec_, kChooserNode, m.cpu.a[0], m.cpu.a[1]);
}

void Chooser::get_vector(void*, m68k::Machine& m) {
    get_node(m, kChooserNode, m.cpu.a[0], m.cpu.a[1]);
}

void Chooser::show_vector(void* ctx, m68k::Machine& m) {
    native::set_result(m, owner<Chooser>(ctx).show_body(m.cpu.a[0], m.cpu.a[1], m.cpu.d[0],
                                                        m.cpu.d[1])
                              ? 1
                              : 0);
}

void Chooser::hide_vector(void* ctx, m68k::Machine& m) {
    owner<Chooser>(ctx).hide_body(m.cpu.a[0]);
}

u32 Chooser::CHOOSER_GetClass() {
    static constexpr FunctionDef kDef{kGetClassLvo, "CHOOSER_GetClass", get_class_vector, 0,
                                      {},           false,              0,                true};
    u32 result = 0;
    return patched(kDef, {}, result) ? result : get_class_body();
}

u32 Chooser::AllocChooserNodeA(u32 tags) {
    static constexpr FunctionDef kDef{kAllocNodeLvo, "AllocChooserNodeA", alloc_vector, 1,
                                      {Reg::A0}, false, 0, true};
    u32 result = 0;
    return patched(kDef, {tags}, result) ? result
                                         : make_node(*machine_, *exec_, kChooserNode, 0, tags);
}

void Chooser::FreeChooserNode(u32 node) {
    static constexpr FunctionDef kDef{kFreeNodeLvo, "FreeChooserNode", free_vector, 1,
                                      {Reg::A0}, false, 0, true};
    u32 result = 0;
    if (!patched(kDef, {node}, result)) {
        free_node(*machine_, *exec_, kChooserNode, node);
    }
}

void Chooser::SetChooserNodeAttrsA(u32 node, u32 tags) {
    static constexpr FunctionDef kDef{kSetNodeLvo, "SetChooserNodeAttrsA", set_vector, 2,
                                      {Reg::A0, Reg::A1}, false, 0, true};
    u32 result = 0;
    if (!patched(kDef, {node, tags}, result)) {
        set_node(*machine_, *exec_, kChooserNode, node, tags);
    }
}

void Chooser::GetChooserNodeAttrsA(u32 node, u32 tags) {
    static constexpr FunctionDef kDef{kGetNodeLvo, "GetChooserNodeAttrsA", get_vector, 2,
                                      {Reg::A0, Reg::A1}, false, 0, true};
    u32 result = 0;
    if (!patched(kDef, {node, tags}, result)) {
        get_node(*machine_, kChooserNode, node, tags);
    }
}

bool Chooser::ShowChooser(u32 object, u32 window, u32 x, u32 y) {
    static constexpr FunctionDef kDef{kShowLvo, "ShowChooser", show_vector, 4,
                                      {Reg::A0, Reg::A1, Reg::D0, Reg::D1}, false, 0, true};
    u32 result = 0;
    return patched(kDef, {object, window, x, y}, result) ? result != 0
                                                         : show_body(object, window, x, y);
}

bool Chooser::show_body(u32 object, u32 window, u32 x, u32 y) {
    Record* r = records_.find(object);
    if (r == nullptr || !intuition_->window_open(window)) {
        return false;
    }
    r->open_next = true;
    r->placed = true;
    r->x = static_cast<__INT16_TYPE__>(x);
    r->y = static_cast<__INT16_TYPE__>(y);
    u32 root = object;
    while (const u32 above = layout_->container(root)) {
        root = above;
    }
    const bool active = root != object
                            ? layout_->ActivateLayoutGadget(root, window, 0, object)
                            : intuition_->activate_string(object, window);
    r = records_.find(object);
    if (r != nullptr) {
        r->open_next = r->placed = false;
    }
    return active && r != nullptr && r->menu;
}

void Chooser::HideChooser(u32 object, u32 window) {
    static constexpr FunctionDef kDef{kHideLvo, "HideChooser", hide_vector, 2,
                                      {Reg::A0, Reg::A1}, false, 0, true};
    u32 result = 0;
    if (!patched(kDef, {object, window}, result)) {
        hide_body(object);
    }
}

void Chooser::hide_body(u32 object) {
    if (Record* r = records_.find(object); r != nullptr) {
        r->done = r->active;
        close_list(object);
    }
}

u32 Chooser::list_window(u32 object) {
    const Record* r = records_.find(object);
    return r != nullptr && r->menu ? r->menu->window : 0;
}

// --- the object -------------------------------------------------------------------

u32 Chooser::dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    Chooser& self = owner<Chooser>(ctx);
    Bus b(*self.machine_);
    const u32 method = b.r32(msg);
    if (!b.ok()) {
        return 0;
    }
    Boopsi& boopsi = self.boopsi();
    if (method == OM_NEW) {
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
    if (method == GM_DOMAIN) {
        self.domain(b, cl, object, msg);
        return b.ok() ? 1 : 0;
    }
    Record* r = self.records_.find(object);
    if (r == nullptr) {
        return boopsi.call_super(cl, object, msg);
    }
    switch (method) {
    case OM_SET:
    case OM_UPDATE: {
        const u32 info = b.r32(msg + 8);
        u32 count = boopsi.call_super(cl, object, msg);
        if (self.records_.find(object) == nullptr) {
            return count;
        }
        count += self.set(b, object, b.r32(msg + 4));
        if (count != 0 && self.records_.find(object) != nullptr) {
            self.redraw(b, object, info);
        }
        return count;
    }
    case OM_GET: {
        u32 value = 0;
        if (!self.get(b, object, b.r32(msg + 4), value)) {
            return boopsi.call_super(cl, object, msg);
        }
        b.w32(b.r32(msg + 8), value);
        return b.ok() ? 1 : 0;
    }
    case OM_DISPOSE: {
        self.close_list(object);
        r = self.records_.find(object);
        const u32 font = r != nullptr ? r->common.font : 0;
        self.records_.remove(object);
        self.gone(object);
        if (font != 0) {
            self.graphics_->close_font(font);
        }
        return boopsi.call_super(cl, object, msg);
    }
    case GM_RENDER:
        self.render(b, object, msg);
        return 0;
    case GM_HITTEST:
        return r->common.read_only || r->hidden ? 0 : GMR_GADGETHIT;
    case GM_GOACTIVE:
        return self.go_active(b, object, msg);
    case GM_HANDLEINPUT:
        return self.input(b, object, msg);
    case GM_GOINACTIVE:
        r->active = r->keys = r->done = false;
        self.close_list(object);
        if (self.records_.find(object) != nullptr) {
            self.redraw(b, object, b.r32(msg + gpi_GInfo));
        }
        return 0;
    case GM_KEYTEST: {
        const u8 typed = key_fold(b.r32(msg + gpkt_VanillaKey) & 0xFF);
        return typed != 0 && (typed == r->common.key ||
                              (!r->pop_up &&
                               typed == key_text(r->title, r->common.underscore).letter()))
                   ? GMR_GADGETHIT
                   : 0;
    }
    case GM_KEYGOACTIVE: {
        if (r->common.read_only || r->hidden || disabled(b, object) || r->active) {
            return GMR_KEYACTIVE;
        }
        if (!r->pop_up) {
            // The window makes it active, and then its list opens.
            r->open_next = true;
            return 0;
        }
        const u32 event = b.r32(msg + gpi_IEvent);
        const bool back = event != 0 && (b.r16(event + ie_Qualifier) & kShiftKeys) != 0;
        const u32 next = beside(*r, r->selected, back);
        if (next == kNoRow || next == r->selected) {
            return GMR_KEYACTIVE;
        }
        (void)self.take(b, object, msg, next, 0);
        return GMR_KEYACTIVE | GMR_KEYVERIFY;
    }
    case GM_KEYGOINACTIVE:
        return 0;
    default:
        return boopsi.call_super(cl, object, msg);
    }
}

u32 Chooser::set(Bus& b, u32 object, u32 list) {
    u32 count = 0;
    for (Tags t(b, list); t.next(); ++count) {
        u32 font = open_font_for(t);
        Chars text;
        const bool title = t.tag == GA_Text || t.tag == CHOOSER_Title;
        if (title && !read_text(b, t.data, text)) {
            break;
        }
        Record* r = records_.find(object);
        if (r == nullptr) {
            break;
        }
        switch (t.tag) {
        case GA_Text:
        case CHOOSER_Title:
            r->title = std::move(text);
            break;
        case CHOOSER_PopUp:
            r->pop_up = t.data != 0;
            break;
        case CHOOSER_DropDown:
            r->pop_up = t.data != 0 ? false : r->pop_up;
            break;
        case CHOOSER_Labels:
        case CHOOSER_LabelArray: {
            const bool nodes = t.tag == CHOOSER_Labels;
            if (nodes ? r->labels.read_list(*machine_, t.data)
                      : r->labels.read_array(*machine_, t.data)) {
                r->list = nodes ? t.data : 0;
            }
            // An open list has the old rows.
            r->done = r->menu ? true : r->done;
            close_list(object);
            break;
        }
        case CHOOSER_Selected:
            r->selected = t.data & 0xFFFF;
            break;
        case CHOOSER_SelectedNode:
            for (u32 i = 0; i < r->labels.count(); ++i) {
                if (t.data != 0 && r->labels.row(i).node == t.data) {
                    r->selected = i;
                }
            }
            break;
        case CHOOSER_Width:
            r->width = static_cast<u32>(std::max<i32>(0, static_cast<__INT16_TYPE__>(t.data)));
            break;
        case CHOOSER_AutoFit:
            r->auto_fit = t.data != 0;
            break;
        case CHOOSER_MaxLabels:
            r->most = std::max(1u, t.data & 0xFFFF);
            break;
        case CHOOSER_Offset:
            r->offset = static_cast<__INT16_TYPE__>(t.data);
            break;
        case CHOOSER_Hidden:
            r->hidden = t.data != 0;
            break;
        case CHOOSER_Justification:
            r->justification = t.data & 0xFFFF;
            break;
        case CHOOSER_DeactivateOnMostRawKeys:
            r->only_moves = t.data != 0;
            break;
        default:
            if (!r->common.set(b, t, font)) {
                --count;
            }
            break;
        }
        if (font != 0) {
            graphics_->close_font(font);
        }
    }
    return count;
}

bool Chooser::get(Bus& b, u32 object, u32 attr, u32& value) {
    const Record* const found = records_.find(object);
    if (found == nullptr) {
        return false;
    }
    const Record& r = *found;
    switch (attr) {
    case GA_ReadOnly:
        value = r.common.read_only ? 1 : 0;
        return true;
    case GA_TextAttr:
        value = r.common.text_attr;
        return true;
    case CHOOSER_PopUp:
        value = r.pop_up ? 1 : 0;
        return true;
    case CHOOSER_DropDown:
        value = r.pop_up ? 0 : 1;
        return true;
    case GA_Text:
    case CHOOSER_Title:
        value = b.r32(object + gg_GadgetText);
        return true;
    case CHOOSER_Labels:
        value = r.list;
        return true;
    case CHOOSER_Selected:
        value = r.selected;
        return true;
    case CHOOSER_SelectedNode:
        value = r.selected < r.labels.count() ? r.labels.row(r.selected).node : 0;
        return true;
    case CHOOSER_Width:
        value = r.width;
        return true;
    case CHOOSER_AutoFit:
        value = r.auto_fit ? 1 : 0;
        return true;
    case CHOOSER_MaxLabels:
        value = r.most;
        return true;
    case CHOOSER_Offset:
        value = static_cast<u32>(r.offset);
        return true;
    case CHOOSER_Hidden:
        value = r.hidden ? 1 : 0;
        return true;
    case CHOOSER_Justification:
        value = r.justification;
        return true;
    default:
        return false;
    }
}

u32 Chooser::beside(const Record& r, u32 from, bool back) {
    return sombrero::next_choice(from, r.labels.count(), back,
                                 [&r](u32 row) { return r.labels.row(row).open(); });
}

// The room the images of the rows take, as the corner of a box at 0, 0.
Rect Chooser::image_size(Bus& b, const Labels& labels) {
    Rect size{0, 0, 0, 0};
    for (u32 i = 0; i < labels.count(); ++i) {
        for (const u32 image : {labels.row(i).image, labels.row(i).selected_image}) {
            if (image != 0) {
                Bus one(*machine_);
                const i32 width = word(one, image + ig_Width);
                const i32 height = word(one, image + ig_Height);
                size.x1 = one.ok() ? std::max(size.x1, width) : size.x1;
                size.y1 = one.ok() ? std::max(size.y1, height) : size.y1;
            }
        }
    }
    return b.ok() ? size : Rect{0, 0, 0, 0};
}

void Chooser::domain(Bus& b, u32 cl, u32 object, u32 msg) {
    Record r;
    if (object != cl) {
        if (const Record* found = records_.find(object); found != nullptr) {
            r = *found;
        }
    } else {
        // Asked of the class, for the attributes of one to be made.
        for (Tags t(b, b.r32(msg + gpd_Attrs)); t.next();) {
            if (t.tag == CHOOSER_Labels) {
                (void)r.labels.read_list(*machine_, t.data);
            } else if (t.tag == CHOOSER_LabelArray) {
                (void)r.labels.read_array(*machine_, t.data);
            } else if (t.tag == CHOOSER_PopUp) {
                r.pop_up = t.data != 0;
            } else if ((t.tag == CHOOSER_Title || t.tag == GA_Text) &&
                       !read_text(b, t.data, r.title)) {
                break;
            }
        }
    }
    if (r.hidden) {
        put_domain(b, msg, 0, 0, Grows::Neither);
        return;
    }
    const sombrero::Font font =
        font_of(b, *graphics_, r.common.font, domain_draw_info(b, msg));
    const Edges edges = sombrero::picker_edges();
    i32 widest = 0;
    i32 height = font.height;
    if (r.pop_up) {
        for (u32 i = 0; i < r.labels.count(); ++i) {
            const sombrero::Text text = r.labels.text(i);
            widest = std::max(widest, static_cast<i32>(graphics_->text_width(font.id, text.chars,
                                                                             text.length)));
        }
        const Rect image = image_size(b, r.labels);
        widest += image.x1 != 0 ? image.x1 + kImageGap : 0;
        height = std::max(height, image.y1);
    } else {
        widest = width_in(*graphics_, font, key_text(r.title, r.common.underscore));
    }
    // A title's button without one shows the mark alone.
    const i32 room = edges.left + edges.right;
    put_domain(b, msg,
               r.pop_up || widest != 0 ? std::max(kLeastWidth, widest + room) : room,
               std::max(kLeastHeight, height + edges.top + edges.bottom), Grows::Across);
}

void Chooser::render(Bus& b, u32 object, u32 msg) {
    const Record* const found = records_.find(object);
    if (found == nullptr) {
        return;
    }
    const Record r = *found;
    if (r.hidden) {
        return;
    }
    const u32 info = b.r32(msg + gpi_GInfo);
    const u32 rp = b.r32(msg + gpr_RPort);
    const u32 draw_info = info != 0 ? b.r32(info + gi_DrInfo) : 0;
    const Rect box = gadget_box(b, object, info);
    const sombrero::State state{r.active && r.menu, disabled(b, object), false};
    const sombrero::Font font = font_of(b, *graphics_, r.common.font, draw_info);
    if (!b.ok() || box.x0 > box.x1 || box.y0 > box.y1) {
        return;
    }
    const bool chosen = r.pop_up && r.selected < r.labels.count();
    const u32 image = !chosen             ? 0
                      : state.pressed && r.labels.row(r.selected).selected_image != 0
                          ? r.labels.row(r.selected).selected_image
                          : r.labels.row(r.selected).image;
    const Rect room = sombrero::place_picker(box).text;
    const i32 image_width = image != 0 ? word(b, image + ig_Width) + kImageGap : 0;
    const KeyText title = r.pop_up ? KeyText{} : key_text(r.title, r.common.underscore);
    const sombrero::Text text = chosen ? r.labels.text(r.selected) : title.text();
    {
        Painter painter(b, *intuition_, *graphics_, rp, draw_info);
        if (!painter.ok()) {
            return;
        }
        const Canvas& canvas = painter.canvas();
        paint_picker(canvas, box, !r.pop_up, state, r.keys && !r.menu);
        if (room.x0 + image_width <= room.x1) {
            const i32 own = chosen ? r.labels.row(r.selected).pen : -1;
            paint_text(canvas, font, inside(room, Edges{image_width, 0, 0, 0}), text,
                       align_of(r.justification),
                       own >= 0 && !state.disabled && !state.pressed ? static_cast<u8>(own)
                                                                     : text_pen(canvas, state));
        }
        if (state.disabled && !themed(canvas)) {
            paint_ghost(canvas, inside(box, Frame::Button));
        }
    }
    if (image != 0 && image_width <= width_of(room) && b.ok()) {
        intuition_->draw_image_state(
            rp, image, room.x0 - word(b, image + ig_LeftEdge),
            room.y0 + (height_of(room) - word(b, image + ig_Height)) / 2 -
                word(b, image + ig_TopEdge),
            state.disabled  ? IDS_DISABLED
            : state.pressed ? IDS_SELECTED
                            : IDS_NORMAL,
            draw_info);
    }
}

// --- the list ----------------------------------------------------------------------

sombrero::ListSource Chooser::source_of(Menu& menu) {
    sombrero::ListSource source;
    source.ctx = &menu;
    source.rows = [](void* ctx) { return static_cast<Menu*>(ctx)->labels.count(); };
    source.flags = [](void* ctx, u32 row, u32& flags) {
        const LabelRow& label = static_cast<Menu*>(ctx)->labels.row(row);
        flags = 0;
        if (label.disabled) {
            flags = sombrero::kRowDisabled;
        } else if (!label.open()) {
            flags = sombrero::kRowFixed;
        }
        return true;
    };
    source.cell = [](void* ctx, u32 row, u32, sombrero::Cell& cell) {
        const Menu& own = *static_cast<Menu*>(ctx);
        const LabelRow& label = own.labels.row(row);
        const sombrero::Text text = own.labels.text(row);
        cell.chars = text.chars;
        cell.length = text.length;
        cell.align = own.align;
        cell.indent = label.separator ? 0 : own.image_width;
        cell.pen = label.pen;
        cell.ground = label.ground;
        cell.picture = label.separator;
        return true;
    };
    source.paint_cell = [](void*, const Canvas& canvas, const Rect& box, u32, u32, bool) {
        const i32 y = (box.y0 + box.y1) / 2;
        paint_frame(canvas, Frame::LineAcross, Rect{box.x0, y, box.x1, y + 1}, {}, false);
        return true;
    };
    return source;
}

void Chooser::open_list(Bus& b, u32 object, u32 info) {
    const Record* const found = records_.find(object);
    if (found == nullptr) {
        return;
    }
    const Record r = *found;
    const u32 window = info != 0 ? b.r32(info + gi_Window) : 0;
    if (r.menu || r.labels.count() == 0 || window == 0 || !b.ok()) {
        return;
    }
    Shared<Menu> menu = Shared<Menu>::make();
    if (!menu) {
        return;
    }
    const u32 screen = b.r32(window + wd_WScreen);
    const u32 draw_info = b.r32(info + gi_DrInfo);
    const Rect images = image_size(b, r.labels);
    menu->labels = r.labels;
    menu->font = font_of(b, *graphics_, r.common.font, draw_info);
    menu->align = align_of(r.justification);
    menu->row_height = std::max(menu->font.height, images.y1) + 2;
    menu->image_width = images.x1 != 0 ? images.x1 + kImageGap : 0;
    const i32 left = word(b, window + wd_LeftEdge);
    const i32 top = word(b, window + wd_TopEdge);
    Rect at = gadget_box(b, object, info);
    if (r.placed) {
        at = Rect{r.x, r.y, r.x, r.y - 1};
    }
    at = Rect{at.x0 + left, at.y0 + top, at.x1 + left, at.y1 + top};
    Popup::Options options;
    options.row_height = menu->row_height;
    options.least_width = static_cast<i32>(r.width);
    options.most_width =
        r.auto_fit || r.placed ? 0 : std::max(width_of(at), static_cast<i32>(r.width));
    options.most_rows = r.most;
    options.over = r.pop_up && !r.placed && r.selected < r.labels.count() ? r.selected : kNoRow;
    options.screen = Rect{0, static_cast<i32>(b.r8(screen + sc_BarHeight)),
                          word(b, screen + sc_Width) - 1, word(b, screen + sc_Height) - 1};
    {
        Painter painter(b, *intuition_, *graphics_, b.r32(info + gi_RastPort), draw_info);
        if (!painter.ok() || !menu->popup.open(painter.canvas(), menu->font, source_of(*menu), at,
                                               options)) {
            return;
        }
    }
    const Rect box = menu->popup.box();
    const GuestTags tags(*machine_, *exec_,
                         {{WA_Left, static_cast<u32>(box.x0)},
                          {WA_Top, static_cast<u32>(box.y0)},
                          {WA_Width, static_cast<u32>(width_of(box))},
                          {WA_Height, static_cast<u32>(height_of(box))},
                          {WA_Flags, WFLG_BORDERLESS | WFLG_NOCAREREFRESH},
                          {WA_IDCMP, 0},
                          {WA_CustomScreen, screen}});
    menu->window =
        b.ok() && tags.list() != 0 ? intuition_->open_window(0, tags.list(), false) : 0;
    if (menu->window == 0) {
        return;
    }
    menu->popup.move_by(-box.x0, -box.y0);
    Record* now = records_.find(object);
    if (now == nullptr || now->menu || !intuition_->window_open(window)) {
        intuition_->close_window(menu->window);
        return;
    }
    now->menu = menu;
    if (now->keys && !now->pop_up) {
        (void)menu->popup.key(sombrero::ListView::Key::Home);
    }
    draw_list(b, menu);
    if (records_.find(object) != nullptr) {
        redraw(b, object, info);
    }
}

void Chooser::close_list(u32 object) {
    Record* r = records_.find(object);
    if (r == nullptr || !r->menu) {
        return;
    }
    const Shared<Menu> menu = std::exchange(r->menu, Shared<Menu>{});
    if (intuition_->window_open(menu->window)) {
        intuition_->close_window(menu->window);
    }
}

void Chooser::draw_list(Bus& b, const Shared<Menu>& menu) {
    if (!intuition_->window_open(menu->window)) {
        return;
    }
    const u32 rp = b.r32(menu->window + wd_RPort);
    const u32 draw_info = intuition_->screen_draw_info(b.r32(menu->window + wd_WScreen));
    {
        Painter painter(b, *intuition_, *graphics_, rp, draw_info);
        if (!painter.ok()) {
            return;
        }
        (void)menu->popup.paint(painter.canvas());
    }
    if (menu->image_width == 0) {
        return;
    }
    const Rect rows = menu->popup.rows_box();
    const u32 top = menu->popup.top();
    for (u32 i = 0; i < menu->popup.shown() && top + i < menu->labels.count(); ++i) {
        const LabelRow label = menu->labels.row(top + i);
        const bool lit = menu->popup.lit() == top + i;
        const u32 image = lit && label.selected_image != 0 ? label.selected_image : label.image;
        // An image may be of a program's class, which may close the list.
        if (image == 0 || label.separator || !intuition_->window_open(menu->window)) {
            continue;
        }
        const i32 y = rows.y0 + static_cast<i32>(i) * menu->row_height;
        intuition_->draw_image_state(
            rp, image, rows.x0 + kListPad - word(b, image + ig_LeftEdge),
            y + (menu->row_height - word(b, image + ig_Height)) / 2 - word(b, image + ig_TopEdge),
            label.disabled ? IDS_DISABLED
            : lit          ? IDS_SELECTED
                           : IDS_NORMAL,
            draw_info);
    }
}

bool Chooser::in_list(Bus& b, u32 object, u32 msg, i32& x, i32& y) {
    const Record* r = records_.find(object);
    const u32 info = b.r32(msg + gpi_GInfo);
    const u32 window = b.r32(info + gi_Window);
    if (!r->menu || !intuition_->window_open(r->menu->window)) {
        return false;
    }
    const u32 list = r->menu->window;
    const Rect box = gadget_box(b, object, info);
    x = word(b, msg + gpi_MouseX) + box.x0 + word(b, window + wd_LeftEdge) -
        word(b, list + wd_LeftEdge);
    y = word(b, msg + gpi_MouseY) + box.y0 + word(b, window + wd_TopEdge) -
        word(b, list + wd_TopEdge);
    return b.ok();
}

// --- input ---------------------------------------------------------------------------

u32 Chooser::go_active(Bus& b, u32 object, u32 msg) {
    Record* r = records_.find(object);
    const bool open = std::exchange(r->open_next, false);
    if (r->common.read_only || disabled(b, object) || (r->hidden && !r->placed)) {
        return GMR_NOREUSE;
    }
    const u32 info = b.r32(msg + gpi_GInfo);
    r->active = true;
    r->done = false;
    r->keys = b.r32(msg + gpi_IEvent) == 0;
    r->stays = r->keys;
    r->pressed_x = word(b, msg + gpi_MouseX);
    r->pressed_y = word(b, msg + gpi_MouseY);
    r->pressed_at = exec_->now_us();
    if (!r->keys || open) {
        open_list(b, object, info);
    } else {
        redraw(b, object, info);
    }
    r = records_.find(object);
    // Without a list there is nothing to hold the button for.
    return r != nullptr && (r->menu || (r->keys && !r->hidden)) ? GMR_MEACTIVE : GMR_NOREUSE;
}

u32 Chooser::take(Bus& b, u32 object, u32 msg, u32 row, u32 result) {
    Record* r = records_.find(object);
    // A choice that was made already is no news, an action is each time.
    if (r == nullptr || row >= r->labels.count() || !r->labels.row(row).open() ||
        (r->pop_up && row == r->selected)) {
        return result & ~GMR_VERIFY;
    }
    r->selected = row;
    const u32 info = b.r32(msg + gpi_GInfo);
    const u32 told = static_cast<u32>(static_cast<i32>(row) + r->offset);
    b.w32(b.r32(msg + gpi_Termination), row);
    if (!r->active) {
        redraw(b, object, info);
    }
    const u32 pairs[] = {GA_ID, b.r16(object + gg_GadgetID), CHOOSER_Selected, told};
    if (records_.find(object) != nullptr && b.ok()) {
        boopsi().notify_attrs(object, pairs, 2, info, 0);
    }
    return result;
}

u32 Chooser::input(Bus& b, u32 object, u32 msg) {
    const Record* r = records_.find(object);
    const u32 event = b.r32(msg + gpi_IEvent);
    const u32 kind = b.r8(event + ie_Class);
    if (!b.ok() || r->done) {
        return GMR_NOREUSE;
    }
    if (r->menu && !intuition_->window_open(r->menu->window)) {
        return GMR_NOREUSE;
    }
    switch (kind) {
    case IECLASS_RAWKEY:
        return key(b, object, msg);
    case IECLASS_RAWMOUSE:
    case IECLASS_TIMER:
        return pointer(b, object, msg);
    default:
        return GMR_MEACTIVE;
    }
}

u32 Chooser::pointer(Bus& b, u32 object, u32 msg) {
    Record* r = records_.find(object);
    const u32 event = b.r32(msg + gpi_IEvent);
    const u32 code = b.r16(event + ie_Code);
    const bool timer = b.r8(event + ie_Class) == IECLASS_TIMER;
    i32 x = 0;
    i32 y = 0;
    if (!in_list(b, object, msg, x, y)) {
        return !timer && (code == IECODE_LBUTTON || code == IECODE_RBUTTON) ? GMR_REUSE
                                                                            : GMR_MEACTIVE;
    }
    const Shared<Menu> menu = r->menu;
    Popup& popup = menu->popup;
    const Rect box = popup.box();
    const bool over = x >= box.x0 && x <= box.x1 && y >= box.y0 && y <= box.y1;
    if (timer) {
        // Beside the list it scrolls only while the button is held.
        const bool held = (b.r16(event + ie_Qualifier) & IEQUALIFIER_LEFTBUTTON) != 0;
        if (held && !r->stays && popup.scroll_on(x, y).changed) {
            draw_list(b, menu);
        }
        return GMR_MEACTIVE;
    }
    switch (code) {
    case IECODE_RBUTTON:
        return GMR_NOREUSE;
    case IECODE_LBUTTON:
        if (!over) {
            return GMR_NOREUSE;
        }
        r->stays = false;
        r->pressed_at = 0;
        break;
    case IECODE_LBUTTON | IECODE_UP_PREFIX: {
        if (r->stays) {
            return GMR_MEACTIVE;
        }
        const auto near = [](i32 now, i32 then) {
            return std::max(now, then) - std::min(now, then) <= kClickRoom;
        };
        if (r->pressed_at != 0 && near(word(b, msg + gpi_MouseX), r->pressed_x) &&
            near(word(b, msg + gpi_MouseY), r->pressed_y) &&
            exec_->now_us() - r->pressed_at <= kClickUs) {
            r->stays = true;
            return GMR_MEACTIVE;
        }
        const u32 row = popup.row_at(x, y);
        if (row != kNoRow && row == popup.lit()) {
            return take(b, object, msg, row, GMR_NOREUSE | GMR_VERIFY);
        }
        // On a row that cannot be chosen the list stays for another try.
        r->stays = row != kNoRow;
        return r->stays ? GMR_MEACTIVE : GMR_NOREUSE;
    }
    default:
        break;
    }
    if (popup.track(x, y).changed) {
        draw_list(b, menu);
    }
    return GMR_MEACTIVE;
}

u32 Chooser::key(Bus& b, u32 object, u32 msg) {
    using Key = sombrero::ListView::Key;
    Record* r = records_.find(object);
    const u32 event = b.r32(msg + gpi_IEvent);
    const u32 code = b.r16(event + ie_Code);
    const u32 qualifier = b.r16(event + ie_Qualifier);
    if ((code & IECODE_UP_PREFIX) != 0 ||
        (code >= kFirstQualifierKey && code <= kLastQualifierKey)) {
        return GMR_MEACTIVE;
    }
    if (code == kKeyEscape) {
        return GMR_NOREUSE;
    }
    if (code == kKeyTab) {
        return GMR_NOREUSE | ((qualifier & kShiftKeys) != 0 ? GMR_PREVACTIVE : GMR_NEXTACTIVE);
    }
    const Shared<Menu> menu = r->menu;
    const bool takes = code == kKeyReturn || code == kKeyEnter || code == kKeySpace;
    if (!menu) {
        if (takes || code == kKeyUp || code == kKeyDown) {
            r->stays = true;
            open_list(b, object, b.r32(msg + gpi_GInfo));
            return GMR_MEACTIVE;
        }
        return r->only_moves ? GMR_NOREUSE : GMR_MEACTIVE;
    }
    Popup& popup = menu->popup;
    if (takes) {
        return popup.lit() != kNoRow
                   ? take(b, object, msg, popup.lit(), GMR_NOREUSE | GMR_VERIFY)
                   : GMR_NOREUSE;
    }
    static constexpr struct {
        u32 code;
        Key key;
    } kMoves[] = {{kKeyUp, Key::Up},         {kKeyDown, Key::Down}, {kKeyPageUp, Key::PageUp},
                  {kKeyPageDown, Key::PageDown}, {kKeyHome, Key::Home}, {kKeyEnd, Key::End}};
    for (const auto& move : kMoves) {
        if (move.code == code) {
            if (popup.key(move.key).changed) {
                draw_list(b, menu);
            }
            return GMR_MEACTIVE;
        }
    }
    if (r->only_moves) {
        return GMR_NOREUSE;
    }
    // A letter goes round the rows that begin with it.
    u8 typed = 0;
    if (!intuition_->typed_character(static_cast<u16>(code), static_cast<u16>(qualifier), typed)) {
        return GMR_MEACTIVE;
    }
    const u32 row = sombrero::next_choice(popup.lit(), menu->labels.count(), false, [&](u32 at) {
        const sombrero::Text text = menu->labels.text(at);
        return menu->labels.row(at).open() && text.length != 0 &&
               key_fold(text.chars[0]) == key_fold(typed);
    });
    if (row != kNoRow && popup.show(row)) {
        draw_list(b, menu);
    }
    return GMR_MEACTIVE;
}

}
