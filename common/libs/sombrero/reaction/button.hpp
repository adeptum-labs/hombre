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

// gadgets/button.gadget: a button with a text, an image, a number, a BitMap,
// one of the marks of BUTTON_AutoButton or a run of images one of which is
// shown. A push button stays in until it is pressed again. The text is
// copied when it is set.
//
// BUTTON_SoftStyle is taken and ignored. BAG_CANCELBOX shows a cross.

namespace hombre::reaction {

// The marks that tell what a button pops up, in the middle of a box, for
// the gadgets that have such a button too.
inline constexpr i32 kMarkWidth = 14;
inline constexpr i32 kMarkHeight = 9;
void paint_mark(const sombrero::Canvas&, const Rect& box, u32 mark, u8 pen);

class Button : public ClassLibrary {
public:
    static constexpr const char* kLeaf = "button.gadget";

    // helper: sets Hombre up
    bool init(const Host&);

    u32 BUTTON_GetClass();  // gate: BUTTON_GetClass

private:
    struct Record {
        GadgetCommon common;
        Chars text;                   // as given, with the key's mark
        Chars domain_text;
        u32 args = 0;
        bool has_integer = false;
        i32 integer = 0;
        u32 bitmap = 0;
        u32 mark = 0;                 // BAG_, 0 for none
        bool push = false;
        bool transparent = false;
        bool padded = false;
        u32 bevel = BVS_BUTTON;
        u32 justification = BCJ_CENTER;
        i32 text_pen = -1;
        i32 ground_pen = -1;
        i32 fill_text_pen = -1;
        i32 fill_pen = -1;
        bool anim = false;
        u32 images = 0;
        u32 selected_images = 0;
        u32 image_count = 0;
        u32 image_at = 0;
        bool was_selected = false;    // before it was pressed
        bool keys = false;            // the keyboard's, without the pointer
    };

    static void get_class_vector(void* ctx, m68k::Machine& m);
    u32 get_class_body() const { return class_ptr(); }
    static u32 dispatch(void* ctx, u32 cl, u32 object, u32 msg);
    u32 set(u32 object, u32 list);
    void domain(native::Bus& b, u32 cl, u32 object, u32 msg);
    void render(native::Bus& b, u32 object, u32 msg);
    void select(native::Bus& b, u32 object, u32 info, bool on);
    u32 finish(native::Bus& b, u32 object, u32 msg);
    u32 input(native::Bus& b, u32 object, u32 msg);
    Chars label(native::Bus& b, const Record&);
    u32 image_of(native::Bus& b, u32 object, const Record&, bool selected);

    Records<Record> records_;
};

}
