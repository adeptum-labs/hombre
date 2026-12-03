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

#pragma once

#include "../con_spec.hpp"
#include "../slot_list.hpp"
#include "../types.hpp"

// The CON: and RAW: handlers. Each Open of such a name gets a window of its
// own on the default screen, with a console.device unit in it, and a
// handler MsgPort that dos puts in the handle's fh_Type. Dos hands the
// handle's Read, Write, WaitForChar and SetMode here, and every packet sent
// to the port, by DoPkt, SendPkt or PutMsg: they are done at once, in the
// task that asks. The window's IDCMP messages come to a port of the
// handler's own, which the asking task empties as it goes, and waits on
// while it reads. CON: edits a line before handing it over; RAW: hands
// over every key as it comes.

namespace hombre {

namespace m68k {
struct Machine;
}

class Exec;
class Intuition;
class ConsoleDevice;
class KeymapLibrary;

namespace con_handler_ndk {

constexpr u32 ACTION_READ = 82;
constexpr u32 ACTION_WRITE = 87;
constexpr u32 ACTION_WAIT_CHAR = 20;
constexpr u32 ACTION_SCREEN_MODE = 994;
constexpr u32 ACTION_CHANGE_SIGNAL = 995;
constexpr u32 ID_CON = 0x434F4E00;     // 'CON\0'
constexpr u32 ID_RAWCON = 0x52415700;  // 'RAW\0'

}

class ConHandler {
public:
    static constexpr u32 kMaxStreams = 64;
    static constexpr u32 kMaxLine = 255;
    static constexpr u32 kHistory = 16;
    static constexpr u32 kInputBytes = 2048;

    // helper: sets Hombre up
    void init(m68k::Machine& m, Exec& exec, Intuition& intuition, ConsoleDevice& console,
              KeymapLibrary& keymaps);

    // Opens a window for the CON: or RAW: name and returns its handler port,
    // or 0 with error set: ERROR_BAD_TEMPLATE for a name that does not
    // parse, ERROR_NO_FREE_STORE when the window cannot be had.
    u32 open(const char* name, u32& error);  // helper: dos's Open
    // Another handle on the port's window, as Open("*") makes one.
    bool attach(u32 port);  // helper: dos's Open
    // One handle less; the last closes the window, after the close gadget
    // or Ctrl+\ for a window opened with WAIT.
    void close(u32 port);  // helper: dos's Close
    bool owns(u32 port) const;  // helper: reads the handler's state

    // Up to length bytes for the reader: a whole line of CON:, the keys
    // there are of RAW:, waiting for the first. 0 at the end of the file
    // (Ctrl+\, or the close gadget), -1 with error set when the read cannot
    // be done.
    i32 read(u32 port, u8* to, u32 length, u32& error);  // helper: dos's Read
    i32 write(u32 port, const u8* data, u32 length, u32& error);  // helper: dos's Write
    // Whether a read would return at once, waiting up to us for it.
    bool wait_char(u32 port, u32 us);  // helper: dos's WaitForChar
    // Raw (true) or cooked (false) input.
    bool set_mode(u32 port, bool raw);  // helper: dos's SetMode
    // A packet sent to the port: dp_Res1 returned, dp_Res2 in res2.
    // helper: dos's packets
    u32 packet(u32 port, u32 action, u32 arg1, u32 arg2, u32 arg3, u32& res2);

    // The window and console unit of a port, 0 for none.
    u32 window_of(u32 port) const;  // helper: reads the handler's state
    u32 unit_of(u32 port) const;    // helper: reads the handler's state

    // Draws the windows the streams have on screen again from their
    // consoles' text.
    void redraw_windows(u32 screen);  // helper: runs the handler's own program

private:
    struct Stream {
        u32 port = 0;
        u32 idcmp = 0;  // the window's IDCMP port, shared and kept by the handler
        u32 window = 0;
        u32 io = 0;  // the IOStdReq of the console unit, id_InUse
        u32 unit = 0;
        ConSpec spec{};
        bool raw = false;
        u32 handles = 0;
        u32 users = 0;  // calls in progress, which a close waits for
        bool dying = false;
        u32 break_task = 0;
        bool eof = false;
        bool closed_gadget = false;
        // The bytes a read hands over, in a ring.
        u8 input[kInputBytes]{};
        u32 input_head = 0;
        u32 input_count = 0;
        // CON:'s line being edited, the cursor in it, and the lines before.
        char line[kMaxLine + 1]{};
        u32 line_length = 0;
        u32 cursor = 0;
        char history[kHistory][kMaxLine + 1]{};
        u32 history_count = 0;
        u32 history_at = 0;  // the line browsed, history_count for the new one
    };

    // Holds a stream across a call that may wait, so that a close in
    // between leaves it for the call to end.
    class Use;

    Stream* find(u32 port);
    const Stream* find(u32 port) const;
    u32 new_port();
    void free_port(u32 port);
    bool open_window(Stream& s);
    void close_window(Stream& s);
    bool ready_window(Stream& s);
    void destroy(Stream& s);
    void drain(Stream& s);
    void key(Stream& s, u16 code, u16 qualifier);
    void edit(Stream& s, u8 c);
    void edit_csi(Stream& s, u8 final);
    void replace_line(Stream& s, const char* text);
    void echo(Stream& s, const char* text, u32 count);
    void echo(Stream& s, const char* text);
    void queue(Stream& s, const u8* data, u32 count);
    void take_replies(Stream& s);
    u32 take_input(Stream& s, u8* to, u32 length);
    bool wait(Stream& s, u64 us);
    void info(Stream& s, u32 at);

    m68k::Machine* machine_ = nullptr;
    Exec* exec_ = nullptr;
    Intuition* intuition_ = nullptr;
    ConsoleDevice* console_ = nullptr;
    KeymapLibrary* keymaps_ = nullptr;
    SlotList<Stream> streams_{kMaxStreams};
};

}
