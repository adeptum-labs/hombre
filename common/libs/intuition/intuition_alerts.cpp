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

namespace hombre {

using namespace intuition_detail;

// Reads an alert message: each line a word x, a byte baseline y, the text
// to its zero and a byte that is not zero when another line follows. All
// of it byte by byte, as a line may start at an odd address. False on a
// bus fault.
bool Intuition::read_alert_lines(Bus& b, u32 at, AlertLine* lines, u32& count) {
    count = 0;
    while (at != 0 && count < kMaxAlertLines) {
        AlertLine& line = lines[count];
        line.x = static_cast<i32>((b.r8(at) << 8) | b.r8(at + 1));
        line.y = static_cast<i32>(b.r8(at + 2));
        const u32 text = at + 3;
        u32 n = 0;
        for (; n < kMaxAlertLineBytes; ++n) {
            const u32 c = b.r8(text + n);
            if (!b.ok()) {
                return false;
            }
            if (c == 0) {
                break;
            }
            if (n < kAlertColumns) {
                line.text[n] = static_cast<u8>(c);
            }
        }
        line.length = n < kAlertColumns ? n : kAlertColumns;
        ++count;
        if (n == kMaxAlertLineBytes) {
            break;
        }
        const u32 more = b.r8(text + n + 1);
        if (!b.ok()) {
            return false;
        }
        if (more == 0) {
            break;
        }
        at = text + n + 2;
    }
    return b.ok();
}

// body of: DisplayAlert display_alert TimedDisplayAlert timed_display_alert
// The result: 1 for TRUE, 0 for FALSE, -1 when reading the message faulted
// and the run ends. A time of kNoTimeout leaves the alert up until it is
// answered; any other time brings it down by itself.
i32 Intuition::display_alert_body(u32 number, u32 string, u32 height, u64 timeout_us) {
    Bus b(*machine_);
    AlertLine lines[kMaxAlertLines];
    u32 count = 0;
    if (!read_alert_lines(b, string, lines, count)) {
        return -1;
    }
    if (timeout_us == 0) {
        return 0;
    }
    const bool dead_end = (number & ndk::DEADEND_ALERT) != 0;
    // A dead end waits too when it has a time, for it comes down by itself.
    const bool waits = !dead_end || timeout_us != kNoTimeout;
    const u32 task = exec_->this_task();
    // Alerts block each other out. A recovery alert waits for input, which
    // the input task takes once nobody holds IntuitionBase's lock.
    if (alert_.claimed || alert_.screen != 0 || alert_.waiter != 0) {
        return 0;
    }
    if (!dead_end && (task == 0 || on_input_task() || holds_input_lock())) {
        return 0;
    }
    // Claimed before anything that can yield, so no second alert starts.
    alert_ = Alert{0, waits ? task : 0, false, false, true};
    if (!waits) {
        exec_->set_signal(0, kAlertSignal);
    }
    const u32 screen = open_alert_screen(height);
    ScreenRecord* rec = screen != 0 && alert_.claimed ? find_screen_record(screen) : nullptr;
    if (rec == nullptr) {
        // No screen, or the alert was ended while its screen opened.
        if (screen != 0) {
            close_screen(screen);
        }
        if (alert_.claimed && alert_.screen == 0) {
            alert_ = Alert{};
        }
        return 0;
    }
    alert_.screen = screen;
    // A dead end stays when its program ends; a recovery alert goes with it.
    if (!waits) {
        rec->owner = 0;
    }
    rec->program = 0;
    publish_view();
    draw_alert(*rec, dead_end, lines, count, height);
    LogLine()
        .text(dead_end ? "intuition: dead-end alert shown" : "intuition: recovery alert shown")
        .send();
    return waits && wait_for_alert(task, timeout_us) && !dead_end ? 1 : 0;
}

// Waits as the task the alert was claimed for until it is answered or its time
// is up, which takes it down. Whether the left button answered it.
bool Intuition::wait_for_alert(u32 task, u64 timeout_us) {
    const u64 deadline =
        timeout_us == kNoTimeout ? kNoTimeout : exec_->now_us() + timeout_us;
    while (alert_.waiter == task && !alert_.answered) {
        u64 left_us = kNoTimeout;
        if (deadline != kNoTimeout) {
            const u64 now = exec_->now_us();
            left_us = now < deadline ? deadline - now : 0;
        }
        if (left_us == 0 || exec_->wait_for(kAlertSignal, left_us) == 0) {
            // The time is up, or this task cannot wait or is ending.
            if (alert_.waiter == task) {
                end_alert(false);
            }
            break;
        }
    }
    if (alert_.waiter != task) {
        return false;
    }
    const bool left = alert_.left;
    alert_ = Alert{};
    return left;
}

// The alert's display: a quiet High Res screen of one plane in front of
// the others, as tall as the mode or the alert, whichever is taller.
u32 Intuition::open_alert_screen(u32 height) {
    const display_modes::Mode* mode =
        display_modes::find(on_this_machine(display_modes::kHires));
    const u32 rows = mode != nullptr && mode->height > height ? mode->height : height;
    constexpr u32 kTags = 8;
    const u32 items[kTags][2] = {
        {ndk::SA_Width, 640},
        {ndk::SA_Height, rows},
        {ndk::SA_Depth, 1},
        {ndk::SA_DisplayID, display_modes::kHires},
        {ndk::SA_Quiet, 1},
        {ndk::SA_ShowTitle, 0},
        {ndk::SA_Draggable, 0},
        {ndk::TAG_DONE, 0},
    };
    const u32 tags = exec_->alloc_mem(kTags * 8, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (tags == 0) {
        return 0;
    }
    Bus b(*machine_);
    for (u32 i = 0; i < kTags; ++i) {
        b.w32(tags + i * 8, items[i][0]);
        b.w32(tags + i * 8 + 4, items[i][1]);
    }
    const u32 screen = b.ok() ? open_screen(0, tags) : 0;
    exec_->free_mem(tags, kTags * 8);
    return screen;
}

// Black, with a frame round the alert's rows and its lines in topaz 8, in
// amber for an alert the system recovers from and red for a dead end.
void Intuition::draw_alert(ScreenRecord& rec, bool dead_end, const AlertLine* lines,
                           u32 count, u32 height) {
    write_colormap_rgb(rec, 0, 0x000000);
    write_colormap_rgb(rec, 1, dead_end ? kDeadEndRed : kRecoveryAmber);
    palette_written(rec);
    const u32 rp = rec.backdrop_rp;
    const i32 right = static_cast<i32>(rec.width) - 1;
    const i32 bottom = static_cast<i32>(height) - 1;
    graphics_->set_pens(rp, 1, 0, ndk::JAM1);
    if (height >= 2 * kAlertFrameRows + 1) {
        graphics_->rect_fill(rp, 0, 0, right, kAlertFrameRows - 1);
        graphics_->rect_fill(rp, 0, bottom - kAlertFrameRows + 1, right, bottom);
        graphics_->rect_fill(rp, 0, 0, kAlertFrameColumns - 1, bottom);
        graphics_->rect_fill(rp, right - kAlertFrameColumns + 1, 0, right, bottom);
    }
    graphics_->set_font(rp, graphics_->topaz_font());
    for (u32 i = 0; i < count; ++i) {
        if (lines[i].length != 0) {
            graphics_->move(rp, lines[i].x, lines[i].y);
            graphics_->text(rp, lines[i].text, lines[i].length);
        }
    }
    compose(rec.addr, Rect{0, 0, right, static_cast<i32>(rec.height) - 1});
}

// The alert is answered: its screen goes and the task waiting for it
// wakes. Nobody waits for a dead end, so nothing of it stays. Where
// nothing may wait, the screen closes later.
void Intuition::end_alert(bool left, bool later) {
    const u32 screen = alert_.screen;
    const u32 waiter = alert_.waiter;
    alert_.answered = true;
    alert_.left = left;
    alert_.screen = 0;
    // Nothing of a dead end stays before the change below can yield, so an
    // alert posted meanwhile is its own.
    if (waiter == 0) {
        alert_ = Alert{};
    }
    if (screen != 0) {
        alert_closing_ = screen;
        const Change close{Change::Kind::CloseScreen, screen};
        if (later) {
            ask_later(close);
        } else {
            ask_change(close);
        }
    }
    if (waiter != 0) {
        exec_->signal_task(waiter, kAlertSignal);
    }
}

// The front screen but the alert's own.
u32 Intuition::usual_front() const {
    for (const u32 screen : screens_) {
        if (screen != alert_.screen) {
            return screen;
        }
    }
    return 0;
}

// An alert is answered by the input task, which needs the locks of every
// screen: a caller that holds one of them, IntuitionBase's included, would
// wait for an answer that cannot come.
bool Intuition::holds_input_lock() const {
    LockSet locks(*exec_);
    locks.add(ibase_lock_);
    for (const u32 screen : screens_) {
        screen_locks(locks, screen);
    }
    return locks.holds_any();
}

}
