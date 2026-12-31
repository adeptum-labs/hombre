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

#include "../hardware/blit_shadow.hpp"
#include "../hardware/custom_chips.hpp"
#include "../hardware/palette.hpp"
#include "../pixel_format.hpp"
#include "gfx.hpp"

// Works out what a screen's user copper list does to each of its rows and
// columns, for the display to apply while it draws the screen.

namespace hombre {

// The screen a user copper list is worked out for.
struct CopperView {
    u32 rows;           // of the screen
    u32 shown_width;    // pixels of a row that show
    u32 across;         // the pixels 320 low resolution ones cover
    i32 left;           // the low resolution position of column 0, usually 0x81
    u32 delay;          // the system's own BPLCON1 delay, in quarters of a low resolution pixel
    u32 modes;          // BPLCON0's HIRES, HAM, DBLPF and SHRES as the system has them
    i32 bottom;         // the row waits end the list from, 10000 without a clip
    bool laced;
    bool deep;
    PixFmt fmt;
    u32 depth;
    u32 bytes_per_row;
    u32 fetched;        // the bytes a row shows of a plane, which a modulo counts from
    u32 planes[8];      // the addresses of the bitmap shown
};

// How far a row of chunky pixels moves on with BPL1MOD. A program made for
// planes counts a byte for eight pixels.
inline i32 chunky_advance(const CopperView& view, i32 modulo) {
    const i32 row = static_cast<i32>(view.bytes_per_row);
    const i32 bytes = static_cast<i32>(view.fetched) + modulo;
    if (row == 0 || bytes % row == 0) {
        return bytes;
    }
    const i32 plane_row = static_cast<i32>((view.shown_width + 15) / 16 * 2);
    const i32 planes = (plane_row + modulo) * 8 * static_cast<i32>(bytes_per_pixel(view.fmt));
    return planes % row == 0 ? planes : bytes;
}

inline void copper_wrap_clock(i32& line, u32& clock) {
    while (clock >= kBeamLineClocks) {
        clock -= kBeamLineClocks;
        ++line;
    }
}

inline u16 copper_shift(const CopperView& view, u32 delay) {
    if (delay <= view.delay) {
        return 0;
    }
    return static_cast<u16>((delay - view.delay) * static_cast<u64>(view.across) / 1280);
}

// Works out what list does on view. False without memory for it.
inline bool compile_user_copper(const NothrowArray<UserCopIns>& list, const CopperView& view,
                                CopperTable& out) {
    out = CopperTable{};
    const u32 lace = view.laced ? 2 : 1;
    const u32 plane_count = view.deep ? 1 : view.depth;
    out.lace = lace;
    out.planes = plane_count;
    const auto fail = [&out] {
        out = CopperTable{};
        return false;
    };
    struct Move {
        i32 line;
        u16 reg;
        u16 value;
    };
    NothrowArray<Move> row_moves;
    NothrowArray<Move> mod_moves;
    bool pointer_move = false;
    bool modulo_move = false;
    i32 line = -3;
    u32 clock = 0;
    u16 con3 = 0;
    constexpr u32 kModeBits = 0x8C40;
    for (u32 i = 0; i < list.size(); ++i) {
        const UserCopIns& ins = list[i];
        if (ins.wait) {
            const i32 row = static_cast<i16>(ins.first);
            if (row >= 10000 || row >= view.bottom) {
                break;
            }
            const i32 at = view.laced ? (row + 1) >> 1 : row;
            const u32 h = ins.second & 0xFE;
            clock += 4;
            copper_wrap_clock(line, clock);
            if (at > line) {
                line = at;
                clock = h;
                if (h >= kBeamLineClocks) {
                    ++line;
                    clock = 0;
                }
            } else if (at == line && h > clock) {
                clock = h;
            }
            clock += 2;
            copper_wrap_clock(line, clock);
            continue;
        }
        if (line < -2) {
            continue;
        }
        const i32 pos =
            line < 0 ? 0 : static_cast<i32>(2u * clock) - view.left;
        u64 x = pos <= 0 ? 0 : static_cast<u64>(pos) * view.across / 320;
        i32 color_line = line;
        if (x >= view.shown_width) {
            ++color_line;
            x = 0;
        }
        const i32 whole_line = pos <= 0 ? line : line + 1;
        const u32 reg = ins.first & CustomChips::kRegisterMask;
        const bool color = reg >= CustomChips::COLOR00 &&
                           (reg - CustomChips::COLOR00) / 2 < CustomChips::kColours;
        if (color) {
            const u32 index = (reg - CustomChips::COLOR00) / 2;
            const u32 bank = (con3 >> CustomChips::kBankShift) & 7;
            const bool low = (con3 & CustomChips::kLoct) != 0;
            const u32 row = static_cast<u32>(color_line > 0 ? color_line : 0) * lace;
            // Below the screen it shows nowhere, and a long list goes on for
            // more rows than the table can number.
            if (row < view.rows &&
                !out.colours.push_back(
                    CopperColour{static_cast<u16>(row),
                                 static_cast<u8>(bank * CustomChips::kColours + index), low,
                                 low ? rgb12_low(ins.second) : rgb12(ins.second),
                                 static_cast<u16>(x)})) {
                return fail();
            }
        } else if (reg == CustomChips::BPLCON3) {
            con3 = ins.second;
        } else if (reg == CustomChips::BPLCON0) {
            const bool mode_differs = ((ins.second ^ view.modes) & kModeBits) != 0;
            if (mode_differs && !view.deep) {
                out.beyond = true;
            } else if (!row_moves.push_back(
                           Move{whole_line, static_cast<u16>(reg), ins.second})) {
                return fail();
            }
        } else if (reg == CustomChips::BPLCON1 || reg == CustomChips::BPLCON4) {
            if (!row_moves.push_back(Move{whole_line, static_cast<u16>(reg), ins.second})) {
                return fail();
            }
        } else if (reg >= CustomChips::BPL1PTH && reg <= CustomChips::BPL8PTL) {
            const u32 plane = (reg - CustomChips::BPL1PTH) / 4;
            if (view.deep ? plane == 0 : plane < view.depth) {
                pointer_move = true;
                if (!row_moves.push_back(
                        Move{whole_line, static_cast<u16>(reg), ins.second})) {
                    return fail();
                }
            }
        } else if (reg == CustomChips::BPL1MOD || reg == CustomChips::BPL2MOD) {
            if (!(reg == CustomChips::BPL2MOD && view.deep)) {
                modulo_move = true;
                const i32 mod_line = clock < 0xD8 ? line : line + 1;
                if (!mod_moves.push_back(Move{mod_line, static_cast<u16>(reg), ins.second})) {
                    return fail();
                }
            }
        } else if (!view.deep) {
            out.beyond = true;
        }
        clock += 4;
        copper_wrap_clock(line, clock);
    }
    if (row_moves.empty() && mod_moves.empty()) {
        return true;
    }
    const u32 line_count = (view.rows + lace - 1) / lace;
    if (!out.rows.reserve(line_count)) {
        return fail();
    }
    if (pointer_move || modulo_move) {
        const u64 total = static_cast<u64>(line_count) * lace * plane_count;
        if (total > 0xFFFFFFFFu || !out.sources.reserve(static_cast<u32>(total))) {
            return fail();
        }
    }
    CopperRow state{{0, 0}, 0xFF, 0};
    CopperSource sources[2][CustomChips::kBitplanes]{};
    for (u32 f = 0; f < lace; ++f) {
        for (u32 p = 0; p < plane_count; ++p) {
            sources[f][p] = CopperSource{static_cast<u32>(f * view.bytes_per_row), false};
        }
    }
    bool has_modulo[2] = {false, false};
    i32 modulo[2] = {0, 0};
    u32 row_at = 0;
    u32 mod_at = 0;
    for (u32 line_no = 0; line_no < line_count; ++line_no) {
        while (row_at < row_moves.size() &&
               row_moves[row_at].line <= static_cast<i32>(line_no)) {
            const Move m = row_moves[row_at++];
            if (m.reg == CustomChips::BPLCON1) {
                const u32 v = m.value;
                const u32 d0 =
                    ((v & 15u) << 2) | ((v >> 8) & 3u) | (((v >> 10) & 3u) << 6);
                const u32 d1 = (((v >> 4) & 15u) << 2) | ((v >> 12) & 3u) |
                               (((v >> 14) & 3u) << 6);
                state.shift[0] = copper_shift(view, d0);
                state.shift[1] = copper_shift(view, d1);
            } else if (m.reg == CustomChips::BPLCON0) {
                const u32 v = m.value;
                const u32 count = ((v >> 12) & 7u) + ((v & 0x10u) != 0 ? 8u : 0u);
                state.planes =
                    count >= 8 ? 0xFFu : static_cast<u8>((1u << count) - 1u);
            } else if (m.reg == CustomChips::BPLCON4) {
                state.exclusive = static_cast<u8>(m.value >> 8);
            } else if (m.reg >= CustomChips::BPL1PTH && m.reg <= CustomChips::BPL8PTL) {
                const u32 plane = (m.reg - CustomChips::BPL1PTH) / 4;
                const CopperSource cur = sources[0][plane];
                const u32 addr = cur.absolute ? cur.at : view.planes[plane] + cur.at;
                const u32 now = (m.reg & 2u) != 0 ? ((addr & 0xFFFF0000u) | m.value)
                                                  : ((addr & 0xFFFFu) | (u32{m.value} << 16));
                for (u32 f = 0; f < lace; ++f) {
                    sources[f][plane] = CopperSource{now, true};
                }
            }
        }
        if (!out.rows.push_back(state)) {
            return fail();
        }
        if (pointer_move || modulo_move) {
            for (u32 f = 0; f < lace; ++f) {
                for (u32 p = 0; p < plane_count; ++p) {
                    if (!out.sources.push_back(sources[f][p])) {
                        return fail();
                    }
                }
            }
        }
        while (mod_at < mod_moves.size() &&
               mod_moves[mod_at].line <= static_cast<i32>(line_no)) {
            const Move m = mod_moves[mod_at++];
            const u32 group = m.reg == CustomChips::BPL1MOD ? 0u : 1u;
            has_modulo[group] = true;
            modulo[group] = static_cast<i32>(static_cast<i16>(m.value & 0xFFFEu));
        }
        for (u32 f = 0; f < lace; ++f) {
            for (u32 p = 0; p < plane_count; ++p) {
                i32 advance;
                if (view.deep) {
                    advance = has_modulo[0]
                                  ? chunky_advance(view, modulo[0])
                                  : static_cast<i32>(view.bytes_per_row * lace);
                } else {
                    const u32 group = p & 1u;
                    advance = has_modulo[group]
                                  ? static_cast<i32>(view.fetched) + modulo[group]
                                  : static_cast<i32>(view.bytes_per_row * lace);
                }
                sources[f][p].at += static_cast<u32>(advance);
            }
        }
    }
    return true;
}

// The state of the line that screen row y is on.
inline CopperRow copper_row(const CopperTable& table, u32 y) {
    const CopperRow plain{{0, 0}, 0xFF, 0};
    if (table.rows.empty()) {
        return plain;
    }
    const u32 line = y / table.lace;
    return line < table.rows.size() ? table.rows[line] : plain;
}

// The address of screen row y of a plane that starts at base.
inline u32 copper_source(const CopperTable* table, u32 y, u32 plane, u32 base,
                         u32 bytes_per_row) {
    const u32 own = base + y * bytes_per_row;
    if (table == nullptr || table->sources.empty() || plane >= table->planes) {
        return own;
    }
    const u64 index = static_cast<u64>(y) * table->planes + plane;
    if (index >= table->sources.size()) {
        return own;
    }
    const CopperSource& source = table->sources[static_cast<u32>(index)];
    return source.absolute ? source.at : base + source.at;
}

// Whether screen row y takes any of the bitmap's rows first to last: bytes of
// each plane, plane p starting at base[p]. A plane whose pointer the list
// sets may show another of the planes.
inline bool copper_row_shows(const CopperTable& table, u32 y, const u32* base, u32 planes,
                             u32 bytes_per_row, u32 bytes, u32 first, u32 last) {
    const i64 begin = static_cast<i64>(first) * bytes_per_row;
    const i64 end = (static_cast<i64>(last) + 1) * bytes_per_row;
    const auto shows = [&](u32 at, u32 plane) {
        const i64 start = static_cast<i32>(at - base[plane]);
        return start < end && start + static_cast<i64>(bytes) > begin;
    };
    for (u32 p = 0; p < planes; ++p) {
        const u32 at = copper_source(&table, y, p, base[p], bytes_per_row);
        if (shows(at, p)) {
            return true;
        }
        const u64 index = static_cast<u64>(y) * table.planes + p;
        if (p >= table.planes || index >= table.sources.size() ||
            !table.sources[static_cast<u32>(index)].absolute) {
            continue;
        }
        for (u32 other = 0; other < planes; ++other) {
            if (shows(at, other)) {
                return true;
            }
        }
    }
    return false;
}

// The colours a list has a screen of fmt show, as CopperPainter picks them: a
// true colour pixel shows the pen that was moved last of those whose colour in
// the ColorMap is the pixel's.
class CopperShown {
public:
    CopperShown(PixFmt fmt, const u32* palette) {
        u32 pixels[kPens];
        for (u32 pen = 0; pen < kPens; ++pen) {
            pens_[pen] = palette[pen];
            place_[pen] = static_cast<u16>(pen);
            shown_[pen] = palette[pen];
            if (fmt == PixFmt::Lut8) {
                continue;
            }
            const u32 pixel = encode_rgb(fmt, static_cast<u8>(palette[pen] >> 16),
                                         static_cast<u8>(palette[pen] >> 8),
                                         static_cast<u8>(palette[pen]));
            pixels[pen] = pixel;
            for (u32 other = 0; other < pen; ++other) {
                if (pixels[other] == pixel) {
                    place_[pen] = static_cast<u16>(other);
                    break;
                }
            }
            u8 r = 0, g = 0, b = 0;
            decode_rgb(fmt, pixel, r, g, b);
            shown_[pen] = (u32{r} << 16) | (u32{g} << 8) | b;
        }
        shown_[kZero] = palette[0];
    }

    // The place a change shows in: the one the pens of its colour share. What
    // shows where no pixel lies, colour 0, has a place of its own.
    u32 place(const CopperColour& change) const { return place_[change.pen]; }
    static constexpr u32 kZero = 256;
    u32 shown(u32 place) const { return shown_[place]; }

    void apply(const CopperColour& change) {
        u32& pen = pens_[change.pen];
        pen = change.low ? ((pen & 0xF0F0F0u) | change.rgb) : change.rgb;
        shown_[place_[change.pen]] = pen;
        if (change.pen == 0) {
            shown_[kZero] = pen;
        }
    }

private:
    static constexpr u32 kPens = 256;

    u32 pens_[kPens];
    u32 shown_[kPens + 1];
    u16 place_[kPens];
};

// Marks in due, a byte for each of rows screen rows, those that before and
// now show differently on a screen of fmt over palette. False without memory.
inline bool copper_rows_due(const CopperTable& before, const CopperTable& now, PixFmt fmt,
                            const u32* palette, u32 rows, NothrowArray<u8>& due) {
    if (!due.resize(rows, static_cast<u8>(0))) {
        return false;
    }
    if (before.lace != now.lace || before.planes != now.planes) {
        for (u32 y = 0; y < rows; ++y) {
            due[y] = 1;
        }
        return true;
    }
    CopperShown before_shown(fmt, palette);
    CopperShown now_shown = before_shown;
    u32 different = 0;
    const auto apply = [&different](CopperShown& own, const CopperShown& other,
                                    const CopperColour& change) {
        const u32 places[2] = {own.place(change), CopperShown::kZero};
        const u32 count = change.pen == 0 ? 2 : 1;
        for (u32 i = 0; i < count; ++i) {
            different -= own.shown(places[i]) != other.shown(places[i]) ? 1 : 0;
        }
        own.apply(change);
        for (u32 i = 0; i < count; ++i) {
            different += own.shown(places[i]) != other.shown(places[i]) ? 1 : 0;
        }
    };
    const auto left_change = [](const CopperColour& change, u32 row) {
        return change.row < row || (change.row == row && change.x == 0);
    };
    const auto same_mid_line = [&before, &now](u32 start_before, u32 start_now, u32 row) {
        u32 bi = start_before;
        u32 ni = start_now;
        while (true) {
            const bool b_more = bi < before.colours.size() &&
                                before.colours[bi].row == row && before.colours[bi].x > 0;
            const bool n_more = ni < now.colours.size() && now.colours[ni].row == row &&
                                now.colours[ni].x > 0;
            if (!b_more && !n_more) {
                return true;
            }
            if (!b_more || !n_more || !(before.colours[bi] == now.colours[ni])) {
                return false;
            }
            ++bi;
            ++ni;
        }
    };
    u32 before_at = 0;
    u32 now_at = 0;
    const u32 lace = before.lace;
    const u32 planes = before.planes;
    for (u32 y = 0; y < rows; ++y) {
        const u32 line_row = y - y % lace;
        while (before_at < before.colours.size() &&
               left_change(before.colours[before_at], line_row)) {
            apply(before_shown, now_shown, before.colours[before_at++]);
        }
        while (now_at < now.colours.size() &&
               left_change(now.colours[now_at], line_row)) {
            apply(now_shown, before_shown, now.colours[now_at++]);
        }
        bool is_due = different != 0;
        if (!is_due && !same_mid_line(before_at, now_at, line_row)) {
            is_due = true;
        }
        if (!is_due && !(copper_row(before, y) == copper_row(now, y))) {
            is_due = true;
        }
        if (!is_due) {
            for (u32 plane = 0; plane < planes && !is_due; ++plane) {
                const u64 index = static_cast<u64>(y) * planes + plane;
                const bool b_has = index < before.sources.size();
                const bool n_has = index < now.sources.size();
                if (!b_has && !n_has) {
                    continue;
                }
                if (b_has != n_has) {
                    is_due = true;
                    break;
                }
                const CopperSource& b = before.sources[static_cast<u32>(index)];
                const CopperSource& n = now.sources[static_cast<u32>(index)];
                if (b.absolute || n.absolute || b.at != n.at) {
                    is_due = true;
                }
            }
        }
        due[y] = is_due ? 1 : 0;
    }
    return true;
}

}
