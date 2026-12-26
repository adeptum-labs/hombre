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

#include "custom_chips.hpp"

// The bitplane display of one line: what the bitplane DMA fetches for it,
// from the display registers as they stand when the fetch starts, and the
// pixels that come of it.
//
// A line inside the vertical window fetches, with bitplane and master DMA
// on, BPLCON0's 1 to 6 planes from OCS and ECS and 1 to 8 under AGA, from
// DDFSTRT to DDFSTOP; under AGA BPU3 adds 8 to the plane count. FMODE bits
// 1 to 0 pick the width of a plane fetch under AGA: 16 bits with 00, 32
// with 01 or 10 and 64 with 11; OCS and ECS fetch 16 bits. A fetch cycle is
// 8 colour clocks in low resolution, 4 in high resolution and 2 in super
// high resolution, doubled by the fetch width; a fetch unit is the longer
// of that cycle and 8 colour clocks, and each unit fetches as many words
// per plane as fill it per 16 bits. The units from DDFSTRT to DDFSTOP
// count whole, DDFSTOP's included, and the fetch ends 8 colour clocks into
// the last unit. The first fetched pixel lands on low resolution position
// 2 * DDFSTRT + 2 * min(cycle, 8) + 1, plane 1 being fetched last in the
// first min(cycle, 8) colour clocks: 2 * DDFSTRT + 17 in low resolution
// and in high resolution with a 32- or 64-bit fetch, 2 * DDFSTRT + 9 in
// high resolution with a 16-bit fetch and in super high resolution with a
// 32-bit one, 2 * DDFSTRT + 5 in super high resolution with a 16-bit
// fetch and 2 * DDFSTRT + 17 in super high resolution with a 64-bit fetch,
// so that DDFSTRT 0x38, or 0x3C for a 16-bit high resolution fetch, lines up
// with the usual DIWSTRT of 0x81.
// Each plane pointer then moves on by the words fetched and the modulo,
// BPL1MOD for the odd planes and BPL2MOD for the even ones; under AGA with
// FMODE's BSCAN2 set every other line uses BPL1MOD and the rest BPL2MOD. A
// wide fetch reads from the pointer rounded down to its fetch width, 4
// bytes for 32 bits and 8 for 64. BPLCON1 delays the odd planes and the
// even ones: under OCS and ECS by its bits 3 to 0 and 7 to 4 in low
// resolution pixels, and in high resolution by bits 2 to 0 and 6 to 4, each
// a low resolution pixel too; under AGA by an 8-bit delay per playfield in
// SHRES pixels, limited to the bits the resolution and fetch width show and
// taken as high resolution pixels on low and high resolution lines. Lisa
// counts that delay from fetch blocks laid out one fetch width apart from
// low resolution position 1, not from the first pixel fetched: a DDFSTRT
// that puts the first pixel off that grid shows it at the next block start
// plus the delay, wrapped within one block, so DDFSTRT 0x28 with a 64-bit
// low resolution fetch and no delay shows from 129, not 97. The
// horizontal window clips the pixels, and outside it, or past the data,
// they are 0, the background.
//
// Positions count high resolution pixels, half a low resolution one: a
// low resolution pixel covers two. A line shows one playfield of plain
// colours: a pixel's planes give its colour register, plane 1 the lowest
// bit. With BPLCON0's DBLPF, the odd planes make playfield 1, whose value
// 1 to 15 picks its colour register, and the even planes playfield 2,
// whose value 1 to 15 picks entry 16 plus its value; a value of 0 is
// transparent, the background shows when both are, and BPLCON2's PF2PRI
// puts playfield 2 in front when both show.
// Under AGA and Hombre BPLCON4's BPLAM XORs a pixel's colour value with its
// high byte: a plain line shows entry v ^ BPLAM, and a dual playfield line
// shows playfield 1's value v1 as entry v1 ^ BPLAM and playfield 2's value
// v2 as entry ((v2 + PF2OF) & 0xFF) ^ BPLAM, where PF2OF is BPLCON3 bits
// 12 to 10's choice of 0, 2, 4, 8, 16, 32, 64 or 128 under AGA and 8 on
// OCS and ECS. With BPLAM set a zero pixel inside the window, from low
// resolution position max(first, window_start) up to window_stop, shows
// entry 0 rather than the background; outside, or before the first fetched
// pixel, the border is COLOR00 as the beam meets it.
// Six planes of one playfield are extra half bright when BPLCON0's HAM bit
// is clear and, under AGA, BPLCON2's KILLEHB is clear: plane 6 set shows
// the colour the other five pick at half its level, so such pixels are
// numbered kPlaneColours and up. Under OCS and ECS extra half bright is low
// resolution only; under AGA it shows in every resolution. A line from Lisa
// halves each 8-bit level; on OCS and ECS Denise halves each 4-bit level.
// With BPLCON0's HAM bit set and DBLPF clear, a line of six planes or fewer
// is HAM6: control 00 of the XORed value selects palette entry level, and
// control 01, 10 or 11 replace the blue, red or green level with level
// times 0x11. A line of 7 or 8 planes is HAM8: a 2-bit control selects
// palette entry level 0 to 63 or replaces the top six bits of the blue,
// red or green level. Hold-and-modify shows in every resolution under AGA
// and in low resolution only on OCS and ECS; dual playfield wins over HAM.
// Under OCS and ECS lines of more planes than the resolution fetches, and
// super high resolution ones, fetch, so the pointers move as on the chips,
// but show only the background. Under AGA lines of more planes than the
// resolution and fetch width can fetch do not fetch at all, and the others
// show, super high resolution ones with four pixels per low resolution
// pixel. A super high resolution line counts its positions in super high
// resolution pixels, four to a low resolution pixel; a window column shows
// the mean, rounded down, of its two super high resolution pixels, and
// sprites show at the resolution SPRES gives them.
// TODO: a window of super high resolution columns, DDFSTRT's bit 1, and
// pointer arithmetic for misaligned wide fetches.

namespace hombre {

// Super high resolution words per plane from DDFSTRT 0x18 to DDFSTOP
// 0xD8, the most the chips fetch.
inline constexpr u32 kMaxFetchWords = 100;
inline constexpr u32 kPlaneColours = 32;
inline constexpr u32 kLineColours = 256;
// A dual playfield line's playfield 2 pixels are this plus their value.
inline constexpr u32 kPlayfield2Code = 16;

// The fetch of a line as the registers set it up.
struct PlaneFetch {
    // The planes fetched and the words each; 0 when there is no fetch.
    u32 planes;
    u32 words;
    // Whether the fetch is shown, and the low resolution position of the
    // first pixel fetched.
    bool shown;
    u32 first;
    // The line's resolution, super high resolution only under AGA.
    bool hires;
    bool shres;
    // FMODE's fetch width: 0 for 16 bits, 1 for 32 and 2 for 64.
    u32 factor;
    // The colour clocks from the fetch start to its end.
    u32 clocks;
};

PlaneFetch plane_fetch(CustomChips& chips);

// Whether the fetch that starts at colour clock start of a line has a
// plane's slot at colour clock hpos of that line.
bool fetch_takes_slot(const PlaneFetch& fetch, u32 start, u32 hpos);

// The bytes the fetch that starts at colour clock start still reads of plane,
// 0 for plane 1, from colour clock hpos on.
u32 plane_bytes_left(const PlaneFetch& fetch, u32 start, u32 plane, u32 hpos);

// The colour clock the line's fetch starts at.
u32 fetch_start(CustomChips& chips);

// What a line shows of the planes. A line with planes 0 shows only the
// background; otherwise words words of each plane were fetched, in high
// resolution when hires or super high resolution when shres, the first
// pixel at low resolution position first, the odd planes' delayed by
// delay[0] and the even ones' by delay[1] high resolution pixels (super
// high resolution pixels on a super high resolution line), inside the
// horizontal window from low resolution position window_start up to
// window_stop, each moved on by window_start_fine and window_stop_fine
// quarters of a low resolution pixel (AGA's H1 and H0; window_edge), in the
// colours of palette, 0xRRGGBB. On plain and extra half
// bright lines entry i is the colour value i picks, bplam applied (extra
// half bright: i ^ (bplam & 0x1F)). With dual, entries 1 to 15 are
// playfield 1's values and entry 16 + v is playfield 2's value v, PF2OF and
// bplam applied; entry 16 is filled and never shown. On a hold-and-modify
// line entries are the base colours as the registers hold them, and the
// decoder XORs bplam into the pixel value. Entry 0 is the colour of a zero
// pixel inside the window, filled and compared only when bplam is not 0;
// otherwise the background comes from COLOR00 as the beam meets it. With
// dual the odd planes are playfield 1 and the even ones playfield 2, whose
// pixels are numbered kPlayfield2Code plus their value, pf2pri putting
// playfield 2 in front. With half, plane 6 halves the colour: each 8-bit
// level when lisa, each 4-bit level otherwise. With ham the pixels
// hold-and-modify. bplam is BPLCON4's BPLAM when the fetch started under
// AGA or Hombre, else 0.
struct BitplaneLine {
    u8 planes;
    u8 words;
    u16 first;
    u16 window_start;
    u16 window_stop;
    bool hires;
    bool shres;
    bool dual;
    bool pf2pri;
    bool half;
    bool ham;
    bool lisa;
    u8 bplam;
    u8 delay[2];
    u8 window_start_fine;
    u8 window_stop_fine;
    u32 palette[kLineColours];
    u16 data[CustomChips::kBitplanes][kMaxFetchWords];

    // Equal when the lines show the same pixels in the same colours: what
    // neither shows is not compared.
    bool operator==(const BitplaneLine& other) const;
};

// The palette entries a line uses: 16 or 64 HAM base colours, 32 on dual
// playfield and extra half bright lines, else one for each value.
u32 line_colours(const BitplaneLine& line);

struct SpriteLine;

// Copies into to what from shows: everything operator== compares.
void copy_shown(BitplaneLine& to, const BitplaneLine& from);

// Copies into to what from shows: everything operator== compares.
void copy_shown(SpriteLine& to, const SpriteLine& from);

// Reads the colour registers into the line's palette as the line's flags
// (ham, dual, half, bplam, ...) describe; begin_line calls it.
void take_line_palette(CustomChips& chips, BitplaneLine& out);

// Starts out as the line fetch shows, as the window and colour registers
// stand: everything but the data, which the fetch reads. A fetch that is
// not shown leaves planes 0.
void begin_line(CustomChips& chips, const PlaneFetch& fetch, BitplaneLine& out);

// The colour registers of count positions of line from position left on;
// 0 for the background. Positions are high resolution pixels, or super high
// resolution pixels (four to a low resolution pixel) on a super high
// resolution line. The values are the planes' bits, plane 1 the low bit, up
// to 8 bits; a dual playfield line gives playfield 1 as 1 to 15 and
// playfield 2 as kPlayfield2Code plus its value.
void plane_pixels(const BitplaneLine& line, u32 left, u32 count, u8* out);

// The low resolution positions from first up to stop where the line shows
// planes; first == stop when it shows none.
struct PlaneSpan {
    u32 first;
    u32 stop;
};

PlaneSpan plane_span(const BitplaneLine& line);

}
