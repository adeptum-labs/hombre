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

#include "sprites.hpp"

#include "copper.hpp"

namespace hombre {

namespace {

constexpr u32 kLineClocks = kBeamLineClocks;
constexpr u32 kSpriteSlot = 0x15;
constexpr u32 kSpriteSlotStep = 4;
constexpr u32 kLastSpriteSlot = kSpriteSlot + (CustomChips::kSprites - 1) * kSpriteSlotStep;
constexpr u32 kSecondSlot = 2;
// Past every lores position a line reaches.
constexpr u16 kNoWindowStop = 0x200;
// BPLCON2's PF2P field, and the code past which every pair is in front.
constexpr u32 kFrontShift = 3;
constexpr u32 kFrontBits = 7;
constexpr u32 kFrontPairs = 4;
constexpr u16 kAttach = 0x80;
constexpr u32 kSpritePairs = 4;

// The two bits of pixel pixel, below 16 << wide.
u8 sprite_bits(const SpriteStart& s, u32 pixel) {
    const u32 w = pixel >> 4;
    const u32 shift = 15 - (pixel & 15);
    return static_cast<u8>(((data_word(s, w, false) >> shift) & 1) |
                           (((data_word(s, w, true) >> shift) & 1) << 1));
}

// SPRES: 00 follows the line's resolution, 01 low, 10 high and 11 super high.
u8 sprite_resolution(bool aga, u16 con0, u16 con3) {
    if (!aga) {
        return 0;
    }
    switch ((con3 >> CustomChips::kSpriteResShift) & 3) {
    case 0:
        return (con0 & CustomChips::kSuperHires) != 0 ? 1 : 0;
    case 2:
        return 1;
    case 3:
        return 2;
    default:
        return 0;
    }
}

// The code past which every pair is in front.
u8 front_pairs(u16 code) {
    return static_cast<u8>(code > kFrontPairs ? kFrontPairs : code);
}

// Whether a sprite of pair is in front of a playfield pixel: playfield 1 is
// 1 to 15, playfield 2 is 17 to 31, and 0 is the background.
bool sprite_in_front(u8 playfield, u32 pair, const SpriteLine& line) {
    if (playfield == 0) {
        return true;
    }
    if (!line.dual) {
        return pair < line.front_pairs2;
    }
    return pair < (playfield < kPlayfield2Code ? line.front_pairs1 : line.front_pairs2);
}

}

void SpriteChannels::start(const CopperMemory& memory, CustomChips& chips,
                           const StandardTiming& timing, SpriteLine* out, u32 lines) {
    memory_base_ = memory.base;
    memory_size_ = memory.size;
    chips_ = &chips;
    out_ = out;
    lines_ = lines;
    control_line_ = sprite_control_line(timing);
    at_ = 0;
    active_ = 0;
}

void SpriteChannels::run_to(u64 pos) {
    const u64 end = u64{lines_} * kLineClocks;
    if (pos > end) {
        pos = end;
    }
    while (at_ < pos) {
        const u32 line = static_cast<u32>(at_ / kLineClocks);
        const u64 base = u64{line} * kLineClocks;
        const u32 from = static_cast<u32>(at_ - base);
        const u64 left = pos - base;
        const u32 to = static_cast<u32>(left < kLineClocks ? left : kLineClocks);
        if (from == 0) {
            start_line(line);
        }
        // With no sprite armed and no DMA slot on the way nothing can happen
        // until a write changes that.
        const bool dma = chips_->sprite_dma_on();
        const bool slots = dma && from <= kLastSpriteSlot && to > kSpriteSlot;
        if (slots || chips_->sprites_armed() != 0) {
            for (u32 sprite = 0; sprite < CustomChips::kSprites; ++sprite) {
                const u32 slot = kSpriteSlot + sprite * kSpriteSlotStep;
                if (dma && from <= slot && slot < to) {
                    compare(line, sprite, from, slot);
                    fetch(line, sprite);
                    compare(line, sprite, slot, to);
                } else {
                    compare(line, sprite, from, to);
                }
            }
        }
        at_ = base + to;
    }
}

void SpriteChannels::start_line(u32 line) {
    out_[line].count = 0;
    if (line < control_line_ || line + 1 >= lines_) {
        return;
    }
    if (line == control_line_) {
        active_ = 0;
        return;
    }
    for (u32 sprite = 0; sprite < CustomChips::kSprites; ++sprite) {
        const u16 pos = chips_->sprpos(sprite);
        const u16 ctl = chips_->sprctl(sprite);
        if (line == sprite_vstart(pos, ctl)) {
            active_ = static_cast<u8>(active_ | (1u << sprite));
        }
        if (line == sprite_vstop(ctl)) {
            active_ = static_cast<u8>(active_ & ~(1u << sprite));
        }
    }
}

void SpriteChannels::fetch(u32 line, u32 sprite) {
    if (line < control_line_ || line + 1 >= lines_) {
        return;
    }
    const bool control =
        line == control_line_ || line == sprite_vstop(chips_->sprctl(sprite));
    if (!control && (static_cast<u32>(active_) & (1u << sprite)) == 0) {
        return;
    }
    // Asked only for a channel with something to fetch: it works the
    // bitplanes' fetch out.
    if (fetch_lost(line, sprite)) {
        return;
    }
    const u32 words = CustomChips::sprite_words_of(chips_->fmode());
    if (control) {
        u16 pos = 0;
        u16 ctl = 0;
        if (words == 1) {
            pos = read(sprite);
            ctl = read(sprite);
        } else {
            pos = static_cast<u16>(read_wide(sprite, words) >> 48);
            ctl = static_cast<u16>(read_wide(sprite, words) >> 48);
        }
        chips_->write_word(CustomChips::SPR0POS + sprite * 8, pos);
        chips_->write_word(CustomChips::SPR0CTL + sprite * 8, ctl);
    } else {
        // Under SSCAN2 the DMA of a scan-doubled sprite is off on lines
        // whose parity differs from its VSTART, and the sprite shows its
        // last data again.
        if (scan_skipped(line, sprite)) {
            return;
        }
        if (words == 1) {
            const u16 data_a = read(sprite);
            const u16 data_b = read(sprite);
            chips_->write_word(CustomChips::SPR0DATA + sprite * 8, data_a);
            chips_->write_word(CustomChips::SPR0DATB + sprite * 8, data_b);
        } else {
            u64 a = read_wide(sprite, words);
            u64 b = read_wide(sprite, words);
            if (words == 2) {
                a |= a >> 32;
                b |= b >> 32;
            }
            chips_->load_sprite_data(sprite, a, b);
        }
    }
}

bool SpriteChannels::fetch_lost(u32 line, u32 sprite) {
    const PlaneFetch fetch = plane_fetch(*chips_);
    return fetch.planes != 0 &&
           in_vertical_window(chips_->window_edges(), line) &&
           fetch_start(*chips_) <= kSpriteSlot + sprite * kSpriteSlotStep + kSecondSlot;
}

bool SpriteChannels::scan_skipped(u32 line, u32 sprite) {
    const u16 pos = chips_->sprpos(sprite);
    const u16 ctl = chips_->sprctl(sprite);
    return (chips_->fmode() & CustomChips::kSscan2) != 0 && (pos & 0x80) != 0 &&
           ((line ^ sprite_vstart(pos, ctl)) & 1) != 0;
}

u16 SpriteChannels::read(u32 sprite) {
    const u32 addr = chips_->sprpt(sprite);
    u16 word = 0;
    const CopperMemory memory{memory_base_, memory_size_};
    if (!memory.read_word(addr, word)) {
        word = 0;
    }
    chips_->set_sprpt(sprite, addr + 2);
    return word;
}

u64 SpriteChannels::read_wide(u32 sprite, u32 words) {
    const u32 addr = chips_->sprpt(sprite);
    const u32 aligned = addr & ~(2 * words - 1);
    const CopperMemory memory{memory_base_, memory_size_};
    u64 value = 0;
    for (u32 i = 0; i < words; ++i) {
        u16 word = 0;
        if (!memory.read_word(aligned + 2 * i, word)) {
            word = 0;
        }
        value |= static_cast<u64>(word) << (48 - 16 * i);
    }
    // A fetch reads from the aligned address and moves the pointer from
    // where it was, keeping its low bits.
    chips_->set_sprpt(sprite, addr + 2 * words);
    return value;
}

void SpriteChannels::compare(u32 line, u32 sprite, u32 from, u32 to) {
    if (from >= to || !chips_->sprite_armed(sprite)) {
        return;
    }
    const u16 pos = chips_->sprpos(sprite);
    const u16 ctl = chips_->sprctl(sprite);
    const u32 hstart = sprite_hstart(pos, ctl);
    if ((chips_->fmode() & CustomChips::kSscan2) != 0) {
        match(line, sprite, hstart & 0xFF, from, to);
        match(line, sprite, (hstart & 0xFF) | 0x100, from, to);
    } else {
        match(line, sprite, hstart, from, to);
    }
}

void SpriteChannels::match(u32 line, u32 sprite, u32 h, u32 from, u32 to) {
    const u32 at = h / 2;
    if (at < from || at >= to) {
        return;
    }
    const bool aga = chips_->has_aga();
    const u16 con0 = chips_->bplcon0();
    const u16 con3 = chips_->bplcon3();
    const bool border = aga && (con0 & CustomChips::kEcsEnable) != 0 &&
                        (con3 & CustomChips::kBorderSprites) != 0 &&
                        (con3 & CustomChips::kBorderBlank) == 0;
    // Outside the border, Denise shows sprites only after the line's
    // bitplane DMA wrote BPL1DAT: a line that fetches no planes is border.
    const WindowEdges edges = chips_->window_edges();
    if (!border && (!in_vertical_window(edges, line) || plane_fetch(*chips_).planes == 0)) {
        return;
    }
    SpriteLine& out = out_[line];
    if (static_cast<u32>(out.count) == kMaxSpriteStarts) {
        return;
    }
    if (out.count == 0) {
        out.window_start = border ? u16{0} : static_cast<u16>(edges.start);
        out.window_stop = border ? kNoWindowStop : static_cast<u16>(edges.stop);
        out.window_start_fine = border ? 0 : static_cast<u8>(edges.start_fine);
        out.window_stop_fine = border ? 0 : static_cast<u8>(edges.stop_fine);
        const u16 con2 = chips_->bplcon2();
        out.front_pairs1 = front_pairs(static_cast<u16>(con2 & kFrontBits));
        out.front_pairs2 =
            front_pairs(static_cast<u16>((con2 >> kFrontShift) & kFrontBits));
        out.dual = (con0 & CustomChips::kDualPlayfield) != 0;
        u32 even = 1;
        u32 odd = 1;
        if (aga) {
            const u16 con4 = chips_->bplcon4();
            even = (con4 >> 4) & 0xF;
            odd = con4 & 0xF;
        }
        out.odd_offset = static_cast<u8>(even == odd ? 0 : kSpriteColours);
        for (u32 i = 0; i < kSpriteColours; ++i) {
            out.palette[i] = chips_->colour_rgb(even * 16 + i);
        }
        if (out.odd_offset != 0) {
            for (u32 i = 0; i < kSpriteColours; ++i) {
                out.palette[kSpriteColours + i] = chips_->colour_rgb(odd * 16 + i);
            }
        }
        const u32 words = CustomChips::sprite_words_of(chips_->fmode());
        out.wide = static_cast<u8>(words == 1 ? 0 : words == 2 ? 1 : 2);
        out.res = sprite_resolution(aga, con0, con3);
    }
    const u64 a = chips_->sprite_data_a(sprite);
    const u64 b = chips_->sprite_data_b(sprite);
    const u32 words = 1u << out.wide;
    const u16 ctl = chips_->sprctl(sprite);
    SpriteStart s{};
    s.hstart = static_cast<u16>(h);
    s.data_a = static_cast<u16>(a >> 48);
    s.data_b = static_cast<u16>(b >> 48);
    s.sprite = static_cast<u8>(sprite);
    s.attached = static_cast<u8>((chips_->sprctl(sprite | 1) & kAttach) != 0);
    s.fine = aga ? static_cast<u8>(2 * ((ctl >> 4) & 1) + ((ctl >> 3) & 1)) : 0;
    for (u32 i = 0; i < 3; ++i) {
        s.more_a[i] = i + 1 < words ? static_cast<u16>(a >> (48 - 16 * (i + 1))) : 0;
        s.more_b[i] = i + 1 < words ? static_cast<u16>(b >> (48 - 16 * (i + 1))) : 0;
    }
    out.starts[out.count++] = s;
}

bool SpriteLine::operator==(const SpriteLine& other) const {
    if (count != other.count) {
        return false;
    }
    if (count == 0) {
        return true;
    }
    if (front_pairs1 != other.front_pairs1 || front_pairs2 != other.front_pairs2 ||
        dual != other.dual || odd_offset != other.odd_offset || wide != other.wide ||
        res != other.res || window_start != other.window_start ||
        window_stop != other.window_stop ||
        window_start_fine != other.window_start_fine ||
        window_stop_fine != other.window_stop_fine) {
        return false;
    }
    for (u32 i = 1; i < kSpriteColours; ++i) {
        if (palette[i] != other.palette[i]) {
            return false;
        }
    }
    if (odd_offset != 0) {
        for (u32 i = kSpriteColours + 1; i < kSpritePalette; ++i) {
            if (palette[i] != other.palette[i]) {
                return false;
            }
        }
    }
    const u32 kept = count;
    for (u32 i = 0; i < kept; ++i) {
        if (starts[i] != other.starts[i]) {
            return false;
        }
    }
    return true;
}

namespace {

// Turns the pair bits of each position into its sprite colour and pair.
void sprite_colours(const u8* bits, u32 count, u32 p, bool attached, u8 odd_offset,
                    u8* colour, u8* pair_of) {
    for (u32 i = 0; i < count; ++i) {
        const u32 b = bits[i];
        if (b == 0) {
            continue;
        }
        const u32 value = (b & 3) != 0 ? (b & 3) : (b >> 2);
        colour[i] = static_cast<u8>(
            attached ? b + odd_offset
                     : 4 * p + value + ((b & 3) == 0 ? odd_offset : 0));
        pair_of[i] = static_cast<u8>(p);
    }
}

[[gnu::noinline]] void put_fine_sprites(const SpriteLine& line, u32 left, u32 count,
                                        const u8* playfield, u8* out) {
    const u32 window_start = window_edge(line.window_start, line.window_start_fine, 4);
    const u32 window_stop = window_edge(line.window_stop, line.window_stop_fine, 4);
    const u32 first_pos = 2 * left;
    const u32 last_pos = 2 * (left + count);
    const u32 lo = first_pos > window_start ? first_pos : window_start;
    const u32 hi = last_pos < window_stop ? last_pos : window_stop;
    if (lo >= hi) {
        return;
    }
    u8 colour[2 * kMaxWindowColumns];
    u8 pair_of[2 * kMaxWindowColumns];
    u8 bits[2 * kMaxWindowColumns];
    const u32 starts = line.count;
    const u32 span_shift = 2u - line.res;
    const u32 width = (16u << line.wide) << span_shift;
    __builtin_memset(colour, 0, hi - lo);
    for (u32 p = kSpritePairs; p-- > 0u;) {
        bool found = false;
        bool attached = false;
        for (u32 k = 0; k < starts; ++k) {
            const SpriteStart& start = line.starts[k];
            const u32 sprite = start.sprite;
            if (sprite / 2 != p) {
                continue;
            }
            if (!found) {
                __builtin_memset(bits, 0, hi - lo);
                found = true;
                attached = start.attached != 0;
            }
            const u32 shift = (sprite & 1) != 0 ? 2 : 0;
            const u32 from = 4 * (u32{start.hstart} + kSpritePixelDelay) + start.fine;
            u32 length = width;
            for (u32 j = k + 1; j < starts; ++j) {
                const SpriteStart& later = line.starts[j];
                if (static_cast<u32>(later.sprite) == sprite) {
                    const u32 later_from =
                        4 * (u32{later.hstart} + kSpritePixelDelay) + later.fine;
                    const u32 cut = later_from - from;
                    length = cut < width ? cut : width;
                    break;
                }
            }
            const u32 first_q = from > lo ? from : lo;
            const u32 last_q = from + length < hi ? from + length : hi;
            const u8 keep = static_cast<u8>(~(3u << shift));
            for (u32 q = first_q; q < last_q; ++q) {
                const u32 value = sprite_bits(start, (q - from) >> span_shift);
                bits[q - lo] = static_cast<u8>((bits[q - lo] & keep) |
                                               static_cast<u8>(value << shift));
            }
        }
        if (!found) {
            continue;
        }
        sprite_colours(bits, hi - lo, p, attached, line.odd_offset, colour, pair_of);
    }
    // A column shows the sprite pixel of its left half, else of its right
    // half; a half outside the window shows none.
    const auto put = [&](u32 c, u32 q) {
        const u8 value = colour[q];
        if (value != 0 && sprite_in_front(playfield[c], pair_of[q], line)) {
            out[c] = static_cast<u8>(kSpritePixelBase + value);
        }
    };
    // The columns with both halves inside, then the ones an edge cuts.
    const u32 whole_end = hi / 2 - left;
    for (u32 c = (lo + 1) / 2 - left; c < whole_end; ++c) {
        u32 q = 2 * (left + c) - lo;
        if (colour[q] == 0) {
            ++q;
        }
        put(c, q);
    }
    if (lo % 2 != 0) {
        put(lo / 2 - left, 0);
    }
    if (hi % 2 != 0) {
        put(hi / 2 - left, hi - 1 - lo);
    }
}

void put_sprites(const SpriteLine& line, u32 left, u32 count, const u8* playfield, u8* out) {
    if (line.count == 0) {
        return;
    }
    const u32 starts = line.count;
    bool needs_fine = line.res != 0 || line.window_start_fine != 0 || line.window_stop_fine != 0;
    for (u32 i = 0; i < starts && !needs_fine; ++i) {
        needs_fine = line.starts[i].fine != 0;
    }
    if (needs_fine) {
        put_fine_sprites(line, left, count, playfield, out);
        return;
    }
    const u32 window_start = line.window_start;
    const u32 window_stop = line.window_stop;
    const u32 left_lores = left / 2;
    const u32 right_lores = (left + count) / 2;
    const u32 lo = left_lores > window_start ? left_lores : window_start;
    const u32 hi = right_lores < window_stop ? right_lores : window_stop;
    if (lo >= hi) {
        return;
    }
    u8 colour[kMaxWindowColumns / 2];
    u8 pair_of[kMaxWindowColumns / 2];
    u8 bits[kMaxWindowColumns / 2];
    const u32 width = 16u << line.wide;
    __builtin_memset(colour, 0, hi - lo);
    for (u32 p = kSpritePairs; p-- > 0u;) {
        bool found = false;
        bool attached = false;
        for (u32 k = 0; k < starts; ++k) {
            const SpriteStart& start = line.starts[k];
            const u32 sprite = start.sprite;
            if (sprite / 2 != p) {
                continue;
            }
            if (!found) {
                __builtin_memset(bits, 0, hi - lo);
                found = true;
                attached = start.attached != 0;
            }
            const u32 shift = (sprite & 1) != 0 ? 2 : 0;
            u32 length = width;
            for (u32 j = k + 1; j < starts; ++j) {
                if (static_cast<u32>(line.starts[j].sprite) == sprite) {
                    const u32 cut = u32{line.starts[j].hstart} - start.hstart;
                    length = cut < width ? cut : width;
                    break;
                }
            }
            for (u32 pixel = 0; pixel < length; ++pixel) {
                const u32 x = u32{start.hstart} + kSpritePixelDelay + pixel;
                if (x < lo || x >= hi) {
                    continue;
                }
                const u32 value = sprite_bits(start, pixel);
                const u8 keep = static_cast<u8>(~(3u << shift));
                bits[x - lo] =
                    static_cast<u8>((bits[x - lo] & keep) | static_cast<u8>(value << shift));
            }
        }
        if (!found) {
            continue;
        }
        sprite_colours(bits, hi - lo, p, attached, line.odd_offset, colour, pair_of);
    }
    for (u32 x = lo; x < hi; ++x) {
        const u8 value = colour[x - lo];
        if (value == 0) {
            continue;
        }
        const u32 first = 2 * x - left;
        for (u32 column = first; column < first + 2; ++column) {
            if (sprite_in_front(playfield[column], pair_of[x - lo], line)) {
                out[column] = static_cast<u8>(kSpritePixelBase + value);
            }
        }
    }
}

}

void add_sprite_pixels(const SpriteLine& line, u32 left, u32 count, u8* pixels) {
    put_sprites(line, left, count, pixels, pixels);
}

void add_sprite_codes(const SpriteLine& line, u32 left, u32 count, const u8* pixels, u8* codes) {
    put_sprites(line, left, count, pixels, codes);
}

PlaneSpan sprite_span(const SpriteLine& line) {
    u32 first = 0;
    u32 stop = 0;
    const u32 starts = line.count;
    const u32 window_start = line.window_start;
    const u32 window_stop = window_edge(line.window_stop, line.window_stop_fine, 1);
    const u32 width = (16u << line.wide) * (4u >> line.res);
    const u32 words = 1u << line.wide;
    for (u32 i = 0; i < starts; ++i) {
        const SpriteStart& sprite = line.starts[i];
        // A start with no bits set shows nothing, as a blanked sprite.
        u32 bits = 0;
        for (u32 w = 0; w < words; ++w) {
            bits |= static_cast<u32>(data_word(sprite, w, false) |
                                     data_word(sprite, w, true));
        }
        if (bits == 0) {
            continue;
        }
        const u32 start = u32{sprite.hstart} + kSpritePixelDelay;
        const u32 p0 = 4 * start + sprite.fine;
        const u32 end = p0 + width;
        const u32 clip_end = (end + 3) / 4;
        const u32 from = start > window_start ? start : window_start;
        const u32 to = clip_end < window_stop ? clip_end : window_stop;
        if (from >= to) {
            continue;
        }
        if (first == stop) {
            first = from;
            stop = to;
        } else {
            first = from < first ? from : first;
            stop = to > stop ? to : stop;
        }
    }
    return PlaneSpan{first, stop};
}

}
