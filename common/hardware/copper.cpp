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

#include "address_map.hpp"

namespace hombre {

namespace {

// Every line counts colour clocks 0 to 0xE2; NTSC's longer lines are
// taken as the others.
constexpr u32 kLineClocks = 227;
// An instruction takes two fetches of two colour clocks each, and the
// copper wakes from a WAIT a fetch after the beam reaches its place.
constexpr u32 kInstructionClocks = 4;
constexpr u32 kWakeClocks = 2;
// WAIT and SKIP compare the line's low 8 bits and the colour clock's bits 7
// to 1. Line bit 7 has no enable bit: it is always compared.
constexpr u16 kPositionBits = 0xFFFE;
constexpr u16 kEnableBits = 0x7FFE;
constexpr u16 kAlwaysCompared = 0x8000;
constexpr u16 kLineBits = 0xFF00;
// On an ECS Agnus the copper writes the registers below this one only with
// COPCON's danger bit set.
constexpr u32 kFirstFreeRegister = 0x080;
// Pixel x of a low resolution line shows colour clock (x + 0x81) / 2.
constexpr u32 kWindowLeft = 0x81;
constexpr u32 kNormalFirstLine = 0x2C;
constexpr u32 kNtscHeight = 200;
constexpr u32 kPalHeight = 256;

u32 rgb_of(u16 colour) {
    const u32 red = ((colour >> 8) & 0xF) * 0x11;
    const u32 green = ((colour >> 4) & 0xF) * 0x11;
    const u32 blue = (colour & 0xF) * 0x11;
    return (red << 16) | (green << 8) | blue;
}

class CopperRun {
public:
    CopperRun(const CopperMemory& memory, CustomChips& chips, const StandardTiming& timing,
              CopperFrame& out, u64 frame)
        : memory_(memory),
          chips_(chips),
          out_(out),
          frame_(frame),
          end_(u64{timing.lines_per_frame < kCopperMaxLines ? timing.lines_per_frame
                                                            : kCopperMaxLines} *
               kLineClocks),
          pc_(chips.cop1lc()),
          colour_(chips.colour(0)) {
        out_.lines = static_cast<u32>(end_ / kLineClocks);
        out_.instructions = 0;
        out_.line[0] = plain_line();
    }

    void run() {
        while (out_.instructions < kCopperMaxInstructions && pos_ < end_ && step()) {
            ++out_.instructions;
        }
        start_lines_to(out_.lines - 1);
        fetch_lines_before(end_);
    }

private:
    // Runs one instruction; false when the copper stops for the frame.
    bool step() {
        u16 first = 0;
        u16 second = 0;
        if (!memory_.read_word(pc_, first) || !memory_.read_word(pc_ + 2, second)) {
            return false;
        }
        pc_ += 4;
        if ((first & 1) == 0) {
            const bool skipped = skip_;
            skip_ = false;
            const bool goes_on = skipped || move(first & CustomChips::kRegisterMask, second);
            pos_ += kInstructionClocks;
            return goes_on;
        }
        pos_ += kInstructionClocks;
        if ((second & 1) != 0) {
            skip_ = reached(pos_, first, second);
            return true;
        }
        skip_ = false;
        return wait(first, second);
    }

    bool move(u32 reg, u16 value) {
        if (reg < kFirstFreeRegister && (chips_.copcon() & CustomChips::kCopperDanger) == 0) {
            return false;
        }
        if (reg == CustomChips::COPJMP1 || reg == CustomChips::COPJMP2) {
            pc_ = reg == CustomChips::COPJMP1 ? chips_.cop1lc() : chips_.cop2lc();
            return true;
        }
        fetch_lines_before(pos_);
        chips_.write_word(reg, value, frame_);
        if (reg == CustomChips::COLOR00) {
            change_colour(chips_.colour(0));
        }
        return reg != CustomChips::DMACON || chips_.copper_dma_on();
    }

    // Whether the beam at pos is at or past the place first and second
    // name, with the bits second enables.
    static bool reached(u64 pos, u16 first, u16 second) {
        const u16 enabled = static_cast<u16>((second & kEnableBits) | kAlwaysCompared);
        return (beam_bits(pos) & enabled) >= (first & kPositionBits & enabled);
    }

    static u16 beam_bits(u64 pos) {
        const u64 line = pos / kLineClocks;
        const u64 hpos = pos % kLineClocks;
        return static_cast<u16>(((line & 0xFF) << 8) | (hpos & 0xFE));
    }

    // Moves the beam to the first place at or after it the WAIT is
    // satisfied, and on by the wake-up. False when the frame ends first.
    bool wait(u16 first, u16 second) {
        const u16 enabled = static_cast<u16>((second & kEnableBits) | kAlwaysCompared);
        const u16 wanted_line = first & kLineBits & enabled;
        for (u64 pos = pos_; pos < end_; pos = (pos / kLineClocks + 1) * kLineClocks) {
            const u16 line = beam_bits(pos) & kLineBits & enabled;
            if (line > wanted_line) {
                return wake_at(pos);
            }
            if (line < wanted_line) {
                continue;
            }
            const u64 line_end = (pos / kLineClocks + 1) * kLineClocks;
            for (u64 at = pos; at < line_end && at < end_; ++at) {
                if (reached(at, first, second)) {
                    return wake_at(at);
                }
            }
        }
        return false;
    }

    bool wake_at(u64 pos) {
        pos_ = pos + kWakeClocks;
        return true;
    }

    CopperLine plain_line() const {
        CopperLine line{};
        line.count = 1;
        line.segments[0] = CopperSegment{0, colour_};
        return line;
    }

    // Lines up to last start in the colour the copper last wrote.
    void start_lines_to(u32 last) {
        while (line_ < last) {
            out_.line[++line_] = plain_line();
        }
    }

    // The bitplane fetches of the lines whose fetch starts before the beam
    // reaches pos, with the registers as they are.
    void fetch_lines_before(u64 pos) {
        while (fetched_ < out_.lines &&
               u64{fetched_} * kLineClocks + fetch_start(chips_) < pos) {
            fetch_line(fetched_++);
        }
    }

    // Reads the line's planes, as far as it shows them, and moves each
    // pointer on past them and its modulo. A word outside chip memory, or
    // in the hardware's addresses within it, reads 0.
    void fetch_line(u32 line) {
        BitplaneLine& out = out_.bitplanes[line];
        out.planes = 0;
        if (!in_vertical_window(chips_.diwstrt(), chips_.diwstop(), line)) {
            return;
        }
        const PlaneFetch fetch = plane_fetch(chips_);
        begin_line(chips_, fetch, out);
        for (u32 plane = 0; plane < fetch.planes; ++plane) {
            const u32 at = chips_.bplpt(plane);
            for (u32 word = 0; out.planes != 0 && word < fetch.words; ++word) {
                u16 value = 0;
                if (!memory_.read_word(at + word * 2, value)) {
                    value = 0;
                }
                out.data[plane][word] = value;
            }
            const u16 modulo = plane % 2 == 0 ? chips_.bpl1mod() : chips_.bpl2mod();
            const i32 step = static_cast<i32>(fetch.words * 2) + static_cast<i16>(modulo);
            chips_.set_bplpt(plane, at + static_cast<u32>(step));
        }
    }

    void change_colour(u16 colour) {
        const u32 line = static_cast<u32>(pos_ / kLineClocks);
        start_lines_to(line);
        colour_ = colour;
        CopperLine& at = out_.line[line_];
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

    const CopperMemory& memory_;
    CustomChips& chips_;
    CopperFrame& out_;
    const u64 frame_;
    const u64 end_;
    u32 pc_;
    u16 colour_;
    u64 pos_ = 0;
    u32 line_ = 0;
    u32 fetched_ = 0;
    bool skip_ = false;
};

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

u16 CopperLine::colour_at(u32 hpos) const {
    u16 colour = segments[0].rgb;
    for (u32 i = 1; i < count && segments[i].hpos <= hpos; ++i) {
        colour = segments[i].rgb;
    }
    return colour;
}

bool CopperLine::operator==(const CopperLine& other) const {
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

void run_copper_frame(const CopperMemory& memory, CustomChips& chips,
                      const StandardTiming& timing, CopperFrame& out, u64 frame) {
    CopperRun(memory, chips, timing, out, frame).run();
}

DisplayWindow display_window(VideoStandard standard) {
    return DisplayWindow{kNormalFirstLine,
                         standard == VideoStandard::Pal ? kPalHeight : kNtscHeight};
}

void window_row(const CopperLine& line, const BitplaneLine& planes, u32* rgb) {
    u8 pixels[kWindowWidth];
    plane_pixels(planes, kWindowLeft, kWindowWidth, pixels);
    u32 next = 1;
    u32 value = rgb_of(line.segments[0].rgb);
    for (u32 x = 0; x < kWindowWidth; ++x) {
        const u32 hpos = (x + kWindowLeft) / 2;
        for (; next < line.count && line.segments[next].hpos <= hpos; ++next) {
            value = rgb_of(line.segments[next].rgb);
        }
        rgb[x] = pixels[x] != 0 ? rgb_of(planes.palette[pixels[x]]) : value;
    }
}

void WindowTracker::invalidate() {
    for (bool& known : known_) {
        known = false;
    }
}

bool WindowTracker::changed(u32 row, const CopperLine& line, const BitplaneLine& planes) {
    if (row >= kMaxRows) {
        return true;
    }
    if (known_[row] && rows_[row] == line && planes_[row] == planes) {
        return false;
    }
    rows_[row] = line;
    planes_[row] = planes;
    known_[row] = true;
    return true;
}

}
