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

#include "relaxed.hpp"

// The blitter's area-mode copy, from the registers at 0xDFF040. A write of
// BLTSIZE, or of an ECS Agnus's BLTSIZH, starts a blit over the chip memory
// the blitter is given and runs it at once as far as kWriteBlitWords take
// it; run goes on with the rows of a bigger one, as with one the copper
// begins with start, a number of rows at a time, busy until it ends.
// Channels A, B and C fetch from their pointers, or from their data
// registers when disabled, the minterm combines them, and channel D writes
// the result. A and B are shifted with the bits of the previous word
// carried in, and A's first and last words take their masks, BLTADAT's too
// when A is disabled. A disabled B takes BLTBDAT as its write shifted it,
// by BLTCON1's shift then and with zeros shifted in. The modulos step the
// pointers to the next row, descending runs from the bottom right up, and a
// BLTSIZE field of 0 means 64 words or 1024 lines. A fetch or a write
// outside the memory reads zero or reaches nothing, and every pointer still
// moves as the chips leave it. An ECS Agnus's big blits take their height
// from BLTSIZV, which BLTSIZE sets too, and their width from BLTSIZH, which
// starts them: up to 32768 rows of 2048 words, a field of 0 the largest.
// BLTCON0L writes BLTCON0's minterm alone. The blitter takes these
// registers whatever the chip set; CustomChips keeps them from it below ECS.
//
// Line mode, BLTCON1's LINE bit, draws the blit's height in pixels, its width
// unused. Each pixel reads the word at BLTCPT as C, takes BLTADAT through
// both masks shifted right by ASH as A and bit BSH of BLTBDAT, all ones or
// none, as B, and writes the minterm's word: the first pixel to BLTDPT, each
// later one to the word it read. BLTAPT holds the error term: with SIGN clear
// it takes BLTAMOD and the line its sometimes step, with SIGN set BLTBMOD;
// SIGN follows bit 15 of the sum. SUD, SUL and AUL say which way each step
// goes (HRM Table 6-3); a step across moves ASH, and BLTCPT a word as ASH
// wraps, a step to another row moves BLTCPT by BLTCMOD. BSH counts down a
// pixel at a time, and SING draws only the first pixel of each row. The
// pointers, ASH, BSH and SIGN stay as the line leaves them, so another
// BLTSIZE draws on; BLTCON0's channel bits do not matter.
//
// Area fill, IFE and EFE, works on the D output in descending mode: each row
// starts its carry at FCI, a set input bit turns the carry over, and the
// carry runs on into the row's next word, at the next lower address.

namespace hombre {

// The words a blit writes through channel D, in the order it writes them:
// words words a row for rows rows from first, each row step bytes on from
// the one before, down through memory when descending; a step below twice
// the words makes rows overlap. cycles is what the chips take over each
// word. A blit that writes nothing, or a line, whose words are no rectangle,
// has 0 words.
struct BlitWrites {
    u32 first;
    u32 words;
    u32 rows;
    i32 step;
    bool descending;
    u32 cycles;
};

// The size of a blit: words a row, and rows, which a line draws as pixels.
struct BlitSize {
    u32 words;
    u32 rows;

    bool operator==(const BlitSize&) const = default;
};

// The largest blit BLTSIZE asks for, with fields of 0, and the largest an
// ECS Agnus's BLTSIZV and BLTSIZH ask for.
inline constexpr BlitSize kLargestBltsize{64, 1024};
inline constexpr BlitSize kLargestBigBlit{2048, 32768};

// The words of its blit a processor's write of BLTSIZE or BLTSIZH runs at
// once: those of the largest blit BLTSIZE asks for. Every such blit, and
// every line, up to 32768 pixels of 2 words, ends with its write; the rows
// of a bigger big blit run on in run, a number at a time, as the copper's
// do.
inline constexpr u32 kWriteBlitWords = kLargestBltsize.words * kLargestBltsize.rows;

// The size a BLTSIZE value asks for: the width in bits 5 to 0, the height
// in bits 15 to 6, a field of 0 being the largest.
constexpr BlitSize bltsize_of(u16 value) {
    const u32 words = value & 0x3Fu;
    const u32 rows = value >> 6;
    return BlitSize{words != 0 ? words : kLargestBltsize.words,
                    rows != 0 ? rows : kLargestBltsize.rows};
}

class Blitter {
public:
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

    void reset();
    // The chip memory the blits work on, from address 0.
    void set_memory(u8* base, u32 size);
    // Called with each row D stored, which may have been code.
    void set_written_hook(void (*written)(void* ctx, u32 address, u32 bytes), void* ctx) {
        written_ = written;
        written_ctx_ = ctx;
    }
    // Pointers drive only the address bits below bytes, a power of two, so
    // that what points past it wraps, as on the chips; 0 for all of them.
    void set_wrap(u32 bytes) { ignored_.store(bytes == 0 ? 0 : ~(bytes - 1)); }
    // Writes one of the registers. A BLTSIZE or BLTSIZH write starts a blit,
    // area or line, in place of any still running, and runs it as far as
    // kWriteBlitWords take it; true says it started one, and busy says
    // whether run has rows of it left.
    bool write_word(u32 reg, u16 value);
    // The size of the blit a write of value to reg, BLTSIZE or BLTSIZH,
    // starts: BLTSIZH's height is the one BLTSIZV or BLTSIZE set last.
    BlitSize size_of(u32 reg, u16 value);
    // Starts the blit of size a write asks for, without running any of it:
    // run does, a part at a time; true says it started.
    bool start(const BlitSize& size);
    // Runs whole rows of the blit started, or whole pixels of a line, as
    // long as their words fit in budget, and takes the words it ran off it;
    // the pointers, the shifters and BZERO stand as the chip would leave
    // them. True when this call ended the blit. One that comes while a
    // BLTSIZE write or another run works on the blit runs nothing.
    bool run(u32& budget);
    // Takes the blit for whoever starts or runs it, without waiting: false
    // while a write or a run holds it. release gives it back. The copper
    // takes it so, for it holds a lock that a run's caller takes too.
    bool try_hold();
    void release();
    // Whether a blit started has rows left, as DMACONR's BBUSY shows. Acquired:
    // a processor that sees it end sees the words it wrote and BZERO.
    bool busy() { return rows_left_.load_acquire() != 0; }
    // The colour clocks the chips take over the blit last started, with no
    // other DMA competing: HRM Table 6-2's cycles a word for the channels
    // BLTCON0 uses, or 4 a pixel for a line.
    u32 cycles();
    // The words a blit of size started now would have the blit write, as the
    // registers stand.
    BlitWrites writes(const BlitSize& size);
    // Whether every result word of the last blit was zero, as DMACONR's
    // BZERO shows.
    bool zero() { return zero_.load() != 0; }
    // The address the pointer register of PTH reg, one of the BLTxPTH
    // constants, holds now.
    u32 pointer(u32 reg);

private:
    bool read_chip_word(u32 addr, u16& out) const;
    void write_chip_word(u32 addr, u16 value) const;
    void set_pointer(u32 reg, u32 addr);
    // A blit between two runs: its rows left, pixels for a line, the
    // shifters' last words, whether every word so far was zero, and whether
    // a single-pixel line has drawn the pixel of the row it is in.
    struct Progress {
        u32 rows;
        u16 carry_a;
        u16 carry_b;
        bool zero;
        bool row_drawn;
    };
    bool line_mode();
    void take_size(const BlitSize& size);
    // Runs the blit as run does, with run_held_ taken.
    bool run_taken(u32& budget);
    void run_rows(Progress& progress, u32& budget);
    void run_line(Progress& progress, u32& budget);

    Relaxed<u16> con0_;
    Relaxed<u16> con1_;
    Relaxed<u16> afwm_;
    Relaxed<u16> alwm_;
    // C, B, A and D pointers, high word first.
    Relaxed<u16> pointers_[4][2];
    // The size of the blit last started.
    Relaxed<u32> words_;
    Relaxed<u32> rows_;
    // The height BLTSIZH starts a blit with: BLTSIZV's, or the last blit's
    // (the chips keep one height register; unverified on an ECS Agnus).
    Relaxed<u32> height_;
    // C, B, A and D modulos.
    Relaxed<u16> modulos_[4];
    // C, B and A data registers, and B's as its write shifted it.
    Relaxed<u16> data_[3];
    Relaxed<u16> bhold_;
    Relaxed<u8> zero_;
    // The address bits a pointer does not drive.
    mutable Relaxed<u32> ignored_;
    void (*written_)(void* ctx, u32 address, u32 bytes);
    void* written_ctx_;
    // The blit started by start, as Progress has it; 0 rows for none.
    Relaxed<u32> rows_left_;
    Relaxed<u16> carry_a_;
    Relaxed<u16> carry_b_;
    Relaxed<u8> running_zero_;
    Relaxed<u8> row_drawn_;
    Relaxed<u8> line_;
    // Set while a run, or a BLTSIZE write starting and running a blit,
    // works on the blit: two at once would run the same rows twice.
    Relaxed<u8> run_held_;
    u8* base_;
    u32 size_;
};

}
