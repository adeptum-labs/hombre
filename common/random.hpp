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

#include "types.hpp"

// The kernel's random numbers, for anything that must not be guessed: keys,
// handshake nonces, TCP sequence numbers, ports and ids. One ChaCha20
// generator with fast key erasure (crypto/csprng.hpp) serves every core and
// interrupt context; its lock is held for one ChaCha20 block, or for one
// SHA-256 reseed now and then.
//
// The kernel installs its hooks and feeds it at boot (kernel/entropy.cpp);
// host tests install fakes. Before anything is installed it still answers,
// from a key that has seen no entropy, and seeded() says so.
namespace hombre::random {

// Where entropy came from, for the status and the boot line.
enum class Source : u8 {
    Rdseed,
    Rdrand,
    Jitter,      // CPU execution time
    IoTiming,    // port reads against the counter
    Input,       // keyboard and mouse
    Disk,
    Network,
    Clock,       // the RTC and what else names this machine and this boot
    Count,
};

struct Hooks {
    u64 (*irq_save)() = nullptr;         // masks interrupts, answers what to restore
    void (*irq_restore)(u64 flags) = nullptr;
    u32 (*cpu)() = nullptr;              // the calling CPU's number
    u64 (*stamp)() = nullptr;            // a fast counter, for the times of events
    u64 (*now_us)() = nullptr;           // for the spacing of reseeds
    bool (*hardware)(u64& out) = nullptr;  // fresh bits from the CPU, false when none
};

// Entropy is credited in 64ths of a bit.
inline constexpr u32 kCreditPerBit = 64;

void install(const Hooks& hooks);

// Hashes `bytes` into the pool and credits `credit` 64ths of a bit to
// `source`.
void add(Source source, const void* data, usize bytes, u64 credit);

// An event's time and value, from any context: an interrupt, a key, a
// mouse move, a disk transfer or a frame. Kept per CPU, without the lock,
// and passed on in batches: every 64 events of one source earn a bit, and
// frames off the network, whose times the sender chooses, earn none.
void add_event(Source source, u64 value);

// Hashes the pool into the key now. Boot does so once it has collected.
void reseed();

// Unpredictable bytes. Always answers; see seeded().
void fill(void* out, usize bytes);

// As fill, but only once the generator is seeded: false, and `out` left
// alone, before then. For long-term keys.
bool fill_seeded(void* out, usize bytes);

u32 next_u32();
u64 next_u64();

// Uniform in [0, bound), without bias; 0 for a bound of 0.
u32 below(u32 bound);

// Whether the key has taken in 256 bits of credited entropy.
bool seeded();

struct Status {
    bool seeded = false;
    u64 key_credit = 0;      // 64ths of a bit, in the key
    u64 pool_credit = 0;     // 64ths of a bit, waiting in the pool
    u64 reseeds = 0;
    u64 events = 0;
    u64 credit_by_source[static_cast<u32>(Source::Count)]{};
};

Status status();

// Back to the state before install, for the tests.
void reset();

}
