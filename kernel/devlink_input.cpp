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

#include "devlink_input.hpp"

#include "amiga/run.hpp"
#include "monitor.hpp"
#include "usb_keyboard.hpp"

#include "../common/devlink/input_player.hpp"
#include "../common/hid_merge.hpp"
#include "../common/monitor/bitmap_surface.hpp"
#include "../common/serial.hpp"

namespace hombre {
namespace {

// The tick owns Idle and Posted, the pump Taken, Done and the release:
// Posted means the events wait for the pump to start them, Taken that they
// are being played, Done that the answer waits to be taken.
enum : u32 { kIdle = 0, kPosted = 1, kTaken = 2, kDone = 3 };

constinit devlink::InputEvent posted_events[devlink::kMaxInputEvents]{};
constinit usize posted_count = 0;
constinit u32 posted_conn = 0;
constinit u32 last_played = 0;
constinit u32 state = kIdle;
// The tick adds one per cancel, the pump keeps the last it saw.
constinit u32 cancels = 0;
constinit u32 seen_cancels = 0;
// The 8-byte held key report packed big-endian, for readers outside the
// pump, and the sticks of ports 1 and 2.
constinit u64 held = 0;
constinit u8 link_sticks[2] = {};
constinit devlink::InputPlayer player{};
// An INPUT has started and its release has not finished yet.
constinit bool dirty = false;
constinit bool releasing = false;
constinit bool log_release = false;
// The INPUT a cancel found waiting or playing, which the release drops; one
// posted after the cancel was seen is played once the release is over.
constinit bool drop_posted = false;
// Set while a processor pumps: usb_pump_from_interrupt also runs in a task
// when no timer does, and interrupts may cut a pump short.
constinit bool running = false;

template <usize N>
bool same_report(const u8 (&a)[N], const u8 (&b)[N]) {
    for (usize i = 0; i < N; ++i) {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

// The filter real devices' reports go through and the report queues. A
// report the filter changed and a full ring refused is offered again as it
// was filtered, so the filter sees it only once.
struct LinkSink : devlink::InputSink {
    const UsbFilter* filter = nullptr;
    bool queue = true;
    u8 offered_key[8] = {};
    u8 filtered_key[8] = {};
    bool key_refused = false;
    u8 offered_mouse[4] = {};
    u8 filtered_mouse[4] = {};
    bool mouse_refused = false;

    bool key(const u8 (&report)[8]) override {
        if (!queue) {
            return filter_key(report);
        }
        u8 raw[8];
        __builtin_memcpy(raw, report, sizeof raw);
        if (key_refused && same_report(offered_key, report)) {
            __builtin_memcpy(raw, filtered_key, sizeof raw);
        } else {
            key_refused = false;
            if (filter != nullptr && !filter->key(raw)) {
                return true;
            }
        }
        if (!usb_queue_key_report_from(hid::kLinkSource, raw)) {
            __builtin_memcpy(offered_key, report, sizeof offered_key);
            __builtin_memcpy(filtered_key, raw, sizeof filtered_key);
            key_refused = true;
            return false;
        }
        key_refused = false;
        return true;
    }

    bool mouse(const u8 (&report)[4]) override {
        if (!queue) {
            return filter_mouse(report);
        }
        u8 raw[4];
        __builtin_memcpy(raw, report, sizeof raw);
        if (mouse_refused && same_report(offered_mouse, report)) {
            __builtin_memcpy(raw, filtered_mouse, sizeof raw);
        } else {
            mouse_refused = false;
            if (filter != nullptr && !filter->mouse(raw, 4)) {
                return true;
            }
        }
        if (!usb_queue_mouse_report_from(hid::kLinkSource, raw)) {
            __builtin_memcpy(offered_mouse, report, sizeof offered_mouse);
            __builtin_memcpy(filtered_mouse, raw, sizeof filtered_mouse);
            mouse_refused = true;
            return false;
        }
        mouse_refused = false;
        return true;
    }

    void frame(u32& width, u32& height) override {
        if (monitor_window_open()) {
            width = kMonitorWidth;
            height = kMonitorHeight;
            return;
        }
        m68k_pointer_frame(width, height);
    }

    bool forget_keys() override {
        if (queue) {
            return usb_release_source(hid::kLinkSource, true, false);
        }
        u8 zero[8] = {};
        if (filter != nullptr) {
            (void)filter->key(zero);
        }
        return true;
    }

    bool forget_buttons() override {
        if (queue) {
            return usb_release_source(hid::kLinkSource, false, true);
        }
        u8 zero[4] = {};
        if (filter != nullptr) {
            (void)filter->mouse(zero, 4);
        }
        return true;
    }

    void clear_refused() {
        key_refused = false;
        mouse_refused = false;
    }

private:
    bool filter_key(const u8 (&report)[8]) {
        if (filter == nullptr) {
            return true;
        }
        u8 raw[8];
        __builtin_memcpy(raw, report, sizeof raw);
        (void)filter->key(raw);
        return true;
    }

    bool filter_mouse(const u8 (&report)[4]) {
        if (filter == nullptr) {
            return true;
        }
        u8 raw[4];
        __builtin_memcpy(raw, report, sizeof raw);
        (void)filter->mouse(raw, 4);
        return true;
    }
};

constinit LinkSink sink{};

u32 load_state() {
    return __atomic_load_n(&state, __ATOMIC_ACQUIRE);
}

u32 load_cancels() {
    return __atomic_load_n(&cancels, __ATOMIC_ACQUIRE);
}

bool is_playing() {
    const u32 current = load_state();
    return current == kPosted || current == kTaken;
}

u64 pack_report(const u8 (&report)[8]) {
    u64 value = 0;
    for (u32 i = 0; i < 8; ++i) {
        value = value << 8 | report[i];
    }
    return value;
}

void publish() {
    u8 report[8];
    player.held_report(report);
    __atomic_store_n(&held, pack_report(report), __ATOMIC_RELEASE);
    __atomic_store_n(&link_sticks[0], player.stick(1), __ATOMIC_RELEASE);
    __atomic_store_n(&link_sticks[1], player.stick(2), __ATOMIC_RELEASE);
}

// A cancel seen for the first time releases whatever the player holds, and
// drops the INPUT that still waits or is being played.
void detect_cancel() {
    const u32 count = load_cancels();
    if (count == seen_cancels) {
        return;
    }
    seen_cancels = count;
    if (dirty || is_playing()) {
        releasing = true;
        log_release = log_release || player.holds();
        drop_posted = drop_posted || is_playing();
    }
}

void finish_cancelled() {
    const bool drop = drop_posted;
    drop_posted = false;
    if (!drop || !is_playing()) {
        return;
    }
    last_played = player.played();
    __atomic_store_n(&state, kDone, __ATOMIC_RELEASE);
}

void release_step(bool normal) {
    if (!player.release(sink)) {
        publish();
        return;
    }
    releasing = false;
    dirty = false;
    sink.clear_refused();
    publish();
    finish_cancelled();
    if (log_release && normal) {
        (void)serial::write_line_from_interrupt("devlink: let go of the held input");
    }
    log_release = false;
}

void start_posted(u64 now_us, bool normal) {
    if (normal) {
        usb_attach_link();
    }
    sink.clear_refused();
    player.start(posted_events, posted_count, now_us);
    dirty = true;
    __atomic_store_n(&state, kTaken, __ATOMIC_RELEASE);
}

void step_taken(u64 now_us) {
    if (!player.step(now_us, sink)) {
        publish();
        return;
    }
    last_played = player.played();
    publish();
    __atomic_store_n(&state, kDone, __ATOMIC_RELEASE);
}

void play_step(u64 now_us, bool normal) {
    const u32 current = load_state();
    if (current == kPosted) {
        start_posted(now_us, normal);
    } else if (current == kTaken) {
        step_taken(now_us);
    }
}

// Idle and Done have nothing to play; a cancel not yet seen or a release
// waiting for room in the rings still needs the pump.
bool pump_wanted() {
    const u32 current = load_state();
    const bool idle = current == kIdle || current == kDone;
    return !idle || load_cancels() != seen_cancels || releasing;
}

void pump(const UsbFilter* filter, u64 now_us, bool normal) {
    if (!pump_wanted()) {
        return;
    }
    if (__atomic_exchange_n(&running, true, __ATOMIC_ACQUIRE)) {
        return;
    }
    sink.filter = filter;
    sink.queue = normal;
    detect_cancel();
    if (releasing) {
        release_step(normal);
    } else {
        play_step(now_us, normal);
    }
    __atomic_store_n(&running, false, __ATOMIC_RELEASE);
}

}

devlink::InputEvent* devlink_input_begin() {
    if (load_state() != kIdle) {
        return nullptr;
    }
    return posted_events;
}

void devlink_input_commit(usize count, u32 conn) {
    posted_count = count;
    posted_conn = conn;
    __atomic_store_n(&state, kPosted, __ATOMIC_RELEASE);
}

bool devlink_input_done(u32& conn, u32& played) {
    if (load_state() != kDone) {
        return false;
    }
    conn = posted_conn;
    played = last_played;
    __atomic_store_n(&state, kIdle, __ATOMIC_RELEASE);
    return true;
}

void devlink_input_cancel() {
    (void)__atomic_fetch_add(&cancels, 1u, __ATOMIC_RELEASE);
}

void devlink_input_held_report(u8 (&out)[8]) {
    const u64 value = __atomic_load_n(&held, __ATOMIC_ACQUIRE);
    for (u32 i = 0; i < 8; ++i) {
        out[i] = static_cast<u8>(value >> (8 * (7 - i)));
    }
}

void devlink_input_pump(const UsbFilter* filter, u64 now_us) {
    pump(filter, now_us, true);
}

void devlink_input_failsafe_pump(const UsbFilter* filter, u64 now_us) {
    // Whoever was pumping when the machine stopped never finishes.
    __atomic_store_n(&running, false, __ATOMIC_RELEASE);
    pump(filter, now_us, false);
}

u8 devlink_input_stick(u32 port) {
    if (port < 1 || port > 2) {
        return 0;
    }
    return __atomic_load_n(&link_sticks[port - 1], __ATOMIC_ACQUIRE);
}

}
