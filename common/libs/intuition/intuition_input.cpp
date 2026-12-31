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
#include "../graphics/lock_set.hpp"
#include "../keymap_library/keymap_library.hpp"

namespace hombre {

using namespace intuition_detail;

namespace {

// struct InputEvent (devices/inputevent.h) and the mouse codes a custom
// gadget gets.
constexpr u32 IEQUALIFIER_RBUTTON = 0x2000;
constexpr u16 kRawF12 = 0x6F;

}

void Intuition::pointer_event(i32 x, i32 y, u8 buttons, u8 pressed, u8 released, bool moved) {
    InputItem item;
    item.kind = InputItem::Kind::Pointer;
    item.x = x;
    item.y = y;
    item.buttons = buttons;
    item.pressed = pressed;
    item.released = released;
    item.moved = moved;
    item.qualifier = qualifier_;
    queue_input(item);
}

void Intuition::raw_key(u16 code, u16 qualifier) {
    InputItem item;
    item.kind = InputItem::Kind::RawKey;
    item.code = code;
    item.qualifier = qualifier;
    queue_input(item);
}

void Intuition::string_key(u8 byte) {
    InputItem item;
    item.kind = InputItem::Kind::StringKey;
    item.code = byte;
    queue_input(item);
}

void Intuition::wheel_event(i32 steps) {
    InputItem item;
    item.kind = InputItem::Kind::Wheel;
    item.steps = steps;
    queue_input(item);
}

// A move that only moves takes the place of one queued before it with the
// same buttons: the pointer's place is what counts. A tick waits for none
// while the input is busy or one is queued already.
void Intuition::queue_input(const InputItem& item) {
    using Kind = InputItem::Kind;
    const bool only_moves = item.kind == Kind::Pointer && item.pressed == 0 && item.released == 0;
    if (item.kind == Kind::Tick) {
        if (input_depth_ != 0) {
            return;
        }
        for (u32 i = 0; i < input_count_; ++i) {
            if (input_queue_[(input_head_ + i) % kInputQueue].kind == Kind::Tick) {
                return;
            }
        }
    }
    InputItem* last =
        input_count_ != 0 ? &input_queue_[(input_head_ + input_count_ - 1) % kInputQueue] : nullptr;
    if (only_moves && last != nullptr && last->kind == Kind::Pointer && last->pressed == 0 &&
        last->released == 0 && last->buttons == item.buttons) {
        *last = item;
    } else if (input_count_ == kInputQueue) {
        if (!input_lost_logged_) {
            input_lost_logged_ = true;
            LogLine().text("intuition: input lost, the queue is full").send();
        }
        return;
    } else {
        input_queue_[(input_head_ + input_count_) % kInputQueue] = item;
        ++input_count_;
    }
    if (input_task_ != 0) {
        exec_->signal_task(input_task_, 1u << kInputSignal);
        return;
    }
    run_input();
}

void Intuition::run_input() {
    if (input_depth_ != 0) {
        return;
    }
    ++input_depth_;
    for (;;) {
        // Menus that another task closed are let go of before the changes
        // that waited for them to close.
        unlock_menus();
        run_changes();
        if (input_count_ == 0 || !ready_for_input(input_queue_[input_head_])) {
            break;
        }
        const InputItem item = input_queue_[input_head_];
        input_head_ = (input_head_ + 1) % kInputQueue;
        --input_count_;
        if (on_input_task()) {
            // Nothing of an event before stays on the task's stack.
            machine_->cpu.a[7] = input_stack_top_;
        }
        take_input(item);
    }
    flush_held();
    arm_release_wake();
    --input_depth_;
}

bool Intuition::on_input_task() const {
    return input_task_ != 0 && exec_ != nullptr && exec_->this_task() == input_task_;
}

// Where it may wait, input waits for IntuitionBase's lock alone, which
// LockIBase holds it up with, and then for what each event needs. Code that
// cannot wait, such as a poll, which runs on whatever task it interrupted,
// takes an event only while nobody holds any lock its screen's input may
// need: for the pointer the screen it goes to, for the rest the screen
// that has the input.
bool Intuition::ready_for_input(const InputItem& item) {
    if (exec_ == nullptr || ibase_lock_ == 0) {
        return true;
    }
    LockSet locks(*exec_);
    if (exec_->may_wait()) {
        locks.add(ibase_lock_);
        return locks.acquire();
    }
    const u32 screen = item.kind == InputItem::Kind::Pointer ? pointer_screen(item.y)
                       : has_screen(input_screen_)            ? input_screen_
                                                              : front_;
    screen_locks(locks, screen);
    return locks.all_free();
}

void Intuition::screen_locks(LockSet& locks, u32 screen) const {
    locks.add(ibase_lock_);
    const ScreenRecord* srec = find_screen_record(screen);
    if (srec == nullptr) {
        return;
    }
    locks.add(screen + ndk::sc_LayerInfo + ndk::li_Lock);
    locks.add(graphics_->bitmap_lock(screen + ndk::sc_BitMap));
    u32 window = srec->first_window;
    for (u32 step = 0; step <= window_records_.size() && window != 0; ++step) {
        const WindowRecord* rec = find_window_record(window);
        if (rec == nullptr) {
            return;
        }
        window_locks(locks, window);
        window = rec->next_window;
    }
}

void Intuition::window_locks(LockSet& locks, u32 window) const {
    const WindowRecord* rec = find_window_record(window);
    if (rec == nullptr) {
        return;
    }
    for (const u32 layer : {rec->layer, rec->inner_layer}) {
        if (layer != 0) {
            locks.add(layer + ndk::ly_Lock);
        }
    }
    for (const Block& block : blocks_) {
        if (block.window == window && block.layer != 0) {
            locks.add(block.layer + ndk::ly_Lock);
        }
    }
    locks.add(graphics_->bitmap_lock(rec->bitmap));
}

void Intuition::opening_locks(LockSet& locks, u32 screen, u32 flags) const {
    screen_locks(locks, screen);
    if ((flags & ndk::WFLG_ACTIVATE) != 0) {
        window_locks(locks, active_window_);
    }
}

void Intuition::closing_locks(LockSet& locks, u32 screen) const {
    screen_locks(locks, screen);
    const ScreenRecord* rec = find_screen_record(screen);
    if (rec != nullptr && rec->pub_node != 0) {
        locks.add(pub_list_lock_);
    }
}

bool Intuition::take_screen(LockSet& locks, u32 screen, LockWait wait) {
    return take_locks(*exec_, locks, input_wait(wait),
                      [&](LockSet& set) { screen_locks(set, screen); });
}

bool Intuition::take_window(LockSet& locks, u32 window) {
    return take_locks(*exec_, locks, input_wait(LockWait::Block),
                      [&](LockSet& set) { window_locks(set, window); });
}

bool Intuition::must_follow(const Change& later, const Change& earlier) const {
    if (later.target == earlier.target) {
        return true;
    }
    const auto screen_depth = [](const Change& c) {
        return c.kind == Change::Kind::ScreenToFront || c.kind == Change::Kind::ScreenToBack ||
               c.kind == Change::Kind::ScreenMove || c.kind == Change::Kind::ScreenMoveBy;
    };
    if (screen_depth(later)) {
        return screen_depth(earlier);
    }
    const auto window_depth = [](const Change& c) {
        return c.kind == Change::Kind::WindowToFront || c.kind == Change::Kind::WindowToBack ||
               c.kind == Change::Kind::WindowInFrontOf;
    };
    if (!window_depth(later) || !window_depth(earlier)) {
        return false;
    }
    const WindowRecord* one = find_window_record(later.target);
    const WindowRecord* other = find_window_record(earlier.target);
    return one != nullptr && other != nullptr && one->screen == other->screen;
}

bool Intuition::follows_one_being_made(const Change& change) const {
    const u32 task = exec_->this_task();
    return std::any_of(making_.begin(), making_.end(), [&](const Making& m) {
        return m.task != task && must_follow(change, m.change);
    });
}

void Intuition::ask_change(const Change& change) {
    // One a change makes for its own target goes at once, as part of it.
    const u32 task = exec_->this_task();
    const bool within = change.target == running_change_ && running_change_ != 0 &&
                        task == running_task_;
    const bool in_turn =
        within || (std::none_of(changes_.begin(), changes_.end(),
                                [&](const Change& c) { return must_follow(change, c); }) &&
                   !follows_one_being_made(change));
    if (in_turn) {
        making_.push_back(Making{change, task});
        const bool made = make_change(
            change, input_wait(on_input_task() ? LockWait::Block : LockWait::Attempt));
        // What making it had made in turn is done: the task's last is this one.
        const auto own = std::find_if(making_.rbegin(), making_.rend(),
                                      [task](const Making& m) { return m.task == task; });
        if (own != making_.rend()) {
            making_.erase(std::next(own).base());
        }
        if (made) {
            return;
        }
    }
    ask_later(change);
}

void Intuition::ask_later(const Change& change) {
    if (change.kind == Change::Kind::PaletteMoved &&
        std::any_of(changes_.begin(), changes_.end(), [&](const Change& c) {
            return c.kind == Change::Kind::PaletteMoved && c.target == change.target;
        })) {
        return;
    }
    changes_.push_back(change);
    changes_.back().serial = ++change_serial_;
    wake_input();
}

void Intuition::drop_changes(u32 target) {
    std::erase_if(changes_, [target](const Change& c) { return c.target == target; });
}

void Intuition::wake_input() {
    arm_release_wake();
    if (input_task_ != 0 && !on_input_task()) {
        exec_->signal_task(input_task_, 1u << kInputSignal);
    }
}

void Intuition::arm_release_wake() {
    if (input_task_ == 0) {
        return;
    }
    const bool waiting =
        !changes_.empty() || screen_records_.find_if([](const ScreenRecord& srec) {
                                 return srec.held.x1 >= srec.held.x0;
                             }) != nullptr;
    exec_->wake_on_release(waiting ? input_task_ : 0, 1u << kInputSignal);
}

// The changes left for later, each after those it must follow. The input task
// waits for their locks; elsewhere a change is made only while nobody holds
// any of them, as the holder may be working on what it would change.
void Intuition::run_changes() {
    if (running_changes_ || changes_.empty()) {
        return;
    }
    running_changes_ = true;
    const LockWait wait =
        on_input_task() && !menu_locked_ ? LockWait::Block : LockWait::WhenFree;
    std::vector<Change> held_back;
    u32 tried = 0;
    for (;;) {
        // Making a change may leave others and drop some, so the next one is
        // looked for each time.
        const auto next = std::find_if(changes_.begin(), changes_.end(),
                                       [tried](const Change& c) { return c.serial > tried; });
        if (next == changes_.end()) {
            break;
        }
        const Change change = *next;
        tried = change.serial;
        if (std::any_of(held_back.begin(), held_back.end(),
                        [&](const Change& c) { return must_follow(change, c); }) ||
            follows_one_being_made(change)) {
            held_back.push_back(change);
            continue;
        }
        const u32 outer_change = running_change_;
        const u32 outer_task = running_task_;
        running_change_ = change.target;
        running_task_ = exec_->this_task();
        const bool made = make_change(change, wait);
        running_change_ = outer_change;
        running_task_ = outer_task;
        if (made) {
            std::erase_if(changes_,
                          [&](const Change& c) { return c.serial == change.serial; });
        } else {
            held_back.push_back(change);
        }
    }
    running_changes_ = false;
}

bool Intuition::make_change(const Change& change, LockWait wait) {
    LockSet locks(*exec_);
    const u32 target = change.target;
    switch (change.kind) {
    case Change::Kind::MoveBy:
    case Change::Kind::MoveTo:
    case Change::Kind::SizeBy:
    case Change::Kind::SizeTo:
    case Change::Kind::Box:
    case Change::Kind::Zip:
    case Change::Kind::WindowToFront:
    case Change::Kind::WindowToBack:
    case Change::Kind::WindowInFrontOf: {
        const WindowRecord* rec = window_open(target) ? find_window_record(target) : nullptr;
        if (rec == nullptr) {
            return true;
        }
        if (!take_screen(locks, rec->screen, wait)) {
            return false;
        }
        break;
    }
    case Change::Kind::ScreenToFront:
    case Change::Kind::ScreenToBack:
    case Change::Kind::ScreenMove:
    case Change::Kind::ScreenMoveBy:
        // While an alert is up the screens keep behind it.
        if (alert_.screen != 0 &&
            ((change.kind == Change::Kind::ScreenToFront && target != alert_.screen) ||
             (change.kind == Change::Kind::ScreenToBack && target == alert_.screen))) {
            return false;
        }
        if (!take_locks(*exec_, locks, wait,
                        [&](LockSet& set) { set.add(ibase_lock_); })) {
            return false;
        }
        break;
    case Change::Kind::Activate:
        // ActiveWindow changes under IntuitionBase's lock, the two title bars
        // under their windows'.
        if (!take_locks(*exec_, locks, wait, [&](LockSet& set) {
                set.add(ibase_lock_);
                window_locks(set, active_window_);
                window_locks(set, target);
            })) {
            return false;
        }
        // A newer one may have been asked for while this one waited.
        if (change.activation != activations_) {
            return true;
        }
        break;
    case Change::Kind::CloseWindow: {
        const WindowRecord* rec = find_window_record(target);
        if (rec == nullptr || !rec->closing) {
            return true;
        }
        if (!take_screen(locks, rec->screen, wait)) {
            return false;
        }
        break;
    }
    case Change::Kind::CloseScreen:
        // All that the close takes, at once: it waits for none while it
        // holds the others for good, and stays queued without them.
        if (has_screen(target) &&
            !take_locks(*exec_, locks, wait,
                        [&](LockSet& set) { closing_locks(set, target); })) {
            return false;
        }
        break;
    case Change::Kind::RefreshFrame:
    case Change::Kind::RefreshGadgets:
    case Change::Kind::EndRequest:
        if (!take_locks(*exec_, locks, wait,
                        [&](LockSet& set) { window_locks(set, target); })) {
            return false;
        }
        break;
    case Change::Kind::PublicList:
        if (!take_locks(*exec_, locks, wait,
                        [&](LockSet& set) { set.add(pub_list_lock_); })) {
            return false;
        }
        break;
    case Change::Kind::RedrawScreen:
        if (!take_locks(*exec_, locks, input_wait(wait), [&](LockSet& set) {
                screen_locks(set, target);
                const ScreenRecord* srec = find_screen_record(target);
                if (srec != nullptr && graphics_ != nullptr) {
                    set.add(graphics_->bitmap_lock(srec->backdrop_bitmap));
                }
            })) {
            return false;
        }
        break;
    case Change::Kind::Retheme:
        if (!take_locks(*exec_, locks, input_wait(wait), [&](LockSet& set) {
                set.add(ibase_lock_);
                for (const ScreenRecord& srec : screen_records_) {
                    screen_locks(set, srec.addr);
                    if (graphics_ != nullptr && srec.backdrop_bitmap != 0) {
                        set.add(graphics_->bitmap_lock(srec.backdrop_bitmap));
                    }
                }
            })) {
            return false;
        }
        break;
    case Change::Kind::PaletteMoved:
        if (!take_locks(*exec_, locks, input_wait(wait),
                        [&](LockSet& set) { screen_locks(set, target); })) {
            return false;
        }
        break;
    case Change::Kind::TitleBar:
        if (!take_locks(*exec_, locks, input_wait(wait),
                        [&](LockSet& set) { screen_locks(set, target); })) {
            return false;
        }
        break;
    }
    // What a program wrote into the screen's bitmap stays with the window
    // it shows in, wherever that goes.
    switch (change.kind) {
    case Change::Kind::MoveBy:
    case Change::Kind::MoveTo:
    case Change::Kind::SizeBy:
    case Change::Kind::SizeTo:
    case Change::Kind::Box:
    case Change::Kind::Zip:
    case Change::Kind::WindowToFront:
    case Change::Kind::WindowToBack:
    case Change::Kind::WindowInFrontOf:
    case Change::Kind::CloseWindow: {
        const WindowRecord* rec = find_window_record(target);
        if (rec != nullptr) {
            adopt_screen_writes(rec->screen);
        }
        break;
    }
    default:
        break;
    }
    switch (change.kind) {
    case Change::Kind::MoveBy:
        offset_window_box_now(target, change.left, change.top, 0, 0);
        break;
    case Change::Kind::MoveTo:
        move_window_now(target, change.left, change.top);
        break;
    case Change::Kind::SizeBy:
        offset_window_box_now(target, 0, 0, change.width, change.height);
        break;
    case Change::Kind::SizeTo:
        resize_window(target, change.width, change.height, true);
        break;
    case Change::Kind::Box:
        change_window_box_now(target, change.left, change.top, change.width, change.height);
        break;
    case Change::Kind::Zip:
        zip_window_now(target);
        break;
    case Change::Kind::WindowToFront:
        window_to_front_now(target);
        break;
    case Change::Kind::WindowToBack:
        window_to_back_now(target);
        break;
    case Change::Kind::WindowInFrontOf:
        move_window_in_front_of_now(target, change.behind);
        break;
    case Change::Kind::ScreenToFront:
        screen_to_front_now(target);
        break;
    case Change::Kind::ScreenToBack:
        screen_to_back_now(target);
        break;
    case Change::Kind::ScreenMove:
    case Change::Kind::ScreenMoveBy:
        move_screen_now(target, change.top, change.kind == Change::Kind::ScreenMoveBy);
        break;
    case Change::Kind::Activate:
        activate_window_now(target);
        break;
    case Change::Kind::CloseWindow:
        destroy_window(target);
        break;
    case Change::Kind::CloseScreen: {
        // It stays while windows closed before it are still on it.
        const bool closing = window_records_.find_if([target](const WindowRecord& w) {
                                 return w.screen == target && w.closing;
                             }) != nullptr;
        // An alert's screen waits for the windows opened on it.
        const bool alert_busy = target == alert_closing_ && has_windows(target);
        if (has_screen(target) && !close_screen(target) && (closing || alert_busy)) {
            return false;
        }
        break;
    }
    case Change::Kind::RefreshFrame:
        refresh_window_frame_now(target);
        redraw_window_bar(target);
        break;
    case Change::Kind::Retheme:
        retheme_now(static_cast<chrome::Theme>(change.theme));
        break;
    case Change::Kind::PaletteMoved:
        palette_moved_now(target);
        break;
    case Change::Kind::TitleBar:
        if (const ScreenRecord* rec = find_screen_record(target); rec != nullptr) {
            compose(target, Rect{0, 0, static_cast<i32>(rec->width) - 1,
                                 rec->metrics.bar_height()});
        }
        break;
    case Change::Kind::RefreshGadgets: {
        Bus b(*machine_);
        const u32 first = window_open(target) ? b.r32(target + ndk::wd_FirstGadget) : 0;
        if (first != 0) {
            begin_batch();
            draw_gadget_list(b, target, first, kAllGadgets);
            end_batch();
        }
        break;
    }
    case Change::Kind::EndRequest:
        end_request(change.requester, target);
        break;
    case Change::Kind::PublicList:
        visits_changed(target);
        break;
    case Change::Kind::RedrawScreen:
        redraw_workbench_screen_now(target);
        break;
    }
    return true;
}

void Intuition::flush_held() {
    if (batching()) {
        return;
    }
    // Composing may open or close screens: a patch can run on the way.
    std::vector<u32> held;
    for (const ScreenRecord& srec : screen_records_) {
        if (srec.held.x1 >= srec.held.x0) {
            held.push_back(srec.addr);
        }
    }
    for (const u32 screen : held) {
        const ScreenRecord* srec = find_screen_record(screen);
        if (srec != nullptr) {
            compose(screen, srec->held);
        }
    }
}

void Intuition::take_input(const InputItem& given) {
    InputItem item = given;
    if (alert_takes(item)) {
        return;
    }
    switch (item.kind) {
    case InputItem::Kind::Pointer:
        qualifier_ = item.qualifier;
        begin_batch();
        route_pointer(item.x, item.y, item.buttons, item.pressed, item.released, item.moved);
        end_batch();
        break;
    case InputItem::Kind::RawKey:
        raw_key_now(item.code, item.qualifier);
        break;
    case InputItem::Kind::StringKey:
        string_key_now(static_cast<u8>(item.code));
        break;
    case InputItem::Kind::Wheel:
        wheel_now(item.steps);
        break;
    case InputItem::Kind::Tick:
        do_tick();
        break;
    }
}

// While an alert is up it takes the input, all but the ticks and the
// releases of buttons held from before: a press of the left or the right
// button answers it, the left first. The release of a button that answered
// goes nowhere either.
bool Intuition::alert_takes(InputItem& item) {
    using Kind = InputItem::Kind;
    if (item.kind == Kind::Tick) {
        return false;
    }
    // The release of a button that answered goes nowhere, whether or not
    // another alert is up by then.
    if (item.kind == Kind::Pointer && (item.released & alert_release_) != 0) {
        const u8 swallowed = item.released & alert_release_;
        alert_release_ = static_cast<u8>(alert_release_ & ~swallowed);
        item.released = static_cast<u8>(item.released & ~swallowed);
    }
    if (alert_.screen == 0) {
        return false;
    }
    if (item.kind != Kind::Pointer) {
        return true;
    }
    const u8 answer = item.pressed & (kMouseLeft | kMouseRight);
    if (answer != 0) {
        alert_release_ = answer;
        end_alert((answer & kMouseLeft) != 0);
        return true;
    }
    return item.released == 0 || item.pressed != 0;
}

void Intuition::input_task_body(void* ctx) {
    Intuition& in = *static_cast<Intuition*>(ctx);
    for (;;) {
        in.run_input();
        in.exec_->wait_for(1u << kInputSignal, ~u64(0));
        in.machine_->cpu.exit = m68k::ExitReason::None;
    }
}

bool Intuition::start_input_task() {
    if (input_task_ != 0) {
        return true;
    }
    if (exec_ == nullptr || machine_ == nullptr) {
        return false;
    }
    static constexpr char kName[] = "Intuition";
    const u32 block = ndk::TC_SIZE + sizeof kName;
    const u32 task = exec_->alloc_mem(block, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    const u32 stack = exec_->alloc_mem(kInputStackBytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    Bus b(*machine_);
    bool ok = task != 0 && stack != 0;
    for (u32 i = 0; ok && i < sizeof kName; ++i) {
        b.w8(task + ndk::TC_SIZE + i, static_cast<u8>(kName[i]));
    }
    if (ok) {
        b.w8(task + ndk::LN_TYPE, ndk::NT_TASK);
        b.w8(task + ndk::LN_PRI, static_cast<u8>(kInputPriority));
        b.w32(task + ndk::LN_NAME, task + ndk::TC_SIZE);
        b.w32(task + ndk::TC_SIGALLOC, 0x0000FFFF | (1u << kInputSignal));
        b.w32(task + ndk::TC_SPLOWER, stack);
        b.w32(task + ndk::TC_SPUPPER, stack + kInputStackBytes);
        b.w32(task + ndk::TC_SPREG, stack + kInputStackBytes);
        ok = b.ok();
    }
    if (ok && exec_->spawn_native(task, input_task_body, this, kInputPriority, true) != 0) {
        input_task_ = task;
        input_stack_top_ = stack + kInputStackBytes - 4;
        return true;
    }
    LogLine().text("intuition: cannot start the input task").send();
    if (task != 0) {
        exec_->free_mem(task, block);
    }
    if (stack != 0) {
        exec_->free_mem(stack, kInputStackBytes);
    }
    return false;
}

void Intuition::route_pointer(i32 view_x, i32 view_y, u8 buttons, u8 pressed, u8 released,
                              bool moved) {
    view_x_ = view_x;
    view_y_ = view_y;
    // The screen under the pointer takes it, except while something begun
    // on a screen goes on: a button held, a menu, a drag or a gadget.
    input_screen_ = pointer_screen(view_y);
    const ScreenPoint at = pointer_on(input_screen_);
    const i32 x = at.x;
    const i32 y = at.y;
    mouse_x_ = x;
    mouse_y_ = y;
    // Letting go of a gadget runs its methods and waits for the window's
    // locks. Tasks that wait for it go on when all of that is done.
    struct Release {
        Intuition& in;
        bool on;
        ~Release() {
            if (on) {
                in.releasing_window_ = 0;
                in.wake_held_waiters();
            }
        }
    } release{*this, (released & kMouseLeft) != 0};
    if (release.on) {
        releasing_window_ = held_gadget_window();
    }
    buttons_ = buttons;
    if (input_screen_ == 0) {
        return;
    }
    write_mouse_position();
    Bus b(*machine_);
    // An active BOOPSI gadget owns the pointer until it lets go.
    if (custom_.gadget != 0) {
        if (!window_open(custom_.window)) {
            drop_custom_gadget();
        } else {
            // A move while the left button is down, or in the report that
            // lets it go, carries the button in its qualifier.
            if (moved) {
                const bool held = ((buttons | released) & kMouseLeft) != 0;
                custom_input(b, x, y, IECODE_NOBUTTON, held ? IEQUALIFIER_LEFTBUTTON : 0,
                             IECLASS_RAWMOUSE);
            }
            // The right button goes to it as well: pressed, it takes back
            // what the left one began.
            const u32 held = ((buttons & kMouseLeft) != 0 ? IEQUALIFIER_LEFTBUTTON : 0) |
                             ((buttons & kMouseRight) != 0 ? IEQUALIFIER_RBUTTON : 0);
            // A gadget that stays active once the button is up, as a string
            // gadget does, gets the next press too. Ending with GMR_REUSE,
            // it leaves the press to do what it does without it: the right
            // one opens the menus.
            bool reuse = false;
            if (custom_.gadget != 0 && (pressed & kMouseRight) != 0) {
                const u32 result = custom_input(b, x, y, IECODE_RBUTTON, held, IECLASS_RAWMOUSE);
                reuse = (result & ndk::GMR_REUSE) != 0 && custom_.gadget == 0;
            }
            if (custom_.gadget != 0 && (released & kMouseRight) != 0) {
                custom_input(b, x, y, IECODE_RBUTTON | IECODE_UP_PREFIX, held,
                             IECLASS_RAWMOUSE);
            }
            if (custom_.gadget != 0 && (pressed & kMouseLeft) != 0) {
                const u32 result = custom_input(b, x, y, IECODE_LBUTTON,
                                                held | IEQUALIFIER_LEFTBUTTON, IECLASS_RAWMOUSE);
                reuse = (result & ndk::GMR_REUSE) != 0 && custom_.gadget == 0;
            }
            if (!reuse) {
                if (custom_.gadget != 0 && (released & kMouseLeft) != 0) {
                    const u32 active = custom_.gadget;
                    const u32 info = custom_.info;
                    custom_input(b, x, y, IECODE_LBUTTON | IECODE_UP_PREFIX, 0,
                                 IECLASS_RAWMOUSE);
                    if (custom_.gadget == active && custom_.info == info) {
                        custom_input(b, x, y, IECODE_NOBUTTON, 0, IECLASS_RAWMOUSE);
                    }
                }
                return;
            }
        }
    }
    // A drag owns the pointer: the window follows it and gets no mouse
    // messages until the left button is released.
    const bool dragging = drag_ != Drag::None;
    if (dragging && moved) {
        drag_to(x, y);
    }
    const u32 hit = window_at(x, y);
    bool left_press_consumed = false;
    bool left_release_consumed = false;
    if (dragging && (released & kMouseLeft) != 0) {
        end_drag();
        left_release_consumed = true;
    }

    if ((pressed & kMouseLeft) != 0) {
        // A press that follows a lost release leaves no bar button down.
        light_bar_button(false);
        pressed_gadget_screen_ = 0;
        // A press anywhere but on it ends the editing of a string gadget.
        if (string_.gadget != 0) {
            const u32 editing = string_.gadget;
            const WindowView sw = gadget_view(b, string_.window, editing);
            if (!sw.ok || hit != string_.window ||
                !in_rect(resolve_gadget_box(b, sw, editing), x - sw.left, y - sw.top)) {
                end_string(false, 0);
            }
        }
        if (hit != 0) {
            activate_window(hit);
            const WindowView w = load_window(b, hit);
            if (w.ok) {
                const bool bordered = (w.flags & ndk::WFLG_BORDERLESS) == 0;
                const chrome::Metrics& bar = window_metrics(hit);
                if (bordered && (w.flags & ndk::WFLG_CLOSEGADGET) != 0 &&
                    in_rect(close_box_rect(w.left, w.top, bar), x, y)) {
                    pressed_gadget_window_ = hit;
                    pressed_gadget_ = GadgetKind::Close;
                    light_bar_button(true);
                    left_press_consumed = true;
                } else if (bordered && (w.flags & ndk::WFLG_DEPTHGADGET) != 0 &&
                           in_rect(depth_box_rect(w.left, w.top, w.width, bar), x, y)) {
                    pressed_gadget_window_ = hit;
                    pressed_gadget_ = GadgetKind::Depth;
                    light_bar_button(true);
                    left_press_consumed = true;
                } else if (bordered && (w.flags & ndk::WFLG_HASZOOM) != 0 &&
                           in_rect(zoom_box_rect(w.left, w.top, w.width, w.flags, bar), x, y)) {
                    pressed_gadget_window_ = hit;
                    pressed_gadget_ = GadgetKind::Zoom;
                    light_bar_button(true);
                    left_press_consumed = true;
                } else if (!dragging && blocked(hit)) {
                    if (hit_string_gadget(b, hit, x, y) || hit_prop_gadget(b, hit, x, y) ||
                        hit_custom_gadget(b, hit, x, y) ||
                        !hit_requester_gadget(b, hit, x, y)) {
                        pressed_gadget_window_ = hit;
                        pressed_gadget_ = GadgetKind::Taken;
                    }
                    left_press_consumed = true;
                } else if (!dragging && hit_string_gadget(b, hit, x, y)) {
                    pressed_gadget_window_ = hit;
                    pressed_gadget_ = GadgetKind::Taken;
                    left_press_consumed = true;
                } else if (!dragging && hit_custom_gadget(b, hit, x, y)) {
                    left_press_consumed = true;
                } else if (!dragging && hit_bool_gadget(b, hit, x, y)) {
                    left_press_consumed = true;
                } else if (!dragging && hit_prop_gadget(b, hit, x, y)) {
                    left_press_consumed = true;
                } else if (bordered && !dragging && start_drag(hit, x, y)) {
                    left_press_consumed = true;
                }
            }
        } else {
            const ScreenRecord* srec = find_screen_record(input_screen_);
            if (srec != nullptr && !srec->quiet &&
                in_rect(screen_depth_box_rect(static_cast<i32>(srec->width), srec->metrics), x,
                        y)) {
                pressed_gadget_window_ = 0;
                pressed_gadget_screen_ = input_screen_;
                pressed_gadget_ = GadgetKind::ScreenDepth;
                light_bar_button(true);
                left_press_consumed = true;
            } else if (srec != nullptr && srec->draggable && !srec->quiet && !dragging && y >= 0 &&
                       y <= srec->metrics.bar_height()) {
                drag_ = Drag::Screen;
                drag_screen_ = input_screen_;
                grab_y_ = y;
                left_press_consumed = true;
            }
        }
        if (!left_press_consumed) {
            pressed_gadget_window_ = 0;
            pressed_gadget_ = GadgetKind::None;
        }
    }

    // A held bar button shows pressed only while the pointer is over it.
    if (pressed_gadget_ == GadgetKind::ScreenDepth) {
        const ScreenRecord* srec = find_screen_record(pressed_gadget_screen_);
        const bool over =
            srec != nullptr && pressed_gadget_screen_ == input_screen_ && hit == 0 &&
            in_rect(screen_depth_box_rect(static_cast<i32>(srec->width), srec->metrics), x, y);
        light_bar_button(over && (released & kMouseLeft) == 0);
    } else if (pressed_gadget_ == GadgetKind::Close || pressed_gadget_ == GadgetKind::Depth ||
               pressed_gadget_ == GadgetKind::Zoom) {
        bool over = false;
        if (hit == pressed_gadget_window_) {
            const WindowView w = load_window(b, hit);
            const chrome::Metrics& bar = window_metrics(hit);
            const Rect box = pressed_gadget_ == GadgetKind::Close
                                 ? close_box_rect(w.left, w.top, bar)
                             : pressed_gadget_ == GadgetKind::Zoom
                                 ? zoom_box_rect(w.left, w.top, w.width, w.flags, bar)
                                 : depth_box_rect(w.left, w.top, w.width, bar);
            over = w.ok && in_rect(box, x, y);
        }
        light_bar_button(over && (released & kMouseLeft) == 0);
    }

    if ((released & kMouseLeft) != 0 && pressed_gadget_ != GadgetKind::None) {
        const u32 gad_window = pressed_gadget_window_;
        const u32 gad_screen = pressed_gadget_screen_;
        const GadgetKind gad_kind = pressed_gadget_;
        pressed_gadget_window_ = 0;
        pressed_gadget_screen_ = 0;
        pressed_gadget_ = GadgetKind::None;
        left_release_consumed = true;
        if (gad_kind == GadgetKind::ScreenDepth) {
            const ScreenRecord* srec = find_screen_record(gad_screen);
            if (srec != nullptr && gad_screen == input_screen_ && hit == 0 &&
                in_rect(screen_depth_box_rect(static_cast<i32>(srec->width), srec->metrics), x,
                        y)) {
                if (gad_screen == front_) {
                    screen_to_back_now(gad_screen);
                } else {
                    screen_to_front_now(gad_screen);
                }
            }
        } else if (gad_kind == GadgetKind::Bool) {
            release_bool_gadget(b, gad_window, x, y);
        } else if (gad_kind == GadgetKind::Requester) {
            release_requester_gadget(b, gad_window, x, y);
        } else if (gad_window != 0 && hit == gad_window && gad_kind != GadgetKind::Prop) {
            const WindowView w = load_window(b, gad_window);
            if (w.ok && (w.flags & ndk::WFLG_BORDERLESS) == 0) {
                const chrome::Metrics& bar = window_metrics(gad_window);
                if (gad_kind == GadgetKind::Close && (w.flags & ndk::WFLG_CLOSEGADGET) != 0 &&
                    in_rect(close_box_rect(w.left, w.top, bar), x, y)) {
                    post_intuimessage(gad_window, ndk::IDCMP_CLOSEWINDOW, 0);
                    const WindowRecord* rec = find_window_record(gad_window);
                    if (rec != nullptr && rec->close_hook != nullptr) {
                        rec->close_hook(rec->close_ctx, gad_window);
                    }
                } else if (gad_kind == GadgetKind::Depth &&
                           (w.flags & ndk::WFLG_DEPTHGADGET) != 0 &&
                           in_rect(depth_box_rect(w.left, w.top, w.width, bar), x, y)) {
                    const WindowRecord* wrec = find_window_record(gad_window);
                    const ScreenRecord* srec =
                        wrec != nullptr ? find_screen_record(wrec->screen) : nullptr;
                    if (srec != nullptr && srec->first_window == gad_window) {
                        window_to_back(gad_window);
                    } else {
                        window_to_front(gad_window);
                    }
                } else if (gad_kind == GadgetKind::Zoom && (w.flags & ndk::WFLG_HASZOOM) != 0 &&
                           in_rect(zoom_box_rect(w.left, w.top, w.width, w.flags, bar), x, y)) {
                    zip_window(gad_window);
                }
            }
        }
    }

    bool menu_right = false;
    if ((pressed & kMouseRight) != 0 && !menu_.active && open_dm_request(b)) {
        menu_right = true;
        dm_press_ = true;
    } else if ((pressed & kMouseRight) != 0 && !menu_.active && menu_strip_ready(b)) {
        menu_right = enter_menu_mode(b, x, y);
    }
    if ((released & kMouseRight) != 0 && dm_press_) {
        menu_right = true;
        dm_press_ = false;
    }
    if (menu_.active) {
        menu_right = true;
        if ((released & kMouseRight) != 0) {
            release_menu(b, x, y);
        } else if (moved) {
            hover_menu(b, x, y);
        }
    }

    if (active_window_ != 0) {
        if ((pressed & kMouseLeft) != 0 && !left_press_consumed) {
            post_mouse_button(ndk::SELECTDOWN);
        }
        if ((released & kMouseLeft) != 0 && !left_release_consumed) {
            post_mouse_button(ndk::SELECTUP);
        }
        if ((pressed & kMouseRight) != 0 && !menu_right) {
            post_mouse_button(ndk::MENUDOWN);
        }
        if ((released & kMouseRight) != 0 && !menu_right) {
            post_mouse_button(ndk::MENUUP);
        }
        if ((pressed & kMouseMiddle) != 0) {
            post_mouse_button(ndk::MIDDLEDOWN);
        }
        if ((released & kMouseMiddle) != 0) {
            post_mouse_button(ndk::MIDDLEUP);
        }
    }

    if (moved && !dragging && !menu_right && active_window_ != 0) {
        const WindowView w = load_window(b, active_window_);
        if (w.ok && (w.flags & ndk::WFLG_REPORTMOUSE) != 0) {
            const WindowRecord* rec = find_window_record(active_window_);
            if (rec != nullptr && !mouse_moves_full(*rec)) {
                post_intuimessage(active_window_, ndk::IDCMP_MOUSEMOVE, 0);
            }
        }
    }
}

// Shows the screens whose DisplayBeep flash is over in their own colours
// again. What a batch has half drawn is not shown: the next poll does it.
// The clock is the system time, which a program may set back: a flash that
// has longer to go than any lasts is over too.
void Intuition::end_flashes(u64 now) {
    if (batching() || machine_ == nullptr) {
        return;
    }
    bool ended = false;
    Bus b(*machine_);
    for (ScreenRecord& rec : screen_records_) {
        if (rec.flash_until == 0 ||
            !(now >= rec.flash_until || rec.flash_until - now > kFlashUs)) {
            continue;
        }
        if (!rec.surface.deep && rec.addr != 0) {
            if (rec.colors != 0 && graphics_ != nullptr) {
                const u32 high = b.r16(rec.colors);
                const u32 low = rec.low_colors != 0 ? b.r16(rec.low_colors) : 0;
                const u32 flash = beep_colour(rec.beep_high);
                if (high == flash && (rec.low_colors == 0 || low == flash)) {
                    b.w16(rec.colors, rec.beep_high);
                    if (rec.low_colors != 0) {
                        b.w16(rec.low_colors, rec.beep_low);
                    }
                    graphics_->set_view_colour(b, rec.addr + ndk::sc_ViewPort, 0,
                                               rec.beep_high, rec.beep_low);
                }
            }
            b.w16(rec.addr + ndk::sc_Flags,
                  b.r16(rec.addr + ndk::sc_Flags) & ~kBeepingFlag);
        }
        rec.flash_until = 0;
        ended = true;
    }
    if (ended) {
        publish_view();
        refresh_screen(front_);
    }
}

void Intuition::intui_ticks() {
    constexpr u64 kTickUs = 100000;
    if (clock_ == nullptr || machine_ == nullptr) {
        return;
    }
    const u64 now = clock_();
    end_flashes(now);
    if (now - last_tick_us_ < kTickUs) {
        return;
    }
    last_tick_us_ = now;
    InputItem item;
    item.kind = InputItem::Kind::Tick;
    queue_input(item);
}

void Intuition::do_tick() {
    show_waited_pointers();
    repeat_arrow();
    if (custom_.gadget != 0) {
        if (!window_open(custom_.window)) {
            drop_custom_gadget();
        } else {
            Bus b(*machine_);
            const u32 held = (buttons_ & kMouseLeft) != 0 ? IEQUALIFIER_LEFTBUTTON : 0;
            begin_batch();
            custom_input(b, mouse_x_, mouse_y_, IECODE_NOBUTTON, held, IECLASS_TIMER);
            end_batch();
        }
    }
    report_help();
    const u32 window = active_window_;
    if (window == 0 || (window_idcmp(window) & ndk::IDCMP_INTUITICKS) == 0 ||
        tick_outstanding(window)) {
        return;
    }
    post_intuimessage(window, ndk::IDCMP_INTUITICKS, 0);
}

// body of: HelpControl help_control
void Intuition::help_control_body(u32 window, u32 flags) {
    WindowRecord* const rec = window_open(window) ? find_window_record(window) : nullptr;
    if (rec == nullptr) {
        return;
    }
    const u32 group = rec->help_group;
    const bool on = (flags & ndk::HC_GADGETHELP) != 0;
    rec->gadget_help = on;
    for (WindowRecord& other : window_records_) {
        if (other.addr != 0 && group != 0 && other.help_group == group) {
            other.gadget_help = on;
        }
    }
    // Whatever the pointer is over is news.
    help_ = Help{};
    help_x_ = -1;
}

Intuition::Help Intuition::help_under_pointer() {
    const u32 over = input_screen_ != 0 ? window_at(mouse_x_, mouse_y_) : 0;
    const WindowRecord* rec = window_open(over) ? find_window_record(over) : nullptr;
    const WindowRecord* active =
        window_open(active_window_) ? find_window_record(active_window_) : nullptr;
    if (rec == nullptr || active == nullptr || !rec->gadget_help || !active->gadget_help ||
        (rec != active && (rec->help_group == 0 || rec->help_group != active->help_group))) {
        return {};
    }
    Help out{over, over, 0};
    Bus b(*machine_);
    const WindowView w = load_window(b, over);
    u32 gadget = w.ok && !blocked(over) ? w.first_gadget : 0;
    for (ListLoop loop; gadget != 0 && !loop.met(gadget);) {
        const u32 next = b.r32(gadget + ndk::gg_NextGadget);
        const bool helps = (b.r16(gadget + ndk::gg_Flags) & ndk::GFLG_EXTENDED) != 0 &&
                           (b.r32(gadget + ndk::gg_MoreFlags) & ndk::GMORE_GADGETHELP) != 0;
        const u32 type = b.r16(gadget + ndk::gg_GadgetType) & ndk::GTYP_GTYPEMASK;
        const Rect box = resolve_gadget_box(b, w, gadget);
        const i32 x = mouse_x_ - w.left;
        const i32 y = mouse_y_ - w.top;
        if (!b.ok()) {
            break;
        }
        if (helps && in_rect(box, x, y)) {
            u32 result = ndk::GMR_HELPHIT;
            const u32 cl =
                type == ndk::GTYP_CUSTOMGADGET ? boopsi_.custom_dispatcher(gadget) : 0;
            if (const u32 info =
                    cl != 0 ? make_gadget_info(over, gadget_request(b, over, gadget).requester)
                            : 0;
                info != 0) {
                const u32 test[] = {ndk::GM_HELPTEST, info, pack_point(x - box.x0, y - box.y0)};
                result = boopsi_.send(cl, gadget, test, 3);
                free_gadget_info(info);
                if (!window_open(over)) {
                    return {};
                }
            }
            if (result != 0) {
                return Help{over, gadget, static_cast<u16>(result), result};
            }
        }
        gadget = next;
    }
    return out;
}

void Intuition::report_help() {
    if (menu_.active || drag_ != Drag::None || custom_.gadget != 0 ||
        (help_x_ == mouse_x_ && help_y_ == mouse_y_ && help_active_ == active_window_)) {
        return;
    }
    help_x_ = mouse_x_;
    help_y_ = mouse_y_;
    help_active_ = active_window_;
    const Help now = help_under_pointer();
    if (now == help_) {
        return;
    }
    const Help before = help_;
    help_ = now;
    if (before.window != 0 && before.window != now.window) {
        post_intuimessage(before.window, ndk::IDCMP_GADGETHELP, 0);
    }
    if (now.window != 0) {
        post_intuimessage(now.window, ndk::IDCMP_GADGETHELP, now.code, now.address);
    }
}

template <typename Match>
u32 Intuition::unreplied(u32 window, Match match) const {
    Bus b(*machine_);
    return static_cast<u32>(
        std::count_if(messages_.begin(), messages_.end(), [&](const TrackedMessage& tracked) {
            return b.r32(tracked.message + ndk::im_IDCMPWindow) == window &&
                   match(b, tracked.message);
        }));
}

bool Intuition::tick_outstanding(u32 window) const {
    return unreplied(window, [](Bus& b, u32 message) {
               return b.r32(message + ndk::im_Class) == ndk::IDCMP_INTUITICKS;
           }) != 0;
}

bool Intuition::repeats_full(const WindowRecord& rec) const {
    return unreplied(rec.addr, [](Bus& b, u32 message) {
               const u32 idcmp_class = b.r32(message + ndk::im_Class);
               return (idcmp_class == ndk::IDCMP_RAWKEY ||
                       idcmp_class == ndk::IDCMP_VANILLAKEY) &&
                      (b.r16(message + ndk::im_Qualifier) & IEQUALIFIER_REPEAT) != 0;
           }) >= rec.repeat_queue;
}

bool Intuition::mouse_moves_full(const WindowRecord& rec) const {
    return unreplied(rec.addr, [](Bus& b, u32 message) {
               return b.r32(message + ndk::im_Class) == ndk::IDCMP_MOUSEMOVE;
           }) >= static_cast<u16>(rec.mouse_queue);
}

void Intuition::wheel_now(i32 steps) {
    if (steps == 0 || active_window_ == 0) {
        return;
    }
    // Over a gadtools gadget that scrolls, such as a list view, the wheel
    // scrolls it, as on later systems.
    if (gadget_wheel_ != nullptr && window_at(mouse_x_, mouse_y_) == active_window_) {
        Bus b(*machine_);
        const WindowView w = load_window(b, active_window_);
        u32 gadget = w.ok ? w.first_gadget : 0;
        for (ListLoop loop; gadget != 0 && !loop.met(gadget);) {
            const u32 type = b.r16(gadget + ndk::gg_GadgetType);
            const u32 next = b.r32(gadget + ndk::gg_NextGadget);
            if (!b.ok()) {
                break;
            }
            if ((type & ndk::GTYP_GADTOOLS) != 0 &&
                in_rect(resolve_gadget_box(b, w, gadget), mouse_x_ - w.left,
                        mouse_y_ - w.top)) {
                const u32 over = active_window_;
                LockSet locks(*exec_);
                if (!take_window(locks, over) || active_window_ != over) {
                    return;
                }
                if (locks.waited()) {
                    wheel_now(steps);
                    return;
                }
                // Drawn as one change, as a click's redrawing is.
                begin_batch();
                u16 code = 0;
                bool report = false;
                const u32 window = active_window_;
                const bool taken =
                    gadget_wheel_(gadget_renderer_ctx_, window, gadget, steps, code, report);
                end_batch();
                if (taken) {
                    // A slider or scroller tells the program, as when a
                    // drag of its knob ends.
                    if (report) {
                        post_intuimessage(window, ndk::IDCMP_GADGETUP, code, gadget);
                    }
                    return;
                }
            }
            gadget = next;
        }
    }
    if (wheel_custom_gadget(active_window_, steps)) {
        return;
    }
    const u16 code = steps > 0 ? static_cast<u16>(ndk::NM_WHEEL_UP)
                               : static_cast<u16>(ndk::NM_WHEEL_DOWN);
    const i64 abs_steps = steps > 0 ? static_cast<i64>(steps) : -static_cast<i64>(steps);
    const WindowRecord* rec = find_window_record(active_window_);
    const bool unasked = rec != nullptr && rec->takes_wheel;
    for (i64 i = 0; i < abs_steps; ++i) {
        if (!post_intuimessage(active_window_, ndk::IDCMP_RAWKEY, code, 0, 0, 0, unasked)) {
            break;
        }
    }
}

void Intuition::take_wheel(u32 window) {
    if (WindowRecord* rec = find_window_record(window); rec != nullptr) {
        rec->takes_wheel = true;
    }
}

u32 Intuition::window_idcmp(u32 window) const {
    if (!window_open(window)) {
        return 0;
    }
    Bus b(*machine_);
    const u32 idcmp = b.r32(window + ndk::wd_IDCMPFlags);
    return b.ok() ? idcmp : 0;
}

bool Intuition::wants_keys(u32 window) const {
    return (window_idcmp(window) & kKeyClasses) != 0 || console_has_keys(window);
}

bool Intuition::console_has_keys(u32 window) const {
    const WindowRecord* rec = window_open(window) ? find_window_record(window) : nullptr;
    return rec != nullptr && rec->console_hook != nullptr &&
           (window_idcmp(window) & kKeyClasses) == 0;
}

bool Intuition::typed_character(u16 code, u16 qualifier, u8& character) {
    return (code & IECODE_UP_PREFIX) == 0 && keymaps_ != nullptr &&
           keymaps_->map_vanilla(code, qualifier, &character, 1) == 1;
}

void Intuition::raw_key_now(u16 code, u16 qualifier) {
    // A key a gadget took as it ended itself has its release swallowed
    // while its requester stays up, or when it was a window gadget.
    if ((code & IECODE_UP_PREFIX) == 0) {
        swallow_up_ = SwallowUp{};
    } else if (swallow_up_.window != 0 &&
               swallow_up_.code == (code & ~IECODE_UP_PREFIX)) {
        Bus b(*machine_);
        Block block;
        const bool held = swallow_up_.requester == 0 ||
                          active_request(b, swallow_up_.window, swallow_up_.requester, block);
        if (held) {
            return;
        }
    }
    // An active BOOPSI gadget takes every key but those that change the
    // screen in front and F12, as a string gadget edits with them.
    const bool reserved_key =
        is_screen_key(code, qualifier) || (code & ~IECODE_UP_PREFIX) == kRawF12;
    if (custom_.gadget != 0 && window_open(custom_.window) && !reserved_key) {
        Bus b(*machine_);
        const u32 gadget = custom_.gadget;
        const u32 window = custom_.window;
        const u32 requester = gadget_request(b, window, gadget).requester;
        custom_input(b, mouse_x_, mouse_y_, code, qualifier, IECLASS_RAWKEY);
        if ((code & IECODE_UP_PREFIX) == 0 && custom_.gadget != gadget) {
            swallow_up_ = SwallowUp{static_cast<u16>(code), window, requester};
        }
        return;
    }
    if (string_.gadget != 0 && window_open(string_.window) && !reserved_key) {
        const u32 gadget = string_.gadget;
        const u32 window = string_.window;
        Bus b(*machine_);
        const u32 requester = gadget_request(b, window, gadget).requester;
        string_raw_key(code, qualifier);
        if ((code & IECODE_UP_PREFIX) == 0 && string_.gadget != gadget) {
            swallow_up_ = SwallowUp{static_cast<u16>(code), window, requester};
        }
        return;
    }
    if (take_command_key(code, qualifier)) {
        return;
    }
    const u32 idcmp = window_idcmp(active_window_);
    if ((idcmp & kKeyClasses) == 0) {
        // Its console's, if it has one.
        post_intuimessage(active_window_, ndk::IDCMP_RAWKEY, code, 0, 0, qualifier);
        return;
    }
    if ((qualifier & IEQUALIFIER_REPEAT) != 0) {
        const WindowRecord* rec = find_window_record(active_window_);
        if (rec == nullptr || repeats_full(*rec)) {
            return;
        }
    }
    if ((idcmp & ndk::IDCMP_RAWKEY) != 0) {
        post_intuimessage(active_window_, ndk::IDCMP_RAWKEY, code, 0, 0, qualifier);
        return;
    }
    u8 character = 0;
    if ((idcmp & ndk::IDCMP_VANILLAKEY) != 0 && typed_character(code, qualifier, character)) {
        post_intuimessage(active_window_, ndk::IDCMP_VANILLAKEY, character, 0, 0, qualifier);
    }
}

}
