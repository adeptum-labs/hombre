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

#include "form_parts.hpp"

// gadgets/checkbox.gadget: a box to tick with a text beside it. A press
// anywhere on the two turns it about, as Space and Return do while it is
// active and the key of its label does at once. The targets hear of it by
// GA_ID and GA_Selected.
//
// CHECKBOX_BevelStyle, which is obsolete, and GA_BackFill are taken and
// ignored.

namespace hombre::reaction {

class CheckBox : public ClassLibrary {
public:
    static constexpr const char* kLeaf = "checkbox.gadget";

    // helper: sets Hombre up
    bool init(const Host&);

    u32 CHECKBOX_GetClass();  // gate: CHECKBOX_GetClass

private:
    struct Record {
        GadgetCommon common;
        Chars text;                // as given, with the key's mark
        i32 text_pen = -1;
        i32 fill_text_pen = -1;    // of the text while it is ticked
        i32 ground_pen = -1;
        bool text_left = false;
        bool invert = false;
        bool was_selected = false; // before it was pressed
        bool keys = false;         // the keyboard's, without the pointer
    };

    static void get_class_vector(void* ctx, m68k::Machine& m);
    u32 get_class_body() const { return class_ptr(); }
    static u32 dispatch(void* ctx, u32 cl, u32 object, u32 msg);
    u32 set(native::Bus& b, u32 object, u32 list, bool fresh);
    void domain(native::Bus& b, u32 cl, u32 object, u32 msg);
    void render(native::Bus& b, u32 object, u32 msg);
    void select(native::Bus& b, u32 object, u32 info, bool on);
    // Tells the targets of the state it is left in, and returns that.
    u32 finish(native::Bus& b, u32 object, u32 msg);
    u32 input(native::Bus& b, u32 object, u32 msg);

    Records<Record> records_;
};

}
