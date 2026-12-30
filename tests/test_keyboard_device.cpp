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
#include "failing_memory.hpp"
#include "guest_rig.hpp"
#include "libs/keyboard_device/keyboard_device.hpp"

#include <cstring>

using namespace guest_rig;
using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;

namespace {

constexpr u32 kCall = 0x1100;
constexpr u32 kStack = 0x8000;
constexpr u32 kData = 0x9000;
constexpr u32 kNames = 0x9800;
constexpr u32 kFreeStart = 0x10000;
constexpr u32 kBuf = 0x9400;

Jit g_jit;
Exec g_exec;
KeyboardDevice g_keyboard;
u8 g_matrix[16];

bool fake_create(void*, u32) { return true; }
void fake_destroy(void*, u32) {}
bool fake_slice_over(void*) { return false; }
void fake_poll(void*) {}
bool fake_idle(void*) { return false; }
u64 fake_now_us(void* ctx) { return *static_cast<u64*>(ctx); }

void matrix_of(void*, u8 (&matrix)[16]) {
    __builtin_memcpy(matrix, g_matrix, sizeof g_matrix);
}

// Guest memory, the Jit, exec on a host whose tasks never switch, and an
// open keyboard.device. The test runs as the boot task.
class Rig : public GuestRig {
public:
    Rig() : GuestRig(g_jit, g_exec) {
        __builtin_memset(g_matrix, 0, sizeof g_matrix);
        g_exec.set_task_host(TaskHost{fake_create, nullptr, fake_destroy, fake_slice_over,
                                      fake_poll, fake_idle, fake_now_us, &now_us});
        CHECK(g_exec.init(m, kFreeStart, kTestChipEnd, kTestGuestBytes));
        CHECK(g_keyboard.init(m, g_exec, matrix_of, nullptr));
        m.cpu.a[7] = kStack;
        run_as_task(kData);
        CHECK_EQ(exec(exec_lvo::CreateMsgPort), ExitReason::Halt);
        port = m.cpu.d[0];
        CHECK(port != 0);
        request = open(0);
    }

    u64 now_us = 5'250'000;
    u32 port = 0;
    u32 request = 0;

    ExitReason exec(u32 offset) {
        m.cpu.a[7] = kStack;
        return call_to_halt(kCall, g_exec.exec_base(), offset);
    }

    // Opens the unit and returns its ioRequest, which the later requests use.
    u32 open(u32 which) {
        m.cpu.a[0] = port;
        m.cpu.d[0] = IOSTD_SIZE;
        CHECK_EQ(exec(exec_lvo::CreateIORequest), ExitReason::Halt);
        const u32 req = m.cpu.d[0];
        CHECK(req != 0);
        put32(req + mn_ReplyPort, port);
        m.cpu.a[0] = str(kNames, "keyboard.device");
        m.cpu.d[0] = which;
        m.cpu.a[1] = req;
        m.cpu.d[1] = 0;
        CHECK_EQ(exec(exec_lvo::OpenDevice), ExitReason::Halt);
        return req;
    }

    // SendIO of a request of its own, so that every reply lands on the port
    // once. The command, io_Data and io_Length go with it.
    void send(u16 command, u32 data, u32 length) {
        request = open(0);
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
};

void the_one_unit_opens() {
    Rig r;
    CHECK_EQ(r.get32(r.request + io_Device), g_keyboard.device_base());
    CHECK_EQ(r.get32(r.request + io_Unit), g_keyboard.device_base() + LIB_SIZE);

    const u32 second = r.open(1);
    CHECK_EQ(static_cast<i8>(r.get8(second + io_Error)), IOERR_OPENFAIL);
}

void readmatrix_copies_the_matrix() {
    Rig r;
    for (u32 i = 0; i < 16; ++i) {
        g_matrix[i] = static_cast<u8>(0x10 * (i + 1));
    }
    r.send(KBD_READMATRIX, kBuf, 16);
    CHECK(r.done());
    CHECK_EQ(r.get8(r.request + io_Error), 0u);
    CHECK_EQ(r.get32(r.request + io_Actual), 16u);
    for (u32 i = 0; i < 16; ++i) {
        CHECK_EQ(r.get8(kBuf + i), g_matrix[i]);
    }
}

void a_short_readmatrix_leaves_the_rest_alone() {
    Rig r;
    for (u32 i = 0; i < 16; ++i) {
        g_matrix[i] = static_cast<u8>(0x10 * (i + 1));
    }
    r.put8(kBuf + 13, 0xEE);
    r.send(KBD_READMATRIX, kBuf, 13);
    CHECK(r.done());
    CHECK_EQ(r.get8(r.request + io_Error), 0u);
    CHECK_EQ(r.get32(r.request + io_Actual), 13u);
    for (u32 i = 0; i < 13; ++i) {
        CHECK_EQ(r.get8(kBuf + i), g_matrix[i]);
    }
    CHECK_EQ(r.get8(kBuf + 13), 0xEEu);
}

void a_read_waits_and_a_key_answers_it() {
    Rig r;
    r.put32(kBuf + ie_TimeStamp, 0x12345678);
    r.put32(kBuf + ie_TimeStamp + 4, 0x12345678);
    r.send(KBD_READEVENT, kBuf, ie_SIZEOF);
    CHECK(!r.done());

    g_keyboard.key(0x20, 0x8001);
    CHECK(r.done());
    CHECK_EQ(r.get8(r.request + io_Error), 0u);
    CHECK_EQ(r.get32(r.request + io_Actual), ie_SIZEOF);
    CHECK_EQ(r.get8(kBuf + ie_Class), IECLASS_RAWKEY);
    CHECK_EQ(r.get16(kBuf + ie_Code), 0x20u);
    CHECK_EQ(r.get16(kBuf + ie_Qualifier), 0x0001u);
    CHECK_EQ(r.get32(kBuf + ie_NextEvent), 0u);
    CHECK_EQ(r.get32(kBuf + ie_TimeStamp), 0u);
    CHECK_EQ(r.get32(kBuf + ie_TimeStamp + 4), 0u);

    r.send(KBD_READEVENT, kBuf, ie_SIZEOF - 1);
    CHECK(r.done());
    CHECK_EQ(static_cast<i8>(r.get8(r.request + io_Error)), IOERR_BADLENGTH);
}

void a_key_nobody_reads_is_lost() {
    Rig r;
    g_keyboard.key(0x21, 0);
    r.send(KBD_READEVENT, kBuf, ie_SIZEOF);
    CHECK(!r.done());
    g_keyboard.key(0x22, 0);
    CHECK(r.done());
    CHECK_EQ(r.get16(kBuf + ie_Code), 0x22u);
}

// Shift and a letter in one report of the keyboard are two events at once.
void keys_between_two_reads_are_kept() {
    Rig r;
    r.send(KBD_READEVENT, kBuf, ie_SIZEOF);
    g_keyboard.key(0x60, 1);
    g_keyboard.key(0x20, 1);
    g_keyboard.key(0xA0, 1);
    g_keyboard.key(0xE0, 0);
    CHECK(r.done());
    CHECK_EQ(r.get16(kBuf + ie_Code), 0x60u);

    r.send(KBD_READEVENT, kBuf, ie_SIZEOF);
    CHECK(r.done());
    CHECK_EQ(r.get32(r.request + io_Actual), ie_SIZEOF);
    CHECK_EQ(r.get16(kBuf + ie_Code), 0x20u);
    CHECK_EQ(r.get16(kBuf + ie_Qualifier), 1u);

    // Room for more: the rest come linked.
    r.send(KBD_READEVENT, kBuf, 3 * ie_SIZEOF);
    CHECK(r.done());
    CHECK_EQ(r.get32(r.request + io_Actual), 2 * ie_SIZEOF);
    CHECK_EQ(r.get16(kBuf + ie_Code), 0xA0u);
    CHECK_EQ(r.get32(kBuf + ie_NextEvent), kBuf + ie_SIZEOF);
    CHECK_EQ(r.get16(kBuf + ie_SIZEOF + ie_Code), 0xE0u);
    CHECK_EQ(r.get32(kBuf + ie_SIZEOF + ie_NextEvent), 0u);

    r.send(KBD_READEVENT, kBuf, ie_SIZEOF);
    CHECK(!r.done());
}

void the_oldest_keys_make_room() {
    Rig r;
    r.send(KBD_READEVENT, kBuf, ie_SIZEOF);
    g_keyboard.key(0x01, 0);
    for (u32 i = 0; i < 40; ++i) {
        g_keyboard.key(static_cast<u8>(i), 0);
    }
    r.send(KBD_READEVENT, kBuf, ie_SIZEOF);
    CHECK(r.done());
    CHECK_EQ(r.get16(kBuf + ie_Code), 8u);
}

void cmd_clear_forgets_the_kept_keys() {
    Rig r;
    r.send(KBD_READEVENT, kBuf, ie_SIZEOF);
    g_keyboard.key(0x20, 0);
    g_keyboard.key(0x21, 0);
    r.send(CMD_CLEAR, 0, 0);
    CHECK(r.done());
    r.send(KBD_READEVENT, kBuf, ie_SIZEOF);
    CHECK(!r.done());
}

// Another program that starts to read later must not get this one's keys.
void the_kept_keys_go_with_their_reader() {
    for (const bool closes : {false, true}) {
        Rig r;
        r.send(KBD_READEVENT, kBuf, ie_SIZEOF);
        g_keyboard.key(0x20, 0);
        g_keyboard.key(0x21, 0);
        if (closes) {
            r.m.cpu.a[1] = r.open(0);
            CHECK_EQ(r.exec(exec_lvo::CloseDevice), ExitReason::Halt);
        } else {
            g_keyboard.drop_requests_of(kData);
        }
        g_keyboard.key(0x22, 0);
        r.send(KBD_READEVENT, kBuf, ie_SIZEOF);
        CHECK(!r.done());
    }
}

void waiting_reads_are_answered_in_order() {
    Rig r;
    r.send(KBD_READEVENT, kBuf, ie_SIZEOF);
    const u32 first = r.request;
    r.send(KBD_READEVENT, kBuf + 0x40, ie_SIZEOF);
    g_keyboard.key(0x20, 0);
    CHECK(!r.done());
    g_keyboard.key(0x21, 0);
    CHECK(r.done());
    CHECK_EQ(r.get16(r.get32(first + io_Data) + ie_Code), 0x20u);
    CHECK_EQ(r.get16(kBuf + 0x40 + ie_Code), 0x21u);
}

// A read whose buffer lies outside memory takes its key with it; the next
// read is answered with an event of its own, not with none.
void a_bad_buffer_leaves_the_next_read_waiting() {
    Rig r;
    r.send(KBD_READEVENT, 0xFFFFFF00, ie_SIZEOF);
    const u32 bad = r.request;
    r.send(KBD_READEVENT, kBuf, ie_SIZEOF);
    g_keyboard.key(0x20, 0);
    CHECK_EQ(r.get32(bad + io_Actual), 0u);
    CHECK(!r.done());
    g_keyboard.key(0x21, 0);
    CHECK(r.done());
    CHECK_EQ(r.get16(kBuf + ie_Code), 0x21u);
}

// DoIO would wait for good for a read that ended without a reply or IOF_QUICK.
void a_read_there_is_no_memory_for_ends_at_once() {
    Rig r;
    bool failed = false;
    for (u32 i = 0; i < 100 && !failed; ++i) {
        r.request = r.open(0);
        r.put16(r.request + io_Command, KBD_READEVENT);
        r.put32(r.request + io_Data, kBuf);
        r.put32(r.request + io_Length, ie_SIZEOF);
        r.put8(r.request + io_Flags, IOF_QUICK);
        r.m.cpu.a[1] = r.request;
        r.m.cpu.a[7] = kStack;
        {
            FailingMemory none(0);
            CHECK_EQ(r.call_to_halt(kCall, g_keyboard.device_base(), dev_lvo::BeginIO),
                     ExitReason::Halt);
        }
        failed = r.get8(r.request + io_Error) != 0;
        CHECK_EQ((r.get8(r.request + io_Flags) & IOF_QUICK) != 0, failed);
    }
    CHECK(failed);
}

void a_key_up_answers_with_the_up_code() {
    Rig r;
    r.send(KBD_READEVENT, kBuf, ie_SIZEOF);
    CHECK(!r.done());
    g_keyboard.key(0xA0, 0);
    CHECK(r.done());
    CHECK_EQ(r.get8(r.request + io_Error), 0u);
    CHECK_EQ(r.get8(kBuf + ie_Class), IECLASS_RAWKEY);
    CHECK_EQ(r.get16(kBuf + ie_Code), 0xA0u);
}

void abort_io_answers_a_read_that_waits() {
    Rig r;
    r.send(KBD_READEVENT, kBuf, ie_SIZEOF);
    CHECK(!r.done());

    r.abort_io();
    CHECK_EQ(static_cast<i8>(r.get8(r.request + io_Error)), IOERR_ABORTED);
    CHECK(r.done());
}

void cmd_flush_answers_the_reads_that_wait() {
    Rig r;
    r.send(KBD_READEVENT, kBuf, ie_SIZEOF);
    CHECK(!r.done());
    const u32 read_request = r.request;

    r.send(CMD_FLUSH, 0, 0);
    CHECK(r.done());
    CHECK_EQ(r.get8(r.request + io_Error), 0u);
    CHECK_EQ(static_cast<i8>(r.get8(read_request + io_Error)), IOERR_ABORTED);
    CHECK_EQ(r.get8(kBuf + ie_Class), 0u);
}

void the_reset_handler_commands_succeed() {
    Rig r;
    r.send(KBD_ADDRESETHANDLER, 0, 0);
    CHECK(r.done());
    CHECK_EQ(r.get8(r.request + io_Error), 0u);

    r.send(KBD_REMRESETHANDLER, 0, 0);
    CHECK(r.done());
    CHECK_EQ(r.get8(r.request + io_Error), 0u);

    r.send(KBD_RESETHANDLERDONE, 0, 0);
    CHECK(r.done());
    CHECK_EQ(r.get8(r.request + io_Error), 0u);
}

void an_unknown_command_fails() {
    Rig r;
    r.send(200, kBuf, ie_SIZEOF);
    CHECK(r.done());
    CHECK_EQ(static_cast<i8>(r.get8(r.request + io_Error)), IOERR_NOCMD);
}

void a_read_of_a_dropped_task_is_never_written() {
    Rig r;
    r.send(KBD_READEVENT, kBuf, ie_SIZEOF);
    CHECK(!r.done());
    g_keyboard.drop_requests_of(kData);

    g_keyboard.key(0x20, 0);
    CHECK(!r.done());
    CHECK_EQ(r.get32(kBuf + ie_Class), 0u);
}

// The Interrupt's code marks the byte its is_Data names, so that ciaa.resource
// sees a program's handler typing the keys for the system as well. exec calls
// it as it calls any handler, with the byte's address in A1.
void the_handlers_code_marks_the_flag() {
    Rig r;
    const u32 interrupt = g_keyboard.system_interrupt();
    CHECK(interrupt != 0);
    const u32 flag = r.get32(interrupt + 14);
    CHECK(flag != 0);
    r.put8(flag, 0);
    r.m.cpu.d[0] = 0;
    CHECK_EQ(g_exec.call_interrupt_code(r.get32(interrupt + 18), flag, 0),
             ExitReason::Returned);
    CHECK_EQ(r.get8(flag), 0xFFu);
}

}  // namespace

int main() {
    the_one_unit_opens();
    readmatrix_copies_the_matrix();
    a_short_readmatrix_leaves_the_rest_alone();
    a_read_waits_and_a_key_answers_it();
    a_key_nobody_reads_is_lost();
    keys_between_two_reads_are_kept();
    the_oldest_keys_make_room();
    cmd_clear_forgets_the_kept_keys();
    the_kept_keys_go_with_their_reader();
    waiting_reads_are_answered_in_order();
    a_bad_buffer_leaves_the_next_read_waiting();
    a_read_there_is_no_memory_for_ends_at_once();
    a_key_up_answers_with_the_up_code();
    abort_io_answers_a_read_that_waits();
    cmd_flush_answers_the_reads_that_wait();
    the_reset_handler_commands_succeed();
    an_unknown_command_fails();
    a_read_of_a_dropped_task_is_never_written();
    the_handlers_code_marks_the_flag();
    return check::finish("test_keyboard_device");
}
