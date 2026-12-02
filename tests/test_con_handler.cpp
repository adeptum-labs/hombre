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

}

int main() {
    a_unit_draws_its_text_into_the_window();
    a_resized_window_is_laid_out_again();
    a_write_from_within_a_write_runs_after_it();
    a_cell_outside_the_grid_is_a_blank();
    return check::finish("test_con_handler");
}
