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

// gadgets/space.gadget: a place in a layout for a program to draw in, itself
// or through SPACE_RenderHook, that tells its targets where the pointer is
// while the button is held in it.
//
// It takes the button only when someone hears of it: it has an ICA_TARGET,
// or GA_RelVerify or GA_Immediate. Otherwise the window gets the button, as
// a program that draws there itself wants.

namespace hombre::reaction {

class Space : public ClassLibrary {
public:
    static constexpr const char* kLeaf = "space.gadget";

    // helper: sets Hombre up
    bool init(const Host&);

    u32 SPACE_GetClass();  // gate: SPACE_GetClass

private:
    struct Record {
        GadgetCommon common;
        i32 least_width = 6;
        i32 least_height = 4;
        bool transparent = false;
        u32 hook = 0;
        u32 bevel = BVS_NONE;
    };

    static void get_class_vector(void* ctx, m68k::Machine& m);
    u32 get_class_body() const { return class_ptr(); }
    static u32 dispatch(void* ctx, u32 cl, u32 object, u32 msg);
    u32 set(u32 object, u32 list);
    bool get(native::Bus& b, u32 cl, u32 object, u32 attr, u32& value);
    void render(native::Bus& b, u32 object, u32 msg);
    void notify(native::Bus& b, u32 object, u32 msg, bool interim);

    Records<Record> records_;
};

}
