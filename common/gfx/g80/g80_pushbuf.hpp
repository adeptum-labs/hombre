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

#include "g80_bus.hpp"

// The ring of commands the FIFO reads from video memory. Commands are
// method headers and their data; a kick flushes the writer's cache and
// raises the put pointer. When the next command does not fit before the
// end, the ring drains, a jump back to the start goes in after the last
// command and writing continues at the start. The last two words of the
// ring are never written, as xf86-video-nv keeps them, so the engine never
// fetches up to the very end. A wait for space first kicks what is written,
// so the engine can reach the jump and free the space it waits for.

namespace hombre::gfx::g80 {

constexpr u32 g80_header(u32 method, u32 count) {
    return (count << 18) | method;
}

constexpr u32 g80_noninc_header(u32 method, u32 count) {
    return 0x40000000 | (count << 18) | method;
}

constexpr u32 g80_jump(u32 byte_target) {
    return 0x20000000 | (byte_target & 0x1ffffffc);
}

// The reason the engine's error registers give, or null when they show none.
const char* g80_fault(const G80Bus& bus);

class PushBuffer {
public:
    static constexpr u32 kCapacity = 0x20000;
    // The words a command and the jump after it may use.
    static constexpr u32 kUsable = kCapacity - 2;
    static constexpr u32 kMaxMethodWords = 2047;
    static constexpr u32 kMaxChunkWords = 1792;
    static constexpr u64 kTimeoutUs = 2000000;
    // Every wait also gives up after this many polls, so a clock that
    // stops cannot hold it forever.
    static constexpr u32 kMaxPolls = 200000;

    constexpr PushBuffer() = default;
    void reset(const G80Bus& bus, volatile u8* page_cpu);

    bool method(u32 method, u32 value);
    bool methods(u32 method, const u32* values, u32 count);
    bool data(u32 method, const u32* values, u32 count);

    // Waits for room for a command of one header and words data words.
    bool reserve(u32 words);

    // Flushes the ring to the bus and raises the put pointer. A BAR flush
    // that never finishes is logged once and not tried again; the put
    // pointer still moves, and the engine stays up.
    bool kick();

    // A ring word, for tests and for commands written in pieces.
    volatile u32* word(u32 index) const { return ring_ + index; }
    u32 cur() const { return cur_; }
    u32 put() const { return put_; }
    const char* fault() const { return fault_; }
    bool ok() const { return fault_ == nullptr; }
    bool flushing() const { return flushing_; }
    // How often writing went back to the start of the ring.
    u32 wraps() const { return wraps_; }

private:
    bool emit(u32 header, const u32* values, u32 count);
    u32 get() const;
    u64 now() const;
    // Counts one poll of a wait that began at start and checks the error
    // registers every 64 polls. Returns the reason to stop, or null.
    const char* poll(u32& polls, u64 start, const char* timeout) const;
    bool faulted(const char* reason);

    G80Bus bus_{};
    volatile u32* ring_ = nullptr;
    u32 cur_ = 0;
    u32 put_ = 0;
    u32 wraps_ = 0;
    bool flushing_ = true;
    const char* fault_ = nullptr;
};

}
