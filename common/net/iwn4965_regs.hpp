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
 * Ported from OpenBSD sys/dev/pci/if_iwnreg.h 1.60.
 *
 * Copyright (c) 2007, 2008
 *	Damien Bergamini <damien.bergamini@free.fr>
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

// The Intel 4965AGN's registers, the layout of its rings and commands, and
// the tables its driver indexes. The constants keep the names of
// if_iwnreg.h without the IWN_ prefix; the structures drop the iwn_ prefix
// and keep their field names. Plain data, so it runs on the host as in the
// kernel.

namespace hombre::net::iwn {

// IWN_TX_RING_COUNT, IWN_TX_RING_LOMARK, IWN_TX_RING_HIMARK,
// IWN_RX_RING_COUNT_LOG and IWN_RX_RING_COUNT.
inline constexpr u32 kTxRingCount = 256;
inline constexpr u32 kTxRingLomark = 192;
inline constexpr u32 kTxRingHimark = 224;
inline constexpr u32 kRxRingCountLog = 6;
inline constexpr u32 kRxRingCount = 1u << kRxRingCountLog;

// IWN4965_NTXQUEUES, IWN4965_FIRST_AGG_TXQUEUE and IWN4965_NDMACHNLS.
inline constexpr u32 k4965Ntxqueues = 16;
inline constexpr u32 k4965FirstAggTxqueue = 7;
inline constexpr u32 k4965Ndmachnls = 7;

// IWN_SRVC_DMACHNL.
inline constexpr u32 kSrvcDmachnl = 9;

// IWN_ICT_SIZE and IWN_ICT_COUNT.
inline constexpr u32 kIctSize = 4096;
inline constexpr u32 kIctCount = kIctSize / sizeof(u32);

// IWN_MAX_SCATTER and IWN_RBUF_SIZE.
inline constexpr u32 kMaxScatter = 20;
inline constexpr u32 kRbufSize = 4 * 1024;

// IWN_LOADDR and IWN_HIADDR, the halves of a 36-bit DMA address.
constexpr u32 loaddr(u64 paddr) { return static_cast<u32>(paddr); }
constexpr u32 hiaddr(u64 paddr) { return static_cast<u32>(paddr >> 32) & 0xFu; }

// IWN_PCI_BAR0.
inline constexpr u32 kPciBar0 = 0x10;

// IWN_HW_IF_CONFIG, IWN_INT_COALESCING, IWN_INT_PERIODIC, IWN_INT,
// IWN_INT_MASK, IWN_FH_INT, IWN_RESET, IWN_GP_CNTRL, IWN_HW_REV, IWN_EEPROM,
// IWN_EEPROM_GP, IWN_OTP_GP, IWN_GIO, IWN_GP_DRIVER, IWN_UCODE_GP1_CLR,
// IWN_LED, IWN_DRAM_INT_TBL, IWN_SHADOW_REG_CTRL, IWN_GIO_CHICKEN,
// IWN_ANA_PLL, IWN_HW_REV_WA, IWN_DBG_HPET_MEM, IWN_DBG_LINK_PWR_MGMT,
// IWN_MEM_RADDR, IWN_MEM_WADDR, IWN_MEM_WDATA, IWN_MEM_RDATA, IWN_PRPH_WADDR,
// IWN_PRPH_RADDR, IWN_PRPH_WDATA, IWN_PRPH_RDATA and IWN_HBUS_TARG_WRPTR.
inline constexpr u32 kHwIfConfig = 0x000;
inline constexpr u32 kIntCoalescing = 0x004;
inline constexpr u32 kIntPeriodic = 0x005;
inline constexpr u32 kInt = 0x008;
inline constexpr u32 kIntMask = 0x00C;
inline constexpr u32 kFhInt = 0x010;
inline constexpr u32 kReset = 0x020;
inline constexpr u32 kGpCntrl = 0x024;
inline constexpr u32 kHwRev = 0x028;
inline constexpr u32 kEeprom = 0x02C;
inline constexpr u32 kEepromGp = 0x030;
inline constexpr u32 kOtpGp = 0x034;
inline constexpr u32 kGio = 0x03C;
inline constexpr u32 kGpDriver = 0x050;
inline constexpr u32 kUcodeGp1Clr = 0x05C;
inline constexpr u32 kLed = 0x094;
inline constexpr u32 kDramIntTbl = 0x0A0;
inline constexpr u32 kShadowRegCtrl = 0x0A8;
inline constexpr u32 kGioChicken = 0x100;
inline constexpr u32 kAnaPll = 0x20C;
inline constexpr u32 kHwRevWa = 0x22C;
inline constexpr u32 kDbgHpetMem = 0x240;
inline constexpr u32 kDbgLinkPwrMgmt = 0x250;
inline constexpr u32 kMemRaddr = 0x40C;
inline constexpr u32 kMemWaddr = 0x410;
inline constexpr u32 kMemWdata = 0x418;
inline constexpr u32 kMemRdata = 0x41C;
inline constexpr u32 kPrphWaddr = 0x444;
inline constexpr u32 kPrphRaddr = 0x448;
inline constexpr u32 kPrphWdata = 0x44C;
inline constexpr u32 kPrphRdata = 0x450;
inline constexpr u32 kHbusTargWrptr = 0x460;

// IWN_FH_TFBD_CTRL0, IWN_FH_TFBD_CTRL1, IWN_FH_KW_ADDR, IWN_FH_SRAM_ADDR,
// IWN_FH_CBBC_QUEUE, IWN_FH_STATUS_WPTR, IWN_FH_RX_BASE, IWN_FH_RX_WPTR,
// IWN_FH_RX_CONFIG, IWN_FH_RX_STATUS, IWN_FH_TX_CONFIG, IWN_FH_TXBUF_STATUS,
// IWN_FH_TX_CHICKEN and IWN_FH_TX_STATUS.
inline constexpr u32 kFhKwAddr = 0x197C;
inline constexpr u32 kFhStatusWptr = 0x1BC0;
inline constexpr u32 kFhRxBase = 0x1BC4;
inline constexpr u32 kFhRxWptr = 0x1BC8;
inline constexpr u32 kFhRxConfig = 0x1C00;
inline constexpr u32 kFhRxStatus = 0x1C44;
inline constexpr u32 kFhTxChicken = 0x1E98;
inline constexpr u32 kFhTxStatus = 0x1EB0;
constexpr u32 fh_tfbd_ctrl0(u32 qid) { return 0x1900 + qid * 8; }
constexpr u32 fh_tfbd_ctrl1(u32 qid) { return 0x1904 + qid * 8; }
constexpr u32 fh_sram_addr(u32 qid) { return 0x19A4 + qid * 4; }
constexpr u32 fh_cbcc_queue(u32 qid) { return 0x19D0 + qid * 4; }
constexpr u32 fh_tx_config(u32 qid) { return 0x1D00 + qid * 32; }
constexpr u32 fh_txbuf_status(u32 qid) { return 0x1D08 + qid * 32; }
constexpr u32 fh_tx_status_idle(u32 channel) { return 1u << (channel + 16); }

// IWN_SCHED_BASE, IWN_SCHED_SRAM_ADDR, IWN4965_SCHED_DRAM_ADDR,
// IWN4965_SCHED_TXFACT, IWN4965_SCHED_QUEUE_RDPTR, IWN4965_SCHED_QCHAIN_SEL,
// IWN4965_SCHED_INTR_MASK and IWN4965_SCHED_QUEUE_STATUS.
inline constexpr u32 kSchedBase = 0xA02C00;
inline constexpr u32 kSchedSramAddr = kSchedBase + 0x000;
inline constexpr u32 k4965SchedDramAddr = kSchedBase + 0x010;
inline constexpr u32 k4965SchedTxfact = kSchedBase + 0x01C;
inline constexpr u32 k4965SchedQchainSel = kSchedBase + 0x0D0;
inline constexpr u32 k4965SchedIntrMask = kSchedBase + 0x0E4;
constexpr u32 sched_queue_rdptr_4965(u32 qid) { return kSchedBase + 0x064 + qid * 4; }
constexpr u32 sched_queue_status_4965(u32 qid) { return kSchedBase + 0x104 + qid * 4; }

// IWN4965_SCHED_CTX_OFF, IWN4965_SCHED_CTX_LEN, IWN4965_SCHED_QUEUE_OFFSET
// and IWN4965_SCHED_TRANS_TBL, all offsets in the scheduler's SRAM.
inline constexpr u32 k4965SchedCtxOff = 0x380;
inline constexpr u32 k4965SchedCtxLen = 416;
constexpr u32 sched_queue_offset_4965(u32 qid) { return 0x380 + qid * 8; }
constexpr u32 sched_trans_tbl_4965(u32 qid) { return 0x500 + qid * 2; }

// IWN_APMG_CLK_CTRL, IWN_APMG_CLK_EN, IWN_APMG_CLK_DIS, IWN_APMG_PS,
// IWN_APMG_DIGITAL_SVR, IWN_APMG_ANALOG_SVR, IWN_APMG_PCI_STT, IWN_BSM_WR_CTRL,
// IWN_BSM_WR_MEM_SRC, IWN_BSM_WR_MEM_DST, IWN_BSM_WR_DWCOUNT,
// IWN_BSM_DRAM_TEXT_ADDR, IWN_BSM_DRAM_TEXT_SIZE, IWN_BSM_DRAM_DATA_ADDR,
// IWN_BSM_DRAM_DATA_SIZE and IWN_BSM_SRAM_BASE, all in NIC internal memory.
inline constexpr u32 kApmgClkCtrl = 0x3000;
inline constexpr u32 kApmgClkEn = 0x3004;
inline constexpr u32 kApmgClkDis = 0x3008;
inline constexpr u32 kApmgPs = 0x300C;
inline constexpr u32 kApmgDigitalSvr = 0x3058;
inline constexpr u32 kApmgAnalogSvr = 0x306C;
inline constexpr u32 kApmgPciStt = 0x3010;
inline constexpr u32 kBsmWrCtrl = 0x3400;
inline constexpr u32 kBsmWrMemSrc = 0x3404;
inline constexpr u32 kBsmWrMemDst = 0x3408;
inline constexpr u32 kBsmWrDwcount = 0x340C;
inline constexpr u32 kBsmDramTextAddr = 0x3490;
inline constexpr u32 kBsmDramTextSize = 0x3494;
inline constexpr u32 kBsmDramDataAddr = 0x3498;
inline constexpr u32 kBsmDramDataSize = 0x349C;
inline constexpr u32 kBsmSramBase = 0x3800;

// IWN_HW_IF_CONFIG_*.
inline constexpr u32 kHwIfConfig4965R = 1u << 4;
inline constexpr u32 kHwIfConfigMacSi = 1u << 8;
inline constexpr u32 kHwIfConfigRadioSi = 1u << 9;
inline constexpr u32 kHwIfConfigEepromLocked = 1u << 21;
inline constexpr u32 kHwIfConfigNicReady = 1u << 22;
inline constexpr u32 kHwIfConfigHapWakeL1a = 1u << 23;
inline constexpr u32 kHwIfConfigPrepareDone = 1u << 25;
inline constexpr u32 kHwIfConfigPrepare = 1u << 27;

// IWN_INT_PERIODIC_DIS and IWN_INT_PERIODIC_ENA.
inline constexpr u32 kIntPeriodicDis = 0x00;
inline constexpr u32 kIntPeriodicEna = 0xFF;

// IWN_PRPH_DWORD.
inline constexpr u32 kPrphDword = 3u << 24;

// IWN_FW_TEXT_BASE and IWN_FW_DATA_BASE.
inline constexpr u32 kFwTextBase = 0x00000000;
inline constexpr u32 kFwDataBase = 0x00800000;

// IWN_RESET_*.
inline constexpr u32 kResetNevo = 1u << 0;
inline constexpr u32 kResetSw = 1u << 7;
inline constexpr u32 kResetMasterDisabled = 1u << 8;
inline constexpr u32 kResetStopMaster = 1u << 9;
inline constexpr u32 kResetLinkPwrMgmtDis = 1u << 31;

// IWN_GP_CNTRL_*.
inline constexpr u32 kGpCntrlMacAccessEna = 1u << 0;
inline constexpr u32 kGpCntrlMacClockReady = 1u << 0;
inline constexpr u32 kGpCntrlInitDone = 1u << 2;
inline constexpr u32 kGpCntrlMacAccessReq = 1u << 3;
inline constexpr u32 kGpCntrlSleep = 1u << 4;
inline constexpr u32 kGpCntrlRfkill = 1u << 27;

// IWN_HW_REV_TYPE_SHIFT, IWN_HW_REV_TYPE_MASK and IWN_HW_REV_TYPE_4965.
inline constexpr u32 kHwRevTypeShift = 4;
inline constexpr u32 kHwRevTypeMask = 0x000001F0;
inline constexpr u32 kHwRevType4965 = 0;

// IWN_GIO_CHICKEN_*, IWN_GIO_* and IWN_GP_DRIVER_RADIO_2X2_IPA.
inline constexpr u32 kGioChickenL1aNoL0sRx = 1u << 23;
inline constexpr u32 kGioChickenDisL0sTimer = 1u << 29;
inline constexpr u32 kGioL0sEna = 1u << 1;
inline constexpr u32 kGpDriverRadio2x2Ipa = 2u << 0;

// IWN_UCODE_GP1_*.
inline constexpr u32 kUcodeGp1Rfkill = 1u << 1;
inline constexpr u32 kUcodeGp1CmdBlocked = 1u << 2;
inline constexpr u32 kUcodeGp1CtempStopRf = 1u << 3;

// IWN_LED_*.
inline constexpr u32 kLedBsmCtrl = 1u << 5;
inline constexpr u32 kLedOff = 0x00000038;
inline constexpr u32 kLedOn = 0x00000078;

// IWN_DRAM_INT_TBL_*.
inline constexpr u32 kDramIntTblWrapCheck = 1u << 27;
inline constexpr u32 kDramIntTblEnable = 1u << 31;

// IWN_ANA_PLL_INIT.
inline constexpr u32 kAnaPllInit = 0x00880300;

// IWN_FH_RX_STATUS_IDLE.
inline constexpr u32 kFhRxStatusIdle = 1u << 24;

// IWN_BSM_WR_CTRL_*.
inline constexpr u32 kBsmWrCtrlStartEn = 1u << 30;
inline constexpr u32 kBsmWrCtrlStart = 1u << 31;

// IWN_INT_ALIVE, IWN_INT_WAKEUP, IWN_INT_SW_RX, IWN_INT_CT_REACHED,
// IWN_INT_RF_TOGGLED, IWN_INT_SW_ERR, IWN_INT_SCHED, IWN_INT_FH_TX,
// IWN_INT_RX_PERIODIC, IWN_INT_HW_ERR, IWN_INT_FH_RX and IWN_INT_MASK_DEF.
inline constexpr u32 kIntAlive = 1u << 0;
inline constexpr u32 kIntWakeup = 1u << 1;
inline constexpr u32 kIntSwRx = 1u << 3;
inline constexpr u32 kIntCtReached = 1u << 6;
inline constexpr u32 kIntRfToggled = 1u << 7;
inline constexpr u32 kIntSwErr = 1u << 25;
inline constexpr u32 kIntSched = 1u << 26;
inline constexpr u32 kIntFhTx = 1u << 27;
inline constexpr u32 kIntRxPeriodic = 1u << 28;
inline constexpr u32 kIntHwErr = 1u << 29;
inline constexpr u32 kIntFhRx = 1u << 31;
inline constexpr u32 kIntMaskDef = kIntSwErr | kIntHwErr | kIntFhTx | kIntFhRx |
                                  kIntAlive | kIntWakeup | kIntSwRx | kIntCtReached |
                                  kIntRfToggled;

// IWN_FH_INT_TX_CHNL, IWN_FH_INT_RX_CHNL, IWN_FH_INT_HI_PRIOR, IWN_FH_INT_TX
// and IWN_FH_INT_RX.
constexpr u32 fh_int_tx_chnl(u32 channel) { return 1u << channel; }
constexpr u32 fh_int_rx_chnl(u32 channel) { return 1u << (channel + 16); }
inline constexpr u32 kFhIntHiPrior = 1u << 30;
inline constexpr u32 kFhIntTx = fh_int_tx_chnl(0) | fh_int_tx_chnl(1);
inline constexpr u32 kFhIntRx = fh_int_rx_chnl(0) | fh_int_rx_chnl(1) | kFhIntHiPrior;

// IWN_FH_TX_CONFIG_DMA_PAUSE, IWN_FH_TX_CONFIG_DMA_ENA,
// IWN_FH_TX_CONFIG_CIRQ_HOST_ENDTFD and IWN_FH_TX_CONFIG_DMA_CREDIT_ENA.
inline constexpr u32 kFhTxConfigDmaPause = 0;
inline constexpr u32 kFhTxConfigDmaEna = 1u << 31;
inline constexpr u32 kFhTxConfigCirqHostEndtfd = 1u << 20;
inline constexpr u32 kFhTxConfigDmaCreditEna = 1u << 3;

// IWN_FH_TXBUF_STATUS_TBNUM, IWN_FH_TXBUF_STATUS_TBIDX and
// IWN_FH_TXBUF_STATUS_TFBD_VALID.
constexpr u32 fh_txbuf_status_tbnum(u32 value) { return value << 20; }
constexpr u32 fh_txbuf_status_tbidx(u32 value) { return value << 12; }
inline constexpr u32 kFhTxbufStatusTfbdValid = 3;

// IWN_FH_TX_CHICKEN_SCHED_RETRY.
inline constexpr u32 kFhTxChickenSchedRetry = 1u << 1;

// IWN_FH_RX_CONFIG_ENA, IWN_FH_RX_CONFIG_NRBD, IWN_FH_RX_CONFIG_RB_SIZE_8K,
// IWN_FH_RX_CONFIG_SINGLE_FRAME, IWN_FH_RX_CONFIG_IRQ_DST_HOST,
// IWN_FH_RX_CONFIG_RB_TIMEOUT and IWN_FH_RX_CONFIG_IGN_RXF_EMPTY.
inline constexpr u32 kFhRxConfigEna = 1u << 31;
constexpr u32 fh_rx_config_nrbd(u32 value) { return value << 20; }
inline constexpr u32 kFhRxConfigRbSize8k = 1u << 16;
inline constexpr u32 kFhRxConfigSingleFrame = 1u << 15;
inline constexpr u32 kFhRxConfigIrqDstHost = 1u << 12;
constexpr u32 fh_rx_config_rb_timeout(u32 value) { return value << 4; }
inline constexpr u32 kFhRxConfigIgnRxfEmpty = 1u << 2;

// IWN_EEPROM_READ_VALID and IWN_EEPROM_CMD.
inline constexpr u32 kEepromReadValid = 1u << 0;
inline constexpr u32 kEepromCmd = 1u << 1;

// IWN_EEPROM_GP_IF_OWNER.
inline constexpr u32 kEepromGpIfOwner = 0x00000180;

// IWN_OTP_GP_*.
inline constexpr u32 kOtpGpDevSelOtp = 1u << 16;
inline constexpr u32 kOtpGpRelativeAccess = 1u << 17;
inline constexpr u32 kOtpGpEccCorrStts = 1u << 20;
inline constexpr u32 kOtpGpEccUncorrStts = 1u << 21;

// IWN4965_TXQ_STATUS_ACTIVE, IWN4965_TXQ_STATUS_INACTIVE,
// IWN4965_TXQ_STATUS_AGGR_ENA and IWN4965_TXQ_STATUS_CHGACT.
inline constexpr u32 k4965TxqStatusActive = 0x0007FC01;
inline constexpr u32 k4965TxqStatusInactive = 0x0007FC00;
inline constexpr u32 k4965TxqStatusAggrEna = (1u << 5) | (1u << 8);
inline constexpr u32 k4965TxqStatusChgact = 1u << 10;

// IWN_APMG_CLK_CTRL_*.
inline constexpr u32 kApmgClkCtrlDmaClkRqt = 1u << 9;
inline constexpr u32 kApmgClkCtrlBsmClkRqt = 1u << 11;

// IWN_APMG_PS_*.
inline constexpr u32 kApmgPsEarlyPwroffDis = 1u << 22;
constexpr u32 apmg_ps_pwr_src(u32 value) { return value << 24; }
inline constexpr u32 kApmgPsPwrSrcVmain = 0;
inline constexpr u32 kApmgPsPwrSrcVaux = 2;
inline constexpr u32 kApmgPsPwrSrcMask = apmg_ps_pwr_src(3);
inline constexpr u32 kApmgPsResetReq = 1u << 26;

// IWN_APMG_DIGITAL_SVR_*.
constexpr u32 apmg_digital_svr_voltage(u32 value) { return (value & 0xFu) << 5; }
inline constexpr u32 kApmgDigitalSvrVoltageMask = apmg_digital_svr_voltage(0xF);

// IWN_APMG_PCI_STT_L1A_DIS.
inline constexpr u32 kApmgPciSttL1aDis = 1u << 11;

// IWN_FW_UPDATED.
inline constexpr u32 kFwUpdated = 1u << 31;

// IWN_SCHED_WINSZ, IWN_SCHED_LIMIT, IWN4965_SCHED_COUNT and IWN4965_SCHEDSZ.
inline constexpr u32 kSchedWinsz = 64;
inline constexpr u32 kSchedLimit = 64;
inline constexpr u32 k4965SchedCount = 512;
inline constexpr u32 k4965Schedsz = k4965Ntxqueues * k4965SchedCount * 2;

// IWN4965_FW_TEXT_MAXSZ, IWN4965_FW_DATA_MAXSZ, IWN_FW_BOOT_TEXT_MAXSZ and
// IWN4965_FWSZ.
inline constexpr u32 k4965FwTextMaxsz = 96 * 1024;
inline constexpr u32 k4965FwDataMaxsz = 40 * 1024;
inline constexpr u32 kFwBootTextMaxsz = 1024;
inline constexpr u32 k4965Fwsz = k4965FwTextMaxsz + k4965FwDataMaxsz;

// struct iwn_tx_desc.
struct TxDesc {
    u8 reserved1[3];
    u8 nsegs;
    struct {
        u32 addr;
        u16 len;
    } __attribute__((packed)) segs[kMaxScatter];
    u32 reserved2;
} __attribute__((packed));
static_assert(sizeof(TxDesc) == 128);

// struct iwn_rx_status.
struct RxStatus {
    u16 closed_count;
    u16 closed_rx_count;
    u16 finished_count;
    u16 finished_rx_count;
    u32 reserved[2];
} __attribute__((packed));
static_assert(sizeof(RxStatus) == 16);

// IWN_RX_DESC_LEN_MASK, IWN_RX_DESC_LEN_SHIFT, IWN_RX_DESC_FLAG_FLUSH_RB_REQ,
// IWN_RX_DESC_FLAG_IGNORE_TC and IWN_RX_DESC_FLAG_FAST_IRQ.
inline constexpr u32 kRxDescLenMask = 0x00003FFF;
inline constexpr u32 kRxDescLenShift = 0;
inline constexpr u32 kRxDescFlagFlushRbReq = 0x80000000;
inline constexpr u32 kRxDescFlagIgnoreTc = 0x40000000;
inline constexpr u32 kRxDescFlagFastIrq = 0x20000000;

// IWN_UC_READY, IWN_ADD_NODE_DONE, IWN_TX_DONE and the other notification
// types the 4965 sends.
inline constexpr u8 kUcReady = 1;
inline constexpr u8 kAddNodeDone = 24;
inline constexpr u8 kTxDone = 28;
inline constexpr u8 kStartScan = 130;
inline constexpr u8 kStopScan = 132;
inline constexpr u8 kRxStatistics = 156;
inline constexpr u8 kBeaconStatistics = 157;
inline constexpr u8 kStateChanged = 161;
inline constexpr u8 kBeaconMissed = 162;
inline constexpr u8 kRxPhy = 192;
inline constexpr u8 kMpduRxDone = 193;
inline constexpr u8 kRxDone = 195;
inline constexpr u8 kRxCompressedBa = 197;

// struct iwn_rx_desc.
struct RxDesc {
    u32 len;
    u8 type;
    u8 flags;
    u8 idx;
    u8 qid;
} __attribute__((packed));
static_assert(sizeof(RxDesc) == 8);

// IWN_RX_NO_CRC_ERR, IWN_RX_NO_OVFL_ERR, IWN_RX_NOERROR, IWN_RX_MPDU_MIC_OK,
// IWN_RX_CIPHER_MASK, IWN_RX_CIPHER_CCMP, IWN_RX_MPDU_DEC,
// IWN_RX_DECRYPT_MASK and IWN_RX_DECRYPT_OK.
inline constexpr u32 kRxNoCrcErr = 1u << 0;
inline constexpr u32 kRxNoOvflErr = 1u << 1;
inline constexpr u32 kRxNoerror = kRxNoCrcErr | kRxNoOvflErr;
inline constexpr u32 kRxMpduMicOk = 1u << 6;
inline constexpr u32 kRxCipherMask = 7u << 8;
inline constexpr u32 kRxCipherCcmp = 2u << 8;
inline constexpr u32 kRxMpduDec = 1u << 11;
inline constexpr u32 kRxDecryptMask = 3u << 11;
inline constexpr u32 kRxDecryptOk = 3u << 11;

// IWN_CMD_*; the 5000-and-later commands are left out.
inline constexpr u8 kCmdRxon = 16;
inline constexpr u8 kCmdRxonAssoc = 17;
inline constexpr u8 kCmdEdcaParams = 19;
inline constexpr u8 kCmdTiming = 20;
inline constexpr u8 kCmdAddNode = 24;
inline constexpr u8 kCmdTxData = 28;
inline constexpr u8 kCmdLinkQuality = 78;
inline constexpr u8 kCmdSetLed = 72;
inline constexpr u8 kCmdSetPowerMode = 119;
inline constexpr u8 kCmdScan = 128;
inline constexpr u8 kCmdScanAbort = 129;
inline constexpr u8 kCmdTxpower = 151;
inline constexpr u8 kCmdBtCoex = 155;
inline constexpr u8 kCmdGetStatistics = 156;
inline constexpr u8 kCmdSetCriticalTemp = 164;
inline constexpr u8 kCmdSetSensitivity = 168;
inline constexpr u8 kCmdPhyCalib = 176;

// struct iwn_tx_cmd.
struct TxCmd {
    u8 code;
    u8 flags;
    u8 idx;
    u8 qid;
    u8 data[136];
} __attribute__((packed));
static_assert(sizeof(TxCmd) == 140);

// IWN_ANT_A, IWN_ANT_B, IWN_ANT_C, IWN_ANT_AB, IWN_ANT_BC and IWN_ANT_ABC.
inline constexpr u32 kAntA = 1u << 0;
inline constexpr u32 kAntB = 1u << 1;
inline constexpr u32 kAntC = 1u << 2;
inline constexpr u32 kAntAb = kAntA | kAntB;
inline constexpr u32 kAntBc = kAntB | kAntC;
inline constexpr u32 kAntAbc = kAntA | kAntB | kAntC;

// IWN_MODE_*.
inline constexpr u8 kModeHostap = 1;
inline constexpr u8 kModeSta = 3;
inline constexpr u8 kModeIbss = 4;
inline constexpr u8 kModeMonitor = 6;

// IWN_RXCHAIN_*.
inline constexpr u16 kRxchainDriverForce = 1u << 0;
constexpr u16 rxchain_valid(u16 value) { return static_cast<u16>((value & kAntAbc) << 1); }
constexpr u16 rxchain_force_sel(u16 value) { return static_cast<u16>((value & kAntAbc) << 4); }
constexpr u16 rxchain_force_mimo_sel(u16 value) {
    return static_cast<u16>((value & kAntAbc) << 7);
}
constexpr u16 rxchain_idle_count(u16 value) { return static_cast<u16>(value << 10); }
constexpr u16 rxchain_mimo_count(u16 value) { return static_cast<u16>(value << 12); }
inline constexpr u16 kRxchainMimoForce = 1u << 14;

// IWN_RXON_*.
inline constexpr u32 kRxon24ghz = 1u << 0;
inline constexpr u32 kRxonCck = 1u << 1;
inline constexpr u32 kRxonAuto = 1u << 2;
inline constexpr u32 kRxonTggProt = 1u << 3;
inline constexpr u32 kRxonShslot = 1u << 4;
inline constexpr u32 kRxonShpreamble = 1u << 5;
inline constexpr u32 kRxonNodiversity = 1u << 7;
inline constexpr u32 kRxonAntennaA = 1u << 8;
inline constexpr u32 kRxonAntennaB = 1u << 9;
inline constexpr u32 kRxonTsf = 1u << 15;
inline constexpr u32 kRxonHtHt40minus = 1u << 22;
constexpr u32 rxon_ht_protmode(u32 value) { return value << 23; }
inline constexpr u32 kRxonHtChanmodePure40 = 1u << 25;
inline constexpr u32 kRxonHtChanmodeMixed2040 = 2u << 25;
inline constexpr u32 kRxonCtsToSelf = 1u << 30;

// IWN_FILTER_*.
inline constexpr u32 kFilterPromisc = 1u << 0;
inline constexpr u32 kFilterCtl = 1u << 1;
inline constexpr u32 kFilterMulticast = 1u << 2;
inline constexpr u32 kFilterNodecrypt = 1u << 3;
inline constexpr u32 kFilterBss = 1u << 5;
inline constexpr u32 kFilterBeacon = 1u << 6;

// struct iwn_rxon.
struct Rxon {
    u8 myaddr[6];
    u16 reserved1;
    u8 bssid[6];
    u16 reserved2;
    u8 wlap[6];
    u16 reserved3;
    u8 mode;
    u8 air;
    u16 rxchain;
    u8 ofdm_mask;
    u8 cck_mask;
    u16 associd;
    u32 flags;
    u32 filter;
    u8 chan;
    u8 reserved4;
    u8 ht_single_mask;
    u8 ht_dual_mask;
    u8 ht_triple_mask;
    u8 reserved5;
    u16 acquisition;
    u16 reserved6;
} __attribute__((packed));
static_assert(sizeof(Rxon) == 50);
inline constexpr u32 kRxonSize4965 = sizeof(Rxon) - 6;
static_assert(kRxonSize4965 == 44);

// struct iwn4965_rxon_assoc.
struct Rxon4965Assoc {
    u32 flags;
    u32 filter;
    u8 ofdm_mask;
    u8 cck_mask;
    u8 ht_single_mask;
    u8 ht_dual_mask;
    u16 rxchain;
    u16 reserved;
} __attribute__((packed));
static_assert(sizeof(Rxon4965Assoc) == 16);

// struct iwn_cmd_timing.
struct CmdTiming {
    u64 tstamp;
    u16 bintval;
    u16 atim;
    u32 binitval;
    u16 lintval;
    u16 reserved;
} __attribute__((packed));
static_assert(sizeof(CmdTiming) == 20);

// IWN_NODE_UPDATE, IWN_ID_BSS, IWN4965_ID_BROADCAST, IWN_FLAG_SET_*,
// IWN_KFLAG_*, IWN_AMDPU_*, IWN_40MHZ_ENABLE and IWN_MIMO_DISABLE.
inline constexpr u8 kNodeUpdate = 1u << 0;
inline constexpr u8 kIdBss = 0;
inline constexpr u8 k4965IdBroadcast = 31;
inline constexpr u8 kFlagSetKey = 1u << 0;
inline constexpr u8 kFlagSetDisableTid = 1u << 1;
inline constexpr u8 kFlagSetTxrate = 1u << 2;
inline constexpr u8 kFlagSetAddba = 1u << 3;
inline constexpr u8 kFlagSetDelba = 1u << 4;
inline constexpr u16 kKflagCcmp = 1u << 1;
inline constexpr u16 kKflagMap = 1u << 3;
constexpr u16 kflag_kid(u16 kid) { return static_cast<u16>(kid << 8); }
inline constexpr u16 kKflagInvalid = 1u << 11;
inline constexpr u16 kKflagGroup = 1u << 14;
constexpr u32 amdpu_size_factor(u32 value) { return value << 19; }
inline constexpr u32 kAmdpuSizeFactorMask = 3u << 19;
inline constexpr u32 k40mhzEnable = 1u << 21;
inline constexpr u32 kMimoDisable = 1u << 22;
constexpr u32 amdpu_density(u32 value) { return value << 23; }
inline constexpr u32 kAmdpuDensityMask = 7u << 23;

// struct iwn4965_node_info.
struct NodeInfo4965 {
    u8 control;
    u8 reserved1[3];
    u8 macaddr[6];
    u16 reserved2;
    u8 id;
    u8 flags;
    u16 reserved3;
    u16 kflags;
    u8 tsc2;
    u8 reserved4;
    u16 ttak[5];
    u8 kid;
    u8 reserved5;
    u8 key[16];
    u32 htflags;
    u32 htmask;
    u16 disable_tid;
    u16 reserved6;
    u8 addba_tid;
    u8 delba_tid;
    u16 addba_ssn;
    u32 reserved7;
} __attribute__((packed));
static_assert(sizeof(NodeInfo4965) == 68);

// IWN_RFLAG_*.
inline constexpr u8 kRflagMcs = 1u << 0;
inline constexpr u8 kRflagCck = 1u << 1;
inline constexpr u8 kRflagGreenfield = 1u << 2;
inline constexpr u8 kRflagHt40 = 1u << 3;
inline constexpr u8 kRflagDuplicate = 1u << 4;
inline constexpr u8 kRflagSgi = 1u << 5;
constexpr u8 rflag_ant(u8 value) { return static_cast<u8>(value << 6); }

// IWN_TX_* command flags and IWN_CIPHER_*.
inline constexpr u32 kTxNeedRts = 1u << 1;
inline constexpr u32 kTxNeedCts = 1u << 2;
inline constexpr u32 kTxNeedAck = 1u << 3;
inline constexpr u32 kTxLinkq = 1u << 4;
inline constexpr u32 kTxImmBa = 1u << 6;
inline constexpr u32 kTxFullTxop = 1u << 7;
inline constexpr u32 kTxBtDisable = 1u << 12;
inline constexpr u32 kTxAutoSeq = 1u << 13;
inline constexpr u32 kTxMoreFrag = 1u << 14;
inline constexpr u32 kTxInsertTstamp = 1u << 16;
inline constexpr u32 kTxNeedPadding = 1u << 20;
inline constexpr u32 kTxAmpduCcmp = 1u << 22;
inline constexpr u8 kCipherWep40 = 1;
inline constexpr u8 kCipherCcmp = 2;
inline constexpr u8 kCipherTkip = 3;
inline constexpr u8 kCipherWep104 = 9;
inline constexpr u32 kLifetimeInfinite = 0xFFFFFFFF;

// struct iwn_cmd_data.
struct CmdData {
    u16 len;
    u16 lnext;
    u32 flags;
    u32 scratch;
    u8 plcp;
    u8 rflags;
    u16 xrflags;
    u8 id;
    u8 security;
    u8 linkq;
    u8 reserved2;
    u8 key[16];
    u16 fnext;
    u16 reserved3;
    u32 lifetime;
    u32 loaddr;
    u8 hiaddr;
    u8 rts_ntries;
    u8 data_ntries;
    u8 tid;
    u16 timeout;
    u16 txop;
} __attribute__((packed));
static_assert(sizeof(CmdData) == 56);

// IWN_MAX_TX_RETRIES and IWN_AMPDU_MAX_*.
inline constexpr u32 kMaxTxRetries = 16;
inline constexpr u8 kAmpduMaxUnlimited = 0;
inline constexpr u8 kAmpduMaxNoAgg = 1;
inline constexpr u8 kAmpduMax = 63;

// struct iwn_cmd_link_quality.
struct LinkQuality {
    u8 id;
    u8 reserved1;
    u16 ctl;
    u8 flags;
    u8 mimo;
    u8 antmsk_1stream;
    u8 antmsk_2stream;
    u8 ridx[4];
    u16 ampdu_limit;
    u8 ampdu_threshold;
    u8 ampdu_max;
    u32 reserved2;
    struct {
        u8 plcp;
        u8 rflags;
        u16 xrflags;
    } __attribute__((packed)) retry[kMaxTxRetries];
    u32 reserved3;
} __attribute__((packed));
static_assert(sizeof(LinkQuality) == 88);

// struct iwn_scan_essid.
struct ScanEssid {
    u8 id;
    u8 len;
    u8 data[32];
} __attribute__((packed));
static_assert(sizeof(ScanEssid) == 34);

// struct iwn_scan_hdr.
struct ScanHdr {
    u16 len;
    u8 reserved1;
    u8 nchan;
    u16 quiet_time;
    u16 quiet_threshold;
    u16 crc_threshold;
    u16 rxchain;
    u32 max_out;
    u32 pause_scan;
    u32 flags;
    u32 filter;
} __attribute__((packed));
static_assert(sizeof(ScanHdr) == 28);

// IWN_CHAN_*.
inline constexpr u32 kChanPassive = 0u << 0;
inline constexpr u32 kChanActive = 1u << 0;
constexpr u32 chan_npbreqs(u32 value) { return ((1u << value) - 1) << 1; }

// struct iwn_scan_chan.
struct ScanChan {
    u32 flags;
    u16 chan;
    u8 rf_gain;
    u8 dsp_gain;
    u16 active;
    u16 passive;
} __attribute__((packed));
static_assert(sizeof(ScanChan) == 12);

// IWN_RIDX_MAX.
inline constexpr u32 kRidxMax = 32;

// struct iwn4965_cmd_txpower.
struct TxPower4965 {
    u8 band;
    u8 reserved1;
    u8 chan;
    u8 reserved2;
    struct {
        u8 rf_gain[2];
        u8 dsp_gain[2];
    } __attribute__((packed)) power[kRidxMax + 1];
} __attribute__((packed));
static_assert(sizeof(TxPower4965) == 136);

// IWN_CTOK, IWN_KTOC and IWN_CTOMUK.
constexpr u32 ctok(u32 celsius) { return celsius + 273; }
constexpr u32 ktoc(u32 kelvin) { return kelvin - 273; }
constexpr u32 ctomuk(u32 celsius) { return celsius * 1000000 + 273150000; }

// struct iwn_critical_temp.
struct CriticalTemp {
    u32 reserved;
    u32 tempM;
    u32 tempR;
} __attribute__((packed));
static_assert(sizeof(CriticalTemp) == 12);

// IWN_PS_*.
inline constexpr u16 kPsAllowSleep = 1u << 0;
inline constexpr u16 kPsNotify = 1u << 1;
inline constexpr u16 kPsSleepOverDtim = 1u << 2;
inline constexpr u16 kPsPciPmgt = 1u << 3;
inline constexpr u16 kPsFastPd = 1u << 4;

// struct iwn_pmgt_cmd.
struct PmgtCmd {
    u16 flags;
    u8 keepalive;
    u8 debug;
    u32 rxtimeout;
    u32 txtimeout;
    u32 intval[5];
    u32 beacons;
} __attribute__((packed));
static_assert(sizeof(PmgtCmd) == 36);

// IWN_BT_COEX_*, IWN_BT_LEAD_TIME_DEF and IWN_BT_MAX_KILL_DEF.
inline constexpr u8 kBtCoexChanAnn = 1u << 0;
inline constexpr u8 kBtCoexBtPrio = 1u << 1;
inline constexpr u8 kBtCoex2Wire = 1u << 2;
inline constexpr u8 kBtLeadTimeDef = 30;
inline constexpr u8 kBtMaxKillDef = 5;

// struct iwn_bluetooth.
struct Bluetooth {
    u8 flags;
    u8 lead_time;
    u8 max_kill;
    u8 reserved;
    u32 kill_ack;
    u32 kill_cts;
} __attribute__((packed));
static_assert(sizeof(Bluetooth) == 12);

// IWN_SENSITIVITY_DEFAULTTBL and IWN_SENSITIVITY_WORKTBL.
inline constexpr u16 kSensitivityDefaulttbl = 0;
inline constexpr u16 kSensitivityWorktbl = 1;

// struct iwn_sensitivity_cmd.
struct SensitivityCmd {
    u16 which;
    u16 energy_cck;
    u16 energy_ofdm;
    u16 corr_ofdm_x1;
    u16 corr_ofdm_mrc_x1;
    u16 corr_cck_mrc_x4;
    u16 corr_ofdm_x4;
    u16 corr_ofdm_mrc_x4;
    u16 corr_barker;
    u16 corr_barker_mrc;
    u16 corr_cck_x4;
    u16 energy_ofdm_th;
} __attribute__((packed));
static_assert(sizeof(SensitivityCmd) == 24);

// IWN_NATTEN_GROUPS, IWN_UCODE_RUNTIME and IWN_UCODE_INIT.
inline constexpr u32 kNattenGroups = 5;
inline constexpr u8 kUcodeRuntime = 0;
inline constexpr u8 kUcodeInit = 9;

// struct iwn_ucode_info.
struct UcodeInfo {
    u8 minor;
    u8 major;
    u16 reserved1;
    u8 revision[8];
    u8 type;
    u8 subtype;
    u16 reserved2;
    u32 logptr;
    u32 errptr;
    u32 tstamp;
    u32 valid;
    i32 volt;
    struct {
        i32 chan20MHz;
        i32 chan40MHz;
    } __attribute__((packed)) temp[4];
    i32 atten[kNattenGroups][2];
} __attribute__((packed));
static_assert(sizeof(UcodeInfo) == 108);

// struct iwn4965_tx_stat. The trailing union is left to the caller.
struct TxStat4965 {
    u8 nframes;
    u8 btkillcnt;
    u8 rtsfailcnt;
    u8 ackfailcnt;
    u8 rate;
    u8 rflags;
    u16 xrflags;
    u16 duration;
    u16 reserved;
    u32 power[2];
} __attribute__((packed));
static_assert(sizeof(TxStat4965) == 20);

// struct iwn_beacon_missed.
struct BeaconMissed {
    u32 consecutive;
    u32 total;
    u32 expected;
    u32 received;
} __attribute__((packed));
static_assert(sizeof(BeaconMissed) == 16);

// IWN_STAT_MAXLEN and IWN_STAT_FLAG_*.
inline constexpr u32 kStatMaxlen = 20;
inline constexpr u16 kStatFlag24ghz = 1u << 0;
inline constexpr u16 kStatFlagModCck = 1u << 1;
inline constexpr u16 kStatFlagShpreamble = 1u << 2;
inline constexpr u16 kStatFlagNarrowBand = 1u << 3;
constexpr u16 stat_flag_ant(u16 value) { return static_cast<u16>(value << 4); }
inline constexpr u16 kStatFlagAgg = 1u << 7;

// struct iwn_rx_stat.
struct RxStat {
    u8 phy_len;
    u8 cfg_phy_len;
    u8 id;
    u8 reserved1;
    u64 tstamp;
    u32 beacon;
    u16 flags;
    u16 chan;
    u8 phybuf[32];
    u8 rate;
    u8 rflags;
    u16 xrflags;
    u16 len;
    u16 reserve3;
} __attribute__((packed));
static_assert(sizeof(RxStat) == 60);

// IWN_RSSI_TO_DBM.
inline constexpr i32 kRssiToDbm = 44;

// struct iwn4965_rx_phystat.
struct Rx4965Phystat {
    u16 antenna;
    u16 agc;
    u8 rssi[6];
} __attribute__((packed));
static_assert(sizeof(Rx4965Phystat) == 10);

// struct iwn_start_scan.
struct StartScan {
    u64 tstamp;
    u32 tbeacon;
    u8 chan;
    u8 band;
    u16 reserved;
    u32 status;
} __attribute__((packed));
static_assert(sizeof(StartScan) == 20);

// struct iwn_stop_scan.
struct StopScan {
    u8 nchan;
    u8 status;
    u8 reserved;
    u8 chan;
    u64 tsf;
} __attribute__((packed));
static_assert(sizeof(StopScan) == 12);

// struct iwn_rx_phy_stats, iwn_rx_general_stats, iwn_rx_ht_phy_stats,
// iwn_rx_stats, iwn_tx_stats, iwn_general_stats and iwn_stats.
struct RxPhyStats {
    u32 ina;
    u32 fina;
    u32 bad_plcp;
    u32 bad_crc32;
    u32 overrun;
    u32 eoverrun;
    u32 good_crc32;
    u32 fa;
    u32 bad_fina_sync;
    u32 sfd_timeout;
    u32 fina_timeout;
    u32 no_rts_ack;
    u32 rxe_limit;
    u32 ack;
    u32 cts;
    u32 ba_resp;
    u32 dsp_kill;
    u32 bad_mh;
    u32 rssi_sum;
    u32 reserved;
} __attribute__((packed));
static_assert(sizeof(RxPhyStats) == 80);

struct RxGeneralStats {
    u32 bad_cts;
    u32 bad_ack;
    u32 not_bss;
    u32 filtered;
    u32 bad_chan;
    u32 beacons;
    u32 missed_beacons;
    u32 adc_saturated;
    u32 ina_searched;
    u32 noise[3];
    u32 flags;
    u32 load;
    u32 fa;
    u32 rssi[3];
    u32 energy[3];
} __attribute__((packed));
static_assert(sizeof(RxGeneralStats) == 84);

struct RxHtPhyStats {
    u32 bad_plcp;
    u32 overrun;
    u32 eoverrun;
    u32 good_crc32;
    u32 bad_crc32;
    u32 bad_mh;
    u32 good_ampdu_crc32;
    u32 ampdu;
    u32 fragment;
    u32 reserved;
} __attribute__((packed));
static_assert(sizeof(RxHtPhyStats) == 40);

struct RxStats {
    RxPhyStats ofdm;
    RxPhyStats cck;
    RxGeneralStats general;
    RxHtPhyStats ht;
} __attribute__((packed));
static_assert(sizeof(RxStats) == 284);

struct TxStats {
    u32 preamble;
    u32 rx_detected;
    u32 bt_defer;
    u32 bt_kill;
    u32 short_len;
    u32 cts_timeout;
    u32 ack_timeout;
    u32 exp_ack;
    u32 ack;
    u32 msdu;
    u32 busrt_err1;
    u32 burst_err2;
    u32 cts_collision;
    u32 ack_collision;
    u32 ba_timeout;
    u32 ba_resched;
    u32 query_ampdu;
    u32 query;
    u32 query_ampdu_frag;
    u32 query_mismatch;
    u32 not_ready;
    u32 underrun;
    u32 bt_ht_kill;
    u32 rx_ba_resp;
    u32 reserved[2];
} __attribute__((packed));
static_assert(sizeof(TxStats) == 104);

struct GeneralStats {
    u32 temp;
    u32 temp_m;
    u32 burst_check;
    u32 burst;
    u32 reserved1[4];
    u32 sleep;
    u32 slot_out;
    u32 slot_idle;
    u32 ttl_tstamp;
    u32 tx_ant_a;
    u32 tx_ant_b;
    u32 exec;
    u32 probe;
    u32 reserved2[2];
    u32 rx_enabled;
    u32 reserved3[3];
} __attribute__((packed));
static_assert(sizeof(GeneralStats) == 88);

// IWN_STATS_FLAGS_BAND_24G and IWN_STATS_FLAGS_BAND_HT40.
inline constexpr u32 kStatsFlagsBand24g = 0x02;
inline constexpr u32 kStatsFlagsBandHt40 = 0x08;

struct Stats {
    u32 flags;
    RxStats rx;
    TxStats tx;
    GeneralStats general;
} __attribute__((packed));
static_assert(sizeof(Stats) == 480);

// struct iwn_fw_dump.
struct FwDump {
    u32 valid;
    u32 id;
    u32 pc;
    u32 branch_link[2];
    u32 interrupt_link[2];
    u32 error_data[2];
    u32 src_line;
    u32 tsf;
    u32 time[2];
} __attribute__((packed));
static_assert(sizeof(FwDump) == 52);

// IWN_EEPROM_CHAN_*.
inline constexpr u8 kEepromChanValid = 1u << 0;
inline constexpr u8 kEepromChanIbss = 1u << 1;
inline constexpr u8 kEepromChanActive = 1u << 3;
inline constexpr u8 kEepromChanRadar = 1u << 4;

// struct iwn_eeprom_chan.
struct EepromChan {
    u8 flags;
    i8 maxpwr;
} __attribute__((packed));
static_assert(sizeof(EepromChan) == 2);

// IWN_NSAMPLES and struct iwn4965_eeprom_chan_samples.
inline constexpr u32 kNsamples = 3;
struct Eeprom4965ChanSamples {
    u8 num;
    struct {
        u8 temp;
        u8 gain;
        u8 power;
        i8 pa_det;
    } __attribute__((packed)) samples[2][kNsamples];
} __attribute__((packed));
static_assert(sizeof(Eeprom4965ChanSamples) == 25);

// IWN_NBANDS and struct iwn4965_eeprom_band.
inline constexpr u32 kNbands = 8;
struct Eeprom4965Band {
    u8 lo;
    u8 hi;
    Eeprom4965ChanSamples chans[2];
} __attribute__((packed));
static_assert(sizeof(Eeprom4965Band) == 52);

// IWN4965_EEPROM_BAND1 to IWN4965_EEPROM_BAND7.
inline constexpr u32 k4965EepromBand1 = 0x063;
inline constexpr u32 k4965EepromBand2 = 0x072;
inline constexpr u32 k4965EepromBand3 = 0x080;
inline constexpr u32 k4965EepromBand4 = 0x08D;
inline constexpr u32 k4965EepromBand5 = 0x099;
inline constexpr u32 k4965EepromBand6 = 0x0A0;
inline constexpr u32 k4965EepromBand7 = 0x0A8;

// iwn4965_regulatory_bands.
inline constexpr u32 iwn4965_regulatory_bands[kNbands] = {
    k4965EepromBand1, k4965EepromBand2, k4965EepromBand3, k4965EepromBand4,
    k4965EepromBand5, k4965EepromBand6, k4965EepromBand7};

// IWN_CHAN_BANDS_COUNT, IWN_MAX_CHAN_PER_BAND, struct iwn_chan_band and
// iwn_bands.
inline constexpr u32 kChanBandsCount = 7;
inline constexpr u32 kMaxChanPerBand = 14;
struct ChanBand {
    u8 nchan;
    u8 chan[kMaxChanPerBand];
};
inline constexpr ChanBand iwn_bands[kChanBandsCount] = {
    {14, {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14}},
    {13, {183, 184, 185, 187, 188, 189, 192, 196, 7, 8, 11, 12, 16}},
    {12, {34, 36, 38, 40, 42, 44, 46, 48, 52, 56, 60, 64}},
    {11, {100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140}},
    {6, {145, 149, 153, 157, 161, 165}},
    {7, {1, 2, 3, 4, 5, 6, 7}},
    {11, {36, 44, 52, 60, 100, 108, 116, 124, 132, 149, 157}}};

// IWN_RIDX_CCK1, IWN_RIDX_OFDM6, IWN_PLCP_INVALID, struct iwn_rate and
// iwn_rates.
inline constexpr u32 kRidxCck1 = 0;
inline constexpr u32 kRidxOfdm6 = 4;
inline constexpr u8 kPlcpInvalid = 0xFF;
struct Rate {
    u8 rate;
    u8 plcp;
    u8 flags;
    u8 ht_plcp;
    u8 ht_flags;
};
inline constexpr Rate iwn_rates[kRidxMax + 1] = {
    {2, 10, kRflagCck, kPlcpInvalid, 0},
    {4, 20, kRflagCck, kPlcpInvalid, 0},
    {11, 55, kRflagCck, kPlcpInvalid, 0},
    {22, 110, kRflagCck, kPlcpInvalid, 0},
    {12, 0xD, 0, 0, kRflagMcs},
    {18, 0xF, 0, kPlcpInvalid, 0},
    {24, 0x5, 0, 1, kRflagMcs},
    {36, 0x7, 0, 2, kRflagMcs},
    {48, 0x9, 0, 3, kRflagMcs},
    {72, 0xB, 0, 4, kRflagMcs},
    {96, 0x1, 0, 5, kRflagMcs},
    {108, 0x3, 0, 6, kRflagMcs},
    {128, kPlcpInvalid, 0, 7, kRflagMcs}};

// iwn_mcs2ridx.
inline constexpr u8 iwn_mcs2ridx[8] = {4, 6, 7, 8, 9, 10, 11, 12};

// IWN4965_MAX_PWR_INDEX.
inline constexpr u32 kMaxPwrIndex4965 = 107;

// iwn4965_rf_gain_2ghz.
inline constexpr u8 iwn4965_rf_gain_2ghz[kMaxPwrIndex4965 + 1] = {
    0x3F, 0x3F, 0x3F, 0x3E, 0x3E, 0x3E, 0x3D, 0x3D, 0x3D, 0x3C, 0x3C,
    0x3C, 0x3B, 0x3B, 0x3B, 0x3A, 0x3A, 0x3A, 0x39, 0x39, 0x39, 0x38,
    0x38, 0x38, 0x37, 0x37, 0x37, 0x36, 0x36, 0x36, 0x35, 0x35, 0x35,
    0x34, 0x34, 0x34, 0x33, 0x33, 0x33, 0x32, 0x32, 0x32, 0x31, 0x31,
    0x31, 0x30, 0x30, 0x30, 0x06, 0x06, 0x06, 0x05, 0x05, 0x05, 0x04,
    0x04, 0x04, 0x03, 0x03, 0x03, 0x02, 0x02, 0x02, 0x01, 0x01, 0x01,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

// iwn4965_rf_gain_5ghz.
inline constexpr u8 iwn4965_rf_gain_5ghz[kMaxPwrIndex4965 + 1] = {
    0x3F, 0x3F, 0x3F, 0x3F, 0x3F, 0x3E, 0x3E, 0x3E, 0x3D, 0x3D, 0x3D,
    0x3C, 0x3C, 0x3C, 0x3B, 0x3B, 0x3B, 0x3A, 0x3A, 0x3A, 0x39, 0x39,
    0x39, 0x38, 0x38, 0x38, 0x37, 0x37, 0x37, 0x36, 0x36, 0x36, 0x35,
    0x35, 0x35, 0x34, 0x34, 0x34, 0x33, 0x33, 0x33, 0x32, 0x32, 0x32,
    0x31, 0x31, 0x31, 0x30, 0x30, 0x30, 0x25, 0x25, 0x25, 0x24, 0x24,
    0x24, 0x23, 0x23, 0x23, 0x22, 0x18, 0x18, 0x17, 0x17, 0x17, 0x16,
    0x16, 0x16, 0x15, 0x15, 0x15, 0x14, 0x14, 0x14, 0x13, 0x13, 0x13,
    0x12, 0x08, 0x08, 0x07, 0x07, 0x07, 0x06, 0x06, 0x06, 0x05, 0x05,
    0x05, 0x04, 0x04, 0x04, 0x03, 0x03, 0x03, 0x02, 0x02, 0x02, 0x01,
    0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

// iwn4965_dsp_gain_2ghz.
inline constexpr u8 iwn4965_dsp_gain_2ghz[kMaxPwrIndex4965 + 1] = {
    0x6E, 0x68, 0x62, 0x6E, 0x68, 0x62, 0x6E, 0x68, 0x62, 0x6E, 0x68,
    0x62, 0x6E, 0x68, 0x62, 0x6E, 0x68, 0x62, 0x6E, 0x68, 0x62, 0x6E,
    0x68, 0x62, 0x6E, 0x68, 0x62, 0x6E, 0x68, 0x62, 0x6E, 0x68, 0x62,
    0x6E, 0x68, 0x62, 0x6E, 0x68, 0x62, 0x6E, 0x68, 0x62, 0x6E, 0x68,
    0x62, 0x6E, 0x68, 0x62, 0x6E, 0x68, 0x62, 0x6E, 0x68, 0x62, 0x6E,
    0x68, 0x62, 0x6E, 0x68, 0x62, 0x6E, 0x68, 0x62, 0x6E, 0x68, 0x62,
    0x6E, 0x68, 0x62, 0x61, 0x60, 0x5F, 0x5E, 0x5D, 0x5C, 0x5B, 0x5A,
    0x59, 0x58, 0x57, 0x56, 0x55, 0x54, 0x53, 0x52, 0x51, 0x50, 0x4F,
    0x4E, 0x4D, 0x4C, 0x4B, 0x4A, 0x49, 0x48, 0x47, 0x46, 0x45, 0x44,
    0x43, 0x42, 0x41, 0x40, 0x3F, 0x3E, 0x3D, 0x3C, 0x3B};

// iwn4965_dsp_gain_5ghz.
inline constexpr u8 iwn4965_dsp_gain_5ghz[kMaxPwrIndex4965 + 1] = {
    0x7B, 0x75, 0x6E, 0x68, 0x62, 0x6E, 0x68, 0x62, 0x6E, 0x68, 0x62,
    0x6E, 0x68, 0x62, 0x6E, 0x68, 0x62, 0x6E, 0x68, 0x62, 0x6E, 0x68,
    0x62, 0x6E, 0x68, 0x62, 0x6E, 0x68, 0x62, 0x6E, 0x68, 0x62, 0x6E,
    0x68, 0x62, 0x6E, 0x68, 0x62, 0x6E, 0x68, 0x62, 0x6E, 0x68, 0x62,
    0x6E, 0x68, 0x62, 0x6E, 0x68, 0x62, 0x6E, 0x68, 0x62, 0x6E, 0x68,
    0x62, 0x6E, 0x68, 0x62, 0x6E, 0x68, 0x62, 0x6E, 0x68, 0x62, 0x6E,
    0x68, 0x62, 0x6E, 0x68, 0x62, 0x6E, 0x68, 0x62, 0x6E, 0x68, 0x62,
    0x6E, 0x68, 0x62, 0x6E, 0x68, 0x62, 0x6E, 0x68, 0x62, 0x6E, 0x68,
    0x62, 0x6E, 0x68, 0x62, 0x6E, 0x68, 0x62, 0x6E, 0x68, 0x62, 0x6E,
    0x68, 0x62, 0x6E, 0x68, 0x62, 0x5D, 0x58, 0x53, 0x4E};
static_assert(sizeof(iwn4965_rf_gain_2ghz) == kMaxPwrIndex4965 + 1);
static_assert(sizeof(iwn4965_rf_gain_5ghz) == kMaxPwrIndex4965 + 1);
static_assert(sizeof(iwn4965_dsp_gain_2ghz) == kMaxPwrIndex4965 + 1);
static_assert(sizeof(iwn4965_dsp_gain_5ghz) == kMaxPwrIndex4965 + 1);

// struct iwn_sensitivity_limits and iwn4965_sensitivity_limits.
struct SensitivityLimits {
    u32 min_ofdm_x1;
    u32 max_ofdm_x1;
    u32 min_ofdm_mrc_x1;
    u32 max_ofdm_mrc_x1;
    u32 min_ofdm_x4;
    u32 max_ofdm_x4;
    u32 min_ofdm_mrc_x4;
    u32 max_ofdm_mrc_x4;
    u32 min_cck_x4;
    u32 max_cck_x4;
    u32 min_cck_mrc_x4;
    u32 max_cck_mrc_x4;
    u32 min_energy_cck;
    u32 energy_cck;
    u32 energy_ofdm;
};
static_assert(sizeof(SensitivityLimits) == 60);
inline constexpr SensitivityLimits iwn4965_sensitivity_limits = {
    105, 140,
    220, 270,
    85, 120,
    170, 210,
    125, 200,
    200, 400,
    97,
    100,
    100};

// iwn_fw_errmsg.
inline constexpr const char* iwn_fw_errmsg[] = {
    "OK",
    "FAIL",
    "BAD_PARAM",
    "BAD_CHECKSUM",
    "NMI_INTERRUPT_WDG",
    "SYSASSERT",
    "FATAL_ERROR",
    "BAD_COMMAND",
    "HW_ERROR_TUNE_LOCK",
    "HW_ERROR_TEMPERATURE",
    "ILLEGAL_CHAN_FREQ",
    "VCC_NOT_STABLE",
    "FH_ERROR",
    "NMI_INTERRUPT_HOST",
    "NMI_INTERRUPT_ACTION_PT",
    "NMI_INTERRUPT_UNKNOWN",
    "UCODE_VERSION_MISMATCH",
    "HW_ERROR_ABS_LOCK",
    "HW_ERROR_CAL_LOCK_FAIL",
    "NMI_INTERRUPT_INST_ACTION_PT",
    "NMI_INTERRUPT_DATA_ACTION_PT",
    "NMI_TRM_HW_ER",
    "NMI_INTERRUPT_TRM",
    "NMI_INTERRUPT_BREAKPOINT",
    "DEBUG_0",
    "DEBUG_1",
    "DEBUG_2",
    "DEBUG_3",
    "ADVANCED_SYSASSERT"};

}
