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

#include "../../nothrow_array.hpp"
#include "../../pixel_format.hpp"
#include "../../slot_list.hpp"
#include "../../types.hpp"
#include "../boopsi/boopsi.hpp"
#include "../chrome/chrome.hpp"
#include "../chrome_palette.hpp"
#include "../gfx.hpp"
#include "../menu_layout.hpp"
#include "../native.hpp"
#include "intuition_lvo.hpp"

#include <vector>

// intuition.library written in C++ for code run by the 68000 translator.
//
// It owns the screens and windows: OpenScreen and OpenScreenTagList build a
// Screen with its BitMap, RastPort, ViewPort, ColorMap and a private backdrop
// BitMap in guest memory, and each window gets its own planar BitMap. The
// screen's sc_BitMap is composed from the backdrop and the windows from back
// to front whenever a backdrop or window bitmap is damaged or windows change
// order or close. A guest that draws through sc_RastPort still writes
// sc_BitMap directly; compose hands what it wrote to the backdrop or the
// window it shows in before it composes that area again. A borderless
// backdrop window on a screen of its own draws through its RastPort into the
// screen's sc_BitMap, and what it draws is taken into its own bitmap before
// the screen composes that area again. Every unimplemented vector logs
// "intuition: unimplemented LVO -<n>" and ends the run with Unimplemented.

namespace hombre {

namespace intuition_detail {
struct WindowView;
}

class Exec;
class Graphics;
class LockSet;
enum class LockWait : u8;

namespace raster {
struct Bitmap;
struct RastPortView;
}

namespace ndk {

// IDCMP_IDCMPUPDATE (intuition/intuition.h): a notification for a window,
// its IAddress an attribute list.
constexpr u32 IDCMP_IDCMPUPDATE = 0x00800000;
// IDCMP_VANILLAKEY: a key that types one character, the character its code.
constexpr u32 IDCMP_VANILLAKEY = 0x00200000;
constexpr u32 IDCMP_INTUITICKS = 0x00400000;
// WA_Zoom: ti_Data points to four WORDs, the left, top, width and height of
// the box a window's zoom gadget swaps it with, and gives it that gadget.
constexpr u32 WA_Zoom = 0x8000007D;
// WA_RptQueue: how many repeated key messages may wait for their reply.
constexpr u32 WA_RptQueue = 0x80000080;
// WA_MouseQueue: how many mouse move messages may wait for their reply.
constexpr u32 WA_MouseQueue = 0x8000007E;
// WA_HelpGroup: the windows of one group get and lose gadget help together.
constexpr u32 WA_HelpGroup = 0x8000009B;
// IDCMP_GADGETHELP: what the pointer has come over in a window with gadget
// help. IAddress is the gadget, the window itself where there is none, or 0
// when the pointer has left the window; Code is what GM_HELPTEST gave.
constexpr u32 IDCMP_GADGETHELP = 0x04000000;
constexpr u32 HC_GADGETHELP = 1;

}

class KeymapLibrary;

// An event of the input stream that a window's IDCMP flags leave to its
// console. event_class is an IECLASS, or 0 when the window closes; address
// is the gadget or window the event is about, where it names one.
struct ConsoleInput {
    u8 event_class = 0;
    u16 code = 0;
    u16 qualifier = 0;
    u32 address = 0;
    u32 seconds = 0;
    u32 micros = 0;
};

// What a held arrow of a gadtools scroller tells the program: the scroller,
// its top, whether it moved, and whether the program asked to hear of the
// press and of the release.
struct ArrowReport {
    u32 gadget = 0;
    u16 code = 0;
    bool moved = false;
    bool immediate = false;
    bool verify = false;
};

enum class StringKey : u8;

// A key as string editing takes it: the raw code and qualifier, and the
// bytes the keymap makes of it without the Amiga keys.
struct TypedKey {
    u32 raw = 0;
    u32 qualifier = 0;
    u8 bytes[8] = {};
    u32 count = 0;
};

class Intuition {
public:
    using WindowHook = void (*)(void* ctx, u32 window);
    using ConsoleHook = void (*)(void* ctx, u32 window, const ConsoleInput& input);
    using GadgetHook = void (*)(void* ctx, u32 gadget, u32 vert_pot);
    // Draws a GTYP_GADTOOLS gadget of the window through rp, as its
    // GFLG_SELECTED flag shows it. False when the gadget is its program's
    // to draw, as a GENERIC_KIND one is.
    using GadgetRenderer = bool (*)(void* ctx, u32 window, u32 rp, u32 gadget);
    // A click let go over a GTYP_GADTOOLS gadget at x, y of its box: the
    // gadget takes its new state and sets the code of its GADGETUP. False
    // when the click is to send no GADGETUP.
    using GadgetRelease = bool (*)(void* ctx, u32 window, u32 gadget, i32 x, i32 y, u16& code);
    // A click on a GTYP_GADTOOLS gadget at x, y of its box: the gadget takes
    // what the click chooses and sets the code of its GADGETDOWN. False
    // when the click is to send no GADGETDOWN.
    using GadgetPress = bool (*)(void* ctx, u32 window, u32 gadget, i32 x, i32 y, u16& code);
    // A GTYP_GADTOOLS prop gadget of the window moved: the gadget takes its
    // new state from its PropInfo and gives the code its messages carry.
    // False when the gadget keeps its messages to itself.
    using GadgetPropCode = bool (*)(void* ctx, u32 window, u32 gadget, u16& code);
    // A held arrow of a gadtools gadget, moved on by step: false for any
    // other gadget. gadget 0 in the report sends no messages.
    using GadgetArrow = bool (*)(void* ctx, u32 window, u32 gadget, bool step,
                                 ArrowReport& report);
    // Turns the wheel steps notches over a gadtools gadget, up for positive;
    // true when the gadget takes the wheel, so it is no key for the window.
    // report says the gadget moved and its GADGETUP is to carry code.
    using GadgetWheel = bool (*)(void* ctx, u32 window, u32 gadget, i32 steps, u16& code,
                                 bool& report);

    // What CloseWorkBench and OpenWorkBench call of the Workbench: close
    // its windows for a screen reset, and open them again after it. A close
    // that returns false leaves the Workbench as it is.
    struct WorkbenchHooks {
        bool (*close)(void* ctx);
        void (*open)(void* ctx);
        void* ctx;
    };

    // Draws the Workbench's windows and icons again on screen, as its
    // Redraw All menu item does.
    using WorkbenchRedraw = void (*)(void* ctx, u32 screen);

    // Drops the Workbench's cached arrow images and paints them and the
    // gauges again in the theme's skin.
    using WorkbenchRetheme = void (*)(void* ctx);

    // Draws the windows of the system's own programs, the console handlers',
    // again on screen, after the Workbench screen is drawn.
    using ScreenRedraw = void (*)(void* ctx, u32 screen);

    // A window's left edge, top edge, width and height. The other box of a
    // zoom gadget has a left and top of -1 for the place the window is at.
    struct WindowBox {
        i32 left;
        i32 top;
        i32 width;
        i32 height;
    };

    static constexpr u32 kMaxScreens = 16;
    static constexpr u32 kMaxTagItems = 256;
    // The psn_SigBit of a public screen that asked for no signal.
    static constexpr u32 kNoPubSignal = 0xFF;
    static constexpr u32 kInvalidModeId = 0xFFFFFFFF;
    static constexpr u32 kMaxMessages = 4096;
    static constexpr u32 kRepeatQueue = 3;
    static constexpr i32 kMouseQueue = 5;
    // A gadget count that takes a list to its end.
    static constexpr u32 kAllGadgets = 0xFFFFFFFF;

    // The close, depth and zoom buttons of a window at left, top whose title
    // bar has the metrics, topaz 8's unless given. The zoom button's place
    // depends on the window's flags.
    // helper: computes a button box
    static Rect close_box_rect(i32 left, i32 top, const chrome::Metrics& metrics = {});
    // helper: computes a button box
    static Rect depth_box_rect(i32 left, i32 top, i32 width,
                               const chrome::Metrics& metrics = {});
    // helper: computes a button box
    static Rect zoom_box_rect(i32 left, i32 top, i32 width, u32 flags,
                              const chrome::Metrics& metrics = {});
    // The cell of the depth gadget of a screen width pixels wide: from its
    // first column to the screen's right edge, down to the line under the bar.
    // helper: computes a button box
    static Rect screen_depth_box_rect(i32 width, const chrome::Metrics& metrics = {});
    // helper: computes a button box
    static Rect size_box_rect(i32 left, i32 top, i32 width, i32 height, u32 flags = 0);

    // Makes intuition.library over graphics, which must be initialised.
    // False if exec runs out of memory or native ids.
    // helper: makes the library itself, no library function
    bool init(m68k::Machine& m, Exec& exec, Graphics& graphics, DisplayState& display);

    // helper: sets Hombre up
    void set_clock(u64 (*now_us)()) { clock_ = now_us; }

    // Told the key repeat delay and period, in microseconds, that SetPrefs
    // gives.
    using KeyRepeatHook = void (*)(u64 delay_us, u64 period_us);
    // helper: sets Hombre up
    void set_key_repeat_hook(KeyRepeatHook hook) { key_repeat_hook_ = hook; }

    // The keymap IDCMP_VANILLAKEY characters come from. Without one a
    // window gets no VANILLAKEY messages.
    // helper: sets Hombre up
    void set_keymap_library(KeymapLibrary* keymaps) { keymaps_ = keymaps; }

    // helper: gives the base
    u32 intuition_base() const { return base_; }

    // Opens a screen from the NewScreen at new_screen, overridden by the
    // tags at tags. Either may be 0. Returns the Screen, or 0 with a log.
    u32 open_screen(u32 new_screen, u32 tags);  // gate: OpenScreenTagList

    // Closes the screen unless it is unknown or still has open windows.
    bool close_screen(u32 screen);  // gate: CloseScreen
    // Flashes the screen, or every screen for 0, for a fifth of a second;
    // unknown screens are ignored and the ColorMap is never changed.
    void display_beep(u32 screen);  // gate: DisplayBeep
    void screen_to_front(u32 screen);  // gate: ScreenToFront
    // Moves the screen down by dy rows of its own view, as far as it may
    // go: no higher than the top and with its title bar on the view. It
    // stays at the left edge. A screen opened with SA_Draggable FALSE stays.
    void move_screen(u32 screen, i32 dx, i32 dy);  // gate: MoveScreen
    // helper: reads state
    u32 front_screen() const { return front_; }

    // Writes what programs read from the IntuitionBase after LockIBase: the
    // front screen's ViewPort in ViewLord, the active window and screen and
    // the first screen.
    // helper: writes the base
    void sync_base();

    // Opens a window from the NewWindow at new_window, overridden by the
    // tags at tags. Either may be 0 but not both. Returns the Window, or 0
    // with a log. With copy_title the window keeps a copy of its title, for
    // callers that build it in memory they free; without, as for programs,
    // it shows the caller's string, which must last as long as the window.
    u32 open_window(u32 new_window, u32 tags, bool copy_title = true);  // gate: OpenWindowTagList
    void close_window(u32 window);  // gate: CloseWindow

    // EasyRequestArgs, BuildEasyRequestArgs, SysReqHandler and
    // FreeSysRequest for code that is not the guest's. The EasyStruct is at
    // easy_struct, the argument stream the formats consume at args, and
    // idcmp the caller's own IDCMP classes.
    u32 build_easy_request(u32 window, u32 easy_struct, u32 idcmp, u32 args);  // gate: BuildEasyRequestArgs
    // Answers the requester's input: a button's number, -1 for a message of
    // one of the caller's classes, left in the ULONG at idcmp_ptr, or -2
    // when there is no input and wait is false.
    i32 sys_req_handler(u32 window, u32 idcmp_ptr, bool wait);  // gate: SysReqHandler
    // Closes a window BuildEasyRequestArgs opened and drops its buttons;
    // any other window is left alone.
    void free_sys_request(u32 window);  // gate: FreeSysRequest
    // Builds the requester, answers it until a button or the caller's event
    // ends it, and frees it.
    i32 easy_request(u32 window, u32 easy_struct, u32 idcmp_ptr, u32 args);  // gate: EasyRequestArgs
    // AutoRequest: shows the body IntuiText chain with the positive and
    // negative buttons and waits. TRUE for the positive button or a
    // pos_flags class, FALSE for the negative button or a neg_flags one.
    bool auto_request(u32 window, u32 body, u32 pos_text, u32 neg_text, u32 pos_flags,
                      u32 neg_flags, i32 width, i32 height);  // gate: AutoRequest

    bool modify_idcmp(u32 window, u32 flags);  // gate: ModifyIDCMP
    // Shows new titles; copy_title as for open_window. A program may put
    // back a title it read from wd_Title, so the strings it was given are
    // never freed here.
    void set_window_titles(u32 window, u32 title, u32 screen_title,
                           bool copy_title = true);  // gate: SetWindowTitles
    // Draws the window's border and title bar again; what is inside the
    // border stays as it is.
    void refresh_window_frame(u32 window);  // gate: RefreshWindowFrame
    void window_to_front(u32 window);  // gate: WindowToFront
    void window_to_back(u32 window);  // gate: WindowToBack
    bool window_limits(u32 window, i32 width_min, i32 height_min, u32 width_max,
                       u32 height_max);  // gate: WindowLimits
    // helper: reads state
    bool window_open(u32 window) const;
    // helper: sets Hombre up
    void set_size_hook(u32 window, WindowHook hook, void* ctx);
    // Called when the window's close gadget is released over it, after the
    // IDCMP_CLOSEWINDOW message goes out: a window of the system's own,
    // which asks for no messages, hears the click through it.
    // helper: sets Hombre up
    void set_close_hook(u32 window, WindowHook hook, void* ctx);
    // Gives a window a console, which gets the window's keys, gadgets, menu
    // picks, sizes and activations that the window has not asked for as
    // IDCMP messages, and hears when the window closes. Null takes it away.
    // helper: sets Hombre up
    void set_console_hook(u32 window, ConsoleHook hook, void* ctx);
    // Whether the window's keys go to its console.
    // helper: reads state
    bool console_has_keys(u32 window) const;
    u32 add_glist(u32 window, u32 gadget, i32 position, i32 count);  // gate: AddGList
    u32 remove_glist(u32 window, u32 gadget, i32 count);  // gate: RemoveGList
    void refresh_glist(u32 gadget, u32 window, i32 count);  // gate: RefreshGList
    void new_modify_prop(u32 gadget, u32 window, u32 flags, u32 hpot, u32 vpot, u32 hbody,
                         u32 vbody, i32 count);  // gate: NewModifyProp
    void on_gadget(u32 gadget, u32 window);  // gate: OnGadget
    void off_gadget(u32 gadget, u32 window);  // gate: OffGadget
    // helper: sets Hombre up
    void set_gadget_hook(u32 gadget, GadgetHook hook, void* ctx);
    // The library that draws GTYP_GADTOOLS gadgets: gadtools.
    // helper: sets Hombre up
    void set_gadget_renderer(GadgetRenderer renderer, void* ctx) {
        gadget_renderer_ = renderer;
        gadget_renderer_ctx_ = ctx;
    }
    // Takes the renderer's ctx.
    // helper: sets Hombre up
    void set_gadget_release(GadgetRelease release) { gadget_release_ = release; }
    // helper: sets Hombre up
    void set_gadget_press(GadgetPress press) { gadget_press_ = press; }
    // helper: sets Hombre up
    void set_gadget_arrow(GadgetArrow arrow) { gadget_arrow_ = arrow; }
    // helper: sets Hombre up
    void set_gadget_prop_code(GadgetPropCode code) { gadget_prop_code_ = code; }
    // helper: sets Hombre up
    void set_gadget_wheel(GadgetWheel wheel) { gadget_wheel_ = wheel; }
    // Sends the window's program a message from the gadget, of whichever
    // class of gadget messages the window asks for. False when none went out.
    // helper: feeds a message
    bool post_gadget_message(u32 window, u32 gadget);
    // Whether a message to the window's program from the gadget has yet to
    // be replied.
    // helper: reads state
    bool gadget_message_waiting(u32 window, u32 gadget) const;
    // Takes the gadget's messages no program has fetched yet off the
    // window's port.
    // helper: frees Intuition's own messages
    void drop_gadget_messages(u32 window, u32 gadget);
    // The window gets the mouse wheel as IDCMP_RAWKEY whether or not its
    // IDCMP asks for the keys.
    // helper: sets Hombre up
    void take_wheel(u32 window);

    // A string gadget being edited takes the keyboard: true while one is,
    // and a decoded key byte for it (CSI sequences for the cursor keys).
    // helper: reads state
    bool string_active() const { return string_.gadget != 0; }
    // An active BOOPSI gadget takes the keyboard too, as raw key events.
    // helper: reads state
    bool gadget_has_keys() const { return custom_.gadget != 0; }
    // Whether the BOOPSI gadget is the active one.
    // helper: reads state
    bool gadget_active(u32 gadget) const { return gadget != 0 && custom_.gadget == gadget; }
    // helper: feeds input
    void string_key(u8 byte);
    // Makes the string gadget of the window the one being edited.
    bool activate_string(u32 gadget, u32 window);  // gate: ActivateGadget
    // helper: feeds input
    void wheel_event(i32 steps);
    // Sends the active window an IDCMP_INTUITICKS about ten times a
    // second when it asks for them, never while its last one is unreplied,
    // and the BOOPSI gadget that has the input an IECLASS_TIMER event as
    // often. No tick is queued while the input is busy with an event.
    // helper: feeds input
    void intui_ticks();

    // Intuition's input runs in a task of its own, as Intuition's handler
    // runs in input.device's task on an Amiga: pointer_event, raw_key,
    // string_key, wheel_event and intui_ticks queue their event, in the
    // order they come, and the task takes them in turn on its own 68000
    // stack, so that BOOPSI methods of the gadgets never run in whichever
    // task the host happened to interrupt. Before the task is started, and
    // in programs of the host that never start it, each event is taken at
    // once. An event that comes while one is being taken waits for it, and
    // so does one that comes while a lock it needs is held and nothing may
    // wait for it.
    // False when exec cannot start the task.
    // helper: sets Hombre up
    bool start_input_task();
    // helper: reads state
    u32 input_task() const { return input_task_; }
    // helper: reads state
    bool input_pending() const { return input_count_ != 0; }
    // Makes the changes left for later whose locks are free, takes every
    // queued event that can be taken and composes what a locked screen kept,
    // as the task does each time it wakes.
    // helper: feeds input
    void run_input();

    // Whether the window takes the keys: it asks for key messages, with
    // IDCMP_RAWKEY or IDCMP_VANILLAKEY, or has a console.
    // helper: reads state
    bool wants_keys(u32 window) const;
    // A key event of the keyboard for the active window: code is the Amiga
    // raw key code, with 0x80 set for a release. A command key picks its menu
    // item. Of the others a window with IDCMP_RAWKEY gets every event as it
    // is, and one with only IDCMP_VANILLAKEY a press that types a single
    // character, with the character as the code. With neither, the window's
    // console gets every event.
    // helper: feeds input
    void raw_key(u16 code, u16 qualifier);
    // Whether the key event is a menu's command key: right Amiga is held and
    // the active window's strip has an item for the key that can be picked.
    // Such a key is Intuition's alone: the caller hands it to raw_key and
    // types nothing with it.
    // helper: reads state
    bool is_command_key(u16 code, u16 qualifier);
    // The keyboard qualifier the mouse button messages carry.
    // helper: feeds input
    void set_qualifier(u16 qualifier) { qualifier_ = qualifier; }
    // helper: reads state
    u32 window_under(i32 x, i32 y) const { return window_at(x, y); }
    // helper: Hombre's own drawing
    void begin_batch();
    // helper: Hombre's own drawing
    void end_batch();
    // helper: tells the display
    void flush_palette();

    // Draws the Image chain at image at left, top on the RastPort, as
    // DrawImage does: every pixel's pen comes from the data planes
    // PlanePick selects, the bits of unselected planes from PlaneOnOff.
    // GetScreenDrawInfo: the screen's DrawInfo, 0 for no open screen.
    u32 screen_draw_info(u32 screen);  // gate: GetScreenDrawInfo
    // The display mode the screen was opened in, kInvalidModeId if unknown.
    // helper: reads state
    u32 screen_mode_id(u32 screen) const;

    // BOOPSI: the classes and objects of the BOOPSI vectors.
    // helper: gives the BOOPSI classes
    Boopsi& boopsi() { return boopsi_; }

    // A GadgetInfo for a gadget of the window, in guest memory, and its
    // release. With a requester, one active in the window, it names that
    // requester and its domain is the requester's place in the window and its
    // size; an inactive or foreign requester gives 0. 0 also if the window is not open or
    // memory runs out. It has a RastPort of its own, so that what a gadget
    // sets does not stay in the window's.
    // helper: sets Hombre up
    u32 make_gadget_info(u32 window, u32 requester = 0);
    // helper: sets Hombre up
    void free_gadget_info(u32 info);
    void draw_image(u32 rp, u32 image, i32 left, i32 top);  // gate: DrawImage

    // The same image with its pens complemented in the planes it has, so
    // they stay among its own on a deeper screen: the look of a selected
    // icon without a SelectRender image.
    // helper: Hombre's own drawing
    void draw_image_complemented(u32 rp, u32 image, i32 left, i32 top);

    // DrawImageState: the image as its state shows it, with draw_info over
    // the screen's DrawInfo when it is 0. A BOOPSI image gets IM_DRAW.
    void draw_image_state(u32 rp, u32 image, i32 left, i32 top, u32 state,
                          u32 draw_info);  // gate: DrawImageState

    // SetMenuStrip and ClearMenuStrip for code that is not the guest's:
    // the strip the window's right button opens.
    void set_menu_strip(u32 window, u32 menu);  // gate: SetMenuStrip
    void clear_menu_strip(u32 window);  // gate: ClearMenuStrip

    // Clears each image's rectangle to pen 0, as EraseImage does through
    // EraseRect on a RastPort without a backfill hook.
    void erase_image(u32 rp, u32 image, i32 left, i32 top);  // gate: EraseImage

    // ReportMouse: whether the window gets IDCMP_MOUSEMOVE as the pointer
    // moves.
    void report_mouse(u32 window, bool on);  // gate: ReportMouse

    // Turns gadget help on or off in the window and the others of its help
    // group. While one of them is the active window, the one the pointer is
    // over hears of the gadget there, about when the pointer rests.
    void help_control(u32 window, u32 flags);  // gate: HelpControl

    // The character the key press types; false for a release, no character
    // or more than one. It counts as typed for a dead key before it.
    // helper: for a window that takes the keys raw and wants characters too
    bool typed_character(u16 code, u16 qualifier, u8& character);

    // An Image an application drags over its screen, with its top-left
    // corner at x, y.
    struct DragIcon {
        u32 image;
        i32 x;
        i32 y;
    };

    // The Images drawn above every window of the screen and under its
    // menus, as the Workbench shows the icons being dragged: in the order
    // of icons, a later one over an earlier one. Each call replaces the
    // whole set, and only the places the old and the new set take are
    // composed again; an empty set takes the images away, as
    // clear_drag_images does. No window's own bitmap is drawn into.
    // helper: Hombre's own chrome
    void set_drag_images(u32 screen, const std::vector<DragIcon>& icons);
    // helper: Hombre's own chrome
    void clear_drag_images();

    // The box a selection is dragged out with, drawn above every window of
    // the screen and under the dragged images and the menus: an outline
    // through the corners of box, the screen pixels x0, y0 at its top left
    // and x1, y1 at its bottom right, both part of the box and on the
    // screen; a box of one pixel either way has them on one line. The
    // outline is two rings of dashes in the screen's shadow and shine
    // colours, the inner ring light where the outer one is dark, so it
    // shows on whatever lies under it; a box too thin for the inner ring
    // has the outer one alone. The dashes stay where they are on the screen
    // while the box changes. Each call moves the box and composes only the
    // parts of the outline that come or go, never what the box holds;
    // clear_drag_box takes it away. No window's own bitmap is drawn into.
    // helper: Hombre's own chrome
    void set_drag_box(u32 screen, const Rect& box);
    // helper: Hombre's own chrome
    void clear_drag_box();

    // helper: reads state
    u32 active_window() const { return active_window_; }
    // helper: reads state
    u32 dropped_messages() const { return dropped_messages_; }
    // Whether a press of a gadget in one of task's windows is in progress:
    // a proportional gadget's knob held, SELECTED, or a pressed gadget not
    // yet let go.
    // helper: reads state
    bool gadget_held_by(u32 task) const;
    // helper: feeds input
    void pointer_event(i32 x, i32 y, u8 buttons, u8 pressed, u8 released, bool moved);
    // The shown mode's pixels of a position in pixels of screen, from its
    // top left corner, clamped to the display; false for an unknown screen.
    // helper: feeds input
    bool pointer_from_screen(u32 screen, i32& x, i32& y) const;
    // The shown mode's pixels of a move of x and y in pixels of screen from
    // the pointer at from_x and from_y in shown mode pixels, clamped to the
    // display; false for an unknown screen.
    // helper: feeds input
    bool pointer_move_from_screen(u32 screen, i32 from_x, i32 from_y, i32& x, i32& y) const;
    // The shown mode's pixels of a tablet value in range on each axis over
    // the whole view; false when a range is zero.
    // helper: feeds input
    bool pointer_from_tablet(u16 range_x, u16 range_y, u16 value_x, u16 value_y,
                             i32& x, i32& y) const;
    // Waits while a gadget of the window holds the left button down, when
    // this task may sleep for input to finish it.
    // helper: waits for a held gadget
    void wait_for_held_gadget(u32 window);

    // Moves the window, kept entirely on its screen, and recomposes the
    // screen where it was and where it is.
    void move_window_to(u32 window, i32 left, i32 top);  // gate: MoveWindow

    // Sizes the window within its limits and its screen: the interior it
    // had keeps its pixels, new area is cleared, the frame is redrawn, the
    // size hook runs and IDCMP_NEWSIZE is posted when the window asked for
    // it and has no NEWSIZE waiting for a reply.
    void size_window_to(u32 window, i32 width, i32 height);  // gate: SizeWindow

    // Moves and sizes the window in one go, as ChangeWindowBox does, within
    // its limits and its screen. A window that ends up with another box gets
    // IDCMP_CHANGEWINDOW, and IDCMP_NEWSIZE as size_window_to posts it.
    void change_window_box(u32 window, i32 left, i32 top, i32 width,
                           i32 height);  // gate: ChangeWindowBox

    // ZipWindow, which the zoom gadget does too: the window takes the other
    // box of its zoom gadget and that box becomes the one it had. A window
    // opened without WA_Zoom has none and stays as it is.
    void zip_window(u32 window);  // gate: ZipWindow

    // Closes the windows and screens task opened, except keep_window and
    // keep_screen, and frees the IntuiMessages it posted. Windows, screens
    // and messages of other tasks stay.
    // helper: Hombre's own cleanup
    void reclaim_owned_by(u32 task, u32 keep_window = 0, u32 keep_screen = 0);
    // Like the above, keeping the windows in keep_windows.
    // helper: Hombre's own cleanup
    void reclaim_owned_by(u32 task, const u32* keep_windows, u32 count, u32 keep_screen);

    // The task that opened the window, 0 when it is not open.
    // helper: reads state
    u32 window_owner(u32 window) const;

    // The screen the window is on, 0 when it is not open.
    // helper: reads state
    u32 window_screen(u32 window) const;

    // The screen shells open their windows on. A screen made the default
    // takes the palette and DrawInfo pens IPrefs has sent, and its chrome
    // colours are worked out again from them.
    // helper: sets Hombre up
    void set_default_screen(u32 screen);
    // helper: reads state
    u32 default_screen() const { return default_screen_; }

    // The screen font IPrefs sent and the TextAttr that names it: topaz
    // and topaz's until IPrefs sends one. The default screen is in it, and
    // so is a screen opened with SA_SysFont 1.
    // helper: reads a font
    u32 screen_font() const;
    // helper: reads a font
    u32 screen_font_attr() const;
    // The font the screen's titles and menus are in, 0 for an unknown
    // screen.
    // helper: reads a font
    u32 font_of_screen(u32 screen) const;

    // The Workbench's side of CloseWorkBench and OpenWorkBench. The task
    // that sets them is the one the Workbench windows belong to.
    // helper: sets Hombre up
    void set_workbench_hooks(const WorkbenchHooks& hooks);

    // What draws the Workbench's windows and icons again on a redraw of its
    // screen.
    // helper: sets Hombre up
    void set_workbench_redraw(WorkbenchRedraw redraw, void* ctx);

    // What the Workbench does with the images it caches when the theme
    // changes.
    // helper: sets Hombre up
    void set_workbench_retheme(WorkbenchRetheme retheme, void* ctx);

    // Makes theme the system's theme: the chrome of every screen that the
    // theme changes is painted again, and what a program drew itself stays.
    // Callable from any task.
    // helper: changes the system theme
    void set_theme(chrome::Theme theme);

    // The skin an image or gadget of the RastPort draws in: the depth's,
    // but Classic where it is OS4 or Elementary and the screen has no
    // chrome pens of Intuition's.
    // helper: picks the skin of a RastPort
    chrome::Skin gadget_skin(u32 rp);
    // Whether the screen the RastPort draws on still has the chrome pens
    // Intuition wrote into it.
    // helper: reads state
    bool gadget_chrome_owned(u32 rp);

    // What hears of the DrawInfo pen colours of the default screen when
    // they change; it only copies the 12 colours.
    // helper: registers the pen colour watch
    void set_pen_watch(void (*watch)(void* ctx, const u32* pen_rgb), void* ctx);
    // Gives the watch the pens of the default candidate screen when they
    // differ from the ones last published.
    // helper: tells the pen colour watch
    void publish_pens();

    // What draws the system's console windows again on the screen a redraw
    // of the Workbench screen reaches. Called with the screen's locks held.
    // helper: sets Hombre up
    void set_screen_redraw(ScreenRedraw redraw, void* ctx);

    // Lets the window stay open through a Workbench reset: CloseWorkBench
    // does not wait for it, and OpenWorkBench keeps it, moved and sized to
    // fit the screen it starts over. For the system's own windows, which a
    // program cannot be asked to close.
    // helper: sets Hombre up
    void keep_through_workbench_reset(u32 window);

    // A task that closed the Workbench and ended without opening it again:
    // the Workbench opens its windows again, as OpenWorkBench has it do. On
    // AmigaOS CloseWorkBench fails while a shell's window is open, as it is
    // for a program run from one; here such windows stay through a reset,
    // so the call goes through, and a program that leaves the Workbench
    // closed would leave it so after it ends.
    // helper: cleans up after a task
    void reopen_workbench_closed_by(u32 task);

    // Draws the Workbench screen again after a program that owned the
    // copper ended: its backdrop and title bar, the frames, titles and
    // gadgets of its windows, the Workbench's own windows and icons, and
    // the console windows. What a program drew in a smart-refresh window
    // stays; a simple-refresh one is asked to draw itself again.
    // helper: cleans up after a task
    void redraw_workbench_screen();

    // Rewrites the pens of the screen's existing DrawInfo from the set
    // IPrefs sent that fits its depth, when that set has arrived.
    // helper: sets Hombre up
    void apply_pen_prefs(u32 screen);
    // Returns pointers to the screen's native 256-entry strong/light shade
    // tables, which map each of the screen's pens to the nearest pen of its
    // own palette, rebuilding them if the palette changed. False for unknown
    // screens and those of the classic look.
    // helper: reads state
    bool shade_tables(u32 screen, const u8*& strong, const u8*& light);
    // helper: reads state
    u32 backdrop_rastport(u32 screen) const;

private:
    friend struct IntuitionNatives;
    friend struct IntuitionTest;

    // The BOOPSI gadget that has the input, between GM_GOACTIVE and
    // GM_GOINACTIVE: its window, its GadgetInfo, and the InputEvent and
    // termination long its methods get.
    struct ActiveCustom {
        u32 window = 0;
        u32 gadget = 0;
        u32 info = 0;
        u32 event = 0;
    };
    // The raw key a custom gadget took while ending itself, whose key-up
    // is dropped while its requester is still up, or for a window gadget.
    struct SwallowUp {
        u16 code = 0;
        u32 window = 0;
        u32 requester = 0;
    };

    // An event queued for the input task.
    struct InputItem {
        enum class Kind : u8 { Pointer, RawKey, StringKey, Wheel, Tick };
        Kind kind = Kind::Tick;
        u8 buttons = 0;
        u8 pressed = 0;
        u8 released = 0;
        bool moved = false;
        i32 x = 0;
        i32 y = 0;
        u16 code = 0;
        u16 qualifier = 0;
        i32 steps = 0;
    };
    static constexpr u32 kInputQueue = 1024;
    static constexpr u32 kInputStackBytes = 16384;
    static constexpr u32 kInputSignal = 16;
    static constexpr i8 kInputPriority = 20;
    static void input_task_body(void* ctx);
    void queue_input(const InputItem& item);
    void take_input(const InputItem& given);
    void do_tick();
    void raw_key_now(u16 code, u16 qualifier);
    void string_key_now(u8 byte);
    void wheel_now(i32 steps);

    // Puts requester, or 0, in the window for a double click of the menu
    // button to open.
    bool keep_dm_request(u32 window, u32 requester);
    // The second press of the menu button within the double-click time in a
    // window that has a requester for it opens that requester.
    bool open_dm_request(native::Bus& b);
    // The double-click time of the current Preferences, in microseconds.
    u64 double_click_us() const;

    static constexpr u32 kVectors = intuition_lvo::Last / 6;

    u32 open_screen_body(u32 new_screen, u32 tags);

    // DisplayAlert: 80 columns of topaz 8 across 640 pixels, at most 32
    // lines, each read to its zero within 1024 bytes. Recovery alerts are
    // amber, dead ends red, and the answer comes with SIGF_INTUITION, the
    // signal exec keeps for Intuition.
    static constexpr u32 kAlertColumns = 80;
    static constexpr u32 kMaxAlertLines = 32;
    static constexpr u32 kMaxAlertLineBytes = 1024;
    static constexpr u32 kAlertSignal = 1u << 5;
    // How long a wait for a held gadget sleeps before it looks again.
    static constexpr u64 kHeldWaitUs = 1000000;
    static constexpr u32 kRecoveryAmber = 0xFFAA00;
    static constexpr u32 kDeadEndRed = 0xFF0000;
    static constexpr i32 kAlertFrameColumns = 4;
    static constexpr i32 kAlertFrameRows = 2;
    // One line of an alert's message, read before anything shows.
    struct AlertLine {
        i32 x = 0;
        i32 y = 0;
        u32 length = 0;
        u8 text[kAlertColumns]{};
    };
    // The alert up now: its screen, and the task waiting for the answer
    // of a recovery alert.
    struct Alert {
        u32 screen = 0;
        u32 waiter = 0;
        bool answered = false;
        bool left = false;
        // Set from the first check until the alert ends, as opening its
        // screen can yield to another task.
        bool claimed = false;
    };
    struct ScreenRecord;
    static bool read_alert_lines(native::Bus& b, u32 at, AlertLine* lines, u32& count);
    // No time at all: the alert stays until it is answered.
    static constexpr u64 kNoTimeout = ~u64(0);
    i32 display_alert_body(u32 number, u32 string, u32 height, u64 timeout_us);
    bool wait_for_alert(u32 task, u64 timeout_us);
    u32 open_alert_screen(u32 height);
    // The front screen, the alert's own screen aside: windows that name no
    // screen open there.
    u32 usual_front() const;
    // Whether the running task holds a lock the input task needs to answer
    // an alert.
    bool holds_input_lock() const;
    void draw_alert(ScreenRecord& rec, bool dead_end, const AlertLine* lines, u32 count,
                    u32 height);
    void end_alert(bool left, bool later = false);
    bool alert_takes(InputItem& item);
    bool close_screen_body(u32 screen);
    void display_beep_body(u32 screen);
    void end_flashes(u64 now);
    void screen_to_front_body(u32 screen);
    u32 open_window_body(u32 new_window, u32 tags, bool copy_title);
    void close_window_body(u32 window);
    u32 build_easy_request_body(u32 window, u32 easy_struct, u32 idcmp, u32 args);
    i32 sys_req_handler_body(u32 window, u32 idcmp_ptr, bool wait);
    void free_sys_request_body(u32 window);
    i32 easy_request_body(u32 window, u32 easy_struct, u32 idcmp_ptr, u32 args);
    bool auto_request_body(u32 window, u32 body, u32 pos_text, u32 neg_text, u32 pos_flags,
                           u32 neg_flags, i32 width, i32 height);
    // The requester AutoRequest and BuildSysRequest show: the texts of the body
    // and a button for each of the two others that is there. Its window, or 0.
    u32 build_text_request(u32 window, u32 body, u32 pos_text, u32 neg_text, u32 idcmp,
                           i32 width, i32 height);
    bool modify_idcmp_body(u32 window, u32 flags);
    void set_window_titles_body(u32 window, u32 title, u32 screen_title, bool copy_title);
    // The copies set_window_titles and open_window keep for their Hombre
    // callers, after a patch ran the function: the title at wd_Title, or a
    // screen title, when it still shows given.
    void keep_title_copy(u32 window, u32 given);
    void keep_screen_title_copy(u32 window, u32 given);
    void refresh_window_frame_body(u32 window);
    void window_to_front_body(u32 window);
    void window_to_back_body(u32 window);
    bool window_limits_body(u32 window, i32 width_min, i32 height_min, u32 width_max,
                            u32 height_max);
    u32 add_glist_body(u32 window, u32 gadget, i32 position, i32 count);
    u32 remove_glist_body(u32 window, u32 gadget, i32 count);
    void refresh_glist_body(u32 gadget, u32 window, i32 count);
    void new_modify_prop_body(u32 gadget, u32 window, u32 flags, u32 hpot, u32 vpot, u32 hbody,
                              u32 vbody, i32 count);
    void on_gadget_body(u32 gadget, u32 window);
    void off_gadget_body(u32 gadget, u32 window);
    bool activate_string_body(u32 gadget, u32 window);
    u32 screen_draw_info_body(u32 screen);
    void draw_image_body(u32 rp, u32 image, i32 left, i32 top);
    void draw_image_state_body(u32 rp, u32 image, i32 left, i32 top, u32 state, u32 draw_info);
    void erase_image_body(u32 rp, u32 image, i32 left, i32 top);
    void set_menu_strip_body(u32 window, u32 menu);
    void clear_menu_strip_body(u32 window);
    void report_mouse_body(u32 window, bool on);
    void help_control_body(u32 window, u32 flags);
    // What the pointer is over for gadget help, and telling of a change.
    struct Help {
        u32 window = 0;
        u32 address = 0;
        u16 code = 0;
        // The gadget's whole answer: another one is news.
        u32 answer = 0;
        bool operator==(const Help&) const = default;
    };
    Help help_under_pointer();
    void report_help();
    void move_window_to_body(u32 window, i32 left, i32 top);
    void size_window_to_body(u32 window, i32 width, i32 height);
    void change_window_box_body(u32 window, i32 left, i32 top, i32 width, i32 height);
    void zip_window_body(u32 window);
    void move_window_body(u32 window, i32 dleft, i32 dtop);
    void size_window_body(u32 window, i32 dwidth, i32 dheight);

    static constexpr u32 kMaxRequesters = 64;
    static constexpr u32 kMaxRequesterButtons = 8;
    static constexpr u32 kMaxRequesterLabel = 40;
    static constexpr u32 kMaxRequesterText = 1024;
    static constexpr u32 kMaxRequesterGadgetText = 256;
    static constexpr u32 kMaxRequesterLines = 32;
    static constexpr i32 kRequesterMargin = 8;
    static constexpr i32 kRequesterTextPad = 8;
    static constexpr i32 kRequesterGap = 8;
    // A button is this much higher than the font of its label.
    static constexpr i32 kRequesterButtonLeading = 6;
    static constexpr i32 kRequesterButtonPad = 12;
    static constexpr i32 kRequesterButtonGap = 8;

    // One of the two DrawInfo pen sets IPrefs sends: kind 0 for screens of
    // four colours or fewer, kind 1 for the rest.
    struct PenPrefs {
        bool set = false;
        u16 pen[chrome::kDrawInfoPens]{};
    };

    // The Workbench screen mode IPrefs sent in a type 1 record: the mode's
    // DisplayID, the size (0xFFFF for the mode's own), the depth and the
    // control word. OpenWorkBench starts the screen over in it.
    struct ScreenModePrefs {
        bool set = false;
        u32 mode_id = 0;
        u32 width = 0;
        u32 height = 0;
        u32 depth = 0;
        u32 control = 0;
    };

    // The memory the pixels and colours of a screen take, which a screen
    // started over in another mode gets afresh: the planes of its BitMap and
    // of its backdrop's, and the two tables of its ColorMap.
    // A screen's bitmaps are planar, or deep in fmt for a HOMBRE mode; a
    // deep screen has 256 pens. Its windows' bitmaps are of the same kind.
    struct Surface {
        bool deep = false;
        PixFmt fmt = PixFmt::Lut8;
    };

    struct ScreenBuffers {
        u32 bytes_per_row = 0;
        u32 plane_bytes = 0;
        u32 color_count = 0;
        u32 color_bytes = 0;
        u32 planes = 0;
        u32 backdrop_planes = 0;
        u32 colors = 0;
        u32 low_colors = 0;
        Surface surface{};
        u32 width = 0;

        // Works the sizes out for the screen's size and depth, with entries
        // colours asked for. False when the planes are more bytes than an
        // address reaches. A deep screen keeps its pixels where planes go,
        // in fast memory or the video memory window.
        bool size(u32 width, u32 height, u32 depth, Surface surface, u32 entries = 0);
        // False, with nothing left allocated, when there is no memory.
        bool allocate(Exec& exec, Graphics& graphics);
        void release(Exec& exec, Graphics& graphics);
        // Points the screen's BitMap, its backdrop's and its ColorMap at the
        // buffers; deep BitMaps join graphics' table with the palette.
        // False when graphics' table of deep bitmaps has no room for them.
        bool attach(native::Bus& b, Graphics& graphics, u32 bitmap, u32 backdrop_bitmap, u32 map,
                    u32 height, u32 depth, const u32* palette) const;
    };

    // What a screen owns in guest memory, so that closing it never has to
    // believe a guest field.
    struct ScreenRecord {
        void take(const ScreenBuffers& buffers);

        u32 addr = 0;
        u32 owner = 0;
        // The program that opened it, by its number, which no later program
        // of the same task has; 0 for none and for an alert.
        u32 program = 0;
        u32 screen_bytes = 0;
        u32 planes = 0;
        u32 planes_bytes = 0;
        u32 backdrop_bitmap = 0;
        u32 backdrop_bitmap_bytes = 0;
        u32 backdrop_planes = 0;
        u32 backdrop_planes_bytes = 0;
        u32 backdrop_rp = 0;
        u32 backdrop_rp_bytes = 0;
        u32 colormap = 0;
        u32 colormap_bytes = 0;
        u32 color_count = 0;
        u32 colormap_entries = 0;  // SA_ColorMapEntries, as asked
        u32 colors = 0;
        u32 colors_bytes = 0;
        u32 low_colors = 0;
        u32 low_colors_bytes = 0;
        u32 title = 0;
        u32 title_bytes = 0;
        // The font of the screen's titles and menus, OpenFont'ed, the
        // TextAttr sc_Font points to, which names it, and what its height
        // makes of the title bars. Windows opened on the screen take the
        // font into their RastPorts too, unless it is the screen font of
        // the preferences.
        u32 font = 0;
        u32 font_attr = 0;
        bool windows_inherit_font = true;
        chrome::Metrics metrics{};
        u32 draw_info = 0;  // the DrawInfo GetScreenDrawInfo hands out, made on first use
        u32 width = 0;
        u32 height = 0;
        u32 depth = 0;
        u32 mode_id = kInvalidModeId;
        bool quiet = false;  // the screen shows no title bar of Intuition's
        // SHOWTITLE: the title bar shows in front of the backdrop windows.
        bool show_title = true;
        // Where the screen shows: LeftEdge, always 0, and TopEdge in rows of
        // its view; whether the user may drag it.
        i32 left = 0;
        i32 top = 0;
        bool draggable = true;
        // The RasInfo its ViewPort points to.
        u32 ras_info = 0;
        // The bitmap shown: the screen's own until ChangeScreenBuffer
        // installs another. With retake, compose first takes what it holds
        // as the backdrop.
        u32 shown = 0;
        bool retake = false;
        Surface surface{};
        // The 256 colours of a deep screen's pens, kept by graphics.
        const u32* palette = nullptr;
        // The display has the table of the screen's user copper list; the
        // list does more than whole-row colours, and more than the table can
        // show at all.
        bool copper = false;
        bool copper_full = false;
        bool copper_beyond = false;
        // What the user copper list did when RethinkDisplay last read it,
        // and the table made of it, kept while the screens' copper list is
        // shown.
        NothrowArray<UserCopIns> copper_list;
        CopperTable* copper_table = nullptr;
        // During RethinkDisplay: whether the display has the new table, and
        // the one it replaced, which what it shows was drawn with, null when
        // there was none or more than one.
        bool copper_replaced = false;
        CopperTable* copper_before = nullptr;
        u32 first_window = 0;
        u32 palette_gen = 0;
        // The clock time DisplayBeep's flash of the screen ends at, 0 when
        // the screen does not flash.
        u64 flash_until = 0;
        // Colour 0's high and low words before DisplayBeep replaced them,
        // and the colour 0 the screen's shade tables were worked out from.
        u16 beep_high = 0;
        u16 beep_low = 0;
        u32 palette_colour0 = 0;
        // What a batch is still to compose, and what a task holding the
        // screen's bitmap locked keeps from being composed.
        Rect pending = {0, 0, -1, -1};
        Rect held = {0, 0, -1, -1};
        u8 strong_shade[256]{};
        u8 light_shade[256]{};
        // The colours of the chrome pens Intuition last wrote, and the
        // pens it worked them out from. chrome_owned stays false once a
        // program changes one of those pens: they do not come back while
        // the screen is open.
        u32 chrome_written[chrome::kDerivedCount]{};
        u32 chrome_basis[chrome::kDrawInfoPens]{};
        bool chrome_owned = false;
        // The planes of the screen's bitmap as compose last left them, and
        // the planes they were copied from; with composed_deep the rows of
        // a deep screen's pixels in composed_fmt, from composed_planes[0].
        // What differs from them was written into the bitmap by other
        // means.
        NothrowArray<u8> composed;
        u32 composed_planes[8]{};
        u32 composed_bytes_per_row = 0;
        u32 composed_rows = 0;
        u32 composed_depth = 0;
        bool composed_deep = false;
        PixFmt composed_fmt = PixFmt::Lut8;
        // A public screen's PubScreenNode, 0 for any other screen, and its
        // bytes with the name behind it.
        u32 pub_node = 0;
        u32 pub_node_bytes = 0;
        // The task told when the last visitor leaves, and its signal bit; no
        // task or no bit for nobody.
        u32 pub_sig_task = 0;
        u32 pub_sig_bit = kNoPubSignal;
        // PubScreenStatus made it private: LockPubScreen refuses it.
        bool pub_private = false;
        // The task that opened it went while visitors held it open.
        bool orphaned = false;
        // The ScreenBuffers of the screen: the bitmap each installs, its
        // DBufInfo, and whether the buffer frees the bitmap: one
        // AllocScreenBuffer made, or one it took over from a freed buffer.
        // A bitmap FreeScreenBuffer left while it was shown, and that no
        // other buffer names, waits in orphan until the screen shows
        // another or closes.
        struct Buffer {
            u32 sb = 0;
            u32 bitmap = 0;
            u32 dbi = 0;
            bool owned = false;
        };
        static constexpr u32 kMaxBuffers = 8;
        Buffer buffers[kMaxBuffers]{};
        u32 buffer_count = 0;
        u32 orphan = 0;
    };

    // Whether DisplayBeep flashes the screen by inverting its pixels rather
    // than by changing colour 0.
    static bool inverts(const ScreenRecord& rec) {
        return rec.surface.deep && rec.surface.fmt != PixFmt::Lut8;
    }

    // What a window owns, with its place in the screen's window list.
    struct WindowRecord {
        u32 addr = 0;
        u32 owner = 0;
        u32 window_bytes = 0;
        u32 screen = 0;
        u32 next_window = 0;
        i32 left = 0;
        i32 top = 0;
        i32 width = 0;
        i32 height = 0;
        u32 flags = 0;
        i32 max_w = 0;
        i32 max_h = 0;
        i32 min_w = 0;
        i32 min_h = 0;
        i32 lim_w = 0;
        i32 lim_h = 0;
        u32 rp = 0;
        u32 rp_bytes = 0;
        u32 layer = 0;
        u32 layer_bytes = 0;
        // A GimmeZeroZero window's inner RastPort and layer, which the
        // window's RPort and WLayer are; 0 for other windows.
        u32 inner_rp = 0;
        u32 inner_layer = 0;
        u32 bitmap = 0;
        u32 bitmap_bytes = 0;
        u32 planes = 0;
        u32 planes_bytes = 0;
        // The window's RastPort draws into its screen's bitmap, as a borderless
        // backdrop window on a screen of its own does on an Amiga; the window's
        // own bitmap keeps what it shows for compose.
        bool shares_screen_bitmap = false;
        u32 title = 0;
        u32 title_bytes = 0;
        // The title bar the window opened with: its screen's of that time,
        // whose font the window holds open until it closes.
        chrome::Metrics metrics{};
        u32 user_port = 0;
        bool user_port_owned = false;
        WindowHook size_hook = nullptr;
        bool takes_wheel = false;
        void* size_ctx = nullptr;
        WindowHook close_hook = nullptr;
        void* close_ctx = nullptr;
        ConsoleHook console_hook = nullptr;
        void* console_ctx = nullptr;
        // A NEWSIZE is queued and not yet replied to, and the size the last
        // NEWSIZE reported.
        bool newsize_pending = false;
        i32 newsize_w = 0;
        i32 newsize_h = 0;
        // CloseWorkBench does not wait for the window, and a Workbench
        // reset keeps it.
        bool survives_reset = false;
        // The box its zoom gadget swaps it with.
        WindowBox zoom_box{};
        // How many repeated key messages may wait for their reply.
        u32 repeat_queue = kRepeatQueue;
        // How many mouse move messages may wait for their reply, a word.
        i32 mouse_queue = kMouseQueue;
        u32 help_group = 0;
        bool gadget_help = false;
        // Closed, but still in the screen's lists until their locks are free.
        bool closing = false;
        // The window whose menus this one's menu actions open, 0 for its own.
        u32 menus_from = 0;
    };

    // A requester window EasyRequestArgs or AutoRequest built: the IDCMP
    // classes that are the caller's rather than the requester's, where each
    // button lies, its label kept for redrawing, and the button the pointer
    // holds down.
    struct Requester {
        // One line of the text in the box, and where the box has it.
        struct Run {
            u32 offset = 0;
            u32 length = 0;
            i32 left = 0;
            i32 top = 0;
        };

        u32 window = 0;
        u32 idcmp = 0;
        u32 button_count = 0;
        i32 pressed = -1;
        Rect buttons[kMaxRequesterButtons]{};
        char labels[kMaxRequesterButtons][kMaxRequesterLabel]{};
        u8 label_length[kMaxRequesterButtons]{};
        // The body's text, kept for it to be painted again.
        char text[kMaxRequesterText]{};
        u32 text_bytes = 0;
        Run runs[kMaxRequesterLines]{};
        u32 run_count = 0;
        Rect text_box{0, 0, -1, -1};
    };

    // The text of a requester: its characters and place in the text area.
    struct RequesterText {
        const char* text;
        u32 length;
        i32 left;
        i32 top;
    };

    // The label of one of the requester's buttons.
    struct RequesterLabel {
        const char* text;
        u32 length;
    };

    struct GadgetHookEntry {
        u32 gadget = 0;
        u32 window = 0;
        GadgetHook hook = nullptr;
        void* ctx = nullptr;
    };

    // An IntuiMessage posted and not yet replied to, with the task that
    // opened its window.
    struct TrackedMessage {
        u32 message = 0;
        u32 owner = 0;
        // The attribute list an IDCMP_IDCMPUPDATE's IAddress points at, and its
        // size, freed with the message.
        u32 update = 0;
        u32 update_bytes = 0;
    };

    // The strip shown while the right button is held: which title is open,
    // which items are highlighted, and the layout read from the guest
    // structures.
    struct MenuMode {
        bool active = false;
        u32 screen = 0;
        u32 window = 0;
        u32 strip = 0;
        u32 title = menu_layout::kNoTitle;
        i32 item = -1;
        i32 sub = -1;
        bool sub_hover = false;
        u32 title_count = 0;
        u32 item_count = 0;
        u32 sub_count = 0;
        Rect overlay{0, 0, -1, -1};
        menu_layout::Title titles[menu_layout::kMaxTitles]{};
        menu_layout::Item items[menu_layout::kMaxItems]{};
        menu_layout::Item subs[menu_layout::kMaxItems]{};
        menu_layout::Geometry geometry{};
    };

    // A menu item the user picks: the items of its level, which it may
    // exclude, and its menu number.
    struct MenuPick {
        u32 item = 0;
        const menu_layout::Item* level = nullptr;
        u32 level_count = 0;
        u16 code = 0;
    };

    enum class GadgetKind : u8 {
        None = 0,
        Close = 1,
        Depth = 2,
        Prop = 3,
        Bool = 4,
        Zoom = 5,
        Requester = 6,  // a boolean gadget of a requester
        ScreenDepth = 7,
        Taken = 8,  // no gadget: a press whose release nobody hears of
    };
    enum class Drag : u8 { None = 0, Move = 1, Size = 2, Prop = 3, Screen = 4 };

    static void reply_message(void* ctx, u32 message);
    static void on_damage(void* ctx, m68k::Machine& m, u32 bitmap, u32 layer, const Rect& rect);

    // --- the locks ------------------------------------------------------------
    //
    // A change to the screens or their windows takes IntuitionBase's lock, the
    // screen's Layer_Info, its bitmap's and every window layer of it, all of
    // them or none, and drawing into a window takes the window's layers. What
    // AmigaOS does in Intuition's own time, such as MoveWindow, is made at once
    // when its locks can be had, which a task holding them itself always can,
    // and is otherwise left to the input task, which waits for them as
    // AmigaOS's does, or to the next run_input that finds them free.

    // A change left for later.
    struct Change {
        enum class Kind : u8 {
            MoveBy,
            MoveTo,
            SizeBy,
            SizeTo,
            Box,
            Zip,
            WindowToFront,
            WindowToBack,
            WindowInFrontOf,
            ScreenToFront,
            ScreenToBack,
            // A screen to row top, or by top rows.
            ScreenMove,
            ScreenMoveBy,
            Activate,
            CloseWindow,
            CloseScreen,
            RefreshFrame,
            RefreshGadgets,
            EndRequest,
            // The public screen list's node, brought up to date.
            PublicList,
            // The Workbench screen, drawn again.
            RedrawScreen,
            // The system's theme, changed.
            Retheme,
            // A screen's palette was written straight into its ColorMap.
            PaletteMoved,
            // A screen's title bar, put in front of or behind its backdrop
            // windows.
            TitleBar,
        };
        Kind kind;
        // The window or screen it changes.
        u32 target;
        i32 left = 0;
        i32 top = 0;
        i32 width = 0;
        i32 height = 0;
        // EndRequest's requester.
        u32 requester = 0;
        // Which request for an activation an Activate is, counting up.
        u32 activation = 0;
        // The theme a Retheme asks for.
        u8 theme = 0;
        // Counts up in the order the changes were left.
        u32 serial = 0;
        // The window a WindowInFrontOf goes in front of.
        u32 behind = 0;
    };
    // A change made as it was asked for, and the task making it.
    struct Making {
        Change change;
        u32 task;
    };
    // The visits LockPubScreen counts, apart for each task and program.
    struct Visit {
        u32 screen;
        u32 task;
        u32 program;
        u32 count;
    };
    // The layer locks BeginRefresh took, for EndRefresh to give back.
    struct Refresh {
        u32 window;
        u32 task;
        std::vector<u32> locks;
    };
    // How deep the batch of a task is.
    struct Batch {
        u32 task;
        u32 depth;
    };

    static void task_ended(void* ctx, u32 task, bool self);
    static void program_ended(void* ctx, u32 program);
    static void view_program_gone(void* ctx);
    void screen_locks(LockSet& locks, u32 screen) const;
    void window_locks(LockSet& locks, u32 window) const;
    // What opening a window on the screen takes with those flags: the screen's
    // locks, and the active window's when it gives up its title bar.
    void opening_locks(LockSet& locks, u32 screen, u32 flags) const;
    // What closing the screen takes: its locks, and for the public screen the
    // public list's.
    void closing_locks(LockSet& locks, u32 screen) const;
    // Takes locks ahead of a patch run from outside any 68000 run: no other
    // task is switched to during one, so the original it calls cannot wait for
    // them, and finds them held.
    template <typename Collect>
    void lock_for_patch(LockSet& locks, Collect collect);
    bool take_screen(LockSet& locks, u32 screen, LockWait wait);
    // The window's locks, waited for where the running code may; false when
    // they cannot be had.
    bool take_window(LockSet& locks, u32 window);
    bool on_input_task() const;
    // While the menus are open the input task waits for no layer: the task
    // that holds one may itself be waiting for the menus to close.
    LockWait input_wait(LockWait wait) const;
    // SetMenuStrip and ClearMenuStrip, which a strip of 0 stands for.
    void change_menu_strip(u32 window, u32 menu);
    // The input task holds the menu lock while the menus are open, so that a
    // program changing a strip waits until they close. False when it cannot
    // be had.
    bool lock_menus();
    // Gives the menu lock back once no menus are open.
    void unlock_menus();
    // Makes the change now when its locks can be had, else leaves it for
    // later. Changes to one window or screen are made in the order asked, as
    // are those to the depth order of a screen's windows and of the screens.
    void ask_change(const Change& change);
    void ask_later(const Change& change);
    // False while the change's locks cannot be had.
    bool make_change(const Change& change, LockWait wait);
    // Whether later must be made after earlier.
    bool must_follow(const Change& later, const Change& earlier) const;
    // Whether the change must wait for one another task is making.
    bool follows_one_being_made(const Change& change) const;
    // A new request for an activation, which the ones still to be made give
    // way to.
    u32 new_activation();
    // Forgets the changes left for a window or screen that goes.
    void drop_changes(u32 target);
    void run_changes();
    // Has the input task woken now, and again when a lock comes free while
    // work waits for one.
    void wake_input();
    void arm_release_wake();
    // Whether the input can be taken now.
    bool ready_for_input(const InputItem& item);
    void move_window_now(u32 window, i32 left, i32 top);
    void offset_window_box_now(u32 window, i32 dleft, i32 dtop, i32 dwidth, i32 dheight);
    void change_window_box_now(u32 window, i32 left, i32 top, i32 width, i32 height);
    void zip_window_now(u32 window);
    void window_to_front_now(u32 window);
    void move_window_in_front_of_now(u32 window, u32 behind);
    void window_to_back_now(u32 window);
    void screen_to_front_now(u32 screen);
    void screen_to_back_now(u32 screen);
    void move_screen_body(u32 screen, i32 dx, i32 dy);
    void move_screen_now(u32 screen, i32 top, bool by);

    struct ViewSize {
        u32 width;
        u32 height;
    };
    // The view a screen shows in: its mode's nominal size grown to the
    // screen's, the front screen's for the front screen and a deep one.
    ViewSize view_of(const ScreenRecord& rec) const;
    // TopEdge within what the view allows: at the top at the highest, and
    // at the lowest with the title bar still on the view, or one row of a
    // screen without one.
    i32 clamp_top(const ScreenRecord& rec, i32 top) const;
    // Puts the screen at row top of its view, as far as it may go.
    void place_screen(ScreenRecord& rec, i32 top);
    // Tells the display which screens it shows and where.
    void publish_view();

    void activate_window_now(u32 window);
    void refresh_window_frame_now(u32 window);
    // The colours the screen's DrawInfo pens have, in DrawInfo's order.
    // False when they cannot be read.
    bool screen_pen_rgb(ScreenRecord& rec, u32* pen_rgb);
    // Keeps the colours the screen's chrome pens have now as those
    // Intuition wrote, after Intuition wrote them.
    void record_chrome_pens(ScreenRecord& rec);
    // Gives every chrome pen of the screen its colour in palette and marks
    // the palette changed.
    void write_chrome_palette(ScreenRecord& rec, const u32* palette);
    // Gives every chrome pen of the screen the colours of the theme's static
    // table.
    void write_theme_palette(ScreenRecord& rec, chrome::Theme theme);
    // The theme's chrome for every screen, the bars and every window's
    // frame, gadgets and requester body, and the screens composed again.
    void retheme_now(chrome::Theme theme);
    // PaletteMoved: a screen's pens were written straight into its
    // ColorMap, so its ownership of the chrome pens is checked and the
    // colour watch hears of the new pens.
    void palette_moved_now(u32 screen);
    // Draws every window of the screen's gadgets again.
    void refresh_screen_gadgets(u32 screen);
    // The field, text and buttons of a system requester's body.
    void paint_requester_body(const Requester& req);
    // The window that was active when another opened: wd_Parent and
    // wd_Descendant.
    void link_parent(u32 window, u32 parent);
    u32 open_parent(u32 window) const;
    void unlink_parent(u32 window);
    // CloseWindow in two parts: what the program can still reach through the
    // window, and the window's place on its screen with its memory.
    void detach_window(u32 window);
    void destroy_window(u32 window);
    // BeginRefresh's hold of the window's layers and EndRefresh's end of it.
    void begin_refresh(u32 window);
    void end_refresh(u32 window);
    void damage_layer(u32 layer, bool all);
    // The screen visitors get that name none, 0 without one.
    u32 public_screen() const;
    // The Workbench's screen, or the front one while there is none.
    u32 workbench_screen() const;
    // The screen of one who asks for the Workbench's: with SHANGHAI set the
    // default public screen.
    u32 asked_workbench() const;
    // The locks LockPubScreen gave on the screen, which UnlockPubScreen has
    // yet to end.
    u32 pub_lock_count(u32 screen) const;
    // Those locks and the visitor windows, as psn_VisitorCount has them.
    u32 visitor_count(u32 screen) const;
    bool has_windows(u32 screen) const;
    void add_visit(u32 screen);
    void drop_visit(u32 screen);
    // Forgets the visits whose task or program, as holder names, is value.
    void drop_visits(u32 Visit::*holder, u32 value);
    // The task is told of no visitors any more.
    void forget_pub_task(u32 task);
    void visits_changed(u32 screen);
    void visitor_left(u32 screen);
    // The public screens and the list of their nodes.
    u32 make_pub_node(u32 length, u32& bytes);
    u32 copy_pub_node(u32 name, u32& bytes);
    u32 find_pub_screen(u32 name) const;
    u32 visitable(u32 screen) const;
    void copy_pub_name(u32 screen, u32 buffer);
    void name_workbench(u32 from, u32 to);
    void drop_pub_node(ScreenRecord& rec);
    void pub_list_changed(u32 screen);
    void write_pub_list();
    // Whether the running task is in the middle of a batch.
    bool batching() const;
    void flush_held();

    // Maps each of the screen's 2^depth pens to the darker pen of those whose
    // colour is nearest to its own colour at 70% and at 85%.
    void rebuild_shade_tables(ScreenRecord& srec);
    // Whether the screen's palette moved since its shade tables were worked
    // out: a new generation, or colour 0 changed other than through graphics.
    bool palette_moved(ScreenRecord& srec);
    // The screen is the default one, or the front one while none has been
    // made default yet.
    bool default_candidate(u32 screen) const;
    // The stored pens that fit a screen of depth, or null when that set has
    // not arrived.
    const u16* pen_prefs_for(u32 depth) const {
        const PenPrefs& prefs = pen_prefs_[depth > 2 ? 1 : 0];
        return prefs.set ? prefs.pen : nullptr;
    }
    void store_palette_prefs(u32 prefs, u32 size);
    // Takes the pointer image of a type 7 record, and gives back what
    // SetIPrefs answers: 0 when it is not taken, else the BitMap it replaces
    // or 0xFFFFFFFF.
    u32 store_pointer_prefs(u32 prefs, u32 size);
    void set_pointer_colour(u32 colour, u32 rgb);
    // Draws the front screen again, pointer included.
    void redraw_pointer();
    void store_pen_prefs(u32 prefs, u32 size);
    void store_screen_mode_prefs(u32 prefs, u32 size);
    // Builds the default screen anew in the mode, size and depth of the
    // stored screen mode when they are not the screen's own, as OpenWorkBench
    // starts it over: new planes and colours, its windows kept and fitted to
    // the new size. A mode that cannot be had, or too little memory, leaves
    // the screen as it is.
    void apply_screen_mode_prefs(ScreenRecord& rec);
    void store_font_prefs(u32 prefs, u32 size);
    // What the height of a TextFont makes of a title bar.
    chrome::Metrics font_chrome(u32 font) const;
    const chrome::Metrics& window_metrics(u32 window) const;
    // Gives the screen the font the TextAttr names, or the default font
    // for 0 and for a font not in memory or too tall for a title bar: its
    // own TextAttr, its RastPort, its bar height and its DrawInfo follow.
    void set_screen_font(ScreenRecord& rec, u32 text_attr, bool windows_inherit);
    // Puts the default screen in the screen font of the preferences and
    // draws its bar again. A Workbench with windows open keeps the font it
    // has until OpenWorkBench starts the screen over.
    void apply_font_prefs(u32 screen);
    // The screen's BACKGROUNDPEN, 0 without a DrawInfo.
    u32 background_pen(u32 screen);
    void write_colormap_rgb(ScreenRecord& srec, u32 pen, u32 rgb);
    // Writes the stored palette into the screen's ColorMap over its default
    // palette and marks the palette changed.
    void apply_palette_prefs(ScreenRecord& srec);
    // Makes the colours written into the screen's ColorMap take effect.
    void palette_written(const ScreenRecord& srec);
    // Works the menu and chrome colours out of the screen's DrawInfo pens
    // and writes them into its ColorMap, at the pens the screen's depth gives
    // the chrome, then recomposes. Screens of the classic look have none.
    void update_chrome_palette(u32 screen);
    // Clears the screen to its BACKGROUNDPEN, draws its title bar again and
    // recomposes every pixel, as OpenWorkBench starts the screen over.
    void reset_screen(u32 screen);
    // Has the Workbench open its windows again after CloseWorkBench closed
    // them; nothing when they are open.
    void open_workbench_windows();
    void compose(u32 screen, Rect r);
    // Whether the window may draw through its RastPort into its screen's
    // bitmap, as a borderless backdrop window on a screen of its own does.
    bool shares_screen_bitmap_allowed(const WindowRecord& rec,
                                      const ScreenRecord& srec) const;
    // Points the window's RastPort and layer at the screen's bitmap.
    void share_screen_bitmap(WindowRecord& rec);
    // Takes what was written into the screen's bitmap under the window into
    // its own bitmap, and points its RastPort and layer back at it.
    void unshare_screen_bitmap(WindowRecord& rec);
    // The bitmap the window's gadgets draw in, as its own RastPort and its
    // requesters' layers have it.
    void follow_window_bitmap(const WindowRecord& rec);
    void unshare_screen_windows(u32 screen);
    // Copies what was drawn through the window's layer into the window's
    // own bitmap.
    void take_window_drawing(const WindowRecord& rec, const Rect& area);
    // Gives what was written into the screen's bitmap in r, other than by
    // compose, to the window it shows in, or to the backdrop, where that
    // has not changed since: so it stays when r is composed again.
    void adopt_screen_writes(native::Bus& b, ScreenRecord& srec, const raster::Bitmap& dst,
                             const Rect& r);
    // The same over the whole screen, before its windows move, change order,
    // open or close.
    void adopt_screen_writes(u32 screen);
    // The same over r of the screen, as a draw into its bitmap reports it.
    void adopt_screen_writes(u32 screen, const Rect& r);
    // Keeps r of the bitmap compose just made, to tell later writes by.
    void keep_composed(native::Bus& b, ScreenRecord& srec, const raster::Bitmap& dst,
                       const Rect& r);
    // The same two for a deep screen, pixel by pixel in its format.
    void adopt_pixel_writes(native::Bus& b, ScreenRecord& srec, const raster::Bitmap& dst,
                            const Rect& r);
    void keep_composed_pixels(native::Bus& b, ScreenRecord& srec, const raster::Bitmap& dst,
                              const Rect& r);
    // Whether composed holds the planes of the planar bitmap dst.
    static bool keeps_planes_of(const ScreenRecord& srec, const raster::Bitmap& dst);
    // Takes the bits of one byte column of dst that changed into the kept
    // copy, so each write is taken once.
    static void take_composed(native::Bus& b, ScreenRecord& srec, const raster::Bitmap& dst,
                              u32 row, u32 col, u8 bits);
    // Whether composed holds the pixels of the deep bitmap dst.
    static bool keeps_pixels_of(const ScreenRecord& srec, const raster::Bitmap& dst);
    // Writes the window's box into its layers: the whole window into the
    // outer one and, for a GimmeZeroZero window, what lies inside the
    // borders into the inner one, and the visible part of each of its
    // requesters into that requester's layer. GZZWidth and GZZHeight follow.
    void place_layers(native::Bus& b, const WindowRecord& rec);
    // Writes where the pointer is into the IntuitionBase, the front screen
    // and each of its windows, relative to each one's corner, and to the
    // inner corner in GZZMouseX and GZZMouseY.
    void write_mouse_position();
    bool has_screen(u32 screen) const;
    // The ColorMap of the screen a BitMap is shown on: the screen's own,
    // its backdrop's or one of its windows'. 0 for any other BitMap.
    u32 colormap_of_bitmap(u32 bitmap) const;
    ScreenRecord* find_screen_record(u32 screen) {
        return screen_records_.find_if([&](const ScreenRecord& rec) { return rec.addr == screen; });
    }
    const ScreenRecord* find_screen_record(u32 screen) const {
        return screen_records_.find_if([&](const ScreenRecord& rec) { return rec.addr == screen; });
    }
    // Whether [addr, addr+bytes) is part of a live screen or window's plane
    // block without being that whole block: a program may free a plane it
    // was handed, which would take the block from under the display.
    bool plane_memory_kept(u32 addr, u32 bytes) const;
    static bool keeps_plane_memory(void* ctx, u32 addr, u32 bytes);
    void write_links();
    // Shows the front screen's mode, and runs the machine at the video
    // standard of the mode's monitor.
    void show_front_mode(u32 mode_id);
    void write_window_links(u32 screen);
    void refresh_screen(u32 screen);
    // RethinkDisplay: the display takes the colours of every screen's user
    // copper list and shows the screens again.
    void rethink_display_now();
    CopperTable* read_copper(ScreenRecord& rec);
    CopperTable* make_copper_table(ScreenRecord& rec);
    void show_copper(ScreenRecord& rec, CopperTable* table);
    static void drop_copper_before(ScreenRecord& rec);
    void park_copper(ScreenRecord& rec);
    void show_copper_tables();
    void follow_screens_copper();
    void update_screens_copper();
    void drop_screen_copper(u32 screen);
    void redraw_workbench_screen_now(u32 screen);
    WindowRecord* find_window_record(u32 window) {
        return window_records_.find_if([&](const WindowRecord& rec) { return rec.addr == window; });
    }
    const WindowRecord* find_window_record(u32 window) const {
        return window_records_.find_if([&](const WindowRecord& rec) { return rec.addr == window; });
    }
    u32 last_normal_window(const ScreenRecord& srec, u32 skip_window = 0) const;
    u32 last_window(const ScreenRecord& srec, u32 skip_window = 0) const;
    void insert_window_after(ScreenRecord& srec, WindowRecord& rec, u32 after);
    bool move_window_after(ScreenRecord& srec, WindowRecord& rec, u32 after);
    void restack_window(ScreenRecord& srec, WindowRecord& rec, u32 after);
    void activate_window(u32 window);
    void set_active_window(u32 window);
    void complement_box(native::Bus& b, u32 rp, const Rect& box);
    void ghost_disabled(native::Bus& b, const intuition_detail::WindowView& w, u32 gadget,
                        const Rect& box);
    void ghost_box(native::Bus& b, u32 window, u32 rp, const Rect& box);
    static bool bar_behind_text(void* ctx, u32 rp, u32 bg, const Rect& box, Rect& keep);
    // SetPointer and ClearPointer: the window's own pointer from the sprite
    // data at sprite, or none.
    void set_window_pointer(u32 window, u32 sprite, i32 height, i32 width, i32 x_offset,
                            i32 y_offset);
    void clear_window_pointer(u32 window);
    // SetWindowPointerA and the pointer tags of OpenWindowTagList: the image
    // of a pointerclass object, the busy pointer or, without either, the one
    // every window has. The image is copied, so the object may go. With
    // WA_PointerDelay it waits kPointerDelay ticks, and any other change
    // before then takes its place.
    void set_window_pointer_tags(u32 window, u32 tags);
    // Points the display at the pointer to show now: the active window's
    // own, else the one IPrefs gave, else the built-in one.
    void show_pointer();
    // Shows the image a program gave the pointer's sprite in its place,
    // until show_pointer; 0 shows the pointer again.
    void show_sprite_as_pointer(u32 sprite, u32 height);
    void redraw_window_bar(u32 window);
    void redraw_screen_bar(u32 screen);
    // Whether the screen's depth gadget shows pressed.
    bool screen_depth_held(u32 screen) const;
    // The title-bar button of `window` that shows pressed: the one the left
    // button holds, while the pointer is over it.
    chrome::BarButton held_bar_button(u32 window) const;
    // Shows the held title-bar button pressed or released, redrawing its
    // window's bar when that changes.
    void light_bar_button(bool lit);
    // Sends the window the message if its IDCMP flags ask for the class, and
    // otherwise tells its console of the event. False when neither got it.
    bool post_intuimessage(u32 window, u32 idcmp_class, u16 code, u32 iaddress = 0,
                           u32 iaddress_bytes = 0, u16 qualifier = 0, bool unasked = false);
    bool tell_console(const WindowRecord& rec, u32 idcmp_class, u16 code, u32 iaddress,
                      u16 qualifier);
    void post_mouse_button(u16 code);
    // The IDCMPFlags of an open window, 0 for any other.
    u32 window_idcmp(u32 window) const;
    bool tick_outstanding(u32 window) const;
    // Whether the window has as many repeated key messages waiting for their
    // reply as it takes.
    bool repeats_full(const WindowRecord& rec) const;
    // Whether the window has as many mouse move messages waiting for their
    // reply as its mouse queue takes.
    bool mouse_moves_full(const WindowRecord& rec) const;
    // How many messages of the window that wait for their reply match.
    template <typename Match>
    u32 unreplied(u32 window, Match match) const;
    static void notify_idcmp_update(void* ctx, u32 window, const u32* tags, u32 count,
                                    u32 flags, u16 code);
    void post_idcmp_update(u32 window, const u32* tags, u32 count, u16 code);
    void free_message_update(const TrackedMessage& tracked);
    void post_newsize(WindowRecord& rec);
    struct ScreenPoint {
        i32 x;
        i32 y;
    };
    // The pointer in pixels of screen, from its view's top left corner.
    ScreenPoint pointer_on(u32 screen) const;
    // The shown screen at row view_y of the view, the front one when none
    // is.
    u32 screen_at_row(i32 view_y) const;
    u32 pointer_screen(i32 view_y) const;
    // Whether the user works with the screen's menus or gadgets, or drags
    // something on it.
    bool screen_in_use(u32 screen) const;
    u32 alloc_screen_buffer(u32 screen, u32 bitmap, u32 flags);
    void free_screen_buffer(u32 screen, u32 sb);
    bool change_screen_buffer(u32 screen, u32 sb);
    void release_buffer(ScreenRecord& rec, const ScreenRecord::Buffer& buffer);
    static bool on_vp_bitmap(void* ctx, u32 vp, u32 bitmap);
    // Shows the bitmap the screen's RasInfo names.
    void remake_screen(u32 screen);
    void route_pointer(i32 view_x, i32 view_y, u8 buttons, u8 pressed, u8 released, bool moved);
    bool menu_strip_ready(native::Bus& b) const;
    // The window whose menus the active window's menu actions open.
    u32 menu_window() const;
    bool enter_menu_mode(native::Bus& b, i32 x, i32 y);
    void leave_menu_mode();
    void reload_menu(native::Bus& b);
    void hover_menu(native::Bus& b, i32 x, i32 y);
    void release_menu(native::Bus& b, i32 x, i32 y);
    void pick_item(native::Bus& b, u32 window, const MenuPick& pick, u16 qualifier);
    void clear_menu_checked(native::Bus& b, const menu_layout::Item* items, u32 count, u32 mask);
    // The item of the active window's strip the key event is the command key
    // of: right Amiga is held, and it is the first item in the strip's order
    // with the key that can be picked. Items of a disabled menu, disabled
    // items with their subitems, and items that open subitems cannot. A
    // window that traps the right button has no menu operations, and there
    // are none while menus are open or a string gadget is being edited.
    bool find_command(u16 code, u16 qualifier, MenuPick& pick);
    bool take_command_key(u16 code, u16 qualifier);
    static bool is_screen_key(u16 code, u16 qualifier);
    void draw_menu_overlay(native::Bus& b, raster::Bitmap& bitmap, const Rect& clip);
    Rect menu_overlay(const ScreenRecord& srec) const;
    bool start_drag(u32 window, i32 x, i32 y);
    void drag_to(i32 x, i32 y);
    void end_drag();
    void flush_window_messages(u32 port);
    // The window's messages at the port, only those of gadget unless it is 0.
    void remove_window_messages(u32 port, u32 window, u32 gadget = 0);
    bool is_tracked_message(u32 message) const;
    void free_tracked_message(u32 message);
    u32 window_at(i32 x, i32 y) const;
    void set_gadget_disabled(u32 gadget, u32 window, bool disabled);
    // Draws the gadgets of the list, or with border_only only those in the
    // window's borders.
    // With laid_out_only, a BOOPSI gadget that GM_LAYOUT is still to place
    // is left as it is.
    void draw_gadget_list(native::Bus& b, u32 window, u32 first, u32 max_count,
                          bool border_only = false, bool laid_out_only = false);
    bool hit_prop_gadget(native::Bus& b, u32 window, i32 x, i32 y);
    bool hit_bool_gadget(native::Bus& b, u32 window, i32 x, i32 y);
    void draw_custom_gadget(native::Bus& b, u32 window, u32 gadget);
    void draw_string_gadget(native::Bus& b, u32 window, u32 rp, u32 gadget);
    // How a string gadget's text is drawn: the box it shows in, its font
    // and pens, whether its background is filled and whether it shows the
    // cursor.
    struct StringLook {
        Rect box;
        u32 font;
        u8 text_pen;
        u8 back_pen;
        bool fill;
        bool editing;
    };
    void draw_string_text(native::Bus& b, u32 rp, u32 gadget, const StringLook& look);
    bool hit_string_gadget(native::Bus& b, u32 window, i32 x, i32 y);
    void string_cursor_to(native::Bus& b, u32 gadget, u32 window, i32 x);
    void end_string(bool verify, u16 code);
    // Edits a plain string gadget with a raw key as 3.1 does.
    void string_raw_key(u16 code, u16 qualifier);
    // Edits a string gadget with a raw key as 3.1 does.
    StringKey edit_raw(native::Bus& b, u32 gadget, u32 window, u32 info, u32 event, u16 code,
                       u16 qualifier);
    // Edits a string gadget with a typed byte, through the hook of
    // SetEditHook when a program has set one. A beep the key asks for is
    // put in beep when it is given, else done here.
    StringKey edit_key(native::Bus& b, u32 gadget, u32 info, u32 event, u8& csi, u8 byte,
                       bool* beep = nullptr);
    StringKey run_edit_hook(native::Bus& b, u32 gadget, u32 info, u32 event,
                            const TypedKey* raw, u8 character, u8 cursor, bool* beep);
    TypedKey typed_key(u32 code, u32 qualifier, u8 character) const;
    void beep_edited(native::Bus& b, u32 info);
    // What Intuition's own editing hook does with a key.
    static u32 default_edit_hook(void* ctx, u32 hook, u32 work, u32 command);
    Rect string_text_box(native::Bus& b, u32 window, u32 gadget);
    // The font of a string gadget's text: its StringExtend's, else the one
    // its window's titles are in.
    u32 string_font(native::Bus& b, u32 window, u32 gadget) const;
    static u32 string_extend(native::Bus& b, u32 gadget);
    void stamp_event(native::Bus& b, u32 event) const;
    bool hit_custom_gadget(native::Bus& b, u32 window, i32 x, i32 y);
    bool wheel_custom_gadget(u32 window, i32 steps);
    // Makes the BOOPSI gadget the active one, as ActivateGadget does: its
    // GM_GOACTIVE has no input event.
    bool activate_custom(native::Bus& b, u32 window, u32 gadget);
    // The input event to the active gadget, and what it answered.
    u32 custom_input(native::Bus& b, i32 x, i32 y, u32 code, u32 qualifier, u32 event_class);
    void custom_result(native::Bus& b, const ActiveCustom& c, u32 result);
    // The next gadget of the window's tab cycle after from, or with back
    // the one before it, becomes the active one.
    void cycle_tab(native::Bus& b, u32 window, u32 from, bool back);
    // That gadget, 0 when there is none but from.
    u32 tab_target(native::Bus& b, u32 window, u32 from, bool back);
    // A method to the active gadget c; while one runs, drop_custom_gadget
    // only lets the gadget go and keeps its GadgetInfo and InputEvent for
    // the calls still using them.
    u32 send_custom(const ActiveCustom& c, const u32* msg, u32 count);
    // Ends the active gadget as the user did not: GM_GOINACTIVE with the
    // abort flag when that is safe, and then lets it go.
    void abort_custom_gadget();
    void drop_custom_gadget();
    void forget_strg_editing(u32 gadget);
    // GM_LAYOUT to the custom gadgets of the list, up to max_count of them,
    // that have a relative box or GFLG_RELSPECIAL: initial as they join
    // the window, else after it changed size.
    void layout_gadgets(native::Bus& b, u32 window, u32 first, u32 max_count, bool initial);
    void relayout_window(u32 window);
    // size_window_to, with GM_LAYOUT to the gadgets only when layout says.
    void resize_window(u32 window, i32 width, i32 height, bool layout);

    // buttongclass, propgclass and strgclass, the gadget classes intuition
    // makes.
    static u32 button_class(void* ctx, u32 cl, u32 object, u32 msg);
    static u32 prop_class(void* ctx, u32 cl, u32 object, u32 msg);
    static u32 strg_class(void* ctx, u32 cl, u32 object, u32 msg);
    u32 button_dispatch(u32 cl, u32 object, u32 msg);
    u32 prop_dispatch(u32 cl, u32 object, u32 msg);
    u32 strg_dispatch(u32 cl, u32 object, u32 msg);
    // frameiclass, the image class of bevelled frames.
    static u32 frame_class(void* ctx, u32 cl, u32 object, u32 msg);
    u32 frame_dispatch(u32 cl, u32 object, u32 msg);
    void draw_frame(native::Bus& b, u32 rp, const Rect& box, u32 type, u32 flags, u32 state,
                    u32 draw_info);
    // fillrectclass, the image class of patterned boxes.
    static u32 fillrect_class(void* ctx, u32 cl, u32 object, u32 msg);
    u32 fillrect_dispatch(u32 cl, u32 object, u32 msg);
    // itexticlass, the image class of IntuiText chains.
    static u32 itext_class(void* ctx, u32 cl, u32 object, u32 msg);
    u32 itext_dispatch(u32 cl, u32 object, u32 msg);
    // frbuttonclass, the frame-and-label button class.
    static u32 frbutton_class(void* ctx, u32 cl, u32 object, u32 msg);
    u32 frbutton_dispatch(u32 cl, u32 object, u32 msg);
    // GM_RENDER from a gadget's own method, through its GadgetInfo's
    // RastPort.
    void render_gadget(native::Bus& b, u32 gadget, u32 info, u32 redraw);
    // The prop gadget's pots and bodies from its PGA_ attributes, and how
    // many of them changed.
    u32 set_prop_attrs(native::Bus& b, u32 data, u32 tags);
    // The string gadget's buffers and attributes from its STRINGA_ tags,
    // and whether they changed its text, value, position or look.
    u32 set_strg_attrs(native::Bus& b, u32 gadget, u32 data, u32 tags, bool initial);
    // Points a string buffer at value, or at a block of MaxChars bytes
    // when value is 0 and allocate says so, giving back the one the class
    // made before.
    void assign_strg_buffer(native::Bus& b, u32 data, u32 field, u32 bytes_at, u32 owns,
                            u32 value, bool allocate);
    // Gives back the string buffers the class made.
    void free_strg_buffers(native::Bus& b, u32 data);
    // strgclass's box, drawing and editing.
    Rect strg_box(native::Bus& b, u32 object, u32 info);
    void strg_render(native::Bus& b, u32 object, u32 data, u32 info, u32 rp);
    void strg_draw(native::Bus& b, u32 object, u32 data, u32 info);
    u32 strg_go_active(native::Bus& b, u32 object, u32 data, u32 msg);
    u32 strg_handle_input(native::Bus& b, u32 object, u32 data, u32 msg);
    void strg_go_inactive(native::Bus& b, u32 object, u32 data, u32 info);
    // The PGA_Top a moved knob gives, kept with the pots.
    void prop_top_from_pots(native::Bus& b, u32 data);
    // Tells the prop gadget's targets where its knob is.
    void notify_prop(native::Bus& b, u32 gadget, u32 data, u32 info, bool interim);
    // A click in the prop gadget's container beside its knob moves it a
    // page towards the point, window-relative wx, wy: false when it moves
    // no further.
    bool page_prop(native::Bus& b, u32 gadget, u32 data, u32 info, i32 wx, i32 wy);
    void release_bool_gadget(native::Bus& b, u32 window, i32 x, i32 y);
    void draw_bool_gadget(native::Bus& b, u32 window, u32 rp, u32 gadget);
    void draw_gadget_imagery(native::Bus& b, u32 rp, u32 gadget, u32 render, const Rect& box);
    void redraw_bool_gadget(native::Bus& b, u32 window, u32 rp, u32 gadget, u32 old_flags);
    bool gadtools_draws(native::Bus& b, u32 window, u32 rp, u32 gadget);
    void complement_gadget(native::Bus& b, u32 window, u32 rp, u32 gadget);
    void drag_prop(i32 x, i32 y);
    void end_prop_drag();
    void drop_prop_drag(native::Bus& b);
    void call_gadget_hook(u32 gadget, u32 vert_pot);
    void report_image_damage(const raster::RastPortView& view, const Rect& rect);
    void draw_image_mode(u32 rp, u32 image, i32 left, i32 top, u32 state, u32 draw_info);
    static bool has_own_pens(void* ctx, u32 draw_info);
    static void draw_sys_image(void* ctx, u32 rp, u32 which, i32 left, i32 top, i32 width,
                               i32 height, u32 state, u32 draw_info);
    // How draw_image_view complements an image: not, in the two low planes
    // as Intuition's highlights do, or in those and the planes the image has.
    enum class Complement { None, Bitmap, ImagePlanes };
    void draw_image_view(native::Bus& b, const raster::RastPortView& view, u32 image, i32 left,
                         i32 top, Complement complement, bool damage);
    Rect drag_icon_rect(native::Bus& b, const DragIcon& icon) const;
    void draw_drag_box(native::Bus& b, const raster::Bitmap& bitmap, const ScreenRecord& srec,
                       const Rect& clip);
    void clear_gadget_hook(u32 gadget);
    void clear_window_gadget_hooks(u32 window);
    void log_unhandled_gadget_type(u32 gtype);
    u32 find_gadget_window(u32 gadget) const;
    // The screen a requester for the window opens on: the window's own, or
    // without a window the default public screen, which it then visits.
    struct RequesterScreen {
        u32 screen;
        bool visits;
    };
    RequesterScreen requester_screen(u32 window) const;
    // The height of a line of requester text on the screen a requester
    // for window opens on.
    i32 requester_line_height(u32 window);
    // Opens the requester window on the screen of window, or the default
    // one when window is 0 or not open, draws text and buttons and keeps
    // them for SysReqHandler. A 0 title takes the window's, then the system
    // one. The window is at least min_width by min_height and no larger
    // than its screen.
    u32 build_requester(u32 window, u32 title, const RequesterText* text, u32 text_count,
                        const RequesterLabel* labels, u32 label_count, u32 idcmp,
                        i32 min_width, i32 min_height);
    Requester* find_requester(u32 window);
    const Requester* find_requester(u32 window) const;
    void drop_requester(u32 window);
    void draw_requester_button(u32 window, u32 index, bool pressed);

    m68k::Machine* machine_ = nullptr;
    Exec* exec_ = nullptr;
    Graphics* graphics_ = nullptr;
    DisplayState* display_ = nullptr;
    u64 (*clock_)() = nullptr;
    // The tasks inside display_beep: a patch on DisplayBeep that writes a BEL
    // to a console must not be called again by the same task.
    std::vector<u32> beeping_;
    KeyRepeatHook key_repeat_hook_ = nullptr;
    KeymapLibrary* keymaps_ = nullptr;
    u16 qualifier_ = 0;
    u32 base_ = 0;
    u32 front_ = 0;
    u32 default_screen_ = 0;
    WorkbenchHooks workbench_hooks_{};
    WorkbenchRedraw workbench_redraw_ = nullptr;
    void* workbench_redraw_ctx_ = nullptr;
    WorkbenchRetheme workbench_retheme_ = nullptr;
    void* workbench_retheme_ctx_ = nullptr;
    ScreenRedraw screen_redraw_ = nullptr;
    void* screen_redraw_ctx_ = nullptr;
    void (*pen_watch_)(void* ctx, const u32* pen_rgb) = nullptr;
    void* pen_watch_ctx_ = nullptr;
    u32 published_pen_rgb_[chrome::kDrawInfoPens]{};
    bool pen_rgb_published_ = false;
    bool workbench_closed_ = false;
    // The task whose CloseWorkBench closed it.
    u32 workbench_closer_ = 0;
    // The Workbench's task, and the task its open hook's windows belong to
    // while the hook runs.
    u32 workbench_task_ = 0;
    // The task running the Workbench's open hook, 0 for none: the windows it
    // opens are the Workbench's.
    u32 workbench_hook_caller_ = 0;
    u32 pub_screen_list_ = 0;       // LockPubScreenList's List
    std::vector<u32> pub_screens_;  // the public screens in the order they opened
    u32 pub_default_ = 0;           // what SetDefaultPubScreen chose, 0 for nothing
    u16 pub_modes_ = 0;             // what SetPubScreenModes set
    u32 reply_port_ = 0;
    u32 active_window_ = 0;
    u32 pressed_gadget_window_ = 0;
    u32 pressed_gadget_screen_ = 0;
    GadgetKind pressed_gadget_ = GadgetKind::None;
    ActiveCustom custom_;
    SwallowUp swallow_up_;
    // How many methods to the active gadget are running, the task running
    // them, and the GadgetInfos and InputEvents of gadgets let go meanwhile.
    u32 custom_calls_ = 0;
    u32 custom_task_ = 0;
    std::vector<ActiveCustom> custom_stale_;
    // Tasks sleeping in wait_for_held_gadget.
    std::vector<u32> held_waiters_;
    // The window whose held gadget the left button is letting go of. It
    // counts as held until all that the release does is done.
    u32 releasing_window_ = 0;
    u32 held_gadget_window() const;
    bool held_gadget_in(u32 window) const;
    bool may_wait_for_held_gadget(u32 task) const;
    bool is_strgclass(u32 gadget) const;
    void wake_held_waiters();
    // While cycle_tab runs, the request of a gadget it made active that
    // passed the input on again.
    struct TabRequest {
        u32 window = 0;
        u32 from = 0;
        bool back = false;
        bool pending = false;
    };
    bool tab_cycling_ = false;
    TabRequest tab_next_;
    u32 strg_class_ = 0;
    // The input queue and the task that takes it.
    InputItem input_queue_[kInputQueue]{};
    u32 input_head_ = 0;
    u32 input_count_ = 0;
    u32 input_depth_ = 0;
    bool input_lost_logged_ = false;
    u32 input_task_ = 0;
    u32 input_stack_top_ = 0;
    // The window a size drag has changed, to lay out once it ends.
    bool drag_resized_ = false;
    // The string gadget being edited, its window, and how far a CSI
    // sequence of the keyboard has come.
    struct ActiveString {
        u32 window = 0;
        u32 gadget = 0;
        u8 csi = 0;
    };
    ActiveString string_;
    // The hook that edits the text of every string gadget, Intuition's own
    // until a program sets one with SetEditHook.
    u32 edit_hook_ = 0;
    u32 default_edit_hook_ = 0;
    // The last byte of the cursor key a hook is being called for, 0 for a
    // character.
    u8 hook_cursor_ = 0;
    // The struct Preferences GetPrefs hands out and SetPrefs replaces.
    static constexpr u32 kPrefsBytes = 232;
    u8 prefs_[kPrefsBytes]{};
    bool prefs_set_ = false;
    // The screen font IPrefs sent, still OpenFont'ed, and its TextAttr in
    // guest memory.
    u32 screen_font_ = 0;
    u32 screen_font_attr_ = 0;
    // The palette colours IPrefs sent, by pen, with those it set.
    bool palette_prefs_set_[256]{};
    u32 palette_prefs_[256]{};
    PenPrefs pen_prefs_[2];
    ScreenModePrefs wb_mode_;
    bool wb_mode_sent_ = false;  // whether IPrefs has sent a screen mode
    // The pointer images IPrefs sent, the normal one then the busy one, and
    // the BitMaps they came from, which IPrefs gets back to free when
    // a new one replaces them. Without one the built-in images serve.
    PointerShape pointer_shapes_[2]{};
    u32 pointer_bitmaps_[2]{};
    // The pointers windows were given with SetPointer or SetWindowPointerA,
    // until they get another or close. The display shows the active window's,
    // an image through a copy in the pointer colours, in place of the one
    // every window has. A pending one waits so many ticks before it counts.
    static constexpr u32 kPointerDelay = 5;
    struct WindowPointer {
        enum class Kind : u8 { Shared, Own, Busy };
        u32 window = 0;
        Kind kind = Kind::Shared;
        u32 wait = 0;
        PointerShape shape{};
    };
    std::vector<WindowPointer> window_pointers_;
    std::vector<WindowPointer> pending_pointers_;
    void give_window_pointer(const WindowPointer& pointer);
    void show_waited_pointers();
    static bool read_pointer_bitmap(native::Bus& b, u32 bitmap, u32 words, PointerShape& shape);
    PointerShape shown_window_pointer_{};
    // The image a program gave the pointer's sprite.
    PointerShape sprite_pointer_{};
    // The windows a Request() blocks, with its Requester, until EndRequest:
    // a press in one reaches only the gadgets of its newest requester. The
    // box is the requester whole, clip the part of it that shows in the
    // window and saved_box that part when it was saved, a BitMap of
    // saved_bytes long with its planes, layer with layer_rp its layer and
    // RastPort, and clip_region the Region it draws its clip through.
    struct Block {
        u32 window = 0;
        u32 requester = 0;
        Rect box{0, 0, -1, -1};
        Rect clip{0, 0, -1, -1};
        Rect saved_box{0, 0, -1, -1};
        u32 saved = 0;
        u32 saved_bytes = 0;
        u32 layer = 0;
        u32 layer_rp = 0;
        u32 clip_region = 0;
    };
    std::vector<Block> blocks_;
    bool blocked(u32 window) const;
    bool begin_request(u32 requester, u32 window, bool at_pointer = false);
    void end_request(u32 requester, u32 window);
    // Ends the requester that holds the gadget when it has GACT_ENDGADGET.
    void end_gadget_request(native::Bus& b, u32 window, u32 gadget);
    void drop_requests(u32 window);
    void free_saved(const Block& block);
    void free_requester_layer(const Block& block);
    void place_requester_layer(native::Bus& b, const WindowRecord& rec, Block& block);
    // Zeros the layer fields of every live GadgetInfo that uses layer, so
    // none outlives the layer it draws through.
    void forget_layer(u32 layer);
    // A Block goes by value to what draws it: a patch run on the way may end
    // or open a requester, which moves the list.
    void draw_requester(native::Bus& b, Block block);
    // The view of the window's gadgets a requester holds, placed from the
    // requester's corner and size.
    intuition_detail::WindowView request_view(native::Bus& b, const Block& block);
    // The Block of the window's active requester, false when requester is
    // not one of the window's.
    bool active_request(native::Bus& b, u32 window, u32 requester, Block& block) const;
    // The requester a GadgetInfo for the gadget names: the active one that
    // holds it, whatever the caller named, or else the named one.
    u32 info_requester(native::Bus& b, u32 window, u32 gadget, u32 named) const;
    // The view a class works in from a GadgetInfo: its requester's size from
    // the corner its layer draws from, or its window's.
    intuition_detail::WindowView gadget_info_view(native::Bus& b, u32 info);
    // The newest of the window's requesters that holds the gadget, one with
    // no window when none does.
    Block gadget_request(native::Bus& b, u32 window, u32 gadget) const;
    // A requester gadget says so in its type: while its requester is not
    // up, SetGadgetAttrs and DoGadgetMethod send it nothing.
    bool gadget_is_out(native::Bus& b, u32 window, u32 gadget) const;
    // The view the gadget is placed in: its requester's, else its window's.
    intuition_detail::WindowView gadget_view(native::Bus& b, u32 window, u32 gadget);
    // The view of the gadgets a press in the window reaches: those of its
    // newest requester, or its own while it has none.
    intuition_detail::WindowView press_view(native::Bus& b, u32 window);
    Rect requester_gadget_box(native::Bus& b, Block block, u32 gadget);
    void redraw_requester_gadget(native::Bus& b, Block block, u32 gadget, u32 old_flags);
    // The newest requester of the window, one with no window when it has none.
    Block top_request(u32 window) const;
    bool hit_requester_gadget(native::Bus& b, u32 window, i32 x, i32 y);
    void release_requester_gadget(native::Bus& b, u32 window, i32 x, i32 y);
    // The held Close, Depth or Zoom button, or the screen's depth gadget,
    // shows pressed.
    bool bar_button_lit_ = false;
    u32 pressed_bool_gadget_ = 0;  // the boolean gadget the left button holds
    GadgetRenderer gadget_renderer_ = nullptr;
    void* gadget_renderer_ctx_ = nullptr;
    GadgetWheel gadget_wheel_ = nullptr;
    GadgetRelease gadget_release_ = nullptr;
    GadgetPress gadget_press_ = nullptr;
    GadgetArrow gadget_arrow_ = nullptr;
    // The held gadget is an arrow, which steps again as it stays held, after
    // so many ticks.
    bool arrow_held_ = false;
    u32 arrow_ticks_ = 0;
    bool step_arrow(u32 window, u32 gadget, bool step, ArrowReport& report);
    void repeat_arrow();
    GadgetPropCode gadget_prop_code_ = nullptr;
    void post_prop_message(native::Bus& b, u32 window, u32 idcmp_class, u32 gadget);
    // The window the left button drags, and the pointer's offset from its
    // top-left corner (Move) or to its bottom-right corner (Size), or from
    // the knob's top-left corner (Prop).
    Drag drag_ = Drag::None;
    u32 drag_window_ = 0;
    // The screen a Drag::Screen moves; grab_y_ is the row of it held.
    u32 drag_screen_ = 0;
    u32 drag_gadget_ = 0;
    MenuMode menu_;
    // The images an application drags over its screen, drawn above every
    // window: the screen, each Image with its top-left corner and the
    // place on the screen each took when it was set.
    struct IconDrag {
        u32 screen = 0;
        std::vector<DragIcon> icons;
        std::vector<Rect> rects;
    };
    IconDrag icon_drag_;
    // The selection box dragged out over a screen; no box while the screen
    // is 0.
    struct DragBox {
        u32 screen = 0;
        Rect box{0, 0, -1, -1};
    };
    DragBox drag_box_;
    i32 grab_x_ = 0;
    i32 grab_y_ = 0;
    i32 mouse_x_ = 0;
    i32 mouse_y_ = 0;
    // The pointer in pixels of the front screen's view, and the screen
    // whose windows and gadgets take it.
    i32 view_x_ = 0;
    i32 view_y_ = 0;
    u32 input_screen_ = 0;
    u8 buttons_ = 0;  // the mouse buttons held at the last pointer event
    u32 dropped_messages_ = 0;
    std::vector<Batch> batches_;
    // IntuitionBase's lock, which LockIBase takes, and the public screen
    // list's.
    u32 ibase_lock_ = 0;
    u32 pub_list_lock_ = 0;
    // The menu lock, and whether the input task holds it for open menus.
    u32 menu_lock_ = 0;
    bool menu_locked_ = false;
    // The key a command key press went down on, until it is released.
    static constexpr u16 kNoCommandKey = 0xFFFF;
    u16 command_down_ = kNoCommandKey;
    std::vector<Change> changes_;
    std::vector<Making> making_;
    u32 change_serial_ = 0;
    u32 activations_ = 0;
    // The target of the change being made and the task making it.
    u32 running_change_ = 0;
    u32 running_task_ = 0;
    bool running_changes_ = false;
    // Above 0 while the windows of a task that cannot wait for locks go.
    u32 removing_ = 0;
    std::vector<Visit> visits_;
    std::vector<Refresh> refreshes_;
    Help help_{};  // told last
    // Where the pointer was at the last look, and the active window.
    i32 help_x_ = -1;
    i32 help_y_ = -1;
    u32 help_active_ = 0;
    // The last press of the menu button in a window with a wd_DMRequest.
    u32 menu_press_window_ = 0;
    u64 menu_press_us_ = 0;
    // The release of the press that opened one is still to come.
    bool dm_press_ = false;
    u64 last_tick_us_ = 0;  // when intui_ticks last sent one
    // The open screens, the front one first.
    std::vector<u32> screens_;
    // The open windows in the order they opened; the guest window list of
    // each screen holds their depth order.
    std::vector<u32> windows_;
    std::vector<TrackedMessage> messages_;
    SlotList<ScreenRecord> screen_records_{kMaxScreens};
    bool screens_copper_shown_ = false;
    // RethinkDisplay keeps the tables it replaces.
    bool rethinking_ = false;
    SlotList<WindowRecord> window_records_;
    SlotList<Requester> requesters_{kMaxRequesters};
    Alert alert_{};
    // The buttons whose press answered an alert: their release goes nowhere.
    u8 alert_release_ = 0;
    // The screen of an alert that has been answered and is still to close.
    u32 alert_closing_ = 0;
    std::vector<GadgetHookEntry> gadget_hooks_;
    std::vector<u32> gadget_infos_;
    bool unhandled_gadget_types_[8]{};
    NativeVector vectors_[kVectors]{};
    // The vectors of the gated functions, as make_native_library fills them.
    FunctionSlot slots_[kVectors]{};
    Boopsi boopsi_;
};

}
