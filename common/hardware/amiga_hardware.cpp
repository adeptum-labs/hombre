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

constexpr u32 kCiaEnd = 0xC00000;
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
    custom_.reset();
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

u64 AmigaHardware::steady_while_keep(u32 addr, u32 bytes, bool (*keep)(const void*, u32),
                                     const void* ctx) {
    const VideoNow video = sample();
    if (bytes == 1 && is_cia(addr) && selects_cia_a(addr) &&
        cia_register(addr) == Cia::PRA) {
        cia_a_.set_inputs(custom_.floppies().status(), kFloppyInputs);
        const u32 v = cia_a_.read(Cia::PRA, video.frames, video.eclocks);
        // Bits 2 to 5 are the floppy's lines, which may change at any time.
        for (u32 floppy = 0; floppy < 16; ++floppy) {
            if (!keep(ctx, (v & ~0x3Cu) | (floppy << 2))) {
                return 0;
            }
        }
        return ~0ull;
    }
    if (!is_custom(addr)) {
        return 0;
    }
    const u32 reg = custom_register(addr);
    if (reg == CustomChips::JOY0DAT || reg == CustomChips::JOY1DAT ||
        reg == CustomChips::POTGOR) {
        if (bytes != 1 && bytes != 2) {
            return 0;
        }
        const u32 word = read_custom(reg, video);
        const u32 value = bytes == 2 ? word : (addr & 1) != 0 ? word & 0xFF : word >> 8;
        return keep(ctx, value) ? ~0ull : 0;
    }
    // The low 8 bits of the beam's line: VHPOSR's high byte.
    if (addr == kCustomStart + CustomChips::VHPOSR && bytes == 1) {
        u32 keeps[8]{};
        for (u32 v = 0; v < 256; ++v) {
            if (keep(ctx, v)) {
                keeps[v / 32] |= 1u << (v % 32);
            }
        }
        const u64 us = us_until_line_not_kept(video, keeps);
        return us == 0 || us == ~0ull ? us : video.now_us + us;
    }
    return 0;
}

u32 AmigaHardware::read(u32 addr, u32 size) {
    const VideoNow video = sample();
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

void AmigaHardware::set_floppy_image(u32 drive, const u8* image, u32 bytes) {
    custom_.floppies().set_image(drive, image, bytes);
    changed();
}

void AmigaHardware::set_left_button(bool pressed) {
    if (cia_a_.set_input(kLeftButton, !pressed)) {
        changed();
    }
}

void AmigaHardware::set_right_button(bool pressed) {
    if (custom_.set_right_button(pressed)) {
        changed();
    }
}

void AmigaHardware::set_chip_input(bool enabled) {
    chip_input_.store(enabled ? 1 : 0);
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
    if (chip_input_.load() != 0 && custom_.set_joystick(up, down, left, right)) {
        changed();
    }
}

void AmigaHardware::set_joystick_fire(bool pressed) {
    if (chip_input_.load() != 0 && cia_a_.set_input(kFireButton, !pressed)) {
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
    u16 pending = custom_.intreq();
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

u64 AmigaHardware::next_timed_request_us(const VideoNow& video, const u16* writes, u32 count) {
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
    if (state != intena || ever != intena || requests_with(video, intena) != 0) {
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
            cia_a_.write(cia_register(addr), value, video.frames, video.eclocks);
        } else if (selects_cia_b(addr)) {
            const u32 reg = cia_register(addr);
            if (reg == Cia::PRB) {
                custom_.floppies().write_prb(value);
            }
            cia_b_.write(reg, value, video.lines, video.eclocks);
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
