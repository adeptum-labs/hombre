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
 */

#pragma once

#include "../types.hpp"

// The AX200's registers, ring and command layouts, and the structures the
// firmware reads and writes. The constants keep the names of if_iwxreg.h
// without the IWX_ prefix; the structures drop the iwx_ prefix and keep
// their field names. Plain data, so it runs on the host as in the kernel.

namespace hombre::net::iwx {

inline constexpr u32 kMaxDramEntry = 64;
inline constexpr u32 kDefCmdPayloadSize = 320;
inline constexpr u32 kTfdQueueBcSize = 320;
inline constexpr u32 kTfhNumTbs = 25;
inline constexpr u32 kNumChannels = 110;
inline constexpr u32 kMqRxTableSize = 512;
inline constexpr u32 kMgmtTid = 15;
inline constexpr u32 kFirstTbSize = 20;
inline constexpr u32 kCpu1Cpu2SeparatorSection = 0xffffcccc;
inline constexpr u32 kPagingSeparatorSection = 0xaaaabbbb;

// Firmware TLV header and types.
inline constexpr u32 kTlvUcodeMagic = 0x0a4c5749;
inline constexpr u32 kUcodeTlvProbeMaxLen = 6;
inline constexpr u32 kUcodeTlvSecRt = 19;
inline constexpr u32 kUcodeTlvSecInit = 20;
inline constexpr u32 kUcodeTlvSecWowlan = 21;
inline constexpr u32 kUcodeTlvDefCalib = 22;
inline constexpr u32 kUcodeTlvPhySku = 23;
inline constexpr u32 kUcodeTlvNumOfCpu = 27;
inline constexpr u32 kUcodeTlvApiChangesSet = 29;
inline constexpr u32 kUcodeTlvEnabledCapabilities = 30;
inline constexpr u32 kUcodeTlvNScanChannels = 31;
inline constexpr u32 kUcodeTlvPaging = 32;
inline constexpr u32 kUcodeTlvFwVersion = 36;
inline constexpr u32 kUcodeTlvFwDbgDest = 38;
inline constexpr u32 kUcodeTlvCmdVersions = 48;
inline constexpr u32 kUcodeTlvIml = 52;
inline constexpr u32 kUcodeTlvPnvmVersion = 62;
inline constexpr u32 kUcodeTlvPnvmSku = 64;
inline constexpr u32 kUcodeTlvPnvmData = 74;
inline constexpr u32 kMaxScanChannels = 67;

constexpr u32 rx_queue_cb_size(u32 values) {
    u32 exponent = 0;
    for (u32 value = values; value > 1; value >>= 1) {
        ++exponent;
    }
    return exponent;
}

constexpr u32 tfd_queue_cb_size(u32 values) { return rx_queue_cb_size(values) - 3; }

// The ring sizes and queue marks from if_iwxvar.h.
inline constexpr u32 kTxRingCount = 256;
inline constexpr u32 kTxRingLomark = 192;
inline constexpr u32 kTxRingHimark = 224;
inline constexpr u32 kRxMqRingCount = 512;
inline constexpr u32 kRbufSize = 4096;
inline constexpr u8 kStationId = 0;
inline constexpr u8 kDqaCmdQueue = 0;
inline constexpr u8 kDqaMgmtQueue = 1;
inline constexpr u32 kFlagMacActive = 0x08;
inline constexpr u32 kFlagBindingActive = 0x10;
inline constexpr u32 kFlagStaActive = 0x20;
inline constexpr u32 kFlagPhyActive = 0x800;

// CSR registers, at the start of BAR0.
inline constexpr u32 kCsrHwIfConfigReg = 0x000;
inline constexpr u32 kCsrIntCoalescing = 0x004;
inline constexpr u32 kCsrInt = 0x008;
inline constexpr u32 kCsrIntMask = 0x00c;
inline constexpr u32 kCsrFhIntStatus = 0x010;
inline constexpr u32 kCsrReset = 0x020;
inline constexpr u32 kCsrGpCntrl = 0x024;
inline constexpr u32 kCsrHwRev = 0x028;
inline constexpr u32 kCsrGioReg = 0x03c;
inline constexpr u32 kCsrCtxtInfoBa = 0x040;
inline constexpr u32 kCsrUcodeDrvGp1 = 0x054;
inline constexpr u32 kCsrUcodeDrvGp1Clr = 0x05c;
inline constexpr u32 kCsrMboxSetReg = 0x088;
inline constexpr u32 kCsrMacShadowRegCtrl = 0x0a8;
inline constexpr u32 kCsrLtrLongValAd = 0x0d4;
inline constexpr u32 kCsrGioChickenBits = 0x100;
inline constexpr u32 kCsrDbgHpetMemReg = 0x240;
inline constexpr u32 kCsrDbgLinkPwrMgmtReg = 0x250;
inline constexpr u32 kCsrMacAddr0Otp = 0x380;
inline constexpr u32 kCsrMacAddr1Otp = 0x384;
inline constexpr u32 kCsrMacAddr0Strap = 0x388;
inline constexpr u32 kCsrMacAddr1Strap = 0x38c;
inline constexpr u32 kRfhQ0FrbdcbWidxTrg = 0x1c80;

// Registers behind the HBUS window.
inline constexpr u32 kHbusTargMemRaddr = 0x40c;
inline constexpr u32 kHbusTargMemWaddr = 0x410;
inline constexpr u32 kHbusTargMemWdat = 0x418;
inline constexpr u32 kHbusTargMemRdat = 0x41c;
inline constexpr u32 kHbusTargPrphWaddr = 0x444;
inline constexpr u32 kHbusTargPrphRaddr = 0x448;
inline constexpr u32 kHbusTargPrphWdat = 0x44c;
inline constexpr u32 kHbusTargPrphRdat = 0x450;
inline constexpr u32 kHbusTargWrptr = 0x460;
inline constexpr u32 kHbusTargWrptrQShift = 16;

// Internal registers reached through the PRPH window.
inline constexpr u32 kHpmDebug = 0xa03440;
inline constexpr u32 kPregPrphWprot22000 = 0xa04d00;
inline constexpr u32 kRfhGenStatus = 0xa09808;
inline constexpr u32 kRfhRxfDmaCfg = 0xa09820;
inline constexpr u32 kRxfDmaIdle = 1u << 31;
inline constexpr u32 kUregChick = 0xa05c00;
inline constexpr u32 kUregCpuInitRun = 0xa05c44;

inline constexpr u32 kCsrHwIfConfigRegMskMacDash = 0x00000003;
inline constexpr u32 kCsrHwIfConfigRegMskMacStep = 0x0000000c;
inline constexpr u32 kCsrHwIfConfigRegMskPhyType = 0x00000c00;
inline constexpr u32 kCsrHwIfConfigRegMskPhyDash = 0x00003000;
inline constexpr u32 kCsrHwIfConfigRegMskPhyStep = 0x0000c000;
inline constexpr u32 kCsrHwIfConfigRegPosMacDash = 0;
inline constexpr u32 kCsrHwIfConfigRegPosMacStep = 2;
inline constexpr u32 kCsrHwIfConfigRegPosPhyType = 10;
inline constexpr u32 kCsrHwIfConfigRegPosPhyDash = 12;
inline constexpr u32 kCsrHwIfConfigRegPosPhyStep = 14;
inline constexpr u32 kCsrHwIfConfigRegBitMacSi = 0x00000100;
inline constexpr u32 kCsrHwIfConfigRegBitRadioSi = 0x00000200;
inline constexpr u32 kCsrHwIfConfigRegBitHapWakeL1a = 0x00080000;
inline constexpr u32 kCsrHwIfConfigRegBitNicReady = 0x00400000;
inline constexpr u32 kCsrHwIfConfigRegBitNicPrepareDone = 0x02000000;
inline constexpr u32 kCsrHwIfConfigRegPrepare = 0x08000000;
inline constexpr u32 kCsrHwIfConfigRegEnablePme = 0x10000000;
inline constexpr u32 kCsrMboxSetRegOsAlive = 0x20;

constexpr u32 csr_hw_rev_dash(u32 value) { return value & 0x3u; }
constexpr u32 csr_hw_rev_step(u32 value) { return (value & 0xcu) >> 2; }

inline constexpr u32 kCsrIntBitAlive = 1u << 0;
inline constexpr u32 kCsrIntBitRfKill = 1u << 7;
inline constexpr u32 kCsrIntBitSwErr = 1u << 25;
inline constexpr u32 kCsrIntBitHwErr = 1u << 29;

inline constexpr u32 kCsrResetRegFlagSwReset = 0x00000080;
inline constexpr u32 kCsrResetRegFlagMasterDisabled = 0x00000100;
inline constexpr u32 kCsrResetRegFlagStopMaster = 0x00000200;
inline constexpr u32 kCsrResetLinkPwrMgmtDisabled = 0x80000000;

inline constexpr u32 kCsrGpCntrlRegFlagMacClockReady = 0x00000001;
inline constexpr u32 kCsrGpCntrlRegFlagInitDone = 0x00000004;
inline constexpr u32 kCsrGpCntrlRegFlagMacAccessReq = 0x00000008;
inline constexpr u32 kCsrGpCntrlRegFlagGoingToSleep = 0x00000010;
inline constexpr u32 kCsrGpCntrlRegValMacAccessEn = 0x00000001;
inline constexpr u32 kCsrGpCntrlRegFlagRfkillWakeL1aEn = 0x04000000;
inline constexpr u32 kCsrGpCntrlRegFlagHwRfKillSw = 0x08000000;

inline constexpr u32 kCsrGioRegValL0sDisabled = 0x00000002;
inline constexpr u32 kCsrUcodeSwBitRfkill = 0x00000002;
inline constexpr u32 kCsrUcodeDrvGp1BitCmdBlocked = 0x00000004;
inline constexpr u32 kCsrGioChickenBitsRegBitL1aNoL0sRx = 0x00800000;
inline constexpr u32 kCsrDbgHpetMemRegVal = 0xffff0000;
inline constexpr u32 kHostIntTimeoutDef = 0x40;
inline constexpr u32 kPersistenceBit = 1u << 12;
inline constexpr u32 kPregWfpmAccess = 1u << 12;

inline constexpr u32 kCsrLtrLongValAdNoSnoopReq = 0x80000000;
inline constexpr u32 kCsrLtrLongValAdNoSnoopScaleMask = 0x1c000000;
inline constexpr u32 kCsrLtrLongValAdNoSnoopScaleShift = 24;
inline constexpr u32 kCsrLtrLongValAdNoSnoopValMask = 0x03ff0000;
inline constexpr u32 kCsrLtrLongValAdNoSnoopValShift = 16;
inline constexpr u32 kCsrLtrLongValAdSnoopReq = 0x00008000;
inline constexpr u32 kCsrLtrLongValAdSnoopScaleMask = 0x00001c00;
inline constexpr u32 kCsrLtrLongValAdSnoopScaleShift = 8;
inline constexpr u32 kCsrLtrLongValAdSnoopVal = 0x000003ff;
inline constexpr u32 kCsrLtrLongValAdScaleUsec = 2;

inline constexpr u32 kCtxtInfoTfdFormatLong = 1u << 8;
inline constexpr u32 kCtxtInfoRbCbSizePos = 4;
inline constexpr u32 kCtxtInfoRbSizePos = 9;
inline constexpr u32 kCtxtInfoRbSize4k = 0x4;

inline constexpr u32 kUregChickMsiEnable = 1u << 24;

inline constexpr u32 kNvmChannelValid = 1u << 0;
inline constexpr u32 kNvmChannelActive = 1u << 3;
inline constexpr u32 kNvmChannelRadar = 1u << 4;
inline constexpr u32 kNvmMacSkuFlagsBand24Enabled = 1u << 0;
inline constexpr u32 kNvmMacSkuFlagsBand52Enabled = 1u << 1;

inline constexpr u16 kAliveStatusOk = 0xcafe;
inline constexpr u32 kInitNvm = 1u << 1;
inline constexpr u32 kAntA = 1u << 0;
inline constexpr u32 kAntB = 1u << 1;
inline constexpr u32 kAntC = 1u << 2;
inline constexpr u32 kAntAb = kAntA | kAntB;
inline constexpr u32 kAntBc = kAntB | kAntC;
inline constexpr u32 kAntAbc = kAntA | kAntB | kAntC;

inline constexpr u32 kFwPhyCfgRadioTypePos = 0;
inline constexpr u32 kFwPhyCfgRadioType = 0x3;
inline constexpr u32 kFwPhyCfgRadioStepPos = 2;
inline constexpr u32 kFwPhyCfgRadioStep = 0xc;
inline constexpr u32 kFwPhyCfgRadioDashPos = 4;
inline constexpr u32 kFwPhyCfgRadioDash = 0x30;
inline constexpr u32 kFwPhyCfgTxChainPos = 16;
inline constexpr u32 kFwPhyCfgTxChain = 0xf << 16;
inline constexpr u32 kFwPhyCfgRxChainPos = 20;
inline constexpr u32 kFwPhyCfgRxChain = 0xf << 20;

inline constexpr u32 kSocConfigCmdFlagsDiscrete = 1u << 0;
inline constexpr u32 kSocConfigCmdFlagsLowLatency = 1u << 1;
inline constexpr u32 kBtCoexWifi = 0x3;
inline constexpr u32 kLtrCfgFlagFeatureEnable = 1u << 0;
inline constexpr u32 kLtrValidStatesNum = 4;
inline constexpr u32 kMaxDtsTrips = 8;
inline constexpr u32 kDevicePowerFlagsPowerSaveEnaMsk = 1u << 0;
inline constexpr u32 kDevicePowerFlagsCamMsk = 1u << 13;
inline constexpr u32 kPowerFlagsPowerSaveEnaMsk = 1u << 0;
inline constexpr u32 kPowerFlagsPowerManagementEnaMsk = 1u << 1;
inline constexpr u32 kMccSourceOldFw = 0;
inline constexpr u32 kMccSourceGetCurrent = 0x10;

inline constexpr u32 kUmacScanGenFlagsV2Periodic = 1u << 0;
inline constexpr u32 kUmacScanGenFlagsV2PassAll = 1u << 1;
inline constexpr u32 kUmacScanGenFlagsV2NtfyIterComplete = 1u << 2;
inline constexpr u32 kUmacScanGenFlagsV2FragmentedLmac1 = 1u << 3;
inline constexpr u32 kUmacScanGenFlagsV2FragmentedLmac2 = 1u << 4;
inline constexpr u32 kUmacScanGenFlagsV2Match = 1u << 5;
inline constexpr u32 kUmacScanGenFlagsV2UseAllRxChains = 1u << 6;
inline constexpr u32 kUmacScanGenFlagsV2AdaptiveDwell = 1u << 7;
inline constexpr u32 kUmacScanGenFlagsV2Preemptive = 1u << 8;
inline constexpr u32 kUmacScanGenFlagsV2NtfStart = 1u << 9;
inline constexpr u32 kUmacScanGenFlagsV2MultiSsid = 1u << 10;
inline constexpr u32 kUmacScanGenFlagsV2ForcePassive = 1u << 11;
inline constexpr u32 kUmacScanGenFlagsV2TriggerUhbScan = 1u << 12;
inline constexpr u32 kScanChannelFlagEnableChanOrder = 1u << 5;
inline constexpr u32 kScanPriorityExt6 = 6;
inline constexpr u32 kScanTwoLmacs = 2;
inline constexpr u32 kScanLbLmacIdx = 0;
inline constexpr u32 kScanHbLmacIdx = 1;
inline constexpr u32 kProbeOptionMax = 20;
inline constexpr u32 kScanOffloadProbeReqSize = 512;
inline constexpr u32 kMaxSchedScanPlans = 2;
inline constexpr u32 kScanShortSsidMaxSize = 8;
inline constexpr u32 kScanBssidMaxSize = 16;

inline constexpr u32 kPhyBand5 = 0;
inline constexpr u32 kPhyBand24 = 1;
inline constexpr u32 kLmac24gIndex = 0;
inline constexpr u32 kLmac5gIndex = 1;
inline constexpr u32 kPhyVhtChannelMode20 = 0;
inline constexpr u32 kPhyVhtCtrlPos1Below = 0;
inline constexpr u32 kPhyRxChainValidPos = 1;
inline constexpr u32 kPhyRxChainCntPos = 10;
inline constexpr u32 kPhyRxChainMimoCntPos = 12;

inline constexpr u32 kFwMacTypeBssSta = 5;
inline constexpr u32 kTsfIdA = 0;
inline constexpr u32 kMacFilterAcceptGrp = 1u << 2;
inline constexpr u32 kMacFilterInBeacon = 1u << 6;
inline constexpr u32 kMacProtFlgTggProtect = 1u << 3;
inline constexpr u32 kMacFlgShortSlot = 1u << 4;
inline constexpr u32 kMacFlgShortPreamble = 1u << 5;
inline constexpr u32 kMacQosFlgUpdateEdca = 1u << 0;
inline constexpr u32 kAcBk = 0;
inline constexpr u32 kAcBe = 1;
inline constexpr u32 kAcVi = 2;
inline constexpr u32 kAcVo = 3;
inline constexpr u32 kAcNum = 4;
inline constexpr u32 kGen2TxFifoCmd = 0;
inline constexpr u32 kGen2EdcaTxFifoBk = 1;
inline constexpr u32 kGen2EdcaTxFifoBe = 2;
inline constexpr u32 kGen2EdcaTxFifoVi = 3;
inline constexpr u32 kGen2EdcaTxFifoVo = 4;

inline constexpr u32 kMaxMacsInBinding = 3;
inline constexpr u32 kScdQueueAdd = 0;
inline constexpr u32 kScdQueueRemove = 1;
inline constexpr u32 kScdQueueModify = 2;
inline constexpr u32 kFwCtxtIdPos = 0;
inline constexpr u32 kFwCtxtIdMsk = 0xff;
inline constexpr u32 kFwCtxtColorPos = 8;
inline constexpr u32 kFwCtxtColorMsk = 0xff00;
inline constexpr u32 kFwCtxtInvalid = 0xffffffff;
inline constexpr u32 kFwCtxtActionAdd = 1;
inline constexpr u32 kFwCtxtActionModify = 2;
inline constexpr u32 kFwCtxtActionRemove = 3;
constexpr u32 fw_cmd_id_and_color(u32 id, u32 color) {
    return ((id << kFwCtxtIdPos) & kFwCtxtIdMsk) |
           ((color << kFwCtxtColorPos) & kFwCtxtColorMsk);
}

inline constexpr u32 kStaModeModify = 1;
inline constexpr u32 kStaLink = 0;
inline constexpr u32 kStaFlgDrainFlow = 1u << 12;
inline constexpr u32 kStaFlgFatEnMsk = 3u << 26;
inline constexpr u32 kStaFlgMimoEnMsk = 3u << 28;
inline constexpr u32 kAddStaStatusMask = 0xff;
inline constexpr u32 kAddStaSuccess = 0x1;
inline constexpr u32 kSessionProtectConfAssoc = 0;

inline constexpr u32 kSfLongDelayOn = 0;
inline constexpr u32 kSfFullOn = 1;
inline constexpr u32 kSfUninit = 2;
inline constexpr u32 kSfInitOff = 3;
inline constexpr u32 kSfScenarioSingleUnicast = 0;
inline constexpr u32 kSfScenarioAggUnicast = 1;
inline constexpr u32 kSfScenarioMulticast = 2;
inline constexpr u32 kSfScenarioBaResp = 3;
inline constexpr u32 kSfScenarioTxResp = 4;
inline constexpr u32 kSfNumScenario = 5;
inline constexpr u32 kSfTransientStatesNumber = 2;
inline constexpr u32 kSfNumTimeoutTypes = 2;
inline constexpr u32 kSfWMarkSiso = 4096;
inline constexpr u32 kSfWMarkMimo2 = 8192;
inline constexpr u32 kSfWMarkMimo3 = 6144;
inline constexpr u32 kSfWMarkLegacy = 4096;
inline constexpr u32 kSfWMarkScan = 4096;
inline constexpr u32 kSfSingleUnicastIdleTimerDef = 160;
inline constexpr u32 kSfSingleUnicastAgingTimerDef = 400;
inline constexpr u32 kSfAggUnicastIdleTimerDef = 160;
inline constexpr u32 kSfAggUnicastAgingTimerDef = 400;
inline constexpr u32 kSfMcastIdleTimerDef = 160;
inline constexpr u32 kSfMcastAgingTimerDef = 400;
inline constexpr u32 kSfBaIdleTimerDef = 160;
inline constexpr u32 kSfBaAgingTimerDef = 400;
inline constexpr u32 kSfTxReIdleTimerDef = 160;
inline constexpr u32 kSfTxReAgingTimerDef = 400;
inline constexpr u32 kSfSingleUnicastIdleTimer = 320;
inline constexpr u32 kSfSingleUnicastAgingTimer = 2016;
inline constexpr u32 kSfAggUnicastIdleTimer = 320;
inline constexpr u32 kSfAggUnicastAgingTimer = 2016;
inline constexpr u32 kSfMcastIdleTimer = 2016;
inline constexpr u32 kSfMcastAgingTimer = 10016;
inline constexpr u32 kSfBaIdleTimer = 320;
inline constexpr u32 kSfBaAgingTimer = 2016;
inline constexpr u32 kSfTxReIdleTimer = 320;
inline constexpr u32 kSfTxReAgingTimer = 2016;
inline constexpr u32 kSfLongDelayAgingTimer = 1000000;

inline constexpr u32 kTlcNss1 = 0;
inline constexpr u32 kTlcNss2 = 1;
inline constexpr u32 kTlcNssMax = 2;
inline constexpr u32 kTlcMcsPerBw80 = 0;
inline constexpr u32 kTlcMcsPerBw160 = 1;
inline constexpr u32 kTlcMcsPerBw320 = 2;
inline constexpr u32 kTlcMcsPerBwNumV3 = 2;
inline constexpr u32 kTlcMcsPerBwNumV4 = 3;
inline constexpr u32 kTlcMngChainAMsk = 1u << 0;
inline constexpr u32 kTlcMngChainBMsk = 1u << 1;
inline constexpr u32 kTlcMngChWidth20mhz = 0;
inline constexpr u32 kTlcMngModeNonHt = 0;

inline constexpr u32 kTxStatusMsk = 0x000000ff;
inline constexpr u32 kTxStatusSuccess = 0x01;
inline constexpr u32 kTxStatusDirectDone = 0x02;
inline constexpr u32 kTxFlagsCmdRate = 1u << 0;
inline constexpr u32 kTxFlagsEncryptDis = 1u << 1;
inline constexpr u32 kTxFlagsHighPri = 1u << 2;
inline constexpr u32 kTxCmdOffldMhMask = 0x1f;
inline constexpr u32 kTxCmdOffldPad = 1u << 13;
constexpr u32 tx_cmd_offld_mh_size(u32 words) { return words << 8; }
inline constexpr u32 kRateMcsModTypePos = 8;
inline constexpr u32 kRateMcsCckMsk = 0u << kRateMcsModTypePos;
inline constexpr u32 kRateMcsLegacyOfdmMsk = 1u << kRateMcsModTypePos;
inline constexpr u32 kRateLegacyRateMsk = 0x7;
inline constexpr u32 kRateMcsAntPos = 14;
inline constexpr u32 kRateMcsAntAMsk = 1u << kRateMcsAntPos;

inline constexpr u32 kFhRscsrFrameSizeMsk = 0x00003fff;
inline constexpr u32 kFhRscsrFrameInvalid = 0x55550000;
inline constexpr u32 kFhRscsrFrameAlign = 0x40;
inline constexpr u32 kRxMpduMflg2Pad = 0x20;
inline constexpr u32 kRxMpduResStatusCrcOk = 1u << 0;
inline constexpr u32 kRxMpduResStatusOverrunOk = 1u << 1;
inline constexpr u32 kRxMpduResStatusSecEncMsk = 7u << 8;
inline constexpr u32 kRxMpduResStatusSecCcmEnc = 2u << 8;
inline constexpr u32 kCmdFailedMsk = 0x40;
inline constexpr u32 kStatisticsFlgClear = 0x01;

// Groups and opcodes of the host commands and notifications.
inline constexpr u8 kLegacyGroup = 0x0;
inline constexpr u8 kLongGroup = 0x1;
inline constexpr u8 kSystemGroup = 0x2;
inline constexpr u8 kMacConfGroup = 0x3;
inline constexpr u8 kPhyOpsGroup = 0x4;
inline constexpr u8 kDataPathGroup = 0x5;
inline constexpr u8 kRegulatoryAndNvmGroup = 0xc;

inline constexpr u8 kAlive = 0x01;
inline constexpr u8 kReplyError = 0x02;
inline constexpr u8 kInitCompleteNotif = 0x04;
inline constexpr u8 kPhyContextCmd = 0x08;
inline constexpr u8 kScanCfgCmd = 0x0c;
inline constexpr u8 kScanReqUmac = 0x0d;
inline constexpr u8 kScanAbortUmac = 0x0e;
inline constexpr u8 kScanCompleteUmac = 0x0f;
inline constexpr u8 kAddSta = 0x18;
inline constexpr u8 kRemoveSta = 0x19;
inline constexpr u8 kTxCmd = 0x1c;
inline constexpr u8 kTxpathFlush = 0x1e;
inline constexpr u8 kMacContextCmd = 0x28;
inline constexpr u8 kBindingContextCmd = 0x2b;
inline constexpr u8 kPhyConfigurationCmd = 0x6a;
inline constexpr u8 kPowerTableCmd = 0x77;
inline constexpr u8 kTxAntConfigurationCmd = 0x98;
inline constexpr u8 kBtConfig = 0x9b;
inline constexpr u8 kStatisticsCmd = 0x9c;
inline constexpr u8 kMissedBeaconsNotification = 0xa2;
inline constexpr u8 kMacPmPowerTable = 0xa9;
inline constexpr u8 kScanIterationCompleteUmac = 0xb5;
inline constexpr u8 kReplyRxMpduCmd = 0xc1;
inline constexpr u8 kMccUpdateCmd = 0xc8;
inline constexpr u8 kMccChubUpdateCmd = 0xc9;
inline constexpr u8 kMcastFilterCmd = 0xd0;
inline constexpr u8 kReplySfCfgCmd = 0xd1;
inline constexpr u8 kReplyBeaconFilteringCmd = 0xd2;
inline constexpr u8 kDtsMeasurementNotification = 0xdd;
inline constexpr u8 kLtrConfig = 0xee;
inline constexpr u8 kCtKillNotification = 0xfe;
inline constexpr u8 kDtsMeasurementNotifWide = 0xff;

inline constexpr u8 kDqaEnableCmd = 0x00;
inline constexpr u8 kNvmAccessComplete = 0x00;
inline constexpr u8 kSocConfigurationCmd = 0x01;
inline constexpr u8 kNvmGetInfo = 0x02;
inline constexpr u8 kInitExtendedCfgCmd = 0x03;
inline constexpr u8 kTempReportingThresholdsCmd = 0x04;
inline constexpr u8 kSessionProtectionCmd = 0x05;
inline constexpr u8 kRlcConfigCmd = 0x08;
inline constexpr u8 kTlcMngConfigCmd = 0x0f;
inline constexpr u8 kScdQueueConfigCmd = 0x17;
inline constexpr u8 kMissedBeaconsNotif = 0xf6;
inline constexpr u8 kTlcMngUpdateNotif = 0xf7;
inline constexpr u8 kSessionProtectionNotif = 0xfb;

constexpr u32 wide_id(u8 group, u8 cmd) {
    return (static_cast<u32>(group) << 8) | cmd;
}

// A command id that also names the version its wide header carries.
constexpr u32 versioned_id(u8 group, u8 cmd, u8 version) {
    return wide_id(group, cmd) | (static_cast<u32>(version) << 16);
}

// Context info and the structures it embeds.
struct context_info_version {
    u16 mac_id;
    u16 version;
    u16 size;
    u16 reserved;
} __attribute__((packed));

struct context_info_control {
    u32 control_flags;
    u32 reserved;
} __attribute__((packed));

struct context_info_dram {
    u64 umac_img[kMaxDramEntry];
    u64 lmac_img[kMaxDramEntry];
    u64 virtual_img[kMaxDramEntry];
} __attribute__((packed));

struct context_info_rbd_cfg {
    u64 free_rbd_addr;
    u64 used_rbd_addr;
    u64 status_wr_ptr;
} __attribute__((packed));

struct context_info_hcmd_cfg {
    u64 cmd_queue_addr;
    u8 cmd_queue_size;
    u8 reserved[7];
} __attribute__((packed));

struct context_info_dump_cfg {
    u64 core_dump_addr;
    u32 core_dump_size;
    u32 reserved;
} __attribute__((packed));

struct context_info_early_dbg_cfg {
    u64 early_debug_addr;
    u32 early_debug_size;
    u32 reserved;
} __attribute__((packed));

struct context_info_pnvm_cfg {
    u64 platform_nvm_addr;
    u32 platform_nvm_size;
    u32 reserved;
} __attribute__((packed));

struct context_info {
    context_info_version version;
    context_info_control control;
    u64 reserved0;
    context_info_rbd_cfg rbd_cfg;
    context_info_hcmd_cfg hcmd_cfg;
    u32 reserved1[4];
    context_info_dump_cfg dump_cfg;
    context_info_early_dbg_cfg edbg_cfg;
    context_info_pnvm_cfg pnvm_cfg;
    u32 reserved2[16];
    context_info_dram dram;
    u32 reserved3[16];
} __attribute__((packed));
static_assert(sizeof(context_info) == 1792);

// Rings, transmit frame descriptors and receive status.
struct tfh_tb {
    u16 tb_len;
    u64 addr;
} __attribute__((packed));
static_assert(sizeof(tfh_tb) == 10);

struct tfh_tfd {
    u16 num_tbs;
    tfh_tb tbs[kTfhNumTbs];
    u32 __pad;
} __attribute__((packed));
static_assert(sizeof(tfh_tfd) == 256);

struct agn_scd_bc_tbl {
    u16 tfd_offset[kTfdQueueBcSize];
} __attribute__((packed));
static_assert(sizeof(agn_scd_bc_tbl) == 640);

struct rb_status {
    u16 closed_rb_num;
    u16 closed_fr_num;
    u16 finished_rb_num;
    u16 finished_fr_nam;
    u32 unused;
} __attribute__((packed));
static_assert(sizeof(rb_status) == 12);

struct fw_cmd_version {
    u8 cmd;
    u8 group;
    u8 cmd_ver;
    u8 notif_ver;
} __attribute__((packed));
static_assert(sizeof(fw_cmd_version) == 4);

struct cmd_header {
    u8 code;
    u8 flags;
    u8 idx;
    u8 qid;
} __attribute__((packed));
static_assert(sizeof(cmd_header) == 4);

struct cmd_header_wide {
    u8 opcode;
    u8 group_id;
    u8 idx;
    u8 qid;
    u16 length;
    u8 reserved;
    u8 version;
} __attribute__((packed));
static_assert(sizeof(cmd_header_wide) == 8);

struct device_cmd {
    union {
        struct {
            cmd_header hdr;
            u8 data[kDefCmdPayloadSize];
        } __attribute__((packed));
        struct {
            cmd_header_wide hdr_wide;
            u8 data_wide[kDefCmdPayloadSize - sizeof(cmd_header_wide) + sizeof(cmd_header)];
        } __attribute__((packed));
    };
} __attribute__((packed));
static_assert(sizeof(device_cmd) == 324);

struct rx_packet {
    u32 len_n_flags;
    cmd_header hdr;
    u8 data[];
} __attribute__((packed));
static_assert(sizeof(rx_packet) == 8);

struct rx_mpdu_desc_v1 {
    union {
        u32 rss_hash;
        u32 phy_data2;
    };
    union {
        u32 filter_match;
        u32 phy_data3;
    };
    u32 rate_n_flags;
    u8 energy_a;
    u8 energy_b;
    u8 channel;
    u8 mac_context;
    u32 gp2_on_air_rise;
    u32 tsf_on_air_rise0;
    u32 tsf_on_air_rise1;
} __attribute__((packed));

struct rx_mpdu_desc_v3 {
    union {
        u32 filter_match;
        u32 phy_data3;
    };
    union {
        u32 rss_hash;
        u32 phy_data2;
    };
    u32 partial_hash;
    u16 raw_xsum;
    u16 reserved_xsum;
    u32 rate_n_flags;
    u8 energy_a;
    u8 energy_b;
    u8 channel;
    u8 mac_context;
    u32 gp2_on_air_rise;
    u32 tsf_on_air_rise0;
    u32 tsf_on_air_rise1;
    u32 reserved[2];
} __attribute__((packed));

struct rx_mpdu_desc {
    u16 mpdu_len;
    u8 mac_flags1;
    u8 mac_flags2;
    u8 amsdu_info;
    u16 phy_info;
    u8 mac_phy_idx;
    u16 raw_csum;
    union {
        u16 l3l4_flags;
        u16 phy_data4;
    };
    u32 status;
    u32 reorder_data;
    union {
        rx_mpdu_desc_v1 v1;
        rx_mpdu_desc_v3 v3;
    };
} __attribute__((packed));
static_assert(sizeof(rx_mpdu_desc) == 64);
inline constexpr u32 kRxDescSizeV1 =
    sizeof(rx_mpdu_desc) - sizeof(rx_mpdu_desc_v3) + sizeof(rx_mpdu_desc_v1);
static_assert(kRxDescSizeV1 == 48);

// The ALIVE notification.
struct lmac_debug_addrs {
    u32 error_event_table_ptr;
    u32 log_event_table_ptr;
    u32 cpu_register_ptr;
    u32 dbgm_config_ptr;
    u32 alive_counter_ptr;
    u32 scd_base_ptr;
    u32 st_fwrd_addr;
    u32 st_fwrd_size;
} __attribute__((packed));

struct lmac_alive {
    u32 ucode_major;
    u32 ucode_minor;
    u8 ver_subtype;
    u8 ver_type;
    u8 mac;
    u8 opt;
    u32 timestamp;
    lmac_debug_addrs dbg_ptrs;
} __attribute__((packed));

struct umac_debug_addrs {
    u32 error_info_addr;
    u32 dbg_print_buff_addr;
} __attribute__((packed));

struct umac_alive {
    u32 umac_major;
    u32 umac_minor;
    umac_debug_addrs dbg_ptrs;
} __attribute__((packed));

struct alive_sku_id {
    u32 data[3];
} __attribute__((packed));

struct imr_alive_info {
    u64 base_addr;
    u32 size;
    u32 enabled;
} __attribute__((packed));

struct alive_resp_v6 {
    u16 status;
    u16 flags;
    lmac_alive lmac_data[2];
    umac_alive umac_data;
    alive_sku_id sku_id;
    imr_alive_info imr;
} __attribute__((packed));
static_assert(sizeof(alive_resp_v6) == 144);

// NVM_GET_INFO and its response.
struct nvm_get_info {
    u32 reserved;
} __attribute__((packed));
static_assert(sizeof(nvm_get_info) == 4);

struct nvm_get_info_general {
    u32 flags;
    u16 nvm_version;
    u8 board_type;
    u8 n_hw_addrs;
} __attribute__((packed));

struct nvm_get_info_sku {
    u32 mac_sku_flags;
} __attribute__((packed));

struct nvm_get_info_phy {
    u32 tx_chains;
    u32 rx_chains;
} __attribute__((packed));

struct nvm_get_info_regulatory {
    u32 lar_enabled;
    u32 n_channels;
    u32 channel_profile[kNumChannels];
} __attribute__((packed));

struct nvm_get_info_rsp {
    nvm_get_info_general general;
    nvm_get_info_sku mac_sku;
    nvm_get_info_phy phy_sku;
    nvm_get_info_regulatory regulatory;
} __attribute__((packed));
static_assert(sizeof(nvm_get_info_rsp) == 468);

struct init_extended_cfg_cmd {
    u32 init_flags;
} __attribute__((packed));
static_assert(sizeof(init_extended_cfg_cmd) == 4);

struct nvm_access_complete_cmd {
    u32 reserved;
} __attribute__((packed));
static_assert(sizeof(nvm_access_complete_cmd) == 4);

struct tx_ant_cfg_cmd {
    u32 valid;
} __attribute__((packed));
static_assert(sizeof(tx_ant_cfg_cmd) == 4);

struct bt_coex_cmd {
    u32 mode;
    u32 enabled_modules;
} __attribute__((packed));
static_assert(sizeof(bt_coex_cmd) == 8);

struct soc_configuration_cmd {
    u32 flags;
    u32 latency;
} __attribute__((packed));
static_assert(sizeof(soc_configuration_cmd) == 8);

struct ltr_config_cmd {
    u32 flags;
    u32 static_long;
    u32 static_short;
    u32 ltr_cfg_values[kLtrValidStatesNum];
    u32 ltr_short_idle_timeout;
} __attribute__((packed));
static_assert(sizeof(ltr_config_cmd) == 32);

struct temp_report_ths_cmd {
    u32 num_temps;
    u16 thresholds[kMaxDtsTrips];
} __attribute__((packed));
static_assert(sizeof(temp_report_ths_cmd) == 20);

struct device_power_cmd {
    u16 flags;
    u16 reserved;
} __attribute__((packed));
static_assert(sizeof(device_power_cmd) == 4);

struct statistics_cmd {
    u32 flags;
} __attribute__((packed));
static_assert(sizeof(statistics_cmd) == 4);

struct mac_power_cmd {
    u32 id_and_color;
    u16 flags;
    u16 keep_alive_seconds;
    u32 rx_data_timeout;
    u32 tx_data_timeout;
    u32 rx_data_timeout_uapsd;
    u32 tx_data_timeout_uapsd;
    u8 lprx_rssi_threshold;
    u8 skip_dtim_periods;
    u16 snooze_interval;
    u16 snooze_window;
    u8 snooze_step;
    u8 qndp_tid;
    u8 uapsd_ac_flags;
    u8 uapsd_max_sp;
    u8 heavy_tx_thld_packets;
    u8 heavy_rx_thld_packets;
    u8 heavy_tx_thld_percentage;
    u8 heavy_rx_thld_percentage;
    u8 limited_ps_threshold;
    u8 reserved;
} __attribute__((packed));
static_assert(sizeof(mac_power_cmd) == 40);

struct mcc_update_cmd {
    u16 mcc;
    u8 source_id;
    u8 reserved;
    u32 key;
    u32 reserved2[5];
} __attribute__((packed));
static_assert(sizeof(mcc_update_cmd) == 28);

struct mcc_update_resp_v4 {
    u32 status;
    u16 mcc;
    u16 cap;
    u16 time;
    u16 geo_info;
    u8 source_id;
    u8 reserved[3];
    u32 n_channels;
    u32 channels[];
} __attribute__((packed));
static_assert(sizeof(mcc_update_resp_v4) == 20);

struct scan_config {
    u8 enable_cam_mode;
    u8 enable_promiscuous_mode;
    u8 bcast_sta_id;
    u8 reserved;
    u32 tx_chains;
    u32 rx_chains;
} __attribute__((packed));
static_assert(sizeof(scan_config) == 12);

struct beacon_filter_cmd {
    u32 bf_energy_delta;
    u32 bf_roaming_energy_delta;
    u32 bf_roaming_state;
    u32 bf_temp_threshold;
    u32 bf_temp_fast_filter;
    u32 bf_temp_slow_filter;
    u32 bf_enable_beacon_filter;
    u32 bf_debug_flag;
    u32 bf_escape_timer;
    u32 ba_escape_timer;
    u32 ba_enable_beacon_abort;
    u32 bf_threshold_absolute_low[2];
    u32 bf_threshold_absolute_high[2];
} __attribute__((packed));
static_assert(sizeof(beacon_filter_cmd) == 60);

// Scan requests and results.
struct scan_ssid_ie {
    u8 id;
    u8 len;
    u8 ssid[32];
} __attribute__((packed));

struct scan_probe_segment {
    u16 offset;
    u16 len;
} __attribute__((packed));

struct scan_probe_req {
    scan_probe_segment mac_header;
    scan_probe_segment band_data[3];
    scan_probe_segment common_data;
    u8 buf[kScanOffloadProbeReqSize];
} __attribute__((packed));
static_assert(sizeof(scan_probe_req) == 532);

struct scan_umac_schedule {
    u16 interval;
    u8 iter_count;
    u8 reserved;
} __attribute__((packed));

struct scan_periodic_parms_v1 {
    scan_umac_schedule schedule[kMaxSchedScanPlans];
    u16 delay;
    u16 reserved;
} __attribute__((packed));

struct scan_channel_cfg_umac {
    u32 flags;
    union {
        struct {
            u8 channel_num;
            u8 iter_count;
            u16 iter_interval;
        } v1;
        struct {
            u8 channel_num;
            u8 band;
            u8 iter_count;
            u8 iter_interval;
        } v2;
    };
} __attribute__((packed));

struct scan_general_params_v10 {
    u16 flags;
    u8 reserved;
    u8 scan_start_mac_id;
    u8 active_dwell[kScanTwoLmacs];
    u8 adwell_default_2g;
    u8 adwell_default_5g;
    u8 adwell_default_social_chn;
    u8 reserved1;
    u16 adwell_max_budget;
    u32 max_out_of_time[kScanTwoLmacs];
    u32 suspend_time[kScanTwoLmacs];
    u32 scan_priority;
    u8 passive_dwell[kScanTwoLmacs];
    u8 num_of_fragments[kScanTwoLmacs];
} __attribute__((packed));

struct scan_channel_params_v6 {
    u8 flags;
    u8 count;
    u8 n_aps_override[2];
    scan_channel_cfg_umac channel_config[67];
} __attribute__((packed));

struct scan_probe_params_v4 {
    scan_probe_req preq;
    u8 short_ssid_num;
    u8 bssid_num;
    u16 reserved;
    scan_ssid_ie direct_scan[kProbeOptionMax];
    u32 short_ssid[kScanShortSsidMaxSize];
    u8 bssid_array[kScanBssidMaxSize][6];
} __attribute__((packed));

struct scan_req_params_v14 {
    scan_general_params_v10 general_params;
    scan_channel_params_v6 channel_params;
    scan_periodic_parms_v1 periodic_params;
    scan_probe_params_v4 probe_params;
} __attribute__((packed));

struct scan_req_umac_v14 {
    u32 uid;
    u32 ooc_priority;
    scan_req_params_v14 scan_params;
} __attribute__((packed));
static_assert(sizeof(scan_req_umac_v14) == 1940);

struct scan_results_notif {
    u8 channel;
    u8 band;
    u8 probe_status;
    u8 num_probe_not_sent;
    u32 duration;
} __attribute__((packed));

struct umac_scan_abort {
    u32 uid;
    u32 flags;
} __attribute__((packed));
static_assert(sizeof(umac_scan_abort) == 8);

struct umac_scan_complete {
    u32 uid;
    u8 last_schedule;
    u8 last_iter;
    u8 status;
    u8 ebs_status;
    u32 time_from_last_iter;
    u32 reserved;
} __attribute__((packed));
static_assert(sizeof(umac_scan_complete) == 16);

struct umac_scan_iter_complete_notif {
    u32 uid;
    u8 scanned_channels;
    u8 status;
    u8 bt_status;
    u8 last_channel;
    u32 tsf_low;
    u32 tsf_high;
    scan_results_notif results[];
} __attribute__((packed));
static_assert(sizeof(umac_scan_iter_complete_notif) == 16);

// PHY context and RLC configuration.
// The wide channel layout, which firmware with ULTRA_HB_CHANNELS expects.
struct fw_channel_info {
    u32 channel;
    u8 band;
    u8 width;
    u8 ctrl_pos;
    u8 reserved;
} __attribute__((packed));

struct phy_context_cmd_uhb {
    u32 id_and_color;
    u32 action;
    fw_channel_info ci;
    u32 lmac_id;
    u32 rxchain_info;
    u32 dsp_cfg_flags;
    u32 reserved;
} __attribute__((packed));
static_assert(sizeof(phy_context_cmd_uhb) == 32);

struct rlc_properties {
    u32 rx_chain_info;
    u32 reserved;
} __attribute__((packed));

struct sad_properties {
    u32 chain_a_sad_mode;
    u32 chain_b_sad_mode;
    u32 mac_id;
    u32 reserved;
} __attribute__((packed));

struct rlc_config_cmd {
    u32 phy_id;
    rlc_properties rlc;
    sad_properties sad;
    u8 flags;
    u8 reserved[3];
} __attribute__((packed));
static_assert(sizeof(rlc_config_cmd) == 32);

// MAC context and its station data.
struct ac_qos {
    u16 cw_min;
    u16 cw_max;
    u8 aifsn;
    u8 fifos_mask;
    u16 edca_txop;
} __attribute__((packed));

struct mac_data_ap {
    u32 beacon_time;
    u64 beacon_tsf;
    u32 bi;
    u32 bi_reciprocal;
    u32 dtim_interval;
    u32 dtim_reciprocal;
    u32 mcast_qid;
    u32 beacon_template;
} __attribute__((packed));

struct mac_data_ibss {
    u32 beacon_time;
    u64 beacon_tsf;
    u32 bi;
    u32 bi_reciprocal;
    u32 beacon_template;
} __attribute__((packed));

struct mac_data_sta {
    u32 is_assoc;
    u32 dtim_time;
    u64 dtim_tsf;
    u32 bi;
    u32 reserved1;
    u32 dtim_interval;
    u32 data_policy;
    u32 listen_interval;
    u32 assoc_id;
    u32 assoc_beacon_arrive_time;
} __attribute__((packed));

struct mac_data_go {
    mac_data_ap ap;
    u32 ctwin;
    u32 opp_ps_enabled;
} __attribute__((packed));

struct mac_data_p2p_sta {
    mac_data_sta sta;
    u32 ctwin;
} __attribute__((packed));

struct mac_data_pibss {
    u32 stats_interval;
} __attribute__((packed));

struct mac_data_p2p_dev {
    u32 is_disc_extended;
} __attribute__((packed));

struct mac_ctx_cmd {
    u32 id_and_color;
    u32 action;
    u32 mac_type;
    u32 tsf_id;
    u8 node_addr[6];
    u16 reserved_for_node_addr;
    u8 bssid_addr[6];
    u16 reserved_for_bssid_addr;
    u32 cck_rates;
    u32 ofdm_rates;
    u32 protection_flags;
    u32 cck_short_preamble;
    u32 short_slot;
    u32 filter_flags;
    u32 qos_flags;
    ac_qos ac[kAcNum + 1];
    union {
        mac_data_ap ap;
        mac_data_go go;
        mac_data_sta sta;
        mac_data_p2p_sta p2p_sta;
        mac_data_p2p_dev p2p_dev;
        mac_data_pibss pibss;
        mac_data_ibss ibss;
    };
} __attribute__((packed));
static_assert(sizeof(mac_ctx_cmd) == 148);

struct binding_cmd {
    u32 id_and_color;
    u32 action;
    u32 macs[kMaxMacsInBinding];
    u32 phy;
    u32 lmac_id;
} __attribute__((packed));
static_assert(sizeof(binding_cmd) == 28);

struct add_sta_cmd {
    u8 add_modify;
    u8 awake_acs;
    u16 tid_disable_tx;
    u32 mac_id_n_color;
    u8 addr[6];
    u16 reserved2;
    u8 sta_id;
    u8 modify_mask;
    u16 reserved3;
    u32 station_flags;
    u32 station_flags_msk;
    u8 add_immediate_ba_tid;
    u8 remove_immediate_ba_tid;
    u16 add_immediate_ba_ssn;
    u16 sleep_tx_count;
    u8 sleep_state_flags;
    u8 station_type;
    u16 assoc_id;
    u16 beamform_flags;
    u32 tfd_queue_msk;
    u16 rx_ba_window;
    u8 sp_length;
    u8 uapsd_acs;
} __attribute__((packed));
static_assert(sizeof(add_sta_cmd) == 48);

struct session_prot_cmd {
    u32 id_and_color;
    u32 action;
    u32 conf_id;
    u32 duration_tu;
    u32 repetition_count;
    u32 interval;
} __attribute__((packed));
static_assert(sizeof(session_prot_cmd) == 24);

struct session_prot_notif {
    u32 mac_id;
    u32 status;
    u32 start;
    u32 conf_id;
} __attribute__((packed));
static_assert(sizeof(session_prot_notif) == 16);

struct sf_cfg_cmd {
    u32 state;
    u32 watermark[kSfTransientStatesNumber];
    u32 long_delay_timeouts[kSfNumScenario][kSfNumTimeoutTypes];
    u32 full_on_timeouts[kSfNumScenario][kSfNumTimeoutTypes];
} __attribute__((packed));
static_assert(sizeof(sf_cfg_cmd) == 92);

struct mcast_filter_cmd {
    u8 filter_own;
    u8 port_id;
    u8 count;
    u8 pass_all;
    u8 bssid[6];
    u8 reserved[2];
    u8 addr_list[0];
} __attribute__((packed));
static_assert(sizeof(mcast_filter_cmd) == 12);

struct tlc_config_cmd_v4 {
    u8 sta_id;
    u8 reserved1[3];
    u8 max_ch_width;
    u8 mode;
    u8 chains;
    u8 sgi_ch_width_supp;
    u16 flags;
    u16 non_ht_rates;
    u16 ht_rates[kTlcNssMax][kTlcMcsPerBwNumV4];
    u16 max_mpdu_len;
    u16 max_tx_op;
} __attribute__((packed));
static_assert(sizeof(tlc_config_cmd_v4) == 28);

struct tlc_update_notif {
    u8 sta_id;
    u8 reserved[3];
    u32 flags;
    u32 rate;
    u32 amsdu_size;
    u32 amsdu_enabled;
} __attribute__((packed));
static_assert(sizeof(tlc_update_notif) == 20);

// Scheduler queue, transmit path and receive notifications.
struct scd_queue_cfg_cmd {
    u32 operation;
    union {
        struct {
            u32 sta_mask;
            u8 tid;
            u8 reserved[3];
            u32 flags;
            u32 cb_size;
            u64 bc_dram_addr;
            u64 tfdq_dram_addr;
        } __attribute__((packed)) add;
        struct {
            u32 sta_mask;
            u32 tid;
        } __attribute__((packed)) remove;
        struct {
            u32 old_sta_mask;
            u32 tid;
            u32 new_sta_mask;
        } __attribute__((packed)) modify;
    } __attribute__((packed)) u;
} __attribute__((packed));
static_assert(sizeof(scd_queue_cfg_cmd) == 36);

struct tx_queue_cfg_rsp {
    u16 queue_number;
    u16 flags;
    u16 write_pointer;
    u16 reserved;
} __attribute__((packed));
static_assert(sizeof(tx_queue_cfg_rsp) == 8);

struct tx_path_flush_cmd {
    u32 sta_id;
    u16 tid_mask;
    u16 reserved;
} __attribute__((packed));
static_assert(sizeof(tx_path_flush_cmd) == 8);

struct rm_sta_cmd {
    u8 sta_id;
    u8 reserved[3];
} __attribute__((packed));
static_assert(sizeof(rm_sta_cmd) == 4);

struct dram_sec_info {
    u32 pn_low;
    u16 pn_high;
    u16 aux_info;
} __attribute__((packed));

struct tx_cmd_gen2 {
    u16 len;
    u16 offload_assist;
    u32 flags;
    dram_sec_info dram_info;
    u32 rate_n_flags;
    u8 hdr[0];
} __attribute__((packed));
static_assert(sizeof(tx_cmd_gen2) == 20);

struct agg_tx_status {
    u16 status;
    u16 sequence;
} __attribute__((packed));

struct tx_resp {
    u8 frame_count;
    u8 bt_kill_count;
    u8 failure_rts;
    u8 failure_frame;
    u32 initial_rate;
    u16 wireless_media_time;
    u8 pa_status;
    u8 pa_integ_res_a[3];
    u8 pa_integ_res_b[3];
    u8 pa_integ_res_c[3];
    u16 measurement_req_id;
    u8 reduced_tpc;
    u8 reserved;
    u32 tfd_info;
    u16 seq_ctl;
    u16 byte_cnt;
    u8 tlc_info;
    u8 ra_tid;
    u16 frame_ctrl;
    u16 tx_queue;
    u16 reserved2;
    agg_tx_status status;
} __attribute__((packed));
static_assert(sizeof(tx_resp) == 44);

struct missed_beacons_notif {
    u32 mac_id;
    u32 consec_missed_beacons_since_last_rx;
    u32 consec_missed_beacons;
    u32 num_expected_beacons;
    u32 num_recvd_beacons;
} __attribute__((packed));
static_assert(sizeof(missed_beacons_notif) == 20);

struct mcc_chub_notif {
    u16 mcc;
    u8 source_id;
    u8 reserved1;
} __attribute__((packed));
static_assert(sizeof(mcc_chub_notif) == 4);

struct error_resp {
    u32 error_type;
    u8 cmd_id;
    u8 reserved1;
    u16 bad_cmd_seq_num;
    u32 error_service;
    u64 timestamp;
} __attribute__((packed));
static_assert(sizeof(error_resp) == 20);

}
