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

#include "chrome_palette.hpp"

namespace hombre::chrome {

namespace {

constexpr u32 kText = 2;
constexpr u32 kShine = 3;
constexpr u32 kShadow = 4;
constexpr u32 kFill = 5;
constexpr u32 kFillText = 6;
constexpr u32 kBackground = 7;
constexpr u32 kBarDetail = 9;
constexpr u32 kBarBlock = 10;

constexpr u32 lighten(u32 rgb, u32 percent) {
    return detail::lerp_rgb(rgb, 0xFFFFFF, percent, 100);
}

constexpr u32 darken(u32 rgb, u32 percent) {
    return detail::lerp_rgb(rgb, 0x000000, percent, 100);
}

// The places of the 32 derived colours, in the order kDerivedBase gives
// them.
constexpr u32 kMp = 4;
constexpr u32 kMl = 5;
constexpr u32 kMlit = 6;
constexpr u32 kMg = 7;
constexpr u32 kAb0 = 8;
constexpr u32 kAb4 = 12;
constexpr u32 kAb7 = 15;
constexpr u32 kIb0 = 16;
constexpr u32 kIb5 = 21;
constexpr u32 kFd = 22;
constexpr u32 kFl = 23;
constexpr u32 kCloseFillIndex = 24;
constexpr u32 kCr = 25;
constexpr u32 kK0 = 26;
constexpr u32 kK1 = 27;
constexpr u32 kK2 = 28;
constexpr u32 kTr = 29;
constexpr u32 kTa = 30;
constexpr u32 kTi = 31;

constexpr i32 clamp_channel(i32 value) {
    return value < 0 ? 0 : value > 255 ? 255 : value;
}

constexpr u32 pack(i32 red, i32 green, i32 blue) {
    return (static_cast<u32>(clamp_channel(red)) << 16) |
           (static_cast<u32>(clamp_channel(green)) << 8) |
           static_cast<u32>(clamp_channel(blue));
}

constexpr u32 channel(u32 rgb, u32 index) {
    return (rgb >> (16 - 8 * index)) & 0xFF;
}

constexpr u32 add(u32 colour, i32 red, i32 green, i32 blue) {
    return pack(static_cast<i32>(channel(colour, 0)) + red,
                static_cast<i32>(channel(colour, 1)) + green,
                static_cast<i32>(channel(colour, 2)) + blue);
}

constexpr u32 follow(u32 table, u32 pen, u32 default_pen) {
    return pack(static_cast<i32>(channel(table, 0)) + static_cast<i32>(channel(pen, 0)) -
                    static_cast<i32>(channel(default_pen, 0)),
                static_cast<i32>(channel(table, 1)) + static_cast<i32>(channel(pen, 1)) -
                    static_cast<i32>(channel(default_pen, 1)),
                static_cast<i32>(channel(table, 2)) + static_cast<i32>(channel(pen, 2)) -
                    static_cast<i32>(channel(default_pen, 2)));
}

constexpr u32 accent(u32 table, u32 fill) {
    const i32 delta[3] = {static_cast<i32>(channel(table, 0)) - 0x66,
                          static_cast<i32>(channel(table, 1)) - 0x88,
                          static_cast<i32>(channel(table, 2)) - 0xBB};
    u32 order[3] = {0, 1, 2};
    for (u32 i = 1; i < 3; ++i) {
        for (u32 j = i; j > 0 && channel(fill, order[j - 1]) > channel(fill, order[j]); --j) {
            const u32 swap = order[j - 1];
            order[j - 1] = order[j];
            order[j] = swap;
        }
    }
    u32 out[3]{};
    for (u32 i = 0; i < 3; ++i) {
        out[order[i]] =
            static_cast<u32>(clamp_channel(static_cast<i32>(channel(fill, order[i])) + delta[i]));
    }
    return (out[0] << 16) | (out[1] << 8) | out[2];
}

constexpr u32 lerp_pc(u32 from, u32 to, u32 percent) {
    return (from * (100 - percent) + to * percent) / 100;
}

constexpr u32 tint(u32 table, u32 fill, u32 percent) {
    return pack(static_cast<i32>(lerp_pc(channel(fill, 0), 0xFF, percent)) +
                    static_cast<i32>(channel(table, 0)) -
                    static_cast<i32>(lerp_pc(0x66, 0xFF, percent)),
                static_cast<i32>(lerp_pc(channel(fill, 1), 0xFF, percent)) +
                    static_cast<i32>(channel(table, 1)) -
                    static_cast<i32>(lerp_pc(0x88, 0xFF, percent)),
                static_cast<i32>(lerp_pc(channel(fill, 2), 0xFF, percent)) +
                    static_cast<i32>(channel(table, 2)) -
                    static_cast<i32>(lerp_pc(0xBB, 0xFF, percent)));
}

constexpr u32 relative(u32 base, u32 table, u32 base_table) {
    return add(base, static_cast<i32>(channel(table, 0)) -
                        static_cast<i32>(channel(base_table, 0)),
               static_cast<i32>(channel(table, 1)) -
                   static_cast<i32>(channel(base_table, 1)),
               static_cast<i32>(channel(table, 2)) -
                   static_cast<i32>(channel(base_table, 2)));
}

constexpr u32 between(u32 first, u32 second, u32 table, u32 first_table, u32 second_table) {
    return pack((static_cast<i32>(channel(first, 0)) + static_cast<i32>(channel(second, 0))) / 2 +
                    static_cast<i32>(channel(table, 0)) -
                    (static_cast<i32>(channel(first_table, 0)) +
                     static_cast<i32>(channel(second_table, 0))) / 2,
                (static_cast<i32>(channel(first, 1)) + static_cast<i32>(channel(second, 1))) / 2 +
                    static_cast<i32>(channel(table, 1)) -
                    (static_cast<i32>(channel(first_table, 1)) +
                     static_cast<i32>(channel(second_table, 1))) / 2,
                (static_cast<i32>(channel(first, 2)) + static_cast<i32>(channel(second, 2))) / 2 +
                    static_cast<i32>(channel(table, 2)) -
                    (static_cast<i32>(channel(first_table, 2)) +
                     static_cast<i32>(channel(second_table, 2))) / 2);
}

constexpr u32 luma(u32 colour) {
    return (54 * channel(colour, 0) + 183 * channel(colour, 1) + 19 * channel(colour, 2)) >> 8;
}

constexpr u32 farthest(u32 one, u32 other) {
    u32 far = 0;
    for (u32 i = 0; i < 3; ++i) {
        const u32 a = channel(one, i);
        const u32 b = channel(other, i);
        const u32 d = a > b ? a - b : b - a;
        if (d > far) {
            far = d;
        }
    }
    return far;
}

u32 legible(u32 ink, const u32* grounds, u32 count, u32 need) {
    u32 sum = 0;
    bool clear = true;
    for (u32 i = 0; i < count; ++i) {
        const u32 ground = luma(grounds[i]);
        sum += ground;
        const u32 ink_luma = luma(ink);
        const u32 d = ink_luma > ground ? ink_luma - ground : ground - ink_luma;
        if (d < need) {
            clear = false;
        }
    }
    if (clear) {
        return ink;
    }
    return sum / count >= 128 ? 0x000000 : 0xFFFFFF;
}

constexpr u32 luma_distance(u32 one, u32 other) {
    const u32 a = luma(one);
    const u32 b = luma(other);
    return a > b ? a - b : b - a;
}

// The least distance of ink from any of the grounds.
u32 nearest(u32 ink, const u32* grounds, u32 count) {
    u32 least = 255;
    for (u32 i = 0; i < count; ++i) {
        const u32 d = luma_distance(ink, grounds[i]);
        if (d < least) {
            least = d;
        }
    }
    return least;
}

// An ink that legible already set for its grounds, also kept clear of one
// more ground it stands on elsewhere: black or white when one of them
// still clears the first grounds by need, else, with fall_back, the one
// of ink, black and white farthest from all of them.
u32 also_on(u32 ink, const u32* grounds, u32 count, u32 need, u32 other, u32 other_need,
            bool fall_back) {
    if (luma_distance(ink, other) >= other_need) {
        return ink;
    }
    const u32 extremes[2] = {0x000000u, 0xFFFFFFu};
    for (const u32 candidate : extremes) {
        if (nearest(candidate, grounds, count) >= need &&
            luma_distance(candidate, other) >= other_need) {
            return candidate;
        }
    }
    if (!fall_back) {
        return ink;
    }
    u32 best = ink;
    u32 best_distance = 0;
    const u32 candidates[3] = {ink, 0x000000u, 0xFFFFFFu};
    for (const u32 candidate : candidates) {
        u32 d = nearest(candidate, grounds, count);
        const u32 to_other = luma_distance(candidate, other);
        d = to_other < d ? to_other : d;
        if (d > best_distance) {
            best = candidate;
            best_distance = d;
        }
    }
    return best;
}

u32 warn_ink(u32 ink, const u32* grounds, u32 count, u32 need) {
    u32 sum = 0;
    bool clear = true;
    for (u32 i = 0; i < count; ++i) {
        const u32 ground = luma(grounds[i]);
        sum += ground;
        const u32 ink_luma = luma(ink);
        const u32 d = ink_luma > ground ? ink_luma - ground : ground - ink_luma;
        if (d < need) {
            clear = false;
        }
    }
    if (clear) {
        return ink;
    }
    return sum / count >= 128 ? 0x800000 : 0xFFA098;
}

// The offset a surface takes from the BACKGROUNDPEN colour, kept inside
// what the theme's surface table colours leave between black and white.
struct SurfaceOffset {
    i32 red;
    i32 green;
    i32 blue;
};

SurfaceOffset surface_offset(const u32* table, const u8* pens, u32 count, const u32* pen_rgb) {
    i32 low[3] = {255, 255, 255};
    i32 high[3] = {0, 0, 0};
    for (u32 i = 0; i < count; ++i) {
        for (u32 c = 0; c < 3; ++c) {
            const i32 value = static_cast<i32>(channel(table[pens[i]], c));
            if (value < low[c]) {
                low[c] = value;
            }
            if (value > high[c]) {
                high[c] = value;
            }
        }
    }
    SurfaceOffset offset{};
    const i32 delta[3] = {
        static_cast<i32>(channel(pen_rgb[kBackground], 0)) -
            static_cast<i32>(channel(kDefaultPenRgb[kBackground], 0)),
        static_cast<i32>(channel(pen_rgb[kBackground], 1)) -
            static_cast<i32>(channel(kDefaultPenRgb[kBackground], 1)),
        static_cast<i32>(channel(pen_rgb[kBackground], 2)) -
            static_cast<i32>(channel(kDefaultPenRgb[kBackground], 2)),
    };
    const i32 limit_low[3] = {-low[0], -low[1], -low[2]};
    const i32 limit_high[3] = {255 - high[0], 255 - high[1], 255 - high[2]};
    offset.red = delta[0] < limit_low[0] ? limit_low[0]
                : delta[0] > limit_high[0] ? limit_high[0]
                                           : delta[0];
    offset.green = delta[1] < limit_low[1] ? limit_low[1]
                  : delta[1] > limit_high[1] ? limit_high[1]
                                             : delta[1];
    offset.blue = delta[2] < limit_low[2] ? limit_low[2]
                 : delta[2] > limit_high[2] ? limit_high[2]
                                            : delta[2];
    return offset;
}

constexpr u32 surface(u32 colour, const SurfaceOffset& offset) {
    return add(colour, offset.red, offset.green, offset.blue);
}

void default_palette(const u32* table, u32* out) {
    for (u32 i = 0; i < kScreenBarSteps; ++i) {
        out[kScreenBar0 - kDerivedBase + i] =
            screen_bar_rgb(kDefaultPenRgb[kBarBlock], i);
    }
    for (u32 i = 0; i < 4; ++i) {
        out[kMenuPaperPen - kDerivedBase + i] = kMenuPalette[i];
    }
    for (u32 i = kChromeBase - kDerivedBase; i < kDerivedCount; ++i) {
        out[i] = table[i];
    }
}

// The monitor's table of a theme that follows the pens: its window pens
// round the screen bar and menu of the 3.1 defaults, the FILLPEN colour
// shading the bar.
void pens_monitor_table(const u32* theme, u32* table) {
    for (u32 i = 0; i < kScreenBarSteps; ++i) {
        table[i] = screen_bar_rgb(kDefaultPenRgb[kFill], i);
    }
    for (u32 i = 0; i < 4; ++i) {
        table[kMp + i] = kMenuPalette[i];
    }
    for (u32 i = kAb0; i < kDerivedCount; ++i) {
        table[i] = theme[i];
    }
}

void shift(u32* out, u32 pen, i32 amount) {
    out[pen] = add(out[pen], amount, amount, amount);
}

// The ghost ink writes on the window's ground too, which is pen 0 and no
// surface of the theme: one too near to it goes between it and the text.
void keep_ghost_off_ground(u32* out, u32 ground) {
    if (luma_distance(out[kMg], ground) < 56) {
        out[kMg] = detail::lerp_rgb(ground, out[kFd], 60, 100);
    }
}

void hombre_rules(const u32* table, const u32* pen_rgb, u32* out, bool safeguards) {
    for (u32 i = 0; i < kScreenBarSteps; ++i) {
        out[i] = follow(table[i], pen_rgb[kFill], kDefaultPenRgb[kFill]);
    }
    out[kMp] = follow(table[kMp], pen_rgb[kBarBlock], kDefaultPenRgb[kBarBlock]);
    out[kMl] = follow(table[kMl], pen_rgb[kBarDetail], kDefaultPenRgb[kBarDetail]);
    out[kMlit] = follow(table[kMlit], pen_rgb[kFillText], kDefaultPenRgb[kFillText]);
    for (u32 i = kAb0; i <= kAb7; ++i) {
        out[i] = accent(table[i], pen_rgb[kFill]);
    }
    constexpr u8 kSurfaces[] = {kIb0, kIb0 + 1, kIb0 + 2, kIb0 + 3, kIb0 + 4, kIb5,
                                kK0, kK1, kK2, kTr};
    const SurfaceOffset offset =
        surface_offset(table, kSurfaces, sizeof kSurfaces, pen_rgb);
    for (const u8 pen : kSurfaces) {
        out[pen] = surface(table[pen], offset);
    }
    out[kFd] = follow(table[kFd], pen_rgb[kShadow], kDefaultPenRgb[kShadow]);
    out[kFl] = follow(table[kFl], pen_rgb[kShine], kDefaultPenRgb[kShine]);
    out[kCloseFillIndex] = table[kCloseFillIndex];
    out[kCr] = table[kCr];
    out[kTa] = follow(table[kTa], pen_rgb[kShine], kDefaultPenRgb[kShine]);
    out[kTi] = follow(table[kTi], pen_rgb[kText], kDefaultPenRgb[kText]);
    out[kMg] = between(out[kMp], out[kMl], table[kMg], table[kMp], table[kMl]);
    if (!safeguards) {
        return;
    }
    // 1: the selection against the paper.
    if (farthest(out[kAb4], out[kIb0]) < 40) {
        const i32 amount = luma(out[kIb0]) >= 128 ? -48 : 48;
        for (u32 pen = kAb0; pen <= kAb7; ++pen) {
            shift(out, pen, amount);
        }
    }
    // 2: ink on the surfaces, the window interior being pen 0.
    const u32 fd_grounds[3] = {out[kIb0], out[kIb5], pen_rgb[kBackground]};
    out[kFd] = legible(out[kFd], fd_grounds, 3, 96);
    // 3: the bevel light writes on the selection, so the selection moves.
    const u32 light = luma(out[kFl]);
    const u32 selection = luma(out[kAb4]);
    const u32 distance = light > selection ? light - selection : selection - light;
    if (distance < 96) {
        const i32 amount = light >= selection ? -static_cast<i32>(96 - distance)
                                              : static_cast<i32>(96 - distance);
        for (u32 pen = kAb0; pen <= kAb7; ++pen) {
            shift(out, pen, amount);
        }
    }
    // 4: titles.
    const u32 title_grounds[2] = {out[kAb0], out[kAb7]};
    out[kTa] = legible(out[kTa], title_grounds, 2, 96);
    const u32 inactive_grounds[2] = {out[kIb0], out[kIb5]};
    out[kTi] = legible(out[kTi], inactive_grounds, 2, 64);
    // 5: menus and the screen bar.
    const u32 menu_grounds[1] = {out[kMp]};
    out[kMl] = legible(out[kMl], menu_grounds, 1, 96);
    const u32 bar_grounds[3] = {out[kMp], out[0], out[3]};
    out[kMl] = legible(out[kMl], bar_grounds, 3, 96);
    // 6: the warning ink.
    const u32 warn_grounds[2] = {out[kIb0], pen_rgb[kBackground]};
    out[kCr] = warn_ink(out[kCr], warn_grounds, 2, 64);
}

void os4_rules(const u32* table, const u32* pen_rgb, u32* out) {
    for (u32 i = 0; i < kScreenBarSteps; ++i) {
        out[i] = follow(table[i], pen_rgb[kBarBlock], kDefaultPenRgb[kBarBlock]);
    }
    out[kMp] = follow(table[kMp], pen_rgb[kBarBlock], kDefaultPenRgb[kBarBlock]);
    out[kMl] = follow(table[kMl], pen_rgb[kBarDetail], kDefaultPenRgb[kBarDetail]);
    out[kMlit] = follow(table[kMlit], pen_rgb[kFillText], kDefaultPenRgb[kFillText]);
    for (u32 i = 0; i < 4; ++i) {
        const u32 percents[4] = {70, 55, 40, 25};
        out[kAb0 + i] = tint(table[kAb0 + i], pen_rgb[kFill], percents[i]);
    }
    for (u32 i = 4; i < 8; ++i) {
        out[kAb0 + i] = accent(table[kAb0 + i], pen_rgb[kFill]);
    }
    constexpr u8 kSurfaces[] = {kIb0, kIb0 + 1, kIb0 + 2, kIb0 + 3, kIb0 + 4, kIb5,
                                kK0, kK1, kK2, kTr};
    const SurfaceOffset offset =
        surface_offset(table, kSurfaces, sizeof kSurfaces, pen_rgb);
    for (const u8 pen : kSurfaces) {
        out[pen] = surface(table[pen], offset);
    }
    out[kFd] = follow(table[kFd], pen_rgb[kShadow], kDefaultPenRgb[kShadow]);
    out[kFl] = follow(table[kFl], pen_rgb[kShine], kDefaultPenRgb[kShine]);
    out[kCloseFillIndex] = table[kCloseFillIndex];
    out[kCr] = table[kCr];
    out[kTa] = follow(table[kTa], pen_rgb[kFillText], kDefaultPenRgb[kFillText]);
    out[kTi] = follow(table[kTi], pen_rgb[kText], kDefaultPenRgb[kText]);
    out[kMg] = between(out[kMp], out[kMl], table[kMg], table[kMp], table[kMl]);
    // 1: the selection against the paper and the list ground.
    if (farthest(out[kAb4], out[kIb0 + 2]) < 40 || farthest(out[kAb4], out[kIb0 + 3]) < 40) {
        const i32 amount = luma(out[kIb0 + 2]) >= 128 ? -48 : 48;
        for (u32 pen = kAb4; pen <= kAb7; ++pen) {
            shift(out, pen, amount);
        }
    }
    // 2: ink on the surfaces, and the outline beside the border it bounds,
    // where the ink can be had without losing the surfaces.
    const u32 fd_grounds[2] = {out[kIb0], out[kIb5]};
    out[kFd] = legible(out[kFd], fd_grounds, 2, 96);
    out[kFd] = also_on(out[kFd], fd_grounds, 2, 96, out[kAb4], 40, false);
    // Else the border moves off the outline, as far as the selection stays
    // clear of the paper and the list.
    if (luma_distance(out[kFd], out[kAb4]) < 40) {
        const i32 ink = static_cast<i32>(luma(out[kFd]));
        const i32 target = ink >= 128 ? ink - 40 : ink + 40;
        const i32 amount = target - static_cast<i32>(luma(out[kAb4]));
        u32 moved[kDerivedCount];
        for (u32 i = 0; i < kDerivedCount; ++i) {
            moved[i] = out[i];
        }
        for (u32 pen = kAb4; pen <= kAb7; ++pen) {
            shift(moved, pen, amount);
        }
        if (luma_distance(out[kFd], moved[kAb4]) >= 40 &&
            farthest(moved[kAb4], out[kIb0 + 2]) >= 40 &&
            farthest(moved[kAb4], out[kIb0 + 3]) >= 40) {
            for (u32 pen = kAb4; pen <= kAb7; ++pen) {
                out[pen] = moved[pen];
            }
        }
    }
    // 3: the titles, and the bar under them.
    const u32 title_grounds[2] = {out[kAb0], out[kAb0 + 6]};
    out[kTa] = legible(out[kTa], title_grounds, 2, 96);
    for (u32 pen = kAb0; pen <= kAb0 + 6; ++pen) {
        const u32 pen_luma = luma(out[pen]);
        const u32 title_luma = luma(out[kTa]);
        const u32 distance = pen_luma > title_luma ? pen_luma - title_luma
                                                   : title_luma - pen_luma;
        if (distance < 96) {
            shift(out, pen, pen_luma >= title_luma ? static_cast<i32>(96 - distance)
                                                   : -static_cast<i32>(96 - distance));
        }
    }
    const u32 inactive_grounds[2] = {out[kIb0], out[kIb5]};
    out[kTi] = legible(out[kTi], inactive_grounds, 2, 64);
    // 4: the ink on the selection and the current tab's label.
    const u32 selection_grounds[2] = {out[kAb0 + 2], out[kAb4]};
    out[kMlit] = legible(out[kMlit], selection_grounds, 2, 96);
    const u32 tab_grounds[2] = {out[kAb0], out[kAb0 + 2]};
    out[kAb7] = legible(out[kAb7], tab_grounds, 2, 96);
    // 5: menus and the screen bar.
    const u32 menu_grounds[1] = {out[kMp]};
    out[kMl] = legible(out[kMl], menu_grounds, 1, 96);
    const u32 bar_grounds[3] = {out[kMp], out[0], out[3]};
    out[kMl] = legible(out[kMl], bar_grounds, 3, 96);
    keep_ghost_off_ground(out, pen_rgb[kBackground]);
    const u32 ghost_grounds[2] = {out[kIb0 + 3], out[kIb5]};
    out[kMg] = legible(out[kMg], ghost_grounds, 2, 40);
    // Ghosted menu items stand on the menu paper.
    out[kMg] = also_on(out[kMg], ghost_grounds, 2, 40, out[kMp], 40, true);
    // 6: the warnings and the group titles.
    const u32 warning_grounds[2] = {out[kIb0 + 2], out[kIb0 + 3]};
    out[kCr] = warn_ink(out[kCr], warning_grounds, 2, 64);
    const u32 group_grounds[1] = {out[kIb0 + 2]};
    out[kCloseFillIndex] = warn_ink(out[kCloseFillIndex], group_grounds, 1, 64);
}

void elementary_rules(const u32* table, const u32* pen_rgb, u32* out) {
    for (u32 i = 0; i < kScreenBarSteps; ++i) {
        out[i] = follow(table[i], pen_rgb[kBarDetail], kDefaultPenRgb[kBarDetail]);
    }
    out[kMp] = follow(table[kMp], pen_rgb[kBarBlock], kDefaultPenRgb[kBarBlock]);
    out[kMl] = follow(table[kMl], pen_rgb[kBarDetail], kDefaultPenRgb[kBarDetail]);
    out[kMlit] = follow(table[kMlit], pen_rgb[kShine], kDefaultPenRgb[kShine]);
    constexpr u8 kSurfaces[] = {kAb0, kAb0 + 1, kAb0 + 2, kIb0, kIb0 + 1, kIb0 + 2,
                                kIb0 + 3, kIb0 + 4, kIb5, kK0, kK1, kTr};
    const SurfaceOffset offset =
        surface_offset(table, kSurfaces, sizeof kSurfaces, pen_rgb);
    for (const u8 pen : kSurfaces) {
        out[pen] = surface(table[pen], offset);
    }
    for (u32 pen = kAb0 + 3; pen <= kAb7; ++pen) {
        out[pen] = accent(table[pen], pen_rgb[kFill]);
    }
    out[kFd] = follow(table[kFd], pen_rgb[kShadow], kDefaultPenRgb[kShadow]);
    out[kFl] = follow(table[kFl], pen_rgb[kShine], kDefaultPenRgb[kShine]);
    out[kCloseFillIndex] = table[kCloseFillIndex];
    out[kCr] = table[kCr];
    out[kTa] = follow(table[kTa], pen_rgb[kText], kDefaultPenRgb[kText]);
    out[kMg] = relative(out[kIb0 + 2], table[kMg], table[kIb0 + 2]);
    out[kK2] = relative(out[kIb0 + 2], table[kK2], table[kIb0 + 2]);
    out[kTi] = between(out[kTa], out[kAb0 + 1], table[kTi], table[kTa], table[kAb0 + 1]);
    // 1: the selection against the paper.
    if (farthest(out[kAb4], out[kIb0 + 2]) < 40) {
        const i32 amount = luma(out[kIb0 + 2]) >= 128 ? -48 : 48;
        for (u32 pen = kAb0 + 3; pen <= kAb7; ++pen) {
            shift(out, pen, amount);
        }
    }
    // 2: ink on the surfaces.
    const u32 fd_grounds[2] = {out[kIb0], out[kIb5]};
    out[kFd] = legible(out[kFd], fd_grounds, 2, 96);
    // 3: ink on the selection.
    const u32 selection_grounds[2] = {out[kAb4], out[kAb0 + 5]};
    out[kMlit] = legible(out[kMlit], selection_grounds, 2, 96);
    // 4: titles.
    const u32 title_grounds[2] = {out[kAb0], out[kAb0 + 2]};
    out[kTa] = legible(out[kTa], title_grounds, 2, 96);
    const u32 inactive_grounds[2] = {out[kIb0], out[kIb5]};
    out[kTi] = legible(out[kTi], inactive_grounds, 2, 64);
    // 5: menus and the screen bar.
    const u32 menu_grounds[1] = {out[kMp]};
    out[kMl] = legible(out[kMl], menu_grounds, 1, 96);
    const u32 first = luma(out[kMp]) > luma(out[0]) ? luma(out[kMp]) - luma(out[0])
                                                    : luma(out[0]) - luma(out[kMp]);
    const u32 last = luma(out[kMp]) > luma(out[3]) ? luma(out[kMp]) - luma(out[3])
                                                   : luma(out[3]) - luma(out[kMp]);
    const u32 distance = first < last ? first : last;
    if (distance < 96) {
        const i32 amount = luma(out[kMp]) >= luma(out[1])
                               ? -static_cast<i32>(96 - distance)
                               : static_cast<i32>(96 - distance);
        for (u32 pen = 0; pen < kScreenBarSteps; ++pen) {
            shift(out, pen, amount);
        }
        // A shift that black or white stopped short goes to the far end.
        for (u32 pen = 0; pen < kScreenBarSteps; ++pen) {
            if (luma_distance(out[pen], out[kMp]) < 96) {
                out[pen] = luma(out[kMp]) >= 128 ? 0x000000 : 0xFFFFFF;
            }
        }
    }
    keep_ghost_off_ground(out, pen_rgb[kBackground]);
    const u32 ghost_grounds[2] = {out[kMp], out[kIb0 + 2]};
    out[kMg] = legible(out[kMg], ghost_grounds, 2, 48);
    // 6: the warning ink.
    const u32 warning_grounds[3] = {out[kIb0 + 2], out[kIb0], out[kK0]};
    out[kCr] = warn_ink(out[kCr], warning_grounds, 3, 64);
}

void copy_table(const u32* table, u32* out) {
    for (u32 i = 0; i < kDerivedCount; ++i) {
        out[i] = table[i];
    }
}

// The colours the skin's rule makes of a table that follows the pens.
void rules_of_skin(Skin skin, const u32* table, const u32* pens, u32* out, bool safeguards) {
    switch (skin) {
    case Skin::OS4:
        os4_rules(table, pens, out);
        break;
    case Skin::Elementary:
        elementary_rules(table, pens, out);
        break;
    default:
        hombre_rules(table, pens, out, safeguards);
        break;
    }
}

}

void theme_palette(Theme theme, const u32* pen_rgb, u32* out) {
    const u32* table = theme_table(theme);
    switch (theme_follow(theme)) {
    case Follow::Pens:
        if (pen_rgb != nullptr) {
            palette_from_pens(pen_rgb, table, out);
        } else {
            default_palette(table, out);
        }
        break;
    case Follow::Shift:
        if (pen_rgb != nullptr) {
            rules_of_skin(theme_skin(theme), table, pen_rgb, out, true);
        } else {
            copy_table(table, out);
        }
        break;
    case Follow::Fixed:
        copy_table(table, out);
        break;
    }
}

void monitor_theme_palette(Theme theme, const u32* pen_rgb, u32* out) {
    const u32* pens = pen_rgb != nullptr ? pen_rgb : kDefaultPenRgb;
    const u32* table = theme_table(theme);
    const Skin skin = theme_skin(theme);
    if (theme_follow(theme) == Follow::Fixed) {
        copy_table(table, out);
        return;
    }
    if (skin == Skin::OS4 || skin == Skin::Elementary) {
        rules_of_skin(skin, table, pens, out, true);
        return;
    }
    u32 own[kDerivedCount]{};
    if (theme_follow(theme) == Follow::Pens) {
        pens_monitor_table(table, own);
        table = own;
    }
    hombre_rules(table, pens, out, skin == Skin::Hombre);
    if (skin == Skin::Hombre) {
        return;
    }
    // The classic monitor draws its text in pens the theme otherwise leaves.
    const u32 text_grounds[1] = {pens[kBackground]};
    const u32 fill_grounds[1] = {pens[kFill]};
    out[kTi] = legible(pens[kText], text_grounds, 1, 96);
    out[kTa] = legible(pens[kFillText], fill_grounds, 1, 64);
    out[kMlit] = legible(pens[kShine], fill_grounds, 1, 64);
    out[kCr] = warn_ink(monitor_colours(theme).warning, text_grounds, 1, 64);
}

u32 monitor_theme_backdrop(Theme theme, const u32* pen_rgb) {
    const Skin skin = theme_skin(theme);
    if (skin != Skin::OS4 && skin != Skin::Elementary) {
        return 0;
    }
    const u32 backdrop = monitor_colours(theme).backdrop;
    if (theme_follow(theme) == Follow::Fixed) {
        return backdrop;
    }
    const u32* pens = pen_rgb != nullptr ? pen_rgb : kDefaultPenRgb;
    return accent(backdrop, pens[kFill]);
}

void palette_from_pens(const u32* pen_rgb, u32* out) {
    palette_from_pens(pen_rgb, theme_table(kDefaultTheme), out);
}

void palette_from_pens(const u32* pen_rgb, const u32* table, u32* out) {
    const u32 fill = pen_rgb[kFill];
    const u32 background = pen_rgb[kBackground];
    const u32 active_top = lighten(fill, 30);
    const u32 active_bottom = darken(fill, 30);
    for (u32 i = 0; i < 8; ++i) {
        out[kActiveBar0 - kDerivedBase + i] =
            detail::lerp_rgb(active_top, active_bottom, i, 7);
    }
    const u32 inactive_top = lighten(background, 15);
    const u32 inactive_bottom = darken(background, 10);
    for (u32 i = 0; i < 6; ++i) {
        out[kInactiveBar0 - kDerivedBase + i] =
            detail::lerp_rgb(inactive_top, inactive_bottom, i, 5);
    }
    out[kFrameDark - kDerivedBase] = pen_rgb[kShadow];
    out[kFrameLight - kDerivedBase] = pen_rgb[kShine];
    out[kCloseFill - kDerivedBase] = table[kCloseFill - kDerivedBase];
    out[kCloseRing - kDerivedBase] = table[kCloseRing - kDerivedBase];
    out[kKnob0 - kDerivedBase] = lighten(background, 40);
    out[kKnob1 - kDerivedBase] = lighten(background, 20);
    out[kKnob2 - kDerivedBase] = background;
    out[kTrack - kDerivedBase] = darken(background, 25);
    out[kTitleActive - kDerivedBase] = pen_rgb[kFillText];
    out[kTitleInactive - kDerivedBase] = pen_rgb[kText];
    for (u32 i = 0; i < kScreenBarSteps; ++i) {
        out[kScreenBar0 - kDerivedBase + i] = screen_bar_rgb(pen_rgb[kBarBlock], i);
    }
    out[kMenuPaperPen - kDerivedBase] = pen_rgb[kBarBlock];
    out[kMenuLabelPen - kDerivedBase] = pen_rgb[kBarDetail];
    out[kMenuLitPen - kDerivedBase] = pen_rgb[kFillText];
    out[kMenuGhostPen - kDerivedBase] =
        detail::lerp_rgb(pen_rgb[kBarBlock], pen_rgb[kBarDetail], 50, 100);
}

}