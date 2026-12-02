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

// Console windows: console.device drawing a window unit, and the CON: and
// RAW: handlers dos opens such windows for.

#include "all_libs_rig.hpp"
#include "abi/hombre_patch.h"
#include "libs/raster.hpp"

#include <cstring>
#include <initializer_list>
#include <string>

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using namespace hombre::console_ndk;
using namespace exec_rig;

namespace {

using i16 = __INT16_TYPE__;

constexpr u32 kNewScreen = kData;
constexpr u32 kNewWindow = kData + 0x500;
constexpr u32 kTitle = kData + 0x700;
constexpr u32 kRequest = kData + 0x800;

struct Libraries {
    Rig r;
    u32 screen = 0;

    Libraries() {
        make_every_library(r);
        r.put16(kNewScreen + ns_Width, 640);
        r.put16(kNewScreen + ns_Height, 400);
        r.put16(kNewScreen + ns_Depth, 2);
        r.put8(kNewScreen + ns_BlockPen, 1);
        r.put16(kNewScreen + ns_Type, CUSTOMSCREEN);
        screen = g_intuition.open_screen(kNewScreen, 0);
        CHECK(screen != 0);
        g_intuition.set_default_screen(screen);
        g_exec.set_this_task(g_dos.process());
    }

    // A dos call from 68000 code, D1 to D4 as given; D0.
    u32 dos(u32 lvo, u32 d1, u32 d2 = 0, u32 d3 = 0, u32 d4 = 0) {
        r.m.cpu.d[1] = d1;
        r.m.cpu.d[2] = d2;
        r.m.cpu.d[3] = d3;
        r.m.cpu.d[4] = d4;
        r.call(g_dos.dos_base(), lvo);
        return r.m.cpu.d[0];
    }

    u32 port_of(u32 fh) const { return r.get32(((fh & 0x003FFFFF) << 2) + fh_Type); }

    std::string read(u32 fh, u32 length = 64) {
        u8 buffer[256];
        u32 got = 0;
        u32 error = 0;
        CHECK(g_dos.read_handle(fh, buffer, length, got, error));
        return std::string(reinterpret_cast<const char*>(buffer), got);
    }

    void type(std::initializer_list<u16> codes, u16 qualifier = 0) {
        for (u16 code : codes) {
            g_intuition.raw_key(code, qualifier);
            g_intuition.raw_key(code | 0x80, qualifier);
        }
    }

    std::string row(u32 port, u32 row) {
        const ConsoleTerminal* t = g_console.terminal(g_con.unit_of(port));
        std::string out;
        for (u32 column = 0; t != nullptr && column < t->columns(); ++column) {
            out += static_cast<char>(t->char_at(row, column));
        }
        while (!out.empty() && out.back() == ' ') {
            out.pop_back();
        }
        return out;
    }

    u32 window(i32 left, i32 top, i32 width, i32 height) {
        r.str(kTitle, "console");
        r.put16(kNewWindow + nw_LeftEdge, static_cast<u32>(left));
        r.put16(kNewWindow + nw_TopEdge, static_cast<u32>(top));
        r.put16(kNewWindow + nw_Width, static_cast<u32>(width));
        r.put16(kNewWindow + nw_Height, static_cast<u32>(height));
        r.put8(kNewWindow + nw_BlockPen, 1);
        r.put32(kNewWindow + nw_Flags, WFLG_SIZEGADGET | WFLG_DRAGBAR);
        r.put32(kNewWindow + nw_Title, kTitle);
        r.put32(kNewWindow + nw_Screen, screen);
        r.put16(kNewWindow + nw_MaxWidth, 0xFFFF);
        r.put16(kNewWindow + nw_MaxHeight, 0xFFFF);
        r.put16(kNewWindow + nw_Type, CUSTOMSCREEN);
        const u32 w = g_intuition.open_window(kNewWindow, 0, false);
        CHECK(w != 0);
        return w;
    }

    u32 pixel(i32 x, i32 y) {
        raster::Bitmap bm{};
        const u32 at = screen + sc_BitMap;
        bm.bytes_per_row = r.get16(at + bm_BytesPerRow);
        bm.rows = r.get16(at + bm_Rows);
        bm.depth = r.get8(at + bm_Depth);
        for (u32 plane = 0; plane < 8; ++plane) {
            bm.planes[plane] = r.get32(at + bm_Planes + plane * 4);
        }
        bm.addr = at;
        native::Bus bus(r.m);
        return raster::read_pixel(bus, bm, x, y);
    }

    // How many pixels of a cell of the window's console are in pen.
    u32 cell_pixels(u32 window, u32 unit, u32 row, u32 column, u32 pen) {
        const i32 x0 = static_cast<i16>(r.get16(window + wd_LeftEdge)) +
                       static_cast<i16>(r.get16(unit + cu_XROrigin)) +
                       static_cast<i32>(column * r.get16(unit + cu_XRSize));
        const i32 y0 = static_cast<i16>(r.get16(window + wd_TopEdge)) +
                       static_cast<i16>(r.get16(unit + cu_YROrigin)) +
                       static_cast<i32>(row * r.get16(unit + cu_YRSize));
        u32 n = 0;
        for (i32 y = y0; y < y0 + static_cast<i32>(r.get16(unit + cu_YRSize)); ++y) {
            for (i32 x = x0; x < x0 + static_cast<i32>(r.get16(unit + cu_XRSize)); ++x) {
                n += pixel(x, y) == pen ? 1 : 0;
            }
        }
        return n;
    }

    void write(u32 unit, const char* text) {
        g_console.write(unit, reinterpret_cast<const u8*>(text),
                        static_cast<u32>(std::strlen(text)));
    }
};

void a_unit_draws_its_text_into_the_window() {
    Libraries l;
    const u32 window = l.window(40, 30, 300, 150);
    CHECK(g_console.open_unit(kRequest, window));
    const u32 unit = l.r.get32(kRequest + io_Unit);
    CHECK(unit != 0);
    CHECK_EQ(l.r.get32(unit + cu_Window), window);
    CHECK_EQ(l.r.get32(kRequest + io_Device), g_console.device_base());
    const u32 cell_w = l.r.get16(unit + cu_XRSize);
    const u32 cell_h = l.r.get16(unit + cu_YRSize);
    CHECK(cell_w > 0 && cell_h > 0);
    const i32 inner_w = static_cast<i32>(l.r.get16(window + wd_Width)) -
                        l.r.get8(window + wd_BorderLeft) - l.r.get8(window + wd_BorderRight);
    CHECK_EQ(l.r.get16(unit + cu_XMax), static_cast<u32>(inner_w) / cell_w - 1);
    l.write(unit, "AB\x9b" "3;5HC");
    CHECK(l.cell_pixels(window, unit, 0, 0, 1) > 0);
    CHECK(l.cell_pixels(window, unit, 0, 1, 1) > 0);
    CHECK_EQ(l.cell_pixels(window, unit, 0, 2, 1), 0u);
    CHECK(l.cell_pixels(window, unit, 2, 4, 1) > 0);
    CHECK_EQ(l.r.get16(unit + cu_XCP), 5u);
    CHECK_EQ(l.r.get16(unit + cu_YCP), 2u);
    // The cursor is a cell in the text pen.
    CHECK_EQ(l.cell_pixels(window, unit, 2, 5, 1), cell_w * cell_h);
    l.write(unit, "\x9b" "0 p\x9b" "1;1H\x9b" "K");
    CHECK_EQ(l.cell_pixels(window, unit, 0, 0, 1), 0u);
    CHECK_EQ(l.cell_pixels(window, unit, 2, 5, 1), 0u);
    l.write(unit, "\x9b" "32mX");
    CHECK(l.cell_pixels(window, unit, 0, 0, 2) > 0);
    g_console.close_unit(kRequest);
    CHECK_EQ(l.r.get32(kRequest + io_Unit), 0u);
    CHECK(g_console.terminal(unit) == nullptr);
}

void a_resized_window_is_laid_out_again() {
    Libraries l;
    const u32 window = l.window(0, 20, 200, 100);
    CHECK(g_console.open_unit(kRequest, window));
    const u32 unit = l.r.get32(kRequest + io_Unit);
    const u32 old_max = l.r.get16(unit + cu_XMax);
    l.write(unit, "hello");
    g_intuition.size_window_to(window, 400, 200);
    CHECK(g_console.fit_window(unit));
    CHECK(l.r.get16(unit + cu_XMax) > old_max);
    CHECK(!g_console.fit_window(unit));
    CHECK(l.cell_pixels(window, unit, 0, 0, 1) > 0);
    l.write(unit, "\x9b" "0 q");
    u8 reply[32];
    const u32 n = g_console.take_replies(unit, reply, sizeof reply);
    const std::string expect = "\x9b" "1;1;" +
                               std::to_string(l.r.get16(unit + cu_YMax) + 1) + ";" +
                               std::to_string(l.r.get16(unit + cu_XMax) + 1) + " r";
    CHECK(std::string(reinterpret_cast<const char*>(reply), n) == expect);
    g_console.close_unit(kRequest);
}

// A Move patch that writes to the unit being drawn, and resizes its
// window, from within the unit's own write.
struct Reentry {
    u32 unit = 0;
    u32 window = 0;
    u32 calls = 0;
};

void write_from_move(HombreCall*, HombreRegs*, void* user) {
    Reentry& e = *static_cast<Reentry*>(user);
    if (e.calls++ != 0) {
        return;
    }
    const char nested[] = "XY";
    g_console.write(e.unit, reinterpret_cast<const u8*>(nested), 2);
    g_intuition.size_window_to(e.window, 400, 200);
    CHECK(!g_console.fit_window(e.unit));
    g_console.redraw(e.unit);
}

std::string grid_of(u32 unit) {
    const ConsoleTerminal* t = g_console.terminal(unit);
    std::string out;
    for (u32 row = 0; row < t->rows(); ++row) {
        for (u32 column = 0; column < t->columns(); ++column) {
            out += static_cast<char>(t->char_at(row, column));
        }
        out += '\n';
    }
    out += std::to_string(t->cursor_row()) + "," + std::to_string(t->cursor_column());
    return out;
}

void a_write_from_within_a_write_runs_after_it() {
    std::string expect;
    {
        Libraries l;
        const u32 window = l.window(0, 20, 200, 100);
        CHECK(g_console.open_unit(kRequest, window));
        const u32 unit = l.r.get32(kRequest + io_Unit);
        l.write(unit, "hello\nworld");
        l.write(unit, "XY");
        g_intuition.size_window_to(window, 400, 200);
        CHECK(g_console.fit_window(unit));
        expect = grid_of(unit);
        g_console.close_unit(kRequest);
    }
    Libraries l;
    const u32 window = l.window(0, 20, 200, 100);
    CHECK(g_console.open_unit(kRequest, window));
    const u32 unit = l.r.get32(kRequest + io_Unit);
    const u32 old_max = l.r.get16(unit + cu_XMax);
    Reentry e{unit, window, 0};
    const HombrePatchDesc desc{sizeof(HombrePatchDesc), g_graphics.graphics_base(),
                               -static_cast<i32>(graphics_lvo::Move), 0, write_from_move, &e,
                               "console reentry"};
    u32 handle = 0;
    u32 old = 0;
    CHECK_EQ(hombre_patch_api(HOMBRE_PATCH_ABI)->install(&desc, &handle, &old), HOMBRE_OK);
    l.write(unit, "hello\nworld");
    CHECK(e.calls > 0);
    CHECK(l.r.get16(unit + cu_XMax) > old_max);
    CHECK(grid_of(unit) == expect);
    CHECK_EQ(hombre_patch_api(HOMBRE_PATCH_ABI)->remove(handle), HOMBRE_OK);
    g_console.close_unit(kRequest);
}

void a_cell_outside_the_grid_is_a_blank() {
    ConsoleTerminal t;
    t.reset(10, 5);
    CHECK_EQ(t.char_at(5, 0), static_cast<u8>(' '));
    CHECK_EQ(t.char_at(0, 10), static_cast<u8>(' '));
    CHECK_EQ(t.char_at(0xFFFFFFFFu, 0xFFFFFFFFu), static_cast<u8>(' '));
}

// Raw key codes of the US keymap.
constexpr u16 kKeyA = 0x20;
constexpr u16 kKeyB = 0x35;
constexpr u16 kKeyC = 0x33;
constexpr u16 kKeyH = 0x25;
constexpr u16 kKeyI = 0x17;
constexpr u16 kKeyBackslash = 0x0D;
constexpr u16 kKeyBackspace = 0x41;
constexpr u16 kKeyReturn = 0x44;
constexpr u16 kKeyUp = 0x4C;
constexpr u16 kKeyLeft = 0x4F;
constexpr u16 kControl = 0x0008;
constexpr u32 kInfo = kData + 0x900;
constexpr u32 kPacket = kData + 0xA00;
constexpr u32 kReplyPort = kData + 0xB00;

void con_opens_a_window_as_its_name_asks() {
    Libraries l;
    const u32 fh = g_dos.open_redirection("CON:10/20/300/100/Test window/CLOSE", true, false);
    CHECK(fh != 0);
    const u32 port = l.port_of(fh);
    CHECK(g_con.owns(port));
    const u32 window = g_con.window_of(port);
    CHECK(window != 0);
    CHECK_EQ(l.r.get16(window + wd_LeftEdge), 10u);
    CHECK_EQ(l.r.get16(window + wd_TopEdge), 20u);
    CHECK_EQ(l.r.get16(window + wd_Width), 300u);
    CHECK_EQ(l.r.get16(window + wd_Height), 100u);
    CHECK(l.r.read_str(l.r.get32(window + wd_Title)) == "Test window");
    CHECK((l.r.get32(window + wd_Flags) & WFLG_CLOSEGADGET) != 0);
    CHECK_EQ(l.r.get32(l.r.get32(window + wd_RPort) + 0) != 0, true);
    CHECK_EQ(l.dos(dos_lvo::IsInteractive, fh), DOSTRUE);
    CHECK(g_dos.write_handle(fh, reinterpret_cast<const u8*>("hello\nworld"), 11));
    CHECK(l.row(port, 0) == "hello");
    CHECK(l.row(port, 1) == "world");
    u32 old = 0;
    u32 error = 0;
    CHECK(!g_dos.seek_handle(fh, 0, OFFSET_BEGINNING, old, error));
    CHECK_EQ(error, ERROR_ACTION_NOT_KNOWN);
    g_dos.close_redirection(fh);
    CHECK(!g_con.owns(port));
    CHECK(!g_intuition.window_open(window));
}

void a_bad_name_and_a_lock_are_refused() {
    Libraries l;
    CHECK_EQ(g_dos.open_redirection("CON:x/0/100/50/T", true, false), 0u);
    CHECK_EQ(g_dos.last_error(), ERROR_BAD_TEMPLATE);
    CHECK_EQ(g_dos.lock_path("CON:"), 0u);
    CHECK_EQ(g_dos.last_error(), ERROR_ACTION_NOT_KNOWN);
    CHECK_EQ(g_dos.lock_path("RAW:0/0/100/50/T"), 0u);
}

void con_reads_an_edited_line() {
    Libraries l;
    const u32 fh = g_dos.open_redirection("CON:0/0/400/200/Edit", false, false);
    CHECK(fh != 0);
    const u32 port = l.port_of(fh);
    l.type({kKeyH, kKeyI, kKeyBackspace, kKeyA, kKeyLeft, kKeyB, kKeyReturn});
    CHECK(l.read(fh) == "hba\n");
    CHECK(l.row(port, 0) == "hba");
    // The line comes back from the history.
    l.type({kKeyUp, kKeyC, kKeyReturn});
    CHECK(l.read(fh, 2) == "hb");
    CHECK(l.read(fh) == "ac\n");
    CHECK(l.row(port, 1) == "hbac");
    // Ctrl+\ ends the input, after what was typed before it.
    l.type({kKeyA});
    l.type({kKeyBackslash}, kControl);
    CHECK(l.read(fh) == "a");
    CHECK(l.read(fh) == "");
    g_dos.close_redirection(fh);
}

void raw_hands_over_every_key() {
    Libraries l;
    const u32 fh = g_dos.open_redirection("RAW:0/0/400/200/Raw", false, false);
    CHECK(fh != 0);
    const u32 port = l.port_of(fh);
    CHECK_EQ(l.dos(dos_lvo::WaitForChar, fh, 0), DOSFALSE);
    l.type({kKeyA, kKeyUp});
    CHECK_EQ(l.dos(dos_lvo::WaitForChar, fh, 0), DOSTRUE);
    CHECK(l.read(fh) == "a\x9b" "A");
    CHECK(l.row(port, 0) == "");
    // SetMode switches the handle between cooked and raw.
    CHECK_EQ(l.dos(dos_lvo::SetMode, fh, 0), DOSTRUE);
    l.type({kKeyB});
    CHECK_EQ(l.dos(dos_lvo::WaitForChar, fh, 0), DOSFALSE);
    l.type({kKeyReturn});
    CHECK(l.read(fh) == "b\n");
    CHECK_EQ(l.dos(dos_lvo::SetMode, fh, 1), DOSTRUE);
    l.type({kKeyC});
    CHECK(l.read(fh) == "c");
    g_dos.close_redirection(fh);
}

void control_keys_signal_the_reader() {
    Libraries l;
    const u32 fh = g_dos.open_redirection("CON:0/0/400/200/Break", false, false);
    const u32 task = g_exec.this_task();
    l.r.put32(task + TC_SIGRECVD, 0);
    // The keys are taken at the handle's next I/O, and type nothing.
    l.type({kKeyC}, kControl);
    CHECK_EQ(l.dos(dos_lvo::WaitForChar, fh, 0), DOSFALSE);
    CHECK_EQ(l.r.get32(task + TC_SIGRECVD) & 0xF000u, SIGBREAKF_CTRL_C);
    l.r.put32(task + TC_SIGRECVD, 0);
    g_dos.close_redirection(fh);
}

void disk_info_gives_the_window_and_its_unit() {
    Libraries l;
    const u32 fh = g_dos.open_redirection("CON:0/0/320/120/Info", true, false);
    const u32 port = l.port_of(fh);
    const u32 window = g_con.window_of(port);
    CHECK_EQ(l.dos(dos_lvo::DoPkt, port, ACTION_DISK_INFO, kInfo >> 2), DOSTRUE);
    CHECK_EQ(l.r.get32(kInfo + id_DiskType), con_handler_ndk::ID_CON);
    CHECK_EQ(l.r.get32(kInfo + id_VolumeNode), window);
    const u32 io = l.r.get32(kInfo + id_InUse);
    const u32 unit = l.r.get32(io + io_Unit);
    CHECK_EQ(unit, g_con.unit_of(port));
    CHECK_EQ(l.r.get32(unit + cu_Window), window);
    g_intuition.size_window_to(window, 400, 200);
    const u32 old_max = l.r.get16(unit + cu_XMax);
    CHECK_EQ(l.dos(dos_lvo::DoPkt, port, ACTION_DISK_INFO, kInfo >> 2), DOSTRUE);
    CHECK(l.r.get16(unit + cu_XMax) > old_max);
    // ACTION_SCREEN_MODE by PutMsg, as a program sends it to pr_ConsoleTask.
    l.r.new_list(kReplyPort + mp_MsgList);
    l.r.put8(kReplyPort + LN_TYPE, NT_MSGPORT);
    l.r.put8(kReplyPort + mp_Flags, PA_IGNORE);
    l.r.put32(kPacket + LN_NAME, kPacket + sp_Pkt);
    l.r.put32(kPacket + mn_ReplyPort, kReplyPort);
    l.r.put32(kPacket + sp_Pkt + dp_Link, kPacket);
    l.r.put32(kPacket + sp_Pkt + dp_Port, kReplyPort);
    l.r.put32(kPacket + sp_Pkt + dp_Type, con_handler_ndk::ACTION_SCREEN_MODE);
    l.r.put32(kPacket + sp_Pkt + dp_Arg1, DOSTRUE);
    l.r.m.cpu.a[0] = port;
    l.r.m.cpu.a[1] = kPacket;
    l.r.exec(exec_lvo::PutMsg);
    CHECK_EQ(g_exec.get_message(kReplyPort), kPacket);
    CHECK_EQ(l.r.get32(kPacket + sp_Pkt + dp_Res1), DOSTRUE);
    CHECK_EQ(l.dos(dos_lvo::DoPkt, port, ACTION_DISK_INFO, kInfo >> 2), DOSTRUE);
    CHECK_EQ(l.r.get32(kInfo + id_DiskType), con_handler_ndk::ID_RAWCON);
    CHECK_EQ(l.dos(dos_lvo::DoPkt, port, ACTION_LOCATE_OBJECT, 0, 0), DOSFALSE);
    CHECK_EQ(g_dos.last_error(), ERROR_ACTION_NOT_KNOWN);
    g_dos.close_redirection(fh);
}

void the_close_gadget_ends_the_input() {
    Libraries l;
    const u32 fh = g_dos.open_redirection("CON:0/0/320/120/Gadget/CLOSE", false, false);
    const u32 port = l.port_of(fh);
    const u32 window = g_con.window_of(port);
    l.r.put32(kPacket + im_Class, IDCMP_CLOSEWINDOW);
    l.r.put32(kPacket + mn_ReplyPort, 0);
    CHECK(g_exec.post_message(l.r.get32(window + wd_UserPort), kPacket));
    CHECK(l.read(fh) == "");
    g_dos.close_redirection(fh);
}

void size_reports_come_when_asked_for() {
    Libraries l;
    const u32 fh = g_dos.open_redirection("RAW:0/0/320/120/Sizes", false, false);
    const u32 port = l.port_of(fh);
    const u32 window = g_con.window_of(port);
    CHECK(g_dos.write_handle(fh, reinterpret_cast<const u8*>("\x9b" "12{"), 4));
    g_intuition.size_window_to(window, 400, 200);
    const std::string report = l.read(fh);
    CHECK(report.rfind("\x9b" "12;", 0) == 0);
    CHECK(!report.empty() && report.back() == '|');
    g_dos.close_redirection(fh);
}

void star_opens_the_console_task_window() {
    Libraries l;
    const u32 fh = g_dos.open_redirection("CON:0/0/320/120/Star", true, false);
    const u32 port = l.port_of(fh);
    l.r.put32(g_dos.process() + pr_ConsoleTask, port);
    const u32 star = g_dos.open_redirection("*", true, false);
    CHECK(star != 0);
    CHECK_EQ(l.port_of(star), port);
    g_dos.close_redirection(fh);
    CHECK(g_con.owns(port));
    CHECK(g_dos.write_handle(star, reinterpret_cast<const u8*>("x"), 1));
    CHECK(l.row(port, 0) == "x");
    g_dos.close_redirection(star);
    CHECK(!g_con.owns(port));
    l.r.put32(g_dos.process() + pr_ConsoleTask, 0);
}

}

int main() {
    a_unit_draws_its_text_into_the_window();
    a_resized_window_is_laid_out_again();
    a_write_from_within_a_write_runs_after_it();
    a_cell_outside_the_grid_is_a_blank();
    con_opens_a_window_as_its_name_asks();
    a_bad_name_and_a_lock_are_refused();
    con_reads_an_edited_line();
    raw_hands_over_every_key();
    control_keys_signal_the_reader();
    disk_info_gives_the_window_and_its_unit();
    the_close_gadget_ends_the_input();
    size_reports_come_when_asked_for();
    star_opens_the_console_task_window();
    return check::finish("test_con_handler");
}
