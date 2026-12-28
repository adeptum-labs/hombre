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


#include "window_class.hpp"

#include "../../chrome/chrome_paint.hpp"
#include "../../chrome/sysimage.hpp"
#include "../../gadtools/gadtools_lvo.hpp"
#include "../../graphics/graphics.hpp"
#include "../../icon/icon_lvo.hpp"
#include "../../input_device/input_device.hpp"
#include "../../intuition/intuition.hpp"
#include "../../workbench/workbench_lvo.hpp"

#include "layout.hpp"

#include <algorithm>
#include <iterator>

namespace hombre::reaction {

using namespace ndk;
using native::Bus;
using sombrero::Canvas;
using sombrero::Edges;
using sombrero::Extent;
using sombrero::Role;

namespace {

// The object's own memory: the InputEvent WINDOW_InputEvent points at, and
// an empty string.
constexpr u32 kEventBytes = 22;
constexpr u32 kEmptyString = kEventBytes;
constexpr u32 kDataBytes = 24;

// Not an event a program hears of: the next message is taken.
constexpr u32 kNoEvent = WMHI_IGNORE;

constexpr u32 kKeyUp = 0x80;
constexpr u32 kTabKey = 0x42;
constexpr u32 kNoKey = 0xFFFFFFFF;
constexpr u32 kCommandKeys = 0xC0;  // the two Amiga keys, as qualifiers
constexpr u32 kKeyClass = 1;        // IECLASS_RAWKEY
constexpr u32 ie_EventAddress = 10;

// struct Requester and struct Menu's items, as far as they are used here.
constexpr u32 kRequesterBytes = 112;
constexpr u32 mi_NextSelect = 32;
constexpr u32 kItemUserData = 34;  // GadTools' long behind a MenuItem
constexpr u32 kMenuNull = 0xFFFF;

// struct AppMessage
constexpr u32 am_Type = 20;
constexpr u32 am_ID = 26;
constexpr u32 kAppMessageBytes = 46;
constexpr u32 kAppWindow = 7;
constexpr u32 kAppIcon = 8;
constexpr u32 kProjectIcon = 4;

constexpr const char* kIntuition = nullptr;
constexpr const char* kWorkbench = "workbench.library";
constexpr const char* kGadTools = "gadtools.library";
constexpr const char* kIcons = "icon.library";

enum Change : u32 {
    kTitles = 1 << 0,
    kIdcmp = 1 << 1,
    kBox = 1 << 2,
    kLayout = 1 << 3,
    kMenus = 1 << 4,
    kHelp = 1 << 5,
    kBusy = 1 << 6,
    kZoom = 1 << 7,
    kFront = 1 << 8,
    kBack = 1 << 9,
    kActivate = 1 << 10,
    kScrollers = 1 << 11,
};

// The glyph of the iconify gadget: the window goes down onto a line.
constexpr i32 kGlyphWidth = 7;
constexpr i32 kGlyphHeight = 7;

// The upright scroller in the right border and the level one in the bottom
// border: clear of the edge, of the title bar and of the size gadget.
constexpr i32 kScrollerThick = 12;
constexpr i32 kScrollerGap = 3;

constexpr i32 kHintPadX = 4;
constexpr i32 kHintPadY = 2;
constexpr i32 kBelowPointer = 16;
// A list of hints ends with the id -1. One without an end stops here: there
// are no more ids.
constexpr u32 kMostHints = 0x10000;

chrome::Metrics metrics_of(Bus& b, u32 screen) {
    chrome::Metrics m;
    m.font_height += static_cast<i32>(b.r8(screen + sc_BarHeight)) - m.bar_height();
    return m;
}

i32 clamped(i32 value, i32 least, i32 most) { return std::max(least, std::min(value, most)); }

}

bool Window::init(const Host& host) {
    static constexpr ClassDef kClasses[] = {
        {kLeaf, "rootclass", kDataBytes, dispatch},
        {"iconify.window", "buttongclass", 0, dispatch_iconify}};
    static constexpr NativeVector kFunctions[] = {{get_class_vector, "WINDOW_GetClass"}};
    records_.clear();
    return offer(host, kLeaf, "", kClasses, std::size(kClasses), kFunctions,
                 std::size(kFunctions));
}

void Window::get_class_vector(void* ctx, m68k::Machine& m) {
    native::set_result(m, owner<Window>(ctx).get_class_body());
}

u32 Window::WINDOW_GetClass() {
    static constexpr FunctionDef kDef{kGetClassLvo, "WINDOW_GetClass", get_class_vector, 0,
                                      {},           false,             0,                true};
    u32 result = 0;
    return patched(kDef, {}, result) ? result : get_class_body();
}

Window::Record* Window::find(const Ref& of, u32 window) {
    Record* r = find(of);
    return r != nullptr && window != 0 && r->shown.window == window &&
                   intuition_->window_open(window)
               ? r
               : nullptr;
}

u32 Window::data_of(Bus& b, u32 object) const {
    return object + b.r16(class_ptr() + cl_InstOffset);
}

u32 Window::call(const char* library, u32 lvo, const LibraryCall& args) {
    const u32 base = library == kIntuition ? intuition_->intuition_base()
                                           : exec_->open_library(library, 0);
    u32 d0 = 0;
    if (base == 0 || !exec_->call_library(base, lvo, args, d0)) {
        d0 = 0;
    }
    if (library != kIntuition && base != 0) {
        exec_->close_library(base);
    }
    return d0;
}

u32 Window::call(u32 lvo, const LibraryCall& args) { return call(kIntuition, lvo, args); }

// --- the object --------------------------------------------------------------

u32 Window::dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    Window& self = owner<Window>(ctx);
    Bus b(*self.machine_);
    const u32 method = b.r32(msg);
    if (!b.ok()) {
        return 0;
    }
    if (method == OM_NEW) {
        return self.make(b, cl, object, msg);
    }
    const Record* r = self.records_.find(object);
    if (r == nullptr) {
        return self.boopsi().call_super(cl, object, msg);
    }
    const Ref ref{object, r->serial};
    switch (method) {
    case OM_SET:
    case OM_UPDATE: {
        const u32 count = self.boopsi().call_super(cl, object, msg);
        return self.find(ref) != nullptr ? count + self.set(b, ref, b.r32(msg + 4)) : count;
    }
    case OM_GET: {
        u32 value = 0;
        if (!self.get(b, object, b.r32(msg + 4), value)) {
            return self.boopsi().call_super(cl, object, msg);
        }
        b.w32(b.r32(msg + 8), value);
        return b.ok() ? 1 : 0;
    }
    case OM_DISPOSE:
        self.dispose(object);
        return self.boopsi().call_super(cl, object, msg);
    case WM_OPEN:
        return self.open(ref);
    case WM_CLOSE:
        self.close(ref);
        self.remove_icon(ref);
        return 1;
    case WM_HANDLEINPUT:
        return self.handle_input(ref, b.r32(msg + 4));
    case WM_ICONIFY:
        return self.iconify(ref) ? 1 : 0;
    case WM_RETHINK:
    case WM_NEWPREFS:
        return self.rethink(ref) ? 1 : 0;
    case WM_ACTIVATEGADGET: {
        const u32 window = r->shown.window;
        const u32 root = r->root;
        return window != 0 &&
                       self.layout_->ActivateLayoutGadget(root, window, 0, b.r32(msg + 4))
                   ? 1
                   : 0;
    }
    default:
        return self.boopsi().call_super(cl, object, msg);
    }
}

u32 Window::make(Bus& b, u32 cl, u32 object, u32 msg) {
    const u32 made = boopsi().call_super(cl, object, msg);
    if (made == 0) {
        return 0;
    }
    Record* r = records_.add(made);
    if (r == nullptr) {
        boopsi().dispose_object(made);
        return 0;
    }
    r->serial = ++serials_;
    const Ref ref{made, r->serial};
    set(b, ref, b.r32(msg + 4));
    return find(ref) != nullptr ? made : 0;
}

void Window::dispose(u32 object) {
    const Ref ref{object, records_.find(object)->serial};
    close(ref);
    remove_icon(ref);
    const Record* r = find(ref);
    if (r == nullptr) {
        return;
    }
    const Record was = *r;
    records_.remove(object);
    for (const u32 gadget : {was.scroller[0], was.scroller[1], was.iconify_gadget, was.root}) {
        layout_->release(gadget, object, true);
    }
    if (was.icon != 0 && !was.keep_icon) {
        call(kIcons, icon_lvo::FreeDiskObject, {.a = {was.icon}});
    }
}

u32 Window::set(Bus& b, const Ref& ref, u32 list) {
    Record& r = *find(ref);
    const u32 layout = r.root;
    u32 changes = 0;
    u32 count = 0;
    const auto flag = [&](u32 bit, u32 data) {
        r.flags = data != 0 ? r.flags | bit : r.flags & ~bit;
    };
    const auto length = [](u32 data) {
        return static_cast<i32>(static_cast<__INT16_TYPE__>(data & 0xFFFF));
    };
    for (Tags t(b, list); t.next();) {
        const u32 data = t.data;
        const bool on = data != 0;
        ++count;
        switch (t.tag) {
        case WA_Flags:
            r.flags = data;
            break;
        case WA_SizeGadget:
            flag(WFLG_SIZEGADGET, data);
            break;
        case WA_DragBar:
            flag(WFLG_DRAGBAR, data);
            break;
        case WA_DepthGadget:
            flag(WFLG_DEPTHGADGET, data);
            break;
        case WA_CloseGadget:
            flag(WFLG_CLOSEGADGET, data);
            break;
        case WA_SizeBRight:
            flag(WFLG_SIZEBRIGHT, data);
            break;
        case WA_SizeBBottom:
            flag(WFLG_SIZEBBOTTOM, data);
            break;
        case WA_Backdrop:
            flag(WFLG_BACKDROP, data);
            break;
        case WA_Borderless:
            flag(WFLG_BORDERLESS, data);
            break;
        case WA_Activate:
            flag(WFLG_ACTIVATE, data);
            break;
        case WA_ReportMouse:
            flag(WFLG_REPORTMOUSE, data);
            break;
        case WA_RMBTrap:
            flag(WFLG_RMBTRAP, data);
            break;
        case WA_NoCareRefresh:
            flag(WFLG_NOCAREREFRESH, data);
            break;
        case WA_GimmeZeroZero:
            flag(WFLG_GIMMEZEROZERO, data);
            break;
        case WA_SimpleRefresh:
            flag(WFLG_SIMPLE_REFRESH, data);
            break;
        case WA_SmartRefresh:
            if (on) {
                flag(WFLG_SIMPLE_REFRESH, 0);
            }
            break;
        case WA_IDCMP:
            r.idcmp = data;
            changes |= kIdcmp;
            break;
        case WA_Title:
            r.title = data;
            changes |= kTitles;
            break;
        case WA_ScreenTitle:
            r.screen_title = data;
            changes |= kTitles;
            break;
        case WA_CustomScreen:
            r.custom_screen = data;
            break;
        case WA_PubScreen:
            r.public_screen = data;
            break;
        case WA_PubScreenName:
            r.public_name = data;
            break;
        case WA_PubScreenFallBack:
            r.fall_back = on;
            break;
        case WA_SuperBitMap:
            r.super_bitmap = data;
            break;
        case WA_Zoom:
            r.zoom = data;
            break;
        case WA_HelpGroup:
            r.help_group = data;
            break;
        case WA_DetailPen:
            r.detail_pen = data;
            break;
        case WA_BlockPen:
            r.block_pen = data;
            break;
        case WA_Pointer:
            r.pointer = data;
            changes |= kBusy;
            break;
        case WA_BusyPointer:
            r.busy = on;
            changes |= kBusy;
            break;
        case WA_Left:
            r.left = length(data);
            changes |= kBox;
            break;
        case WA_Top:
            r.top = length(data);
            changes |= kBox;
            break;
        case WA_Width:
        case WA_InnerWidth:
            r.width = length(data);
            changes |= kBox;
            break;
        case WA_Height:
        case WA_InnerHeight:
            r.height = length(data);
            changes |= kBox;
            break;
        case WA_WindowBox:
            if (on) {
                r.left = word(b, data);
                r.top = word(b, data + 2);
                r.width = word(b, data + 4);
                r.height = word(b, data + 6);
                changes |= kBox;
            }
            break;
        case WINDOW_Layout:
            take_layout(ref.object, r, data, layout);
            break;
        case WINDOW_MenuStrip:
            r.menu_strip = data;
            changes |= kMenus;
            break;
        case WINDOW_NewMenu:
            r.new_menu = data;
            changes |= kMenus;
            break;
        case WINDOW_UserData:
            r.user_data = data;
            break;
        case WINDOW_SharedPort:
            r.shared_port = data;
            break;
        case WINDOW_AppPort:
            r.app_port = data;
            break;
        case WINDOW_AppWindow:
            r.app_window = on;
            break;
        case WINDOW_AppMsgHook:
            r.app_hook = data;
            break;
        case WINDOW_Zoom:
            changes |= on ? kZoom : 0u;
            break;
        case WINDOW_FrontBack:
            changes |= (data & 0xFFFF) != 0 ? kFront : kBack;
            break;
        case WINDOW_Activate:
            changes |= on ? kActivate : 0u;
            break;
        case WINDOW_LockWidth:
            r.lock_width = on;
            break;
        case WINDOW_LockHeight:
            r.lock_height = on;
            break;
        case WINDOW_Position:
            r.position = data;
            break;
        case WINDOW_RefWindow:
            r.ref_window = data;
            break;
        case WINDOW_IDCMPHook:
            r.idcmp_hook = data;
            break;
        case WINDOW_IDCMPHookBits:
            r.hook_bits = data;
            break;
        case WINDOW_PreRefreshHook:
            r.before_refresh = data;
            break;
        case WINDOW_PostRefreshHook:
            r.after_refresh = data;
            break;
        case WINDOW_GadgetUserData:
            r.gadget_data = data & 0xFFFF;
            break;
        case WINDOW_MenuUserData:
            r.menu_data = data & 0xFFFF;
            break;
        case WINDOW_Icon:
            r.icon = data;
            break;
        case WINDOW_IconTitle:
            r.icon_title = data;
            break;
        case WINDOW_IconNoDispose:
            r.keep_icon = on;
            break;
        case WINDOW_IconifyGadget:
            r.iconify = on;
            break;
        case WINDOW_GadgetHelp:
            r.help = on;
            changes |= kHelp;
            break;
        case WINDOW_HintInfo:
            r.hints = data;
            break;
        case WINDOW_VertProp:
            r.scrolls[0] = on;
            changes |= kScrollers;
            break;
        case WINDOW_HorizProp:
            r.scrolls[1] = on;
            changes |= kScrollers;
            break;
        default:
            --count;
            break;
        }
    }
    if (r.root != layout) {
        changes |= kLayout;
        leave_layout(ref, layout);
    }
    apply(ref, changes);
    return count;
}

// The layout comes from no other owner, or the object keeps the one it has.
// This runs no code of a program's: one that is in the window, as before
// was, is left to leave_layout.
void Window::take_layout(u32 object, Record& r, u32 layout, u32 before) {
    if (layout == r.root || layout_ == nullptr ||
        (layout != 0 && (!layout_->is_group(layout) || layout_->holder(layout) != 0 ||
                         !layout_->enter(layout, object, true)))) {
        return;
    }
    if (r.root != before) {
        layout_->release(r.root, object, false);
    }
    r.root = layout;
}

void Window::leave_layout(const Ref& ref, u32 layout) {
    if (layout == 0 || layout_->holder(layout) != ref.object) {
        return;
    }
    layout_->set_task(layout, 0, 0);
    layout_->release(layout, ref.object, false);
    if (const Record* r = find(ref); r != nullptr && r->shown.window != 0) {
        intuition_->remove_glist(r->shown.window, layout, 1);
    }
}

// What a change means for a window that is open.
void Window::apply(const Ref& ref, u32 changes) {
    const Record* r = find(ref);
    const u32 window = r != nullptr ? r->shown.window : 0;
    const auto still = [&](u32 change) {
        r = (changes & change) != 0 ? find(ref, window) : nullptr;
        return r != nullptr;
    };
    if (still(kTitles)) {
        intuition_->set_window_titles(window, r->title, r->screen_title, false);
    }
    if (still(kIdcmp)) {
        intuition_->modify_idcmp(window, idcmp_of(*r));
    }
    if (still(kLayout) && r->root != 0) {
        place_root(r->root, window, r->help);
        intuition_->add_glist(window, r->root, -1, 1);
        rethink(ref);
        if (r = find(ref, window); r != nullptr) {
            follow_task(*r);
        }
    }
    if (still(kBox)) {
        Bus b(*machine_);
        const Edges edges = borders_of(b, flags_of(*r), 0);
        const auto wanted = [&](i32 given, u32 field, i32 more) {
            return given != kUnset ? given + more : word(b, window + field);
        };
        const i32 left = wanted(r->left, wd_LeftEdge, 0);
        const i32 top = wanted(r->top, wd_TopEdge, 0);
        const bool bordered = (r->flags & WFLG_BORDERLESS) == 0;
        const i32 across = edges.left + edges.right;
        const i32 down =
            (bordered ? static_cast<i32>(b.r8(window + wd_BorderTop)) : 0) + edges.bottom;
        const i32 width = wanted(r->width, wd_Width, across);
        const i32 height = wanted(r->height, wd_Height, down);
        Record& now = *find(ref);
        now.left = now.top = now.width = now.height = kUnset;
        intuition_->change_window_box(window, left, top, width, height);
    }
    if (still(kMenus)) {
        show_menus(ref);
    }
    if (still(kHelp)) {
        if (r->root != 0) {
            const GuestTags tags(*machine_, *exec_, {{GA_GadgetHelp, r->help ? 1u : 0u}});
            boopsi().set_attrs(r->root, tags.list(), 0);
        }
        intuition_->help_control(window, r->help ? HC_GADGETHELP : 0);
        if (r = find(ref, window); r != nullptr) {
            intuition_->modify_idcmp(window, idcmp_of(*r));
        }
        hide_hint(ref);
    }
    if (still(kBusy)) {
        show_busy(ref);
    }
    for (u32 which = 0; which < 2; ++which) {
        if (still(kScrollers)) {
            place_scroller(ref, window, which);
        }
    }
    if (still(kZoom)) {
        intuition_->zip_window(window);
    }
    if (still(kFront)) {
        intuition_->window_to_front(window);
    }
    if (still(kBack)) {
        intuition_->window_to_back(window);
    }
    if (still(kActivate)) {
        call(intuition_lvo::ActivateWindow, {.a = {window}});
    }
}

bool Window::get(Bus& b, u32 object, u32 attr, u32& value) {
    const Record* const found = records_.find(object);
    if (found == nullptr) {
        return false;
    }
    const Record& r = *found;
    const u32 window =
        r.shown.window != 0 && intuition_->window_open(r.shown.window) ? r.shown.window : 0;
    const auto size = [&](i32 kept, u32 field, u32 before, u32 after) {
        if (window == 0) {
            return static_cast<u32>(kept != kUnset ? kept : 0);
        }
        const bool bordered = (r.flags & WFLG_BORDERLESS) == 0;
        const i32 edges = before != 0 && bordered
                              ? static_cast<i32>(b.r8(window + before) + b.r8(window + after))
                              : 0;
        return static_cast<u32>(word(b, window + field) - edges);
    };
    switch (attr) {
    case WA_Left:
        value = size(r.left, wd_LeftEdge, 0, 0);
        return true;
    case WA_Top:
        value = size(r.top, wd_TopEdge, 0, 0);
        return true;
    case WA_Width:
    case WA_InnerWidth:
        value = size(r.width, wd_Width, wd_BorderLeft, wd_BorderRight);
        return true;
    case WA_Height:
    case WA_InnerHeight:
        value = size(r.height, wd_Height, wd_BorderTop, wd_BorderBottom);
        return true;
    case WA_Title:
        value = r.title;
        return true;
    case WA_ScreenTitle:
        value = r.screen_title != 0xFFFFFFFF ? r.screen_title : 0;
        return true;
    case WA_IDCMP:
        value = r.idcmp;
        return true;
    case WA_Flags:
        value = window != 0 ? b.r32(window + wd_Flags) : r.flags;
        return true;
    case WA_Zoom:
        value = r.zoom;
        return true;
    case WA_CustomScreen:
    case WA_PubScreen:
        value = window != 0             ? b.r32(window + wd_WScreen)
                : r.custom_screen != 0 ? r.custom_screen
                                       : r.public_screen;
        return true;
    case WA_BusyPointer:
        value = r.busy ? 1 : 0;
        return true;
    case WINDOW_Window:
        value = window;
        return true;
    case WINDOW_SigMask:
        value = signal_of(b, r.shared_port != 0 ? r.shared_port
                             : window != 0      ? b.r32(window + wd_UserPort)
                                                : 0);
        return true;
    case WINDOW_Layout:
        value = r.root;
        return true;
    case WINDOW_UserData:
        value = r.user_data;
        return true;
    case WINDOW_SharedPort:
        value = r.shared_port;
        return true;
    case WINDOW_AppPort:
        value = r.app_port;
        return true;
    case WINDOW_MenuStrip:
        value = r.shown.menus != 0 ? r.shown.menus : r.menu_strip;
        return true;
    case WINDOW_Icon:
        value = r.icon;
        return true;
    case WINDOW_IconTitle:
        value = r.icon_title;
        return true;
    case WINDOW_GadgetHelp:
        value = r.help ? 1 : 0;
        return true;
    case WINDOW_HintInfo:
        value = r.hints;
        return true;
    case WINDOW_InputEvent:
        value = data_of(b, object);
        return true;
    case WINDOW_Qualifier:
        value = r.qualifier;
        return true;
    case WINDOW_AppWindowPtr:
        value = r.shown.app_window;
        return true;
    case WINDOW_VertProp:
    case WINDOW_HorizProp:
        value = r.scrolls[attr == WINDOW_VertProp ? 0 : 1] ? 1 : 0;
        return true;
    case WINDOW_VertObject:
    case WINDOW_HorizObject:
        value = scroller({object, r.serial}, attr == WINDOW_VertObject ? 0 : 1);
        return true;
    default:
        return false;
    }
}

u32 Window::signal_of(Bus& b, u32 port) const {
    return port != 0 ? 1u << (b.r8(port + mp_SigBit) & 31) : 0;
}

// --- opening and closing ------------------------------------------------------

u32 Window::flags_of(const Record& r) const {
    u32 flags = r.flags;
    if (r.root != 0) {
        flags &= ~WFLG_GIMMEZEROZERO;
    }
    if ((flags & WFLG_SIZEGADGET) != 0) {
        flags |= (r.scrolls[0] ? WFLG_SIZEBRIGHT : 0) | (r.scrolls[1] ? WFLG_SIZEBBOTTOM : 0);
    }
    return flags;
}

// The window's own events besides those the program asked for. A window that
// gets raw keys makes the characters of them itself.
u32 Window::idcmp_of(const Record& r) const {
    return (r.idcmp & ~IDCMP_VANILLAKEY) | IDCMP_NEWSIZE | IDCMP_REFRESHWINDOW | IDCMP_RAWKEY |
           IDCMP_GADGETUP | IDCMP_CLOSEWINDOW | IDCMP_MENUPICK | IDCMP_ACTIVEWINDOW |
           IDCMP_INACTIVEWINDOW | (r.help ? IDCMP_GADGETHELP : 0);
}

// The borders intuition gives a window. Without a screen the top is 0.
Edges Window::borders_of(Bus& b, u32 flags, u32 screen) const {
    if ((flags & WFLG_BORDERLESS) != 0) {
        return {};
    }
    const bool sized = (flags & WFLG_SIZEGADGET) != 0;
    const bool bottom = sized && (flags & WFLG_SIZEBBOTTOM) != 0;
    const bool right = sized && (!bottom || (flags & WFLG_SIZEBRIGHT) != 0);
    return Edges{static_cast<i32>(chrome::kBorderLeft),
                 screen != 0 ? static_cast<i32>(b.r8(screen + sc_BarHeight)) + 1 : 0,
                 static_cast<i32>(right ? chrome::kSizeBorderRight : chrome::kBorderRight),
                 static_cast<i32>(bottom ? chrome::kSizeBorderBottom : chrome::kBorderBottom)};
}

bool Window::limits_of(const Ref& ref, u32 screen, const Edges& edges, Limits& out) {
    const Record* r = find(ref);
    if (r == nullptr) {
        return false;
    }
    Bus b(*machine_);
    Extent e;
    e.width.most = e.height.most = sombrero::kNoLimit;
    if (r->root != 0) {
        const u32 draw_info = intuition_->screen_draw_info(screen);
        e = layout_->extent(r->root, 0, 0, draw_info);
        r = find(ref);
    }
    if (r == nullptr) {
        return false;
    }
    const auto axis = [](const sombrero::Span& s, i32 given, bool locked, i32 more, i32 room,
                         i32& least, i32& wanted, i32& most) {
        least = std::max(1, std::min(s.least + more, room));
        most = clamped((s.most > 0 ? s.most : sombrero::kNoLimit) + more, least, room);
        wanted = clamped((given != kUnset ? given : s.wanted) + more, least, most);
        if (locked) {
            least = most = wanted;
        }
    };
    axis(e.width, r->width, r->lock_width, edges.left + edges.right,
         word(b, screen + sc_Width), out.least_width, out.wanted_width, out.most_width);
    axis(e.height, r->height, r->lock_height, edges.top + edges.bottom,
         word(b, screen + sc_Height), out.least_height, out.wanted_height, out.most_height);
    return b.ok();
}

void Window::place(Bus& b, const Record& r, u32 screen, const Limits& limits, Rect& box) {
    const i32 screen_width = word(b, screen + sc_Width);
    const i32 screen_height = word(b, screen + sc_Height);
    i32 width = limits.wanted_width;
    i32 height = limits.wanted_height;
    const i32 below_bar = static_cast<i32>(b.r8(screen + sc_BarHeight)) + 1;
    Rect in{0, 0, screen_width - 1, screen_height - 1};
    const bool referred = r.ref_window != 0 && intuition_->window_open(r.ref_window);
    const u32 around = referred                          ? r.ref_window
                       : r.position == WPOS_CENTERWINDOW ? intuition_->active_window()
                                                         : 0;
    if (around != 0 && intuition_->window_screen(around) == screen) {
        in.x0 = word(b, around + wd_LeftEdge);
        in.y0 = word(b, around + wd_TopEdge);
        in.x1 = in.x0 + word(b, around + wd_Width) - 1;
        in.y1 = in.y0 + word(b, around + wd_Height) - 1;
    }
    i32 left = r.left != kUnset ? r.left : 0;
    i32 top = r.top != kUnset ? r.top : below_bar;
    switch (r.position) {
    case WPOS_CENTERSCREEN:
    case WPOS_CENTERWINDOW:
        left = in.x0 + (width_of(in) - width) / 2;
        top = in.y0 + (height_of(in) - height) / 2;
        break;
    case WPOS_CENTERMOUSE:
        left = word(b, screen + sc_MouseX) - width / 2;
        top = word(b, screen + sc_MouseY) - height / 2;
        break;
    case WPOS_TOPLEFT:
        left = in.x0;
        top = in.y0 == 0 ? below_bar : in.y0;
        break;
    case WPOS_FULLSCREEN:
    case WPOS_ENTIRESCREEN:
        left = 0;
        top = 0;
        width = limits.most_width;
        height = limits.most_height;
        break;
    default:
        break;
    }
    left = clamped(left, 0, screen_width - width);
    top = clamped(top, 0, screen_height - height);
    box = Rect{left, top, left + width - 1, top + height - 1};
}

u32 Window::open(const Ref& ref) {
    Record* r = find(ref);
    if (r->shown.window != 0) {
        if (intuition_->window_open(r->shown.window)) {
            return r->shown.window;
        }
        close(ref);  // the program closed the window itself
        if (r = find(ref); r == nullptr) {
            return 0;
        }
    }
    if (r->opening) {
        return 0;
    }
    r->opening = true;
    u32 screen = r->custom_screen != 0 ? r->custom_screen : r->public_screen;
    u32 locked = 0;
    if (screen == 0) {
        const u32 name = r->public_name;
        const bool fall_back = r->fall_back;
        locked = call(intuition_lvo::LockPubScreen, {.a = {name}});
        if (locked == 0 && name != 0 && fall_back) {
            locked = call(intuition_lvo::LockPubScreen, {});
        }
        screen = locked != 0 || name != 0 ? locked : intuition_->default_screen();
    }
    const u32 window = screen != 0 ? open_on(ref, screen) : 0;
    if (locked != 0) {
        call(intuition_lvo::UnlockPubScreen, {.a = {0, locked}});
    }
    if (r = find(ref); r != nullptr) {
        r->opening = false;
    }
    return find(ref, window) != nullptr ? window : 0;
}

u32 Window::open_on(const Ref& ref, u32 screen) {
    Bus b(*machine_);
    const Edges edges = borders_of(b, flags_of(*find(ref)), screen);
    Limits limits{};
    if (!limits_of(ref, screen, edges, limits)) {
        return 0;
    }
    Rect box{};
    const Record* r = find(ref);
    place(b, *r, screen, limits, box);
    if (!b.ok()) {
        return 0;
    }
    const auto length = [](i32 value) { return static_cast<u32>(value); };
    u32 window = 0;
    {
        const GuestTags tags(*machine_, *exec_,
                             {{WA_Left, length(box.x0)},
                              {WA_Top, length(box.y0)},
                              {WA_Width, length(width_of(box))},
                              {WA_Height, length(height_of(box))},
                              {WA_MinWidth, length(limits.least_width)},
                              {WA_MinHeight, length(limits.least_height)},
                              {WA_MaxWidth, length(limits.most_width)},
                              {WA_MaxHeight, length(limits.most_height)},
                              {WA_Flags, flags_of(*r)},
                              {WA_IDCMP, 0},
                              {WA_CustomScreen, screen},
                              {WA_Title, r->title},
                              {WA_DetailPen, r->detail_pen},
                              {WA_BlockPen, r->block_pen},
                              {WA_Zoom, r->zoom},
                              {WA_SuperBitMap, r->super_bitmap},
                              {WA_HelpGroup, r->help_group}});
        window = tags.list() != 0 ? intuition_->open_window(0, tags.list(), false) : 0;
    }
    Record* now = find(ref);
    if (window == 0 || now == nullptr) {
        if (window != 0) {
            intuition_->close_window(window);
        }
        return 0;
    }
    now->shown = Shown{};
    now->shown.window = window;
    now->left = now->top = now->width = now->height = kUnset;
    now->ref_window = 0;
    if (now->screen_title != 0xFFFFFFFF) {
        intuition_->set_window_titles(window, 0xFFFFFFFF, now->screen_title, false);
        now = find(ref, window);
    }
    if (now != nullptr) {
        b.w32(window + wd_UserPort, now->shared_port);
        if (!intuition_->modify_idcmp(window, idcmp_of(*now))) {
            close(ref);
            return 0;
        }
    }
    attach(ref, window);
    show_menus(ref);
    if (r = find(ref, window); r != nullptr && r->help) {
        intuition_->help_control(window, HC_GADGETHELP);
    }
    if (r = find(ref, window); r != nullptr && r->busy) {
        show_busy(ref);
    } else if (r != nullptr && r->pointer != 0) {
        set_pointer(*r, window, false);
    }
    if (r = find(ref, window); r != nullptr && r->app_window && r->app_port != 0) {
        const u32 app = call(kWorkbench, workbench_lvo::AddAppWindowA,
                             {.d = {ref.object, r->user_data}, .a = {window, r->app_port, 0}});
        if (now = find(ref, window); now != nullptr) {
            now->shown.app_window = app;
        } else if (app != 0) {
            call(kWorkbench, workbench_lvo::RemoveAppWindow, {.a = {app}});
        }
    }
    remove_icon(ref);
    return window;
}

void Window::place_root(u32 root, u32 window, bool help) {
    Bus b(*machine_);
    const bool bordered = (b.r32(window + wd_Flags) & WFLG_BORDERLESS) == 0;
    const auto edge = [&](u32 field) { return bordered ? u32{b.r8(window + field)} : 0u; };
    const u32 left = edge(wd_BorderLeft);
    const u32 top = edge(wd_BorderTop);
    const GuestTags tags(*machine_, *exec_,
                         {{GA_Left, left},
                          {GA_Top, top},
                          {GA_RelWidth, 0u - left - edge(wd_BorderRight)},
                          {GA_RelHeight, 0u - top - edge(wd_BorderBottom)},
                          {GA_RelVerify, 1},
                          {GA_GadgetHelp, help ? 1u : 0u}});
    if (tags.list() != 0 && b.ok()) {
        boopsi().set_attrs(root, tags.list(), 0);
    }
}

// The gadgets of the borders and the layout.
void Window::attach(const Ref& ref, u32 window) {
    const Record* r = find(ref, window);
    if (r == nullptr) {
        return;
    }
    Bus b(*machine_);
    const u32 flags = b.r32(window + wd_Flags);
    if (r->iconify && (flags & WFLG_BORDERLESS) == 0) {
        const i32 width = word(b, window + wd_Width);
        const chrome::Metrics m = metrics_of(b, b.r32(window + wd_WScreen));
        const bool zooms = (flags & WFLG_HASZOOM) != 0;
        const bool depth = (flags & WFLG_DEPTHGADGET) != 0;
        const Rect box = chrome::depth_button_box(width, m);
        // Left of the buttons the bar has, a column of which both share.
        const i32 right = box.x1 - (box.x1 - box.x0) * ((zooms ? 1 : 0) + (depth ? 1 : 0));
        const i32 left = right - (box.x1 - box.x0);
        const GuestTags tags(*machine_, *exec_,
                             {{GA_RelRight, static_cast<u32>(left - (width - 1))},
                              {GA_Top, 0},
                              {GA_Width, static_cast<u32>(right - left + 1)},
                              {GA_Height, static_cast<u32>(m.bar_height() + 1)},
                              {GA_TopBorder, 1},
                              {GA_RelVerify, 1}});
        u32 gadget = r->iconify_gadget;
        if (gadget != 0) {
            boopsi().set_attrs(gadget, tags.list(), 0);
        } else if (tags.list() != 0) {
            gadget = boopsi().new_object(class_ptr(1), 0, tags.list());
        }
        if (Record* now = find(ref, window); now == nullptr || gadget == 0) {
            if (now == nullptr && gadget != 0 && layout_->holder(gadget) == 0) {
                boopsi().dispose_object(gadget);
            }
        } else if (now->iconify_gadget == gadget || layout_->enter(gadget, ref.object, true)) {
            now->iconify_gadget = gadget;
            intuition_->add_glist(window, gadget, -1, 1);
            // The title was drawn as far as the gadget now is.
            intuition_->refresh_window_frame(window);
        }
    }
    for (u32 which = 0; which < 2; ++which) {
        place_scroller(ref, window, which);
    }
    if (r = find(ref, window); r != nullptr && r->root != 0) {
        place_root(r->root, window, r->help);
        if (r = find(ref, window); r != nullptr) {
            const u32 root = r->root;
            intuition_->add_glist(window, root, -1, 1);
            layout_->lay_out(root, window, true, false);
        }
        if (r = find(ref, window); r != nullptr) {
            follow_task(*r);
        }
    }
    if (find(ref, window) != nullptr) {
        intuition_->refresh_glist(b.r32(window + wd_FirstGadget), window, -1);
    }
}

// The scroller of one border, made at the first need for it.
u32 Window::scroller(const Ref& ref, u32 which) {
    Record* r = find(ref);
    if (r == nullptr) {
        return 0;
    }
    if (const u32 made = r->scroller[which];
        made != 0 && layout_->holder(made) == ref.object) {
        return made;
    }
    const u32 cl = boopsi().find_class_named("propgclass");
    const GuestTags tags(*machine_, *exec_,
                         {{PGA_Freedom, which == 0 ? FREEVERT : FREEHORIZ},
                          {PGA_NewLook, 1},
                          {PGA_Borderless, 1},
                          {GA_Immediate, 1},
                          {GA_RelVerify, 1},
                          {GA_FollowMouse, 1}});
    const u32 gadget =
        cl != 0 && tags.list() != 0 ? boopsi().new_object(cl, 0, tags.list()) : 0;
    r = find(ref);
    if (gadget == 0 || r == nullptr || !layout_->enter(gadget, ref.object, true)) {
        if (gadget != 0) {
            boopsi().dispose_object(gadget);
        }
        return 0;
    }
    r->scroller[which] = gadget;
    return gadget;
}

// Puts the scroller into its border or takes it out.
void Window::place_scroller(const Ref& ref, u32 window, u32 which) {
    Record* r = find(ref, window);
    if (r == nullptr) {
        return;
    }
    if (!r->scrolls[which]) {
        const u32 there = r->scroller[which];
        if (there != 0 && intuition_->remove_glist(window, there, 1) != 0xFFFFFFFF) {
            intuition_->refresh_window_frame(window);
        }
        return;
    }
    const u32 gadget = scroller(ref, which);
    if (gadget == 0 || find(ref, window) == nullptr) {
        return;
    }
    Bus b(*machine_);
    const i32 right = b.r8(window + wd_BorderRight);
    const i32 bottom = b.r8(window + wd_BorderBottom);
    const i32 top = b.r8(window + wd_BorderTop);
    if ((which == 0 ? right : bottom) <= kScrollerThick || !b.ok()) {
        return;
    }
    const u32 far = static_cast<u32>(-kScrollerThick);
    const u32 thick = static_cast<u32>(kScrollerThick);
    const auto less = [](i32 by) { return static_cast<u32>(-by); };
    const i32 from = which == 0 ? top + 1 : kScrollerGap;
    const i32 corner = which == 0 ? std::max(bottom, static_cast<i32>(chrome::kSizeBorderBottom))
                                  : std::max(right, static_cast<i32>(chrome::kSizeBorderRight));
    const u32 along = less(from + corner + 1);
    const GuestTags upright(*machine_, *exec_,
                            {{GA_RelRight, far},
                             {GA_Top, static_cast<u32>(from)},
                             {GA_Width, thick},
                             {GA_RelHeight, along},
                             {GA_RightBorder, 1}});
    const GuestTags level(*machine_, *exec_,
                          {{GA_Left, static_cast<u32>(from)},
                           {GA_RelBottom, far},
                           {GA_RelWidth, along},
                           {GA_Height, thick},
                           {GA_BottomBorder, 1}});
    boopsi().set_attrs(gadget, which == 0 ? upright.list() : level.list(), 0);
    // One that is in the list already stays in it once.
    if (find(ref, window) != nullptr) {
        intuition_->remove_glist(window, gadget, 1);
        intuition_->add_glist(window, gadget, -1, 1);
        intuition_->refresh_glist(gadget, window, 1);
    }
}

// The group lays itself out in the program's own task where it asks for it,
// but not while the window is busy: the program may be too.
void Window::follow_task(const Record& r) {
    if (r.root == 0) {
        return;
    }
    Bus b(*machine_);
    const u32 port = b.r32(r.shown.window + wd_UserPort);
    const bool heard = port != 0 && r.shown.requester == 0;
    layout_->set_task(r.root, heard ? b.r32(port + mp_SigTask) : 0,
                      heard ? signal_of(b, port) : 0);
}

void Window::close(const Ref& ref) {
    Record* r = find(ref);
    if (r == nullptr || r->shown.window == 0) {
        return;
    }
    Shown was = r->shown;
    r->shown = Shown{};
    const u32 window = was.window;
    const u32 gadgets[] = {r->root, r->scroller[0], r->scroller[1], r->iconify_gadget};
    Bus b(*machine_);
    if (intuition_->window_open(window)) {
        const bool bordered = (b.r32(window + wd_Flags) & WFLG_BORDERLESS) == 0;
        const auto inside = [&](u32 size, u32 before, u32 after) {
            return word(b, window + size) -
                   (bordered ? static_cast<i32>(b.r8(window + before) + b.r8(window + after)) : 0);
        };
        r->left = word(b, window + wd_LeftEdge);
        r->top = word(b, window + wd_TopEdge);
        r->width = inside(wd_Width, wd_BorderLeft, wd_BorderRight);
        r->height = inside(wd_Height, wd_BorderTop, wd_BorderBottom);
        r->position = 0;
    }
    if (gadgets[0] != 0) {
        layout_->set_task(gadgets[0], 0, 0);
    }
    if (was.hint != 0) {
        intuition_->close_window(was.hint);
    }
    if (was.requester != 0) {
        call(intuition_lvo::EndRequest, {.a = {was.requester, window}});
        exec_->free_mem(was.requester, kRequesterBytes);
    }
    if (was.app_window != 0) {
        call(kWorkbench, workbench_lvo::RemoveAppWindow, {.a = {was.app_window}});
    }
    if (intuition_->window_open(window)) {
        intuition_->clear_menu_strip(window);
    }
    drop_menus(was);
    for (const u32 gadget : gadgets) {
        if (gadget != 0 && layout_->holder(gadget) == ref.object &&
            intuition_->window_open(window)) {
            intuition_->remove_glist(window, gadget, 1);
        }
    }
    if (intuition_->window_open(window)) {
        intuition_->close_window(window);
    }
}

bool Window::rethink(const Ref& ref) {
    const Record* r = find(ref);
    const u32 window = r != nullptr ? r->shown.window : 0;
    if (find(ref, window) == nullptr) {
        return false;
    }
    Bus b(*machine_);
    const u32 screen = b.r32(window + wd_WScreen);
    const u32 flags = b.r32(window + wd_Flags);
    const Edges edges = borders_of(b, flags, screen);
    Limits limits{};
    if (!limits_of(ref, screen, edges, limits) || find(ref, window) == nullptr) {
        return false;
    }
    r = find(ref);
    const i32 left = word(b, window + wd_LeftEdge);
    const i32 top = word(b, window + wd_TopEdge);
    const i32 width = word(b, window + wd_Width);
    const i32 height = word(b, window + wd_Height);
    // A locked side stays as it is, unless the layout needs more.
    if (r->lock_width) {
        limits.least_width = limits.most_width = std::max(width, limits.least_width);
    }
    if (r->lock_height) {
        limits.least_height = limits.most_height = std::max(height, limits.least_height);
    }
    intuition_->window_limits(window, limits.least_width, limits.least_height,
                              static_cast<u32>(limits.most_width),
                              static_cast<u32>(limits.most_height));
    const i32 new_width = clamped(width, limits.least_width, limits.most_width);
    const i32 new_height = clamped(height, limits.least_height, limits.most_height);
    if ((new_width != width || new_height != height) && find(ref, window) != nullptr) {
        intuition_->change_window_box(window, left, top, new_width, new_height);
    }
    if (r = find(ref, window); r != nullptr && r->root != 0) {
        layout_->lay_out(r->root, window, false, true);
    }
    return find(ref, window) != nullptr;
}

// --- menus, the busy state, the icon -------------------------------------------

void Window::show_menus(const Ref& ref) {
    Record* r = find(ref);
    const u32 window = r != nullptr ? r->shown.window : 0;
    if (find(ref, window) == nullptr) {
        return;
    }
    Shown old;
    std::swap(old.menus, r->shown.menus);
    std::swap(old.visual, r->shown.visual);
    if (old.menus != 0 || r->menu_strip == 0) {
        intuition_->clear_menu_strip(window);
    }
    drop_menus(old);
    if (r = find(ref, window); r == nullptr) {
        return;
    }
    if (r->new_menu == 0) {
        if (r->menu_strip != 0) {
            intuition_->clear_menu_strip(window);
            if (r = find(ref, window); r != nullptr) {
                intuition_->set_menu_strip(window, r->menu_strip);
            }
        }
        return;
    }
    Bus b(*machine_);
    Shown made;
    made.menus = call(kGadTools, gadtools_lvo::CreateMenusA, {.a = {r->new_menu, 0}});
    made.visual = made.menus != 0 ? call(kGadTools, gadtools_lvo::GetVisualInfoA,
                                         {.a = {b.r32(window + wd_WScreen), 0}})
                                  : 0;
    const bool laid = made.visual != 0 && call(kGadTools, gadtools_lvo::LayoutMenusA,
                                               {.a = {made.menus, made.visual, 0}}) != 0;
    if (r = find(ref, window); r == nullptr || !laid || r->shown.menus != 0) {
        drop_menus(made);
        return;
    }
    r->shown.menus = made.menus;
    r->shown.visual = made.visual;
    intuition_->set_menu_strip(window, made.menus);
}

void Window::drop_menus(Shown& shown) {
    if (shown.menus != 0) {
        call(kGadTools, gadtools_lvo::FreeMenus, {.a = {shown.menus}});
    }
    if (shown.visual != 0) {
        call(kGadTools, gadtools_lvo::FreeVisualInfo, {.a = {shown.visual}});
    }
    shown.menus = shown.visual = 0;
}

void Window::set_pointer(const Record& r, u32 window, bool busy) {
    const GuestTags tags(*machine_, *exec_,
                         {{busy ? WA_BusyPointer : WA_Pointer, busy ? 1 : r.pointer}});
    call(intuition_lvo::SetWindowPointerA, {.a = {window, tags.list()}});
}

void Window::show_busy(const Ref& ref) {
    Record* r = find(ref);
    const u32 window = r->shown.window;
    const bool busy = r->busy;
    if (busy && r->shown.requester == 0) {
        const u32 requester = exec_->alloc_mem(kRequesterBytes, MEMF_PUBLIC | MEMF_CLEAR);
        if (requester == 0) {
            return;
        }
        r->shown.requester = requester;
        call(intuition_lvo::InitRequester, {.a = {requester}});
        const bool up = call(intuition_lvo::Request, {.a = {requester, window}}) != 0;
        if (r = find(ref, window); r == nullptr) {
            return;  // whoever closed the window took the requester down
        }
        if (!up && r->shown.requester == requester) {
            r->shown.requester = 0;
            exec_->free_mem(requester, kRequesterBytes);
        }
    } else if (!busy && r->shown.requester != 0) {
        const u32 requester = r->shown.requester;
        r->shown.requester = 0;
        call(intuition_lvo::EndRequest, {.a = {requester, window}});
        exec_->free_mem(requester, kRequesterBytes);
    }
    if (r = find(ref, window); r != nullptr) {
        follow_task(*r);
        set_pointer(*r, window, busy);
    }
}

bool Window::iconify(const Ref& ref) {
    Record* r = find(ref);
    if (r->app_icon != 0) {
        return true;
    }
    if (r->app_port == 0) {
        return false;
    }
    const u32 made = r->icon == 0 ? call(kIcons, icon_lvo::GetDefDiskObject,
                                         {.d = {kProjectIcon}})
                                  : 0;
    r = find(ref);
    Bus b(*machine_);
    const u32 image = r == nullptr ? 0 : r->icon != 0 ? r->icon : made;
    u32 icon = 0;
    if (image != 0) {
        const u32 text = r->icon_title != 0 ? r->icon_title
                         : r->title != 0    ? r->title
                                            : data_of(b, ref.object) + kEmptyString;
        icon = call(kWorkbench, workbench_lvo::AddAppIconA,
                    {.d = {ref.object, r->user_data}, .a = {text, r->app_port, 0, image, 0}});
        r = find(ref);
    }
    if (icon == 0 || r == nullptr || r->app_icon != 0) {
        if (icon != 0) {
            call(kWorkbench, workbench_lvo::RemoveAppIcon, {.a = {icon}});
        }
        if (made != 0) {
            call(kIcons, icon_lvo::FreeDiskObject, {.a = {made}});
        }
        return false;
    }
    r->app_icon = icon;
    r->made_icon = made;
    close(ref);
    return true;
}

void Window::remove_icon(const Ref& ref) {
    Record* r = find(ref);
    if (r == nullptr || r->app_icon == 0) {
        return;
    }
    const u32 icon = r->app_icon;
    const u32 made = r->made_icon;
    r->app_icon = r->made_icon = 0;
    call(kWorkbench, workbench_lvo::RemoveAppIcon, {.a = {icon}});
    if (made != 0) {
        call(kIcons, icon_lvo::FreeDiskObject, {.a = {made}});
    }
}

// --- input ---------------------------------------------------------------------

u32 Window::take_message(Bus& b, u32 port, u32 of, bool app) {
    if (port == 0) {
        return 0;
    }
    u32 node = b.r32(port + mp_MsgList + LH_HEAD);
    for (ListLoop loop; node != 0 && !loop.met(node);) {
        const u32 next = b.r32(node + LN_SUCC);
        if (!b.ok() || next == 0) {
            break;
        }
        const u32 length = b.r16(node + mn_Length);
        // The Workbench leaves the length of an AppMessage 0, as on 3.1.
        const bool whole = length == 0 || length >= kAppMessageBytes;
        const bool ours = app ? whole && b.r32(node + am_ID) == of
                              : length >= IntuiMessage_SIZEOF &&
                                    b.r32(node + im_IDCMPWindow) == of;
        if (ours) {
            const u32 before = b.r32(node + LN_PRED);
            b.w32(before + LN_SUCC, next);
            b.w32(next + LN_PRED, before);
            return b.ok() ? node : 0;
        }
        node = next;
    }
    return 0;
}

void Window::answer(u32 out, u32 code) {
    if (out != 0) {
        Bus b(*machine_);
        b.w16(out, static_cast<u16>(code));
    }
}

u32 Window::handle_input(const Ref& ref, u32 out) {
    for (;;) {
        Bus b(*machine_);
        const Record* r = find(ref);
        if (r == nullptr) {
            return WMHI_LASTMSG;
        }
        const u32 window = r->shown.window;
        if (r = find(ref, window); r != nullptr && r->root != 0) {
            layout_->do_deferred(r->root, window);
        }
        if (find(ref, window) != nullptr) {
            if (const u32 message = take_message(b, b.r32(window + wd_UserPort), window, false);
                message != 0) {
                Event event;
                event.message = message;
                event.out = out;
                const u32 result = on_message(b, ref, window, event);
                exec_->reply_message(message);
                if (result != kNoEvent) {
                    return result;
                }
                continue;
            }
        }
        r = find(ref);
        const u32 message =
            r != nullptr ? take_message(b, r->app_port, ref.object, true) : 0;
        if (message == 0) {
            return WMHI_LASTMSG;
        }
        const u32 result = on_app_message(b, ref, message);
        exec_->reply_message(message);
        if (result != kNoEvent) {
            return result;
        }
    }
}

u32 Window::on_app_message(Bus& b, const Ref& ref, u32 message) {
    const u32 type = b.r16(message + am_Type);
    if (type == kAppIcon) {
        return find(ref)->app_icon != 0 ? WMHI_UNICONIFY : kNoEvent;
    }
    if (type == kAppWindow) {
        call_hook(boopsi(), find(ref)->app_hook, ref.object, message);
    }
    return kNoEvent;
}

u32 Window::on_message(Bus& b, const Ref& ref, u32 window, Event& e) {
    Record* r = find(ref);
    e.cls = b.r32(e.message + im_Class);
    e.code = b.r16(e.message + im_Code);
    e.qualifier = b.r16(e.message + im_Qualifier);
    e.address = b.r32(e.message + im_IAddress);
    if (!b.ok()) {
        return kNoEvent;
    }
    r->qualifier = e.qualifier;
    if (e.cls == IDCMP_RAWKEY) {
        e.raw = e.code;
        e.types = intuition_->typed_character(static_cast<u16>(e.code),
                                              static_cast<u16>(e.qualifier), e.typed);
        const u32 event = data_of(b, ref.object);
        b.w8(event + ie_Class, kKeyClass);
        b.w16(event + ie_Code, static_cast<u16>(e.code));
        b.w16(event + ie_Qualifier, static_cast<u16>(e.qualifier));
        b.w32(event + ie_EventAddress, e.address != 0 ? b.r32(e.address) : 0);
        b.w32(event + ie_TimeStamp, b.r32(e.message + im_Seconds));
        b.w32(event + ie_TimeStamp + 4, b.r32(e.message + im_Micros));
        if (e.types && (r->idcmp & IDCMP_VANILLAKEY) != 0) {
            // As intuition sends it to a window that asks for characters.
            e.cls = IDCMP_VANILLAKEY;
            e.code = e.typed;
            b.w32(e.message + im_Class, e.cls);
            b.w16(e.message + im_Code, static_cast<u16>(e.code));
        }
    }
    if (r->idcmp_hook != 0 && (r->hook_bits & e.cls) != 0) {
        call_hook(boopsi(), r->idcmp_hook, ref.object, e.message);
        if (r = find(ref, window); r == nullptr) {
            return kNoEvent;
        }
    }
    const bool asked = (r->idcmp & e.cls) != 0;
    const auto told = [&](u32 event) {
        if (!asked) {
            return kNoEvent;
        }
        answer(e.out, e.code);
        return event;
    };
    switch (e.cls) {
    case IDCMP_CLOSEWINDOW:
        answer(e.out, e.code);
        return WMHI_CLOSEWINDOW;
    case IDCMP_GADGETUP: {
        if (e.address == r->iconify_gadget && e.address != 0) {
            answer(e.out, e.code);
            return WMHI_ICONIFY;
        }
        const u32 child = e.address == r->root ? layout_->verified(e.address) : 0;
        return on_gadget(b, ref, window, e, child != 0 ? child : e.address,
                         b.r16(e.address + gg_GadgetID), e.code);
    }
    case IDCMP_GADGETDOWN:
        return told(WMHI_GADGETDOWN | b.r16(e.address + gg_GadgetID));
    case IDCMP_MENUPICK:
        return on_menu(b, ref, window, e);
    case IDCMP_MENUHELP:
        return told(WMHI_MENUHELP | e.code);
    case IDCMP_GADGETHELP:
        return on_help(b, ref, window, e);
    case IDCMP_VANILLAKEY:
    case IDCMP_RAWKEY:
        return on_key(b, ref, window, e);
    case IDCMP_REFRESHWINDOW:
        on_refresh(ref, window, e.message);
        return kNoEvent;
    case IDCMP_NEWSIZE: {
        const bool zoomed = (b.r32(window + wd_Flags) & WFLG_ZOOMED) != 0;
        const bool zipped = zoomed != r->shown.zoomed;
        r->shown.zoomed = zoomed;
        return told(WMHI_NEWSIZE | (zoomed ? WMF_ZOOMED : 0) | (zipped ? WMF_ZIPWINDOW : 0));
    }
    case IDCMP_ACTIVEWINDOW:
        return told(WMHI_ACTIVE);
    case IDCMP_INACTIVEWINDOW:
        end_key(ref, window, nullptr, true);
        hide_hint(ref);
        return told(WMHI_INACTIVE);
    case IDCMP_CHANGEWINDOW:
        return told(WMHI_CHANGEWINDOW | e.code);
    case IDCMP_INTUITICKS:
        return told(WMHI_INTUITICK);
    case IDCMP_MOUSEMOVE:
        return told(WMHI_MOUSEMOVE);
    case IDCMP_MOUSEBUTTONS:
        return told(WMHI_MOUSEBUTTONS | e.code);
    default:
        return kNoEvent;
    }
}

void Window::call_user(u32 how, u32 user, u32 object, u32 message) {
    if (user == 0) {
        return;
    }
    if (how == WGUD_HOOK) {
        call_hook(boopsi(), user, object, message);
    } else if (how == WGUD_FUNC) {
        // The function runs as a library's would, from a base that puts its
        // vector where the function is.
        u32 unused = 0;
        exec_->call_library(user + LIB_VECTSIZE, LIB_VECTSIZE, {.a = {object, message}}, unused);
    }
}

u32 Window::on_gadget(Bus& b, const Ref& ref, u32 window, const Event& e, u32 gadget, u32 id,
                      u32 code) {
    const Record* r = find(ref, window);
    if (r == nullptr) {
        return kNoEvent;
    }
    if (r->gadget_data != WGUD_IGNORE && boopsi().is_object(gadget)) {
        call_user(r->gadget_data, b.r32(gadget + gg_UserData), ref.object, e.message);
        if (find(ref) == nullptr) {
            return kNoEvent;
        }
    }
    answer(e.out, code);
    return WMHI_GADGETUP | id;
}

u32 Window::on_menu(Bus& b, const Ref& ref, u32 window, const Event& e) {
    const Record* r = find(ref);
    const u32 how = r->menu_data;
    const u32 strip = r->shown.menus != 0 ? r->shown.menus : r->menu_strip;
    u32 code = e.code;
    for (ListLoop loop; how != WGUD_IGNORE && strip != 0 && code != kMenuNull;) {
        const u32 item = call(intuition_lvo::ItemAddress, {.d = {code}, .a = {strip}});
        if (item == 0 || loop.met(item)) {
            break;
        }
        const u32 next = b.r16(item + mi_NextSelect);
        const u32 user = b.r32(item + kItemUserData);
        b.w16(e.message + im_Code, static_cast<u16>(code));
        if (!b.ok()) {
            break;
        }
        call_user(how, user, ref.object, e.message);
        if (r = find(ref, window);
            r == nullptr || strip != (r->shown.menus != 0 ? r->shown.menus : r->menu_strip)) {
            break;
        }
        code = next;
    }
    if (find(ref) == nullptr) {
        return kNoEvent;
    }
    answer(e.out, e.code);
    return WMHI_MENUPICK | e.code;
}

void Window::on_refresh(const Ref& ref, u32 window, u32 message) {
    const Record* r = find(ref);
    const u32 before = r->before_refresh;
    const u32 after = r->after_refresh;
    call(intuition_lvo::BeginRefresh, {.a = {window}});
    if (find(ref, window) != nullptr) {
        call_hook(boopsi(), before, ref.object, message);
    }
    if (r = find(ref, window); r != nullptr && r->root != 0) {
        intuition_->refresh_glist(r->root, window, 1);
    }
    if (find(ref, window) != nullptr) {
        call_hook(boopsi(), after, ref.object, message);
    }
    if (intuition_->window_open(window)) {
        call(intuition_lvo::EndRefresh, {.d = {1}, .a = {window}});
    }
}

// A key first goes to the gadget whose letter it is. The gadget is pressed
// for as long as the key is held and let go with it.
u32 Window::on_key(Bus& b, const Ref& ref, u32 window, Event& e) {
    const Record* r = find(ref);
    hide_hint(ref);
    const bool up = (e.raw & kKeyUp) != 0;
    if (r = find(ref, window); r == nullptr) {
        return kNoEvent;
    }
    if (r->shown.key != kNoKey) {
        const bool same = (e.raw & ~kKeyUp) == r->shown.key;
        if (same && !up) {
            return kNoEvent;  // the key repeats
        }
        const u32 result = end_key(ref, window, &e, !same);
        if (same) {
            return result;
        }
        if (r = find(ref, window); r == nullptr) {
            return kNoEvent;
        }
    }
    const u32 root = r->root;
    if (!up && e.types && e.typed != 0 && root != 0 && (e.qualifier & kCommandKeys) == 0) {
        const u32 cl = boopsi().class_of(root);
        const u32 info = intuition_->make_gadget_info(window);
        const u32 test[] = {GM_KEYTEST, info, e.message, e.typed};
        const bool hit = info != 0 && boopsi().send(cl, root, test, 4) == GMR_GADGETHIT;
        const u32 target = hit ? layout_->key_target(root) : 0;
        const u32 termination =
            target != 0 ? exec_->alloc_mem(4, MEMF_PUBLIC | MEMF_CLEAR) : 0;
        u32 result = 0;
        u32 code = 0;
        if (termination != 0 && find(ref, window) != nullptr) {
            const u32 go[] = {GM_KEYGOACTIVE, info, data_of(b, ref.object), termination};
            result = boopsi().send(cl, root, go, 4);
            code = b.r32(termination) & 0xFFFF;
        }
        if (termination != 0) {
            exec_->free_mem(termination, 4);
        }
        if (info != 0) {
            intuition_->free_gadget_info(info);
        }
        Record* now = find(ref, window);
        if (now == nullptr || now->root != root) {
            return kNoEvent;
        }
        if (target != 0) {
            const u32 id = b.r16(root + gg_GadgetID);
            const bool tells = (result & GMR_KEYVERIFY) != 0;
            if ((result & GMR_KEYACTIVE) != 0) {
                now->shown.key = e.raw & ~kKeyUp;
                now->shown.key_gadget = target;
                now->shown.key_id = id;
                now->shown.key_code = code;
                now->shown.key_tells = tells;
                return kNoEvent;
            }
            if (tells) {
                return on_gadget(b, ref, window, e, target, id, code);
            }
            layout_->ActivateLayoutGadget(root, window, 0, target);
            return kNoEvent;
        }
        r = now;
    }
    const u32 keys = r->idcmp & (IDCMP_VANILLAKEY | IDCMP_RAWKEY);
    if (keys == 0 && !up && e.raw == kTabKey && root != 0) {
        // The group as a whole: its first gadget that takes the keyboard.
        intuition_->activate_string(root, window);
        return kNoEvent;
    }
    if (e.cls == IDCMP_VANILLAKEY) {
        answer(e.out, e.code);
        return WMHI_VANILLAKEY | e.code;
    }
    if ((keys & IDCMP_RAWKEY) != 0) {
        answer(e.out, e.code);
        return WMHI_RAWKEY | (e.code & 0xFF);
    }
    return kNoEvent;
}

// Lets go of the gadget a key holds down, or takes the press back.
u32 Window::end_key(const Ref& ref, u32 window, Event* e, bool abort) {
    Record* r = find(ref, window);
    if (r == nullptr || r->shown.key == kNoKey) {
        return kNoEvent;
    }
    const Shown was = r->shown;
    const u32 root = r->root;
    r->shown.key = kNoKey;
    if (root == 0 || layout_->key_target(root) != was.key_gadget) {
        return kNoEvent;  // the gadget has gone
    }
    if (const u32 info = intuition_->make_gadget_info(window); info != 0) {
        const u32 end[] = {GM_KEYGOINACTIVE, info, abort ? 1u : 0u};
        boopsi().send(boopsi().class_of(root), root, end, 3);
        intuition_->free_gadget_info(info);
    }
    if (abort || !was.key_tells || e == nullptr) {
        return kNoEvent;
    }
    Bus b(*machine_);
    return on_gadget(b, ref, window, *e, was.key_gadget, was.key_id, was.key_code);
}

// --- help ------------------------------------------------------------------------

u32 Window::on_help(Bus& b, const Ref& ref, u32 window, const Event& e) {
    hide_hint(ref);
    const Record* r = find(ref, window);
    if (r == nullptr || !r->help) {
        return kNoEvent;
    }
    answer(e.out, e.code);
    if (e.address == 0) {
        return WMHI_GADGETHELP;
    }
    if (e.address == window) {
        return WMHI_GADGETHELP | WMHI_GADGETMASK;
    }
    const u32 id = e.code != 0xFFFF ? e.code : b.r16(e.address + gg_GadgetID);
    show_hint(ref, window, static_cast<__INT16_TYPE__>(id), static_cast<__INT16_TYPE__>(e.code));
    return WMHI_GADGETHELP | id;
}

void Window::hide_hint(const Ref& ref) {
    Record* r = find(ref);
    if (r == nullptr || r->shown.hint == 0) {
        return;
    }
    const u32 hint = r->shown.hint;
    r->shown.hint = 0;
    if (intuition_->window_open(hint)) {
        intuition_->close_window(hint);
    }
}

// The text of the gadget's hint in a small window below the pointer.
void Window::show_hint(const Ref& ref, u32 window, i32 id, i32 code) {
    Bus b(*machine_);
    u32 text = 0;
    u32 at = find(ref)->hints;
    for (u32 i = 0; at != 0 && text == 0 && i < kMostHints; ++i, at += HintInfo_SIZEOF) {
        const i32 of = word(b, at + hi_GadgetID);
        const i32 wants = word(b, at + hi_Code);
        if (!b.ok() || of == -1) {
            break;
        }
        text = of == id && (wants == -1 || wants == code) ? b.r32(at + hi_Text) : 0;
    }
    if (text == 0) {
        text = attr_of(find(ref)->root, GA_GadgetHelpText);
    }
    Chars chars;
    if (text == 0 || !read_text(b, text, chars) || chars.empty()) {
        return;
    }
    const u32 screen = b.r32(window + wd_WScreen);
    const u32 draw_info = intuition_->screen_draw_info(screen);
    const sombrero::Font font = font_of(b, *graphics_, 0, draw_info);
    // The lines of the text, from one newline to the next.
    const auto lines = [&](auto&& with) {
        u32 start = 0;
        for (u32 i = 0; i <= chars.size(); ++i) {
            if (i == chars.size() || chars[i] == '\n') {
                with(chars.data() + start, i - start);
                start = i + 1;
            }
        }
    };
    const i32 screen_width = word(b, screen + sc_Width);
    const i32 screen_height = word(b, screen + sc_Height);
    const i32 mouse_x = word(b, screen + sc_MouseX);
    const i32 mouse_y = word(b, screen + sc_MouseY);
    i32 width = 0;
    i32 height = 2 * kHintPadY + 2;
    lines([&](const u8* line, u32 length) {
        width = std::max(width, static_cast<i32>(graphics_->text_width(font.id, line, length)));
        height = std::min(height + font.height, screen_height);
    });
    width = std::min(width + 2 * kHintPadX + 2, screen_width);
    const bool below = mouse_y + kBelowPointer + height <= screen_height;
    const i32 top = below ? mouse_y + kBelowPointer : std::max(0, mouse_y - height - 4);
    const GuestTags tags(*machine_, *exec_,
                         {{WA_Left, static_cast<u32>(clamped(mouse_x, 0, screen_width - width))},
                          {WA_Top, static_cast<u32>(top)},
                          {WA_Width, static_cast<u32>(width)},
                          {WA_Height, static_cast<u32>(height)},
                          {WA_Flags, WFLG_BORDERLESS | WFLG_NOCAREREFRESH},
                          {WA_IDCMP, 0},
                          {WA_CustomScreen, screen}});
    const u32 hint = b.ok() && tags.list() != 0 ? intuition_->open_window(0, tags.list(), false) : 0;
    if (hint == 0) {
        return;
    }
    Record* r = find(ref, window);
    if (r == nullptr || r->shown.hint != 0) {
        intuition_->close_window(hint);
        return;
    }
    r->shown.hint = hint;
    Painter painter(b, *intuition_, *graphics_, b.r32(hint + wd_RPort), draw_info);
    if (!painter.ok()) {
        return;
    }
    const Canvas& canvas = painter.canvas();
    const Rect box{0, 0, width - 1, height - 1};
    paint_fill(canvas, box, pen_of(canvas, Role::Ground));
    paint_frame(canvas, sombrero::Frame::Box, box, {}, false);
    i32 y = 1 + kHintPadY;
    lines([&](const u8* line, u32 length) {
        const Rect row{1 + kHintPadX, y, width - 2 - kHintPadX, y + font.height - 1};
        paint_text(canvas, font, row, {line, length, -1}, sombrero::Align::Start,
                   pen_of(canvas, Role::Text));
        y += font.height;
    });
}

// --- the iconify gadget -------------------------------------------------------------

u32 Window::dispatch_iconify(void* ctx, u32 cl, u32 object, u32 msg) {
    Window& self = owner<Window>(ctx);
    Bus b(*self.machine_);
    if (b.r32(msg) != GM_RENDER || !b.ok()) {
        return self.boopsi().call_super(cl, object, msg);
    }
    const u32 info = b.r32(msg + gpi_GInfo);
    const u32 window = info != 0 ? b.r32(info + gi_Window) : 0;
    const u32 draw_info = info != 0 ? b.r32(info + gi_DrInfo) : 0;
    const bool active = window != 0 && (b.r32(window + wd_Flags) & WFLG_WINDOWACTIVE) != 0;
    const bool pressed = (b.r16(object + gg_Flags) & GFLG_SELECTED) != 0;
    const Rect box = gadget_box(b, object, info);
    Painter painter(b, *self.intuition_, *self.graphics_, b.r32(msg + gpr_RPort), draw_info);
    if (!b.ok() || !painter.ok()) {
        return 0;
    }
    const Canvas& canvas = painter.canvas();
    // The gadget is as high as the bar with its line; a button of the
    // Hombre look lies inside the bar.
    Rect cell = box;
    u8 ink = canvas.pens[sysimage::ShadowPen];
    if (canvas.skin == chrome::Skin::Classic) {
        const u8 ground = canvas.pens[active ? sysimage::FillPen : sysimage::BackgroundPen];
        paint_frame(canvas, sombrero::Frame::Thin, box, {pressed, false, !active}, true, ground);
    } else {
        cell = Rect{box.x0, box.y0 + chrome::Metrics{}.button_top(), box.x1, box.y1 - 2};
        const bool plain = canvas.skin == chrome::Skin::Elementary;
        ink = canvas.look(pressed  ? plain ? chrome::kActiveBar4 : chrome::kFrameLight
                          : active ? chrome::kFrameDark
                                   : chrome::kTitleInactive);
        if (canvas.skin == chrome::Skin::Hombre) {
            chrome::paint_modern_bar_button(canvas.surface, canvas.look, cell, pressed);
        }
    }
    const i32 x = cell.x0 + (width_of(cell) - kGlyphWidth) / 2;
    const i32 y = cell.y0 + (height_of(cell) - kGlyphHeight) / 2;
    paint_arrow(canvas, Rect{x, y, x + kGlyphWidth - 1, y + kGlyphHeight - 3},
                chrome::Arrow::Down, ink);
    paint_fill(canvas, Rect{x, y + kGlyphHeight - 1, x + kGlyphWidth - 1, y + kGlyphHeight - 1},
               ink);
    return 0;
}

}
