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

// images/bevel.image: the frames round gadgets and groups, with a title in
// the frame or inside it, and the bars that part objects. Its public part
// besides the class is for the other classes, which draw their frames the
// same way without an object of it.
//
// BEVEL_FillPattern, IA_APattern, BEVEL_SoftStyle, BEVEL_ColorMap and
// BEVEL_Flags are taken and ignored: a frame is filled plainly, as the theme
// has it.

namespace hombre::reaction {

struct BevelLook {
    u32 style = BVS_BUTTON;
    std::vector<u8> label;
    u32 label_place = BVJ_TOP_CENTER;
    i32 text_pen = -1;
    i32 fill_pen = -1;
    bool filled = false;
};

sombrero::Frame bevel_frame(u32 style);
// What the frame and its title take of the box.
sombrero::Edges bevel_edges(const BevelLook&, i32 font_height);
void paint_bevel(const sombrero::Canvas&, const sombrero::Font&, const BevelLook&, const Rect& box,
                 sombrero::State);

class Bevel : public ClassLibrary {
public:
    static constexpr const char* kLeaf = "bevel.image";

    // helper: sets Hombre up
    bool init(const Host&);

    u32 BEVEL_GetClass();  // gate: BEVEL_GetClass

    // Whether the image is a bevel, and then its least size and the
    // directions a layout may stretch it in.
    // helper: for the layout group that places it
    bool extent(u32 image, i32& width, i32& height, bool& wide, bool& high);

private:
    struct Record {
        BevelLook look;
        u32 text_attr = 0;
        u32 font = 0;
        i32 light_pen = -1;
        i32 dark_pen = -1;
        bool recessed = false;
        bool edges_only = false;
    };

    static void get_class_vector(void* ctx, m68k::Machine& m);
    u32 get_class_body() const { return class_ptr(); }
    static u32 dispatch(void* ctx, u32 cl, u32 object, u32 msg);
    u32 set(u32 object, u32 list);
    bool get(native::Bus& b, u32 object, u32 attr, u32& value);
    void draw(native::Bus& b, u32 object, u32 msg, bool framed);

    Records<Record> records_;
};

}
