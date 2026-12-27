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

#include "../core/popup.hpp"
#include "form_parts.hpp"

// gadgets/chooser.gadget: a button that pops up a list to choose from. With
// CHOOSER_PopUp it shows the row that is chosen, else its title. The rows are
// read when CHOOSER_Labels or CHOOSER_LabelArray is set: ~0, before the
// nodes of the list are changed, leaves the gadget without rows until it is
// set again.
//
// The list opens in a window of its own above the others, as wide as the
// gadget unless CHOOSER_Width or CHOOSER_AutoFit widen it. It is there while
// the button is held, and stays after a short click. The keys: Space,
// Return, up and down open it; in it up, down, Page Up, Page Down, Home and
// End move, a letter goes to the next row that begins with it, Return and
// Space take the row and Escape none. The key of the gadget's label chooses
// the next row, or with Shift the one before, and opens a title's list. The
// targets hear of a choice by GA_ID and CHOOSER_Selected, with
// CHOOSER_Offset added.
//
// ShowChooser takes its place in the coordinates of the window. Ignored are
// GA_BackFill and CHOOSER_ImageJustification: an image stands before its text.

namespace hombre::reaction {

class Chooser : public ClassLibrary {
public:
    static constexpr const char* kLeaf = "chooser.gadget";

    // helper: sets Hombre up
    bool init(const Host&);

    u32 CHOOSER_GetClass();                         // gate: CHOOSER_GetClass
    u32 AllocChooserNodeA(u32 tags);                // gate: AllocChooserNodeA
    void FreeChooserNode(u32 node);                 // gate: FreeChooserNode
    void SetChooserNodeAttrsA(u32 node, u32 tags);  // gate: SetChooserNodeAttrsA
    void GetChooserNodeAttrsA(u32 node, u32 tags);  // gate: GetChooserNodeAttrsA
    // False when the chooser cannot be activated in the window.
    bool ShowChooser(u32 object, u32 window, u32 x, u32 y);  // gate: ShowChooser
    void HideChooser(u32 object, u32 window);                // gate: HideChooser
    // The window of the list that is open, 0 for none.
    u32 list_window(u32 object);  // helper: reads state

private:
    // The open list. What draws it holds on to it, whatever becomes of the
    // object meanwhile.
    struct Menu {
        sombrero::Popup popup;
        Labels labels;
        sombrero::Font font;
        sombrero::Align align = sombrero::Align::Start;
        i32 row_height = 1;
        i32 image_width = 0;
        u32 window = 0;
    };
    struct Record {
        GadgetCommon common;
        Labels labels;
        u32 list = 0;            // as the program gave it
        Chars title;
        bool pop_up = false;
        u32 selected = 0;
        u32 width = 0;           // of the list, 0 for the gadget's
        bool auto_fit = false;
        u32 most = 12;
        i32 offset = 0;
        bool hidden = false;
        u32 justification = CHJ_LEFT;
        bool only_moves = false; // CHOOSER_DeactivateOnMostRawKeys
        bool active = false;
        bool keys = false;       // active without the pointer
        bool open_next = false;  // open the list once it is active
        bool placed = false;     // at the place ShowChooser gave
        i32 x = 0;
        i32 y = 0;
        bool done = false;       // HideChooser: the next input ends it
        // Whether the button has been let go since the list opened, and
        // whether the pointer went anywhere before that.
        bool stays = false;
        i32 pressed_x = 0;
        i32 pressed_y = 0;
        u64 pressed_at = 0;
        sombrero::Shared<Menu> menu;
    };

    static void get_class_vector(void* ctx, m68k::Machine& m);
    static void alloc_vector(void* ctx, m68k::Machine& m);
    static void free_vector(void* ctx, m68k::Machine& m);
    static void set_vector(void* ctx, m68k::Machine& m);
    static void get_vector(void* ctx, m68k::Machine& m);
    static void show_vector(void* ctx, m68k::Machine& m);
    static void hide_vector(void* ctx, m68k::Machine& m);
    u32 get_class_body() const { return class_ptr(); }
    bool show_body(u32 object, u32 window, u32 x, u32 y);
    void hide_body(u32 object);
    static u32 dispatch(void* ctx, u32 cl, u32 object, u32 msg);
    u32 set(native::Bus& b, u32 object, u32 list);
    bool get(native::Bus& b, u32 object, u32 attr, u32& value);
    void domain(native::Bus& b, u32 cl, u32 object, u32 msg);
    void render(native::Bus& b, u32 object, u32 msg);
    u32 go_active(native::Bus& b, u32 object, u32 msg);
    u32 input(native::Bus& b, u32 object, u32 msg);
    u32 key(native::Bus& b, u32 object, u32 msg);
    u32 pointer(native::Bus& b, u32 object, u32 msg);
    // Takes the row, 0xFFFFFFFF for none, and ends with the GMR_ result.
    u32 take(native::Bus& b, u32 object, u32 msg, u32 row, u32 result);

    void open_list(native::Bus& b, u32 object, u32 info);
    void close_list(u32 object);
    void draw_list(native::Bus& b, const sombrero::Shared<Menu>& menu);
    // The place of the pointer in the list's window.
    bool in_list(native::Bus& b, u32 object, u32 msg, i32& x, i32& y);
    static sombrero::ListSource source_of(Menu&);
    static u32 beside(const Record&, u32 from, bool back);
    Rect image_size(native::Bus& b, const Labels&);

    Records<Record> records_;
};

}
