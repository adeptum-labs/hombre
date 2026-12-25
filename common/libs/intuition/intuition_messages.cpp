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

namespace hombre {

using namespace intuition_detail;

void Intuition::reply_message(void* ctx, u32 message) {
    static_cast<Intuition*>(ctx)->free_tracked_message(message);
}

bool Intuition::is_tracked_message(u32 message) const {
    if (machine_ == nullptr) {
        return false;
    }
    const u32 addr = native::guest_address(*machine_, message);
    if (addr == 0) {
        return false;
    }
    return std::any_of(messages_.begin(), messages_.end(),
                       [&](const TrackedMessage& tracked) { return tracked.message == addr; });
}

void Intuition::free_tracked_message(u32 message) {
    if (exec_ == nullptr || machine_ == nullptr) {
        return;
    }
    const u32 addr = native::guest_address(*machine_, message);
    if (addr == 0) {
        return;
    }
    const auto tracked =
        std::find_if(messages_.begin(), messages_.end(),
                     [&](const TrackedMessage& entry) { return entry.message == addr; });
    if (tracked == messages_.end()) {
        return;
    }
    // It leaves the list before its attributes are freed: a patch on
    // FreeMem may run code that posts or frees other messages.
    const TrackedMessage entry = *tracked;
    messages_.erase(tracked);
    free_message_update(entry);
    Bus b(*machine_);
    const u32 idcmp_class = b.r32(addr + ndk::im_Class);
    const u32 window = b.r32(addr + ndk::im_IDCMPWindow);
    if (b.ok() && idcmp_class == ndk::IDCMP_NEWSIZE && window != 0) {
        WindowRecord* rec = find_window_record(window);
        if (rec != nullptr) {
            rec->newsize_pending = false;
            // A size reached while this NEWSIZE waited for its
            // reply is reported now that the window takes one again.
            if (drag_ == Drag::None || drag_window_ != window) {
                post_newsize(*rec);
            }
        }
    }
    exec_->free_mem(addr, ndk::IntuiMessage_SIZEOF);
}

void Intuition::free_message_update(const TrackedMessage& tracked) {
    if (tracked.update != 0) {
        exec_->free_mem(tracked.update, tracked.update_bytes);
    }
}

void Intuition::notify_idcmp_update(void* ctx, u32 window, const u32* tags, u32 count,
                                    u32 flags, u16 code) {
    (void)flags;
    static_cast<Intuition*>(ctx)->post_idcmp_update(window, tags, count, code);
}

// Puts a copy of the notification's attributes in guest memory as the
// IAddress of the window's IDCMP_IDCMPUPDATE, which frees it with the
// message; a message the window asks for but cannot get frees it at once.
// The message's Code is code.
void Intuition::post_idcmp_update(u32 window, const u32* tags, u32 count, u16 code) {
    if (exec_ == nullptr || machine_ == nullptr) {
        return;
    }
    const u32 bytes = (count + 1) * ndk::ti_SIZEOF;
    const u32 list = exec_->alloc_mem(bytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (list == 0) {
        return;
    }
    Bus b(*machine_);
    for (u32 i = 0; i < count; ++i) {
        b.w32(list + i * ndk::ti_SIZEOF, tags[i * 2]);
        b.w32(list + i * ndk::ti_SIZEOF + ndk::ti_Data, tags[i * 2 + 1]);
    }
    b.w32(list + count * ndk::ti_SIZEOF, ndk::TAG_DONE);
    if (!b.ok() || !post_intuimessage(window, ndk::IDCMP_IDCMPUPDATE, code, list, bytes)) {
        exec_->free_mem(list, bytes);
    }
}

void Intuition::flush_window_messages(u32 port) {
    if (port == 0 || exec_ == nullptr) {
        return;
    }
    for (u32 i = 0; i < kMaxMessages; ++i) {
        const u32 msg = exec_->get_message(port);
        if (msg == 0) {
            break;
        }
        free_tracked_message(msg);
    }
}

void Intuition::remove_window_messages(u32 port, u32 window, u32 gadget) {
    if (port == 0 || window == 0 || exec_ == nullptr || machine_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    const u32 list = port + ndk::mp_MsgList;
    u32 node = b.r32(list + ndk::LH_HEAD);
    for (u32 step = 0; step < kMaxMessages * 32 && node != 0; ++step) {
        const u32 succ = b.r32(node + ndk::LN_SUCC);
        if (!b.ok() || succ == 0) {
            break;
        }
        if (is_tracked_message(node) && b.r32(node + ndk::im_IDCMPWindow) == window &&
            (gadget == 0 || b.r32(node + ndk::im_IAddress) == gadget)) {
            const u32 pred = b.r32(node + ndk::LN_PRED);
            if (!b.ok()) {
                break;
            }
            b.w32(pred + ndk::LN_SUCC, succ);
            b.w32(succ + ndk::LN_PRED, pred);
            if (!b.ok()) {
                break;
            }
            free_tracked_message(node);
        }
        node = succ;
    }
}

// The class of the input event a console hears of what IDCMP reports with
// idcmp_class; 0 for what it does not hear of.
static u8 console_event_class(u32 idcmp_class) {
    switch (idcmp_class) {
    case ndk::IDCMP_RAWKEY:
        return IECLASS_RAWKEY;
    case ndk::IDCMP_GADGETDOWN:
        return IECLASS_GADGETDOWN;
    case ndk::IDCMP_GADGETUP:
        return IECLASS_GADGETUP;
    case kIdcmpReqSet:
    case kIdcmpReqClear:
        return IECLASS_REQUESTER;
    case kIdcmpMenuPick:
        return IECLASS_MENULIST;
    case ndk::IDCMP_CLOSEWINDOW:
        return IECLASS_CLOSEWINDOW;
    case ndk::IDCMP_NEWSIZE:
        return IECLASS_SIZEWINDOW;
    case ndk::IDCMP_REFRESHWINDOW:
        return IECLASS_REFRESHWINDOW;
    case ndk::IDCMP_ACTIVEWINDOW:
        return IECLASS_ACTIVEWINDOW;
    case ndk::IDCMP_INACTIVEWINDOW:
        return IECLASS_INACTIVEWINDOW;
    case ndk::IDCMP_CHANGEWINDOW:
        return IECLASS_CHANGEWINDOW;
    default:
        return 0;
    }
}

bool Intuition::tell_console(const WindowRecord& rec, u32 idcmp_class, u16 code, u32 iaddress,
                             u16 qualifier) {
    const u8 event_class = console_event_class(idcmp_class);
    // IDCMP_VANILLAKEY takes the keys from the console as IDCMP_RAWKEY does.
    const u32 takes = idcmp_class == ndk::IDCMP_RAWKEY ? kKeyClasses : idcmp_class;
    if (rec.console_hook == nullptr || event_class == 0 ||
        (window_idcmp(rec.addr) & takes) != 0) {
        return false;
    }
    const u64 us = clock_ != nullptr ? clock_() : 0;
    ConsoleInput input;
    input.event_class = event_class;
    input.code = idcmp_class == kIdcmpReqSet ? IECODE_REQSET : code;
    input.qualifier = qualifier;
    input.address = idcmp_class == ndk::IDCMP_REFRESHWINDOW ? rec.addr : iaddress;
    input.seconds = static_cast<u32>(us / 1000000);
    input.micros = static_cast<u32>(us % 1000000);
    rec.console_hook(rec.console_ctx, rec.addr, input);
    return true;
}

bool Intuition::post_gadget_message(u32 window, u32 gadget) {
    // Of a class the window did not ask for, its console would hear.
    const u32 idcmp = window_idcmp(window);
    for (const u32 idcmp_class :
         {ndk::IDCMP_GADGETUP, ndk::IDCMP_GADGETDOWN, ndk::IDCMP_MOUSEMOVE}) {
        if ((idcmp & idcmp_class) != 0) {
            return post_intuimessage(window, idcmp_class, 0, gadget);
        }
    }
    return false;
}

bool Intuition::gadget_message_waiting(u32 window, u32 gadget) const {
    Bus b(*machine_);
    return std::any_of(messages_.begin(), messages_.end(), [&](const TrackedMessage& tracked) {
        return b.r32(tracked.message + ndk::im_IDCMPWindow) == window &&
               b.r32(tracked.message + ndk::im_IAddress) == gadget;
    });
}

void Intuition::drop_gadget_messages(u32 window, u32 gadget) {
    const WindowRecord* rec = window_open(window) ? find_window_record(window) : nullptr;
    if (rec != nullptr && gadget != 0) {
        remove_window_messages(rec->user_port, window, gadget);
    }
}

bool Intuition::post_intuimessage(u32 window, u32 idcmp_class, u16 code, u32 iaddress,
                                  u32 iaddress_bytes, u16 qualifier, bool unasked) {
    if (!window_open(window)) {
        return false;
    }
    const WindowRecord* rec = find_window_record(window);
    if (rec != nullptr && tell_console(*rec, idcmp_class, code, iaddress, qualifier)) {
        return true;
    }
    if (rec == nullptr || !display_shows(*display_, rec->screen) || rec->user_port == 0) {
        return false;
    }
    Bus b(*machine_);
    const u32 idcmp = b.r32(window + ndk::wd_IDCMPFlags);
    if (!b.ok() || ((idcmp & idcmp_class) == 0 && !unasked)) {
        return false;
    }
    if (messages_.size() >= kMaxMessages) {
        ++dropped_messages_;
        return false;
    }
    const u32 msg = exec_->alloc_mem(ndk::IntuiMessage_SIZEOF, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (msg == 0) {
        return false;
    }
    // A patch on AllocMem may have closed the window.
    rec = find_window_record(window);
    if (rec == nullptr || rec->user_port == 0) {
        exec_->free_mem(msg, ndk::IntuiMessage_SIZEOF);
        return false;
    }
    const u64 us = clock_ != nullptr ? clock_() : 0;
    const u32 seconds = static_cast<u32>(us / 1000000);
    const u32 micros = static_cast<u32>(us % 1000000);
    const ScreenPoint at = pointer_on(rec->screen);
    const i16 rel_x = static_cast<i16>(at.x - rec->left);
    const i16 rel_y = static_cast<i16>(at.y - rec->top);
    b.w32(msg + ndk::mn_ReplyPort, reply_port_);
    b.w16(msg + ndk::mn_Length, ndk::IntuiMessage_SIZEOF);
    b.w32(msg + ndk::im_Class, idcmp_class);
    b.w16(msg + ndk::im_Code, code);
    b.w16(msg + ndk::im_Qualifier, qualifier);
    b.w32(msg + ndk::im_IAddress, iaddress);
    b.w16(msg + ndk::im_MouseX, static_cast<u16>(rel_x));
    b.w16(msg + ndk::im_MouseY, static_cast<u16>(rel_y));
    b.w32(msg + ndk::im_Seconds, seconds);
    b.w32(msg + ndk::im_Micros, micros);
    b.w32(msg + ndk::im_IDCMPWindow, window);
    b.w32(msg + ndk::im_SpecialLink, 0);
    if (!b.ok() || !exec_->post_message(rec->user_port, msg)) {
        exec_->free_mem(msg, ndk::IntuiMessage_SIZEOF);
        return false;
    }
    // A patch on PutMsg may have closed the window too.
    rec = find_window_record(window);
    messages_.push_back(TrackedMessage{msg, rec != nullptr ? rec->owner : 0,
                                       iaddress_bytes != 0 ? iaddress : 0, iaddress_bytes});
    return true;
}

void Intuition::post_mouse_button(u16 code) {
    post_intuimessage(active_window_, ndk::IDCMP_MOUSEBUTTONS, code, 0, 0, qualifier_);
}

}
