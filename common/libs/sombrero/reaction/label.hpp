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

#include "class_library.hpp"
#include "reaction_ndk.hpp"

// images/label.image: lines of text and images, mixed, as one image that is
// as large as they need. The text is copied when the label is made.
//
// A label has room for as much text as one string may be long, whatever number
// of tags bring it, and for as many pieces; OM_NEW fails for more.
//
// LABEL_Mapping and LABEL_SoftStyle are taken and ignored, and the text is
// drawn over what is there whatever IA_Mode says.

namespace hombre::reaction {

class Label : public ClassLibrary {
public:
    static constexpr const char* kLeaf = "label.image";

    // helper: sets Hombre up
    bool init(const Host&);

    u32 LABEL_GetClass();  // gate: LABEL_GetClass

private:
    // A run of text on one line, or an image.
    struct Piece {
        bool starts_line = false;
        // Its characters in the label's text.
        u32 from = 0;
        u32 length = 0;
        i32 key = -1;
        u32 font = 0;
        i32 pen = -1;  // -1 for the usual one
        u32 image = 0;
        bool dispose = false;
        i32 gap = 0;   // over the line it starts
        // Its place in the label.
        Rect place{0, 0, -1, -1};
    };
    struct Content {
        NothrowArray<u8> text;
        NothrowArray<Piece> pieces;
        NothrowArray<u32> fonts;  // opened, to be closed
        u32 draw_info = 0;
        u32 justification = LJ_LEFT;
        u8 key = 0;
    };
    // A drawing keeps the content while it runs.
    using Record = sombrero::Shared<Content>;

    static void get_class_vector(void* ctx, m68k::Machine& m);
    u32 get_class_body() const { return class_ptr(); }
    static u32 dispatch(void* ctx, u32 cl, u32 object, u32 msg);
    bool build(u32 list, Content&);
    // Adds a line of text, which may have the key's mark in it.
    static bool add_line(Content&, Piece, const u8* chars, u32 length, u8 underscore);
    void place(native::Bus& b, u32 object, Content&);
    void close(const Content&);
    void draw(native::Bus& b, u32 object, u32 msg);
    void dispose(u32 object);

    Records<Record> records_;
};

}
