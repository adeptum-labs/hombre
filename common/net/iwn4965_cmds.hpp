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
 * Ported from OpenBSD sys/dev/pci/if_iwn.c 1.264.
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
#include "iwn4965_regs.hpp"
#include "wifi_radio.hpp"
#include "wifi_types.hpp"

namespace hombre::net::iwn {

// One 4 KiB receive buffer as the card filled it: an 8-byte descriptor
// followed by its payload.
struct RxEvent {
    u8 type = 0;
    u8 qid = 0;
    u8 idx = 0;
    u8 flags = 0;
    bool is_reply = false;      // a command ack: bit 0x80 clear and queue 4
    const u8* data = nullptr;
    u32 bytes = 0;
};

// What iwn_tx takes from the BSS rather than from the frame.
struct TxRates {
    u8 data_ridx = kRidxCck1;    // the first rate of the BSS node's retry table
    u8 basic_ridx = kRidxCck1;   // the lowest basic rate: management and group frames
    bool protection = false;     // ERP protection in force: CTS-to-self before OFDM
};

// A TX_DONE notification for a queue without aggregation.
struct TxDone {
    u8 nframes = 0;
    u8 btkillcnt = 0;
    u8 rtsfailcnt = 0;
    u8 ackfailcnt = 0;
    u8 rate = 0;
    u8 rflags = 0;
    u8 status = 0;   // the low byte of the status word, IWN_TX_STATUS_*
};

// Every builder fills its caller buffer and returns a length in bytes; the
// 4965 RXON commands are their 44-byte wire format, not the whole structure.
u32 build_rxon_config(const u8 (&mac)[6], u8 channel, Rxon& out);
u32 build_rxon_auth(const Rxon& base, const wifi::JoinParams& join, Rxon& out);
u32 build_rxon_run(const Rxon& base, const wifi::JoinParams& join, Rxon& out);
// The configuration iwn_newstate sends when an association ends: no
// association id, no BSS filter, the channel and BSSID kept.
u32 build_rxon_leave(const Rxon& base, Rxon& out);
u32 build_timing(const wifi::JoinParams& join, u64 tsf, CmdTiming& out);
u32 build_node(const u8 (&mac)[6], u8 id, NodeInfo4965& out);
// The retry table starts at ridx_top and walks down through the legacy
// rates; the lowest rate fills the remaining entries.
u32 build_link_quality(u8 id, u8 ridx_top, u8 txant, LinkQuality& out);
// iwn_newassoc and iwn_set_link_quality for a BSS whose rates, as on the
// air, are given: the retry table walks the rates the card knows from the
// txrate'th lowest down, and the lowest basic rate fills the rest. A txrate
// past the highest rate is the highest.
u32 build_link_quality_bss(u8 id, const u8* rates, u32 count, u32 txrate, u8 txant,
                           LinkQuality& out);
// The rate index of a BSS's highest rate the card knows, CCK1 when none.
u8 highest_ridx(const u8* rates, u32 count);
// iwn_rval2ridx(ieee80211_min_basic_rate()): the lowest basic rate of a BSS
// on 2.4 GHz, CCK1 when it names none the card knows.
u8 min_basic_ridx(const u8* rates, u32 count);
// The scan command: header, embedded TX command, 20 ESSID slots, probe
// request and one entry per 2.4 GHz channel. 0 when capacity is short.
u32 build_scan(const wifi::Radio& channels, const wifi::Ssid* ssid, const u8 (&mac)[6],
               u8* out, u32 capacity);
// Fills the TX command data for a whole 802.11 frame and returns the header
// and padding that follow it. 0 when the frame is too short.
u32 build_tx(const u8* frame, u32 bytes, bool mgmt, bool multicast, u8 ridx, u8 node_id,
             CmdData& cmd);
// The same, with management and group frames at rates.basic_ridx and, for
// unicast frames sent at an OFDM rate under protection, CTS-to-self.
u32 build_tx(const u8* frame, u32 bytes, bool mgmt, bool multicast, const TxRates& rates,
             u8 node_id, CmdData& cmd);
// iwn_tx for one whole 802.11 frame, already encrypted where it needs to
// be: the TX_DATA command for queue qid at idx goes into slot, with the
// frame's 802.11 header and its padding after the command data and the
// scratch address at slot_paddr + 12. Unicast data goes to the BSS node,
// the rest to the broadcast node. Returns the length of the command's DMA
// segment; the frame's body, from body_offset on, is the second. 0 for a
// control frame, a frame too short for its header, or a header too long
// for the slot.
u32 build_tx_frame(const u8* frame, u32 bytes, const TxRates& rates, u8 qid, u8 idx,
                   u64 slot_paddr, TxCmd& slot, u32& body_offset);
// Reads a 4965 TX_DONE. False when it is too short or reports other than
// one frame.
bool parse_tx_done(const RxEvent& event, TxDone& out);
// IWN_TX_STATUS_SUCCESS and IWN_TX_STATUS_DIRECT_DONE.
bool tx_status_ok(u8 status);
// A short name for an IWN_TX_STATUS_* value, "unknown" for others.
const char* tx_status_name(u8 status);
// The timestamp of a beacon or probe response from bssid. False for any
// other frame or one too short to hold it.
bool frame_tsf(const u8* frame, u32 bytes, const u8 (&bssid)[6], u64& tsf);
// The key information of an EAPOL-Key frame carried in the clear in an
// 802.11 data frame. False for any other frame.
bool eapol_key_info(const u8* frame, u32 bytes, u16& info);
u32 build_sensitivity_initial(SensitivityCmd& out);
u32 build_critical_temp(CriticalTemp& out);
// pcie_l0s_enabled: the L0s entry bit of the card's PCIe link control.
u32 build_power_cam(bool pcie_l0s_enabled, PmgtCmd& out);
u32 build_btcoex(Bluetooth& out);

// Reads the descriptor at the start of one receive buffer. Its length counts
// the type, flags, index and queue bytes as well as the payload, so the
// event's bytes are four fewer. False when its length runs past the buffer.
bool parse_rx_buffer(const u8* buffer, u32 capacity, RxEvent& out);
// Reads a 4965 RX_DONE event: the stat at the event data, the frame after the
// stat and its configured PHY length, and the flags after the frame. False
// when a length runs past the event or the flags carry an error; damaged,
// when given, then tells the second: a bad FCS or an overrun.
bool parse_rx_done(const RxEvent& event, const u8*& frame, u32& frame_bytes, const RxStat*& stat,
                   bool* damaged = nullptr);
// Reads an MPDU_RX_DONE event: a length word, the frame and the flags after
// it. Its PHY statistics come in the RX_PHY event before it. False when the
// length runs past the event or the flags carry an error, which damaged
// tells as parse_rx_done does.
bool parse_rx_mpdu(const RxEvent& event, const u8*& frame, u32& frame_bytes,
                   bool* damaged = nullptr);
// Reads a UC_READY event into out, zero where the event is short. False
// when it does not reach the valid word.
bool parse_alive(const RxEvent& event, UcodeInfo& out);
// Reads the flags and the raw temperature of an RX_STATISTICS or
// BEACON_STATISTICS event. False when it does not reach the temperature.
bool parse_statistics(const RxEvent& event, u32& flags, u32& rawtemp);
// Copies the receive statistics of an RX_STATISTICS or BEACON_STATISTICS
// event. False when the event does not hold all of them.
bool parse_rx_stats(const RxEvent& event, RxStats& out);
// Whether the firmware's error log, a FwDump at errptr, lies in its data
// memory, as iwn_fatal_intr() checks.
bool error_log_in_range(u32 errptr);
// The name iwn_fw_errmsg gives an error id, "UNKNOWN" past its end.
const char* fw_error_name(u32 id);
// Records a command or frame in the 4965 TX scheduler and its mirror.
void update_sched(u16* sched, u32 qid, u32 idx, u32 bytes);
// The RX write pointer after draining up to hw_index.
u32 rx_write_pointer(u32 hw_index);

// Host commands waiting to go to the card, oldest first. A command whose
// data is too large for a slot is marked large and carries no data: its
// caller keeps it in the one large buffer.
class CommandScript {
public:
    static constexpr u32 kCapacity = 16;
    static constexpr u32 kSlotBytes = sizeof(TxCmd::data);

    struct Command {
        u8 code = 0;
        bool large = false;
        u16 bytes = 0;
        u8 data[kSlotBytes]{};
    };

    // False when the script is full or the data does not fit a slot.
    bool push(u8 code, const void* data, u32 bytes);
    // False when the script is full, or a large command already waits.
    bool push_large(u8 code, u32 bytes);
    const Command* front() const { return count_ == 0 ? nullptr : &commands_[head_]; }
    void pop();
    void clear();
    u32 count() const { return count_; }
    bool has_large() const;

private:
    Command commands_[kCapacity]{};
    u32 head_ = 0;
    u32 count_ = 0;
};

}
