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

#include "amiga_hardware.hpp"


namespace hombre {

namespace {

constexpr u32 kCustomStart = 0xDFF000;
constexpr u32 kCustomEnd = 0xE00000;

// The port A inputs the board pulls up: CIA-A has bits 2 to 7 high and CIA-B
// has bits 0 to 5 high. CIA-A's time of day counts frames, CIA-B's lines.
constexpr u8 kCiaAInputMask = 0xFC;
constexpr u8 kCiaAInputLevels = 0xFC;
constexpr u8 kCiaBInputMask = 0x3F;
constexpr u8 kCiaBInputLevels = 0x3F;
// CIA-A port A bit 6, /FIR0: low while the left button is held. Bit 7 is
// /FIR1, the fire button of the joystick in port 2.
constexpr u8 kLeftButton = 0x40;
constexpr u8 kFireButton = 0x80;
// The mouse's buttons as mouse_buttons_ holds them.
constexpr u8 kMouseLeft = 0x01;
constexpr u8 kMouseRight = 0x02;
constexpr u8 kStickDirections =
    static_cast<u8>(kStickUp | kStickDown | kStickLeft | kStickRight);

// Writes bits under mask into reg, keeping the others as they are.
void update_bits(Relaxed<u8>& reg, u8 mask, u8 bits) {
    u8 held = reg.load();
    while (!reg.compare_exchange(held, static_cast<u8>((held & ~mask) | (bits & mask)))) {
    }
}

// The byte the keyboard's serial line leaves in SDR: the raw code rotated
// left one place and inverted, as the CIA shifts it in.
u8 keyboard_serial_byte(u8 code) {
    return static_cast<u8>(~((code << 1) | (code >> 7)));
}

bool is_cia(u32 addr) {
    return addr >= kHardwareStart && addr < kCiaEnd;
}

// The input levels of CIA-A's port A that the floppy drive's status drives.
constexpr u8 kFloppyInputs = 0x3C;

bool is_custom(u32 addr) {
    return addr >= kCustomStart && addr < kCustomEnd;
}

// The register number is in address bits 8 to 11. CIA-A answers odd bytes
// with bit 12 clear and CIA-B even bytes with bit 13 clear, so a big-endian
// word carries CIA-B in its high byte and CIA-A in its low one.
u32 cia_register(u32 addr) {
    return (addr >> 8) & Cia::kRegisterMask;
}

u32 custom_register(u32 addr) {
    return addr & CustomChips::kRegisterMask;
}

bool selects_cia_a(u32 addr) {
    return (addr & 1) != 0 && (addr & 0x1000) == 0;
}

bool selects_cia_b(u32 addr) {
    return (addr & 1) == 0 && (addr & 0x2000) == 0;
}

}

void AmigaHardware::init(const VideoTiming& timing, ClockFn clock, void* ctx) {
    timing_ = &timing;
    clock_ = clock;
    clock_ctx_ = ctx;
    rom_ = nullptr;
    change_ = nullptr;
    change_ctx_ = nullptr;
    chip_input_.store(0);
    keyboard_stick_.store(0);
    mouse_buttons_.store(0);
    for (Relaxed<u8>& stick : link_stick_) {
        stick.store(0);
    }
    joystick_read_.store(0);
    set_beam_lag_us(0);
    custom_.reset(timing.standard());
    custom_.paula().set_clock(clock, ctx);
    cia_a_.reset(kCiaAInputMask, kCiaAInputLevels);
    cia_b_.reset(kCiaBInputMask, kCiaBInputLevels);
    // Kickstart leaves port B driven with every line high: no drive selected,
    // the motor off, /STEP high and side 0, so a loader's first step falls.
    cia_b_.write(Cia::DDRB, 0xFF, 0);
    cia_b_.write(Cia::PRB, 0xFF, 0);
}

// The time is taken before the timing is read, as VideoTiming asks.
VideoNow AmigaHardware::sample() {
    return timing_->at(clock_(clock_ctx_));
}

VideoNow AmigaHardware::beam_sample(const VideoNow& video) const {
    const u64 lag = beam_lag_us();
    return lag == 0 || lag > video.now_us ? video : timing_->at(video.now_us - lag);
}

u64 AmigaHardware::steady_while_keep(u32 addr, u32 bytes, bool (*keep)(const void*, u32),
                                     const void* ctx, u32 bits) {
    const VideoNow video = sample();
    // A byte of a word read, as read_byte picks it.
    const auto part = [bytes, addr](u32 value) {
        return bytes == 2 ? value : (addr & 1) != 0 ? value & 0xFF : value >> 8;
    };
    // A source a loop waits for, and when it comes due.
    struct Due {
        u16 bit;
        u64 at;
    };
    const auto sort_due = [](Due* due, u32 count) {
        for (u32 i = 1; i < count; ++i) {
            for (u32 j = i; j > 0 && due[j].at < due[j - 1].at; --j) {
                const Due swap = due[j];
                due[j] = due[j - 1];
                due[j - 1] = swap;
            }
        }
    };
    // Whether a subset of bits due at or before one of them ends the wait.
    const auto first_failing = [keep, ctx, &part](u32 v, Due* due, u32 count) -> u64 {
        for (u32 i = 0; i < count; ++i) {
            u16 bits = 0;
            for (u32 j = 0; j <= i; ++j) {
                bits |= due[j].bit;
            }
            for (u16 subset = bits;; subset = static_cast<u16>((subset - 1) & bits)) {
                if ((subset & due[i].bit) != 0 && !keep(ctx, part(v | subset))) {
                    return due[i].at;
                }
                if (subset == 0) {
                    break;
                }
            }
        }
        return ~0ull;
    };

    if (bytes == 1 && is_cia(addr)) {
        if (selects_cia_a(addr)) {
            const u32 reg = cia_register(addr);
            if (reg == Cia::PRA) {
                cia_a_.set_inputs(custom_.floppies().status(), kFloppyInputs);
                const u32 v = cia_a_.read(Cia::PRA, video.frames, video.eclocks);
                // Bits 2 to 5 are the floppy's lines, which may change at any
                // time: only a read that keeps waiting whichever way they are
                // can halt.
                for (u32 floppy = 0; floppy < 16; ++floppy) {
                    if (!keep(ctx, (v & ~0x3Cu) | (floppy << 2))) {
                        return 0;
                    }
                }
                return ~0ull;
            }
            if (reg == Cia::ICR) {
                return steady_icr(cia_a_, video, keep, ctx);
            }
        } else if (selects_cia_b(addr) && cia_register(addr) == Cia::ICR) {
            return steady_icr(cia_b_, video, keep, ctx);
        }
        return 0;
    }
    if (!is_custom(addr)) {
        return 0;
    }
    const u32 reg = custom_register(addr);
    if (reg == CustomChips::INTREQR && (bytes == 1 || bytes == 2)) {
        const u32 v = read_custom(CustomChips::INTREQR, video);
        if (!keep(ctx, part(v))) {
            return 0;
        }
        // A DSKLEN write sets DSKSYNC without telling the hook: a wait that
        // depends on it cannot halt.
        if ((v & CustomChips::kDiskSyncInterrupt) == 0 &&
            !keep(ctx, part(v | CustomChips::kDiskSyncInterrupt))) {
            return 0;
        }
        Due due[5 + Paula::kChannels];
        u32 count = 0;
        const auto add = [&](u16 bit, u64 when) {
            if ((v & bit) == 0 && when != ~0ull) {
                due[count++] = Due{bit, when};
            }
        };
        add(CustomChips::kVerticalBlank, timing_->next_frame_us(video.now_us));
        const u64 ports = cia_a_.request_due();
        if (ports != Cia::kNever) {
            add(CustomChips::kPortsInterrupt, timing_->us_at_eclock(ports));
        }
        const u64 external = cia_b_.request_due();
        if (external != Cia::kNever) {
            add(CustomChips::kExternalInterrupt, timing_->us_at_eclock(external));
        }
        add(CustomChips::kDiskBlockInterrupt, custom_.disk_dma_end_us());
        add(CustomChips::kBlitterInterrupt, custom_.blit_request_us());
        for (u32 channel = 0; channel < Paula::kChannels; ++channel) {
            add(static_cast<u16>(Paula::kFirstRequest << channel),
                custom_.paula().request_due_us(channel));
        }
        sort_due(due, count);
        return first_failing(v, due, count);
    }
    if (reg == CustomChips::DMACONR && (bytes == 1 || bytes == 2)) {
        const u32 v = read_custom(CustomChips::DMACONR, video);
        if (!keep(ctx, part(v))) {
            return 0;
        }
        const u64 end = custom_.blit_end_us();
        if (video.now_us < end) {
            const u32 neither = v & ~(static_cast<u32>(CustomChips::kBlitterBusy) |
                                      static_cast<u32>(CustomChips::kBlitterZero));
            if (!keep(ctx, part(neither)) ||
                !keep(ctx, part(neither | CustomChips::kBlitterZero))) {
                return end;
            }
        }
        return ~0ull;
    }
    // A read of CLXDAT clears it and has the collisions looked for: a loop
    // that polls it is never steady.
    if (reg == CustomChips::CLXDAT) {
        return 0;
    }
    if (reg == CustomChips::JOY0DAT || reg == CustomChips::JOY1DAT ||
        reg == CustomChips::POTGOR) {
        if (bytes != 1 && bytes != 2) {
            return 0;
        }
        // With the chips' input off the counters may start showing what they
        // held when the gate opens, which tells the hook nothing.
        if (chip_input_.load() == 0 &&
            (reg == CustomChips::JOY0DAT || reg == CustomChips::JOY1DAT)) {
            return 0;
        }
        return keep(ctx, part(read_custom(reg, video))) ? ~0ull : 0;
    }
    // The beam: VPOSR, its bytes, VHPOSR, its bytes, and the long at VPOSR,
    // looked at from where the beam the processor reads is. Its moments
    // are on the clock all the same: at adds to the clock's now.
    return steady_beam(addr, bytes, beam_sample(video), video.now_us, keep, ctx, bits);
}

u64 AmigaHardware::steady_beam(u32 addr, u32 bytes, const VideoNow& video, u64 now_us,
                               bool (*keep)(const void*, u32), const void* ctx, u32 bits) {
    // The moment an answer at us from now is, or 0/~0 as they are.
    const auto at = [now_us](u64 us) { return us == 0 || us == ~0ull ? us : now_us + us; };
    const u32 lines = timing_of(video.standard).lines_per_frame;
    const u32 agnus = static_cast<u32>(custom_.agnus_id(video.standard)) << 8;
    const auto vposr_at = [agnus](u32 line, u32) {
        return u32{CustomChips::kLongFrame} | agnus | ((line >> 8) & 1u);
    };
    const auto vhposr_at = [](u32 line, u32 hpos) {
        return ((line & 0xFF) << 8) | (hpos & 0xFF);
    };
    const auto keep_value = [keep, ctx](u32 value) { return keep(ctx, value); };
    if (addr == kCustomStart + CustomChips::VPOSR) {
        if (bytes == 1) {
            return at(us_until_beam_not_kept(
                video, 2 * lines, false,
                [&](u32 line, u32 hpos) { return vposr_at(line, hpos) >> 8; }, keep_value));
        }
        if (bytes == 2) {
            return at(us_until_beam_not_kept(video, 2 * lines, false, vposr_at, keep_value));
        }
        if (bytes == 4) {
            return at(us_until_beam_not_kept(
                video, beam_lines_to_look(video.standard, bits), true,
                [&](u32 line, u32 hpos) {
                    return vposr_at(line, hpos) << 16 | vhposr_at(line, hpos);
                },
                keep_value, bits));
        }
        return 0;
    }
    if (addr == kCustomStart + CustomChips::VPOSR + 1 && bytes == 1) {
        return at(us_until_beam_not_kept(
            video, 2 * lines, false,
            [&](u32 line, u32 hpos) { return vposr_at(line, hpos) & 0xFF; }, keep_value));
    }
    if (addr == kCustomStart + CustomChips::VHPOSR) {
        if (bytes == 1) {
            u32 keeps[8]{};
            for (u32 v = 0; v < 256; ++v) {
                if (keep(ctx, v)) {
                    keeps[v / 32] |= 1u << (v % 32);
                }
            }
            return at(us_until_line_not_kept(video, keeps));
        }
        if (bytes == 2) {
            return at(us_until_beam_not_kept(video, beam_lines_to_look(video.standard, bits),
                                             true, vhposr_at, keep_value, bits));
        }
        return 0;
    }
    if (addr == kCustomStart + CustomChips::VHPOSR + 1 && bytes == 1) {
        return at(us_until_beam_not_kept(
            video, beam_lines_to_look(video.standard, bits), true,
            [&](u32 line, u32 hpos) { return vhposr_at(line, hpos) & 0xFF; }, keep_value,
            bits));
    }
    return 0;
}

u64 AmigaHardware::steady_icr(Cia& cia, const VideoNow& video, bool (*keep)(const void*, u32),
                              const void* ctx) {
    const u8 v = cia.peek_icr(video.eclocks);
    const u8 mask = cia.icr_mask();
    // IR follows the sources and the mask.
    const auto with_ir = [mask](u32 value) {
        const u32 sources = value & static_cast<u32>(~Cia::kIcrIr);
        return sources | ((sources & mask) != 0 ? Cia::kIcrIr : 0);
    };
    if (!keep(ctx, with_ir(v))) {
        return 0;
    }
    // The alarm can match at any time, and nothing predicts it.
    if ((v & Cia::kIcrAlarm) == 0 && !keep(ctx, with_ir(v | Cia::kIcrAlarm))) {
        return 0;
    }
    struct Due {
        u16 bit;
        u64 at;
    };
    Due due[3];
    u32 count = 0;
    const auto add = [&](u8 bit, u64 at) {
        if ((v & bit) == 0 && at != Cia::kNever) {
            due[count++] = Due{bit, timing_->us_at_eclock(at)};
        }
    };
    add(Cia::kIcrTimerA, cia.underflow_due(Cia::kIcrTimerA));
    add(Cia::kIcrTimerB, cia.underflow_due(Cia::kIcrTimerB));
    add(Cia::kIcrFlag, cia.flag_due());
    for (u32 i = 1; i < count; ++i) {
        for (u32 j = i; j > 0 && due[j].at < due[j - 1].at; --j) {
            const Due swap = due[j];
            due[j] = due[j - 1];
            due[j - 1] = swap;
        }
    }
    for (u32 i = 0; i < count; ++i) {
        u16 bits = 0;
        for (u32 j = 0; j <= i; ++j) {
            bits = static_cast<u16>(bits | due[j].bit);
        }
        for (u16 subset = bits;; subset = static_cast<u16>((subset - 1) & bits)) {
            if ((subset & due[i].bit) != 0 && !keep(ctx, with_ir(v | subset))) {
                return due[i].at;
            }
            if (subset == 0) {
                break;
            }
        }
    }
    return ~0ull;
}

u32 AmigaHardware::read(u32 addr, u32 size) {
    return read_at(addr, size, clock_(clock_ctx_));
}

u32 AmigaHardware::read_at(u32 addr, u32 size, u64 now_us) {
    VideoNow video = timing_->at(now_us);
    if (addr < kCustomStart + CustomChips::VHPOSR + 2 &&
        addr + size > kCustomStart + CustomChips::VPOSR) {
        video = beam_sample(video);
    }
    if (size == 4) {
        return (read_word(addr, video) << 16) | read_word(addr + 2, video);
    }
    if (size == 2) {
        return read_word(addr, video);
    }
    return read_byte(addr, video);
}

void AmigaHardware::write(u32 addr, u32 size, u32 value) {
    const VideoNow video = sample();
    if (size == 4) {
        write_word(addr, static_cast<u16>(value >> 16), video);
        write_word(addr + 2, static_cast<u16>(value & 0xFFFF), video);
        return;
    }
    if (size == 2) {
        write_word(addr, static_cast<u16>(value & 0xFFFF), video);
        return;
    }
    write_byte(addr, static_cast<u8>(value & 0xFF), video);
}

void AmigaHardware::set_change_hook(ChangeFn fn, void* ctx) {
    change_ = fn;
    change_ctx_ = ctx;
    custom_.set_change_hook(fn, ctx);
}

void AmigaHardware::set_chip_memory(u8* base, u32 size) {
    custom_.set_chip_memory(base, size);
}

void AmigaHardware::set_floppy_writable(u32 drive, u8* image) {
    custom_.floppies().set_writable(drive, image);
}

void AmigaHardware::set_floppy_written_hook(FloppyWritten hook, void* ctx) {
    custom_.floppies().set_written_hook(hook, ctx);
}

void AmigaHardware::set_floppy_image(u32 drive, const u8* image, u32 bytes) {
    custom_.floppies().set_image(drive, image, bytes);
    follow_index(sample());
    changed();
}

void AmigaHardware::set_floppy_turbo(bool turbo) {
    custom_.set_floppy_turbo(turbo);
    follow_index(sample());
    changed();
}

// The selected drive's index pulses reach CIA-B's FLAG input while it
// turns a disk, one at every whole revolution of the E clock count.
void AmigaHardware::follow_index(const VideoNow& video) {
    if (!custom_.floppies().spinning()) {
        cia_b_.set_flag_pulses(video.eclocks, Cia::kNever, 0);
        return;
    }
    const u64 revolution = custom_.floppy_revolution(video.standard);
    cia_b_.set_flag_pulses(video.eclocks, (video.eclocks / revolution + 1) * revolution,
                           revolution);
}

void AmigaHardware::set_left_button(bool pressed) {
    update_bits(mouse_buttons_, kMouseLeft, pressed ? kMouseLeft : 0);
    apply_ports();
}

void AmigaHardware::set_right_button(bool pressed) {
    update_bits(mouse_buttons_, kMouseRight, pressed ? kMouseRight : 0);
    apply_ports();
}

void AmigaHardware::set_chip_input(bool enabled) {
    chip_input_.store(enabled ? 1 : 0);
    if (!enabled) {
        joystick_read_.store(0);
    }
}

void AmigaHardware::keyboard_key(u8 code) {
    if (chip_input_.load() != 0) {
        cia_a_.serial_input(keyboard_serial_byte(code));
        changed();
    }
}

void AmigaHardware::move_mouse(i32 dx, i32 dy) {
    if (chip_input_.load() != 0 && custom_.move_mouse(dx, dy)) {
        changed();
    }
}

void AmigaHardware::set_joystick(bool up, bool down, bool left, bool right) {
    if (chip_input_.load() == 0) {
        return;
    }
    const u8 directions = static_cast<u8>((up ? kStickUp : 0) | (down ? kStickDown : 0) |
                                          (left ? kStickLeft : 0) | (right ? kStickRight : 0));
    update_bits(keyboard_stick_, kStickDirections, directions);
    apply_ports();
}

void AmigaHardware::set_joystick_fire(bool pressed) {
    if (chip_input_.load() == 0) {
        return;
    }
    update_bits(keyboard_stick_, kStickFire, pressed ? kStickFire : 0);
    apply_ports();
}

void AmigaHardware::set_link_stick(u32 port, u8 bits) {
    if (port != 1 && port != 2) {
        return;
    }
    link_stick_[port - 1].store(bits);
    apply_ports();
}

void AmigaHardware::apply_ports() {
    const bool enabled = chip_input_.load() != 0;
    const u8 link1 = enabled ? link_stick_[0].load() : 0;
    const u8 link2 = enabled ? link_stick_[1].load() : 0;
    const u8 port2 = static_cast<u8>(keyboard_stick_.load() | link2);
    bool lines_changed =
        custom_.set_joystick((port2 & kStickUp) != 0, (port2 & kStickDown) != 0,
                             (port2 & kStickLeft) != 0, (port2 & kStickRight) != 0);
    lines_changed |= cia_a_.set_input(kFireButton, (port2 & kStickFire) == 0);
    lines_changed |= custom_.set_port1_stick(
        (link1 & kStickPlugged) != 0,
        CustomChips::stick_word((link1 & kStickUp) != 0, (link1 & kStickDown) != 0,
                                (link1 & kStickLeft) != 0, (link1 & kStickRight) != 0));
    const u8 mouse = mouse_buttons_.load();
    const bool left = (mouse & kMouseLeft) != 0 || (link1 & kStickFire) != 0;
    lines_changed |= cia_a_.set_input(kLeftButton, !left);
    const bool right = (mouse & kMouseRight) != 0 || (link1 & kStickFire2) != 0;
    lines_changed |= custom_.set_pot_buttons(right, (link2 & kStickFire2) != 0);
    if (lines_changed) {
        changed();
    }
}

// The master bit holds every line off; the request register, the frame the
// beam is in and the CIAs give the lines; INTENA says which reach the
// processor.
u16 AmigaHardware::interrupt_requests(const VideoNow& video) {
    return requests_with(video, custom_.intena());
}

u16 AmigaHardware::requests_with(const VideoNow& video, u16 intena) {
    // A handler waits for DSKBLK without reading any register.
    custom_.poll_disk_dma(video.now_us);
    if ((intena & CustomChips::kMasterEnable) == 0) {
        return 0;
    }
    u16 pending = custom_.intreq() | custom_.blit_request_due(video.now_us) |
                  custom_.paula().requests_due(video.now_us);
    if (custom_.vertical_blank_pending(video.frames)) {
        pending |= CustomChips::kVerticalBlank;
    }
    if (cia_a_.requesting(video.eclocks)) {
        pending |= CustomChips::kPortsInterrupt;
    }
    if (cia_b_.requesting(video.eclocks)) {
        pending |= CustomChips::kExternalInterrupt;
    }
    return pending & intena;
}

u64 AmigaHardware::next_timed_request_us(const VideoNow& video, const u16* writes, u32 count,
                                         u32 mask) {
    // Read once: the writes are judged and the bound is worked out against
    // the same enables, whatever others write meanwhile.
    const u16 intena = custom_.intena();
    u16 state = intena;
    u16 ever = intena;
    for (u32 i = 0; i < count; ++i) {
        const u16 bits = writes[i] & CustomChips::kIntMask;
        state = static_cast<u16>((writes[i] & CustomChips::kSetClear) != 0 ? state | bits
                                                                           : state & ~bits);
        ever |= state;
    }
    if (state != intena || ever != intena ||
        CustomChips::highest_interrupt_level(requests_with(video, intena), mask) != 0) {
        return 0;
    }
    if ((intena & CustomChips::kMasterEnable) == 0) {
        return ~0ull;
    }
    u64 next = ~0ull;
    const auto earlier = [&next](u64 at) {
        if (at < next) {
            next = at;
        }
    };
    if ((intena & CustomChips::kVerticalBlank) != 0) {
        earlier(timing_->next_frame_us(video.now_us));
    }
    const auto cia = [&](const Cia& chip, u16 line) {
        if ((intena & line) != 0 && chip.request_due() != Cia::kNever) {
            earlier(timing_->us_at_eclock(chip.request_due()));
        }
    };
    cia(cia_a_, CustomChips::kPortsInterrupt);
    cia(cia_b_, CustomChips::kExternalInterrupt);
    if ((intena & CustomChips::kDiskBlockInterrupt) != 0) {
        earlier(custom_.disk_dma_end_us());
    }
    if ((intena & CustomChips::kBlitterInterrupt) != 0) {
        earlier(custom_.blit_request_us());
    }
    // Only times to come: a request that has come is above the mask, which
    // returned at once, or held by it, and no time brings it.
    for (u32 channel = 0; channel < Paula::kChannels; ++channel) {
        const u64 at = custom_.paula().request_due_us(channel);
        if ((intena & (Paula::kFirstRequest << channel)) != 0 && at > video.now_us) {
            earlier(at);
        }
    }
    return next;
}

u64 AmigaHardware::cia_line_due_us(const VideoNow& video, u32 which) {
    const u16 intena = custom_.intena();
    const u16 line = which == 0 ? CustomChips::kPortsInterrupt : CustomChips::kExternalInterrupt;
    if ((intena & CustomChips::kMasterEnable) == 0 || (intena & line) == 0) {
        return ~0ull;
    }
    const Cia& chip = which == 0 ? cia_a_ : cia_b_;
    if (chip.requesting(video.eclocks)) {
        return 0;
    }
    return chip.request_due() == Cia::kNever ? ~0ull : timing_->us_at_eclock(chip.request_due());
}

u64 AmigaHardware::lines_due_us(const VideoNow& video, u16 lines) {
    const u16 intena = custom_.intena();
    const u16 open = lines & intena;
    if ((intena & CustomChips::kMasterEnable) == 0 || open == 0) {
        return ~0ull;
    }
    if ((requests_with(video, intena) & open) != 0) {
        return 0;
    }
    u64 next = ~0ull;
    const auto earlier = [&next](u64 at) {
        if (at < next) {
            next = at;
        }
    };
    if ((open & CustomChips::kVerticalBlank) != 0) {
        earlier(timing_->next_frame_us(video.now_us));
    }
    const auto cia = [&](const Cia& chip, u16 line) {
        if ((open & line) != 0 && chip.request_due() != Cia::kNever) {
            earlier(timing_->us_at_eclock(chip.request_due()));
        }
    };
    cia(cia_a_, CustomChips::kPortsInterrupt);
    cia(cia_b_, CustomChips::kExternalInterrupt);
    if ((open & CustomChips::kDiskBlockInterrupt) != 0) {
        earlier(custom_.disk_dma_end_us());
    }
    if ((open & CustomChips::kBlitterInterrupt) != 0) {
        earlier(custom_.blit_request_us());
    }
    for (u32 channel = 0; channel < Paula::kChannels; ++channel) {
        const u64 at = custom_.paula().request_due_us(channel);
        if ((open & (Paula::kFirstRequest << channel)) != 0 && at > video.now_us) {
            earlier(at);
        }
    }
    return next;
}

void AmigaHardware::give_back_interrupts(u16 intena) {
    const VideoNow video = sample();
    custom_.write_word(CustomChips::INTENA, CustomChips::kIntMask, video.frames);
    if (intena != 0) {
        custom_.write_word(CustomChips::INTENA, CustomChips::kSetClear | intena, video.frames);
    }
    Cia* const cias[] = {&cia_a_, &cia_b_};
    for (Cia* cia : cias) {
        // An ICR write with bit 7 clear disables the sources it names.
        cia->write(Cia::ICR, Cia::kIcrMask, video.lines, video.eclocks);
        const auto stop = [&](u32 reg) {
            const u8 control = cia->read(reg, video.lines, video.eclocks);
            cia->write(reg, static_cast<u8>(control & ~Cia::kCrStart), video.lines,
                       video.eclocks);
        };
        stop(Cia::CRA);
        stop(Cia::CRB);
        (void)cia->read(Cia::ICR, video.lines, video.eclocks);
    }
}

void AmigaHardware::set_rom(const u8* image) {
    rom_ = image;
}

u32 AmigaHardware::read_byte(u32 addr, const VideoNow& video) {
    if (rom_ != nullptr && addr >= kRomStart && addr < kHardwareEnd) {
        return rom_[addr - kRomStart];
    }
    if (is_cia(addr)) {
        if (selects_cia_a(addr)) {
            const u32 reg = cia_register(addr);
            if (reg == Cia::PRA) {
                cia_a_.set_inputs(custom_.floppies().status(), kFloppyInputs);
            }
            return cia_a_.read(reg, video.frames, video.eclocks);
        }
        if (selects_cia_b(addr)) {
            return cia_b_.read(cia_register(addr), video.lines, video.eclocks);
        }
        return 0;
    }
    if (is_custom(addr)) {
        const u16 word = read_custom(custom_register(addr), video);
        return static_cast<u32>((addr & 1) != 0 ? (word & 0xFF) : (word >> 8));
    }
    return 0;
}

// A CIA's interrupt line drives its INTREQ bit for as long as an enabled
// source is pending in it, whatever was written to INTREQ.
u16 AmigaHardware::read_custom(u32 reg, const VideoNow& video) {
    if (chip_input_.load() == 0 &&
        (reg == CustomChips::JOY0DAT || reg == CustomChips::JOY1DAT)) {
        return 0;
    }
    if (reg == CustomChips::JOY1DAT) {
        joystick_read_.store(1);
    }
    u16 word = custom_.read_word(reg, video);
    if (reg == CustomChips::INTREQR) {
        if (cia_a_.requesting(video.eclocks)) {
            word |= CustomChips::kPortsInterrupt;
        }
        if (cia_b_.requesting(video.eclocks)) {
            word |= CustomChips::kExternalInterrupt;
        }
    }
    return word;
}

u32 AmigaHardware::read_word(u32 addr, const VideoNow& video) {
    if (is_custom(addr)) {
        return read_custom(custom_register(addr), video);
    }
    return (read_byte(addr, video) << 8) | read_byte(addr + 1, video);
}

void AmigaHardware::write_byte(u32 addr, u8 value, const VideoNow& video) {
    if (is_cia(addr)) {
        if (selects_cia_a(addr)) {
            if (cia_register(addr) == Cia::PRA) {
                custom_.paula().set_port_a(value);
            }
            cia_a_.write(cia_register(addr), value, video.frames, video.eclocks);
        } else if (selects_cia_b(addr)) {
            const u32 reg = cia_register(addr);
            if (reg == Cia::PRB) {
                custom_.floppies().write_prb(value);
            }
            cia_b_.write(reg, value, video.lines, video.eclocks);
            if (reg == Cia::PRB) {
                follow_index(video);
            }
        }
        changed();
        return;
    }
    if (is_custom(addr)) {
        custom_.write_word(custom_register(addr),
                           static_cast<u16>(value) | (static_cast<u16>(value) << 8), video);
    }
}

void AmigaHardware::write_word(u32 addr, u16 value, const VideoNow& video) {
    if (is_custom(addr)) {
        custom_.write_word(custom_register(addr), value, video);
        return;
    }
    write_byte(addr, static_cast<u8>(value >> 8), video);
    write_byte(addr + 1, static_cast<u8>(value & 0xFF), video);
}

}
