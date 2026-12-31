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

#include "intuition_internal.hpp"

#include "../../hid_mouse.hpp"
#include "../chrome/chrome_amiga.hpp"
#include "../chrome/chrome_paint.hpp"
#include "../chrome/chrome_skins.hpp"
#include "../graphics/lock_set.hpp"
#include "../tags.hpp"

namespace hombre {

using namespace intuition_detail;

namespace {

// struct InputEvent (devices/inputevent.h) and the mouse codes a custom
// gadget gets.
constexpr u32 kEventBytes = 24;  // the InputEvent, then the termination long
constexpr u32 kTermination = 24;
constexpr u32 kNewMouseClass = 0x16;  // IECLASS_NEWMOUSE
constexpr u32 kHandleScroll = 14;     // GM_HANDLESCROLL

// The instance data of frameiclass: its IA_FrameType and its flags.
constexpr u32 frame_Type = 0;
constexpr u32 frame_Flags = 2;
constexpr u32 kFrameRecessed = 1;
constexpr u32 kFrameEdgesOnly = 2;

// strgclass's instance data: the StringInfo its SpecialInfo points at,
// then its StringExtend, the buffers the class allocated and their sizes,
// and what the gadget is doing.
constexpr u32 kStrgOwnsBuffer = 1;
constexpr u32 kStrgOwnsUndo = 2;
constexpr u32 kStrgOwnsWork = 4;
// strg_State: the gadget is being edited; the user ended the editing with
// a key that keeps the text; STRINGA_Pens and STRINGA_ActivePens were
// given, else the text is drawn in pen 1 on pen 0.
constexpr u32 kStrgDefaultMaxChars = 128;
constexpr u32 kStrgLongMaxChars = 15;

}

// --- BOOPSI gadgets --------------------------------------------------------

// GM_RENDER: the gadget draws itself whole through its GadgetInfo's
// RastPort.
void Intuition::draw_custom_gadget(Bus& b, u32 window, u32 gadget) {
    const u32 info = make_gadget_info(window, gadget_request(b, window, gadget).requester);
    if (info == 0) {
        return;
    }
    const u32 msg[] = {ndk::GM_RENDER, info, b.r32(info + ndk::gi_RastPort),
                       ndk::GREDRAW_REDRAW};
    boopsi_.send(boopsi_.custom_dispatcher(gadget), gadget, msg, 4);
    free_gadget_info(info);
}

// A press on a BOOPSI gadget whose GM_HITTEST says it is hit: GM_GOACTIVE,
// and the gadget keeps the input while it answers GMR_MEACTIVE.
// The time of an event made for a gadget, which counts double clicks by it.
void Intuition::stamp_event(Bus& b, u32 event) const {
    constexpr u32 kMicrosPerSecond = 1000000;
    const u64 us = clock_ != nullptr ? clock_() : 0;
    b.w32(event + ie_TimeStamp, static_cast<u32>(us / kMicrosPerSecond));
    b.w32(event + ie_TimeStamp + 4, static_cast<u32>(us % kMicrosPerSecond));
}

bool Intuition::hit_custom_gadget(Bus& b, u32 window, i32 x, i32 y) {
    const WindowView w = press_view(b, window);
    if (!w.ok || exec_ == nullptr) {
        return false;
    }
    const i32 wx = x - w.left;
    const i32 wy = y - w.top;
    if (w.requester != 0 && !in_rect(w.clip, wx, wy)) {
        return false;
    }
    u32 gadget = w.first_gadget;
    for (ListLoop loop; gadget != 0 && !loop.met(gadget);) {
        const u32 gtype = b.r16(gadget + ndk::gg_GadgetType) & ndk::GTYP_GTYPEMASK;
        const u32 next = b.r32(gadget + ndk::gg_NextGadget);
        if (!b.ok()) {
            return false;
        }
        const Rect box = gtype == ndk::GTYP_CUSTOMGADGET && boopsi_.custom_dispatcher(gadget) != 0
                             ? resolve_gadget_box(b, w, gadget)
                             : Rect{0, 0, -1, -1};
        if (!in_rect(widened_border_bar(w, box), wx, wy)) {
            gadget = next;
            continue;
        }
        const u32 requester = gadget_request(b, window, gadget).requester;
        const auto still_front = [&]() {
            if (!window_open(window) ||
                gadget_request(b, window, gadget).requester != requester) {
                return false;
            }
            const Block top = top_request(window);
            return top.window == 0 || top.requester == requester;
        };
        // The hit test of a gadget before may have ended the requester or
        // opened another over it.
        if (requester != w.requester || !still_front()) {
            return false;
        }
        const u32 info = make_gadget_info(window, requester);
        const u32 point = pack_point(clamp_i32(wx, box.x0, box.x1) - box.x0, wy - box.y0);
        const u32 test[] = {ndk::GM_HITTEST, info, point};
        if (info == 0 ||
            boopsi_.send(boopsi_.custom_dispatcher(gadget), gadget, test, 3) != ndk::GMR_GADGETHIT) {
            free_gadget_info(info);
            gadget = next;
            continue;
        }
        if (!still_front()) {
            free_gadget_info(info);
            return false;
        }
        const u32 flags_now = b.r16(gadget + ndk::gg_Flags);
        if (!b.ok()) {
            free_gadget_info(info);
            return false;
        }
        if ((flags_now & ndk::GFLG_DISABLED) != 0) {
            free_gadget_info(info);
            // The click is used up, its release too.
            pressed_gadget_window_ = window;
            pressed_gadget_ = GadgetKind::Taken;
            return true;
        }
        const u32 event = exec_->alloc_mem(kEventBytes + 4, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
        if (event == 0) {
            free_gadget_info(info);
            return false;
        }
        if (!still_front()) {
            free_gadget_info(info);
            exec_->free_mem(event, kEventBytes + 4);
            return false;
        }
        // The hit test, or a patch of the allocation, may have made another
        // gadget the active one meanwhile: it keeps the input.
        if (custom_.gadget != 0) {
            free_gadget_info(info);
            exec_->free_mem(event, kEventBytes + 4);
            return true;
        }
        custom_ = ActiveCustom{window, gadget, info, event};
        b.w8(event + ie_Class, IECLASS_RAWMOUSE);
        b.w16(event + ie_Code, IECODE_LBUTTON);
        b.w16(event + ie_Qualifier, qualifier_ | IEQUALIFIER_LEFTBUTTON);
        stamp_event(b, event);
        if ((b.r16(gadget + ndk::gg_Activation) & ndk::GACT_IMMEDIATE) != 0) {
            post_intuimessage(window, ndk::IDCMP_GADGETDOWN, 0, gadget);
        }
        const u32 go[] = {ndk::GM_GOACTIVE, info, event, event + kTermination, point};
        const ActiveCustom active = custom_;
        custom_result(b, active, send_custom(active, go, 5));
        if (custom_.gadget == gadget && custom_.info == info) {
            custom_input(b, x, y, IECODE_NOBUTTON, IEQUALIFIER_LEFTBUTTON,
                         IECLASS_RAWMOUSE);
        }
        return true;
    }
    return false;
}

// GM_HANDLESCROLL to the BOOPSI gadget under the pointer, once for each
// notch of the wheel. One that does not answer GMR_NOREUSE has no use for
// it, and the window's program gets the wheel as it does over no gadget.
bool Intuition::wheel_custom_gadget(u32 window, i32 steps) {
    if (exec_ == nullptr || window_at(mouse_x_, mouse_y_) != window) {
        return false;
    }
    LockSet locks(*exec_);
    if (!take_window(locks, window) || active_window_ != window) {
        return false;
    }
    Bus b(*machine_);
    const WindowView w = press_view(b, window);
    u32 gadget = w.ok ? w.first_gadget : 0;
    Rect box{0, 0, -1, -1};
    for (ListLoop loop; gadget != 0; gadget = b.r32(gadget + ndk::gg_NextGadget)) {
        if (!b.ok() || loop.met(gadget)) {
            return false;
        }
        const u32 type = b.r16(gadget + ndk::gg_GadgetType) & ndk::GTYP_GTYPEMASK;
        if (type != ndk::GTYP_CUSTOMGADGET || boopsi_.custom_dispatcher(gadget) == 0 ||
            (b.r16(gadget + ndk::gg_Flags) & ndk::GFLG_DISABLED) != 0) {
            continue;
        }
        box = resolve_gadget_box(b, w, gadget);
        if (in_rect(box, mouse_x_ - w.left, mouse_y_ - w.top)) {
            break;
        }
    }
    const u32 requester = gadget != 0 ? gadget_request(b, window, gadget).requester : 0;
    const auto still_front = [&]() {
        if (!window_open(window) || gadget_request(b, window, gadget).requester != requester) {
            return false;
        }
        const Block top = top_request(window);
        return top.window == 0 || top.requester == requester;
    };
    const u32 info = gadget != 0 && b.ok() ? make_gadget_info(window, requester) : 0;
    const u32 event =
        info != 0 ? exec_->alloc_mem(kEventBytes + 4, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR) : 0;
    if (event != 0 && !still_front()) {
        exec_->free_mem(event, kEventBytes + 4);
        free_gadget_info(info);
        return false;
    }
    bool taken = false;
    if (event != 0) {
        b.w8(event + ie_Class, kNewMouseClass);
        b.w16(event + ie_Code, steps > 0 ? ndk::NM_WHEEL_UP : ndk::NM_WHEEL_DOWN);
        const u32 msg[] = {kHandleScroll, info, event, event + kTermination,
                           pack_point(mouse_x_ - w.left - box.x0, mouse_y_ - w.top - box.y0)};
        begin_batch();
        for (i32 left = steps > 0 ? steps : -steps; left > 0; --left) {
            const u32 dispatcher = window_open(window) ? boopsi_.custom_dispatcher(gadget) : 0;
            if (dispatcher == 0 ||
                (boopsi_.send(dispatcher, gadget, msg, 5) & ndk::GMR_NOREUSE) == 0) {
                break;
            }
            taken = true;
            if (!still_front()) {
                break;
            }
        }
        end_batch();
        exec_->free_mem(event, kEventBytes + 4);
    }
    free_gadget_info(info);
    return taken;
}

// GM_HANDLEINPUT for the active BOOPSI gadget, with the pointer relative
// to its box.
u32 Intuition::custom_input(Bus& b, i32 x, i32 y, u32 code, u32 qualifier, u32 event_class) {
    const ActiveCustom c = custom_;
    const WindowView w = gadget_view(b, c.window, c.gadget);
    if (!w.ok) {
        drop_custom_gadget();
        return ndk::GMR_NOREUSE;
    }
    const Rect box = resolve_gadget_box(b, w, c.gadget);
    b.w8(c.event + ie_Class, event_class);
    b.w16(c.event + ie_Code, code);
    // The mouse's events tell of the keys that are held too.
    b.w16(c.event + ie_Qualifier,
          event_class == IECLASS_RAWMOUSE ? qualifier | qualifier_ : qualifier);
    stamp_event(b, c.event);
    const u32 msg[] = {ndk::GM_HANDLEINPUT, c.info, c.event, c.event + kTermination,
                       pack_point(x - w.left - box.x0, y - w.top - box.y0)};
    const u32 result = send_custom(c, msg, 5);
    custom_result(b, c, result);
    return result;
}

// What the active gadget c answered: GMR_MEACTIVE keeps the input; any
// other answer ends it, with IDCMP_GADGETUP and the termination code for
// GMR_VERIFY on a GACT_RELVERIFY gadget, GM_GOINACTIVE, and an ending of
// the gadget's requester on GMR_VERIFY when it has GACT_ENDGADGET. A
// gadget let go while the method ran is done with.
void Intuition::custom_result(Bus& b, const ActiveCustom& c, u32 result) {
    if (c.gadget == 0 || custom_.gadget != c.gadget || custom_.info != c.info ||
        (result & (ndk::GMR_NOREUSE | ndk::GMR_REUSE | ndk::GMR_NEXTACTIVE |
                   ndk::GMR_PREVACTIVE)) == 0) {
        return;
    }
    const bool verify = (result & ndk::GMR_VERIFY) != 0;
    if (verify && (b.r16(c.gadget + ndk::gg_Activation) & ndk::GACT_RELVERIFY) != 0) {
        const u32 code = b.r32(c.event + kTermination);
        post_intuimessage(c.window, ndk::IDCMP_GADGETUP, static_cast<u16>(code), c.gadget);
    }
    const u32 msg[] = {ndk::GM_GOINACTIVE, c.info, 0};
    send_custom(c, msg, 3);
    if (custom_.gadget == c.gadget && custom_.info == c.info) {
        drop_custom_gadget();
    }
    if (verify) {
        end_gadget_request(b, c.window, c.gadget);
    }
    if ((result & (ndk::GMR_NEXTACTIVE | ndk::GMR_PREVACTIVE)) != 0 && custom_.gadget == 0) {
        cycle_tab(b, c.window, c.gadget, (result & ndk::GMR_PREVACTIVE) != 0);
    }
}

bool Intuition::activate_custom(Bus& b, u32 window, u32 gadget) {
    if (exec_ == nullptr || !window_open(window) || boopsi_.custom_dispatcher(gadget) == 0 ||
        (b.r16(gadget + ndk::gg_Flags) & ndk::GFLG_DISABLED) != 0) {
        return false;
    }
    const u32 target_requester = gadget_request(b, window, gadget).requester;
    const Block top = top_request(window);
    if (top.window != 0 && target_requester != top.requester) {
        return true;
    }
    // Another active gadget ends first, unless a method to it runs or the
    // user holds it with the button.
    if (custom_.gadget != 0 && custom_.gadget != gadget && custom_calls_ == 0 &&
        (buttons_ & kMouseLeft) == 0) {
        abort_custom_gadget();
        if (!window_open(window)) {
            return false;
        }
    }
    if (custom_.gadget != 0) {
        return custom_.gadget == gadget;
    }
    if (string_.gadget != 0) {
        end_string(false, 0);
    }
    const auto available = [&]() {
        if (!window_open(window) ||
            gadget_request(b, window, gadget).requester != target_requester) {
            return false;
        }
        const Block now = top_request(window);
        return now.window == 0 || now.requester == target_requester;
    };
    if (!available()) {
        return false;
    }
    const u32 info = make_gadget_info(window, target_requester);
    if (info == 0) {
        return false;
    }
    const u32 event = exec_->alloc_mem(kEventBytes + 4, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (event == 0) {
        free_gadget_info(info);
        return false;
    }
    if (!available()) {
        free_gadget_info(info);
        exec_->free_mem(event, kEventBytes + 4);
        return false;
    }
    // A patch of the allocation may have made a gadget the active one.
    if (custom_.gadget != 0) {
        free_gadget_info(info);
        exec_->free_mem(event, kEventBytes + 4);
        return custom_.gadget == gadget;
    }
    const WindowView w = gadget_view(b, window, gadget);
    const Rect box = resolve_gadget_box(b, w, gadget);
    if (!w.ok) {
        free_gadget_info(info);
        exec_->free_mem(event, kEventBytes + 4);
        return false;
    }
    custom_ = ActiveCustom{window, gadget, info, event};
    if ((b.r16(gadget + ndk::gg_Activation) & ndk::GACT_IMMEDIATE) != 0) {
        post_intuimessage(window, ndk::IDCMP_GADGETDOWN, 0, gadget);
    }
    const u32 mouse = pack_point(mouse_x_ - w.left - box.x0, mouse_y_ - w.top - box.y0);
    const u32 go[] = {ndk::GM_GOACTIVE, info, 0, event + kTermination, mouse};
    const ActiveCustom active = custom_;
    custom_result(b, active, send_custom(active, go, 5));
    return custom_.gadget == gadget;
}

// A gadget made active here that passes the input on at once asks again
// while this runs: its request is taken by the same loop, not nested, and
// no gadget is tried twice, so that gadgets passing the input round
// among themselves end.
void Intuition::cycle_tab(Bus& b, u32 window, u32 from, bool back) {
    if (tab_cycling_) {
        tab_next_ = TabRequest{window, from, back, true};
        return;
    }
    tab_cycling_ = true;
    std::vector<u32> tried;
    for (TabRequest request{window, from, back, true}; request.pending;) {
        tab_next_ = TabRequest{};
        const u32 to = tab_target(b, request.window, request.from, request.back);
        if (to == 0 || std::find(tried.begin(), tried.end(), to) != tried.end()) {
            break;
        }
        tried.push_back(to);
        if ((b.r16(to + ndk::gg_GadgetType) & ndk::GTYP_GTYPEMASK) == ndk::GTYP_STRGADGET) {
            activate_string(to, request.window);
        } else {
            activate_custom(b, request.window, to);
        }
        request = tab_next_;
    }
    tab_next_ = TabRequest{};
    tab_cycling_ = false;
}

// The gadgets of the tab cycle are those with GFLG_TABCYCLE that are not
// disabled, string gadgets and BOOPSI ones, in the order of the window's
// or requester's list, the first following the last.
u32 Intuition::tab_target(Bus& b, u32 window, u32 from, bool back) {
    const WindowView w = gadget_view(b, window, from);
    if (!w.ok || !window_open(window)) {
        return 0;
    }
    std::vector<u32> cycle;
    usize from_at = 0;
    bool from_in = false;
    u32 gadget = w.first_gadget;
    for (ListLoop loop; gadget != 0 && !loop.met(gadget);) {
        const u32 flags = b.r16(gadget + ndk::gg_Flags);
        const u32 type = b.r16(gadget + ndk::gg_GadgetType) & ndk::GTYP_GTYPEMASK;
        const u32 next = b.r32(gadget + ndk::gg_NextGadget);
        if (!b.ok()) {
            return 0;
        }
        if (gadget == from) {
            from_at = cycle.size();
        }
        const bool takes = (flags & ndk::GFLG_TABCYCLE) != 0 &&
                           (flags & ndk::GFLG_DISABLED) == 0 &&
                           ((type == ndk::GTYP_STRGADGET &&
                             b.r32(gadget + ndk::gg_SpecialInfo) != 0) ||
                            (type == ndk::GTYP_CUSTOMGADGET &&
                             boopsi_.custom_dispatcher(gadget) != 0));
        if (takes) {
            from_in = from_in || gadget == from;
            cycle.push_back(gadget);
        }
        gadget = next;
    }
    if (cycle.empty()) {
        return 0;
    }
    const usize n = cycle.size();
    const usize to = back ? (from_at + n - 1) % n : (from_at + (from_in ? 1 : 0)) % n;
    return cycle[to] != from ? cycle[to] : 0;
}

void Intuition::layout_gadgets(Bus& b, u32 window, u32 first, u32 max_count, bool initial) {
    constexpr u32 kRelative = ndk::GFLG_RELRIGHT | ndk::GFLG_RELBOTTOM | ndk::GFLG_RELWIDTH |
                              ndk::GFLG_RELHEIGHT | ndk::GFLG_RELSPECIAL;
    u32 gadget = first;
    ListLoop loop;
    for (u32 step = 0; step < max_count && gadget != 0 && !loop.met(gadget) && window_open(window); ++step) {
        const u32 gtype = b.r16(gadget + ndk::gg_GadgetType) & ndk::GTYP_GTYPEMASK;
        const u32 flags = b.r16(gadget + ndk::gg_Flags);
        const u32 next = b.r32(gadget + ndk::gg_NextGadget);
        if (!b.ok()) {
            return;
        }
        const u32 dispatcher =
            gtype == ndk::GTYP_CUSTOMGADGET && (flags & kRelative) != 0
                ? boopsi_.custom_dispatcher(gadget)
                : 0;
        if (dispatcher != 0) {
            const u32 info =
                make_gadget_info(window, gadget_request(b, window, gadget).requester);
            if (info != 0) {
                const u32 msg[] = {ndk::GM_LAYOUT, info, initial ? 1u : 0u};
                boopsi_.send(dispatcher, gadget, msg, 3);
                free_gadget_info(info);
            }
        }
        gadget = next;
    }
}

void Intuition::render_gadget(Bus& b, u32 gadget, u32 info, u32 redraw) {
    const u32 rp = info != 0 ? b.r32(info + ndk::gi_RastPort) : 0;
    if (!b.ok() || rp == 0) {
        return;
    }
    const u32 msg[] = {ndk::GM_RENDER, info, rp, redraw};
    boopsi_.send(boopsi_.class_of(gadget), gadget, msg, 4);
}

namespace {

// propgclass's instance data: the PropInfo the gadget's SpecialInfo
// points at, then PGA_Total, PGA_Visible and PGA_Top, the knob's grab
// point while it is dragged, and what the gadget is doing.
constexpr u32 prop_Info = 0;
constexpr u32 prop_Total = 24;
constexpr u32 prop_Visible = 28;
constexpr u32 prop_Top = 32;
constexpr u32 prop_GrabX = 36;
constexpr u32 prop_GrabY = 38;
constexpr u32 prop_State = 40;
static_assert(prop_State + 4 == kPropClassBytes);
// prop_State: PGA_Total was given, so PGA_Top tells where the knob is;
// the knob is dragged; the container is held beside it.
constexpr u32 kPropCounts = 1;
constexpr u32 kPropDragging = 2;
constexpr u32 kPropPaging = 4;

// The body and pot PGA_Total, PGA_Visible and PGA_Top give.
u32 prop_body(u32 total, u32 visible) {
    if (total == 0 || visible >= total) {
        return ndk::MAXBODY;
    }
    return static_cast<u32>(static_cast<u64>(visible) * ndk::MAXBODY / total);
}

u32 prop_pot(u32 total, u32 visible, u32 top) {
    if (total <= visible) {
        return 0;
    }
    const u32 range = total - visible;
    const u32 at = top < range ? top : range;
    return static_cast<u32>(static_cast<u64>(at) * ndk::MAXPOT / range);
}

u32 prop_top(u32 total, u32 visible, u32 pot) {
    if (total <= visible) {
        return 0;
    }
    const u64 range = total - visible;
    return static_cast<u32>((static_cast<u64>(pot) * range + ndk::MAXPOT / 2) / ndk::MAXPOT);
}

}

u32 Intuition::button_class(void* ctx, u32 cl, u32 object, u32 msg) {
    return static_cast<Intuition*>(ctx)->button_dispatch(cl, object, msg);
}

u32 Intuition::prop_class(void* ctx, u32 cl, u32 object, u32 msg) {
    return static_cast<Intuition*>(ctx)->prop_dispatch(cl, object, msg);
}

u32 Intuition::strg_class(void* ctx, u32 cl, u32 object, u32 msg) {
    return static_cast<Intuition*>(ctx)->strg_dispatch(cl, object, msg);
}

// buttongclass: a button drawn as its GA_Image, selected while the left
// button holds it with the pointer over it. It tells its targets its GA_ID
// when pressed and again with every timer event while held, each time as
// an interim change, and once more, finally, when let go over it.
u32 Intuition::button_dispatch(u32 cl, u32 object, u32 msg) {
    Bus b(*machine_);
    const u32 method = b.r32(msg);
    if (!b.ok()) {
        return 0;
    }
    const auto notify_id = [&](u32 info, u32 flags, bool over) {
        const u32 id = b.r16(object + ndk::gg_GadgetID);
        const u32 pairs[] = {ndk::GA_ID, over ? id : 0u - id};
        boopsi_.notify_attrs(object, pairs, 1, info, flags);
    };
    const auto select = [&](u32 info, bool on, u32 redraw) {
        const u32 flags = b.r16(object + ndk::gg_Flags);
        const bool was = (flags & ndk::GFLG_SELECTED) != 0;
        if (was == on) {
            return;
        }
        b.w16(object + ndk::gg_Flags,
              on ? flags | ndk::GFLG_SELECTED : flags & ~ndk::GFLG_SELECTED);
        render_gadget(b, object, info, redraw);
    };
    switch (method) {
    case ndk::OM_NEW: {
        const u32 made = boopsi_.call_super(cl, object, msg);
        if (made == 0) {
            return 0;
        }
        // Without a size of its own the button takes its image's.
        const u32 image = b.r32(made + ndk::gg_GadgetRender);
        if ((b.r16(made + ndk::gg_Flags) & ndk::GFLG_GADGIMAGE) != 0 && image != 0) {
            if (b.r16(made + ndk::gg_Width) == 0) {
                b.w16(made + ndk::gg_Width, b.r16(image + image::Width));
            }
            if (b.r16(made + ndk::gg_Height) == 0) {
                b.w16(made + ndk::gg_Height, b.r16(image + image::Height));
            }
        }
        return b.ok() ? made : 0;
    }
    case ndk::GM_RENDER: {
        const u32 info = b.r32(msg + 4);
        const u32 rp = b.r32(msg + 8);
        const u32 flags = b.r16(object + ndk::gg_Flags);
        const u32 image = b.r32(object + ndk::gg_GadgetRender);
        const WindowView w = gadget_info_view(b, info);
        if (!w.ok || rp == 0 || image == 0 || (flags & ndk::GFLG_GADGIMAGE) == 0) {
            return 0;
        }
        const Rect box = resolve_gadget_box(b, w, object);
        const u32 state = (flags & ndk::GFLG_SELECTED) != 0 ? ndk::IDS_SELECTED : ndk::IDS_NORMAL;
        draw_image_state(rp, image, box.x0, box.y0, state, b.r32(info + ndk::gi_DrInfo));
        return 0;
    }
    case ndk::GM_GOACTIVE: {
        const u32 info = b.r32(msg + 4);
        if (b.r32(msg + gpi_IEvent) == 0) {
            return ndk::GMR_NOREUSE;
        }
        notify_id(info, ndk::OPUF_INTERIM, true);
        return ndk::GMR_MEACTIVE;
    }
    case ndk::GM_HITTEST: {
        const u32 info = b.r32(msg + 4);
        const i32 x = static_cast<i16>(b.r16(msg + 8));
        const i32 y = static_cast<i16>(b.r16(msg + 10));
        const i32 width = static_cast<i16>(b.r16(object + ndk::gg_Width));
        const i32 height = static_cast<i16>(b.r16(object + ndk::gg_Height));
        const WindowView w = gadget_info_view(b, info);
        const Rect box = w.ok ? resolve_gadget_box(b, w, object) : Rect{0, 0, width - 1, height - 1};
        return x >= 0 && y >= 0 && x <= box.x1 - box.x0 && y <= box.y1 - box.y0
                   ? ndk::GMR_GADGETHIT
                   : 0;
    }
    case ndk::GM_HANDLEINPUT: {
        const u32 info = b.r32(msg + 4);
        const u32 event = b.r32(msg + gpi_IEvent);
        const u32 kind = b.r8(event + ie_Class);
        const u32 code = b.r16(event + ie_Code);
        if (!b.ok()) {
            return ndk::GMR_NOREUSE;
        }
        const u32 mouse = b.r32(msg + gpi_Mouse);
        // Ask the object's hit test in the message it already has, so a
        // subclass may answer it too.
        const auto over = [&]() {
            const u32 saved_method = b.r32(msg);
            const u32 saved_info = b.r32(msg + 4);
            const u32 saved_event = b.r32(msg + 8);
            b.w32(msg, ndk::GM_HITTEST);
            b.w32(msg + 4, info);
            b.w32(msg + 8, mouse);
            const u32 hit = boopsi_.do_method(object, msg);
            b.w32(msg, saved_method);
            b.w32(msg + 4, saved_info);
            b.w32(msg + 8, saved_event);
            return b.ok() && hit == ndk::GMR_GADGETHIT;
        };
        if (kind == IECLASS_TIMER) {
            const bool on = over();
            notify_id(info, ndk::OPUF_INTERIM, on);
            return ndk::GMR_MEACTIVE;
        }
        if (kind != IECLASS_RAWMOUSE) {
            return ndk::GMR_MEACTIVE;
        }
        if (code == IECODE_RBUTTON) {
            select(info, false, ndk::GREDRAW_REDRAW);
            return ndk::GMR_REUSE;
        }
        if (code == (IECODE_LBUTTON | IECODE_UP_PREFIX)) {
            const bool on = over();
            select(info, false, ndk::GREDRAW_UPDATE);
            notify_id(info, 0, on);
            if (!on) {
                return ndk::GMR_NOREUSE;
            }
            b.w32(b.r32(msg + gpi_Termination), b.r16(object + ndk::gg_GadgetID));
            return ndk::GMR_NOREUSE | ndk::GMR_VERIFY;
        }
        select(info, over(), ndk::GREDRAW_UPDATE);
        return ndk::GMR_MEACTIVE;
    }
    case ndk::GM_GOINACTIVE:
        select(b.r32(msg + 4), false, ndk::GREDRAW_REDRAW);
        return 0;
    default:
        return boopsi_.call_super(cl, object, msg);
    }
}

namespace {

// What a frame takes on each side of a box, across and down.
struct FrameEdges {
    i32 across;
    i32 down;
};

// The lines a frame draws, to where its inside starts.
FrameEdges frame_edges(u32 type) {
    switch (type) {
    case ndk::FRAME_BUTTON:
        return {2, 1};
    case ndk::FRAME_RIDGE:
        return {4, 2};
    case ndk::FRAME_ICONDROPBOX:
        return {6, 3};
    default:
        return {1, 1};
    }
}

// The space between a frame's lines and what it is put around.
FrameEdges frame_space(u32 type) {
    return type == ndk::FRAME_BUTTON || type == ndk::FRAME_RIDGE ||
                   type == ndk::FRAME_ICONDROPBOX
               ? FrameEdges{2, 1}
               : FrameEdges{1, 1};
}

// IA_FrameType, IA_Recessed and IA_EdgesOnly into the instance data, and
// how many of them the tags gave.
u32 set_frame_attrs(Bus& b, u32 data, u32 tags) {
    u32 type = b.r16(data + frame_Type);
    u32 flags = b.r16(data + frame_Flags);
    u32 count = 0;
    u32 budget = tags::kMaxTagItems;
    u32 at = tags;
    for (;;) {
        const u32 item = tags::next(b, at, budget);
        if (item == 0) {
            break;
        }
        const u32 value = b.r32(item + 4);
        switch (b.r32(item)) {
        case ndk::IA_FrameType:
            type = value;
            break;
        case ndk::IA_Recessed:
            flags = value != 0 ? flags | kFrameRecessed : flags & ~kFrameRecessed;
            break;
        case ndk::IA_EdgesOnly:
            flags = value != 0 ? flags | kFrameEdgesOnly : flags & ~kFrameEdgesOnly;
            break;
        default:
            continue;
        }
        ++count;
    }
    b.w16(data + frame_Type, type);
    b.w16(data + frame_Flags, flags);
    return count;
}

}

u32 Intuition::frame_class(void* ctx, u32 cl, u32 object, u32 msg) {
    return static_cast<Intuition*>(ctx)->frame_dispatch(cl, object, msg);
}

// frameiclass: a frame of imageclass, of the IA_FrameType's kind. Selected
// it looks pressed in, and IA_Recessed turns that round; its inside is
// filled in the background pen, or the fill pen when selected, unless
// IA_EdgesOnly. IM_FRAMEBOX gives the frame a box needs, with some space
// between them.
u32 Intuition::frame_dispatch(u32 cl, u32 object, u32 msg) {
    Bus b(*machine_);
    const u32 method = b.r32(msg);
    if (!b.ok()) {
        return 0;
    }
    const u32 offset = b.r16(cl + ndk::cl_InstOffset);
    switch (method) {
    case ndk::OM_NEW: {
        const u32 made = boopsi_.call_super(cl, object, msg);
        if (made == 0) {
            return 0;
        }
        set_frame_attrs(b, made + offset, b.r32(msg + 4));
        return b.ok() ? made : 0;
    }
    case ndk::OM_SET:
    case ndk::OM_UPDATE:
        return boopsi_.call_super(cl, object, msg) +
               set_frame_attrs(b, object + offset, b.r32(msg + 4));
    case ndk::OM_GET:
        if (b.r32(msg + 4) == ndk::IA_FrameType) {
            b.w32(b.r32(msg + 8), b.r16(object + offset + frame_Type));
            return b.ok() ? 1 : 0;
        }
        return boopsi_.call_super(cl, object, msg);
    case ndk::IM_DRAW:
    case ndk::IM_DRAWFRAME: {
        const u32 rp = b.r32(msg + 4);
        const i32 left = static_cast<i16>(b.r16(msg + 8)) +
                         static_cast<i16>(b.r16(object + image::LeftEdge));
        const i32 top = static_cast<i16>(b.r16(msg + 10)) +
                        static_cast<i16>(b.r16(object + image::TopEdge));
        i32 width = static_cast<i16>(b.r16(object + image::Width));
        i32 height = static_cast<i16>(b.r16(object + image::Height));
        if (method == ndk::IM_DRAWFRAME) {
            const i32 frame_width = static_cast<i16>(b.r16(msg + 20));
            const i32 frame_height = static_cast<i16>(b.r16(msg + 22));
            if (frame_width > 0 && frame_height > 0) {
                width = frame_width;
                height = frame_height;
            }
        }
        const u32 type = b.r16(object + offset + frame_Type);
        const u32 flags = b.r16(object + offset + frame_Flags);
        if (b.ok() && rp != 0 && width > 0 && height > 0) {
            draw_frame(b, rp, Rect{left, top, left + width - 1, top + height - 1}, type, flags,
                       b.r32(msg + 12), b.r32(msg + 16));
        }
        return 0;
    }
    case ndk::IM_FRAMEBOX: {
        const u32 contents = b.r32(msg + 4);
        const u32 frame = b.r32(msg + 8);
        const u32 frame_flags = b.r32(msg + 16);
        const i32 left = static_cast<i16>(b.r16(contents));
        const i32 top = static_cast<i16>(b.r16(contents + 2));
        const i32 width = static_cast<i16>(b.r16(contents + 4));
        const i32 height = static_cast<i16>(b.r16(contents + 6));
        i32 frame_width = 0;
        i32 frame_height = 0;
        if ((frame_flags & ndk::FRAMEF_SPECIFY) != 0) {
            frame_width = static_cast<i16>(b.r16(frame + 4));
            frame_height = static_cast<i16>(b.r16(frame + 6));
        } else {
            const u32 type = b.r16(object + offset + frame_Type);
            const FrameEdges edges = frame_edges(type);
            const FrameEdges space = frame_space(type);
            frame_width = width + 2 * (edges.across + space.across);
            frame_height = height + 2 * (edges.down + space.down);
        }
        b.w16(frame, static_cast<u32>(left - (frame_width - width) / 2));
        b.w16(frame + 2, static_cast<u32>(top - (frame_height - height) / 2));
        b.w16(frame + 4, static_cast<u32>(frame_width));
        b.w16(frame + 6, static_cast<u32>(frame_height));
        return b.ok() ? 1 : 0;
    }
    default:
        return boopsi_.call_super(cl, object, msg);
    }
}

void Intuition::draw_frame(Bus& b, u32 rp, const Rect& box, u32 type, u32 flags, u32 state,
                           u32 draw_info) {
    if (graphics_ == nullptr) {
        return;
    }
    u16 pens[sysimage::kPenCount];
    sysimage::read_pens(b, draw_info, pens);
    const bool selected = state == ndk::IDS_SELECTED || state == ndk::IDS_INACTIVESELECTED;
    const bool sunk = ((flags & kFrameRecessed) != 0) != selected;
    const u32 depth = chrome::rastport_depth(b, rp);
    const chrome::Skin skin = gadget_skin(rp);
    if (type == ndk::FRAME_BUTTON &&
        (skin == chrome::Skin::OS4 || skin == chrome::Skin::Elementary)) {
        const u32 fg_keep = b.r8(rp + ndk::rp_FgPen);
        const u32 bg_keep = b.r8(rp + ndk::rp_BgPen);
        const u32 mode_keep = b.r8(rp + ndk::rp_DrawMode);
        chrome::AmigaSurface state_surface{*graphics_, rp};
        const chrome::Surface surface = chrome::amiga_surface(state_surface, depth);
        const chrome::Look look{depth};
        const bool edges_only = (flags & kFrameEdgesOnly) != 0;
        if (skin == chrome::Skin::OS4) {
            chrome::os4_face(surface, look, box,
                             sunk ? chrome::Os4State::Pressed : chrome::Os4State::Normal,
                             !edges_only);
        } else if (sunk && !edges_only) {
            chrome::el_face(surface, look, box, chrome::ElState::Pressed, chrome::ElAa{false, 0},
                            chrome::kElAllCorners);
        } else {
            chrome::el_box(surface, look, box, chrome::kTrack, !edges_only,
                           chrome::ElFace{chrome::kInactiveBar0, chrome::kInactiveBar0, 0},
                           chrome::ElAa{false, 0}, chrome::kElAllCorners);
        }
        if (b.ok()) {
            graphics_->set_pens(rp, fg_keep, bg_keep, mode_keep);
        }
        return;
    }
    const u32 shine = pens[sunk ? sysimage::ShadowPen : sysimage::ShinePen];
    const u32 shadow = pens[sunk ? sysimage::ShinePen : sysimage::ShadowPen];
    // The caller's pens and draw mode stay as they were.
    const u32 fg = b.r8(rp + ndk::rp_FgPen);
    const u32 bg = b.r8(rp + ndk::rp_BgPen);
    const u32 mode = b.r8(rp + ndk::rp_DrawMode);
    Graphics& gfx = *graphics_;
    const auto line = [&](i32 x0, i32 y0, i32 x1, i32 y1) {
        if (x0 <= x1 && y0 <= y1) {
            gfx.move(rp, x0, y0);
            gfx.draw_line(rp, x1, y1);
        }
    };
    // Light along the top and the left, dark along the bottom and the
    // right. Sides one pixel wide leave the two corners where light and dark
    // meet alone; those two pixels wide meet there on a slant.
    const auto bevel = [&](const Rect& r, u32 light, u32 dark, bool wide) {
        const i32 slant = wide ? 0 : 1;
        gfx.set_pens(rp, light, 0, ndk::JAM1);
        line(r.x0, r.y0, r.x1 - 1, r.y0);
        line(r.x0, r.y0, r.x0, r.y1 - slant);
        if (wide) {
            line(r.x0 + 1, r.y0, r.x0 + 1, r.y1 - 1);
        }
        gfx.set_pens(rp, dark, 0, ndk::JAM1);
        line(r.x0 + 1, r.y1, r.x1, r.y1);
        line(r.x1, r.y0 + slant, r.x1, r.y1);
        if (wide && r.x1 - 1 > r.x0) {
            line(r.x1 - 1, r.y0 + 1, r.x1 - 1, r.y1);
        }
    };
    const FrameEdges edges = frame_edges(type);
    if ((flags & kFrameEdgesOnly) == 0) {
        const Rect inside{box.x0 + edges.across, box.y0 + edges.down, box.x1 - edges.across,
                          box.y1 - edges.down};
        if (inside.x0 <= inside.x1 && inside.y0 <= inside.y1) {
            gfx.set_pens(rp, pens[selected ? sysimage::FillPen : sysimage::BackgroundPen], 0,
                         ndk::JAM1);
            gfx.rect_fill(rp, inside.x0, inside.y0, inside.x1, inside.y1);
        }
    }
    switch (type) {
    case ndk::FRAME_RIDGE:
        bevel(box, shine, shadow, true);
        bevel(Rect{box.x0 + 2, box.y0 + 1, box.x1 - 2, box.y1 - 1}, shadow, shine, true);
        break;
    case ndk::FRAME_ICONDROPBOX:
        // What lies between the two ridges stays as it was.
        bevel(box, shine, shadow, true);
        bevel(Rect{box.x0 + 4, box.y0 + 2, box.x1 - 4, box.y1 - 2}, shadow, shine, true);
        break;
    default:
        bevel(box, shine, shadow, type == ndk::FRAME_BUTTON);
        break;
    }
    if (b.ok()) {
        gfx.set_pens(rp, fg, bg, mode);
    }
}

namespace {

// frbuttonclass's instance data after buttongclass's.
constexpr u32 frb_LabelX = 0;
constexpr u32 frb_LabelY = 2;
constexpr u32 frb_DrawInfo = 4;
static_assert(frb_DrawInfo + 4 == kFrButtonClassBytes);
constexpr u32 kSelectedDisabled = 8;

// The box a label's contents take, in its own coordinates, as IM_FRAMEBOX
// takes it.
struct LabelBox {
    i32 left = 0;
    i32 top = 0;
    i32 width = 0;
    i32 height = 0;
};

// What frbuttonclass reads of a tag list: whether it gives the gadget's
// size, and its GA_DrawInfo.
struct FrButtonTags {
    bool width = false;
    bool height = false;
    bool has_draw_info = false;
    u32 draw_info = 0;
};

FrButtonTags read_frbutton_tags(Bus& b, u32 tags) {
    FrButtonTags seen;
    u32 budget = tags::kMaxTagItems;
    u32 at = tags;
    for (;;) {
        const u32 item = tags::next(b, at, budget);
        if (item == 0) {
            break;
        }
        switch (b.r32(item)) {
        case ndk::GA_Width:
            seen.width = true;
            break;
        case ndk::GA_Height:
            seen.height = true;
            break;
        case ndk::GA_DrawInfo:
            seen.has_draw_info = true;
            seen.draw_info = b.r32(item + 4);
            break;
        default:
            break;
        }
    }
    return seen;
}

u32 read_string(Bus& b, u32 text, u8* out) {
    const u32 chars = itext_chars(b, text);
    for (u32 i = 0; i < chars; ++i) {
        out[i] = static_cast<u8>(b.r8(text + i));
    }
    return b.ok() ? chars : 0;
}

u32 label_font(Graphics& gfx, Bus& b, u32 draw_info) {
    const u32 font = draw_info != 0 ? b.r32(draw_info + kDriFont) : 0;
    return b.ok() && font != 0 ? font : gfx.default_font();
}

// The bounds of an IntuiText chain: the union of its texts' boxes at their
// LeftEdge and TopEdge, in their own fonts or the fallback one.
bool itext_chain_bounds(Graphics& gfx, Bus& b, u32 it, u32 fallback_font, LabelBox& box) {
    i32 min_x = 0;
    i32 min_y = 0;
    i32 max_x = 0;
    i32 max_y = 0;
    bool any = false;
    for (ListLoop loop; it != 0 && !loop.met(it);) {
        u8 buffer[kItMaxChars];
        const u32 chars = IntuitionNatives::read_itext(b, it, buffer);
        const u32 attr = b.r32(it + kItTextFont);
        const u32 own = attr != 0 ? gfx.open_font(attr) : 0;
        const u32 font = own != 0 ? own : fallback_font;
        const i32 width = static_cast<i32>(gfx.text_width(font, buffer, chars));
        const Graphics::FontMetrics metrics = gfx.font_metrics(font);
        if (own != 0) {
            gfx.close_font(own);
        }
        const i32 left = static_cast<i16>(b.r16(it + kItLeftEdge));
        const i32 top = static_cast<i16>(b.r16(it + kItTopEdge));
        const i32 right = left + width;
        const i32 bottom = top + metrics.y_size;
        if (!any) {
            min_x = left;
            min_y = top;
            max_x = right;
            max_y = bottom;
            any = true;
        } else {
            min_x = std::min(min_x, left);
            min_y = std::min(min_y, top);
            max_x = std::max(max_x, right);
            max_y = std::max(max_y, bottom);
        }
        const u32 next = b.r32(it + kItNextText);
        if (!b.ok()) {
            break;
        }
        it = next;
    }
    if (!any || !b.ok()) {
        return false;
    }
    box = LabelBox{min_x, min_y, max_x - min_x, max_y - min_y};
    return true;
}

// What the label takes: a text's font box, an IntuiText chain's bounds or
// a label image's size. False without a label.
bool label_box(Graphics& gfx, Bus& b, u32 gadget, u32 draw_info, LabelBox& box) {
    const u32 flags = b.r16(gadget + ndk::gg_Flags);
    const u32 label = b.r32(gadget + ndk::gg_GadgetText);
    if (label == 0) {
        return false;
    }
    if ((flags & ndk::GFLG_LABELIMAGE) != 0) {
        box = LabelBox{0, 0, static_cast<i16>(b.r16(label + image::Width)),
                       static_cast<i16>(b.r16(label + image::Height))};
        return b.ok();
    }
    const u32 font = label_font(gfx, b, draw_info);
    if ((flags & ndk::GFLG_LABELSTRING) != 0) {
        u8 buffer[kItMaxChars];
        const u32 chars = read_string(b, label, buffer);
        const Graphics::FontMetrics metrics = gfx.font_metrics(font);
        box = LabelBox{0, -metrics.baseline,
                       static_cast<i32>(gfx.text_width(font, buffer, chars)),
                       metrics.y_size};
        return b.ok();
    }
    return itext_chain_bounds(gfx, b, label, font, box);
}

// The frame image's box around contents, from its IM_FRAMEBOX; when
// specify is set, frame_out is asked to be the given size.
bool frame_box(Boopsi& bo, Exec& exec, Bus& b, u32 frame, const LabelBox& contents,
               bool specify, i32 frame_width, i32 frame_height, LabelBox& frame_out) {
    if (frame == 0 || !bo.is_object(frame)) {
        return false;
    }
    constexpr u32 kBoxBytes = 16;
    const u32 at = exec.alloc_mem(kBoxBytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (at == 0) {
        return false;
    }
    b.w16(at, contents.left);
    b.w16(at + 2, contents.top);
    b.w16(at + 4, contents.width);
    b.w16(at + 6, contents.height);
    const u32 out = at + 8;
    if (specify) {
        b.w16(out + 4, frame_width);
        b.w16(out + 6, frame_height);
    }
    const u32 msg[] = {ndk::IM_FRAMEBOX, at, out, 0,
                       specify ? ndk::FRAMEF_SPECIFY : 0};
    const u32 result = bo.send(bo.class_of(frame), frame, msg, 5);
    const LabelBox box{static_cast<i16>(b.r16(out)), static_cast<i16>(b.r16(out + 2)),
                       static_cast<i16>(b.r16(out + 4)),
                       static_cast<i16>(b.r16(out + 6))};
    const bool ok = b.ok();
    exec.free_mem(at, kBoxBytes);
    if (result == 0 || !ok) {
        return false;
    }
    frame_out = box;
    return true;
}

bool supports_disable(Boopsi& bo, Exec& exec, Bus& b, u32 image) {
    if (image == 0 || !bo.is_object(image)) {
        return false;
    }
    const u32 storage = exec.alloc_mem(4, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (storage == 0) {
        return false;
    }
    const bool found = bo.get_attr(ndk::IA_SupportsDisable, image, storage) != 0;
    const u32 value = found ? b.r32(storage) : 0;
    exec.free_mem(storage, 4);
    return found && value != 0;
}

// A gadget render's RastPort from the GadgetInfo, its pens, draw mode and
// pen position put back when the render ends.
class GadgetPortKeeper {
public:
    GadgetPortKeeper(Bus& b, Graphics& gfx, u32 rp)
        : b_(b), gfx_(gfx), rp_(rp), fg_(b.r8(rp + ndk::rp_FgPen)),
          bg_(b.r8(rp + ndk::rp_BgPen)), mode_(b.r8(rp + ndk::rp_DrawMode)),
          x_(b.r16(rp + ndk::rp_cp_x)), y_(b.r16(rp + ndk::rp_cp_y)) {}

    ~GadgetPortKeeper() {
        gfx_.set_pens(rp_, fg_, bg_, mode_);
        b_.w16(rp_ + ndk::rp_cp_x, x_);
        b_.w16(rp_ + ndk::rp_cp_y, y_);
    }

    GadgetPortKeeper(const GadgetPortKeeper&) = delete;
    GadgetPortKeeper& operator=(const GadgetPortKeeper&) = delete;

private:
    Bus& b_;
    Graphics& gfx_;
    u32 rp_;
    u32 fg_;
    u32 bg_;
    u32 mode_;
    u32 x_;
    u32 y_;
};

}

u32 Intuition::frbutton_class(void* ctx, u32 cl, u32 object, u32 msg) {
    return static_cast<Intuition*>(ctx)->frbutton_dispatch(cl, object, msg);
}

// frbuttonclass: buttongclass with a frame image at the gadget's box and a
// label centred in it: GA_Text, an IntuiText chain or a label image.
u32 Intuition::frbutton_dispatch(u32 cl, u32 object, u32 msg) {
    Bus b(*machine_);
    const u32 method = b.r32(msg);
    if (!b.ok()) {
        return 0;
    }
    const u32 offset = b.r16(cl + ndk::cl_InstOffset);
    const auto frame_of = [&](u32 gadget) {
        const u32 flags = b.r16(gadget + ndk::gg_Flags);
        return (flags & ndk::GFLG_GADGIMAGE) != 0 ? b.r32(gadget + ndk::gg_GadgetRender) : 0;
    };
    switch (method) {
    case ndk::OM_NEW: {
        const u32 made = boopsi_.call_super(cl, object, msg);
        if (made == 0) {
            return 0;
        }
        const FrButtonTags seen = read_frbutton_tags(b, b.r32(msg + 4));
        const u32 data = made + offset;
        b.w32(data + frb_DrawInfo, seen.draw_info);
        const i32 asked_width = static_cast<i16>(b.r16(made + ndk::gg_Width));
        const i32 asked_height = static_cast<i16>(b.r16(made + ndk::gg_Height));
        LabelBox contents;
        const bool labelled = label_box(*graphics_, b, made, seen.draw_info, contents);
        LabelBox frame;
        i32 width = 80;
        i32 height = 40;
        i32 label_x = 0;
        i32 label_y = 0;
        const u32 frame_image = frame_of(made);
        if (labelled &&
            frame_box(boopsi_, *exec_, b, frame_image, contents, false, 0, 0, frame)) {
            width = frame.width;
            height = frame.height;
            label_x = -frame.left;
            label_y = -frame.top;
            if (seen.width || seen.height) {
                LabelBox specified;
                if (frame_box(boopsi_, *exec_, b, frame_image, contents, true, asked_width,
                              asked_height, specified)) {
                    label_x = -specified.left;
                    label_y = -specified.top;
                }
            }
        } else if (labelled) {
            label_x = (width - contents.width) / 2 - contents.left;
            label_y = (height - contents.height) / 2 - contents.top;
        }
        b.w16(made + ndk::gg_Width, width);
        b.w16(made + ndk::gg_Height, height);
        b.w16(data + frb_LabelX, label_x);
        b.w16(data + frb_LabelY, label_y);
        return b.ok() ? made : 0;
    }
    case ndk::OM_SET:
    case ndk::OM_UPDATE: {
        const u32 result = boopsi_.call_super(cl, object, msg);
        const FrButtonTags seen = read_frbutton_tags(b, b.r32(msg + 4));
        const u32 data = object + offset;
        if (seen.has_draw_info) {
            b.w32(data + frb_DrawInfo, seen.draw_info);
        }
        if (seen.width || seen.height) {
            const u32 info = b.r32(msg + 8);
            u32 draw_info = info != 0 ? b.r32(info + ndk::gi_DrInfo) : 0;
            if (draw_info == 0) {
                draw_info = seen.has_draw_info ? seen.draw_info : b.r32(data + frb_DrawInfo);
            }
            LabelBox contents;
            if (label_box(*graphics_, b, object, draw_info, contents)) {
                const i32 width = static_cast<i16>(b.r16(object + ndk::gg_Width));
                const i32 height = static_cast<i16>(b.r16(object + ndk::gg_Height));
                LabelBox frame;
                if (frame_box(boopsi_, *exec_, b, frame_of(object), contents, true, width, height,
                              frame)) {
                    b.w16(data + frb_LabelX, -frame.left);
                    b.w16(data + frb_LabelY, -frame.top);
                } else {
                    b.w16(data + frb_LabelX,
                          (width - contents.width) / 2 - contents.left);
                    b.w16(data + frb_LabelY,
                          (height - contents.height) / 2 - contents.top);
                }
            }
        }
        return result;
    }
    case ndk::GM_HITTEST: {
        const u32 frame = frame_of(object);
        if (frame == 0 || !boopsi_.is_object(frame)) {
            return boopsi_.call_super(cl, object, msg);
        }
        const i32 x = static_cast<i16>(b.r16(msg + 8)) -
                      static_cast<i16>(b.r16(frame + image::LeftEdge));
        const i32 y = static_cast<i16>(b.r16(msg + 10)) -
                      static_cast<i16>(b.r16(frame + image::TopEdge));
        const u32 test[] = {ndk::IM_HITFRAME, pack_point(x, y)};
        return boopsi_.send(boopsi_.class_of(frame), frame, test, 2) != 0
                   ? ndk::GMR_GADGETHIT
                   : 0;
    }
    case ndk::GM_RENDER: {
        const u32 info = b.r32(msg + 4);
        const u32 rp = b.r32(msg + 8);
        const u32 flags = b.r16(object + ndk::gg_Flags);
        const WindowView w = gadget_info_view(b, info);
        const Rect box = resolve_gadget_box(b, w, object);
        if (!w.ok || rp == 0 || box.x1 < box.x0 || box.y1 < box.y0) {
            return 0;
        }
        const u32 data = object + offset;
        u32 draw_info = info != 0 ? b.r32(info + ndk::gi_DrInfo) : 0;
        if (draw_info == 0) {
            draw_info = b.r32(data + frb_DrawInfo);
        }
        const bool selected = (flags & ndk::GFLG_SELECTED) != 0;
        const bool disabled = (flags & ndk::GFLG_DISABLED) != 0;
        const u32 frame = frame_of(object);
        u32 state = selected ? ndk::IDS_SELECTED : ndk::IDS_NORMAL;
        if (disabled && supports_disable(boopsi_, *exec_, b, frame)) {
            state = selected ? kSelectedDisabled : ndk::IDS_DISABLED;
        }
        const i32 width = box.x1 - box.x0 + 1;
        const i32 height = box.y1 - box.y0 + 1;
        const GadgetPortKeeper keeper(b, *graphics_, rp);
        if (frame != 0) {
            if (boopsi_.is_object(frame)) {
                const u32 frame_msg[] = {ndk::IM_DRAWFRAME, rp, pack_point(box.x0, box.y0),
                                         state, draw_info, pack_point(width, height)};
                boopsi_.send(boopsi_.class_of(frame), frame, frame_msg, 6);
            } else {
                draw_image_state(rp, frame, box.x0, box.y0, state, draw_info);
            }
        }
        const u32 label = b.r32(object + ndk::gg_GadgetText);
        if (label != 0) {
            const i32 x = box.x0 + static_cast<i16>(b.r16(data + frb_LabelX));
            const i32 y = box.y0 + static_cast<i16>(b.r16(data + frb_LabelY));
            if ((flags & ndk::GFLG_LABELIMAGE) != 0) {
                const u32 label_state = selected ? ndk::IDS_SELECTED : ndk::IDS_NORMAL;
                draw_image_state(rp, label, x, y, label_state, draw_info);
            } else {
                u16 pens[sysimage::kPenCount];
                sysimage::read_pens(b, draw_info, pens);
                const u32 pen =
                    pens[state == ndk::IDS_SELECTED ? sysimage::FillTextPen : sysimage::TextPen];
                const u32 font = label_font(*graphics_, b, draw_info);
                raster::TextStyle style;
                style.spacing = static_cast<i16>(b.r16(rp + ndk::rp_TxSpacing));
                style.algo = b.r8(rp + ndk::rp_AlgoStyle);
                if ((flags & ndk::GFLG_LABELSTRING) != 0) {
                    u8 buffer[kItMaxChars];
                    const u32 chars = read_string(b, label, buffer);
                    if (chars != 0) {
                        graphics_->set_pens(rp, pen, 0, ndk::JAM1);
                        graphics_->move(rp, x, y);
                        graphics_->styled_text_in(rp, font, style, buffer, chars);
                    }
                } else {
                    IntuitionNatives::itext_chain(*this, b, rp, label, x, y, style, pen, font);
                }
            }
        }
        return 0;
    }
    default:
        return boopsi_.call_super(cl, object, msg);
    }
}

u32 Intuition::set_prop_attrs(Bus& b, u32 data, u32 tags) {
    const u32 info = data + prop_Info;
    u32 pflags = b.r16(info + ndk::pi_Flags);
    u32 state = b.r32(data + prop_State);
    // What the knob shows and counts, to tell what the tags changed.
    constexpr u32 kWatched[] = {ndk::pi_Flags, ndk::pi_HorizPot, ndk::pi_VertPot,
                                ndk::pi_HorizBody, ndk::pi_VertBody};
    u32 before[5];
    for (u32 i = 0; i < 5; ++i) {
        before[i] = b.r16(info + kWatched[i]);
    }
    const u32 before_top = b.r32(data + prop_Top);
    const u32 before_total = b.r32(data + prop_Total);
    const u32 before_visible = b.r32(data + prop_Visible);
    bool counts = false;
    u32 budget = tags::kMaxTagItems;
    u32 at = tags;
    for (;;) {
        const u32 item = tags::next(b, at, budget);
        if (item == 0) {
            break;
        }
        const u32 value = b.r32(item + 4);
        switch (b.r32(item)) {
        case ndk::PGA_Freedom:
            pflags = (pflags & ~(ndk::FREEHORIZ | ndk::FREEVERT)) |
                     (value & (ndk::FREEHORIZ | ndk::FREEVERT));
            break;
        case ndk::PGA_Borderless:
            pflags = value != 0 ? pflags | ndk::PROPBORDERLESS : pflags & ~ndk::PROPBORDERLESS;
            break;
        case ndk::PGA_NewLook:
            pflags = value != 0 ? pflags | ndk::PROPNEWLOOK : pflags & ~ndk::PROPNEWLOOK;
            break;
        case ndk::PGA_HorizPot:
            b.w16(info + ndk::pi_HorizPot, value);
            break;
        case ndk::PGA_HorizBody:
            b.w16(info + ndk::pi_HorizBody, value);
            break;
        case ndk::PGA_VertPot:
            b.w16(info + ndk::pi_VertPot, value);
            break;
        case ndk::PGA_VertBody:
            b.w16(info + ndk::pi_VertBody, value);
            break;
        case ndk::PGA_Total:
            b.w32(data + prop_Total, value);
            counts = true;
            break;
        case ndk::PGA_Visible:
            b.w32(data + prop_Visible, value);
            counts = true;
            break;
        case ndk::PGA_Top:
            b.w32(data + prop_Top, value);
            counts = true;
            break;
        default:
            break;
        }
        if (!b.ok()) {
            return 0;
        }
    }
    b.w16(info + ndk::pi_Flags, pflags);
    if (counts) {
        state |= kPropCounts;
        const u32 total = b.r32(data + prop_Total);
        const u32 visible = b.r32(data + prop_Visible);
        const u32 range = total > visible ? total - visible : 0;
        // PGA_Top is a signed count: above the first line is the first.
        const i32 asked = static_cast<i32>(b.r32(data + prop_Top));
        const u32 top = asked < 0 ? 0 : std::min(static_cast<u32>(asked), range);
        b.w32(data + prop_Top, top);
        const bool horizontal = (pflags & ndk::FREEHORIZ) != 0;
        b.w16(info + (horizontal ? ndk::pi_HorizPot : ndk::pi_VertPot),
              prop_pot(total, visible, top));
        b.w16(info + (horizontal ? ndk::pi_HorizBody : ndk::pi_VertBody),
              prop_body(total, visible));
    }
    b.w32(data + prop_State, state);
    u32 changed = 0;
    for (u32 i = 0; i < 5; ++i) {
        changed += b.r16(info + kWatched[i]) != before[i] ? 1 : 0;
    }
    changed += b.r32(data + prop_Top) != before_top ? 1 : 0;
    changed += b.r32(data + prop_Total) != before_total ? 1 : 0;
    changed += b.r32(data + prop_Visible) != before_visible ? 1 : 0;
    return changed;
}

void Intuition::prop_top_from_pots(Bus& b, u32 data) {
    if ((b.r32(data + prop_State) & kPropCounts) == 0) {
        return;
    }
    const u32 info = data + prop_Info;
    const bool horizontal = (b.r16(info + ndk::pi_Flags) & ndk::FREEHORIZ) != 0;
    const u32 pot = b.r16(info + (horizontal ? ndk::pi_HorizPot : ndk::pi_VertPot));
    b.w32(data + prop_Top,
          prop_top(b.r32(data + prop_Total), b.r32(data + prop_Visible), pot));
}

// With PGA_Total given, the targets hear PGA_Top; otherwise the pot of
// the way the knob moves.
void Intuition::notify_prop(Bus& b, u32 gadget, u32 data, u32 info, bool interim) {
    const u32 pinfo = data + prop_Info;
    const bool horizontal = (b.r16(pinfo + ndk::pi_Flags) & ndk::FREEHORIZ) != 0;
    u32 pairs[2];
    if ((b.r32(data + prop_State) & kPropCounts) != 0) {
        pairs[0] = ndk::PGA_Top;
        pairs[1] = b.r32(data + prop_Top);
    } else {
        pairs[0] = horizontal ? ndk::PGA_HorizPot : ndk::PGA_VertPot;
        pairs[1] = b.r16(pinfo + (horizontal ? ndk::pi_HorizPot : ndk::pi_VertPot));
    }
    if (b.ok()) {
        boopsi_.notify_attrs(gadget, pairs, 1, info, interim ? ndk::OPUF_INTERIM : 0);
    }
}

bool Intuition::page_prop(Bus& b, u32 gadget, u32 data, u32 info, i32 wx, i32 wy) {
    const WindowView w = gadget_info_view(b, info);
    if (!w.ok) {
        return false;
    }
    const PropGeometry g = load_prop_geometry(b, w, gadget);
    if (!g.ok) {
        return false;
    }
    // Which way the point lies from the knob, along the way it moves.
    const bool horizontal = (g.pflags & ndk::FREEHORIZ) != 0;
    const bool has_knob = g.knob.x0 <= g.knob.x1 && g.knob.y0 <= g.knob.y1;
    const i32 at = horizontal ? wx : wy;
    const i32 low = horizontal ? g.knob.x0 : g.knob.y0;
    const i32 high = horizontal ? g.knob.x1 : g.knob.y1;
    const i32 step = !has_knob ? 0 : (at < low ? -1 : (at > high ? 1 : 0));
    if (step == 0 || (g.pflags & (ndk::FREEHORIZ | ndk::FREEVERT)) == 0) {
        return false;
    }
    const u32 pot_at = g.pi + (horizontal ? ndk::pi_HorizPot : ndk::pi_VertPot);
    const u32 pot = horizontal ? g.hpot : g.vpot;
    u32 moved = pot;
    if ((b.r32(data + prop_State) & kPropCounts) != 0) {
        // A page is PGA_Visible lines.
        const u32 total = b.r32(data + prop_Total);
        const u32 visible = b.r32(data + prop_Visible);
        const u32 range = total > visible ? total - visible : 0;
        const u32 top = b.r32(data + prop_Top);
        const u32 next = step < 0 ? (top > visible ? top - visible : 0)
                                  : std::min<u32>(top + visible, range);
        if (next == top) {
            return false;
        }
        b.w32(data + prop_Top, next);
        moved = prop_pot(total, visible, next);
    } else {
        const u32 body = horizontal ? g.hbody : g.vbody;
        moved = step < 0 ? (pot > body ? pot - body : 0)
                         : std::min<u32>(pot + body, ndk::MAXPOT);
        if (moved == pot) {
            return false;
        }
    }
    b.w16(pot_at, moved);
    render_gadget(b, gadget, info, ndk::GREDRAW_UPDATE);
    notify_prop(b, gadget, data, info, true);
    return true;
}

// propgclass: a prop gadget of Intuition's own kind, drawn and moved as
// one, whose PropInfo is its instance data. PGA_Total, PGA_Visible and
// PGA_Top set the knob as a count of lines; moving it tells the targets
// its new place, as interim changes while it moves and finally when let
// go. A press in the container beside the knob moves it a page, and again
// with each timer event while held.
u32 Intuition::prop_dispatch(u32 cl, u32 object, u32 msg) {
    Bus b(*machine_);
    const u32 method = b.r32(msg);
    if (!b.ok()) {
        return 0;
    }
    const u32 data = object + b.r16(cl + ndk::cl_InstOffset);
    const u32 pinfo = data + prop_Info;
    const auto window_of = [&](u32 info) {
        return gadget_info_view(b, info);
    };
    const auto finish = [&](u32 info) {
        const u32 state = b.r32(data + prop_State);
        b.w32(data + prop_State, state & kPropCounts);
        b.w16(pinfo + ndk::pi_Flags, b.r16(pinfo + ndk::pi_Flags) & ~ndk::KNOBHIT);
        b.w16(object + ndk::gg_Flags, b.r16(object + ndk::gg_Flags) & ~ndk::GFLG_SELECTED);
        if ((state & kPropDragging) != 0) {
            render_gadget(b, object, info, ndk::GREDRAW_UPDATE);
        }
    };
    switch (method) {
    case ndk::OM_NEW: {
        const u32 made = boopsi_.call_super(cl, object, msg);
        if (made == 0) {
            return 0;
        }
        const u32 made_data = made + b.r16(cl + ndk::cl_InstOffset);
        const u32 made_info = made_data + prop_Info;
        b.w32(made + ndk::gg_SpecialInfo, made_info);
        b.w16(made_info + ndk::pi_Flags, ndk::AUTOKNOB | ndk::FREEVERT);
        b.w16(made_info + ndk::pi_HorizBody, ndk::MAXBODY);
        b.w16(made_info + ndk::pi_VertBody, ndk::MAXBODY);
        b.w32(made_data + prop_Visible, 1);
        set_prop_attrs(b, made_data, b.r32(msg + 4));
        return b.ok() ? made : 0;
    }
    case ndk::OM_SET:
    case ndk::OM_UPDATE: {
        const u32 result = boopsi_.call_super(cl, object, msg);
        const u32 changed = set_prop_attrs(b, data, b.r32(msg + 4));
        const u32 info = b.r32(msg + 8);
        if (changed != 0 && info != 0) {
            render_gadget(b, object, info, ndk::GREDRAW_UPDATE);
        }
        return result + changed;
    }
    case ndk::OM_GET: {
        const u32 attr = b.r32(msg + 4);
        const u32 storage = b.r32(msg + 8);
        u32 value = 0;
        switch (attr) {
        case ndk::PGA_Freedom:
            value = b.r16(pinfo + ndk::pi_Flags) & (ndk::FREEHORIZ | ndk::FREEVERT);
            break;
        case ndk::PGA_HorizPot:
            value = b.r16(pinfo + ndk::pi_HorizPot);
            break;
        case ndk::PGA_HorizBody:
            value = b.r16(pinfo + ndk::pi_HorizBody);
            break;
        case ndk::PGA_VertPot:
            value = b.r16(pinfo + ndk::pi_VertPot);
            break;
        case ndk::PGA_VertBody:
            value = b.r16(pinfo + ndk::pi_VertBody);
            break;
        case ndk::PGA_Total:
            value = b.r32(data + prop_Total);
            break;
        case ndk::PGA_Visible:
            value = b.r32(data + prop_Visible);
            break;
        case ndk::PGA_Top:
            value = b.r32(data + prop_Top);
            break;
        default:
            return boopsi_.call_super(cl, object, msg);
        }
        b.w32(storage, value);
        return b.ok() ? 1 : 0;
    }
    case ndk::GM_RENDER: {
        const u32 info = b.r32(msg + 4);
        WindowView w = window_of(info);
        const WindowRecord* rec = w.ok ? find_window_record(w.window) : nullptr;
        const ScreenRecord* srec = rec != nullptr ? find_screen_record(rec->screen) : nullptr;
        w.rp = b.r32(msg + 8);
        if (srec == nullptr || w.rp == 0) {
            return 0;
        }
        draw_prop_gadget(*graphics_, b, w, object,
                         screen_pens(b, srec->draw_info, pen_prefs_for(srec->depth)));
        return 0;
    }
    case ndk::GM_GOACTIVE: {
        const u32 info = b.r32(msg + 4);
        const WindowView w = window_of(info);
        if (b.r32(msg + gpi_IEvent) == 0 || !w.ok) {
            return ndk::GMR_NOREUSE;
        }
        const PropGeometry g = load_prop_geometry(b, w, object);
        if (!g.ok) {
            return ndk::GMR_NOREUSE;
        }
        i32 x = 0;
        i32 y = 0;
        input_point(b, msg, x, y);
        const i32 wx = g.box.x0 + x;
        const i32 wy = g.box.y0 + y;
        if (g.knob.x0 <= g.knob.x1 && g.knob.y0 <= g.knob.y1 && in_rect(g.knob, wx, wy)) {
            b.w16(pinfo + ndk::pi_Flags, g.pflags | ndk::KNOBHIT);
            b.w16(object + ndk::gg_Flags, b.r16(object + ndk::gg_Flags) | ndk::GFLG_SELECTED);
            b.w16(data + prop_GrabX, static_cast<u32>(wx - g.knob.x0));
            b.w16(data + prop_GrabY, static_cast<u32>(wy - g.knob.y0));
            b.w32(data + prop_State, (b.r32(data + prop_State) & kPropCounts) | kPropDragging);
            render_gadget(b, object, info, ndk::GREDRAW_UPDATE);
            return ndk::GMR_MEACTIVE;
        }
        b.w32(data + prop_State, (b.r32(data + prop_State) & kPropCounts) | kPropPaging);
        page_prop(b, object, data, info, wx, wy);
        return ndk::GMR_MEACTIVE;
    }
    case ndk::GM_HANDLEINPUT: {
        const u32 info = b.r32(msg + 4);
        const u32 event = b.r32(msg + gpi_IEvent);
        const u32 kind = b.r8(event + ie_Class);
        const u32 code = b.r16(event + ie_Code);
        const u32 state = b.r32(data + prop_State);
        const WindowView w = window_of(info);
        if (!b.ok() || !w.ok) {
            finish(info);
            return ndk::GMR_NOREUSE;
        }
        const PropGeometry g = load_prop_geometry(b, w, object);
        i32 x = 0;
        i32 y = 0;
        input_point(b, msg, x, y);
        const i32 wx = g.box.x0 + x;
        const i32 wy = g.box.y0 + y;
        if (kind == IECLASS_TIMER) {
            if ((state & kPropPaging) != 0 && in_rect(g.box, wx, wy) && !in_rect(g.knob, wx, wy)) {
                page_prop(b, object, data, info, wx, wy);
            }
            return ndk::GMR_MEACTIVE;
        }
        if (kind != IECLASS_RAWMOUSE) {
            return ndk::GMR_MEACTIVE;
        }
        if (code == IECODE_RBUTTON) {
            finish(info);
            return ndk::GMR_REUSE;
        }
        if ((state & kPropDragging) != 0 && g.ok) {
            u32 hpot = g.hpot;
            u32 vpot = g.vpot;
            if ((g.pflags & ndk::FREEHORIZ) != 0 && g.travel_x > 0) {
                const i32 grab = static_cast<i16>(b.r16(data + prop_GrabX));
                // A knob that has not moved keeps its pot, which a place
                // in pixels cannot give back exactly.
                if (wx - grab != g.knob.x0) {
                    hpot = pot_from_offset(wx - grab - g.inner.x0, g.travel_x);
                }
            }
            if ((g.pflags & ndk::FREEVERT) != 0 && g.travel_y > 0) {
                const i32 grab = static_cast<i16>(b.r16(data + prop_GrabY));
                // A knob that has not moved keeps its pot, which a place
                // in pixels cannot give back exactly.
                if (wy - grab != g.knob.y0) {
                    vpot = pot_from_offset(wy - grab - g.inner.y0, g.travel_y);
                }
            }
            if (hpot != g.hpot || vpot != g.vpot) {
                const u32 top = b.r32(data + prop_Top);
                b.w16(pinfo + ndk::pi_HorizPot, hpot);
                b.w16(pinfo + ndk::pi_VertPot, vpot);
                prop_top_from_pots(b, data);
                render_gadget(b, object, info, ndk::GREDRAW_UPDATE);
                // Counted in lines, the targets hear only of a new top line.
                if ((state & kPropCounts) == 0 || b.r32(data + prop_Top) != top) {
                    notify_prop(b, object, data, info, true);
                }
            }
        }
        if (code == (IECODE_LBUTTON | IECODE_UP_PREFIX)) {
            finish(info);
            notify_prop(b, object, data, info, false);
            b.w32(b.r32(msg + gpi_Termination), b.r32(data + prop_Top));
            return ndk::GMR_NOREUSE | ndk::GMR_VERIFY;
        }
        return ndk::GMR_MEACTIVE;
    }
    case ndk::GM_GOINACTIVE:
        finish(b.r32(msg + 4));
        return 0;
    default:
        return boopsi_.call_super(cl, object, msg);
    }
}

namespace {

// Whether the string info already holds the text at reads, cut to
// MaxChars - 1 bytes with a terminating zero; the cursor's place counts.
template <typename CharAt>
bool strg_text_differs(Bus& b, u32 data, CharAt reads) {
    const u32 info = data + strg_Info;
    const u32 buffer = b.r32(info + ndk::si_Buffer);
    if (buffer == 0) {
        return true;
    }
    const u32 max = b.r16(info + ndk::si_MaxChars);
    const u32 room = max > 0 ? max - 1 : 0;
    u32 length = 0;
    while (length < room && reads(length) != 0) {
        if (b.r8(buffer + length) != reads(length)) {
            return true;
        }
        ++length;
    }
    return b.r8(buffer + length) != 0 || b.r16(info + ndk::si_NumChars) != length ||
           b.r16(info + ndk::si_BufferPos) != 0 || b.r16(info + ndk::si_DispPos) != 0;
}

// Writes the text at reads into the buffer, at most MaxChars - 1 bytes,
// and puts the cursor back at its start.
template <typename CharAt>
void strg_store_text(Bus& b, u32 data, CharAt reads) {
    const u32 info = data + strg_Info;
    const u32 buffer = b.r32(info + ndk::si_Buffer);
    if (buffer == 0) {
        return;
    }
    const u32 max = b.r16(info + ndk::si_MaxChars);
    const u32 room = max > 0 ? max - 1 : 0;
    u32 length = 0;
    while (length < room && reads(length) != 0) {
        b.w8(buffer + length, reads(length));
        ++length;
    }
    b.w8(buffer + length, 0);
    b.w16(info + ndk::si_NumChars, length);
    b.w16(info + ndk::si_BufferPos, 0);
    b.w16(info + ndk::si_DispPos, 0);
}

}

void Intuition::assign_strg_buffer(Bus& b, u32 data, u32 field, u32 bytes_at, u32 owns,
                                   u32 value, bool allocate) {
    const u32 owned = b.r32(data + strg_Owned);
    const u32 old = b.r32(field);
    if ((owned & owns) != 0) {
        // The block it made, given back to it, stays its own.
        if (old == value) {
            return;
        }
        exec_->free_mem(old, b.r32(data + bytes_at));
        b.w32(data + strg_Owned, owned & ~owns);
    }
    if (value == 0 && allocate) {
        const u32 bytes = b.r16(data + strg_Info + ndk::si_MaxChars);
        const u32 memory = exec_->alloc_mem(bytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
        if (memory != 0) {
            b.w32(data + strg_Owned, b.r32(data + strg_Owned) | owns);
            b.w32(data + bytes_at, bytes);
        }
        value = memory;
    }
    b.w32(field, value);
}

void Intuition::free_strg_buffers(Bus& b, u32 data) {
    const u32 owned = b.r32(data + strg_Owned);
    if ((owned & kStrgOwnsBuffer) != 0) {
        exec_->free_mem(b.r32(data + strg_Info + ndk::si_Buffer), b.r32(data + strg_BufferBytes));
    }
    if ((owned & kStrgOwnsUndo) != 0) {
        exec_->free_mem(b.r32(data + strg_Info + ndk::si_UndoBuffer),
                        b.r32(data + strg_UndoBytes));
    }
    if ((owned & kStrgOwnsWork) != 0) {
        exec_->free_mem(b.r32(data + strg_Extend + ndk::sex_WorkBuffer),
                        b.r32(data + strg_WorkBytes));
    }
    b.w32(data + strg_Owned, 0);
}

// The string info and StringExtend from the STRINGA_ tags. MaxChars,
// Buffer, UndoBuffer and WorkBuffer are the initial sizes and blocks the
// class keeps, and only a new object has them; a change of text, value,
// position or look answers 1.
u32 Intuition::set_strg_attrs(Bus& b, u32 gadget, u32 data, u32 tags, bool initial) {
    const u32 info = data + strg_Info;
    const u32 extend = data + strg_Extend;
    bool changed = false;
    if (initial) {
        u32 budget = tags::kMaxTagItems;
        u32 at = tags;
        for (;;) {
            const u32 item = tags::next(b, at, budget);
            if (item == 0) {
                break;
            }
            const u32 tag = b.r32(item);
            const u32 value = b.r32(item + 4);
            if (tag == ndk::STRINGA_MaxChars) {
                const u32 max = value & 0xFFFF;
                b.w16(info + ndk::si_MaxChars, max != 0 ? max : 1);
            } else if (tag == ndk::STRINGA_Buffer) {
                assign_strg_buffer(b, data, info + ndk::si_Buffer, strg_BufferBytes,
                                   kStrgOwnsBuffer, value, false);
            } else if (tag == ndk::STRINGA_UndoBuffer) {
                assign_strg_buffer(b, data, info + ndk::si_UndoBuffer, strg_UndoBytes,
                                   kStrgOwnsUndo, value, false);
            } else if (tag == ndk::STRINGA_WorkBuffer) {
                assign_strg_buffer(b, data, extend + ndk::sex_WorkBuffer, strg_WorkBytes,
                                   kStrgOwnsWork, value, false);
            }
        }
        if (b.r32(info + ndk::si_Buffer) == 0) {
            assign_strg_buffer(b, data, info + ndk::si_Buffer, strg_BufferBytes,
                               kStrgOwnsBuffer, 0, true);
        }
        if (b.r32(info + ndk::si_UndoBuffer) == 0) {
            assign_strg_buffer(b, data, info + ndk::si_UndoBuffer, strg_UndoBytes,
                               kStrgOwnsUndo, 0, true);
        }
        if (b.r32(extend + ndk::sex_WorkBuffer) == 0) {
            assign_strg_buffer(b, data, extend + ndk::sex_WorkBuffer, strg_WorkBytes,
                               kStrgOwnsWork, 0, true);
        }
    }
    u32 budget = tags::kMaxTagItems;
    u32 at = tags;
    for (;;) {
        const u32 item = tags::next(b, at, budget);
        if (item == 0) {
            break;
        }
        const u32 tag = b.r32(item);
        const u32 value = b.r32(item + 4);
        switch (tag) {
        case ndk::STRINGA_MaxChars:
        case ndk::STRINGA_WorkBuffer:
            break;
        case ndk::STRINGA_Buffer:
            if (!initial) {
                const u32 old = b.r32(info + ndk::si_Buffer);
                assign_strg_buffer(b, data, info + ndk::si_Buffer, strg_BufferBytes,
                                   kStrgOwnsBuffer, value, true);
                changed |= b.r32(info + ndk::si_Buffer) != old;
            }
            strg_count_text(b, info);
            break;
        case ndk::STRINGA_UndoBuffer:
            if (!initial) {
                const u32 old = b.r32(info + ndk::si_UndoBuffer);
                assign_strg_buffer(b, data, info + ndk::si_UndoBuffer, strg_UndoBytes,
                                   kStrgOwnsUndo, value, true);
                changed |= b.r32(info + ndk::si_UndoBuffer) != old;
            }
            break;
        case ndk::STRINGA_BufferPos: {
            const u32 pos = std::min(value, static_cast<u32>(b.r16(info + ndk::si_NumChars)));
            changed |= b.r16(info + ndk::si_BufferPos) != pos;
            b.w16(info + ndk::si_BufferPos, pos);
            break;
        }
        case ndk::STRINGA_DispPos: {
            const u32 pos = std::min(value, static_cast<u32>(b.r16(info + ndk::si_NumChars)));
            changed |= b.r16(info + ndk::si_DispPos) != pos;
            b.w16(info + ndk::si_DispPos, pos);
            break;
        }
        case ndk::STRINGA_AltKeyMap: {
            changed |= b.r32(info + ndk::si_AltKeyMap) != value;
            b.w32(info + ndk::si_AltKeyMap, value);
            const u32 activation = b.r16(gadget + ndk::gg_Activation);
            changed |= ((activation & ndk::GACT_ALTKEYMAP) != 0) != (value != 0);
            b.w16(gadget + ndk::gg_Activation,
                  value != 0 ? activation | ndk::GACT_ALTKEYMAP
                             : activation & ~ndk::GACT_ALTKEYMAP);
            break;
        }
        case ndk::STRINGA_Font:
            changed |= b.r32(extend + ndk::sex_Font) != value;
            b.w32(extend + ndk::sex_Font, value);
            break;
        case ndk::STRINGA_Pens:
        case ndk::STRINGA_ActivePens: {
            // The text pen is the low byte. The background pen is the next
            // byte, as the StringExtend keeps them, or the upper word, as
            // ReAction's string gadget packs them.
            const u32 at = tag == ndk::STRINGA_Pens ? ndk::sex_Pens : ndk::sex_ActivePens;
            const u32 text = value & 0xFF;
            const u32 back = (value & 0xFF00) != 0 ? (value >> 8) & 0xFF : (value >> 16) & 0xFF;
            changed |= b.r8(extend + at) != text || b.r8(extend + at + 1) != back;
            b.w8(extend + at, text);
            b.w8(extend + at + 1, back);
            b.w32(data + strg_State,
                  b.r32(data + strg_State) |
                      (tag == ndk::STRINGA_Pens ? kStrgPens : kStrgActivePens));
            break;
        }
        case ndk::STRINGA_EditHook:
            changed |= b.r32(extend + ndk::sex_EditHook) != value;
            b.w32(extend + ndk::sex_EditHook, value);
            break;
        case ndk::STRINGA_EditModes:
            changed |= b.r32(extend + ndk::sex_InitialModes) != value;
            b.w32(extend + ndk::sex_InitialModes, value);
            break;
        case ndk::STRINGA_ReplaceMode:
        case ndk::STRINGA_FixedFieldMode:
        case ndk::STRINGA_NoFilterMode: {
            const u32 bit = tag == ndk::STRINGA_ReplaceMode     ? ndk::SGM_REPLACE
                            : tag == ndk::STRINGA_FixedFieldMode ? ndk::SGM_FIXEDFIELD
                                                                 : ndk::SGM_NOFILTER;
            const u32 modes = b.r32(extend + ndk::sex_InitialModes);
            const u32 next = value != 0 ? modes | bit : modes & ~bit;
            changed |= modes != next;
            b.w32(extend + ndk::sex_InitialModes, next);
            break;
        }
        case ndk::STRINGA_Justification: {
            constexpr u32 kSide = ndk::GACT_STRINGCENTER | ndk::GACT_STRINGRIGHT;
            const u32 activation = b.r16(gadget + ndk::gg_Activation);
            const u32 next = (activation & ~kSide) | (value & kSide);
            changed |= activation != next;
            b.w16(gadget + ndk::gg_Activation, next);
            break;
        }
        case ndk::STRINGA_ExitHelp: {
            const u32 modes = b.r32(extend + ndk::sex_InitialModes);
            const u32 next = value != 0 ? modes | ndk::SGM_EXITHELP
                                        : modes & ~ndk::SGM_EXITHELP;
            changed |= modes != next;
            b.w32(extend + ndk::sex_InitialModes, next);
            break;
        }
        case ndk::STRINGA_TextVal: {
            const auto reads = [&](u32 i) { return value != 0 ? b.r8(value + i) : 0u; };
            if (strg_text_differs(b, data, reads)) {
                changed = true;
                strg_store_text(b, data, reads);
            }
            break;
        }
        case ndk::STRINGA_LongVal: {
            const i32 number = static_cast<i32>(value);
            u8 digits[12] = {};
            u32 length = 0;
            u64 magnitude = number < 0 ? static_cast<u64>(-static_cast<i64>(number))
                                       : static_cast<u64>(number);
            do {
                digits[length++] = static_cast<u8>('0' + magnitude % 10);
                magnitude /= 10;
            } while (magnitude != 0);
            if (number < 0) {
                digits[length++] = '-';
            }
            u8 text[12] = {};
            for (u32 i = 0; i < length; ++i) {
                text[i] = digits[length - 1 - i];
            }
            const auto reads = [&](u32 i) { return i < length ? text[i] : u8{0}; };
            changed |= b.r32(info + ndk::si_LongInt) != value;
            changed |= (b.r16(gadget + ndk::gg_Activation) & ndk::GACT_LONGINT) == 0;
            b.w32(info + ndk::si_LongInt, value);
            b.w16(gadget + ndk::gg_Activation,
                  b.r16(gadget + ndk::gg_Activation) | ndk::GACT_LONGINT);
            if (strg_text_differs(b, data, reads)) {
                changed = true;
                strg_store_text(b, data, reads);
            }
            break;
        }
        default:
            break;
        }
    }
    return b.ok() && changed ? 1 : 0;
}

// strgclass: Intuition's string gadget class. Its StringInfo and
// StringExtend are the object's instance data, and the STRINGA_
// attributes set its text, position and look. It draws and edits its text
// as a string gadget of the old kind does.
u32 Intuition::strg_dispatch(u32 cl, u32 object, u32 msg) {
    Bus b(*machine_);
    const u32 method = b.r32(msg);
    if (!b.ok()) {
        return 0;
    }
    const u32 data = object + b.r16(cl + ndk::cl_InstOffset);
    const u32 info = data + strg_Info;
    switch (method) {
    case ndk::OM_NEW: {
        const u32 made = boopsi_.call_super(cl, object, msg);
        if (made == 0) {
            return 0;
        }
        const u32 tags = b.r32(msg + 4);
        const u32 made_data = made + b.r16(cl + ndk::cl_InstOffset);
        const u32 made_info = made_data + strg_Info;
        b.w32(made + ndk::gg_SpecialInfo, made_info);
        b.w32(made_info + ndk::si_Extension, made_data + strg_Extend);
        b.w16(made + ndk::gg_Activation,
              b.r16(made + ndk::gg_Activation) | ndk::GACT_STRINGEXTEND);
        b.w16(made_info + ndk::si_MaxChars,
              tags::find(b, ndk::STRINGA_LongVal, tags) != 0 ? kStrgLongMaxChars
                                                            : kStrgDefaultMaxChars);
        set_strg_attrs(b, made, made_data, tags, true);
        if (!b.ok() || b.r32(made_info + ndk::si_Buffer) == 0 ||
            b.r32(made_info + ndk::si_UndoBuffer) == 0 ||
            b.r32(made_data + strg_Extend + ndk::sex_WorkBuffer) == 0) {
            free_strg_buffers(b, made_data);
            const u32 dispose[] = {ndk::OM_DISPOSE};
            boopsi_.send(cl, made, dispose, 1);
            return 0;
        }
        return made;
    }
    case ndk::OM_SET:
    case ndk::OM_UPDATE: {
        const u32 result = boopsi_.call_super(cl, object, msg);
        const u32 changed = set_strg_attrs(b, object, data, b.r32(msg + 4), false);
        const u32 render_info = b.r32(msg + 8);
        if (changed != 0 && render_info != 0) {
            render_gadget(b, object, render_info, ndk::GREDRAW_UPDATE);
        }
        return result + changed;
    }
    case ndk::OM_GET: {
        const u32 attr = b.r32(msg + 4);
        const u32 storage = b.r32(msg + 8);
        if (attr == ndk::STRINGA_TextVal) {
            b.w32(storage, b.r32(info + ndk::si_Buffer));
            return b.ok() ? 1 : 0;
        }
        if (attr == ndk::STRINGA_LongVal) {
            b.w32(storage, b.r32(info + ndk::si_LongInt));
            return b.ok() ? 1 : 0;
        }
        return boopsi_.call_super(cl, object, msg);
    }
    case ndk::OM_DISPOSE:
        free_strg_buffers(b, data);
        return boopsi_.call_super(cl, object, msg);
    case ndk::GM_RENDER:
        strg_count_text(b, info);
        strg_render(b, object, data, b.r32(msg + 4), b.r32(msg + 8));
        return 0;
    case ndk::GM_HITTEST: {
        const i32 x = static_cast<i16>(b.r16(msg + 8));
        const i32 y = static_cast<i16>(b.r16(msg + 10));
        const Rect box = strg_box(b, object, b.r32(msg + 4));
        return x >= 0 && y >= 0 && x <= box.x1 - box.x0 && y <= box.y1 - box.y0
                   ? ndk::GMR_GADGETHIT
                   : 0;
    }
    case ndk::GM_GOACTIVE:
        return strg_go_active(b, object, data, msg);
    case ndk::GM_HANDLEINPUT:
        return strg_handle_input(b, object, data, msg);
    case ndk::GM_GOINACTIVE:
        strg_go_inactive(b, object, data, b.r32(msg + 4));
        return 0;
    default:
        return boopsi_.call_super(cl, object, msg);
    }
}

// Ends the active gadget without the user: GM_GOINACTIVE with the abort
// flag while its window is open and no method to it runs, else it is only
// let go.
void Intuition::abort_custom_gadget() {
    const ActiveCustom c = custom_;
    if (c.gadget == 0) {
        return;
    }
    if (custom_calls_ == 0 && window_open(c.window)) {
        const u32 msg[] = {ndk::GM_GOINACTIVE, c.info, 1};
        send_custom(c, msg, 3);
    }
    if (custom_.gadget == c.gadget && custom_.info == c.info) {
        drop_custom_gadget();
    }
}

// A strgclass gadget let go without GM_GOINACTIVE is no longer edited, so
// that it draws no cursor when it is shown again.
void Intuition::forget_strg_editing(u32 gadget) {
    if (gadget == 0 || strg_class_ == 0 || machine_ == nullptr || !boopsi_.is_object(gadget)) {
        return;
    }
    Bus b(*machine_);
    u32 cl = boopsi_.class_of(gadget);
    for (u32 step = 0; step < 16 && cl != 0 && b.ok(); ++step) {
        if (cl == strg_class_) {
            const u32 data = gadget + b.r16(cl + ndk::cl_InstOffset);
            const u32 state = b.r32(data + strg_State);
            if (b.ok()) {
                b.w32(data + strg_State, state & ~(kStrgEditing | kStrgKept));
                b.w16(gadget + ndk::gg_Flags,
                      b.r16(gadget + ndk::gg_Flags) & ~ndk::GFLG_SELECTED);
            }
            return;
        }
        cl = b.r32(cl + ndk::cl_Super);
    }
}

void Intuition::drop_custom_gadget() {
    forget_strg_editing(custom_.gadget);
    if (custom_calls_ != 0) {
        if (custom_.gadget != 0) {
            custom_stale_.push_back(custom_);
        }
        custom_ = ActiveCustom{};
        wake_held_waiters();
        return;
    }
    if (custom_.info != 0) {
        free_gadget_info(custom_.info);
    }
    if (custom_.event != 0 && exec_ != nullptr) {
        exec_->free_mem(custom_.event, kEventBytes + 4);
    }
    custom_ = ActiveCustom{};
    wake_held_waiters();
}

u32 Intuition::send_custom(const ActiveCustom& c, const u32* msg, u32 count) {
    if (custom_calls_ == 0 && exec_ != nullptr) {
        custom_task_ = exec_->this_task();
    }
    ++custom_calls_;
    const u32 result = boopsi_.send(boopsi_.custom_dispatcher(c.gadget), c.gadget, msg, count);
    --custom_calls_;
    if (custom_calls_ == 0) {
        custom_task_ = 0;
        if (!custom_stale_.empty()) {
            std::vector<ActiveCustom> done;
            done.swap(custom_stale_);
            for (const ActiveCustom& stale : done) {
                free_gadget_info(stale.info);
                if (stale.event != 0 && exec_ != nullptr) {
                    exec_->free_mem(stale.event, kEventBytes + 4);
                }
            }
        }
    }
    return result;
}

}
