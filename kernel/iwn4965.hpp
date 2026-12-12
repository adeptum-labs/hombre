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

#include "../common/net/iwn4965_calib.hpp"
#include "../common/net/iwn4965_cmds.hpp"
#include "../common/net/iwn4965_eeprom.hpp"
#include "../common/net/iwn4965_fw.hpp"
#include "../common/net/wifi_radio.hpp"
#include "mmio.hpp"
#include "page_alloc.hpp"
#include "pci.hpp"

// A polled driver for Intel's WiFi Link 4965AGN. Its interrupt stays masked
// and PCI INTx off: the network tick looks at the card.

namespace hombre {

class Iwn4965 {
public:
    // Maps the card, powers it up long enough to read its EEPROM, and powers
    // it down again. Returns false, logged with the registers that tell why,
    // with bus mastering off and the radio Failed, when a step fails. Normal
    // context, at boot.
    bool attach(PciAddress address, MmioMapper& mmio);

    // Whether attach read the EEPROM.
    bool attached() const { return attached_; }

    // Takes the firmware file the caller read into `pages` at phys, and the
    // memory the card works in. A file that does not parse is logged and
    // its pages freed, and the radio stays NoFirmware. Normal context,
    // after attach.
    void take_firmware(PhysAllocator& pages, u64 phys, u32 bytes);

    // The card as the station sees it: ctx this, name "Intel 4965AGN", the
    // EEPROM's address and channels. Also for a card whose attach failed,
    // which then reports Failed.
    net::wifi::Radio radio();

    // Leaves the card touching no memory, for a warm restart. Interrupts
    // may be off. False when its DMA did not stop.
    bool quiesce();

private:
    // The card's bring-up, one step looked at each tick. A step does its
    // register work and returns; the next call checks what it waits for.
    enum class Step : u8 {
        Idle,
        SwitchedOff,
        Prepare,
        ApmClock,
        ApmRest,
        NicConfig,
        Rings,
        LoadInit,
        WaitInitAlive,
        LoadRuntime,
        WaitAlive,
        PostAlive,
        Configure,
        Ready,
        Restart,
        Failed,
    };

    // The association as the station moves it on. Tuning and Associating
    // wait for their commands, Settling for the access point's beacon,
    // Draining for the frames the card has before the association ends,
    // and Leaving for the commands that end it.
    enum class Link : u8 {
        Idle,
        Tuning,
        Settling,
        Tuned,
        Associating,
        Associated,
        Draining,
        Leaving,
    };

    struct TxRing {
        u64 desc_phys = 0;
        net::iwn::TxDesc* desc = nullptr;
        u64 cmd_phys = 0;
        net::iwn::TxCmd* cmd = nullptr;
        u32 cur = 0;
    };

    // A frame in the data queue: its frame control byte, and whether it is
    // in the card's hands and was logged when it went.
    struct TxSlot {
        u8 fc = 0;
        bool used = false;
        bool logged = false;
    };

    // A received frame waiting for the station.
    struct RxFrame {
        u16 bytes = 0;
        i8 signal_dbm = 0;
        u8 channel = 0;
    };

    static constexpr u32 kFrameSlots = 32;
    static constexpr u32 kDataQueue = 0;

    static net::wifi::RadioState service_entry(void* ctx);
    static bool busy_entry(void* ctx);
    static bool scan_entry(void* ctx, const net::wifi::Ssid* ssid);
    static bool join_entry(void* ctx, const net::wifi::JoinParams& params);
    static bool associate_entry(void* ctx, const net::wifi::JoinParams& params);
    static bool leave_entry(void* ctx);
    static bool send_entry(void* ctx, const u8* frame, u32 bytes);
    static u32 receive_entry(void* ctx, u8* out, u32 capacity, net::wifi::RxInfo& info);
    static u32 missed_beacons_entry(void* ctx);

    u32 read(u32 reg) const;
    void write(u32 reg, u32 value);
    void set_bits(u32 reg, u32 bits);
    void clear_bits(u32 reg, u32 bits);
    u32 prph_read(u32 addr);
    void prph_write(u32 addr, u32 value);
    u32 mem_read(u32 addr);
    void mem_write(u32 addr, u32 value);

    // Attach, in normal context.
    void power_up();
    bool hw_prepare();
    bool clock_wait();
    bool nic_lock();
    const char* apm_init();
    bool eeprom_lock();
    void eeprom_unlock();
    bool read_eeprom_words();
    void log_attach();
    void log_registers();
    bool fail(const char* step);
    bool alloc_dma(PhysAllocator& pages);

    // Both contexts: these spin `tries` times 10 us at most.
    bool nic_lock_spin(u32 tries);
    void nic_unlock();
    bool apm_stop_master(u32 tries);
    bool apm_stop(u32 tries);
    u32 hw_stop(bool patient);

    // The tick.
    net::wifi::RadioState service(u64 now);
    void enter(Step next, u64 now);
    bool timed_out(u64 now, u64 limit) const;
    void begin_bringup(u64 now);
    void reset_software();
    void run_step(u64 now);
    void step_prepare(u64 now);
    void prepared(u64 now);
    void step_clock(u64 now);
    void step_apm_rest(u64 now);
    void step_nic_config(u64 now);
    void step_rings(u64 now);
    void step_load_init(u64 now);
    void step_load_runtime(u64 now);
    void step_post_alive(u64 now);
    void step_wait_alive(u64 now, bool init);
    void lock_or_time_out(u64 now);
    void time_out(u64 now);
    void fail_card(u64 now);
    void switch_off(u64 now);
    void poll_switch(u64 now);
    bool check_interrupts(u64 now);
    void fatal_intr();
    void wakeup_intr();
    bool process_rx(u64 now);
    void handle_event(const net::iwn::RxEvent& event, u64 now);
    void uc_ready(const net::iwn::RxEvent& event);
    void log_registers_from_tick();

    // Host commands on queue 4, one at a time, as iwn_cmd posts them.
    bool queue_command(u8 code, const void* data, u32 bytes);
    void post_command(const net::iwn::CommandScript::Command& command, u64 now);
    void run_commands(u64 now);
    void cmd_done(const net::iwn::RxEvent& event, u64 now);
    bool queue_txpower();
    void step_configure(u64 now);
    void calibrate(u64 now);
    void rx_statistics(const net::iwn::RxEvent& event);
    void calibrate_receiver(const net::iwn::RxEvent& event);
    bool quiet_reply() const;
    void log_report();

    // Scanning and received frames.
    bool scan(const net::wifi::Ssid* ssid, u64 now);
    void check_scan(u64 now);
    void stop_scan(const net::iwn::RxEvent& event, u64 now);
    void rx_phy(const net::iwn::RxEvent& event);
    void rx_done(const net::iwn::RxEvent& event, u64 now);
    void note_frame(const u8* frame, u32 bytes, i32 signal, u64 now);

    // Joining, as iwn_auth, iwn_run and iwn_newstate do it, and frames on
    // the data queue, as iwn_tx and iwn4965_tx_done handle them.
    bool txpower_for(u8 channel, net::iwn::TxPower4965& cmd);
    bool queue_broadcast_node();
    bool join(const net::wifi::JoinParams& params, u64 now);
    bool associate(const net::wifi::JoinParams& params, u64 now);
    bool leave(u64 now);
    void post_leave(u64 now);
    void link_step(u64 now);
    void enter_link(Link next, u64 now);
    bool commands_idle() const;
    bool link_busy() const;
    bool holding_tx() const;
    bool send(const u8* frame, u32 bytes, u64 now);
    void kick_tx(u64 now);
    void drop_held_tx();
    void tx_done(const net::iwn::RxEvent& event, u64 now);
    void check_tx(u64 now);
    void log_link_summary();

    PciAddress address_{};
    u16 device_id_ = 0;
    volatile u8* regs_ = nullptr;
    u32 hw_rev_ = 0;
    // The PCI Express capability, 0 when the card has none, and its link
    // control register as attach read it.
    u8 pcie_cap_ = 0;
    u32 link_control_ = 0;
    bool powered_ = false;
    bool eeprom_locked_ = false;
    bool attached_ = false;
    // The radio switch as last read: GP_CNTRL bit 27 set is on.
    bool switch_on_ = true;
    net::wifi::RadioState state_ = net::wifi::RadioState::Failed;

    u16 eeprom_words_[net::iwn::kEepromWords]{};
    net::iwn::Eeprom eeprom_{};

    // The firmware file, in pages below 4 GiB, and its sections.
    u64 firmware_phys_ = 0;
    const u8* firmware_file_ = nullptr;
    u32 firmware_bytes_ = 0;
    net::iwn::FwImage firmware_{};

    // The memory the card reads and writes, one block below 4 GiB, laid out
    // as iwn_alloc_fwmem, iwn_alloc_sched, iwn_alloc_kw, iwn_alloc_rx_ring
    // and iwn_alloc_tx_ring make it.
    u64 dma_phys_ = 0;
    u8* fw_dma_ = nullptr;
    u64 fw_dma_phys_ = 0;
    u16* sched_ = nullptr;
    u64 sched_phys_ = 0;
    u64 kw_phys_ = 0;
    u32* rx_desc_ = nullptr;
    u64 rx_desc_phys_ = 0;
    volatile net::iwn::RxStatus* rx_status_ = nullptr;
    u64 rx_status_phys_ = 0;
    u8* rx_buffers_ = nullptr;
    u8* large_cmd_ = nullptr;
    u64 large_cmd_phys_ = 0;
    TxRing tx_[net::iwn::k4965Ntxqueues]{};
    u8* tx_payload_ = nullptr;
    u64 tx_payload_phys_ = 0;
    u8* frames_ = nullptr;

    // The bring-up.
    Step step_ = Step::Idle;
    u64 step_since_us_ = 0;
    u32 step_ticks_ = 0;
    u32 phase_ = 0;
    u64 phase_since_us_ = 0;
    u32 tries_ = 0;
    u64 restart_at_us_ = 0;
    u64 next_switch_poll_us_ = 0;
    bool nic_locked_ = false;
    bool rings_up_ = false;
    bool init_alive_ = false;
    bool runtime_alive_ = false;
    bool alive_failed_ = false;
    bool radio_disabled_ = false;
    bool rx_broken_ = false;
    u32 rx_cur_ = 0;
    u32 sched_base_ = 0;
    u32 errptr_ = 0;
    net::iwn::UcodeInfo ucode_info_{};
    i32 temperature_c_ = 0;
    u32 notes_logged_ = 0;
    u32 interrupts_logged_ = 0;
    u8 types_seen_[32]{};

    // The commands waiting and the one the card has.
    net::iwn::CommandScript script_{};
    bool cmd_outstanding_ = false;
    u8 cmd_code_ = 0;
    u8 cmd_idx_ = 0;
    u16 cmd_bytes_ = 0;
    u64 cmd_posted_us_ = 0;
    u32 replies_logged_ = 0;

    // The configuration in force, and the temperature as iwn_rx_statistics
    // and iwn4965_power_calibration follow it: rawtemp_ as the card last
    // gave it, txpower_temp_c_ when TX power was last set.
    net::iwn::Rxon rxon_{};
    u32 rawtemp_ = 0;
    i32 txpower_temp_c_ = 0;
    u32 calib_cnt_ = 0;
    u64 next_calib_us_ = 0;

    // The receiver calibration of the association in force, as
    // iwn_collect_noise and iwn_tune_sensitivity keep it: the chains the
    // card has, IWN_ANT_ABC to receive and IWN_ANT_AB to send, the gains
    // it set, the noise of the last beacon statistics and the changes of
    // sensitivity since the last report.
    net::iwn::Sensitivity sensitivity_{static_cast<u8>(net::iwn::kAntAbc),
                                       static_cast<u8>(net::iwn::kAntAb)};
    net::iwn::PhyCalibGain gains_{};
    i32 noise_dbm_ = -127;
    u32 sensitivity_changes_ = 0;

    // A scan runs from its command until STOP_SCAN. None runs while tuned
    // to a BSS.
    bool scan_active_ = false;
    u64 scan_posted_us_ = 0;
    u32 scans_ = 0;
    u32 scan_starts_ = 0;
    u32 scan_frames_ = 0;
    u32 scan_dropped_ = 0;

    // The PHY statistics of the last RX_PHY, for the MPDU_RX_DONE after it:
    // last_rx_valid_ as IWN_LAST_RX_VALID and IWN_LAST_RX_AMPDU.
    net::iwn::RxStat last_rx_stat_{};
    u8 last_rx_valid_ = 0;

    // Received frames waiting for the station, oldest at frame_head_.
    RxFrame frame_meta_[kFrameSlots]{};
    u32 frame_head_ = 0;
    u32 frame_count_ = 0;
    u32 missed_beacons_ = 0;
    bool first_frame_logged_ = false;
    u64 rx_frames_ = 0;
    u64 rx_dropped_ = 0;
    // Frames the card marked with a bad FCS or an overrun, and events too
    // short or out of order to hold a frame.
    u64 rx_damaged_ = 0;
    u64 rx_errors_ = 0;

    // The BSS joined, the rates its frames go at, and its timestamp as its
    // last beacon or probe response gave it, at tsf_at_us_.
    Link link_ = Link::Idle;
    u64 link_since_us_ = 0;
    u64 settle_us_ = 0;
    net::wifi::JoinParams bss_{};
    net::iwn::TxRates tx_rates_{};
    bool beacon_seen_ = false;
    bool tsf_known_ = false;
    u64 tsf_ = 0;
    u64 tsf_at_us_ = 0;
    // The signal of the last beacon from the BSS.
    i32 beacon_dbm_ = 0;

    // The data queue: frames the card has or that wait for the
    // configuration to settle (held), and the ring position it was told.
    TxSlot tx_slots_[net::iwn::kTxRingCount]{};
    u32 tx_queued_ = 0;
    u32 tx_held_ = 0;
    u32 tx_kicked_ = 0;
    u64 tx_progress_us_ = 0;

    // Counts for the association in force, for its summary line.
    u32 link_tx_ = 0;
    u32 link_tx_failed_ = 0;
    u32 link_retries_ = 0;
    u32 link_rx_ = 0;
    u8 link_last_failure_ = 0;
    u32 failures_logged_ = 0;
    u32 frames_logged_ = 0;

    // What the trace kernel reports once a minute.
    u64 tx_frames_ = 0;
    u64 tx_failed_ = 0;
    u64 tx_refused_ = 0;
    u64 tx_stray_ = 0;
    u64 longest_service_us_ = 0;
    u64 next_report_us_ = 0;
    u64 rx_events_ = 0;
    u64 rx_bad_ = 0;
    // The frame bytes heard and sent since the last report.
    u64 rx_bytes_ = 0;
    u64 tx_bytes_ = 0;
};

// Finds the first 4965AGN, 8086:4229 or 8086:4230, on the PCI buses.
bool iwn4965_find(PciAddress& found);

}
