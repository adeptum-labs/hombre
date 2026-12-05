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

// The two command channels the display driver drives by polling: the core
// channel, which carries every head and output method, and the cursor
// channel, which exists only to acknowledge the cursor methods.

namespace hombre::g80 {

inline constexpr u64 kG80WaitUs = 2'000'000;
inline constexpr u32 kG80MaxPolls = 200'000;
inline constexpr u32 kG80PollUs = 10;
inline constexpr u32 kG80MaxSupervisorStages = 16;

struct SupervisorStage {
    u8 stage = 0;
    u32 mask = 0;
    u32 clock = 0;  // the head clock register, read in stage 2 only
};

struct SupervisorLog {
    SupervisorStage stages[kG80MaxSupervisorStages] = {};
    u32 count = 0;
    bool clock_request = false;
    bool modeset = false;

    void record(u8 stage, u32 mask, u32 clock = 0) {
        if (count < kG80MaxSupervisorStages) {
            stages[count++] = SupervisorStage{stage, mask, clock};
        }
        if (stage == 2 && (mask & 0x600) != 0) {
            clock_request = true;
        }
        if (stage <= 2 && (mask & 0x180) != 0) {
            modeset = true;
        }
    }
};

// One deadline shared by all polls of a wait: two seconds, or two hundred
// thousand polls when the clock runs faster.
class DisplayWait {
public:
    explicit DisplayWait(G80Bus& bus) : bus_(bus), start_(bus.now_us()) {}

    bool expired() {
        return bus_.now_us() - start_ >= kG80WaitUs || polls_ >= kG80MaxPolls;
    }

    void poll() {
        ++polls_;
        bus_.delay_us(kG80PollUs);
    }

private:
    G80Bus& bus_;
    u64 start_;
    u32 polls_ = 0;
};

class EvoCore {
public:
    EvoCore(G80Bus& bus, u32 head) : bus_(bus), head_(head) {}

    // Takes the core channel from the firmware's DMA owner.
    Refusal acquire() {
        if ((bus_.rd32(kG80DisplayIntr1) & kG80Intr1Vbi) != 0) {
            bus_.wr32(kG80DisplayIntr1, kG80Intr1Vbi);
            bus_.wr32(kG80Handover, bus_.rd32(kG80Handover) & ~1u);
            DisplayWait wait(bus_);
            while ((bus_.rd32(kG80Handover) & 2) != 0) {
                if (wait.expired()) {
                    return Refusal::HandoverTimeout;
                }
                wait.poll();
            }
        }
        bus_.wr32(kG80CoreControl, 0x00002b00);
        DisplayWait wait(bus_);
        while (true) {
            const u32 value = bus_.rd32(kG80CoreControl);
            if ((value & 0x9f0000) == 0x020000) {
                bus_.wr32(kG80CoreControl, value | 0x800000);
            }
            if ((value & 0x3f0000) == 0x030000) {
                bus_.wr32(kG80CoreControl, value | 0x200000);
            }
            if ((value & 0x1e0000) == 0) {
                break;
            }
            if (wait.expired()) {
                return Refusal::AcquireTimeout;
            }
            wait.poll();
        }
        bus_.wr32(kG80CoreMethodPort, 1);
        bus_.wr32(kG80CoreControl, 0x01000b03);
        DisplayWait owned(bus_);
        while ((bus_.rd32(kG80CoreControl) & kG80CoreOwned) == 0) {
            if (owned.expired()) {
                return Refusal::AcquireTimeout;
            }
            owned.poll();
        }
        return Refusal::None;
    }

    // Sends one method and waits for the port to take it, acknowledging any
    // supervisor stage and reporting a channel error as it appears.
    Refusal method(u32 method, u32 data) {
        if ((method & 3) != 0 || method >= 0x1000) {
            return Refusal::MethodBusy;
        }
        if ((bus_.rd32(kG80CoreMethodPort) & kG80MethodPending) != 0) {
            return Refusal::MethodBusy;
        }
        bus_.wr32(kG80CoreMethodData, data);
        bus_.wr32(kG80CoreMethodPort, method | kG80MethodPortValue);
        DisplayWait wait(bus_);
        while ((bus_.rd32(kG80CoreMethodPort) & kG80MethodPending) != 0) {
            const Refusal error = check_channel_error();
            if (error != Refusal::None) {
                return error;
            }
            supervise();
            if (wait.expired()) {
                return Refusal::MethodTimeout;
            }
            wait.poll();
        }
        return Refusal::None;
    }

    Refusal update() {
        return method(kG80MethodUpdate, 0);
    }

    const SupervisorLog& supervisor() const { return supervisor_; }
    void clear_supervisor() { supervisor_ = SupervisorLog{}; }
    u32 trap_address() const { return trap_address_; }
    u32 trap_data() const { return trap_data_; }
    u32 head() const { return head_; }
    void set_head(u32 head) { head_ = head; }

private:
    Refusal check_channel_error() {
        if ((bus_.rd32(kG80DisplayIntr0) & kG80Intr0ChannelError) == 0) {
            return Refusal::None;
        }
        trap_address_ = bus_.rd32(kG80TrapAddress);
        trap_data_ = bus_.rd32(kG80TrapData);
        bus_.wr32(kG80DisplayIntr0, kG80Intr0ChannelError);
        bus_.wr32(kG80TrapAddress, 0x90000000);
        return Refusal::ChannelError;
    }

    // Acknowledging a supervisor stage is mandatory even when the driver
    // wants nothing from it; the clock keeps the value the firmware set,
    // because no method that changes the pixel clock is ever sent. Stage 2
    // reads the head clock register for the log and never writes it.
    void supervise() {
        const u32 stages = (bus_.rd32(kG80DisplayIntr1) >> 4) & 0x7;
        if (stages == 0) {
            return;
        }
        const u32 index = stages & (~stages + 1);
        const u8 stage = static_cast<u8>(index == 1 ? 1 : index == 2 ? 2 : 3);
        const u32 mask = bus_.rd32(kG80SupervisorMask);
        const u32 clock =
            stage == 2 ? bus_.rd32(kG80HeadClockControl + head_ * kG80HeadStride) : 0;
        supervisor_.record(stage, mask, clock);
        bus_.wr32(kG80DisplayIntr1, 0x8u << stage);
        bus_.wr32(kG80SupervisorMask, kG80SupervisorAck);
    }

    G80Bus& bus_;
    u32 head_;
    SupervisorLog supervisor_;
    u32 trap_address_ = 0;
    u32 trap_data_ = 0;
};

class EvoCursor {
public:
    EvoCursor(G80Bus& bus, u32 head) : bus_(bus), head_(head) {}

    Refusal acquire() {
        const u32 reg = kG80CursorControl + head_ * 0x10;
        bus_.wr32(reg, 0x2000);
        DisplayWait wait(bus_);
        while ((bus_.rd32(reg) & 0x30000) != 0) {
            if (wait.expired()) {
                return Refusal::CursorChannelTimeout;
            }
            wait.poll();
        }
        bus_.wr32(reg, 1);
        DisplayWait ready(bus_);
        while ((bus_.rd32(reg) & 0x30000) != 0x10000) {
            if (ready.expired()) {
                return Refusal::CursorChannelTimeout;
            }
            ready.poll();
        }
        available_ = true;
        return Refusal::None;
    }

    bool available() const { return available_; }

    // The position is the top-left corner in surface pixels. The engine
    // takes it signed when the pointer hangs over an edge.
    void move(i32 x, i32 y, u32 width, u32 height) {
        const i32 maximum_x = static_cast<i32>(width) + 63;
        const i32 maximum_y = static_cast<i32>(height) + 63;
        if (x < -63) {
            x = -63;
        }
        if (x > maximum_x) {
            x = maximum_x;
        }
        if (y < -63) {
            y = -63;
        }
        if (y > maximum_y) {
            y = maximum_y;
        }
        const u32 value = static_cast<u32>(static_cast<u16>(y)) << 16 |
                          static_cast<u16>(x);
        bus_.wr32(kG80CursorPosition + head_ * kG80CursorHeadStride, value);
        bus_.wr32(kG80CursorPositionControl + head_ * kG80CursorHeadStride, 0);
    }

    u32 head() const { return head_; }
    void set_head(u32 head) {
        head_ = head;
        available_ = false;
    }

private:
    G80Bus& bus_;
    u32 head_;
    bool available_ = false;
};

}
