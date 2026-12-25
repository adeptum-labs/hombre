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

// CMD_READ of console.device: the keys and input events of a window whose
// console a program opened.

#include "all_libs_rig.hpp"

#include <initializer_list>
#include <string>

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using namespace hombre::console_ndk;
using namespace hombre::keymap_ndk;
using namespace exec_rig;

namespace {

constexpr u32 kNewScreen = kData;
constexpr u32 kNewWindow = kData + 0x500;
constexpr u32 kName = kData + 0x700;
constexpr u32 kWriteIo = kData + 0x800;
constexpr u32 kReadIo = kData + 0x880;
constexpr u32 kReadIo2 = kData + 0x900;
constexpr u32 kKeymap = kData + 0x980;
constexpr u32 kText = kData + 0xA00;
constexpr u32 kBuffer = kData + 0xB00;
constexpr u32 kBuffer2 = kData + 0xC00;
constexpr u32 kTable = kData + 0x1000;

// Raw key codes of the US keymap.
constexpr u16 kKeyA = 0x20;
constexpr u16 kKeyE = 0x12;
constexpr u16 kKeyF = 0x23;
constexpr u16 kKeyX = 0x32;
constexpr u16 kKeyC = 0x33;
constexpr u16 kKeyReturn = 0x44;
constexpr u16 kKeyUp = 0x4C;
constexpr u16 kKeyF1 = 0x50;
constexpr u16 kKeyHelp = 0x5F;
constexpr u16 kKeyLeftAlt = 0x64;
constexpr u16 kShift = 0x0001;
constexpr u16 kControl = 0x0008;
constexpr u16 kAlt = 0x0010;
constexpr u16 kRepeat = 0x0200;

struct Console {
    Rig r;
    u32 port = 0;
    u32 window = 0;

    explicit Console(u32 idcmp = 0, u32 number = CONU_STANDARD) {
        make_every_library(r);
        r.put16(kNewScreen + ns_Width, 640);
        r.put16(kNewScreen + ns_Height, 400);
        r.put16(kNewScreen + ns_Depth, 2);
        r.put8(kNewScreen + ns_BlockPen, 1);
        r.put16(kNewScreen + ns_Type, CUSTOMSCREEN);
        CHECK(g_intuition.open_screen(kNewScreen, 0) != 0);
        g_exec.set_this_task(g_dos.process());
        port = g_exec.create_port();
        window = open_window(idcmp);
        r.str(kName, "console.device");
        open_device(kWriteIo, number, window);
        share(kReadIo);
        share(kReadIo2);
    }

    u32 open_window(u32 idcmp) {
        r.put16(kNewWindow + nw_LeftEdge, 20);
        r.put16(kNewWindow + nw_TopEdge, 20);
        r.put16(kNewWindow + nw_Width, 300);
        r.put16(kNewWindow + nw_Height, 150);
        r.put8(kNewWindow + nw_BlockPen, 1);
        r.put32(kNewWindow + nw_Flags, WFLG_SIZEGADGET | WFLG_CLOSEGADGET | WFLG_ACTIVATE);
        r.put32(kNewWindow + nw_IDCMPFlags, idcmp);
        r.put16(kNewWindow + nw_MaxWidth, 0xFFFF);
        r.put16(kNewWindow + nw_MaxHeight, 0xFFFF);
        r.put16(kNewWindow + nw_Type, CUSTOMSCREEN);
        r.put32(kNewWindow + nw_Screen, g_intuition.front_screen());
        const u32 w = g_intuition.open_window(kNewWindow, 0, false);
        CHECK(w != 0);
        return w;
    }

    void open_device(u32 io, u32 number, u32 w) {
        r.put32(io + mn_ReplyPort, port);
        r.put32(io + io_Data, w);
        r.m.cpu.a[0] = kName;
        r.m.cpu.d[0] = number;
        r.m.cpu.a[1] = io;
        r.m.cpu.d[1] = 0;
        r.exec(exec_lvo::OpenDevice);
        CHECK_EQ(r.m.cpu.d[0], 0u);
    }

    void activate(u32 w) {
        r.m.cpu.a[0] = w;
        r.call(g_intuition.intuition_base(), intuition_lvo::ActivateWindow);
        CHECK_EQ(g_intuition.active_window(), w);
    }

    void close_device(u32 io = kWriteIo) {
        r.m.cpu.a[1] = io;
        r.exec(exec_lvo::CloseDevice);
    }

    // A request on the unit kWriteIo opened.
    void share(u32 io) {
        for (u32 i = 0; i < IOSTD_SIZE; i += 4) {
            r.put32(io + i, r.get32(kWriteIo + i));
        }
    }

    u32 unit() const { return r.get32(kWriteIo + io_Unit); }

    void begin(u32 io, u16 cmd, u32 data, u32 length, u8 flags = 0) {
        r.put16(io + io_Command, cmd);
        r.put8(io + io_Flags, flags);
        r.put32(io + io_Data, data);
        r.put32(io + io_Length, length);
        r.put32(io + io_Actual, 0x55);
        r.put8(io + io_Error, 0x55);
        r.m.cpu.a[1] = io;
        r.call(g_console.device_base(), dev_lvo::BeginIO);
    }

    void read(u32 io = kReadIo, u32 buffer = kBuffer, u32 length = 80, u8 flags = 0) {
        begin(io, CMD_READ, buffer, length, flags);
    }

    void write(const char* text) {
        r.str(kText, text);
        begin(kWriteIo, CMD_WRITE, kText, 0xFFFFFFFF, IOF_QUICK);
        CHECK_EQ(r.get8(kWriteIo + io_Error), 0u);
    }

    u32 abort(u32 io) {
        r.m.cpu.a[1] = io;
        r.call(g_console.device_base(), dev_lvo::AbortIO);
        return r.m.cpu.d[0];
    }

    bool idle() { return g_exec.get_message(port) == 0; }

    // What the read replied next brought.
    std::string got(u32 io = kReadIo) {
        const u32 message = g_exec.get_message(port);
        CHECK_EQ(message, io);
        return message == io ? taken(io) : "no reply";
    }

    std::string taken(u32 io) {
        CHECK_EQ(r.get8(io + io_Error), 0u);
        std::string out;
        for (u32 i = 0; i < r.get32(io + io_Actual) && i < 512; ++i) {
            out += static_cast<char>(r.get8(r.get32(io + io_Data) + i));
        }
        return out;
    }

    void type(std::initializer_list<u16> codes, u16 qualifier = 0) {
        for (const u16 code : codes) {
            g_intuition.raw_key(code, qualifier);
            g_intuition.raw_key(code | 0x80, qualifier);
        }
    }

    // What the keys typed read as.
    std::string typed(std::initializer_list<u16> codes, u16 qualifier = 0) {
        type(codes, qualifier);
        read();
        return got();
    }
};

void a_read_waits_for_the_first_key() {
    Console c;
    c.r.put8(kBuffer + 1, 0x77);
    c.read();
    CHECK(c.idle());
    CHECK_EQ(c.r.get8(kReadIo + LN_TYPE), NT_MESSAGE);
    c.type({kKeyA});
    CHECK(c.got() == "a");
    CHECK_EQ(c.r.get32(kReadIo + io_Actual), 1u);
    CHECK_EQ(c.r.get8(kBuffer + 1), 0x77u);
    CHECK(c.idle());
}

void a_quick_read_is_quick_only_with_input_there() {
    Console c;
    c.read(kReadIo, kBuffer, 80, IOF_QUICK);
    CHECK_EQ(c.r.get8(kReadIo + io_Flags) & IOF_QUICK, 0u);
    CHECK(c.idle());
    c.type({kKeyA});
    CHECK(c.got() == "a");
    c.type({kKeyA, kKeyX});
    c.read(kReadIo, kBuffer, 80, IOF_QUICK);
    CHECK_EQ(c.r.get8(kReadIo + io_Flags) & IOF_QUICK, u32{IOF_QUICK});
    CHECK(c.taken(kReadIo) == "ax");
    CHECK(c.idle());
}

void keys_typed_ahead_are_kept() {
    Console c;
    c.type({kKeyA, kKeyX, kKeyA});
    c.read(kReadIo, kBuffer, 2);
    CHECK(c.got() == "ax");
    c.read(kReadIo, kBuffer, 2);
    CHECK(c.got() == "a");
    // Nothing of a long line typed ahead is lost.
    for (u32 i = 0; i < 1000; ++i) {
        c.type({kKeyX});
    }
    u32 count = 0;
    while (count < 1000) {
        c.read(kReadIo, kBuffer, 200);
        const std::string part = c.got();
        CHECK_EQ(part.size(), 200u);
        count += part.size() == 200 ? 200 : 1000;
    }
    c.read();
    CHECK(c.idle());
}

void reads_are_answered_in_order() {
    Console c;
    c.read(kReadIo, kBuffer, 1);
    c.read(kReadIo2, kBuffer2, 80);
    c.type({kKeyA});
    CHECK(c.got(kReadIo) == "a");
    CHECK(c.idle());
    c.type({kKeyX});
    CHECK(c.got(kReadIo2) == "x");
    // One event of several characters goes over to the next read.
    c.read(kReadIo, kBuffer, 1);
    c.read(kReadIo2, kBuffer2, 80);
    c.type({kKeyUp});
    CHECK(c.got(kReadIo) == "\x9b");
    CHECK(c.got(kReadIo2) == "A");
}

void keys_are_converted_by_the_keymap() {
    Console c;
    CHECK(c.typed({kKeyA}, kShift) == "A");
    CHECK(c.typed({kKeyX}, kControl) == "\x18");
    CHECK(c.typed({kKeyC}, kControl) == "\x03");
    CHECK(c.typed({kKeyReturn}) == "\r");
    CHECK(c.typed({kKeyUp}) == "\x9b" "A");
    CHECK(c.typed({kKeyUp}, kShift) == "\x9b" "T");
    CHECK(c.typed({kKeyF1}) == "\x9b" "0~");
    CHECK(c.typed({kKeyF1}, kShift) == "\x9b" "10~");
    CHECK(c.typed({kKeyHelp}) == "\x9b" "?~");
    // Alt+f is the acute accent, which types nothing itself.
    c.type({kKeyF}, kAlt);
    c.type({kKeyLeftAlt});
    CHECK(c.typed({kKeyE}) == "\xe9");
    CHECK(c.typed({kKeyE}) == "e");
}

void a_unit_has_its_own_keymap() {
    Console c;
    for (u32 i = 0; i < KEYMAP_SIZE; i += 4) {
        c.r.put32(kKeymap + i, c.r.get32(g_keymap.default_keymap() + i));
    }
    // The key A types a string of twelve characters.
    const u32 types = kTable;
    const u32 map = kTable + 0x100;
    const u32 text = kTable + 0x300;
    for (u32 i = 0; i < 64; ++i) {
        c.r.put8(types + i, c.r.get8(c.r.get32(kKeymap + km_LoKeyMapTypes) + i));
        c.r.put32(map + i * 4, c.r.get32(c.r.get32(kKeymap + km_LoKeyMap) + i * 4));
    }
    c.r.put8(types + kKeyA, KCF_STRING);
    c.r.put32(map + kKeyA * 4, text);
    c.r.put8(text, 12);
    c.r.put8(text + 1, 2);
    c.r.str(text + 2, "list ram: \r\n");
    c.r.put32(kKeymap + km_LoKeyMapTypes, types);
    c.r.put32(kKeymap + km_LoKeyMap, map);
    c.begin(kReadIo, CD_SETKEYMAP, kKeymap, KEYMAP_SIZE, IOF_QUICK);
    CHECK(c.typed({kKeyA, kKeyX}) == "list ram: \r\nx");
}

void held_keys_repeat_as_the_keymap_says() {
    Console c;
    g_intuition.raw_key(kKeyA, 0);
    g_intuition.raw_key(kKeyA, kRepeat);
    g_intuition.raw_key(kKeyA, kRepeat);
    g_intuition.raw_key(kKeyReturn, 0);
    g_intuition.raw_key(kKeyReturn, kRepeat);
    c.read();
    CHECK(c.got() == "aaa\r");
}

void reports_and_keys_are_one_stream() {
    Console c;
    c.read();
    c.write("\x9b" "6n");
    CHECK(c.got() == "\x9b" "1;1R");
    c.type({kKeyA});
    c.write("\x9b" "6n");
    c.read();
    CHECK(c.got() == "a\x9b" "1;1R");
}

void raw_keys_are_reported_when_asked_for() {
    Console c;
    c.write("\x9b" "1{");
    c.type({kKeyA}, kShift);
    c.read();
    // The clock stands at 0; the release names the press before it.
    CHECK(c.got() == "\x9b" "1;0;32;1;0;0;0;0|\x9b" "1;0;160;1;8193;0;0;0|");
    c.write("\x9b" "1}");
    CHECK(c.typed({kKeyA}) == "a");
}

void window_events_are_reported_when_asked_for() {
    Console c;
    g_intuition.size_window_to(c.window, 320, 160);
    c.read();
    CHECK(c.idle());
    c.write("\x9b" "12;17;18{");
    g_intuition.size_window_to(c.window, 340, 170);
    CHECK(c.got() == "\x9b" "12;0;0;0;0;0;0;0|");
    // Each new size is told of: no reply is waited for.
    c.read();
    g_intuition.size_window_to(c.window, 320, 160);
    CHECK(c.got() == "\x9b" "12;0;0;0;0;0;0;0|");
    c.read();
    const u32 other = c.open_window(0);
    CHECK(c.got() == "\x9b" "18;0;0;0;0;0;0;0|");
    c.read();
    c.activate(c.window);
    CHECK(c.got() == "\x9b" "17;0;0;0;0;0;0;0|");
    g_intuition.close_window(other);
}

void the_close_gadget_is_reported_when_asked_for() {
    for (const u32 idcmp : {u32{0}, IDCMP_CLOSEWINDOW}) {
        Console c(idcmp);
        c.write("\x9b" "11{");
        c.read();
        const i32 x = 20 + 6;
        const i32 y = 20 + 4;
        g_intuition.pointer_event(x, y, 1, 1, 0, true);
        g_intuition.pointer_event(x, y, 0, 0, 1, false);
        if (idcmp == 0) {
            CHECK(c.got() == "\x9b" "11;0;0;0;0;0;0;0|");
        } else {
            // The IDCMP message takes its place.
            CHECK(c.idle());
            const u32 message = g_exec.get_message(c.r.get32(c.window + wd_UserPort));
            CHECK(message != 0);
            CHECK_EQ(c.r.get32(message + im_Class), IDCMP_CLOSEWINDOW);
        }
    }
}

void only_the_active_window_reads_keys() {
    Console c;
    c.read();
    const u32 other = c.open_window(0);
    CHECK_EQ(g_intuition.active_window(), other);
    CHECK(!g_intuition.wants_keys(other));
    c.type({kKeyA});
    CHECK(c.idle());
    c.activate(c.window);
    c.type({kKeyX});
    CHECK(c.got() == "x");
}

void idcmp_keys_do_not_reach_the_console() {
    for (const u32 idcmp : {IDCMP_RAWKEY, IDCMP_VANILLAKEY}) {
        Console c(idcmp);
        CHECK(g_intuition.wants_keys(c.window));
        CHECK(!g_intuition.console_has_keys(c.window));
        c.read();
        c.type({kKeyA, kKeyUp});
        CHECK(c.idle());
        g_intuition.modify_idcmp(c.window, 0);
        CHECK(g_intuition.console_has_keys(c.window));
        c.type({kKeyA});
        CHECK(c.got() == "a");
    }
}

void a_window_wants_keys_while_its_console_is_open() {
    Console c;
    CHECK(g_intuition.wants_keys(c.window));
    c.close_device();
    CHECK(!g_intuition.wants_keys(c.window));
}

void every_window_unit_reads_but_the_library_does_not() {
    for (const u32 number : {CONU_CHARMAP, CONU_SNIPMAP}) {
        Console c(0, number);
        c.read();
        c.type({kKeyA});
        CHECK(c.got() == "a");
    }
    Console c;
    c.open_device(kReadIo, CONU_LIBRARY, 0);
    c.read(kReadIo, kBuffer, 80, IOF_QUICK);
    CHECK_EQ(c.r.get8(kReadIo + io_Error), static_cast<u8>(IOERR_NOCMD));
}

void abort_io_ends_a_waiting_read() {
    Console c;
    c.read(kReadIo, kBuffer);
    c.read(kReadIo2, kBuffer2);
    CHECK_EQ(c.abort(kReadIo), 0u);
    CHECK_EQ(g_exec.get_message(c.port), kReadIo);
    CHECK_EQ(c.r.get8(kReadIo + io_Error), static_cast<u8>(IOERR_ABORTED));
    CHECK_EQ(c.r.get32(kReadIo + io_Actual), 0u);
    CHECK_EQ(c.abort(kReadIo), 0xFFFFFFFFu);
    CHECK(c.idle());
    c.type({kKeyA});
    CHECK(c.got(kReadIo2) == "a");
    CHECK_EQ(c.abort(kReadIo2), 0xFFFFFFFFu);
}

void clear_drops_what_was_typed() {
    Console c;
    c.type({kKeyA, kKeyX});
    c.begin(kReadIo2, CMD_CLEAR, 0, 0, IOF_QUICK);
    CHECK_EQ(c.r.get8(kReadIo2 + io_Error), 0u);
    c.read();
    CHECK(c.idle());
    // A read that waits goes on waiting.
    c.begin(kReadIo2, CMD_CLEAR, 0, 0, IOF_QUICK);
    CHECK(c.idle());
    c.type({kKeyC});
    CHECK(c.got() == "c");
}

void closing_the_unit_ends_its_reads() {
    Console c;
    c.read();
    c.close_device();
    CHECK_EQ(g_exec.get_message(c.port), kReadIo);
    CHECK_EQ(c.r.get8(kReadIo + io_Error), static_cast<u8>(IOERR_ABORTED));
    c.type({kKeyA});
    CHECK(c.idle());
}

void a_read_outlives_its_window_until_it_is_aborted() {
    Console c;
    c.read();
    g_intuition.close_window(c.window);
    CHECK(c.idle());
    // A window made later has nothing to do with the unit, even at the
    // same address.
    const u32 later = c.open_window(0);
    CHECK(!g_intuition.wants_keys(later));
    c.open_device(kReadIo2, CONU_STANDARD, later);
    c.type({kKeyA});
    CHECK(c.idle());
    CHECK_EQ(c.abort(kReadIo), 0u);
    CHECK_EQ(g_exec.get_message(c.port), kReadIo);
    c.read(kReadIo2, kBuffer2);
    CHECK(c.got(kReadIo2) == "a");
    c.close_device();
    CHECK(g_intuition.wants_keys(later));
}

void the_reads_of_a_removed_task_are_forgotten() {
    Console c;
    const u32 task = g_exec.alloc_mem(TC_SIZE, MEMF_PUBLIC | MEMF_CLEAR);
    c.r.put8(task + LN_TYPE, NT_TASK);
    const u32 running = g_exec.this_task();
    g_exec.set_this_task(task);
    c.read();
    g_exec.set_this_task(running);
    c.read(kReadIo2, kBuffer2);
    g_console.drop_requests_of(task);
    c.type({kKeyA});
    CHECK(c.got(kReadIo2) == "a");
    CHECK(c.idle());
    CHECK_EQ(c.abort(kReadIo), 0xFFFFFFFFu);
}

// The monitor's End frees the program's memory: its unit and its requests
// go with it, another program's stay.
void an_ended_program_takes_its_unit_and_reads_along() {
    Console c;
    c.read();
    const u32 task = g_exec.this_task();
    constexpr u32 kSegment = 0x1800;
    c.r.put32(kSegment - 8, 0x808);
    c.r.put32(kSegment - 4, 0);
    const u32 program = g_exec.begin_program(task, (kSegment - 4) >> 2, true);
    CHECK(program != 0);
    constexpr u32 io = kSegment + 0x100;  // in the program's data
    c.open_device(io, CONU_STANDARD, c.window);
    CHECK(g_exec.program_holds(program, io));
    const u32 conunit = c.r.get32(io + io_Unit);
    c.read(io, kBuffer2);
    CHECK(g_console.terminal(conunit) != nullptr);
    g_console.program_ended(program);
    CHECK(g_console.terminal(conunit) == nullptr);
    c.type({kKeyA});
    CHECK(c.got() == "a");
    CHECK(c.idle());
    g_exec.end_program(task);
}

void a_bad_buffer_ends_the_read_alone() {
    Console c;
    c.read(kReadIo, kTestGuestBytes - 1);
    c.read(kReadIo2, kBuffer2);
    c.type({kKeyUp});
    CHECK_EQ(g_exec.get_message(c.port), kReadIo);
    CHECK_EQ(c.r.get8(kReadIo + io_Error), static_cast<u8>(IOERR_BADADDRESS));
    CHECK_EQ(c.r.get32(kReadIo + io_Actual), 0u);
    CHECK(c.got(kReadIo2) == "\x9b" "A");
    CHECK_EQ(c.r.m.cpu.exit, ExitReason::Halt);
}

}

int main() {
    a_read_waits_for_the_first_key();
    a_quick_read_is_quick_only_with_input_there();
    keys_typed_ahead_are_kept();
    reads_are_answered_in_order();
    keys_are_converted_by_the_keymap();
    a_unit_has_its_own_keymap();
    held_keys_repeat_as_the_keymap_says();
    reports_and_keys_are_one_stream();
    raw_keys_are_reported_when_asked_for();
    window_events_are_reported_when_asked_for();
    the_close_gadget_is_reported_when_asked_for();
    only_the_active_window_reads_keys();
    idcmp_keys_do_not_reach_the_console();
    a_window_wants_keys_while_its_console_is_open();
    every_window_unit_reads_but_the_library_does_not();
    abort_io_ends_a_waiting_read();
    clear_drops_what_was_typed();
    closing_the_unit_ends_its_reads();
    a_read_outlives_its_window_until_it_is_aborted();
    the_reads_of_a_removed_task_are_forgotten();
    an_ended_program_takes_its_unit_and_reads_along();
    a_bad_buffer_ends_the_read_alone();
    return check::finish("test_console_input");
}
