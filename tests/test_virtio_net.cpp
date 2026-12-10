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
#include "net/virtio_net.hpp"

#include <cstddef>

using namespace hombre::net;
using hombre::u16;
using hombre::u32;
using hombre::u64;
using hombre::u8;

namespace {

void header_layout() {
    CHECK_EQ(sizeof(VirtioNetHeader), 12u);
    CHECK_EQ(offsetof(VirtioNetHeader, hdr_len), 2u);
    CHECK_EQ(offsetof(VirtioNetHeader, gso_size), 4u);
    CHECK_EQ(offsetof(VirtioNetHeader, csum_start), 6u);
    CHECK_EQ(offsetof(VirtioNetHeader, csum_offset), 8u);
    CHECK_EQ(offsetof(VirtioNetHeader, num_buffers), 10u);
}

void rx_lengths_are_bounded() {
    u32 frame = 0;
    CHECK(virtio_net_rx_frame(26, frame));
    CHECK_EQ(frame, 14u);
    CHECK(!virtio_net_rx_frame(25, frame));
    CHECK(virtio_net_rx_frame(12 + 1518, frame));
    CHECK_EQ(frame, 1518u);
    CHECK(!virtio_net_rx_frame(12 + 1519, frame));
    CHECK(!virtio_net_rx_frame(0, frame));
    CHECK(!virtio_net_rx_frame(2049, frame));
}

void ids_and_bits() {
    CHECK_EQ(kVirtioNetModernDevice, 0x1041);
    CHECK_EQ(kVirtioNetTransitionalDevice, 0x1000);
    CHECK_EQ(kVirtioNetFeatureMac, 1ull << 5);
    CHECK_EQ(kVirtioNetFeatureStatus, 1ull << 16);
    CHECK_EQ(kVirtioNetStatusLinkUp, 1);
}

}

int main() {
    header_layout();
    rx_lengths_are_bounded();
    ids_and_bits();
    return check::finish("test_virtio_net");
}