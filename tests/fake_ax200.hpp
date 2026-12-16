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

#include "check.hpp"
#include "net/iwx_bus.hpp"
#include "net/iwx_cmds.hpp"
#include "net/iwx_dma.hpp"
#include "net/iwx_fw.hpp"
#include "net/iwx_regs.hpp"
#include "net/iwx_rx.hpp"
#include "net/iwx_tx.hpp"
#include "net/wifi_sim.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace hombre::net::iwx {

inline constexpr u64 kFakePhysBase = 0x10000000ull;
inline constexpr u32 kFakeSramBytes = 65536;
inline constexpr u32 kFakeLmacErrorPtr = 0x400000;
inline constexpr u32 kFakeLmacErrorPtr2 = 0x401000;
inline constexpr u32 kFakeLogEventPtr = 0x402000;
inline constexpr u32 kFakeUmacErrorPtr = 0x408000;
inline constexpr u8 kFakeDefaultMac[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x01};

class FakeAx200 {
public:
    FakeAx200();

    Bus bus();
    DmaBlock allocate(u64 bytes, u64 align = kPageBytes);
    DmaBlock allocate_at(u64 phys, u64 bytes);
    u8* at(u64 phys, u64 bytes);

    FwError load_firmware(const u8* file, u32 bytes);
    bool set_firmware(const u8* file, u32 bytes);
    void add_ap(wifi::ApSim& ap);
    void advance(u64 us);

    void set_mac(const u8 mac[6]);
    void set_blank_mac(bool on = true);
    void rf_kill(bool off);
    void software_error();
    void hardware_error();
    void drop_reply(u32 wide_id);
    void clear_drop_replies();
    void set_missed_beacons(u32 n);
    void fail_next_command(u32 wide_id);
    void set_command_status(u32 wide_id, u32 status);
    void set_nvm_channel(u8 number, bool five_ghz, bool valid, bool active = true,
                         bool radar = false);
    void set_nvm_channel_flags(u8 number, bool five_ghz, u32 flags);
    u32 nvm_channel_flags(u8 number, bool five_ghz) const;

    void clear_errors();
    bool logged(const char* text) const {
        for (const std::string& line : logs_) {
            if (line.find(text) != std::string::npos) {
                return true;
            }
        }
        return false;
    }
    u32 unknown_reads() const;
    const std::vector<std::string>& errors() const;
    u32 error_count() const;
    const char* last_error() const;

    bool phy_active() const;
    bool mac_active() const;
    bool binding_active() const;
    bool station_active() const;
    bool queue1_active() const;
    bool session_active() const;
    bool associated() const;
    bool alive_posted() const;
    u16 closed_rb_num() const;
    u32 commands_processed() const;
    u32 frames_sent() const;
    u16 lar_country() const;
    bool rf_killed() const;
    bool dma_stopped() const;
    // Firmware from before this boot, still receiving into memory.
    void leave_running();
    u32 rfh_widx_trg() const;
    u32 air_frames_delivered() const;
    bool have_last_beacon() const;
    u64 last_beacon_tsf() const;
    u32 last_beacon_gp2() const;
    bool last_mac_assoc() const;
    u32 last_mac_assoc_id() const;
    u64 last_mac_dtim_tsf() const;
    u32 last_mac_dtim_time() const;
    u32 last_mac_dtim_interval() const;

    u64 clock_delay_us = 1000;
    u64 nic_ready_delay_us = 1000;
    u64 alive_delay_us = 1000;
    u32 hw_rev = 0x00000340u;
    bool no_alive = false;
    bool gone = false;
    bool stuck_master = false;
    bool wrong_reply_index = false;
    bool oversized_packet = false;
    bool blank_mac = false;
    u8 nvm_tx_ant = static_cast<u8>(kAntAb);
    u8 nvm_rx_ant = static_cast<u8>(kAntAb);
    bool nvm_band_24 = true;
    bool nvm_band_52 = true;
    bool lar_enabled = true;
    u32 tx_batch = 1;

private:
    std::vector<std::string> logs_;

    struct Block {
        u64 phys = 0;
        std::vector<u8> mem;
    };

    static constexpr u32 kCapaUltraHbChannels = 48;
    static constexpr u64 kScanDwellUs = 50000;
    static constexpr u32 kSramMask = kFakeSramBytes - 1;
    static constexpr u32 kNvm5gCount = 39;
    static constexpr u8 kNvm5gChannels[kNvm5gCount] = {
        36,  40,  44,  48,  52,  56,  60,  64,  68,  72,  76,  80,  84,
        88,  92,  96,  100, 104, 108, 112, 116, 120, 124, 128, 132, 136,
        140, 144, 149, 153, 157, 161, 165, 169, 173, 177, 181,
    };

    static u32 read_cb(void* ctx, u32 offset);
    static void write_cb(void* ctx, u32 offset, u32 value);
    static u64 clock_cb(void* ctx);
    static void spin_cb(void* ctx, u32 us);
    static void log_cb(void* ctx, const char* line);

    static u16 load16(const u8* at);
    static u32 load32(const u8* at);
    static u64 load64(const u8* at);
    static void store16(u8* at, u16 value);
    static void store32(u8* at, u32 value);
    static void store64(u8* at, u64 value);

    u32 read_reg(u32 offset);
    void write_reg(u32 offset, u32 value);
    void run_timers();
    bool known_reg(u32 offset) const;
    bool generic_reg(u32 offset) const;
    bool overlaps(u64 phys, u64 bytes) const;
    Block* find_block(u64 phys, u64 bytes);
    Block& make_block(u64 phys, u64 bytes);
    void reset_device();

    void fail(const char* what);
    bool require(bool condition, const char* message);
    bool is_dropped(u8 group, u8 code) const;

    void write_prph(u32 target, u32 value);
    u32 read_prph(u32 target);
    void write_mem32(u32 addr, u32 value);
    u32 read_mem32(u32 addr);
    void write_sram_word(u32 addr, u32 value);

    void init_nvm_channels();
    u32 nvm_profile_flags(u32 index) const;
    u32 build_nvm_response(u8* out, u32 capacity) const;
    u32 build_mcc_response(const u8* cmd, u32 cmd_bytes, u8* out,
                           u32 capacity) const;
    bool valid_channel(u32 channel, u8 band, bool& five_ghz) const;
    u32 phy_channel_for_air() const;

    void start_firmware_load();
    void validate_context_info(const context_info& ci);
    void check_sections(const u64* entries, u32 entry_count, const u32* offsets,
                        const FwSection* sections, u32 count, u64 base);
    bool check_dma(u64 addr, u64 bytes, u64 align, const char* message);
    void handle_widx(u32 value);
    u32 free_ring_entries();
    void post_alive_packet();
    void build_alive_payload(u8* payload) const;

    bool start_rx_buffer();
    bool write_closed_rb();
    void write_packet_bytes(u8 group, u8 code, u8 idx, u8 qid,
                            const u8* payload, u32 bytes);
    void post_packet(u8 group, u8 code, u8 idx, u8 qid, const u8* payload,
                     u32 bytes);
    void post_notification(u8 group, u8 code, u8 idx, const u8* payload,
                           u32 bytes);
    void post_command_reply(u8 group, u8 opcode, u8 idx, const u8* cmd,
                            u32 cmd_bytes);
    void post_missed_beacons();
    bool take_command_status(u8 group, u8 opcode, u32& status);

    void handle_wrptr(u32 value);
    bool command_size(u8 group, u8 opcode, u8 version, u32& size) const;
    void process_command_slot(u32 slot_idx);
    void handle_command(u8 group, u8 opcode, u8 idx, const u8* data, u32 bytes);
    bool copy_dma(u64 addr, u32 bytes, u8* out);
    void process_tx_slot(u32 slot_idx);

    void finish_scan();
    void collect_air();
    void deliver_air_frame(wifi::ApSim& ap, const u8* frame, u32 bytes);

    std::vector<Block> blocks_;
    u64 next_phys_ = kFakePhysBase;
    u64 now_us_ = 0;

    std::vector<u8> firmware_;
    FwInfo fw_info_{};
    bool have_firmware_ = false;

    std::map<u32, u32> regs_;
    std::map<u32, u32> prph_;
    std::vector<u8> sram_;
    u64 ctxt_info_ba_ = 0;
    u32 mem_raddr_ = 0;
    u32 mem_waddr_ = 0;
    u32 prph_raddr_ = 0;
    u32 prph_waddr_ = 0;
    u32 hw_if_config_ = 0;
    bool nic_ready_ = false;
    bool nic_ready_pending_ = false;
    u64 nic_ready_due_ = 0;
    u32 gp_cntrl_ = 0;
    bool clock_ready_ = false;
    bool clock_pending_ = false;
    u64 clock_due_ = 0;
    bool rf_off_ = false;
    u32 csr_int_ = 0;
    u32 csr_int_mask_ = 0;
    u32 fh_int_ = 0;
    u32 gp1_ = 0;
    u32 reset_reg_ = 0;
    bool master_disabled_ = false;
    bool chick_msi_ = false;
    bool rx_dma_idle_ = false;
    u32 wrptr_ = 0;
    u32 rfh_widx_trg_ = 0;
    u32 unknown_reads_ = 0;
    std::vector<std::string> errors_;
    std::set<u32> dropped_;
    std::set<u32> fail_next_;
    std::map<u32, u32> status_overrides_;

    u32 mac_otp0_ = 0;
    u32 mac_otp1_ = 0;
    u32 mac_strap0_ = 0;
    u32 mac_strap1_ = 0;

    bool loading_ = false;
    u64 alive_due_ = 0;
    bool alive_irq_ = false;
    bool alive_posted_ = false;
    u64 free_rbd_addr_ = 0;
    u64 status_wr_ptr_ = 0;
    u64 cmd_queue_addr_ = 0;
    u8 cmd_queue_size_ = 0;
    u32 q0_head_ = 0;
    u32 commands_processed_ = 0;

    u32 rx_filled_buffers_ = 0;
    bool rx_buffer_active_ = false;
    u32 rx_current_packets_ = 0;
    u32 rx_current_offset_ = 0;
    u64 rx_current_buffer_ = 0;

    bool phy_present_ = false;
    u32 phy_channel_ = 0;
    bool phy_five_ = false;
    bool mac_present_ = false;
    u8 mac_addr_[6]{};
    u8 mac_bssid_[6]{};
    bool mac_associated_ = false;
    bool binding_present_ = false;
    bool sta_present_ = false;
    u16 sta_assoc_id_ = 0;
    bool queue1_enabled_ = false;
    u8 queue1_tid_ = 0;
    u64 queue1_tfd_phys_ = 0;
    u64 queue1_bc_phys_ = 0;
    u32 queue1_head_ = 0;
    bool session_present_ = false;
    u16 lar_country_ = 0;
    bool init_extended_sent_ = false;
    bool init_complete_posted_ = false;

    std::map<u16, u32> nvm_channels_;
    bool scanning_ = false;
    u32 scan_uid_ = 0;
    std::vector<u8> scan_channels_;
    u32 scan_index_ = 0;
    u64 scan_due_ = 0;

    std::vector<wifi::ApSim*> aps_;
    u32 frames_sent_ = 0;
    u32 missed_count_ = 0;
    bool missed_pending_ = false;
    bool tx_slot_pending_[kTxRingCount]{};
    u32 tx_batch_pending_ = 0;
    u32 air_frames_delivered_ = 0;
    bool have_last_beacon_ = false;
    u64 last_beacon_tsf_ = 0;
    u32 last_beacon_gp2_ = 0;
    bool last_mac_assoc_ = false;
    u32 last_mac_assoc_id_ = 0;
    u64 last_mac_dtim_tsf_ = 0;
    u32 last_mac_dtim_time_ = 0;
    u32 last_mac_dtim_interval_ = 0;
};

inline FakeAx200::FakeAx200() : sram_(kFakeSramBytes, 0) {
    blocks_.reserve(256);
    set_mac(kFakeDefaultMac);
    init_nvm_channels();
}

inline Bus FakeAx200::bus() {
    return Bus{this, &FakeAx200::read_cb, &FakeAx200::write_cb,
               &FakeAx200::clock_cb, &FakeAx200::spin_cb, &FakeAx200::log_cb};
}

inline u16 FakeAx200::load16(const u8* at) {
    return static_cast<u16>(static_cast<u32>(at[0]) |
                            (static_cast<u32>(at[1]) << 8));
}

inline u32 FakeAx200::load32(const u8* at) {
    return static_cast<u32>(at[0]) | (static_cast<u32>(at[1]) << 8) |
           (static_cast<u32>(at[2]) << 16) | (static_cast<u32>(at[3]) << 24);
}

inline u64 FakeAx200::load64(const u8* at) {
    return static_cast<u64>(load32(at)) |
           (static_cast<u64>(load32(at + sizeof(u32))) << 32);
}

inline void FakeAx200::store16(u8* at, u16 value) {
    at[0] = static_cast<u8>(value);
    at[1] = static_cast<u8>(value >> 8);
}

inline void FakeAx200::store32(u8* at, u32 value) {
    at[0] = static_cast<u8>(value);
    at[1] = static_cast<u8>(value >> 8);
    at[2] = static_cast<u8>(value >> 16);
    at[3] = static_cast<u8>(value >> 24);
}

inline void FakeAx200::store64(u8* at, u64 value) {
    store32(at, static_cast<u32>(value));
    store32(at + sizeof(u32), static_cast<u32>(value >> 32));
}

inline bool FakeAx200::overlaps(u64 phys, u64 bytes) const {
    const u64 end = phys + bytes;
    for (const Block& block : blocks_) {
        const u64 block_end = block.phys + static_cast<u64>(block.mem.size());
        if (phys < block_end && block.phys < end) {
            return true;
        }
    }
    return false;
}

inline FakeAx200::Block& FakeAx200::make_block(u64 phys, u64 bytes) {
    Block block;
    block.phys = phys;
    block.mem.assign(static_cast<std::size_t>(bytes), 0);
    blocks_.push_back(std::move(block));
    return blocks_.back();
}

inline DmaBlock FakeAx200::allocate(u64 bytes, u64 align) {
    const u64 step = align == 0 ? 1 : align;
    u64 phys = next_phys_;
    const u64 rem = phys % step;
    if (rem != 0) {
        phys += step - rem;
    }
    while (overlaps(phys, bytes)) {
        phys += step;
    }
    Block& block = make_block(phys, bytes);
    const u64 end = phys + bytes;
    if (end > next_phys_) {
        const u64 pad = end % kPageBytes;
        next_phys_ = pad == 0 ? end : end + (kPageBytes - pad);
    }
    return DmaBlock{block.mem.data(), phys, bytes};
}

inline DmaBlock FakeAx200::allocate_at(u64 phys, u64 bytes) {
    CHECK(!overlaps(phys, bytes));
    Block& block = make_block(phys, bytes);
    return DmaBlock{block.mem.data(), phys, bytes};
}

inline FakeAx200::Block* FakeAx200::find_block(u64 phys, u64 bytes) {
    for (Block& block : blocks_) {
        if (phys < block.phys) {
            continue;
        }
        const u64 offset = phys - block.phys;
        const u64 size = static_cast<u64>(block.mem.size());
        if (offset <= size && bytes <= size - offset) {
            return &block;
        }
    }
    return nullptr;
}

inline u8* FakeAx200::at(u64 phys, u64 bytes) {
    Block* const block = find_block(phys, bytes);
    CHECK(block != nullptr);
    if (block == nullptr) {
        return nullptr;
    }
    return block->mem.data() + (phys - block->phys);
}

inline FwError FakeAx200::load_firmware(const u8* file, u32 bytes) {
    FwInfo info{};
    const FwError error = parse_firmware(file, bytes, info);
    if (error != FwError::Ok) {
        firmware_.clear();
        fw_info_ = FwInfo{};
        have_firmware_ = false;
        return error;
    }
    if (file != nullptr && bytes != 0) {
        firmware_.assign(file, file + bytes);
    } else {
        firmware_.clear();
    }
    fw_info_ = info;
    have_firmware_ = true;
    return FwError::Ok;
}

inline bool FakeAx200::set_firmware(const u8* file, u32 bytes) {
    return load_firmware(file, bytes) == FwError::Ok;
}

inline void FakeAx200::add_ap(wifi::ApSim& ap) {
    if (aps_.size() >= wifi::kMaxSimAps) {
        fail("too many access points");
        return;
    }
    aps_.push_back(&ap);
}

inline void FakeAx200::advance(u64 us) {
    now_us_ += us;
    run_timers();
    if (scanning_) {
        while (scanning_ && now_us_ >= scan_due_) {
            collect_air();
            if (scan_index_ + 1 < scan_channels_.size()) {
                ++scan_index_;
                scan_due_ += kScanDwellUs;
            } else {
                finish_scan();
                break;
            }
        }
    }
    collect_air();
}

inline void FakeAx200::set_mac(const u8 mac[6]) {
    if (mac == nullptr) {
        return;
    }
    const u32 addr0 = (static_cast<u32>(mac[0]) << 24) |
                      (static_cast<u32>(mac[1]) << 16) |
                      (static_cast<u32>(mac[2]) << 8) | mac[3];
    const u32 addr1 = (static_cast<u32>(mac[4]) << 8) | mac[5];
    mac_strap0_ = addr0;
    mac_strap1_ = addr1;
    mac_otp0_ = addr0;
    mac_otp1_ = addr1;
    blank_mac = false;
}

inline void FakeAx200::set_blank_mac(bool on) {
    blank_mac = on;
}

inline void FakeAx200::rf_kill(bool off) {
    rf_off_ = off;
    csr_int_ |= kCsrIntBitRfKill;
}

inline void FakeAx200::hardware_error() {
    csr_int_ |= kCsrIntBitHwErr;
}

inline void FakeAx200::software_error() {
    csr_int_ |= kCsrIntBitSwErr;
    write_sram_word(kFakeLmacErrorPtr, 1);
    write_sram_word(kFakeLmacErrorPtr + sizeof(u32), 0x34);
    write_sram_word(kFakeLmacErrorPtr2, 1);
    write_sram_word(kFakeLmacErrorPtr2 + sizeof(u32), 0x34);
    write_sram_word(kFakeUmacErrorPtr, 1);
    write_sram_word(kFakeUmacErrorPtr + sizeof(u32), 0x71);
}

inline void FakeAx200::drop_reply(u32 wide_id) {
    const u32 key = wide_id & 0xffffu;
    dropped_.insert(key);
    const u8 group = static_cast<u8>(key >> 8);
    const u8 code = static_cast<u8>(key & 0xffu);
    if (group == kLegacyGroup) {
        dropped_.insert((static_cast<u32>(kLongGroup) << 8) | code);
    } else if (group == kLongGroup) {
        dropped_.insert(code);
    }
}

inline void FakeAx200::clear_drop_replies() {
    dropped_.clear();
}

inline void FakeAx200::set_missed_beacons(u32 n) {
    missed_count_ = n;
    missed_pending_ = true;
    if (alive_posted_) {
        post_missed_beacons();
    }
}

inline void FakeAx200::fail_next_command(u32 wide_id) {
    const u32 key = wide_id & 0xffffu;
    fail_next_.insert(key);
    const u8 group = static_cast<u8>(key >> 8);
    if (group == kLegacyGroup) {
        fail_next_.insert((static_cast<u32>(kLongGroup) << 8) | (key & 0xffu));
    } else if (group == kLongGroup) {
        fail_next_.insert(key & 0xffu);
    }
}

inline void FakeAx200::set_command_status(u32 wide_id, u32 status) {
    const u32 key = wide_id & 0xffffu;
    status_overrides_[key] = status;
    const u8 group = static_cast<u8>(key >> 8);
    if (group == kLegacyGroup) {
        status_overrides_[(static_cast<u32>(kLongGroup) << 8) |
                          (key & 0xffu)] = status;
    } else if (group == kLongGroup) {
        status_overrides_[key & 0xffu] = status;
    }
}

inline bool FakeAx200::take_command_status(u8 group, u8 opcode, u32& status) {
    const u32 key = wide_id(group, opcode) & 0xffffu;
    const auto it = status_overrides_.find(key);
    if (it == status_overrides_.end()) {
        return false;
    }
    status = it->second;
    status_overrides_.erase(it);
    return true;
}

inline void FakeAx200::set_nvm_channel(u8 number, bool five_ghz, bool valid,
                                       bool active, bool radar) {
    const u32 flags = valid
                          ? (kNvmChannelValid | (active ? kNvmChannelActive : 0) |
                             (radar ? kNvmChannelRadar : 0))
                          : 0;
    const u16 key = static_cast<u16>((five_ghz ? 0x100u : 0u) | number);
    if (flags == 0) {
        nvm_channels_.erase(key);
    } else {
        nvm_channels_[key] = flags;
    }
}

inline void FakeAx200::set_nvm_channel_flags(u8 number, bool five_ghz, u32 flags) {
    const u16 key = static_cast<u16>((five_ghz ? 0x100u : 0u) | number);
    if (flags == 0) {
        nvm_channels_.erase(key);
    } else {
        nvm_channels_[key] = flags;
    }
}

inline u32 FakeAx200::nvm_channel_flags(u8 number, bool five_ghz) const {
    const u16 key = static_cast<u16>((five_ghz ? 0x100u : 0u) | number);
    const auto it = nvm_channels_.find(key);
    return it == nvm_channels_.end() ? 0 : it->second;
}

inline void FakeAx200::init_nvm_channels() {
    nvm_channels_.clear();
    for (const RadioChannel& channel : kIwxChannels) {
        set_nvm_channel(channel.number, channel.five_ghz, true, true, false);
    }
}

inline u32 FakeAx200::nvm_profile_flags(u32 index) const {
    if (index < 14) {
        return nvm_channel_flags(static_cast<u8>(index + 1), false);
    }
    const u32 five_index = index - 14;
    if (five_index < kNvm5gCount) {
        return nvm_channel_flags(kNvm5gChannels[five_index], true);
    }
    return 0;
}

inline void FakeAx200::clear_errors() {
    errors_.clear();
}

inline u32 FakeAx200::unknown_reads() const {
    return unknown_reads_;
}

inline const std::vector<std::string>& FakeAx200::errors() const {
    return errors_;
}

inline u32 FakeAx200::error_count() const {
    return static_cast<u32>(errors_.size());
}

inline const char* FakeAx200::last_error() const {
    return errors_.empty() ? "" : errors_.back().c_str();
}

inline bool FakeAx200::phy_active() const { return phy_present_; }
inline bool FakeAx200::mac_active() const { return mac_present_; }
inline bool FakeAx200::binding_active() const { return binding_present_; }
inline bool FakeAx200::station_active() const { return sta_present_; }
inline bool FakeAx200::queue1_active() const { return queue1_enabled_; }
inline bool FakeAx200::session_active() const { return session_present_; }
inline bool FakeAx200::associated() const { return mac_associated_; }
inline bool FakeAx200::alive_posted() const { return alive_posted_; }
inline u16 FakeAx200::closed_rb_num() const {
    return static_cast<u16>(rx_filled_buffers_ & 0xfffu);
}
inline u32 FakeAx200::commands_processed() const { return commands_processed_; }
inline u32 FakeAx200::frames_sent() const { return frames_sent_; }
inline u16 FakeAx200::lar_country() const { return lar_country_; }
inline bool FakeAx200::rf_killed() const { return rf_off_; }
inline bool FakeAx200::dma_stopped() const { return rx_dma_idle_; }

inline void FakeAx200::leave_running() { rx_dma_idle_ = false; }
inline u32 FakeAx200::rfh_widx_trg() const { return rfh_widx_trg_; }
inline u32 FakeAx200::air_frames_delivered() const { return air_frames_delivered_; }
inline bool FakeAx200::have_last_beacon() const { return have_last_beacon_; }
inline u64 FakeAx200::last_beacon_tsf() const { return last_beacon_tsf_; }
inline u32 FakeAx200::last_beacon_gp2() const { return last_beacon_gp2_; }
inline bool FakeAx200::last_mac_assoc() const { return last_mac_assoc_; }
inline u32 FakeAx200::last_mac_assoc_id() const { return last_mac_assoc_id_; }
inline u64 FakeAx200::last_mac_dtim_tsf() const { return last_mac_dtim_tsf_; }
inline u32 FakeAx200::last_mac_dtim_time() const { return last_mac_dtim_time_; }
inline u32 FakeAx200::last_mac_dtim_interval() const { return last_mac_dtim_interval_; }

inline u32 FakeAx200::read_cb(void* ctx, u32 offset) {
    return static_cast<FakeAx200*>(ctx)->read_reg(offset);
}

inline void FakeAx200::write_cb(void* ctx, u32 offset, u32 value) {
    static_cast<FakeAx200*>(ctx)->write_reg(offset, value);
}

inline u64 FakeAx200::clock_cb(void* ctx) {
    return static_cast<FakeAx200*>(ctx)->now_us_;
}

inline void FakeAx200::spin_cb(void* ctx, u32 us) {
    FakeAx200& fake = *static_cast<FakeAx200*>(ctx);
    fake.now_us_ += us;
    fake.run_timers();
}

inline void FakeAx200::log_cb(void* ctx, const char* line) {
    static_cast<FakeAx200*>(ctx)->logs_.emplace_back(line);
}

inline void FakeAx200::fail(const char* what) {
    errors_.push_back(what);
}

inline bool FakeAx200::require(bool condition, const char* message) {
    if (!condition) {
        fail(message);
    }
    return condition;
}

inline bool FakeAx200::is_dropped(u8 group, u8 code) const {
    return dropped_.count(wide_id(group, code) & 0xffffu) != 0;
}

inline void FakeAx200::run_timers() {
    if (clock_pending_ && now_us_ >= clock_due_) {
        clock_pending_ = false;
        clock_ready_ = true;
    }
    if (nic_ready_pending_ && now_us_ >= nic_ready_due_) {
        nic_ready_pending_ = false;
        nic_ready_ = true;
    }
    if (loading_ && alive_due_ != 0 && now_us_ >= alive_due_) {
        alive_due_ = 0;
        loading_ = false;
        if (!no_alive) {
            csr_int_ |= kCsrIntBitAlive;
            alive_irq_ = true;
        }
    }
}

inline bool FakeAx200::generic_reg(u32 offset) const {
    switch (offset) {
    case kCsrIntCoalescing:
    case kCsrGioReg:
    case kCsrMacShadowRegCtrl:
    case kCsrLtrLongValAd:
    case kCsrGioChickenBits:
    case kCsrDbgHpetMemReg:
    case kCsrDbgLinkPwrMgmtReg:
    case kCsrMboxSetReg:
        return true;
    default:
        return false;
    }
}

inline bool FakeAx200::known_reg(u32 offset) const {
    switch (offset) {
    case kCsrHwIfConfigReg:
    case kCsrIntCoalescing:
    case kCsrInt:
    case kCsrIntMask:
    case kCsrFhIntStatus:
    case kCsrReset:
    case kCsrGpCntrl:
    case kCsrHwRev:
    case kCsrGioReg:
    case kCsrCtxtInfoBa:
    case kCsrCtxtInfoBa + 4:
    case kCsrUcodeDrvGp1:
    case kCsrUcodeDrvGp1Clr:
    case kCsrMboxSetReg:
    case kCsrMacShadowRegCtrl:
    case kCsrLtrLongValAd:
    case kCsrGioChickenBits:
    case kCsrDbgHpetMemReg:
    case kCsrDbgLinkPwrMgmtReg:
    case kCsrMacAddr0Otp:
    case kCsrMacAddr1Otp:
    case kCsrMacAddr0Strap:
    case kCsrMacAddr1Strap:
    case kRfhQ0FrbdcbWidxTrg:
    case kHbusTargMemRaddr:
    case kHbusTargMemWaddr:
    case kHbusTargMemWdat:
    case kHbusTargMemRdat:
    case kHbusTargPrphWaddr:
    case kHbusTargPrphRaddr:
    case kHbusTargPrphWdat:
    case kHbusTargPrphRdat:
    case kHbusTargWrptr:
        return true;
    default:
        return false;
    }
}

inline u32 FakeAx200::read_reg(u32 offset) {
    if (gone) {
        return 0xffffffffu;
    }
    run_timers();
    switch (offset) {
    case kCsrHwIfConfigReg:
        return (hw_if_config_ & ~kCsrHwIfConfigRegBitNicReady) |
               (nic_ready_ ? kCsrHwIfConfigRegBitNicReady : 0);
    case kCsrGpCntrl:
        return gp_cntrl_ |
               (clock_ready_ ? kCsrGpCntrlRegFlagMacClockReady : 0) |
               (!rf_off_ ? kCsrGpCntrlRegFlagHwRfKillSw : 0);
    case kCsrReset:
        return reset_reg_ |
               (master_disabled_ ? kCsrResetRegFlagMasterDisabled : 0);
    case kCsrHwRev:
        return hw_rev;
    case kCsrCtxtInfoBa:
        return static_cast<u32>(ctxt_info_ba_);
    case kCsrCtxtInfoBa + 4:
        return static_cast<u32>(ctxt_info_ba_ >> 32);
    case kCsrInt:
        return csr_int_;
    case kCsrFhIntStatus:
        return fh_int_;
    case kCsrIntMask:
        return csr_int_mask_;
    case kCsrUcodeDrvGp1:
        return gp1_;
    case kCsrUcodeDrvGp1Clr:
        return 0;
    case kCsrMacAddr0Otp:
        return blank_mac ? 0 : mac_otp0_;
    case kCsrMacAddr1Otp:
        return blank_mac ? 0 : mac_otp1_;
    case kCsrMacAddr0Strap:
        return blank_mac ? 0 : mac_strap0_;
    case kCsrMacAddr1Strap:
        return blank_mac ? 0 : mac_strap1_;
    case kRfhQ0FrbdcbWidxTrg:
        return rfh_widx_trg_;
    case kHbusTargMemRaddr:
        return mem_raddr_;
    case kHbusTargMemWaddr:
        return mem_waddr_;
    case kHbusTargMemWdat:
        return 0;
    case kHbusTargMemRdat: {
        const u32 value = read_mem32(mem_raddr_);
        mem_raddr_ += sizeof(u32);
        return value;
    }
    case kHbusTargPrphWaddr:
        return prph_waddr_;
    case kHbusTargPrphRaddr:
        return prph_raddr_;
    case kHbusTargPrphWdat:
        return 0;
    case kHbusTargPrphRdat:
        return read_prph(prph_raddr_);
    case kHbusTargWrptr:
        return wrptr_;
    default:
        break;
    }
    if (known_reg(offset)) {
        const auto it = regs_.find(offset);
        return it == regs_.end() ? 0 : it->second;
    }
    ++unknown_reads_;
    return 0;
}

inline void FakeAx200::write_reg(u32 offset, u32 value) {
    if (gone) {
        return;
    }
    run_timers();
    switch (offset) {
    case kCsrHwIfConfigReg:
        hw_if_config_ = value & ~kCsrHwIfConfigRegBitNicReady;
        if ((value & kCsrHwIfConfigRegPrepare) != 0 && !nic_ready_ &&
            !nic_ready_pending_) {
            nic_ready_pending_ = true;
            nic_ready_due_ = now_us_ + nic_ready_delay_us;
        }
        return;
    case kCsrGpCntrl: {
        const u32 writable = kCsrGpCntrlRegFlagInitDone |
                             kCsrGpCntrlRegFlagMacAccessReq |
                             kCsrGpCntrlRegFlagRfkillWakeL1aEn;
        gp_cntrl_ = (gp_cntrl_ & ~writable) | (value & writable);
        if ((value & kCsrGpCntrlRegFlagInitDone) != 0) {
            if (!clock_ready_ && !clock_pending_) {
                clock_pending_ = true;
                clock_due_ = now_us_ + clock_delay_us;
            }
        } else {
            clock_ready_ = false;
            clock_pending_ = false;
            clock_due_ = 0;
        }
        return;
    }
    case kCsrReset:
        if ((value & kCsrResetRegFlagSwReset) != 0) {
            reset_device();
            return;
        }
        reset_reg_ = value & ~kCsrResetRegFlagMasterDisabled;
        if ((value & kCsrResetRegFlagStopMaster) != 0 && !stuck_master) {
            master_disabled_ = true;
        }
        return;
    case kCsrInt:
        csr_int_ &= ~value;
        return;
    case kCsrFhIntStatus:
        fh_int_ &= ~value;
        return;
    case kCsrIntMask:
        csr_int_mask_ = value;
        if (value != 0) {
            fail("CSR_INT_MASK is not zero");
        }
        return;
    case kCsrCtxtInfoBa:
        ctxt_info_ba_ =
            (ctxt_info_ba_ & 0xffffffff00000000ull) | static_cast<u64>(value);
        return;
    case kCsrCtxtInfoBa + 4:
        ctxt_info_ba_ =
            (ctxt_info_ba_ & 0xffffffffull) | (static_cast<u64>(value) << 32);
        return;
    case kCsrUcodeDrvGp1:
        gp1_ = value;
        return;
    case kCsrUcodeDrvGp1Clr:
        gp1_ &= ~value;
        return;
    case kCsrMacAddr0Otp:
        mac_otp0_ = value;
        blank_mac = false;
        return;
    case kCsrMacAddr1Otp:
        mac_otp1_ = value;
        blank_mac = false;
        return;
    case kCsrMacAddr0Strap:
        mac_strap0_ = value;
        blank_mac = false;
        return;
    case kCsrMacAddr1Strap:
        mac_strap1_ = value;
        blank_mac = false;
        return;
    case kRfhQ0FrbdcbWidxTrg:
        rfh_widx_trg_ = value;
        handle_widx(value);
        return;
    case kHbusTargMemRaddr:
        mem_raddr_ = value;
        return;
    case kHbusTargMemWaddr:
        mem_waddr_ = value;
        return;
    case kHbusTargMemWdat:
        write_mem32(mem_waddr_, value);
        mem_waddr_ += sizeof(u32);
        return;
    case kHbusTargMemRdat:
        return;
    case kHbusTargPrphWaddr:
        prph_waddr_ = value;
        return;
    case kHbusTargPrphRaddr:
        prph_raddr_ = value;
        return;
    case kHbusTargPrphWdat:
        write_prph(prph_waddr_, value);
        return;
    case kHbusTargPrphRdat:
        return;
    case kHbusTargWrptr:
        wrptr_ = value;
        handle_wrptr(value);
        return;
    default:
        break;
    }
    if (generic_reg(offset)) {
        regs_[offset] = value;
    }
}

inline void FakeAx200::write_mem32(u32 addr, u32 value) {
    const u32 offset = addr & kSramMask;
    if (offset + sizeof(u32) > kFakeSramBytes) {
        fail("SRAM write outside the window");
        return;
    }
    store32(sram_.data() + offset, value);
}

inline u32 FakeAx200::read_mem32(u32 addr) {
    const u32 offset = addr & kSramMask;
    if (offset + sizeof(u32) > kFakeSramBytes) {
        return 0;
    }
    return load32(sram_.data() + offset);
}

inline void FakeAx200::write_sram_word(u32 addr, u32 value) {
    write_mem32(addr, value);
}

inline void FakeAx200::write_prph(u32 target, u32 value) {
    const u32 key = target & 0x000fffffu;
    prph_[key] = value;
    if (key == (kUregChick & 0x000fffffu)) {
        if ((value & kUregChickMsiEnable) != 0) {
            chick_msi_ = true;
        }
    } else if (key == (kUregCpuInitRun & 0x000fffffu)) {
        if (value == 1u) {
            start_firmware_load();
        }
    } else if (key == (kRfhRxfDmaCfg & 0x000fffffu)) {
        rx_dma_idle_ = value == 0u;
    }
}

inline u32 FakeAx200::read_prph(u32 target) {
    const u32 key = target & 0x000fffffu;
    if (key == (kRfhGenStatus & 0x000fffffu)) {
        return rx_dma_idle_ ? kRxfDmaIdle : 0;
    }
    switch (key) {
    case (kHpmDebug & 0x000fffffu):
    case (kPregPrphWprot22000 & 0x000fffffu):
    case (kRfhRxfDmaCfg & 0x000fffffu):
    case (kUregChick & 0x000fffffu):
    case (kUregCpuInitRun & 0x000fffffu): {
        const auto it = prph_.find(key);
        return it == prph_.end() ? 0 : it->second;
    }
    default:
        ++unknown_reads_;
        return 0;
    }
}

inline bool FakeAx200::check_dma(u64 addr, u64 bytes, u64 align,
                                 const char* message) {
    const bool aligned = addr != 0 && (addr % align) == 0;
    if (!aligned) {
        fail(message);
    }
    if (addr != 0) {
        at(addr, bytes);
    }
    return aligned;
}

inline void FakeAx200::check_sections(const u64* entries, u32 entry_count,
                                      const u32* offsets,
                                      const FwSection* sections, u32 count,
                                      u64 base) {
    for (u32 i = 0; i < entry_count; ++i) {
        if (i < count) {
            if (entries[i] != base + offsets[i]) {
                fail("context info section pointer");
            }
            if (entries[i] == 0) {
                fail("context info section address");
                continue;
            }
            const u8* data = at(entries[i], sections[i].bytes);
            if (std::memcmp(data, firmware_.data() + sections[i].file_offset,
                            sections[i].bytes) != 0) {
                fail("context info section bytes");
            }
        } else if (entries[i] != 0) {
            fail("context info unused section");
        }
    }
}

inline void FakeAx200::validate_context_info(const context_info& ci) {
    if (ci.version.version != 0) {
        fail("context info version");
    }
    if (ci.version.mac_id != static_cast<u16>(hw_rev)) {
        fail("context info MAC id");
    }
    if (ci.version.size !=
        static_cast<u16>(sizeof(context_info) / sizeof(u32))) {
        fail("context info size");
    }
    if (ci.version.reserved != 0) {
        fail("context info reserved");
    }
    const u32 flags =
        kCtxtInfoTfdFormatLong |
        (rx_queue_cb_size(kMqRxTableSize) << kCtxtInfoRbCbSizePos) |
        (kCtxtInfoRbSize4k << kCtxtInfoRbSizePos);
    if (ci.control.control_flags != flags) {
        fail("context info control flags");
    }
    check_dma(ci.rbd_cfg.free_rbd_addr,
              kMqRxTableSize * static_cast<u32>(sizeof(u64)), 256,
              "context info free ring");
    check_dma(ci.rbd_cfg.used_rbd_addr,
              kMqRxTableSize * static_cast<u32>(sizeof(u32)), 256,
              "context info used ring");
    check_dma(ci.rbd_cfg.status_wr_ptr, sizeof(rb_status), 16,
              "context info RX status");
    check_dma(ci.hcmd_cfg.cmd_queue_addr,
              kTxRingCount * static_cast<u32>(sizeof(tfh_tfd)), 256,
              "context info command queue");
    if (ci.hcmd_cfg.cmd_queue_size !=
        static_cast<u8>(tfd_queue_cb_size(kTxRingCount))) {
        fail("context info command queue size");
    }
    const RingLayout expected = ring_layout();
    if (ci.rbd_cfg.free_rbd_addr !=
        ctxt_info_ba_ + static_cast<u64>(expected.rx_free_ring)) {
        fail("context info free ring address");
    }
    if (ci.rbd_cfg.used_rbd_addr !=
        ctxt_info_ba_ + static_cast<u64>(expected.rx_used_ring)) {
        fail("context info used ring address");
    }
    if (ci.rbd_cfg.status_wr_ptr !=
        ctxt_info_ba_ + static_cast<u64>(expected.rx_used_ring) +
            kRxStatusOffset) {
        fail("context info RX status address");
    }
    if (ci.hcmd_cfg.cmd_queue_addr !=
        ctxt_info_ba_ + static_cast<u64>(expected.queue0_tfd)) {
        fail("context info command queue address");
    }
    if (!have_firmware_) {
        fail("context info without firmware");
        return;
    }
    const FwLayout layout = fw_layout(fw_info_);
    if (!layout.valid) {
        fail("context info firmware layout");
        return;
    }
    if (fw_info_.lmac_count == 0) {
        fail("context info without LMAC sections");
        return;
    }
    const u64 base = ci.dram.lmac_img[0];
    if (base == 0 || (base % kPageBytes) != 0) {
        fail("context info firmware base");
    }
    // Copies, as the members of the packed structure may be misaligned.
    u64 entries[kMaxDramEntry]{};
    std::memcpy(entries, ci.dram.lmac_img, sizeof entries);
    check_sections(entries, 16, layout.lmac, fw_info_.lmac, fw_info_.lmac_count, base);
    std::memcpy(entries, ci.dram.umac_img, sizeof entries);
    check_sections(entries, 16, layout.umac, fw_info_.umac, fw_info_.umac_count, base);
    std::memcpy(entries, ci.dram.virtual_img, sizeof entries);
    check_sections(entries, kMaxDramEntry, layout.paging, fw_info_.paging,
                   fw_info_.paging_count, base);
}

inline void FakeAx200::start_firmware_load() {
    if (!require(chick_msi_, "UREG_CHICK MSI_ENABLE not set")) {
        return;
    }
    if (!require(have_firmware_, "firmware not loaded")) {
        return;
    }
    if (ctxt_info_ba_ == 0) {
        fail("context info address not set");
        return;
    }
    const u8* const bytes = at(ctxt_info_ba_, sizeof(context_info));
    context_info ci{};
    std::memcpy(&ci, bytes, sizeof ci);
    const usize before = errors_.size();
    validate_context_info(ci);
    if (errors_.size() != before) {
        return;
    }
    free_rbd_addr_ = ci.rbd_cfg.free_rbd_addr;
    status_wr_ptr_ = ci.rbd_cfg.status_wr_ptr;
    cmd_queue_addr_ = ci.hcmd_cfg.cmd_queue_addr;
    cmd_queue_size_ = ci.hcmd_cfg.cmd_queue_size;
    u8* const status = at(status_wr_ptr_, sizeof(rb_status));
    std::memset(status, 0, sizeof(rb_status));
    rx_filled_buffers_ = 0;
    rx_buffer_active_ = false;
    rx_current_packets_ = 0;
    rx_current_offset_ = 0;
    rx_current_buffer_ = 0;
    q0_head_ = 0;
    alive_posted_ = false;
    alive_irq_ = false;
    loading_ = true;
    rx_dma_idle_ = false;
    alive_due_ = now_us_ + alive_delay_us;
}

inline void FakeAx200::build_alive_payload(u8* payload) const {
    std::memset(payload, 0, sizeof(alive_resp_v6));
    store16(payload + offsetof(alive_resp_v6, status), kAliveStatusOk);
    const u32 lmac = offsetof(alive_resp_v6, lmac_data);
    const u32 lmac0 = lmac;
    store32(payload + lmac0 + offsetof(lmac_alive, ucode_major),
            fw_info_.version_major);
    store32(payload + lmac0 + offsetof(lmac_alive, ucode_minor),
            fw_info_.version_minor);
    const u32 dbg0 = lmac0 + offsetof(lmac_alive, dbg_ptrs);
    store32(payload + dbg0 + offsetof(lmac_debug_addrs, error_event_table_ptr),
            kFakeLmacErrorPtr);
    store32(payload + dbg0 + offsetof(lmac_debug_addrs, log_event_table_ptr),
            kFakeLogEventPtr);
    const u32 lmac1 = lmac + static_cast<u32>(sizeof(lmac_alive));
    const u32 dbg1 = lmac1 + offsetof(lmac_alive, dbg_ptrs);
    store32(payload + dbg1 + offsetof(lmac_debug_addrs, error_event_table_ptr),
            kFakeLmacErrorPtr2);
    const u32 umac = offsetof(alive_resp_v6, umac_data);
    store32(payload + umac + offsetof(umac_alive, umac_major),
            fw_info_.version_major);
    store32(payload + umac + offsetof(umac_alive, umac_minor),
            fw_info_.version_minor);
    const u32 udbg = umac + offsetof(umac_alive, dbg_ptrs);
    store32(payload + udbg + offsetof(umac_debug_addrs, error_info_addr),
            kFakeUmacErrorPtr);
}

inline u32 FakeAx200::free_ring_entries() {
    if (free_rbd_addr_ == 0) {
        fail("free ring address not set");
        return 0;
    }
    const u8* const ring =
        at(free_rbd_addr_, kMqRxTableSize * static_cast<u32>(sizeof(u64)));
    u32 count = 0;
    for (u32 i = 0; i < kMqRxTableSize; ++i) {
        if (load64(ring + i * sizeof(u64)) != 0) {
            ++count;
        }
    }
    return count;
}

inline void FakeAx200::handle_widx(u32 value) {
    (void)value;
    if (!alive_irq_) {
        if (!alive_posted_) {
            fail("WIDX_TRG before ALIVE");
        }
        return;
    }
    if (alive_posted_) {
        rx_buffer_active_ = false;
        rx_current_packets_ = 0;
        rx_current_offset_ = 0;
        return;
    }
    if (free_ring_entries() < 8) {
        fail("WIDX_TRG before the free ring is filled");
        return;
    }
    post_alive_packet();
}

inline bool FakeAx200::write_closed_rb() {
    if (status_wr_ptr_ == 0) {
        fail("RX status address not set");
        return false;
    }
    u8* const status = at(status_wr_ptr_, sizeof(rb_status));
    store16(status, static_cast<u16>(rx_filled_buffers_ & 0xfffu));
    return true;
}

inline bool FakeAx200::start_rx_buffer() {
    if (free_rbd_addr_ == 0) {
        fail("free ring address not set");
        return false;
    }
    if (status_wr_ptr_ == 0) {
        fail("RX status address not set");
        return false;
    }
    const u32 index = rx_filled_buffers_ & (kMqRxTableSize - 1);
    const u8* const ring =
        at(free_rbd_addr_, kMqRxTableSize * static_cast<u32>(sizeof(u64)));
    const u64 entry = load64(ring + index * sizeof(u64));
    const u64 address = entry & ~static_cast<u64>(kPageBytes - 1);
    if (entry == 0 || address == 0 || (entry & 0xfffu) != index) {
        fail("RX free ring entry");
        return false;
    }
    u8* const buffer = at(address, kRbufSize);
    std::memset(buffer, 0, kRbufSize);
    rx_current_buffer_ = address;
    rx_current_offset_ = 0;
    rx_current_packets_ = 0;
    rx_buffer_active_ = true;
    ++rx_filled_buffers_;
    return write_closed_rb();
}

inline void FakeAx200::write_packet_bytes(u8 group, u8 code, u8 idx, u8 qid,
                                          const u8* payload, u32 bytes) {
    if (bytes > kRbufSize - sizeof(rx_packet)) {
        fail("RX packet too large");
        return;
    }
    const u32 total = static_cast<u32>(sizeof(rx_packet)) + bytes;
    if (!rx_buffer_active_ || rx_current_packets_ >= 3 ||
        rx_current_offset_ + sizeof(rx_packet) >= kRbufSize ||
        total > kRbufSize - rx_current_offset_) {
        if (!start_rx_buffer()) {
            return;
        }
    }
    u8* const buffer = at(rx_current_buffer_, kRbufSize);
    const u32 offset = rx_current_offset_;
    u32 len_flags = static_cast<u32>(sizeof(cmd_header)) + bytes;
    if (oversized_packet) {
        len_flags = kFhRscsrFrameSizeMsk;
    }
    store32(buffer + offset, len_flags);
    buffer[offset + 4] = code;
    buffer[offset + 5] = group;
    buffer[offset + 6] = idx;
    buffer[offset + 7] = qid;
    if (bytes != 0 && payload != nullptr) {
        std::memcpy(buffer + offset + sizeof(rx_packet), payload, bytes);
    }
    const u32 stride =
        (total + kFhRscsrFrameAlign - 1) & ~(kFhRscsrFrameAlign - 1);
    rx_current_offset_ = offset + stride;
    ++rx_current_packets_;
}

inline void FakeAx200::post_packet(u8 group, u8 code, u8 idx, u8 qid,
                                   const u8* payload, u32 bytes) {
    if (is_dropped(group, code)) {
        return;
    }
    write_packet_bytes(group, code, idx, qid, payload, bytes);
}

inline void FakeAx200::post_notification(u8 group, u8 code, u8 idx,
                                         const u8* payload, u32 bytes) {
    post_packet(group, code, idx, 0x80, payload, bytes);
}

inline void FakeAx200::post_alive_packet() {
    if (!start_rx_buffer()) {
        return;
    }
    u8 payload[sizeof(alive_resp_v6)]{};
    build_alive_payload(payload);
    write_packet_bytes(kLegacyGroup, kAlive, 0, 0x80, payload, sizeof payload);
    alive_posted_ = true;
    rx_buffer_active_ = false;
    rx_current_packets_ = 0;
    rx_current_offset_ = 0;
}

inline void FakeAx200::post_missed_beacons() {
    if (!missed_pending_) {
        return;
    }
    u8 payload[sizeof(missed_beacons_notif)]{};
    store32(payload + offsetof(missed_beacons_notif, mac_id), 0);
    store32(payload + offsetof(missed_beacons_notif,
                               consec_missed_beacons_since_last_rx),
            missed_count_);
    store32(payload + offsetof(missed_beacons_notif, consec_missed_beacons),
            missed_count_);
    store32(payload + offsetof(missed_beacons_notif, num_expected_beacons), 0);
    store32(payload + offsetof(missed_beacons_notif, num_recvd_beacons), 0);
    post_notification(kLegacyGroup, kMissedBeaconsNotification, 0, payload,
                      sizeof payload);
    missed_pending_ = false;
}

inline u32 FakeAx200::build_nvm_response(u8* out, u32 capacity) const {
    if (capacity < sizeof(nvm_get_info_rsp)) {
        return 0;
    }
    nvm_get_info_rsp rsp{};
    rsp.general.n_hw_addrs = 1;
    rsp.mac_sku.mac_sku_flags =
        (nvm_band_24 ? kNvmMacSkuFlagsBand24Enabled : 0) |
        (nvm_band_52 ? kNvmMacSkuFlagsBand52Enabled : 0);
    rsp.phy_sku.tx_chains = static_cast<u32>(nvm_tx_ant);
    rsp.phy_sku.rx_chains = static_cast<u32>(nvm_rx_ant);
    rsp.regulatory.lar_enabled = lar_enabled ? 1u : 0u;
    rsp.regulatory.n_channels = kNumChannels;
    for (u32 i = 0; i < kNumChannels; ++i) {
        rsp.regulatory.channel_profile[i] = nvm_profile_flags(i);
    }
    std::memcpy(out, &rsp, sizeof rsp);
    return static_cast<u32>(sizeof rsp);
}

inline u32 FakeAx200::build_mcc_response(const u8* cmd, u32 cmd_bytes, u8* out,
                                         u32 capacity) const {
    const u32 length =
        static_cast<u32>(sizeof(mcc_update_resp_v4)) + kNumChannels * sizeof(u32);
    if (capacity < length) {
        return 0;
    }
    std::memset(out, 0, length);
    u16 mcc = 0;
    u8 source = 0;
    if (cmd != nullptr && cmd_bytes >= sizeof(mcc_update_cmd)) {
        mcc = load16(cmd + offsetof(mcc_update_cmd, mcc));
        source = cmd[offsetof(mcc_update_cmd, source_id)];
    }
    store32(out + offsetof(mcc_update_resp_v4, status), 0);
    store16(out + offsetof(mcc_update_resp_v4, mcc), mcc);
    store16(out + offsetof(mcc_update_resp_v4, cap), 0);
    store16(out + offsetof(mcc_update_resp_v4, time), 0);
    store16(out + offsetof(mcc_update_resp_v4, geo_info), 0);
    out[offsetof(mcc_update_resp_v4, source_id)] = source;
    store32(out + offsetof(mcc_update_resp_v4, n_channels), kNumChannels);
    const u32 channels = static_cast<u32>(sizeof(mcc_update_resp_v4));
    for (u32 i = 0; i < kNumChannels; ++i) {
        store32(out + channels + i * sizeof(u32), nvm_profile_flags(i));
    }
    return length;
}

inline void FakeAx200::post_command_reply(u8 group, u8 opcode, u8 idx,
                                          const u8* cmd, u32 cmd_bytes) {
    u8 payload[1024]{};
    u32 length = 0;
    if (group == kLongGroup && opcode == kAddSta) {
        store32(payload, kAddStaSuccess);
        length = static_cast<u32>(sizeof(u32));
    } else if (group == kLongGroup && opcode == kBindingContextCmd) {
        store32(payload, 0);
        length = static_cast<u32>(sizeof(u32));
    } else if (group == kLongGroup && opcode == kMccUpdateCmd) {
        length = build_mcc_response(cmd, cmd_bytes, payload, sizeof payload);
    } else if (group == kRegulatoryAndNvmGroup && opcode == kNvmGetInfo) {
        length = build_nvm_response(payload, sizeof payload);
    } else if (group == kDataPathGroup && opcode == kScdQueueConfigCmd) {
        store16(payload, static_cast<u16>(kDqaMgmtQueue));
        length = static_cast<u32>(sizeof(tx_queue_cfg_rsp));
    } else if (group == kLongGroup && opcode == kTxpathFlush) {
        const u16 sta = cmd_bytes >= sizeof(u32)
                            ? static_cast<u16>(load32(cmd))
                            : static_cast<u16>(0);
        store16(payload, sta);
        length = static_cast<u32>(sizeof(u32)) + 16u * 8u;
    }
    const u8 reply_idx =
        wrong_reply_index ? static_cast<u8>(idx + 1u) : idx;
    post_packet(group, opcode, reply_idx, 0, payload, length);
}

inline bool FakeAx200::valid_channel(u32 channel, u8 band,
                                     bool& five_ghz) const {
    if (channel > 0xffu ||
        (static_cast<u32>(band) != kPhyBand5 &&
         static_cast<u32>(band) != kPhyBand24)) {
        return false;
    }
    five_ghz = band == kPhyBand5;
    return (nvm_channel_flags(static_cast<u8>(channel), five_ghz) &
            kNvmChannelValid) != 0;
}

inline u32 FakeAx200::phy_channel_for_air() const {
    if (scanning_ && scan_index_ < scan_channels_.size()) {
        return scan_channels_[scan_index_];
    }
    return phy_present_ ? phy_channel_ : 0;
}

inline bool FakeAx200::copy_dma(u64 addr, u32 bytes, u8* out) {
    if (bytes == 0) {
        return true;
    }
    if ((addr >> 32) != ((addr + bytes - 1) >> 32)) {
        fail("DMA address crosses 4 GiB");
        return false;
    }
    const u8* const src = at(addr, bytes);
    if (out != nullptr) {
        std::memcpy(out, src, bytes);
    }
    return true;
}

inline bool FakeAx200::command_size(u8 group, u8 opcode, u8 version,
                                    u32& size) const {
    switch (group) {
    case kLongGroup:
        switch (opcode) {
        case kPhyContextCmd:
            if (version != 4 && version != 3) {
                return false;
            }
            size = has_capa(fw_info_, kCapaUltraHbChannels)
                       ? static_cast<u32>(sizeof(phy_context_cmd_uhb))
                       : 28u;
            return true;
        case kScanCfgCmd:
            if (version != 5) {
                return false;
            }
            size = static_cast<u32>(sizeof(scan_config));
            return true;
        case kScanReqUmac:
            if (version != 15) {
                return false;
            }
            size = static_cast<u32>(sizeof(scan_req_umac_v14));
            return true;
        case kScanAbortUmac:
            size = static_cast<u32>(sizeof(umac_scan_abort));
            return true;
        case kAddSta:
            if (version != 12) {
                return false;
            }
            size = static_cast<u32>(sizeof(add_sta_cmd));
            return true;
        case kRemoveSta:
            size = static_cast<u32>(sizeof(rm_sta_cmd));
            return true;
        case kTxpathFlush:
            size = static_cast<u32>(sizeof(tx_path_flush_cmd));
            return true;
        case kMacContextCmd:
            if (version != 5) {
                return false;
            }
            size = static_cast<u32>(sizeof(mac_ctx_cmd));
            return true;
        case kBindingContextCmd:
            if (version != 2) {
                return false;
            }
            size = static_cast<u32>(sizeof(binding_cmd));
            return true;
        case kPowerTableCmd:
            size = static_cast<u32>(sizeof(device_power_cmd));
            return true;
        case kTxAntConfigurationCmd:
            size = static_cast<u32>(sizeof(tx_ant_cfg_cmd));
            return true;
        case kBtConfig:
            size = static_cast<u32>(sizeof(bt_coex_cmd));
            return true;
        case kStatisticsCmd:
            size = static_cast<u32>(sizeof(statistics_cmd));
            return true;
        case kMacPmPowerTable:
            size = static_cast<u32>(sizeof(mac_power_cmd));
            return true;
        case kMccUpdateCmd:
            if (version != 1) {
                return false;
            }
            size = static_cast<u32>(sizeof(mcc_update_cmd));
            return true;
        case kMcastFilterCmd:
            size = static_cast<u32>(sizeof(mcast_filter_cmd));
            return true;
        case kReplySfCfgCmd:
            size = static_cast<u32>(sizeof(sf_cfg_cmd));
            return true;
        case kReplyBeaconFilteringCmd:
            size = static_cast<u32>(sizeof(beacon_filter_cmd));
            return true;
        case kLtrConfig:
            size = static_cast<u32>(sizeof(ltr_config_cmd));
            return true;
        default:
            return false;
        }
    case kSystemGroup:
        if (opcode == kSocConfigurationCmd) {
            size = static_cast<u32>(sizeof(soc_configuration_cmd));
            return true;
        }
        if (opcode == kInitExtendedCfgCmd) {
            size = static_cast<u32>(sizeof(init_extended_cfg_cmd));
            return true;
        }
        return false;
    case kMacConfGroup:
        if (opcode == kSessionProtectionCmd) {
            size = static_cast<u32>(sizeof(session_prot_cmd));
            return true;
        }
        return false;
    case kPhyOpsGroup:
        if (opcode == kTempReportingThresholdsCmd) {
            size = static_cast<u32>(sizeof(temp_report_ths_cmd));
            return true;
        }
        return false;
    case kDataPathGroup:
        if (opcode == kRlcConfigCmd) {
            if (version != 2) {
                return false;
            }
            size = static_cast<u32>(sizeof(rlc_config_cmd));
            return true;
        }
        if (opcode == kTlcMngConfigCmd) {
            if (version != 4) {
                return false;
            }
            size = static_cast<u32>(sizeof(tlc_config_cmd_v4));
            return true;
        }
        if (opcode == kScdQueueConfigCmd) {
            if (version != 3) {
                return false;
            }
            size = static_cast<u32>(sizeof(scd_queue_cfg_cmd));
            return true;
        }
        return false;
    case kRegulatoryAndNvmGroup:
        if (opcode == kNvmAccessComplete) {
            size = static_cast<u32>(sizeof(nvm_access_complete_cmd));
            return true;
        }
        if (opcode == kNvmGetInfo) {
            if (version != 1) {
                return false;
            }
            size = static_cast<u32>(sizeof(struct nvm_get_info));
            return true;
        }
        return false;
    default:
        return false;
    }
}

inline void FakeAx200::handle_wrptr(u32 value) {
    const u32 qid = value >> kHbusTargWrptrQShift;
    const u32 index = value & 0xffffu;
    if (qid == kDqaCmdQueue) {
        if (!alive_posted_) {
            fail("command before ALIVE");
            return;
        }
        if (index >= kTxRingCount) {
            fail("command write pointer out of range");
            return;
        }
        u32 steps = 0;
        while (q0_head_ != index && steps < kTxRingCount) {
            process_command_slot(q0_head_);
            q0_head_ = (q0_head_ + 1) & (kTxRingCount - 1);
            ++steps;
        }
        return;
    }
    if (qid == kDqaMgmtQueue) {
        if (!queue1_enabled_) {
            fail("queue 1 frame before SCD_QUEUE_CONFIG");
            return;
        }
        if (!sta_present_ || !mac_present_) {
            fail("queue 1 frame without a station");
            return;
        }
        if (index >= kTxRingCount) {
            fail("TX write pointer out of range");
            return;
        }
        u32 steps = 0;
        while (queue1_head_ != index && steps < kTxRingCount) {
            process_tx_slot(queue1_head_);
            queue1_head_ = (queue1_head_ + 1) & (kTxRingCount - 1);
            ++steps;
        }
        return;
    }
    fail("write pointer for unknown queue");
}

inline void FakeAx200::process_command_slot(u32 slot_idx) {
    if (cmd_queue_addr_ == 0 ||
        cmd_queue_size_ != static_cast<u8>(tfd_queue_cb_size(kTxRingCount))) {
        fail("command queue not configured");
        return;
    }
    const u64 tfd_addr =
        cmd_queue_addr_ + static_cast<u64>(slot_idx) * sizeof(tfh_tfd);
    const u8* const tfd_mem = at(tfd_addr, sizeof(tfh_tfd));
    const u32 num_tbs = load16(tfd_mem);
    if (num_tbs != 1 && num_tbs != 2) {
        fail("command TFD num_tbs");
        return;
    }
    u8 raw[4096]{};
    u32 total = 0;
    u32 lengths[2]{};
    u64 addresses[2]{};
    for (u32 n = 0; n < num_tbs; ++n) {
        const u8* const tb =
            tfd_mem + offsetof(tfh_tfd, tbs) + n * sizeof(tfh_tb);
        const u16 len = load16(tb);
        const u64 addr = load64(tb + sizeof(u16));
        if (len == 0 || static_cast<u32>(len) > sizeof(raw) - total) {
            fail("command TFD TB length");
            return;
        }
        if (!copy_dma(addr, len, raw + total)) {
            return;
        }
        lengths[n] = len;
        addresses[n] = addr;
        total += len;
    }
    if (total < sizeof(cmd_header_wide)) {
        fail("command TFD short");
        return;
    }
    if (total > kFirstTbSize) {
        if (num_tbs != 2 || lengths[0] != kFirstTbSize ||
            lengths[1] != total - kFirstTbSize ||
            addresses[1] != addresses[0] + kFirstTbSize) {
            fail("command TFD split");
            return;
        }
    } else if (num_tbs != 1 || lengths[0] != total) {
        fail("command TFD split");
        return;
    }
    cmd_header_wide header{};
    std::memcpy(&header, raw, sizeof header);
    const u8 group = header.group_id;
    const u8 opcode = header.opcode;
    if (header.qid != kDqaCmdQueue) {
        fail("command header queue");
        return;
    }
    if (static_cast<u32>(header.idx) != slot_idx) {
        fail("command header index");
        return;
    }
    if (header.reserved != 0) {
        fail("command header reserved");
        return;
    }
    if (group == kLegacyGroup) {
        fail("group 0 command sent narrow");
        return;
    }
    if (group == kMacConfGroup &&
        (opcode == 0x08 || opcode == 0x09 || opcode == 0x0a || opcode == 0x0c)) {
        fail("MLD API command");
        return;
    }
    const u32 payload_bytes =
        total - static_cast<u32>(sizeof(cmd_header_wide));
    if (static_cast<u32>(header.length) != payload_bytes) {
        fail("command header length");
        return;
    }
    const u8 version = cmd_version(fw_info_, group, opcode);
    u32 expected = 0;
    if (!command_size(group, opcode, version, expected)) {
        fail("unsupported command");
        return;
    }
    const u8 expected_hdr_version =
        (group == kDataPathGroup && opcode == kRlcConfigCmd) ? 2u : 0u;
    if (header.version != expected_hdr_version) {
        fail("command header version");
        return;
    }
    if (payload_bytes != expected) {
        fail("command payload size");
        return;
    }
    const u32 command_key = wide_id(group, opcode) & 0xffffu;
    if (fail_next_.erase(command_key) != 0) {
        post_packet(static_cast<u8>(group | kCmdFailedMsk), opcode,
                    static_cast<u8>(slot_idx), 0, nullptr, 0);
        ++commands_processed_;
        return;
    }
    handle_command(group, opcode, slot_idx,
                   raw + sizeof(cmd_header_wide), payload_bytes);
    ++commands_processed_;
}

inline void FakeAx200::handle_command(u8 group, u8 opcode, u8 idx,
                                      const u8* data, u32 bytes) {
    const auto usable_mac = [](const u8 mac[6]) -> bool {
        static constexpr u8 kReserved[6] = {0x02, 0xcc, 0xaa, 0xff, 0xee, 0x00};
        if (mac == nullptr) {
            return false;
        }
        bool zero = true;
        bool broadcast = true;
        for (u32 i = 0; i < 6; ++i) {
            if (mac[i] != 0) {
                zero = false;
            }
            if (mac[i] != 0xff) {
                broadcast = false;
            }
        }
        return !zero && !broadcast && (mac[0] & 1u) == 0 &&
               std::memcmp(mac, kReserved, 6) != 0;
    };

    if (group == kSystemGroup && opcode == kInitExtendedCfgCmd) {
        init_extended_cfg_cmd cmd{};
        std::memcpy(&cmd, data, sizeof cmd);
        if (!require(cmd.init_flags == kInitNvm, "init config flags") ||
            !require(!init_extended_sent_, "init config repeated")) {
            return;
        }
        init_extended_sent_ = true;
        post_command_reply(group, opcode, idx, data, bytes);
        return;
    }
    if (group == kRegulatoryAndNvmGroup && opcode == kNvmAccessComplete) {
        nvm_access_complete_cmd cmd{};
        std::memcpy(&cmd, data, sizeof cmd);
        if (!require(init_extended_sent_, "NVM access before init config") ||
            !require(cmd.reserved == 0, "NVM access reserved")) {
            return;
        }
        post_command_reply(group, opcode, idx, data, bytes);
        post_notification(kLegacyGroup, kInitCompleteNotif, 0, nullptr, 0);
        init_complete_posted_ = true;
        return;
    }
    if (group == kRegulatoryAndNvmGroup && opcode == kNvmGetInfo) {
        struct nvm_get_info cmd{};
        std::memcpy(&cmd, data, sizeof cmd);
        if (!require(init_complete_posted_, "NVM get before init complete") ||
            !require(cmd.reserved == 0, "NVM get reserved")) {
            return;
        }
        post_command_reply(group, opcode, idx, data, bytes);
        return;
    }
    if (group == kLongGroup && opcode == kTxAntConfigurationCmd) {
        tx_ant_cfg_cmd cmd{};
        std::memcpy(&cmd, data, sizeof cmd);
        if (!require(cmd.valid == static_cast<u32>(nvm_tx_ant),
                     "TX antenna configuration")) {
            return;
        }
        post_command_reply(group, opcode, idx, data, bytes);
        return;
    }
    if (group == kLongGroup && opcode == kBtConfig) {
        bt_coex_cmd cmd{};
        std::memcpy(&cmd, data, sizeof cmd);
        if (!require(cmd.mode == kBtCoexWifi && cmd.enabled_modules == 0,
                     "BT configuration")) {
            return;
        }
        post_command_reply(group, opcode, idx, data, bytes);
        return;
    }
    if (group == kSystemGroup && opcode == kSocConfigurationCmd) {
        soc_configuration_cmd cmd{};
        std::memcpy(&cmd, data, sizeof cmd);
        if (!require(cmd.flags == kSocConfigCmdFlagsDiscrete &&
                         cmd.latency == 0,
                     "SOC configuration")) {
            return;
        }
        post_command_reply(group, opcode, idx, data, bytes);
        return;
    }
    if (group == kLongGroup && opcode == kLtrConfig) {
        ltr_config_cmd cmd{};
        std::memcpy(&cmd, data, sizeof cmd);
        if (!require(cmd.flags == kLtrCfgFlagFeatureEnable, "LTR config")) {
            return;
        }
        post_command_reply(group, opcode, idx, data, bytes);
        return;
    }
    if (group == kPhyOpsGroup && opcode == kTempReportingThresholdsCmd) {
        temp_report_ths_cmd cmd{};
        std::memcpy(&cmd, data, sizeof cmd);
        if (!require(cmd.num_temps == 0, "temperature thresholds")) {
            return;
        }
        for (u32 i = 0; i < kMaxDtsTrips; ++i) {
            if (!require(cmd.thresholds[i] == 0, "temperature thresholds")) {
                return;
            }
        }
        post_command_reply(group, opcode, idx, data, bytes);
        return;
    }
    if (group == kLongGroup && opcode == kPowerTableCmd) {
        device_power_cmd cmd{};
        std::memcpy(&cmd, data, sizeof cmd);
        if (!require(cmd.flags == 0, "power flags")) {
            return;
        }
        post_command_reply(group, opcode, idx, data, bytes);
        return;
    }
    if (group == kLongGroup && opcode == kMccUpdateCmd) {
        mcc_update_cmd cmd{};
        std::memcpy(&cmd, data, sizeof cmd);
        if (!require(cmd.source_id == static_cast<u8>(kMccSourceGetCurrent),
                     "MCC source")) {
            return;
        }
        lar_country_ = cmd.mcc;
        post_command_reply(group, opcode, idx, data, bytes);
        return;
    }
    if (group == kLongGroup && opcode == kScanCfgCmd) {
        scan_config cmd{};
        std::memcpy(&cmd, data, sizeof cmd);
        if (!require(cmd.enable_cam_mode == 0 &&
                         cmd.enable_promiscuous_mode == 0 &&
                         cmd.bcast_sta_id == 0 && cmd.reserved == 0,
                     "scan config flags") ||
            !require(cmd.tx_chains == static_cast<u32>(nvm_tx_ant) &&
                         cmd.rx_chains == static_cast<u32>(nvm_rx_ant),
                     "scan config antennas")) {
            return;
        }
        post_command_reply(group, opcode, idx, data, bytes);
        return;
    }
    if (group == kLongGroup && opcode == kReplyBeaconFilteringCmd) {
        for (u32 i = 0; i < bytes; ++i) {
            if (!require(data[i] == 0, "beacon filter disabled")) {
                return;
            }
        }
        post_command_reply(group, opcode, idx, data, bytes);
        return;
    }
    if (group == kMacConfGroup && opcode == kSessionProtectionCmd) {
        session_prot_cmd cmd{};
        std::memcpy(&cmd, data, sizeof cmd);
        if (!require(cmd.id_and_color == 0, "session id") ||
            !require(cmd.conf_id == kSessionProtectConfAssoc, "session conf")) {
            return;
        }
        if (cmd.action == kFwCtxtActionAdd) {
            if (!require(mac_present_, "session without MAC") ||
                !require(cmd.duration_tu != 0, "session duration")) {
                return;
            }
            session_present_ = true;
            post_command_reply(group, opcode, idx, data, bytes);
            u8 notif[sizeof(session_prot_notif)]{};
            store32(notif + offsetof(session_prot_notif, mac_id),
                    cmd.id_and_color);
            store32(notif + offsetof(session_prot_notif, status), 1);
            store32(notif + offsetof(session_prot_notif, start), 1);
            store32(notif + offsetof(session_prot_notif, conf_id), cmd.conf_id);
            post_notification(kMacConfGroup, kSessionProtectionNotif, 0, notif,
                              sizeof notif);
            return;
        }
        if (cmd.action == kFwCtxtActionRemove) {
            if (!require(session_present_, "session remove absent")) {
                return;
            }
            session_present_ = false;
            post_command_reply(group, opcode, idx, data, bytes);
            return;
        }
        fail("session action");
        return;
    }
    if (group == kLongGroup && opcode == kPhyContextCmd) {
        phy_context_cmd_uhb cmd{};
        std::memcpy(&cmd, data, sizeof cmd);
        if (!require(cmd.id_and_color == 0, "PHY context id") ||
            !require(cmd.lmac_id == kLmac24gIndex, "PHY context lmac") ||
            !require(static_cast<u32>(cmd.ci.width) == kPhyVhtChannelMode20,
                     "PHY context width")) {
            return;
        }
        if (cmd.action == kFwCtxtActionRemove) {
            if (!require(phy_present_, "PHY remove absent")) {
                return;
            }
            phy_present_ = false;
            phy_channel_ = 0;
            phy_five_ = false;
            post_command_reply(group, opcode, idx, data, bytes);
            return;
        }
        if (!require(cmd.action == kFwCtxtActionAdd ||
                         cmd.action == kFwCtxtActionModify,
                     "PHY context action")) {
            return;
        }
        if (cmd.action == kFwCtxtActionAdd) {
            if (!require(!phy_present_, "PHY add already present")) {
                return;
            }
        } else if (!require(phy_present_, "PHY modify absent")) {
            return;
        }
        bool five = false;
        if (!require(valid_channel(cmd.ci.channel, cmd.ci.band, five),
                     "PHY channel")) {
            return;
        }
        phy_present_ = true;
        phy_channel_ = cmd.ci.channel;
        phy_five_ = five;
        post_command_reply(group, opcode, idx, data, bytes);
        return;
    }
    if (group == kDataPathGroup && opcode == kRlcConfigCmd) {
        rlc_config_cmd cmd{};
        std::memcpy(&cmd, data, sizeof cmd);
        if (!require(phy_present_, "RLC without PHY") ||
            !require(cmd.phy_id == 0, "RLC phy id")) {
            return;
        }
        post_command_reply(group, opcode, idx, data, bytes);
        return;
    }
    if (group == kLongGroup && opcode == kMacContextCmd) {
        mac_ctx_cmd cmd{};
        std::memcpy(&cmd, data, sizeof cmd);
        if (!require(cmd.id_and_color == 0, "MAC context id")) {
            return;
        }
        if (cmd.action == kFwCtxtActionAdd) {
            if (!require(phy_present_ && !mac_present_, "MAC add state") ||
                !require(cmd.mac_type == kFwMacTypeBssSta, "MAC type") ||
                !require(usable_mac(cmd.node_addr), "MAC address") ||
                !require(usable_mac(cmd.bssid_addr), "MAC BSSID")) {
                return;
            }
            std::memcpy(mac_addr_, cmd.node_addr, sizeof mac_addr_);
            std::memcpy(mac_bssid_, cmd.bssid_addr, sizeof mac_bssid_);
            mac_present_ = true;
            mac_associated_ = false;
            post_command_reply(group, opcode, idx, data, bytes);
            return;
        }
        if (cmd.action == kFwCtxtActionModify) {
            if (!require(mac_present_, "MAC modify absent") ||
                !require(cmd.mac_type == kFwMacTypeBssSta, "MAC type") ||
                !require(std::memcmp(cmd.node_addr, mac_addr_,
                                     sizeof mac_addr_) == 0 &&
                             std::memcmp(cmd.bssid_addr, mac_bssid_,
                                         sizeof mac_bssid_) == 0,
                         "MAC modify address")) {
                return;
            }
            const bool assoc = cmd.sta.is_assoc != 0;
            if (assoc &&
                !require(session_present_ && sta_present_ &&
                             sta_assoc_id_ != 0,
                         "association without session")) {
                return;
            }
            mac_associated_ = assoc;
            last_mac_assoc_ = assoc;
            last_mac_assoc_id_ = cmd.sta.assoc_id;
            last_mac_dtim_tsf_ = cmd.sta.dtim_tsf;
            last_mac_dtim_time_ = cmd.sta.dtim_time;
            last_mac_dtim_interval_ = cmd.sta.dtim_interval;
            post_command_reply(group, opcode, idx, data, bytes);
            return;
        }
        if (cmd.action == kFwCtxtActionRemove) {
            if (!require(mac_present_, "MAC remove absent")) {
                return;
            }
            mac_present_ = false;
            mac_associated_ = false;
            post_command_reply(group, opcode, idx, data, bytes);
            return;
        }
        fail("MAC context action");
        return;
    }
    if (group == kLongGroup && opcode == kBindingContextCmd) {
        binding_cmd cmd{};
        std::memcpy(&cmd, data, sizeof cmd);
        u32 forced = 0;
        if (take_command_status(group, opcode, forced) && forced != 0) {
            u8 payload[sizeof(u32)]{};
            store32(payload, forced);
            post_packet(group, opcode, idx, 0, payload, sizeof payload);
            return;
        }
        if (!require(cmd.id_and_color == 0, "binding id")) {
            return;
        }
        if (cmd.action == kFwCtxtActionAdd) {
            if (!require(mac_present_ && !binding_present_,
                         "binding add state") ||
                !require(cmd.macs[0] == 0 &&
                             cmd.macs[1] == kFwCtxtInvalid &&
                             cmd.macs[2] == kFwCtxtInvalid &&
                             cmd.phy == 0 && cmd.lmac_id == kLmac24gIndex,
                         "binding fields")) {
                return;
            }
            binding_present_ = true;
            post_command_reply(group, opcode, idx, data, bytes);
            return;
        }
        if (cmd.action == kFwCtxtActionRemove) {
            if (!require(binding_present_, "binding remove absent")) {
                return;
            }
            binding_present_ = false;
            post_command_reply(group, opcode, idx, data, bytes);
            return;
        }
        if (cmd.action == kFwCtxtActionModify) {
            if (!require(binding_present_, "binding modify absent")) {
                return;
            }
            post_command_reply(group, opcode, idx, data, bytes);
            return;
        }
        fail("binding action");
        return;
    }
    if (group == kLongGroup && opcode == kAddSta) {
        add_sta_cmd cmd{};
        std::memcpy(&cmd, data, sizeof cmd);
        u32 forced = 0;
        if (take_command_status(group, opcode, forced) &&
            (forced & kAddStaStatusMask) != kAddStaSuccess) {
            u8 payload[sizeof(u32)]{};
            store32(payload, forced);
            post_packet(group, opcode, idx, 0, payload, sizeof payload);
            return;
        }
        if (!require(cmd.sta_id == kStationId &&
                         cmd.station_type == kStaLink &&
                         cmd.mac_id_n_color == 0,
                     "station identity")) {
            return;
        }
        if (cmd.add_modify == 0) {
            if (!require(mac_present_ && binding_present_ && !sta_present_,
                         "ADD_STA state") ||
                !require(std::memcmp(cmd.addr, mac_bssid_, sizeof mac_bssid_) ==
                             0,
                         "ADD_STA BSSID") ||
                !require(usable_mac(cmd.addr), "ADD_STA address") ||
                !require(cmd.assoc_id == 0, "ADD_STA assoc id")) {
                return;
            }
            sta_present_ = true;
            sta_assoc_id_ = 0;
            post_command_reply(group, opcode, idx, data, bytes);
            return;
        }
        if (static_cast<u32>(cmd.add_modify) == kStaModeModify) {
            bool addr_zero = true;
            for (u32 i = 0; i < 6; ++i) {
                if (cmd.addr[i] != 0) {
                    addr_zero = false;
                }
            }
            if (!require(sta_present_, "ADD_STA update absent") ||
                !require(addr_zero ||
                             std::memcmp(cmd.addr, mac_bssid_,
                                         sizeof mac_bssid_) == 0,
                         "ADD_STA update BSSID")) {
                return;
            }
            if (cmd.assoc_id != 0) {
                if (!require(session_present_,
                             "association without session")) {
                    return;
                }
                sta_assoc_id_ = cmd.assoc_id;
            }
            post_command_reply(group, opcode, idx, data, bytes);
            return;
        }
        fail("ADD_STA mode");
        return;
    }
    if (group == kLongGroup && opcode == kRemoveSta) {
        rm_sta_cmd cmd{};
        std::memcpy(&cmd, data, sizeof cmd);
        if (!require(cmd.sta_id == kStationId, "REMOVE_STA id") ||
            !require(sta_present_, "REMOVE_STA absent")) {
            return;
        }
        sta_present_ = false;
        sta_assoc_id_ = 0;
        post_command_reply(group, opcode, idx, data, bytes);
        return;
    }
    if (group == kDataPathGroup && opcode == kScdQueueConfigCmd) {
        scd_queue_cfg_cmd cmd{};
        std::memcpy(&cmd, data, sizeof cmd);
        if (cmd.operation == kScdQueueAdd) {
            if (!require(sta_present_ && !queue1_enabled_,
                         "queue add state") ||
                !require(cmd.u.add.sta_mask == (1u << kStationId),
                         "queue station mask") ||
                !require(static_cast<u32>(cmd.u.add.tid) == kMgmtTid,
                         "queue TID") ||
                !require(cmd.u.add.flags == 0, "queue flags") ||
                !require(cmd.u.add.cb_size == tfd_queue_cb_size(kTxRingCount),
                         "queue cb size")) {
                return;
            }
            const u64 tfd_addr = cmd.u.add.tfdq_dram_addr;
            const u64 bc_addr = cmd.u.add.bc_dram_addr;
            if (!require((tfd_addr % 256u) == 0 && (bc_addr % 64u) == 0,
                         "queue address alignment")) {
                return;
            }
            at(tfd_addr, kTxRingCount * static_cast<u32>(sizeof(tfh_tfd)));
            at(bc_addr, sizeof(agn_scd_bc_tbl));
            queue1_tfd_phys_ = tfd_addr;
            queue1_bc_phys_ = bc_addr;
            queue1_tid_ = cmd.u.add.tid;
            queue1_head_ = 0;
            std::fill(tx_slot_pending_, tx_slot_pending_ + kTxRingCount, false);
            tx_batch_pending_ = 0;
            queue1_enabled_ = true;
            post_command_reply(group, opcode, idx, data, bytes);
            return;
        }
        if (cmd.operation == kScdQueueRemove) {
            if (!require(queue1_enabled_, "queue remove absent") ||
                !require(cmd.u.remove.sta_mask == (1u << kStationId) &&
                             cmd.u.remove.tid ==
                                 static_cast<u32>(queue1_tid_),
                         "queue remove fields")) {
                return;
            }
            queue1_enabled_ = false;
            queue1_tid_ = 0;
            queue1_tfd_phys_ = 0;
            queue1_bc_phys_ = 0;
            queue1_head_ = 0;
            std::fill(tx_slot_pending_, tx_slot_pending_ + kTxRingCount, false);
            tx_batch_pending_ = 0;
            post_command_reply(group, opcode, idx, data, bytes);
            return;
        }
        fail("queue operation");
        return;
    }
    if (group == kLongGroup && opcode == kTxpathFlush) {
        tx_path_flush_cmd cmd{};
        std::memcpy(&cmd, data, sizeof cmd);
        if (!require(cmd.sta_id == kStationId, "flush station")) {
            return;
        }
        post_command_reply(group, opcode, idx, data, bytes);
        return;
    }
    if (group == kLongGroup && opcode == kMcastFilterCmd) {
        mcast_filter_cmd cmd{};
        std::memcpy(&cmd, data, sizeof cmd);
        if (!require(mac_present_, "multicast without MAC") ||
            !require(cmd.filter_own == 1 && cmd.port_id == 0 &&
                         cmd.count == 0 && cmd.pass_all == 1,
                     "multicast filter") ||
            !require(std::memcmp(cmd.bssid, mac_bssid_, sizeof mac_bssid_) == 0,
                     "multicast BSSID")) {
            return;
        }
        post_command_reply(group, opcode, idx, data, bytes);
        return;
    }
    if (group == kLongGroup && opcode == kMacPmPowerTable) {
        mac_power_cmd cmd{};
        std::memcpy(&cmd, data, sizeof cmd);
        if (!require(cmd.id_and_color == 0 && cmd.flags == 0,
                     "MAC power CAM")) {
            return;
        }
        post_command_reply(group, opcode, idx, data, bytes);
        return;
    }
    if (group == kLongGroup && opcode == kReplySfCfgCmd) {
        sf_cfg_cmd cmd{};
        std::memcpy(&cmd, data, sizeof cmd);
        u32 forced = 0;
        if (take_command_status(group, opcode, forced) && forced != 0) {
            u8 payload[sizeof(u32)]{};
            store32(payload, forced);
            post_packet(group, opcode, idx, 0, payload, sizeof payload);
            return;
        }
        if (!require(cmd.state == kSfFullOn || cmd.state == kSfInitOff,
                     "SF config state")) {
            return;
        }
        post_command_reply(group, opcode, idx, data, bytes);
        return;
    }
    if (group == kLongGroup && opcode == kStatisticsCmd) {
        statistics_cmd cmd{};
        std::memcpy(&cmd, data, sizeof cmd);
        if (!require(cmd.flags == kStatisticsFlgClear, "statistics clear")) {
            return;
        }
        post_command_reply(group, opcode, idx, data, bytes);
        return;
    }
    if (group == kDataPathGroup && opcode == kTlcMngConfigCmd) {
        tlc_config_cmd_v4 cmd{};
        std::memcpy(&cmd, data, sizeof cmd);
        if (!require(cmd.sta_id == kStationId, "TLC station") ||
            !require(static_cast<u32>(cmd.max_ch_width) ==
                         kTlcMngChWidth20mhz,
                     "TLC width") ||
            !require(static_cast<u32>(cmd.mode) == kTlcMngModeNonHt,
                     "TLC mode") ||
            !require(static_cast<u32>(cmd.chains) == kTlcMngChainAMsk,
                     "TLC chains") ||
            !require(cmd.max_mpdu_len == 2346, "TLC MPDU length")) {
            return;
        }
        post_command_reply(group, opcode, idx, data, bytes);
        return;
    }
    if (group == kLongGroup && opcode == kScanReqUmac) {
        scan_req_umac_v14 req{};
        std::memcpy(&req, data, sizeof req);
        if (!require(!scanning_, "scan already running") ||
            !require(req.uid == 0u, "scan uid")) {
            return;
        }
        const u8 count = req.scan_params.channel_params.count;
        const u32 channel_count = count;
        if (!require(channel_count <= kMaxScanChannels,
                     "scan channel count")) {
            return;
        }
        std::vector<u8> channels;
        channels.reserve(channel_count);
        for (u32 i = 0; i < channel_count; ++i) {
            const scan_channel_cfg_umac& cfg =
                req.scan_params.channel_params.channel_config[i];
            bool five = false;
            if (!require(valid_channel(cfg.v2.channel_num, cfg.v2.band, five),
                         "scan channel")) {
                return;
            }
            channels.push_back(cfg.v2.channel_num);
        }
        scan_uid_ = req.uid;
        scan_channels_ = std::move(channels);
        scan_index_ = 0;
        scan_due_ = now_us_ + kScanDwellUs;
        scanning_ = !scan_channels_.empty();
        post_command_reply(group, opcode, idx, data, bytes);
        if (scan_channels_.empty()) {
            finish_scan();
        }
        return;
    }
    if (group == kLongGroup && opcode == kScanAbortUmac) {
        umac_scan_abort cmd{};
        std::memcpy(&cmd, data, sizeof cmd);
        (void)cmd;
        scanning_ = false;
        scan_channels_.clear();
        scan_index_ = 0;
        scan_due_ = 0;
        post_command_reply(group, opcode, idx, data, bytes);
        return;
    }
    fail("unsupported command");
}

inline void FakeAx200::process_tx_slot(u32 slot_idx) {
    if (queue1_tfd_phys_ == 0 || queue1_bc_phys_ == 0) {
        fail("queue 1 addresses not set");
        return;
    }
    if (tx_slot_pending_[slot_idx]) {
        fail("TX slot reused before completion");
        return;
    }
    const u64 tfd_addr =
        queue1_tfd_phys_ + static_cast<u64>(slot_idx) * sizeof(tfh_tfd);
    const u8* const tfd_mem = at(tfd_addr, sizeof(tfh_tfd));
    const u32 num_tbs = load16(tfd_mem);
    if (num_tbs != 2 && num_tbs != 3) {
        fail("TX TFD num_tbs");
        return;
    }
    const u8* const tb0 = tfd_mem + offsetof(tfh_tfd, tbs);
    const u16 len0 = load16(tb0);
    const u64 addr0 = load64(tb0 + sizeof(u16));
    const u8* const tb1 = tb0 + sizeof(tfh_tb);
    const u16 len1 = load16(tb1);
    const u64 addr1 = load64(tb1 + sizeof(u16));
    const u8* const tb2 = tb1 + sizeof(tfh_tb);
    // A frame with nothing after its header has no payload buffer.
    const u16 len2 = num_tbs == 3 ? load16(tb2) : 0;
    const u64 addr2 = num_tbs == 3 ? load64(tb2 + sizeof(u16)) : 0;
    if (static_cast<u32>(len0) != kFirstTbSize) {
        fail("TX TFD TB0 length");
        return;
    }
    if (len1 == 0 ||
        static_cast<u32>(len1) > sizeof(device_cmd) - kFirstTbSize) {
        fail("TX TFD TB1 length");
        return;
    }
    if (addr1 != addr0 + kFirstTbSize) {
        fail("TX TFD TB split");
        return;
    }
    u8 slot_bytes[sizeof(device_cmd)]{};
    if (!copy_dma(addr0, len0, slot_bytes) ||
        !copy_dma(addr1, len1, slot_bytes + kFirstTbSize)) {
        return;
    }
    const u32 slot_len = static_cast<u32>(len0) + len1;
    if (slot_bytes[0] != kTxCmd || slot_bytes[1] != 0 ||
        slot_bytes[2] != static_cast<u8>(slot_idx) ||
        slot_bytes[3] != kDqaMgmtQueue) {
        fail("TX command header");
        return;
    }
    tx_cmd_gen2 tx{};
    std::memcpy(&tx, slot_bytes + sizeof(cmd_header), sizeof tx);
    const u32 offload = static_cast<u32>(tx.offload_assist);
    const u32 offload_mask = (kTxCmdOffldMhMask << 8) | kTxCmdOffldPad;
    if ((offload & ~offload_mask) != 0) {
        fail("TX offload bits");
        return;
    }
    const u32 hdr_words = (offload >> 8) & kTxCmdOffldMhMask;
    const u32 hdrlen = hdr_words * 2u;
    if (hdrlen < 24u || hdrlen > 64u) {
        fail("TX header length");
        return;
    }
    const bool pad_flag = (offload & kTxCmdOffldPad) != 0;
    u32 pad = 0;
    if ((hdrlen & 3u) != 0u) {
        if (!pad_flag) {
            fail("TX pad flag");
            return;
        }
        pad = 4u - (hdrlen & 3u);
    } else if (pad_flag) {
        fail("TX pad flag");
        return;
    }
    const u32 header_at =
        static_cast<u32>(sizeof(cmd_header) + sizeof(tx_cmd_gen2));
    const u32 expected_slot = header_at + hdrlen + pad;
    if (slot_len != expected_slot) {
        fail("TX slot TB split");
        return;
    }
    const u8* const header_bytes = slot_bytes + header_at;
    if (header_length(header_bytes, hdrlen) != hdrlen) {
        fail("TX MAC header length");
        return;
    }
    for (u32 i = 0; i < pad; ++i) {
        if (slot_bytes[header_at + hdrlen + i] != 0) {
            fail("TX pad bytes");
            return;
        }
    }
    if (static_cast<u32>(tx.len) > kTxPayloadBytes ||
        static_cast<u32>(tx.len) < hdrlen) {
        fail("TX frame length");
        return;
    }
    const u32 payload_len = static_cast<u32>(tx.len) - hdrlen;
    if (static_cast<u32>(len2) != payload_len) {
        fail("TX TFD TB2 length");
        return;
    }
    u8 frame[kTxPayloadBytes]{};
    std::memcpy(frame, header_bytes, hdrlen);
    if (payload_len != 0 &&
        !copy_dma(addr2, payload_len, frame + hdrlen)) {
        return;
    }
    if (header_length(frame, static_cast<u32>(tx.len)) != hdrlen) {
        fail("TX MAC header mismatch");
        return;
    }
    if ((tx.flags & kTxFlagsEncryptDis) == 0) {
        fail("TX_FLAGS_ENCRYPT_DIS missing");
        return;
    }
    if ((tx.flags & ~(kTxFlagsCmdRate | kTxFlagsEncryptDis |
                      kTxFlagsHighPri)) != 0) {
        fail("TX flags reserved");
        return;
    }
    const bool data = (frame[0] & 0x0cu) == 0x08u;
    const bool multicast = (frame[4] & 1u) != 0;
    const bool expect_rate = !data || multicast;
    if (((tx.flags & kTxFlagsCmdRate) != 0) != expect_rate) {
        fail("TX_FLAGS_CMD_RATE mismatch");
        return;
    }
    const u32 mod_mask = 7u << kRateMcsModTypePos;
    if (expect_rate) {
        const u32 mod = tx.rate_n_flags & mod_mask;
        const u32 rate_index = tx.rate_n_flags & kRateLegacyRateMsk;
        if ((tx.rate_n_flags & kRateMcsAntAMsk) == 0) {
            fail("TX rate antenna");
            return;
        }
        if ((tx.rate_n_flags &
             ~(kRateMcsAntAMsk | mod_mask | kRateLegacyRateMsk)) != 0) {
            fail("TX rate bits");
            return;
        }
        if (mod == kRateMcsCckMsk) {
            if (rate_index > 3) {
                fail("TX CCK rate index");
                return;
            }
            if (phy_five_) {
                fail("TX CCK on 5 GHz");
                return;
            }
        } else if (mod == kRateMcsLegacyOfdmMsk) {
            if (rate_index > 7) {
                fail("TX OFDM rate index");
                return;
            }
        } else {
            fail("TX rate modulation");
            return;
        }
    } else if (tx.rate_n_flags != 0) {
        fail("TX rate for scaled data");
        return;
    }
    if (is_eapol(frame, static_cast<u32>(tx.len)) !=
        ((tx.flags & kTxFlagsHighPri) != 0)) {
        fail("TX_FLAGS_HIGH_PRI mismatch");
        return;
    }
    const u8* const bc_mem = at(queue1_bc_phys_, sizeof(agn_scd_bc_tbl));
    const u16 bc = load16(bc_mem + slot_idx * sizeof(u16));
    if (bc != bc_entry(tx.len, num_tbs)) {
        fail("TX byte-count entry");
        return;
    }
    if (!sta_present_ || !mac_present_ || !phy_present_ ||
        phy_channel_ == 0) {
        fail("queue 1 frame without a joined station");
        return;
    }
    if (std::memcmp(frame + 4, mac_bssid_, sizeof mac_bssid_) != 0) {
        fail("queue 1 frame destination");
        return;
    }
    bool matched = false;
    for (wifi::ApSim* ap : aps_) {
        if (ap != nullptr &&
            static_cast<u32>(ap->config().channel) == phy_channel_ &&
            std::memcmp(ap->config().bssid, frame + 4, 6) == 0) {
            matched = true;
            break;
        }
    }
    if (!matched) {
        fail("queue 1 frame without an AP on the channel");
        return;
    }
    for (wifi::ApSim* ap : aps_) {
        if (ap != nullptr &&
            static_cast<u32>(ap->config().channel) == phy_channel_) {
            ap->receive_air(frame, static_cast<u32>(tx.len), now_us_);
        }
    }
    ++frames_sent_;
    tx_slot_pending_[slot_idx] = true;
    ++tx_batch_pending_;
    if (tx_batch <= 1 || tx_batch_pending_ >= tx_batch) {
        u8 resp[sizeof(tx_resp) + sizeof(u32)]{};
        resp[offsetof(tx_resp, frame_count)] = 1;
        store16(resp + offsetof(tx_resp, status) +
                    offsetof(agg_tx_status, status),
                static_cast<u16>(kTxStatusSuccess));
        const u32 next = (slot_idx + 1u) % kTxRingCount;
        store32(resp + offsetof(tx_resp, status) + sizeof(agg_tx_status), next);
        post_packet(kLegacyGroup, kTxCmd, static_cast<u8>(slot_idx),
                    static_cast<u8>(kDqaMgmtQueue), resp, sizeof resp);
        const u32 count = tx_batch <= 1 ? 1u : tx_batch_pending_;
        for (u32 i = 0; i < count; ++i) {
            const u32 index =
                (slot_idx + kTxRingCount - i) & (kTxRingCount - 1u);
            tx_slot_pending_[index] = false;
        }
        tx_batch_pending_ = 0;
    }
}

inline void FakeAx200::finish_scan() {
    const u32 count = static_cast<u32>(scan_channels_.size());
    const u8 last = count == 0u ? static_cast<u8>(0) : scan_channels_[count - 1];
    const u32 uid = scan_uid_;
    scanning_ = false;
    scan_channels_.clear();
    scan_index_ = 0;
    scan_due_ = 0;
    u8 iter[sizeof(umac_scan_iter_complete_notif)]{};
    store32(iter + offsetof(umac_scan_iter_complete_notif, uid), uid);
    iter[offsetof(umac_scan_iter_complete_notif, scanned_channels)] =
        static_cast<u8>(count);
    iter[offsetof(umac_scan_iter_complete_notif, last_channel)] = last;
    store32(iter + offsetof(umac_scan_iter_complete_notif, tsf_low),
            static_cast<u32>(now_us_));
    store32(iter + offsetof(umac_scan_iter_complete_notif, tsf_high),
            static_cast<u32>(now_us_ >> 32));
    post_notification(kLegacyGroup, kScanIterationCompleteUmac, 0, iter,
                      sizeof iter);
    u8 complete[sizeof(umac_scan_complete)]{};
    store32(complete + offsetof(umac_scan_complete, uid), uid);
    post_notification(kLegacyGroup, kScanCompleteUmac, 0, complete,
                      sizeof complete);
}

inline void FakeAx200::collect_air() {
    const u32 channel = phy_channel_for_air();
    if (channel == 0) {
        return;
    }
    for (wifi::ApSim* ap : aps_) {
        if (ap == nullptr ||
            static_cast<u32>(ap->config().channel) != channel) {
            continue;
        }
        for (u32 n = 0; n < 16; ++n) {
            u8 frame[wifi::kAirFrameBytes];
            const u32 bytes = ap->send_air(frame, sizeof frame, now_us_);
            if (bytes == 0) {
                break;
            }
            deliver_air_frame(*ap, frame, bytes);
        }
    }
}

inline void FakeAx200::deliver_air_frame(wifi::ApSim& ap, const u8* frame,
                                         u32 bytes) {
    if (frame == nullptr || bytes < 24u || bytes > wifi::kAirFrameBytes) {
        fail("air frame length");
        return;
    }
    const u32 hdrlen = header_length(frame, bytes);
    if (hdrlen == 0) {
        fail("air frame header");
        return;
    }
    const bool pad = hdrlen == 26;
    const u32 mpdu_len = bytes + (pad ? 2u : 0u);
    u8 payload[kRxDescSizeV1 + wifi::kAirFrameBytes + 2]{};
    store16(payload + offsetof(rx_mpdu_desc, mpdu_len),
            static_cast<u16>(mpdu_len));
    payload[offsetof(rx_mpdu_desc, mac_flags2)] =
        pad ? static_cast<u8>(kRxMpduMflg2Pad) : static_cast<u8>(0);
    store32(payload + offsetof(rx_mpdu_desc, status),
            kRxMpduResStatusCrcOk | kRxMpduResStatusOverrunOk);
    const u32 v1 = offsetof(rx_mpdu_desc, v1);
    const i32 dbm = ap.config().signal_dbm;
    const u8 energy = dbm < 0 ? static_cast<u8>(-dbm) : static_cast<u8>(0);
    payload[v1 + offsetof(rx_mpdu_desc_v1, energy_a)] = energy;
    payload[v1 + offsetof(rx_mpdu_desc_v1, energy_b)] = 0;
    payload[v1 + offsetof(rx_mpdu_desc_v1, channel)] = ap.config().channel;
    store32(payload + v1 + offsetof(rx_mpdu_desc_v1, gp2_on_air_rise),
            static_cast<u32>(now_us_));
    store32(payload + v1 + offsetof(rx_mpdu_desc_v1, tsf_on_air_rise0),
            static_cast<u32>(now_us_));
    store32(payload + v1 + offsetof(rx_mpdu_desc_v1, tsf_on_air_rise1),
            static_cast<u32>(now_us_ >> 32));
    u8* const mpdu = payload + kRxDescSizeV1;
    if (pad) {
        std::memcpy(mpdu, frame, hdrlen);
        std::memset(mpdu + hdrlen, 0, 2);
        std::memcpy(mpdu + hdrlen + 2, frame + hdrlen, bytes - hdrlen);
    } else {
        std::memcpy(mpdu, frame, bytes);
    }
    if (bytes >= 24 && frame[0] == 0x80) {
        have_last_beacon_ = true;
        last_beacon_tsf_ = now_us_;
        last_beacon_gp2_ = static_cast<u32>(now_us_);
    }
    ++air_frames_delivered_;
    post_packet(kLegacyGroup, kReplyRxMpduCmd, 0, 0x80, payload,
                kRxDescSizeV1 + mpdu_len);
}

inline void FakeAx200::reset_device() {
    if (status_wr_ptr_ != 0) {
        Block* block = find_block(status_wr_ptr_, sizeof(rb_status));
        if (block != nullptr) {
            const u64 offset = status_wr_ptr_ - block->phys;
            std::memset(block->mem.data() + offset, 0, sizeof(rb_status));
        }
    }
    hw_if_config_ = 0;
    nic_ready_ = false;
    nic_ready_pending_ = false;
    nic_ready_due_ = 0;
    gp_cntrl_ = 0;
    clock_ready_ = false;
    clock_pending_ = false;
    clock_due_ = 0;
    csr_int_ = 0;
    csr_int_mask_ = 0;
    fh_int_ = 0;
    gp1_ = 0;
    reset_reg_ = 0;
    master_disabled_ = false;
    chick_msi_ = false;
    rx_dma_idle_ = true;
    wrptr_ = 0;
    rfh_widx_trg_ = 0;
    ctxt_info_ba_ = 0;
    mem_raddr_ = 0;
    mem_waddr_ = 0;
    prph_raddr_ = 0;
    prph_waddr_ = 0;
    regs_.clear();
    prph_.clear();
    std::fill(sram_.begin(), sram_.end(), 0);
    loading_ = false;
    alive_due_ = 0;
    alive_irq_ = false;
    alive_posted_ = false;
    free_rbd_addr_ = 0;
    status_wr_ptr_ = 0;
    cmd_queue_addr_ = 0;
    cmd_queue_size_ = 0;
    q0_head_ = 0;
    rx_filled_buffers_ = 0;
    rx_buffer_active_ = false;
    rx_current_packets_ = 0;
    rx_current_offset_ = 0;
    rx_current_buffer_ = 0;
    phy_present_ = false;
    phy_channel_ = 0;
    phy_five_ = false;
    mac_present_ = false;
    mac_associated_ = false;
    binding_present_ = false;
    sta_present_ = false;
    sta_assoc_id_ = 0;
    queue1_enabled_ = false;
    queue1_tid_ = 0;
    queue1_tfd_phys_ = 0;
    queue1_bc_phys_ = 0;
    queue1_head_ = 0;
    std::fill(tx_slot_pending_, tx_slot_pending_ + kTxRingCount, false);
    tx_batch_pending_ = 0;
    air_frames_delivered_ = 0;
    have_last_beacon_ = false;
    last_beacon_tsf_ = 0;
    last_beacon_gp2_ = 0;
    last_mac_assoc_ = false;
    last_mac_assoc_id_ = 0;
    last_mac_dtim_tsf_ = 0;
    last_mac_dtim_time_ = 0;
    last_mac_dtim_interval_ = 0;
    session_present_ = false;
    lar_country_ = 0;
    init_extended_sent_ = false;
    init_complete_posted_ = false;
    scanning_ = false;
    scan_channels_.clear();
    scan_index_ = 0;
    scan_due_ = 0;
    missed_pending_ = false;
}

}
