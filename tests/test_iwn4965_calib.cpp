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
#include "iwn4965_laptop_eeprom.hpp"
#include "net/iwn4965_calib.hpp"
#include "net/iwn4965_eeprom.hpp"
#include "net/iwn4965_regs.hpp"

#include <cstdio>
#include <cstring>

using namespace hombre;
using namespace hombre::net;
using namespace hombre::net::iwn;

namespace {

constexpr u8 kDiffGainCode = 7;

void put_phy(RxStat& stat, u16 antenna, u16 agc, u8 rssi_a, u8 rssi_b, u8 rssi_c) {
    Rx4965Phystat phy{};
    phy.antenna = antenna;
    phy.agc = agc;
    phy.rssi[0] = rssi_a;
    phy.rssi[2] = rssi_b;
    phy.rssi[4] = rssi_c;
    std::memcpy(stat.phybuf, &phy, sizeof phy);
}

void set_sample(Eeprom4965ChanSamples& chans, u32 chain, u8 temp, u8 gain, u8 power) {
    chans.samples[chain][1].temp = temp;
    chans.samples[chain][1].gain = gain;
    chans.samples[chain][1].power = power;
}

Eeprom make_eeprom() {
    Eeprom eeprom{};
    eeprom.voltage = 3500;
    eeprom.maxpwr_2ghz = 30;
    eeprom.maxpwr_5ghz = 20;
    for (u32 channel = 1; channel <= 13; ++channel) {
        eeprom.maxpwr[channel] = 30;
    }
    for (u32 channel = 36; channel <= 64; ++channel) {
        eeprom.maxpwr[channel] = 20;
    }
    eeprom.bands[0].lo = 1;
    eeprom.bands[0].hi = 13;
    eeprom.bands[0].chans[0].num = 1;
    eeprom.bands[0].chans[1].num = 13;
    set_sample(eeprom.bands[0].chans[0], 0, 20, 10, 30);
    set_sample(eeprom.bands[0].chans[0], 1, 22, 11, 31);
    set_sample(eeprom.bands[0].chans[1], 0, 40, 20, 50);
    set_sample(eeprom.bands[0].chans[1], 1, 42, 21, 51);

    eeprom.bands[1].lo = 36;
    eeprom.bands[1].hi = 64;
    eeprom.bands[1].chans[0].num = 36;
    eeprom.bands[1].chans[1].num = 64;
    set_sample(eeprom.bands[1].chans[0], 0, 25, 12, 40);
    set_sample(eeprom.bands[1].chans[0], 1, 25, 13, 41);
    set_sample(eeprom.bands[1].chans[1], 0, 45, 22, 60);
    set_sample(eeprom.bands[1].chans[1], 1, 45, 23, 61);
    return eeprom;
}

UcodeInfo make_ucode_info() {
    UcodeInfo info{};
    info.volt = 3500;
    for (u32 group = 0; group < kNattenGroups; ++group) {
        info.atten[group][0] = static_cast<i32>(group);
        info.atten[group][1] = static_cast<i32>(group + 2);
    }
    return info;
}

TxPowerInputs make_inputs(const Eeprom& eeprom, const UcodeInfo& info, u8 channel) {
    TxPowerInputs in{};
    in.channel = channel;
    in.temperature_c = 25;
    in.eeprom = &eeprom;
    in.init_info = &info;
    return in;
}

bool in_table(const u8* table, u8 value) {
    for (u32 i = 0; i <= kMaxPwrIndex4965; ++i) {
        if (table[i] == value) {
            return true;
        }
    }
    return false;
}

void check_power_table(const TxPower4965& out, const u8* rf, const u8* dsp) {
    for (u32 ridx = 0; ridx <= kRidxMax; ++ridx) {
        for (u32 chain = 0; chain < 2; ++chain) {
            CHECK(in_table(rf, out.power[ridx].rf_gain[chain]));
            CHECK(in_table(dsp, out.power[ridx].dsp_gain[chain]));
        }
    }
}

void reads_rssi_from_antennas() {
    RxStat stat{};
    const u16 agc = static_cast<u16>(10 << 7);

    put_phy(stat, static_cast<u16>(kAntA << 4), agc, 60, 70, 50);
    CHECK_EQ(get_rssi_4965(stat), 6);
    put_phy(stat, static_cast<u16>(kAntB << 4), agc, 60, 70, 50);
    CHECK_EQ(get_rssi_4965(stat), 16);
    put_phy(stat, static_cast<u16>(kAntC << 4), agc, 60, 70, 50);
    CHECK_EQ(get_rssi_4965(stat), -4);
    put_phy(stat, static_cast<u16>(kAntAbc << 4), agc, 60, 70, 50);
    CHECK_EQ(get_rssi_4965(stat), 16);
    put_phy(stat, static_cast<u16>(kAntAbc << 4), 0, 60, 70, 50);
    CHECK_EQ(get_rssi_4965(stat), 26);
    put_phy(stat, 0, 0, 60, 70, 50);
    CHECK_EQ(get_rssi_4965(stat), -44);
}

void reads_temperature_from_raw() {
    UcodeInfo flat{};
    flat.temp[0].chan20MHz = 5;
    flat.temp[1].chan20MHz = 8;
    flat.temp[2].chan20MHz = 5;
    flat.temp[0].chan40MHz = 0;
    flat.temp[1].chan40MHz = 0;
    flat.temp[2].chan40MHz = 2;
    CHECK_EQ(get_temperature_4965(flat, 0x123456, false), 0);
    CHECK_EQ(get_temperature_4965(flat, 0xFFFFFF, false), 0);

    // The 23-bit R4 of 0xFFFFFF is -1, not 16777215.
    CHECK_EQ(get_temperature_4965(flat, 0xFFFFFF, true), -390);
    CHECK_EQ(get_temperature_4965(flat, 1, true), -140);

    UcodeInfo positive{};
    positive.temp[2].chan20MHz = 0x100000;
    CHECK_EQ(get_temperature_4965(positive, 0x7FFFF, false), -140);
}

void compares_calibration_temperature() {
    CHECK(!power_calibration_due(25, 25));
    CHECK(!power_calibration_due(25, 27));
    CHECK(!power_calibration_due(27, 25));
    CHECK(power_calibration_due(25, 28));
    CHECK(power_calibration_due(28, 25));
    CHECK(power_calibration_due(-10, -13));
    CHECK(!power_calibration_due(-10, -12));
}

void averages_noise() {
    RxGeneralStats stats{};
    CHECK_EQ(get_noise(stats), -127);
    stats.noise[0] = 52;
    stats.noise[1] = 54;
    CHECK_EQ(get_noise(stats), -54);
    stats.noise[2] = 0x100 | 50;
    CHECK_EQ(get_noise(stats), -55);
}

void txpower_stays_in_tables() {
    const Eeprom eeprom = make_eeprom();
    const UcodeInfo info = make_ucode_info();
    const u8 channels[] = {1, 6, 11, 13};
    for (u8 channel : channels) {
        TxPowerInputs in = make_inputs(eeprom, info, channel);
        TxPower4965 out{};
        CHECK(set_txpower_4965(in, out));
        CHECK_EQ(out.band, static_cast<u8>(1));
        CHECK_EQ(out.chan, channel);
        check_power_table(out, iwn4965_rf_gain_2ghz, iwn4965_dsp_gain_2ghz);
    }

    TxPowerInputs in = make_inputs(eeprom, info, 36);
    in.five_ghz = true;
    TxPower4965 out{};
    CHECK(set_txpower_4965(in, out));
    CHECK_EQ(out.band, static_cast<u8>(0));
    check_power_table(out, iwn4965_rf_gain_5ghz, iwn4965_dsp_gain_5ghz);
}

void txpower_clamps_at_temperature_extremes() {
    const Eeprom eeprom = make_eeprom();
    const UcodeInfo info = make_ucode_info();
    const i32 temperatures[] = {-100, 25, 60, 200};
    for (i32 temperature : temperatures) {
        TxPowerInputs in = make_inputs(eeprom, info, 6);
        in.temperature_c = temperature;
        TxPower4965 out{};
        CHECK(set_txpower_4965(in, out));
        check_power_table(out, iwn4965_rf_gain_2ghz, iwn4965_dsp_gain_2ghz);
    }
}

void txpower_refuses_bad_inputs() {
    Eeprom eeprom = make_eeprom();
    const UcodeInfo info = make_ucode_info();
    TxPower4965 out{};

    TxPowerInputs in = make_inputs(eeprom, info, 0);
    CHECK(!set_txpower_4965(in, out));
    in.channel = 14;
    CHECK(!set_txpower_4965(in, out));
    in.channel = 200;
    CHECK(!set_txpower_4965(in, out));

    in.channel = 6;
    in.eeprom = nullptr;
    CHECK(!set_txpower_4965(in, out));
    in.eeprom = &eeprom;
    in.init_info = nullptr;
    CHECK(!set_txpower_4965(in, out));

    in.init_info = &info;
    eeprom.bands[0].chans[1].num = eeprom.bands[0].chans[0].num;
    CHECK(!set_txpower_4965(in, out));
}

// Golden vectors. The expected bytes and temperatures were computed by
// compiling iwn4965_set_txpower() and iwn4965_get_temperature() from
// OpenBSD's if_iwn.c 1.264 for the host, with the driver's own gain
// tables and a minimal softc holding make_eeprom(), make_ucode_info() and
// the temperature, and capturing the IWN_CMD_TXPOWER buffer it sends.
struct TxPowerGolden {
    u8 channel;
    bool five_ghz;
    i32 temperature_c;
    i32 volt;
    const char* hex;   // the 136-byte struct iwn4965_cmd_txpower
};

constexpr TxPowerGolden kTxPowerGolden[] = {
    {1, false, 25, 3500,
     "010001003938686e3938686e3938686e3938686e3938686e37376e62373662683635"
     "62683938686e3938686e3938686e3938686e3938686e3635686235346e6834336e68"
     "3836626e3836626e3836626e3836626e3836626e3635686235346e6834336e683836"
     "626e3836626e3836626e3836626e3836626e3635686235346e6834336e6836356862"},
    {6, false, 60, 3500,
     "010006003837686e3837686e3837686e3837686e3837686e36366e62363562683534"
     "62683837686e3837686e3837686e3837686e3837686e3534686234336e6833326e68"
     "3735626e3735626e3735626e3735626e3735626e3534686234336e6833326e683735"
     "626e3735626e3735626e3735626e3735626e3534686234336e6833326e6835346862"},
    {11, false, 25, 3500,
     "01000b000605686e0605686e0605686e0605686e0605686e04046e62040362680302"
     "62680605686e0605686e0605686e0605686e0605686e0302686202016e6801006e68"
     "0503626e0503626e0503626e0503626e0503626e0302686202016e6801006e680503"
     "626e0503626e0503626e0503626e0503626e0302686202016e6801006e6803026862"},
    {13, false, 60, 3500,
     "01000d0031306268313062683130626831306268313062680605686e05056e620404"
     "6e6231306268313062683130626831306268313062680503626e0403686203026862"
     "06056e6806056e6806056e6806056e6806056e680503626e04036862030268620605"
     "6e6806056e6806056e6806056e6806056e680503626e04036862030268620503626e"},
    {36, true, 25, 3500,
     "000024002524686e2524686e2524686e2524686e2524686e23236e62231862681817"
     "62682524686e2524686e2524686e2524686e2524686e23186e682317626e1816626e"
     "252468622524686225246862252468622524686223186e682317626e1816626e2524"
     "68622524686225246862252468622524686223186e682317626e1816626e23186e68"},
    {6, false, -40, 3500,
     "0100060004036e6e04036e6e04036e6e04036e6e04036e6e03026262020168680100"
     "686804036e6e04036e6e04036e6e04036e6e04036e6e01006e62010062600000625d"
     "0301686e0301686e0301686e0301686e0301686e01006e62010062600000625d0301"
     "686e0301686e0301686e0301686e0301686e01006e62010062600000625d01006e62"},
    {6, false, 125, 3500,
     "010006003f3e6e6e3f3e6e6e3f3e6e6e3f3e6e6e3f3e6e6e3e3d62623d3c68683c3b"
     "68683f3e6e6e3f3e6e6e3f3e6e6e3f3e6e6e3f3e6e6e3c3b6e623c3a62683b396268"
     "3e3c686e3e3c686e3e3c686e3e3c686e3e3c686e3c3b6e623c3a62683b3962683e3c"
     "686e3e3c686e3e3c686e3e3c686e3e3c686e3c3b6e623c3a62683b3962683c3b6e62"},
    {6, false, 25, 3500 - 14,
     "0100060034336268343362683433626834336268343362683231686e31316e623030"
     "6e6234336268343362683433626834336268343362683106626e3006686206056862"
     "32316e6832316e6832316e6832316e6832316e683106626e30066862060568623231"
     "6e6832316e6832316e6832316e6832316e683106626e30066862060568623106626e"},
};

struct TemperatureGolden {
    u32 rawtemp;
    bool ht40;
    i32 celsius;
};

constexpr TemperatureGolden kTemperatureGolden[] = {
    {0x000010CC, false, 23},   {0x000010CC, true, -14},  {0x000012C0, false, 86},
    {0x000012C0, true, 42},    {0xFFFFF000, false, -1030}, {0x00FFFC18, true, -618},
    {0x12000FA0, false, -14},
};

// The laptop card's own vectors, made the same way from the image in
// iwn4965_laptop_eeprom.hpp, read by OpenBSD's iwn4965_read_eeprom(), and
// the init firmware's alive as that card reported it: volt 6 and the
// temperature references 730, 14464 and -12948. Its attenuations were not
// logged and are zero here; they move only the MIMO rates.
struct LaptopGolden {
    u8 channel;
    i32 temperature_c;
    const char* hex;
};

constexpr LaptopGolden kLaptopTxPower[] = {
    {1, 21,
     "0100010035346e6e35346e6e35346e6e35346e6e35346e6e3534686834336e6e3332"
     "6e6e35346e6e35346e6e35346e6e35346e6e35346e6e3534686834336e6e33326e6e"
     "35346e6e35346e6e35346e6e35346e6e35346e6e3534686834336e6e33326e6e3534"
     "6e6e35346e6e35346e6e35346e6e35346e6e3534686834336e6e33326e6e34336262"},
    {6, 49,
     "0100060038376e6e38376e6e38376e6e38376e6e38376e6e3837686837366e6e3635"
     "6e6e38376e6e38376e6e38376e6e38376e6e38376e6e3837686837366e6e36356e6e"
     "38376e6e38376e6e38376e6e38376e6e38376e6e3837686837366e6e36356e6e3837"
     "6e6e38376e6e38376e6e38376e6e38376e6e3837686837366e6e36356e6e37366262"},
    {11, 42,
     "01000b0037366e6e37366e6e37366e6e37366e6e37366e6e3736686836356e6e3534"
     "6e6e37366e6e37366e6e37366e6e37366e6e37366e6e3736686836356e6e35346e6e"
     "37366e6e37366e6e37366e6e37366e6e37366e6e3736686836356e6e35346e6e3736"
     "6e6e37366e6e37366e6e37366e6e37366e6e3736686836356e6e35346e6e36356262"},
    {11, 55,
     "01000b00393862623938626239386262393862623938626238376e6e383762623736"
     "6262393862623938626239386262393862623938626238376e6e3837626237366262"
     "393862623938626239386262393862623938626238376e6e38376262373662623938"
     "62623938626239386262393862623938626238376e6e383762623736626237366868"},
    {13, 30,
     "01000d00363568683635686836356868363568683635686836356262353468683433"
     "68683635686836356868363568683635686836356868363562623534686834336868"
     "36356868363568683635686836356868363568683635626235346868343368683635"
     "68683635686836356868363568683635686836356262353468683433686834336e6e"},
};

UcodeInfo laptop_ucode_info() {
    UcodeInfo info{};
    info.volt = 6;
    info.temp[0].chan20MHz = 730;
    info.temp[1].chan20MHz = 14464;
    info.temp[2].chan20MHz = -12948;
    info.temp[3].chan20MHz = -1120;
    return info;
}

u8 hex_byte(const char* at) {
    auto nibble = [](char c) -> u8 {
        return static_cast<u8>(c <= '9' ? c - '0' : c - 'a' + 10);
    };
    return static_cast<u8>((nibble(at[0]) << 4) | nibble(at[1]));
}

void txpower_matches_golden_vectors() {
    const Eeprom eeprom = make_eeprom();
    for (const TxPowerGolden& golden : kTxPowerGolden) {
        CHECK_EQ(std::strlen(golden.hex), 2 * sizeof(TxPower4965));
        UcodeInfo info = make_ucode_info();
        info.volt = golden.volt;
        TxPowerInputs in = make_inputs(eeprom, info, golden.channel);
        in.five_ghz = golden.five_ghz;
        in.temperature_c = golden.temperature_c;
        TxPower4965 out{};
        CHECK(set_txpower_4965(in, out));
        const u8* bytes = reinterpret_cast<const u8*>(&out);
        for (u32 i = 0; i < sizeof out; ++i) {
            if (bytes[i] != hex_byte(golden.hex + 2 * i)) {
                std::fprintf(stderr, "channel %u at %d C: byte %u\n", golden.channel,
                             golden.temperature_c, i);
            }
            CHECK_EQ(bytes[i], hex_byte(golden.hex + 2 * i));
        }
    }
}

void temperature_matches_golden_vectors() {
    UcodeInfo info{};
    info.temp[0].chan20MHz = 1000;
    info.temp[1].chan20MHz = 2000;
    info.temp[2].chan20MHz = 3000;
    info.temp[0].chan40MHz = 1100;
    info.temp[1].chan40MHz = 2100;
    info.temp[2].chan40MHz = 3300;
    for (const TemperatureGolden& golden : kTemperatureGolden) {
        CHECK_EQ(get_temperature_4965(info, golden.rawtemp, golden.ht40), golden.celsius);
    }
}

void txpower_matches_the_laptop() {
    u16 words[kEepromWords];
    laptop::fill_words(words);
    Eeprom eeprom;
    CHECK(parse_eeprom(words, kEepromWords, false, eeprom));
    const UcodeInfo info = laptop_ucode_info();
    for (const LaptopGolden& golden : kLaptopTxPower) {
        CHECK_EQ(std::strlen(golden.hex), 2 * sizeof(TxPower4965));
        TxPowerInputs in = make_inputs(eeprom, info, golden.channel);
        in.temperature_c = golden.temperature_c;
        TxPower4965 out{};
        CHECK(set_txpower_4965(in, out));
        const u8* bytes = reinterpret_cast<const u8*>(&out);
        for (u32 i = 0; i < sizeof out; ++i) {
            if (bytes[i] != hex_byte(golden.hex + 2 * i)) {
                std::fprintf(stderr, "laptop channel %u at %d C: byte %u\n", golden.channel,
                             golden.temperature_c, i);
            }
            CHECK_EQ(bytes[i], hex_byte(golden.hex + 2 * i));
        }
    }
}

// The laptop's init alive gave 21 C, as its log shows, from the raw
// temperature it carries; the other two are colder raw values.
void temperature_matches_the_laptop() {
    const UcodeInfo info = laptop_ucode_info();
    CHECK_EQ(get_temperature_4965(info, static_cast<u32>(info.temp[3].chan20MHz), false), 21);
    CHECK_EQ(get_temperature_4965(info, static_cast<u32>(-1500), false), 27);
    CHECK_EQ(get_temperature_4965(info, static_cast<u32>(-1900), false), 34);
}

void sensitivity_collects_gains() {
    Sensitivity sens(static_cast<u8>(kAntAbc), static_cast<u8>(kAntAb));
    SensitivityCmd table{};
    const PhyCalibGain initial = sens.init(table);
    CHECK_EQ(initial.code, kDiffGainCode);
    CHECK_EQ(initial.gain[0], static_cast<i8>(0));
    CHECK_EQ(table.which, kSensitivityWorktbl);
    CHECK_EQ(table.corr_ofdm_x1, static_cast<u16>(105));
    CHECK_EQ(table.corr_ofdm_mrc_x1, static_cast<u16>(220));
    CHECK_EQ(table.corr_ofdm_x4, static_cast<u16>(85));
    CHECK_EQ(table.corr_ofdm_mrc_x4, static_cast<u16>(170));
    CHECK_EQ(table.corr_cck_x4, static_cast<u16>(125));
    CHECK_EQ(table.corr_cck_mrc_x4, static_cast<u16>(200));
    CHECK_EQ(table.energy_cck, static_cast<u16>(100));
    CHECK_EQ(table.energy_ofdm, static_cast<u16>(100));
    CHECK_EQ(table.energy_ofdm_th, static_cast<u16>(62));
    CHECK_EQ(sens.state(), kCalibStateInit);
    CHECK_EQ(sens.chainmask(), static_cast<u8>(kAntAbc));
    sens.associate();
    CHECK_EQ(sens.state(), kCalibStateAssoc);

    RxGeneralStats stats{};
    stats.rssi[0] = 100;
    stats.rssi[1] = 90;
    stats.rssi[2] = 80;
    stats.noise[0] = 30;
    stats.noise[1] = 20;
    stats.noise[2] = 40;

    PhyCalibGain gains{};
    for (u32 i = 0; i < 19; ++i) {
        CHECK(!sens.collect(stats, gains));
    }
    CHECK_EQ(sens.state(), kCalibStateAssoc);
    CHECK(sens.collect(stats, gains));
    CHECK_EQ(sens.state(), kCalibStateRun);
    CHECK_EQ(gains.code, kDiffGainCode);
    CHECK_EQ(sens.chainmask(), static_cast<u8>(kAntAb));
    CHECK_EQ(gains.gain[0], static_cast<i8>(7));
    CHECK_EQ(gains.gain[1], static_cast<i8>(0));
    CHECK_EQ(gains.gain[2], static_cast<i8>(0));
}

void sensitivity_keeps_a_transmit_antenna() {
    Sensitivity sens(static_cast<u8>(kAntC), static_cast<u8>(kAntB));
    SensitivityCmd table{};
    sens.init(table);
    RxGeneralStats stats{};
    stats.rssi[0] = 200;
    stats.rssi[1] = 200;
    stats.rssi[2] = 10;

    PhyCalibGain gains{};
    for (u32 i = 0; i < kNoiseSampleCount; ++i) {
        sens.collect(stats, gains);
    }
    CHECK_EQ(sens.chainmask(), static_cast<u8>(kAntB));
    CHECK_EQ(sens.state(), kCalibStateRun);
}

void sensitivity_tunes_the_work_table() {
    Sensitivity sens(static_cast<u8>(kAntAbc), static_cast<u8>(kAntAb));
    SensitivityCmd table{};
    sens.init(table);
    RxStats stats{};
    SensitivityCmd cmd{};
    CHECK(!sens.tune(stats, cmd));

    stats.general.load = 100;
    CHECK(!sens.tune(stats, cmd));

    stats.general.load = 1;
    stats.ofdm.bad_plcp = 1000;
    stats.cck.bad_plcp = 1000;
    CHECK(sens.tune(stats, cmd));
    CHECK_EQ(cmd.which, kSensitivityWorktbl);
    CHECK_EQ(cmd.corr_ofdm_x1, static_cast<u16>(106));
    CHECK_EQ(cmd.corr_ofdm_mrc_x1, static_cast<u16>(221));
    CHECK_EQ(cmd.corr_ofdm_x4, static_cast<u16>(86));
    CHECK_EQ(cmd.corr_ofdm_mrc_x4, static_cast<u16>(171));
    CHECK_EQ(cmd.corr_cck_x4, static_cast<u16>(161));
    CHECK_EQ(cmd.corr_cck_mrc_x4, static_cast<u16>(203));
    CHECK_EQ(cmd.energy_cck, static_cast<u16>(100));
    CHECK_EQ(cmd.energy_ofdm, static_cast<u16>(100));
    CHECK_EQ(cmd.corr_barker, static_cast<u16>(190));
    CHECK_EQ(cmd.corr_barker_mrc, static_cast<u16>(390));
    CHECK_EQ(cmd.energy_ofdm_th, static_cast<u16>(62));

    SensitivityCmd now{};
    sens.table(now);
    CHECK(std::memcmp(&now, &cmd, sizeof cmd) == 0);
}

}

int main() {
    reads_rssi_from_antennas();
    reads_temperature_from_raw();
    compares_calibration_temperature();
    averages_noise();
    txpower_stays_in_tables();
    txpower_clamps_at_temperature_extremes();
    txpower_refuses_bad_inputs();
    txpower_matches_golden_vectors();
    temperature_matches_golden_vectors();
    txpower_matches_the_laptop();
    temperature_matches_the_laptop();
    sensitivity_collects_gains();
    sensitivity_keeps_a_transmit_antenna();
    sensitivity_tunes_the_work_table();
    return check::finish("test_iwn4965_calib");
}
