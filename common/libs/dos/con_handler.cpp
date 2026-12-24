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

#include "con_handler.hpp"

#include "../console_device/console_device.hpp"
#include "../exec/exec.hpp"
#include "../gfx.hpp"
#include "../intuition/intuition.hpp"
#include "../keymap_library/keymap_library.hpp"
#include "dos.hpp"

#include <algorithm>
#include <cstring>

namespace hombre {

using m68k::Machine;
using native::Bus;
using namespace con_handler_ndk;
using namespace keymap_ndk;
using namespace ndk;

namespace {

constexpr u8 kCsi = 0x9B;
constexpr u8 kCtrlC = 0x03;
constexpr u8 kCtrlF = 0x06;
constexpr u8 kCtrlX = 0x18;
constexpr u8 kCtrlBackslash = 0x1C;
constexpr u32 kEventRawKey = 1;
constexpr u32 kEventCloseWindow = 11;
constexpr u32 kEventSizeWindow = 12;
constexpr i32 kMinWidth = 80;
constexpr i32 kMinHeight = 40;
// How long one wait for the window lasts, so that a waiter another task
// took the port's signal from still looks again.
constexpr u64 kWaitSlice = 200000;
constexpr u8 kSingleBit = 4;  // SIGF_SINGLE
constexpr u32 kIdcmp = IDCMP_RAWKEY | IDCMP_CLOSEWINDOW | IDCMP_NEWSIZE;

bool prints(u8 c) { return (c >= 0x20 && c < 0x7F) || c >= 0xA0; }

u32 length_of(const char* text) {
    u32 n = 0;
    while (text[n] != '\0') {
        ++n;
    }
    return n;
}

}

class ConHandler::Use {
public:
    Use(ConHandler& h, u32 port) : h_(h), s_(h.find(port)) {
        if (s_ != nullptr) {
            ++s_->users;
        }
    }
    ~Use() {
        if (s_ != nullptr && --s_->users == 0 && s_->dying) {
            h_.destroy(*s_);
        }
    }
    Use(const Use&) = delete;
    Use& operator=(const Use&) = delete;

    Stream* get() const { return s_ != nullptr && !s_->dying ? s_ : nullptr; }

private:
    ConHandler& h_;
    Stream* s_;
};

void ConHandler::init(Machine& m, Exec& exec, Intuition& intuition, ConsoleDevice& console,
                      KeymapLibrary& keymaps) {
    machine_ = &m;
    exec_ = &exec;
    intuition_ = &intuition;
    console_ = &console;
    keymaps_ = &keymaps;
}

ConHandler::Stream* ConHandler::find(u32 port) {
    return port == 0 ? nullptr : streams_.find_if([port](const Stream& s) {
        return s.port == port && !s.dying;
    });
}

const ConHandler::Stream* ConHandler::find(u32 port) const {
    return port == 0 ? nullptr : streams_.find_if([port](const Stream& s) {
        return s.port == port && !s.dying;
    });
}

bool ConHandler::owns(u32 port) const { return find(port) != nullptr; }

u32 ConHandler::window_of(u32 port) const {
    const Stream* s = find(port);
    return s != nullptr ? s->window : 0;
}

u32 ConHandler::unit_of(u32 port) const {
    const Stream* s = find(port);
    return s != nullptr ? s->unit : 0;
}

void ConHandler::redraw_windows(u32 screen) {
    if (console_ == nullptr || intuition_ == nullptr) {
        return;
    }
    for (const Stream& s : streams_) {
        if (s.window != 0 && s.unit != 0 &&
            intuition_->window_screen(s.window) == screen) {
            console_->redraw(s.unit);
        }
    }
}

// A MsgPort nobody is signalled for: messages to it wait to be taken.
u32 ConHandler::new_port() {
    const u32 port = exec_->alloc_mem(MP_SIZE, MEMF_PUBLIC | MEMF_CLEAR);
    if (port == 0) {
        return 0;
    }
    Bus b(*machine_);
    const u32 list = port + mp_MsgList;
    b.w8(port + LN_TYPE, NT_MSGPORT);
    b.w8(port + mp_Flags, PA_IGNORE);
    b.w32(list + LH_HEAD, list + LH_TAIL);
    b.w32(list + LH_TAILPRED, list + LH_HEAD);
    return port;
}

void ConHandler::free_port(u32 port) {
    if (port != 0) {
        exec_->free_mem(port, MP_SIZE);
    }
}

u32 ConHandler::open(const char* name, u32& error) {
    error = 0;
    ConSpec spec{};
    if (machine_ == nullptr || !parse_con_spec(name, spec, error)) {
        error = error != 0 ? error : ERROR_OBJECT_NOT_FOUND;
        return 0;
    }
    Stream* s = streams_.add();
    if (s == nullptr) {
        error = ERROR_NO_FREE_STORE;
        return 0;
    }
    s->spec = spec;
    s->raw = spec.raw;
    s->handles = 1;
    s->break_task = exec_->this_task();
    s->port = new_port();
    s->idcmp = new_port();
    s->io = exec_->alloc_mem(IOSTD_SIZE, MEMF_PUBLIC | MEMF_CLEAR);
    const bool made = s->port != 0 && s->idcmp != 0 && s->io != 0;
    if (!made || (!spec.has(con_option::Auto) && !open_window(*s))) {
        destroy(*s);
        error = ERROR_NO_FREE_STORE;
        return 0;
    }
    return s->port;
}

bool ConHandler::attach(u32 port) {
    Stream* s = find(port);
    if (s == nullptr) {
        return false;
    }
    ++s->handles;
    return true;
}

// The window on the default screen, placed and sized as the name asks and
// kept on the screen; what the name leaves out reaches the screen's edge.
bool ConHandler::open_window(Stream& s) {
    const u32 screen = intuition_->default_screen();
    if (screen == 0) {
        return false;
    }
    Bus b(*machine_);
    const ConSpec& spec = s.spec;
    const i32 screen_w = static_cast<i32>(b.r16(screen + sc_Width));
    const i32 screen_h = static_cast<i32>(b.r16(screen + sc_Height));
    const i32 left = std::clamp(spec.left, 0, std::max(0, screen_w - kMinWidth));
    const i32 top = std::clamp(spec.top, 0, std::max(0, screen_h - kMinHeight));
    i32 width = spec.width == ConSpec::kDefault ? screen_w - left : spec.width;
    i32 height = spec.height == ConSpec::kDefault ? screen_h - top : spec.height;
    width = std::clamp(width, std::min(kMinWidth, screen_w - left), screen_w - left);
    height = std::clamp(height, std::min(kMinHeight, screen_h - top), screen_h - top);
    u32 flags = 0;
    if (spec.has(con_option::Backdrop)) {
        flags |= WFLG_BACKDROP;
    } else {
        flags |= spec.has(con_option::NoDrag) ? 0 : WFLG_DRAGBAR;
        flags |= spec.has(con_option::NoDepth) ? 0 : WFLG_DEPTHGADGET;
        flags |= spec.has(con_option::NoSize) ? 0 : WFLG_SIZEGADGET;
    }
    // WAIT waits for the close gadget, so it has one.
    if ((spec.has(con_option::Close) || spec.has(con_option::Wait)) &&
        !spec.has(con_option::NoClose)) {
        flags |= WFLG_CLOSEGADGET;
    }
    flags |= spec.has(con_option::NoBorder) ? WFLG_BORDERLESS : 0;
    flags |= spec.has(con_option::Inactive) ? 0 : WFLG_ACTIVATE;
    const u32 title_bytes = length_of(spec.title) + 1;
    const u32 bytes = NewWindow_SIZEOF + title_bytes;
    const u32 nw = exec_->alloc_mem(bytes, MEMF_PUBLIC | MEMF_CLEAR);
    if (nw == 0) {
        return false;
    }
    const u32 title = nw + NewWindow_SIZEOF;
    for (u32 i = 0; i < title_bytes; ++i) {
        b.w8(title + i, static_cast<u8>(spec.title[i]));
    }
    b.w16(nw + nw_LeftEdge, static_cast<u32>(left));
    b.w16(nw + nw_TopEdge, static_cast<u32>(top));
    b.w16(nw + nw_Width, static_cast<u32>(width));
    b.w16(nw + nw_Height, static_cast<u32>(height));
    b.w8(nw + nw_DetailPen, 0);
    b.w8(nw + nw_BlockPen, 1);
    b.w32(nw + nw_Flags, flags);
    b.w32(nw + nw_Title, title_bytes > 1 ? title : 0);
    b.w32(nw + nw_Screen, screen);
    b.w16(nw + nw_MinWidth, static_cast<u32>(std::min(kMinWidth, width)));
    b.w16(nw + nw_MinHeight, static_cast<u32>(std::min(kMinHeight, height)));
    b.w16(nw + nw_MaxWidth, 0xFFFF);
    b.w16(nw + nw_MaxHeight, 0xFFFF);
    b.w16(nw + nw_Type, CUSTOMSCREEN);
    const u32 window = b.ok() ? intuition_->open_window(nw, 0, true) : 0;
    exec_->free_mem(nw, bytes);
    if (window == 0) {
        return false;
    }
    b.w32(window + wd_UserPort, s.idcmp);
    intuition_->modify_idcmp(window, kIdcmp);
    if (!console_->open_unit(s.io, window)) {
        intuition_->close_window(window);
        return false;
    }
    s.window = window;
    s.unit = b.r32(s.io + io_Unit);
    s.closed_gadget = false;
    static const u8 linefeed_newline[] = {kCsi, '2', '0', 'h'};
    console_->write(s.unit, linefeed_newline, sizeof linefeed_newline);
    return true;
}

void ConHandler::close_window(Stream& s) {
    if (s.window == 0) {
        return;
    }
    console_->close_unit(s.io);
    if (intuition_->window_open(s.window)) {
        intuition_->close_window(s.window);
    }
    s.window = 0;
    s.unit = 0;
    while (const u32 message = exec_->get_message(s.idcmp)) {
        exec_->reply_message(message);
    }
}

// Whether the stream has its window for the next I/O: AUTO opens it then.
// A window closed under the stream, as when its task ended, is an end of
// file.
bool ConHandler::ready_window(Stream& s) {
    if (s.window != 0 && !intuition_->window_open(s.window)) {
        console_->close_unit(s.io);
        s.window = 0;
        s.unit = 0;
        s.eof = !s.spec.has(con_option::Auto);
    }
    if (s.window == 0 && s.spec.has(con_option::Auto)) {
        open_window(s);
    }
    return s.window != 0;
}

void ConHandler::destroy(Stream& s) {
    if (s.users != 0) {
        s.dying = true;
        return;
    }
    close_window(s);
    free_port(s.port);
    free_port(s.idcmp);
    if (s.io != 0) {
        exec_->free_mem(s.io, IOSTD_SIZE);
    }
    streams_.remove(&s);
}

void ConHandler::close(u32 port) {
    Use use(*this, port);
    Stream* s = use.get();
    if (s == nullptr || --s->handles != 0) {
        return;
    }
    if (s->spec.has(con_option::Wait)) {
        s->eof = false;
        while (s->window != 0 && !s->closed_gadget && !s->eof) {
            drain(*s);
            if (s->closed_gadget || s->eof || !wait(*s, kWaitSlice)) {
                break;
            }
            ready_window(*s);
        }
    }
    destroy(*s);
}

void ConHandler::queue(Stream& s, const u8* data, u32 count) {
    for (u32 i = 0; i < count && s.input_count < kInputBytes; ++i) {
        s.input[(s.input_head + s.input_count) % kInputBytes] = data[i];
        ++s.input_count;
    }
}

u32 ConHandler::take_input(Stream& s, u8* to, u32 length) {
    const u32 n = std::min(length, s.input_count);
    for (u32 i = 0; i < n; ++i) {
        to[i] = s.input[s.input_head];
        s.input_head = (s.input_head + 1) % kInputBytes;
    }
    s.input_count -= n;
    return n;
}

// What the console answers, a cursor position or an event report, is read
// as typed.
void ConHandler::take_replies(Stream& s) {
    if (s.unit == 0) {
        return;
    }
    u8 replies[128];
    while (const u32 n = console_->take_replies(s.unit, replies, sizeof replies)) {
        queue(s, replies, n);
    }
}

void ConHandler::echo(Stream& s, const char* text, u32 count) {
    if (s.unit != 0 && count != 0) {
        console_->write(s.unit, reinterpret_cast<const u8*>(text), count);
    }
}

void ConHandler::echo(Stream& s, const char* text) {
    echo(s, text, length_of(text));
}

// Takes the window's messages: keys, the close gadget and new sizes.
void ConHandler::drain(Stream& s) {
    if (!ready_window(s)) {
        return;
    }
    Bus b(*machine_);
    bool resized = false;
    bool closing = false;
    while (const u32 message = exec_->get_message(s.idcmp)) {
        const u32 idcmp_class = b.r32(message + im_Class);
        const u16 code = static_cast<u16>(b.r16(message + im_Code));
        const u16 qualifier = static_cast<u16>(b.r16(message + im_Qualifier));
        exec_->reply_message(message);
        if (!b.ok()) {
            break;
        }
        if (idcmp_class == IDCMP_RAWKEY) {
            key(s, code, qualifier);
        } else if (idcmp_class == IDCMP_CLOSEWINDOW) {
            if (console_->reports(s.unit, kEventCloseWindow)) {
                console_->report_event(s.unit, kEventCloseWindow, 0, 0);
            } else {
                closing = true;
            }
        } else if (idcmp_class == IDCMP_NEWSIZE) {
            resized = true;
        }
    }
    if (resized) {
        console_->fit_window(s.unit);
        if (console_->reports(s.unit, kEventSizeWindow)) {
            console_->report_event(s.unit, kEventSizeWindow, 0, 0);
        }
    }
    take_replies(s);
    if (closing) {
        s.closed_gadget = true;
        s.eof = true;
        if (s.spec.has(con_option::Auto) && !s.spec.has(con_option::Wait)) {
            close_window(s);
        }
    }
}

void ConHandler::key(Stream& s, u16 code, u16 qualifier) {
    if (console_->reports(s.unit, kEventRawKey)) {
        console_->report_event(s.unit, kEventRawKey, code, qualifier);
        return;
    }
    u8 out[8];
    const u32 n = keymaps_->map_vanilla(code, qualifier, out, sizeof out);
    if (n == 0) {
        return;
    }
    if (n == 1 && (qualifier & IEQUALIFIER_CONTROL) != 0 && out[0] >= kCtrlC && out[0] <= kCtrlF) {
        if (s.break_task != 0) {
            exec_->signal_task(s.break_task, SIGBREAKF_CTRL_C << (out[0] - kCtrlC));
        }
        return;
    }
    if (s.raw) {
        queue(s, out, n);
    } else if (out[0] == kCsi) {
        edit_csi(s, out[n - 1]);
    } else {
        for (u32 i = 0; i < n; ++i) {
            edit(s, out[i]);
        }
    }
}

// CON:'s line editing: the line goes to the reader with Return, Ctrl+
// backslash ends the input, Backspace and Del take a character out, Ctrl+X
// the line.
void ConHandler::edit(Stream& s, u8 c) {
    if (c == '\r' || c == '\n') {
        s.line[s.line_length] = '\0';
        if (s.line_length != 0) {
            if (s.history_count == kHistory) {
                for (u32 i = 1; i < kHistory; ++i) {
                    std::memcpy(s.history[i - 1], s.history[i], kMaxLine + 1);
                }
                --s.history_count;
            }
            std::memcpy(s.history[s.history_count++], s.line, kMaxLine + 1);
        }
        s.history_at = s.history_count;
        queue(s, reinterpret_cast<const u8*>(s.line), s.line_length);
        static const u8 newline = '\n';
        queue(s, &newline, 1);
        echo(s, "\n");
        s.line_length = 0;
        s.cursor = 0;
    } else if (c == 0x08) {
        if (s.cursor != 0) {
            std::memmove(s.line + s.cursor - 1, s.line + s.cursor, s.line_length - s.cursor);
            --s.cursor;
            --s.line_length;
            echo(s, "\x08\x9bP");
        }
    } else if (c == 0x7F) {
        if (s.cursor < s.line_length) {
            std::memmove(s.line + s.cursor, s.line + s.cursor + 1, s.line_length - s.cursor - 1);
            --s.line_length;
            echo(s, "\x9bP");
        }
    } else if (c == kCtrlX) {
        replace_line(s, "");
    } else if (c == kCtrlBackslash) {
        queue(s, reinterpret_cast<const u8*>(s.line), s.line_length);
        s.line_length = 0;
        s.cursor = 0;
        s.eof = true;
    } else if (prints(c) && s.line_length < kMaxLine) {
        std::memmove(s.line + s.cursor + 1, s.line + s.cursor, s.line_length - s.cursor);
        s.line[s.cursor] = static_cast<char>(c);
        const bool at_end = s.cursor == s.line_length;
        ++s.cursor;
        ++s.line_length;
        const char typed[3] = {static_cast<char>(kCsi), '@', static_cast<char>(c)};
        echo(s, at_end ? typed + 2 : typed, at_end ? 1 : 3);
    }
}

// The cursor keys: left and right in the line, up and down through the
// lines typed before.
void ConHandler::edit_csi(Stream& s, u8 final) {
    if (final == 'A' && s.history_at > 0) {
        --s.history_at;
        replace_line(s, s.history[s.history_at]);
    } else if (final == 'B' && s.history_at < s.history_count) {
        ++s.history_at;
        replace_line(s, s.history_at < s.history_count ? s.history[s.history_at] : "");
    } else if (final == 'C' && s.cursor < s.line_length) {
        ++s.cursor;
        echo(s, "\x9b" "C");
    } else if (final == 'D' && s.cursor > 0) {
        --s.cursor;
        echo(s, "\x9b" "D");
    }
}

void ConHandler::replace_line(Stream& s, const char* text) {
    char back[16];
    u32 n = 0;
    if (s.cursor != 0) {
        back[n++] = static_cast<char>(kCsi);
        char digits[10];
        u32 d = 0;
        for (u32 v = s.cursor; v != 0; v /= 10) {
            digits[d++] = static_cast<char>('0' + v % 10);
        }
        while (d != 0) {
            back[n++] = digits[--d];
        }
        back[n++] = 'D';
    }
    back[n++] = static_cast<char>(kCsi);
    back[n++] = 'K';
    echo(s, back, n);
    const u32 length = std::min<u32>(length_of(text), kMaxLine);
    std::memmove(s.line, text, length);
    s.line_length = length;
    s.cursor = length;
    echo(s, s.line, length);
}

// Waits up to us for the window's next message, the IDCMP port signalling
// the task while it does: false when the task cannot wait.
bool ConHandler::wait(Stream& s, u64 us) {
    Bus b(*machine_);
    const u32 port = s.idcmp;
    b.w8(port + mp_SigBit, kSingleBit);
    b.w32(port + mp_SigTask, exec_->this_task());
    b.w8(port + mp_Flags, PA_SIGNAL);
    const u32 head = b.r32(port + mp_MsgList + LH_HEAD);
    const bool waiting_message = b.r32(head) != 0;
    const bool waited = waiting_message || exec_->await_signals(SIGF_SINGLE, us);
    b.w8(port + mp_Flags, PA_IGNORE);
    exec_->wait_for(SIGF_SINGLE, 0);
    return waited && b.ok();
}

i32 ConHandler::read(u32 port, u8* to, u32 length, u32& error) {
    error = 0;
    Use use(*this, port);
    Stream* s = use.get();
    if (s == nullptr) {
        error = ERROR_OBJECT_NOT_FOUND;
        return -1;
    }
    if (length == 0) {
        return 0;
    }
    s->break_task = exec_->this_task();
    for (;;) {
        drain(*s);
        if (s->input_count != 0) {
            return static_cast<i32>(take_input(*s, to, length));
        }
        if (s->eof || s->window == 0) {
            s->eof = false;
            return 0;
        }
        if (!wait(*s, kWaitSlice)) {
            error = ERROR_NOT_IMPLEMENTED;
            return -1;
        }
        if (use.get() == nullptr) {
            return 0;
        }
    }
}

i32 ConHandler::write(u32 port, const u8* data, u32 length, u32& error) {
    error = 0;
    Use use(*this, port);
    Stream* s = use.get();
    if (s == nullptr) {
        error = ERROR_OBJECT_NOT_FOUND;
        return -1;
    }
    drain(*s);
    if (s->unit != 0 && length != 0) {
        console_->write(s->unit, data, length);
        take_replies(*s);
    }
    return static_cast<i32>(length);
}

bool ConHandler::wait_char(u32 port, u32 us) {
    Use use(*this, port);
    Stream* s = use.get();
    if (s == nullptr) {
        return false;
    }
    const u64 start = exec_->now_us();
    for (;;) {
        drain(*s);
        if (s->input_count != 0 || s->eof) {
            return true;
        }
        const u64 now = exec_->now_us();
        const u64 spent = now - start;
        if (us == 0 || s->window == 0 || now == 0 || spent >= us) {
            return false;
        }
        if (!wait(*s, std::min<u64>(us - spent, kWaitSlice)) || use.get() == nullptr) {
            return false;
        }
    }
}

bool ConHandler::set_mode(u32 port, bool raw) {
    Stream* s = find(port);
    if (s == nullptr) {
        return false;
    }
    if (raw && !s->raw) {
        queue(*s, reinterpret_cast<const u8*>(s->line), s->line_length);
        s->line_length = 0;
        s->cursor = 0;
    }
    s->raw = raw;
    return true;
}

// The InfoData of ACTION_DISK_INFO: the window in id_VolumeNode and the
// console unit's IOStdReq in id_InUse, its ConUnit brought up to date.
void ConHandler::info(Stream& s, u32 at) {
    drain(s);
    if (s.unit != 0) {
        console_->fit_window(s.unit);
    }
    Bus b(*machine_);
    for (u32 i = 0; i < id_SIZEOF; i += 4) {
        b.w32(at + i, 0);
    }
    b.w32(at + id_DiskState, ID_VALIDATED);
    b.w32(at + id_BytesPerBlock, 1);
    b.w32(at + id_DiskType, s.raw ? ID_RAWCON : ID_CON);
    b.w32(at + id_VolumeNode, s.window);
    b.w32(at + id_InUse, s.window != 0 ? s.io : 0);
}

u32 ConHandler::packet(u32 port, u32 action, u32 arg1, u32 arg2, u32 arg3, u32& res2) {
    res2 = 0;
    Use use(*this, port);
    Stream* s = use.get();
    if (s == nullptr) {
        res2 = ERROR_OBJECT_NOT_FOUND;
        return DOSFALSE;
    }
    Bus b(*machine_);
    switch (action) {
    case ACTION_SCREEN_MODE:
        set_mode(port, arg1 != 0);
        return DOSTRUE;
    case ACTION_DISK_INFO:
        info(*s, arg1 << 2);
        return b.ok() ? DOSTRUE : DOSFALSE;
    case ACTION_INFO:
        info(*s, arg2 << 2);
        return b.ok() ? DOSTRUE : DOSFALSE;
    case ACTION_READ:
    case ACTION_WRITE: {
        u8* bytes = arg3 != 0 ? b.bytes_at(arg2, arg3) : nullptr;
        if (arg3 != 0 && bytes == nullptr) {
            res2 = ERROR_OBJECT_NOT_FOUND;
            return 0xFFFFFFFF;
        }
        const i32 n = action == ACTION_READ ? read(port, bytes, arg3, res2)
                                            : write(port, bytes, arg3, res2);
        return static_cast<u32>(n);
    }
    case ACTION_WAIT_CHAR:
        return wait_char(port, arg1) ? DOSTRUE : DOSFALSE;
    case ACTION_CHANGE_SIGNAL: {
        const u32 task = arg2 != 0 ? b.r32(arg2 + mp_SigTask) : 0;
        if (task != 0 && b.ok()) {
            s->break_task = task;
        }
        return DOSTRUE;
    }
    case ACTION_IS_FILESYSTEM:
        return DOSFALSE;
    default:
        res2 = ERROR_ACTION_NOT_KNOWN;
        return DOSFALSE;
    }
}

}
