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

#include "../types.hpp"

#include "blitter.hpp"
#include "chipset.hpp"
#include "floppy.hpp"
#include "palette.hpp"
#include "paula.hpp"
#include "relaxed.hpp"
#include "video_timing.hpp"

// The custom registers from 0xDFF000 that software polls: the beam position,
// the chip identities of the standard the machine runs at, the pulled-up
// inputs, and the read and set/clear pairs of DMACON, INTENA, INTREQ and
// ADKCON. Beside them the write-only registers of the copper, the blitter,
// the display and the sprites: they read zero, as on the chips, and keep what
// was written, by the processor or by the copper, for the copper, the
// blitter, the display and the sprite DMA to read, and CLXDAT, which a read
// clears, with the collisions the display finds; the sprite data registers
// hold 64 bits for AGA's wide sprites. Under AGA there are eight plane
// pointers and the COLORxx registers reach Lisa's 256 colours by BPLCON3's
// bank and LOCT, and can be read while BPLCON2's RDRAM is set; BPLCON3,
// BPLCON4 and FMODE are kept, and CLXCON2, which a CLXCON write clears. Of
// the DMA bits the copper's, the audio channels' and the sprites' are acted
// on; of the interrupt bits the vertical blank request follows the frames and
// the audio requests the blocks Paula plays.

namespace hombre {

class CustomChips {
public:
    static constexpr u32 kRegisterMask = 0x1FE;

    static constexpr u32 DMACONR = 0x002;
    static constexpr u32 VPOSR = 0x004;
    static constexpr u32 VHPOSR = 0x006;
    static constexpr u32 JOY0DAT = 0x00A;
    static constexpr u32 JOY1DAT = 0x00C;
    static constexpr u32 CLXDAT = 0x00E;
    static constexpr u32 ADKCONR = 0x010;
    static constexpr u32 POTGOR = 0x016;
    static constexpr u32 SERDATR = 0x018;
    static constexpr u32 DSKBYTR = 0x01A;
    static constexpr u32 INTENAR = 0x01C;
    static constexpr u32 INTREQR = 0x01E;
    static constexpr u32 DSKPTH = 0x020;
    static constexpr u32 DSKPTL = 0x022;
    static constexpr u32 DSKLEN = 0x024;
    static constexpr u32 DSKSYNC = 0x07E;
    static constexpr u32 COPCON = 0x02E;
    static constexpr u32 BLTCON0 = 0x040;
    static constexpr u32 BLTCON1 = 0x042;
    static constexpr u32 BLTAFWM = 0x044;
    static constexpr u32 BLTALWM = 0x046;
    static constexpr u32 BLTCPTH = 0x048;
    static constexpr u32 BLTCPTL = 0x04A;
    static constexpr u32 BLTBPTH = 0x04C;
    static constexpr u32 BLTBPTL = 0x04E;
    static constexpr u32 BLTAPTH = 0x050;
    static constexpr u32 BLTAPTL = 0x052;
    static constexpr u32 BLTDPTH = 0x054;
    static constexpr u32 BLTDPTL = 0x056;
    static constexpr u32 BLTSIZE = 0x058;
    static constexpr u32 BLTCON0L = 0x05A;
    static constexpr u32 BLTSIZV = 0x05C;
    static constexpr u32 BLTSIZH = 0x05E;
    static constexpr u32 BLTCMOD = 0x060;
    static constexpr u32 BLTBMOD = 0x062;
    static constexpr u32 BLTAMOD = 0x064;
    static constexpr u32 BLTDMOD = 0x066;
    static constexpr u32 BLTCDAT = 0x070;
    static constexpr u32 BLTBDAT = 0x072;
    static constexpr u32 BLTADAT = 0x074;
    static constexpr u32 DENISEID = 0x07C;
    static constexpr u32 COP1LCH = 0x080;
    static constexpr u32 COP1LCL = 0x082;
    static constexpr u32 COP2LCH = 0x084;
    static constexpr u32 COP2LCL = 0x086;
    static constexpr u32 COPJMP1 = 0x088;
    static constexpr u32 COPJMP2 = 0x08A;
    static constexpr u32 DIWSTRT = 0x08E;
    static constexpr u32 DIWSTOP = 0x090;
    static constexpr u32 DDFSTRT = 0x092;
    static constexpr u32 DDFSTOP = 0x094;

    static constexpr u32 DMACON = 0x096;
    static constexpr u32 CLXCON = 0x098;
    static constexpr u32 INTENA = 0x09A;
    static constexpr u32 INTREQ = 0x09C;
    static constexpr u32 ADKCON = 0x09E;
    static constexpr u32 BPL1PTH = 0x0E0;
    static constexpr u32 BPL1PTL = 0x0E2;
    static constexpr u32 BPL2PTH = 0x0E4;
    static constexpr u32 BPL2PTL = 0x0E6;
    static constexpr u32 BPL3PTH = 0x0E8;
    static constexpr u32 BPL3PTL = 0x0EA;
    static constexpr u32 BPL4PTH = 0x0EC;
    static constexpr u32 BPL4PTL = 0x0EE;
    static constexpr u32 BPL5PTH = 0x0F0;
    static constexpr u32 BPL5PTL = 0x0F2;
    static constexpr u32 BPL6PTH = 0x0F4;
    static constexpr u32 BPL6PTL = 0x0F6;
    static constexpr u32 BPL7PTH = 0x0F8;
    static constexpr u32 BPL7PTL = 0x0FA;
    static constexpr u32 BPL8PTH = 0x0FC;
    static constexpr u32 BPL8PTL = 0x0FE;
    static constexpr u32 BPLCON0 = 0x100;
    static constexpr u32 BPLCON1 = 0x102;
    static constexpr u32 BPLCON2 = 0x104;
    static constexpr u32 BPLCON3 = 0x106;
    static constexpr u32 BPL1MOD = 0x108;
    static constexpr u32 BPL2MOD = 0x10A;
    static constexpr u32 BPLCON4 = 0x10C;
    static constexpr u32 CLXCON2 = 0x10E;
    static constexpr u32 SPR0PTH = 0x120;
    static constexpr u32 SPR7PTL = 0x13E;
    static constexpr u32 SPR0POS = 0x140;
    static constexpr u32 SPR0CTL = 0x142;
    static constexpr u32 SPR0DATA = 0x144;
    static constexpr u32 SPR0DATB = 0x146;
    static constexpr u32 SPR7DATB = 0x17E;
    static constexpr u32 COLOR00 = 0x180;
    static constexpr u32 BEAMCON0 = 0x1DC;
    static constexpr u32 DIWHIGH = 0x1E4;
    static constexpr u32 FMODE = 0x1FC;
    static constexpr u32 kColours = 32;
    static constexpr u32 kPaletteEntries = 256;
    static constexpr u32 kBitplanes = 8;
    static constexpr u32 kOcsBitplanes = 6;  // the planes an OCS or ECS Agnus fetches
    static constexpr u32 kSprites = 8;

    static constexpr u16 kLongFrame = 0x8000;
    static constexpr u16 kSetClear = 0x8000;
    static constexpr u16 kDmaconMask = 0x07FF;
    static constexpr u16 kIntMask = 0x7FFF;
    static constexpr u16 kAdkconMask = 0x7FFF;
    static constexpr u16 kBplcon3Mask = 0xFEF7;
    // ECS Denise: EXTBLKEN, bit 1 kept as written (BRDSPRT under AGA),
    // ZDCLKEN, BRDNTRAN, BRDRBLNK
    static constexpr u16 kEcsBplcon3Mask = 0x0037;
    static constexpr u16 kFmodeMask = 0xC00F;
    static constexpr u16 kBplcon3Reset = 0x0C00;
    static constexpr u16 kBplcon4Reset = 0x0011;
    static constexpr u16 kLoct = 0x0200;
    static constexpr u16 kClxcon2Mask = 0x00C3;
    static constexpr u16 kEcsDiwhighMask = 0x2727;  // H8 and V10-V8 of both edges
    static constexpr u16 kAgaDiwhighMask = 0x3F3F;  // H1 and H0 too
    static constexpr u32 kBankShift = 13;
    static constexpr u16 kPointerMask = 0xFFFE;
    static constexpr u16 kBplcon1Mask = 0x00FF;
    static constexpr u16 kBplcon2Mask = 0x7CFF;
    static constexpr u16 kAgaBplcon2Mask = 0x7FFF;
    static constexpr u16 kModuloMask = 0xFFFE;
    static constexpr u16 kFetchMask = 0x00FC;
    static constexpr u16 kBeamconMask = 0x1FFF;
    static constexpr u16 kBpu3 = 0x0010;           // BPLCON0 BPU3
    static constexpr u16 kSuperHires = 0x0040;     // BPLCON0 SHRES
    static constexpr u16 kEcsEnable = 0x0001;      // BPLCON0 ECSENA
    static constexpr u16 kKillEhb = 0x0200;        // BPLCON2 KILLEHB
    static constexpr u16 kReadColours = 0x0100;    // BPLCON2 RDRAM
    static constexpr u16 kBscan2 = 0x4000;         // FMODE BSCAN2
    static constexpr u16 kSscan2 = 0x8000;         // FMODE SSCAN2
    static constexpr u16 kBorderSprites = 0x0002;  // BPLCON3 BRDSPRT
    static constexpr u16 kBorderBlank = 0x0020;    // BPLCON3 BRDRBLNK
    static constexpr u32 kSpriteResShift = 6;      // BPLCON3 SPRES
    static constexpr u16 kDmaEnable = 0x0200;     // DMAEN
    static constexpr u16 kCopperDma = 0x0080;     // COPEN
    static constexpr u16 kDiskDma = 0x0010;       // DSKEN
    static constexpr u16 kSpriteDma = 0x0020;     // SPREN
    static constexpr u16 kDualPlayfield = 0x0400; // BPLCON0 DBLPF
    static constexpr u16 kHoldAndModify = 0x0800; // BPLCON0 HAM
    static constexpr u16 kCopperDanger = 0x0002;  // COPCON CDANG
    static constexpr u16 kWordSync = 0x0400;      // ADKCON WORDSYNC
    static constexpr u16 kTransmitInterrupt = 0x0001;   // INTREQ TBE
    static constexpr u16 kDiskBlockInterrupt = 0x0002;  // INTREQ DSKBLK
    static constexpr u16 kSoftInterrupt = 0x0004;       // INTREQ SOFTINT
    static constexpr u16 kPortsInterrupt = 0x0008;      // INTREQ PORTS, CIA-A
    static constexpr u16 kCopperInterrupt = 0x0010;     // INTREQ COPER
    static constexpr u16 kVerticalBlank = 0x0020;       // INTREQ VERTB
    static constexpr u16 kBlitterInterrupt = 0x0040;    // INTREQ BLIT
    static constexpr u16 kAudioInterrupts = 0x0780;     // INTREQ AUD0-AUD3
    static constexpr u16 kReceiveInterrupt = 0x0800;    // INTREQ RBF
    static constexpr u16 kDiskSyncInterrupt = 0x1000;   // INTREQ DSKSYN
    static constexpr u16 kExternalInterrupt = 0x2000;   // INTREQ EXTER, CIA-B
    static constexpr u16 kMasterEnable = 0x4000;        // INTENA INTEN
    static constexpr u32 kMaxInterruptLevel = 6;
    static constexpr u16 kBlitterZero = 0x2000;       // DMACONR BZERO
    static constexpr u16 kBlitterBusy = 0x4000;       // DMACONR BBUSY
    static constexpr u16 kBeamconPal = 0x0020;     // BEAMCON0 PAL
    static constexpr u16 kPotgorIdle = 0xFF00;
    static constexpr u16 kClxdatUnused = 0x8000;   // CLXDAT bit 15, reads 1
    static constexpr u16 kPotgorRightButton = 0x0400;  // POTGOR bit 10
    static constexpr u16 kPotgorSecondButton = 0x4000;  // POTGOR bit 14

    // The words a sprite fetch reads by SPAGEM and SPR32.
    static constexpr u32 sprite_words_of(u16 fmode) {
        const u32 mode = (fmode >> 2) & 3;
        return mode == 0 ? 1 : mode == 3 ? 4 : 2;
    }

    using ChangeFn = void (*)(void* ctx);

    // Every register as the chips come out of reset: BEAMCON0 has its PAL
    // bit set on a PAL machine, as the Agnus's PAL pin sets it.
    void reset(VideoStandard standard = VideoStandard::Pal);
    // The chip memory the blitter works on and the disk DMA writes to, from
    // address 0.
    void set_chip_memory(u8* base, u32 size);
    // Told of each range of chip memory the disk DMA writes.
    using WrittenFn = void (*)(void* ctx, u32 addr, u32 bytes);
    void set_written_hook(WrittenFn written, void* ctx) {
        written_ = written;
        written_ctx_ = ctx;
        blitter_.set_written_hook(written, ctx);
    }
    // Called after a change of what software reads that does not come by
    // time: a request or enable written, a blit ended. Any processor may
    // cause one.
    void set_change_hook(ChangeFn fn, void* ctx) {
        change_ = fn;
        change_ctx_ = ctx;
    }
    FloppyDrives& floppies() { return floppy_; }
    u16 read_word(u32 reg, const VideoNow& video);
    void write_word(u32 reg, u16 value, u64 frame = 0);
    // As write_word at video's moment, which a processor's BLTSIZE write
    // keeps BBUSY set from for as long as the chips take over the blit.
    void write_word(u32 reg, u16 value, const VideoNow& video);
    // The right button of the mouse in port 1 and the second button of the
    // joystick in port 2, which POTGOR shows low while held. True when the
    // register changed.
    bool set_pot_buttons(bool port1_right, bool port2_second);
    // The mouse in port 1 moves: its counters in JOY0DAT. True when they
    // changed.
    bool move_mouse(i32 dx, i32 dy);
    // The switches of the joystick in port 2, as JOY1DAT encodes them. True
    // when the register changed.
    bool set_joystick(bool up, bool down, bool left, bool right);
    // JOY1DAT as a stick reads: right in bit 1 and left in bit 9, down as bit
    // 0 differing from bit 1 and up as bit 8 differing from bit 9.
    static u16 stick_word(bool up, bool down, bool left, bool right);
    // The switches of the stick plugged into port 1, as JOY1DAT encodes them;
    // JOY0DAT shows them while one is plugged in and the mouse's counters
    // otherwise, still counting underneath. True when either changed.
    bool set_port1_stick(bool plugged, u16 word);
    // Whether a write to reg starts a blit: BLTSIZE, or BLTSIZH on an ECS
    // Agnus or later.
    bool starts_blit(u32 reg) { return reg == BLTSIZE || (reg == BLTSIZH && has_ecs()); }
    // The size of the blit a write of value to reg starts, reg one that
    // starts_blit takes.
    BlitSize blit_size_of(u32 reg, u16 value) { return blitter_.size_of(reg, value); }
    // For the copper: starts a blit of size, which run_blit then runs. A
    // processor's BLTSIZE write runs its blit itself as far as
    // kWriteBlitWords take it and leaves the rest to run_blit; a tick never
    // runs rows a write is still running. Neither waits for a blit still
    // running: a program waits for BBUSY first, as on the chips.
    // False, starting nothing, while a write or a tick holds the blitter: the
    // copper tries again later and never waits for it.
    bool start_blit(const BlitSize& size) {
        if (!blitter_.try_hold()) {
            return false;
        }
        blit_by_processor_.store_release(0);
        (void)blitter_.start(size);
        blitter_.release();
        return true;
    }
    // Runs the blit started for as many of budget's words as its rows take,
    // taking them off it. As it ends, one the copper started requests BLIT;
    // a processor's has its request come through blit_request_, at
    // blit_end_us or at once if that has passed. True while it has rows
    // left. A tick never runs rows a write is still running.
    bool run_blit(u32& budget) {
        if (!blitter_.busy()) {
            return false;
        }
        const u32 before = budget;
        const u64 from = __builtin_ia32_rdtsc();
        if (blitter_.run(budget)) {
            if (blit_by_processor_.load_acquire() == 0) {
                intreq_.fetch_or(kBlitterInterrupt);
            }
            changed();
        }
        run_ticks_.store(run_ticks_.load() + (__builtin_ia32_rdtsc() - from));
        run_words_.store(run_words_.load() + (before - budget));
        return blitter_.busy();
    }
    // Whether a blit a processor started still has rows for run_blit to
    // run: its BLIT request waits for them, and so does WaitBlit.
    bool processor_blit_running() {
        return blit_by_processor_.load_acquire() != 0 && blitter_.busy();
    }
    // The words run_blit has run so far, and the counter ticks it took, for
    // measurement.
    u64 run_blit_words() { return run_words_.load(); }
    u64 run_blit_ticks() { return run_ticks_.load(); }
    bool blitter_busy() { return blitter_.busy(); }
    void set_blitter_wrap(u32 bytes) { blitter_.set_wrap(bytes); }
    // The words a blit of size would have the blit write.
    BlitWrites blit_writes(const BlitSize& size) { return blitter_.writes(size); }

    u16 dmacon() { return dmacon_.load(); }
    Paula& paula() { return paula_; }
    u16 intena() { return intena_.load(); }
    u16 intreq() { return intreq_.load(); }
    // Raises DSKBLK for a disk read whose time has passed. From any processor.
    void poll_disk_dma(u64 now_us);
    // When the disk read under way raises DSKBLK, ~0 for none. From any
    // processor.
    u64 disk_dma_end_us() {
        return dsk_active_.load_acquire() != 0 ? dsk_end_us_.load_acquire() : ~0ull;
    }
    // When the processor's last blit stops showing BBUSY by time; one with
    // rows left shows it until they are done too.
    u64 blit_end_us() { return blit_end_us_.load(); }
    // Raises BLIT for a processor's blit whose time has passed: the blit
    // runs in memory as BLTSIZE is written, the rows of a bigger big blit
    // later in run_blit, and its request comes as the chips would end it
    // and its rows are done, whatever INTREQ was written meanwhile. A
    // register read raises it, and so does the interrupt that delivers it:
    // until then it shows only among the requests, as blit_request_due has
    // it, so that a handler that starts the next blit and acknowledges the
    // last one keeps the new request however long the host took in between.
    // From any processor.
    void poll_blit(u64 now_us);
    // Sets in INTREQ the audio requests that have come by now_us: a register
    // read does, and so does the interrupt that delivers them. Until then
    // they show only among the requests, as Paula::requests_due has them, so
    // that a handler that writes the next block and acknowledges the last
    // keeps the new request however long the host took. From any processor.
    void poll_audio(u64 now_us) { paula_.raise_requests(intreq_, now_us); }
    // BLIT while a processor's blit has ended by now_us and its request is
    // not raised yet, else 0.
    u16 blit_request_due(u64 now_us) {
        return blit_request_.load_acquire() != 0 && now_us >= blit_end_us_.load_acquire() &&
                       !processor_blit_running()
                   ? kBlitterInterrupt
                   : 0;
    }
    // When the processor's blit under way raises BLIT, ~0 for none, and
    // while it has rows left: their end comes as a change.
    u64 blit_request_us() {
        return blit_request_.load_acquire() != 0 && !processor_blit_running()
                   ? blit_end_us_.load_acquire()
                   : ~0ull;
    }
    // Whether a frame's vertical blank asks for the interrupt, set by
    // software in INTREQ or raised by a frame that its handler has neither
    // cleared nor been entered for.
    bool vertical_blank_pending(u64 frame);
    // Whether the vertical blank interrupt, level 3, reaches the processor
    // in frame: the master bit and VERTB enabled, and vertical_blank_pending.
    // A handler that clears it ends the request until the next frame; one
    // that does not is still entered once a frame.
    bool vertical_blank_requested(u64 frame);
    // The INTREQ bits the autovector of the level, 1 to 6, asks for; 0 for
    // any other level.
    static constexpr u16 level_requests(u32 level) {
        switch (level) {
        case 1: return kTransmitInterrupt | kDiskBlockInterrupt | kSoftInterrupt;
        case 2: return kPortsInterrupt;
        case 3: return kCopperInterrupt | kVerticalBlank | kBlitterInterrupt;
        case 4: return kAudioInterrupts;
        case 5: return kReceiveInterrupt | kDiskSyncInterrupt;
        case 6: return kExternalInterrupt;
        default: return 0;
        }
    }
    // The highest level, 1 to 6, whose bits requests holds above mask, 0 for
    // none.
    static constexpr u32 highest_interrupt_level(u16 requests, u32 mask) {
        for (u32 level = kMaxInterruptLevel; level >= 1; --level) {
            if (level > mask && (requests & level_requests(level)) != 0) {
                return level;
            }
        }
        return 0;
    }
    // Whether a write of bytes at offset reg reaches COP1LC, COP2LC or a
    // COPJMP strobe, which a list's own MOVEs may write as well: the MOVEs
    // the beam has passed come before the processor's write, not after it.
    static constexpr bool steers_the_copper(u32 reg, u32 bytes) {
        return reg < COPJMP2 + 2 && reg + bytes > COP1LCH;
    }
    // The COPJMP strobe that a write of bytes at offset reg ends with, 0 for
    // none: a long write at COPJMP1 strobes COPJMP2 last.
    static constexpr u32 copper_strobe(u32 reg, u32 bytes) {
        for (u32 at = (reg + bytes - 1) & ~1u; at + 2 > reg && at >= COPJMP1; at -= 2) {
            if (at == COPJMP1 || at == COPJMP2) {
                return at;
            }
        }
        return 0;
    }
    // Whether a write of value, bytes wide, at INTENA turns the master bit on.
    static constexpr bool sets_master_enable(u32 reg, u32 bytes, u32 value) {
        constexpr u32 kSet = (kSetClear | kMasterEnable) >> 8;
        const u32 high = bytes == 4 ? value >> 24 : bytes == 2 ? value >> 8 : value;
        return reg == INTENA && (high & kSet) == kSet;
    }
    // Whether a write of value, bytes wide, at offset reg turns copper DMA
    // off: up to it the copper ran with the beam, which it then leaves.
    static constexpr bool stops_the_copper(u32 reg, u32 bytes, u32 value) {
        u32 word = 0;
        if (reg == DMACON && bytes >= 2) {
            word = bytes == 4 ? value >> 16 : value;
        } else if (reg + 2 == DMACON && bytes == 4) {
            word = value & 0xFFFF;
        } else {
            return false;
        }
        return (word & kSetClear) == 0 && (word & (kDmaEnable | kCopperDma)) != 0;
    }
    // Whether a write of bytes at offset reg reaches a register the DMA
    // moves on as the beam goes: a bitplane's or a sprite's pointer, or a
    // bitplane modulo.
    static constexpr bool moves_with_the_beam(u32 reg, u32 bytes) {
        const auto reaches = [reg, bytes](u32 first, u32 end) {
            return reg < end && reg + bytes > first;
        };
        return reaches(BPL1PTH, BPL8PTL + 2) || reaches(BPL1MOD, BPL2MOD + 2) ||
               reaches(SPR0PTH, SPR7PTL + 2);
    }
    // Whether a write of bytes at offset reg reaches a register the display
    // takes for the collisions of a line as the beam comes to it: CLXCON or
    // CLXCON2.
    static constexpr bool changes_collisions(u32 reg, u32 bytes) {
        const auto reaches = [reg, bytes](u32 first, u32 end) {
            return reg < end && reg + bytes > first;
        };
        return reaches(CLXCON, CLXCON + 2) || reaches(CLXCON2, CLXCON2 + 2);
    }
    // Whether a write of bytes at offset reg reaches a register the display
    // takes for a line as the beam comes to it: the display window, the
    // data fetch, BPLCON0 to BPLCON4, FMODE or a colour.
    static constexpr bool shows_from_the_beam(u32 reg, u32 bytes) {
        const auto reaches = [reg, bytes](u32 first, u32 end) {
            return reg < end && reg + bytes > first;
        };
        return reaches(DIWSTRT, DDFSTOP + 2) || reaches(BPLCON0, BPLCON2 + 2) ||
               reaches(BPLCON3, BPLCON3 + 2) || reaches(BPLCON4, BPLCON4 + 2) ||
               reaches(DIWHIGH, DIWHIGH + 2) || reaches(FMODE, FMODE + 2) ||
               reaches(COLOR00, COLOR00 + 2 * kColours);
    }
    // The level 3 handler was entered for frame's request.
    void take_vertical_blank(u64 frame) { vblank_taken_.store(frame); }
    bool copper_dma_on() {
        const u16 needed = kDmaEnable | kCopperDma;
        return (dmacon() & needed) == needed;
    }
    u32 cop1lc() { return long_of(cop1lc_); }
    u32 cop2lc() { return long_of(cop2lc_); }
    u16 copcon() { return copcon_.load(); }
    u16 bplcon0() { return bplcon0_.load(); }
    u16 bplcon1() { return bplcon1_.load(); }
    u16 bplcon2() { return bplcon2_.load(); }
    u16 bplcon3() { return bplcon3_.load(); }
    // Whether the border shows black: BPLCON3's BRDRBLNK, which an ECS
    // Denise or later takes only with BPLCON0's ECSENA.
    bool border_blank() {
        return has_ecs() && (bplcon0() & kEcsEnable) != 0 && (bplcon3() & kBorderBlank) != 0;
    }
    u16 bplcon4() { return bplcon4_.load(); }
    u16 fmode() { return fmode_.load(); }
    u16 diwstrt() { return diwstrt_.load(); }
    u16 diwstop() { return diwstop_.load(); }
    // DIWHIGH as written, masked to the chip set's bits, while it holds; 0
    // once DIWSTRT or DIWSTOP is written after it.
    u16 diwhigh() { return static_cast<u16>(diwhigh_.load()); }
    // The display window as the registers give it.
    WindowEdges window_edges() {
        const u32 high = diwhigh_.load();
        return window_edges_of(diwstrt(), diwstop(), static_cast<u16>(high),
                               (high & kDiwhighSet) != 0);
    }
    u16 ddfstrt() { return ddfstrt_.load(); }
    u16 ddfstop() { return ddfstop_.load(); }
    u16 bpl1mod() { return bpl1mod_.load(); }
    u16 bpl2mod() { return bpl2mod_.load(); }
    // BEAMCON0 as written, or as the chips reset; 0 on an original Agnus,
    // which has no BEAMCON0.
    u16 beamcon0() { return has_beamcon0() ? beamcon0_.load() : 0; }
    // The chips the machine has: ECS unless set otherwise before a program
    // runs. A reset keeps them.
    void set_chipset(Chipset chipset) { chipset_.store(static_cast<u8>(chipset)); }
    Chipset chipset() { return static_cast<Chipset>(chipset_.load()); }
    // Whether the drives turn their disks at turbo speed; real speed unless
    // set otherwise. A reset keeps it.
    void set_floppy_turbo(bool turbo) { floppy_turbo_.store(turbo ? 1 : 0); }
    // The E clock counts a revolution of the disk takes at the standard.
    u64 floppy_revolution(VideoStandard standard) {
        return floppy_revolution_clocks(eclock_hz(standard), floppy_turbo_.load() != 0);
    }
    // VPOSR bits 14 to 8 of the chips at the standard.
    u16 agnus_id(VideoStandard standard) { return agnus_id_of(chipset(), standard); }
    bool has_ecs() { return chipset_at_least(chipset(), Chipset::Ecs); }
    bool has_aga() { return chipset_at_least(chipset(), Chipset::Aga); }
    // BEAMCON0 came with the ECS Agnus.
    bool has_beamcon0() { return has_ecs(); }
    u32 bplpt(u32 index) { return long_of(bplpt_[index % kBitplanes]); }
    // Moves bitplane pointer index on to addr, as the bitplane DMA does.
    void set_bplpt(u32 index, u32 addr);
    u32 sprpt(u32 index) { return long_of(sprpt_[index % kSprites]); }
    // Moves sprite pointer index on to addr, as the sprite DMA does.
    void set_sprpt(u32 index, u32 addr);
    u16 sprpos(u32 index) { return sprpos_[index % kSprites].load(); }
    u16 sprctl(u32 index) { return sprctl_[index % kSprites].load(); }
    u16 sprdata(u32 index) {
        return static_cast<u16>(sprdata_[index % kSprites].load() >> 48);
    }
    u16 sprdatb(u32 index) {
        return static_cast<u16>(sprdatb_[index % kSprites].load() >> 48);
    }
    u64 sprite_data_a(u32 index) { return sprdata_[index % kSprites].load(); }
    u64 sprite_data_b(u32 index) { return sprdatb_[index % kSprites].load(); }
    // Loads a sprite's data registers and arms it, as a DATB then DATA write
    // does.
    void load_sprite_data(u32 index, u64 a, u64 b) {
        const u32 sprite = index % kSprites;
        sprdatb_[sprite].store(b);
        sprdata_[sprite].store(a);
        sprites_armed_.fetch_or(static_cast<u16>(1u << sprite));
    }
    // Whether sprite index is armed: its SPRxDATA written since its SPRxCTL.
    bool sprite_armed(u32 index) { return (sprites_armed_.load() >> (index % kSprites) & 1) != 0; }
    // A bit for each armed sprite, sprite 0's lowest.
    u16 sprites_armed() { return sprites_armed_.load(); }
    bool sprite_dma_on() {
        const u16 needed = kDmaEnable | kSpriteDma;
        return (dmacon() & needed) == needed;
    }
    // Palette entry index as 0xRRGGBB; entries 0 to 31 are all OCS and ECS have.
    u32 colour_rgb(u32 index) { return palette_[index % kPaletteEntries].load(); }
    // Its high 4 bits of each level, 0x0RGB: the whole colour under OCS and ECS.
    u16 colour(u32 index) { return rgb12_of(colour_rgb(index)); }
    // Collision detection (collisions.hpp): CLXCON and CLXCON2 as written,
    // and the CLXDAT bits found since it was last read, which a read of it
    // takes. Only once a program has read CLXDAT are collisions looked for,
    // so that one that never does pays nothing for them; stop_collisions ends
    // that.
    u16 clxcon() { return clxcon_.load(); }
    u16 clxcon2() { return clxcon2_.load(); }
    u16 collisions() { return clxdat_.load(); }
    void add_collisions(u16 bits) { clxdat_.fetch_or(bits); }
    bool collisions_wanted() { return collisions_wanted_.load() != 0; }
    void want_collisions() { collisions_wanted_.store(1); }
    void stop_collisions() { collisions_wanted_.store(0); }

private:
    static constexpr u32 kDiwhighSet = 0x10000;
    static constexpr u16 kDiskStart = 0x8000;   // DSKLEN DMAEN
    static constexpr u16 kDiskWrite = 0x4000;   // DSKLEN WRITE
    static constexpr u16 kDiskLength = 0x3FFF;

    // A location register as its high and low words, written one at a time.
    static u32 long_of(Relaxed<u16>* words) {
        return static_cast<u32>(words[0].load()) << 16 | words[1].load();
    }

    void write_dsklen(u16 value, const VideoNow& video);
    void start_disk_dma(u16 value, const VideoNow& video);
    void write_sprite(u32 reg, u16 value);
    void write_colour(u32 n, u16 value);
    u16 read_colour(u32 n);
    void changed() {
        if (change_ != nullptr) {
            change_(change_ctx_);
        }
    }

    Blitter blitter_;
    Relaxed<u64> run_words_;
    Relaxed<u64> run_ticks_;
    Paula paula_;
    FloppyDrives floppy_;
    Relaxed<u16> dmacon_;
    Relaxed<u16> intena_;
    Relaxed<u16> intreq_;
    Relaxed<u16> adkcon_;
    Relaxed<u64> vblank_cleared_;
    Relaxed<u64> vblank_taken_;
    // When the processor's last blit ends on the chips, in the clock's
    // microseconds.
    Relaxed<u64> blit_end_us_;
    // A processor's blit has ended in memory and its BLIT request waits for
    // blit_end_us_.
    Relaxed<u8> blit_request_;
    // Whether the blit last started was a processor's: its BLIT request is
    // blit_request_'s, which waits for its rows too, not run_blit's.
    Relaxed<u8> blit_by_processor_;
    Relaxed<u16> potgor_;
    Relaxed<u16> joy0dat_;
    Relaxed<u16> joy1dat_;
    Relaxed<u8> port1_plugged_;
    Relaxed<u16> port1_stick_;
    Relaxed<u16> copcon_;
    Relaxed<u16> cop1lc_[2];
    Relaxed<u16> cop2lc_[2];
    Relaxed<u16> bplpt_[kBitplanes][2];
    Relaxed<u16> bplcon0_;
    Relaxed<u16> bplcon1_;
    Relaxed<u16> bplcon2_;
    Relaxed<u16> bplcon3_;
    Relaxed<u16> bplcon4_;
    Relaxed<u16> diwstrt_;
    Relaxed<u16> diwstop_;
    // DIWHIGH, masked, with kDiwhighSet while it holds: a write of DIWSTRT
    // or DIWSTOP after it puts the window back on the old scheme (taken so
    // from HRM Appendix C; the chips' exact rule is unverified).
    Relaxed<u32> diwhigh_;
    Relaxed<u16> ddfstrt_;
    Relaxed<u16> ddfstop_;
    Relaxed<u16> bpl1mod_;
    Relaxed<u16> bpl2mod_;
    Relaxed<u16> sprpt_[kSprites][2];
    Relaxed<u16> sprpos_[kSprites];
    Relaxed<u16> sprctl_[kSprites];
    Relaxed<u64> sprdata_[kSprites];
    Relaxed<u64> sprdatb_[kSprites];
    Relaxed<u16> sprites_armed_;
    Relaxed<u16> beamcon0_;
    Relaxed<u16> fmode_;
    Relaxed<u8> chipset_;
    Relaxed<u8> floppy_turbo_;
    Relaxed<u32> palette_[kPaletteEntries];
    Relaxed<u16> clxcon_;
    Relaxed<u16> clxcon2_;
    Relaxed<u16> clxdat_;
    Relaxed<u8> collisions_wanted_;
    Relaxed<u16> dskpt_[2];
    Relaxed<u16> dsklen_;
    Relaxed<u16> dsksync_;
    u8* chip_memory_;
    WrittenFn written_;
    void* written_ctx_;
    ChangeFn change_;
    void* change_ctx_;
    u32 chip_bytes_;
    bool dsk_armed_;
    Relaxed<u8> dsk_active_;
    bool dsk_write_;
    Relaxed<u64> dsk_end_us_;
};

static_assert(CustomChips::kAudioInterrupts == Paula::kFirstRequest * 0xF);

}
