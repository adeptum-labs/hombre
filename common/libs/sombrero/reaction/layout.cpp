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

#include "layout.hpp"

#include "../../graphics/graphics.hpp"
#include "../../input_device/input_device.hpp"
#include "../../intuition/intuition.hpp"
#include "clicktab.hpp"

#include <algorithm>
#include <iterator>

namespace hombre::reaction {

using namespace ndk;
using native::Bus;
using sombrero::Align;
using sombrero::Axis;
using sombrero::Edges;
using sombrero::Extent;
using sombrero::Item;
using sombrero::LabelUse;
using sombrero::Span;

namespace lvo = layout_lvo;

namespace {

constexpr i32 kSpacing = 4;
constexpr i32 kBarSize = 6;
// What a gadget that tells no size gets at least.
constexpr i32 kLeast = 2;
constexpr u32 kMaxScale = 10000;

bool holds_point(const Rect& r, i32 x, i32 y) {
    return x >= r.x0 && x <= r.x1 && y >= r.y0 && y <= r.y1;
}

bool empty(const Rect& r) { return r.x0 > r.x1 || r.y0 > r.y1; }

// The parts of box outside every one of the rectangles from the given one
// on, each handed to paint.
template <typename Paint>
void outside(const Rect& box, const std::vector<Rect>& taken, usize from, const Paint& paint) {
    if (empty(box)) {
        return;
    }
    for (usize i = from; i < taken.size(); ++i) {
        const Rect hole{std::max(box.x0, taken[i].x0), std::max(box.y0, taken[i].y0),
                        std::min(box.x1, taken[i].x1), std::min(box.y1, taken[i].y1)};
        if (empty(hole)) {
            continue;
        }
        outside(Rect{box.x0, box.y0, box.x1, hole.y0 - 1}, taken, i + 1, paint);
        outside(Rect{box.x0, hole.y0, hole.x0 - 1, hole.y1}, taken, i + 1, paint);
        outside(Rect{hole.x1 + 1, hole.y0, box.x1, hole.y1}, taken, i + 1, paint);
        outside(Rect{box.x0, hole.y1 + 1, box.x1, box.y1}, taken, i + 1, paint);
        return;
    }
    paint(box);
}

Align align_of(u32 value) {
    return value == 1 ? Align::End : value == 2 ? Align::Centre : Align::Start;
}

i32 size_word(u32 data) { return static_cast<i32>(std::min<u32>(data, 0x7FFF)); }

i32 scaled(i32 size, u32 percent) {
    return percent == 0 ? size
                        : static_cast<i32>(std::min<i64>(sombrero::kNoLimit,
                                                         i64{size} * percent / 100));
}

}

bool Layout::init(const Host& host) {
    static constexpr ClassDef kClasses[] = {{kLeaf, "gadgetclass", 0, dispatch},
                                            {"page.gadget", "gadgetclass", 0, dispatch}};
    static constexpr NativeVector kFunctions[] = {
        {get_class_vector, "LAYOUT_GetClass"},
        {activate_vector, "ActivateLayoutGadget"},
        {flush_vector, "FlushLayoutDomainCache"},
        {rethink_vector, "RethinkLayout"},
        {limits_vector, "LayoutLimits"},
        {page_class_vector, "PAGE_GetClass"},
        {set_page_attrs_vector, "SetPageGadgetAttrsA"},
        {refresh_page_vector, "RefreshPageGadget"},
    };
    records_ = {};
    family_.clear();
    const bool offered = offer(host, kLeaf, "gadgets/", kClasses, std::size(kClasses), kFunctions,
                               std::size(kFunctions));
    layout_ = this;
    join(*this);
    return offered;
}

// --- the library's functions ------------------------------------------------

void Layout::get_class_vector(void* ctx, m68k::Machine& m) {
    native::set_result(m, owner<Layout>(ctx).get_class_body());
}
void Layout::activate_vector(void* ctx, m68k::Machine& m) {
    native::set_result(
        m, owner<Layout>(ctx).activate_body(m.cpu.a[0], m.cpu.a[1], m.cpu.d[0]) ? 1 : 0);
}
void Layout::flush_vector(void* ctx, m68k::Machine& m) {
    owner<Layout>(ctx).flush_body(m.cpu.a[0]);
}
void Layout::rethink_vector(void* ctx, m68k::Machine& m) {
    native::set_result(
        m, owner<Layout>(ctx).rethink_body(m.cpu.a[0], m.cpu.a[1], m.cpu.d[0] != 0) ? 1 : 0);
}
void Layout::limits_vector(void* ctx, m68k::Machine& m) {
    owner<Layout>(ctx).limits_body(m.cpu.a[0], m.cpu.a[1], m.cpu.a[3]);
}
void Layout::page_class_vector(void* ctx, m68k::Machine& m) {
    native::set_result(m, owner<Layout>(ctx).page_class_body());
}
void Layout::set_page_attrs_vector(void* ctx, m68k::Machine& m) {
    native::set_result(
        m, owner<Layout>(ctx).set_page_attrs_body(m.cpu.a[0], m.cpu.a[2], m.cpu.a[4]));
}
void Layout::refresh_page_vector(void* ctx, m68k::Machine& m) {
    owner<Layout>(ctx).refresh_page_body(m.cpu.a[0], m.cpu.a[2]);
}

u32 Layout::LAYOUT_GetClass() {
    static constexpr FunctionDef kDef{
        lvo::LAYOUT_GetClass, "LAYOUT_GetClass", get_class_vector, 0, {}, false, 0, true};
    u32 result = 0;
    return patched(kDef, {}, result) ? result : get_class_body();
}

bool Layout::ActivateLayoutGadget(u32 gadget, u32 window, u32 requester, u32 object) {
    static constexpr FunctionDef kDef{lvo::ActivateLayoutGadget,
                                      "ActivateLayoutGadget",
                                      activate_vector,
                                      4,
                                      {Reg::A0, Reg::A1, Reg::A2, Reg::D0},
                                      false,
                                      0,
                                      false};
    u32 result = 0;
    return patched(kDef, {gadget, window, requester, object}, result)
               ? (result & 0xFFFF) != 0
               : activate_body(gadget, window, object);
}

void Layout::FlushLayoutDomainCache(u32 gadget) {
    static constexpr FunctionDef kDef{lvo::FlushLayoutDomainCache,
                                      "FlushLayoutDomainCache",
                                      flush_vector,
                                      1,
                                      {Reg::A0},
                                      false,
                                      0,
                                      true};
    u32 result = 0;
    if (!patched(kDef, {gadget}, result)) {
        flush_body(gadget);
    }
}

bool Layout::RethinkLayout(u32 gadget, u32 window, u32 requester, u32 refresh) {
    static constexpr FunctionDef kDef{lvo::RethinkLayout,
                                      "RethinkLayout",
                                      rethink_vector,
                                      4,
                                      {Reg::A0, Reg::A1, Reg::A2, Reg::D0},
                                      false,
                                      0,
                                      false};
    u32 result = 0;
    return patched(kDef, {gadget, window, requester, refresh}, result)
               ? (result & 0xFFFF) != 0
               : rethink_body(gadget, window, refresh != 0);
}

void Layout::LayoutLimits(u32 layout, u32 limits, u32 font, u32 screen) {
    static constexpr FunctionDef kDef{lvo::LayoutLimits,
                                      "LayoutLimits",
                                      limits_vector,
                                      4,
                                      {Reg::A0, Reg::A1, Reg::A2, Reg::A3},
                                      false,
                                      0,
                                      false};
    u32 result = 0;
    if (!patched(kDef, {layout, limits, font, screen}, result)) {
        limits_body(layout, limits, screen);
    }
}

u32 Layout::PAGE_GetClass() {
    static constexpr FunctionDef kDef{
        lvo::PAGE_GetClass, "PAGE_GetClass", page_class_vector, 0, {}, false, 0, true};
    u32 result = 0;
    return patched(kDef, {}, result) ? result : page_class_body();
}

u32 Layout::SetPageGadgetAttrsA(u32 gadget, u32 page, u32 window, u32 requester, u32 tags) {
    static constexpr FunctionDef kDef{lvo::SetPageGadgetAttrsA,
                                      "SetPageGadgetAttrsA",
                                      set_page_attrs_vector,
                                      5,
                                      {Reg::A0, Reg::A1, Reg::A2, Reg::A3, Reg::A4},
                                      false,
                                      0,
                                      false};
    u32 result = 0;
    return patched(kDef, {gadget, page, window, requester, tags}, result)
               ? result
               : set_page_attrs_body(gadget, window, tags);
}

void Layout::RefreshPageGadget(u32 gadget, u32 page, u32 window, u32 requester) {
    static constexpr FunctionDef kDef{lvo::RefreshPageGadget,
                                      "RefreshPageGadget",
                                      refresh_page_vector,
                                      4,
                                      {Reg::A0, Reg::A1, Reg::A2, Reg::A3},
                                      false,
                                      0,
                                      false};
    u32 result = 0;
    if (!patched(kDef, {gadget, page, window, requester}, result)) {
        refresh_page_body(gadget, window);
    }
}

bool Layout::activate_body(u32 gadget, u32 window, u32 object) {
    if (!is_group(gadget) || object == 0 || !boopsi().is_object(object) || !shown(object)) {
        return false;
    }
    Bus b(*machine_);
    if ((b.r16(object + gg_Flags) & GFLG_DISABLED) != 0 || !b.ok()) {
        return false;
    }
    if (!intuition_->gadget_active(gadget)) {
        return lead_to(gadget, object) && intuition_->activate_string(gadget, window);
    }
    // The group has the input already: it goes over to the other child.
    const u32 info = intuition_->make_gadget_info(window);
    if (info == 0) {
        return false;
    }
    const u32 inactive[] = {GM_GOINACTIVE, info, 1};
    boopsi().send(boopsi().class_of(gadget), gadget, inactive, 3);
    const u32 termination = exec_->alloc_mem(4, MEMF_PUBLIC | MEMF_CLEAR);
    bool active = false;
    if (termination != 0 && lead_to(gadget, object)) {
        const u32 go[] = {GM_GOACTIVE, info, 0, termination, 0, 0};
        active = boopsi().send(boopsi().class_of(gadget), gadget, go, 6) == GMR_MEACTIVE;
    }
    if (termination != 0) {
        exec_->free_mem(termination, 4);
    }
    intuition_->free_gadget_info(info);
    return active;
}

bool Layout::rethink_body(u32 gadget, u32 window, bool refresh) {
    if (gadget == 0 || !boopsi().is_object(gadget) || !intuition_->window_open(window)) {
        return false;
    }
    lay_out(gadget, window, false, refresh && shown(gadget));
    return true;
}

void Layout::limits_body(u32 layout, u32 limits, u32 screen) {
    const Extent e =
        extent(layout, 0, 0, screen != 0 ? intuition_->screen_draw_info(screen) : 0);
    Bus b(*machine_);
    b.w16(limits, static_cast<u32>(e.width.least));
    b.w16(limits + 2, static_cast<u32>(e.height.least));
    b.w16(limits + 4, static_cast<u32>(e.width.most));
    b.w16(limits + 6, static_cast<u32>(e.height.most));
}

u32 Layout::set_page_attrs_body(u32 gadget, u32 window, u32 tags) {
    if (gadget == 0 || !boopsi().is_object(gadget)) {
        return 0;
    }
    const u32 info = window != 0 && shown(gadget) ? intuition_->make_gadget_info(window) : 0;
    const u32 result = boopsi().set_attrs(gadget, tags, info);
    if (info != 0) {
        intuition_->free_gadget_info(info);
    }
    return result;
}

void Layout::refresh_page_body(u32 gadget, u32 window) {
    if (gadget != 0 && boopsi().is_object(gadget) && shown(gadget) &&
        intuition_->window_open(window)) {
        intuition_->refresh_glist(gadget, window, 1);
    }
}

// --- the family -------------------------------------------------------------

Layout::Child* Layout::child_at(u32 group, u32 id) {
    Record* r = records_.find(group);
    if (r != nullptr && id != 0) {
        for (Child& child : r->children) {
            if (child.id == id) {
                return &child;
            }
        }
    }
    return nullptr;
}

const Layout::Child* Layout::child_of(const Record& r, u32 object) {
    for (const Child& child : r.children) {
        if (object != 0 && child.object == object) {
            return &child;
        }
    }
    return nullptr;
}

std::vector<Layout::Child> Layout::seen(const Record& r) {
    if (!r.page) {
        return r.children;
    }
    std::vector<Child> one;
    if (r.current < r.children.size()) {
        one.push_back(r.children[r.current]);
    }
    return one;
}

bool Layout::covers(u32 object) {
    return std::any_of(family_.begin(), family_.end(),
                       [object](ClassLibrary* library) { return library->paints_whole(object); });
}

u32 Layout::inner_page(u32 object) {
    const u32 page = tabs_ != nullptr ? tabs_->page_of(object) : 0;
    return is_group(page) ? page : 0;
}

bool Layout::holds(u32 group, u32 object) {
    const Record* r = records_.find(group);
    if (r == nullptr || object == 0) {
        return false;
    }
    if (group == object) {
        return true;
    }
    for (const Child& child : r->children) {
        if (child.object != 0 && (child.object == object || holds(child.object, object) ||
                                  holds(inner_page(child.object), object))) {
            return true;
        }
    }
    return false;
}

bool Layout::shown(u32 object) {
    ListLoop loop;
    while (object != 0 && !loop.met(object)) {
        const u32 up = records_.find_object(
            [object](const Record& r) { return child_of(r, object) != nullptr; });
        if (up != 0) {
            const Record* r = records_.find(up);
            if (r->page && (r->current >= r->children.size() ||
                            r->children[r->current].object != object)) {
                return false;
            }
            object = up;
            continue;
        }
        const Record* r = records_.find(object);
        object = r != nullptr ? r->parent : 0;
    }
    return true;
}

void Layout::forget(u32 object) {
    for (;;) {
        const u32 group = records_.find_object([object](const Record& r) {
            return child_of(r, object) != nullptr ||
                   std::any_of(r.children.begin(), r.children.end(),
                               [object](const Child& c) { return c.label == object; });
        });
        if (group == 0) {
            break;
        }
        Record* r = records_.find(group);
        std::erase_if(r->children, [object](const Child& c) { return c.object == object; });
        for (Child& child : r->children) {
            child.label = child.label == object ? 0 : child.label;
        }
    }
    for (;;) {
        const u32 page =
            records_.find_object([object](const Record& r) { return r.parent == object; });
        if (page == 0) {
            break;
        }
        records_.find(page)->parent = 0;
    }
}

void Layout::set_parent(u32 group, u32 parent) {
    if (Record* r = records_.find(group); r != nullptr && !holds(group, parent)) {
        r->parent = parent;
    }
}

u32 Layout::verified(u32 group) {
    const Record* r = records_.find(group);
    return r != nullptr ? r->verified : 0;
}

u32 Layout::key_target(u32 group) {
    ListLoop loop;
    while (!loop.met(group)) {
        const Record* r = records_.find(group);
        const Child* child = r != nullptr ? child_at(group, r->key_child) : nullptr;
        if (child == nullptr) {
            return 0;
        }
        if (!is_group(child->object)) {
            const u32 page = tabs_ != nullptr && tabs_->page_active(child->object)
                                 ? inner_page(child->object)
                                 : 0;
            if (page == 0) {
                return child->object;
            }
            group = page;
        } else {
            group = child->object;
        }
    }
    return 0;
}

u32 Layout::add(u32 group, u32 object, bool image, u32 at) {
    Record* r = records_.find(group);
    if (r == nullptr || object == 0 || !boopsi().is_object(object) || object == group ||
        holds(object, group) || child_of(*r, object) != nullptr) {
        return 0;
    }
    Bus b(*machine_);
    Child child;
    child.id = r->next_id++;
    child.object = object;
    child.image = image;
    child.keep = r->keep_all;
    child.own_width = word(b, object + (image ? ig_Width : gg_Width));
    child.own_height = word(b, object + (image ? ig_Height : gg_Height));
    if (!b.ok()) {
        return 0;
    }
    Child* const old = child_at(group, at);
    if (old != nullptr) {
        *old = child;
    } else if (r->inverted) {
        r->children.insert(r->children.begin(), child);
    } else {
        r->children.push_back(child);
    }
    const bool disabled = (b.r16(group + gg_Flags) & GFLG_DISABLED) != 0;
    if (!image) {
        const GuestTags tags(*machine_, *exec_, {{LAYOUT_Parent, group}});
        if (tags.list() != 0) {
            boopsi().set_attrs(object, tags.list(), 0);
        }
        set_parent(object, group);
        if (disabled) {
            const GuestTags off(*machine_, *exec_, {{GA_Disabled, 1}});
            if (off.list() != 0) {
                boopsi().set_attrs(object, off.list(), 0);
            }
        }
    }
    return child.id;
}

// The objects of a child that left its group go, but for those to be kept.
void Layout::drop(const Child& child) {
    if (child.label != 0 && child.label != LCLABEL_NOLABEL &&
        boopsi().is_object(child.label)) {
        boopsi().dispose_object(child.label);
    }
    if (child.keep) {
        set_parent(child.object, 0);
    } else if (child.object != 0 && boopsi().is_object(child.object)) {
        boopsi().dispose_object(child.object);
    }
}

void Layout::remove(u32 group, u32 object) {
    Record* r = records_.find(group);
    const Child* child = r != nullptr ? child_of(*r, object) : nullptr;
    if (child == nullptr) {
        return;
    }
    const Child gone = *child;
    std::erase_if(r->children, [&gone](const Child& c) { return c.id == gone.id; });
    if (r->current >= r->children.size() && r->current != 0) {
        r->current = static_cast<u32>(r->children.size()) - 1;
    }
    drop(gone);
}

// --- sizes ------------------------------------------------------------------

bool Layout::domain_of(u32 object, u32 which, const Ask& ask, i32& width, i32& height) {
    const u32 msg = exec_->alloc_mem(gpd_Bytes, MEMF_PUBLIC | MEMF_CLEAR);
    if (msg == 0) {
        return false;
    }
    Bus b(*machine_);
    b.w32(msg, GM_DOMAIN);
    b.w32(msg + gpi_GInfo, ask.info);
    b.w32(msg + gpd_RPort, ask.rp);
    b.w32(msg + gpd_Which, which);
    b.w32(msg + gpd_Attrs, ask.attrs);
    const bool told = boopsi().coerce_method(boopsi().class_of(object), object, msg) != 0;
    width = word(b, msg + gpd_Domain + 4);
    height = word(b, msg + gpd_Domain + 6);
    exec_->free_mem(msg, gpd_Bytes);
    return told && b.ok();
}

i32 Layout::label_width_of(Bus& b, const Record& r) {
    i32 widest = r.group.label_column;
    for (const Child& child : r.children) {
        if (child.label != 0 && child.label != LCLABEL_NOLABEL) {
            widest = std::max(widest, word(b, child.label + ig_Width));
        }
    }
    return widest;
}

// The group with its frame, title and spacing round the children.
sombrero::Group Layout::group_of(Bus& b, const Record& r, u32 draw_info) {
    sombrero::Group g = r.group;
    const Edges edges =
        bevel_edges(r.look, font_of(b, *graphics_, r.common.font, draw_info).height);
    g.spacing = r.space_inner ? r.inner : 0;
    g.left = edges.left + r.spacing_left;
    g.top = edges.top + r.spacing_top;
    g.right = edges.right + r.spacing_right;
    g.bottom = edges.bottom + r.spacing_bottom;
    // The groups whose labels are to line up may name one another in a ring.
    ListLoop loop;
    for (u32 other = r.align_with; other != 0 && !loop.met(other);) {
        const Record* o = records_.find(other);
        if (o == nullptr) {
            break;
        }
        g.label_column = std::max(g.label_column, label_width_of(b, *o));
        other = o->align_with;
    }
    return g;
}

std::vector<Item> Layout::items_of(Bus& b, const Record& r, const std::vector<Child>& children,
                                   const Ask& ask) {
    std::vector<Item> items;
    items.reserve(children.size());
    for (const Child& child : children) {
        Item item;
        if (child.bar) {
            const Span along{kBarSize, kBarSize, kBarSize, 0};
            const Span across{kBarSize, kBarSize, sombrero::kNoLimit, 100};
            const bool row = r.group.axis == Axis::X;
            item.width = row ? along : across;
            item.height = row ? across : along;
            items.push_back(item);
            continue;
        }
        Span& w = item.width;
        Span& h = item.height;
        bool wide = false;
        bool high = false;
        if (child.image) {
            const bool stretches =
                bevel_ != nullptr && bevel_->extent(child.object, w.least, h.least, wide, high);
            if (!stretches) {
                w.least = std::max(0, child.own_width);
                h.least = std::max(0, child.own_height);
            }
            w.wanted = w.least;
            h.wanted = h.least;
            w.most = wide ? sombrero::kNoLimit : w.least;
            h.most = high ? sombrero::kNoLimit : h.least;
        } else if (is_group(child.object) &&
                   (boopsi().class_of(child.object) == class_ptr(0) ||
                    boopsi().class_of(child.object) == class_ptr(1))) {
            const Extent e = extent_of(child.object, ask);
            w = e.width;
            h = e.height;
        } else {
            if (!domain_of(child.object, GDOMAIN_MINIMUM, ask, w.least, h.least)) {
                w.least = child.own_width > 0 ? child.own_width : kLeast;
                h.least = child.own_height > 0 ? child.own_height : kLeast;
            }
            if (!domain_of(child.object, GDOMAIN_NOMINAL, ask, w.wanted, h.wanted)) {
                w.wanted = w.least;
                h.wanted = h.least;
            }
            if (!domain_of(child.object, GDOMAIN_MAXIMUM, ask, w.most, h.most)) {
                w.most = sombrero::kNoLimit;
                h.most = sombrero::kNoLimit;
            }
        }
        const auto settle = [&child](Span& s, i32 least, i32 most, u32 scale, u32 weight) {
            s.least = child.nominal ? s.wanted : s.least;
            s.least = scaled(least >= 0 ? least : std::max(0, s.least), scale);
            s.most = std::max(most >= 0 ? most : s.most, s.least);
            s.wanted = std::min(std::max(s.wanted, s.least), s.most);
            s.weight = child.weigh_least ? static_cast<u32>(s.least) : weight;
        };
        settle(w, child.least_width, child.most_width, child.scale_width, child.weight_width);
        settle(h, child.least_height, child.most_height, child.scale_height,
               child.weight_height);
        if (child.label != 0) {
            item.label_use = LabelUse::Column;
            if (child.label != LCLABEL_NOLABEL) {
                item.label_width = std::max(0, word(b, child.label + ig_Width));
                item.label_height = std::max(0, word(b, child.label + ig_Height));
            }
        }
        items.push_back(item);
    }
    return items;
}

Extent Layout::extent_of(u32 group, const Ask& ask) {
    const Record* found = records_.find(group);
    if (found == nullptr || (machine_->jit != nullptr && machine_->jit->host_stack_short())) {
        return {};
    }
    const Record r = *found;
    Bus b(*machine_);
    const sombrero::Group g = group_of(b, r, ask.draw_info);
    if (!r.page) {
        std::vector<Item> items = items_of(b, r, r.children, ask);
        Extent e = measure(g, items.data(), items.size());
        if (!r.look.label.empty() && r.look.style != BVS_NONE) {
            // The title is to be seen whole.
            const sombrero::Font font =
                font_of(b, *graphics_, r.common.font, ask.draw_info);
            const i32 title =
                static_cast<i32>(graphics_->text_width(font.id, r.look.label.data(),
                                                       static_cast<u32>(r.look.label.size()))) +
                32;
            e.width.least = std::max(e.width.least, title);
            e.width.wanted = std::max(e.width.wanted, title);
            e.width.most = std::max(e.width.most, title);
        }
        return e;
    }
    // A page gadget has room for the largest of its pages.
    Extent e;
    for (const Child& child : r.children) {
        std::vector<Item> one = items_of(b, r, {child}, ask);
        const Extent own = measure(g, one.data(), one.size());
        e.width.least = std::max(e.width.least, own.width.least);
        e.width.wanted = std::max(e.width.wanted, own.width.wanted);
        e.height.least = std::max(e.height.least, own.height.least);
        e.height.wanted = std::max(e.height.wanted, own.height.wanted);
    }
    e.width.most = g.least_width ? e.width.least : sombrero::kNoLimit;
    e.height.most = g.least_height ? e.height.least : sombrero::kNoLimit;
    return e;
}

Extent Layout::extent(u32 group, u32 info, u32 rp, u32 draw_info) {
    const GuestTags attrs(*machine_, *exec_, {{GA_DrawInfo, draw_info}});
    return extent_of(group, Ask{info, rp, draw_info, attrs.list()});
}

void Layout::answer_domain(Bus& b, u32 object, u32 msg) {
    const u32 info = b.r32(msg + gpi_GInfo);
    const u32 attrs = b.r32(msg + gpd_Attrs);
    const u32 which = b.r32(msg + gpd_Which);
    u32 draw_info = info != 0 ? b.r32(info + gi_DrInfo) : 0;
    if (draw_info == 0) {
        draw_info = tags::data(b, GA_DrawInfo, attrs, 0);
    }
    const Extent e = extent_of(object, Ask{info, b.r32(msg + gpd_RPort), draw_info, attrs});
    const auto pick = [which](const Span& s) {
        return static_cast<u32>(which == GDOMAIN_MINIMUM   ? s.least
                                : which == GDOMAIN_MAXIMUM ? s.most
                                                           : s.wanted);
    };
    b.w32(msg + gpd_Domain, 0);
    b.w16(msg + gpd_Domain + 4, pick(e.width));
    b.w16(msg + gpd_Domain + 6, pick(e.height));
}

// --- layout and drawing -----------------------------------------------------

void Layout::set_task(u32 group, u32 task, u32 signal) {
    if (Record* r = records_.find(group); r != nullptr) {
        r->task = task;
        r->signal = signal;
        r->wants_layout = false;
        r->wants_render = false;
    }
}

// Whether the outermost group leaves its layout, or its drawing, to its
// program's task.
bool Layout::deferred(Bus& b, u32 object, u32 info, bool layout) {
    Record* r = records_.find(object);
    if (r == nullptr || !r->defer || r->parent != 0) {
        return false;
    }
    const u32 me = exec_->this_task();
    if (r->task != 0) {
        if (me == r->task) {
            return false;
        }
        (layout ? r->wants_layout : r->wants_render) = true;
        exec_->signal_task(r->task, r->signal);
        return true;
    }
    if (me != intuition_->input_task() || me == 0 || attr_of(object, ICA_TARGET) == 0 || !b.ok()) {
        return false;
    }
    const u32 pairs[] = {layout ? LAYOUT_RequestLayout : LAYOUT_RequestRefresh, object};
    boopsi().notify_attrs(object, pairs, 1, info, 0);
    return true;
}

void Layout::do_deferred(u32 group, u32 window) {
    Record* r = records_.find(group);
    if (r == nullptr || (!r->wants_layout && !r->wants_render)) {
        return;
    }
    const bool layout = r->wants_layout;
    r->wants_layout = false;
    r->wants_render = false;
    if (layout) {
        lay_out(group, window, false, true);
    } else if (intuition_->window_open(window)) {
        intuition_->refresh_glist(group, window, 1);
    }
}

void Layout::lay_out(u32 group, u32 window, bool initial, bool refresh) {
    const u32 info = intuition_->make_gadget_info(window);
    if (info == 0) {
        return;
    }
    const u32 msg[] = {GM_LAYOUT, info, initial ? 1u : 0u};
    boopsi().send(boopsi().class_of(group), group, msg, 3);
    Bus b(*machine_);
    if (refresh && boopsi().is_object(group) && intuition_->window_open(window)) {
        const u32 draw[] = {GM_RENDER, info, b.r32(info + gi_RastPort), GREDRAW_REDRAW};
        boopsi().send(boopsi().class_of(group), group, draw, 4);
    }
    intuition_->free_gadget_info(info);
}

void Layout::lay(Bus& b, u32 object, u32 msg) {
    const u32 info = b.r32(msg + gpi_GInfo);
    const u32 initial = b.r32(msg + 8);
    if (deferred(b, object, info, true)) {
        return;
    }
    const Record* found = records_.find(object);
    if (found == nullptr || !b.ok()) {
        return;
    }
    const Record r = *found;
    const u32 draw_info = info != 0 ? b.r32(info + gi_DrInfo) : 0;
    const GuestTags attrs(*machine_, *exec_, {{GA_DrawInfo, draw_info}});
    const Ask ask{info, info != 0 ? b.r32(info + gi_RastPort) : 0, draw_info, attrs.list()};
    const Rect box = gadget_box(b, object, info);
    std::vector<Item> items(r.children.size());
    if (!r.no_layout) {
        const sombrero::Group g = group_of(b, r, draw_info);
        items = items_of(b, r, r.children, ask);
        if (r.page) {
            // Every page has the box to itself.
            for (Item& item : items) {
                item.width.most = std::max(item.width.most, width_of(box));
                item.height.most = std::max(item.height.most, height_of(box));
                item.width.weight = 100;
                item.height.weight = 100;
                arrange(g, &item, 1, box);
            }
        } else {
            arrange(g, items.data(), items.size(), box);
        }
    }
    for (usize i = 0; i < r.children.size(); ++i) {
        Child* child = child_at(object, r.children[i].id);
        if (child == nullptr) {
            continue;
        }
        const u32 of = child->object;
        const bool image = child->image;
        if (!r.no_layout) {
            child->place = items[i].place;
            child->label_place = items[i].label_place;
        } else if (of != 0) {
            const Rect own = gadget_box(b, of, info);
            const i32 x = word(b, of + ig_LeftEdge);
            const i32 y = word(b, of + ig_TopEdge);
            child->place = image ? Rect{x, y, x + word(b, of + ig_Width) - 1,
                                        y + word(b, of + ig_Height) - 1}
                                 : own;
        }
        const Rect place = child->place;
        if (of == 0) {
            continue;
        }
        if (!r.no_layout) {
            const u32 width = static_cast<u32>(std::max(0, width_of(place)));
            const u32 height = static_cast<u32>(std::max(0, height_of(place)));
            if (image) {
                i32 least_width = 0;
                i32 least_height = 0;
                bool wide = false;
                bool high = false;
                if (bevel_ == nullptr ||
                    !bevel_->extent(of, least_width, least_height, wide, high)) {
                    continue;
                }
                const GuestTags size(*machine_, *exec_, {{IA_Width, width}, {IA_Height, height}});
                if (size.list() != 0) {
                    boopsi().set_attrs(of, size.list(), 0);
                }
                continue;
            }
            const GuestTags tags(*machine_, *exec_,
                                 {{GA_Left, static_cast<u32>(place.x0)},
                                  {GA_Top, static_cast<u32>(place.y0)},
                                  {GA_Width, width},
                                  {GA_Height, height}});
            if (tags.list() == 0) {
                return;
            }
            boopsi().set_attrs(of, tags.list(), 0);
        }
        if (!image && child_at(object, r.children[i].id) != nullptr) {
            const u32 go[] = {GM_LAYOUT, info, initial};
            boopsi().send(boopsi().class_of(of), of, go, 3);
        }
    }
}

void Layout::render(Bus& b, u32 object, u32 msg) {
    const u32 info = b.r32(msg + gpi_GInfo);
    const u32 rp = b.r32(msg + gpr_RPort);
    const u32 redraw = b.r32(msg + gpr_Redraw);
    if (deferred(b, object, info, false)) {
        return;
    }
    const Record* found = records_.find(object);
    if (found == nullptr || !b.ok()) {
        return;
    }
    const Record r = *found;
    const std::vector<Child> children = seen(r);
    const u32 draw_info = info != 0 ? b.r32(info + gi_DrInfo) : 0;
    const Rect box = gadget_box(b, object, info);
    const bool disabled = (b.r16(object + gg_Flags) & GFLG_DISABLED) != 0;
    std::vector<Rect> taken;
    for (const Child& child : children) {
        if (!child.image && !child.bar && covers(child.object)) {
            taken.push_back(child.place);
        }
    }
    {
        Painter painter(b, *intuition_, *graphics_, rp, draw_info);
        if (!painter.ok()) {
            return;
        }
        const sombrero::Canvas& canvas = painter.canvas();
        const u8 ground = r.look.fill_pen >= 0 ? static_cast<u8>(r.look.fill_pen)
                                               : pen_of(canvas, sombrero::Role::Ground);
        outside(box, taken, 0, [&](const Rect& part) { paint_fill(canvas, part, ground); });
        paint_bevel(canvas, font_of(b, *graphics_, r.common.font, draw_info), r.look, box,
                    sombrero::State{r.bevel_state == IDS_SELECTED,
                                    disabled || r.bevel_state == IDS_DISABLED, false});
        for (const Child& child : children) {
            if (child.bar && !empty(child.place)) {
                paint_frame(canvas,
                            r.group.axis == Axis::X ? sombrero::Frame::LineDown
                                                    : sombrero::Frame::LineAcross,
                            child.place, {}, false);
            }
        }
    }
    for (const Child& child : children) {
        if (child.bar || child_at(object, child.id) == nullptr) {
            continue;
        }
        const u32 state = disabled ? IDS_DISABLED : IDS_NORMAL;
        if (child.label != 0 && child.label != LCLABEL_NOLABEL && !empty(child.label_place)) {
            intuition_->draw_image_state(
                rp, child.label, child.label_place.x0 - word(b, child.label + ig_LeftEdge),
                child.label_place.y0 - word(b, child.label + ig_TopEdge), state, draw_info);
            if (child_at(object, child.id) == nullptr) {
                continue;
            }
        }
        if (empty(child.place)) {
            continue;
        }
        if (child.image) {
            intuition_->draw_image_state(
                rp, child.object, child.place.x0 - word(b, child.object + ig_LeftEdge),
                child.place.y0 - word(b, child.object + ig_TopEdge), state, draw_info);
        } else {
            const u32 draw[] = {GM_RENDER, info, rp, redraw};
            boopsi().send(boopsi().class_of(child.object), child.object, draw, 4);
        }
    }
}

// --- input ------------------------------------------------------------------

u32 Layout::child_under(Bus& b, u32 object, u32 info, i32 x, i32 y) {
    const Record* r = records_.find(object);
    if (r == nullptr) {
        return 0;
    }
    const Rect box = gadget_box(b, object, info);
    for (const Child& child : seen(*r)) {
        if (!child.image && holds_point(child.place, box.x0 + x, box.y0 + y)) {
            return child.id;
        }
    }
    return 0;
}

// GM_HITTEST, GM_HELPTEST or GM_HANDLESCROLL to the child under the pointer.
u32 Layout::point_message(Bus& b, u32 object, u32 msg, u32 method) {
    const Record* r = records_.find(object);
    const u32 info = b.r32(msg + gpi_GInfo);
    const bool scroll = method == GM_HANDLESCROLL;
    const u32 at = scroll ? gpi_MouseX : gpht_MouseX;
    const i32 x = word(b, msg + at);
    const i32 y = word(b, msg + at + 2);
    if (r == nullptr || !b.ok() || (method != GM_HELPTEST && r->common.read_only)) {
        return 0;
    }
    const u32 id = child_under(b, object, info, x, y);
    const Child* child = child_at(object, id);
    if (child == nullptr) {
        return 0;
    }
    const Rect box = gadget_box(b, object, info);
    const u32 of = child->object;
    const u32 point = static_cast<u32>(box.x0 + x - child->place.x0) << 16 |
                      (static_cast<u32>(box.y0 + y - child->place.y0) & 0xFFFF);
    if (child->bar) {
        if (method == GM_HITTEST) {
            records_.find(object)->active = id;
            return GMR_GADGETHIT;
        }
        return 0;
    }
    if (method == GM_HELPTEST) {
        const u32 test[] = {method, info, point};
        const u32 result = boopsi().send(boopsi().class_of(of), of, test, 3);
        if (child_at(object, id) == nullptr) {
            return 0;
        }
        return result != 0 || is_group(of) ? result
                                           : GMR_HELPCODE | b.r16(of + gg_GadgetID);
    }
    if ((b.r16(of + gg_Flags) & GFLG_DISABLED) != 0) {
        return 0;
    }
    if (scroll) {
        const u32 turn[] = {method, info, b.r32(msg + gpi_IEvent), b.r32(msg + gpi_Termination),
                            point};
        return boopsi().send(boopsi().class_of(of), of, turn, 5);
    }
    const u32 test[] = {method, info, point};
    const u32 result = boopsi().send(boopsi().class_of(of), of, test, 3);
    Record* now = records_.find(object);
    if (result != GMR_GADGETHIT || now == nullptr || child_at(object, id) == nullptr) {
        return 0;
    }
    now->active = id;
    return GMR_GADGETHIT;
}

u32 Layout::forward(Bus& b, u32 object, u32 msg, u32 method) {
    const Record* r = records_.find(object);
    const Child* child = r != nullptr ? child_at(object, r->active) : nullptr;
    const u32 info = b.r32(msg + gpi_GInfo);
    if (child == nullptr) {
        return method == GM_GOINACTIVE ? 0 : GMR_NOREUSE;
    }
    if (child->bar) {
        return drag(b, object, msg, method);
    }
    const u32 of = child->object;
    if (method == GM_GOINACTIVE) {
        const u32 stop[] = {method, info, b.r32(msg + 8)};
        boopsi().send(boopsi().class_of(of), of, stop, 3);
        if (Record* now = records_.find(object); now != nullptr) {
            now->active = 0;
        }
        return 0;
    }
    const Rect box = gadget_box(b, object, info);
    const u32 point =
        static_cast<u32>(box.x0 + word(b, msg + gpi_MouseX) - child->place.x0) << 16 |
        (static_cast<u32>(box.y0 + word(b, msg + gpi_MouseY) - child->place.y0) & 0xFFFF);
    const u32 event = b.r32(msg + gpi_IEvent);
    const u32 longs[] = {method, info, event, b.r32(msg + gpi_Termination), point, 0};
    return answered(b, object, msg, boopsi().send(boopsi().class_of(of), of, longs, 6));
}

// The active child's answer to its input, as the group gives it on.
u32 Layout::answered(Bus& b, u32 object, u32 msg, u32 result) {
    Record* r = records_.find(object);
    const Child* child = r != nullptr ? child_at(object, r->active) : nullptr;
    if (child == nullptr) {
        return GMR_NOREUSE;
    }
    const u32 of = child->object;
    const bool cycles = (result & (GMR_NEXTACTIVE | GMR_PREVACTIVE)) != 0;
    if ((result & GMR_VERIFY) != 0 && result != GMR_MEACTIVE) {
        // A group and a tab gadget's page tell which of theirs it was.
        u32 leaf = verified(of);
        if (leaf == 0 && tabs_ != nullptr && tabs_->page_active(of)) {
            leaf = verified(inner_page(of));
        }
        leaf = leaf != 0 ? leaf : of;
        if ((b.r16(leaf + gg_Activation) & GACT_RELVERIFY) == 0) {
            result &= ~GMR_VERIFY;
        } else {
            const u32 id = b.r16(leaf + gg_GadgetID);
            r->verified = leaf;
            const bool outermost = r->parent == 0;
            if (outermost) {
                b.w16(object + gg_GadgetID, id);
            }
            const u32 code = b.r32(b.r32(msg + gpi_Termination)) & 0xFFFF;
            const u32 pairs[] = {GA_ID,           id,   LAYOUT_RelVerify, 1,
                                 LAYOUT_RelCode,  code, LAYOUT_TabVerify, cycles ? 1u : 0u,
                                 LAYOUT_RelAddress, leaf};
            if (b.ok()) {
                boopsi().notify_attrs(object, pairs, 5, b.r32(msg + gpi_GInfo), 0);
            }
            r = records_.find(object);
            if (r == nullptr) {
                return GMR_NOREUSE;
            }
        }
    }
    return cycles && r->parent == 0 ? cycle(b, object, msg, result) : result;
}

void Layout::collect(u32 group, std::vector<u32>& leaves) {
    const Record* r = records_.find(group);
    if (r == nullptr || r->common.read_only) {
        return;
    }
    Bus b(*machine_);
    for (const Child& child : seen(*r)) {
        if (child.image || child.object == 0) {
            continue;
        }
        const u32 flags = b.r16(child.object + gg_Flags);
        if (is_group(child.object)) {
            collect(child.object, leaves);
            continue;
        }
        if ((flags & GFLG_TABCYCLE) != 0 && (flags & GFLG_DISABLED) == 0 && b.ok()) {
            leaves.push_back(child.object);
        }
        collect(inner_page(child.object), leaves);
    }
}

u32 Layout::leaf_of(u32 group) {
    ListLoop loop;
    for (;;) {
        const Record* r = loop.met(group) ? nullptr : records_.find(group);
        const Child* child = r != nullptr ? child_at(group, r->active) : nullptr;
        if (child == nullptr) {
            return 0;
        }
        if (is_group(child->object)) {
            group = child->object;
        } else if (tabs_ != nullptr && tabs_->page_active(child->object)) {
            group = inner_page(child->object);
        } else {
            return child->object;
        }
    }
}

bool Layout::lead_to(u32 group, u32 object) {
    Record* r = records_.find(group);
    if (r == nullptr || object == 0 || r->common.read_only) {
        return false;
    }
    for (const Child& child : seen(*r)) {
        if (child.object == 0 || child.image) {
            continue;
        }
        const u32 page = inner_page(child.object);
        const bool own = child.object == object;
        const bool in_page = !own && lead_to(page, object);
        if (own || in_page || lead_to(child.object, object)) {
            r->active = child.id;
            if (page != 0) {
                tabs_->set_page_active(child.object, in_page);
            }
            return true;
        }
    }
    return false;
}

// The Tab key passed the input on: to the next gadget of the window that
// takes part, or the one before. Those that pass it on at once are gone
// past, each once at most.
u32 Layout::cycle(Bus& b, u32 object, u32 msg, u32 result) {
    const u32 info = b.r32(msg + gpi_GInfo);
    const u32 plain = result & ~(GMR_NEXTACTIVE | GMR_PREVACTIVE);
    std::vector<u32> leaves;
    collect(object, leaves);
    u32 from = leaf_of(object);
    for (usize tried = 0; tried < leaves.size(); ++tried) {
        const bool back = (result & GMR_PREVACTIVE) != 0;
        const auto place = std::find(leaves.begin(), leaves.end(), from);
        const usize count = leaves.size();
        const usize at = static_cast<usize>(place - leaves.begin());
        const usize to = place == leaves.end() ? (back ? count - 1 : 0)
                         : back                ? (at + count - 1) % count
                                               : (at + 1) % count;
        from = leaves[to];
        const u32 stop[] = {GM_GOINACTIVE, info, 0};
        boopsi().send(boopsi().class_of(object), object, stop, 3);
        if (!is_group(object) || !boopsi().is_object(from) || !lead_to(object, from)) {
            break;
        }
        const Record* r = records_.find(object);
        const Child* child = child_at(object, r->active);
        const u32 of = child != nullptr ? child->object : 0;
        const u32 go[] = {GM_GOACTIVE, info, 0, b.r32(msg + gpi_Termination), 0, 0};
        result = of != 0 ? boopsi().send(boopsi().class_of(of), of, go, 6) : GMR_NOREUSE;
        if (result == GMR_MEACTIVE) {
            return result;
        }
        if ((result & (GMR_NEXTACTIVE | GMR_PREVACTIVE)) == 0) {
            break;
        }
    }
    return plain != GMR_MEACTIVE ? plain : GMR_NOREUSE;
}

// The bar between two children is dragged: they share their room anew. The
// weights of all become the sizes they have, so that only the two change.
u32 Layout::drag(Bus& b, u32 object, u32 msg, u32 method) {
    Record* r = records_.find(object);
    if (r == nullptr || method == GM_GOINACTIVE) {
        if (r != nullptr) {
            r->active = 0;
        }
        return 0;
    }
    const u32 event = b.r32(msg + gpi_IEvent);
    const u32 info = b.r32(msg + gpi_GInfo);
    const bool row = r->group.axis == Axis::X;
    const i32 at = word(b, msg + (row ? gpi_MouseX : gpi_MouseY));
    if (event == 0) {
        return GMR_NOREUSE;
    }
    if (method == GM_GOACTIVE) {
        r->drag_at = at;
        return b.ok() ? GMR_MEACTIVE : GMR_NOREUSE;
    }
    if (b.r8(event + ie_Class) != IECLASS_RAWMOUSE) {
        return GMR_MEACTIVE;
    }
    const u32 code = b.r16(event + ie_Code);
    usize bar = 0;
    while (bar < r->children.size() && r->children[bar].id != r->active) {
        ++bar;
    }
    if (bar == 0 || bar + 1 >= r->children.size() || code == IECODE_RBUTTON) {
        return GMR_NOREUSE;
    }
    const auto size = [row](const Child& c) {
        return std::max(1, row ? width_of(c.place) : height_of(c.place));
    };
    const auto weight = [row](Child& c) -> u32& {
        return row ? c.weight_width : c.weight_height;
    };
    const i32 before = size(r->children[bar - 1]);
    const i32 after = size(r->children[bar + 1]);
    const i32 move = std::min(std::max(at - r->drag_at, 1 - before), after - 1);
    if (move != 0) {
        for (Child& child : r->children) {
            if (!child.bar && weight(child) != 0) {
                weight(child) = static_cast<u32>(size(child));
            }
        }
        weight(r->children[bar - 1]) = static_cast<u32>(before + move);
        weight(r->children[bar + 1]) = static_cast<u32>(after - move);
        const u32 window = info != 0 ? b.r32(info + gi_Window) : 0;
        const i32 was = row ? r->children[bar].place.x0 : r->children[bar].place.y0;
        const u32 id = r->active;
        lay_out(object, window, false, true);
        r = records_.find(object);
        const Child* now = child_at(object, id);
        if (now == nullptr) {
            return GMR_NOREUSE;
        }
        // The bar follows only as far as the children's sizes let it.
        r->drag_at += (row ? now->place.x0 : now->place.y0) - was;
    }
    return code == (IECODE_LBUTTON | IECODE_UP_PREFIX) ? GMR_NOREUSE : GMR_MEACTIVE;
}

// --- the class --------------------------------------------------------------

u32 Layout::dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    Layout& self = owner<Layout>(ctx);
    Bus b(*self.machine_);
    const u32 method = b.r32(msg);
    if (!b.ok()) {
        return 0;
    }
    Boopsi& boopsi = self.boopsi();
    if (method == OM_NEW) {
        return self.make(b, cl, object, msg);
    }
    if (!self.is_group(object)) {
        return boopsi.call_super(cl, object, msg);
    }
    switch (method) {
    case OM_SET:
    case OM_UPDATE: {
        const u32 info = b.r32(msg + 8);
        const Record* r = self.records_.find(object);
        const u32 was = r->current;
        u32 count = boopsi.call_super(cl, object, msg) +
                    self.set(object, b.r32(msg + 4), info);
        r = self.records_.find(object);
        if (r != nullptr && r->page && r->current != was && method == OM_UPDATE && info != 0) {
            const u32 window = b.r32(info + gi_Window);
            self.lay_out(object, window, false, self.shown(object));
        }
        return count;
    }
    case OM_GET: {
        u32 value = 0;
        if (!self.get(object, b.r32(msg + 4), value)) {
            return boopsi.call_super(cl, object, msg);
        }
        b.w32(b.r32(msg + 8), value);
        return b.ok() ? 1 : 0;
    }
    case OM_DISPOSE:
        self.dispose(object);
        return boopsi.call_super(cl, object, msg);
    case LM_ADDCHILD:
    case LM_ADDIMAGE: {
        const u32 child = b.r32(msg + 8);
        const u32 list = b.r32(msg + 12);
        if (self.add(object, child, method == LM_ADDIMAGE) == 0) {
            return 0;
        }
        const GuestTags tags(*self.machine_, *self.exec_,
                             {{LAYOUT_ModifyChild, child}, {tags::kTagMore, list}});
        if (tags.list() != 0 && list != 0) {
            self.set(object, tags.list(), 0);
        }
        return 1;
    }
    case LM_MODIFYCHILD: {
        const GuestTags tags(
            *self.machine_, *self.exec_,
            {{LAYOUT_ModifyChild, b.r32(msg + 8)}, {tags::kTagMore, b.r32(msg + 12)}});
        if (tags.list() != 0 && b.r32(msg + 12) != 0) {
            self.set(object, tags.list(), 0);
        }
        return 1;
    }
    case LM_REMOVECHILD:
        self.remove(object, b.r32(msg + 8));
        return 1;
    case GM_DOMAIN:
        self.answer_domain(b, object, msg);
        return b.ok() ? 1 : 0;
    case GM_LAYOUT:
        self.lay(b, object, msg);
        return 0;
    case GM_RENDER:
        self.render(b, object, msg);
        return 0;
    case GM_HITTEST:
    case GM_HELPTEST:
    case GM_HANDLESCROLL:
        return self.point_message(b, object, msg, method);
    case GM_GOACTIVE: {
        if (self.records_.find(object)->common.read_only) {
            return GMR_NOREUSE;
        }
        if (b.r32(msg + gpi_IEvent) == 0 && self.leaf_of(object) == 0) {
            // Activated as a whole: the first gadget that takes the keys.
            std::vector<u32> leaves;
            self.collect(object, leaves);
            if (leaves.empty() || !self.lead_to(object, leaves.front())) {
                return GMR_NOREUSE;
            }
        }
        return self.forward(b, object, msg, method);
    }
    case GM_HANDLEINPUT:
    case GM_GOINACTIVE:
        return self.forward(b, object, msg, method);
    case GM_CLIPRECT:
        for (const Child& child : seen(*self.records_.find(object))) {
            if (!child.image && child.object != 0 && self.child_at(object, child.id) != nullptr) {
                boopsi.coerce_method(boopsi.class_of(child.object), child.object, msg);
            }
        }
        return 0;
    case GM_KEYTEST: {
        const Record r = *self.records_.find(object);
        const u8 typed = key_fold(b.r32(msg + gpkt_VanillaKey) & 0xFF);
        if (r.common.read_only || typed == 0) {
            return 0;
        }
        for (const Child& child : seen(r)) {
            if (child.object == 0 || child.image ||
                self.child_at(object, child.id) == nullptr) {
                continue;
            }
            const bool labelled =
                child.label != 0 && child.label != LCLABEL_NOLABEL &&
                key_fold(self.attr_of(child.label, LABEL_Key) & 0xFF) == typed;
            const bool hit =
                labelled || boopsi.coerce_method(boopsi.class_of(child.object), child.object,
                                                 msg) == GMR_GADGETHIT;
            Record* now = self.records_.find(object);
            if (now == nullptr) {
                return 0;
            }
            if (hit && self.child_at(object, child.id) != nullptr) {
                now->key_child = child.id;
                return GMR_GADGETHIT;
            }
        }
        return 0;
    }
    case GM_KEYGOACTIVE:
    case GM_KEYGOINACTIVE: {
        const u32 id = self.records_.find(object)->key_child;
        const Child* child = self.child_at(object, id);
        if (child == nullptr) {
            return 0;
        }
        const u32 of = child->object;
        u32 result = boopsi.coerce_method(boopsi.class_of(of), of, msg);
        child = self.child_at(object, id);
        if (child != nullptr && (result & GMR_KEYVERIFY) != 0) {
            // Its input ends as if it had been the active child.
            Record* r = self.records_.find(object);
            const u32 active = r->active;
            r->active = id;
            const u32 left = self.answered(b, object, msg, GMR_NOREUSE | GMR_VERIFY);
            if (r = self.records_.find(object); r != nullptr) {
                r->active = active;
            }
            result = (left & GMR_VERIFY) != 0 ? result : result & ~GMR_KEYVERIFY;
        }
        return result;
    }
    default:
        return boopsi.call_super(cl, object, msg);
    }
}

u32 Layout::make(Bus& b, u32 cl, u32 object, u32 msg) {
    const u32 made = boopsi().call_super(cl, object, msg);
    if (made == 0) {
        return 0;
    }
    Record* r = records_.add(made);
    if (r == nullptr) {
        boopsi().dispose_object(made);
        return 0;
    }
    r->page = cl == class_ptr(1);
    r->look.style = BVS_NONE;
    set(made, b.r32(msg + 4), 0);
    return made;
}

void Layout::dispose(u32 object) {
    Record* found = records_.find(object);
    if (found == nullptr) {
        return;
    }
    const Record r = std::move(*found);
    records_.remove(object);
    forget(object);
    for (const Child& child : r.children) {
        drop(child);
    }
    if (r.common.font != 0) {
        graphics_->close_font(r.common.font);
    }
}

u32 Layout::set(u32 object, u32 list, u32 info) {
    Bus b(*machine_);
    u32 count = 0;
    u32 id = 0;  // the child the CHILD_ attributes are for
    for (Tags t(b, list); t.next(); ++count) {
        u32 font = open_font_for(t);
        std::vector<u8> label;
        if (t.tag == LAYOUT_Label && !read_text(b, t.data, label)) {
            break;
        }
        Record* r = records_.find(object);
        if (r == nullptr) {
            break;
        }
        const u32 data = t.data;
        Child* child = child_at(object, id);
        const i32 size = data == 0xFFFFFFFF ? -1 : size_word(data);
        switch (t.tag) {
        case LAYOUT_AddChild:
        case PAGE_Add:
            id = add(object, data, false);
            break;
        case LAYOUT_AddImage:
            id = add(object, data, true);
            break;
        case LAYOUT_WeightBar:
            if (data != 0) {
                Child bar;
                bar.id = r->next_id++;
                bar.bar = true;
                if (r->inverted) {
                    r->children.insert(r->children.begin(), bar);
                } else {
                    r->children.push_back(bar);
                }
                id = 0;
            }
            break;
        case LAYOUT_ModifyChild: {
            const Child* of = child_of(*r, data);
            id = of != nullptr ? of->id : 0;
            break;
        }
        case LAYOUT_RemoveChild:
            remove(object, data);
            id = 0;
            break;
        case PAGE_Remove: {
            const Child* of = child_of(*r, data);
            if (of != nullptr) {
                child_at(object, of->id)->keep = true;
                remove(object, data);
            }
            id = 0;
            break;
        }
        case CHILD_ReplaceObject:
        case CHILD_ReplaceImage:
            if (child != nullptr) {
                const Child old = *child;
                const u32 now = add(object, data, t.tag == CHILD_ReplaceImage, id);
                if (now != 0) {
                    drop(old);
                    id = now;
                }
            }
            break;
        case PAGE_Current:
            r->current = data;
            break;
        case PAGE_NoDispose:
            r->keep_all = data != 0;
            for (Child& each : r->children) {
                each.keep = data != 0;
            }
            break;
        case LAYOUT_Parent:
            set_parent(object, data);
            break;
        case LAYOUT_Orientation:
            r->group.axis = data == LORIENT_VERT ? Axis::Y : Axis::X;
            break;
        case LAYOUT_HorizAlignment:
            r->group.align_x = align_of(data);
            break;
        case LAYOUT_VertAlignment:
            r->group.align_y = align_of(data);
            break;
        case LAYOUT_ShrinkWrap:
            r->group.shrink = data != 0;
            break;
        case LAYOUT_EvenSize:
            r->group.even = data != 0;
            break;
        case LAYOUT_FixedHoriz:
        case PAGE_FixedHoriz:
            r->group.least_width = data == 0;
            break;
        case LAYOUT_FixedVert:
        case PAGE_FixedVert:
            r->group.least_height = data == 0;
            break;
        case LAYOUT_SpaceInner:
            r->space_inner = data != 0;
            break;
        case LAYOUT_InnerSpacing:
            r->inner = size_word(data);
            break;
        case LAYOUT_SpaceOuter: {
            const i32 all = data != 0 ? kSpacing : 0;
            r->spacing_left = all;
            r->spacing_top = all;
            r->spacing_right = all;
            r->spacing_bottom = all;
            break;
        }
        case LAYOUT_LeftSpacing:
            r->spacing_left = size_word(data);
            break;
        case LAYOUT_TopSpacing:
            r->spacing_top = size_word(data);
            break;
        case LAYOUT_RightSpacing:
            r->spacing_right = size_word(data);
            break;
        case LAYOUT_BottomSpacing:
            r->spacing_bottom = size_word(data);
            break;
        case LAYOUT_BevelStyle:
            r->look.style = data;
            break;
        case LAYOUT_BevelState:
            r->bevel_state = data;
            break;
        case LAYOUT_Label:
            r->look.label = std::move(label);
            break;
        case LAYOUT_LabelPlace:
            r->look.label_place = data;
            break;
        case LAYOUT_TextPen:
            r->look.text_pen = pen_value(data);
            break;
        case LAYOUT_FillPen:
            r->look.fill_pen = pen_value(data);
            break;
        case LAYOUT_LabelColumn:
            r->group.labels_right = data == PLACETEXT_RIGHT;
            break;
        case LAYOUT_LabelWidth:
            r->group.label_column = size_word(data);
            break;
        case LAYOUT_AlignLabels:
            r->align_with = data;
            break;
        case LAYOUT_Inverted:
            r->inverted = data != 0;
            break;
        case LAYOUT_NoLayout:
            r->no_layout = data != 0;
            break;
        case LAYOUT_DeferLayout:
            r->defer = data != 0;
            break;
        case GA_Disabled: {
            const std::vector<Child> children = r->children;
            for (const Child& each : children) {
                if (each.image || each.object == 0 || child_at(object, each.id) == nullptr) {
                    continue;
                }
                const GuestTags tags(*machine_, *exec_, {{GA_Disabled, data}});
                if (tags.list() != 0) {
                    boopsi().set_attrs(each.object, tags.list(), info);
                }
            }
            break;
        }
        default:
            if (child == nullptr) {
                if (!r->common.set(t.tag, data, font)) {
                    --count;
                }
                break;
            }
            switch (t.tag) {
            case CHILD_MinWidth:
                child->least_width = size;
                break;
            case CHILD_MinHeight:
                child->least_height = size;
                break;
            case CHILD_MaxWidth:
                child->most_width = size;
                break;
            case CHILD_MaxHeight:
                child->most_height = size;
                break;
            case CHILD_WeightedWidth:
                child->weight_width = data & 0xFFFFFF;
                break;
            case CHILD_WeightedHeight:
                child->weight_height = data & 0xFFFFFF;
                break;
            case CHILD_WeightMinimum:
                child->weigh_least = data != 0;
                break;
            case CHILD_NominalSize:
                child->nominal = data != 0;
                break;
            case CHILD_ScaleWidth:
                child->scale_width = std::min(data, kMaxScale);
                break;
            case CHILD_ScaleHeight:
                child->scale_height = std::min(data, kMaxScale);
                break;
            case CHILD_NoDispose:
                child->keep = data != 0;
                break;
            case CHILD_Label: {
                const u32 old = child->label;
                child->label =
                    data == LCLABEL_NOLABEL || (data != 0 && boopsi().is_object(data)) ? data : 0;
                if (old != data && old != 0 && old != LCLABEL_NOLABEL) {
                    boopsi().dispose_object(old);
                }
                break;
            }
            default:
                if (!r->common.set(t.tag, data, font)) {
                    --count;
                }
                break;
            }
            break;
        }
        if (font != 0) {
            graphics_->close_font(font);
        }
    }
    return count;
}

bool Layout::get(u32 object, u32 attr, u32& value) {
    const Record* r = records_.find(object);
    if (r == nullptr) {
        return false;
    }
    const auto number = [](Align a) { return a == Align::End ? 1u : a == Align::Centre ? 2u : 0u; };
    switch (attr) {
    case LAYOUT_Orientation:
        value = r->group.axis == Axis::Y ? LORIENT_VERT : LORIENT_HORIZ;
        return true;
    case LAYOUT_FixedHoriz:
    case PAGE_FixedHoriz:
        value = r->group.least_width ? 0 : 1;
        return true;
    case LAYOUT_FixedVert:
    case PAGE_FixedVert:
        value = r->group.least_height ? 0 : 1;
        return true;
    case LAYOUT_HorizAlignment:
        value = number(r->group.align_x);
        return true;
    case LAYOUT_VertAlignment:
        value = number(r->group.align_y);
        return true;
    case LAYOUT_ShrinkWrap:
        value = r->group.shrink ? 1 : 0;
        return true;
    case LAYOUT_LabelPlace:
        value = r->look.label_place;
        return true;
    case LAYOUT_BevelStyle:
        value = r->look.style;
        return true;
    case LAYOUT_LabelWidth: {
        Bus b(*machine_);
        value = static_cast<u32>(label_width_of(b, *r));
        return true;
    }
    case LAYOUT_Parent:
        value = r->parent;
        return true;
    case LAYOUT_NoLayout:
        value = r->no_layout ? 1 : 0;
        return true;
    case PAGE_Current:
        value = r->current;
        return true;
    case GA_ReadOnly:
        value = r->common.read_only ? 1 : 0;
        return true;
    default:
        return false;
    }
}

}
