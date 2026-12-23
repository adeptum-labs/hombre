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

// The dev link's listener and its one connection.
//
// Everything here but devlink_start, devlink_poll_normal, devlink_quiesce
// and the DevLink task's calls runs on the boot CPU in the timer interrupt
// with the stack's lock held: lwIP's callbacks come from the stack's poll,
// and devlink_tick follows it. The tick allocates nothing and never waits.
// devlink_poll_normal runs in normal context, perhaps on another CPU, and
// takes the lock for each access to the settings and the key. The DevLink
// task, on any CPU, reaches only the job mailbox and the output ring, which
// have their own rules below.
//
// lwIP frees a connection by itself only through the error callback, which
// forgets the pointer. Every other end detaches the callbacks first, so no
// callback arrives for a connection this file has let go.

#include "devlink.hpp"

#include <lwip/ip4_addr.h>
#include <lwip/pbuf.h>
#include <lwip/tcp.h>

#include <new>

#include "../common/crypto/wipe.hpp"
#include "../common/devlink/input_player.hpp"
#include "../common/devlink/session.hpp"
#include "../common/devlink/shot.hpp"
#include "../common/devlink/stream_ring.hpp"
#include "../common/devlink/system_want.hpp"
#include "../common/elf.hpp"
#include "../common/format.hpp"
#include "../common/kernel_image.hpp"
#include "../common/kernel_slot.hpp"
#include "../common/pc_partitions.hpp"
#include "../common/random.hpp"
#include "../common/serial.hpp"
#include "../common/spin_lock.hpp"
#include "boot_framebuffer.hpp"
#include "boot_log.hpp"
#include "boot_monitor.hpp"
#include "boot_store.hpp"
#include "build_commit.hpp"
#include "clock.hpp"
#include "devlink_input.hpp"
#include "monitor.hpp"
#include "net.hpp"
#include "percpu.hpp"
#include "warm_boot.hpp"

namespace hombre {

#ifdef HOMBRE_DEVLINK_BALLAST
// Makes this kernel 4 MiB larger in memory than the plain one, so a check
// can start a kernel over the link that does not fit where the running one
// lies.
[[gnu::used, gnu::retain]] alignas(4096) u8 devlink_ballast[4u << 20];
#endif

namespace {

using devlink::CloseReason;
using devlink::kKeyBytes;
using devlink::MsgType;
using devlink::Phase;

constexpr u64 kPageBytes = 4096;
constexpr u64 kPairingOpenMs = 120000;
constexpr u64 kBindRetryMs = 1000;
// TCP keepalive on the connection: probes after 10 s without a segment from
// the PC, 2 s apart, and the connection ends when 4 go unanswered. A PC
// that is gone thus frees the one session within about 18 s, while a PC
// that is there answers whether or not its tool says anything.
constexpr u32 kKeepIdleMs = 10000;
constexpr u32 kKeepIntervalMs = 2000;
constexpr u32 kKeepCount = 4;
// What one tick does at most: bytes offered to the session, eight of the
// largest frames, and bytes handed to TCP.
constexpr usize kFeedBytes = 8 * (2 + devlink::kMaxFrame);
constexpr usize kSendBytes = 64 * 1024;
constexpr u32 kCrcSliceBytes = 1024 * 1024;
constexpr char kPrefix[] = "devlink: ";
constexpr usize kNameBytes = devlink::kMaxName + 1;

// The settings, the key in them included, and this machine's identity. The
// tick reads and changes them with the lock held; devlink_poll_normal takes
// the lock for its accesses.
constinit devlink::LinkSettings settings_{};
constinit devlink::KeyPair identity_{};
constinit bool have_identity_ = false;
constinit u8 identity_fp_[devlink::kFingerprintBytes]{};
// devlink_poll_normal made the key; the tick notes it on the panel.
constinit bool new_identity_ = false;
// The rows of paired PCs need building again.
constinit bool peers_changed_ = false;
// The settings changed since devlink_poll_normal last saved them, or the
// save failed and is to be tried again.
constinit bool settings_dirty_ = false;
// devlink_poll_normal's own, and whether its last save failed, for the
// panel.
constinit devlink::SaveRetry save_retry_{};
constinit bool save_failed_ = false;

constinit devlink::Session* session_ = nullptr;
constinit PhysAllocator* pages_ = nullptr;
// The loader's account, for the shot's view of the display; kept for good,
// as the failsafe keeps it.
constinit const BootInfo* boot_info_ = nullptr;
constinit tcp_pcb* listener_ = nullptr;
constinit tcp_pcb* conn_ = nullptr;
// Received bytes the session has not taken yet; lwIP's window is opened
// only for bytes it took.
constinit pbuf* rx_ = nullptr;
// The PC closed its side; the session hears of it once rx_ is fed.
constinit bool peer_fin_ = false;
constinit u32 peer_addr_ = 0;
constinit bool announced_ = false;
constinit char peer_name_[kNameBytes]{};
constinit bool accepted_once_ = false;
constinit u64 last_accept_ms_ = 0;
constinit u64 bind_retry_ms_ = 0;
constinit bool port_busy_ = false;
constinit u64 now_ms_ = 0;
constinit bool quiescing_ = false;

// One pairing attempt: open from the owner's p until a PC takes it or the
// window ends, then the code, the answer and the result.
constinit bool pairing_open_ = false;
constinit u64 pairing_open_until_ms_ = 0;
constinit bool pairing_taken_ = false;
constinit u64 pairing_deadline_ms_ = 0;
constinit bool pairing_asks_ = false;
constinit u32 pairing_code_ = 0;
constinit char pairing_name_[kNameBytes]{};
constinit bool pairing_full_ = false;

// Requests from the monitor, taken by the next tick.
enum : u8 { kNoChange, kSwitchOff, kSwitchOn };
enum : u8 { kNoAnswer, kAnswerYes, kAnswerNo };
constinit u8 set_wanted_ = kNoChange;
constinit bool pair_wanted_ = false;
constinit u8 answer_wanted_ = kNoAnswer;
constinit u32 forget_wanted_ = 0;  // a bit per peer slot

// The running kernel's ELF as the loader kept it, and its CRC, worked out
// by devlink_poll_normal a slice at a time. WELCOME carries zeros until
// crc_ready_.
constinit const u8* kernel_elf_ = nullptr;
constinit u32 kernel_bytes_ = 0;
constinit u32 crc_done_ = 0;
constinit u32 crc_state_ = 0xFFFFFFFFu;
constinit u32 kernel_crc_ = 0;
constinit bool crc_ready_ = false;

// What the monitor shows: built by the tick, copied by devlink_snapshot,
// both in the boot CPU's interrupt.
constinit devlink::DevLinkStatus status_{};

// The job mailbox. The tick posts only while the state is Idle: it fills
// job_, then stores Posted (release). The DevLink task swaps Posted for
// Taken (acquire), copies the job out, fills the result and stores Done
// (release). The tick reads the result once it loads Done (acquire), sends
// the answer and stores Idle. Between those stores each side leaves alone
// what the other one owns.
enum : u32 { kJobIdle, kJobPosted, kJobTaken, kJobDone };
constinit u32 job_state_ = kJobIdle;
constinit DevLinkJob job_{};
constinit bool job_ok_ = false;
constinit char job_text_[devlink::kMaxText + 1]{};
constinit DevLinkRunResult job_run_{};
// The tick's own: the connection the job answers to, counted from the
// connections taken, and whether its result was logged.
constinit u32 job_conn_ = 0;
constinit u32 conn_count_ = 0;
constinit bool job_logged_ = false;
// The DevLink task is started: jobs can be posted.
constinit bool task_running_ = false;
// The machine stopped after a failure: no task takes a job, and nothing is
// written to a disk.
constinit bool stopped_ = false;
// A request that needs dos came before the DevLink task ran: the sad disk
// then starts the system without a disk. The tick keeps the request in
// want_, which lets it lapse, and publishes whether it stands in
// system_wanted_ for the sad disk to read.
constinit devlink::SystemWant want_{};
constinit bool system_wanted_ = false;
// For the task poll: a job to wake the task for, a BREAK for the run.
constinit bool wake_wanted_ = false;
constinit bool break_wanted_ = false;

// The transfer a SEND_BEGIN opened: what it brings and how much has
// arrived. Only the tick touches these. The buffer is made once by
// devlink_poll_normal, outside the kernel window, and published to the tick
// with a release store.
constinit u8* transfer_ = nullptr;
constinit u64 transfer_phys_ = 0;
constinit bool transfer_open_ = false;
constinit devlink::SendKind transfer_kind_ = devlink::SendKind::File;
// An INSERT's transfer: a floppy image for the drive, not a SEND_BEGIN's.
constinit bool transfer_disk_ = false;
// A MOUNT_ARCHIVE's transfer: the bytes go straight into the blocks the
// reserve job published, not into the transfer buffer. archive_ready_ is
// stored with release once the blocks are there; a data frame before that
// is a protocol error.
constinit bool transfer_archive_ = false;
constinit bool archive_ready_ = false;
constinit u8* const* archive_blocks_ = nullptr;
constinit u32 archive_block_count_ = 0;
constinit u32 archive_block_bytes_ = 0;
constinit u32 transfer_drive_ = 0;
constinit u32 transfer_bytes_ = 0;
constinit u32 transfer_received_ = 0;
constinit char transfer_path_[devlink::kMaxPath + 1]{};
// A kernel transfer that passed the checks, which SAVE 1 and BOOT use: its
// size and CRC. A transfer or an INSERT that reuses the buffer forgets it.
// Only the tick touches these.
constinit bool received_ = false;
constinit u32 received_bytes_ = 0;
constinit u32 received_crc_ = 0;

// The work for devlink_poll_normal, where the boot volume may be written:
// the checks of a received kernel, a save to HOMBRE.KRN, clearing it, and
// the checks before a restart into a received kernel. The mailbox works as
// the job mailbox does, with devlink_poll_normal in the DevLink task's
// place, which takes as many polls as the work needs. Like a DevLink job it
// is one at a time, and a job of either kind keeps the other out.
enum class NormalKind : u8 { CheckKernel, Save, Clear, CheckBoot };
constinit u32 normal_state_ = kJobIdle;
constinit NormalKind normal_kind_ = NormalKind::CheckKernel;
constinit const u8* normal_elf_ = nullptr;
constinit u64 normal_phys_ = 0;
constinit u32 normal_bytes_ = 0;
// Save: the ELF's CRC. CheckKernel: the CRC it worked out.
constinit u32 normal_crc_ = 0;
constinit bool normal_ok_ = false;
constinit char normal_text_[devlink::kMaxText + 1]{};
// The tick's own, as for the job mailbox.
constinit u32 normal_conn_ = 0;
constinit bool normal_logged_ = false;
// devlink_poll_normal's own: how far a CRC has come, and whether a save's
// ELF passed its checks.
constinit u32 normal_done_ = 0;
constinit u32 normal_crc_state_ = 0;
constinit bool normal_checked_ = false;
constinit bool normal_announced_ = false;
constexpr u32 kCheckSliceBytes = 1024 * 1024;

// A restart the link answered for: it follows once the answer has left,
// or kRestartDrainMs after it, from devlink_restart_tick. While one is
// pending the link takes no other work.
enum : u32 { kRestartNone, kRestartWarm, kRestartReset, kRestartInto };
constexpr u64 kRestartDrainMs = 500;
constinit u32 restart_pending_ = kRestartNone;
constinit u64 restart_since_ms_ = 0;
constinit u32 restart_wanted_ = kRestartNone;

// The disk mailbox, which works as the job mailbox does, with
// boot_disk_poll in the DevLink task's place: the tick posts while it is
// Idle, boot_disk_poll swaps Posted for Taken, fills the result and stores
// Done, and the tick answers and stores Idle. A job left Posted for
// kDiskWaitMs is withdrawn by the tick, which swaps Posted for Done itself
// and answers "drive busy". An insert's image stays in the transfer buffer
// until the mailbox is Idle again.
constexpr u64 kDiskWaitMs = 10000;
constinit u32 disk_state_ = kJobIdle;
constinit DevLinkDiskJob disk_job_{};
constinit bool disk_ok_ = false;
constinit char disk_text_[devlink::kMaxText + 1]{};
// What a finished mount tells the PC: the device, the volume and the counts.
constinit char disk_device_[devlink::kMaxDevice + 1]{};
constinit char disk_volume_[devlink::kMaxText + 1]{};
constinit u32 disk_files_ = 0;
constinit u32 disk_damaged_after_ = 0;
// What a job that waits holds the mailbox for, which another request is
// told: "busy: eject LH0 waiting". Empty for none.
constinit char disk_held_[devlink::kMaxText + 1]{};
constinit bool disk_is_held_ = false;
// The tick's own, as for the job mailbox.
constinit u32 disk_conn_ = 0;
constinit u64 disk_posted_ms_ = 0;
constinit bool disk_logged_ = false;
// Why boot_disk_poll last could not take a disk job: a text that lives for
// good, or nullptr.
constinit const char* disk_wait_ = nullptr;

// The INPUT answer waiting to be sent, and the connection whose INPUT last
// logged. Only the tick touches these; a new connection has a new
// conn_count_, so nothing needs clearing when a connection ends.
constinit bool input_answer_pending_ = false;
constinit u32 input_answer_conn_ = 0;
constinit u32 input_answer_played_ = 0;
constinit u32 input_logged_conn_ = 0;

// The shot mailbox. The normal poll makes room in the buffer in place of
// the DevLink task: it swaps Idle for Resizing (acquire), changes the
// buffer and stores Idle (release). The tick loads Idle (acquire), fills
// the request for a connection and stores Posted (release); the capture in
// devlink_shot_tick swaps Posted for Taken (acquire), reads the picture into
// the buffer and fills the results, and stores Done (release); the tick
// loads Done (acquire), answers and streams, and stores Idle. Whoever moved
// the state away from Idle owns the buffer; it changes only while the state
// is Resizing, and a tick that finds Resizing answers "not ready: making
// room for the picture". shot_state_ is read and changed only with the
// atomic builtins.
constexpr u64 kShotSliceUs = 500;
constexpr u64 kShotMaxUs = 20000000;
constexpr u64 kShotRetryUs = 1000000;
constexpr u32 kShotBeginTicks = 1000;
constexpr u64 kShotBeginUs = 5000000;
constexpr u32 kShotTries = 3;
constexpr char kShotNotReadyText[] = "not ready: making room for the picture";
enum : u32 { kShotIdle, kShotPosted, kShotTaken, kShotDone, kShotResizing };
constinit u32 shot_state_ = kShotIdle;
// The buffer: the allocator's pages, owned by whoever moved the state away
// from Idle. shot_alloc_failed_ is the size the last growth could not get,
// 0 for none, and shot_retry_us_ when to try that size again.
constinit u8* shot_buf_ = nullptr;
constinit u64 shot_phys_ = 0;
constinit u64 shot_pages_ = 0;
constinit u64 shot_capacity_ = 0;
constinit u64 shot_alloc_failed_ = 0;
constinit u64 shot_retry_us_ = 0;
// What the capture fills in before it stores Done.
constinit bool shot_ok_ = false;
constinit char shot_text_[devlink::kMaxText + 1]{};
constinit u32 shot_width_ = 0;
constinit u32 shot_height_ = 0;
constinit u8 shot_format_ = 0;  // 0: BGRX8, 1: RGBX8
constinit u32 shot_bytes_ = 0;
constinit u32 shot_us_ = 0;
// The capture's own, touched only by devlink_shot_tick: the scan-out it
// reads, its sequence, how far the picture has come, the failed ticks
// before the display could be read, when it began, and the two scratch rows
// at the tail of the buffer.
constinit Framebuffer shot_fb_{};
constinit u32 shot_seq_ = 0;
constinit u32 shot_row_ = 0;
constinit u64 shot_at_ = 0;
constinit u32 shot_tries_ = 0;
constinit u32 shot_wait_ticks_ = 0;
constinit u64 shot_started_us_ = 0;
constinit bool shot_begun_ = false;
constinit u32* shot_cur_ = nullptr;
constinit u32* shot_prev_ = nullptr;
constinit u32 shot_running_ = 0;
// The tick's own, as for the job mailbox: the connection the shot answers
// to, whether its start was sent, how many bytes of the picture went out
// and whether its result was logged.
constinit u32 shot_conn_ = 0;
constinit bool shot_begun_sent_ = false;
constinit u32 shot_sent_ = 0;
constinit bool shot_logged_ = false;
// A SHOT_DATA frame under construction, as log_plain_ is for a log chunk.
constinit u8 shot_plain_[1 + devlink::kMaxData]{};

// What the programs a Run starts write, on its way to the PC. Writers take
// output_lock_ and copy; the tick only tries it, as an interrupt must, and
// leaves the ring to the next tick when it is held. Only the tick sends.
constexpr usize kOutputBytes = 64 * 1024;
constinit IrqSpinLock<> output_lock_{};
constinit devlink::StreamRing output_{};
constinit bool output_waiting_ = false;
constinit u64 output_since_ms_ = 0;
constinit u8 output_plain_[1 + devlink::kStreamChunk]{};

// The log stream a LOG request opened: its cursor into the boot log, where
// a stream that does not follow stops, and how long its next chunk waits.
// The ring's writers run on any CPU, so a byte reserved but not yet stored
// can read stale; a log can bear that.
constinit bool log_open_ = false;
constinit bool log_follow_ = false;
constinit u32 log_cursor_ = 0;
constinit u32 log_stop_ = 0;
constinit bool log_waiting_ = false;
constinit u64 log_since_ms_ = 0;
constinit u8 log_plain_[1 + devlink::kStreamChunk]{};

// One "devlink: " line, built in place and cut when too long.
class Line {
public:
    Line() { add(kPrefix); }

    Line& add(const char* s) {
        while (s != nullptr && *s != '\0' && length_ + 1 < sizeof text_) {
            text_[length_++] = *s++;
        }
        text_[length_] = '\0';
        return *this;
    }

    Line& dec(u64 value) {
        char digits[21];
        if (format_u64(digits, sizeof digits, value, 10) != 0) {
            add(digits);
        }
        return *this;
    }

    Line& hex32(u32 value) {
        constexpr char kDigits[] = "0123456789abcdef";
        char digits[9];
        for (int i = 7; i >= 0; --i) {
            digits[i] = kDigits[value & 0xF];
            value >>= 4;
        }
        digits[8] = '\0';
        return add(digits);
    }

    Line& address(u32 ip) {
        dec(ip >> 24).add(".").dec(ip >> 16 & 0xff).add(".");
        return dec(ip >> 8 & 0xff).add(".").dec(ip & 0xff);
    }

    // Six digits, leading zeros kept.
    Line& code(u32 value) {
        char digits[7];
        for (int i = 5; i >= 0; --i) {
            digits[i] = static_cast<char>('0' + value % 10);
            value /= 10;
        }
        digits[6] = '\0';
        return add(digits);
    }

    Line& fingerprint(const u8 (&fp)[devlink::kFingerprintBytes]) {
        char text[20];
        devlink::format_fingerprint(fp, text);
        return add(text);
    }

    const char* text() const { return text_; }
    const char* event() const { return text_ + sizeof kPrefix - 1; }

private:
    char text_[128]{};
    usize length_ = 0;
};

template <usize N>
void copy_text(char (&out)[N], const char* text) {
    usize i = 0;
    for (; i + 1 < N && text != nullptr && text[i] != '\0'; ++i) {
        out[i] = text[i];
    }
    for (; i < N; ++i) {
        out[i] = '\0';
    }
}

// Logs a line from the tick and shows it on the panel as the last event.
void tick_event(const Line& line) {
    copy_text(status_.last_event, line.event());
    monitor_log(line.text());
}

// "a" then "b", cut to fit.
template <usize N>
void join_text(char (&out)[N], const char* a, const char* b) {
    copy_text(out, a);
    usize at = 0;
    while (at + 1 < N && out[at] != '\0') {
        ++at;
    }
    for (usize i = 0; at + 1 < N && b[i] != '\0'; ++i, ++at) {
        out[at] = b[i];
    }
    out[at] = '\0';
}

// Whether text begins with prefix.
bool starts_with(const char* text, const char* prefix) {
    while (*prefix != '\0') {
        if (*text++ != *prefix++) {
            return false;
        }
    }
    return true;
}

bool handle_request(MsgType type, const u8* body, usize bytes);

void mark_dirty() {
    peers_changed_ = true;
    __atomic_store_n(&settings_dirty_, true, __ATOMIC_RELEASE);
}

void clear_pairing() {
    pairing_open_ = false;
    pairing_taken_ = false;
    pairing_asks_ = false;
    pairing_code_ = 0;
    pairing_full_ = false;
    copy_text(pairing_name_, "");
}

class Host final : public devlink::SessionHost {
public:
    bool random(u8* out, usize bytes) override { return ::hombre::random::fill_seeded(out, bytes); }

    bool known_peer(const u8 (&key)[kKeyBytes]) override {
        return devlink::find_peer(settings_, key) >= 0;
    }

    bool take_pairing() override {
        if (pairing_open_ && !pairing_taken_ && now_ms_ < pairing_open_until_ms_) {
            pairing_taken_ = true;
            pairing_deadline_ms_ = now_ms_ + devlink::Session::kPairingMs;
            return true;
        }
        Line line;
        tick_event(line.add("refused an unpaired PC from ").address(peer_addr_));
        return false;
    }

    void pairing_asks(u32 code, const char* name) override {
        pairing_asks_ = true;
        pairing_code_ = code;
        copy_text(pairing_name_, name);
        Line line;
        tick_event(line.add("pairing code ").code(code).add(" from ").add(name));
    }

    bool pairing_accepted(const u8 (&key)[kKeyBytes], const char* name) override {
        if (!devlink::add_peer(settings_, key, name)) {
            pairing_full_ = true;
            return false;
        }
        mark_dirty();
        return true;
    }

    // A refusal leaves the session Closing, with the result on its way; any
    // other failure comes from a close, with the session still pairing.
    void pairing_over(bool paired) override {
        const bool full = pairing_full_;
        clear_pairing();
        if (quiescing_) {
            return;
        }
        Line line;
        if (paired) {
            line.add("paired with ").add(session_->peer_name());
        } else if (session_->phase() == Phase::Closing) {
            line.add("pairing refused");
        } else if (now_ms_ >= pairing_deadline_ms_) {
            line.add("pairing timed out");
        } else {
            line.add("pairing closed");
        }
        tick_event(line);
        if (full) {
            copy_text(status_.last_event, "Remove a PC first.");
        }
    }

    void welcome(u32& kernel_bytes, u32& kernel_crc, const char*& commit) override {
        const bool ready = __atomic_load_n(&crc_ready_, __ATOMIC_ACQUIRE);
        kernel_bytes = ready ? kernel_bytes_ : 0;
        kernel_crc = ready ? kernel_crc_ : 0;
        commit = kBuildCommit;
    }

    bool request(MsgType type, const u8* body, usize bytes) override {
        return handle_request(type, body, bytes);
    }
};

constinit Host host_{};

void detach(tcp_pcb* pcb) {
    tcp_arg(pcb, nullptr);
    tcp_recv(pcb, nullptr);
    tcp_sent(pcb, nullptr);
    tcp_err(pcb, nullptr);
}

void drop_received() {
    if (rx_ != nullptr) {
        pbuf_free(rx_);
        rx_ = nullptr;
    }
    peer_fin_ = false;
}

void log_closed() {
    Line line;
    line.add("closed");
    const CloseReason reason = session_->reason();
    if (reason != CloseReason::None) {
        line.add(": ").add(devlink::to_string(reason));
    }
    tick_event(line);
}

void close_log() {
    log_open_ = false;
    log_follow_ = false;
    log_cursor_ = 0;
    log_stop_ = 0;
    log_waiting_ = false;
}

// Shows the sad disk whether a request for the system stands.
void publish_system_want() {
    __atomic_store_n(&system_wanted_, want_.wanted(), __ATOMIC_RELEASE);
}

// The connection that asked for the system is gone, and with it the ask.
void release_system_want() {
    want_.released(conn_count_);
    publish_system_want();
}

// Lets go of the connection of a session that is closed: politely when it
// ended cleanly, so what it queued still goes out, otherwise with a reset.
void end_connection(bool polite) {
    release_system_want();
    devlink_input_cancel();
    input_answer_pending_ = false;
    tcp_pcb* const pcb = conn_;
    conn_ = nullptr;
    announced_ = false;
    // A half-received transfer and an open log stream belonged to the
    // connection that is gone.
    transfer_open_ = false;
    transfer_archive_ = false;
    close_log();
    if (pcb != nullptr) {
        detach(pcb);
        // Bytes left unread would make lwIP answer the close with a reset.
        if (polite && rx_ != nullptr) {
            tcp_recved(pcb, rx_->tot_len);
        }
        if (!polite || tcp_close(pcb) != ERR_OK) {
            tcp_abort(pcb);
        }
    }
    drop_received();
    log_closed();
}

err_t on_recv(void*, tcp_pcb* pcb, pbuf* p, err_t err) {
    if (pcb != conn_ || err != ERR_OK) {
        if (p != nullptr) {
            tcp_recved(pcb, p->tot_len);
            pbuf_free(p);
        }
        return ERR_OK;
    }
    if (p == nullptr) {
        peer_fin_ = true;
        return ERR_OK;
    }
    if (rx_ == nullptr) {
        rx_ = p;
    } else {
        pbuf_cat(rx_, p);
    }
    return ERR_OK;
}

// lwIP has freed the connection. An abort it makes by itself is keepalive
// giving up on a PC that no longer answers.
void on_err(void*, err_t err) {
    if (conn_ == nullptr) {
        return;
    }
    release_system_want();
    devlink_input_cancel();
    input_answer_pending_ = false;
    conn_ = nullptr;
    announced_ = false;
    transfer_open_ = false;
    transfer_archive_ = false;
    close_log();
    session_->close(err == ERR_ABRT ? CloseReason::Timeout : CloseReason::PeerClosed);
    drop_received();
    log_closed();
}

err_t on_accept(void*, tcp_pcb* pcb, err_t err) {
    if (pcb == nullptr || err != ERR_OK) {
        return ERR_VAL;
    }
    const u64 now = clock_us() / 1000;
    if (listener_ == nullptr ||
        devlink::choose_accept(now, accepted_once_, last_accept_ms_, conn_ != nullptr) ==
            devlink::Accept::Refuse) {
        tcp_abort(pcb);
        return ERR_ABRT;
    }
    accepted_once_ = true;
    last_accept_ms_ = now;
    ++conn_count_;
    conn_ = pcb;
    peer_addr_ = lwip_ntohl(ip4_addr_get_u32(&pcb->remote_ip));
    peer_fin_ = false;
    announced_ = false;
    // The argument only marks the connection as owned, for the sockets'
    // count of connections nobody holds.
    tcp_arg(pcb, &host_);
    tcp_recv(pcb, on_recv);
    tcp_err(pcb, on_err);
    tcp_nagle_disable(pcb);
    pcb->keep_idle = kKeepIdleMs;
    pcb->keep_intvl = kKeepIntervalMs;
    pcb->keep_cnt = kKeepCount;
    ip_set_option(pcb, SOF_KEEPALIVE);
    if (!session_->start(identity_, now)) {
        end_connection(false);
        return ERR_ABRT;
    }
    return ERR_OK;
}

void open_listener(u64 now) {
    tcp_pcb* const pcb = tcp_new_ip_type(IPADDR_TYPE_V4);
    if (pcb == nullptr) {
        bind_retry_ms_ = now + kBindRetryMs;
        return;
    }
    // A connection of an earlier listener may still wait out its close.
    ip_set_option(pcb, SOF_REUSEADDR);
    err_t err = tcp_bind(pcb, IP_ANY_TYPE, devlink::kPort);
    tcp_pcb* const listening =
        err == ERR_OK ? tcp_listen_with_backlog_and_err(pcb, 1, &err) : nullptr;
    if (listening == nullptr) {
        tcp_close(pcb);
        bind_retry_ms_ = now + kBindRetryMs;
        if (!port_busy_) {
            port_busy_ = true;
            Line line;
            tick_event(line.add("port ").dec(devlink::kPort).add(" in use, trying each second"));
        }
        return;
    }
    port_busy_ = false;
    listener_ = listening;
    // Connections inherit the argument while their handshake runs.
    tcp_arg(listener_, &host_);
    tcp_accept(listener_, on_accept);
    Line line;
    tick_event(line.add("on, port ").dec(devlink::kPort));
}

void close_listener() {
    if (listener_ == nullptr) {
        return;
    }
    tcp_accept(listener_, nullptr);
    tcp_arg(listener_, nullptr);
    tcp_close(listener_);
    listener_ = nullptr;
}

void switch_off() {
    if (conn_ != nullptr) {
        session_->close(CloseReason::None);
        end_connection(false);
    }
    close_listener();
    clear_pairing();
    port_busy_ = false;
    Line line;
    tick_event(line.add("off"));
}

void open_pairing(u64 now) {
    if (!settings_.on || listener_ == nullptr || pairing_taken_) {
        return;
    }
    pairing_open_ = true;
    pairing_open_until_ms_ = now + kPairingOpenMs;
    Line line;
    tick_event(line.add("pairing open"));
}

void forget_peer(u32 slot) {
    const devlink::Peer& peer = settings_.peers[slot];
    if (!peer.used) {
        return;
    }
    const bool connected = conn_ != nullptr && session_->phase() == Phase::Ready &&
                           devlink::find_peer(settings_, session_->peer_key()) ==
                               static_cast<i32>(slot);
    Line line;
    tick_event(line.add("removed ").add(peer.name));
    devlink::remove_peer(settings_, slot);
    mark_dirty();
    if (connected) {
        session_->close(CloseReason::Pairing);
        end_connection(false);
    }
}

void apply_requests(u64 now) {
    const u8 set = __atomic_exchange_n(&set_wanted_, kNoChange, __ATOMIC_ACQUIRE);
    if (set != kNoChange && (set == kSwitchOn) != settings_.on) {
        settings_.on = set == kSwitchOn;
        mark_dirty();
        if (!settings_.on) {
            switch_off();
        }
    }
    if (__atomic_exchange_n(&pair_wanted_, false, __ATOMIC_ACQUIRE)) {
        open_pairing(now);
    }
    const u8 answer = __atomic_exchange_n(&answer_wanted_, kNoAnswer, __ATOMIC_ACQUIRE);
    if (answer != kNoAnswer) {
        session_->answer_pairing(answer == kAnswerYes, now);
    }
    const u32 forget = __atomic_exchange_n(&forget_wanted_, 0u, __ATOMIC_ACQUIRE);
    for (u32 slot = 0; slot < devlink::kMaxPeers; ++slot) {
        if ((forget & 1u << slot) != 0) {
            forget_peer(slot);
        }
    }
}

// Offers what was received, pbuf by pbuf, until the session takes less than
// it was offered or the tick's share is used.
void feed(u64 now) {
    usize budget = kFeedBytes;
    while (rx_ != nullptr && budget > 0) {
        if (rx_->len == 0) {
            // The chain's reference to the next pbuf becomes rx_'s own.
            pbuf* const empty = rx_;
            rx_ = empty->next;
            empty->next = nullptr;
            pbuf_free(empty);
            continue;
        }
        const usize offer = rx_->len < budget ? rx_->len : budget;
        const usize used = session_->feed(static_cast<const u8*>(rx_->payload), offer, now);
        if (used != 0) {
            tcp_recved(conn_, static_cast<u16>(used));
            rx_ = pbuf_free_header(rx_, static_cast<u16>(used));
            budget -= used;
        }
        if (used < offer) {
            break;
        }
    }
}

void send_pending() {
    usize total = 0;
    usize pending = 0;
    const u8* data = session_->pending(pending);
    while (pending != 0 && total < kSendBytes) {
        usize length = pending;
        const usize room = tcp_sndbuf(conn_);
        length = length < room ? length : room;
        length = length < kSendBytes - total ? length : kSendBytes - total;
        length = length < 65535 ? length : 65535;
        if (length == 0 ||
            tcp_write(conn_, data, static_cast<u16>(length), TCP_WRITE_FLAG_COPY) != ERR_OK) {
            break;
        }
        session_->sent(length);
        total += length;
        data = session_->pending(pending);
    }
    if (total != 0) {
        tcp_output(conn_);
    }
}

// Whether the job's answers go to the connection there is now: the one
// that asked for it, still Ready.
bool job_is_this_sessions() {
    return conn_ != nullptr && session_->phase() == Phase::Ready && job_conn_ == conn_count_;
}

// Hands the DevLink task a job for this connection. False while one is
// under way, or before the task runs.
bool post_job(DevLinkJob::Kind kind, const char* path, const char* args, const u8* data,
              u32 bytes) {
    if (!__atomic_load_n(&task_running_, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&job_state_, __ATOMIC_ACQUIRE) != kJobIdle) {
        return false;
    }
    job_.kind = kind;
    copy_text(job_.path, path);
    copy_text(job_.args, args);
    job_.data = data;
    job_.bytes = bytes;
    job_conn_ = conn_count_;
    job_logged_ = false;
    __atomic_store_n(&job_state_, kJobPosted, __ATOMIC_RELEASE);
    __atomic_store_n(&wake_wanted_, true, __ATOMIC_RELEASE);
    return true;
}

// Whether the mailbox is in use, its result not yet answered.
bool job_busy() { return __atomic_load_n(&job_state_, __ATOMIC_ACQUIRE) != kJobIdle; }

// A request needs dos before the DevLink task runs: the sad disk is asked
// to start the system without a disk. The ask is kept for this connection
// only, and only while it keeps asking. While the monitor's window is open
// nothing is kept, as the window holds back a disk's boot too: the PC is
// told so and asks again once it has closed. The answer says which.
const char* want_system() {
    const bool covered = boot_monitor::covered();
    const devlink::SystemWant::Ask ask = want_.ask(conn_count_, now_ms_, covered);
    publish_system_want();
    if (ask == devlink::SystemWant::Ask::Covered) {
        return "not ready: close the monitor";
    }
    if (ask == devlink::SystemWant::Ask::First) {
        Line line;
        tick_event(line.add(peer_name_).add(" asked for dos: the sad disk starts the system"));
    }
    return "not ready";
}

bool disk_busy() { return __atomic_load_n(&disk_state_, __ATOMIC_ACQUIRE) != kJobIdle; }

// The refusal of a request that wants the disk mailbox while it is held: a
// job that waits says what it waits for.
const char* disk_refusal() {
    return __atomic_load_n(&disk_is_held_, __ATOMIC_ACQUIRE) ? disk_held_ : "busy";
}

bool normal_busy() { return __atomic_load_n(&normal_state_, __ATOMIC_ACQUIRE) != kJobIdle; }

// Whether the transfer buffer is spoken for: a transfer is under way, a job
// still reads what one brought, or a restart into it is pending.
bool transfer_busy() {
    return transfer_open_ || disk_busy() || normal_busy() || restart_pending_ != kRestartNone ||
           (job_busy() && job_.kind == DevLinkJob::PutFile);
}

// Hands devlink_poll_normal its work for this connection; the mailbox is
// Idle.
void post_normal(NormalKind kind, const u8* elf, u64 phys, u32 bytes, u32 crc) {
    normal_kind_ = kind;
    normal_elf_ = elf;
    normal_phys_ = phys;
    normal_bytes_ = bytes;
    normal_crc_ = crc;
    normal_conn_ = conn_count_;
    normal_logged_ = false;
    __atomic_store_n(&normal_state_, kJobPosted, __ATOMIC_RELEASE);
}

void arm_restart(u32 kind) {
    restart_pending_ = kind;
    restart_since_ms_ = now_ms_;
}

// Hands boot_disk_poll a floppy change for this connection; the mailbox is
// Idle.
void post_disk(DevLinkDiskJob::Kind kind, u32 drive, const u8* data, u32 bytes,
               const char* name = nullptr) {
    disk_job_.kind = kind;
    disk_job_.drive = drive;
    disk_job_.data = data;
    disk_job_.bytes = bytes;
    copy_text(disk_job_.name, name != nullptr ? name : "");
    disk_conn_ = conn_count_;
    disk_posted_ms_ = now_ms_;
    disk_logged_ = false;
    __atomic_store_n(&disk_state_, kJobPosted, __ATOMIC_RELEASE);
}

// Why post_job refused.
const char* job_refusal() {
    return __atomic_load_n(&task_running_, __ATOMIC_ACQUIRE) ? "busy" : want_system();
}

bool send_failed(MsgType request, const char* text) {
    u8 message[4 + devlink::kMaxText];
    return session_->send(message, devlink::encode_failed(message, sizeof message, request, text));
}

bool send_done(MsgType request, u32 value) {
    u8 message[6];
    return session_->send(message, devlink::encode_done(message, sizeof message, request, value));
}

constexpr char kStoppedText[] = "the system stopped: only LOG, SHOT, BOOT and REBOOT work";

bool stopped() { return __atomic_load_n(&stopped_, __ATOMIC_ACQUIRE); }

// Opens a transfer of bytes into the buffer, with nothing left of what the
// one before it was for.
void open_transfer(u32 bytes) {
    received_ = false;
    transfer_disk_ = false;
    transfer_archive_ = false;
    transfer_bytes_ = bytes;
    transfer_received_ = 0;
    transfer_open_ = true;
}

// SEND_BEGIN: opens the transfer its SEND_DATA frames fill. DONE comes
// before any data, so a refusal never buffers bytes that would be thrown
// away.
bool send_begin_request(const u8* body, usize bytes) {
    devlink::SendBegin begin{};
    if (!devlink::parse_send_begin(body, bytes, begin)) {
        return false;
    }
    if (stopped() && begin.kind == devlink::SendKind::File) {
        return send_failed(MsgType::SendBegin, kStoppedText);
    }
    if (job_busy() || transfer_busy()) {
        return send_failed(MsgType::SendBegin, "busy");
    }
    // A kernel needs no dos: its checks and its save run where the boot
    // volume is written, at the sad disk too.
    if (begin.kind == devlink::SendKind::File &&
        !__atomic_load_n(&task_running_, __ATOMIC_ACQUIRE)) {
        return send_failed(MsgType::SendBegin, want_system());
    }
    if (__atomic_load_n(&transfer_, __ATOMIC_ACQUIRE) == nullptr) {
        return send_failed(MsgType::SendBegin, "not ready");
    }
    open_transfer(begin.bytes);
    transfer_kind_ = begin.kind;
    copy_text(transfer_path_, begin.path);
    return send_done(MsgType::SendBegin, 0);
}

// A MOUNT_ARCHIVE's data: copies the bytes into the blocks at the
// transfer's offset, across block ends, and allocates nothing. The last
// frame hands the mount to boot_disk_poll.
bool archive_data(const u8* body, usize bytes) {
    if (!__atomic_load_n(&archive_ready_, __ATOMIC_ACQUIRE)) {
        // The go-ahead has not been given.
        return false;
    }
    const u32 block_bytes = archive_block_bytes_;
    usize left = bytes;
    while (left != 0) {
        const u32 block = transfer_received_ / block_bytes;
        const u32 offset = transfer_received_ % block_bytes;
        if (block >= archive_block_count_) {
            return false;
        }
        usize n = block_bytes - offset;
        if (n > left) {
            n = left;
        }
        __builtin_memcpy(archive_blocks_[block] + offset, body, n);
        body += n;
        left -= n;
        transfer_received_ += static_cast<u32>(n);
    }
    if (transfer_received_ != transfer_bytes_) {
        return true;
    }
    transfer_open_ = false;
    if (disk_busy()) {
        return send_failed(MsgType::SendData, disk_refusal());
    }
    post_disk(DevLinkDiskJob::MountArchive, 0, nullptr, transfer_bytes_, transfer_path_);
    return true;
}

// SEND_DATA: copies the bytes at the transfer's offset. The last one starts
// the PutFile job, an INSERT's disk job, or the checks of a kernel, which
// stays in the buffer for SAVE 1 and BOOT.
bool send_data_request(const u8* body, usize bytes) {
    if (!transfer_open_ || bytes == 0 || bytes > transfer_bytes_ - transfer_received_) {
        return false;
    }
    if (transfer_archive_) {
        return archive_data(body, bytes);
    }
    u8* const buffer = __atomic_load_n(&transfer_, __ATOMIC_ACQUIRE);
    if (buffer == nullptr) {
        return false;
    }
    __builtin_memcpy(buffer + transfer_received_, body, bytes);
    transfer_received_ += static_cast<u32>(bytes);
    if (transfer_received_ != transfer_bytes_) {
        return true;
    }
    transfer_open_ = false;
    if (transfer_disk_) {
        // An EJECT may have taken the mailbox while the image came.
        if (disk_busy()) {
            return send_failed(MsgType::SendData, "busy");
        }
        post_disk(DevLinkDiskJob::Insert, transfer_drive_, buffer, transfer_bytes_);
        return true;
    }
    if (transfer_kind_ != devlink::SendKind::File) {
        // A SAVE may have taken the mailbox while the kernel came.
        if (normal_busy()) {
            return send_failed(MsgType::SendData, "busy");
        }
        post_normal(NormalKind::CheckKernel, buffer, transfer_phys_, transfer_bytes_, 0);
        return true;
    }
    if (!post_job(DevLinkJob::PutFile, transfer_path_, "", buffer, transfer_bytes_)) {
        return send_failed(MsgType::SendData, job_refusal());
    }
    return true;
}

// RUN: the program runs in the DevLink task, its output follows as OUTPUT,
// and EXIT ends it.
bool run_request(const u8* body, usize bytes) {
    devlink::Run run{};
    if (!devlink::parse_run(body, bytes, run)) {
        return false;
    }
    if (stopped()) {
        return send_failed(MsgType::Run, kStoppedText);
    }
    if (!post_job(DevLinkJob::Run, run.path, run.args, nullptr, 0)) {
        return send_failed(MsgType::Run, job_refusal());
    }
    Line line;
    tick_event(line.add("running ").add(run.path));
    return true;
}

// BREAK: Ctrl+C for the run under way, also one a connection that is gone
// started, which would keep the link busy; otherwise nothing.
bool break_request(usize bytes) {
    if (bytes != 0) {
        return false;
    }
    const u32 state = __atomic_load_n(&job_state_, __ATOMIC_ACQUIRE);
    if ((state == kJobPosted || state == kJobTaken) && job_.kind == DevLinkJob::Run) {
        __atomic_store_n(&break_wanted_, true, __ATOMIC_RELEASE);
    }
    return true;
}

// LOG: the tick streams the boot log from its oldest byte. A following
// stream runs for the session's life; the other stops at the end the ring
// had when LOG came and then sends DONE(LOG, 1).
bool log_request(const u8* body, usize bytes) {
    u8 follow = 0;
    if (!devlink::parse_u8_choice(body, bytes, 1, follow)) {
        return false;
    }
    const BootLogRing& ring = boot_log::log_ring();
    log_cursor_ = ring.begin();
    log_stop_ = ring.written();
    log_follow_ = follow != 0;
    log_open_ = true;
    log_waiting_ = false;
    return send_done(MsgType::Log, 0);
}

// INSERT: opens a transfer for a floppy image, as SEND_BEGIN does for a
// file. Its last SEND_DATA hands the image to boot_disk_poll, so it needs no
// DevLink task: at the sad disk a bootable disk in DF0: boots at once.
bool insert_request(const u8* body, usize bytes) {
    u32 drive = 0;
    u32 size = 0;
    if (!devlink::parse_insert(body, bytes, drive, size)) {
        return false;
    }
    if (stopped()) {
        return send_failed(MsgType::Insert, kStoppedText);
    }
    if (transfer_busy()) {
        return send_failed(MsgType::Insert, "busy");
    }
    if (__atomic_load_n(&transfer_, __ATOMIC_ACQUIRE) == nullptr) {
        return send_failed(MsgType::Insert, "not ready");
    }
    open_transfer(size);
    transfer_disk_ = true;
    transfer_drive_ = drive;
    return send_done(MsgType::Insert, 0);
}

// EJECT: takes the disk out of the drive, through boot_disk_poll as well.
bool eject_request(const u8* body, usize bytes) {
    u8 drive = 0;
    if (!devlink::parse_u8_choice(body, bytes, devlink::kDiskDrives - 1, drive)) {
        return false;
    }
    if (stopped()) {
        return send_failed(MsgType::Eject, kStoppedText);
    }
    if (disk_busy()) {
        return send_failed(MsgType::Eject, disk_refusal());
    }
    post_disk(DevLinkDiskJob::Eject, drive, nullptr, 0);
    return true;
}

// MOUNT_ARCHIVE: opens a transfer for an archive file whose bytes are kept
// in blocks boot_disk_poll reserves first. Its DONE is the go-ahead for the
// data and comes from that job, so a refusal never buffers bytes that would
// be thrown away; the last SEND_DATA is answered with MOUNTED.
bool mount_archive_request(const u8* body, usize bytes) {
    u32 size = 0;
    char name[devlink::kMaxPath + 1];
    if (!devlink::parse_mount_archive(body, bytes, size, name)) {
        return false;
    }
    if (stopped()) {
        return send_failed(MsgType::MountArchive, kStoppedText);
    }
    if (job_busy() || transfer_busy()) {
        return send_failed(MsgType::MountArchive, disk_refusal());
    }
    if (!__atomic_load_n(&task_running_, __ATOMIC_ACQUIRE)) {
        return send_failed(MsgType::MountArchive, want_system());
    }
    open_transfer(size);
    transfer_archive_ = true;
    __atomic_store_n(&archive_ready_, false, __ATOMIC_RELEASE);
    copy_text(transfer_path_, name);
    post_disk(DevLinkDiskJob::ReserveArchive, 0, nullptr, size, name);
    return true;
}

// UNMOUNT_ARCHIVE: takes an archive volume away, through boot_disk_poll. A
// volume that is held waits there until it is free, with the mailbox held.
bool unmount_archive_request(const u8* body, usize bytes) {
    char device[devlink::kMaxDevice + 1];
    if (!devlink::parse_unmount_archive(body, bytes, device)) {
        return false;
    }
    if (stopped()) {
        return send_failed(MsgType::UnmountArchive, kStoppedText);
    }
    if (disk_busy() || transfer_open_) {
        return send_failed(MsgType::UnmountArchive, disk_refusal());
    }
    if (!__atomic_load_n(&task_running_, __ATOMIC_ACQUIRE)) {
        return send_failed(MsgType::UnmountArchive, want_system());
    }
    post_disk(DevLinkDiskJob::UnmountArchive, 0, nullptr, 0, device);
    return true;
}

// SAVE: writes the running kernel (0) or the received one (1) to
// HOMBRE.KRN, or clears it (2), in devlink_poll_normal.
bool save_request(const u8* body, usize bytes) {
    u8 what = 0;
    if (!devlink::parse_u8_choice(body, bytes, 2, what)) {
        return false;
    }
    if (stopped()) {
        return send_failed(MsgType::Save, kStoppedText);
    }
    if (job_busy() || transfer_busy()) {
        return send_failed(MsgType::Save, "busy");
    }
    if (what == 0) {
        if (kernel_elf_ == nullptr) {
            return send_failed(MsgType::Save, "the loader kept no kernel file");
        }
        if (!__atomic_load_n(&crc_ready_, __ATOMIC_ACQUIRE)) {
            return send_failed(MsgType::Save, "not ready");
        }
        post_normal(NormalKind::Save, kernel_elf_, 0, kernel_bytes_, kernel_crc_);
    } else if (what == 1) {
        if (!received_) {
            return send_failed(MsgType::Save, "no kernel received");
        }
        post_normal(NormalKind::Save, transfer_, transfer_phys_, received_bytes_,
                    received_crc_);
    } else {
        post_normal(NormalKind::Clear, nullptr, 0, 0, 0);
        return true;
    }
    Line line;
    tick_event(line.add("saving ").dec(normal_bytes_).add(" bytes to HOMBRE.KRN"));
    return true;
}

// REBOOT: answers, then restarts once the answer has left: warm (0), as
// the monitor's Reboot, or by a machine reset (1). Refused while HOMBRE.KRN
// is written, which a restart would leave invalid.
bool reboot_request(const u8* body, usize bytes) {
    u8 how = 0;
    if (!devlink::parse_u8_choice(body, bytes, 1, how)) {
        return false;
    }
    if (normal_busy()) {
        return send_failed(MsgType::Reboot, "busy");
    }
    if (restart_pending_ != kRestartNone) {
        return true;
    }
    if (!send_done(MsgType::Reboot, 0)) {
        return false;
    }
    Line line;
    tick_event(line.add(how == 0 ? "restarting" : "resetting the machine"));
    arm_restart(how == 0 ? kRestartWarm : kRestartReset);
    return true;
}

// BOOT: checks in devlink_poll_normal that a warm restart can start the
// received kernel, then answers and restarts into it once the answer has
// left. Nothing is written to the boot stick.
bool boot_request(usize bytes) {
    if (bytes != 0) {
        return false;
    }
    if (transfer_busy()) {
        return send_failed(MsgType::Boot, "busy");
    }
    if (!received_) {
        return send_failed(MsgType::Boot, "no kernel received");
    }
    post_normal(NormalKind::CheckBoot, transfer_, transfer_phys_, received_bytes_,
                received_crc_);
    return true;
}

// INPUT: a list of keyboard, mouse and joystick events for the input pump to
// play over the link's held input. DONE(INPUT, events played) follows once
// the pump has played them, so it needs neither the DevLink task nor dos and
// works at the sad disk and after a failure. Refused as busy while an earlier
// INPUT is still being played or answered, and with the player's text when
// the held keys leave no room for it.
bool input_request(const u8* body, usize bytes) {
    if (input_answer_pending_) {
        return send_failed(MsgType::Input, "busy");
    }
    devlink::InputEvent* const events = devlink_input_begin();
    if (events == nullptr) {
        return send_failed(MsgType::Input, "busy");
    }
    usize count = 0;
    if (!devlink::parse_input(body, bytes, events, count)) {
        return false;
    }
    u8 held[8];
    devlink_input_held_report(held);
    const char* const why = devlink::InputPlayer::refusal(held, events, count);
    if (why != nullptr) {
        return send_failed(MsgType::Input, why);
    }
    devlink_input_commit(count, conn_count_);
    if (input_logged_conn_ != conn_count_) {
        input_logged_conn_ = conn_count_;
        Line line;
        tick_event(line.add("input from ").add(peer_name_));
    }
    return true;
}

// Why a shot cannot be posted while the mailbox is in state.
const char* shot_refusal(u32 state) {
    return state == kShotResizing ? kShotNotReadyText : "busy";
}

// SHOT: has the tick take a picture of the scan-out and stream it to the PC
// once the capture is done. Allowed while stopped and at the sad disk: it
// needs no task and starts none, so the sad disk keeps waiting for a disk;
// only RUN, a file SEND_BEGIN and the archive requests ask for the system.
bool shot_request(const u8* body, usize bytes) {
    if (!devlink::parse_shot(body, bytes)) {
        return false;
    }
    if (restart_pending_ != kRestartNone) {
        return send_failed(MsgType::Shot, "busy");
    }
    const u32 state = __atomic_load_n(&shot_state_, __ATOMIC_ACQUIRE);
    if (state != kShotIdle) {
        return send_failed(MsgType::Shot, shot_refusal(state));
    }
    shot_conn_ = conn_count_;
    shot_begun_sent_ = false;
    shot_sent_ = 0;
    shot_logged_ = false;
    // The normal poll may take Idle for Resizing at the same moment.
    u32 expected = kShotIdle;
    if (!__atomic_compare_exchange_n(&shot_state_, &expected, kShotPosted, false,
                                     __ATOMIC_RELEASE, __ATOMIC_ACQUIRE)) {
        return send_failed(MsgType::Shot, shot_refusal(expected));
    }
    return true;
}

// A request from a paired PC, after the session checked the frame; false
// closes the connection. PING never comes here: the session answers it.
bool handle_request(MsgType type, const u8* body, usize bytes) {
    switch (type) {
    case MsgType::SendBegin:
        return send_begin_request(body, bytes);
    case MsgType::SendData:
        return send_data_request(body, bytes);
    case MsgType::Run:
        return run_request(body, bytes);
    case MsgType::Break:
        return break_request(bytes);
    case MsgType::Log:
        return log_request(body, bytes);
    case MsgType::Insert:
        return insert_request(body, bytes);
    case MsgType::Eject:
        return eject_request(body, bytes);
    case MsgType::MountArchive:
        return mount_archive_request(body, bytes);
    case MsgType::UnmountArchive:
        return unmount_archive_request(body, bytes);
    case MsgType::Save:
        return save_request(body, bytes);
    case MsgType::Reboot:
        return reboot_request(body, bytes);
    case MsgType::Boot:
        return boot_request(bytes);
    case MsgType::Input:
        return input_request(body, bytes);
    case MsgType::Shot:
        return shot_request(body, bytes);
    default:
        return false;
    }
}

// Forgets what was written to the output ring when no run of this
// connection's is there to take it.
void drop_output() {
    u64 saved = 0;
    if (output_lock_.try_lock(this_cpu().cpu_id, saved)) {
        output_.clear();
        output_waiting_ = false;
        output_lock_.unlock(saved);
    }
}

// Sends what the run wrote, as far as the session has room: a loss as LOST
// where it happened, bytes as OUTPUT once a chunk is full or they waited,
// and everything once the run is over. Room for the PC's requests to be
// answered stays free, so a flood of output does not stop its PINGs. True
// when the ring is empty.
bool send_output(u64 now, bool finished) {
    const u32 cpu = this_cpu().cpu_id;
    for (;;) {
        const usize room = session_->room();
        if (room < devlink::Session::kReplyRoom + 8) {
            return false;
        }
        u64 saved = 0;
        if (!output_lock_.try_lock(cpu, saved)) {
            return false;
        }
        const usize held = output_.readable();
        if (held == 0) {
            output_waiting_ = false;
        } else if (!output_waiting_) {
            output_waiting_ = true;
            output_since_ms_ = now;
        }
        u32 lost = 0;
        usize taken = 0;
        const bool loss = output_.take_loss(lost);
        if (!loss && held != 0 &&
            (finished || devlink::stream_due(held, now - output_since_ms_))) {
            const usize most = room - devlink::Session::kReplyRoom - 1;
            taken = output_.take(output_plain_ + 1,
                                 most < devlink::kStreamChunk ? most : devlink::kStreamChunk);
            if (output_.readable() == 0) {
                output_waiting_ = false;
            }
        }
        const bool empty = output_.empty();
        output_lock_.unlock(saved);
        if (loss) {
            u8 message[6];
            session_->send(message, devlink::encode_lost(message, sizeof message, 0, lost));
            continue;
        }
        if (taken == 0) {
            return empty;
        }
        output_plain_[0] = static_cast<u8>(MsgType::Output);
        session_->send(output_plain_, 1 + taken);
    }
}

// Logs how a job went, once, whether or not anyone waits for its answer.
void log_job() {
    if (job_.kind != DevLinkJob::PutFile) {
        return;
    }
    Line line;
    if (job_ok_) {
        line.add("wrote ").add(job_.path).add(", ").dec(job_.bytes).add(" bytes");
    } else {
        line.add("could not write ").add(job_.path).add(": ").add(job_text_);
    }
    tick_event(line);
}

// Sends the answer to a finished job: DONE or FAILED for a file, EXIT for a
// run once all its output is out. False when it has to wait for a later
// tick.
bool answer_job(bool drained) {
    u8 message[8 + devlink::kMaxText];
    usize bytes = 0;
    if (job_.kind == DevLinkJob::PutFile) {
        bytes = job_ok_ ? devlink::encode_done(message, sizeof message, MsgType::SendData,
                                               job_.bytes)
                        : devlink::encode_failed(message, sizeof message, MsgType::SendData,
                                                 job_text_);
    } else {
        if (!drained) {
            return false;
        }
        char text[devlink::kMaxText + 1]{};
        u8 how = 0;
        if (!job_run_.loaded) {
            how = 1;
            join_text(text, "could not load ", job_.path);
        } else if (job_run_.stopped) {
            how = 2;
            copy_text(text, job_run_.text);
        }
        bytes = devlink::encode_exit(message, sizeof message, job_run_.rc, how, text);
    }
    return session_->room() >= bytes && session_->send(message, bytes);
}

// Moves the job along: logs its result, streams a run's output and sends
// the answer, then frees the mailbox. A job whose connection is gone still
// finishes; its output and answer are dropped.
void pump_job(u64 now) {
    const u32 state = __atomic_load_n(&job_state_, __ATOMIC_ACQUIRE);
    if (state == kJobDone && !job_logged_) {
        job_logged_ = true;
        log_job();
    }
    const bool ours = state != kJobIdle && job_is_this_sessions();
    bool drained = false;
    if (ours && job_.kind == DevLinkJob::Run) {
        drained = send_output(now, state == kJobDone);
    } else {
        drop_output();
    }
    if (state == kJobDone && (!ours || answer_job(drained))) {
        __atomic_store_n(&job_state_, kJobIdle, __ATOMIC_RELEASE);
    }
}

// Logs how a disk job went, once.
void log_disk() {
    Line line;
    if (disk_job_.kind == DevLinkDiskJob::ReserveArchive) {
        // The mount's own line comes when it is done.
        if (!disk_ok_) {
            line.add("could not mount ").add(disk_job_.name).add(": ").add(disk_text_);
            tick_event(line);
        }
        return;
    }
    if (disk_job_.kind == DevLinkDiskJob::MountArchive) {
        if (disk_ok_) {
            line.add("mount ").add(disk_job_.name).add(" as ").add(disk_device_);
        } else {
            line.add("could not mount ").add(disk_job_.name).add(": ").add(disk_text_);
        }
        tick_event(line);
        return;
    }
    if (disk_job_.kind == DevLinkDiskJob::UnmountArchive) {
        if (disk_ok_) {
            line.add("unmount ").add(disk_job_.name);
        } else {
            line.add("could not unmount ").add(disk_job_.name).add(": ").add(disk_text_);
        }
        tick_event(line);
        return;
    }
    if (disk_ok_) {
        line.add(disk_text_);
    } else {
        line.add(disk_job_.kind == DevLinkDiskJob::Insert ? "could not insert in DF"
                                                          : "could not eject DF");
        line.dec(disk_job_.drive).add(": ").add(disk_text_);
    }
    tick_event(line);
}

// The answer to a finished disk job: DONE or FAILED for the INSERT's last
// SEND_DATA, with the bytes inserted, or for the EJECT. False while the
// session has no room for it.
bool answer_disk() {
    MsgType request = MsgType::Eject;
    u32 value = 0;
    switch (disk_job_.kind) {
    case DevLinkDiskJob::Insert:
        request = MsgType::SendData;
        value = disk_job_.bytes;
        break;
    case DevLinkDiskJob::Eject:
        break;
    case DevLinkDiskJob::ReserveArchive:
        request = MsgType::MountArchive;
        break;
    case DevLinkDiskJob::MountArchive:
        request = MsgType::SendData;
        break;
    case DevLinkDiskJob::UnmountArchive:
        request = MsgType::UnmountArchive;
        break;
    }
    u8 message[1 + 2 * (2 + devlink::kMaxText) + 8];
    usize bytes = 0;
    if (disk_ok_ && disk_job_.kind == DevLinkDiskJob::MountArchive) {
        bytes = devlink::encode_mounted(message, sizeof message, disk_device_, disk_volume_,
                                        disk_files_, disk_damaged_after_);
    } else if (disk_ok_) {
        bytes = devlink::encode_done(message, sizeof message, request, value);
    } else {
        bytes = devlink::encode_failed(message, sizeof message, request, disk_text_);
    }
    return session_->room() >= bytes && session_->send(message, bytes);
}

// Moves the disk job along: withdraws one that waited too long, logs the
// result and answers it, then frees the mailbox. A job whose connection is
// gone still finishes, unanswered.
void pump_disk(u64 now) {
    u32 state = __atomic_load_n(&disk_state_, __ATOMIC_ACQUIRE);
    if (state == kJobPosted && now - disk_posted_ms_ >= kDiskWaitMs) {
        u32 expected = kJobPosted;
        if (__atomic_compare_exchange_n(&disk_state_, &expected, kJobDone, false,
                                        __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            const char* why = __atomic_load_n(&disk_wait_, __ATOMIC_ACQUIRE);
            disk_ok_ = false;
            if (why != nullptr) {
                join_text(disk_text_, "drive busy: ", why);
            } else {
                copy_text(disk_text_, "drive busy");
            }
            state = kJobDone;
        } else {
            state = expected;
        }
    }
    if (state != kJobDone) {
        return;
    }
    if (!disk_logged_) {
        disk_logged_ = true;
        log_disk();
    }
    const bool ours = conn_ != nullptr && session_->phase() == Phase::Ready &&
                      disk_conn_ == conn_count_;
    if (!ours || answer_disk()) {
        // A transfer whose reservation failed has no data to take, and a
        // mount that ended has none left.
        if ((disk_job_.kind == DevLinkDiskJob::ReserveArchive && !disk_ok_) ||
            disk_job_.kind == DevLinkDiskJob::MountArchive) {
            transfer_open_ = false;
            transfer_archive_ = false;
        }
        __atomic_store_n(&disk_state_, kJobIdle, __ATOMIC_RELEASE);
    }
}

// Takes a finished INPUT from the mailbox and answers it once the connection
// that asked is still there and the session has room for the six bytes;
// otherwise the answer waits for a later tick.
void pump_input() {
    if (!input_answer_pending_) {
        u32 conn = 0;
        u32 played = 0;
        if (devlink_input_done(conn, played)) {
            input_answer_pending_ = true;
            input_answer_conn_ = conn;
            input_answer_played_ = played;
        }
    }
    if (!input_answer_pending_) {
        return;
    }
    const bool ours = conn_ != nullptr && session_->phase() == Phase::Ready &&
                      input_answer_conn_ == conn_count_;
    if (!ours) {
        input_answer_pending_ = false;
        return;
    }
    if (session_->room() >= 6 && send_done(MsgType::Input, input_answer_played_)) {
        input_answer_pending_ = false;
    }
}

// Logs how the work of devlink_poll_normal went, once, and notes a kernel
// that passed its checks.
void log_normal() {
    Line line;
    switch (normal_kind_) {
    case NormalKind::CheckKernel:
        if (normal_ok_) {
            received_ = true;
            received_bytes_ = normal_bytes_;
            received_crc_ = normal_crc_;
            line.add("kernel received, ").dec(normal_bytes_).add(" bytes, crc ");
            line.hex32(normal_crc_);
        } else {
            line.add("kernel refused: ").add(normal_text_);
        }
        break;
    case NormalKind::Save:
    case NormalKind::Clear:
        if (!normal_ok_) {
            line.add("saving HOMBRE.KRN failed: ").add(normal_text_);
        } else if (normal_kind_ == NormalKind::Save) {
            line.add("saved ").dec(normal_bytes_).add(" bytes to HOMBRE.KRN");
        } else {
            line.add("cleared HOMBRE.KRN");
        }
        break;
    case NormalKind::CheckBoot:
        if (normal_ok_) {
            line.add("starting the received kernel");
        } else {
            line.add("cannot start the received kernel: ").add(normal_text_);
        }
        break;
    }
    tick_event(line);
}

// The answer to finished work: DONE or FAILED for the kernel's last
// SEND_DATA, for SAVE, or for BOOT. False while the session has no room.
bool answer_normal() {
    MsgType request = MsgType::Save;
    u32 value = 0;
    switch (normal_kind_) {
    case NormalKind::CheckKernel:
        request = MsgType::SendData;
        value = normal_bytes_;
        break;
    case NormalKind::Save:
        value = normal_bytes_;
        break;
    case NormalKind::Clear:
        break;
    case NormalKind::CheckBoot:
        request = MsgType::Boot;
        break;
    }
    u8 message[4 + devlink::kMaxText];
    const usize bytes =
        normal_ok_ ? devlink::encode_done(message, sizeof message, request, value)
                   : devlink::encode_failed(message, sizeof message, request, normal_text_);
    return session_->room() >= bytes && session_->send(message, bytes);
}

// Moves the work of devlink_poll_normal along: logs it and answers it once
// it is done, then frees the mailbox. Work whose connection is gone still
// finishes, unanswered, and a restart it was for does not follow.
void pump_normal() {
    if (__atomic_load_n(&normal_state_, __ATOMIC_ACQUIRE) != kJobDone) {
        return;
    }
    if (!normal_logged_) {
        normal_logged_ = true;
        log_normal();
    }
    const bool ours = conn_ != nullptr && session_->phase() == Phase::Ready &&
                      normal_conn_ == conn_count_;
    if (ours && !answer_normal()) {
        return;
    }
    if (ours && normal_ok_ && normal_kind_ == NormalKind::CheckBoot) {
        arm_restart(kRestartInto);
    }
    __atomic_store_n(&normal_state_, kJobIdle, __ATOMIC_RELEASE);
}

// Logs how the shot went, once. A capture refused for want of room is
// retried by the PC each second, so that refusal stays out of the log.
void log_shot() {
    if (!shot_ok_ && starts_with(shot_text_, "not ready")) {
        return;
    }
    Line line;
    if (shot_ok_) {
        line.add("shot ").dec(shot_width_).add("x").dec(shot_height_).add(", ");
        line.dec(shot_bytes_).add(" bytes, ").dec(shot_us_ / 1000).add(" ms");
    } else {
        line.add("shot failed: ").add(shot_text_);
    }
    tick_event(line);
}

// Moves a finished shot along: sends SHOT_BEGIN once, then SHOT_DATA frames
// as far as the session has room, and DONE for SHOT, then frees the
// mailbox. Room for the PC's requests stays free, so its PINGs are still
// answered. A shot whose connection is gone is dropped.
void pump_shot() {
    if (__atomic_load_n(&shot_state_, __ATOMIC_ACQUIRE) != kShotDone) {
        return;
    }
    if (!shot_logged_) {
        shot_logged_ = true;
        log_shot();
    }
    const bool ours = conn_ != nullptr && session_->phase() == Phase::Ready &&
                      shot_conn_ == conn_count_;
    if (!ours) {
        __atomic_store_n(&shot_state_, kShotIdle, __ATOMIC_RELEASE);
        return;
    }
    if (!shot_ok_) {
        if (session_->room() < 4 + devlink::kMaxText + devlink::Session::kReplyRoom) {
            return;
        }
        send_failed(MsgType::Shot, shot_text_);
        __atomic_store_n(&shot_state_, kShotIdle, __ATOMIC_RELEASE);
        return;
    }
    if (!shot_begun_sent_) {
        if (session_->room() < 19 + devlink::Session::kReplyRoom) {
            return;
        }
        u8 message[19];
        const usize bytes = devlink::encode_shot_begin(
            message, sizeof message, shot_width_, shot_height_, shot_format_,
            devlink::kShotEncodingRows, shot_bytes_, shot_us_);
        if (!session_->send(message, bytes)) {
            return;
        }
        shot_begun_sent_ = true;
    }
    while (shot_sent_ < shot_bytes_) {
        const usize room = session_->room();
        if (room <= devlink::Session::kReplyRoom + 1) {
            return;
        }
        usize n = shot_bytes_ - shot_sent_;
        const usize most = room - devlink::Session::kReplyRoom - 1;
        if (n > most) {
            n = most;
        }
        if (n > devlink::kMaxData) {
            n = devlink::kMaxData;
        }
        __builtin_memcpy(shot_plain_ + 1, shot_buf_ + shot_sent_, n);
        shot_plain_[0] = static_cast<u8>(MsgType::ShotData);
        if (!session_->send(shot_plain_, 1 + n)) {
            return;
        }
        shot_sent_ += static_cast<u32>(n);
    }
    if (session_->room() < 6 + devlink::Session::kReplyRoom) {
        return;
    }
    if (!send_done(MsgType::Shot, shot_bytes_)) {
        return;
    }
    __atomic_store_n(&shot_state_, kShotIdle, __ATOMIC_RELEASE);
}

// Hands a pending restart to devlink_restart_tick once its answer has left
// this machine, or after kRestartDrainMs, whichever comes first.
void step_restart(u64 now) {
    if (restart_pending_ == kRestartNone ||
        __atomic_load_n(&restart_wanted_, __ATOMIC_RELAXED) != kRestartNone) {
        return;
    }
    usize pending = 0;
    if (conn_ != nullptr) {
        session_->pending(pending);
    }
    const bool drained = conn_ == nullptr || (pending == 0 && tcp_sndqueuelen(conn_) == 0);
    if (drained || now - restart_since_ms_ >= kRestartDrainMs) {
        __atomic_store_n(&restart_wanted_, restart_pending_, __ATOMIC_RELEASE);
    }
}

// Sends the log a LOG request opened, as far as the session has room: a
// loss as LOST where it happened, bytes as LOG_TEXT once a full chunk waits
// or they have waited, and the end mark of a stream that does not follow.
// Room for the PC's requests stays free, so its PINGs are still answered.
void send_log(u64 now) {
    if (!log_open_ || session_->phase() != Phase::Ready) {
        return;
    }
    const BootLogRing& ring = boot_log::log_ring();
    for (;;) {
        const usize room = session_->room();
        if (room <= devlink::kStreamChunk + 1 + devlink::Session::kReplyRoom) {
            return;
        }
        const u32 end = log_follow_ ? ring.written() : log_stop_;
        if (log_cursor_ >= end) {
            log_waiting_ = false;
            if (!log_follow_) {
                log_open_ = false;
                send_done(MsgType::Log, 1);
            }
            return;
        }
        const u32 left = end - log_cursor_;
        if (log_cursor_ >= ring.begin()) {
            if (!log_waiting_) {
                log_waiting_ = true;
                log_since_ms_ = now;
            }
            if (!devlink::stream_due(left, now - log_since_ms_)) {
                return;
            }
        }
        const u32 most = left < devlink::kStreamChunk ? left : devlink::kStreamChunk;
        u32 lost = 0;
        const u32 taken = ring.read_from(log_cursor_, reinterpret_cast<char*>(log_plain_ + 1),
                                           most, lost);
        if (lost != 0) {
            u8 message[6];
            session_->send(message, devlink::encode_lost(message, sizeof message, 1, lost));
            continue;
        }
        if (taken == 0) {
            return;
        }
        log_plain_[0] = static_cast<u8>(MsgType::LogText);
        session_->send(log_plain_, 1 + taken);
    }
}

void announce() {
    announced_ = true;
    const i32 slot = devlink::find_peer(settings_, session_->peer_key());
    copy_text(peer_name_, slot >= 0 ? settings_.peers[slot].name : session_->peer_name());
    Line line;
    tick_event(line.add(peer_name_).add(" connected from ").address(peer_addr_));
}

void serve(u64 now) {
    feed(now);
    if (peer_fin_ && rx_ == nullptr) {
        session_->peer_closed();
    }
    session_->tick(now);
    send_log(now);
    pump_job(now);
    pump_disk(now);
    pump_input();
    pump_normal();
    pump_shot();
    send_pending();
    if (!announced_ && session_->phase() == Phase::Ready) {
        announce();
    }
    if (session_->phase() == Phase::Closed) {
        const CloseReason reason = session_->reason();
        end_connection(reason == CloseReason::None || reason == CloseReason::PeerClosed);
    }
}

void publish_peers() {
    peers_changed_ = false;
    u32 rows = 0;
    for (u32 slot = 0; slot < devlink::kMaxPeers; ++slot) {
        const devlink::Peer& peer = settings_.peers[slot];
        if (!peer.used) {
            continue;
        }
        copy_text(status_.peer_names[rows], peer.name);
        devlink::fingerprint(peer.key, status_.peer_fps[rows]);
        status_.peer_slots[rows] = static_cast<u8>(slot);
        ++rows;
    }
    status_.peer_count = rows;
    for (u32 row = rows; row < devlink::kMaxPeers; ++row) {
        copy_text(status_.peer_names[row], "");
        crypto::secure_zero(status_.peer_fps[row], sizeof status_.peer_fps[row]);
        status_.peer_slots[row] = 0;
    }
}

void publish() {
    status_.on = settings_.on;
    status_.ready = listener_ != nullptr;
    status_.port_busy = port_busy_;
    status_.not_saved = __atomic_load_n(&save_failed_, __ATOMIC_RELAXED);
    for (usize i = 0; i < devlink::kFingerprintBytes; ++i) {
        status_.fingerprint[i] = have_identity_ ? identity_fp_[i] : 0;
    }
    status_.pairing_open = pairing_open_ && !pairing_taken_;
    status_.pairing_asks = pairing_asks_;
    status_.pairing_code = pairing_code_;
    copy_text(status_.pairing_name, pairing_name_);
    status_.connected = conn_ != nullptr && announced_;
    copy_text(status_.peer_name, status_.connected ? peer_name_ : "");
    status_.peer_addr = status_.connected ? peer_addr_ : 0;
    if (peers_changed_) {
        publish_peers();
    }
    if (new_identity_) {
        new_identity_ = false;
        Line line;
        copy_text(status_.last_event, line.add("new identity ").fingerprint(identity_fp_).event());
    }
}

// Works out the running kernel's CRC, one slice per call.
void step_crc() {
    if (kernel_elf_ == nullptr || __atomic_load_n(&crc_ready_, __ATOMIC_RELAXED)) {
        return;
    }
    const u32 left = kernel_bytes_ - crc_done_;
    const u32 take = left < kCrcSliceBytes ? left : kCrcSliceBytes;
    crc_state_ = pc_partitions_detail::crc32_update(crc_state_, kernel_elf_ + crc_done_, take);
    crc_done_ += take;
    if (crc_done_ == kernel_bytes_) {
        kernel_crc_ = crc_state_ ^ 0xFFFFFFFFu;
        __atomic_store_n(&crc_ready_, true, __ATOMIC_RELEASE);
    }
}

// Makes the transfer buffer the first time the link is on: 12 MiB of the
// allocator's pages, which never lie in the kernel window, as a loader
// claims all of it. A failure leaves it missing, and SEND_BEGIN answers
// "not ready" until a later poll succeeds.
void make_transfer() {
    const u64 phys = pages_->alloc_pages(devlink::kTransferMax / kPageBytes);
    if (phys == 0) {
        return;
    }
    transfer_phys_ = phys;
    __atomic_store_n(&transfer_, pages_->to_ptr(phys), __ATOMIC_RELEASE);
}

// The bytes the encoded picture may take and its padding to 8, where the
// row scratch starts.
u64 shot_encoded_end(u32 width, u32 height) {
    return (devlink::shot_bound(width, height) + 7) & ~u64{7};
}

// The bytes a picture needs: the largest encoded picture, the padding to 8
// and the two scratch rows.
u64 shot_needed(const Framebuffer& fb) {
    return shot_encoded_end(fb.width(), fb.height()) + 8 * static_cast<u64>(fb.width());
}

// Keeps a second entry into the capture out, and lets the next tick in
// however the capture ends.
class ShotRun {
public:
    ShotRun() : held_(__atomic_exchange_n(&shot_running_, 1, __ATOMIC_ACQUIRE) == 0) {}

    ~ShotRun() {
        if (held_) {
            __atomic_store_n(&shot_running_, 0, __ATOMIC_RELEASE);
        }
    }

    explicit operator bool() const { return held_; }

private:
    bool held_;
};

// Records how the capture ended, for the tick to answer and stream.
void finish_shot(bool ok, const char* text) {
    shot_ok_ = ok;
    copy_text(shot_text_, text);
    const u64 elapsed = clock_us() - shot_started_us_;
    shot_us_ = elapsed > 0xFFFFFFFFu ? 0xFFFFFFFFu : static_cast<u32>(elapsed);
    __atomic_store_n(&shot_state_, kShotDone, __ATOMIC_RELEASE);
}

// Ends a capture whose picture does not fit the buffer, with the reason.
void finish_no_room(u64 needed) {
    if (shot_alloc_failed_ >= needed) {
        char digits[21];
        format_u64(digits, sizeof digits, needed, 10);
        char text[devlink::kMaxText + 1];
        join_text(text, "out of memory: the picture needs ", digits);
        join_text(text, text, " bytes");
        finish_shot(false, text);
    } else if (stopped()) {
        finish_shot(false, "no room for the picture: none was made before the system stopped");
    } else {
        finish_shot(false, kShotNotReadyText);
    }
}

// Takes the scan-out for the capture: true once rows can be read from
// shot_fb_, false when the capture waits for the next tick or has ended.
bool begin_shot() {
    if (boot_info_ == nullptr || !read_scanout(*boot_info_, shot_fb_, shot_seq_)) {
        if (++shot_wait_ticks_ >= kShotBeginTicks ||
            clock_us() - shot_started_us_ >= kShotBeginUs) {
            finish_shot(false, "display not readable");
        }
        return false;
    }
    const u32 width = shot_fb_.width();
    const u32 height = shot_fb_.height();
    if (width == 0 || height == 0) {
        finish_shot(false, "no display");
        return false;
    }
    // Each side fits 16 bits on the wire, which also keeps the bound below.
    if (width > 65535 || height > 65535 || devlink::shot_bound(width, height) > 0xFFFFFFFFu) {
        finish_shot(false, "display not readable");
        return false;
    }
    const u64 needed = shot_needed(shot_fb_);
    if (needed > shot_capacity_) {
        finish_no_room(needed);
        return false;
    }
    shot_row_ = 0;
    shot_at_ = 0;
    shot_cur_ = reinterpret_cast<u32*>(shot_buf_ + shot_encoded_end(width, height));
    shot_prev_ = shot_cur_ + width;
    shot_begun_ = true;
    // Sends out the writes the processor still gathers for video memory and
    // keeps the picture's loads behind them.
    asm volatile("mfence" : : : "memory");
    return true;
}

// Reads rows of the picture into the buffer for at most kShotSliceUs, or
// until it is whole or the capture ends. Each row re-reads the scan-out, so
// a mode change restarts the picture.
void take_shot_slice() {
    const u32 width = shot_fb_.width();
    const u32 height = shot_fb_.height();
    const u64 slice_start = clock_us();
    // A mode change that never ends leaves the reads failing; the time cap
    // still ends the capture.
    if (slice_start - shot_started_us_ >= kShotMaxUs) {
        finish_shot(false, "the display took too long to read");
        return;
    }
    for (;;) {
        Framebuffer now_fb;
        u32 now_seq = 0;
        if (!read_scanout(*boot_info_, now_fb, now_seq)) {
            return;
        }
        if (now_seq != shot_seq_) {
            if (++shot_tries_ >= kShotTries) {
                finish_shot(false, "the display kept changing mode");
            } else {
                shot_begun_ = false;
            }
            return;
        }
        shot_fb_.load_row(shot_row_, shot_cur_);
        for (u32 i = 0; i < width; ++i) {
            shot_cur_[i] &= 0x00FFFFFFu;
        }
        shot_at_ += devlink::encode_shot_row(shot_cur_, shot_row_ == 0 ? nullptr : shot_prev_,
                                             width, shot_buf_ + shot_at_);
        u32* const taken = shot_cur_;
        shot_cur_ = shot_prev_;
        shot_prev_ = taken;
        if (++shot_row_ == height) {
            shot_bytes_ = static_cast<u32>(shot_at_);
            shot_width_ = width;
            shot_height_ = height;
            shot_format_ = static_cast<u8>(shot_fb_.rgbx() ? 1 : 0);
            finish_shot(true, "");
            return;
        }
        const u64 now = clock_us();
        if (now - shot_started_us_ >= kShotMaxUs) {
            finish_shot(false, "the display took too long to read");
            return;
        }
        if (now - slice_start >= kShotSliceUs) {
            return;
        }
    }
}

// Makes the shot buffer big enough for the scan-out's picture. The buffer
// is the allocator's pages, as the transfer buffer is, kept while the link
// is on and made as soon as the link is switched on, so that a shot during
// a Forbid demo or after a crash finds it ready; the capture itself never
// allocates. For 1440x900 it is about 5.2 MB: the largest encoded picture,
// the padding to 8 and two scratch rows. A size that cannot be had is tried
// again at most once a second.
void ensure_shot_buffer() {
    Framebuffer fb;
    u32 seq = 0;
    if (boot_info_ == nullptr || !read_scanout(*boot_info_, fb, seq)) {
        return;
    }
    if (fb.width() == 0 || fb.height() == 0) {
        return;
    }
    const u64 needed = shot_needed(fb);
    if (shot_capacity_ >= needed) {
        return;
    }
    if (shot_alloc_failed_ != 0 && clock_us() < shot_retry_us_) {
        return;
    }
    u32 expected = kShotIdle;
    if (!__atomic_compare_exchange_n(&shot_state_, &expected, kShotResizing, false,
                                     __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
        return;
    }
    const u64 count = (needed + kPageBytes - 1) / kPageBytes;
    const u64 phys = pages_->alloc_pages_unzeroed(count);
    if (phys != 0) {
        if (shot_phys_ != 0) {
            pages_->free_pages(shot_phys_, shot_pages_);
        }
        shot_phys_ = phys;
        shot_pages_ = count;
        shot_buf_ = pages_->to_ptr(phys);
        shot_capacity_ = count * kPageBytes;
        shot_alloc_failed_ = 0;
    } else {
        shot_alloc_failed_ = needed;
        shot_retry_us_ = clock_us() + kShotRetryUs;
    }
    __atomic_store_n(&shot_state_, kShotIdle, __ATOMIC_RELEASE);
}

// One poll's share of a received kernel's checks: its CRC a slice at a
// time, then that a loader would place it. True once done; error is then
// why it was refused, or nullptr.
bool check_kernel_slice(const char*& error) {
    if (normal_bytes_ > kernel_slot::kElfMaxBytes) {
        error = "the kernel does not fit HOMBRE.KRN";
        return true;
    }
    const u32 left = normal_bytes_ - normal_done_;
    const u32 take = left < kCheckSliceBytes ? left : kCheckSliceBytes;
    normal_crc_state_ =
        pc_partitions_detail::crc32_update(normal_crc_state_, normal_elf_ + normal_done_, take);
    normal_done_ += take;
    if (normal_done_ < normal_bytes_) {
        return false;
    }
    normal_crc_ = normal_crc_state_ ^ 0xFFFFFFFFu;
    ElfImage image{};
    if (parse_elf(normal_elf_, normal_bytes_, image) != ElfError::Ok) {
        error = kernel_slot::to_string(kernel_slot::SlotError::BadElf);
    } else if (check_kernel_layout(image) != KernelLayoutError::Ok) {
        error = kernel_slot::to_string(kernel_slot::SlotError::BadLayout);
    }
    return true;
}

// One poll's share of a save: first the checks a loader makes of the ELF,
// its CRC among them, so a kernel no loader would start never reaches the
// boot volume, then HOMBRE.KRN a slice at a time.
bool save_slice(const char*& error) {
    if (!normal_checked_) {
        const kernel_slot::SlotError checked =
            kernel_slot::check_elf(normal_elf_, normal_bytes_, normal_crc_);
        if (checked != kernel_slot::SlotError::Ok) {
            error = kernel_slot::to_string(checked);
            return true;
        }
        normal_checked_ = true;
        return false;
    }
    const SlotWrite written =
        boot_store_write_slot(normal_elf_, normal_bytes_, normal_crc_, error);
    if (written == SlotWrite::More && !normal_announced_) {
        // The first share leaves the medium without a header until the
        // kernel is whole and checked.
        normal_announced_ = true;
        monitor_log("devlink: writing HOMBRE.KRN");
    }
    return written != SlotWrite::More;
}

// Does the posted work of the normal mailbox, a share per poll.
void run_normal() {
    u32 state = __atomic_load_n(&normal_state_, __ATOMIC_ACQUIRE);
    if (state == kJobPosted) {
        u32 expected = kJobPosted;
        if (!__atomic_compare_exchange_n(&normal_state_, &expected, kJobTaken, false,
                                         __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
            return;
        }
        normal_done_ = 0;
        normal_crc_state_ = 0xFFFFFFFFu;
        normal_checked_ = false;
        normal_announced_ = false;
        state = kJobTaken;
    }
    if (state != kJobTaken) {
        return;
    }
    const char* error = nullptr;
    bool finished = true;
    switch (normal_kind_) {
    case NormalKind::CheckKernel:
        finished = check_kernel_slice(error);
        break;
    case NormalKind::Save:
        // A save under way as the machine stopped writes no further.
        if (stopped()) {
            error = kStoppedText;
        } else {
            finished = save_slice(error);
        }
        break;
    case NormalKind::Clear:
        if (stopped()) {
            error = kStoppedText;
        } else {
            boot_store_clear_slot(error);
        }
        break;
    case NormalKind::CheckBoot:
        error = warm_boot_check_into(normal_phys_, normal_bytes_);
        break;
    }
    if (!finished) {
        return;
    }
    normal_ok_ = error == nullptr;
    copy_text(normal_text_, error != nullptr ? error : "");
    __atomic_store_n(&normal_state_, kJobDone, __ATOMIC_RELEASE);
}

// Makes this machine's key once the generator is seeded.
void make_identity() {
    devlink::KeyPair pair{};
    if (!::hombre::random::fill_seeded(pair.secret, kKeyBytes)) {
        return;
    }
    devlink::key_pair_from_secret(pair);
    u8 fp[devlink::kFingerprintBytes];
    devlink::fingerprint(pair.public_key, fp);
    bool made = false;
    if (net_stack_enter(nullptr)) {
        if (!settings_.has_key) {
            for (usize i = 0; i < kKeyBytes; ++i) {
                settings_.secret[i] = pair.secret[i];
            }
            settings_.has_key = true;
            identity_ = pair;
            for (usize i = 0; i < devlink::kFingerprintBytes; ++i) {
                identity_fp_[i] = fp[i];
            }
            have_identity_ = true;
            new_identity_ = true;
            mark_dirty();
            made = true;
        }
        net_stack_leave(nullptr);
    }
    crypto::secure_zero(&pair, sizeof pair);
    if (made) {
        Line line;
        serial::write(line.add("new identity ").fingerprint(fp).text());
        serial::write("\n");
    }
}

// False when the settings were to go to the boot volume and did not. Settings
// kept in memory only, without a boot volume, are not a failure.
bool save_settings(settings::Text& stored_text) {
    devlink::LinkSettings copy{};
    if (!net_stack_enter(nullptr)) {
        return true;
    }
    copy = settings_;
    net_stack_leave(nullptr);
    const bool stored = devlink::store_settings(copy, stored_text);
    crypto::secure_zero(&copy, sizeof copy);
    if (boot_store_state() != BootStoreState::Volume) {
        return true;
    }
    return stored && boot_store_save(stored_text);
}

}

void devlink_start(const BootInfo& info, PhysAllocator& pages, const devlink::LinkSettings& s) {
    pages_ = &pages;
    boot_info_ = &info;
    const u64 count = (sizeof(devlink::Session) + kPageBytes - 1) / kPageBytes;
    const u64 phys = pages.alloc_pages(count);
    if (phys == 0) {
        serial::write("devlink: no memory, the link stays off\n");
        return;
    }
    session_ = new (pages.to_ptr(phys)) devlink::Session(host_);
    // Without its pages the ring keeps nothing, and a run's output is lost.
    const u64 ring = pages.alloc_pages(kOutputBytes / kPageBytes);
    if (ring != 0) {
        output_.init(pages.to_ptr(ring), kOutputBytes);
    }
    settings_ = s;
    peers_changed_ = true;
    if (settings_.has_key) {
        for (usize i = 0; i < kKeyBytes; ++i) {
            identity_.secret[i] = settings_.secret[i];
        }
        devlink::key_pair_from_secret(identity_);
        devlink::fingerprint(identity_.public_key, identity_fp_);
        have_identity_ = true;
        Line line;
        serial::write(line.add("identity ").fingerprint(identity_fp_).text());
        serial::write("\n");
    }
    if (info.kernel_elf_phys != 0 && info.kernel_elf_bytes != 0 &&
        info.kernel_elf_bytes <= 0xFFFFFFFFu) {
        kernel_elf_ = reinterpret_cast<const u8*>(info.direct_map_base + info.kernel_elf_phys);
        kernel_bytes_ = static_cast<u32>(info.kernel_elf_bytes);
    }
}

void devlink_tick(u64 now_us) {
    if (session_ == nullptr) {
        return;
    }
    now_ms_ = now_us / 1000;
    want_.expire(now_ms_);
    publish_system_want();
    apply_requests(now_ms_);
    if (settings_.on && have_identity_ && listener_ == nullptr && now_ms_ >= bind_retry_ms_) {
        open_listener(now_ms_);
    }
    if (pairing_open_ && !pairing_taken_ && now_ms_ >= pairing_open_until_ms_) {
        pairing_open_ = false;
        Line line;
        tick_event(line.add("pairing closed"));
    }
    if (conn_ != nullptr) {
        serve(now_ms_);
    } else {
        pump_job(now_ms_);
        pump_disk(now_ms_);
        pump_input();
        pump_normal();
        pump_shot();
    }
    step_restart(now_ms_);
    publish();
}

void devlink_poll_normal(settings::Text& stored_text) {
    if (session_ == nullptr) {
        return;
    }
    step_crc();
    run_normal();
    if (!net_stack_enter(nullptr)) {
        return;
    }
    const bool want_key = settings_.on && !settings_.has_key;
    const bool want_transfer =
        settings_.on && __atomic_load_n(&transfer_, __ATOMIC_ACQUIRE) == nullptr;
    const bool want_shot = settings_.on;
    net_stack_leave(nullptr);
    if (want_key) {
        make_identity();
    }
    if (want_transfer) {
        make_transfer();
    }
    if (want_shot) {
        ensure_shot_buffer();
    }
    const u64 now_us = clock_us();
    if (save_retry_.due(now_us) &&
        __atomic_exchange_n(&settings_dirty_, false, __ATOMIC_ACQUIRE)) {
        const bool saved = save_settings(stored_text);
        if (!saved) {
            // A removed PC or a replaced key must reach the stick, or the
            // old line comes back at the next start.
            __atomic_store_n(&settings_dirty_, true, __ATOMIC_RELEASE);
            if (!save_retry_.failed()) {
                serial::write("devlink: settings not saved, trying again\n");
            }
        }
        save_retry_.result(saved, now_us);
        __atomic_store_n(&save_failed_, !saved, __ATOMIC_RELAXED);
    }
}

void devlink_failsafe_start() {
    __atomic_store_n(&stopped_, true, __ATOMIC_RELEASE);
}

void devlink_failsafe_poll() {
    if (session_ == nullptr) {
        return;
    }
    step_crc();
    run_normal();
}

void devlink_request(const MonitorRequest& request) {
    switch (request.op) {
    case MonitorOp::DevLinkSet:
        __atomic_store_n(&set_wanted_, request.slot != 0 ? kSwitchOn : kSwitchOff,
                         __ATOMIC_RELEASE);
        break;
    case MonitorOp::DevLinkPair:
        __atomic_store_n(&pair_wanted_, true, __ATOMIC_RELEASE);
        break;
    case MonitorOp::DevLinkAnswer:
        __atomic_store_n(&answer_wanted_, request.slot != 0 ? kAnswerYes : kAnswerNo,
                         __ATOMIC_RELEASE);
        break;
    case MonitorOp::DevLinkForget:
        if (request.slot < devlink::kMaxPeers) {
            __atomic_fetch_or(&forget_wanted_, 1u << request.slot, __ATOMIC_RELEASE);
        }
        break;
    default:
        break;
    }
}

void devlink_snapshot(devlink::DevLinkStatus& out) {
    out = status_;
}

void devlink_quiesce() {
    // The stack has stopped and its memory goes with this kernel, so the
    // connection and the listener are dropped without a word.
    quiescing_ = true;
    devlink_input_cancel();
    input_answer_pending_ = false;
    want_.clear();
    publish_system_want();
    conn_ = nullptr;
    listener_ = nullptr;
    rx_ = nullptr;
    close_log();
    if (session_ != nullptr) {
        session_->close(CloseReason::None);
    }
    crypto::secure_zero(&settings_, sizeof settings_);
    crypto::secure_zero(&identity_, sizeof identity_);
    have_identity_ = false;
}

void devlink_task_started() { __atomic_store_n(&task_running_, true, __ATOMIC_RELEASE); }

bool devlink_system_wanted() { return __atomic_load_n(&system_wanted_, __ATOMIC_ACQUIRE); }

bool devlink_take_job(DevLinkJob& out) {
    u32 expected = kJobPosted;
    if (!__atomic_compare_exchange_n(&job_state_, &expected, kJobTaken, false, __ATOMIC_ACQUIRE,
                                     __ATOMIC_RELAXED)) {
        return false;
    }
    out = job_;
    return true;
}

void devlink_job_done(bool ok, const char* error_text) {
    if (__atomic_load_n(&job_state_, __ATOMIC_RELAXED) != kJobTaken) {
        return;
    }
    job_ok_ = ok;
    copy_text(job_text_, ok || error_text == nullptr ? "" : error_text);
    __atomic_store_n(&job_state_, kJobDone, __ATOMIC_RELEASE);
}

void devlink_job_done_run(const DevLinkRunResult& result) {
    if (__atomic_load_n(&job_state_, __ATOMIC_RELAXED) != kJobTaken) {
        return;
    }
    job_run_ = result;
    job_run_.text[sizeof job_run_.text - 1] = '\0';
    __atomic_store_n(&job_state_, kJobDone, __ATOMIC_RELEASE);
}

bool devlink_take_disk_job(DevLinkDiskJob& out) {
    u32 expected = kJobPosted;
    if (!__atomic_compare_exchange_n(&disk_state_, &expected, kJobTaken, false, __ATOMIC_ACQUIRE,
                                     __ATOMIC_RELAXED)) {
        return false;
    }
    out = disk_job_;
    return true;
}

void devlink_disk_job_done(bool ok, const char* text) {
    if (__atomic_load_n(&disk_state_, __ATOMIC_RELAXED) != kJobTaken) {
        return;
    }
    disk_ok_ = ok;
    copy_text(disk_text_, text != nullptr ? text : "");
    __atomic_store_n(&disk_state_, kJobDone, __ATOMIC_RELEASE);
}

void devlink_disk_waits(const char* why) { __atomic_store_n(&disk_wait_, why, __ATOMIC_RELEASE); }

void devlink_archive_blocks(u8* const* blocks, u32 count, u32 block_bytes) {
    archive_blocks_ = blocks;
    archive_block_count_ = count;
    archive_block_bytes_ = block_bytes;
    __atomic_store_n(&archive_ready_, blocks != nullptr && count != 0, __ATOMIC_RELEASE);
}

void devlink_disk_mounted(const char* device, const char* volume, u32 files,
                          u32 damaged_after) {
    if (__atomic_load_n(&disk_state_, __ATOMIC_RELAXED) != kJobTaken) {
        return;
    }
    copy_text(disk_device_, device);
    copy_text(disk_volume_, volume);
    disk_files_ = files;
    disk_damaged_after_ = damaged_after;
    disk_ok_ = true;
    copy_text(disk_text_, "");
    __atomic_store_n(&disk_state_, kJobDone, __ATOMIC_RELEASE);
}

void devlink_disk_holds(const char* text) {
    if (text == nullptr) {
        __atomic_store_n(&disk_is_held_, false, __ATOMIC_RELEASE);
        return;
    }
    copy_text(disk_held_, text);
    __atomic_store_n(&disk_is_held_, true, __ATOMIC_RELEASE);
}

void devlink_output(const u8* data, u32 bytes) {
    if (data == nullptr || bytes == 0) {
        return;
    }
    const u64 saved = output_lock_.lock(this_cpu().cpu_id);
    output_.put(data, bytes);
    output_lock_.unlock(saved);
}

// Reads the display for a shot a tick posted, a slice at a time. The
// scan-out has no lock shared with what draws in it, so a moving screen can
// show rows from two frames in one picture, which is accepted; video memory
// is slow to read and write-combining, so a capture takes only kShotSliceUs
// of rows per timer tick. It runs here rather than in devlink_poll_normal
// because boot_disk_poll skips the poll while a task holds Forbid, which
// many demos do for their whole run. It never allocates, never waits and
// logs nothing; the tick logs the result.
void devlink_shot_tick() {
    u32 s = __atomic_load_n(&shot_state_, __ATOMIC_ACQUIRE);
    if (s != kShotPosted && s != kShotTaken) {
        return;
    }
    const ShotRun run;
    if (!run) {
        return;
    }
    // Another run may have finished the shot since the first look.
    s = __atomic_load_n(&shot_state_, __ATOMIC_ACQUIRE);
    if (s != kShotPosted && s != kShotTaken) {
        return;
    }
    if (s == kShotPosted) {
        u32 expected = kShotPosted;
        if (!__atomic_compare_exchange_n(&shot_state_, &expected, kShotTaken, false,
                                         __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
            return;
        }
        shot_begun_ = false;
        shot_tries_ = 0;
        shot_wait_ticks_ = 0;
        shot_started_us_ = clock_us();
    }
    if (!shot_begun_ && !begin_shot()) {
        return;
    }
    take_shot_slice();
}

void devlink_restart_tick() {
    const u32 wanted = __atomic_load_n(&restart_wanted_, __ATOMIC_ACQUIRE);
    if (wanted == kRestartNone) {
        return;
    }
    __atomic_store_n(&restart_wanted_, kRestartNone, __ATOMIC_RELAXED);
    monitor_log_flush();
    if (wanted == kRestartWarm) {
        serial::write_line_before_restart("devlink: restart");
        warm_boot_restart(&machine_reset_now);
    } else if (wanted == kRestartInto) {
        serial::write_line_before_restart("devlink: restart into the received kernel");
        warm_boot_restart_into(&machine_reset_now);
    }
    // A restart that could not be made resets the machine instead.
    machine_reset_now();
}

bool devlink_job_posted() { return __atomic_exchange_n(&wake_wanted_, false, __ATOMIC_ACQ_REL); }

bool devlink_break_wanted() {
    return __atomic_exchange_n(&break_wanted_, false, __ATOMIC_ACQ_REL);
}

}
