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

#include "../../common/types.hpp"
#include "g80_bus.hpp"
#include "g80_regs.hpp"

// A read-only copy of the display engine state left by the firmware: the
// head, output and clock configuration, both the pending and the effective
// copy of every core method, and the capability registers. The takeover
// works from this copy so a refusal can never have written anything.

namespace hombre::g80 {

inline constexpr u32 kG80MaxMethodStates = 128;

struct MethodState {
    u32 method = 0;
    u32 reg = 0;
    u32 armed = 0;
    u32 assembly = 0;
};

struct DisplaySnapshot {
    u32 active_heads = 0;
    u32 intr1 = 0;
    u32 core_control = 0;
    u32 method_port = 0;
    u32 pio_memory[4] = {};
    u32 caps_copy = 0;
    u32 display_caps = 0;
    u32 head_caps[2][4] = {};
    u32 dac_caps[3] = {};
    u32 sor_caps[2] = {};
    u32 vpll_control[2] = {};
    u32 vpll_stage1[2] = {};
    u32 vpll_stage2[2] = {};
    u32 head_clock[2] = {};
    u32 sor_clock[2] = {};
    u32 sor_power[2] = {};
    u32 sor_status[2] = {};
    u32 rom_window = 0;
    u32 pextdev_boot0 = 0;
    u32 method_count = 0;
    MethodState methods[kG80MaxMethodStates] = {};
};

// A head drives the display when its two-bit field says so.
constexpr bool head_is_active(u32 active, u32 head) {
    return head == 0 ? (active & 0x3) == 0x2 : (active & 0x300) == 0x200;
}

constexpr u32 head_caps_register(u32 head, u32 index) {
    return kG80HeadCapsCopy + head * 0x10 + index * 4;
}

constexpr u32 dac_caps_register(u32 dac) {
    return kG80DacCapsCopy + dac * 4;
}

constexpr u32 sor_caps_register(u32 sor) {
    return kG80SorCapsCopy + sor * 4;
}

inline const MethodState* snapshot_method(const DisplaySnapshot& snapshot, u32 method) {
    for (u32 i = 0; i < snapshot.method_count; ++i) {
        if (snapshot.methods[i].method == method) {
            return &snapshot.methods[i];
        }
    }
    return nullptr;
}

inline bool snapshot_armed(const DisplaySnapshot& snapshot, u32 method, u32& value) {
    const MethodState* state = snapshot_method(snapshot, method);
    if (state == nullptr) {
        return false;
    }
    value = state->armed;
    return true;
}

inline bool snapshot_assembly(const DisplaySnapshot& snapshot, u32 method, u32& value) {
    const MethodState* state = snapshot_method(snapshot, method);
    if (state == nullptr) {
        return false;
    }
    value = state->assembly;
    return true;
}

inline u32 snapshot_armed_or(const DisplaySnapshot& snapshot, u32 method, u32 fallback) {
    u32 value = 0;
    return snapshot_armed(snapshot, method, value) ? value : fallback;
}

// True when every pending copy equals its effective copy.
inline bool snapshot_assembly_clean(const DisplaySnapshot& snapshot) {
    for (u32 i = 0; i < snapshot.method_count; ++i) {
        if (snapshot.methods[i].assembly != snapshot.methods[i].armed) {
            return false;
        }
    }
    return true;
}

inline bool snapshot_add(DisplaySnapshot& snapshot, u32 method) {
    if (snapshot.method_count >= kG80MaxMethodStates) {
        return false;
    }
    MethodState& state = snapshot.methods[snapshot.method_count++];
    state.method = method;
    state.reg = g80_method_register(method);
    return state.reg != 0;
}

inline Refusal capture_snapshot(G80Bus& bus, DisplaySnapshot& snapshot) {
    DisplaySnapshot captured{};
    captured.active_heads = bus.rd32(kG80HeadActive);
    captured.intr1 = bus.rd32(kG80DisplayIntr1);
    captured.core_control = bus.rd32(kG80CoreControl);
    captured.method_port = bus.rd32(kG80CoreMethodPort);
    for (u32 i = 0; i < 4; ++i) {
        captured.pio_memory[i] = bus.rd32(kG80PioMemory + i * 4);
    }
    captured.caps_copy = bus.rd32(kG80DisplayCapsCopy);
    captured.display_caps = bus.rd32(kG80DisplayCapsSource);
    for (u32 head = 0; head < 2; ++head) {
        for (u32 index = 0; index < 4; ++index) {
            captured.head_caps[head][index] =
                bus.rd32(kG80HeadCapsSource + head * kG80HeadStride + index * 4);
        }
        captured.vpll_control[head] = bus.rd32(kG80VpllControl + head * kG80HeadStride);
        captured.vpll_stage1[head] = bus.rd32(kG80VpllStage1 + head * kG80HeadStride);
        captured.vpll_stage2[head] = bus.rd32(kG80VpllStage2 + head * kG80HeadStride);
        captured.head_clock[head] = bus.rd32(kG80HeadClockControl + head * kG80HeadStride);
    }
    for (u32 dac = 0; dac < 3; ++dac) {
        captured.dac_caps[dac] = bus.rd32(kG80DacCapsSource + dac * kG80DacStride);
    }
    for (u32 sor = 0; sor < 2; ++sor) {
        captured.sor_caps[sor] = bus.rd32(kG80SorCapsSource + sor * kG80SorStride);
        captured.sor_clock[sor] = bus.rd32(kG80SorClockControl + sor * kG80SorStride);
        captured.sor_power[sor] = bus.rd32(kG80SorPower + sor * kG80SorStride);
        captured.sor_status[sor] = bus.rd32(kG80SorStatus + sor * kG80SorStride);
    }
    captured.rom_window = bus.rd32(kG80RomWindow);
    captured.pextdev_boot0 = bus.rd32(kG80PextdevBoot0);

    bool full = true;
    for (const MethodRegister& entry : kG80GlobalMethods) {
        full = snapshot_add(captured, entry.method) && full;
    }
    for (u32 dac = 0; dac < 3; ++dac) {
        for (const MethodRegister& entry : kG80DacMethods) {
            full = snapshot_add(captured, entry.method + dac * 0x80) && full;
        }
    }
    for (u32 sor = 0; sor < 2; ++sor) {
        for (const MethodRegister& entry : kG80SorMethods) {
            full = snapshot_add(captured, entry.method + sor * 0x40) && full;
        }
    }
    for (u32 pior = 0; pior < 3; ++pior) {
        for (const MethodRegister& entry : kG80PiorMethods) {
            full = snapshot_add(captured, entry.method + pior * 0x40) && full;
        }
    }
    for (u32 head = 0; head < 2; ++head) {
        for (const MethodRegister& entry : kG80HeadMethods) {
            full = snapshot_add(captured, entry.method + head * kG80HeadMethodsOffset) && full;
        }
    }
    if (!full) {
        return Refusal::NoDevice;
    }
    for (u32 i = 0; i < captured.method_count; ++i) {
        MethodState& state = captured.methods[i];
        state.assembly = bus.rd32(state.reg);
        state.armed = bus.rd32(state.reg + 4);
    }
    snapshot = captured;
    return Refusal::None;
}

}
