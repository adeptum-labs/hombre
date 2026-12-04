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

#include "libs/chrome.hpp"
#include "libs/chrome_paint.hpp"
#include "libs/chrome_palette.hpp"
#include "libs/chrome_surface.hpp"
#include "monitor_theme.hpp"
#include "monitor_view.hpp"
#include "types.hpp"

namespace hombre {

namespace monitor_look {

inline i32 paint_text_length(const char* text) {
    i32 length = 0;
    while (text[length] != '\0') {
        ++length;
    }
    return length;
}

// A surface that moves everything the window chrome draws at the window's
// place in the 640x400 view.
struct OffsetSurface {
    chrome::Surface inner;
    i32 dx;
    i32 dy;

    static void fill(void* ctx, const Rect& box, u8 pen) {
        OffsetSurface& self = *static_cast<OffsetSurface*>(ctx);
        self.inner.fill(self.inner.ctx,
                        Rect{box.x0 + self.dx, box.y0 + self.dy, box.x1 + self.dx,
                             box.y1 + self.dy},
                        pen);
    }

    static u32 text_fit(void* ctx, u32 font, const u8* chars, u32 count, i32 room) {
        OffsetSurface& self = *static_cast<OffsetSurface*>(ctx);
        return self.inner.text_fit(self.inner.ctx, font, chars, count, room);
    }

    static i32 text_width(void* ctx, u32 font, const u8* chars, u32 count) {
        OffsetSurface& self = *static_cast<OffsetSurface*>(ctx);
        return self.inner.text_width(self.inner.ctx, font, chars, count);
    }

    static void text(void* ctx, u32 font, i32 x, i32 baseline, u8 pen, const u8* chars,
                     u32 count) {
        OffsetSurface& self = *static_cast<OffsetSurface*>(ctx);
        self.inner.text(self.inner.ctx, font, x + self.dx, baseline + self.dy, pen, chars, count);
    }

    chrome::Surface surface() {
        return chrome::Surface{this, inner.depth, fill, text_fit, text_width, text};
    }
};

inline void paint_left_text(const chrome::Surface& surface, const Rect& box, const char* chars,
                     u8 pen, const chrome::Metrics& metrics, u8 align) {
    monitor_theme::left_text(surface, box, chars, pen, metrics, align);
}

inline void paint_window(const chrome::Surface& surface, const MonitorPart& part,
                  const MonitorView& view) {
    OffsetSurface offset{surface, part.box.x0, part.box.y0};
    chrome::WindowChrome window{};
    window.width = part.box.x1 - part.box.x0 + 1;
    window.height = part.box.y1 - part.box.y0 + 1;
    window.flags = ndk::WFLG_CLOSEGADGET | ndk::WFLG_ACTIVATE;
    window.active = true;
    window.border_left = 2;
    window.border_right = 2;
    window.border_bottom = 2;
    window.border_top = static_cast<u32>(window.metrics.border_top());
    const MonitorPart* close = view.find(MonitorAction::Close);
    if (close != nullptr && close->pressed) {
        window.pressed = chrome::BarButton::Close;
    }
    const chrome::Title title{reinterpret_cast<const u8*>(part.text),
                              static_cast<u32>(paint_text_length(part.text))};
    chrome::paint_modern_window(offset.surface(), window, title);
}

inline void paint_group(const chrome::Surface& surface, const MonitorPart& part,
                 const chrome::BoxPens& pens, const chrome::Metrics& metrics) {
    chrome::paint_box(surface, part.box, pens, true);
    paint_left_text(surface,
                    Rect{part.box.x0 + 8, part.box.y0 + 3, part.box.x1 - 8, part.box.y0 + 12},
                    part.text, chrome::kFrameDark, metrics, 0);
}

inline void paint_text_part(const chrome::Surface& surface, const MonitorPart& part,
                     const chrome::Metrics& metrics) {
    paint_left_text(surface, part.box, part.text,
                    part.warning ? chrome::kCloseRing : chrome::kFrameDark, metrics,
                    part.align);
}

inline void paint_row(const chrome::Surface& surface, const MonitorPart& part,
               const chrome::Metrics& metrics) {
    if (part.selected) {
        surface.fill(surface.ctx, part.box, chrome::kActiveBar4);
    }
    const u8 pen = part.selected ? chrome::kFrameLight
                                 : (part.warning ? chrome::kCloseRing : chrome::kFrameDark);
    paint_left_text(surface, part.box, part.text, pen, metrics, 0);
}

inline void paint_gauge(const chrome::Surface& surface, const MonitorPart& part,
                 const chrome::BoxPens& pens) {
    chrome::paint_box(surface, part.box, pens, true);
    const i32 x0 = part.box.x0 + 2;
    const i32 y0 = part.box.y0 + 2;
    const i32 x1 = part.box.x1 - 2;
    const i32 y1 = part.box.y1 - 2;
    if (x1 < x0 || y1 < y0) {
        return;
    }
    const u32 permille = part.permille > 1000 ? 1000 : part.permille;
    const i32 filled =
        static_cast<i32>((static_cast<u64>(x1 - x0 + 1) * permille) / 1000);
    if (filled != 0) {
        surface.fill(surface.ctx, Rect{x0, y0, x0 + filled - 1, y1}, chrome::kActiveBar4);
    }
}

inline void paint_scroller(const chrome::Surface& surface, const MonitorPart& part) {
    chrome::PropChrome prop{};
    prop.box = part.box;
    prop.knob = part.knob;
    prop.pflags = ndk::FREEVERT;
    chrome::paint_modern_prop(surface, prop);
}

inline void paint_button(const chrome::Surface& surface, const MonitorPart& part,
                  const chrome::BoxPens& pens, const chrome::Metrics& metrics) {
    if (part.action == MonitorAction::Close) {
        return;
    }
    chrome::paint_box(surface, part.box, pens, part.pressed || part.selected);
    chrome::paint_label(surface, part.box, reinterpret_cast<const u8*>(part.text),
                        static_cast<u32>(paint_text_length(part.text)),
                        part.disabled ? chrome::kTitleInactive : chrome::kFrameDark, metrics);
}

inline void paint_drive(const chrome::Surface& surface, const MonitorPart& part,
                 const chrome::BoxPens& pens, const chrome::Metrics& metrics) {
    chrome::paint_box(surface, part.box, pens, part.pressed || part.selected);
    chrome::paint_label(surface, part.box, reinterpret_cast<const u8*>(part.text),
                        static_cast<u32>(paint_text_length(part.text)), chrome::kFrameDark,
                        metrics);
}

inline void paint_slider(const chrome::Surface& surface, const MonitorPart& part) {
    chrome::PropChrome prop{};
    prop.box = part.box;
    prop.knob = part.knob;
    prop.pflags = ndk::FREEHORIZ;
    prop.gflags = part.selected ? ndk::GFLG_SELECTED : 0;
    chrome::paint_modern_prop(surface, prop);
    if (part.permille != 0 && part.knob.x0 - 1 >= part.box.x0 + 1) {
        surface.fill(surface.ctx,
                     Rect{part.box.x0 + 1, part.box.y0 + 1, part.knob.x0 - 1, part.box.y1},
                     chrome::kActiveBar4);
    }
}

// The box is the target; the picture lies level with the text beside it. A
// disabled speaker, one without a sound card, is only a pale cone.
inline void paint_speaker(const chrome::Surface& surface, const MonitorPart& part) {
    monitor_theme::paint_speaker(surface, part, chrome::kFrameDark, chrome::kTrack);
}

inline void paint_dialog(const chrome::Surface& surface, const MonitorPart& part,
                  const chrome::BoxPens& pens, const chrome::Metrics& metrics) {
    chrome::paint_box(surface, part.box, pens, false);
    paint_left_text(surface,
                    Rect{part.box.x0 + 16, part.box.y0 + 10, part.box.x1 - 16,
                         part.box.y0 + 26},
                    part.text, chrome::kFrameDark, metrics, 0);
}

inline void paint_notice(const chrome::Surface& surface, const MonitorPart& part,
                         const chrome::BoxPens& pens, const chrome::Metrics& metrics) {
    chrome::paint_box(surface, part.box, pens, false);
    chrome::paint_label(surface, part.box, reinterpret_cast<const u8*>(part.text),
                        static_cast<u32>(paint_text_length(part.text)), chrome::kCloseRing,
                        metrics);
}

// The Hombre look: the backdrop, then every part but the tabs and the
// previews, which the dispatch paints after it.
inline void paint_hombre(const chrome::Surface& surface, const MonitorView& view,
                         bool full = true) {
    const chrome::BoxPens pens{chrome::kFrameLight, chrome::kFrameDark,
                               chrome::kInactiveBar0, chrome::kFrameDark};
    const chrome::Metrics metrics{};
    if (full) {
        surface.fill(surface.ctx,
                     Rect{0, 0, static_cast<i32>(kMonitorWidth) - 1,
                          static_cast<i32>(kMonitorHeight) - 1},
                     0);
    }
    const u32 count = view.count < MonitorView::kMaxParts ? view.count : MonitorView::kMaxParts;
    for (u32 i = 0; i < count; ++i) {
        const MonitorPart& part = view.parts[i];
        switch (part.kind) {
        case MonitorPartKind::Window:
            monitor_look::paint_window(surface, part, view);
            break;
        case MonitorPartKind::Group:
            monitor_look::paint_group(surface, part, pens, metrics);
            break;
        case MonitorPartKind::Text:
            monitor_look::paint_text_part(surface, part, metrics);
            break;
        case MonitorPartKind::Gauge:
            monitor_look::paint_gauge(surface, part, pens);
            break;
        case MonitorPartKind::Row:
            monitor_look::paint_row(surface, part, metrics);
            break;
        case MonitorPartKind::Scroller:
            monitor_look::paint_scroller(surface, part);
            break;
        case MonitorPartKind::Button:
            monitor_look::paint_button(surface, part, pens, metrics);
            break;
        case MonitorPartKind::Drive:
            monitor_look::paint_drive(surface, part, pens, metrics);
            break;
        case MonitorPartKind::Dialog:
            monitor_look::paint_dialog(surface, part, pens, metrics);
            break;
        case MonitorPartKind::Slider:
            monitor_look::paint_slider(surface, part);
            break;
        case MonitorPartKind::Speaker:
            monitor_look::paint_speaker(surface, part);
            break;
        case MonitorPartKind::Notice:
            monitor_look::paint_notice(surface, part, pens, metrics);
            break;
        case MonitorPartKind::Tab:
        case MonitorPartKind::Preview:
            break;
        }
    }
}

// The miniature view the previews are painted through, shared by every band
// that crosses the Settings tab: a MonitorView is too large for the
// interrupt stack.
inline MonitorView preview_view;

// A preview's surface: it keeps the pens to the preview's own 16, and
// nothing it draws leaves the preview's box through fill.
struct PreviewSurface {
    chrome::Surface inner;
    const u8* map;
    Rect clip;

    static void fill(void* ctx, const Rect& box, u8 pen) {
        PreviewSurface& self = *static_cast<PreviewSurface*>(ctx);
        const i32 x0 = chrome::max_i32(box.x0, self.clip.x0);
        const i32 y0 = chrome::max_i32(box.y0, self.clip.y0);
        const i32 x1 = chrome::min_i32(box.x1, self.clip.x1);
        const i32 y1 = chrome::min_i32(box.y1, self.clip.y1);
        if (x0 > x1 || y0 > y1) {
            return;
        }
        self.inner.fill(self.inner.ctx, Rect{x0, y0, x1, y1}, self.map[pen]);
    }

    static u32 text_fit(void* ctx, u32 font, const u8* chars, u32 count, i32 room) {
        PreviewSurface& self = *static_cast<PreviewSurface*>(ctx);
        return self.inner.text_fit(self.inner.ctx, font, chars, count, room);
    }

    static i32 text_width(void* ctx, u32 font, const u8* chars, u32 count) {
        PreviewSurface& self = *static_cast<PreviewSurface*>(ctx);
        return self.inner.text_width(self.inner.ctx, font, chars, count);
    }

    static void text(void* ctx, u32 font, i32 x, i32 baseline, u8 pen, const u8* chars,
                     u32 count) {
        PreviewSurface& self = *static_cast<PreviewSurface*>(ctx);
        self.inner.text(self.inner.ctx, font, x, baseline, self.map[pen], chars, count);
    }

    chrome::Surface surface() {
        return chrome::Surface{this, inner.depth, fill, text_fit, text_width, text};
    }
};

inline void preview_map(u8* map, u32 preview) {
    for (u32 pen = 0; pen < 256; ++pen) {
        map[pen] = static_cast<u8>(pen);
    }
    const u32 base = static_cast<u32>(kPreviewBase) + kPreviewSlots * preview;
    const auto put = [&](u8 pen, u32 slot) { map[pen] = static_cast<u8>(base + slot); };
    if (preview == 1) {
        put(chrome::kTitleActive, 3);
        put(chrome::kTitleInactive, 0);
        put(chrome::kMenuLitPen, 2);
        return;
    }
    put(chrome::kFrameDark, 0);
    put(chrome::kTitleInactive, 0);
    put(chrome::kMenuLabelPen, 0);
    put(chrome::kMenuGhostPen, 0);
    put(chrome::kCloseRing, 0);
    put(chrome::kCloseFill, 0);
    put(chrome::kFrameLight, 1);
    put(chrome::kMenuPaperPen, 1);
    put(chrome::kMenuLitPen, 2);
    put(chrome::kTitleActive, 3);
    put(chrome::kActiveBar0, 4);
    put(chrome::kActiveBar1, 4);
    put(chrome::kActiveBar2, 5);
    put(chrome::kActiveBar3, 5);
    put(chrome::kActiveBar4, 6);
    put(chrome::kActiveBar5, 6);
    put(chrome::kActiveBar6, 7);
    put(chrome::kActiveBar7, 7);
    put(chrome::kInactiveBar0, 8);
    put(chrome::kInactiveBar1, 8);
    put(chrome::kInactiveBar2, 9);
    put(chrome::kInactiveBar3, 9);
    put(chrome::kScreenBar0, 9);
    put(chrome::kScreenBar1, 9);
    put(chrome::kScreenBar2, 9);
    put(chrome::kScreenBar3, 9);
    put(chrome::kInactiveBar4, 10);
    put(chrome::kInactiveBar5, 10);
    put(chrome::kKnob0, 11);
    put(chrome::kKnob1, 11);
    put(chrome::kKnob2, 12);
    put(chrome::kTrack, 13);
    if (preview >= 2) {
        put(4, 14);
    }
    if (preview == 3) {
        put(5, 15);
        put(6, 15);
        put(7, 15);
        put(8, 15);
        put(11, 15);
        put(9, 10);
        put(10, 6);
        put(12, 0);
        put(13, 10);
        put(14, 10);
    }
}

inline void preview_text(char* out, const char* text) {
    u32 i = 0;
    for (; text[i] != '\0' && i + 1 < 80; ++i) {
        out[i] = text[i];
    }
    out[i] = '\0';
}

// The frame of a preview, in the active theme's ink and, when chosen, its
// accent.
inline void paint_preview_frame(const chrome::Surface& surface, const MonitorPart& part,
                                MonitorTheme theme) {
    const Rect& b = part.box;
    const chrome::Look look{surface.depth};
    const u8 ink = theme == MonitorTheme::Hombre || theme == MonitorTheme::AmigaOS4
                       ? chrome::kFrameDark
                   : theme == MonitorTheme::Workbench31 ? 1
                                                        : chrome::kTrack;
    const u8 accent = theme == MonitorTheme::Workbench31 ? 3 : chrome::kActiveBar4;
    chrome::paint_outline_box(
        surface, Rect{b.x0 - 1, b.y0 - 1, b.x1 + 1, b.y1 + 1},
        theme == MonitorTheme::AmigaOS4 || theme == MonitorTheme::Elementary ? look(ink)
                                                                             : ink);
    if (!part.selected) {
        return;
    }
    for (i32 grow = 2; grow <= 3; ++grow) {
        chrome::paint_outline_box(
            surface, Rect{b.x0 - grow, b.y0 - grow, b.x1 + grow, b.y1 + grow},
            theme == MonitorTheme::AmigaOS4 || theme == MonitorTheme::Elementary
                ? look(accent)
                : accent);
    }
}

// The preview's miniature: that theme's real parts at full size, with their
// pens renamed to the preview's slots.
inline void paint_preview(const chrome::Surface& surface, const MonitorPart& part,
                          MonitorTheme theme) {
    paint_preview_frame(surface, part, theme);
    u8 map[256]{};
    preview_map(map, part.index);
    PreviewSurface remap{surface, map, part.box};
    const chrome::Surface preview = remap.surface();
    const u32 preview_theme = part.index;
    monitor_theme::fill(preview, part.box.x0, part.box.y0, part.box.x1, part.box.y1,
                        preview_theme < 2 ? 0 : 4);

    const i32 px = part.box.x0;
    const i32 py = part.box.y0;
    const i32 wx0 = px + 8;
    const i32 wy0 = py + 7;
    const i32 wx1 = px + 123;
    const i32 wy1 = py + 76;
    MonitorView& mini = preview_view;
    mini.count = 0;
    mini.theme = static_cast<MonitorTheme>(preview_theme);
    const auto add = [&](MonitorPartKind kind, const Rect& box, const char* text) {
        if (mini.count >= MonitorView::kMaxParts) {
            return static_cast<MonitorPart*>(nullptr);
        }
        MonitorPart& part_out = mini.parts[mini.count++];
        part_out = MonitorPart{};
        part_out.kind = kind;
        part_out.box = box;
        if (text != nullptr) {
            preview_text(part_out.text, text);
        }
        return &part_out;
    };
    add(MonitorPartKind::Window, Rect{wx0, wy0, wx1, wy1}, "Window");
    if (MonitorPart* close = add(MonitorPartKind::Button,
                                 Rect{wx0 + 3, wy0 + 2, wx0 + 15, wy0 + 12}, nullptr)) {
        close->action = MonitorAction::Close;
    }
    const char* rows[3] = {" Text", " Selected", " Item"};
    for (u32 i = 0; i < 3; ++i) {
        const i32 y = wy0 + 18 + 11 * static_cast<i32>(i);
        if (MonitorPart* row = add(MonitorPartKind::Row,
                                   Rect{wx0 + 8, y, wx1 - 26, y + 9}, rows[i])) {
            row->selected = i == 1;
        }
    }
    if (MonitorPart* scroll =
            add(MonitorPartKind::Scroller, Rect{wx1 - 19, wy0 + 18, wx1 - 6, wy0 + 50},
                nullptr)) {
        scroll->action = MonitorAction::Scroll;
        scroll->knob = Rect{wx1 - 19, wy0 + 18, wx1 - 6, wy0 + 35};
    }
    add(MonitorPartKind::Button, Rect{wx0 + 8, wy0 + 55, wx0 + 51, wy0 + 66}, "OK");
    if (MonitorPart* gauge =
            add(MonitorPartKind::Gauge, Rect{wx0 + 58, wy0 + 55, wx0 + 107, wy0 + 66},
                nullptr)) {
        gauge->permille = 600;
    }
    if (preview_theme == 0) {
        paint_hombre(preview, mini, false);
    } else if (preview_theme == 1) {
        monitor_theme::paint_workbench(preview, mini, false);
    } else if (preview_theme == 2) {
        monitor_theme::paint_os4(preview, mini, false);
    } else {
        monitor_theme::paint_elementary(preview, mini, false);
    }
}

// The tab in the title bar, drawn in the active theme's look.
inline void paint_tab(const chrome::Surface& surface, const MonitorPart& part,
                      MonitorTheme theme) {
    const Rect& b = part.box;
    const chrome::Look look{surface.depth};
    const bool on = part.selected || part.pressed;
    if (theme == MonitorTheme::Hombre) {
        const Rect box{b.x0, b.y0, b.x1, b.y1 - 2};
        chrome::paint_bar_button_body(surface, look, box, on);
        chrome::paint_label(surface, box, reinterpret_cast<const u8*>(part.text),
                            static_cast<u32>(paint_text_length(part.text)),
                            on ? chrome::kFrameLight : chrome::kFrameDark, chrome::Metrics{});
        return;
    }
    if (theme == MonitorTheme::Elementary) {
        const i32 grow = part.index == 0 ? 1 : 0;
        const Rect box{b.x0, b.y0, b.x1 + grow, b.y1 - 2};
        const chrome::ElState state = part.pressed ? chrome::ElState::Pressed
                                     : part.selected ? chrome::ElState::Selected
                                                     : chrome::ElState::Normal;
        const u8 corners = part.index == 0
                               ? static_cast<u8>(chrome::kElTopLeft | chrome::kElBottomLeft)
                               : static_cast<u8>(chrome::kElTopRight |
                                                 chrome::kElBottomRight);
        chrome::el_face(surface, look, box, state, chrome::ElAa{true, 9}, corners);
        chrome::paint_label(surface, Rect{b.x0, b.y0, b.x1, b.y1 - 2},
                            reinterpret_cast<const u8*>(part.text),
                            static_cast<u32>(paint_text_length(part.text)),
                            look(chrome::kFrameDark), chrome::Metrics{1, 8, 5, 6});
        return;
    }
    if (theme == MonitorTheme::Workbench31) {
        if (on) {
            monitor_theme::fill(surface, b.x0 + 1, b.y0 + 1, b.x1 - 1, b.y1, 0);
            monitor_theme::fill(surface, b.x0, b.y0, b.x1 - 1, b.y0, 2);
            monitor_theme::fill(surface, b.x0, b.y0, b.x0, b.y1, 2);
            monitor_theme::fill(surface, b.x1, b.y0, b.x1, b.y1, 1);
            chrome::paint_label(surface, Rect{b.x0, b.y0 + 1, b.x1, b.y0 + 10},
                                reinterpret_cast<const u8*>(part.text),
                                static_cast<u32>(paint_text_length(part.text)),
                                chrome::kTitleInactive, chrome::Metrics{});
        } else {
            monitor_theme::fill(surface, b.x0, b.y0 + 2, b.x1 - 1, b.y0 + 2, 2);
            monitor_theme::fill(surface, b.x0, b.y0 + 2, b.x0, b.y1 - 1, 2);
            monitor_theme::fill(surface, b.x1, b.y0 + 2, b.x1, b.y1 - 1, 1);
            chrome::paint_label(surface, Rect{b.x0, b.y0 + 3, b.x1, b.y0 + 10},
                                reinterpret_cast<const u8*>(part.text),
                                static_cast<u32>(paint_text_length(part.text)),
                                chrome::kTitleActive, chrome::Metrics{});
        }
        return;
    }
    const i32 top = on ? b.y0 : b.y0 + 2;
    const i32 bottom = on ? b.y1 : b.y1 - 1;
    monitor_theme::fill(surface, b.x0 + 2, top, b.x1 - 2, top, look(chrome::kFrameDark));
    monitor_theme::fill(surface, b.x0 + 1, top + 1, b.x0 + 1, top + 1, look(chrome::kFrameDark));
    monitor_theme::fill(surface, b.x1 - 1, top + 1, b.x1 - 1, top + 1, look(chrome::kFrameDark));
    monitor_theme::fill(surface, b.x0, top + 2, b.x0, bottom, look(chrome::kFrameDark));
    monitor_theme::fill(surface, b.x1, top + 2, b.x1, bottom, look(chrome::kFrameDark));
    if (on) {
        monitor_theme::fill(surface, b.x0 + 2, top + 1, b.x1 - 2, top + 1, look(chrome::kFrameLight));
        monitor_theme::fill(surface, b.x0 + 1, top + 2, b.x0 + 1, bottom, look(chrome::kFrameLight));
        monitor_theme::fill(surface, b.x0 + 2, top + 2, b.x1 - 1, bottom, look(chrome::kInactiveBar2));
        chrome::paint_label(surface, Rect{b.x0, b.y0 + 1, b.x1, b.y0 + 10},
                            reinterpret_cast<const u8*>(part.text),
                            static_cast<u32>(paint_text_length(part.text)),
                            look(chrome::kFrameDark), chrome::Metrics{1, 8, 5, 6});
    } else {
        const i32 n = bottom - top;
        for (i32 i = 0; i < n; ++i) {
            const i32 lo = i == 0 ? b.x0 + 2 : b.x0 + 1;
            const i32 hi = i == 0 ? b.x1 - 2 : b.x1 - 1;
            monitor_theme::fill(surface, lo, top + 1 + i, hi, top + 1 + i,
                 look(static_cast<u8>(chrome::kInactiveBar3 + (i * 3) / n)));
        }
        chrome::paint_label(surface, Rect{b.x0, b.y0 + 3, b.x1, b.y0 + 10},
                            reinterpret_cast<const u8*>(part.text),
                            static_cast<u32>(paint_text_length(part.text)),
                            look(chrome::kFrameDark), chrome::Metrics{1, 8, 5, 6});
    }
}

} // namespace monitor_look

// The backdrop, the window chrome, then every part in array order.
inline void paint_monitor(const chrome::Surface& surface, const MonitorView& view) {
    if (view.theme == MonitorTheme::Workbench31) {
        monitor_theme::paint_workbench(surface, view);
    } else if (view.theme == MonitorTheme::AmigaOS4) {
        monitor_theme::paint_os4(surface, view);
    } else if (view.theme == MonitorTheme::Elementary) {
        monitor_theme::paint_elementary(surface, view);
    } else {
        monitor_look::paint_hombre(surface, view);
    }
    // The tabs and the previews paint over the window and group they sit on.
    const u32 count = view.count < MonitorView::kMaxParts ? view.count : MonitorView::kMaxParts;
    for (u32 i = 0; i < count; ++i) {
        const MonitorPart& part = view.parts[i];
        if (part.kind == MonitorPartKind::Tab) {
            monitor_look::paint_tab(surface, part, view.theme);
        } else if (part.kind == MonitorPartKind::Preview) {
            monitor_look::paint_preview(surface, part, view.theme);
        }
    }
}

}
