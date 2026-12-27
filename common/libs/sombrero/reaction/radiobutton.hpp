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

#include "../core/choice.hpp"
#include "form_parts.hpp"

// gadgets/radiobutton.gadget: rows with a mark each, of which one is chosen.
// The rows come from RADIOBUTTON_Labels, a List of nodes, or from an array
// of strings in GA_Text, RADIOBUTTON_Strings or RADIOBUTTON_LabelArray. They
// are read when they are set: ~0 for the list, before its nodes are changed,
// leaves the gadget without rows until it is set again.
//
// The pointer chooses the row it is on for as long as it is held down. While
// the gadget is active the up and down keys go through the rows, which
// Return, Space and the Tab key take. The key of the gadget's label chooses
// the next row, or with Shift the one before. The targets hear of a new
// choice by GA_ID and RADIOBUTTON_Selected.
//
// RADIOBUTTON_LabelPlace takes PLACETEXT_LEFT too. RBNA_HintInfo is only
// kept, and GA_BackFill is taken and ignored.

namespace hombre::reaction {

class RadioButton : public ClassLibrary {
public:
    static constexpr const char* kLeaf = "radiobutton.gadget";

    // helper: sets Hombre up
    bool init(const Host&);

    u32 RADIOBUTTON_GetClass();                          // gate: RADIOBUTTON_GetClass
    u32 AllocRadioButtonNodeA(u32 priority, u32 tags);   // gate: AllocRadioButtonNodeA
    void FreeRadioButtonNode(u32 node);                  // gate: FreeRadioButtonNode
    void SetRadioButtonNodeAttrsA(u32 node, u32 tags);   // gate: SetRadioButtonNodeAttrsA
    void GetRadioButtonNodeAttrsA(u32 node, u32 tags);   // gate: GetRadioButtonNodeAttrsA

private:
    struct Record {
        GadgetCommon common;
        Labels labels;
        u32 list = 0;        // as the program gave it
        i32 spacing = 1;
        u32 selected = 0;
        bool text_left = false;
        u32 lit = 0;         // the row shown chosen while it is active
        bool active = false;
        bool keys = false;   // the keyboard's, without the pointer
    };

    static void get_class_vector(void* ctx, m68k::Machine& m);
    static void alloc_vector(void* ctx, m68k::Machine& m);
    static void free_vector(void* ctx, m68k::Machine& m);
    static void set_vector(void* ctx, m68k::Machine& m);
    static void get_vector(void* ctx, m68k::Machine& m);
    u32 get_class_body() const { return class_ptr(); }
    static u32 dispatch(void* ctx, u32 cl, u32 object, u32 msg);
    u32 set(native::Bus& b, u32 object, u32 list);
    void domain(native::Bus& b, u32 cl, u32 object, u32 msg);
    void render(native::Bus& b, u32 object, u32 msg);
    u32 go_active(native::Bus& b, u32 object, u32 msg);
    u32 input(native::Bus& b, u32 object, u32 msg);
    void light(native::Bus& b, u32 object, u32 info, u32 row);
    // Takes the lit row and tells the targets of a new one. Returns it.
    u32 take(native::Bus& b, u32 object, u32 info);
    // The row under the pointer, kNoRow for none that can be chosen.
    u32 row_under(native::Bus& b, u32 object, u32 msg);
    static u32 beside(const Record&, u32 from, bool back);
    static sombrero::Rows rows_of(const Record&, const sombrero::Font&);

    Records<Record> records_;
};

}
