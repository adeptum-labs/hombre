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

#include "net_types.hpp"

namespace hombre::net::mii {

inline constexpr u16 kBmcr = 0x00;
inline constexpr u16 kBmsr = 0x01;
inline constexpr u16 kPhyId1 = 0x02;
inline constexpr u16 kPhyId2 = 0x03;
inline constexpr u16 kAdvertise = 0x04;
inline constexpr u16 kLpa = 0x05;
inline constexpr u16 kCtrl1000 = 0x09;
inline constexpr u16 kStat1000 = 0x0A;

inline constexpr u16 kBmcrReset = 0x8000;
inline constexpr u16 kBmcrAnEnable = 0x1000;
inline constexpr u16 kBmcrAnRestart = 0x0200;
inline constexpr u16 kBmsrLinkUp = 0x0004;
inline constexpr u16 kBmsrAnComplete = 0x0020;

inline constexpr u16 kAdvCsma = 0x0001;
inline constexpr u16 kAdv10Half = 0x0020;
inline constexpr u16 kAdv10Full = 0x0040;
inline constexpr u16 kAdv100Half = 0x0080;
inline constexpr u16 kAdv100Full = 0x0100;
inline constexpr u16 kCtrl1000Half = 0x0100;
inline constexpr u16 kCtrl1000Full = 0x0200;
inline constexpr u16 kStat1000Half = 0x0400;
inline constexpr u16 kStat1000Full = 0x0800;

inline constexpr u16 advertise_all() {
    return kAdvCsma | kAdv10Half | kAdv10Full | kAdv100Half | kAdv100Full;
}

inline constexpr LinkStatus resolve(u16 bmsr, u16 advertise, u16 lpa, u16 ctrl1000,
                                    u16 stat1000) {
    if ((bmsr & kBmsrLinkUp) == 0 || (bmsr & kBmsrAnComplete) == 0) return {};
    const u16 common = advertise & lpa;
    if ((ctrl1000 & kCtrl1000Full) != 0 && (stat1000 & kStat1000Full) != 0)
        return {true, 1000, true};
    if ((ctrl1000 & kCtrl1000Half) != 0 && (stat1000 & kStat1000Half) != 0)
        return {true, 1000, false};
    if ((common & kAdv100Full) != 0) return {true, 100, true};
    if ((common & kAdv100Half) != 0) return {true, 100, false};
    if ((common & kAdv10Full) != 0) return {true, 10, true};
    return {true, 10, false};  // 10 half, and the floor when nothing is common
}

}
