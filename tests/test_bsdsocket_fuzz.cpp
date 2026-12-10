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

// bsdsocket.library against a caller that passes anything: every function
// with random registers over random memory, and a socket closed under a task
// that waits on it. HOMBRE_FUZZ_SEED picks another run.

#include "bsdsocket_rig.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>

using hombre::i32;
using hombre::u32;
using hombre::u64;
using hombre::u8;
using bsdsocket_rig::Args;
using bsdsocket_rig::BsdCoresRig;
using bsdsocket_rig::BsdRig;
using bsdsocket_rig::g_exec;
namespace bsd = hombre::bsd;
namespace lvo = hombre::bsdsocket_lvo;
namespace ndk = hombre::ndk;
namespace sock = hombre::net::sock;

namespace {

constexpr u32 kBases = 3;
constexpr u32 kCalls = 70000;
// Open, Close, Expunge and the reserved vector are exec's to call.
constexpr u32 kFirstVector = 5;
// The guest block the pointers aim into: half of it is aimed at, and the rest
// takes what the longest write runs over.
constexpr u32 kPoolBytes = 0x20000;
constexpr u32 kAimed = 0x10000;
// The 68000 vectors, which hold exec's base. Address 0 passes the library's
// checks as any RAM does, so what a call writes there is put back.
constexpr u32 kVectorBytes = 0x400;

class Random {
public:
    explicit Random(u32 seed) : state_(seed != 0 ? seed : 1) {}

    u32 next() {
        state_ ^= state_ << 13;
        state_ ^= state_ >> 17;
        state_ ^= state_ << 5;
        return state_;
    }

    u32 below(u32 limit) { return next() % limit; }

private:
    u32 state_;
};

// A value a program might put in a register: a count, a descriptor, a length
// at an edge, or a pointer, good or bad. Random words are kept clear of the
// rig's own memory, which a real program could wreck without asking us.
u32 value(Random& r, u32 pool) {
    // A length is also taken as a pointer, so none of them lands where exec
    // keeps its memory list, from 65536 up: the longest datagram is the
    // largest but those past all memory.
    static constexpr u32 kLengths[] = {0, 1, 2, 16, 4096, 0x1000000, 0x7FFFFFFF, 0x80000000};
    const u32 ram = kTestGuestBytes;
    switch (r.below(10)) {
    case 0: return 0;
    case 1: return 0xFFFFFFFF;
    case 2: return r.below(8);
    case 3: return r.below(301);
    case 4: return kLengths[r.below(8)];
    case 5: {
        const u32 word = r.next();
        return word < ram ? word | 0x80000000u : word;
    }
    case 6: return pool + r.below(kAimed);
    case 7: return pool + 4 * r.below(64);
    case 8: return ram - r.below(17);
    default: return pool + (r.below(kAimed) | 1);
    }
}

// Structures read from memory are made of the same values, so that a message
// header or a tag list leads somewhere.
void scramble(BsdRig& rig, Random& r, u32 pool) {
    for (u32 at = 0; at < 512; at += 4) {
        rig.put32(pool + at, value(r, pool));
    }
    for (u32 i = 0; i < 64; ++i) {
        rig.put32(pool + 4 * r.below(kAimed / 4), value(r, pool));
    }
    // A loopback address and port, and a short name.
    const u32 address = pool + 512;
    rig.put8(address, 16);
    rig.put8(address + 1, bsd::kAfInet);
    rig.put16(address + 2, 2000 + r.below(8));
    rig.put32(address + 4, bsd::kInaddrLoopback);
    rig.str(pool + 528, "localhost");
}

// Sockets to hit: the random calls rarely make one with the right numbers.
void make_sockets(BsdRig& rig, Random& r, u32 base, u32 pool) {
    Args args;
    args.d0 = bsd::kAfInet;
    args.d1 = r.below(2) == 0 ? bsd::kSockStream : bsd::kSockDgram;
    const u32 fd = rig.call(base, lvo::socket, args);
    if (static_cast<i32>(fd) < 0) {
        return;
    }
    Args name;
    name.d0 = fd;
    name.a0 = pool + 512;
    name.d1 = 16;
    if (r.below(2) == 0) {
        rig.call(base, lvo::bind, name);
        Args listen;
        listen.d0 = fd;
        listen.d1 = 4;
        rig.call(base, lvo::listen, listen);
    } else {
        rig.call(base, lvo::connect, name);
    }
}

// exec's memory headers and their free chunks are still in order.
bool memory_in_order(BsdRig& rig) {
    u32 headers = 0;
    for (u32 header = rig.get32(g_exec.exec_base() + ndk::MemList + ndk::LH_HEAD);;
         header = rig.get32(header + ndk::LN_SUCC)) {
        if (header >= kTestGuestBytes - 64 || ++headers > 8) {
            return false;
        }
        if (rig.get32(header + ndk::LN_SUCC) == 0) {
            return true;
        }
        const u32 lower = rig.get32(header + ndk::MH_LOWER);
        const u32 upper = rig.get32(header + ndk::MH_UPPER);
        u32 last = 0;
        for (u32 c = rig.get32(header + ndk::MH_FIRST); c != 0; c = rig.get32(c)) {
            if (c < lower || c >= upper || c >= kTestGuestBytes - 8 || c <= last) {
                return false;
            }
            last = c;
        }
    }
}

// Takes back what the run released and never obtained.
void obtain_what_is_left(BsdRig& rig, u32 released_ids) {
    const u32 base = rig.open(4);
    CHECK(base != 0);
    for (u32 id = 0; sock::detail::sockets_in_use() != 0 && id < 0x10000 + released_ids;
         ++id) {
        for (u32 type = bsd::kSockStream; type <= bsd::kSockDgram; ++type) {
            for (;;) {
                Args args;
                args.d0 = id;
                args.d1 = bsd::kAfInet;
                args.d2 = type;
                const u32 fd = rig.call(base, lvo::ObtainSocket, args);
                if (static_cast<i32>(fd) < 0) {
                    break;
                }
                Args close;
                close.d0 = fd;
                rig.call(base, lvo::CloseSocket, close);
            }
        }
    }
    rig.close(base);
}

void every_vector_survives_random_arguments(u32 seed) {
    std::printf("test_bsdsocket_fuzz: seed %u\n", seed);
    BsdRig rig;
    Random r(seed);
    const u32 pool = g_exec.raw_alloc(kPoolBytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    CHECK(pool != 0);
    u32 bases[kBases];
    for (u32& base : bases) {
        base = rig.open(4);
        CHECK(base != 0);
    }
    u8 vectors[kVectorBytes];
    std::memcpy(vectors, rig.m.mem.base, kVectorBytes);
    u32 releases = 0;

    for (u32 i = 0; i < kCalls; ++i) {
        if (i % 1000 == 0) {
            scramble(rig, r, pool);
            exec_rig::g_lines.clear();
        }
        const u32 base = bases[r.below(kBases)];
        if (i % 50 == 0) {
            make_sockets(rig, r, base, pool);
        }
        const u32 vector = kFirstVector + r.below(hombre::bsdsock::kVectors - kFirstVector + 1);
        const u32 offset = vector * ndk::LIB_VECTSIZE;
        Args args;
        args.d0 = value(r, pool);
        args.d1 = value(r, pool);
        args.d2 = value(r, pool);
        args.d3 = value(r, pool);
        args.a0 = value(r, pool);
        args.a1 = value(r, pool);
        args.a2 = value(r, pool);
        args.a3 = value(r, pool);
        // Half the time the first argument names a descriptor.
        if (r.below(2) == 0) {
            args.d0 = r.below(8);
        }
        releases += offset == lvo::ReleaseSocket || offset == lvo::ReleaseCopyOfSocket;
        rig.call(base, offset, args);
        std::memcpy(rig.m.mem.base, vectors, kVectorBytes);

        const bool sound = sockets_rig::lwip_failures() == 0 && memory_in_order(rig) &&
                           (i % 100 != 0 || sock::detail::check_invariants());
        if (!sound) {
            std::printf("call %u, offset %u: d %x %x %x %x a %x %x %x %x\n", i, offset, args.d0,
                        args.d1, args.d2, args.d3, args.a0, args.a1, args.a2, args.a3);
        }
        CHECK(sound);
        if (i % 1000 == 999) {
            rig.pump(1);
        }
    }

    for (u32 base : bases) {
        rig.close(base);
    }
    rig.pump(10);
    obtain_what_is_left(rig, releases);
    rig.pump(10);
    CHECK(sock::detail::check_invariants());
    CHECK_EQ(sock::detail::sockets_in_use(), 0u);
}

void closing_under_a_waiting_receive_gives_ebadf() {
    BsdCoresRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    Args make;
    make.d0 = bsd::kAfInet;
    make.d1 = bsd::kSockDgram;
    const u32 fd = rig.call(base, lvo::socket, make);
    CHECK_EQ(fd, 0u);

    i32 result = 1;
    i32 error = 0;
    std::function<void()> body = [&] {
        Args receive;
        receive.d0 = fd;
        receive.a0 = BsdRig::kBuf;
        receive.d1 = 16;
        result = static_cast<i32>(rig.call(base, lvo::recv, receive));
        error = rig.err(base);
    };
    rig.start("receiver", body);
    CHECK(g_exec.yield_in_native());
    CHECK_EQ(result, 1);

    Args close;
    close.d0 = fd;
    CHECK_EQ(rig.call(base, lvo::CloseSocket, close), 0u);
    rig.pump(1);
    CHECK(g_exec.yield_in_native());

    CHECK_EQ(result, -1);
    CHECK_EQ(error, bsd::kEBADF);
    rig.close(base);
}

}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    closing_under_a_waiting_receive_gives_ebadf();
    if (const char* seed = std::getenv("HOMBRE_FUZZ_SEED")) {
        every_vector_survives_random_arguments(
            static_cast<u32>(std::strtoul(seed, nullptr, 0)));
    } else {
        for (u32 seed_number = 1; seed_number <= 3; ++seed_number) {
            every_vector_survives_random_arguments(seed_number);
        }
    }
    return check::finish("test_bsdsocket_fuzz");
}
