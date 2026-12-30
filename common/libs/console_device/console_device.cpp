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

#include "console_device.hpp"

#include "../exec/device_common.hpp"
#include "../graphics/graphics.hpp"
#include "../intuition/intuition.hpp"

#include <algorithm>

namespace hombre {

using m68k::Machine;
using native::Bus;
using namespace console_ndk;
using namespace keymap_ndk;
using namespace ndk;

namespace {

constexpr u32 kNulTerminated = 0xFFFFFFFF;  // an io_Length of -1 for CMD_WRITE
constexpr u32 kTabWidth = 8;
constexpr u32 kAllSoftStyles = 7;
// What a unit shows on a window it cannot measure.
constexpr u32 kUnknownColumns = 80;
constexpr u32 kUnknownRows = 24;

void copy_keymap(Bus& b, u32 to, u32 from) {
    for (u32 i = 0; i < KEYMAP_SIZE; i += 4) {
        b.w32(to + i, b.r32(from + i));
    }
}

bool opens_a_window(u32 unit) {
    return unit == CONU_STANDARD || unit == CONU_CHARMAP || unit == CONU_SNIPMAP;
}

void set_bit(Bus& b, u32 at, u32 bit, bool on) {
    const u32 byte = at + bit / 8;
    const u32 mask = 1u << (bit % 8);
    const u32 old = b.r8(byte);
    b.w8(byte, on ? old | mask : old & ~mask);
}

}

// Draws a unit's terminal into its window's RastPort, each cell at its
// place inside the borders, in the window's font.
class ConsoleDevice::Canvas final : public TerminalCanvas {
public:
    Canvas(ConsoleDevice& device, const Unit& unit, bool live, bool* beep = nullptr)
        : gfx_(device.graphics_),
          u_(unit.g),
          live_(live && device.graphics_ != nullptr),
          beep_(beep) {}

    void draw(u32 row, u32 column, const u8* text, u32 count,
              const TerminalStyle& style) override {
        if (!live_ || count == 0) {
            return;
        }
        u8 fg = style.inverse ? style.bg : style.fg;
        const u8 bg = style.inverse ? style.fg : style.bg;
        fg = style.concealed ? bg : fg;
        gfx_->set_pens(u_.rp, fg, bg, ndk::JAM2);
        if (style.soft != soft_) {
            gfx_->set_soft_style(u_.rp, style.soft, kAllSoftStyles);
            soft_ = style.soft;
        }
        gfx_->move(u_.rp, u_.origin_x + static_cast<i32>(column * u_.cell_w),
                u_.origin_y + static_cast<i32>(row * u_.cell_h + u_.baseline));
        gfx_->text_in(u_.rp, u_.font, text, count);
    }

    void fill(u32 row, u32 column, u32 columns, u32 rows, u8 pen, bool whole) override {
        if (!live_) {
            return;
        }
        gfx_->set_a_pen(u_.rp, pen);
        if (whole) {
            gfx_->rect_fill(u_.rp, u_.origin_x, u_.origin_y, u_.origin_x + u_.inner_w - 1,
                         u_.origin_y + u_.inner_h - 1);
            return;
        }
        const i32 x = u_.origin_x + static_cast<i32>(column * u_.cell_w);
        const i32 y = u_.origin_y + static_cast<i32>(row * u_.cell_h);
        gfx_->rect_fill(u_.rp, x, y, x + static_cast<i32>(columns * u_.cell_w) - 1,
                     y + static_cast<i32>(rows * u_.cell_h) - 1);
    }

    void scroll(u32 top, u32 bottom, i32 count, u8 pen) override {
        if (!live_) {
            return;
        }
        gfx_->set_b_pen(u_.rp, pen);
        const i32 y0 = u_.origin_y + static_cast<i32>(top * u_.cell_h);
        const i32 y1 = u_.origin_y + static_cast<i32>(bottom * u_.cell_h) - 1;
        gfx_->scroll(u_.rp, 0, count * static_cast<i32>(u_.cell_h), u_.origin_x, y0,
                  u_.origin_x + u_.inner_w - 1, y1);
    }

    void beep() override {
        if (beep_ != nullptr) {
            *beep_ = true;
        }
    }

    // Gives the RastPort its plain style back for the program's own text.
    ~Canvas() {
        if (live_ && soft_ != 0) {
            gfx_->set_soft_style(u_.rp, 0, kAllSoftStyles);
        }
    }

    Canvas(const Canvas&) = delete;
    Canvas& operator=(const Canvas&) = delete;

private:
    Graphics* gfx_;
    const Geometry& u_;
    bool live_;
    bool* beep_;
    u8 soft_ = 0;
};

ConsoleDevice::Unit* ConsoleDevice::find(u32 conunit) {
    return conunit == 0 ? nullptr
                        : units_.find_if([conunit](const Unit& u) { return u.conunit == conunit; });
}

const ConsoleDevice::Unit* ConsoleDevice::find(u32 conunit) const {
    return conunit == 0 ? nullptr
                        : units_.find_if([conunit](const Unit& u) { return u.conunit == conunit; });
}

const ConsoleTerminal* ConsoleDevice::terminal(u32 unit) const {
    const Unit* u = find(unit);
    return u != nullptr ? &u->terminal : nullptr;
}

bool ConsoleDevice::drawable(const Unit& u) const {
    return graphics_ != nullptr && intuition_ != nullptr && u.g.rp != 0 &&
           intuition_->window_open(u.window);
}

// Where the cells of the window lie and how large they are: inside the
// borders, or all of a GimmeZeroZero window's inner RastPort, in the
// RastPort's font. False for a window Intuition does not have open.
bool ConsoleDevice::measure(Bus& b, u32 w, Geometry& g) {
    g = Geometry{};
    if (graphics_ == nullptr || intuition_ == nullptr || !intuition_->window_open(w)) {
        return false;
    }
    g.rp = b.r32(w + wd_RPort);
    const u32 font = g.rp != 0 ? b.r32(g.rp + rp_Font) : 0;
    g.font = font != 0 ? font : graphics_->default_font();
    const Graphics::FontMetrics metrics = graphics_->font_metrics(g.font);
    g.cell_w = metrics.x_size > 0 ? static_cast<u32>(metrics.x_size) : 8;
    g.cell_h = metrics.y_size > 0 ? static_cast<u32>(metrics.y_size) : 8;
    g.baseline = metrics.baseline >= 0 ? static_cast<u32>(metrics.baseline) : 6;
    if ((b.r32(w + wd_Flags) & WFLG_GIMMEZEROZERO) != 0) {
        g.inner_w = static_cast<i16>(b.r16(w + wd_GZZWidth));
        g.inner_h = static_cast<i16>(b.r16(w + wd_GZZHeight));
    } else {
        g.origin_x = static_cast<i32>(b.r8(w + wd_BorderLeft));
        g.origin_y = static_cast<i32>(b.r8(w + wd_BorderTop));
        g.inner_w = static_cast<i16>(b.r16(w + wd_Width)) - g.origin_x -
                    static_cast<i32>(b.r8(w + wd_BorderRight));
        g.inner_h = static_cast<i16>(b.r16(w + wd_Height)) - g.origin_y -
                    static_cast<i32>(b.r8(w + wd_BorderBottom));
    }
    g.inner_w = g.inner_w > 0 ? g.inner_w : 0;
    g.inner_h = g.inner_h > 0 ? g.inner_h : 0;
    return b.ok() && g.rp != 0;
}

// Never while a write is under way: the terminal's grid is replaced, and the
// write runs over it. The outer write lays the unit out when it ends.
void ConsoleDevice::lay_out(Unit& u) {
    if (u.busy != 0) {
        u.resized = true;
        return;
    }
    Bus b(*machine_);
    u.resized = false;
    if (!measure(b, u.window, u.g)) {
        return;
    }
    const u32 columns = static_cast<u32>(u.g.inner_w) / u.g.cell_w;
    const u32 rows = static_cast<u32>(u.g.inner_h) / u.g.cell_h;
    ++u.busy;
    Canvas canvas(*this, u, drawable(u));
    intuition_->begin_batch();
    u.terminal.resize(columns, rows, canvas);
    intuition_->end_batch();
    --u.busy;
    sync(b, u);
}

// The ConUnit as the terminal now stands.
void ConsoleDevice::sync(Bus& b, const Unit& u) {
    const ConsoleTerminal& t = u.terminal;
    const u32 at = u.conunit;
    const u32 columns = t.page_columns();
    const u32 rows = t.page_rows();
    b.w16(at + cu_XCP, t.cursor_column());
    b.w16(at + cu_YCP, t.cursor_row());
    b.w16(at + cu_XCCP, t.cursor_column());
    b.w16(at + cu_YCCP, t.cursor_row());
    b.w16(at + cu_XMax, columns - 1);
    b.w16(at + cu_YMax, rows - 1);
    b.w16(at + cu_XRSize, u.g.cell_w);
    b.w16(at + cu_YRSize, u.g.cell_h);
    b.w16(at + cu_XROrigin, static_cast<u32>(u.g.origin_x));
    b.w16(at + cu_YROrigin, static_cast<u32>(u.g.origin_y));
    b.w16(at + cu_XRExtant, static_cast<u32>(u.g.origin_x) + columns * u.g.cell_w - 1);
    b.w16(at + cu_YRExtant, static_cast<u32>(u.g.origin_y) + rows * u.g.cell_h - 1);
    b.w8(at + cu_FgPen, t.style().fg);
    b.w8(at + cu_BgPen, t.style().bg);
    b.w8(at + cu_AlgoStyle, t.style().soft);
    b.w32(at + cu_Font, u.g.font);
    b.w16(at + cu_TxHeight, u.g.cell_h);
    b.w16(at + cu_TxWidth, u.g.cell_w);
    b.w16(at + cu_TxBaseline, u.g.baseline);
    set_bit(b, at + cu_Modes, M_LNM, t.linefeed_newline());
    set_bit(b, at + cu_Modes, PMB_ASM, t.auto_scroll());
    set_bit(b, at + cu_Modes, PMB_AWM, t.auto_wrap());
    for (u32 event_class = 0; event_class < 24; ++event_class) {
        set_bit(b, at + cu_RawEvents, event_class, t.reports(event_class));
    }
}

bool ConsoleDevice::make_unit(Bus& b, u32 window, bool hears_input, u32& conunit) {
    conunit = exec_->alloc_mem(ConUnit_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    if (conunit == 0) {
        return false;
    }
    Unit* u = units_.add();
    if (u == nullptr) {
        exec_->free_mem(conunit, ConUnit_SIZEOF);
        conunit = 0;
        return false;
    }
    const u32 list = conunit + cu_MP + mp_MsgList;
    b.w8(conunit + cu_MP + LN_TYPE, NT_MSGPORT);
    b.w8(conunit + cu_MP + mp_Flags, PA_IGNORE);
    b.w32(list + LH_HEAD, list + LH_TAIL);
    b.w32(list + LH_TAILPRED, list + LH_HEAD);
    b.w32(conunit + cu_Window, window);
    copy_keymap(b, conunit + cu_KeyMapStruct, keymaps_->default_keymap());
    for (u32 i = 0; i < MAXTABS; ++i) {
        b.w16(conunit + cu_TabStops + i * 2, i + 1 < MAXTABS ? i * kTabWidth : 0xFFFF);
    }
    b.w8(conunit + cu_Mask, 0xFF);
    b.w8(conunit + cu_DrawMode, ndk::JAM2);
    u->conunit = conunit;
    u->window = window;
    u->hears_input = hears_input;
    u->program = hears_input ? exec_->program_of(exec_->this_task()) : 0;
    const bool measured = measure(b, window, u->g);
    u->terminal.reset(measured ? static_cast<u32>(u->g.inner_w) / u->g.cell_w : kUnknownColumns,
                      measured ? static_cast<u32>(u->g.inner_h) / u->g.cell_h : kUnknownRows);
    sync(b, *u);
    if (measured) {
        intuition_->set_size_hook(window, &ConsoleDevice::on_size, this);
        if (hears_input) {
            intuition_->set_console_hook(window, &ConsoleDevice::on_input, this);
        }
    }
    return b.ok();
}

void ConsoleDevice::free_unit(u32 conunit) {
    abort_reads(conunit);
    Unit* u = find(conunit);
    if (u == nullptr) {
        return;
    }
    if (u->busy != 0) {
        u->closed = true;
        return;
    }
    const u32 window = u->window;
    units_.remove(u);
    exec_->free_mem(conunit, ConUnit_SIZEOF);
    if (intuition_ == nullptr || !intuition_->window_open(window)) {
        return;
    }
    bool shared = false;
    bool heard = false;
    for (const Unit& other : units_) {
        shared = shared || other.window == window;
        heard = heard || (other.window == window && other.hears_input);
    }
    if (!shared) {
        intuition_->set_size_hook(window, nullptr, nullptr);
    }
    if (!heard) {
        intuition_->set_console_hook(window, nullptr, nullptr);
    }
}

// Intuition resized the window, in its own task: the unit is laid out
// again by the next task that uses it, which may wait for the layers.
void ConsoleDevice::on_size(void* ctx, u32 window) {
    ConsoleDevice& d = *static_cast<ConsoleDevice*>(ctx);
    for (Unit& u : d.units_) {
        if (u.window == window) {
            u.resized = true;
        }
    }
}

void ConsoleDevice::write(u32 unit, const u8* data, u32 count) {
    Unit* u = find(unit);
    if (u == nullptr || u->closed) {
        return;
    }
    if (u->busy != 0) {
        const usize room = kMaxNested - std::min(kMaxNested, u->nested.size());
        u->nested.insert(u->nested.end(), data, data + std::min<usize>(count, room));
        return;
    }
    if (u->resized) {
        lay_out(*u);
    }
    const u32 window = u->window;
    bool beep = false;
    ++u->busy;
    std::vector<u8> more;
    for (;;) {
        const bool live = drawable(*u);
        {
            Canvas canvas(*this, *u, live, &beep);
            if (live) {
                intuition_->begin_batch();
            }
            u->terminal.write(data, count, canvas);
            if (live) {
                intuition_->end_batch();
            }
        }
        if (u->closed || u->nested.empty()) {
            break;
        }
        more.swap(u->nested);
        u->nested.clear();
        data = more.data();
        count = static_cast<u32>(more.size());
    }
    --u->busy;
    u->nested.clear();
    if (u->closed) {
        free_unit(unit);
        return;
    }
    if (u->resized) {
        lay_out(*u);
    }
    Bus b(*machine_);
    sync(b, *u);
    serve_reads(unit);
    // Last, since the patch DisplayBeep may run can close the unit.
    if (beep && intuition_ != nullptr) {
        const u32 screen = intuition_->window_screen(window);
        if (screen != 0) {
            intuition_->display_beep(screen);
        }
    }
}

u32 ConsoleDevice::take_replies(u32 unit, u8* out, u32 max) {
    Unit* u = find(unit);
    return u != nullptr ? u->terminal.take_replies(out, max) : 0;
}

void ConsoleDevice::report_event(u32 unit, u32 event_class, u32 code, u32 qualifier) {
    Unit* u = find(unit);
    if (u != nullptr) {
        u->terminal.report_event(event_class, code, qualifier);
        serve_reads(unit);
    }
}

bool ConsoleDevice::reports(u32 unit, u32 event_class) const {
    const Unit* u = find(unit);
    return u != nullptr && u->terminal.reports(event_class);
}

bool ConsoleDevice::fit_window(u32 unit) {
    Unit* u = find(unit);
    if (u == nullptr || u->closed) {
        return false;
    }
    Bus b(*machine_);
    Geometry now{};
    const bool changed = u->resized || (measure(b, u->window, now) && !(now == u->g));
    if (changed) {
        lay_out(*u);
    }
    return changed && u->busy == 0;
}

void ConsoleDevice::redraw(u32 unit) {
    Unit* u = find(unit);
    if (u == nullptr || u->closed || u->busy != 0 || !drawable(*u)) {
        return;
    }
    ++u->busy;
    {
        Canvas canvas(*this, *u, true);
        intuition_->begin_batch();
        u->terminal.redraw(canvas);
        intuition_->end_batch();
    }
    --u->busy;
    if (u->closed) {
        free_unit(unit);
    }
}

bool ConsoleDevice::open_unit(u32 io, u32 window) {
    Bus b(*machine_);
    u32 conunit = 0;
    if (!make_unit(b, window, false, conunit)) {
        return false;
    }
    b.w32(io + io_Device, base_);
    b.w32(io + io_Unit, conunit);
    b.w8(io + io_Error, 0);
    b.w16(base_ + LIB_OPENCNT, b.r16(base_ + LIB_OPENCNT) + 1);
    return b.ok();
}

void ConsoleDevice::close_unit(u32 io) {
    Bus b(*machine_);
    const u32 unit = b.r32(io + io_Unit);
    count_close(b, base_);
    b.w32(io + io_Unit, 0);
    b.w32(io + io_Device, 0);
    free_unit(unit);
}

struct ConsoleOps {
    static ConsoleDevice& of(void* ctx) { return *static_cast<ConsoleDevice*>(ctx); }

    // The unit of an open: none for library use, else a ConUnit with a
    // copy of the default KeyMap that the window's console changes without
    // touching the default.
    static bool make_unit(ConsoleDevice& c, Bus& b, u32 number, u32 window, u32& unit) {
        unit = 0;
        if (number == CONU_LIBRARY) {
            return true;
        }
        if (!opens_a_window(number) || window == 0) {
            return false;
        }
        return c.make_unit(b, window, true, unit);
    }

    static void open(void* ctx, Machine& m) {
        ConsoleDevice& c = of(ctx);
        Bus b(m);
        const u32 io_raw = m.cpu.a[1];
        const u32 dev = m.cpu.a[6];
        if (native::guest_address(m, io_raw) == 0) {
            fault_null(b);
            return;
        }
        u32 unit = 0;
        const bool opened = make_unit(c, b, m.cpu.d[0], b.r32(io_raw + io_Data), unit);
        if (!b.ok()) {
            return;
        }
        if (!opened) {
            fail_open(b, io_raw);
            return;
        }
        count_open(b, dev);
        b.w32(io_raw + io_Unit, unit);
        b.w8(io_raw + io_Error, 0);
        if (b.ok()) {
            native::set_result(m, 0);
        }
    }

    static void close(void* ctx, Machine& m) {
        ConsoleDevice& c = of(ctx);
        Bus b(m);
        const u32 io_raw = m.cpu.a[1];
        const u32 dev = m.cpu.a[6];
        count_close(b, dev);
        if (native::guest_address(m, io_raw) != 0) {
            c.free_unit(b.r32(io_raw + io_Unit));
            b.w32(io_raw + io_Unit, 0);
        }
        native::set_result(m, 0);
    }

    // The KeyMap at keymap to the buffer in io_Data.
    static i8 ask_keymap(Bus& b, u32 io_raw, u32 keymap) {
        if (b.r32(io_raw + io_Length) < KEYMAP_SIZE) {
            return IOERR_BADLENGTH;
        }
        copy_keymap(b, b.r32(io_raw + io_Data), keymap);
        b.w32(io_raw + io_Actual, KEYMAP_SIZE);
        return 0;
    }

    static i8 write(ConsoleDevice& c, Bus& b, u32 io_raw, u32 unit) {
        const u32 length = b.r32(io_raw + io_Length);
        const u32 text = b.r32(io_raw + io_Data);
        u32 written = length;
        if (length == kNulTerminated) {
            written = 0;
            while (b.ok() && b.r8(text + written) != 0) {
                ++written;
            }
        }
        const u8* bytes = written != 0 ? b.bytes_at(text, written) : nullptr;
        if (written != 0 && bytes == nullptr) {
            return 0;
        }
        c.write(unit, bytes, written);
        b.w32(io_raw + io_Actual, written);
        return 0;
    }

    static i8 run_command(ConsoleDevice& c, Bus& b, u32 io_raw, u16 cmd) {
        if (cmd == CD_ASKDEFAULTKEYMAP) {
            return ask_keymap(b, io_raw, c.keymaps_->default_keymap());
        }
        if (cmd == CD_SETDEFAULTKEYMAP) {
            c.keymaps_->set_default_keymap(b.r32(io_raw + io_Data));
            return 0;
        }
        const u32 unit = b.r32(io_raw + io_Unit);
        if (unit == 0) {
            return IOERR_NOCMD;  // opened for library use, no unit to command
        }
        switch (cmd) {
        case CD_ASKKEYMAP:
            return ask_keymap(b, io_raw, unit + cu_KeyMapStruct);
        case CD_SETKEYMAP:
            if (b.r32(io_raw + io_Length) < KEYMAP_SIZE) {
                return IOERR_BADLENGTH;
            }
            copy_keymap(b, unit + cu_KeyMapStruct, b.r32(io_raw + io_Data));
            return 0;
        case CMD_WRITE:
            return write(c, b, io_raw, unit);
        case CMD_CLEAR:
            if (ConsoleDevice::Unit* u = c.find(unit); u != nullptr) {
                u->terminal.clear_replies();
            }
            return 0;
        default:
            return IOERR_NOCMD;
        }
    }

    static void begin_io(void* ctx, Machine& m) {
        ConsoleDevice& c = of(ctx);
        Bus b(m);
        const u32 io_raw = m.cpu.a[1];
        if (native::guest_address(m, io_raw) == 0) {
            fault_null(b);
            return;
        }
        const u8 flags = static_cast<u8>(b.r8(io_raw + io_Flags));
        const u16 cmd = static_cast<u16>(b.r16(io_raw + io_Command));
        if (b.ok() && cmd == CMD_READ) {
            c.start_read(b, native::guest_address(m, io_raw), flags);
            return;
        }
        const i8 err = run_command(c, b, io_raw, cmd);
        complete_now(*c.exec_, b, io_raw, flags, err);
    }

    // Only a read that waits for input is still there to abort.
    static void abort_io(void* ctx, Machine& m) {
        const u32 request = native::guest_address(m, m.cpu.a[1]);
        if (request == 0) {
            Bus b(m);
            fault_null(b);
            return;
        }
        const bool aborted = of(ctx).abort_read(request);
        native::set_result(m, aborted ? 0 : static_cast<u32>(-1));
    }

    static void drop_hook(void* ctx, u32 task) { of(ctx).drop_requests_of(task); }

    static void program_end_hook(void* ctx, u32 program) { of(ctx).program_ended(program); }

    static void input_handler(void*, Machine& m) {
        native::set_result(m, m.cpu.a[0]);
    }

    // GetConSnip: a copy of the snip from AllocVec, which the caller frees
    // with FreeVec; 0 when there is no snip or no memory.
    static void get_con_snip(void* ctx, Machine& m) {
        ConsoleDevice& d = of(ctx);
        u32 length = 0;
        while (d.snip_[length] != '\0') {
            ++length;
        }
        if (length == 0) {
            native::set_result(m, 0);
            return;
        }
        // AllocVec's layout: the block's whole size in the longword below
        // the pointer handed out.
        const u32 total = length + 1 + 8;
        const u32 block = d.exec_->alloc_mem(total, ndk::MEMF_PUBLIC);
        if (block == 0) {
            native::set_result(m, 0);
            return;
        }
        Bus b(m);
        b.w32(block + 4, total);
        for (u32 i = 0; i <= length; ++i) {
            b.w8(block + 8 + i, static_cast<u8>(d.snip_[i]));
        }
        native::set_result(m, b.ok() ? block + 8 : 0);
    }

    // SetConSnip(snip A0): takes a copy of the string as the snip; FALSE
    // when it is too long to keep.
    static void set_con_snip(void* ctx, Machine& m) {
        ConsoleDevice& d = of(ctx);
        Bus b(m);
        const u32 at = m.cpu.a[0];
        if (at == 0) {
            d.snip_[0] = '\0';
            native::set_result(m, 1);
            return;
        }
        if (!b.string(at, d.snip_, sizeof d.snip_)) {
            d.snip_[0] = '\0';
            if (b.ok()) {
                native::set_result(m, 0);
            }
            return;
        }
        native::set_result(m, 1);
    }

    static void add_con_snip_hook(void* ctx, Machine& m) {
        ConsoleDevice& d = of(ctx);
        const u32 hook = m.cpu.a[0];
        if (hook == 0) {
            return;
        }
        for (const u32 slot : d.snip_hooks_) {
            if (slot == hook) {
                return;
            }
        }
        if (d.snip_hooks_.size() < ConsoleDevice::kMaxSnipHooks) {
            d.snip_hooks_.push_back(hook);
        }
    }

    static void rem_con_snip_hook(void* ctx, Machine& m) {
        std::erase(of(ctx).snip_hooks_, m.cpu.a[0]);
    }

    static void raw_key_convert(void* ctx, Machine& m) {
        Bus b(m);
        native::set_result(m, of(ctx).keymaps_->map_raw(b, m.cpu.a[0], m.cpu.a[1], m.cpu.d[1],
                                                         m.cpu.a[2]));
    }
};

namespace {

constexpr NativeVector kConsoleVectors[] = {
    {ConsoleOps::open, "Open"},
    {ConsoleOps::close, "Close"},
    {nullptr, "Expunge"},
    {nullptr, "Reserved"},
    {ConsoleOps::begin_io, "BeginIO"},
    {ConsoleOps::abort_io, "AbortIO"},
    {ConsoleOps::input_handler, "CDInputHandler"},
    {ConsoleOps::raw_key_convert, "RawKeyConvert"},
    {ConsoleOps::get_con_snip, "GetConSnip"},
    {ConsoleOps::set_con_snip, "SetConSnip"},
    {ConsoleOps::add_con_snip_hook, "AddConSnipHook"},
    {ConsoleOps::rem_con_snip_hook, "RemConSnipHook"},
};

}

bool ConsoleDevice::init(Machine& m, Exec& exec, KeymapLibrary& keymaps) {
    machine_ = &m;
    exec_ = &exec;
    keymaps_ = &keymaps;
    units_.clear();
    base_ = exec.make_native_device("console.device", kVersion, kConsoleVectors,
                                    sizeof kConsoleVectors / sizeof kConsoleVectors[0], this);
    return base_ != 0 && exec.add_timer_drop_hook(ConsoleOps::drop_hook, this) &&
           exec.add_program_end_hook(ConsoleOps::program_end_hook, this);
}

void ConsoleDevice::set_display(Graphics& graphics, Intuition& intuition) {
    graphics_ = &graphics;
    intuition_ = &intuition;
}

}
