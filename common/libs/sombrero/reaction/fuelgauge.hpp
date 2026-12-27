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

// gadgets/fuelgauge.gadget: how far something has come, with a text or the
// level of a hundred over it. GA_Text is formatted with FUELGAUGE_VarArgs
// each time the gauge is drawn, of whatever length. It takes no input.
//
// GA_BackFill is taken and ignored.

namespace hombre::reaction {

class FuelGauge : public ClassLibrary {
public:
    static constexpr const char* kLeaf = "fuelgauge.gadget";

    // helper: sets Hombre up
    bool init(const Host&);

    u32 FUELGAUGE_GetClass();  // gate: FUELGAUGE_GetClass

private:
    struct Record {
        GadgetCommon common;
        Chars text;
        u32 args = 0;
        i32 least = 0;
        i32 most = 100;
        i32 level = 0;
        bool upright = false;
        bool percent = true;
        u32 ticks = 4;
        bool half_ticks = false;
        i32 tick_size = 5;
        i32 tick_pen = -1;
        i32 text_pen = -1;
        i32 fill_pen = -1;
        i32 empty_pen = -1;
        bool centred = false;
    };

    static void get_class_vector(void* ctx, m68k::Machine& m);
    u32 get_class_body() const { return class_ptr(); }
    static u32 dispatch(void* ctx, u32 cl, u32 object, u32 msg);
    u32 set(native::Bus& b, u32 object, u32 list);
    bool get(native::Bus& b, u32 object, u32 attr, u32& value);
    void domain(native::Bus& b, u32 cl, u32 object, u32 msg);
    void render(native::Bus& b, u32 object, u32 msg);

    Records<Record> records_;
};

}
