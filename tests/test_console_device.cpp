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

#include "libs/console_device/console_device.hpp"
#include "guest_rig.hpp"
#include "abi/hombre_patch.h"
#include "libs/graphics/graphics.hpp"
#include "libs/intuition/intuition.hpp"

#include <cstring>
#include <string>

using namespace guest_rig;
using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using namespace hombre::keymap_ndk;
using namespace hombre::console_ndk;

namespace {

constexpr u32 kCode = 0x1000;
constexpr u32 kStack = 0x8000;
constexpr u32 kRequest = 0x9000;
constexpr u32 kOtherRequest = 0x9100;
constexpr u32 kThirdRequest = 0x9200;
constexpr u32 kWindow = 0x9300;  // only its address matters
constexpr u32 kEvent = 0x9400;
constexpr u32 kCustom = 0x9500;
constexpr u32 kBuffer = 0x9600;
constexpr u32 kOut = 0x9700;
constexpr u32 kName = 0x9800;
constexpr u32 kText = 0x9900;
constexpr u32 kFreeStart = 0x10000;

// Static storage, as the kernel keeps them.
Jit g_jit;
Exec g_exec;
KeymapLibrary g_keymap;
ConsoleDevice g_console;

class Rig : public GuestRig {
public:
    Rig() : GuestRig(g_jit, g_exec) {
        CHECK(g_exec.init(m, kFreeStart, kTestChipEnd, kTestGuestBytes));
        CHECK(g_keymap.init(m, g_exec));
        CHECK(g_console.init(m, g_exec, g_keymap));
        CHECK(graphics.init(m, g_exec, display));
        CHECK(intuition.init(m, g_exec, graphics, display));
        g_console.set_display(graphics, intuition);
        str(kName, "console.device");
    }

    Graphics graphics;
    Intuition intuition;
    DisplayState display;

    bool same_keymap(u32 a, u32 b) const {
        return std::memcmp(guest_ + a, guest_ + b, KEYMAP_SIZE) == 0;
    }

    // A KeyMap at kCustom that no built-in one equals.
    void make_custom_keymap() {
        for (u32 i = 0; i < KEYMAP_SIZE; i += 4) {
            put32(kCustom + i, 0x01010101u * (i / 4 + 1));
        }
    }

    // OpenDevice("console.device") of unit with the window in io_Data; the
    // error it returns.
    u32 open(u32 unit, u32 window, u32 request = kRequest) {
        for (u32 i = 0; i < IOSTD_SIZE; ++i) {
            put8(request + i, 0);
        }
        put32(request + io_Data, window);
        m.cpu.a[0] = kName;
        m.cpu.d[0] = unit;
        m.cpu.a[1] = request;
        m.cpu.d[1] = 0;
        CHECK_EQ(call(g_exec.exec_base(), exec_lvo::OpenDevice), ExitReason::Returned);
        return m.cpu.d[0];
    }

    void close_device(u32 request = kRequest) {
        m.cpu.a[1] = request;
        CHECK_EQ(call(g_exec.exec_base(), exec_lvo::CloseDevice), ExitReason::Returned);
    }

    // DoIO of the command; the error it returns, as a signed number.
    i32 command(u32 request, u16 cmd, u32 data, u32 length) {
        put16(request + io_Command, cmd);
        put32(request + io_Data, data);
        put32(request + io_Length, length);
        m.cpu.a[1] = request;
        CHECK_EQ(call(g_exec.exec_base(), exec_lvo::DoIO), ExitReason::Returned);
        return static_cast<i32>(m.cpu.d[0]);
    }

    // The characters of the raw key code with qualifier into buffer, by the
    // vector lvo of the library at base.
    u32 convert(u32 base, u32 lvo, u32 code, u32 qualifier, u32 buffer) {
        put16(kEvent + ie_Code, code);
        put16(kEvent + ie_Qualifier, qualifier);
        m.cpu.a[0] = kEvent;
        m.cpu.a[1] = buffer;
        m.cpu.d[1] = 8;
        m.cpu.a[2] = 0;
        CHECK_EQ(call(base, lvo), ExitReason::Returned);
        return m.cpu.d[0];
    }

    ExitReason call(u32 base, u32 lvo) {
        return call_to_return(kCode, kStack, base, lvo);
    }
};

u64 g_beep_time_us = 0;
u64 beep_clock() { return g_beep_time_us; }

u32 open_screen(Rig& r) {
    constexpr u32 kNewScreen = 0xA000;
    r.put16(kNewScreen + ns_LeftEdge, 0);
    r.put16(kNewScreen + ns_TopEdge, 0);
    r.put16(kNewScreen + ns_Width, 640);
    r.put16(kNewScreen + ns_Height, 400);
    r.put16(kNewScreen + ns_Depth, 2);
    r.put8(kNewScreen + ns_DetailPen, 0);
    r.put8(kNewScreen + ns_BlockPen, 1);
    r.put16(kNewScreen + ns_ViewModes, 0);
    r.put16(kNewScreen + ns_Type, CUSTOMSCREEN);
    r.put32(kNewScreen + ns_Font, 0);
    r.put32(kNewScreen + ns_DefaultTitle, 0);
    r.put32(kNewScreen + ns_CustomBitMap, 0);
    r.m.cpu.a[0] = kNewScreen;
    CHECK_EQ(r.call(r.intuition.intuition_base(), intuition_lvo::OpenScreen),
             ExitReason::Returned);
    return r.m.cpu.d[0];
}

u32 open_window(Rig& r, u32 screen) {
    constexpr u32 kNewWindow = 0xA100;
    r.put16(kNewWindow + nw_LeftEdge, 20);
    r.put16(kNewWindow + nw_TopEdge, 20);
    r.put16(kNewWindow + nw_Width, 300);
    r.put16(kNewWindow + nw_Height, 150);
    r.put8(kNewWindow + nw_DetailPen, 0);
    r.put8(kNewWindow + nw_BlockPen, 1);
    r.put32(kNewWindow + nw_IDCMPFlags, 0);
    r.put32(kNewWindow + nw_Flags, 0);
    r.put32(kNewWindow + nw_Title, 0);
    r.put32(kNewWindow + nw_Screen, screen);
    r.put16(kNewWindow + nw_MinWidth, 0);
    r.put16(kNewWindow + nw_MinHeight, 0);
    r.put16(kNewWindow + nw_MaxWidth, 0);
    r.put16(kNewWindow + nw_MaxHeight, 0);
    r.put16(kNewWindow + nw_Type, CUSTOMSCREEN);
    r.m.cpu.a[0] = kNewWindow;
    CHECK_EQ(r.call(r.intuition.intuition_base(), intuition_lvo::OpenWindow),
             ExitReason::Returned);
    return r.m.cpu.d[0];
}

struct BeepPatch {
    u32 calls = 0;
    u32 screen = 0;
    ConsoleDevice* console = nullptr;
    u32 unit = 0;
};

void beep_patch(HombreCall*, HombreRegs* regs, void* user) {
    BeepPatch& p = *static_cast<BeepPatch*>(user);
    ++p.calls;
    p.screen = regs->a[0];
    if (p.unit != 0) {
        const u8 bel = 0x07;
        p.console->write(p.unit, &bel, 1);
    }
}

void install_beep_patch(Rig& r, BeepPatch& p) {
    const HombrePatchDesc desc{sizeof(HombrePatchDesc), r.intuition.intuition_base(),
                               -static_cast<i32>(intuition_lvo::DisplayBeep), 0, beep_patch, &p,
                               "beep probe"};
    u32 handle = 0;
    u32 old = 0;
    CHECK_EQ(hombre_patch_api(HOMBRE_PATCH_ABI)->install(&desc, &handle, &old), HOMBRE_OK);
}

void window_units_open_and_library_unit_needs_no_window() {
    Rig r;
    CHECK_EQ(r.open(CONU_STANDARD, kWindow), 0u);
    CHECK_EQ(r.get32(kRequest + io_Device), g_console.device_base());
    CHECK(r.get32(kRequest + io_Unit) != 0);
    CHECK_EQ(r.get16(g_console.device_base() + LIB_OPENCNT), 1u);
    CHECK_EQ(r.open(CONU_CHARMAP, kWindow, kOtherRequest), 0u);
    CHECK_EQ(r.open(CONU_SNIPMAP, kWindow, kThirdRequest), 0u);
    CHECK(r.get32(kOtherRequest + io_Unit) != r.get32(kRequest + io_Unit));
    CHECK_EQ(r.get16(g_console.device_base() + LIB_OPENCNT), 3u);

    CHECK_EQ(r.open(CONU_LIBRARY, 0), 0u);
    CHECK_EQ(r.get32(kRequest + io_Unit), 0u);
    CHECK_EQ(r.get32(kRequest + io_Device), g_console.device_base());
}

void opening_without_a_window_or_with_a_bad_unit_fails() {
    Rig r;
    CHECK_EQ(r.open(CONU_STANDARD, 0), 0xFFFFFFFFu);
    CHECK_EQ(r.get8(kRequest + io_Error), static_cast<u8>(IOERR_OPENFAIL));
    CHECK_EQ(r.get32(kRequest + io_Unit), 0u);
    CHECK_EQ(r.get32(kRequest + io_Device), 0u);
    CHECK_EQ(r.open(2, kWindow), 0xFFFFFFFFu);
    CHECK_EQ(r.open(CONU_SNIPMAP + 1, kWindow), 0xFFFFFFFFu);
    CHECK_EQ(r.get16(g_console.device_base() + LIB_OPENCNT), 0u);
}

void opens_are_counted_and_a_null_request_faults() {
    Rig r;
    const u32 dev = g_console.device_base();
    CHECK_EQ(r.open(CONU_LIBRARY, 0), 0u);

    r.put8(dev + LIB_FLAGS, r.get8(dev + LIB_FLAGS) | LIBF_DELEXP);
    r.put8(kRequest + io_Error, 0x7F);
    r.m.cpu.d[0] = CONU_LIBRARY;
    r.m.cpu.a[1] = kRequest;
    CHECK_EQ(r.call(dev, dev_lvo::Open), ExitReason::Returned);
    CHECK_EQ(r.m.cpu.d[0], 0u);
    CHECK_EQ(r.get8(kRequest + io_Error), 0u);
    CHECK_EQ(r.get16(dev + LIB_OPENCNT), 2u);
    CHECK_EQ(r.get8(dev + LIB_FLAGS) & LIBF_DELEXP, 0u);

    // A failed open counts nothing and leaves LIBF_DELEXP.
    r.put8(dev + LIB_FLAGS, r.get8(dev + LIB_FLAGS) | LIBF_DELEXP);
    r.put32(kOtherRequest + io_Data, kWindow);
    r.put32(kOtherRequest + io_Unit, 1);
    r.put32(kOtherRequest + io_Device, dev);
    r.m.cpu.d[0] = 2;
    r.m.cpu.a[1] = kOtherRequest;
    CHECK_EQ(r.call(dev, dev_lvo::Open), ExitReason::Returned);
    CHECK_EQ(r.m.cpu.d[0], 0xFFFFFFFFu);
    CHECK_EQ(r.get8(kOtherRequest + io_Error), static_cast<u8>(IOERR_OPENFAIL));
    CHECK_EQ(r.get32(kOtherRequest + io_Unit), 0u);
    CHECK_EQ(r.get32(kOtherRequest + io_Device), 0u);
    CHECK_EQ(r.get16(dev + LIB_OPENCNT), 2u);
    CHECK_EQ(r.get8(dev + LIB_FLAGS) & LIBF_DELEXP, LIBF_DELEXP);

    // The count stops at 0, and a close takes no request as well, writing
    // nothing at address 0.
    r.put32(io_Unit, 1);
    for (const u32 left : {1u, 0u, 0u}) {
        r.put32(kRequest + io_Unit, 1);
        r.m.cpu.a[1] = left == 1 ? 0 : kRequest;
        CHECK_EQ(r.call(dev, dev_lvo::Close), ExitReason::Returned);
        CHECK_EQ(r.m.cpu.d[0], 0u);
        CHECK_EQ(r.get16(dev + LIB_OPENCNT), left);
        CHECK_EQ(r.get32(io_Unit), 1u);
        CHECK_EQ(r.get32(kRequest + io_Unit), left == 1 ? 1u : 0u);
        CHECK_EQ(r.get32(kRequest + io_Device), dev);
    }

    for (const u32 lvo : {dev_lvo::Open, dev_lvo::BeginIO}) {
        r.m.cpu.d[0] = CONU_LIBRARY;
        r.m.cpu.a[1] = 0;
        CHECK_EQ(r.call(dev, lvo), ExitReason::BusError);
        CHECK_EQ(r.get16(dev + LIB_OPENCNT), 0u);
    }
}

void units_opened_by_the_host_are_counted_too() {
    Rig r;
    const u32 dev = g_console.device_base();
    r.put8(dev + LIB_FLAGS, r.get8(dev + LIB_FLAGS) | LIBF_DELEXP);
    CHECK(g_console.open_unit(kRequest, kWindow));
    CHECK(r.get32(kRequest + io_Unit) != 0);
    CHECK_EQ(r.get16(dev + LIB_OPENCNT), 1u);
    CHECK_EQ(r.get8(dev + LIB_FLAGS) & LIBF_DELEXP, LIBF_DELEXP);
    for (u32 closed = 0; closed < 2; ++closed) {
        g_console.close_unit(kRequest);
        CHECK_EQ(r.get16(dev + LIB_OPENCNT), 0u);
        CHECK_EQ(r.get32(kRequest + io_Unit), 0u);
        CHECK_EQ(r.get32(kRequest + io_Device), 0u);
    }
}

void only_requests_without_the_quick_flag_are_replied() {
    Rig r;
    CHECK_EQ(r.open(CONU_LIBRARY, 0), 0u);
    const u32 port = g_exec.create_port();
    CHECK(port != 0);
    r.put32(kRequest + mn_ReplyPort, port);
    r.put16(kRequest + io_Command, CD_ASKDEFAULTKEYMAP);
    r.put32(kRequest + io_Data, kBuffer);
    for (const u32 length : {KEYMAP_SIZE, KEYMAP_SIZE - 1}) {
        for (const u8 flags : {IOF_QUICK, u8{0}}) {
            r.put32(kRequest + io_Length, length);
            r.put8(kRequest + io_Flags, flags);
            r.put8(kRequest + io_Error, 0x7F);
            r.m.cpu.a[1] = kRequest;
            CHECK_EQ(r.call(g_console.device_base(), dev_lvo::BeginIO), ExitReason::Returned);
            CHECK_EQ(r.get8(kRequest + io_Error),
                     length == KEYMAP_SIZE ? 0u : static_cast<u8>(IOERR_BADLENGTH));
            CHECK_EQ(r.get8(kRequest + io_Flags), flags);
            CHECK_EQ(g_exec.get_message(port), flags != 0 ? 0u : kRequest);
        }
    }

    // One whose buffer faults is not, and keeps its error.
    r.put32(kRequest + io_Length, KEYMAP_SIZE);
    r.put32(kRequest + io_Data, kTestGuestBytes);
    r.put8(kRequest + io_Error, 0x7F);
    r.m.cpu.a[1] = kRequest;
    CHECK_EQ(r.call(g_console.device_base(), dev_lvo::BeginIO), ExitReason::BusError);
    CHECK_EQ(r.get8(kRequest + io_Error), 0x7Fu);
    CHECK_EQ(g_exec.get_message(port), 0u);
}

void ask_keymap_returns_the_default_keymap() {
    Rig r;
    CHECK_EQ(r.open(CONU_STANDARD, kWindow), 0u);
    CHECK_EQ(r.command(kRequest, CD_ASKKEYMAP, kBuffer, KEYMAP_SIZE), 0);
    CHECK_EQ(r.get32(kRequest + io_Actual), KEYMAP_SIZE);
    CHECK(r.same_keymap(kBuffer, g_keymap.default_keymap()));
    CHECK(r.same_keymap(kBuffer, g_keymap.keymap()));
    CHECK_EQ(r.command(kRequest, CD_ASKKEYMAP, kBuffer, KEYMAP_SIZE - 1), IOERR_BADLENGTH);
}

void set_keymap_changes_only_that_unit() {
    Rig r;
    CHECK_EQ(r.open(CONU_STANDARD, kWindow), 0u);
    CHECK_EQ(r.open(CONU_STANDARD, kWindow, kOtherRequest), 0u);
    r.make_custom_keymap();
    CHECK_EQ(r.command(kRequest, CD_SETKEYMAP, kCustom, KEYMAP_SIZE), 0);
    CHECK_EQ(r.command(kRequest, CD_ASKKEYMAP, kBuffer, KEYMAP_SIZE), 0);
    CHECK(r.same_keymap(kBuffer, kCustom));
    CHECK_EQ(r.command(kOtherRequest, CD_ASKKEYMAP, kBuffer, KEYMAP_SIZE), 0);
    CHECK(r.same_keymap(kBuffer, g_keymap.keymap()));
    CHECK_EQ(r.command(kRequest, CD_ASKDEFAULTKEYMAP, kBuffer, KEYMAP_SIZE), 0);
    CHECK(r.same_keymap(kBuffer, g_keymap.keymap()));
    CHECK_EQ(r.command(kRequest, CD_SETKEYMAP, kCustom, KEYMAP_SIZE - 1), IOERR_BADLENGTH);
}

void default_keymap_commands_use_the_keymap_library_default() {
    Rig r;
    CHECK_EQ(r.open(CONU_STANDARD, kWindow), 0u);
    r.make_custom_keymap();
    CHECK_EQ(r.command(kRequest, CD_SETDEFAULTKEYMAP, kCustom, KEYMAP_SIZE), 0);
    CHECK_EQ(g_keymap.default_keymap(), kCustom);
    CHECK_EQ(r.command(kRequest, CD_ASKDEFAULTKEYMAP, kBuffer, KEYMAP_SIZE), 0);
    CHECK(r.same_keymap(kBuffer, kCustom));
    CHECK_EQ(r.open(CONU_STANDARD, kWindow, kOtherRequest), 0u);
    CHECK_EQ(r.command(kOtherRequest, CD_ASKKEYMAP, kBuffer, KEYMAP_SIZE), 0);
    CHECK(r.same_keymap(kBuffer, kCustom));
}

void library_unit_converts_raw_keys_like_keymap_library() {
    Rig r;
    CHECK_EQ(r.open(CONU_LIBRARY, 0), 0u);
    const u32 base = g_console.device_base();
    const u32 codes[] = {0x20, 0x01, 0x44, 0x4C, 0xA0};
    const u32 qualifiers[] = {0, IEQUALIFIER_LSHIFT, IEQUALIFIER_CAPSLOCK};
    for (const u32 code : codes) {
        for (const u32 qualifier : qualifiers) {
            const u32 expected =
                r.convert(g_keymap.base(), keymap_lvo::MapRawKey, code, qualifier, kBuffer);
            CHECK_EQ(r.convert(base, console_lvo::RawKeyConvert, code, qualifier, kOut), expected);
            CHECK_EQ(r.get16(kOut), r.get16(kBuffer));
        }
    }
    CHECK_EQ(r.convert(base, console_lvo::RawKeyConvert, 0x20, IEQUALIFIER_LSHIFT, kOut), 1u);
    CHECK_EQ(r.get8(kOut), u32{'A'});

    r.m.cpu.a[0] = kEvent;
    CHECK_EQ(r.call(base, console_lvo::CDInputHandler), ExitReason::Returned);
    CHECK_EQ(r.m.cpu.d[0], kEvent);

    CHECK_EQ(r.command(kRequest, CD_ASKKEYMAP, kBuffer, KEYMAP_SIZE), IOERR_NOCMD);
    CHECK_EQ(r.command(kRequest, CD_ASKDEFAULTKEYMAP, kBuffer, KEYMAP_SIZE), 0);
    CHECK(r.same_keymap(kBuffer, g_keymap.keymap()));
}

void write_clear_read_and_unknown_commands() {
    Rig r;
    CHECK_EQ(r.open(CONU_STANDARD, kWindow), 0u);
    r.str(kText, "hello");
    CHECK_EQ(r.command(kRequest, CMD_WRITE, kText, 5), 0);
    CHECK_EQ(r.get32(kRequest + io_Actual), 5u);
    CHECK_EQ(r.command(kRequest, CMD_WRITE, kText, 0xFFFFFFFF), 0);
    CHECK_EQ(r.get32(kRequest + io_Actual), 5u);
    CHECK_EQ(r.command(kRequest, CMD_CLEAR, 0, 0), 0);
    CHECK_EQ(r.command(kRequest, CMD_READ, kBuffer, 0), 0);
    CHECK_EQ(r.command(kRequest, 99, 0, 0), IOERR_NOCMD);
}

// A BEL written to a window unit flashes its window's screen once, however
// many are in one write, and draws no cell.
void a_bel_flashes_the_screen_and_is_not_printed() {
    Rig r;
    r.intuition.set_clock(beep_clock);
    g_beep_time_us = 10000000ULL;
    const u32 screen = open_screen(r);
    CHECK(screen != 0);
    const u32 window = open_window(r, screen);
    CHECK(window != 0);
    CHECK_EQ(r.open(CONU_STANDARD, window), 0u);
    const u32 unit = r.get32(kRequest + io_Unit);
    CHECK(unit != 0);
    CHECK_EQ(r.display.shown_count, 1u);
    CHECK_EQ(r.get16(screen + sc_Flags) & 0x20, 0u);

    r.put8(kText, 'A');
    r.put8(kText + 1, 0x07);
    r.put8(kText + 2, 0x07);
    r.put8(kText + 3, 0x07);
    r.put8(kText + 4, 'B');
    CHECK_EQ(r.command(kRequest, CMD_WRITE, kText, 5), 0);
    const ConsoleTerminal* t = g_console.terminal(unit);
    CHECK(t != nullptr);
    CHECK_EQ(t->char_at(0, 0), u32{'A'});
    CHECK_EQ(t->char_at(0, 1), u32{'B'});
    CHECK_EQ(t->char_at(0, 2), u32{' '});
    CHECK_EQ(t->cursor_column(), 2u);
    CHECK((r.get16(screen + sc_Flags) & 0x20) != 0);
    CHECK_EQ(r.display.shown[0].screen, screen);
    r.close_device();
}

// One BEL in a write calls DisplayBeep once, and the patch writing a BEL
// back into the console does not recurse.
void a_bel_beeps_once_and_a_beep_patch_writing_a_bel_does_not_recurse() {
    Rig r;
    const u32 screen = open_screen(r);
    CHECK(screen != 0);
    const u32 window = open_window(r, screen);
    CHECK(window != 0);
    CHECK_EQ(r.open(CONU_STANDARD, window), 0u);
    const u32 unit = r.get32(kRequest + io_Unit);
    CHECK(unit != 0);
    BeepPatch beeps;
    beeps.console = &g_console;
    beeps.unit = unit;
    install_beep_patch(r, beeps);
    for (u32 i = 0; i < 5; ++i) {
        r.put8(kText + i, 0x07);
    }
    CHECK_EQ(r.command(kRequest, CMD_WRITE, kText, 5), 0);
    CHECK_EQ(beeps.calls, 1u);
    CHECK_EQ(beeps.screen, screen);
    const ConsoleTerminal* t = g_console.terminal(unit);
    CHECK(t != nullptr);
    CHECK_EQ(t->char_at(0, 0), u32{' '});
    CHECK_EQ(t->cursor_column(), 0u);
    r.close_device();
}

void close_frees_the_unit() {
    Rig r;
    const u32 free_before = g_exec.free_bytes();
    CHECK_EQ(r.open(CONU_STANDARD, kWindow), 0u);
    CHECK(g_exec.free_bytes() < free_before);
    r.close_device();
    CHECK_EQ(g_exec.free_bytes(), free_before);
    CHECK_EQ(r.get32(kRequest + io_Unit), 0u);
    CHECK_EQ(r.get32(kRequest + io_Device), 0u);
    CHECK_EQ(r.get16(g_console.device_base() + LIB_OPENCNT), 0u);

    CHECK_EQ(r.open(CONU_LIBRARY, 0), 0u);
    r.close_device();
    CHECK_EQ(g_exec.free_bytes(), free_before);
}

}

// The snip ConClip copies to the clipboard: SetConSnip keeps a copy,
// GetConSnip hands out an AllocVec copy FreeVec takes back, and the snip
// hooks register once each.
void snip_and_snip_hooks() {
    Rig r;
    CHECK_EQ(r.open(CONU_LIBRARY, 0), 0u);
    const u32 base = g_console.device_base();
    CHECK_EQ(r.call(base, console_lvo::GetConSnip), ExitReason::Returned);
    CHECK_EQ(r.m.cpu.d[0], 0u);

    const char text[] = "dir ram:";
    for (u32 i = 0; i < sizeof text; ++i) {
        r.put8(kBuffer + i, static_cast<u8>(text[i]));
    }
    r.m.cpu.a[0] = kBuffer;
    CHECK_EQ(r.call(base, console_lvo::SetConSnip), ExitReason::Returned);
    CHECK_EQ(r.m.cpu.d[0], 1u);
    CHECK(std::string(g_console.snip()) == "dir ram:");

    const u32 before = g_exec.free_bytes();
    CHECK_EQ(r.call(base, console_lvo::GetConSnip), ExitReason::Returned);
    const u32 copy = r.m.cpu.d[0];
    CHECK(copy != 0 && copy != kBuffer);
    for (u32 i = 0; i < sizeof text; ++i) {
        CHECK_EQ(r.get8(copy + i), static_cast<u32>(static_cast<u8>(text[i])));
    }
    r.m.cpu.a[1] = copy;
    CHECK_EQ(r.call(g_exec.exec_base(), exec_lvo::FreeVec), ExitReason::Returned);
    CHECK_EQ(g_exec.free_bytes(), before);

    constexpr u32 kHook = kBuffer + 0x100;
    r.m.cpu.a[0] = kHook;
    CHECK_EQ(r.call(base, console_lvo::AddConSnipHook), ExitReason::Returned);
    r.m.cpu.a[0] = kHook;
    CHECK_EQ(r.call(base, console_lvo::AddConSnipHook), ExitReason::Returned);
    u32 registered = 0;
    for (u32 i = 0; i < ConsoleDevice::kMaxSnipHooks; ++i) {
        registered += g_console.snip_hook(i) == kHook ? 1 : 0;
    }
    CHECK_EQ(registered, 1u);
    r.m.cpu.a[0] = kHook;
    CHECK_EQ(r.call(base, console_lvo::RemConSnipHook), ExitReason::Returned);
    for (u32 i = 0; i < ConsoleDevice::kMaxSnipHooks; ++i) {
        CHECK(g_console.snip_hook(i) != kHook);
    }

    r.m.cpu.a[0] = 0;
    CHECK_EQ(r.call(base, console_lvo::SetConSnip), ExitReason::Returned);
    CHECK_EQ(r.call(base, console_lvo::GetConSnip), ExitReason::Returned);
    CHECK_EQ(r.m.cpu.d[0], 0u);
}

int main() {
    window_units_open_and_library_unit_needs_no_window();
    opening_without_a_window_or_with_a_bad_unit_fails();
    opens_are_counted_and_a_null_request_faults();
    units_opened_by_the_host_are_counted_too();
    only_requests_without_the_quick_flag_are_replied();
    ask_keymap_returns_the_default_keymap();
    set_keymap_changes_only_that_unit();
    default_keymap_commands_use_the_keymap_library_default();
    library_unit_converts_raw_keys_like_keymap_library();
    write_clear_read_and_unknown_commands();
    a_bel_flashes_the_screen_and_is_not_printed();
    a_bel_beeps_once_and_a_beep_patch_writing_a_bel_does_not_recurse();
    close_frees_the_unit();
    snip_and_snip_hooks();
    return check::finish("test_console_device");
}
