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

#include "blitter.hpp"

#include "../address_map.hpp"

namespace hombre {

namespace {

constexpr u16 kPointerMask = 0xFFFE;
constexpr u16 kModuloMask = 0xFFFE;

constexpr u32 kMintermMask = 0x00FF;
constexpr u32 kBltsizvMask = 0x7FFF;
constexpr u32 kBltsizhMask = 0x07FF;
constexpr u32 kShiftShift = 12;
constexpr u32 kShiftMask = 0x0F;
constexpr u16 kUseA = 0x0800;
constexpr u16 kUseB = 0x0400;
constexpr u16 kUseC = 0x0200;
constexpr u16 kUseD = 0x0100;

constexpr u16 kDescending = 0x0002;
constexpr u16 kLineMode = 0x0001;
// BLTCON1 in line mode: SIGN, SUD, SUL and AUL, and SING.
constexpr u16 kLineSign = 0x0040;
constexpr u16 kSometimesUpDown = 0x0010;
constexpr u16 kSometimesUpLeft = 0x0008;
constexpr u16 kAlwaysUpLeft = 0x0004;
constexpr u16 kLineSingle = 0x0002;
// A pixel takes the words of BLTSIZE's width 2, and 4 colour clocks.
constexpr u32 kLineWordsPerPixel = 2;
constexpr u32 kLineCycles = 4;
static_assert(kLargestBigBlit.rows * kLineWordsPerPixel <= kWriteBlitWords,
              "a processor's line ends with its write");
// FCI, and IFE and EFE, the inclusive and exclusive fills; FCI alone fills
// nothing.
constexpr u16 kFillCarry = 0x0004;
constexpr u16 kInclusiveFill = 0x0008;
constexpr u16 kFillModes = 0x0018;

// C, B, A and D, in the order their registers come.
constexpr u32 kChannelC = 0;
constexpr u32 kChannelB = 1;
constexpr u32 kChannelA = 2;
constexpr u32 kChannelD = 3;

// The minterm's bit for each value of A, B and C, A the highest: bit 7 for
// A, B and C all set, down to bit 0 for none. Each of the eight terms takes
// the bits whose A, B and C have its values, all sixteen at once.
u16 combine(u32 minterm, u16 a, u16 b, u16 c) {
    const u32 ua = a;
    const u32 ub = b;
    const u32 uc = c;
    const u32 na = ~ua;
    const u32 nb = ~ub;
    const u32 nc = ~uc;
    u32 result = 0;
    if ((minterm & 0x80) != 0) {
        result |= ua & ub & uc;
    }
    if ((minterm & 0x40) != 0) {
        result |= ua & ub & nc;
    }
    if ((minterm & 0x20) != 0) {
        result |= ua & nb & uc;
    }
    if ((minterm & 0x10) != 0) {
        result |= ua & nb & nc;
    }
    if ((minterm & 0x08) != 0) {
        result |= na & ub & uc;
    }
    if ((minterm & 0x04) != 0) {
        result |= na & ub & nc;
    }
    if ((minterm & 0x02) != 0) {
        result |= na & nb & uc;
    }
    if ((minterm & 0x01) != 0) {
        result |= na & nb & nc;
    }
    return static_cast<u16>(result);
}

// The shifted word, with the bits shifted out of the last one carried in.
// Descending mode shifts the other way, as the blitter runs the other way.
u16 shifted(u16 word, u16& carry, u32 shift, bool descending) {
    if (shift == 0) {
        return word;
    }
    const u16 out = descending
                        ? static_cast<u16>((word << shift) | (carry >> (16 - shift)))
                        : static_cast<u16>((word >> shift) | (carry << (16 - shift)));
    carry = word;
    return out;
}

// The fill carry through a word, bit 0 first: a set input bit turns it
// over, and the output is the carry, the input bit too when inclusive. The
// caller carries it on to the next word of the row.
u16 filled(u16 input, bool inclusive, bool& carry) {
    u16 out = 0;
    for (u32 bit = 0; bit < 16; ++bit) {
        const u16 mask = static_cast<u16>(1u << bit);
        const bool set = (input & mask) != 0;
        if (set) {
            carry = !carry;
        }
        if (carry || (inclusive && set)) {
            out = static_cast<u16>(out | mask);
        }
    }
    return out;
}

// HRM Table 6-2's cycles a word for the channels BLTCON0 uses: two to
// start with; B adds one, and C and D together another. A comes free.
u32 cycles_per_word(u16 con0) {
    static constexpr u8 kCyclesPerWord[16] = {2, 2, 2, 3, 3, 3, 3, 4, 2, 2, 2, 3, 3, 3, 3, 4};
    return kCyclesPerWord[(con0 >> 8) & 0xF];
}

u32 step(u32 addr, bool descending) {
    return descending ? addr - 2 : addr + 2;
}

// The modulo moves the pointer on to the next row; descending runs back
// through memory, so it takes the same modulo the other way.
u32 next_row(u32 addr, u16 modulo, bool descending) {
    const u32 delta = static_cast<u32>(static_cast<i16>(modulo));
    return descending ? addr - delta : addr + delta;
}

// A step across moves the pixel's bit within its word, and the pointer a
// word on as the bit wraps.
void step_across(u32& addr, u32& ash, bool left) {
    if (!left && ash == 15) {
        ash = 0;
        addr += 2;
    } else if (left && ash == 0) {
        ash = 15;
        addr -= 2;
    } else {
        ash = left ? ash - 1 : ash + 1;
    }
}

// A step to another row moves the pointer by BLTCMOD, up or down.
u32 step_row(u32 addr, u16 modulo, bool up) {
    const u32 delta = static_cast<u32>(static_cast<i16>(modulo));
    return up ? addr - delta : addr + delta;
}

}

void Blitter::reset() {
    con0_.store(0);
    con1_.store(0);
    afwm_.store(0);
    alwm_.store(0);
    for (auto& pointer : pointers_) {
        for (Relaxed<u16>& word : pointer) {
            word.store(0);
        }
    }
    take_size(kLargestBltsize);
    for (Relaxed<u16>& modulo : modulos_) {
        modulo.store(0);
    }
    for (Relaxed<u16>& data : data_) {
        data.store(0);
    }
    bhold_.store(0);
    zero_.store(0);
    ignored_.store(0);
    written_ = nullptr;
    written_ctx_ = nullptr;
    rows_left_.store(0);
    carry_a_.store(0);
    carry_b_.store(0);
    running_zero_.store(0);
    row_drawn_.store(0);
    line_.store(0);
    run_held_.store(0);
    base_ = nullptr;
    size_ = 0;
}

void Blitter::set_memory(u8* base, u32 size) {
    base_ = base;
    size_ = size;
}

u32 Blitter::pointer(u32 reg) {
    const u32 channel = (reg - BLTCPTH) / 4;
    return static_cast<u32>(pointers_[channel % 4][0].load()) << 16 |
           pointers_[channel % 4][1].load();
}

void Blitter::set_pointer(u32 reg, u32 addr) {
    const u32 channel = (reg - BLTCPTH) / 4;
    pointers_[channel % 4][0].store(static_cast<u16>(addr >> 16));
    pointers_[channel % 4][1].store(static_cast<u16>(addr) & kPointerMask);
}

bool Blitter::read_chip_word(u32 addr, u16& out) const {
    addr &= ~ignored_.load();
    if (base_ == nullptr || (addr & 1) != 0 || u64{addr} + 2 > size_ ||
        (addr >= kHardwareStart && addr < kHardwareEnd)) {
        return false;
    }
    using HostWord = u16 __attribute__((may_alias));
    out = __builtin_bswap16(
        __atomic_load_n(reinterpret_cast<const HostWord*>(base_ + addr), __ATOMIC_RELAXED));
    return true;
}

void Blitter::write_chip_word(u32 addr, u16 value) const {
    addr &= ~ignored_.load();
    if (base_ == nullptr || (addr & 1) != 0 || u64{addr} + 2 > size_ ||
        (addr >= kHardwareStart && addr < kHardwareEnd)) {
        return;
    }
    using HostWord = u16 __attribute__((may_alias));
    __atomic_store_n(reinterpret_cast<HostWord*>(base_ + addr), __builtin_bswap16(value),
                     __ATOMIC_RELAXED);
}

bool Blitter::write_word(u32 reg, u16 value) {
    switch (reg) {
        case BLTCON0:
            con0_.store(value);
            return false;
        case BLTCON1:
            con1_.store(value);
            return false;
        case BLTAFWM:
            afwm_.store(value);
            return false;
        case BLTALWM:
            alwm_.store(value);
            return false;
        case BLTSIZE:
        case BLTSIZH: {
            // The processor's blit runs as far as kWriteBlitWords take it,
            // all of it unless it is a bigger big blit, whose rows left run
            // on in run. It takes the place of a blit still running, as a
            // write while BBUSY shows spoils that one on the chips. A run on
            // another processor, at most a tick's words, ends first; one that
            // comes in on this processor meanwhile finds the blit taken.
            // Only a write waits for the run, and the one it waits for ends
            // within a tick's words: no run, and no start by the copper,
            // waits for anything.
            while (!try_hold()) {
                __builtin_ia32_pause();
            }
            (void)start(size_of(reg, value));
            u32 budget = kWriteBlitWords;
            (void)run_taken(budget);
            release();
            return true;
        }
        case BLTCON0L:
            // The minterm alone; the shifts and channels stay.
            con0_.store(static_cast<u16>((con0_.load() & ~kMintermMask) | (value & kMintermMask)));
            return false;
        case BLTSIZV: {
            const u32 rows = value & kBltsizvMask;
            height_.store(rows != 0 ? rows : kLargestBigBlit.rows);
            return false;
        }
        case BLTCMOD:
        case BLTBMOD:
        case BLTAMOD:
        case BLTDMOD:
            modulos_[(reg - BLTCMOD) / 2].store(value & kModuloMask);
            return false;
        case BLTBDAT: {
            // B shifts its data as it is written, with zeros shifted in:
            // neither the word written before nor the last one B fetched
            // is carried in.
            const u16 con1 = con1_.load();
            u16 carry = 0;
            bhold_.store(shifted(value, carry, (con1 >> kShiftShift) & kShiftMask,
                                 (con1 & kDescending) != 0));
            data_[kChannelB].store(value);
            return false;
        }
        case BLTCDAT:
        case BLTADAT:
            data_[(reg - BLTCDAT) / 2].store(value);
            return false;
        default:
            if (reg >= BLTCPTH && reg <= BLTDPTL) {
                const bool low = (reg & 2) != 0;
                pointers_[(reg - BLTCPTH) / 4][low ? 1 : 0].store(low ? value & kPointerMask
                                                                     : value);
            }
            return false;
    }
}

BlitSize Blitter::size_of(u32 reg, u16 value) {
    if (reg != BLTSIZH) {
        return bltsize_of(value);
    }
    // A field of 0 taken as the largest, as BLTSIZE's is.
    const u32 words = value & kBltsizhMask;
    return BlitSize{words != 0 ? words : kLargestBigBlit.words, height_.load()};
}

bool Blitter::line_mode() {
    return (con1_.load() & kLineMode) != 0;
}

u32 Blitter::cycles() {
    const u32 rows = rows_.load();
    if (line_mode()) {
        return rows * kLineCycles;
    }
    return rows * words_.load() * cycles_per_word(con0_.load());
}

BlitWrites Blitter::writes(const BlitSize& size) {
    const u16 con0 = con0_.load();
    const i32 modulo = static_cast<i16>(modulos_[kChannelD].load());
    if ((con0 & kUseD) == 0 || line_mode()) {
        return BlitWrites{};
    }
    return BlitWrites{pointer(BLTDPTH) & ~ignored_.load(),
                      size.words,
                      size.rows,
                      static_cast<i32>(size.words * 2) + modulo,
                      (con1_.load() & kDescending) != 0,
                      cycles_per_word(con0)};
}

void Blitter::take_size(const BlitSize& size) {
    words_.store(size.words);
    rows_.store(size.rows);
    height_.store(size.rows);
}

bool Blitter::start(const BlitSize& size) {
    take_size(size);
    carry_a_.store(0);
    carry_b_.store(0);
    running_zero_.store(1);
    row_drawn_.store(0);
    line_.store(line_mode() ? 1 : 0);
    rows_left_.store_release(size.rows);
    return true;
}

bool Blitter::run(u32& budget) {
    // A run that comes while another works on the blit leaves its rows to
    // that one: a tick in the middle of a processor's BLTSIZE write would
    // run the same rows again, and a fill run twice over its own rows
    // comes out striped.
    if (!try_hold()) {
        return false;
    }
    const bool ended = run_taken(budget);
    release();
    return ended;
}

bool Blitter::try_hold() {
    if (run_held_.exchange(1) != 0) {
        return false;
    }
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    return true;
}

void Blitter::release() {
    run_held_.store_release(0);
}

bool Blitter::run_taken(u32& budget) {
    // Acquired: a processor's write on another core may have started it.
    Progress progress{rows_left_.load_acquire(), carry_a_.load(), carry_b_.load(),
                      running_zero_.load() != 0, row_drawn_.load() != 0};
    if (progress.rows == 0) {
        return false;
    }
    if (line_.load() != 0) {
        run_line(progress, budget);
    } else {
        run_rows(progress, budget);
    }
    carry_a_.store(progress.carry_a);
    carry_b_.store(progress.carry_b);
    running_zero_.store(progress.zero ? 1 : 0);
    row_drawn_.store(progress.row_drawn ? 1 : 0);
    if (progress.rows != 0) {
        rows_left_.store_release(progress.rows);
        return false;
    }
    // BZERO before the end, so that a processor that sees BBUSY clear sees
    // it, and the words written, with it.
    zero_.store(progress.zero ? 1 : 0);
    rows_left_.store_release(0);
    return true;
}

// Runs the rows of progress while their words fit in budget.
void Blitter::run_rows(Progress& progress, u32& budget) {
    u32 rows = progress.rows;
    const u16 con0 = con0_.load();
    const u16 con1 = con1_.load();
    const u32 words = words_.load();
    const u32 minterm = con0 & kMintermMask;
    const u32 ashift = (con0 >> kShiftShift) & kShiftMask;
    const u32 bshift = (con1 >> kShiftShift) & kShiftMask;
    const bool use_a = (con0 & kUseA) != 0;
    const bool use_b = (con0 & kUseB) != 0;
    const bool use_c = (con0 & kUseC) != 0;
    const bool use_d = (con0 & kUseD) != 0;
    const bool descending = (con1 & kDescending) != 0;
    const bool fill = descending && (con1 & kFillModes) != 0;
    const bool inclusive = (con1 & kInclusiveFill) != 0;
    const bool fill_carry = (con1 & kFillCarry) != 0;

    u32 apt = pointer(BLTAPTH);
    u32 bpt = pointer(BLTBPTH);
    u32 cpt = pointer(BLTCPTH);
    u32 dpt = pointer(BLTDPTH);
    const u16 amod = modulos_[kChannelA].load();
    const u16 bmod = modulos_[kChannelB].load();
    const u16 cmod = modulos_[kChannelC].load();
    const u16 dmod = modulos_[kChannelD].load();
    const u16 afwm = afwm_.load();
    const u16 alwm = alwm_.load();
    bool zero = progress.zero;
    // The shifters keep their last word from one row to the next.
    u16 carry_a = progress.carry_a;
    u16 carry_b = progress.carry_b;

    for (; rows > 0 && budget >= words; --rows, budget -= words) {
        bool carry = fill_carry;
        const u32 row_d = dpt;
        for (u32 column = 0; column < words; ++column) {
            // A disabled still takes its masks and its shift, from BLTADAT.
            u16 a = data_[kChannelA].load();
            if (use_a) {
                a = 0;
                read_chip_word(apt, a);
                apt = step(apt, descending);
            }
            if (column == 0) {
                a = static_cast<u16>(a & afwm);
            }
            if (column + 1 == words) {
                a = static_cast<u16>(a & alwm);
            }
            a = shifted(a, carry_a, ashift, descending);
            // B disabled takes BLTBDAT as its write shifted it.
            u16 b = bhold_.load();
            if (use_b) {
                b = 0;
                read_chip_word(bpt, b);
                bpt = step(bpt, descending);
                b = shifted(b, carry_b, bshift, descending);
            }
            u16 c = data_[kChannelC].load();
            if (use_c) {
                c = 0;
                read_chip_word(cpt, c);
                cpt = step(cpt, descending);
            }
            u16 d = combine(minterm, a, b, c);
            if (fill) {
                d = filled(d, inclusive, carry);
            }
            zero = zero && (d == 0);
            if (use_d) {
                write_chip_word(dpt, d);
                dpt = step(dpt, descending);
            }
        }
        if (use_d && written_ != nullptr) {
            const u32 low = descending ? row_d - 2 * (words - 1) : row_d;
            written_(written_ctx_, low & ~ignored_.load(), 2 * words);
        }
        if (use_a) {
            apt = next_row(apt, amod, descending);
        }
        if (use_b) {
            bpt = next_row(bpt, bmod, descending);
        }
        if (use_c) {
            cpt = next_row(cpt, cmod, descending);
        }
        if (use_d) {
            dpt = next_row(dpt, dmod, descending);
        }
    }

    set_pointer(BLTAPTH, apt);
    set_pointer(BLTBPTH, bpt);
    set_pointer(BLTCPTH, cpt);
    set_pointer(BLTDPTH, dpt);
    progress = Progress{rows, carry_a, carry_b, zero, progress.row_drawn};
}

// Runs the pixels of a line while their words fit in budget.
void Blitter::run_line(Progress& progress, u32& budget) {
    const u16 con0 = con0_.load();
    const u16 con1 = con1_.load();
    const u32 minterm = con0 & kMintermMask;
    u32 ash = (con0 >> kShiftShift) & kShiftMask;
    u32 bsh = (con1 >> kShiftShift) & kShiftMask;
    bool sign = (con1 & kLineSign) != 0;
    const bool sing = (con1 & kLineSingle) != 0;
    const bool sometimes_row = (con1 & kSometimesUpDown) != 0;
    const bool sometimes_up_left = (con1 & kSometimesUpLeft) != 0;
    const bool always_up_left = (con1 & kAlwaysUpLeft) != 0;
    const u16 pixel = static_cast<u16>(data_[kChannelA].load() & afwm_.load() & alwm_.load());
    const u16 texture = data_[kChannelB].load();
    const u16 amod = modulos_[kChannelA].load();
    const u16 bmod = modulos_[kChannelB].load();
    const u16 cmod = modulos_[kChannelC].load();
    u32 apt = pointer(BLTAPTH);
    u32 cpt = pointer(BLTCPTH);
    u32 dpt = pointer(BLTDPTH);
    bool zero = progress.zero;
    bool row_drawn = progress.row_drawn;
    u32 told = 0;
    bool telling = false;

    u32 pixels = progress.rows;
    for (; pixels > 0 && budget >= kLineWordsPerPixel; --pixels, budget -= kLineWordsPerPixel) {
        u16 c = 0;
        read_chip_word(cpt, c);
        u16 a = static_cast<u16>(pixel >> ash);
        if (sing && row_drawn) {
            a = 0;
        }
        const u16 b = ((texture >> bsh) & 1) != 0 ? 0xFFFF : 0;
        const u16 d = combine(minterm, a, b, c);
        zero = zero && d == 0;
        write_chip_word(dpt, d);
        if (written_ != nullptr) {
            const u32 at = dpt & ~ignored_.load();
            if (telling && at != told) {
                written_(written_ctx_, told, 2);
            }
            told = at;
            telling = true;
        }
        row_drawn = true;
        if (!sign) {
            apt += static_cast<u32>(static_cast<i16>(amod));
            if (sometimes_row) {
                cpt = step_row(cpt, cmod, sometimes_up_left);
                row_drawn = false;
            } else {
                step_across(cpt, ash, sometimes_up_left);
            }
        } else {
            apt += static_cast<u32>(static_cast<i16>(bmod));
        }
        if (sometimes_row) {
            step_across(cpt, ash, always_up_left);
        } else {
            cpt = step_row(cpt, cmod, always_up_left);
            row_drawn = false;
        }
        sign = (apt & 0x8000) != 0;
        bsh = (bsh - 1) & kShiftMask;
        dpt = cpt;
    }
    if (written_ != nullptr && telling) {
        written_(written_ctx_, told, 2);
    }
    set_pointer(BLTAPTH, apt);
    set_pointer(BLTCPTH, cpt);
    set_pointer(BLTDPTH, dpt);
    con0_.store(static_cast<u16>((con0 & 0x0FFF) | (ash << kShiftShift)));
    con1_.store(static_cast<u16>((con1 & 0x0FBF) | (bsh << kShiftShift) |
                                 (sign ? kLineSign : 0)));
    progress = Progress{pixels, progress.carry_a, progress.carry_b, zero, row_drawn};
}

}
