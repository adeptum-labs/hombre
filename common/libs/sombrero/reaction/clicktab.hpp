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

#include "../../gfx.hpp"
#include "class_library.hpp"
#include "clicktab_lvo.hpp"

// clicktab.gadget, the file-folder tabs gadget of gadgetclass, written in
// C++. exec offers it as gadgets/clicktab.gadget at Hombre's version; a
// disk copy of a newer version still wins. The library's first open makes
// the class and registers it, and CLICKTAB_GetClass hands it out. Its nodes
// are private structs in guest memory, made and read through the library's
// node functions and kept in an exec List the program owns.

namespace hombre {

class ClickTab : public reaction::ClassLibrary {
public:
    static constexpr const char* kLeaf = "clicktab.gadget";
    static constexpr const char* kDir = "gadgets/";

    // Registers the library with exec's providers.
    // helper: makes the class library itself, no library function
    bool init(m68k::Machine& m, Exec& exec, Intuition& intuition, Graphics& graphics);
    // helper: sets Hombre up
    bool init(const reaction::Host&);

    // gate: CLICKTAB_GetClass
    u32 CLICKTAB_GetClass();
    // gate: AllocClickTabNodeA
    u32 AllocClickTabNodeA(u32 tags);
    // gate: FreeClickTabNode
    void FreeClickTabNode(u32 node);
    // gate: SetClickTabNodeAttrsA
    void SetClickTabNodeAttrsA(u32 node, u32 tags);
    // gate: GetClickTabNodeAttrsA
    void GetClickTabNodeAttrsA(u32 node, u32 tags);

    // The page gadget of the toolkit's the tab gadget shows under its tabs,
    // 0 for none or for an object that is no tab gadget.
    // helper: for the group round it
    u32 page_of(u32 object) const;
    // Whether the input is the page's and not the tabs'.
    // helper: for the group round it
    bool page_active(u32 object) const;
    // helper: for the group round it
    void set_page_active(u32 object, bool on);

    // As many tabs as a label list may have nodes.
    static constexpr u32 kMaxTabs = 1024;
    static constexpr u32 kLabelChars = 128;
    static constexpr u32 kInstBytes = 48;
    static constexpr u32 kNodeBytes = 48;

    // The attributes the class and its nodes know.
    static constexpr u32 kLabels = 0x80000000u + 0x5000000u + 0x27000u + 1;
    static constexpr u32 kCurrent = kLabels + 1;
    static constexpr u32 kCurrentNode = kLabels + 2;
    static constexpr u32 kPageGroup = kLabels + 4;
    static constexpr u32 kPageGroupBorder = kLabels + 10;
    static constexpr u32 kTnaText = 0x80000000u + 0x010000u + 7;
    static constexpr u32 kTnaNumber = 0x80000000u + 0x010000u + 8;
    static constexpr u32 kTnaDisabled = 0x80000000u + 0x010000u + 10;
    static constexpr u32 kTnaImage = 0x80000000u + 0x010000u + 5;
    static constexpr u32 kTnaSelImage = 0x80000000u + 0x010000u + 6;
    static constexpr u32 kTnaUserData = 0x80000000u + 0x010000u + 1;
    static constexpr u32 kTnaTextPen = 0x80000000u + 0x010000u + 9;

private:
    struct TabEntry {
        Rect box;
        u32 node = 0;
        u32 image = 0;
        u32 sel_image = 0;
        i32 number = 0;
        u32 text_pen = 0;
        bool disabled = false;
        bool drawable = true;
        i32 hot = -1;
        i32 label_width = 0;
        u32 length = 0;
        char text[kLabelChars]{};
    };

    struct Layout {
        NothrowArray<TabEntry> tabs;
        u32 count = 0;
        u32 font = 0;
        i32 font_height = 8;
        i32 font_baseline = 6;
        i32 ty0 = 0;
        i32 ty1 = 0;
        i32 s0 = 0;
        i32 nominal_width = 0;
        i32 nominal_height = 0;
        Rect page{0, 0, -1, -1};
    };

    static u32 dispatch(void* ctx, u32 cl, u32 object, u32 msg);
    static void get_class_vector(void* ctx, m68k::Machine& m);
    static void alloc_node_vector(void* ctx, m68k::Machine& m);
    static void free_node_vector(void* ctx, m68k::Machine& m);
    static void set_node_attrs_vector(void* ctx, m68k::Machine& m);
    static void get_node_attrs_vector(void* ctx, m68k::Machine& m);

    u32 get_class_body() const;
    u32 alloc_node_body(u32 tags);
    void free_node_body(u32 node);
    void set_node_attrs_body(u32 node, u32 tags);
    void get_node_attrs_body(u32 node, u32 tags);
    bool node_ok(native::Bus& b, u32 node) const;
    u32 data_of(u32 object) const;
    i32 font_of(native::Bus& b, u32 object, u32 info) const;
    void set_text_attr(native::Bus& b, u32 data, u32 attr);
    void dispose_data(native::Bus& b, u32 object);
    u32 set_object_attrs(native::Bus& b, u32 object, u32 tags, u32 ginfo);
    void set_labels(native::Bus& b, u32 data, u32 labels);
    void set_current(native::Bus& b, u32 data, i32 index);
    void tell_page(native::Bus& b, u32 data, u32 ginfo);
    void notify_current(native::Bus& b, u32 object, u32 ginfo, u32 flags);
    void layout_tabs(native::Bus& b, u32 labels, u32 ga_text, u32 font, u32 width,
                     Layout& out) const;
    i32 page_height(native::Bus& b, u32 page) const;
    // A page gadget of the toolkit, 0 for other gadgets, which get the
    // place under the tabs and nothing else.
    u32 own_page(native::Bus& b, u32 object) const;
    void set_page(native::Bus& b, u32 object, u32 page);
    Rect page_box(native::Bus& b, u32 object, u32 info) const;
    void place_page(native::Bus& b, u32 page, const Rect& box, u32 info, u32 initial);
    u32 to_page(native::Bus& b, u32 object, u32 msg, u32 method);
    bool hit_tab(const Layout& out, i32 x, i32 y, i32& tab) const;
    void render_layout(native::Bus& b, u32 object, u32 info, Layout& out) const;
    void render(native::Bus& b, u32 object, u32 info, u32 into = 0);
    void draw_page(native::Bus& b, u32 object, u32 info, i32 rp, const Layout& out,
                   i32 origin_x, i32 origin_y);
    bool drawing(u32 task, u32 object) const;

    // The gadgets each task is rendering now, so that a page group that
    // leads back to one of them is not drawn inside it.
    struct Drawing {
        u32 task;
        u32 object;
    };
    NothrowArray<Drawing> drawing_;
};

}
