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

#include "../graphics/lock_set.hpp"

#include <algorithm>
#include <utility>

namespace hombre {

using namespace intuition_detail;

namespace {

// struct PubScreenNode past its Node. The name lies right behind it.
constexpr u32 psn_Screen = 14;
constexpr u32 psn_Flags = 18;
constexpr u32 psn_Size = 20;
constexpr u32 psn_VisitorCount = 22;
constexpr u32 psn_SigTask = 24;
constexpr u32 psn_SigBit = 28;
constexpr u32 PubScreenNode_SIZEOF = 30;

// The name of the Workbench's screen.
constexpr char kWorkbench[] = "Workbench";

// Whether two names in guest memory are the same but for the case of their
// letters.
bool same_name(Bus& b, u32 one, u32 other) {
    for (u32 i = 0;; ++i) {
        const u8 c = latin1_lower(static_cast<u8>(b.r8(one + i)));
        const u8 d = latin1_lower(static_cast<u8>(b.r8(other + i)));
        if (c != d || !b.ok()) {
            return false;
        }
        if (c == 0) {
            return true;
        }
    }
}

}

// A PubScreenNode with room for a name of length characters, which the caller
// writes behind it, and the bytes of the two; 0 without memory.
u32 Intuition::make_pub_node(u32 length, u32& bytes) {
    bytes = PubScreenNode_SIZEOF + length + 1;
    const u32 node = exec_->alloc_mem(bytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (node == 0) {
        return 0;
    }
    Bus b(*machine_);
    b.w32(node + ndk::LN_NAME, node + PubScreenNode_SIZEOF);
    b.w16(node + psn_Size, bytes);
    return node;
}

// A PubScreenNode with a copy of the name in guest memory, and its bytes; 0
// without memory.
u32 Intuition::copy_pub_node(u32 name, u32& bytes) {
    Bus b(*machine_);
    u32 length = 0;
    while (b.r8(name + length) != 0 && b.ok()) {
        ++length;
    }
    const u32 node = make_pub_node(length, bytes);
    for (u32 i = 0; node != 0 && i < length; ++i) {
        b.w8(node + PubScreenNode_SIZEOF + i, b.r8(name + i));
    }
    return node;
}

// The public screen of the name in guest memory, 0 without one.
u32 Intuition::find_pub_screen(u32 name) const {
    Bus b(*machine_);
    for (const u32 screen : pub_screens_) {
        if (same_name(b, find_screen_record(screen)->pub_node + PubScreenNode_SIZEOF, name)) {
            return screen;
        }
    }
    return 0;
}

// Copies the name of the public screen into a program's buffer, that of the
// Workbench for screen 0. The buffer has MAXPUBSCREENNAME + 1 bytes; a name is
// cut to the 138 characters AmigaOS copies.
void Intuition::copy_pub_name(u32 screen, u32 buffer) {
    constexpr u32 kMostChars = 138;
    Bus b(*machine_);
    const ScreenRecord* rec = find_screen_record(screen);
    for (u32 i = 0; i <= kMostChars && b.ok(); ++i) {
        const u32 c = rec == nullptr ? (i < sizeof kWorkbench ? static_cast<u8>(kWorkbench[i]) : 0)
                                     : b.r8(rec->pub_node + PubScreenNode_SIZEOF + i);
        b.w8(buffer + i, i < kMostChars ? c : 0);
        if (c == 0) {
            break;
        }
    }
}

// The screen, or 0 for one that lets no visitors in: a private one does not,
// but for the Workbench, which is there for all.
u32 Intuition::visitable(u32 screen) const {
    const ScreenRecord* rec = find_screen_record(screen);
    return rec != nullptr && (!rec->pub_private || screen == default_screen_) ? screen : 0;
}

// The Workbench is the public screen "Workbench": its node goes with it from
// one screen to the next.
void Intuition::name_workbench(u32 from, u32 to) {
    ScreenRecord* rec = find_screen_record(to);
    if (rec == nullptr || rec->pub_node != 0) {
        return;
    }
    ScreenRecord* old = find_screen_record(from);
    if (old != nullptr && old->pub_node != 0) {
        rec->pub_node = std::exchange(old->pub_node, 0);
        rec->pub_node_bytes = std::exchange(old->pub_node_bytes, 0);
        std::replace(pub_screens_.begin(), pub_screens_.end(), from, to);
    } else {
        rec->pub_node = make_pub_node(sizeof kWorkbench - 1, rec->pub_node_bytes);
        if (rec->pub_node == 0) {
            return;
        }
        Bus b(*machine_);
        for (u32 i = 0; i < sizeof kWorkbench; ++i) {
            b.w8(rec->pub_node + PubScreenNode_SIZEOF + i, static_cast<u8>(kWorkbench[i]));
        }
        pub_screens_.push_back(to);
    }
    pub_list_changed(to);
}

// The screen leaves the public ones.
void Intuition::drop_pub_node(ScreenRecord& rec) {
    const u32 node = std::exchange(rec.pub_node, 0);
    if (node == 0) {
        return;
    }
    std::erase(pub_screens_, rec.addr);
    if (pub_default_ == rec.addr) {
        pub_default_ = 0;
    }
    write_pub_list();
    exec_->free_mem(node, rec.pub_node_bytes);
}

// The list changes under its lock alone: while another task has it, the
// change waits.
void Intuition::pub_list_changed(u32 screen) {
    if (!exec_->semaphore_free(pub_list_lock_) && !exec_->holds_semaphore(pub_list_lock_)) {
        ask_later(Change{Change::Kind::PublicList, screen});
        return;
    }
    write_pub_list();
}

u32 Intuition::public_screen() const {
    return pub_default_ != 0 ? pub_default_ : workbench_screen();
}

u32 Intuition::asked_workbench() const {
    return (pub_modes_ & ndk::SHANGHAI) != 0 ? public_screen() : workbench_screen();
}

u32 Intuition::workbench_screen() const {
    return default_screen_ != 0 ? default_screen_ : usual_front();
}

u32 Intuition::pub_lock_count(u32 screen) const {
    u32 count = 0;
    for (const Visit& visit : visits_) {
        count += visit.screen == screen ? visit.count : 0;
    }
    return count;
}

u32 Intuition::visitor_count(u32 screen) const {
    u32 count = pub_lock_count(screen);
    for (const WindowRecord& window : window_records_) {
        count += window.screen == screen && (window.flags & ndk::WFLG_VISITOR) != 0 ? 1 : 0;
    }
    return count;
}

void Intuition::add_visit(u32 screen) {
    const u32 task = exec_->this_task();
    const u32 program = exec_->program_of(task);
    const auto visit = std::find_if(visits_.begin(), visits_.end(), [&](const Visit& v) {
        return v.screen == screen && v.task == task && v.program == program;
    });
    if (visit != visits_.end()) {
        ++visit->count;
    } else {
        visits_.push_back(Visit{screen, task, program, 1});
    }
    visits_changed(screen);
}

// A visit is a count: the caller's own goes first, then any of the screen's,
// as one task may end the visit another began.
void Intuition::drop_visit(u32 screen) {
    const u32 task = exec_->this_task();
    const u32 program = exec_->program_of(task);
    const auto find = [&](auto matches) {
        return std::find_if(visits_.begin(), visits_.end(), [&](const Visit& v) {
            return v.screen == screen && matches(v);
        });
    };
    auto visit = find([&](const Visit& v) { return v.task == task && v.program == program; });
    if (visit == visits_.end()) {
        visit = find([&](const Visit& v) { return v.task == task; });
    }
    if (visit == visits_.end()) {
        visit = find([](const Visit&) { return true; });
    }
    if (visit == visits_.end()) {
        return;
    }
    if (--visit->count == 0) {
        visits_.erase(visit);
    }
    visitor_left(screen);
}

void Intuition::drop_visits(u32 Visit::*holder, u32 value) {
    std::vector<u32> screens;
    std::erase_if(visits_, [&](const Visit& v) {
        if (v.*holder != value) {
            return false;
        }
        screens.push_back(v.screen);
        return true;
    });
    for (const u32 screen : screens) {
        visitor_left(screen);
    }
}

void Intuition::visits_changed(u32 screen) {
    const ScreenRecord* rec = find_screen_record(screen);
    if (rec == nullptr) {
        return;
    }
    if (rec->pub_node != 0) {
        pub_list_changed(screen);
    }
    const bool closing = std::any_of(changes_.begin(), changes_.end(), [&](const Change& c) {
        return c.kind == Change::Kind::CloseScreen && c.target == screen;
    });
    if (rec->orphaned && pub_lock_count(screen) == 0 && !has_windows(screen) && !closing) {
        ask_later(Change{Change::Kind::CloseScreen, screen});
    }
}

// A visitor left the screen. The last one to go has the task told that
// SA_PubSig and SA_PubTask named.
void Intuition::visitor_left(u32 screen) {
    visits_changed(screen);
    const ScreenRecord* rec = find_screen_record(screen);
    if (rec != nullptr && rec->pub_sig_task != 0 && rec->pub_sig_bit != kNoPubSignal &&
        visitor_count(screen) == 0) {
        exec_->signal_task(rec->pub_sig_task, 1u << rec->pub_sig_bit);
    }
}

void Intuition::forget_pub_task(u32 task) {
    if (task == 0) {
        return;
    }
    for (ScreenRecord& rec : screen_records_) {
        if (rec.pub_sig_task == task) {
            rec.pub_sig_task = 0;
            pub_list_changed(rec.addr);
        }
    }
}

// Links the nodes in the order their screens opened and writes what may have
// changed in them.
void Intuition::write_pub_list() {
    Bus b(*machine_);
    u32 last = pub_screen_list_ + ndk::LH_HEAD;
    for (const u32 screen : pub_screens_) {
        const ScreenRecord* rec = find_screen_record(screen);
        const u32 node = rec->pub_node;
        b.w32(last + ndk::LN_SUCC, node);
        b.w32(node + ndk::LN_PRED, last);
        b.w32(node + psn_Screen, screen);
        b.w16(node + psn_Flags, rec->pub_private ? PSNF_PRIVATE : 0);
        b.w16(node + psn_VisitorCount, visitor_count(screen));
        b.w32(node + psn_SigTask, rec->pub_sig_task);
        b.w8(node + psn_SigBit, rec->pub_sig_bit);
        last = node;
    }
    b.w32(last + ndk::LN_SUCC, pub_screen_list_ + ndk::LH_TAIL);
    b.w32(pub_screen_list_ + ndk::LH_TAIL, 0);
    b.w32(pub_screen_list_ + ndk::LH_TAILPRED, last);
}

// The screen a window asks to open on, 0 for none: the custom screen it has,
// the public screen it names or points to, or the Workbench's.
u32 IntuitionNatives::asked_screen(const Intuition& g, const WindowArgs& a) {
    if (a.on_custom_screen()) {
        return a.screen;
    }
    if (a.has_pub_name) {
        if (a.pub_name == 0) {
            return g.public_screen();
        }
        const u32 named = g.visitable(g.find_pub_screen(a.pub_name));
        return named != 0 || !a.pub_fall_back ? named : g.public_screen();
    }
    if (a.has_pub_screen) {
        return a.pub_screen != 0 ? a.pub_screen : g.public_screen();
    }
    if (a.type == ndk::PUBLICSCREEN) {
        return a.screen != 0 ? a.screen : g.public_screen();
    }
    return g.asked_workbench();
}

// LockPubScreen(name A0): the public screen of the name, or the default one
// for a null name, held open by a visit until UnlockPubScreen; 0 for a private
// screen or none. It waits while a task holds the public screen list.
void IntuitionNatives::lock_pub_screen(void* ctx, Machine& m) {
    Intuition& g = of(ctx);
    const u32 name = m.cpu.a[0];
    LockSet list(*g.exec_);
    list.add(g.pub_list_lock_);
    if (!list.obtain()) {
        return;
    }
    const u32 screen = g.visitable(name != 0 ? g.find_pub_screen(name) : g.public_screen());
    if (screen != 0) {
        g.add_visit(screen);
    }
    native::set_result(m, screen);
}

// UnlockPubScreen(name A0, screen A1): one visit fewer of the screen
// named, or without a name the screen given.
void IntuitionNatives::unlock_pub_screen(void* ctx, Machine& m) {
    Intuition& g = of(ctx);
    const u32 name = m.cpu.a[0];
    const u32 screen = m.cpu.a[1];
    LockSet list(*g.exec_);
    list.add(g.pub_list_lock_);
    if (!list.obtain()) {
        return;
    }
    g.drop_visit(name != 0 ? g.find_pub_screen(name) : screen);
}

// LockPubScreenList: the List of the PubScreenNodes, locked against changes
// until UnlockPubScreenList. Without a public screen it is empty.
void IntuitionNatives::lock_pub_screen_list(void* ctx, Machine& m) {
    Intuition& g = of(ctx);
    LockSet list(*g.exec_);
    list.add(g.pub_list_lock_);
    if (!list.obtain()) {
        return;
    }
    // A change may still be waiting for the lock.
    g.write_pub_list();
    list.keep();
    native::set_result(m, g.pub_screen_list_);
}

void IntuitionNatives::unlock_pub_screen_list(void* ctx, Machine&) {
    of(ctx).exec_->release_semaphore(of(ctx).pub_list_lock_);
}

// NextPubScreen(screen A0, nameBuffer A1): writes the name of the public screen
// after the one given, round to the first after the last and for any other
// screen, and gives the buffer back; 0 without a public screen. Private ones
// count.
void IntuitionNatives::next_pub_screen(void* ctx, Machine& m) {
    Intuition& g = of(ctx);
    const u32 screen = m.cpu.a[0];
    const u32 buffer = m.cpu.a[1];
    LockSet list(*g.exec_);
    list.add(g.pub_list_lock_);
    if (!list.obtain()) {
        return;
    }
    const std::vector<u32>& all = g.pub_screens_;
    if (all.empty()) {
        native::set_result(m, 0);
        return;
    }
    const auto at = std::find(all.begin(), all.end(), screen);
    const bool wraps = at == all.end() || at + 1 == all.end();
    g.copy_pub_name(wraps ? all.front() : *(at + 1), buffer);
    native::set_result(m, buffer);
}

// SetDefaultPubScreen(name A0): the public screen visitors get that name none.
// A null name leaves them the Workbench; a private screen and a name no public
// screen has change nothing.
void IntuitionNatives::set_default_pub_screen(void* ctx, Machine& m) {
    Intuition& g = of(ctx);
    const u32 name = m.cpu.a[0];
    LockSet list(*g.exec_);
    list.add(g.pub_list_lock_);
    if (!list.obtain()) {
        return;
    }
    if (name == 0) {
        g.pub_default_ = 0;
    } else if (const u32 screen = g.visitable(g.find_pub_screen(name)); screen != 0) {
        g.pub_default_ = screen;
    }
}

// GetDefaultPubScreen(nameBuffer A0): the default public screen and its name,
// or 0 and "Workbench" when none was set.
void IntuitionNatives::get_default_pub_screen(void* ctx, Machine& m) {
    Intuition& g = of(ctx);
    const u32 buffer = m.cpu.a[0];
    LockSet list(*g.exec_);
    list.add(g.pub_list_lock_);
    if (!list.obtain()) {
        return;
    }
    if (buffer != 0) {
        g.copy_pub_name(g.pub_default_, buffer);
    }
    native::set_result(m, g.pub_default_);
}

// SetPubScreenModes(modes D0): takes the new modes, all 16 bits of them, and
// gives the ones before.
void IntuitionNatives::set_pub_screen_modes(void* ctx, Machine& m) {
    Intuition& g = of(ctx);
    const u16 modes = static_cast<u16>(m.cpu.d[0]);
    native::set_result(m, std::exchange(g.pub_modes_, modes));
}

// PubScreenStatus(screen A0, flags D0): makes the public screen private
// or public again; bit 0 of D0 on success, clear for a screen that is not a
// public one and for one that visitors keep from being private.
void IntuitionNatives::pub_screen_status(void* ctx, Machine& m) {
    Intuition& g = of(ctx);
    const u32 screen = m.cpu.a[0];
    const bool make_private = (m.cpu.d[0] & PSNF_PRIVATE) != 0;
    LockSet list(*g.exec_);
    list.add(g.pub_list_lock_);
    if (!list.obtain()) {
        return;
    }
    Intuition::ScreenRecord* rec = g.find_screen_record(screen);
    if (rec == nullptr || rec->pub_node == 0 || (make_private && g.visitor_count(screen) != 0)) {
        native::set_result(m, 0);
        return;
    }
    rec->pub_private = make_private;
    if (make_private && g.pub_default_ == screen) {
        g.pub_default_ = 0;
    }
    g.visits_changed(screen);
    native::set_result(m, 1);
}

}
