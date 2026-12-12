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

#include "check.hpp"
#include "crypto/chacha20.hpp"
#include "crypto/csprng.hpp"
#include "random.hpp"

#include <cstring>
#include <string>
#include <vector>

using namespace hombre;

namespace {

std::string hex(const u8* data, usize bytes) {
    static const char digits[] = "0123456789abcdef";
    std::string out;
    for (usize i = 0; i < bytes; ++i) {
        out.push_back(digits[data[i] >> 4]);
        out.push_back(digits[data[i] & 0x0f]);
    }
    return out;
}

// From the all-zero key the first block is RFC 8439's A.1 #1: its first
// half becomes the key, its second half is the output.
void erases_the_key_on_every_request() {
    crypto::Csprng generator;
    generator.init();
    u8 out[32];
    generator.block_out(out, sizeof out);
    CHECK(hex(out, sizeof out) ==
          "da41597c5157488d7724e03fb8d84a376a43b8f41518a11cc387b669b2ee6586");
    CHECK(hex(generator.key_for_test(), crypto::kChaChaKeyBytes) ==
          "76b8e0ada0f13d90405d6ae55386bd28bdd219b8a08ded1aa836efcc8b770dc7");

    // The next request runs under that key, and replaces it in turn.
    u8 expected[crypto::kChaChaBlockBytes];
    const u8 zero_nonce[crypto::kChaChaNonceBytes]{};
    crypto::chacha20_block(generator.key_for_test(), 0, zero_nonce, expected);
    u8 small[7];
    generator.block_out(small, sizeof small);
    CHECK(std::memcmp(small, expected + 32, sizeof small) == 0);
    CHECK(std::memcmp(generator.key_for_test(), expected, 32) == 0);

    // A long request: one block yields the next key and the request's key,
    // whose stream is the output.
    crypto::chacha20_block(generator.key_for_test(), 0, zero_nonce, expected);
    u8 request_key[crypto::kChaChaKeyBytes];
    std::memcpy(request_key, expected + 32, sizeof request_key);
    std::vector<u8> want(1000);
    crypto::chacha20_stream(request_key, want.data(), want.size());
    std::vector<u8> got(1000);
    generator.generate(got.data(), got.size());
    CHECK(got == want);
    CHECK(std::memcmp(generator.key_for_test(), expected, 32) == 0);
}

void reseeds_from_the_pool() {
    crypto::Csprng a;
    crypto::Csprng b;
    a.init();
    b.init();
    a.absorb("one", 3, 100 * crypto::kCreditPerBit);
    b.absorb("two", 3, 100 * crypto::kCreditPerBit);
    CHECK_EQ(a.pool_credit(), 100u * crypto::kCreditPerBit);
    CHECK(!a.seeded());
    a.reseed(nullptr, 0);
    b.reseed(nullptr, 0);
    CHECK_EQ(a.pool_credit(), 0u);
    CHECK_EQ(a.key_credit(), 100u * crypto::kCreditPerBit);
    CHECK(std::memcmp(a.key_for_test(), b.key_for_test(), crypto::kChaChaKeyBytes) != 0);

    // The key depends on the old key as well as the pool.
    u8 before[crypto::kChaChaKeyBytes];
    std::memcpy(before, a.key_for_test(), sizeof before);
    a.absorb("x", 1, 156 * crypto::kCreditPerBit);
    a.reseed("hw", 2);
    CHECK(std::memcmp(a.key_for_test(), before, sizeof before) != 0);
    CHECK(a.seeded());
    CHECK_EQ(a.reseeds(), 2u);
}

// Fakes for the global generator.
u32 irq_depth = 0;
u64 fake_irq_save() {
    ++irq_depth;
    return 1;
}
void fake_irq_restore(u64 flags) {
    CHECK_EQ(flags, 1u);
    --irq_depth;
}
u64 fake_clock = 0;
u64 fake_stamp() {
    return fake_clock += 1234567;
}
u64 fake_now_us() {
    return fake_clock / 1000;
}
u32 hardware_calls = 0;
bool fake_hardware(u64& out) {
    ++hardware_calls;
    out = 0x0123456789abcdefull * hardware_calls;
    return true;
}

random::Hooks fake_hooks() {
    random::Hooks hooks;
    hooks.irq_save = fake_irq_save;
    hooks.irq_restore = fake_irq_restore;
    hooks.stamp = fake_stamp;
    hooks.now_us = fake_now_us;
    hooks.hardware = fake_hardware;
    return hooks;
}

void says_when_it_is_seeded() {
    random::reset();
    random::install(fake_hooks());
    CHECK(!random::seeded());
    u8 key[32]{};
    CHECK(!random::fill_seeded(key, sizeof key));
    CHECK(hex(key, sizeof key) == std::string(64, '0'));

    // Unseeded, it still answers, and never the same twice.
    u8 a[16];
    u8 b[16];
    random::fill(a, sizeof a);
    random::fill(b, sizeof b);
    CHECK(std::memcmp(a, b, sizeof a) != 0);

    // 100 bits wait in the pool; 156 more make 256 and reseed.
    random::add(random::Source::Jitter, "first", 5, 100 * random::kCreditPerBit);
    CHECK(!random::seeded());
    CHECK_EQ(random::status().pool_credit, 100u * random::kCreditPerBit);
    random::add(random::Source::Rdseed, "second", 6, 156 * random::kCreditPerBit);
    CHECK(random::seeded());
    const random::Status status = random::status();
    CHECK_EQ(status.key_credit, 256u * random::kCreditPerBit);
    CHECK_EQ(status.pool_credit, 0u);
    CHECK_EQ(status.credit_by_source[static_cast<u32>(random::Source::Jitter)],
             100u * random::kCreditPerBit);
    CHECK(hardware_calls != 0);
    CHECK(random::fill_seeded(key, sizeof key));
    CHECK(hex(key, sizeof key) != std::string(64, '0'));
    CHECK_EQ(irq_depth, 0u);
}

void reseeds_in_large_steps_only() {
    random::reset();
    random::install(fake_hooks());
    // Unseeded, 127 bits stay in the pool: a reseed with less could be
    // guessed from the output a step at a time.
    random::add(random::Source::Disk, "d", 1, 127 * random::kCreditPerBit);
    CHECK_EQ(random::status().reseeds, 0u);
    random::add(random::Source::Disk, "d", 1, random::kCreditPerBit);
    CHECK_EQ(random::status().reseeds, 1u);
    CHECK_EQ(random::status().key_credit, 128u * random::kCreditPerBit);
    CHECK(!random::seeded());
}

void counts_events() {
    random::reset();
    random::install(fake_hooks());
    for (u32 i = 0; i < 63; ++i) {
        random::add_event(random::Source::Input, i);
    }
    CHECK_EQ(random::status().pool_credit, 0u);
    random::add_event(random::Source::Input, 63);
    const random::Status status = random::status();
    CHECK_EQ(status.events, 64u);
    CHECK_EQ(status.pool_credit, u64{random::kCreditPerBit});
    CHECK_EQ(status.credit_by_source[static_cast<u32>(random::Source::Input)],
             u64{random::kCreditPerBit});
    CHECK_EQ(irq_depth, 0u);

    // Frames are mixed in, uncredited.
    const u64 reseeds = random::status().reseeds;
    for (u32 i = 0; i < 64; ++i) {
        random::add_event(random::Source::Network, i);
    }
    CHECK_EQ(random::status().pool_credit, u64{random::kCreditPerBit});
    CHECK_EQ(random::status().credit_by_source[static_cast<u32>(random::Source::Network)], 0u);
    CHECK_EQ(random::status().reseeds, reseeds);
}

// Events of a source that earns nothing never complete another's bit.
void credits_only_the_sources_that_earn_it() {
    random::reset();
    random::install(fake_hooks());
    for (u32 i = 0; i < 63; ++i) {
        random::add_event(random::Source::Network, i);
    }
    random::add_event(random::Source::Input, 99);
    CHECK_EQ(random::status().pool_credit, 0u);

    // Each source counts its own: 32 keys and 32 disk reads are no bit yet.
    for (u32 i = 0; i < 32; ++i) {
        random::add_event(random::Source::Disk, i);
    }
    CHECK_EQ(random::status().pool_credit, 0u);
    for (u32 i = 0; i < 63; ++i) {
        random::add_event(random::Source::Input, i);
    }
    const random::Status status = random::status();
    CHECK_EQ(status.pool_credit, u64{random::kCreditPerBit});
    CHECK_EQ(status.credit_by_source[static_cast<u32>(random::Source::Input)],
             u64{random::kCreditPerBit});
    CHECK_EQ(status.credit_by_source[static_cast<u32>(random::Source::Disk)], 0u);
    CHECK_EQ(status.credit_by_source[static_cast<u32>(random::Source::Network)], 0u);
    CHECK_EQ(irq_depth, 0u);
}

void draws_without_bias() {
    random::reset();
    random::install(fake_hooks());
    CHECK_EQ(random::below(0), 0u);
    CHECK_EQ(random::below(1), 0u);
    u32 seen[6]{};
    for (u32 i = 0; i < 6000; ++i) {
        const u32 value = random::below(6);
        CHECK(value < 6);
        ++seen[value];
    }
    for (u32 value : seen) {
        CHECK(value > 800 && value < 1200);
    }
    std::vector<u8> big(5000);
    random::fill(big.data(), big.size());
    u32 ones = 0;
    for (u8 byte : big) {
        ones += static_cast<u32>(__builtin_popcount(byte));
    }
    CHECK(ones > 19000 && ones < 21000);
}

}

int main() {
    erases_the_key_on_every_request();
    reseeds_from_the_pool();
    says_when_it_is_seeded();
    reseeds_in_large_steps_only();
    counts_events();
    credits_only_the_sources_that_earn_it();
    draws_without_bias();
    return check::finish("test_random");
}
