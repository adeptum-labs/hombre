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

#include "iwn4965_calib.hpp"

namespace {

using namespace hombre;
using namespace hombre::net;
using namespace hombre::net::iwn;

// IWN4965_PHY_CALIB_DIFF_GAIN.
constexpr u8 k4965PhyCalibDiffGain = 7;

// The per-attenuation-group temperature divisors of iwn4965_set_txpower().
constexpr i32 kTdiv[kNattenGroups] = {9, 8, 8, 8, 6};

// The work table defaults of iwn_send_sensitivity().
constexpr u16 kBarker = 190;
constexpr u16 kBarkerMrc = 390;
constexpr u16 kEnergyOfdmThreshold = 62;
constexpr u16 kCckX4Initial = 125;
constexpr u32 kLowFalseAlarmLimit = 100;
constexpr u32 kCckX4IncreaseFloor = 160;
constexpr u32 kCckX4Raised = 161;

// IWN_CALIB_STATE_* and the CCK states of struct iwn_calib_state.
constexpr u8 kCckStateInit = 0;
constexpr u8 kCckStateLofa = 1;
constexpr u8 kCckStateHifa = 2;

constexpr u32 kBeaconSamples = 20;
constexpr i32 kAntennaRssiWindow = 15 * 20;
constexpr i32 kGainDivisor = 30;
constexpr u32 kEnergyFloorRise = 6;

// IEEE80211_DUR_TU: a TU is 1024 microseconds.
constexpr u32 kDurTu = 1024;
constexpr u32 kFalseAlarmWindow = 200;
constexpr u32 kHighFalseAlarmFactor = 50;
constexpr u32 kLowFalseAlarmFactor = 5;

i32 fdivround(i32 value, i32 divisor) {
    return (2 * value / divisor + 1) / 2;
}

i32 interpolate(i32 x, i32 x1, i32 y1, i32 x2, i32 y2) {
    return y1 + fdivround((x - x1) * (y2 - y1), x2 - x1);
}

i32 magnitude(i32 value) {
    return value < 0 ? -value : value;
}

u8 lowest_bit(u8 value) {
    return static_cast<u8>(((value - 1) & value) ^ value);
}

template <typename T, u32 N>
T max_of(const T (&values)[N]) {
    T result = values[0];
    for (u32 i = 1; i < N; ++i) {
        if (values[i] > result) {
            result = values[i];
        }
    }
    return result;
}

template <typename T, u32 N>
T min_of(const T (&values)[N]) {
    T result = values[0];
    for (u32 i = 1; i < N; ++i) {
        if (values[i] < result) {
            result = values[i];
        }
    }
    return result;
}

void increase(u32& value, u32 step, u32 maximum, bool& changed) {
    if (value >= maximum) {
        return;
    }
    value = value < maximum - step ? value + step : maximum;
    changed = true;
}

void decrease(u32& value, u32 step, u32 minimum, bool& changed) {
    if (value <= minimum) {
        return;
    }
    value = value > minimum + step ? value - step : minimum;
    changed = true;
}

}

namespace hombre::net::iwn {

bool set_txpower_4965(const TxPowerInputs& in, TxPower4965& out) {
    out = TxPower4965{};
    if (in.eeprom == nullptr || in.init_info == nullptr) {
        return false;
    }
    const Eeprom& eeprom = *in.eeprom;
    const UcodeInfo& uc = *in.init_info;
    const u8 channel = in.channel;

    out.band = in.five_ghz ? 0 : 1;
    out.chan = channel;

    const u8 maxpwr = in.five_ghz ? eeprom.maxpwr_5ghz : eeprom.maxpwr_2ghz;
    const u8* rf_gain = in.five_ghz ? iwn4965_rf_gain_5ghz : iwn4965_rf_gain_2ghz;
    const u8* dsp_gain = in.five_ghz ? iwn4965_dsp_gain_5ghz : iwn4965_dsp_gain_2ghz;

    i32 vdiff = (uc.volt - static_cast<i32>(eeprom.voltage)) / 7;
    if (vdiff > 0) {
        vdiff *= 2;
    }
    if (magnitude(vdiff) > 2) {
        vdiff = 0;
    }

    u32 grp;
    if (channel <= 20) {
        grp = 4;
    } else if (channel <= 43) {
        grp = 0;
    } else if (channel <= 70) {
        grp = 1;
    } else if (channel <= 124) {
        grp = 2;
    } else {
        grp = 3;
    }

    u32 band = 0;
    while (band < kNbands && (eeprom.bands[band].lo == 0 ||
                              channel < eeprom.bands[band].lo ||
                              channel > eeprom.bands[band].hi)) {
        ++band;
    }
    if (band == kNbands) {
        return false;
    }
    const Eeprom4965ChanSamples* chans = eeprom.bands[band].chans;
    if (chans[0].num == chans[1].num) {
        return false;
    }

    const i32 maxchpwr = static_cast<i32>(eeprom.maxpwr[channel]) * 2;
    for (u32 chain = 0; chain < 2; ++chain) {
        const Eeprom4965ChanSamples& low = chans[0];
        const Eeprom4965ChanSamples& high = chans[1];
        const u8 power = static_cast<u8>(interpolate(
            channel, low.num, low.samples[chain][1].power,
            high.num, high.samples[chain][1].power));
        const u8 gain = static_cast<u8>(interpolate(
            channel, low.num, low.samples[chain][1].gain,
            high.num, high.samples[chain][1].gain));
        const u8 temp = static_cast<u8>(interpolate(
            channel, low.num, low.samples[chain][1].temp,
            high.num, high.samples[chain][1].temp));
        const i32 tdiff = ((in.temperature_c - static_cast<i32>(temp)) * 2) / kTdiv[grp];

        for (u32 ridx = 0; ridx <= kRidxMax; ++ridx) {
            i32 pwr = maxpwr;
            if ((ridx % 8) == 5) {
                pwr -= 15;
            } else if ((ridx % 8) == 6) {
                pwr -= 17;
            } else if ((ridx % 8) == 7) {
                pwr -= 20;
            } else {
                pwr -= 10;
            }
            if (pwr > maxchpwr) {
                pwr = maxchpwr;
            }

            i32 idx = static_cast<i32>(gain) - (pwr - static_cast<i32>(power)) -
                      tdiff - vdiff;
            if (ridx > static_cast<u32>(iwn_mcs2ridx[7])) {
                idx += uc.atten[grp][chain];
            }
            if (in.five_ghz) {
                idx += 9;
            }
            if (ridx == kRidxMax) {
                idx += 5;
            }
            if (idx < 0) {
                idx = 0;
            } else if (idx > static_cast<i32>(kMaxPwrIndex4965)) {
                idx = static_cast<i32>(kMaxPwrIndex4965);
            }
            out.power[ridx].rf_gain[chain] = rf_gain[idx];
            out.power[ridx].dsp_gain[chain] = dsp_gain[idx];
        }
    }
    return true;
}

bool power_calibration_due(i32 last_c, i32 now_c) {
    return magnitude(now_c - last_c) >= 3;
}

i32 get_temperature_4965(const UcodeInfo& info, u32 rawtemp, bool ht40) {
    const i32 r1 = ht40 ? info.temp[0].chan40MHz : info.temp[0].chan20MHz;
    const i32 r2 = ht40 ? info.temp[1].chan40MHz : info.temp[1].chan20MHz;
    const i32 r3 = ht40 ? info.temp[2].chan40MHz : info.temp[2].chan20MHz;

    if (r1 == r3) {
        return 0;
    }
    i32 r4 = static_cast<i32>(rawtemp & 0xFFFFFFu);
    if ((r4 & 0x800000) != 0) {
        r4 -= 0x1000000;
    }
    i32 temp = (259 * (r4 - r2)) / (r3 - r1);
    temp = (temp * 97) / 100 + 8;
    return temp - 273;
}

i32 get_rssi_4965(const RxStat& stat) {
    const Rx4965Phystat& phy = *reinterpret_cast<const Rx4965Phystat*>(stat.phybuf);
    const u32 mask = (phy.antenna >> 4) & kAntAbc;
    const i32 agc = (phy.agc >> 7) & 0x7F;

    i32 rssi = 0;
    if ((mask & kAntA) != 0) {
        rssi = phy.rssi[0] > rssi ? phy.rssi[0] : rssi;
    }
    if ((mask & kAntB) != 0) {
        rssi = phy.rssi[2] > rssi ? phy.rssi[2] : rssi;
    }
    if ((mask & kAntC) != 0) {
        rssi = phy.rssi[4] > rssi ? phy.rssi[4] : rssi;
    }
    return rssi - agc - kRssiToDbm;
}

i32 get_noise(const RxGeneralStats& stats) {
    i32 total = 0;
    i32 antennas = 0;
    for (u32 i = 0; i < 3; ++i) {
        const i32 noise = stats.noise[i] & 0xFF;
        if (noise == 0) {
            continue;
        }
        total += noise;
        ++antennas;
    }
    if (antennas == 0) {
        return -127;
    }
    return total / antennas - 107;
}

Sensitivity::Sensitivity(u8 rxchainmask, u8 txchainmask)
    : txchainmask_(txchainmask), rxchainmask_(rxchainmask), chainmask_(rxchainmask) {}

PhyCalibGain Sensitivity::init(SensitivityCmd& sensitivity) {
    const SensitivityLimits& limits = iwn4965_sensitivity_limits;
    calib_ = CalibState{};
    calib_.cck_state = kCckStateHifa;
    calib_.ofdm_x1 = limits.min_ofdm_x1;
    calib_.ofdm_mrc_x1 = limits.min_ofdm_mrc_x1;
    calib_.ofdm_x4 = limits.min_ofdm_x4;
    calib_.ofdm_mrc_x4 = limits.min_ofdm_mrc_x4;
    calib_.cck_x4 = kCckX4Initial;
    calib_.cck_mrc_x4 = limits.min_cck_mrc_x4;
    calib_.energy_cck = limits.energy_cck;
    chainmask_ = rxchainmask_;
    send_sensitivity(sensitivity);

    PhyCalibGain gains{};
    gains.code = k4965PhyCalibDiffGain;
    return gains;
}

bool Sensitivity::collect(const RxGeneralStats& stats, PhyCalibGain& gains) {
    for (u32 i = 0; i < 3; ++i) {
        calib_.rssi[i] += stats.rssi[i] & 0xFF;
        calib_.noise[i] += stats.noise[i] & 0xFF;
    }
    if (++calib_.nbeacons < kBeaconSamples) {
        return false;
    }

    const u32 best = max_of(calib_.rssi);
    chainmask_ = rxchainmask_;
    for (u32 i = 0; i < 3; ++i) {
        if (best - calib_.rssi[i] > static_cast<u32>(kAntennaRssiWindow)) {
            chainmask_ = static_cast<u8>(chainmask_ & ~(1u << i));
        }
    }
    if ((chainmask_ & txchainmask_) == 0) {
        chainmask_ |= lowest_bit(txchainmask_);
    }
    gains = set_gains();
    calib_.state = kCalibStateRun;
    return true;
}

PhyCalibGain Sensitivity::set_gains() const {
    u32 noise = ~0u;
    for (u32 i = 0; i < 3; ++i) {
        if ((chainmask_ & (1u << i)) != 0 && calib_.noise[i] < noise) {
            noise = calib_.noise[i];
        }
    }

    PhyCalibGain gains{};
    gains.code = k4965PhyCalibDiffGain;
    for (u32 i = 0; i < 3; ++i) {
        if ((chainmask_ & (1u << i)) == 0) {
            continue;
        }
        const i32 delta =
            (static_cast<i32>(noise) - static_cast<i32>(calib_.noise[i])) / kGainDivisor;
        const i32 gain = magnitude(delta);
        gains.gain[i] = static_cast<i8>(gain < 3 ? gain : 3);
        if (delta < 0) {
            gains.gain[i] = static_cast<i8>(gains.gain[i] | (1 << 2));
        }
    }
    return gains;
}

bool Sensitivity::tune(const RxStats& stats, SensitivityCmd& cmd) {
    const u32 rxena = stats.general.load;
    if (rxena == 0) {
        return false;
    }
    const SensitivityLimits& limits = iwn4965_sensitivity_limits;
    bool changed = false;

    u32 fa = stats.ofdm.bad_plcp - calib_.bad_plcp_ofdm;
    fa += stats.ofdm.fa - calib_.fa_ofdm;
    fa *= kFalseAlarmWindow * kDurTu;
    calib_.bad_plcp_ofdm = stats.ofdm.bad_plcp;
    calib_.fa_ofdm = stats.ofdm.fa;
    if (fa > kHighFalseAlarmFactor * rxena) {
        increase(calib_.ofdm_x1, 1, limits.max_ofdm_x1, changed);
        increase(calib_.ofdm_mrc_x1, 1, limits.max_ofdm_mrc_x1, changed);
        increase(calib_.ofdm_x4, 1, limits.max_ofdm_x4, changed);
        increase(calib_.ofdm_mrc_x4, 1, limits.max_ofdm_mrc_x4, changed);
    } else if (fa < kLowFalseAlarmFactor * rxena) {
        decrease(calib_.ofdm_x1, 1, limits.min_ofdm_x1, changed);
        decrease(calib_.ofdm_mrc_x1, 1, limits.min_ofdm_mrc_x1, changed);
        decrease(calib_.ofdm_x4, 1, limits.min_ofdm_x4, changed);
        decrease(calib_.ofdm_mrc_x4, 1, limits.min_ofdm_mrc_x4, changed);
    }

    u8 noise[3];
    for (u32 i = 0; i < 3; ++i) {
        noise[i] = static_cast<u8>((stats.general.noise[i] >> 8) & 0xFF);
    }
    calib_.noise_samples[calib_.cur_noise_sample] = max_of(noise);
    calib_.cur_noise_sample = (calib_.cur_noise_sample + 1) % kNoiseSampleCount;
    const u8 noise_ref = max_of(calib_.noise_samples);

    u32 energy[3];
    for (u32 i = 0; i < 3; ++i) {
        energy[i] = stats.general.energy[i];
    }
    calib_.energy_samples[calib_.cur_energy_sample] = min_of(energy);
    calib_.cur_energy_sample = (calib_.cur_energy_sample + 1) % kEnergySampleCount;
    u32 energy_floor = max_of(calib_.energy_samples);
    energy_floor += kEnergyFloorRise;

    fa = stats.cck.bad_plcp - calib_.bad_plcp_cck;
    fa += stats.cck.fa - calib_.fa_cck;
    fa *= kFalseAlarmWindow * kDurTu;
    calib_.bad_plcp_cck = stats.cck.bad_plcp;
    calib_.fa_cck = stats.cck.fa;
    if (fa > kHighFalseAlarmFactor * rxena) {
        calib_.cck_state = kCckStateHifa;
        calib_.low_fa = 0;
        if (calib_.cck_x4 > kCckX4IncreaseFloor) {
            calib_.noise_ref = noise_ref;
            if (calib_.energy_cck > 2) {
                decrease(calib_.energy_cck, 2, energy_floor, changed);
            }
        }
        if (calib_.cck_x4 < kCckX4IncreaseFloor) {
            calib_.cck_x4 = kCckX4Raised;
            changed = true;
        } else {
            increase(calib_.cck_x4, 3, limits.max_cck_x4, changed);
        }
        increase(calib_.cck_mrc_x4, 3, limits.max_cck_mrc_x4, changed);
    } else if (fa < kLowFalseAlarmFactor * rxena) {
        calib_.cck_state = kCckStateLofa;
        ++calib_.low_fa;
        const i32 noise_rise =
            static_cast<i32>(calib_.noise_ref) - static_cast<i32>(noise_ref);
        if (noise_rise > 2 || calib_.low_fa > kLowFalseAlarmLimit) {
            increase(calib_.energy_cck, 2, limits.min_energy_cck, changed);
            decrease(calib_.cck_x4, 3, limits.min_cck_x4, changed);
            decrease(calib_.cck_mrc_x4, 3, limits.min_cck_mrc_x4, changed);
        }
    } else {
        calib_.low_fa = 0;
        calib_.noise_ref = noise_ref;
        if (calib_.cck_state == kCckStateHifa) {
            decrease(calib_.energy_cck, 8, energy_floor, changed);
        }
        calib_.cck_state = kCckStateInit;
    }

    if (!changed) {
        return false;
    }
    send_sensitivity(cmd);
    return true;
}

void Sensitivity::send_sensitivity(SensitivityCmd& cmd) const {
    const SensitivityLimits& limits = iwn4965_sensitivity_limits;
    cmd = SensitivityCmd{};
    cmd.which = kSensitivityWorktbl;
    cmd.energy_cck = static_cast<u16>(calib_.energy_cck);
    cmd.energy_ofdm = static_cast<u16>(limits.energy_ofdm);
    cmd.corr_ofdm_x1 = static_cast<u16>(calib_.ofdm_x1);
    cmd.corr_ofdm_mrc_x1 = static_cast<u16>(calib_.ofdm_mrc_x1);
    cmd.corr_cck_mrc_x4 = static_cast<u16>(calib_.cck_mrc_x4);
    cmd.corr_ofdm_x4 = static_cast<u16>(calib_.ofdm_x4);
    cmd.corr_ofdm_mrc_x4 = static_cast<u16>(calib_.ofdm_mrc_x4);
    cmd.corr_barker = kBarker;
    cmd.corr_barker_mrc = kBarkerMrc;
    cmd.corr_cck_x4 = static_cast<u16>(calib_.cck_x4);
    cmd.energy_ofdm_th = kEnergyOfdmThreshold;
}

}
