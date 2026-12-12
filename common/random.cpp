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

#include "random.hpp"

#include "crypto/csprng.hpp"
#include "crypto/wipe.hpp"

namespace hombre::random {

namespace {

// A CPU's events, mixed into four words and passed on in a batch.
constexpr u32 kSources = static_cast<u32>(Source::Count);

// A CPU's events, mixed into four words and passed on in a batch. Each
// source that earns credit counts its own events, so that events of one
// that earns none never complete another's bit.
struct EventPool {
    u64 v[4];
    u32 count;                      // every event since the last pass
    u32 earned[kSources];           // creditable events towards a bit
    u32 pending_credit[kSources];   // bits earned, in 64ths, not passed on
    bool pending;
};

constexpr u32 kEventCpus = 64;
constexpr u32 kEventsPerBit = 64;
// Unseeded, the pool is hashed into the key once it holds this much, so an
// observer of the output cannot try each small addition in turn. Seeded, it
// waits for more and for a while besides.
constexpr u64 kUnseededReseedCredit = 128 * kCreditPerBit;
constexpr u64 kSeededReseedCredit = 256 * kCreditPerBit;
constexpr u64 kSeededReseedSpacingUs = 60ull * 1000 * 1000;
constexpr u32 kHardwareWords = 4;

constinit Hooks hooks{};
constinit u32 lock_word = 0;
constinit crypto::Csprng generator{};
constinit bool initialised = false;
constinit u64 last_reseed_us = 0;
constinit u64 events = 0;
constinit u64 credit_by_source[kSources]{};
constinit EventPool event_pools[kEventCpus]{};

struct Held {
    u64 flags;
};

Held lock() {
    const u64 flags = hooks.irq_save != nullptr ? hooks.irq_save() : 0;
    while (__atomic_exchange_n(&lock_word, 1u, __ATOMIC_ACQUIRE) != 0) {
        while (__atomic_load_n(&lock_word, __ATOMIC_RELAXED) != 0) {
            __builtin_ia32_pause();
        }
    }
    return Held{flags};
}

bool try_lock() {
    return __atomic_exchange_n(&lock_word, 1u, __ATOMIC_ACQUIRE) == 0;
}

void unlock_only() {
    __atomic_store_n(&lock_word, 0u, __ATOMIC_RELEASE);
}

void unlock(Held held) {
    unlock_only();
    if (hooks.irq_restore != nullptr) {
        hooks.irq_restore(held.flags);
    }
}

void ensure_initialised() {
    if (!initialised) {
        generator.init();
        initialised = true;
    }
}

u64 now_us() {
    return hooks.now_us != nullptr ? hooks.now_us() : 0;
}

// With the lock held.
void reseed_locked() {
    u64 extra[kHardwareWords]{};
    u32 words = 0;
    while (hooks.hardware != nullptr && words < kHardwareWords && hooks.hardware(extra[words])) {
        ++words;
    }
    generator.reseed(extra, words * sizeof extra[0]);
    crypto::secure_zero(extra, sizeof extra);
    last_reseed_us = now_us();
}

// With the lock held: reseeds when the pool has taken in enough.
void maybe_reseed_locked() {
    const u64 credit = generator.pool_credit();
    if (!generator.seeded()) {
        if (credit >= kUnseededReseedCredit ||
            generator.key_credit() + credit >= crypto::kSeededCredit) {
            reseed_locked();
        }
        return;
    }
    if (credit >= kSeededReseedCredit && now_us() - last_reseed_us >= kSeededReseedSpacingUs) {
        reseed_locked();
    }
}

// SipRound, from J.-P. Aumasson and D. J. Bernstein, "SipHash: a fast
// short-input PRF" (2012), as a mixer for the events of one CPU.
inline u64 rotate_left(u64 value, u32 bits) {
    return (value << bits) | (value >> (64 - bits));
}

void sip_round(u64 (&v)[4]) {
    v[0] += v[1];
    v[1] = rotate_left(v[1], 13);
    v[1] ^= v[0];
    v[0] = rotate_left(v[0], 32);
    v[2] += v[3];
    v[3] = rotate_left(v[3], 16);
    v[3] ^= v[2];
    v[0] += v[3];
    v[3] = rotate_left(v[3], 21);
    v[3] ^= v[0];
    v[2] += v[1];
    v[1] = rotate_left(v[1], 17);
    v[1] ^= v[2];
    v[2] = rotate_left(v[2], 32);
}

}

void install(const Hooks& value) {
    const Held held = lock();
    ensure_initialised();
    // lock() masked interrupts with the old hooks, if any: they undo it.
    const Hooks old = hooks;
    hooks = value;
    unlock_only();
    if (old.irq_restore != nullptr) {
        old.irq_restore(held.flags);
    }
}

void add(Source source, const void* data, usize bytes, u64 credit) {
    const Held held = lock();
    ensure_initialised();
    const u8 tag = static_cast<u8>(source);
    generator.absorb(&tag, 1, 0);
    generator.absorb(data, bytes, credit);
    if (source < Source::Count) {
        credit_by_source[static_cast<u32>(source)] += credit;
    }
    maybe_reseed_locked();
    unlock(held);
}

void add_event(Source source, u64 value) {
    const u64 flags = hooks.irq_save != nullptr ? hooks.irq_save() : 0;
    const u32 cpu = hooks.cpu != nullptr ? hooks.cpu() % kEventCpus : 0;
    EventPool& pool = event_pools[cpu];
    const u64 stamp = hooks.stamp != nullptr ? hooks.stamp() : 0;
    pool.v[0] ^= stamp;
    pool.v[1] ^= value;
    pool.v[2] ^= static_cast<u64>(source) << 56 | pool.count;
    sip_round(pool.v);
    pool.v[3] ^= stamp;
    sip_round(pool.v);
    ++pool.count;
    __atomic_add_fetch(&events, 1, __ATOMIC_RELAXED);
    const u32 index = static_cast<u32>(source);
    // What comes off the network is timed by whoever sends it: it is mixed
    // in but earns nothing.
    if (source != Source::Network && index < kSources &&
        ++pool.earned[index] >= kEventsPerBit) {
        pool.earned[index] = 0;
        pool.pending_credit[index] += kCreditPerBit;
        pool.pending = true;
    }
    if (pool.count >= kEventsPerBit) {
        pool.pending = true;
    }
    // Passed on only when the lock is free: an event never waits.
    if (pool.pending && try_lock()) {
        ensure_initialised();
        u64 credit = 0;
        for (u32 i = 0; i < kSources; ++i) {
            credit += pool.pending_credit[i];
            credit_by_source[i] += pool.pending_credit[i];
            pool.pending_credit[i] = 0;
        }
        generator.absorb(pool.v, sizeof pool.v, credit);
        pool.count = 0;
        pool.pending = false;
        // The pool goes on from a state the generator's pool now holds; a
        // round makes the next batch's words new.
        sip_round(pool.v);
        maybe_reseed_locked();
        unlock_only();
    }
    if (hooks.irq_restore != nullptr) {
        hooks.irq_restore(flags);
    }
}

void reseed() {
    const Held held = lock();
    ensure_initialised();
    reseed_locked();
    unlock(held);
}

void fill(void* out, usize bytes) {
    u8* to = static_cast<u8*>(out);
    if (bytes <= crypto::kChaChaBlockBytes - crypto::kChaChaKeyBytes) {
        const Held held = lock();
        ensure_initialised();
        maybe_reseed_locked();
        generator.block_out(to, bytes);
        unlock(held);
        return;
    }
    // One block under the lock gives the request a key of its own; its
    // stream is made outside the lock.
    u8 request[crypto::kChaChaKeyBytes];
    const Held held = lock();
    ensure_initialised();
    maybe_reseed_locked();
    generator.block_out(request, sizeof request);
    unlock(held);
    crypto::chacha20_stream(request, to, bytes);
    crypto::secure_zero(request, sizeof request);
}

bool fill_seeded(void* out, usize bytes) {
    if (!seeded()) {
        return false;
    }
    fill(out, bytes);
    return true;
}

u32 next_u32() {
    u32 value;
    fill(&value, sizeof value);
    return value;
}

u64 next_u64() {
    u64 value;
    fill(&value, sizeof value);
    return value;
}

u32 below(u32 bound) {
    if (bound == 0) {
        return 0;
    }
    // Values from the top partial run of `bound` are drawn again.
    const u32 limit = static_cast<u32>(-bound) % bound;
    for (;;) {
        const u32 value = next_u32();
        if (value >= limit) {
            return value % bound;
        }
    }
}

bool seeded() {
    const Held held = lock();
    const bool result = initialised && generator.seeded();
    unlock(held);
    return result;
}

Status status() {
    const Held held = lock();
    ensure_initialised();
    Status out{};
    out.seeded = generator.seeded();
    out.key_credit = generator.key_credit();
    out.pool_credit = generator.pool_credit();
    out.reseeds = generator.reseeds();
    out.events = __atomic_load_n(&events, __ATOMIC_RELAXED);
    for (u32 i = 0; i < static_cast<u32>(Source::Count); ++i) {
        out.credit_by_source[i] = credit_by_source[i];
    }
    unlock(held);
    return out;
}

void reset() {
    const Held held = lock();
    generator.init();
    initialised = true;
    last_reseed_us = 0;
    events = 0;
    for (u32 i = 0; i < static_cast<u32>(Source::Count); ++i) {
        credit_by_source[i] = 0;
    }
    for (u32 i = 0; i < kEventCpus; ++i) {
        crypto::secure_zero(&event_pools[i], sizeof event_pools[i]);
    }
    const Hooks old = hooks;
    hooks = Hooks{};
    unlock_only();
    if (old.irq_restore != nullptr) {
        old.irq_restore(held.flags);
    }
}

}
