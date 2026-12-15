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
#include "net/iwx_regs.hpp"

#include <cstddef>

using namespace hombre;
using namespace hombre::net::iwx;

namespace {

void context_info_offsets() {
    CHECK_EQ(offsetof(context_info, control), 8u);
    CHECK_EQ(offsetof(context_info, rbd_cfg), 24u);
    CHECK_EQ(offsetof(context_info, hcmd_cfg), 48u);
    CHECK_EQ(offsetof(context_info, dram), 192u);
}

void tfh_tfd_offsets() {
    CHECK_EQ(offsetof(tfh_tfd, tbs), 2u);
}

void tx_cmd_offsets() {
    CHECK_EQ(offsetof(tx_cmd_gen2, hdr), 20u);
}

void rx_mpdu_desc_offsets() {
    CHECK_EQ(offsetof(rx_mpdu_desc, mpdu_len), 0u);
    CHECK_EQ(offsetof(rx_mpdu_desc, mac_flags2), 3u);
    CHECK_EQ(offsetof(rx_mpdu_desc, status), 12u);
    CHECK_EQ(offsetof(rx_mpdu_desc, v1), 20u);
    CHECK_EQ(offsetof(rx_mpdu_desc, v1) + offsetof(rx_mpdu_desc_v1, energy_a), 32u);
    CHECK_EQ(offsetof(rx_mpdu_desc, v1) + offsetof(rx_mpdu_desc_v1, energy_b), 33u);
    CHECK_EQ(offsetof(rx_mpdu_desc, v1) + offsetof(rx_mpdu_desc_v1, channel), 34u);
    CHECK_EQ(offsetof(rx_mpdu_desc, v1) + offsetof(rx_mpdu_desc_v1, gp2_on_air_rise), 36u);
    CHECK_EQ(offsetof(rx_mpdu_desc, v1) + offsetof(rx_mpdu_desc_v1, tsf_on_air_rise0), 40u);
}

void alive_resp_offsets() {
    CHECK_EQ(offsetof(alive_resp_v6, lmac_data), 4u);
    CHECK_EQ(offsetof(alive_resp_v6, umac_data), 100u);
    CHECK_EQ(offsetof(alive_resp_v6, sku_id), 116u);
}

void wide_command_ids() {
    CHECK_EQ(wide_id(1, 0x0d), 0x10du);
}

}

int main() {
    context_info_offsets();
    tfh_tfd_offsets();
    tx_cmd_offsets();
    rx_mpdu_desc_offsets();
    alive_resp_offsets();
    wide_command_ids();
    return check::finish("test_iwx_regs");
}
