/*
 * The Hombre Operating System.
 * Copyright © 2026 Adam Waldenberg and Adeptum AB.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later AND ISC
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

/*
 * Ported from OpenBSD sys/dev/pci/if_iwn.c 1.264, if_iwnreg.h 1.60
 * and if_iwnvar.h 1.42.
 *
 * Copyright (c) 2007-2010 Damien Bergamini <damien.bergamini@free.fr>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

#pragma once

#include "../types.hpp"
#include "iwn4965_eeprom.hpp"
#include "iwn4965_regs.hpp"

namespace hombre::net::iwn {

// The inputs of iwn4965_set_txpower(): the last RXON channel and its band,
// the current temperature, the EEPROM tables and the init firmware's alive.
struct TxPowerInputs {
    u8 channel = 0;
    bool five_ghz = false;
    i32 temperature_c = 0;
    const Eeprom* eeprom = nullptr;
    const UcodeInfo* init_info = nullptr;
};

// iwn4965_set_txpower()
bool set_txpower_4965(const TxPowerInputs& in, TxPower4965& out);
// iwn4965_power_calibration()
bool power_calibration_due(i32 last_c, i32 now_c);
// iwn4965_get_temperature()
i32 get_temperature_4965(const UcodeInfo& info, u32 rawtemp, bool ht40);
// iwn4965_get_rssi()
i32 get_rssi_4965(const RxStat& stat);
// iwn_get_noise()
i32 get_noise(const RxGeneralStats& stats);

// struct iwn_phy_calib_gain.
struct PhyCalibGain {
    u8 code = 0;
    u8 group = 0;
    u8 ngroups = 0;
    u8 isvalid = 0;
    i8 gain[3]{};
    u8 reserved = 0;
} __attribute__((packed));
static_assert(sizeof(PhyCalibGain) == 8);

// IWN_CALIB_STATE_*.
inline constexpr u8 kCalibStateInit = 0;
inline constexpr u8 kCalibStateAssoc = 1;
inline constexpr u8 kCalibStateRun = 2;

// The noise and energy sample windows the calibration state keeps.
inline constexpr u32 kNoiseSampleCount = 20;
inline constexpr u32 kEnergySampleCount = 10;

// The calibration state machine of iwn_init_sensitivity(), iwn_collect_noise(),
// iwn4965_set_gains() and iwn_tune_sensitivity().
class Sensitivity {
public:
    constexpr Sensitivity(u8 rxchainmask, u8 txchainmask)
        : txchainmask_(txchainmask), rxchainmask_(rxchainmask), chainmask_(rxchainmask) {}

    // iwn_init_sensitivity() and iwn4965_init_gains(): resets the state,
    // fills the initial sensitivity command and returns the initial
    // differential gains command. Send the sensitivity command first.
    PhyCalibGain init(SensitivityCmd& sensitivity);
    // iwn_run(): marks the association the calibration waits on.
    void associate() { calib_.state = kCalibStateAssoc; }
    // iwn_collect_noise(): true once after 20 beacons, with the differential
    // gains command the connected antennas call for.
    bool collect(const RxGeneralStats& stats, PhyCalibGain& gains);
    // iwn_tune_sensitivity(): true when the work table changed, with the
    // sensitivity command to send.
    bool tune(const RxStats& stats, SensitivityCmd& cmd);

    // The sensitivity command for the thresholds in force.
    void table(SensitivityCmd& cmd) const { send_sensitivity(cmd); }

    u8 state() const { return calib_.state; }
    u8 chainmask() const { return chainmask_; }

private:
    struct CalibState {
        u8 state = kCalibStateInit;
        u32 nbeacons = 0;
        u32 rssi[3]{};
        u32 noise[3]{};
        u32 ofdm_x1 = 0;
        u32 ofdm_mrc_x1 = 0;
        u32 ofdm_x4 = 0;
        u32 ofdm_mrc_x4 = 0;
        u32 cck_x4 = 0;
        u32 cck_mrc_x4 = 0;
        u32 bad_plcp_ofdm = 0;
        u32 fa_ofdm = 0;
        u32 bad_plcp_cck = 0;
        u32 fa_cck = 0;
        u32 low_fa = 0;
        u8 cck_state = 0;
        u8 noise_samples[kNoiseSampleCount]{};
        u32 cur_noise_sample = 0;
        u8 noise_ref = 0;
        u32 energy_samples[kEnergySampleCount]{};
        u32 cur_energy_sample = 0;
        u32 energy_cck = 0;
    };

    // iwn4965_set_gains() and iwn_send_sensitivity().
    PhyCalibGain set_gains() const;
    void send_sensitivity(SensitivityCmd& cmd) const;

    CalibState calib_{};
    u8 txchainmask_ = 0;
    u8 rxchainmask_ = 0;
    u8 chainmask_ = 0;
};

}
