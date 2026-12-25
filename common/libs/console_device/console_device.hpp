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

#include "../../console_terminal.hpp"
#include "../../slot_list.hpp"
#include "../../types.hpp"
#include "../exec/exec.hpp"
#include "../keymap_library/keymap_library.hpp"
#include "../version.hpp"
#include "console_device_lvo.hpp"

#include <vector>

// console.device implemented as a native Exec device. Requests other than
// CMD_READ complete inside BeginIO. Opening unit CONU_LIBRARY gives the
// library vectors alone; the other units need a Window in io_Data, as
// CONU_STANDARD documents, and get a ConUnit, which io_Unit points at, with
// its own copy of keymap.library's default KeyMap in cu_KeyMapStruct.
//
// CMD_WRITE interprets the text as a ConsoleTerminal and draws it into the
// window's RastPort in the window's font, cell by cell inside the borders.
// The ConUnit follows: the cursor position, cu_XMax and cu_YMax (the
// highest column and row), the cell size, origin and extent, the pens,
// styles and modes. When the window is resized the unit is laid out again
// at its next write, or when the console handlers ask; until graphics and
// Intuition are attached the units only take what is written.
//
// A unit a program opened gets the events its window's IDCMP flags leave to
// it from Intuition, in Intuition's input task: the keys, as characters by
// the unit's KeyMap, or as reports of the input events the program asked
// for with CSI {. They queue behind the reports CMD_WRITE asked for, and
// CMD_READ takes them in order: one that finds nothing waits, until there
// is input, AbortIO or the unit's close. The CON: and RAW: handlers read
// their windows' keys themselves.

namespace hombre {

class Graphics;
class Intuition;
struct ConsoleInput;

namespace console_ndk {

constexpr u16 CD_ASKKEYMAP = 9;
constexpr u16 CD_SETKEYMAP = 10;
constexpr u16 CD_ASKDEFAULTKEYMAP = 11;
constexpr u16 CD_SETDEFAULTKEYMAP = 12;

constexpr u32 CONU_LIBRARY = 0xFFFFFFFF;
constexpr u32 CONU_STANDARD = 0;
constexpr u32 CONU_CHARMAP = 1;
constexpr u32 CONU_SNIPMAP = 3;

// struct ConUnit (devices/conunit.h)
constexpr u32 cu_MP = 0;
constexpr u32 cu_Window = 34;
constexpr u32 cu_XCP = 38;
constexpr u32 cu_YCP = 40;
constexpr u32 cu_XMax = 42;
constexpr u32 cu_YMax = 44;
constexpr u32 cu_XRSize = 46;
constexpr u32 cu_YRSize = 48;
constexpr u32 cu_XROrigin = 50;
constexpr u32 cu_YROrigin = 52;
constexpr u32 cu_XRExtant = 54;
constexpr u32 cu_YRExtant = 56;
constexpr u32 cu_XMinShrink = 58;
constexpr u32 cu_YMinShrink = 60;
constexpr u32 cu_XCCP = 62;
constexpr u32 cu_YCCP = 64;
constexpr u32 cu_KeyMapStruct = 66;
constexpr u32 cu_TabStops = 98;
constexpr u32 cu_Mask = 258;
constexpr u32 cu_FgPen = 259;
constexpr u32 cu_BgPen = 260;
constexpr u32 cu_AOLPen = 261;
constexpr u32 cu_DrawMode = 262;
constexpr u32 cu_Font = 276;
constexpr u32 cu_AlgoStyle = 280;
constexpr u32 cu_TxFlags = 281;
constexpr u32 cu_TxHeight = 282;
constexpr u32 cu_TxWidth = 284;
constexpr u32 cu_TxBaseline = 286;
constexpr u32 cu_TxSpacing = 288;
constexpr u32 cu_Modes = 290;
constexpr u32 cu_RawEvents = 293;
constexpr u32 ConUnit_SIZEOF = 296;
constexpr u32 MAXTABS = 80;

// The mode bits of cu_Modes, as the modes are numbered.
constexpr u32 M_LNM = 20;
constexpr u32 PMB_ASM = 21;
constexpr u32 PMB_AWM = 22;

}

class ConsoleDevice {
public:
    static constexpr u16 kVersion = kHombreLibVersion;
    static constexpr u32 kMaxUnits = 256;
    static constexpr usize kMaxNested = 64 * 1024;

    // Creates "console.device" version 40 on ExecBase->DeviceList. exec and
    // keymaps must be initialised, and outlive the device.
    bool init(m68k::Machine& m, Exec& exec, KeymapLibrary& keymaps);  // helper: sets Hombre up

    // The graphics and Intuition window units draw through, once they are
    // there.
    void set_display(Graphics& graphics, Intuition& intuition);  // helper: sets Hombre up

    u32 device_base() const { return base_; }  // helper: reads the device's state

    // The current snip, "" when there is none.
    const char* snip() const { return snip_; }  // helper: reads the device's state
    // The hooks AddConSnipHook registered.
    static constexpr u32 kMaxSnipHooks = 64;
    u32 snip_hook(u32 index) const {  // helper: reads the device's state
        return index < snip_hooks_.size() ? snip_hooks_[index] : 0;
    }

    // What the console handlers do with the unit of their window, as
    // OpenDevice, CloseDevice and CMD_WRITE do it for a request. open_unit
    // fills the IOStdReq at io; false when there is no memory.
    // helper: the console handlers' own unit
    bool open_unit(u32 io, u32 window);
    // helper: the console handlers' own unit
    void close_unit(u32 io);
    // helper: the console handlers' own unit
    void write(u32 unit, const u8* data, u32 count);

    // The unit's bytes for its reader, the reports it queued, up to max of
    // them into out; how many.
    u32 take_replies(u32 unit, u8* out, u32 max);  // helper: the console handlers' own unit
    // Queues the input event report of an event the unit's program asked
    // for with CSI class {.
    // helper: the console handlers' own unit
    void report_event(u32 unit, u32 event_class, u32 code, u32 qualifier);
    bool reports(u32 unit, u32 event_class) const;  // helper: the console handlers' own unit
    // Lays the unit out for its window's size now if it changed, and draws
    // it; true when it changed.
    bool fit_window(u32 unit);  // helper: the console handlers' own unit
    void redraw(u32 unit);      // helper: the console handlers' own unit
    // The terminal of a unit, null for none.
    const ConsoleTerminal* terminal(u32 unit) const;  // helper: reads the device's state

    // Forgets the reads the task left waiting, without replying.
    void drop_requests_of(u32 task);  // helper: cleans up after a task or program
    // Forgets the reads and the units of a program the system monitor ends.
    void program_ended(u32 program);  // helper: cleans up after a task or program

private:
    friend struct ConsoleOps;

    static constexpr u32 kMaxSnip = 4096;

    // How the cells lie in a window: inside its borders, in its font.
    struct Geometry {
        u32 rp = 0;
        u32 font = 0;
        i32 origin_x = 0;
        i32 origin_y = 0;
        i32 inner_w = 0;
        i32 inner_h = 0;
        u32 cell_w = 8;
        u32 cell_h = 8;
        u32 baseline = 6;

        bool operator==(const Geometry&) const = default;
    };

    struct PendingRead {
        u32 request = 0;
        u32 task = 0;
    };

    // A window unit: its ConUnit in guest memory, its window and how its
    // cells lie there, and the screen it shows.
    struct Unit {
        u32 conunit = 0;
        u32 window = 0;
        Geometry g{};
        // Writes under way, which a close or a new layout waits for.
        u32 busy = 0;
        bool resized = false;
        bool closed = false;
        // The unit gets its window's input from Intuition, as those of the
        // console handlers do not.
        bool hears_input = false;
        // The program that opened the unit, 0 for the console handlers.
        u32 program = 0;
        // The keys that went down last, newest first, for the dead keys and
        // the key reports.
        KeymapLibrary::KeyDown last_keys[2]{};
        // The CMD_READs that wait for input, oldest first. None wait while
        // the terminal has input queued.
        std::vector<PendingRead> reads;
        // Text written to the unit from within one of its own writes, as a
        // patched drawing function may do: the outer write runs it after
        // its own, so the grid never changes under a write.
        std::vector<u8> nested;
        ConsoleTerminal terminal;
    };
    class Canvas;

    Unit* find(u32 conunit);
    const Unit* find(u32 conunit) const;
    bool make_unit(native::Bus& b, u32 window, bool hears_input, u32& conunit);
    void free_unit(u32 conunit);
    bool measure(native::Bus& b, u32 window, Geometry& g);
    bool drawable(const Unit& u) const;
    void lay_out(Unit& u);
    void sync(native::Bus& b, const Unit& u);
    static void on_size(void* ctx, u32 window);

    // CMD_READ and the input it takes (console_input.cpp).
    static void on_input(void* ctx, u32 window, const ConsoleInput& input);
    void take_input(Unit& u, const ConsoleInput& input);
    void take_key(Unit& u, const ConsoleInput& input);
    void start_read(native::Bus& b, u32 request, u8 flags);
    void serve_reads(u32 conunit);
    void abort_reads(u32 conunit);
    bool abort_read(u32 request);
    i8 fill_read(Unit& u, u32 request);
    void end_read(u32 request, i8 error);

    m68k::Machine* machine_ = nullptr;
    Exec* exec_ = nullptr;
    KeymapLibrary* keymaps_ = nullptr;
    Graphics* graphics_ = nullptr;
    Intuition* intuition_ = nullptr;
    u32 base_ = 0;
    SlotList<Unit> units_{kMaxUnits};
    char snip_[kMaxSnip + 1]{};
    std::vector<u32> snip_hooks_;
};

}
