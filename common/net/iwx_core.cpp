/*
 * The Hombre Operating System.
 * Copyright © 2026 Adam Waldenberg and Adeptum AB.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later AND ISC AND BSD-3-Clause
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
 * Ported from OpenBSD sys/dev/pci/if_iwx.c 1.230, if_iwxreg.h 1.75 and
 * if_iwxvar.h 1.50.
 *
 * Copyright (c) 2014, 2016 genua gmbh <info@genua.de>
 *   Author: Stefan Sperling <stsp@openbsd.org>
 * Copyright (c) 2014 Fixup Software Ltd.
 * Copyright (c) 2017, 2019, 2020 Stefan Sperling <stsp@openbsd.org>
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
 *
 * Based on BSD-licensed source modules in the Linux iwlwifi driver,
 * which were used as the reference documentation for this implementation.
 *
 ******************************************************************************
 *
 * This file is provided under a dual BSD/GPLv2 license.  When using or
 * redistributing this file, you may do so under either license.
 *
 * GPL LICENSE SUMMARY
 *
 * Copyright(c) 2017 Intel Deutschland GmbH
 * Copyright(c) 2018 - 2019 Intel Corporation
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of version 2 of the GNU General Public License as
 * published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * BSD LICENSE
 *
 * Copyright(c) 2017 Intel Deutschland GmbH
 * Copyright(c) 2018 - 2019 Intel Corporation
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 *
 *  * Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 *  * Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in
 *    the documentation and/or other materials provided with the
 *    distribution.
 *  * Neither the name Intel Corporation nor the names of its
 *    contributors may be used to endorse or promote products derived
 *    from this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 * "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
 * A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
 * OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 * LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 *
 *****************************************************************************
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

#include "iwx_core.hpp"

#include "iwx_core_detail.hpp"

#include <cstring>

namespace hombre::net::iwx {

namespace {

constexpr u32 kSpinChunkUs = 50;
constexpr u32 kSpinStepUs = 10;
constexpr u32 kClockUs = 25000;
constexpr u32 kNicLockUs = 150000;
constexpr u32 kMasterUs = 100;
constexpr u32 kPcieDeviceControl2Ltr = 1u << 10;
constexpr u32 kMaxRxDmaTries = 1000;

}

const char* step_name(Step step) {
    switch (step) {
    case Step::Idle: return "Idle";
    case Step::SwitchedOff: return "SwitchedOff";
    case Step::Restart: return "Restart";
    case Step::Prepare: return "Prepare";
    case Step::PersistenceBit: return "PersistenceBit";
    case Step::SwReset: return "SwReset";
    case Step::ApmInit: return "ApmInit";
    case Step::ClockWait: return "ClockWait";
    case Step::MsiMode: return "MsiMode";
    case Step::RfKillCheck: return "RfKillCheck";
    case Step::CopySections: return "CopySections";
    case Step::NicInit: return "NicInit";
    case Step::ContextInfo: return "ContextInfo";
    case Step::WaitAlive: return "WaitAlive";
    case Step::FillRx: return "FillRx";
    case Step::WaitAliveNotif: return "WaitAliveNotif";
    case Step::PostAlive: return "PostAlive";
    case Step::InitConfig: return "InitConfig";
    case Step::WaitInitComplete: return "WaitInitComplete";
    case Step::NvmGetInfo: return "NvmGetInfo";
    case Step::Runtime: return "Runtime";
    case Step::Ready: return "Ready";
    case Step::Failed: return "Failed";
    }
    return "?";
}

void Core::log(const char* text) {
    if (bus_.log != nullptr) {
        bus_.log(bus_.ctx, text);
    }
}

u32 Core::read(u32 reg) {
    return bus_.read32(bus_.ctx, reg);
}

void Core::write(u32 reg, u32 value) {
    bus_.write32(bus_.ctx, reg, value);
}

void Core::set_bits(u32 reg, u32 bits) {
    write(reg, read(reg) | bits);
}

void Core::clear_bits(u32 reg, u32 bits) {
    write(reg, read(reg) & ~bits);
}

void Core::compiler_barrier() {
    asm volatile("" ::: "memory");
}

void Core::doorbell_write(u32 reg, u32 value) {
    compiler_barrier();
    write(reg, value);
}

u32 Core::read_prph(u32 addr) {
    write(kHbusTargPrphRaddr, (addr & 0x000fffffu) | (3u << 24));
    compiler_barrier();
    return read(kHbusTargPrphRdat);
}

void Core::write_prph(u32 addr, u32 value) {
    compiler_barrier();
    write(kHbusTargPrphWaddr, (addr & 0x000fffffu) | (3u << 24));
    compiler_barrier();
    write(kHbusTargPrphWdat, value);
}

u32 Core::read_mem(u32 addr) {
    write(kHbusTargMemRaddr, addr);
    compiler_barrier();
    return read(kHbusTargMemRdat);
}

void Core::write_mem32(u32 addr, u32 value) {
    write(kHbusTargMemWaddr, addr);
    compiler_barrier();
    write(kHbusTargMemWdat, value);
}

u64 Core::now_us() {
    return bus_.now_us != nullptr ? bus_.now_us(bus_.ctx) : 0;
}

void Core::wait_us(u32 us) {
    if (bus_.spin_us == nullptr) {
        return;
    }
    while (us > 0) {
        const u32 chunk = us > kSpinChunkUs ? kSpinChunkUs : us;
        bus_.spin_us(bus_.ctx, chunk);
        us -= chunk;
    }
}

bool Core::wait_bit(u32 reg, u32 bits, u32 mask, u64 timeout_us) {
    u64 timeout = timeout_us;
    for (;;) {
        if ((read(reg) & mask) == (bits & mask)) {
            return true;
        }
        if (timeout < kSpinStepUs) {
            return false;
        }
        timeout -= kSpinStepUs;
        wait_us(kSpinStepUs);
    }
}

bool Core::quick_bit(u32 reg, u32 bits, u32 mask) {
    return wait_bit(reg, bits, mask, kSpinChunkUs);
}

void Core::apm_config() {
    set_bits(kCsrGioReg, kCsrGioRegValL0sDisabled);
    ltr_enabled_ = (pci_.device_control2 & kPcieDeviceControl2Ltr) != 0;
}

bool Core::set_hw_ready_sync() {
    set_bits(kCsrHwIfConfigReg, kCsrHwIfConfigRegBitNicReady);
    if (wait_bit(kCsrHwIfConfigReg, kCsrHwIfConfigRegBitNicReady,
                 kCsrHwIfConfigRegBitNicReady, 50)) {
        set_bits(kCsrMboxSetReg, kCsrMboxSetRegOsAlive);
        return true;
    }
    return false;
}

bool Core::prepare_sync() {
    if (set_hw_ready_sync()) {
        return true;
    }
    set_bits(kCsrDbgLinkPwrMgmtReg, kCsrResetLinkPwrMgmtDisabled);
    wait_us(kPrepareDelayUs);
    u32 elapsed = 0;
    for (u32 tries = 0; tries < kPrepareAttempts; ++tries) {
        set_bits(kCsrHwIfConfigReg, kCsrHwIfConfigRegPrepare);
        do {
            if (set_hw_ready_sync()) {
                return true;
            }
            wait_us(200);
            elapsed += 200;
        } while (elapsed < kPrepareAttemptUs);
        wait_us(kPrepareRetryDelayUs);
    }
    return false;
}

bool Core::clock_ready_sync() {
    return wait_bit(kCsrGpCntrl, kCsrGpCntrlRegFlagMacClockReady,
                    kCsrGpCntrlRegFlagMacClockReady, kClockUs);
}

bool Core::apm_init_sync() {
    set_bits(kCsrGioChickenBits, kCsrGioChickenBitsRegBitL1aNoL0sRx);
    set_bits(kCsrDbgHpetMemReg, kCsrDbgHpetMemRegVal);
    set_bits(kCsrHwIfConfigReg, kCsrHwIfConfigRegBitHapWakeL1a);
    apm_config();
    set_bits(kCsrGpCntrl, kCsrGpCntrlRegFlagInitDone);
    return clock_ready_sync();
}

bool Core::nic_lock_sync() {
    if (nic_locked_) {
        return true;
    }
    set_bits(kCsrGpCntrl, kCsrGpCntrlRegFlagMacAccessReq);
    wait_us(2);
    if (wait_bit(kCsrGpCntrl, kCsrGpCntrlRegValMacAccessEn,
                 kCsrGpCntrlRegFlagMacClockReady |
                     kCsrGpCntrlRegFlagGoingToSleep,
                 kNicLockUs)) {
        nic_locked_ = true;
        return true;
    }
    return false;
}

bool Core::nic_lock_quick() {
    if (nic_locked_) {
        return true;
    }
    set_bits(kCsrGpCntrl, kCsrGpCntrlRegFlagMacAccessReq);
    wait_us(2);
    if (quick_bit(kCsrGpCntrl, kCsrGpCntrlRegValMacAccessEn,
                  kCsrGpCntrlRegFlagMacClockReady |
                      kCsrGpCntrlRegFlagGoingToSleep)) {
        nic_locked_ = true;
        return true;
    }
    return false;
}

void Core::nic_unlock() {
    if (!nic_locked_) {
        return;
    }
    clear_bits(kCsrGpCntrl, kCsrGpCntrlRegFlagMacAccessReq);
    nic_locked_ = false;
}

bool Core::read_csr_mac() {
    const u32 strap0 = read(kCsrMacAddr0Strap);
    const u32 strap1 = read(kCsrMacAddr1Strap);
    u8 found[6]{};
    if (mac_from_csr(strap0, strap1, 0, 0, found)) {
        std::memcpy(mac_, found, sizeof mac_);
        mac_known_ = true;
        return true;
    }
    const u32 otp0 = read(kCsrMacAddr0Otp);
    const u32 otp1 = read(kCsrMacAddr1Otp);
    if (mac_from_csr(0, 0, otp0, otp1, found)) {
        std::memcpy(mac_, found, sizeof mac_);
        mac_known_ = true;
        return true;
    }
    return false;
}

void Core::fill_radio_channels() {
    channel_count_ = allowed_channels(nvm_, channels_);
}

bool Core::attach(const Bus& bus, const PciFacts& pci, DmaBlock rings) {
    bus_ = bus;
    pci_ = pci;
    rings_ = rings;
    layout_ = ring_layout();
    attached_ = false;
    have_firmware_ = false;
    mac_known_ = false;
    nic_locked_ = false;
    quiesced_ = false;
    restart_count_ = 0;
    state_ = wifi::RadioState::Failed;
    step_ = Step::Idle;
    if (bus_.read32 == nullptr || bus_.write32 == nullptr) {
        return false;
    }
    const u64 ring_bytes = static_cast<u64>(layout_.pages) * kPageBytes;
    const bool valid = rings_.virt != nullptr && rings_.bytes >= ring_bytes &&
                       (rings_.phys % kPageBytes) == 0 &&
                       rings_.phys <= kBelow4GiB &&
                       ring_bytes <= kBelow4GiB - rings_.phys;
    if (!valid) {
        log("iwx: ring block invalid or crosses 4 GiB");
        return false;
    }
    std::memset(rings_.virt, 0, static_cast<usize>(ring_bytes));
    write(kCsrIntMask, 0);
    write(kCsrInt, 0xffffffffu);
    write(kCsrFhIntStatus, 0xffffffffu);
    hw_rev_ = read(kCsrHwRev);
    if (hw_rev_ == 0xffffffffu) {
        log("iwx: card not present");
        return false;
    }
    if (!prepare_sync()) {
        log("iwx: Prepare failed");
        return false;
    }
    // Firmware from the boot loader, or from before a warm restart, may
    // still be running. It is stopped and reset before the card may reach
    // memory. The NIC lock that stopping takes needs the clock, and the reset
    // drops what the first two steps set up.
    if (!apm_init_sync()) {
        log("iwx: ApmInit failed");
        return false;
    }
    if (!stop_device_sync()) {
        log("iwx: card did not stop");
        return false;
    }
    if (!prepare_sync() || !apm_init_sync()) {
        log("iwx: no clock after reset");
        return false;
    }
    if (!nic_lock_sync()) {
        log("iwx: NIC lock failed");
        return false;
    }
    read_csr_mac();
    nic_unlock();
    attached_ = true;
    state_ = wifi::RadioState::NoFirmware;
    step_ = Step::Idle;
    log(Line().text("iwx: attached, HW_REV ").hex(hw_rev_).finish());
    return true;
}

FwError Core::take_firmware(const u8* file, u32 bytes, DmaBlock fw) {
    if (!attached_ || rings_.virt == nullptr) {
        return FwError::BadLayout;
    }
    FwInfo info{};
    const FwError error = parse_firmware(file, bytes, info);
    if (error != FwError::Ok) {
        log(Line().text("iwx: firmware parse error ")
                .dec(static_cast<u8>(error))
                .finish());
        have_firmware_ = false;
        state_ = wifi::RadioState::NoFirmware;
        step_ = Step::Idle;
        return error;
    }
    const FwLayout layout = fw_layout(info);
    const u64 needed = static_cast<u64>(layout.pages) * kPageBytes;
    const bool valid = layout.valid && fw.virt != nullptr &&
                       fw.bytes >= needed && (fw.phys % kPageBytes) == 0 &&
                       fw.phys <= kBelow4GiB &&
                       needed <= kBelow4GiB - fw.phys;
    if (!valid) {
        log("iwx: firmware block invalid or crosses 4 GiB");
        have_firmware_ = false;
        state_ = wifi::RadioState::NoFirmware;
        step_ = Step::Idle;
        return FwError::BadLayout;
    }
    u32 total = 0;
    for (u32 i = 0; i < info.lmac_count; ++i) {
        total += info.lmac[i].bytes;
    }
    for (u32 i = 0; i < info.umac_count; ++i) {
        total += info.umac[i].bytes;
    }
    for (u32 i = 0; i < info.paging_count; ++i) {
        total += info.paging[i].bytes;
    }
    fw_file_ = file;
    fw_bytes_ = bytes;
    fw_ = fw;
    fw_info_ = info;
    fw_layout_ = layout;
    fw_total_ = total;
    fw_copied_ = 0;
    have_firmware_ = true;
    reset_software();
    state_ = wifi::RadioState::Starting;
    step_ = Step::Idle;
    log(Line().text("iwx: firmware ")
            .dec(info.version_major)
            .text(".")
            .hex(info.version_minor)
            .text(", ")
            .dec(fw_bytes_)
            .text(" bytes")
            .finish());
    return FwError::Ok;
}

void Core::copy_identity(wifi::Radio& out) const {
    if (mac_known_) {
        for (u32 i = 0; i < 6; ++i) {
            out.mac[i] = mac_[i];
        }
    }
    const u32 count =
        channel_count_ < wifi::kMaxChannels ? channel_count_ : wifi::kMaxChannels;
    for (u32 i = 0; i < count; ++i) {
        out.channels[i] = channels_[i];
    }
    out.channel_count = count;
}

void Core::refresh_entry(void* ctx, wifi::Radio& out) {
    static_cast<const Core*>(ctx)->copy_identity(out);
}

wifi::Radio Core::radio() {
    wifi::Radio out{};
    out.ctx = this;
    out.name = "Intel Wi-Fi 6 AX200";
    copy_identity(out);
    out.refresh = &Core::refresh_entry;
    out.service = &Core::service_entry;
    out.busy = &Core::busy_entry;
    out.scan = &Core::scan_entry;
    out.join = &Core::join_entry;
    out.associate = &Core::associate_entry;
    out.leave = &Core::leave_entry;
    out.send = &Core::send_entry;
    out.receive = &Core::receive_entry;
    out.missed_beacons = &Core::missed_beacons_entry;
    return out;
}

bool Core::stop_device_sync() {
    if (bus_.write32 == nullptr) {
        return true;
    }
    write(kCsrIntMask, 0);
    write(kCsrInt, 0xffffffffu);
    write(kCsrFhIntStatus, 0xffffffffu);
    if (nic_lock_sync()) {
        write_prph(kRfhRxfDmaCfg, 0);
        for (u32 i = 0; i < kMaxRxDmaTries; ++i) {
            if ((read_prph(kRfhGenStatus) & kRxfDmaIdle) != 0) {
                break;
            }
            wait_us(kSpinStepUs);
        }
        nic_unlock();
    }
    clear_bits(kCsrGpCntrl, kCsrGpCntrlRegFlagMacAccessReq);
    nic_locked_ = false;
    set_bits(kCsrDbgLinkPwrMgmtReg, kCsrResetLinkPwrMgmtDisabled);
    set_bits(kCsrHwIfConfigReg,
             kCsrHwIfConfigRegPrepare | kCsrHwIfConfigRegEnablePme);
    wait_us(kPrepareDelayUs);
    clear_bits(kCsrDbgLinkPwrMgmtReg, kCsrResetLinkPwrMgmtDisabled);
    wait_us(kSwResetUs);
    set_bits(kCsrReset, kCsrResetRegFlagStopMaster);
    const bool stopped =
        wait_bit(kCsrReset, kCsrResetRegFlagMasterDisabled,
                 kCsrResetRegFlagMasterDisabled, kMasterUs);
    clear_bits(kCsrGpCntrl, kCsrGpCntrlRegFlagInitDone);
    set_bits(kCsrReset, kCsrResetRegFlagSwReset);
    wait_us(kSwResetUs);
    write(kCsrIntMask, 0);
    write(kCsrInt, 0xffffffffu);
    write(kCsrFhIntStatus, 0xffffffffu);
    return stopped;
}

const char* error_description(u32 error_id) {
    switch (error_id & 0x0fffffffu) {
    case 0x34: return "NMI_INTERRUPT_WDG";
    case 0x35: return "SYSASSERT";
    case 0x37: return "UCODE_VERSION_MISMATCH";
    case 0x38: return "BAD_COMMAND";
    case 0x39: return "BAD_COMMAND";
    case 0x3c: return "NMI_INTERRUPT_DATA_ACTION_PT";
    case 0x3d: return "FATAL_ERROR";
    case 0x46: return "NMI_TRM_HW_ERR";
    case 0x4c: return "NMI_INTERRUPT_TRM";
    case 0x54: return "NMI_INTERRUPT_BREAK_POINT";
    case 0x5c: return "NMI_INTERRUPT_WDG_RXF_FULL";
    case 0x64: return "NMI_INTERRUPT_WDG_NO_RBD_RXF_FULL";
    case 0x66: return "NMI_INTERRUPT_HOST";
    case 0x70: return "NMI_INTERRUPT_LMAC_FATAL";
    case 0x71: return "NMI_INTERRUPT_UMAC_FATAL";
    case 0x73: return "NMI_INTERRUPT_OTHER_LMAC_FATAL";
    case 0x7c: return "NMI_INTERRUPT_ACTION_PT";
    case 0x84: return "NMI_INTERRUPT_UNKNOWN";
    case 0x86: return "NMI_INTERRUPT_INST_ACTION_PT";
    default: return "ADVANCED_SYSASSERT";
    }
}

void Core::log_error_tables() {
    constexpr u32 kMinBase = 0x400000;
    constexpr u32 kLmacWords = 38;
    constexpr u32 kUmacWords = 15;
    const auto readable = [](u32 base, u32 words) -> bool {
        return base >= kMinBase && base <= 0xffffffffu - words * 4u;
    };
    // The memory window only answers while the card is held awake.
    if (!nic_lock_quick()) {
        log("iwx: no NIC lock, error log not read");
        return;
    }
    const auto read_words = [this](u32 base, u32* out, u32 words) {
        for (u32 i = 0; i < words; ++i) {
            out[i] = read_mem(base + i * 4u);
        }
    };
    log("iwx: dumping device error log");
    const u32 lmac = alive_.lmac_error_table[0];
    if (!readable(lmac, kLmacWords)) {
        log(Line().text("iwx: invalid LMAC error log pointer ")
                .hex(lmac)
                .finish());
    } else {
        u32 table[kLmacWords]{};
        read_words(lmac, table, kLmacWords);
        if (table[0] == 0) {
            log("iwx: LMAC errlog not found, skipping");
        } else {
            log(Line().text("iwx: LMAC error ").hex(table[1])
                    .text(" ").text(error_description(table[1]))
                    .finish());
            log(Line().text("iwx: LMAC trm ").hex(table[2])
                    .text(" ").hex(table[3])
                    .text(" data ").hex(table[7])
                    .text(" ").hex(table[8])
                    .text(" ").hex(table[9])
                    .finish());
            log(Line().text("iwx: LMAC tsf ").hex(table[11])
                    .text(" ").hex(table[12])
                    .text(" hw ").hex(table[18])
                    .finish());
        }
    }
    const u32 umac = alive_.umac_error_table;
    if (umac == 0) {
        nic_unlock();
        return;
    }
    if (!readable(umac, kUmacWords)) {
        log(Line().text("iwx: invalid UMAC error log pointer ")
                .hex(umac)
                .finish());
        nic_unlock();
        return;
    }
    u32 table[kUmacWords]{};
    read_words(umac, table, kUmacWords);
    log("iwx: Start UMAC Error Log Dump");
    log(Line().text("iwx: UMAC error ").hex(table[1])
            .text(" ").text(error_description(table[1]))
            .finish());
    log(Line().text("iwx: UMAC link ").hex(table[2])
            .text(" ").hex(table[3])
            .text(" data ").hex(table[6])
            .text(" ").hex(table[7])
            .text(" ").hex(table[8])
            .finish());
    nic_unlock();
}

void Core::error_restart(u64 now, const char* why) {
    log(Line().text("iwx: ").text(why).finish());
    log_error_tables();
    stop_device_sync();
    u64 kept[3]{};
    u32 count = 0;
    for (u32 i = 0; i < restart_count_; ++i) {
        if (now >= restarts_[i] && now - restarts_[i] < kRestartWindowUs) {
            kept[count++] = restarts_[i];
        }
    }
    restart_count_ = count;
    for (u32 i = 0; i < count; ++i) {
        restarts_[i] = kept[i];
    }
    if (restart_count_ >= kMaxRestarts) {
        log("iwx: Failed: too many restarts");
        reset_software();
        state_ = wifi::RadioState::Failed;
        step_ = Step::Failed;
        phase_ = 0;
        step_since_us_ = now;
        return;
    }
    restarts_[restart_count_++] = now;
    reset_software();
    state_ = wifi::RadioState::Starting;
    enter(Step::Prepare, now);
}

// A hardware error or a critical temperature leaves the card off until the
// next boot.
void Core::stop_for_good(const char* why) {
    log(Line().text("iwx: ").text(why).text(", stopping the card").finish());
    stop_device_sync();
    reset_software();
    state_ = wifi::RadioState::Failed;
    step_ = Step::Failed;
    phase_ = 0;
}

bool Core::quiesce() {
    if (quiesced_) {
        return true;
    }
    if (bus_.write32 == nullptr || rings_.virt == nullptr) {
        quiesced_ = true;
        return true;
    }
    const bool stopped = stop_device_sync();
    reset_software();
    nic_locked_ = false;
    state_ = wifi::RadioState::Failed;
    step_ = Step::Failed;
    phase_ = 0;
    quiesced_ = true;
    return stopped;
}

}
