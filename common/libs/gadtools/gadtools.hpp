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

#include "../../m68k/cpu.hpp"
#include "../../types.hpp"
#include "../chrome_theme.hpp"
#include "../exec/exec.hpp"
#include "../native.hpp"
#include "../version.hpp"
#include "gadtools_lvo.hpp"

#include <vector>

// gadtools.library written in C++ for code run by the 68000 translator.
//
// It hands out visual info for a screen, makes the context gadget a
// gadget list starts with and the gadgets after it, filters and replies
// IntuiMessages, refreshes windows and draws bevel boxes. Buttons,
// checkboxes, cycle, palette, string, integer, scroller, slider and list
// view gadgets and text and number displays work; a gadget of another kind
// shows its frame and does nothing, and the first of each such kind logs
// "gadtools: gadget kind <n> not handled". Every other vector logs
// "gadtools: unimplemented LVO -<n>" and ends the run with Unimplemented.

namespace hombre {

class Graphics;
class Intuition;
struct ArrowReport;

namespace chrome {
enum class Arrow : u8;
}

// The parts of libraries/gadtools.h that ROM code making gadgets shares
// with the library.
namespace gadtools_defs {

// Gadget kinds (libraries/gadtools.h).
constexpr u32 GENERIC_KIND = 0;
constexpr u32 BUTTON_KIND = 1;
constexpr u32 CHECKBOX_KIND = 2;
constexpr u32 INTEGER_KIND = 3;
constexpr u32 LISTVIEW_KIND = 4;
constexpr u32 MX_KIND = 5;
constexpr u32 NUMBER_KIND = 6;
constexpr u32 CYCLE_KIND = 7;
constexpr u32 PALETTE_KIND = 8;
constexpr u32 SCROLLER_KIND = 9;
constexpr u32 SLIDER_KIND = 11;
constexpr u32 STRING_KIND = 12;
constexpr u32 TEXT_KIND = 13;
constexpr u32 kKinds = 14;

// struct NewGadget.
constexpr u32 ng_LeftEdge = 0;
constexpr u32 ng_TopEdge = 2;
constexpr u32 ng_Width = 4;
constexpr u32 ng_Height = 6;
constexpr u32 ng_GadgetText = 8;
constexpr u32 ng_TextAttr = 12;
constexpr u32 ng_GadgetID = 16;
constexpr u32 ng_Flags = 18;
constexpr u32 ng_VisualInfo = 22;
constexpr u32 ng_UserData = 26;
constexpr u32 NewGadget_SIZEOF = 30;

// Label placement, ng_Flags.
constexpr u32 PLACETEXT_LEFT = 0x1;
constexpr u32 PLACETEXT_RIGHT = 0x2;
constexpr u32 PLACETEXT_ABOVE = 0x4;
constexpr u32 PLACETEXT_BELOW = 0x8;
constexpr u32 PLACETEXT_IN = 0x10;

constexpr u32 GTTX_Text = 0x8008000B;
constexpr u32 GTCB_Checked = 0x80080004;
constexpr u32 GTST_String = 0x8008002D;
constexpr u32 GTST_MaxChars = 0x8008002E;
constexpr u32 GTIN_Number = 0x8008002F;
constexpr u32 GTIN_MaxChars = 0x80080030;
constexpr u32 GTLV_Labels = 0x80080006;
constexpr u32 GTLV_ShowSelected = 0x80080035;
constexpr u32 GTLV_Selected = 0x80080036;
constexpr u32 GTLV_ItemHeight = 0x8008004F;
constexpr u32 GTLV_MakeVisible = 0x8008004E;

// The frame around the rows of a list view.
constexpr i32 kListViewFrame = 2;
// The gap between a gadget and a label beside it.
constexpr i32 kGadgetLabelGap = 8;
// The size of a check box that is not scaled.
constexpr u32 kCheckBoxWidth = 26;
constexpr u32 kCheckBoxHeight = 11;

}

class GadTools {
public:
    // Makes gadtools.library and adds it to exec's library list. exec must
    // be initialised. False if exec runs out of memory or native ids.
    // helper: makes the library itself, no library function
    bool init(m68k::Machine& m, Exec& exec, Graphics& graphics);

    // helper: gives the base
    u32 gadtools_base() const { return base_; }

    // CreateMenusA, LayoutMenusA and FreeMenus for code that is not the
    // guest's: the strip made from the NewMenu array at array, the layout of
    // the strip starting at menu for the TextFont at font, which is the
    // default screen's for 0, and the end of a strip no window shows any
    // more. False for an empty or faulty array.
    u32 create_menus(u32 array);  // gate: CreateMenusA
    bool layout_menus(u32 menu, u32 font = 0);  // gate: LayoutMenusA
    void free_menus(u32 menu);  // gate: FreeMenus

    // CreateContext, CreateGadgetA, FreeGadgets and GT_RefreshWindow for
    // code that is not the guest's, with their arguments and results.
    u32 create_context(u32 list);  // gate: CreateContext
    u32 create_gadget(u32 kind, u32 previous, u32 new_gadget, u32 tags);  // gate: CreateGadgetA
    // GT_SetGadgetAttrsA for code that is not the guest's: the gadget of
    // the window takes the tags and is drawn again. False when they fault.
    bool set_gadget_attrs(u32 gadget, u32 window, u32 tags);  // gate: GT_SetGadgetAttrsA
    void free_gadgets(u32 first);  // gate: FreeGadgets
    void refresh_window(u32 window);  // gate: GT_RefreshWindow

    // Draws a gadget gadtools made, through rp of the window, as it stands:
    // Intuition calls it when a button is pressed or let go. False for a
    // GENERIC_KIND gadget, which its program draws, as Intuition does any
    // other boolean gadget.
    // It may do so outside the program's task: the rows of a list view the
    // program's hook draws stay as they are until the program fetches its
    // messages.
    // helper: draws a gadget from gadtools' own data
    bool render(u32 window, u32 rp, u32 gadget) {
        return draw_gadget(window, rp, gadget, false);
    }
    // helper: the render callback
    static bool render_gadget(void* ctx, u32 window, u32 rp, u32 gadget) {
        return static_cast<GadTools*>(ctx)->render(window, rp, gadget);
    }
    // A click let go over a gadget gadtools made, at x, y of its box: the
    // gadget takes its new state and gives the code of its IDCMP_GADGETUP.
    // False when the click sends none.
    // helper: feeds a click
    bool release(u32 window, u32 gadget, i32 x, i32 y, u16& code);
    // A scroller or slider takes its state from where Intuition moved its
    // knob to, and gives the code its messages carry.
    // helper: reads a gadget's state
    u16 prop_code(u32 gadget);
    // The same for a prop gadget of the window; false for a list view's
    // scroller, which scrolls the list and sends no message.
    // helper: feeds a prop move
    bool prop_moved(u32 window, u32 gadget, u16& code);
    // helper: the prop callback
    static bool prop_gadget_moved(void* ctx, u32 window, u32 gadget, u16& code) {
        return static_cast<GadTools*>(ctx)->prop_moved(window, gadget, code);
    }
    // Intuition, which draws the scrollers and string gadgets gadtools
    // makes when their attributes change.
    // helper: sets Hombre up
    void set_intuition(Intuition* intuition) { intuition_ = intuition; }
    // helper: the release callback
    static bool release_gadget(void* ctx, u32 window, u32 gadget, i32 x, i32 y, u16& code) {
        return static_cast<GadTools*>(ctx)->release(window, gadget, x, y, code);
    }
    // A click on a gadget gadtools made, at x, y of its box: a set of radio
    // buttons chooses the one under it and gives its ordinal as the code of
    // its IDCMP_GADGETDOWN. False when the click sends none.
    // helper: feeds a click
    bool press(u32 window, u32 gadget, i32 x, i32 y, u16& code);
    // helper: the press callback
    static bool press_gadget(void* ctx, u32 window, u32 gadget, i32 x, i32 y, u16& code) {
        return static_cast<GadTools*>(ctx)->press(window, gadget, x, y, code);
    }
    // One of a list view's or scroller's arrows, held down in the window:
    // step moves it on. The messages of a scroller's arrow are the scroller's
    // and carry its top; a list view's sends none. False for any other gadget.
    // helper: feeds a held arrow
    bool arrow(u32 window, u32 gadget, bool step, ArrowReport& report);
    // helper: the arrow callback
    static bool arrow_gadget(void* ctx, u32 window, u32 gadget, bool step, ArrowReport& report) {
        return static_cast<GadTools*>(ctx)->arrow(window, gadget, step, report);
    }
    // The wheel turned steps notches over a gadget gadtools made, up for
    // positive: a list view, or its scroller or arrows, scrolls a row a
    // notch and sends no message; a slider's level moves a step a notch, up
    // for more, and a scroller's top a step, up towards the start, and
    // report and code ask for the GADGETUP a drag ends with. False for any
    // other gadget.
    // helper: feeds a wheel notch
    bool wheel(u32 window, u32 gadget, i32 steps, u16& code, bool& report);
    // helper: the wheel callback
    static bool wheel_gadget(void* ctx, u32 window, u32 gadget, i32 steps, u16& code,
                             bool& report) {
        return static_cast<GadTools*>(ctx)->wheel(window, gadget, steps, code, report);
    }

private:
    friend struct GadToolsNatives;

    // The font a menu strip is laid out for, with the height and width of
    // its cells, and the TextAttr its items' IntuiTexts are to name, 0 for
    // none.
    struct MenuFont {
        u32 font;
        u32 text_attr;
        u32 height;
        u32 cell;
    };
    MenuFont menu_font(u32 font, u32 text_attr) const;
    bool layout_strip(u32 menu, const MenuFont& font);

    u32 create_menus_body(u32 array);
    bool layout_menus_body(u32 menu, u32 font);
    void free_menus_body(u32 menu);
    u32 create_context_body(u32 list);
    u32 create_gadget_body(u32 kind, u32 previous, u32 new_gadget, u32 tags);
    bool set_gadget_attrs_body(u32 gadget, u32 window, u32 tags);
    void free_gadgets_body(u32 first);
    void refresh_window_body(u32 window);

    // The skin a gadget of the RastPort draws in: the depth's, but Classic
    // where a screen the program recoloured owns no chrome pens.
    chrome::Skin gadget_skin(u32 rp) const;
    void draw_cycle(native::Bus& b, u32 rp, u32 gadget, i32 left, i32 top, i32 right,
                    i32 bottom, i32 baseline, bool selected, u32 font, bool disabled);
    void draw_checkbox(u32 rp, i32 left, i32 top, i32 right, i32 bottom, bool selected,
                       chrome::Skin skin);
    void draw_mx(native::Bus& b, u32 rp, u32 gadget, i32 left, i32 top, i32 width, u32 font,
                 chrome::Skin skin);
    void draw_palette(native::Bus& b, u32 rp, u32 gadget, i32 left, i32 top, i32 right,
                      i32 bottom);
    // Draws a gadget; in_program tells that a function the program called
    // does, so that the program's own code may be run.
    bool draw_gadget(u32 window, u32 rp, u32 gadget, bool in_program);
    // The rows, drawn by the program's hook unless hook is null.
    class RowHook;
    void draw_list(native::Bus& b, u32 rp, u32 gadget, i32 left, i32 top, i32 right,
                   i32 bottom, u32 font, RowHook* hook);
    void draw_list_rows(native::Bus& b, u32 window, u32 rp, u32 gadget);
    void draw_list_edge(u32 rp, i32 left, i32 top, i32 right, i32 bottom);
    void draw_arrow(native::Bus& b, u32 rp, i32 left, i32 top, i32 width, i32 height,
                    chrome::Arrow arrow, bool pressed);
    bool scroll_by(native::Bus& b, u32 window, u32 gadget, i32 steps, u16& code);
    void step_list(native::Bus& b, u32 window, u32 arrow);
    void draw_list_view(native::Bus& b, u32 window, u32 gadget, bool in_program);
    void ghost(u32 rp, u32 flags, i32 left, i32 top, i32 right, i32 bottom);
    // A slider's level as text beside its box, when it has a level format.
    void draw_slider_level(native::Bus& b, u32 rp, u32 gadget);
    u32 level_text(native::Bus& b, u32 gadget, i32 level, char* out, u32 capacity);
    i32 displayed_level(native::Bus& b, u32 gadget, i32 level);
    // Draws the levels of sliders moved since the program last fetched a
    // message from port, whose level text needs its own function.
    void draw_pending_levels(native::Bus& b, u32 port);
    // A list view whose rows a hook of the program draws. Input and
    // Intuition's refreshes only note in window that its rows are to be
    // drawn, and send a message from its scroller to have the program fetch
    // its messages, which draws them. window is 0 for nothing to draw, told
    // the window the last message was of.
    struct HookedList {
        u32 list;
        u32 scroller;
        u32 window;
        u32 told;
    };
    HookedList* hooked_list(u32 list);
    void keep_hooked_list(native::Bus& b, u32 list);
    void forget_hooked_list(u32 list);
    void queue_list(u32 window, u32 list);
    void draw_pending_lists(native::Bus& b, u32 port);
    // Whether the message is one queue_list sent.
    bool is_list_message(native::Bus& b, u32 message) const;
    // The font of the VisualInfo at vi; the default screen's for 0 or for
    // what is no VisualInfo, and 0, the built-in font, without one.
    u32 visual_font(native::Bus& b, u32 vi) const;

    static constexpr u32 kVectors = gadtools_lvo::GT_GetGadgetAttrsA / 6;

    m68k::Machine* machine_ = nullptr;
    Exec* exec_ = nullptr;
    // How exec gives back a VisualInfo of a program it ends; 0 when exec
    // had no room for it.
    u8 visual_info_release_ = 0;
    Graphics* graphics_ = nullptr;
    Intuition* intuition_ = nullptr;
    u32 base_ = 0;
    bool unhandled_kinds_[14]{};
    // Sliders with a level function Intuition moved: the function runs in
    // the program's own task, when it next fetches a message.
    struct PendingLevel {
        u32 window;
        u32 gadget;
    };
    static constexpr u32 kPendingLevels = 256;
    std::vector<PendingLevel> pending_levels_;
    std::vector<HookedList> hooked_lists_;
    NativeVector vectors_[kVectors]{};
    FunctionSlot slots_[kVectors]{};
};

}
