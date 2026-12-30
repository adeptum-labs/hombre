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

#include "check.hpp"
#include "guest_rig.hpp"
#include "libs/gameport_device/gameport_device.hpp"
#include "libs/gameport_device/gameport_port.hpp"
#include "stick_bits.hpp"

using namespace guest_rig;
using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;

namespace {

// Takes the event that waits, or fails when none does.
GamePortEvent take_one(GamePort& port) {
    GamePortEvent event{};
    CHECK(port.take(event));
    return event;
}

void no_event(GamePort& port) {
    GamePortEvent event{};
    CHECK(!port.take(event));
}

void an_absolute_stick_reports_each_change() {
    GamePort port;
    port.set_type(GamePort::kAbsoluteStick, 0);
    GamePortTrigger trigger{};
    trigger.keys = 3;
    trigger.x_delta = 1;
    trigger.y_delta = 1;
    port.set_trigger(trigger);

    port.sample(0, 10);
    no_event(port);

    port.sample(kStickLeft, 12);
    GamePortEvent event = take_one(port);
    CHECK_EQ(event.code, 0xFF);
    CHECK_EQ(event.x, -1);
    CHECK_EQ(event.y, 0);
    CHECK_EQ(event.qualifier, 0);
    CHECK_EQ(event.frames, 2u);
    no_event(port);

    port.sample(kStickLeft, 13);
    no_event(port);

    port.sample(kStickLeft | kStickUp, 14);
    event = take_one(port);
    CHECK_EQ(event.x, -1);
    CHECK_EQ(event.y, -1);
    no_event(port);

    port.sample(0, 20);
    event = take_one(port);
    CHECK_EQ(event.x, 0);
    CHECK_EQ(event.y, 0);
    CHECK_EQ(event.frames, 6u);
    no_event(port);
}

void a_relative_stick_repeats() {
    GamePort port;
    port.set_type(GamePort::kRelativeStick, 0);
    GamePortTrigger trigger{};
    trigger.x_delta = 1;
    trigger.y_delta = 1;
    port.set_trigger(trigger);

    port.sample(0, 1);
    no_event(port);

    port.sample(kStickRight, 2);
    GamePortEvent event = take_one(port);
    CHECK_EQ(event.x, 1);
    CHECK_EQ(event.qualifier, 0x8000);
    no_event(port);

    port.sample(kStickRight, 3);
    event = take_one(port);
    CHECK_EQ(event.x, 1);
    CHECK_EQ(event.qualifier, 0x8000);
    no_event(port);

    port.sample(0, 4);
    no_event(port);

    // Five frames held make one event, on the fifth.
    port.set_type(GamePort::kRelativeStick, 0);
    trigger.x_delta = 5;
    trigger.y_delta = 5;
    port.set_trigger(trigger);
    port.sample(0, 1);
    no_event(port);
    for (u64 frame = 2; frame <= 5; ++frame) {
        port.sample(kStickRight, frame);
        no_event(port);
    }
    port.sample(kStickRight, 6);
    event = take_one(port);
    CHECK_EQ(event.x, 1);
    CHECK_EQ(event.qualifier, 0x8000);
    no_event(port);
}

void buttons_follow_the_trigger_keys() {
    GamePort port;
    port.set_type(GamePort::kAbsoluteStick, 0);
    GamePortTrigger trigger{};
    trigger.keys = 1;
    trigger.x_delta = 1;
    trigger.y_delta = 1;
    port.set_trigger(trigger);

    port.sample(kStickFire, 1);
    GamePortEvent event = take_one(port);
    CHECK_EQ(event.code, 0x68);
    CHECK_EQ(event.qualifier, 0x4000);
    no_event(port);

    port.sample(0, 2);
    no_event(port);

    port.set_type(GamePort::kAbsoluteStick, 0);
    trigger.keys = 2;
    port.set_trigger(trigger);
    port.sample(kStickFire, 1);
    no_event(port);
    port.sample(0, 2);
    event = take_one(port);
    CHECK_EQ(event.code, 0xE8);
    CHECK_EQ(event.qualifier, 0);
    no_event(port);

    port.set_type(GamePort::kAbsoluteStick, 0);
    trigger.keys = 1;
    port.set_trigger(trigger);
    port.sample(kStickFire2, 1);
    event = take_one(port);
    CHECK_EQ(event.code, 0x69);
    CHECK_EQ(event.qualifier, 0x2000);
    no_event(port);
}

void a_button_and_a_move_in_one_frame_are_one_event() {
    GamePort port;
    port.set_type(GamePort::kAbsoluteStick, 0);
    GamePortTrigger trigger{};
    trigger.keys = 3;
    trigger.x_delta = 1;
    trigger.y_delta = 1;
    port.set_trigger(trigger);

    port.sample(kStickLeft | kStickFire, 1);
    GamePortEvent event = take_one(port);
    CHECK_EQ(event.code, 0x68);
    CHECK_EQ(event.x, -1);
    no_event(port);
}

void the_timeout_reports_without_a_change() {
    GamePort port;
    port.set_type(GamePort::kAbsoluteStick, 0);
    GamePortTrigger trigger{};
    trigger.timeout = 10;
    trigger.x_delta = 1;
    trigger.y_delta = 1;
    port.set_trigger(trigger);

    port.sample(0, 1);
    for (u64 frame = 2; frame <= 10; ++frame) {
        port.sample(0, frame);
        no_event(port);
    }
    port.sample(0, 11);
    GamePortEvent event = take_one(port);
    CHECK_EQ(event.code, 0xFF);
    CHECK_EQ(event.frames, 10u);
    no_event(port);
}

void a_sample_counts_once_a_frame() {
    GamePort port;
    port.set_type(GamePort::kAbsoluteStick, 0);
    GamePortTrigger trigger{};
    trigger.keys = 3;
    trigger.x_delta = 1;
    trigger.y_delta = 1;
    port.set_trigger(trigger);

    port.sample(kStickLeft, 5);
    CHECK_EQ(port.count(), 1u);
    take_one(port);

    port.sample(kStickLeft, 5);
    CHECK_EQ(port.count(), 0u);

    port.sample(kStickRight, 6);
    GamePortEvent event = take_one(port);
    CHECK_EQ(event.frames, 1u);
    no_event(port);
}

void other_types_report_nothing() {
    const u8 types[] = {GamePort::kNone, GamePort::kMouse, GamePort::kAllocated};
    for (u8 type : types) {
        GamePort port;
        port.set_type(type, 0);
        GamePortTrigger trigger{};
        trigger.keys = 3;
        trigger.timeout = 1;
        trigger.x_delta = 1;
        trigger.y_delta = 1;
        port.set_trigger(trigger);
        for (u64 frame = 1; frame <= 20; ++frame) {
            port.sample(kStickLeft | kStickFire, frame);
            no_event(port);
        }
        CHECK_EQ(port.count(), 0u);
    }
}

void the_oldest_event_is_dropped() {
    GamePort port;
    port.set_type(GamePort::kAbsoluteStick, 0);
    GamePortTrigger trigger{};
    trigger.x_delta = 1;
    trigger.y_delta = 1;
    port.set_trigger(trigger);

    for (u64 frame = 1; frame <= 40; ++frame) {
        port.sample(frame % 2 == 1 ? kStickLeft : kStickRight, frame);
    }
    CHECK_EQ(port.count(), 32u);
    GamePortEvent event = take_one(port);
    CHECK_EQ(event.x, -1);
    CHECK_EQ(port.count(), 31u);
}

void a_new_type_starts_over() {
    GamePort port;
    port.set_type(GamePort::kAbsoluteStick, 0);
    GamePortTrigger trigger{};
    trigger.keys = 3;
    trigger.x_delta = 1;
    trigger.y_delta = 1;
    port.set_trigger(trigger);

    port.sample(kStickLeft, 1);
    CHECK_EQ(port.count(), 1u);

    port.set_type(GamePort::kAbsoluteStick, kStickLeft);
    CHECK_EQ(port.count(), 0u);
    port.sample(kStickLeft, 2);
    no_event(port);
}

constexpr u32 kCall = 0x1100;
constexpr u32 kStack = 0x8000;
constexpr u32 kData = 0x9000;
constexpr u32 kNames = 0x9800;
constexpr u32 kFreeStart = 0x10000;
constexpr u32 kUnitSize = 40;
constexpr u32 kBuf = 0x9400;
constexpr u32 kType = 0x9500;
constexpr u32 kTrigger = 0x9600;

Jit g_jit;
Exec g_exec;
GameportDevice g_gameport;
u8 g_sticks[2] = {0, 0};

bool fake_create(void*, u32) { return true; }
void fake_destroy(void*, u32) {}
bool fake_slice_over(void*) { return false; }
void fake_poll(void*) {}
bool fake_idle(void*) { return false; }
u64 fake_now_us(void* ctx) { return *static_cast<u64*>(ctx); }

u8 stick_of(void*, u32 port) { return g_sticks[port - 1]; }

// Guest memory, the Jit, exec on a host whose tasks never switch, and an
// open gameport.device. The test runs as the boot task.
class Rig : public GuestRig {
public:
    Rig() : GuestRig(g_jit, g_exec) {
        g_sticks[0] = 0;
        g_sticks[1] = 0;
        g_exec.set_task_host(TaskHost{fake_create, nullptr, fake_destroy, fake_slice_over,
                                      fake_poll, fake_idle, fake_now_us, &now_us});
        CHECK(g_exec.init(m, kFreeStart, kTestChipEnd, kTestGuestBytes));
        g_video_timing.init(fake_now_us, &now_us, VideoStandard::Pal);
        CHECK(g_gameport.init(m, g_exec, stick_of, nullptr));
        m.cpu.a[7] = kStack;
        run_as_task(kData);
        CHECK_EQ(exec(exec_lvo::CreateMsgPort), ExitReason::Halt);
        port = m.cpu.d[0];
        CHECK(port != 0);
        request = open(1);
    }

    u64 now_us = 5'250'000;
    u32 port = 0;
    u32 unit = 1;
    u32 request = 0;

    ExitReason exec(u32 offset) {
        m.cpu.a[7] = kStack;
        return call_to_halt(kCall, g_exec.exec_base(), offset);
    }

    // Opens the unit and returns its ioRequest, which the later requests use.
    u32 open(u32 which) {
        unit = which;
        m.cpu.a[0] = port;
        m.cpu.d[0] = IOSTD_SIZE;
        CHECK_EQ(exec(exec_lvo::CreateIORequest), ExitReason::Halt);
        const u32 req = m.cpu.d[0];
        CHECK(req != 0);
        put32(req + mn_ReplyPort, port);
        m.cpu.a[0] = str(kNames, "gameport.device");
        m.cpu.d[0] = which;
        m.cpu.a[1] = req;
        m.cpu.d[1] = 0;
        CHECK_EQ(exec(exec_lvo::OpenDevice), ExitReason::Halt);
        return req;
    }

    // SendIO of a request of its own, so that every reply lands on the port
    // once. The command, io_Data and io_Length go with it.
    void send(u16 command, u32 data, u32 length) {
        request = open(unit);
        put16(request + io_Command, command);
        put32(request + io_Data, data);
        put32(request + io_Length, length);
        put8(request + io_Flags, 0);
        m.cpu.a[1] = request;
        CHECK_EQ(exec(exec_lvo::SendIO), ExitReason::Halt);
    }

    void abort_io() {
        m.cpu.a[1] = request;
        CHECK_EQ(exec(exec_lvo::AbortIO), ExitReason::Halt);
    }

    // True once the request has been answered.
    bool done() {
        m.cpu.a[1] = request;
        CHECK_EQ(exec(exec_lvo::CheckIO), ExitReason::Halt);
        return m.cpu.d[0] != 0;
    }

    // One more frame, as the machine's poll would take.
    void next_frame() {
        now_us += 20000;
        g_gameport.tick();
    }

    void set_type(u8 type) {
        put8(kType, type);
        send(GPD_SETCTYPE, kType, 1);
        CHECK(done());
        CHECK_EQ(get8(request + io_Error), 0u);
    }

    void set_trigger(u16 keys, u16 timeout, u16 x_delta, u16 y_delta) {
        put16(kTrigger + gpt_Keys, keys);
        put16(kTrigger + gpt_Timeout, timeout);
        put16(kTrigger + gpt_XDelta, x_delta);
        put16(kTrigger + gpt_YDelta, y_delta);
        send(GPD_SETTRIGGER, kTrigger, GPT_SIZEOF);
        CHECK(done());
        CHECK_EQ(get8(request + io_Error), 0u);
    }

    // An absolute stick on unit 1 that reports a move of one pixel, with the
    // port's clock started.
    void an_absolute_stick_on_unit_one() {
        set_type(GamePort::kAbsoluteStick);
        set_trigger(0, 0, 1, 1);
        next_frame();
    }
};

void the_two_units_open_and_no_more() {
    Rig r;
    CHECK_EQ(r.get32(r.request + io_Device), g_gameport.device_base());
    CHECK_EQ(r.get32(r.request + io_Unit), g_gameport.device_base() + LIB_SIZE + kUnitSize);

    const u32 left = r.open(0);
    r.request = left;
    CHECK_EQ(r.get32(left + io_Unit), g_gameport.device_base() + LIB_SIZE);

    const u32 third = r.open(2);
    CHECK_EQ(static_cast<i8>(r.get8(third + io_Error)), IOERR_OPENFAIL);
}

void the_units_start_as_the_machine_leaves_them() {
    Rig r;
    r.send(GPD_ASKCTYPE, kType, 1);
    CHECK(r.done());
    CHECK_EQ(r.get8(r.request + io_Error), 0u);
    CHECK_EQ(r.get8(kType), 0u);  // unit 1: no controller

    r.request = r.open(0);
    r.send(GPD_ASKCTYPE, kType, 1);
    CHECK(r.done());
    CHECK_EQ(r.get8(kType), 1u);  // unit 0: a mouse

    r.request = r.open(1);
    r.set_type(3);
    r.send(GPD_ASKCTYPE, kType, 1);
    CHECK(r.done());
    CHECK_EQ(r.get8(kType), 3u);

    r.put8(kType, 9);
    r.send(GPD_SETCTYPE, kType, 1);
    CHECK(r.done());
    CHECK_EQ(static_cast<i8>(r.get8(r.request + io_Error)), GPDERR_SETCTYPE);

    r.send(GPD_ASKCTYPE, kType, 0);
    CHECK(r.done());
    CHECK_EQ(static_cast<i8>(r.get8(r.request + io_Error)), IOERR_BADLENGTH);
}

void the_trigger_round_trips() {
    Rig r;
    r.set_trigger(3, 7, 2, 5);

    for (u32 i = 0; i < GPT_SIZEOF; ++i) {
        r.put8(kTrigger + i, 0);
    }
    r.send(GPD_ASKTRIGGER, kTrigger, GPT_SIZEOF);
    CHECK(r.done());
    CHECK_EQ(r.get8(r.request + io_Error), 0u);
    CHECK_EQ(r.get16(kTrigger + gpt_Keys), 3u);
    CHECK_EQ(r.get16(kTrigger + gpt_Timeout), 7u);
    CHECK_EQ(r.get16(kTrigger + gpt_XDelta), 2u);
    CHECK_EQ(r.get16(kTrigger + gpt_YDelta), 5u);

    r.send(GPD_ASKTRIGGER, kTrigger, GPT_SIZEOF - 1);
    CHECK(r.done());
    CHECK_EQ(static_cast<i8>(r.get8(r.request + io_Error)), IOERR_BADLENGTH);

    r.send(GPD_SETTRIGGER, kTrigger, GPT_SIZEOF - 1);
    CHECK(r.done());
    CHECK_EQ(static_cast<i8>(r.get8(r.request + io_Error)), IOERR_BADLENGTH);
}

void a_read_waits_and_is_answered_when_the_port_reports() {
    Rig r;
    r.an_absolute_stick_on_unit_one();
    r.send(GPD_READEVENT, kBuf, ie_SIZEOF);
    CHECK(!r.done());

    // The first look at the port only starts its clock.
    r.next_frame();
    CHECK(!r.done());

    g_sticks[1] = kStickLeft;
    r.next_frame();
    CHECK(r.done());
    CHECK_EQ(r.get8(r.request + io_Error), 0u);
    CHECK_EQ(r.get32(r.request + io_Actual), ie_SIZEOF);
    CHECK_EQ(r.get8(kBuf + ie_Class), IECLASS_RAWMOUSE);
    CHECK_EQ(r.get8(kBuf + ie_SubClass), 1u);
    CHECK_EQ(r.get16(kBuf + ie_Code), 0xFFu);
    CHECK_EQ(static_cast<i16>(r.get16(kBuf + ie_X)), -1);
    CHECK_EQ(r.get32(kBuf + ie_NextEvent), 0u);
}

void two_events_fill_a_buffer_and_chain() {
    Rig r;
    r.an_absolute_stick_on_unit_one();
    g_sticks[1] = kStickLeft;
    r.next_frame();
    g_sticks[1] = kStickRight;
    r.next_frame();

    r.send(GPD_READEVENT, kBuf, 50);
    CHECK(r.done());
    CHECK_EQ(r.get8(r.request + io_Error), 0u);
    CHECK_EQ(r.get32(r.request + io_Actual), 44u);
    CHECK_EQ(r.get32(kBuf + ie_NextEvent), kBuf + ie_SIZEOF);
    CHECK_EQ(r.get32(kBuf + ie_SIZEOF + ie_NextEvent), 0u);

    r.send(GPD_READEVENT, kBuf, ie_SIZEOF - 1);
    CHECK(r.done());
    CHECK_EQ(static_cast<i8>(r.get8(r.request + io_Error)), IOERR_BADLENGTH);
}

void abort_io_answers_a_read_that_waits() {
    Rig r;
    r.an_absolute_stick_on_unit_one();
    r.send(GPD_READEVENT, kBuf, ie_SIZEOF);
    CHECK(!r.done());

    r.abort_io();
    CHECK_EQ(static_cast<i8>(r.get8(r.request + io_Error)), IOERR_ABORTED);
    CHECK(r.done());

    // The port still has its event, so the next read goes straight through.
    g_sticks[1] = kStickLeft;
    r.next_frame();
    r.send(GPD_READEVENT, kBuf, ie_SIZEOF);
    CHECK(r.done());
    CHECK_EQ(r.get8(r.request + io_Error), 0u);
}

void cmd_flush_answers_the_reads_of_the_unit() {
    Rig r;
    r.an_absolute_stick_on_unit_one();
    r.send(GPD_READEVENT, kBuf, ie_SIZEOF);
    CHECK(!r.done());

    r.send(CMD_FLUSH, 0, 0);
    CHECK(r.done());
    CHECK_EQ(r.get8(r.request + io_Error), 0u);
    CHECK_EQ(static_cast<i8>(r.get8(kBuf + ie_Class)), 0);

    // The read is gone, so the event is still there to be read.
    g_sticks[1] = kStickLeft;
    r.next_frame();
    r.send(GPD_READEVENT, kBuf, ie_SIZEOF);
    CHECK(r.done());
    CHECK_EQ(r.get8(r.request + io_Error), 0u);
}

void cmd_clear_drops_the_events_that_wait() {
    Rig r;
    r.an_absolute_stick_on_unit_one();
    g_sticks[1] = kStickLeft;
    r.next_frame();

    r.send(CMD_CLEAR, 0, 0);
    CHECK(r.done());
    CHECK_EQ(r.get8(r.request + io_Error), 0u);

    r.send(GPD_READEVENT, kBuf, ie_SIZEOF);
    CHECK(!r.done());
    r.next_frame();  // the stick has not moved since the event that is gone
    CHECK(!r.done());
}

void a_read_of_a_dropped_task_is_never_written() {
    Rig r;
    r.an_absolute_stick_on_unit_one();
    r.send(GPD_READEVENT, kBuf, ie_SIZEOF);
    CHECK(!r.done());
    g_gameport.drop_requests_of(kData);

    g_sticks[1] = kStickLeft;
    r.next_frame();
    CHECK(!r.done());
    CHECK_EQ(r.get32(kBuf + ie_Class), 0u);
}

void an_unknown_command_fails() {
    Rig r;
    r.send(200, kBuf, ie_SIZEOF);
    CHECK(r.done());
    CHECK_EQ(static_cast<i8>(r.get8(r.request + io_Error)), IOERR_NOCMD);
}

}  // namespace

int main() {
    an_absolute_stick_reports_each_change();
    a_relative_stick_repeats();
    buttons_follow_the_trigger_keys();
    a_button_and_a_move_in_one_frame_are_one_event();
    the_timeout_reports_without_a_change();
    a_sample_counts_once_a_frame();
    other_types_report_nothing();
    the_oldest_event_is_dropped();
    a_new_type_starts_over();
    the_two_units_open_and_no_more();
    the_units_start_as_the_machine_leaves_them();
    the_trigger_round_trips();
    a_read_waits_and_is_answered_when_the_port_reports();
    two_events_fill_a_buffer_and_chain();
    abort_io_answers_a_read_that_waits();
    cmd_flush_answers_the_reads_of_the_unit();
    cmd_clear_drops_the_events_that_wait();
    a_read_of_a_dropped_task_is_never_written();
    an_unknown_command_fails();
    return check::finish("test_gameport_device");
}
