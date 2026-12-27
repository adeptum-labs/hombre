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

#include "bevel.hpp"

// gadgets/layout.gadget: rows and columns of gadgets and images that share
// the room of a window, and the page gadget, which shows one of its gadgets
// at a time. The solver of the core gives every child its box; the group
// sets it with OM_SET, sends GM_LAYOUT on, draws itself and its children and
// passes the input to the child it is for. Only the outermost group is in a
// window's gadget list.
//
// When a child's input ends with GMR_VERIFY, the outermost group takes the
// child's GA_ID as its own, so that the IDCMP_GADGETUP carries it, and every
// group with a target tells it of the child. A child without GA_RelVerify
// is heard of by neither.
//
// Domains are asked for anew at every layout, so there is no cache to flush
// and CHILD_CacheDomain changes nothing. LAYOUT_FillPattern, GA_BackFill and
// CHILD_DataType are taken and ignored. LayoutLimits measures in the
// screen's font, not in the one it is given.

namespace hombre {
class ClickTab;
}

namespace hombre::reaction {

namespace layout_lvo {

constexpr u32 LAYOUT_GetClass = 30;
constexpr u32 ActivateLayoutGadget = 36;
constexpr u32 FlushLayoutDomainCache = 42;
constexpr u32 RethinkLayout = 48;
constexpr u32 LayoutLimits = 54;
constexpr u32 PAGE_GetClass = 60;
constexpr u32 SetPageGadgetAttrsA = 66;
constexpr u32 RefreshPageGadget = 72;

}

class Layout : public ClassLibrary {
public:
    static constexpr const char* kLeaf = "layout.gadget";

    // helper: sets Hombre up
    bool init(const Host&);

    u32 LAYOUT_GetClass();                                             // gate: LAYOUT_GetClass
    // Makes object, which is somewhere in the group, the gadget that has the
    // keyboard. False when it cannot be seen or is disabled.
    bool ActivateLayoutGadget(u32 gadget, u32 window, u32 requester, u32 object);  // gate: ActivateLayoutGadget
    void FlushLayoutDomainCache(u32 gadget);                           // gate: FlushLayoutDomainCache
    bool RethinkLayout(u32 gadget, u32 window, u32 requester, u32 refresh);  // gate: RethinkLayout
    void LayoutLimits(u32 layout, u32 limits, u32 font, u32 screen);   // gate: LayoutLimits
    u32 PAGE_GetClass();                                               // gate: PAGE_GetClass
    u32 SetPageGadgetAttrsA(u32 gadget, u32 page, u32 window, u32 requester, u32 tags);  // gate: SetPageGadgetAttrsA
    void RefreshPageGadget(u32 gadget, u32 page, u32 window, u32 requester);  // gate: RefreshPageGadget

    // Tells the groups of another class library of the toolkit.
    // helper: for the other classes
    void join(ClassLibrary& library) { family_.push_back(&library); }
    // Whether the object is a group or a page gadget.
    // helper: reads state
    bool is_group(u32 object) { return records_.find(object) != nullptr; }
    // Whether no page above the object hides it.
    // helper: reads state
    bool shown(u32 object);
    // An object of the toolkit is disposed of: no group keeps it.
    // helper: for the other classes
    void forget(u32 object);
    // Who disposes of the object: the group it is a child or a label of, the
    // tab gadget a page gadget belongs to, or the window object a layout is
    // in. 0 for none. An object has one owner at a time and never owns
    // itself, however far up, so every way up ends. Only release disposes
    // of what is owned, and only for the owner.
    // helper: reads state
    u32 holder(u32 object) const {
        const Place* up = up_.find(object);
        return up != nullptr ? up->owner : 0;
    }
    // The owner if it is a gadget, which passes on layouts, drawings and
    // input: 0 for the outermost group.
    // helper: reads state
    u32 container(u32 object) const {
        const Place* up = up_.find(object);
        return up != nullptr && !up->in_window ? up->owner : 0;
    }
    // Gives the object to the owner; the one before knows of it no more.
    // False, with nothing changed, when the object owns the owner or there
    // is no memory.
    // helper: for the other classes
    bool enter(u32 object, u32 owner, bool in_window = false);
    // The owner lets go of the object, which is disposed of if asked. An
    // object that has gone or has another owner by now is left alone. As it
    // may run a program's code, so may this.
    // helper: for the other classes
    void release(u32 object, u32 owner, bool dispose);
    // The child, at any depth, that ended the last input with GMR_VERIFY.
    // helper: for the classes a group is in
    u32 verified(u32 group);
    // The gadget GM_KEYTEST found last.
    // helper: for the window class
    u32 key_target(u32 group);

    // The least, the wanted and the largest size of the group.
    // helper: for the classes a group is in
    sombrero::Extent extent(u32 group, u32 info, u32 rp, u32 draw_info);

    // With LAYOUT_DeferLayout the group lays itself out and draws only in
    // this task, which gets the signal when there is something to do and
    // then calls do_deferred. 0 for no task.
    // helper: for the window class
    void set_task(u32 group, u32 task, u32 signal);
    // helper: for the window class
    void do_deferred(u32 group, u32 window);
    // GM_LAYOUT and GM_RENDER through the group's class.
    // helper: for the window class
    void lay_out(u32 group, u32 window, bool initial, bool refresh);

private:
    struct Child {
        u32 id = 0;
        u32 object = 0;  // 0 for a bar
        bool image = false;
        bool bar = false;
        bool keep = false;       // CHILD_NoDispose
        bool nominal = false;
        bool weigh_least = false;
        u32 label = 0;           // or LCLABEL_NOLABEL
        i32 least_width = -1;    // -1 to ask the child
        i32 least_height = -1;
        i32 most_width = -1;
        i32 most_height = -1;
        u32 weight_width = 100;
        u32 weight_height = 100;
        u32 scale_width = 0;     // percent, 0 for none
        u32 scale_height = 0;
        // The size it came with, for a gadget that knows no GM_DOMAIN.
        i32 own_width = 0;
        i32 own_height = 0;
        Rect place{0, 0, -1, -1};
        Rect label_place{0, 0, -1, -1};
    };
    // What a group is made with, to be copied for a drawing.
    struct Settings {
        bool page = false;
        sombrero::Group group;
        bool space_inner = true;
        i32 inner = 4;
        i32 spacing_left = 0;
        i32 spacing_top = 0;
        i32 spacing_right = 0;
        i32 spacing_bottom = 0;
        BevelLook look;
        u32 bevel_state = 0;
        GadgetCommon common;
        u32 align_with = 0;
        bool inverted = false;
        bool no_layout = false;
        bool defer = false;
        bool keep_all = false;   // PAGE_NoDispose
        u32 current = 0;
    };
    struct Record : Settings {
        NothrowArray<Child> children;
        u32 next_id = 1;
        u32 active = 0;          // ids of children
        u32 key_child = 0;
        u32 help_child = 0;
        u32 verified = 0;
        i32 drag_at = 0;
        u32 task = 0;
        u32 signal = 0;
        bool wants_layout = false;
        bool wants_render = false;
    };
    // What the children are asked their sizes with.
    struct Ask {
        u32 info;
        u32 rp;
        u32 draw_info;
        u32 attrs;
    };

    static void get_class_vector(void* ctx, m68k::Machine& m);
    static void activate_vector(void* ctx, m68k::Machine& m);
    static void flush_vector(void* ctx, m68k::Machine& m);
    static void rethink_vector(void* ctx, m68k::Machine& m);
    static void limits_vector(void* ctx, m68k::Machine& m);
    static void page_class_vector(void* ctx, m68k::Machine& m);
    static void set_page_attrs_vector(void* ctx, m68k::Machine& m);
    static void refresh_page_vector(void* ctx, m68k::Machine& m);
    u32 get_class_body() const { return class_ptr(0); }
    u32 page_class_body() const { return class_ptr(1); }
    bool activate_body(u32 gadget, u32 window, u32 object);
    void flush_body(u32) {}
    bool rethink_body(u32 gadget, u32 window, bool refresh);
    void limits_body(u32 layout, u32 limits, u32 screen);
    u32 set_page_attrs_body(u32 gadget, u32 window, u32 tags);
    void refresh_page_body(u32 gadget, u32 window);

    static u32 dispatch(void* ctx, u32 cl, u32 object, u32 msg);
    u32 make(native::Bus& b, u32 cl, u32 object, u32 msg);
    void dispose(u32 object);
    u32 set(u32 object, u32 list, u32 info);
    bool get(u32 object, u32 attr, u32& value);

    // Looked for at the place near first, then at both ends.
    Child* child_at(u32 group, u32 id, u32 near = 0);
    static Child* child_of(Record&, u32 object);
    // The group's children one by one, to be asked for by number as a call
    // into a program may take some away. Null past the last.
    Child* nth(u32 group, u32 i);
    // Whether the child is to be seen: all of a group are, and the current
    // one of a page gadget.
    static bool seen(const Settings& s, u32 i) { return !s.page || i == s.current; }
    // Returns the new child's id, or 0. Takes the place of the child with
    // the id at when that is not 0.
    u32 add(u32 group, u32 object, bool image, u32 at = 0);
    void remove(u32 group, u32 object);
    // Takes the object out of its owner's children and labels.
    void detach(u32 object);
    static void erase(Record&, u32 at);
    // The label and the object of a child that left the group.
    void drop(u32 group, const Child&);

    bool domain_of(u32 object, u32 which, const Ask&, i32& width, i32& height);
    sombrero::Group group_of(native::Bus& b, u32 group, const Settings&, u32 draw_info);
    // Those of all children. False where memory is short.
    bool items_of(native::Bus& b, u32 group, const Ask&, NothrowArray<u32>& ids,
                  NothrowArray<sombrero::Item>& items);
    sombrero::Item item_of(native::Bus& b, u32 group, const Child&, const Ask&);
    sombrero::Extent extent_of(u32 group, const Ask&);
    i32 label_width_of(native::Bus& b, u32 group);

    void answer_domain(native::Bus& b, u32 object, u32 msg);
    void lay(native::Bus& b, u32 object, u32 msg);
    void render(native::Bus& b, u32 object, u32 msg);
    bool deferred(native::Bus& b, u32 object, u32 info, bool layout);

    u32 child_under(native::Bus& b, u32 object, u32 info, i32 x, i32 y);
    u32 point_message(native::Bus& b, u32 object, u32 msg, u32 method);
    u32 forward(native::Bus& b, u32 object, u32 msg, u32 method);
    u32 answered(native::Bus& b, u32 object, u32 msg, u32 result);
    u32 cycle(native::Bus& b, u32 object, u32 msg, u32 result);
    u32 drag(native::Bus& b, u32 object, u32 msg, u32 method);
    // The gadgets that take part in the tab cycle. False where memory is
    // short.
    bool collect(u32 group, NothrowArray<u32>& leaves);
    // Sets the way the input takes from the group to the object.
    bool lead_to(u32 group, u32 object);
    u32 inner_page(u32 object);
    u32 leaf_of(u32 group);

    bool covers(u32 object);

    // More children than a gadget has pixels cannot be placed.
    static constexpr u32 kMostChildren = 0x7FFF;
    // Groups in one another deeper than this are past what the stack of any
    // task can draw.
    static constexpr u32 kMostNested = 1024;

    Records<Record> records_;
    struct Place {
        u32 owner = 0;
        bool in_window = false;
    };
    Records<Place> up_;  // of each object that has an owner
    std::vector<ClassLibrary*> family_;
};

}
