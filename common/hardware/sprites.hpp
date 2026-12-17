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

#include "bitplanes.hpp"
#include "chipset.hpp"
#include "custom_chips.hpp"

// The eight sprites of a frame: the DMA that fetches their registers and data
// as the beam passes, the comparators that put their pixels on a line, and the
// pixels a window row shows.
//
// Sprite n fetches two words per line in its two DMA slots, at colour clocks
// 0x15 + 4n and 0x17 + 4n; the model takes both at the first. From the
// control line on, 25 on PAL and 20 on NTSC, each channel fetches the pair
// its pointer names before any data: the words go to SPRnPOS and SPRnCTL,
// the control write disarms the sprite, and the pointer moves on 4 bytes.
// On every line after that a channel starts fetching data on its VSTART line
// and stops after its VSTOP line, the stop winning when both hold: each line
// reads two words to SPRnDATA, which arms the sprite, and SPRnDATB, and
// moves the pointer on 4 bytes. A pair of zero words ends the channel for
// the frame, and the frame's last line fetches nothing. With master or
// sprite DMA off nothing is fetched and the pointer stays; the registers and
// the armed state keep their values, so an armed sprite goes on showing its
// last data.
//
// A channel loses its words on a line whose bitplane fetch is on, inside the
// vertical window, and starts at or before its second slot: DDFSTRT 0x38
// keeps all eight, 0x30 loses sprite 7, 0x28 loses 5 to 7 and 0x18 loses 1
// to 7. A word chip memory cannot give reads 0 and the pointer still moves;
// sprite fetches see memory as it is, not a processor's pending blits.
//
// While a sprite is armed its comparator matches each time the beam reaches
// its HSTART, at colour clock HSTART / 2, unless that clock lies past the
// line. A match loads SPRnDATA and SPRnDATB and shows 16 low resolution
// pixels (OCS and ECS), the MSB first, on positions HSTART + 1 to HSTART +
// 16. A position rewritten later in the line matches again, and the new match
// cuts a copy still showing. Pixels show only inside the window, in the even
// sprites' colours ESPRM * 16 + 4 * pair + value and the odd sprites'
// OSPRM * 16 + 4 * pair + value, 0 transparent; an odd sprite with ATTACH
// set joins its even partner, and the pair's four bits choose the odd bank's
// colour OSPRM * 16 + value 1 to 15. Both banks are 1 unless BPLCON4 says
// otherwise under AGA.
//
// Under AGA and Hombre, SPAGEM and SPR32 make each fetch read 32 bits (01 or
// 10) or 64 bits (11) from the pointer with its low 2 or 3 bits cleared, and
// move the pointer on 4 or 8 bytes. A sprite is then 32 or 64 pixels wide.
// Of a control fetch only the first word of each read counts, POS then CTL. A
// 32-bit read fills the register with its two words twice. A 16-bit write
// fills words 1 and 3 when sprites are 16 wide, otherwise all four. SH1 and
// SH0 move a sprite by 70 and 35 ns. SPRES makes the pixels low, high or
// super high resolution. 00 keeps low resolution except on super high
// resolution lines, where they are high. With SSCAN2 the comparators ignore
// SH10, matching at HSTART & 0xFF and 0x100 positions later. A sprite with
// SH10 set fetches data only on lines of its VSTART's parity and shows the
// line before's data on the others. With ECSENA and BRDSPRT set and BRDRBLNK
// clear, sprites show outside the window. A window column shows the left of
// its two super high resolution positions, the right one when the left is
// clear.
//
// A lower numbered sprite is in front of a higher one, the even
// sprite of an unattached pair in front of its odd one. BPLCON2's PF1P and
// PF2P put pair p in front of playfield 1 and playfield 2 when p is below
// their codes, PF2P alone counting without dual playfields, and a playfield
// colour 0 is always behind every sprite. On OCS and ECS sprites are low
// resolution pixels over two high resolution columns, in high resolution
// displays too.
//
// A line keeps its matches with the data each loaded. At its first match it
// also takes the window's horizontal start and stop, COLOR16 to COLOR31 and
// BPLCON2's codes, and changes of those later in the line count from the
// next. At most kMaxSpriteStarts matches are kept a line; later ones are
// dropped.

namespace hombre {

struct CopperMemory;

inline constexpr u32 kMaxSpriteStarts = 16;
inline constexpr u32 kSpriteColours = 16;      // COLOR16 to COLOR31
inline constexpr u32 kSpritePalette = 2 * kSpriteColours;
// Window row pixels at or above this are sprite colours on lines of at most
// 6 planes, without HAM and not SHRES: kSpritePixelBase + the colour
// register minus 16.
inline constexpr u32 kSpritePixelBase = 64;
inline constexpr u32 kSpritePixelDelay = 1;

constexpr u32 sprite_hstart(u16 pos, u16 ctl) {
    return (static_cast<u32>(pos & 0xFF) << 1) | static_cast<u32>(ctl & 1);
}

constexpr u32 sprite_vstart(u16 pos, u16 ctl) {
    return static_cast<u32>(pos >> 8) | ((ctl & 0x4) != 0 ? 0x100u : 0u);
}

constexpr u32 sprite_vstop(u16 ctl) {
    return static_cast<u32>(ctl >> 8) | ((ctl & 0x2) != 0 ? 0x100u : 0u);
}

// The first line a frame's sprite DMA fetches on, for the control words.
constexpr u32 sprite_control_line(const StandardTiming& timing) {
    return timing.lines_per_frame == kPalTiming.lines_per_frame ? 25 : 20;
}

// A sprite's comparator matching on a line: its lores position and the
// data it loaded.
struct SpriteStart {
    u16 hstart;
    u16 data_a;
    u16 data_b;
    u8 sprite;
    // The ATTACH bit of its pair's odd sprite when it matched.
    u8 attached;
    // Under AGA, SH1 and SH0: super high resolution positions past 4 * hstart.
    u8 fine = 0;
    // Pixels 16 to 63, a word for each 16, 0 past the line's width.
    u16 more_a[3] = {};
    u16 more_b[3] = {};

    bool operator==(const SpriteStart&) const = default;
};

// Data word w, 0 to 3, of a start's A or B data.
inline u16 data_word(const SpriteStart& s, u32 w, bool b) {
    return w == 0 ? (b ? s.data_b : s.data_a) : (b ? s.more_b[w - 1] : s.more_a[w - 1]);
}

// The sprites a line shows: their starts, each sprite's in the order it
// matched, and from the first start on the window's horizontal start and
// stop in lores positions, each moved on by window_start_fine and
// window_stop_fine quarters of a low resolution pixel (AGA's H1 and H0;
// window_edge), BPLCON2's codes for playfields 1 and 2, 0 to 4,
// whether the line is in dual playfield mode, and the sprite colours:
// entries 0 to 15 are the even sprites' bank and 16 to 31 the odd sprites'
// and attached pairs' bank, filled only when odd_offset is set. A line with
// no start shows no sprite.
struct SpriteLine {
    u8 count;
    u8 front_pairs1;
    u8 front_pairs2;
    bool dual;
    u8 odd_offset;
    // Under AGA, from the first start on: the width, 16 << wide pixels, and
    // the pixels' resolution, 0 low, 1 high and 2 super high. 0 on OCS and ECS.
    u8 wide;
    u8 res;
    u16 window_start;
    u16 window_stop;
    u8 window_start_fine;
    u8 window_stop_fine;
    u32 palette[kSpritePalette];
    SpriteStart starts[kMaxSpriteStarts];

    // Equal when the lines show the same sprites: what neither shows is
    // not compared.
    bool operator==(const SpriteLine& other) const;
};

inline constexpr SpriteLine kNoSprites{};

// The sprite DMA and the comparators of the eight sprites through one
// frame, run as the beam moves, as a CopperBeam runs its list.
class SpriteChannels {
public:
    // A new frame of timing, of lines lines, whose sprite lines out
    // receives; the beam at its start.
    void start(const CopperMemory& memory, CustomChips& chips, const StandardTiming& timing,
               SpriteLine* out, u32 lines);
    // Runs everything the beam does to the sprites before beam time pos,
    // counted in colour clocks from the frame's start, line * 227 + hpos.
    void run_to(u64 pos);

private:
    void start_line(u32 line);
    void fetch(u32 line, u32 sprite);
    void compare(u32 line, u32 sprite, u32 from, u32 to);
    void match(u32 line, u32 sprite, u32 h, u32 from, u32 to);
    bool scan_skipped(u32 line, u32 sprite);
    bool fetch_lost(u32 line, u32 sprite);
    u16 read(u32 sprite);
    u64 read_wide(u32 sprite, u32 words);

    // Chip memory as the CopperMemory given to start has it, kept by
    // value: a CopperBeam is copied and reset by assignment.
    const u8* memory_base_ = nullptr;
    u32 memory_size_ = 0;
    CustomChips* chips_ = nullptr;
    SpriteLine* out_ = nullptr;
    u32 lines_ = 0;
    u32 control_line_ = 0;
    u64 at_ = 0;
    // The channels that fetch data on their lines.
    u8 active_ = 0;
};

// Puts the sprites of line over count high resolution columns of a line's
// pixels from high resolution position left on, both even: a column whose
// sprite pixel shows gets kSpritePixelBase plus its colour register minus
// 16; the others keep the playfield's colour register.
void add_sprite_pixels(const SpriteLine& line, u32 left, u32 count, u8* pixels);

// As add_sprite_pixels, for playfield values that reach kSpritePixelBase:
// the sprite codes go to codes, whose count bytes the caller cleared, and
// pixels stay as they are.
void add_sprite_codes(const SpriteLine& line, u32 left, u32 count, const u8* pixels, u8* codes);

// The lores positions from first up to stop where the line shows sprites
// inside its window; first == stop when none.
PlaneSpan sprite_span(const SpriteLine& line);

}
