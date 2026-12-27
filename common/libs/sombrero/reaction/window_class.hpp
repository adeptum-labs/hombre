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

// classes/window.class: a window as an object. It holds the outermost layout
// group, opens a window that fits it and tells the program with
// WM_HANDLEINPUT what the user did.
//
// The window is made to the group's sizes: no smaller than its least and no
// larger than its most, or than the screen. A window that was open before
// opens again where it was, in the size it had; until then WINDOW_Position
// or WA_Left and WA_Top say where. WA_Width and WA_Height, and those of a
// WA_WindowBox, are the size inside the borders.
//
// The layout group belongs to the window object from WINDOW_Layout on, which
// disposes of it. One that has another owner is refused, and one that
// another takes its place of is let go of, not disposed of.
//
// WM_HANDLEINPUT takes only the messages of its own window from the port,
// so that any number may share one. It always tells of the close gadget, the
// iconify gadget, a gadget let go and a menu pick; of the rest only what
// WA_IDCMP asks for. IDCMP_VANILLAKEY and IDCMP_RAWKEY give the keys that no
// gadget of the layout takes.
//
// The hooks get the window object as theirs and the message: that of
// WINDOW_IDCMPHook before the message is looked at; what it returns is
// ignored, WINDOW_InterpretIDCMPHook too. WINDOW_PreRefreshHook runs before
// the gadgets are drawn anew and WINDOW_PostRefreshHook after, as their
// names say; the texts of the class's documentation have them the other way
// round.
//
// The border scrollers need the wide borders a size gadget makes: a window
// without one shows none. They have no arrows. WINDOW_VertObject and
// WINDOW_HorizObject give them whether they show or not.
//
// To become an icon a window needs WINDOW_AppPort and a running Workbench.
//
// Taken and ignored: WINDOW_TextAttr, WINDOW_BackFillName, WA_BackFill,
// WA_GimmeZeroZero with a layout, WA_Hidden, WA_MenuHelp, WA_NotifyDepth and
// the tags that only AmigaOS 4 knows. WM_SNAPSHOT returns 0.

namespace hombre::reaction {

class Window : public ClassLibrary {
public:
    static constexpr const char* kLeaf = "window.class";

    // helper: sets Hombre up
    bool init(const Host&);

    u32 WINDOW_GetClass();  // gate: WINDOW_GetClass

private:
    // What an open window has. A close takes it out of the record first and
    // works with its copy, as closing may run a program's code.
    struct Shown {
        u32 window = 0;
        u32 requester = 0;   // the empty one that keeps a busy window's input
        u32 menus = 0;       // made of WINDOW_NewMenu
        u32 visual = 0;
        u32 app_window = 0;
        u32 hint = 0;        // the window of the hint
        // The key held down for a gadget, the gadget and what it answered.
        u32 key = 0xFFFFFFFF;
        u32 key_gadget = 0;
        u32 key_id = 0;
        u32 key_code = 0;
        bool key_tells = false;
        bool zoomed = false;
    };
    static constexpr i32 kUnset = -0x8000;
    struct Record {
        u32 serial = 0;
        Shown shown;
        bool opening = false;

        u32 flags = 0;
        u32 idcmp = 0;
        u32 title = 0;
        u32 screen_title = 0xFFFFFFFF;
        u32 custom_screen = 0;
        u32 public_screen = 0;
        u32 public_name = 0;
        bool fall_back = false;
        u32 zoom = 0;
        u32 super_bitmap = 0;
        u32 help_group = 0;
        u32 detail_pen = 0xFF;
        u32 block_pen = 0xFF;
        u32 pointer = 0;
        i32 left = kUnset;
        i32 top = kUnset;
        i32 width = kUnset;   // inside the borders
        i32 height = kUnset;
        u32 position = 0;
        u32 ref_window = 0;
        bool lock_width = false;
        bool lock_height = false;

        u32 root = 0;
        u32 scroller[2] = {};    // the upright one, the level one
        bool scrolls[2] = {};
        u32 iconify_gadget = 0;
        bool iconify = false;

        u32 shared_port = 0;
        u32 app_port = 0;
        bool app_window = false;
        u32 app_icon = 0;
        u32 made_icon = 0;       // the usual one, while it shows
        u32 icon = 0;
        u32 icon_title = 0;
        bool keep_icon = false;

        u32 idcmp_hook = 0;
        u32 hook_bits = 0;
        u32 app_hook = 0;
        u32 before_refresh = 0;
        u32 after_refresh = 0;
        u32 gadget_data = WGUD_IGNORE;
        u32 menu_data = WGUD_IGNORE;
        u32 menu_strip = 0;
        u32 new_menu = 0;
        u32 hints = 0;
        bool busy = false;
        bool help = false;
        u32 user_data = 0;
        u32 qualifier = 0;
    };
    // An object, told from a later one at the same address.
    struct Ref {
        u32 object = 0;
        u32 serial = 0;
    };
    // The outer sizes a window may have, and its borders.
    struct Limits {
        i32 least_width, least_height, most_width, most_height;
        i32 wanted_width, wanted_height;
    };
    // The IntuiMessage in hand.
    struct Event {
        u32 message = 0;
        u32 cls = 0;
        u32 code = 0;
        u32 qualifier = 0;
        u32 address = 0;
        u32 raw = 0;       // of a key
        u8 typed = 0;
        bool types = false;
        u32 out = 0;       // the program's word for the code
    };

    static void get_class_vector(void* ctx, m68k::Machine& m);
    u32 get_class_body() const { return class_ptr(); }
    static u32 dispatch(void* ctx, u32 cl, u32 object, u32 msg);
    static u32 dispatch_iconify(void* ctx, u32 cl, u32 object, u32 msg);

    Record* find(const Ref& of) {
        Record* r = records_.find(of.object);
        return r != nullptr && r->serial == of.serial ? r : nullptr;
    }
    // The record while the window is still the one that is open.
    Record* find(const Ref& of, u32 window);
    u32 data_of(native::Bus& b, u32 object) const;
    u32 call(const char* library, u32 lvo, const LibraryCall& args);
    u32 call(u32 lvo, const LibraryCall& args);  // of intuition.library

    u32 make(native::Bus& b, u32 cl, u32 object, u32 msg);
    void dispose(u32 object);
    u32 set(native::Bus& b, const Ref&, u32 list);
    void apply(const Ref&, u32 changes);
    bool get(native::Bus& b, u32 object, u32 attr, u32& value);
    void take_layout(u32 object, Record&, u32 layout, u32 before);
    void leave_layout(const Ref&, u32 layout);

    u32 open(const Ref&);
    u32 open_on(const Ref&, u32 screen);
    // Closes the window, which keeps its place for the next time.
    void close(const Ref&);
    void remove_icon(const Ref&);
    bool iconify(const Ref&);
    bool rethink(const Ref&);
    u32 flags_of(const Record&) const;
    u32 idcmp_of(const Record&) const;
    sombrero::Edges borders_of(native::Bus& b, u32 flags, u32 screen) const;
    bool limits_of(const Ref&, u32 screen, const sombrero::Edges&, Limits&);
    void place(native::Bus& b, const Record&, u32 screen, const Limits&, Rect& box);
    void attach(const Ref&, u32 window);
    void place_root(u32 root, u32 window, bool help);
    u32 scroller(const Ref&, u32 which);
    void place_scroller(const Ref&, u32 window, u32 which);
    void show_menus(const Ref&);
    void drop_menus(Shown&);
    void show_busy(const Ref&);
    void set_pointer(const Record&, u32 window, bool busy);
    void follow_task(const Record&);
    u32 signal_of(native::Bus& b, u32 port) const;

    u32 handle_input(const Ref&, u32 out);
    // Takes the first message of the window, or for the object, out of the
    // port, wherever in the queue it is.
    u32 take_message(native::Bus& b, u32 port, u32 of, bool app);
    u32 on_message(native::Bus& b, const Ref&, u32 window, Event&);
    u32 on_app_message(native::Bus& b, const Ref&, u32 message);
    u32 on_key(native::Bus& b, const Ref&, u32 window, Event&);
    u32 end_key(const Ref&, u32 window, Event*, bool abort);
    u32 on_gadget(native::Bus& b, const Ref&, u32 window, const Event&, u32 gadget, u32 id,
                  u32 code);
    u32 on_menu(native::Bus& b, const Ref&, u32 window, const Event&);
    u32 on_help(native::Bus& b, const Ref&, u32 window, const Event&);
    void on_refresh(const Ref&, u32 window, u32 message);
    // The function or the hook a program keeps in user data.
    void call_user(u32 how, u32 user, u32 object, u32 message);
    void answer(u32 out, u32 code);
    void show_hint(const Ref&, u32 window, i32 id, i32 code);
    void hide_hint(const Ref&);

    Records<Record> records_;
    u32 serials_ = 0;
};

}
