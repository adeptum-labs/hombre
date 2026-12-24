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

#include "check.hpp"
#include "monitor/bitmap_surface.hpp"

using namespace hombre;

namespace {

constexpr u32 kPreviewEnd = kPreviewBase + kPreviewSlots * kPreviewsPerPage;

constexpr u32 kSentinel = 0xA5A5A5u;

// Ramps of ever new colours fill the extended pens up to the preview pens
// and stop there: the pens from kPreviewBase are never written, and a ramp
// that does not fit is dropped as a whole.
void extended_pens_stop_below_the_previews() {
    u32 rgb[256];
    for (u32& colour : rgb) {
        colour = kSentinel;
    }
    for (u32 pen = 0; pen < 4; ++pen) {
        rgb[pen] = pen;
    }
    monitor_palette_detail::ExtendedPens pens{rgb};
    u32 seed = 0x102030;
    for (u32 round = 0; round < 80; ++round) {
        const u32 before = pens.next;
        pens.ramp(seed, 0x000000);
        seed += 0x0A0B0C;
        CHECK(pens.next <= kPreviewBase);
        const u32 added = pens.next - before;
        CHECK(added == 0 || added <= 4);
        if (before + 4 <= kPreviewBase) {
            CHECK(added > 0);
        }
    }
    pens.add(0x123456);
    CHECK_EQ(pens.next, kPreviewBase);
    for (u32 pen = kPreviewBase; pen < 256; ++pen) {
        CHECK_EQ(rgb[pen], kSentinel);
    }
}

// A ramp of new colours that does not fit two free pens is dropped whole,
// and the free pens stay for single colours.
void a_ramp_that_does_not_fit_is_dropped_whole() {
    u32 rgb[256]{};
    monitor_palette_detail::ExtendedPens pens{rgb};
    pens.next = kPreviewBase - 2;
    pens.ramp(0xFFFFFF, 0x000000);
    CHECK_EQ(pens.next, kPreviewBase - 2);
    pens.add(0x010203);
    pens.add(0x040506);
    pens.add(0x070809);
    CHECK_EQ(pens.next, kPreviewBase);
    CHECK_EQ(rgb[kPreviewBase], 0u);
}

// Whatever theme is active and however its text is smoothed, the preview
// pens hold the colours of the themes they show and the extended pens stay
// below them.
void the_preview_pens_do_not_depend_on_the_active_theme() {
    u32 first[256];
    monitor_palette(first, chrome::kDefaultTheme, nullptr);
    for (u32 theme = 0; theme < chrome::kThemeCount; ++theme) {
        u32 rgb[256];
        monitor_palette(rgb, static_cast<chrome::Theme>(theme), nullptr);
        for (u32 pen = kPreviewBase; pen < kPreviewEnd; ++pen) {
            CHECK_EQ(rgb[pen], first[pen]);
        }
    }
}

// Of the pens from kPreviewBase to the first chrome pen, only the slots of
// the previews a page shows are written, whatever theme is active and
// whatever page is shown, so the ramps and the backdrop stay below them.
// The pens of the chrome range are those of the active theme.
void only_the_visible_previews_write_their_pens() {
    for (u32 active = 0; active < chrome::kThemeCount; ++active) {
        const chrome::Theme theme = static_cast<chrome::Theme>(active);
        for (u32 first = 0; first < chrome::kThemeCount; first += kPreviewsPerPage) {
            u32 rgb[256];
            monitor_palette(rgb, theme, nullptr, first);
            const u32 shown = chrome::kThemeCount - first < kPreviewsPerPage
                                  ? chrome::kThemeCount - first
                                  : kPreviewsPerPage;
            for (u32 pen = kPreviewBase + kPreviewSlots * shown; pen < chrome::kScreenBar0;
                 ++pen) {
                CHECK_EQ(rgb[pen], 0u);
            }
            u32 table[chrome::kDerivedCount]{};
            chrome::monitor_theme_palette(theme, nullptr, table);
            for (u32 i = 0; i < chrome::kDerivedCount; ++i) {
                CHECK_EQ(rgb[chrome::kDerivedBase + i], table[i]);
            }
        }
    }
}

}

int main() {
    extended_pens_stop_below_the_previews();
    a_ramp_that_does_not_fit_is_dropped_whole();
    the_preview_pens_do_not_depend_on_the_active_theme();
    only_the_visible_previews_write_their_pens();
    return check::finish("test_monitor_pens");
}
