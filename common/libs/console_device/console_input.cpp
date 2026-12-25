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
#include "../intuition/intuition.hpp"

#include <algorithm>

namespace hombre {

using native::Bus;
using namespace keymap_ndk;
using namespace ndk;

namespace {

constexpr u32 kKeyUp = 0x80;
constexpr u32 kRepeat = 0x0200;  // IEQUALIFIER_REPEAT

// What works on a request of another task: a fault there is not the running
// task's, whose processor state stays as it was.
class OthersMemory {
public:
    explicit OthersMemory(m68k::Machine& m) : m_(m), saved_(m.cpu) {
        m.cpu.exit = m68k::ExitReason::None;
    }
    ~OthersMemory() { m_.cpu = saved_; }
    OthersMemory(const OthersMemory&) = delete;
    OthersMemory& operator=(const OthersMemory&) = delete;

private:
    m68k::Machine& m_;
    m68k::CpuState saved_;
};

// A key as a key report names one that went down before.
u32 packed(const KeymapLibrary::KeyDown& key) {
    return (key.code << 8) | (key.qualifier & 0xFF);
}

}

// Intuition has an event for the window's console. A reply may run a
// program's patch, which may open and close units, so the window's units
// are listed first.
void ConsoleDevice::on_input(void* ctx, u32 window, const ConsoleInput& input) {
    ConsoleDevice& d = *static_cast<ConsoleDevice*>(ctx);
    if (input.event_class == 0) {
        // A window made later may lie at the same address.
        for (Unit& u : d.units_) {
            u.window = u.window == window ? 0 : u.window;
        }
        return;
    }
    std::vector<u32> hearing;
    for (const Unit& u : d.units_) {
        if (u.window == window && u.hears_input && !u.closed) {
            hearing.push_back(u.conunit);
        }
    }
    for (const u32 conunit : hearing) {
        if (Unit* u = d.find(conunit); u != nullptr) {
            d.take_input(*u, input);
            d.serve_reads(conunit);
        }
    }
}

void ConsoleDevice::take_input(Unit& u, const ConsoleInput& input) {
    if (input.event_class == ConsoleTerminal::kEventRawKey) {
        take_key(u, input);
        return;
    }
    u.terminal.report_event({.event_class = input.event_class,
                             .code = input.code,
                             .qualifier = input.qualifier,
                             .x = input.address >> 16,
                             .y = input.address & 0xFFFF,
                             .seconds = input.seconds,
                             .micros = input.micros});
}

// A key types its characters, or is reported where the program asked for
// the raw keys. One the unit's KeyMap does not repeat types once.
void ConsoleDevice::take_key(Unit& u, const ConsoleInput& input) {
    const KeymapLibrary::KeyDown key{input.code, input.qualifier};
    const bool down = (key.code & kKeyUp) == 0;
    if (u.terminal.reports(ConsoleTerminal::kEventRawKey)) {
        u.terminal.report_event({.event_class = input.event_class,
                                 .code = key.code,
                                 .qualifier = key.qualifier,
                                 .x = packed(u.last_keys[0]),
                                 .y = packed(u.last_keys[1]),
                                 .seconds = input.seconds,
                                 .micros = input.micros});
    } else if (down) {
        const OthersMemory others(*machine_);
        const u32 keymap = u.conunit + console_ndk::cu_KeyMapStruct;
        if ((key.qualifier & kRepeat) == 0 || keymaps_->repeats(keymap, key.code)) {
            u8 typed[KeymapLibrary::kMaxKeyBytes];
            const u32 count = keymaps_->map_key(keymap, key, u.last_keys[0], typed);
            u.terminal.queue_reply(typed, count);
        }
    }
    // A qualifier key between a dead key and its letter does not break the
    // pair, nor does the dead key held.
    if (down && !KeymapLibrary::is_qualifier_key(key.code) && (key.qualifier & kRepeat) == 0) {
        u.last_keys[1] = u.last_keys[0];
        u.last_keys[0] = key;
    }
}

// CMD_READ: done at once when there is input, else it waits for some.
void ConsoleDevice::start_read(Bus& b, u32 request, u8 flags) {
    Unit* u = find(b.r32(request + io_Unit));
    b.w32(request + io_Actual, 0);
    b.w8(request + io_Error, 0);
    const u32 length = b.r32(request + io_Length);
    if (!b.ok()) {
        return;
    }
    if (u == nullptr || u->closed) {
        complete_now(*exec_, b, request, flags, IOERR_NOCMD);
        return;
    }
    if (length == 0) {
        complete_now(*exec_, b, request, flags, 0);
        return;
    }
    if (u->reads.empty() && u->terminal.replies() != 0) {
        const i8 error = fill_read(*u, request);
        complete_now(*exec_, b, request, flags, error);
        return;
    }
    b.w8(request + io_Flags, flags & ~IOF_QUICK);
    b.w8(request + LN_TYPE, NT_MESSAGE);
    if (b.ok()) {
        u->reads.push_back(PendingRead{request, exec_->this_task()});
    }
}

// Moves what the unit has of input into the request's buffer; the request's
// error. A buffer that cannot be written takes no input.
i8 ConsoleDevice::fill_read(Unit& u, u32 request) {
    const OthersMemory others(*machine_);
    Bus b(*machine_);
    const u32 to = b.r32(request + io_Data);
    const u32 count = std::min(b.r32(request + io_Length), u.terminal.replies());
    u8* const out = b.ok() && native::guest_address(*machine_, to) != 0 ? b.bytes_at(to, count)
                                                                        : nullptr;
    if (out == nullptr) {
        return IOERR_BADADDRESS;
    }
    b.w32(request + io_Actual, u.terminal.take_replies(out, count));
    return 0;
}

void ConsoleDevice::end_read(u32 request, i8 error) {
    const OthersMemory others(*machine_);
    Bus b(*machine_);
    b.w8(request + io_Error, static_cast<u8>(error));
    if (b.ok()) {
        exec_->reply_message(request);
    }
}

// Ends the waiting reads there is input for, oldest first.
void ConsoleDevice::serve_reads(u32 conunit) {
    for (;;) {
        Unit* u = find(conunit);
        if (u == nullptr || u->reads.empty() || u->terminal.replies() == 0) {
            return;
        }
        const u32 request = u->reads.front().request;
        u->reads.erase(u->reads.begin());
        end_read(request, fill_read(*u, request));
    }
}

void ConsoleDevice::abort_reads(u32 conunit) {
    for (;;) {
        Unit* u = find(conunit);
        if (u == nullptr || u->reads.empty()) {
            return;
        }
        const u32 request = u->reads.front().request;
        u->reads.erase(u->reads.begin());
        end_read(request, IOERR_ABORTED);
    }
}

bool ConsoleDevice::abort_read(u32 request) {
    for (Unit& u : units_) {
        if (std::erase_if(u.reads, [request](const PendingRead& read) {
                return read.request == request;
            }) != 0) {
            end_read(request, IOERR_ABORTED);
            return true;
        }
    }
    return false;
}

// The task is gone, and its requests may be too: they are forgotten without
// a reply.
void ConsoleDevice::drop_requests_of(u32 task) {
    for (Unit& u : units_) {
        std::erase_if(u.reads, [task](const PendingRead& read) { return read.task == task; });
    }
}

// The system monitor ends the program: its requests are forgotten and its
// units freed.
void ConsoleDevice::program_ended(u32 program) {
    std::vector<u32> gone;
    for (Unit& u : units_) {
        std::erase_if(u.reads, [&](const PendingRead& read) {
            return exec_->program_holds(program, read.request);
        });
        if (u.program == program) {
            gone.push_back(u.conunit);
        }
    }
    for (const u32 conunit : gone) {
        free_unit(conunit);
    }
}

}
