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

#include "../core/scrollbar.hpp"
#include "class_library.hpp"
#include "reaction_ndk.hpp"

// gadgets/scroller.gadget: a bar to scroll with, or with a Visible of 1 a
// slider. Its targets hear of SCROLLER_Top each time it changes, with
// OPUF_INTERIM while the user has hold of it. Under propgclass's names
// PGA_Top, PGA_Visible, PGA_Total and PGA_Freedom do the same as its own.
//
// SCROLLER_Stretch is taken and ignored: the bar always fills its box.
// SCROLLER_SignalTaskBit may be a signal's number or its mask.

namespace hombre::reaction {

inline constexpr u32 SCROLLER_Dummy = REACTION_Dummy + 0x5000;
inline constexpr u32 SCROLLER_Top = SCROLLER_Dummy + 1;
inline constexpr u32 SCROLLER_Visible = SCROLLER_Dummy + 2;
inline constexpr u32 SCROLLER_Total = SCROLLER_Dummy + 3;
inline constexpr u32 SCROLLER_Orientation = SCROLLER_Dummy + 4;
inline constexpr u32 SCROLLER_Arrows = SCROLLER_Dummy + 5;
inline constexpr u32 SCROLLER_Stretch = SCROLLER_Dummy + 6;
inline constexpr u32 SCROLLER_ArrowDelta = SCROLLER_Dummy + 7;
inline constexpr u32 SCROLLER_SignalTask = SCROLLER_Dummy + 10;
inline constexpr u32 SCROLLER_SignalTaskBit = SCROLLER_Dummy + 11;
inline constexpr u32 SORIENT_HORIZ = 2;
inline constexpr u32 SORIENT_VERT = 4;

class Scroller : public ClassLibrary {
public:
    static constexpr const char* kLeaf = "scroller.gadget";

    // helper: sets Hombre up
    bool init(const Host&);

    u32 SCROLLER_GetClass();  // gate: SCROLLER_GetClass

private:
    struct Record {
        GadgetCommon common;
        sombrero::ScrollRange range;
        bool upright = true;
        bool arrows = true;
        u32 delta = 1;
        u32 task = 0;
        u32 signals = 0;
        sombrero::ScrollBar::Part held = sombrero::ScrollBar::Part::None;
        i32 grab = 0;   // from the knob's beginning to the pointer
        u32 ticks = 0;  // since the button went down
    };

    static void get_class_vector(void* ctx, m68k::Machine& m);
    u32 get_class_body() const { return class_ptr(); }
    static u32 dispatch(void* ctx, u32 cl, u32 object, u32 msg);
    u32 set(native::Bus& b, u32 object, u32 list);
    bool get(u32 object, u32 attr, u32& value) const;
    void domain(native::Bus& b, u32 cl, u32 object, u32 msg);
    void render(native::Bus& b, u32 object, u32 msg);
    // GM_RENDER of the bar alone where its place is all that changed.
    void update(native::Bus& b, u32 object, u32 info, u32 how);
    // Scrolls to top; the targets and the task hear of a change.
    bool move(native::Bus& b, u32 object, u32 info, u32 top, bool interim);
    bool step(native::Bus& b, u32 object, u32 info, i64 by, bool interim);
    void repeat(native::Bus& b, u32 object, u32 info, i32 x, i32 y);
    void notify(native::Bus& b, u32 object, u32 info, bool interim);
    u32 go_active(native::Bus& b, u32 object, u32 msg);
    u32 input(native::Bus& b, u32 object, u32 msg);
    u32 wheel(native::Bus& b, u32 object, u32 msg);
    static sombrero::ScrollBar bar_of(const Record&, const Rect& box);

    Records<Record> records_;
};

}
