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

#include "../libs/chrome_palette.hpp"
#include "../libs/chrome_surface.hpp"
#include "../libs/raster_text.hpp"
#include "../libs/rom_fonts.hpp"

// The system monitor draws its windows into an 8-bit bitmap in memory the
// caller owns, from a timer interrupt: an m68k::Machine over that memory
// with no translator and raster::Bitmap's deep chunky drawing. The palette
// keeps chunky::default_palette, whose table is made on first use, out of
// the interrupt.

namespace hombre {

constexpr u32 kMonitorWidth = 640;
constexpr u32 kMonitorHeight = 400;

// The preview pens: each theme's miniature has 16 pens from 156, the
// colour of one of its derived chrome pens, so it cannot show in the
// active theme's own colours. Four previews end at pen 219, just below the
// chrome pens.
constexpr u32 kPreviewBase = 156;
constexpr u32 kPreviewSlots = 16;
constexpr u32 kPreviewsPerPage = 4;

namespace monitor_palette_detail {

constexpr u32 isqrt(u32 value) {
    u32 root = 0;
    u32 bit = 1u << 30;
    while (bit > value) {
        bit >>= 2;
    }
    for (; bit != 0; bit >>= 2) {
        if (value >= root + bit) {
            value -= root + bit;
            root = (root >> 1) + bit;
        } else {
            root >>= 1;
        }
    }
    return root;
}

// One channel of a ramp at level of 15, through linear light.
constexpr u32 blend_channel(u32 fg, u32 bg, u32 level) {
    return isqrt((fg * fg * level + bg * bg * (15 - level)) / 15);
}

constexpr u32 blend_rgb(u32 fg, u32 bg, u32 level) {
    const u32 r = blend_channel((fg >> 16) & 0xFF, (bg >> 16) & 0xFF, level);
    const u32 g = blend_channel((fg >> 8) & 0xFF, (bg >> 8) & 0xFF, level);
    const u32 b = blend_channel(fg & 0xFF, bg & 0xFF, level);
    return (r << 16) | (g << 8) | b;
}

constexpr u32 channel(u32 colour, u32 index) {
    return (colour >> (16 - 8 * index)) & 0xFF;
}

constexpr u32 channel_clamp(i32 value) {
    return value < 0 ? 0 : value > 255 ? 255 : static_cast<u32>(value);
}

// A colour moved by the offset a table colour has from a base colour.
constexpr u32 add_delta(u32 colour, u32 target, u32 base) {
    return (channel_clamp(static_cast<i32>(channel(colour, 0)) +
                          static_cast<i32>(channel(target, 0)) -
                          static_cast<i32>(channel(base, 0)))
            << 16) |
           (channel_clamp(static_cast<i32>(channel(colour, 1)) +
                          static_cast<i32>(channel(target, 1)) -
                          static_cast<i32>(channel(base, 1)))
            << 8) |
           channel_clamp(static_cast<i32>(channel(colour, 2)) +
                         static_cast<i32>(channel(target, 2)) -
                         static_cast<i32>(channel(base, 2)));
}

// The same, from the middle of two derived colours and the middle of
// their table colours.
constexpr u32 mid_delta(u32 first, u32 second, u32 first_table, u32 second_table,
                        u32 target) {
    return (channel_clamp((static_cast<i32>(channel(first, 0)) +
                           static_cast<i32>(channel(second, 0))) / 2 +
                          static_cast<i32>(channel(target, 0)) -
                          (static_cast<i32>(channel(first_table, 0)) +
                           static_cast<i32>(channel(second_table, 0))) / 2)
            << 16) |
           (channel_clamp((static_cast<i32>(channel(first, 1)) +
                           static_cast<i32>(channel(second, 1))) / 2 +
                          static_cast<i32>(channel(target, 1)) -
                          (static_cast<i32>(channel(first_table, 1)) +
                           static_cast<i32>(channel(second_table, 1))) / 2)
            << 8) |
           channel_clamp((static_cast<i32>(channel(first, 2)) +
                          static_cast<i32>(channel(second, 2))) / 2 +
                         static_cast<i32>(channel(target, 2)) -
                         (static_cast<i32>(channel(first_table, 2)) +
                          static_cast<i32>(channel(second_table, 2))) / 2);
}

constexpr u32 darken_percent(u32 colour, u32 percent) {
    return ((channel(colour, 0) * (100 - percent) / 100) << 16) |
           ((channel(colour, 1) * (100 - percent) / 100) << 8) |
           (channel(colour, 2) * (100 - percent) / 100);
}

// The extended pens of a theme: the next free pen above the base palette,
// filled the way the ramps name them. They stop below the preview pens: a
// pen or a ramp that does not fit is dropped, and the text that wanted it
// takes the nearest colour of the palette.
struct ExtendedPens {
    u32* rgb;
    u32 next = 4;
    u32 limit = kPreviewBase;

    void add(u32 colour) {
        if (next < limit) {
            rgb[next++] = colour;
        }
    }

    bool used(u32 colour) const {
        for (u32 pen = 0; pen < next; ++pen) {
            if (rgb[pen] == colour) {
                return true;
            }
        }
        for (u32 pen = chrome::kScreenBar0; pen < chrome::kTopPenBase; ++pen) {
            if (rgb[pen] == colour) {
                return true;
            }
        }
        return false;
    }

    void ramp(u32 fg, u32 bg) {
        constexpr u32 kLevels[4] = {3, 6, 9, 12};
        u32 fresh[4];
        u32 count = 0;
        for (const u32 level : kLevels) {
            const u32 colour = blend_rgb(fg, bg, level);
            bool known = used(colour);
            for (u32 i = 0; i < count && !known; ++i) {
                known = fresh[i] == colour;
            }
            if (!known) {
                fresh[count++] = colour;
            }
        }
        if (next + count > limit) {
            return;
        }
        for (u32 i = 0; i < count; ++i) {
            add(fresh[i]);
        }
    }
};

}

// The pen of the theme's table each preview slot takes.
constexpr u8 kPreviewSlotSource[kPreviewSlots] = {
    chrome::kFrameDark, chrome::kFrameLight, chrome::kMenuLitPen, chrome::kTitleActive,
    chrome::kActiveBar0, chrome::kActiveBar2, chrome::kActiveBar4, chrome::kActiveBar6,
    chrome::kInactiveBar0, chrome::kInactiveBar2, chrome::kInactiveBar5, chrome::kKnob0,
    chrome::kKnob2, chrome::kTrack, 0, 0,
};

// The colours of the pens the monitor draws in, 0xRRGGBB. The pens outside
// the chrome range stay black, save a theme's extended pens and the
// previews'. pen_rgb is as for monitor_theme_palette. The previews' pens
// are those of the themes from first_preview on, one slot each.
inline void monitor_palette(u32 (&rgb)[256], chrome::Theme theme, const u32* pen_rgb,
                            u32 first_preview = 0) {
    for (u32 i = 0; i < 256; ++i) {
        rgb[i] = 0;
    }
    const u32* system = pen_rgb != nullptr ? pen_rgb : chrome::kDefaultPenRgb;
    rgb[0] = system[7];
    rgb[1] = system[4];
    rgb[2] = system[3];
    rgb[3] = system[5];
    u32 theme_colours[chrome::kDerivedCount]{};
    chrome::monitor_theme_palette(theme, pen_rgb, theme_colours);
    for (u32 i = 0; i < chrome::kDerivedCount; ++i) {
        rgb[chrome::kDerivedBase + i] = theme_colours[i];
    }
    const auto colour = [&theme_colours](u8 pen) {
        return theme_colours[pen - chrome::kDerivedBase];
    };
    monitor_palette_detail::ExtendedPens pens{&rgb[0]};
    const auto table_colour = [](const u32* table, u8 pen) {
        return table[pen - chrome::kDerivedBase];
    };
    const chrome::Skin skin = chrome::theme_skin(theme);
    const u32* table = chrome::theme_table(theme);
    const chrome::colours::Monitor& monitor = chrome::monitor_colours(theme);
    if (skin == chrome::Skin::OS4) {
        pens.add(chrome::monitor_theme_backdrop(theme, pen_rgb));
        pens.add(monitor_palette_detail::add_delta(
            colour(chrome::kInactiveBar2), monitor.shadow,
            table_colour(table, chrome::kInactiveBar2)));
        constexpr u8 kBacks[4] = {chrome::kInactiveBar2, chrome::kInactiveBar3,
                                  chrome::kInactiveBar4, chrome::kInactiveBar5};
        for (const u8 bg : kBacks) {
            pens.ramp(colour(chrome::kFrameDark), colour(bg));
        }
        constexpr u8 kTitleBgs[6] = {chrome::kActiveBar1, chrome::kActiveBar2,
                                     chrome::kActiveBar3, chrome::kActiveBar4,
                                     chrome::kActiveBar5, chrome::kActiveBar6};
        for (const u8 bg : kTitleBgs) {
            pens.ramp(colour(chrome::kTitleActive), colour(bg));
        }
        constexpr u8 kLitBgs[3] = {chrome::kActiveBar2, chrome::kActiveBar3,
                                   chrome::kActiveBar4};
        for (const u8 bg : kLitBgs) {
            pens.ramp(colour(chrome::kMenuLitPen), colour(bg));
        }
        constexpr u8 kTabBgs[3] = {chrome::kActiveBar0, chrome::kActiveBar1,
                                   chrome::kActiveBar2};
        for (const u8 bg : kTabBgs) {
            pens.ramp(colour(chrome::kActiveBar7), colour(bg));
        }
        constexpr u8 kGhostBgs[3] = {chrome::kInactiveBar3, chrome::kInactiveBar4,
                                     chrome::kInactiveBar5};
        for (const u8 bg : kGhostBgs) {
            pens.ramp(colour(chrome::kMenuGhostPen), colour(bg));
        }
        pens.ramp(colour(chrome::kCloseRing), colour(chrome::kInactiveBar3));
        pens.ramp(colour(chrome::kCloseRing), colour(chrome::kInactiveBar2));
        pens.ramp(colour(chrome::kCloseFill), colour(chrome::kInactiveBar2));
    } else if (skin == chrome::Skin::Elementary) {
        const u32 backdrop = chrome::monitor_theme_backdrop(theme, pen_rgb);
        pens.add(backdrop);
        constexpr u32 kDarken[4] = {34, 22, 12, 5};
        for (const u32 percent : kDarken) {
            pens.add(monitor_palette_detail::darken_percent(backdrop, percent));
        }
        const u32 ib2 = colour(chrome::kInactiveBar2);
        const u32 ib2_table = table_colour(table, chrome::kInactiveBar2);
        pens.add(monitor_palette_detail::mid_delta(
            colour(chrome::kTrack), ib2, table_colour(table, chrome::kTrack), ib2_table,
            monitor.track));
        pens.add(monitor_palette_detail::mid_delta(
            colour(chrome::kActiveBar6), ib2, table_colour(table, chrome::kActiveBar6),
            ib2_table, monitor.selection));
        pens.add(monitor_palette_detail::mid_delta(
            colour(chrome::kKnob2), backdrop, table_colour(table, chrome::kKnob2),
            monitor.backdrop, monitor.knob));
        pens.add(monitor_palette_detail::mid_delta(
            colour(chrome::kFrameDark), ib2, table_colour(table, chrome::kFrameDark), ib2_table,
            monitor.frame));
        pens.add(monitor_palette_detail::add_delta(ib2, monitor.pale, ib2_table));
        pens.add(monitor_palette_detail::add_delta(ib2, monitor.light, ib2_table));
        constexpr u8 kBacks[8] = {chrome::kInactiveBar0, chrome::kInactiveBar1,
                                  chrome::kInactiveBar2, chrome::kInactiveBar4,
                                  chrome::kInactiveBar5, chrome::kActiveBar0,
                                  chrome::kActiveBar1, chrome::kActiveBar2};
        for (const u8 bg : kBacks) {
            pens.ramp(colour(chrome::kFrameDark), colour(bg));
        }
        pens.ramp(colour(chrome::kMenuGhostPen), colour(chrome::kInactiveBar2));
        pens.ramp(colour(chrome::kMenuLitPen), colour(chrome::kActiveBar4));
        pens.ramp(colour(chrome::kMenuLitPen), colour(chrome::kActiveBar5));
        pens.ramp(colour(chrome::kMenuPaperPen), colour(chrome::kFrameDark));
        pens.ramp(colour(chrome::kCloseRing), colour(chrome::kInactiveBar0));
        pens.ramp(colour(chrome::kCloseRing), colour(chrome::kInactiveBar2));
    }
    // Each preview's pens hold its theme's colours, whatever the active
    // theme.
    const u32 left = first_preview < chrome::kThemeCount ? chrome::kThemeCount - first_preview : 0;
    const u32 previews = left < kPreviewsPerPage ? left : kPreviewsPerPage;
    for (u32 preview = 0; preview < previews; ++preview) {
        const chrome::Theme preview_theme = static_cast<chrome::Theme>(first_preview + preview);
        u32 preview_table[chrome::kDerivedCount]{};
        chrome::monitor_theme_palette(preview_theme, pen_rgb, preview_table);
        const u32 base = kPreviewBase + kPreviewSlots * preview;
        for (u32 slot = 0; slot < kPreviewSlots - 2; ++slot) {
            u8 source = kPreviewSlotSource[slot];
            if (chrome::theme_skin(preview_theme) == chrome::Skin::Classic && slot == 0) {
                source = chrome::kTitleInactive;
            }
            rgb[base + slot] = preview_table[source - chrome::kDerivedBase];
        }
        const u32 backdrop = chrome::has_backdrop(chrome::theme_skin(preview_theme))
                                 ? chrome::monitor_theme_backdrop(preview_theme, pen_rgb)
                                 : rgb[0];
        rgb[base + 14] = backdrop;
        const u32 shadow_r = ((backdrop >> 16) & 0xFF) * 78 / 100;
        const u32 shadow_g = ((backdrop >> 8) & 0xFF) * 78 / 100;
        const u32 shadow_b = (backdrop & 0xFF) * 78 / 100;
        rgb[base + 15] = (shadow_r << 16) | (shadow_g << 8) | shadow_b;
    }
    // The anti-aliased text of the previews with a coverage font takes
    // ramps near its inks, below the preview pens so the active theme keeps
    // its own room.
    const auto preview_colour = [&rgb](u32 preview, u32 slot) {
        return rgb[kPreviewBase + kPreviewSlots * preview + slot];
    };
    constexpr u8 kOs4Slots[7][2] = {{3, 7}, {3, 6}, {3, 5}, {3, 4},
                                    {0, 9}, {0, 10}, {2, 6}};
    constexpr u8 kElementarySlots[4][2] = {{3, 4}, {3, 5}, {0, 8}, {2, 6}};
    for (u32 preview = 0; preview < previews; ++preview) {
        const chrome::Skin preview_skin =
            chrome::theme_skin(static_cast<chrome::Theme>(first_preview + preview));
        if (!chrome::smooths_text(preview_skin)) {
            continue;
        }
        if (preview_skin == chrome::Skin::OS4) {
            for (const u8* pair : kOs4Slots) {
                pens.ramp(preview_colour(preview, pair[0]), preview_colour(preview, pair[1]));
            }
        } else if (preview_skin == chrome::Skin::Elementary) {
            for (const u8* pair : kElementarySlots) {
                pens.ramp(preview_colour(preview, pair[0]), preview_colour(preview, pair[1]));
            }
        }
    }
}

// The colours of the pens the monitor draws in, 0xRRGGBB, in a theme with
// the default pens.
inline void monitor_palette(u32 (&rgb)[256], chrome::Theme theme) {
    monitor_palette(rgb, theme, nullptr);
}

// The colours of the pens the monitor draws in, 0xRRGGBB, in the Hombre
// theme. The pens outside the chrome range stay black, save the previews'.
inline void monitor_palette(u32 (&rgb)[256]) {
    monitor_palette(rgb, chrome::kDefaultTheme, nullptr);
}

// An 8-bit bitmap of kMonitorWidth x kMonitorHeight pens in memory the
// caller owns, drawn with the raster primitives and the built-in font.
class BitmapSurface {
public:
    BitmapSurface() = default;
    // The bitmap points at this object's palette.
    BitmapSurface(const BitmapSurface&) = delete;
    BitmapSurface& operator=(const BitmapSurface&) = delete;

    void init(u8* pens) {
        machine_.cpu = m68k::CpuState{};
        machine_.mem = m68k::GuestMemory{pens, kMonitorWidth * kMonitorHeight};
        machine_.jit = nullptr;

        bitmap_ = raster::Bitmap{};
        bitmap_.deep = true;
        bitmap_.fmt = PixFmt::Lut8;
        bitmap_.width = kMonitorWidth;
        bitmap_.rows = kMonitorHeight;
        bitmap_.bytes_per_row = kMonitorWidth;
        bitmap_.depth = 8;
        bitmap_.pixels = 0;
        bitmap_.palette = palette_;
        build_font1();
        set_theme(chrome::kDefaultTheme);

        set_clip(Rect{0, 0, static_cast<i32>(kMonitorWidth) - 1,
                      static_cast<i32>(kMonitorHeight) - 1});
    }

    // The monitor's palette for a theme and the system's pen colours, and
    // the ramps of its anti-aliased text.
    void set_theme(chrome::Theme theme, const u32* pen_rgb = nullptr, u32 first_preview = 0) {
        monitor_palette(palette_, theme, pen_rgb, first_preview);
        for (u32 pen = 0; pen < 256; ++pen) {
            palette8_[pen][0] = static_cast<u8>(palette_[pen] >> 16);
            palette8_[pen][1] = static_cast<u8>(palette_[pen] >> 8);
            palette8_[pen][2] = static_cast<u8>(palette_[pen]);
        }
        blend_.set_palette(palette8_, 256);
    }

    void set_clip(const Rect& clip) {
        const i32 right = static_cast<i32>(kMonitorWidth) - 1;
        const i32 bottom = static_cast<i32>(kMonitorHeight) - 1;
        clip_ = raster::Clip{clip.x0 < 0 ? 0 : clip.x0, clip.y0 < 0 ? 0 : clip.y0,
                             clip.x1 > right ? right : clip.x1,
                             clip.y1 > bottom ? bottom : clip.y1};
    }

    chrome::Surface surface() {
        return chrome::Surface{this, 8, fill, text_fit, text_width, text};
    }

private:
    static constexpr u32 kFont1Glyphs = 225;
    static constexpr u32 kFont1LocBytes = kFont1Glyphs * 4;
    static constexpr u32 kFont1CoverageBytes = 5408;

    // The 8-row face of the ROM font, its coverage doubled, and the tables
    // that let raster_text draw it. A font that does not fit falls back to
    // the built-in one.
    void build_font1() {
        font1_ok_ = false;
        RomFont rom{};
        if (!rom_font(0, rom) || rom.y_size != 8 || rom.x_size == 0) {
            return;
        }
        const u32 glyphs = rom.hi_char - rom.lo_char + 2;
        const u32 coverage_bytes = rom.coverage_modulo * rom.y_size;
        if (glyphs > kFont1Glyphs || coverage_bytes > kFont1CoverageBytes ||
            rom.data == nullptr || rom.coverage == nullptr) {
            return;
        }
        for (u32 i = 0; i < coverage_bytes; ++i) {
            const u8 bits = rom.coverage[i];
            const u32 high = static_cast<u32>(bits >> 4) * 2;
            const u32 low = static_cast<u32>(bits & 0xF) * 2;
            font1_coverage_[i] = static_cast<u8>((high > 15 ? 15 : high) << 4 |
                                                 (low > 15 ? 15 : low));
        }
        raster::build_cell_loc(font1_loc_, glyphs, rom.x_size);
        font1_ = raster::Font{};
        font1_.data = rom.data;
        font1_.loc = font1_loc_;
        font1_.modulo = rom.modulo;
        font1_.coverage = font1_coverage_;
        font1_.coverage_modulo = rom.coverage_modulo;
        font1_.lo_char = rom.lo_char;
        font1_.glyphs = glyphs;
        font1_.y_size = static_cast<i32>(rom.y_size);
        font1_.x_size = static_cast<i32>(rom.x_size);
        font1_.baseline = static_cast<i32>(rom.baseline);
        font1_.bold_smear = static_cast<i32>(rom.bold_smear);
        font1_ok_ = true;
    }

    i32 glyph_width(u32 font) const {
        return font == 1 && font1_ok_ ? font1_.x_size
                                      : static_cast<i32>(raster::kBuiltinSize);
    }

    static void fill(void* ctx, const Rect& box, u8 pen) {
        if (box.x1 < box.x0 || box.y1 < box.y0) {
            return;
        }
        BitmapSurface& self = *static_cast<BitmapSurface*>(ctx);
        native::Bus bus(self.machine_);
        raster::fill_rect(bus, self.bitmap_, self.clip_, box, pen);
    }

    static u32 text_fit(void* ctx, u32 font, const u8*, u32 count, i32 room) {
        const i32 width = static_cast<BitmapSurface*>(ctx)->glyph_width(font);
        if (room < width) {
            return 0;
        }
        const u32 fits = static_cast<u32>(room) / static_cast<u32>(width);
        return fits < count ? fits : count;
    }

    static i32 text_width(void* ctx, u32 font, const u8*, u32 count) {
        return static_cast<i32>(count) * static_cast<BitmapSurface*>(ctx)->glyph_width(font);
    }

    static void text(void* ctx, u32 font, i32 x, i32 baseline, u8 pen, const u8* chars,
                     u32 count) {
        if (count == 0) {
            return;
        }
        BitmapSurface& self = *static_cast<BitmapSurface*>(ctx);
        native::Bus bus(self.machine_);
        const raster::Pens pens{pen, 0, static_cast<u8>(ndk::JAM1)};
        u32 advance = 0;
        if (font == 1 && self.font1_ok_) {
            raster::draw_text(bus, self.bitmap_, self.clip_, pens, self.font1_,
                              raster::TextStyle{}, x, baseline, chars, count, advance,
                              &self.blend_);
            return;
        }
        raster::draw_text(bus, self.bitmap_, self.clip_, pens, raster::builtin_font(),
                          raster::TextStyle{}, x, baseline, chars, count, advance);
    }

    m68k::Machine machine_{};
    raster::Bitmap bitmap_{};
    raster::Clip clip_{};
    u32 palette_[256] = {};
    u8 palette8_[256][3] = {};
    raster::Font font1_{};
    u8 font1_loc_[kFont1LocBytes] = {};
    u8 font1_coverage_[kFont1CoverageBytes] = {};
    bool font1_ok_ = false;
    text_blend::Cache blend_{};
};

}
