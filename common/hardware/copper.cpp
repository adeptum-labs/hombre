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

#include "copper.hpp"

#include "../address_map.hpp"
#include "bus_share.hpp"

namespace hombre {

namespace {

// Every line counts colour clocks 0 to 0xE2; NTSC's longer lines are
// taken as the others.
constexpr u32 kLineClocks = kBeamLineClocks;
// The copper wakes from a WAIT 2 colour clocks after the beam reaches its
// place.
constexpr u32 kWakeClocks = 2;
// WAIT and SKIP compare the line's low 8 bits and the colour clock's bits 7
// to 1. Line bit 7 has no enable bit: it is always compared.
constexpr u16 kPositionBits = 0xFFFE;
constexpr u16 kEnableBits = 0x7FFE;
constexpr u16 kAlwaysCompared = 0x8000;
constexpr u16 kLineBits = 0xFF00;
// A WAIT or SKIP whose second word has this bit clear waits for the blitter
// to finish too.
constexpr u16 kBlitterFinishedDisable = 0x8000;
// On an ECS Agnus the copper writes the registers below this one only with
// COPCON's danger bit set.
constexpr u32 kFirstFreeRegister = 0x080;
// An original Agnus never lets the copper below the blitter's registers.
constexpr u32 kFirstDangerRegister = 0x040;
// The normal window, and the overscan one: from the first line bitplane DMA
// fetches to the last a monitor shows, and from low resolution position
// 0x58 to 0x1D8. A low resolution position is two colour clocks.
constexpr u32 kNormalLeft = 0x81;
constexpr u32 kNormalWidth = 320;
constexpr u32 kNormalFirstLine = 0x2C;
constexpr u32 kNtscHeight = 200;
constexpr u32 kPalHeight = 256;
constexpr u32 kOverscanLeft = 0x58;
constexpr u32 kOverscanWidth = 384;
constexpr u32 kPalOverscanFirstLine = 0x1A;
constexpr u32 kPalOverscanHeight = 0x138 - kPalOverscanFirstLine;
constexpr u32 kNtscOverscanFirstLine = 0x15;
constexpr u32 kNtscOverscanHeight = 0x106 - kNtscOverscanFirstLine;
// Window row pixel code for a zero playfield pixel inside the window when
// BPLAM is set: shown in the colour of palette entry 0.
constexpr u32 kWindowZero = kSpritePixelBase + kSpritePalette;
// The plane pixels looked at at a time when a colour write retakes a line's
// palette.
constexpr u32 kPaletteScan = 64;
// The unused register a laced list writes the distance between its line's
// rows into.
constexpr u32 kFieldMarkRegister = 0x1FE;

// A new frame starts with no paired lines.
void clear_pairs(CopperFrame& out) {
    __builtin_memset(out.paired, 0, sizeof out.paired);
    out.laced = false;
}

u32 halved(u32 rgb, bool lisa) { return lisa ? halved_lisa(rgb) : halved_denise(rgb); }

// The colour hold-and-modify makes of pixel value v after held; a select of
// entry 0 without BPLAM is background, COLOR00 as the beam meets it.
u32 ham_step(const BitplaneLine& planes, u32 held, u32 v, u32 background) {
    const u32 r = (v ^ planes.bplam) & 0xFF;
    if (planes.planes > CustomChips::kOcsBitplanes) {
        const u32 level = r >> 2;
        switch (r & 3) {
        case 0: return level == 0 && planes.bplam == 0 ? background : planes.palette[level];
        case 1: return (held & 0xFFFF03) | level << 2;
        case 2: return (held & 0x03FFFF) | level << 18;
        default: return (held & 0xFF03FF) | level << 10;
        }
    }
    const u32 level = r & 0xF;
    switch ((r >> 4) & 3) {
    case 0: return level == 0 && planes.bplam == 0 ? background : planes.palette[level];
    case 1: return (held & 0xFFFF00) | level * 0x11;
    case 2: return (held & 0x00FFFF) | level * 0x110000;
    default: return (held & 0xFF00FF) | level * 0x1100;
    }
}

// The mean of two colours, each level rounded down: the two super high
// resolution pixels of a high resolution column.
constexpr u32 blend(u32 a, u32 b) { return (a & b) + (((a ^ b) & 0xFEFEFE) >> 1); }

// window_row for lines of 7 or 8 planes, hold-and-modify lines and super
// high resolution lines: a colour for each of the line's positions, two to a
// column on a super high resolution line. left is column 0's high resolution
// position.
[[gnu::noinline]] void wide_window_row(const CopperLine& line, const BitplaneLine& planes,
                                       u32 left, u32 columns, u32* rgb,
                                       const SpriteLine& sprites) {
    const u32 fine = planes.shres ? 2 : 1;
    const u32 scale = 2 * fine;
    const u32 data_from = u32{planes.first} * scale;
    const u32 window_from = window_edge(planes.window_start, planes.window_start_fine, scale);
    const u32 inside_from = data_from > window_from ? data_from : window_from;
    const u32 inside_to = window_edge(planes.window_stop, planes.window_stop_fine, scale);
    const u32 start = left * fine;
    u8 values[2 * kMaxWindowColumns];
    u32 held = 0;
    if (planes.ham) {
        // The hold register follows the pixels from the window's first one on.
        const u32 lead_end = start < inside_to ? start : inside_to;
        held = line.colour_at(inside_from / scale / 2);
        for (u32 at = inside_from; at < lead_end;) {
            const u32 left_over = lead_end - at;
            const u32 count = left_over < 2 * kMaxWindowColumns ? left_over
                                                                 : 2 * kMaxWindowColumns;
            plane_pixels(planes, at, count, values);
            for (u32 i = 0; i < count; ++i) {
                held = ham_step(planes, held, values[i], line.colour_at((at + i) / scale / 2));
            }
            at += count;
        }
    }
    plane_pixels(planes, start, columns * fine, values);
    u8 codes[kMaxWindowColumns];
    const bool any_sprite = sprites.count != 0;
    if (any_sprite) {
        u8 cover[kMaxWindowColumns];
        for (u32 x = 0; x < columns; ++x) {
            const u8 a = values[x * fine];
            cover[x] = a != 0 || fine == 1 ? a : values[x * fine + 1];
        }
        __builtin_memset(codes, 0, columns);
        add_sprite_codes(sprites, left, columns, cover, codes);
    }
    const bool masked = planes.bplam != 0;
    const u32 swap = (planes.bplam >> 5) & 1;
    u32 next = 1;
    u32 background = line.segments[0].rgb;
    for (u32 x = 0; x < columns; ++x) {
        const u32 hpos = (left + x) / 4;
        for (; next < line.count && line.segments[next].hpos <= hpos; ++next) {
            background = line.segments[next].rgb;
        }
        u32 shown[2];
        for (u32 k = 0; k < fine; ++k) {
            const u32 pos = start + x * fine + k;
            const u32 v = values[x * fine + k];
            const bool inside = pos >= inside_from && pos < inside_to;
            if (planes.ham) {
                held = inside ? ham_step(planes, held, v, background) : background;
                shown[k] = held;
            } else if (v == 0 && !(masked && inside)) {
                shown[k] = background;
            } else if (planes.half) {
                const u32 n = v & 0x1F;
                const u32 base = n == 0 && !masked ? background : planes.palette[n];
                shown[k] = (((v >> 5) & 1) ^ swap) != 0 ? halved(base, planes.lisa) : base;
            } else {
                shown[k] = planes.palette[v];
            }
        }
        u32 colour = fine == 2 ? blend(shown[0], shown[1]) : shown[0];
        if (any_sprite && codes[x] != 0) {
            colour = sprites.palette[codes[x] - kSpritePixelBase];
        }
        rgb[x] = colour;
    }
}

u16 beam_bits(u64 pos) {
    const u64 line = pos / kLineClocks;
    const u64 hpos = pos % kLineClocks;
    return static_cast<u16>(((line & 0xFF) << 8) | (hpos & 0xFE));
}

// Whether the beam at pos is at or past the place first and second name,
// with the bits second enables.
bool reached(u64 pos, u16 first, u16 second) {
    const u16 enabled = static_cast<u16>((second & kEnableBits) | kAlwaysCompared);
    return (beam_bits(pos) & enabled) >= (first & kPositionBits & enabled);
}

u16 plane_modulo(CustomChips& chips, u32 plane, u32 line, bool bscan2) {
    if (bscan2) {
        return ((line ^ (chips.diwstrt() >> 8)) & 1) == 0 ? chips.bpl1mod() : chips.bpl2mod();
    }
    return plane % 2 == 0 ? chips.bpl1mod() : chips.bpl2mod();
}

// What a line's fetch did as far as its DMA goes: the fetch slots it took,
// the planes it fetched, the colour clocks from its start to its end and
// whether it filled a second row.
struct FetchedPlanes {
    u32 clocks;
    u32 planes;
    u32 span;
    bool paired = false;
};

// Reads a line's planes, as far as it shows them, and moves each pointer on
// past the words it reads; add_modulo adds the modulos at once, as a frame
// without a beam does, and otherwise they wait for the line's fetch to end.
// A word outside chip memory, or in the hardware's addresses within it, reads
// 0; one a processor's blit has yet to write reads as it was before. Paired
// fills second too, each plane's words from from + its distance, and checks
// the blit shadow at the words' own addresses.
template <bool Paired>
FetchedPlanes fetch_planes_impl(const CopperMemory& memory, const BlitShadow* shadow,
                                CustomChips& chips, u32 line, BitplaneLine& out, bool add_modulo,
                                [[maybe_unused]] const u16* distances,
                                [[maybe_unused]] BitplaneLine* second) {
    out.planes = 0;
    if (!in_vertical_window(chips.window_edges(), line)) {
        return FetchedPlanes{};
    }
    const PlaneFetch fetch = plane_fetch(chips);
    begin_line(chips, fetch, out);
    bool paired = false;
    if constexpr (Paired) {
        if (out.planes != 0) {
            for (u32 plane = 0; plane < fetch.planes; ++plane) {
                paired = paired || distances[plane] != 0;
            }
        }
        if (paired) {
            begin_line(chips, fetch, *second);
        }
    }
    const FetchedPlanes done{fetch.planes * (fetch.words >> fetch.factor), fetch.planes,
                             fetch.clocks, paired};
    const u32 width_bytes = 2u << fetch.factor;
    const bool bscan2 = chips.has_aga() && (chips.fmode() & CustomChips::kBscan2) != 0;
    for (u32 plane = 0; plane < fetch.planes; ++plane) {
        const u32 at = chips.bplpt(plane);
        // A wide fetch reads whole 32 or 64-bit words: the pointer's low bits
        // pick nothing.
        // TODO: what Alice adds to misaligned pointers.
        const u32 from = at & ~(width_bytes - 1);
        const BlitShadow* blits =
            shadow != nullptr && shadow->touches(from, from + fetch.words * 2 - 2) ? shadow
                                                                                  : nullptr;
        for (u32 word = 0; out.planes != 0 && word < fetch.words; ++word) {
            u16 value = 0;
            const u32 addr = from + word * 2;
            if ((blits == nullptr || !blits->unwritten(addr, value)) &&
                !memory.read_word(addr, value)) {
                value = 0;
            }
            out.data[plane][word] = value;
        }
        if constexpr (Paired) {
            if (paired) {
                const u32 odd_from = from + distances[plane];
                const BlitShadow* odd_blits =
                    shadow != nullptr &&
                            shadow->touches(odd_from, odd_from + fetch.words * 2 - 2)
                        ? shadow
                        : nullptr;
                for (u32 word = 0; word < fetch.words; ++word) {
                    u16 value = 0;
                    const u32 addr = odd_from + word * 2;
                    if ((odd_blits == nullptr || !odd_blits->unwritten(addr, value)) &&
                        !memory.read_word(addr, value)) {
                        value = 0;
                    }
                    second->data[plane][word] = value;
                }
            }
        }
        u32 step = fetch.words * 2;
        if (add_modulo) {
            step += static_cast<u32>(
                static_cast<i16>(plane_modulo(chips, plane, line, bscan2)));
        }
        chips.set_bplpt(plane, at + step);
    }
    return done;
}

[[gnu::always_inline]] inline FetchedPlanes fetch_planes(
    const CopperMemory& memory, const BlitShadow* shadow, CustomChips& chips, u32 line,
    BitplaneLine& out, bool add_modulo = true, const u16* distances = nullptr,
    BitplaneLine* second = nullptr) {
    if (second != nullptr && distances != nullptr) {
        return fetch_planes_impl<true>(memory, shadow, chips, line, out, add_modulo, distances,
                                       second);
    }
    return fetch_planes_impl<false>(memory, shadow, chips, line, out, add_modulo, nullptr,
                                    nullptr);
}

// The border of line as the registers stand: blanked under BRDRBLNK, the
// background showing only inside the display window.
void take_border(CustomChips& chips, u32 line, CopperLine& out) {
    out.blank = chips.border_blank();
    out.shown_from = 0;
    out.shown_to = 0;
    if (!out.blank) {
        return;
    }
    // A line that fetches no planes never writes BPL1DAT, which opens the
    // window: all of it is border.
    const WindowEdges edges = chips.window_edges();
    if (!in_vertical_window(edges, line) || plane_fetch(chips).planes == 0) {
        return;
    }
    const u32 from = window_edge(edges.start, edges.start_fine, 2);
    const u32 to = window_edge(edges.stop, edges.stop_fine, 2);
    out.shown_from = static_cast<u16>(from);
    out.shown_to = static_cast<u16>(to > from ? to : from);
}

// Blacks out the columns of a blanked line outside the window, left being
// column 0's high resolution position.
void blank_border(const CopperLine& line, u32 left, u32 columns, u32* rgb) {
    if (!line.blank) {
        return;
    }
    const u32 from = line.shown_from > left ? line.shown_from - left : 0;
    const u32 to = line.shown_to > left ? line.shown_to - left : 0;
    const u32 shown_from = from < columns ? from : columns;
    const u32 shown_to = to < columns ? to : columns;
    for (u32 x = 0; x < columns; ++x) {
        if (x < shown_from || x >= shown_to) {
            rgb[x] = 0;
        }
    }
}

}

void CopperBeam::start(const CopperMemory& memory, CustomChips& chips,
                       const StandardTiming& timing, CopperFrame& out, u64 frame) {
    memory_ = memory;
    chips_ = &chips;
    out_ = &out;
    frame_ = frame;
    end_ = u64{timing.lines_per_frame < kCopperMaxLines ? timing.lines_per_frame
                                                        : kCopperMaxLines} *
           kLineClocks;
    pc_ = chips.cop1lc();
    colour_ = chips.colour_rgb(0);
    pos_ = 0;
    line_ = 0;
    fetched_ = 0;
    done_lines_ = 0;
    checked_ = 0;
    pending_planes_ = 0;
    pending_written_ = 0;
    pending_line_ = 0;
    pending_end_ = 0;
    busy_ = 0;
    slot_line_ = ~0u;
    slot_start_ = 0;
    slot_fetch_ = PlaneFetch{};
    skip_ = false;
    stopped_ = false;
    late_before_ = 0;
    held_ = 0;
    held_at_ = 0;
    beam_frame_ = frame;
    released_at_ = ~0ull;
    cap_ = ~0ull;
    field_mark_ = 0;
    for (u16& distance : plane_distance_) {
        distance = 0;
    }
    clear_pairs(out);
    out.lines = static_cast<u32>(end_ / kLineClocks);
    out.instructions = 0;
    out.taken_even = 0;
    out.line[0] = plain_line();
    sprites_.start(memory, chips, timing, out.sprites, out.lines);
    collisions_.restart();
}

void CopperBeam::run_to_line(u32 line) {
    if (out_ != nullptr) {
        run_until(u64{line} * kLineClocks);
    }
}

void CopperBeam::beam_at(u64 frame, u32 line) {
    if (out_ == nullptr || frame < frame_) {
        return;
    }
    beam_frame_ = frame;
    if (frame - frame_ > 1) {
        late_before_ = ~0ull;
    } else {
        const u64 now = (frame - frame_) * end_ + u64{line} * kLineClocks;
        late_before_ = now > end_ / 2 ? now - end_ / 2 : 0;
    }
    if (released_at_ < late_before_) {
        late_before_ = released_at_;
    }
}

void CopperBeam::hold(u16 lines) {
    held_ = lines;
    held_at_ = pos_;
}

void CopperBeam::release() {
    if (held_ != 0 && held_at_ < released_at_) {
        released_at_ = held_at_;
    }
    held_ = 0;
}

u64 CopperBeam::serve(u16 lines, u64 beam_frame) {
    if (out_ == nullptr) {
        return ~0ull;
    }
    u64 from = ~0ull;
    if ((held_ & lines) != 0) {
        from = held_clock();
    } else if ((lines & CustomChips::kVerticalBlank) != 0 && beam_frame > frame_) {
        from = beam_frame * end_;
    }
    if (from != ~0ull) {
        release();
    }
    return from;
}

void CopperBeam::cap_at(u64 clock) {
    const u64 start = frame_ * end_;
    if (out_ == nullptr || clock < start || clock - start >= end_ ||
        clock - start < checked_) {
        cap_ = ~0ull;
        return;
    }
    cap_ = clock - start;
    if (cap_ < released_at_) {
        released_at_ = cap_;
    }
}

void CopperBeam::uncap() {
    cap_ = ~0ull;
}

void CopperBeam::jump(u32 list, u32 line) {
    if (out_ == nullptr) {
        return;
    }
    pc_ = list;
    skip_ = false;
    // A WAIT has moved the copper on to the place it waits for, and one at
    // the end of its list stays where it stopped: the strobe takes it from
    // where the beam is. One held back at a request or a cap goes on from
    // there.
    const u64 at = u64{line} * kLineClocks;
    if (pos_ > at || (held_ == 0 && cap_ == ~0ull)) {
        pos_ = at;
    }
    stopped_ = false;
}

void CopperBeam::finish() {
    if (out_ == nullptr) {
        return;
    }
    release();
    cap_ = ~0ull;
    const u16 lines = hold_lines_;
    hold_lines_ = 0;
    run_until(end_);
    hold_lines_ = lines;
    apply_pending_modulo();
    start_lines_to(out_->lines - 1);
    // A fetch the frame ended before, from a DDFSTRT past the line's end,
    // leaves its line the border as the registers stand.
    for (u32 line = fetched_; line < out_->lines; ++line) {
        take_border(*chips_, line, out_->line[line]);
    }
    done_lines_ = out_->lines;
    collide_lines_to(done_lines_);
    out_ = nullptr;
}

// Runs the instructions the beam reaches before pos, each where the beam is
// when it runs, and the fetches of the lines that start before it. A blit
// the copper started goes on first, within what is left of the blitter's
// words; a copper that waits for it waits up to pos. A copper that waits
// at a request goes no further than that, nor do the fetches.
void CopperBeam::run_until(u64 pos) {
    u64 until = pos < end_ ? pos : end_;
    if (held_ != 0 && held_at_ < until) {
        until = held_at_;
    }
    if (cap_ < until) {
        until = cap_;
    }
    if (chips_->blitter_busy()) {
        (void)chips_->run_blit(blit_words_);
    }
    while (!stopped_ && pos_ < until && out_->instructions < kCopperMaxInstructions) {
        const Step done = step(until);
        if (done == Step::Stop) {
            stopped_ = true;
            break;
        }
        if (done == Step::Stall) {
            if (pos_ < until) {
                pos_ = until;
            }
            break;
        }
        ++out_->instructions;
        if (held_ != 0) {
            held_at_ = pos_;
            if (held_at_ < until) {
                until = held_at_;
            }
            break;
        }
    }
    start_lines_to(static_cast<u32>((until - (until != 0 ? 1 : 0)) / kLineClocks));
    fetch_lines_before(until);
    sprites_.run_to(until);
    // A line is final only once its fetch has had its say too, which a
    // DDFSTRT past the end of the line puts off into the next one.
    u32 left = static_cast<u32>(until / kLineClocks);
    left = left < fetched_ ? left : fetched_;
    if (left > done_lines_) {
        done_lines_ = left;
    }
    collide_lines_to(done_lines_);
}

// The collisions of the lines before last, all of whose sprites and fetches
// are final.
void CopperBeam::collide_lines_to(u32 last) {
    collisions_.run_to(out_->bitplanes, out_->sprites, last, *chips_);
}

// Whether the copper has to wait for the blitter before the instruction:
// a MOVE to a blitter register, or a WAIT or SKIP that waits for it, while
// a blit it started has rows left that the blitter's words do not reach.
bool CopperBeam::waits_for_blitter(u16 first, u16 second) {
    const u32 reg = first & CustomChips::kRegisterMask;
    const bool needs_idle =
        (first & 1) == 0 ? !skip_ && reg >= CustomChips::BLTCON0 && reg <= CustomChips::BLTADAT
                         : (second & kBlitterFinishedDisable) == 0;
    return needs_idle && chips_->blitter_busy() && chips_->run_blit(blit_words_);
}

// The first colour clock from pos on, stepping 2 at a time, whose copper
// memory cycle no plane fetch slot takes.
u64 CopperBeam::first_free_cycle(u64 pos) {
    fetch_lines_before(pos);
    for (;; pos += 2) {
        const u32 line = static_cast<u32>(pos / kLineClocks);
        const u32 hpos = static_cast<u32>(pos % kLineClocks);
        PlaneFetch fetch{};
        u32 start = 0;
        if (slot_line_ == line) {
            fetch = slot_fetch_;
            start = slot_start_;
        } else if (fetched_ <= line && in_vertical_window(chips_->window_edges(), line)) {
            fetch = plane_fetch(*chips_);
            start = fetch_start(*chips_);
        }
        if (!fetch_takes_slot(fetch, start, hpos & ~1u)) {
            return pos;
        }
    }
}

// Runs one instruction, or stalls before it for the blitter or for a plane
// fetch slot that holds the instruction's first fetch at or past until.
CopperBeam::Step CopperBeam::step(u64 until) {
    pos_ = first_free_cycle(pos_);
    if (pos_ >= until) {
        return Step::Stall;
    }
    u16 first = 0;
    u16 second = 0;
    if (!memory_.read_word(pc_, first) || !memory_.read_word(pc_ + 2, second)) {
        return Step::Stop;
    }
    if (waits_for_blitter(first, second)) {
        return Step::Stall;
    }
    pc_ += 4;
    if ((first & 1) == 0) {
        const bool skipped = skip_;
        skip_ = false;
        const Step done = skipped ? Step::Next : move(first & CustomChips::kRegisterMask, second);
        if (done == Step::Stall) {
            // The MOVE stays where it is for the next run.
            pc_ -= 4;
            return done;
        }
        pos_ = first_free_cycle(pos_ + 2) + 2;
        return done;
    }
    pos_ = first_free_cycle(pos_ + 2) + 2;
    if ((second & 1) != 0) {
        skip_ = reached(pos_, first, second);
        return Step::Next;
    }
    skip_ = false;
    return wait(first, second) ? Step::Next : Step::Stop;
}

CopperBeam::Step CopperBeam::move(u32 reg, u16 value) {
    // Below 0x080 the copper needs COPCON's danger bit; an original Agnus
    // never lets it below the blitter's registers (HRM ch. 2 p. 26).
    if (reg < kFirstFreeRegister) {
        const bool danger = (chips_->copcon() & CustomChips::kCopperDanger) != 0;
        if (!danger || (reg < kFirstDangerRegister && !chips_->has_ecs())) {
            return Step::Stop;
        }
    }
    if (reg == CustomChips::COPJMP1 || reg == CustomChips::COPJMP2) {
        pc_ = reg == CustomChips::COPJMP1 ? chips_->cop1lc() : chips_->cop2lc();
        return Step::Next;
    }
    fetch_lines_before(pos_);
    sprites_.run_to(pos_);
    if (CustomChips::changes_collisions(reg, 2)) {
        // The lines the beam has left collide as CLXCON and CLXCON2 were.
        const u32 left = static_cast<u32>(pos_ / kLineClocks);
        collide_lines_to(left < fetched_ ? left : fetched_);
    }
    if (chips_->starts_blit(reg)) {
        if (!chips_->start_blit(chips_->blit_size_of(reg, value))) {
            return Step::Stall;
        }
        (void)chips_->run_blit(blit_words_);
        return Step::Next;
    }
    if (reg == CustomChips::INTREQ && (value & CustomChips::kSetClear) != 0 &&
        pos_ < late_before_) {
        return Step::Next;
    }
    if (honour_marks_ && reg == kFieldMarkRegister) {
        field_mark_ = value;
        return Step::Next;
    }
    chips_->write_word(reg, value, frame_);
    if (reg >= CustomChips::BPL1PTH && reg <= CustomChips::BPL8PTL) {
        plane_distance_[(reg - CustomChips::BPL1PTH) / 4] = field_mark_;
    }
    note_pointer_write(reg);
    if (reg == CustomChips::INTREQ && (value & CustomChips::kSetClear) != 0) {
        const u16 intena = chips_->intena();
        const u16 raised = static_cast<u16>(value & hold_lines_ & intena);
        if ((intena & CustomChips::kMasterEnable) != 0 && raised != 0 &&
            beam_frame_ == frame_) {
            held_ = raised;
        }
    }
    if (reg == CustomChips::COLOR00) {
        change_colour(chips_->colour_rgb(0));
    }
    if (reg > CustomChips::COLOR00 && reg < CustomChips::COLOR00 + 2 * CustomChips::kColours) {
        retake_line_palette();
    }
    return reg != CustomChips::DMACON || chips_->copper_dma_on() ? Step::Next : Step::Stop;
}

// Moves the beam to the first place at or after it the WAIT is satisfied,
// and on by the wake-up. False when the frame ends first.
bool CopperBeam::wait(u16 first, u16 second) {
    const u16 enabled = static_cast<u16>((second & kEnableBits) | kAlwaysCompared);
    const u16 wanted_line = first & kLineBits & enabled;
    for (u64 pos = pos_; pos < end_; pos = (pos / kLineClocks + 1) * kLineClocks) {
        const u16 line = beam_bits(pos) & kLineBits & enabled;
        if (line > wanted_line) {
            pos_ = pos + kWakeClocks;
            return true;
        }
        if (line < wanted_line) {
            continue;
        }
        const u64 line_end = (pos / kLineClocks + 1) * kLineClocks;
        for (u64 at = pos; at < line_end && at < end_; ++at) {
            if (reached(at, first, second)) {
                pos_ = at + kWakeClocks;
                return true;
            }
        }
    }
    return false;
}

CopperLine CopperBeam::plain_line() const {
    CopperLine line{};
    line.count = 1;
    line.segments[0] = CopperSegment{0, colour_};
    return line;
}

// Lines up to last start in the colour the copper last wrote.
void CopperBeam::start_lines_to(u32 last) {
    while (line_ < last && line_ + 1 < out_->lines) {
        out_->line[++line_] = plain_line();
    }
}

// The bitplane fetches of the lines whose fetch starts before the beam
// reaches pos, with the registers as they are. The chips start a line's
// fetch where the beam meets DDFSTRT: a line whose start lies before the
// place the beam had reached when DDFSTRT took its value has none. The
// modulos wait for the fetch to end: one whose end lies before pos is added
// at once, so a register write at pos sees it, and one that ends later waits
// for the next fetch to start.
void CopperBeam::fetch_lines_before(u64 pos) {
    while (fetched_ < out_->lines) {
        const u64 start = u64{fetched_} * kLineClocks + fetch_start(*chips_);
        if (start >= pos) {
            break;
        }
        apply_pending_modulo();
        fetch_line(fetched_++, start >= checked_);
    }
    if (pending_planes_ != 0 && pending_end_ <= pos) {
        apply_pending_modulo();
    }
    if (pos > checked_) {
        checked_ = pos;
    }
}

// The copper wrote reg while the last line's fetch has yet to end. The words
// it reads after a pointer's low half is written move that pointer on.
void CopperBeam::note_pointer_write(u32 reg) {
    if (pending_planes_ == 0 || reg < CustomChips::BPL1PTH || reg > CustomChips::BPL8PTL ||
        (reg & 2) == 0) {
        return;
    }
    const u32 plane = (reg - CustomChips::BPL1PTH) / 4;
    const u32 hpos = static_cast<u32>(pos_ - u64{pending_line_} * kLineClocks);
    pending_written_ |= 1u << plane;
    pending_left_[plane] = plane_bytes_left(slot_fetch_, slot_start_, plane, hpos);
}

// Adds the modulos the registers hold now to the pointers the last fetch left:
// the chips add them as its last fetch of the line ends.
void CopperBeam::apply_pending_modulo() {
    const bool bscan2 = chips_->has_aga() && (chips_->fmode() & CustomChips::kBscan2) != 0;
    for (u32 plane = 0; plane < pending_planes_; ++plane) {
        const bool written = (pending_written_ >> plane & 1) != 0;
        if (written && pending_left_[plane] == 0) {
            continue;
        }
        const u32 step = static_cast<u32>(
            static_cast<i16>(plane_modulo(*chips_, plane, pending_line_, bscan2)));
        chips_->set_bplpt(plane, chips_->bplpt(plane) + step +
                                     (written ? pending_left_[plane] : 0));
    }
    pending_planes_ = 0;
    pending_written_ = 0;
}

// A processor's blits run on to where the line's fetch starts, through the
// line before, which leaves them what its own fetch did not take. A line
// that misses its fetch shows no planes and leaves the pointers as they
// are. The line takes its border as its fetch starts, as it takes its
// window.
void CopperBeam::fetch_line(u32 line, bool started) {
    pixel_shown_ = false;
    blank_to_ = 0;
    start_lines_to(line);
    take_border(*chips_, line, out_->line[line]);
    if (shadow_ != nullptr) {
        shadow_->run_to(frame_ * end_ + u64{line} * kLineClocks + fetch_start(*chips_), busy_);
    }
    if (!started) {
        out_->bitplanes[line].planes = 0;
        busy_ = 0;
        slot_line_ = line;
        slot_start_ = 0;
        slot_fetch_ = PlaneFetch{};
        return;
    }
    FetchedPlanes fetched{};
    if (honour_marks_) {
        fetched = fetch_planes(memory_, shadow_, *chips_, line, out_->bitplanes[line], false,
                               plane_distance_, &out_->odd[line]);
        if (fetched.paired) {
            out_->paired[line] = true;
            out_->laced = true;
        }
    } else {
        fetched = fetch_planes(memory_, shadow_, *chips_, line, out_->bitplanes[line], false);
    }
    busy_ = fetched.clocks;
    slot_line_ = line;
    slot_fetch_ = fetched.planes != 0 ? plane_fetch(*chips_) : PlaneFetch{};
    slot_start_ = fetched.planes != 0 ? fetch_start(*chips_) : 0;
    if (fetched.planes != 0) {
        out_->taken_even += fetch_even_slots(slot_fetch_, slot_start_);
        pending_planes_ = fetched.planes;
        pending_line_ = line;
        pending_end_ = u64{line} * kLineClocks + fetch_start(*chips_) + fetched.span;
    }
}

void CopperBeam::change_colour(u32 colour) {
    const u32 line = static_cast<u32>(pos_ / kLineClocks);
    start_lines_to(line);
    colour_ = colour;
    CopperLine& at = out_->line[line_];
    CopperSegment& last = at.segments[at.count - 1];
    const u8 hpos = static_cast<u8>(pos_ % kLineClocks);
    if (last.rgb == colour) {
        return;
    }
    if (last.hpos == hpos || at.count == kCopperMaxSegments) {
        last.rgb = colour;
        return;
    }
    at.segments[at.count++] = CopperSegment{hpos, colour};
}

// A colour written on a line whose fetch has started counts for the whole
// line, as on the chips, unless a plane pixel has already been output.
void CopperBeam::retake_line_palette() {
    const u32 line = static_cast<u32>(pos_ / kLineClocks);
    if (line >= out_->lines) {
        return;
    }
    BitplaneLine& planes = out_->bitplanes[line];
    if (fetched_ <= line || slot_line_ != line || planes.planes == 0) {
        return;
    }
    const u32 window_from = window_edge(planes.window_start, planes.window_start_fine, 2);
    const u32 data_from = 2u * planes.first;
    const u32 from = data_from > window_from ? data_from : window_from;
    const u32 to = 4u * static_cast<u32>(pos_ % kLineClocks);
    if (pixel_shown_) {
        return;
    }
    // Lists that change colours all along the line come here for each: the
    // pixels already looked at are not looked at again.
    for (u32 at = blank_to_ > from ? blank_to_ : from; at < to;) {
        const u32 left = to - at;
        const u32 count = left < kPaletteScan ? left : kPaletteScan;
        u8 buf[kPaletteScan];
        plane_pixels(planes, at, count, buf);
        for (u32 i = 0; i < count; ++i) {
            if (buf[i] != 0) {
                pixel_shown_ = true;
                return;
            }
        }
        at += count;
        blank_to_ = at;
    }
    take_line_palette(*chips_, planes);
    if (out_->paired[line]) {
        take_line_palette(*chips_, out_->odd[line]);
    }
}

bool CopperMemory::read_word(u32 addr, u16& out) const {
    if ((addr & 1) != 0 || u64{addr} + 2 > size ||
        (addr >= kHardwareStart && addr < kHardwareEnd)) {
        return false;
    }
    using HostWord = u16 __attribute__((may_alias));
    out = __builtin_bswap16(
        __atomic_load_n(reinterpret_cast<const HostWord*>(base + addr), __ATOMIC_RELAXED));
    return true;
}

u32 CopperLine::colour_at(u32 hpos) const {
    u32 colour = segments[0].rgb;
    for (u32 i = 1; i < count && segments[i].hpos <= hpos; ++i) {
        colour = segments[i].rgb;
    }
    return colour;
}

bool CopperLine::operator==(const CopperLine& other) const {
    if (blank != other.blank || shown_from != other.shown_from || shown_to != other.shown_to) {
        return false;
    }
    if (count != other.count) {
        return false;
    }
    for (u32 i = 0; i < count; ++i) {
        if (segments[i] != other.segments[i]) {
            return false;
        }
    }
    return true;
}

u64 BeamPoll::read(u64 now_us, u64 clock, u64 blocks, bool waiting, u64 back, u64 paced) {
    const bool soon = reads_ != 0 && now_us - last_us_ <= kPollUs;
    const bool lost = reads_ != 0 && paced == last_paced_ && blocks - last_blocks_ <= kLostBlocks;
    u64 at = clock;
    if (waiting && !soon && lost) {
        const u64 next = (last_at_ / kLineClocks + 1) * kLineClocks;
        const u64 lag = clock > next ? clock - next : 0;
        if (lag != 0 && lag <= back && (lag > most_ || lag <= left_)) {
            at = next;
            left_ -= lag <= most_ ? lag : 0;
        }
    }
    reads_ = soon || (waiting && lost) ? reads_ + 1 : 1;
    last_us_ = now_us;
    last_at_ = at;
    last_blocks_ = blocks;
    last_paced_ = paced;
    return at;
}

u64 BeamPoll::hold(u64 clocks) {
    if (clocks > most_) {
        return clocks;
    }
    const u64 held = clocks < left_ ? clocks : left_;
    left_ -= held;
    return held;
}

u64 beam_clock(const StandardTiming& timing, u64 frame, u32 line, u32 hpos) {
    const u64 lines = timing.lines_per_frame < kCopperMaxLines ? timing.lines_per_frame
                                                                : kCopperMaxLines;
    return frame * lines * kLineClocks + u64{line} * kLineClocks + hpos;
}

void run_copper_frame(const CopperMemory& memory, CustomChips& chips,
                      const StandardTiming& timing, CopperFrame& out, u64 frame) {
    CopperBeam beam;
    beam.start(memory, chips, timing, out, frame);
    beam.finish();
}

void static_copper_frame(const CopperMemory& memory, CustomChips& chips,
                         const StandardTiming& timing, CopperFrame& out) {
    const u32 lines =
        timing.lines_per_frame < kCopperMaxLines ? timing.lines_per_frame : kCopperMaxLines;
    clear_pairs(out);
    out.lines = lines;
    out.instructions = 0;
    out.taken_even = 0;
    const u32 colour = chips.colour_rgb(0);
    for (u32 line = 0; line < lines; ++line) {
        CopperLine& at = out.line[line];
        at.count = 1;
        at.segments[0] = CopperSegment{0, colour};
        take_border(chips, line, at);
        const FetchedPlanes fetched =
            fetch_planes(memory, nullptr, chips, line, out.bitplanes[line]);
        if (fetched.planes != 0) {
            out.taken_even += fetch_even_slots(plane_fetch(chips), fetch_start(chips));
        }
    }
    SpriteChannels sprites;
    sprites.start(memory, chips, timing, out.sprites, lines);
    sprites.run_to(u64{lines} * kLineClocks);
}

DisplayWindow display_window(VideoStandard standard, bool overscan) {
    const bool pal = standard == VideoStandard::Pal;
    if (overscan) {
        return DisplayWindow{pal ? kPalOverscanFirstLine : kNtscOverscanFirstLine,
                             pal ? kPalOverscanHeight : kNtscOverscanHeight, kOverscanLeft,
                             kOverscanWidth};
    }
    return DisplayWindow{kNormalFirstLine, pal ? kPalHeight : kNtscHeight, kNormalLeft,
                         kNormalWidth};
}

bool needs_overscan(const CopperFrame& frame, VideoStandard standard) {
    const DisplayWindow normal = display_window(standard);
    for (u32 line = 0; line < frame.lines && line < kCopperMaxLines; ++line) {
        const PlaneSpan spans[2] = {plane_span(frame.bitplanes[line]),
                                    sprite_span(frame.sprites[line])};
        for (const PlaneSpan& span : spans) {
            if (span.first == span.stop) {
                continue;
            }
            if (line < normal.first_line || line >= normal.first_line + normal.height ||
                span.first < normal.left || span.stop > normal.left + normal.width) {
                return true;
            }
        }
    }
    return false;
}

void window_row(const CopperLine& line, const BitplaneLine& planes, const DisplayWindow& window,
                u32* rgb, const SpriteLine& sprites) {
    u8 pixels[kMaxWindowColumns];
    const u32 columns = window.columns() < kMaxWindowColumns ? window.columns()
                                                             : kMaxWindowColumns;
    if (planes.planes != 0 &&
        (planes.planes > CustomChips::kOcsBitplanes || planes.ham || planes.shres)) {
        wide_window_row(line, planes, window.left * 2, columns, rgb, sprites);
        blank_border(line, window.left * 2, columns, rgb);
        return;
    }
    plane_pixels(planes, window.left * 2, columns, pixels);
    // The planes' and sprites' colours hold for the line: each is worked out once.
    u32 colours[kWindowZero + 1];
    const bool shown = planes.planes != 0;
    const bool half = shown && planes.half;
    const bool lisa = shown && planes.lisa;
    const bool swap = half && (planes.bplam & 0x20) != 0;
    const bool masked = shown && planes.bplam != 0;
    for (u32 i = 0; i < kPlaneColours; ++i) {
        const u32 full = planes.palette[i];
        if (!half) {
            colours[i] = full;
        } else {
            const u32 dim = halved(full, lisa);
            colours[i] = swap ? dim : full;
            colours[kPlaneColours + i] = swap ? full : dim;
        }
    }
    if (shown && !half && planes.planes == CustomChips::kOcsBitplanes) {
        for (u32 i = 0; i < kPlaneColours; ++i) {
            colours[kPlaneColours + i] = planes.palette[kPlaneColours + i];
        }
    }
    if (sprites.count != 0) {
        add_sprite_pixels(sprites, window.left * 2, columns, pixels);
        for (u32 i = 1; i < kSpriteColours; ++i) {
            colours[kSpritePixelBase + i] = sprites.palette[i];
        }
        if (sprites.odd_offset != 0) {
            for (u32 i = kSpriteColours + 1; i < kSpritePalette; ++i) {
                colours[kSpritePixelBase + i] = sprites.palette[i];
            }
        }
    }
    const u32 left = window.left * 2;
    if (masked) {
        colours[kWindowZero] = colours[0];
        const u32 data_start = 2 * u32{planes.first};
        const u32 window_start = window_edge(planes.window_start, planes.window_start_fine, 2);
        const u32 start = data_start > window_start ? data_start : window_start;
        const u32 stop = window_edge(planes.window_stop, planes.window_stop_fine, 2);
        const u32 zero_from = start > left ? start - left : 0;
        const u32 zero_to = stop > left ? stop - left : 0;
        const u32 zero_end = zero_to < columns ? zero_to : columns;
        for (u32 zero = zero_from < columns ? zero_from : columns; zero < zero_end; ++zero) {
            if (pixels[zero] == 0) {
                pixels[zero] = kWindowZero;
            }
        }
    }
    // A segment's columns at a time, its background as the colour of pixel 0.
    colours[0] = line.segments[0].rgb;
    if (half && !masked) {
        colours[kPlaneColours] = halved(line.segments[0].rgb, lisa);
    }
    u32 x = 0;
    for (u32 next = 1; x < columns; ++next) {
        u32 end = columns;
        if (next < line.count) {
            // Two high resolution columns to a low resolution position, and
            // two of those to a colour clock.
            const u32 from = u32{line.segments[next].hpos} * 4;
            end = from > left + x ? from - left : x;
            end = end < columns ? end : columns;
        }
        for (; x < end; ++x) {
            rgb[x] = colours[pixels[x]];
        }
        if (next < line.count) {
            colours[0] = line.segments[next].rgb;
            if (half && !masked) {
                colours[kPlaneColours] = halved(line.segments[next].rgb, lisa);
            }
        }
    }
    blank_border(line, window.left * 2, columns, rgb);
}

void RowSweep::restart(u32 rows) {
    rows_ = rows;
    if (at_ >= rows) {
        at_ = 0;
    }
    left_ = rows;
}

void RowSweep::restart_at_top(u32 rows) {
    rows_ = rows;
    at_ = 0;
    left_ = rows;
}

u32 RowSweep::next() {
    const u32 row = at_;
    at_ = at_ + 1 < rows_ ? at_ + 1 : 0;
    --left_;
    return row;
}

void WindowTracker::invalidate() {
    for (bool& known : known_) {
        known = false;
    }
}

bool WindowTracker::changed(u32 row, const CopperLine& line, const BitplaneLine& planes,
                            const SpriteLine& sprites) {
    if (row >= kMaxRows) {
        return true;
    }
    if (known_[row] && rows_[row] == line && planes_[row] == planes &&
        sprites_[row] == sprites) {
        return false;
    }
    rows_[row] = line;
    copy_shown(planes_[row], planes);
    copy_shown(sprites_[row], sprites);
    known_[row] = true;
    return true;
}

FrameDraw::Change FrameDraw::finished(u32 rows, bool same_window) {
    taken_ = false;
    if (source_ == Source::Running) {
        // The followed frame is the one just finished: it goes on, or stays
        // drawn, unless it now shows in another window.
        source_ = Source::Whole;
        if (!same_window) {
            sweep_.restart(rows);
        }
        rush_ = !sweep_.done();
        return Change{false, false};
    }
    rush_ = false;
    const bool undrawn = source_ == Source::Whole && !sweep_.done();
    source_ = Source::Whole;
    sweep_.restart(rows);
    return Change{true, undrawn};
}

FrameDraw::Change FrameDraw::follow(u32 rows) {
    if (source_ != Source::Whole || !sweep_.done()) {
        return Change{false, false};
    }
    source_ = Source::Running;
    rush_ = false;
    sweep_.restart_at_top(rows);
    return Change{true, false};
}

void FrameDraw::redraw(u32 rows) {
    taken_ = false;
    if (source_ == Source::Running) {
        sweep_.restart_at_top(rows);
    } else {
        sweep_.restart(rows);
    }
    if (sweep_.done()) {
        rush_ = false;
    }
}

void FrameDraw::reset() {
    sweep_ = RowSweep{};
    source_ = Source::None;
    rush_ = false;
    taken_ = true;
}

bool FrameDraw::take_complete() {
    if (!complete()) {
        return false;
    }
    taken_ = true;
    return true;
}

bool FrameDraw::next(u32 final_rows, u32& row) {
    if (sweep_.done() || (source_ == Source::Running && sweep_.peek() >= final_rows)) {
        return false;
    }
    row = sweep_.next();
    if (sweep_.done()) {
        rush_ = false;
    }
    return true;
}

}
