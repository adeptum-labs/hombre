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

// gadgets/speedbar.gadget: a row or a column of small buttons, whose nodes
// the library makes and the program keeps in an exec List of its own. Where
// not all buttons fit, an arrow at each end, the wheel, and dragging with a
// shift key held scroll them.
//
// SPEEDBAR_Top, SPEEDBAR_Visible and SPEEDBAR_Total count the buttons that
// are not hidden. Targets hear of all three when one changes, and of
// SPEEDBAR_Selected and SPEEDBAR_SelectedNode when a button is chosen. A
// node's SBNA_Spacer leaves a gap in place of a button and SBNA_Separator
// draws a line. SBNA_HintInfo is a text, as GA_GadgetHelpText of a node is:
// window.class shows it over the button.
//
// SPEEDBAR_StrumBar is taken and ignored, as documented. The library's nodes
// show their number in ln_Pri, which holds only its low byte; the whole
// number is SBNA_ButtonID.

namespace hombre::reaction {

inline constexpr u32 SPEEDBAR_Dummy = REACTION_Dummy + 0x13000;
inline constexpr u32 SPEEDBAR_Buttons = SPEEDBAR_Dummy + 1;
inline constexpr u32 SPEEDBAR_Orientation = SPEEDBAR_Dummy + 2;
inline constexpr u32 SPEEDBAR_Background = SPEEDBAR_Dummy + 3;
inline constexpr u32 SPEEDBAR_Window = SPEEDBAR_Dummy + 4;
inline constexpr u32 SPEEDBAR_StrumBar = SPEEDBAR_Dummy + 5;
inline constexpr u32 SPEEDBAR_OnButton = SPEEDBAR_Dummy + 6;
inline constexpr u32 SPEEDBAR_OffButton = SPEEDBAR_Dummy + 7;
inline constexpr u32 SPEEDBAR_ScrollLeft = SPEEDBAR_Dummy + 8;
inline constexpr u32 SPEEDBAR_ScrollRight = SPEEDBAR_Dummy + 9;
inline constexpr u32 SPEEDBAR_Top = SPEEDBAR_Dummy + 10;
inline constexpr u32 SPEEDBAR_Visible = SPEEDBAR_Dummy + 11;
inline constexpr u32 SPEEDBAR_Total = SPEEDBAR_Dummy + 12;
inline constexpr u32 SPEEDBAR_Help = SPEEDBAR_Dummy + 13;
inline constexpr u32 SPEEDBAR_BevelStyle = SPEEDBAR_Dummy + 14;
inline constexpr u32 SPEEDBAR_Selected = SPEEDBAR_Dummy + 15;
inline constexpr u32 SPEEDBAR_SelectedNode = SPEEDBAR_Dummy + 16;
inline constexpr u32 SPEEDBAR_EvenSize = SPEEDBAR_Dummy + 17;
inline constexpr u32 SPEEDBAR_Font = SPEEDBAR_Dummy + 18;
inline constexpr u32 SPEEDBAR_TopNode = SPEEDBAR_Dummy + 19;
inline constexpr u32 SPEEDBAR_ButtonType = SPEEDBAR_Dummy + 20;
inline constexpr u32 SPEEDBAR_HorizPadding = SPEEDBAR_Dummy + 21;
inline constexpr u32 SPEEDBAR_VertPadding = SPEEDBAR_Dummy + 22;
inline constexpr u32 SPEEDBAR_ButtonBevelStyle = SPEEDBAR_Dummy + 0x801;
inline constexpr u32 SBORIENT_HORIZ = 0;
inline constexpr u32 SBORIENT_VERT = 1;
inline constexpr u32 SBTYPE_BOTH = 0;
inline constexpr u32 SBTYPE_TEXT = 1;
inline constexpr u32 SBTYPE_IMAGE = 2;

inline constexpr u32 SBNA_Dummy = 0x80010000;
inline constexpr u32 SBNA_Left = SBNA_Dummy + 1;
inline constexpr u32 SBNA_Top = SBNA_Dummy + 2;
inline constexpr u32 SBNA_Width = SBNA_Dummy + 3;
inline constexpr u32 SBNA_Height = SBNA_Dummy + 4;
inline constexpr u32 SBNA_UserData = SBNA_Dummy + 5;
inline constexpr u32 SBNA_Enabled = SBNA_Dummy + 6;
inline constexpr u32 SBNA_Spacing = SBNA_Dummy + 7;
inline constexpr u32 SBNA_Highlight = SBNA_Dummy + 8;
inline constexpr u32 SBNA_Image = SBNA_Dummy + 9;
inline constexpr u32 SBNA_SelImage = SBNA_Dummy + 10;
inline constexpr u32 SBNA_Help = SBNA_Dummy + 11;
inline constexpr u32 SBNA_Toggle = SBNA_Dummy + 12;
inline constexpr u32 SBNA_Selected = SBNA_Dummy + 13;
inline constexpr u32 SBNA_MXGroup = SBNA_Dummy + 14;
inline constexpr u32 SBNA_Disabled = SBNA_Dummy + 15;
inline constexpr u32 SBNA_Text = SBNA_Dummy + 16;
inline constexpr u32 SBNA_Spacer = SBNA_Dummy + 17;
inline constexpr u32 SBNA_Separator = SBNA_Dummy + 18;
inline constexpr u32 SBNA_HintInfo = SBNA_Dummy + 19;
inline constexpr u32 SBNA_ButtonID = SBNA_Dummy + 20;
inline constexpr u32 SBH_NONE = 0;
inline constexpr u32 SBH_BACKFILL = 1;
inline constexpr u32 SBH_RECESS = 2;
inline constexpr u32 SBH_IMAGE = 3;
inline constexpr u32 SBM_SETNODEATTRS = 0x58000A;

class SpeedBar : public ClassLibrary {
public:
    static constexpr const char* kLeaf = "speedbar.gadget";

    // helper: sets Hombre up
    bool init(const Host&);

    u32 SPEEDBAR_GetClass();                             // gate: SPEEDBAR_GetClass
    u32 AllocSpeedButtonNodeA(u32 number, u32 tags);     // gate: AllocSpeedButtonNodeA
    void FreeSpeedButtonNode(u32 node);                  // gate: FreeSpeedButtonNode
    void SetSpeedButtonNodeAttrsA(u32 node, u32 tags);   // gate: SetSpeedButtonNodeAttrsA
    void GetSpeedButtonNodeAttrsA(u32 node, u32 tags);   // gate: GetSpeedButtonNodeAttrsA

private:
    enum class Held : u8 { None, Button, Less, More, Drag };
    struct Record {
        GadgetCommon common;
        u32 buttons = 0;  // the program's List, 0 for none
        bool upright = false;
        i32 ground = -1;
        u32 window = 0;
        u32 bevel = BVS_BUTTON;
        u32 button_bevel = BVS_BUTTON;
        u32 font = 0;  // the program's
        u32 type = SBTYPE_BOTH;
        i32 pad_x = 2;
        i32 pad_y = 2;
        bool even = false;
        u32 top = 0;
        i32 chosen = -1;  // the last button's number
        u32 chosen_node = 0;
        u32 hinted = 0;   // the node the pointer is over
        // What the targets were told last.
        u32 told_top = 0;
        u32 told_shown = 0;
        u32 told_total = 0;

        Held held = Held::None;
        u32 node = 0;       // under Held::Button
        bool over = false;  // whether the pointer is still on it
        u32 ticks = 0;
        i32 grab = 0;       // where a drag began, and at which button
        u32 grab_top = 0;
        // The window whose title shows a button's help, and its own title.
        u32 titled = 0;
        u32 title = 0;
    };
    // A button's place along the bar, from the first button's beginning.
    struct Slot {
        u32 node = 0;
        i32 at = 0;
        i32 length = 0;
    };
    struct Strip {
        NothrowArray<Slot> slots;
        Rect room{0, 0, -1, -1};  // for the buttons
        Rect less{0, 0, -1, -1};  // the arrows, empty where all fit
        Rect more{0, 0, -1, -1};
        i32 length = 0;  // of all buttons
        i32 thick = 0;
        u32 top = 0;
        u32 shown = 0;
        u32 last_top = 0;
        bool upright = false;
    };

    static void get_class_vector(void* ctx, m68k::Machine& m);
    static void alloc_node_vector(void* ctx, m68k::Machine& m);
    static void free_node_vector(void* ctx, m68k::Machine& m);
    static void set_node_vector(void* ctx, m68k::Machine& m);
    static void get_node_vector(void* ctx, m68k::Machine& m);
    u32 get_class_body() const { return class_ptr(); }
    u32 alloc_node_body(u32 number, u32 tags);
    void free_node_body(u32 node);
    void set_node_body(u32 node, u32 tags);
    void get_node_body(u32 node, u32 tags);
    static bool node_ok(native::Bus& b, u32 node);

    static u32 dispatch(void* ctx, u32 cl, u32 object, u32 msg);
    u32 set(native::Bus& b, u32 object, u32 list);
    static bool take(Record&, u32 tag, u32 data);
    bool get(native::Bus& b, u32 object, u32 attr, u32& value) const;
    void domain(native::Bus& b, u32 cl, u32 object, u32 msg);

    // Where the buttons are in the box. Runs no program's code.
    Strip strip_of(native::Bus& b, const Record&, const Rect& box, u32 draw_info) const;
    void measure(native::Bus& b, const Record&, u32 node, const sombrero::Font&, i32& width,
                 i32& height) const;
    static Rect place_of(const Strip&, u32 slot);
    static u32 slot_at(const Strip&, i32 x, i32 y);
    Strip strip_now(native::Bus& b, u32 object, u32 info) const;
    static bool pressed(native::Bus& b, const Record&, u32 node);

    void render(native::Bus& b, u32 object, u32 msg);
    void render_button(native::Bus& b, u32 object, u32 rp, u32 draw_info, u32 node,
                       const Rect& place, const Rect& room);
    void update(native::Bus& b, u32 object, u32 info, u32 how);
    void scroll(native::Bus& b, u32 object, u32 info, i64 top);
    void tell_place(native::Bus& b, u32 object, u32 info);
    void show_help(native::Bus& b, u32 object, bool on);
    void choose(native::Bus& b, u32 object, u32 info, u32 node);
    u32 go_active(native::Bus& b, u32 object, u32 msg);
    u32 input(native::Bus& b, u32 object, u32 msg);
    u32 wheel(native::Bus& b, u32 object, u32 msg);

    Records<Record> records_;
};

}
