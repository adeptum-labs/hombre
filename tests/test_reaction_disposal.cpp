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

// Every class of the toolkit when its superclass, which programs may patch,
// disposes of the object in the middle of a method.

#include "form_rig.hpp"

using namespace reaction_test;

namespace {

void a_superclass_disposes_of_the_object() {
    FormRig s;
    for (const char* name :
         {"gadgets/scroller.gadget", "gadgets/speedbar.gadget", "gadgets/listbrowser.gadget",
          "gadgets/getfile.gadget", "gadgets/getfont.gadget", "gadgets/getscreenmode.gadget",
          "images/bitmap.image"}) {
        CHECK(s.r.exec.open_library(name, 0) != 0);
    }
    const u32 rows = s.guest(8);
    s.r.put32(rows, s.str("Row"));
    const TagList tags{{GA_ID, 3},          {GA_Text, s.str("Text")},
                       {GA_Disabled, 0},    {STRINGA_TextVal, s.str("Value")},
                       {INTEGER_Number, 4}, {CHOOSER_LabelArray, rows},
                       {CHOOSER_PopUp, 1},  {RADIOBUTTON_LabelArray, rows},
                       {GA_ReadOnly, 0},    {FUELGAUGE_Level, 7},
                       {BITMAP_Width, 8},   {BITMAP_Height, 8},
                       {BITMAP_BitMap, s.r.graphics.alloc_bitmap(8, 8, 8, BMF_CLEAR, 0)}};
    const u32 list = s.list(tags);
    s.open_window(200, 100, kIdcmp);
    const u32 info = s.r.intuition.make_gadget_info(s.window);
    Killer mine(s, s.boopsi().find_class_named("rootclass"), "mine");
    auto& c = s.classes;
    u32 killed = 0;
    for (const u32 cl :
         {c.layout.class_ptr(0), c.layout.class_ptr(1), c.bevel.class_ptr(), c.label.class_ptr(),
          c.space.class_ptr(), c.button.class_ptr(), c.tabs.class_ptr(), c.window.class_ptr(),
          c.string.class_ptr(), c.integer.class_ptr(), c.checkbox.class_ptr(),
          c.radio.class_ptr(), c.fuelgauge.class_ptr(), c.chooser.class_ptr(),
          c.scroller.class_ptr(), c.bitmap.class_ptr(), c.speedbar.class_ptr(),
          c.listbrowser.class_ptr(), c.files.class_ptr(), c.fonts.class_ptr(),
          c.modes.class_ptr()}) {
        CHECK(cl != 0);
        const u32 super = s.r.get32(cl + cl_Super);
        for (const u32 method : {OM_SET, OM_UPDATE, OM_NOTIFY, OM_GET, GM_HITTEST, GM_HELPTEST,
                                 GM_LAYOUT, GM_DOMAIN, GM_GOACTIVE, GM_GOINACTIVE}) {
            const u32 object = s.make(cl, tags);
            s.r.put32(mine.cl + cl_Super, super);
            s.r.put32(cl + cl_Super, mine.cl);
            mine.method = method;
            mine.kill = object;
            const u32 before = mine.seen;
            const u32 storage = s.guest(16);
            const bool sets = method == OM_SET || method == OM_UPDATE || method == OM_NOTIFY;
            s.send(object, {method, sets ? list : method == OM_GET ? 0x80FFFFFF : info,
                            sets ? info : storage, 0, storage, 0, 0});
            s.r.put32(cl + cl_Super, super);
            CHECK(!sets || mine.seen != before);
            killed += mine.seen - before;
            if (std::exchange(mine.kill, 0) != 0) {
                s.boopsi().dispose_object(object);
            }
        }
    }
    CHECK(killed >= 21 * 3);
    s.r.intuition.free_gadget_info(info);
}

}

int main() {
    a_superclass_disposes_of_the_object();
    return check::finish("test_reaction_disposal");
}
