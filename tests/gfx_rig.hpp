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

#include "hardware/video_timing.hpp"
#include "libs/exec/exec.hpp"
#include "libs/graphics/graphics.hpp"
#include "libs/intuition/intuition.hpp"
#include "check.hpp"
#include "guest_rig.hpp"

#include <vector>

// A machine, translator, exec and graphics.library over 16 MiB of guest
// memory, with the display sink recording every refresh. The log is
// captured in g_lines.

namespace gfx_test {

using hombre::DisplaySink;
using hombre::DisplayState;
using hombre::Exec;
using hombre::Graphics;
using hombre::Intuition;
using hombre::Rect;
using hombre::u16;
using hombre::u32;
using hombre::u8;
using hombre::usize;
using hombre::i32;
using hombre::m68k::ExitReason;
using hombre::m68k::GuestMemory;
using hombre::m68k::Jit;
using hombre::m68k::Machine;
using hombre::native::Bus;

constexpr u32 kCall = 0x1800;
constexpr u32 kStack = 0x8000;
constexpr u32 kData = 0x9000;  // test structures up to 0xFFFF
constexpr u32 kFreeStart = 0x10000;

using guest_rig::g_lines;
using guest_rig::logged;
using guest_rig::logged_containing;

enum class Base { Exec, Graphics, Intuition };

// Made before the rig that works over them: two rigs may be alive.
struct GfxParts {
    explicit GfxParts(usize bytes) : memory(bytes) {}

    std::vector<u8> memory;
    Jit jit;
    Exec exec;
};

class GfxRig : public GfxParts, public guest_rig::GuestRig {
public:
    // window_bytes behind the RAM, which a video memory hook may hand out
    // from kTestGuestBytes on.
    explicit GfxRig(u32 window_bytes = 0)
        : GfxParts(kTestGuestBytes + window_bytes),
          GuestRig(jit, exec,
                   GuestMemory{memory.data(), kTestGuestBytes + window_bytes, kTestGuestBytes}) {
        CHECK(exec.init(machine, kFreeStart, kTestChipEnd, kTestGuestBytes));
        display.sink = DisplaySink{record, this};
        display.front_screen = 0;
        CHECK(graphics.init(machine, exec, display));
        CHECK(intuition.init(machine, exec, graphics, display));
        machine.cpu.a[7] = kStack;
    }

    // The rigs run an NTSC machine, whose default-monitor sizes the tests
    // expect, unless a test starts the timing as PAL before it builds one. A
    // PAL screen makes the machine a PAL one: the next rig starts as an NTSC
    // machine again.
    ~GfxRig() {
        hombre::g_video_timing.init(nullptr, nullptr, hombre::VideoStandard::Ntsc);
    }

    Machine& machine = m;
    Graphics graphics;
    Intuition intuition;
    DisplayState display;
    std::vector<Rect> refreshes;
    std::vector<u32> refreshed_screens;

    u32 base(Base which) const {
        switch (which) {
        case Base::Exec:
            return exec.exec_base();
        case Base::Graphics:
            return graphics.graphics_base();
        case Base::Intuition:
            return intuition.intuition_base();
        }
        return 0;
    }

    // The host's bytes of guest memory, as a video memory accelerator sees
    // them.
    u8* host(u32 at) { return guest_ + at; }

    // JSR -lvo(A6) with A6 = the library base, from hand-written 68000 code.
    ExitReason call(Base which, u32 lvo) { return call_at(base(which), lvo); }

    // The same for a library the rig itself does not hold.
    ExitReason call_at(u32 library, u32 lvo) {
        machine.cpu.a[7] = kStack;
        return call_to_halt(kCall, library, lvo);
    }

    // Calls the vector, which must return; D0 is what it gave.
    u32 result(Base which, u32 lvo) {
        CHECK_EQ(call(which, lvo), ExitReason::Halt);
        return machine.cpu.d[0];
    }

private:
    static void record(void* ctx, Machine&, u32 screen, const Rect& dirty) {
        GfxRig* rig = static_cast<GfxRig*>(ctx);
        rig->refreshes.push_back(dirty);
        rig->refreshed_screens.push_back(screen);
    }
};

}
