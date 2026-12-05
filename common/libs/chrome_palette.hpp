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
#include "chrome_theme.hpp"
#include "theme_colours.hpp"

namespace hombre::chrome {

// The screen title bar's shading, from light at its top to dark at its
// bottom, round the BARBLOCKPEN colour.
constexpr u8 kScreenBar0 = 220;
constexpr u8 kScreenBar1 = 221;
constexpr u8 kScreenBar2 = 222;
constexpr u8 kScreenBar3 = 223;
constexpr u32 kScreenBarSteps = 4;

constexpr u8 kMenuPaperPen = 224;
constexpr u8 kMenuLabelPen = 225;
constexpr u8 kMenuLitPen = 226;
constexpr u8 kMenuGhostPen = 227;

constexpr u8 kChromeBase = 228;
constexpr u32 kChromeCount = 24;

// The pens of a DrawInfo, in its order: DETAILPEN, BLOCKPEN, TEXTPEN,
// SHINEPEN, SHADOWPEN, FILLPEN, FILLTEXTPEN, BACKGROUNDPEN,
// HIGHLIGHTTEXTPEN, BARDETAILPEN, BARBLOCKPEN and BARTRIMPEN.
constexpr u32 kDrawInfoPens = 12;

constexpr u8 kActiveBar0 = 228;
constexpr u8 kActiveBar1 = 229;
constexpr u8 kActiveBar2 = 230;
constexpr u8 kActiveBar3 = 231;
constexpr u8 kActiveBar4 = 232;
constexpr u8 kActiveBar5 = 233;
constexpr u8 kActiveBar6 = 234;
constexpr u8 kActiveBar7 = 235;

constexpr u8 kInactiveBar0 = 236;
constexpr u8 kInactiveBar1 = 237;
constexpr u8 kInactiveBar2 = 238;
constexpr u8 kInactiveBar3 = 239;
constexpr u8 kInactiveBar4 = 240;
constexpr u8 kInactiveBar5 = 241;

constexpr u8 kFrameDark = 242;
constexpr u8 kFrameLight = 243;
constexpr u8 kCloseFill = 244;
constexpr u8 kCloseRing = 245;
constexpr u8 kKnob0 = 246;
constexpr u8 kKnob1 = 247;
constexpr u8 kKnob2 = 248;
constexpr u8 kTrack = 249;
constexpr u8 kTitleActive = 250;
constexpr u8 kTitleInactive = 251;

// The top four pens of a screen of 16 colours or more, 252..255 on eight
// planes, take the colours of pens 4..7: an icon of eight colours names
// them as its colours 4..7, as the eight-colour icons of 3.x do.
constexpr u8 kTopPenBase = 252;
constexpr u32 kTopPens = 4;

// The top pen of the four, n of 0..3, which has the colour of pen 4 + n.
constexpr u8 top_pen(u8 pen) {
    return static_cast<u8>(kTopPenBase + pen);
}

// The chrome pens above, kScreenBar0 to 255, are the pens of a screen of
// eight planes. A screen of fewer planes draws them through physical_pen,
// which gives each its place in the screen's 2^planes pens. Seven and six
// planes keep the whole range at the top of the ColorMap. Five have room for
// the four top pens there and 12 pens below them,
// which the 32 other chrome pens share. The pens below kScreenBar0 are the
// base palette's and stay where they are.
constexpr u32 kChromePens = 256 - kScreenBar0;

namespace five_planes {

// The 12 pens: the two halves of the screen bar; the menu's paper, which the
// frame's light edge shares, and its ink, which the dark edge and every title
// share; the menu's ghost; three of the active bar and two of the inactive
// one, which the track shares; the light and the plain knob.
constexpr u8 kBarLight = 16;
constexpr u8 kBarDark = 17;
constexpr u8 kPaper = 18;
constexpr u8 kInk = 19;
constexpr u8 kGhost = 20;
constexpr u8 kActive0 = 21;
constexpr u8 kActive1 = 22;
constexpr u8 kActive2 = 23;
constexpr u8 kInactive0 = 24;
constexpr u8 kInactive1 = 25;
constexpr u8 kKnobLight = 26;
constexpr u8 kKnobBase = 27;
constexpr u32 kFirstPen = kBarLight;
constexpr u32 kPens = kKnobBase - kFirstPen + 1;

// The pen of each chrome pen from kScreenBar0 to kTitleInactive. The screen
// bar goes two and two, the active bar by 3, 2 and 3 steps, the inactive bar
// by 3 and 3, and the knob by 2 and 1.
constexpr u8 kPen[kTopPenBase - kScreenBar0] = {
    // The screen bar.
    kBarLight, kBarLight, kBarDark, kBarDark,
    // The menu's paper, label, lit and ghost.
    kPaper, kInk, kInk, kGhost,
    // The active bar.
    kActive0, kActive0, kActive0, kActive1, kActive1, kActive2, kActive2, kActive2,
    // The inactive bar.
    kInactive0, kInactive0, kInactive0, kInactive1, kInactive1, kInactive1,
    // The frame's dark and light edges, the close button's fill and ring.
    kInk, kPaper, kPaper, kInk,
    // The knob, the track and the active and inactive titles.
    kKnobLight, kKnobLight, kKnobBase, kInactive1, kInk, kInk,
};

// The chrome pen whose colour each pen takes: the middle one of the pens it
// stands for, the later of two, or the only one of a menu's.
constexpr u8 kSource[kPens] = {
    kScreenBar1, kScreenBar3, kMenuPaperPen, kMenuLabelPen, kMenuGhostPen, kActiveBar1,
    kActiveBar4, kActiveBar6, kInactiveBar1, kInactiveBar4, kKnob1, kKnob2,
};

}

// The pen of the chrome pen logical on a screen of depth planes.
constexpr u8 physical_pen(u8 logical, u32 depth) {
    if (logical < kScreenBar0 || depth < 5) {
        return logical;
    }
    if (depth == 5 && logical < kTopPenBase) {
        return five_planes::kPen[logical - kScreenBar0];
    }
    const u32 pens = depth < 8 ? 1u << depth : 256;
    return static_cast<u8>(logical - (256 - pens));
}

// The chrome pen whose colour the pen physical holds on a screen of depth
// planes; 0 for a pen below the chrome range, where the screen keeps its base
// and colour cube palette.
constexpr u32 logical_pen(u32 physical, u32 depth) {
    if (depth < 5 || depth > 8 || physical >= (1u << depth)) {
        return 0;
    }
    const u32 pens = 1u << depth;
    const bool top = physical + kTopPens >= pens;
    if (top || (depth >= 6 && physical + kChromePens >= pens)) {
        return physical + (256 - pens);
    }
    if (depth == 5 && physical >= five_planes::kFirstPen) {
        return five_planes::kSource[physical - five_planes::kFirstPen];
    }
    return 0;
}

namespace detail {

constexpr bool pen_map_holds() {
    for (u32 depth = 5; depth <= 8; ++depth) {
        const u32 pens = 1u << depth;
        const u32 first = depth == 5 ? five_planes::kFirstPen : pens - kChromePens;
        for (u32 logical = kScreenBar0; logical < 256; ++logical) {
            const u32 physical = physical_pen(static_cast<u8>(logical), depth);
            // Every chrome pen lands in the chrome range of the screen, the
            // top pens on its top four pens, and takes the colour of a chrome
            // pen that lands on the same pen.
            const bool top = logical >= kTopPenBase;
            if (physical < first || physical >= pens ||
                (physical + kTopPens >= pens) != top ||
                physical_pen(static_cast<u8>(logical_pen(physical, depth)), depth) != physical) {
                return false;
            }
        }
        for (u32 pen = 0; pen < kTopPens; ++pen) {
            if (physical_pen(top_pen(static_cast<u8>(pen)), depth) !=
                pens - kTopPens + pen) {
                return false;
            }
        }
    }
    return true;
}

}

static_assert(detail::pen_map_holds());
static_assert(physical_pen(kScreenBar0, 7) == 92 && physical_pen(255, 7) == 127);
static_assert(physical_pen(kScreenBar0, 6) == 28 && physical_pen(255, 6) == 63);
static_assert(physical_pen(kScreenBar0, 8) == kScreenBar0 && physical_pen(255, 8) == 255);
static_assert(physical_pen(top_pen(0), 5) == 28 && physical_pen(top_pen(3), 5) == 31);
static_assert(physical_pen(3, 5) == 3 && physical_pen(15, 8) == 15);

namespace detail {

constexpr u32 lerp_channel(u32 a, u32 b, u32 step, u32 steps) {
    return (a * (steps - step) + b * step + steps / 2) / steps;
}

constexpr u32 lerp_rgb(u32 a, u32 b, u32 step, u32 steps) {
    const u32 r = lerp_channel((a >> 16) & 0xFF, (b >> 16) & 0xFF, step, steps);
    const u32 g = lerp_channel((a >> 8) & 0xFF, (b >> 8) & 0xFF, step, steps);
    const u32 bl = lerp_channel(a & 0xFF, b & 0xFF, step, steps);
    return (r << 16) | (g << 8) | bl;
}

}

// How far the screen bar's shading reaches above and below the BARBLOCKPEN
// colour, in percent towards white and black.
constexpr u32 kScreenBarLighten = 20;
constexpr u32 kScreenBarDarken = 18;

// The screen bar's colours while a screen still has the 3.1 default pens,
// round BARBLOCKPEN, pen 2 of the base palette.
constexpr u32 screen_bar_rgb(u32 block, u32 step) {
    const u32 top = detail::lerp_rgb(block, 0xFFFFFF, kScreenBarLighten, 100);
    const u32 bottom = detail::lerp_rgb(block, 0x000000, kScreenBarDarken, 100);
    return detail::lerp_rgb(top, bottom, step, kScreenBarSteps - 1);
}

// The menu pens' colours while a screen still has the 3.1 default pens:
// BARBLOCKPEN and BARDETAILPEN are pens 2 and 1 of the base palette, and
// the ghost is half of each.
constexpr u32 kMenuPalette[4] = {
    colours::workbench31::kMenuPaperPen,
    colours::workbench31::kMenuLabelPen,
    colours::workbench31::kMenuLitPen,
    colours::workbench31::kMenuGhostPen,
};

constexpr u32 kChromePalette[kChromeCount] = {
    colours::hombre::kActiveBar0,   colours::hombre::kActiveBar1,
    colours::hombre::kActiveBar2,   colours::hombre::kActiveBar3,
    colours::hombre::kActiveBar4,   colours::hombre::kActiveBar5,
    colours::hombre::kActiveBar6,   colours::hombre::kActiveBar7,
    colours::hombre::kInactiveBar0, colours::hombre::kInactiveBar1,
    colours::hombre::kInactiveBar2, colours::hombre::kInactiveBar3,
    colours::hombre::kInactiveBar4, colours::hombre::kInactiveBar5,
    colours::hombre::kFrameDark,    colours::hombre::kFrameLight,
    colours::hombre::kCloseFill,    colours::hombre::kCloseRing,
    colours::hombre::kKnob0,        colours::hombre::kKnob1,
    colours::hombre::kKnob2,        colours::hombre::kTrack,
    colours::hombre::kTitleActive,  colours::hombre::kTitleInactive,
};

// The colours palette_from_pens computes: the screen bar and menu pens
// through the window chrome, pens kDerivedBase to kTopPenBase - 1.
constexpr u32 kDerivedBase = kScreenBar0;
constexpr u32 kDerivedCount = kTopPenBase - kDerivedBase;

// The OS4 colours of pens kScreenBar0..kTitleInactive.
constexpr u32 kOs4Palette[kDerivedCount] = {
    colours::os4::kScreenBar0,     colours::os4::kScreenBar1,
    colours::os4::kScreenBar2,     colours::os4::kScreenBar3,
    colours::os4::kMenuPaperPen,   colours::os4::kMenuLabelPen,
    colours::os4::kMenuLitPen,     colours::os4::kMenuGhostPen,
    colours::os4::kActiveBar0,     colours::os4::kActiveBar1,
    colours::os4::kActiveBar2,     colours::os4::kActiveBar3,
    colours::os4::kActiveBar4,     colours::os4::kActiveBar5,
    colours::os4::kActiveBar6,     colours::os4::kActiveBar7,
    colours::os4::kInactiveBar0,   colours::os4::kInactiveBar1,
    colours::os4::kInactiveBar2,   colours::os4::kInactiveBar3,
    colours::os4::kInactiveBar4,   colours::os4::kInactiveBar5,
    colours::os4::kFrameDark,      colours::os4::kFrameLight,
    colours::os4::kCloseFill,      colours::os4::kCloseRing,
    colours::os4::kKnob0,          colours::os4::kKnob1,
    colours::os4::kKnob2,          colours::os4::kTrack,
    colours::os4::kTitleActive,    colours::os4::kTitleInactive,
};

// The Elementary colours of pens kScreenBar0..kTitleInactive.
constexpr u32 kElementaryPalette[kDerivedCount] = {
    colours::elementary::kScreenBar0,     colours::elementary::kScreenBar1,
    colours::elementary::kScreenBar2,     colours::elementary::kScreenBar3,
    colours::elementary::kMenuPaperPen,   colours::elementary::kMenuLabelPen,
    colours::elementary::kMenuLitPen,     colours::elementary::kMenuGhostPen,
    colours::elementary::kActiveBar0,     colours::elementary::kActiveBar1,
    colours::elementary::kActiveBar2,     colours::elementary::kActiveBar3,
    colours::elementary::kActiveBar4,     colours::elementary::kActiveBar5,
    colours::elementary::kActiveBar6,     colours::elementary::kActiveBar7,
    colours::elementary::kInactiveBar0,   colours::elementary::kInactiveBar1,
    colours::elementary::kInactiveBar2,   colours::elementary::kInactiveBar3,
    colours::elementary::kInactiveBar4,   colours::elementary::kInactiveBar5,
    colours::elementary::kFrameDark,      colours::elementary::kFrameLight,
    colours::elementary::kCloseFill,      colours::elementary::kCloseRing,
    colours::elementary::kKnob0,          colours::elementary::kKnob1,
    colours::elementary::kKnob2,          colours::elementary::kTrack,
    colours::elementary::kTitleActive,    colours::elementary::kTitleInactive,
};

// Computes the colours of pens kDerivedBase..kTopPenBase - 1 from
// the colours of a screen's DrawInfo pens, in DrawInfo's order in pen_rgb:
// the bars shade the FILLPEN and BACKGROUNDPEN colours, the frames take
// SHADOWPEN and SHINEPEN, and the screen bar and menu take BARBLOCKPEN and
// BARDETAILPEN.
void palette_from_pens(const u32* pen_rgb, u32* out);

// The colours of pens kDerivedBase..kTopPenBase-1 for a theme. pen_rgb is
// the 12 DrawInfo pen colours, or null for a screen that has none to follow.
void theme_palette(Theme, const u32* pen_rgb, u32* out);

// The colours of the monitor's chrome pens for a theme. Those of the screens
// are not what the monitor draws with, so the monitor's own table is given
// here; pen_rgb is as for theme_palette, null for the default pens.
void monitor_theme_palette(Theme, const u32* pen_rgb, u32* out);

// The backdrops the monitor's two newer themes add as their pen 4, and the
// OS4 shadow they cast on the paper.
constexpr u32 kOs4MonitorBackdrop = colours::os4::kOs4MonitorBackdrop;
constexpr u32 kOs4MonitorShadow = colours::os4::kOs4MonitorShadow;
constexpr u32 kElementaryMonitorBackdrop = colours::elementary::kElementaryMonitorBackdrop;

// The colour of the backdrop a monitor theme adds as its pen 4. Hombre and
// Workbench 3.1 add none; their backdrop is pen 0's colour.
u32 monitor_theme_backdrop(Theme, const u32* pen_rgb);

// The 3.1 default colours of the 12 DrawInfo pens, in their order.
constexpr u32 kDefaultPenRgb[kDrawInfoPens] = {
    colours::workbench31::DetailPen,        colours::workbench31::BlockPen,
    colours::workbench31::TextPen,          colours::workbench31::ShinePen,
    colours::workbench31::ShadowPen,        colours::workbench31::FillPen,
    colours::workbench31::FillTextPen,      colours::workbench31::BackgroundPen,
    colours::workbench31::HighlightTextPen, colours::workbench31::BarDetailPen,
    colours::workbench31::BarBlockPen,      colours::workbench31::BarTrimPen,
};

}
