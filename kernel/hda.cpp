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

#include "hda.hpp"

#include "../common/hda_intel.hpp"
#include "../common/serial.hpp"
#include "../common/spin_lock.hpp"
#include "clock.hpp"
#include "hda_codec.hpp"
#include "pci.hpp"

namespace hombre {

namespace {

constexpr u8 kPciClassOffset = 0x08;
constexpr u8 kPciBar0Offset = 0x10;
constexpr u8 kPciTselOffset = 0x44;
constexpr u8 kPciCgctlOffset = 0x48;
constexpr u32 kPciTselMask = 0x7;
constexpr u32 kPciCgctlBackboneClockGate = 1u << 6;
constexpr u16 kIntelVendorId = 0x8086;
// Class 0x04 (multimedia) and subclass 0x03 (High Definition Audio), above
// the programming interface and the revision.
constexpr u32 kHdaClass = 0x0403;
constexpr u32 kClassShift = 16;

// Controller registers, at the start of BAR0. The stream descriptors
// follow at 0x80: input streams first, then output, then bidirectional.
constexpr u32 kGcap = 0x00;
constexpr u32 kGctl = 0x08;
constexpr u32 kStatests = 0x0E;
constexpr u32 kIntctl = 0x20;
constexpr u32 kCorbBase = 0x40;
constexpr u32 kCorbWp = 0x48;
constexpr u32 kCorbRp = 0x4A;
constexpr u32 kCorbCtl = 0x4C;
constexpr u32 kCorbSize = 0x4E;
constexpr u32 kRirbBase = 0x50;
constexpr u32 kRirbWp = 0x58;
constexpr u32 kRintCnt = 0x5A;
constexpr u32 kRirbCtl = 0x5C;
constexpr u32 kRirbSts = 0x5D;
constexpr u32 kRirbSize = 0x5E;
constexpr u32 kStreams = 0x80;
constexpr u32 kStreamBytes = 0x20;
// Covers the stream descriptors of the largest controller, 30 streams.
constexpr u32 kRegisterWindow = 0x1000;

constexpr u16 kGcap64Ok = 1u << 0;
constexpr u32 kGctlRunning = 1u << 0;
constexpr u16 kCorbRpReset = 1u << 15;
constexpr u16 kRirbWpReset = 1u << 15;
constexpr u8 kRirbResponseInterrupt = 1u << 0;
constexpr u8 kCorbRun = 1u << 1;
constexpr u8 kRirbDmaEnable = 1u << 1;
// RINTFL and RIRBOIS. RINTFL is set once RINTCNT responses have arrived, and
// a controller may hold back further commands until it is cleared, so it is
// cleared after every response.
constexpr u8 kRirbStatusClear = 0x05;
constexpr u32 kRirbUnsolicited = 1u << 4;
constexpr u16 kResponsesPerStatus = 1;

// Stream descriptor registers. CTL is three bytes; its third holds the
// stream tag in bits 7:4.
constexpr u32 kSdCtl = 0x00;
constexpr u32 kSdCtlTag = 0x02;
constexpr u32 kSdSts = 0x03;
constexpr u32 kSdLpib = 0x04;
constexpr u32 kSdCbl = 0x08;
constexpr u32 kSdLvi = 0x0C;
constexpr u32 kSdFifos = 0x10;
constexpr u32 kSdFmt = 0x12;
constexpr u32 kSdBdl = 0x18;
constexpr u8 kSdReset = 1u << 0;
constexpr u8 kSdRun = 1u << 1;
constexpr u8 kSdFifoError = 0x08;  // FIFOE
constexpr u8 kSdStatusClear = 0x1C;  // BCIS, FIFOE and DESE

constexpr u64 kResetTimeoutUs = 100000;
// The link is held in reset for at least four frames of 20.8 us.
constexpr u64 kLinkResetHoldUs = 100;
// Codecs ask for an address within 25 frames of the link leaving reset.
constexpr u64 kCodecWakeUs = 1000;
// Some controllers clear the CORB read pointer without ever showing the
// reset bit as set, so the wait for it is short and its outcome ignored.
constexpr u64 kPointerResetUs = 1000;
constexpr u64 kVerbTimeoutUs = 100000;
constexpr u64 kPowerSettleUs = 10000;
// The headphone jack is looked at about ten times a second.
constexpr u64 kSensePollUs = 100000;

// One page holds the CORB (up to 256 four-byte entries), the RIRB (up to 256
// eight-byte entries) and the buffer descriptor list, each 128-byte
// aligned. The sample ring follows in the pages after it.
constexpr u32 kPageBytes = 4096;
constexpr u32 kCorbOffset = 0;
constexpr u32 kRirbOffset = 1024;
constexpr u32 kBdlOffset = 3072;
constexpr u32 kSamplesOffset = kPageBytes;
constexpr u32 kBufferBytes = kHdaBufferFrames * kHdaFrameBytes;
constexpr u32 kRingBytes = kHdaRingFrames * kHdaFrameBytes;
constexpr u64 kDmaPages = 1 + kRingBytes / kPageBytes;
constexpr u64 kFourGiB = 1ull << 32;

struct BdlEntry {
    u64 address;
    u32 length;
    u32 flags;
};

static_assert(sizeof(BdlEntry) == 16);
static_assert(kBdlOffset + kHdaBuffers * sizeof(BdlEntry) <= kPageBytes);

struct Hda {
    PciAddress address{};
    volatile u8* regs = nullptr;
    volatile u8* stream = nullptr;
    u64 dma_phys = 0;
    u32* corb = nullptr;
    // Response and extended response, two dwords per entry.
    const volatile u32* rirb = nullptr;
    u32 corb_mask = 0;
    u32 rirb_mask = 0;
    u32 corb_wp = 0;
    u32 rirb_rp = 0;
    u32 codec = 0;
    u16 codec_mask = 0;
    // Set by the first verb that gets no response; later verbs are not sent.
    bool no_response = false;
    HdaCodecState codec_state{};
    i16* samples = nullptr;
    u32 write_frame = 0;
    u32 guard_frames = kHdaGuardMinFrames;
    u32 last_play = 0;
    bool have_play = false;
    HdaRunGate gate;
    u64 next_sense_us = 0;
    bool ready = false;
};

constinit Hda hda{};
// When hda_pump last ran, and whether hda_watch stopped the stream since.
constinit u64 last_pump_us = 0;
// When the last pump began, for the gap counters; the pump turn's.
constinit u64 started_us = 0;
constinit u32 stalled = 0;
constinit HdaPumpTurn pump_turn;
constinit HdaPumpTurn watch_turn;
// The pump turn the watch last found taken, and when it did; the watcher's.
constinit u64 watched_turn = 0;
constinit u64 watched_us = 0;
constinit HdaCounters counters{};
// The last raw LPIB read and when it last changed, for spotting a stall.
constinit u32 stall_lpib = 0;
constinit u64 stall_us = 0;
constinit bool stall_known = false;

void bump(u32& counter) {
    __atomic_fetch_add(&counter, 1u, __ATOMIC_RELAXED);
}

// Takes the pump turn if it is free and gives it back on every return.
struct PumpTurnGuard {
    const bool entered = pump_turn.enter(clock_us());

    ~PumpTurnGuard() {
        if (entered) {
            pump_turn.leave();
        }
    }
};

// Gives the watch turn back on every return after taking it.
struct WatchTurnGuard {
    const bool entered = watch_turn.enter();

    ~WatchTurnGuard() {
        if (entered) {
            watch_turn.leave();
        }
    }
};

// The command rings are shared by the setup, which waits for each answer in
// turn, and by the headphone poll, which must not wait. The poll takes the
// lock only if it is free.
constexpr u32 kVerbLockOwner = 0;
constinit SpinLock verb_lock;

// The command the poll has sent and not yet seen answered.
struct PendingVerb {
    bool pending = false;
    u32 encoded = 0;
};

constinit PendingVerb pending_verb;

// What the hardware report says about the codecs, read once the command
// rings run and kept apart from Hda so it survives a later setup failure.
constexpr u32 kMaxReportCodecs = 15;
constexpr u32 kMaxReportGroups = 16;
constexpr u32 kMaxReportPins = 64;

struct ReportPin {
    u8 node;
    u32 config;
};

struct ReportGroup {
    u8 node;
    u8 type;
    u8 pins_first;
    u8 pin_count;
};

struct ReportCodec {
    u8 address;
    u16 vendor;
    u16 device;
    u16 subsystem_vendor;
    u16 subsystem;
    u8 groups_first;
    u8 group_count;
};

constinit ReportCodec report_codecs[kMaxReportCodecs]{};
constinit ReportGroup report_groups[kMaxReportGroups]{};
constinit ReportPin report_pins[kMaxReportPins]{};
constinit u32 report_codec_count = 0;
constinit u32 report_group_count = 0;
constinit u32 report_pin_count = 0;

void cpu_pause() {
    asm volatile("pause");
}

// Orders memory writes the controller reads before the register write that
// tells it to read them.
void memory_fence() {
    asm volatile("mfence" : : : "memory");
}

template <typename T>
T read(const volatile u8* base, u32 offset) {
    return *reinterpret_cast<const volatile T*>(base + offset);
}

template <typename T>
void write(volatile u8* base, u32 offset, T value) {
    *reinterpret_cast<volatile T*>(base + offset) = value;
}

// Lower half first: a controller need not accept one 64-bit store.
void write_address(volatile u8* base, u32 offset, u64 phys) {
    write<u32>(base, offset, static_cast<u32>(phys));
    write<u32>(base, offset + 4, static_cast<u32>(phys >> 32));
}

template <typename T>
bool wait_for(const volatile u8* base, u32 offset, T mask, T value, u64 timeout_us) {
    const Deadline deadline = deadline_in_us(timeout_us);
    while ((read<T>(base, offset) & mask) != value) {
        if (expired(deadline)) {
            return false;
        }
        cpu_pause();
    }
    return true;
}

void log(const char* text) {
    serial::write("hda: ");
    serial::write(text);
    serial::write_char('\n');
}

// Puts the controller in reset, which stops all its DMA, and turns bus
// mastering off before the pages are given back.
bool fail(PhysAllocator& pages, const char* reason) {
    log(reason);
    if (hda.regs != nullptr) {
        write<u32>(hda.regs, kGctl, 0);
        const u32 command = pci_read32(hda.address, kPciCommandOffset) & 0xFFFFu;
        pci_write32(hda.address, kPciCommandOffset, command & ~kPciCommandBusMaster);
    }
    if (hda.dma_phys != 0) {
        pages.free_pages(hda.dma_phys, kDmaPages);
    }
    hda = Hda{};
    return false;
}

struct FindState {
    PciAddress address;
    bool found;
};

bool match_controller(void* ctx, PciAddress address, u16, u16) {
    if ((pci_read32(address, kPciClassOffset) >> kClassShift) != kHdaClass) {
        return false;
    }
    *static_cast<FindState*>(ctx) = FindState{address, true};
    return true;
}

constexpr u32 input_streams(u16 gcap) {
    return (gcap >> 8) & 0xFu;
}

constexpr u32 output_streams(u16 gcap) {
    return (gcap >> 12) & 0xFu;
}

constexpr u32 bidirectional_streams(u16 gcap) {
    return (gcap >> 3) & 0x1Fu;
}

// The DMA engines must be stopped before the link enters reset. Leaving
// reset writes GCTL whole, so unsolicited responses stay off.
bool reset_controller() {
    volatile u8* regs = hda.regs;
    const u16 gcap = read<u16>(regs, kGcap);
    const u32 streams = input_streams(gcap) + output_streams(gcap) + bidirectional_streams(gcap);
    write<u8>(regs, kCorbCtl, 0);
    write<u8>(regs, kRirbCtl, 0);
    for (u32 i = 0; i < streams; ++i) {
        const u32 control = kStreams + i * kStreamBytes + kSdCtl;
        write<u8>(regs, control, 0);
        if (!wait_for<u8>(regs, control, kSdRun, 0, kResetTimeoutUs)) {
            return false;
        }
    }
    if (!wait_for<u8>(regs, kCorbCtl, kCorbRun, 0, kResetTimeoutUs) ||
        !wait_for<u8>(regs, kRirbCtl, kRirbDmaEnable, 0, kResetTimeoutUs)) {
        return false;
    }
    const u32 ids = pci_read32(hda.address, 0);
    const bool gated = intel_hda_gates_backbone_clock(static_cast<u16>(ids),
                                                      static_cast<u16>(ids >> 16));
    const auto restore_gate = [&] {
        if (gated) {
            const u32 cgctl = pci_read32(hda.address, kPciCgctlOffset);
            pci_write32(hda.address, kPciCgctlOffset, cgctl | kPciCgctlBackboneClockGate);
        }
    };
    if (gated) {
        const u32 cgctl = pci_read32(hda.address, kPciCgctlOffset);
        pci_write32(hda.address, kPciCgctlOffset, cgctl & ~kPciCgctlBackboneClockGate);
        log("backbone clock gating off for reset");
    }
    write<u32>(regs, kGctl, 0);
    if (!wait_for<u32>(regs, kGctl, kGctlRunning, 0, kResetTimeoutUs)) {
        restore_gate();
        return false;
    }
    delay_us(kLinkResetHoldUs);
    write<u32>(regs, kGctl, kGctlRunning);
    if (!wait_for<u32>(regs, kGctl, kGctlRunning, kGctlRunning, kResetTimeoutUs)) {
        restore_gate();
        return false;
    }
    restore_gate();
    write<u32>(regs, kIntctl, 0);
    return true;
}

// Returns the STATESTS bits of the codecs that asked for an address, 0 when
// none did in time.
u16 wait_for_codecs() {
    delay_us(kCodecWakeUs);
    const Deadline deadline = deadline_in_us(kResetTimeoutUs);
    u16 codecs = read<u16>(hda.regs, kStatests) & 0x7FFFu;
    while (codecs == 0 && !expired(deadline)) {
        cpu_pause();
        codecs = read<u16>(hda.regs, kStatests) & 0x7FFFu;
    }
    return codecs;
}

bool start_command_rings(u8* dma) {
    volatile u8* regs = hda.regs;
    const HdaRingSize corb = hda_ring_size(read<u8>(regs, kCorbSize));
    const HdaRingSize rirb = hda_ring_size(read<u8>(regs, kRirbSize));
    write<u8>(regs, kCorbSize, static_cast<u8>((read<u8>(regs, kCorbSize) & ~3u) | corb.code));
    write<u8>(regs, kRirbSize, static_cast<u8>((read<u8>(regs, kRirbSize) & ~3u) | rirb.code));
    hda.corb = reinterpret_cast<u32*>(dma + kCorbOffset);
    hda.rirb = reinterpret_cast<const volatile u32*>(dma + kRirbOffset);
    hda.corb_mask = corb.entries - 1;
    hda.rirb_mask = rirb.entries - 1;

    write_address(regs, kCorbBase, hda.dma_phys + kCorbOffset);
    write<u16>(regs, kCorbRp, kCorbRpReset);
    wait_for<u16>(regs, kCorbRp, kCorbRpReset, kCorbRpReset, kPointerResetUs);
    write<u16>(regs, kCorbRp, 0);
    if (!wait_for<u16>(regs, kCorbRp, kCorbRpReset, 0, kResetTimeoutUs)) {
        return false;
    }
    write<u16>(regs, kCorbWp, 0);

    write_address(regs, kRirbBase, hda.dma_phys + kRirbOffset);
    write<u16>(regs, kRirbWp, kRirbWpReset);
    write<u16>(regs, kRintCnt, kResponsesPerStatus);

    write<u8>(regs, kCorbCtl, kCorbRun);
    // The response count interrupt flag must be on for the controller to
    // flag each batch of responses; clearing the flag lets it fetch more
    // commands. No interrupt is raised: INTCTL stays 0.
    write<u8>(regs, kRirbCtl, kRirbDmaEnable | kRirbResponseInterrupt);
    return wait_for<u8>(regs, kCorbCtl, kCorbRun, kCorbRun, kResetTimeoutUs) &&
           wait_for<u8>(regs, kRirbCtl, kRirbDmaEnable, kRirbDmaEnable, kResetTimeoutUs);
}

void send_to_corb(u32 encoded) {
    hda.corb_wp = (hda.corb_wp + 1) & hda.corb_mask;
    hda.corb[hda.corb_wp] = encoded;
    memory_fence();
    write<u16>(hda.regs, kCorbWp, static_cast<u16>(hda.corb_wp));
}

// Reads the answers in the RIRB, dropping unsolicited ones. True when the
// answer to `encoded` was among them.
bool take_response(u32 encoded, u32& response) {
    bool found = false;
    while (hda.rirb_rp != (read<u16>(hda.regs, kRirbWp) & hda.rirb_mask)) {
        hda.rirb_rp = (hda.rirb_rp + 1) & hda.rirb_mask;
        const u32 value = hda.rirb[2 * hda.rirb_rp];
        const u32 extended = hda.rirb[2 * hda.rirb_rp + 1];
        write<u8>(hda.regs, kRirbSts, kRirbStatusClear);
        if ((extended & kRirbUnsolicited) != 0) {
            continue;
        }
        if (pending_verb.pending) {
            if (pending_verb.encoded == encoded) {
                response = value;
                found = true;
            }
            pending_verb.pending = false;
        }
    }
    return found;
}

// Sends one command through the CORB and waits for its response in the
// RIRB, passing over unsolicited ones. A command that gets no response sets
// hda.no_response, after which no command is sent and every one returns 0,
// so a sequence of commands is checked once at its end.
u32 command(u32 encoded) {
    if (hda.no_response) {
        return 0;
    }
    verb_lock.lock(kVerbLockOwner);
    send_to_corb(encoded);
    const Deadline deadline = deadline_in_us(kVerbTimeoutUs);
    while (!expired(deadline)) {
        while (hda.rirb_rp != (read<u16>(hda.regs, kRirbWp) & hda.rirb_mask)) {
            hda.rirb_rp = (hda.rirb_rp + 1) & hda.rirb_mask;
            const u32 response = hda.rirb[2 * hda.rirb_rp];
            const u32 extended = hda.rirb[2 * hda.rirb_rp + 1];
            write<u8>(hda.regs, kRirbSts, kRirbStatusClear);
            if ((extended & kRirbUnsolicited) == 0) {
                verb_lock.unlock();
                return response;
            }
        }
        cpu_pause();
    }
    hda.no_response = true;
    verb_lock.unlock();
    return 0;
}

// Sends one command without waiting for its answer, which a later call
// collects. The timer interrupt calls this, so it never waits for the lock
// or the codec; an answer that belongs to another command is dropped.
u32 poll_command(u32 encoded) {
    if (hda.no_response) {
        return kHdaVerbPending;
    }
    if (!verb_lock.try_lock(kVerbLockOwner)) {
        return kHdaVerbPending;
    }
    u32 response = kHdaVerbPending;
    bool found = take_response(encoded, response);
    if (!found && !pending_verb.pending) {
        send_to_corb(encoded);
        pending_verb.pending = true;
        pending_verb.encoded = encoded;
        found = take_response(encoded, response);
    }
    verb_lock.unlock();
    return found ? response : kHdaVerbPending;
}

// The codec logic's one way to the codec. During setup it waits for each
// answer; once the stream runs it only leaves commands and collects answers
// as the poll finds them.
u32 send_verb(void*, u32 codec, u32 node, u32 verb, u32 payload) {
    if (codec != hda.codec) {
        hda.codec = codec;
        hda.no_response = false;
    }
    const u32 encoded = hda_encode_verb(codec, node, verb, payload);
    if (!hda.ready) {
        const u32 response = command(encoded);
        return hda.no_response ? kHdaVerbPending : response;
    }
    return poll_command(encoded);
}

HdaVerbs verbs() {
    return HdaVerbs{nullptr, &send_verb};
}

u32 verb(u32 node, u32 id, u32 payload) {
    return command(hda_verb(hda.codec, node, id, payload));
}

u32 parameter(u32 node, u32 id) {
    return verb(node, kHdaVerbGetParameter, id);
}

// The subordinate nodes of `node`, limited to the ids a command can name.
void subordinate_nodes(u32 node, u32& first, u32& end) {
    const u32 count = parameter(node, kHdaParamNodeCount);
    first = (count >> 16) & 0xFFu;
    const u32 last = first + (count & 0xFFu);
    end = last < kHdaMaxNodes ? last : kHdaMaxNodes;
}

// Reads one codec's ids, function groups and pins into the report arrays,
// asking each function group for its subordinate nodes. A codec that stops
// answering is kept as far as it got.
void capture_codec(u32 codec) {
    hda.codec = codec;
    hda.no_response = false;
    if (report_codec_count == kMaxReportCodecs) {
        return;
    }
    const u32 ids = parameter(0, kHdaParamVendorId);
    const u32 subsystem = parameter(0, kHdaParamSubsystemId);
    ReportCodec& report = report_codecs[report_codec_count++];
    report = ReportCodec{static_cast<u8>(codec), static_cast<u16>(ids >> 16),
                         static_cast<u16>(ids), static_cast<u16>(subsystem >> 16),
                         static_cast<u16>(subsystem), static_cast<u8>(report_group_count), 0};
    u32 first = 0;
    u32 end = 0;
    subordinate_nodes(0, first, end);
    for (u32 node = first; node < end && !hda.no_response; ++node) {
        const u32 type = parameter(node, kHdaParamFunctionType) & 0xFFu;
        if (hda.no_response || report_group_count == kMaxReportGroups) {
            break;
        }
        ReportGroup& group = report_groups[report_group_count++];
        group = ReportGroup{static_cast<u8>(node), static_cast<u8>(type),
                            static_cast<u8>(report_pin_count), 0};
        ++report.group_count;
        u32 widget_first = 0;
        u32 widget_end = 0;
        subordinate_nodes(node, widget_first, widget_end);
        for (u32 widget = widget_first; widget < widget_end && !hda.no_response; ++widget) {
            const u32 caps = parameter(widget, kHdaParamWidgetCaps);
            if (hda.no_response) {
                break;
            }
            if (hda_widget_type(caps) != kHdaWidgetPin || report_pin_count == kMaxReportPins) {
                continue;
            }
            const u32 config = verb(widget, kHdaVerbGetConfigDefault, 0);
            if (hda.no_response) {
                break;
            }
            report_pins[report_pin_count++] =
                ReportPin{static_cast<u8>(widget), config};
            ++group.pin_count;
        }
    }
}

void capture_codecs() {
    report_codec_count = 0;
    report_group_count = 0;
    report_pin_count = 0;
    for (u32 codec = 0; codec < kMaxReportCodecs; ++codec) {
        if ((hda.codec_mask & (1u << codec)) != 0) {
            capture_codec(codec);
        }
    }
    hda.no_response = false;
}

void log_codec(u32 vendor) {
    serial::write("hda: codec ");
    serial::write_dec(hda.codec_state.address);
    serial::write(" vendor 0x");
    serial::write_hex(vendor);
    serial::write_char('\n');
}

void log_path(const HdaPath& path, bool headphone) {
    serial::write(headphone ? "hda: headphone pin " : "hda: pin ");
    serial::write_dec(path.nodes[0]);
    serial::write(", converter ");
    serial::write_dec(hda_path_converter(path));
    serial::write(", path ");
    for (u32 k = 0; k < path.length; ++k) {
        serial::write(k == 0 ? "" : " > ");
        serial::write_dec(path.nodes[k]);
    }
    serial::write_char('\n');
}

// Resets the stream, points it at the ring through four buffer descriptors
// without completion interrupts and sets it running.
bool start_stream(u8* dma) {
    volatile u8* sd = hda.stream;
    write<u8>(sd, kSdCtl, kSdReset);
    if (!wait_for<u8>(sd, kSdCtl, kSdReset, kSdReset, kResetTimeoutUs)) {
        return false;
    }
    write<u8>(sd, kSdCtl, 0);
    if (!wait_for<u8>(sd, kSdCtl, kSdReset, 0, kResetTimeoutUs)) {
        return false;
    }
    write<u8>(sd, kSdSts, kSdStatusClear);

    BdlEntry* bdl = reinterpret_cast<BdlEntry*>(dma + kBdlOffset);
    for (u32 i = 0; i < kHdaBuffers; ++i) {
        bdl[i] = BdlEntry{hda.dma_phys + kSamplesOffset + i * kBufferBytes, kBufferBytes, 0};
    }
    write_address(sd, kSdBdl, hda.dma_phys + kBdlOffset);
    write<u32>(sd, kSdCbl, kRingBytes);
    write<u16>(sd, kSdLvi, kHdaBuffers - 1);
    write<u16>(sd, kSdFmt, kHdaStreamFormat);
    write<u8>(sd, kSdCtlTag, static_cast<u8>(kHdaStreamTag << 4));
    memory_fence();
    write<u8>(sd, kSdCtl, kSdRun);
    return true;
}

// Runs the stream again from silence. The ring counts as written the lead
// ahead of the play position, wherever the controller kept it, so the first
// pump renders no more than one that follows another: rendering the whole
// lead at once would take Paula past what its program has set up.
void restart_stream() {
    // The watch may have run into a pump that started the stream again, so it
    // is stopped here too. A stop is let finish before RUN is set again.
    write<u8>(hda.stream, kSdCtl, 0);
    wait_for<u8>(hda.stream, kSdCtl, kSdRun, 0, kResetTimeoutUs);
    __builtin_memset(hda.samples, 0, kRingBytes);
    memory_fence();
    write<u8>(hda.stream, kSdCtl, kSdRun);
}

}

bool hda_init(MmioMapper& mmio, PhysAllocator& pages) {
    hda = Hda{};
    pending_verb = PendingVerb{};
    if (!clock_init()) {
        return fail(pages, "no usable clock");
    }
    FindState found{{0, 0, 0}, false};
    pci_scan(&match_controller, &found);
    if (!found.found) {
        return fail(pages, "no controller");
    }
    hda.address = found.address;
    // ICH controllers route their DMA by TCSEL; the default class can starve
    // the stream.
    if (pci_read16(hda.address, kPciVendorOffset) == kIntelVendorId) {
        const u32 tsel = pci_read32(hda.address, kPciTselOffset);
        pci_write32(hda.address, kPciTselOffset, tsel & ~kPciTselMask);
    }

    const u32 bar_low = pci_read32(hda.address, kPciBar0Offset);
    const bool wide = (bar_low & 1u) == 0 && ((bar_low >> 1) & 3u) == 2;
    const PciBar bar = pci_decode_bar(
        bar_low, wide ? pci_read32(hda.address, static_cast<u8>(kPciBar0Offset + 4)) : 0);
    if (bar.is_io || bar.phys == 0) {
        return fail(pages, "controller has no memory BAR");
    }
    // The controller fetches commands and samples from memory, and is polled.
    const u32 pci_command = pci_read32(hda.address, kPciCommandOffset) & 0xFFFFu;
    pci_write32(hda.address, kPciCommandOffset,
                pci_command | kPciCommandMemorySpace | kPciCommandBusMaster |
                    kPciCommandInterruptDisable);
    hda.regs = static_cast<volatile u8*>(mmio.map(bar.phys, kRegisterWindow));
    if (hda.regs == nullptr) {
        return fail(pages, "cannot map controller registers");
    }

    if (!reset_controller()) {
        return fail(pages, "controller does not reset");
    }
    const u16 codecs = wait_for_codecs();
    if (codecs == 0) {
        return fail(pages, "no codec");
    }
    hda.codec_mask = codecs;
    const u16 gcap = read<u16>(hda.regs, kGcap);
    if (output_streams(gcap) == 0) {
        return fail(pages, "controller has no output stream");
    }
    hda.dma_phys = pages.alloc_pages(kDmaPages);
    if (hda.dma_phys == 0) {
        return fail(pages, "no memory for the rings");
    }
    if ((gcap & kGcap64Ok) == 0 && hda.dma_phys + kDmaPages * kPageBytes > kFourGiB) {
        return fail(pages, "controller needs memory below 4 GiB");
    }
    u8* dma = pages.to_ptr(hda.dma_phys);
    if (!start_command_rings(dma)) {
        return fail(pages, "command rings do not start");
    }
    capture_codecs();
    u32 codec = 0;
    u32 group = 0;
    if (!hda_find_audio_codec(verbs(), codecs, codec, group)) {
        return fail(pages, hda.no_response ? kHdaErrorNoResponse : kHdaErrorNoAudioGroup);
    }
    if (const char* error = hda_codec_begin(hda.codec_state, verbs(), codec, group)) {
        return fail(pages, error);
    }
    log_codec(hda.codec_state.vendor);
    delay_us(kPowerSettleUs);
    if (const char* error = hda_codec_setup(hda.codec_state, verbs())) {
        return fail(pages, hda.no_response ? kHdaErrorNoResponse : error);
    }
    if (hda.codec_state.has_speaker) {
        log_path(hda.codec_state.speaker, false);
    }
    if (hda.codec_state.has_headphone) {
        log_path(hda.codec_state.headphone, true);
    }
    hda.stream = hda.regs + kStreams + input_streams(gcap) * kStreamBytes;
    if (!start_stream(dma)) {
        return fail(pages, "output stream does not reset");
    }
    hda.guard_frames = hda_guard_frames(read<u16>(hda.stream, kSdFifos));
    char guard_line[32];
    detail::TextBuilder text(guard_line, sizeof guard_line);
    text.field("guard ", hda.guard_frames, " frames");
    log(guard_line);
    hda.samples = reinterpret_cast<i16*>(dma + kSamplesOffset);
    hda.gate.started(clock_us());
    hda.ready = true;
    log("output stream running");
    return true;
}

bool hda_ready() {
    return hda.ready;
}

bool hda_stream_running() {
    return hda.ready && hda.gate.running();
}

bool hda_quiesce() {
    hda.ready = false;
    volatile u8* regs = hda.regs;
    if (regs == nullptr) {
        return true;
    }
    const u16 gcap = read<u16>(regs, kGcap);
    const u32 streams = input_streams(gcap) + output_streams(gcap) + bidirectional_streams(gcap);
    write<u8>(regs, kCorbCtl, 0);
    write<u8>(regs, kRirbCtl, 0);
    for (u32 i = 0; i < streams; ++i) {
        const u32 control = kStreams + i * kStreamBytes + kSdCtl;
        write<u8>(regs, control, 0);
        wait_for<u8>(regs, control, kSdRun, 0, kResetTimeoutUs);
    }
    wait_for<u8>(regs, kCorbCtl, kCorbRun, 0, kResetTimeoutUs);
    wait_for<u8>(regs, kRirbCtl, kRirbDmaEnable, 0, kResetTimeoutUs);
    // Reset stops whatever DMA is left; it stays asserted.
    write<u32>(regs, kGctl, 0);
    return wait_for<u32>(regs, kGctl, kGctlRunning, 0, kResetTimeoutUs);
}

void hda_pump(u32 (*fill)(void* ctx, i16* out, u32 frames), void* ctx, bool sound,
              void (*resync)(void* ctx)) {
    if (!hda.ready) {
        return;
    }
    const PumpTurnGuard turn;
    if (!turn.entered) {
        return;
    }
    const u64 now = clock_us();
    const u64 previous_pump_us = started_us;
    started_us = now;
    if (previous_pump_us != 0 && now > previous_pump_us) {
        const u64 gap = now - previous_pump_us;
        if (gap > __atomic_load_n(&counters.max_gap_us, __ATOMIC_RELAXED)) {
            __atomic_store_n(&counters.max_gap_us, static_cast<u32>(gap), __ATOMIC_RELAXED);
        }
        if (gap > 16000) {
            bump(counters.late_16);
        }
        if (gap > 21333) {
            bump(counters.late_21);
        }
        if (gap > 42667) {
            bump(counters.late_42);
        }
    }
    if (hda.codec_state.headphone_sense && now >= hda.next_sense_us) {
        hda.next_sense_us = now + kSensePollUs;
        if (hda_codec_poll_sense(hda.codec_state, verbs())) {
            log(hda.codec_state.headphones ? "headphones plugged, speaker off"
                                           : "headphones removed, speaker on");
        }
    }
    __atomic_store_n(&last_pump_us, now, __ATOMIC_RELAXED);
    // A stream hda_watch stopped runs again from silence, as a new one.
    const bool resumed = __atomic_exchange_n(&stalled, 0u, __ATOMIC_ACQ_REL) != 0;
    if (resumed) {
        bump(counters.watch_restarts);
        stall_known = false;
    }
    HdaRunGate::Action action = hda.gate.pump(now, sound);
    if (resumed && action == HdaRunGate::Action::Keep && hda.gate.running()) {
        action = HdaRunGate::Action::Start;
    }
    if (action == HdaRunGate::Action::Stop) {
        // The ring holds silence by now: the stream stops without a click.
        write<u8>(hda.stream, kSdCtl, 0);
        stall_known = false;
        hda.have_play = false;
        return;
    }
    if (action == HdaRunGate::Action::Start) {
        stall_known = false;
        restart_stream();
    }
    if (!hda.gate.running()) {
        return;
    }
    if ((read<u8>(hda.stream, kSdSts) & kSdFifoError) != 0) {
        bump(counters.fifo_errors);
        write<u8>(hda.stream, kSdSts, kSdFifoError);
    }
    const u32 lpib = read<u32>(hda.stream, kSdLpib);
    // The ring is filled from where the stream plays now. A register access
    // that had to wait would otherwise leave the pump that made it looking
    // late as soon as it ends, and its own tick would stop the stream.
    __atomic_store_n(&last_pump_us, clock_us(), __ATOMIC_RELAXED);
    if (stall_known && lpib == stall_lpib && now - stall_us > 10000) {
        bump(counters.lpib_stalls);
        stall_us = now;
    } else if (!stall_known || lpib != stall_lpib) {
        stall_lpib = lpib;
        stall_us = now;
        stall_known = true;
    }
    const u32 play = lpib / kHdaFrameBytes % kHdaRingFrames;
    if (action == HdaRunGate::Action::Start) {
        hda.have_play = false;
    }
    if (hda.have_play) {
        const bool whole = previous_pump_us != 0 && now - previous_pump_us >= kHdaRingUs;
        hda_clear_played(hda.samples, hda.last_play, play, whole);
        if (whole) {
            // The play position went round at least once: nothing written
            // is left to continue from.
            hda.write_frame = play;
        }
    }
    hda.last_play = play;
    hda.have_play = true;
    if (action == HdaRunGate::Action::Start) {
        // Where a stream runs on from is known only once it runs.
        hda.write_frame = (play + kHdaLeadFrames) % kHdaRingFrames;
    }
    const HdaSpan span = hda_fill_span(play, hda.write_frame, hda.guard_frames);
    if (span.restarted) {
        bump(counters.fill_resets);
    }
    if (resync != nullptr && (action == HdaRunGate::Action::Start || span.restarted)) {
        resync(ctx);
    }
    u32 at = span.start;
    for (u32 left = span.frames; left != 0;) {
        const u32 piece = left < kHdaRingFrames - at ? left : kHdaRingFrames - at;
        i16* out = hda.samples + at * kHdaChannels;
        const u32 filled = fill(ctx, out, piece);
        for (u32 i = (filled < piece ? filled : piece) * kHdaChannels; i < piece * kHdaChannels;
             ++i) {
            out[i] = 0;
        }
        at = (at + piece) % kHdaRingFrames;
        left -= piece;
    }
    if (span.restarted && span.frames != 0) {
        hda_fade_in(hda.samples, span.start, span.frames, kHdaFadeFrames);
    }
    // The next pump overwrites this tail; it plays only if that pump is late.
    hda_fade_tail(hda.samples, at, kHdaFadeFrames);
    // Drains the CPU's store buffer so the controller's next fetch sees the
    // new frames.
    memory_fence();
    hda.write_frame = at;
}

HdaCounters hda_take_counters() {
    return HdaCounters{__atomic_load_n(&counters.late_16, __ATOMIC_RELAXED),
                       __atomic_load_n(&counters.late_21, __ATOMIC_RELAXED),
                       __atomic_load_n(&counters.late_42, __ATOMIC_RELAXED),
                       __atomic_exchange_n(&counters.max_gap_us, 0u, __ATOMIC_RELAXED),
                       __atomic_load_n(&counters.fill_resets, __ATOMIC_RELAXED),
                       __atomic_load_n(&counters.watch_stops, __ATOMIC_RELAXED),
                       __atomic_load_n(&counters.watch_restarts, __ATOMIC_RELAXED),
                       __atomic_load_n(&counters.lpib_stalls, __ATOMIC_RELAXED),
                       __atomic_load_n(&counters.fifo_errors, __ATOMIC_RELAXED)};
}

u64 hda_last_pump_us() {
    return __atomic_load_n(&last_pump_us, __ATOMIC_RELAXED);
}

void hda_watch(u64 now_us) {
    if (!hda.ready || !hda.gate.running() || __atomic_load_n(&stalled, __ATOMIC_ACQUIRE) != 0) {
        return;
    }
    const u64 pumped = __atomic_load_n(&last_pump_us, __ATOMIC_RELAXED);
    if (!hda_watch_due(now_us, pumped)) {
        return;
    }
    // Ticks of two processors can watch one stall, so one watcher at a time
    // rechecks and stops, with the pump turn to keep a pump from restarting
    // the stream meanwhile. A pump under way is left to finish, unless it is
    // stuck: the processors of a stalled machine tick again all at once.
    const WatchTurnGuard watch;
    if (!watch.entered) {
        return;
    }
    const PumpTurnGuard turn;
    if (!turn.entered) {
        const u64 since = pump_turn.since();
        if (since != watched_turn) {
            watched_turn = since;
            watched_us = now_us;
        }
        if (!hda_pump_stuck(now_us, watched_us)) {
            return;
        }
    }
    if (__atomic_load_n(&stalled, __ATOMIC_ACQUIRE) != 0 ||
        !hda_watch_due(now_us, __atomic_load_n(&last_pump_us, __ATOMIC_RELAXED))) {
        return;
    }
    write<u8>(hda.stream, kSdCtl, 0);
    bump(counters.watch_stops);
    __atomic_store_n(&stalled, 1u, __ATOMIC_RELEASE);
}

void hda_silence() {
    if (hda.stream != nullptr) {
        write<u8>(hda.stream, kSdCtl, 0);
    }
}

void hda_log_codecs() {
    for (u32 c = 0; c < report_codec_count; ++c) {
        const ReportCodec& codec = report_codecs[c];
        serial::write("hda: codec ");
        serial::write_dec(codec.address);
        serial::write(" vendor 0x");
        serial::write_hex(codec.vendor);
        serial::write(" device 0x");
        serial::write_hex(codec.device);
        serial::write(" subsys 0x");
        serial::write_hex(codec.subsystem_vendor);
        serial::write_char(':');
        serial::write_hex(codec.subsystem);
        serial::write_char('\n');
        for (u32 g = 0; g < codec.group_count; ++g) {
            const ReportGroup& group = report_groups[codec.groups_first + g];
            serial::write("hda: codec ");
            serial::write_dec(codec.address);
            serial::write(" fg 0x");
            serial::write_hex(group.node);
            serial::write(" type ");
            serial::write_dec(group.type);
            serial::write(" pins");
            if (group.pin_count == 0) {
                serial::write(" none");
            }
            for (u32 p = 0; p < group.pin_count; ++p) {
                const ReportPin& pin = report_pins[group.pins_first + p];
                serial::write(" 0x");
                serial::write_hex(pin.node);
                serial::write_char(':');
                serial::write("0x");
                serial::write_hex(pin.config);
            }
            serial::write_char('\n');
        }
    }
}

}
