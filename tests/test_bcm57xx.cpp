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
#include "net/bcm57xx.hpp"

using hombre::u32;
using hombre::u64;
using hombre::u8;
namespace bcm = hombre::net::bcm;

namespace {

void bd_sizes() {
    CHECK(sizeof(bcm::SendBd) == 16);
    CHECK(sizeof(bcm::RxBd) == 32);
    CHECK(sizeof(bcm::StatusBlock) == 20);
}

void ring_math_wraps() {
    CHECK(bcm::ring_next(0, 512) == 1);
    CHECK(bcm::ring_next(511, 512) == 0);
    CHECK(bcm::ring_free(0, 0, 512) == 511);
    CHECK(bcm::ring_free(5, 510, 512) == 504);
    CHECK(bcm::ring_free(511, 0, 512) == 0);
}

void send_bd_fields() {
    const bcm::SendBd bd = bcm::send_bd(0x123456789ABCDEF0ull, 60);
    CHECK(bd.address_high == 0x12345678u);
    CHECK(bd.address_low == 0x9ABCDEF0u);
    CHECK((bd.length_flags >> 16) == 60);
    CHECK((bd.length_flags & 0xFFFF) == bcm::kSendBdPacketEnd);
    CHECK(bd.vlan == 0);
}

bcm::RxBd received(u32 index, u32 length, u32 flags) {
    bcm::RxBd bd{};
    bd.index_length = index << 16 | length;
    bd.type_flags = flags;
    return bd;
}

void rx_frame_rejects_errors_and_sizes() {
    u32 index = 0;
    u32 bytes = 0;
    CHECK(bcm::rx_frame(received(7, 64, bcm::kRxBdPacketEnd), index, bytes));
    CHECK(index == 7);
    CHECK(bytes == 60);
    CHECK(!bcm::rx_frame(received(7, 64, bcm::kRxBdPacketEnd | bcm::kRxBdError), index, bytes));
    CHECK(index == 7);
    CHECK(!bcm::rx_frame(received(1, 17, 0), index, bytes));
    CHECK(bcm::rx_frame(received(1, 18, 0), index, bytes));
    CHECK(!bcm::rx_frame(received(1, 3, 0), index, bytes));
    CHECK(bcm::rx_frame(received(2, hombre::net::kMaxFrameBytes + 4, 0), index, bytes));
    CHECK(bytes == hombre::net::kMaxFrameBytes);
    CHECK(!bcm::rx_frame(received(2, hombre::net::kMaxFrameBytes + 5, 0), index, bytes));
}

void names_the_laptop_chip() {
    const char* name = bcm::chip_name(0x1693);
    CHECK(name != nullptr && name[0] == 'B' && name[7] == 'M');
    CHECK(bcm::chip_name(0x1677) == nullptr);
    CHECK(bcm::asic_rev(0xB0020082u) == 0xB002);
}

void status_block_indices() {
    bcm::StatusBlock status{};
    status.send_consumer_return_producer = 0x01230045u;
    CHECK(bcm::send_consumer(status) == 0x123);
    CHECK(bcm::return_producer(status) == 0x45);
}

void phy_command_words() {
    CHECK(bcm::mi_read_command(1, 2) == (1u << 29 | 2u << 26 | 1u << 21 | 2u << 16));
    CHECK(bcm::mi_write_command(1, 4, 0x01E1) ==
          (1u << 29 | 1u << 26 | 1u << 21 | 4u << 16 | 0x01E1u));
}

}

int main() {
    bd_sizes();
    ring_math_wraps();
    send_bd_fields();
    rx_frame_rejects_errors_and_sizes();
    names_the_laptop_chip();
    status_block_indices();
    phy_command_words();
    return check::finish("test_bcm57xx");
}
