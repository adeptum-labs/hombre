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

#include "custom_chips.hpp"

#include "chipset.hpp"

namespace hombre {

namespace {

// Bit 15 of a write picks between setting and clearing the bits below the
// register's mask; a set and then a clear leaves the register as it was.
void apply_set_clear(Relaxed<u16>& reg, u16 value, u16 mask) {
    const u16 bits = value & mask;
    if ((value & CustomChips::kSetClear) != 0) {
        reg.fetch_or(bits);
    } else {
        reg.fetch_and(static_cast<u16>(~bits));
    }
}

}

void CustomChips::reset(VideoStandard standard) {
    blitter_.reset();
    run_words_.store(0);
    run_ticks_.store(0);
    paula_.reset();
    paula_.set_requests(&intreq_);
    floppy_.reset();
    dmacon_.store(0);
    intena_.store(0);
    intreq_.store(0);
    adkcon_.store(0);
    vblank_cleared_.store(0);
    vblank_taken_.store(0);
    blit_end_us_.store(0);
    blit_request_.store(0);
    blit_by_processor_.store(0);
    potgor_.store(kPotgorIdle);
    joy0dat_.store(0);
    joy1dat_.store(0);
    port1_plugged_.store(0);
    port1_stick_.store(0);
    copcon_.store(0);
    for (u32 half = 0; half < 2; ++half) {
        cop1lc_[half].store(0);
        cop2lc_[half].store(0);
    }
    for (u32 plane = 0; plane < kBitplanes; ++plane) {
        for (Relaxed<u16>& word : bplpt_[plane]) {
            word.store(0);
        }
    }
    bplcon0_.store(0);
    bplcon1_.store(0);
    bplcon2_.store(0);
    bplcon3_.store(kBplcon3Reset);
    bplcon4_.store(kBplcon4Reset);
    diwstrt_.store(0);
    diwstop_.store(0);
    diwhigh_.store(0);
    ddfstrt_.store(0);
    ddfstop_.store(0);
    bpl1mod_.store(0);
    bpl2mod_.store(0);
    for (u32 sprite = 0; sprite < kSprites; ++sprite) {
        sprpt_[sprite][0].store(0);
        sprpt_[sprite][1].store(0);
        sprpos_[sprite].store(0);
        sprctl_[sprite].store(0);
        sprdata_[sprite].store(0);
        sprdatb_[sprite].store(0);
    }
    sprites_armed_.store(0);
    beamcon0_.store(standard == VideoStandard::Pal ? kBeamconPal : 0);
    fmode_.store(0);
    for (Relaxed<u32>& entry : palette_) {
        entry.store(0);
    }
    clxcon_.store(0);
    clxcon2_.store(0);
    clxdat_.store(0);
    collisions_wanted_.store(0);
    for (Relaxed<u16>& word : dskpt_) {
        word.store(0);
    }
    dsklen_.store(0);
    dsksync_.store(0);
    chip_memory_ = nullptr;
    written_ = nullptr;
    written_ctx_ = nullptr;
    change_ = nullptr;
    change_ctx_ = nullptr;
    chip_bytes_ = 0;
    dsk_armed_ = false;
    dsk_active_.store(0);
    dsk_write_ = false;
    dsk_end_us_.store(0);
}

void CustomChips::set_chip_memory(u8* base, u32 size) {
    blitter_.set_memory(base, size);
    chip_memory_ = base;
    chip_bytes_ = base != nullptr ? size : 0;
}

bool CustomChips::set_pot_buttons(bool port1_right, bool port2_second) {
    u16 value = kPotgorIdle;
    if (port1_right) {
        value = static_cast<u16>(value & ~kPotgorRightButton);
    }
    if (port2_second) {
        value = static_cast<u16>(value & ~kPotgorSecondButton);
    }
    if (potgor_.load() == value) {
        return false;
    }
    potgor_.store(value);
    return true;
}

bool CustomChips::move_mouse(i32 dx, i32 dy) {
    const u16 old = joy0dat_.load();
    const u8 x = static_cast<u8>((old & 0xFF) + dx);
    const u8 y = static_cast<u8>((old >> 8) + dy);
    const u16 value = static_cast<u16>(x | (u16{y} << 8));
    if (value == old) {
        return false;
    }
    joy0dat_.store(value);
    return true;
}

u16 CustomChips::stick_word(bool up, bool down, bool left, bool right) {
    u16 value = 0;
    if (right) {
        value = static_cast<u16>(value | 0x0002);
    }
    if (left) {
        value = static_cast<u16>(value | 0x0200);
    }
    if (down != right) {
        value = static_cast<u16>(value | 0x0001);
    }
    if (up != left) {
        value = static_cast<u16>(value | 0x0100);
    }
    return value;
}

bool CustomChips::set_joystick(bool up, bool down, bool left, bool right) {
    const u16 value = stick_word(up, down, left, right);
    if (joy1dat_.load() == value) {
        return false;
    }
    joy1dat_.store(value);
    return true;
}

bool CustomChips::set_port1_stick(bool plugged, u16 word) {
    const u8 is_plugged = plugged ? 1 : 0;
    const bool differs =
        port1_plugged_.load() != is_plugged || port1_stick_.load() != word;
    port1_stick_.store(word);
    port1_plugged_.store(is_plugged);
    return differs;
}

void CustomChips::set_bplpt(u32 index, u32 addr) {
    Relaxed<u16>* words = bplpt_[index % kBitplanes];
    words[0].store(static_cast<u16>(addr >> 16));
    words[1].store(static_cast<u16>(addr) & kPointerMask);
}

void CustomChips::set_sprpt(u32 index, u32 addr) {
    Relaxed<u16>* words = sprpt_[index % kSprites];
    words[0].store(static_cast<u16>(addr >> 16));
    words[1].store(static_cast<u16>(addr) & kPointerMask);
}

void CustomChips::write_sprite(u32 reg, u16 value) {
    const u32 offset = reg - SPR0POS;
    const u32 index = offset / 8;
    const u16 arm = static_cast<u16>(1u << index);
    const u64 v = value;
    const u64 filled = sprite_words_of(fmode_.load()) == 1
                           ? (v << 48) | (v << 16)
                           : v * 0x0001000100010001ull;
    switch (offset % 8) {
        case 0:
            sprpos_[index].store(value);
            break;
        case 2:
            sprctl_[index].store(value);
            sprites_armed_.fetch_and(static_cast<u16>(~arm));
            break;
        case 4:
            sprdata_[index].store(filled);
            sprites_armed_.fetch_or(arm);
            break;
        case 6:
            sprdatb_[index].store(filled);
            break;
    }
}

u16 CustomChips::read_word(u32 reg, const VideoNow& video) {
    poll_disk_dma(video.now_us);
    poll_blit(video.now_us);
    poll_audio(video.now_us);
    switch (reg) {
        case DMACONR: {
            // BBUSY before BZERO: a blit that ends on another processor
            // stores BZERO first.
            const bool busy = blitter_.busy() || video.now_us < blit_end_us_.load();
            return static_cast<u16>(dmacon_.load() | (blitter_.zero() ? kBlitterZero : 0) |
                                    (busy ? kBlitterBusy : 0));
        }
        case VPOSR: {
            const u16 id = static_cast<u16>(agnus_id(video.standard) << 8);
            return static_cast<u16>(kLongFrame | id | ((video.line >> 8) & 1u));
        }
        case VHPOSR:
            return static_cast<u16>(((video.line & 0xFFu) << 8) | (video.hpos & 0xFFu));
        case JOY0DAT:
            return port1_plugged_.load() != 0 ? port1_stick_.load() : joy0dat_.load();
        case JOY1DAT:
            return joy1dat_.load();
        case CLXDAT:
            // A program that reads the collisions wants them looked for.
            collisions_wanted_.store(1);
            return static_cast<u16>(clxdat_.exchange(0) | kClxdatUnused);
        case ADKCONR:
            return adkcon_.load();
        case POTGOR:
            return potgor_.load();
        case SERDATR:
            return 0x3800;
        case DSKBYTR:
            return static_cast<u16>((dsk_active_.load() != 0 ? 0x4000 : 0) |
                                    (dsk_active_.load() != 0 && dsk_write_ ? 0x2000 : 0));
        case INTENAR:
            return intena_.load();
        case INTREQR: {
            u16 value = intreq_.load();
            if (video.frames > vblank_cleared_.load()) {
                value |= kVerticalBlank;
            }
            return value;
        }
        case DENISEID:
            return denise_id_of(chipset());
        default:
            if (reg >= COLOR00 && reg < COLOR00 + kColours * 2) {
                return read_colour((reg - COLOR00) / 2);
            }
            return 0;
    }
}

bool CustomChips::vertical_blank_pending(u64 frame) {
    return (intreq_.load() & kVerticalBlank) != 0 ||
           (frame > vblank_cleared_.load() && frame > vblank_taken_.load());
}

bool CustomChips::vertical_blank_requested(u64 frame) {
    const u16 wanted = kMasterEnable | kVerticalBlank;
    return (intena_.load() & wanted) == wanted && vertical_blank_pending(frame);
}

void CustomChips::write_word(u32 reg, u16 value, const VideoNow& video) {
    const bool blit = starts_blit(reg);
    if (blit) {
        // Busy, and its request not due, until the end is known.
        blit_end_us_.store_release(~0ull);
    }
    if (reg == DSKLEN) {
        write_dsklen(value, video);
    } else {
        write_word(reg, value, video.frames);
    }
    if (blit) {
        // The blit has run in memory, or runs its rows left on in run_blit;
        // BBUSY shows it running for its cycles, rounded up to whole
        // microseconds, and its BLIT request comes as they end.
        constexpr u64 kMicroPerSec = 1000000;
        const u64 hz = timing_of(video.standard).colour_clock_hz;
        blit_end_us_.store_release(video.now_us +
                                   (u64{blitter_.cycles()} * kMicroPerSec + hz - 1) / hz);
        changed();
    }
}

void CustomChips::write_word(u32 reg, u16 value, u64 frame) {
    switch (reg) {
        case DMACON:
            apply_set_clear(dmacon_, value, kDmaconMask);
            paula_.set_dmacon(dmacon_.load());
            if ((dmacon_.load() & (kDmaEnable | kDiskDma)) != (kDmaEnable | kDiskDma)) {
                dsk_armed_ = false;
                dsk_active_.store(0);
            }
            changed();
            break;
        case INTENA:
            apply_set_clear(intena_, value, kIntMask);
            changed();
            break;
        case INTREQ:
            if ((value & kSetClear) == 0 && (value & kVerticalBlank) != 0) {
                vblank_cleared_.store(frame);
            }
            // A word that ended before an acknowledge found its request
            // still pending.
            if ((value & kSetClear) == 0 && (value & kAudioInterrupts) != 0) {
                paula_.catch_up();
            }
            apply_set_clear(intreq_, value, kIntMask);
            changed();
            break;
        case ADKCON:
            apply_set_clear(adkcon_, value, kAdkconMask);
            break;
        case COPCON:
            copcon_.store(value);
            break;
        case COP1LCH:
        case COP1LCL:
            cop1lc_[(reg - COP1LCH) / 2].store(value);
            break;
        case COP2LCH:
        case COP2LCL:
            cop2lc_[(reg - COP2LCH) / 2].store(value);
            break;
        case DSKPTH:
        case DSKPTL:
            dskpt_[(reg - DSKPTH) / 2].store(value);
            break;
        case DSKSYNC:
            dsksync_.store(value);
            break;
        case DDFSTRT:
            ddfstrt_.store(value & kFetchMask);
            break;
        case DDFSTOP:
            ddfstop_.store(value & kFetchMask);
            break;
        case BPLCON0:
            bplcon0_.store(has_ecs() ? value
                                     : static_cast<u16>(value & kOcsBplcon0Mask));
            break;
        case BPLCON1:
            bplcon1_.store(has_aga() ? value : static_cast<u16>(value & kBplcon1Mask));
            break;
        case BPLCON2:
            bplcon2_.store(has_aga() ? static_cast<u16>(value & kAgaBplcon2Mask)
                                     : static_cast<u16>(value & kBplcon2Mask));
            break;
        case BPLCON3:
            if (has_aga()) {
                bplcon3_.store(value & kBplcon3Mask);
            } else if (has_ecs()) {
                // An ECS Denise has the genlock and border bits alone; the
                // rest read as after a reset.
                bplcon3_.store(static_cast<u16>(kBplcon3Reset | (value & kEcsBplcon3Mask)));
            }
            break;
        case BPLCON4:
            if (has_aga()) {
                bplcon4_.store(value);
            }
            break;
        case BPL1MOD:
            bpl1mod_.store(value & kModuloMask);
            break;
        case BPL2MOD:
            bpl2mod_.store(value & kModuloMask);
            break;
        case DIWSTRT:
            diwstrt_.store(value);
            diwhigh_.store(0);
            break;
        case DIWSTOP:
            diwstop_.store(value);
            diwhigh_.store(0);
            break;
        case DIWHIGH:
            // An ECS Agnus and Denise's: H8 and V10 to V8, AGA's H1 and H0.
            if (has_ecs()) {
                diwhigh_.store(kDiwhighSet |
                               (value & (has_aga() ? kAgaDiwhighMask : kEcsDiwhighMask)));
            }
            break;
        case CLXCON:
            clxcon_.store(value);
            clxcon2_.store(0);
            break;
        case CLXCON2:
            if (has_aga()) {
                clxcon2_.store(value & kClxcon2Mask);
            }
            break;
        case BEAMCON0:
            // An original Agnus has no BEAMCON0: the write goes nowhere.
            if (has_beamcon0()) {
                beamcon0_.store(value & kBeamconMask);
            }
            break;
        case FMODE:
            if (has_aga()) {
                fmode_.store(value & kFmodeMask);
            }
            break;
        default:
            if (reg >= BLTCON0 && reg <= BLTADAT) {
                // BLTCON0L, BLTSIZV and BLTSIZH are an ECS Agnus's.
                const bool ecs_only = reg >= BLTCON0L && reg <= BLTSIZH;
                if (!ecs_only || has_ecs()) {
                    // Before the blit starts: run_blit may end its rows on
                    // another processor at once.
                    if (starts_blit(reg)) {
                        blit_by_processor_.store_release(1);
                    }
                    if (blitter_.write_word(reg, value)) {
                        blit_request_.store_release(1);
                    }
                }
            } else if (reg >= BPL1PTH && reg <= BPL8PTL) {
                if (reg <= BPL6PTL || has_aga()) {
                    const u32 offset = reg - BPL1PTH;
                    const bool low = (offset & 2) != 0;
                    bplpt_[offset / 4][low ? 1 : 0].store(low ? (value & kPointerMask) : value);
                }
            } else if (reg >= SPR0PTH && reg <= SPR7PTL) {
                const u32 offset = reg - SPR0PTH;
                const bool low = (offset & 2) != 0;
                sprpt_[offset / 4][low ? 1 : 0].store(low ? (value & kPointerMask) : value);
            } else if (reg >= SPR0POS && reg <= SPR7DATB) {
                write_sprite(reg, value);
            } else if (reg >= COLOR00 && reg < COLOR00 + kColours * 2) {
                write_colour((reg - COLOR00) / 2, value);
            } else if (reg >= Paula::AUD0LCH && reg <= Paula::kLastRegister) {
                if (paula_.write(reg, value)) {
                    changed();
                }
            }
            break;
    }
}

void CustomChips::write_colour(u32 n, u16 value) {
    if (!has_aga()) {
        palette_[n].store(rgb12(value));
        return;
    }
    const u16 con3 = bplcon3_.load();
    Relaxed<u32>& entry = palette_[(con3 >> kBankShift) * kColours + n];
    if ((con3 & kLoct) == 0) {
        entry.store(rgb12(value));
        return;
    }
    const u32 low = rgb12_low(value);
    u32 held = entry.load();
    while (!entry.compare_exchange(held, (held & 0xF0F0F0) | low)) {
    }
}

u16 CustomChips::read_colour(u32 n) {
    if (!has_aga() || (bplcon2_.load() & kReadColours) == 0) {
        return 0;
    }
    const u16 con3 = bplcon3_.load();
    const u32 rgb = palette_[(con3 >> kBankShift) * kColours + n].load();
    return rgb12_of((con3 & kLoct) != 0 ? rgb << 4 : rgb);
}

void CustomChips::write_dsklen(u16 value, const VideoNow& video) {
    dsklen_.store(value);
    if ((value & kDiskStart) == 0) {
        dsk_armed_ = false;
        dsk_active_.store(0);
        return;
    }
    if (!dsk_armed_) {
        dsk_armed_ = true;
        return;
    }
    dsk_armed_ = false;
    start_disk_dma(value, video);
}

void CustomChips::start_disk_dma(u16 value, const VideoNow& video) {
    const u32 length = value & kDiskLength;
    const u32 needed = kDmaEnable | kDiskDma;
    if (length == 0 || chip_memory_ == nullptr || (dmacon_.load() & needed) != needed) {
        dsk_active_.store(0);
        return;
    }
    dsk_write_ = (value & kDiskWrite) != 0;
    const u32 pointer = long_of(dskpt_);
    const bool reads = !dsk_write_ && pointer < chip_bytes_;
    const bool word_sync = reads && (adkcon_.load() & kWordSync) != 0;
    u64 end_us = video.now_us + u64{length} * 2;
    if (reads) {
        // The disk turns with the E clock: the index passes at every whole
        // revolution of it, and DSKBLK comes once the last word read has
        // passed the head, so the next read starts where this one ended.
        const u64 hz = eclock_hz(video.standard);
        const u64 revolution = floppy_revolution(video.standard);
        u64 ends = 0;
        if (!floppy_.begin_read(word_sync, dsksync_.load(), video.eclocks, revolution, length,
                                ends)) {
            dsk_active_.store(0);
            return;
        }
        end_us = video.now_us + ((ends - video.eclocks) * 1000000 + hz - 1) / hz;
    }
    // The end before the flag that says there is one, for other processors.
    dsk_end_us_.store_release(end_us);
    dsk_active_.store_release(1);
    if (pointer >= chip_bytes_) {
        return;
    }
    const u32 capacity = (chip_bytes_ - pointer) / 2;
    const u32 count = length < capacity ? length : capacity;
    if (dsk_write_) {
        floppy_.write_track(chip_memory_ + pointer, 2 * count);
        return;
    }
    if (word_sync) {
        intreq_.fetch_or(kDiskSyncInterrupt);
    }
    u32 stored = 0;
    for (; stored < count; ++stored) {
        u16 word = 0;
        if (!floppy_.next_word(word)) {
            break;
        }
        chip_memory_[pointer + 2 * stored] = static_cast<u8>(word >> 8);
        chip_memory_[pointer + 2 * stored + 1] = static_cast<u8>(word);
    }
    if (written_ != nullptr && stored != 0) {
        written_(written_ctx_, pointer, 2 * stored);
    }
}

void CustomChips::poll_blit(u64 now_us) {
    if (blit_request_.load_acquire() == 0 || now_us < blit_end_us_.load_acquire() ||
        processor_blit_running() || blit_request_.exchange(0) == 0) {
        return;
    }
    intreq_.fetch_or(kBlitterInterrupt);
}

void CustomChips::poll_disk_dma(u64 now_us) {
    if (dsk_active_.load_acquire() == 0 || now_us < dsk_end_us_.load_acquire() ||
        dsk_active_.exchange(0) == 0) {
        return;
    }
    intreq_.fetch_or(kDiskBlockInterrupt);
}

}
