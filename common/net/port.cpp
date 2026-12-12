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

#include "port.hpp"

#include "../crypto/sha256.hpp"
#include "../crypto/wipe.hpp"
#include "../random.hpp"

#include <lwip/ip_addr.h>
#include <lwip/sys.h>

namespace {

hombre::net::PortHooks hooks;

// The secret of RFC 6528's F. Drawn at the first connection, and once more
// if the generator was not seeded then.
constexpr hombre::u32 kIsnSecretBytes = 32;
hombre::u8 isn_secret[kIsnSecretBytes]{};
bool isn_secret_drawn = false;
bool isn_secret_seeded = false;

}

namespace hombre::net {

void set_port_hooks(const PortHooks& value) {
    hooks = value;
}

const PortHooks& port_hooks() {
    return hooks;
}

}

extern "C" {

uint8_t* hombre_lwip_heap = nullptr;

uint32_t hombre_lwip_rand(void) {
    const auto random = hombre::net::port_hooks().random;
    return random != nullptr ? random() : 0;
}

// RFC 6528: ISN = M + F(local address, local port, remote address, remote
// port, secret), M a clock of 4 microsecond ticks, F the first four bytes
// of SHA-256 over the secret and the four.
uint32_t hombre_lwip_tcp_isn(const void* local_ip, uint16_t local_port, const void* remote_ip,
                             uint16_t remote_port) {
    using namespace hombre;
    if (!isn_secret_drawn || (!isn_secret_seeded && random::seeded())) {
        isn_secret_seeded = random::seeded();
        random::fill(isn_secret, sizeof isn_secret);
        isn_secret_drawn = true;
    }
    const u32 local = ip4_addr_get_u32(static_cast<const ip_addr_t*>(local_ip));
    const u32 remote = ip4_addr_get_u32(static_cast<const ip_addr_t*>(remote_ip));
    const u8 tuple[12] = {
        static_cast<u8>(local),        static_cast<u8>(local >> 8),
        static_cast<u8>(local >> 16),  static_cast<u8>(local >> 24),
        static_cast<u8>(local_port),   static_cast<u8>(local_port >> 8),
        static_cast<u8>(remote),       static_cast<u8>(remote >> 8),
        static_cast<u8>(remote >> 16), static_cast<u8>(remote >> 24),
        static_cast<u8>(remote_port),  static_cast<u8>(remote_port >> 8),
    };
    crypto::Sha256 hash;
    hash.init();
    hash.update(isn_secret, sizeof isn_secret);
    hash.update(tuple, sizeof tuple);
    u8 digest[crypto::kSha256Bytes];
    hash.final(digest);
    const u32 f = static_cast<u32>(digest[0]) | static_cast<u32>(digest[1]) << 8 |
                  static_cast<u32>(digest[2]) << 16 | static_cast<u32>(digest[3]) << 24;
    crypto::secure_zero(digest, sizeof digest);
    const u64 now = hooks.now_us != nullptr ? hooks.now_us() : 0;
    return static_cast<u32>(now / 4) + f;
}

void hombre_lwip_fail(const char* message, const char* file, int line) {
    const auto fail = hombre::net::port_hooks().fail;
    if (fail != nullptr) {
        fail(message, file, line);
    }
    __builtin_trap();
}

void hombre_lwip_check_core_locked(void) {
    const auto core_locked = hombre::net::port_hooks().core_locked;
    if (core_locked == nullptr || !core_locked()) {
        hombre_lwip_fail("lwIP called without the network lock", __FILE__, __LINE__);
    }
}

u32_t sys_now(void) {
    return static_cast<u32_t>(hombre::net::port_hooks().now_us() / 1000);
}

}
