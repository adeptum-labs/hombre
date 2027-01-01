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

#include "intuition_internal.hpp"

namespace hombre {

using namespace intuition_detail;

namespace {

// struct IFontPrefs, as IPrefs sends it: a TextAttr whose name pointer
// follows it, the 36 bytes of the name, then a UWORD, 0 for the system
// font and 1 for the screen font.
constexpr u32 kIFontNameBytes = 36;
constexpr u32 kIFontTypeOffset = ndk::TextAttr_SIZEOF + kIFontNameBytes;
constexpr u32 kIFontPrefsBytes = kIFontTypeOffset + 2;
constexpr u32 kIFontAttrBytes = ndk::TextAttr_SIZEOF + kIFontNameBytes;

// The colours the 3.1 Palette editor has for pens 4..7, which no icon is
// drawn for.
constexpr u32 kEditorUpperColours[chrome::kTopPens] = {0xEE4444, 0x55DD55, 0x0044DD, 0xEE9900};

// Window.MenuStrip and the fields of Menu, MenuItem and IntuiText menu
// strips carry.
constexpr u32 kDriBackgroundPen = 7;  // BACKGROUNDPEN in that order

// The colour pen takes from a Palette prefs record of rgb: rgb, except that
// one of pens 4..7 sent in the editor's own colour has the icons' colour.
constexpr u32 prefs_pen_rgb24(u32 pen, u32 rgb) {
    // Wraps past the four for a pen below 4.
    const u32 upper = pen - kTopPenSource;
    return upper < chrome::kTopPens && rgb == kEditorUpperColours[upper] ? kBasePalette[pen]
                                                                         : rgb;
}

// A mode of the default monitor and one of the machine's standard name the
// same screen.
u32 monitor_of(u32 mode_id) {
    const u32 monitor = on_this_machine(mode_id) & display_modes::kMonitorIdMask;
    return monitor == display_modes::kDefaultMonitorId ? display_modes::kNtscMonitorId : monitor;
}

bool same_display_mode(u32 a, u32 b) {
    constexpr u32 kModeKeyMask = ~display_modes::kMonitorIdMask;
    return monitor_of(a) == monitor_of(b) && (a & kModeKeyMask) == (b & kModeKeyMask);
}

// Whether a bitmap of that size is one a draw can work on.
bool fits_a_bitmap(u32 width, u32 height) {
    return width >= 1 && height >= 1 && width <= raster::kMaxBytesPerRow * 8 &&
           height <= raster::kMaxRows;
}

// One axis of a window kept on a screen that goes from old_room to room
// pixels along it: the window moves in and then shrinks to fit, never below
// its minimum, and a limit that reached the old edge reaches the new one.
struct AxisFit {
    i32 at;
    i32 size;
    i32 min;
    i32 lim;
};

AxisFit fit_axis(i32 at, i32 size, i32 min, i32 lim, i32 old_room, i32 room) {
    const i32 fitted = smaller(size, room);
    return AxisFit{larger(0, smaller(at, room - fitted)), fitted, smaller(min, room),
                   lim >= old_room ? room : smaller(lim, room)};
}

}

// The first two planes of the BitMap, words wide at most, into the pixels and
// size of shape.
bool Intuition::read_pointer_bitmap(Bus& b, u32 bitmap, u32 words, PointerShape& shape) {
    constexpr u32 kMaxPlanes = 2;
    if (bitmap == 0 || words == 0) {
        return false;
    }
    const u32 rows = b.r16(bitmap + ndk::bm_Rows);
    const u32 bytes_per_row = b.r16(bitmap + ndk::bm_BytesPerRow);
    const u32 depth = b.r8(bitmap + ndk::bm_Depth);
    const u32 planes = std::min(depth, kMaxPlanes);
    const u32 width = std::min({words, kMaxPointerWidth / 16, bytes_per_row / 2}) * 16;
    const u32 height = std::min(rows, kMaxPointerHeight);
    if (!b.ok() || planes == 0 || width == 0 || height == 0) {
        return false;
    }
    const u8* plane_data[kMaxPlanes]{};
    for (u32 plane = 0; plane < planes; ++plane) {
        plane_data[plane] = b.bytes_at(b.r32(bitmap + ndk::bm_Planes + plane * 4),
                                       (height - 1) * bytes_per_row + width / 8);
    }
    if (!b.ok()) {
        return false;
    }
    shape.width = static_cast<u16>(width);
    shape.height = static_cast<u16>(height);
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < width; ++x) {
            u32 pixel = 0;
            for (u32 plane = 0; plane < planes; ++plane) {
                const u32 bits = plane_data[plane][y * bytes_per_row + (x >> 3)];
                pixel |= ((bits >> (7 - (x & 7))) & 1u) << plane;
            }
            shape.pixels[y][x] = static_cast<u8>(pixel);
        }
    }
    return true;
}

// Type 7: the BitMap of the image, the hot spot, the width in words, the
// pointer size, the height, which pointer (0 normal, 1 busy) and a long of 0.
// The BitMap is kept, not copied: IPrefs frees the one that comes back.
u32 Intuition::store_pointer_prefs(u32 prefs, u32 size) {
    constexpr u32 kRecordBytes = 16;
    constexpr u32 kNoPreviousBitmap = 0xFFFFFFFF;
    if (prefs == 0 || machine_ == nullptr || size < kRecordBytes) {
        return 0;
    }
    Bus b(*machine_);
    const u32 bitmap = b.r32(prefs);
    const u32 hot_x = b.r16(prefs + 4);
    const u32 hot_y = b.r16(prefs + 6);
    const u32 words = b.r16(prefs + 8);
    // +10 and +12 are the pointer's resolution choices, which a pointer
    // drawn on the screen's own pixels does without; the rows are the
    // BitMap's.
    const u32 which = b.r16(prefs + 14);
    if (!b.ok() || bitmap == 0 || words == 0 || which > 1) {
        return 0;
    }
    PointerShape shape = pointer_shapes_[which];
    shape.hot_x = static_cast<i16>(hot_x);
    shape.hot_y = static_cast<i16>(hot_y);
    if (!read_pointer_bitmap(b, bitmap, words, shape)) {
        return 0;
    }
    pointer_shapes_[which] = shape;
    const u32 previous = pointer_bitmaps_[which];
    pointer_bitmaps_[which] = bitmap;
    if (which == 0 || display_->pointer == &pointer_shapes_[which]) {
        // The active window's own pointer stays in front of it.
        display_->pointer = nullptr;
        show_pointer();
    }
    return previous != 0 ? previous : kNoPreviousBitmap;
}

void Intuition::set_pointer_colour(u32 colour, u32 rgb) {
    for (PointerShape& shape : pointer_shapes_) {
        shape.rgb[colour] = rgb;
    }
    shown_window_pointer_.rgb[colour] = rgb;
    sprite_pointer_.rgb[colour] = rgb;
}

void Intuition::redraw_pointer() {
    if (display_ != nullptr) {
        refresh_screen(display_->front_screen);
    }
}

// Type 8: records of pen, red, green and blue, each 16 bits, ended by
// 0xFFFF. The high byte of a colour is its 8 bits. Pens 8 to 10 are the
// colours 1 to 3 of the pointer, not of a screen.
void Intuition::store_palette_prefs(u32 prefs, u32 size) {
    constexpr u32 kFirstPointerPen = 8;
    constexpr u32 kLastPointerPen = 10;
    if (prefs == 0 || machine_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    u32 at = prefs;
    u32 used = 0;
    u32 entries = 0;
    bool pointer_changed = false;
    while (used + 2 <= size && entries < 256 && b.ok()) {
        const u32 pen = b.r16(at);
        if (!b.ok() || pen == 0xFFFF) {
            break;
        }
        if (used + 8 > size) {
            break;
        }
        const u32 rgb = ((b.r16(at + 2) >> 8) << 16) | ((b.r16(at + 4) >> 8) << 8) |
                        (b.r16(at + 6) >> 8);
        if (!b.ok()) {
            break;
        }
        if (pen >= kFirstPointerPen && pen <= kLastPointerPen) {
            set_pointer_colour(pen - kFirstPointerPen + 1, rgb);
            pointer_changed = true;
        } else if (pen < 256) {
            palette_prefs_[pen] = prefs_pen_rgb24(pen, rgb);
            palette_prefs_set_[pen] = true;
        }
        at += 8;
        used += 8;
        ++entries;
    }
    if (pointer_changed && display_->pointer != nullptr) {
        redraw_pointer();
    }
}

// Type 9: a count, a kind (0 for screens of four colours or fewer, 1 for
// the rest), four unused bytes and the pens, ended by 0xFFFF.
void Intuition::store_pen_prefs(u32 prefs, u32 size) {
    if (prefs == 0 || machine_ == nullptr || size < 8) {
        return;
    }
    Bus b(*machine_);
    const u32 count = b.r16(prefs);
    const u32 kind = b.r16(prefs + 2);
    if (!b.ok() || kind > 1) {
        return;
    }
    u32 n = count < kDriPenCount ? count : kDriPenCount;
    const u32 fit = (size - 8) / 2;
    if (n > fit) {
        n = fit;
    }
    PenPrefs& stored = pen_prefs_[kind];
    for (u32 i = 0; i < kDriPenCount; ++i) {
        stored.pen[i] = kDefaultDriPens[i];
    }
    for (u32 i = 0; i < n; ++i) {
        const u32 pen = b.r16(prefs + 8 + i * 2);
        if (!b.ok() || pen == 0xFFFF) {
            break;
        }
        // PEN_C3 to PEN_C0 name the palette's colours 4 to 7, which this
        // screen keeps in pens 4 to 7: its top pens are the chrome's.
        constexpr u32 kPenC3 = 0xFEFC;
        constexpr u32 kPenC0 = 0xFEFF;
        if (pen >= kPenC3 && pen <= kPenC0) {
            stored.pen[i] = static_cast<u16>(4 + (pen - kPenC3));
        } else if (pen < 256) {
            stored.pen[i] = static_cast<u16>(pen);
        }
    }
    stored.set = true;
}

// Type 1: the DisplayID, the Width and Height, the Depth and the Control
// word of the screenmode.prefs IPrefs read. Nothing changes on the screen
// until OpenWorkBench.
//
// Before it reads any preferences IPrefs sends the mode AmigaOS itself starts
// in: High Res, laced or not, at the mode's own size in four colours. The
// Workbench screen here starts in another, which stays, so that first record
// is nobody's choice. Sent again, it is the one a screenmode.prefs holds.
void Intuition::store_screen_mode_prefs(u32 prefs, u32 size) {
    constexpr u32 kRecordBytes = 12;
    constexpr u32 kHires = 0x8000;
    constexpr u32 kHiresLace = 0x8004;
    constexpr u32 kModeOwnSize = 0xFFFF;
    constexpr u32 kStartDepth = 2;
    constexpr u32 kStartControl = 2;
    if (prefs == 0 || machine_ == nullptr || size < kRecordBytes) {
        return;
    }
    Bus b(*machine_);
    const ScreenModePrefs record{true,
                                 b.r32(prefs),
                                 b.r16(prefs + 4),
                                 b.r16(prefs + 6),
                                 b.r16(prefs + 8),
                                 b.r16(prefs + 10)};
    if (!b.ok()) {
        return;
    }
    const bool starting_mode =
        !wb_mode_sent_ && (record.mode_id == kHires || record.mode_id == kHiresLace) &&
        record.width == kModeOwnSize && record.height == kModeOwnSize &&
        record.depth == kStartDepth && record.control == kStartControl;
    wb_mode_sent_ = true;
    if (!starting_mode) {
        wb_mode_ = record;
    }
}

void Intuition::apply_screen_mode_prefs(ScreenRecord& rec) {
    // A Width or Height of 0xFFFF is the mode's own size.
    constexpr u32 kModeOwnSize = 0xFFFF;
    if (!wb_mode_.set || machine_ == nullptr || exec_ == nullptr || graphics_ == nullptr ||
        display_ == nullptr) {
        return;
    }
    // On a listed HOMBRE mode the colours chosen pick the format; a mode of
    // the default monitor is the machine's own, as for OpenScreen.
    const display_modes::Mode* mode = display_modes::find(
        display_modes::resolve(on_this_machine(wb_mode_.mode_id), wb_mode_.depth));
    const bool known = mode != nullptr;
    // A HOMBRE mode makes the screen deep, with 256 pens.
    const Surface surface = known ? Surface{mode->deep, mode->pixfmt} : Surface{};
    u32 depth = surface.deep && wb_mode_.depth != 0 ? 8 : wb_mode_.depth;
    // IPrefs holds the depth to the MaxDepth GetDisplayInfoData gives, which
    // under OCS and ECS is what the chips show. The Workbench is not held to
    // the chips, so a depth at their limit asks for the mode's own deepest.
    if (known && depth != 0 && depth == display_modes::depth_limit(*mode) &&
        depth < mode->max_depth) {
        depth = mode->max_depth;
    }
    const u32 width = known && wb_mode_.width == kModeOwnSize ? mode->width : wb_mode_.width;
    const u32 height = known && wb_mode_.height == kModeOwnSize ? mode->height : wb_mode_.height;
    // The Workbench is Hombre's own screen: the chips' limit on the Amiga
    // modes does not hold it.
    if (!known || depth == 0 || depth > mode->max_depth || !fits_a_bitmap(width, height)) {
        LogLine().text("intuition: Workbench screen mode ").hex(wb_mode_.mode_id)
            .text(" not usable").send();
        return;
    }
    if (same_display_mode(rec.mode_id, mode->id) && rec.width == width &&
        rec.height == height && rec.depth == depth) {
        return;
    }

    // Everything the new screen needs is allocated before anything of the old
    // one is let go, so that too little memory leaves the screen as it is.
    struct WindowFit {
        u32 window = 0;
        AxisFit x{};
        AxisFit y{};
        u32 bytes_per_row = 0;
        u32 plane_bytes = 0;
        u32 planes = 0;
    };
    std::vector<WindowFit> fits;
    ScreenBuffers fresh;
    bool allocated = fresh.size(width, height, depth, surface, rec.colormap_entries) &&
                     fresh.allocate(*exec_, *graphics_);
    for (const WindowRecord& w : window_records_) {
        if (!allocated) {
            break;
        }
        if (w.screen != rec.addr) {
            continue;
        }
        WindowFit& fit = fits.emplace_back();
        fit.window = w.addr;
        fit.x = fit_axis(w.left, w.width, w.min_w, w.lim_w, static_cast<i32>(rec.width),
                         static_cast<i32>(width));
        fit.y = fit_axis(w.top, w.height, w.min_h, w.lim_h, static_cast<i32>(rec.height),
                         static_cast<i32>(height));
        fit.bytes_per_row = (static_cast<u32>(fit.x.lim) + 15) / 16 * 2;
        fit.plane_bytes = depth * fit.bytes_per_row * static_cast<u32>(fit.y.lim);
        if (surface.deep &&
            !deep_size(static_cast<u32>(fit.x.lim), static_cast<u32>(fit.y.lim), surface.fmt,
                       fit.bytes_per_row, fit.plane_bytes)) {
            allocated = false;
            break;
        }
    }
    // Allocated once the windows are walked: a patch on AllocMem may open or
    // close windows.
    for (WindowFit& fit : fits) {
        if (!allocated) {
            break;
        }
        fit.planes = exec_->alloc_mem(fit.plane_bytes,
                                      (surface.deep ? ndk::MEMF_FAST : ndk::MEMF_CHIP) |
                                          kDisplayMemory);
        allocated = fit.planes != 0;
    }
    // A deep screen and its windows each take an entry in graphics' table
    // of deep bitmaps; those already deep keep theirs.
    if (allocated && surface.deep && !rec.surface.deep &&
        graphics_->deep_room() < 2 + static_cast<u32>(fits.size())) {
        allocated = false;
    }
    if (!allocated) {
        fresh.release(*exec_, *graphics_);
        for (const WindowFit& fit : fits) {
            if (fit.planes != 0) {
                exec_->free_mem(fit.planes, fit.plane_bytes);
            }
        }
        LogLine().text("intuition: no memory for the Workbench screen mode").send();
        return;
    }

    Bus b(*machine_);
    const u32 screen = rec.addr;
    unshare_screen_windows(screen);
    free_display_pixels(*exec_, *graphics_, rec.planes, rec.planes_bytes);
    free_display_pixels(*exec_, *graphics_, rec.backdrop_planes, rec.backdrop_planes_bytes);
    exec_->free_mem(rec.colors, rec.colors_bytes);
    exec_->free_mem(rec.low_colors, rec.low_colors_bytes);
    rec.take(fresh);
    rec.width = width;
    rec.height = height;
    rec.depth = depth;
    rec.mode_id = mode->id;
    rec.pending = Rect{0, 0, -1, -1};
    rec.surface = surface;
    if (!surface.deep) {
        graphics_->release_palette(rec.colormap);
    }
    rec.palette = surface.deep ? graphics_->palette_for(rec.colormap) : nullptr;
    write_screen_size(b, screen, width, height, *mode);
    write_view_extra(b, screen, rec.colormap, width, height, *mode);
    fresh.attach(b, *graphics_, screen + ndk::sc_BitMap, rec.backdrop_bitmap, rec.colormap,
                 height, depth, rec.palette);
    write_default_palette(b, depth, fresh.color_count, fresh.colors, fresh.low_colors, nullptr,
                          nullptr);
    record_chrome_pens(rec);
    rec.chrome_owned = rec.depth >= 5;
    if (surface.deep) {
        graphics_->palettes_changed();
    }
    graphics_->set_vp_mode_id(screen + ndk::sc_ViewPort, mode->id);
    ++display_->palette_gen;
    if (display_->front_screen == screen) {
        show_front_mode(mode->id);
    }
    // A shorter view may leave the screen's top below it.
    place_screen(rec, rec.top);
    publish_view();
    if (rec.draw_info != 0) {
        // The pens that fit the new depth, as a DrawInfo made now would have.
        const u16* pens = pen_prefs_for(depth);
        b.w16(rec.draw_info + kDriDepth, depth);
        for (u32 i = 0; i < kDriPenCount; ++i) {
            b.w16(rec.draw_info + kDrawInfoPensAt + i * 2,
                  pens != nullptr ? pens[i] : kDefaultDriPens[i]);
        }
    }
    const chrome::DrawInfoPens pens = screen_pens(b, rec.draw_info, pen_prefs_for(depth));

    // A window has its own planes in the depth of its screen. Its borders,
    // gadgets and whatever its size hook draws come back on the cleared ones.
    begin_batch();
    for (const WindowFit& fit : fits) {
        // A size hook of a window before this one may have closed it.
        WindowRecord* found = find_window_record(fit.window);
        if (found == nullptr) {
            exec_->free_mem(fit.planes, fit.plane_bytes);
            continue;
        }
        WindowRecord& wrec = *found;
        // The old planes go once the window shows the new ones: a patch on
        // FreeMem may close the window.
        const u32 old_planes = wrec.planes;
        const u32 old_planes_bytes = wrec.planes_bytes;
        wrec.planes = fit.planes;
        wrec.planes_bytes = fit.plane_bytes;
        wrec.left = fit.x.at;
        wrec.top = fit.y.at;
        wrec.width = fit.x.size;
        wrec.height = fit.y.size;
        wrec.min_w = fit.x.min;
        wrec.min_h = fit.y.min;
        wrec.lim_w = fit.x.lim;
        wrec.lim_h = fit.y.lim;
        wrec.max_w = fit.x.lim;
        wrec.max_h = fit.y.lim;
        if (surface.deep) {
            if (graphics_->attach_deep(wrec.bitmap, wrec.planes, wrec.planes_bytes,
                                       fit.bytes_per_row, static_cast<u32>(fit.x.lim),
                                       static_cast<u32>(fit.y.lim), surface.fmt, rec.palette,
                                       rec.colormap)) {
                graphics_->deep(wrec.bitmap)->layer = wrec.layer;
            }
        } else {
            graphics_->detach_deep(wrec.bitmap);
            init_planar_bitmap(b, wrec.bitmap, fit.bytes_per_row, static_cast<u32>(fit.y.lim),
                               depth, wrec.planes);
        }
        const auto put = [&](u32 at, i32 value) { b.w16(at, static_cast<u32>(value)); };
        put(wrec.addr + ndk::wd_LeftEdge, wrec.left);
        put(wrec.addr + ndk::wd_TopEdge, wrec.top);
        put(wrec.addr + ndk::wd_Width, wrec.width);
        put(wrec.addr + ndk::wd_Height, wrec.height);
        put(wrec.addr + ndk::wd_MinWidth, wrec.min_w);
        put(wrec.addr + ndk::wd_MinHeight, wrec.min_h);
        put(wrec.addr + ndk::wd_MaxWidth, wrec.lim_w);
        put(wrec.addr + ndk::wd_MaxHeight, wrec.lim_h);
        place_layers(b, wrec);

        const u32 window = wrec.addr;
        WindowView w = load_window(b, window);
        w.rp = wrec.rp;
        {
            const FrameClip frame(b, wrec.rp, [&] { return window_open(window); });
            chrome::draw_window_chrome(*graphics_, b, wrec.rp,
                                       to_chrome(b, w, active_window_ == window,
                                                 held_bar_button(window), window_metrics(window),
                                                 pens));
        }
        if (w.first_gadget != 0) {
            draw_gadget_list(b, window, w.first_gadget, kAllGadgets);
        }
        exec_->free_mem(old_planes, old_planes_bytes);
        // A gadget's own drawing code may close the window, and the hook too.
        WindowRecord* kept = find_window_record(window);
        if (kept != nullptr && kept->size_hook != nullptr) {
            kept->size_hook(kept->size_ctx, window);
            kept = find_window_record(window);
        }
        if (kept != nullptr && window_open(window)) {
            post_newsize(*kept);
        }
    }
    end_batch();
    LogLine().text("intuition: Workbench screen ").dec(width).text("x").dec(height).text("x")
        .dec(depth).send();
}

void Intuition::open_workbench_windows() {
    if (!workbench_closed_) {
        return;
    }
    workbench_closed_ = false;
    workbench_closer_ = 0;
    if (workbench_hooks_.open != nullptr) {
        const u32 outer = workbench_hook_caller_;
        workbench_hook_caller_ = exec_->this_task();
        workbench_hooks_.open(workbench_hooks_.ctx);
        workbench_hook_caller_ = outer;
    }
}

void Intuition::reopen_workbench_closed_by(u32 task) {
    if (!workbench_closed_ || task == 0 || task != workbench_closer_) {
        return;
    }
    open_workbench_windows();
    LogLine().text("intuition: Workbench opened again after the program that closed it").send();
}

void Intuition::redraw_workbench_screen() {
    if (default_screen_ == 0) {
        return;
    }
    ask_change(Change{Change::Kind::RedrawScreen, default_screen_});
}

void Intuition::keep_through_workbench_reset(u32 window) {
    if (!window_open(window)) {
        return;
    }
    WindowRecord* rec = find_window_record(window);
    if (rec != nullptr) {
        rec->survives_reset = true;
    }
    // IPrefs looks for windows that would block a reset itself, by the
    // WFLG_WBENCHWINDOW bit in each window's wd_Flags; the window carries
    // it there so IPrefs lets the reset go ahead as well.
    if (machine_ != nullptr) {
        Bus b(*machine_);
        b.w32(window + ndk::wd_Flags, b.r32(window + ndk::wd_Flags) | ndk::WFLG_WBENCHWINDOW);
    }
}

u32 Intuition::screen_font() const {
    if (screen_font_ != 0 || graphics_ == nullptr) {
        return screen_font_;
    }
    return graphics_->topaz_font();
}

u32 Intuition::screen_font_attr() const {
    if (screen_font_attr_ != 0 || graphics_ == nullptr) {
        return screen_font_attr_;
    }
    return graphics_->topaz_attr();
}

u32 Intuition::font_of_screen(u32 screen) const {
    const ScreenRecord* rec = find_screen_record(screen);
    return rec != nullptr ? rec->font : 0;
}

chrome::Metrics Intuition::font_chrome(u32 font) const {
    chrome::Metrics metrics;
    if (font == 0 || graphics_ == nullptr) {
        return metrics;
    }
    const Graphics::FontMetrics cell = graphics_->font_metrics(font);
    metrics.font = font;
    metrics.font_height = cell.y_size;
    metrics.font_baseline = cell.baseline;
    metrics.font_width = cell.x_size > 0 ? cell.x_size : metrics.font_width;
    return metrics;
}

const chrome::Metrics& Intuition::window_metrics(u32 window) const {
    static constexpr chrome::Metrics kBuiltIn{};
    const WindowRecord* rec = find_window_record(window);
    return rec != nullptr ? rec->metrics : kBuiltIn;
}

void Intuition::set_screen_font(ScreenRecord& rec, u32 text_attr, bool windows_inherit) {
    if (machine_ == nullptr || graphics_ == nullptr || rec.font_attr == 0) {
        return;
    }
    const auto fits_a_bar = [&](u32 font) {
        return graphics_->font_metrics(font).y_size <= chrome::kMaxTitleFontHeight;
    };
    u32 font = text_attr != 0 ? graphics_->open_font(text_attr) : 0;
    if (font != 0 && !fits_a_bar(font)) {
        graphics_->close_font(font);
        font = 0;
    }
    if (font == 0) {
        font = graphics_->default_font();
        font = fits_a_bar(font) ? font : graphics_->topaz_font();
        graphics_->hold_font(font);
    }
    graphics_->close_font(rec.font);
    rec.font = font;
    rec.windows_inherit_font = windows_inherit;
    rec.metrics = font_chrome(font);

    // The screen's own TextAttr names the font it got, so that a program
    // opening sc_Font gets the same one.
    Bus b(*machine_);
    const u32 name = rec.font_attr + ndk::TextAttr_SIZEOF;
    const u32 font_name = b.r32(font + ndk::LN_NAME);
    for (u32 i = 0; i + 1 < kScreenFontNameBytes; ++i) {
        const u32 c = font_name != 0 ? b.r8(font_name + i) : 0;
        b.w8(name + i, c);
        if (c == 0) {
            break;
        }
    }
    b.w8(name + kScreenFontNameBytes - 1, 0);
    b.w32(rec.font_attr + ndk::ta_Name, name);
    b.w16(rec.font_attr + ndk::ta_YSize, b.r16(font + ndk::tf_YSize));
    b.w8(rec.font_attr + ndk::ta_Style,
         b.r8(font + ndk::tf_Style) & ~ndk::FSF_TAGGED & 0xFF);
    b.w8(rec.font_attr + ndk::ta_Flags, b.r8(font + ndk::tf_Flags) & ~ndk::FPF_REMOVED);
    b.w32(rec.addr + ndk::sc_Font, rec.font_attr);
    b.w8(rec.addr + ndk::sc_BarHeight, static_cast<u32>(rec.metrics.bar_height()));
    graphics_->set_font(rec.addr + ndk::sc_RastPort, font);
    if (rec.draw_info != 0) {
        b.w32(rec.draw_info + kDriFont, font);
    }
}

void Intuition::apply_font_prefs(u32 screen) {
    ScreenRecord* rec = find_screen_record(screen);
    if (rec == nullptr || screen != default_screen_ || machine_ == nullptr ||
        graphics_ == nullptr || (rec->font == screen_font() && !rec->windows_inherit_font)) {
        return;
    }
    for (const WindowRecord& window : window_records_) {
        if (window.screen == screen && (window.flags & ndk::WFLG_WBENCHWINDOW) != 0) {
            return;
        }
    }
    const i32 old_bar = rec->metrics.bar_height();
    set_screen_font(*rec, screen_font_attr(), false);
    // The patch on SetFont may have closed the screen.
    rec = find_screen_record(screen);
    if (rec == nullptr) {
        return;
    }
    const i32 bar = rec->metrics.bar_height();
    const i32 right = static_cast<i32>(rec->width) - 1;
    const i32 bottom = old_bar > bar ? old_bar : bar;
    const u32 background = background_pen(screen);
    Bus b(*machine_);
    begin_batch();
    graphics_->set_pens(rec->backdrop_rp, background, background, ndk::JAM2);
    graphics_->rect_fill(rec->backdrop_rp, 0, 0, right, bottom);
    if (!rec->quiet) {
        chrome::draw_screen_bar(*graphics_, b, rec->backdrop_rp, rec->width, rec->title,
                                screen_pens(b, rec->draw_info, pen_prefs_for(rec->depth)),
                                rec->metrics, screen_depth_held(screen));
    }
    compose(screen, Rect{0, 0, right, bottom});
    // A window the higher bar would reach under moves down below it.
    const bool quiet = rec->quiet;
    for (const WindowRecord& window : window_records_) {
        if (!quiet && window.screen == screen && window.top < bar &&
            (window.flags & ndk::WFLG_BACKDROP) == 0) {
            move_window_to(window.addr, window.left, bar);
        }
    }
    end_batch();
}

u32 Intuition::background_pen(u32 screen) {
    const u32 info = screen_draw_info(screen);
    if (info == 0) {
        return 0;
    }
    Bus b(*machine_);
    const u32 pens = b.r32(info + kDriPens);
    return b.ok() && pens != 0 ? b.r16(pens + kDriBackgroundPen * 2) & 0xFF : 0;
}

// Type 2: a struct IFontPrefs, the font's TextAttr, its name and what it
// is. IPrefs closes the font when SetIPrefs returns, so the one Intuition
// keeps is opened here. A TextAttr is copied into Intuition's own guest
// memory, the name within it, and the previous one freed.
void Intuition::store_font_prefs(u32 prefs, u32 size) {
    if (prefs == 0 || size < kIFontPrefsBytes || machine_ == nullptr || graphics_ == nullptr ||
        exec_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    u8 ifont[kIFontPrefsBytes];
    for (u32 i = 0; i < kIFontPrefsBytes; ++i) {
        ifont[i] = static_cast<u8>(b.r8(prefs + i));
    }
    if (!b.ok()) {
        return;
    }
    const u32 type = (ifont[kIFontTypeOffset] << 8) | ifont[kIFontTypeOffset + 1];
    if (type > 1) {
        return;
    }
    const u32 attr = exec_->alloc_mem(kIFontAttrBytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (attr == 0) {
        return;
    }
    const u32 name = attr + ndk::TextAttr_SIZEOF;
    for (u32 i = 0; i < kIFontNameBytes - 1; ++i) {
        b.w8(name + i, ifont[ndk::TextAttr_SIZEOF + i]);
    }
    b.w32(attr + ndk::ta_Name, name);
    b.w16(attr + ndk::ta_YSize, (ifont[ndk::ta_YSize] << 8) | ifont[ndk::ta_YSize + 1]);
    b.w8(attr + ndk::ta_Style, ifont[ndk::ta_Style] & ~ndk::FSF_TAGGED & 0xFF);
    b.w8(attr + ndk::ta_Flags, ifont[ndk::ta_Flags]);
    const u32 font = b.ok() ? graphics_->open_font(attr) : 0;
    if (font == 0) {
        exec_->free_mem(attr, kIFontAttrBytes);
        return;
    }
    if (type == 0) {
        graphics_->set_default_font(font);
        graphics_->close_font(font);
        exec_->free_mem(attr, kIFontAttrBytes);
        return;
    }
    graphics_->close_font(screen_font_);
    exec_->free_mem(screen_font_attr_, kIFontAttrBytes);
    screen_font_ = font;
    screen_font_attr_ = attr;
    apply_font_prefs(default_screen_);
}

void Intuition::write_colormap_rgb(ScreenRecord& rec, u32 pen, u32 rgb) {
    if (machine_ == nullptr || rec.colors == 0 || pen >= rec.color_count) {
        return;
    }
    Bus b(*machine_);
    const u32 red = (rgb >> 16) & 0xFF;
    const u32 green = (rgb >> 8) & 0xFF;
    const u32 blue = rgb & 0xFF;
    b.w16(rec.colors + pen * 2, ((red >> 4) << 8) | ((green >> 4) << 4) | (blue >> 4));
    if (rec.low_colors != 0) {
        b.w16(rec.low_colors + pen * 2,
              ((red & 0xF) << 8) | ((green & 0xF) << 4) | (blue & 0xF));
    }
}

void Intuition::apply_palette_prefs(ScreenRecord& rec) {
    bool changed = false;
    for (u32 pen = 0; pen < 256; ++pen) {
        if (!palette_prefs_set_[pen]) {
            continue;
        }
        write_colormap_rgb(rec, pen, palette_prefs_[pen]);
        changed = true;
    }
    if (!changed) {
        return;
    }
    if (machine_ != nullptr) {
        Bus b(*machine_);
        write_top_pens(b, rec.depth, rec.colors, rec.low_colors, palette_prefs_set_);
    }
    record_chrome_pens(rec);
    palette_written(rec);
}

// The colours written into a screen's ColorMap take effect: a deep screen's
// pens draw in graphics' copy of the palette, and the display takes them
// when the screen is in front.
void Intuition::palette_written(const ScreenRecord& rec) {
    if (graphics_ != nullptr && rec.surface.deep) {
        graphics_->palettes_changed();
    }
    if (display_ == nullptr) {
        return;
    }
    ++display_->palette_gen;
    if (display_->front_screen == rec.addr) {
        display_->palette_dirty = true;
    }
}

bool Intuition::screen_pen_rgb(ScreenRecord& rec, u32* pen_rgb) {
    if (machine_ == nullptr || graphics_ == nullptr) {
        return false;
    }
    const u32 info = screen_draw_info(rec.addr);
    if (info == 0) {
        return false;
    }
    Bus b(*machine_);
    const u32 pens = b.r32(info + kDriPens);
    if (!b.ok() || pens == 0) {
        return false;
    }
    for (u32 i = 0; i < kDriPenCount; ++i) {
        // A pen the ColorMap does not have keeps the colour of the default
        // pen in its place.
        u32 pen = b.r16(pens + i * 2);
        u8 red = 0;
        u8 green = 0;
        u8 blue = 0;
        if (!b.ok()) {
            return false;
        }
        if (!graphics_->color_of(rec.colormap, pen, red, green, blue)) {
            pen = kDefaultDriPens[i];
            if (!graphics_->color_of(rec.colormap, pen, red, green, blue)) {
                continue;
            }
        }
        pen_rgb[i] = (static_cast<u32>(red) << 16) | (static_cast<u32>(green) << 8) | blue;
    }
    return true;
}

void Intuition::write_chrome_palette(ScreenRecord& rec, const u32* palette) {
    if (machine_ == nullptr || graphics_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    // A pen shared by several chrome pens has the colour of the one it takes
    // its colour from.
    for (u32 chrome_pen = chrome::kDerivedBase; chrome_pen < chrome::kTopPenBase;
         ++chrome_pen) {
        const u32 pen = chrome::physical_pen(static_cast<u8>(chrome_pen), rec.depth);
        if (chrome::logical_pen(pen, rec.depth) == chrome_pen) {
            write_colormap_rgb(rec, pen, palette[chrome_pen - chrome::kDerivedBase]);
        }
    }
    write_top_pens(b, rec.depth, rec.colors, rec.low_colors, palette_prefs_set_);
    for (u32 i = 0; i < chrome::kDerivedCount; ++i) {
        rec.chrome_written[i] = palette[i];
    }
    rec.chrome_owned = true;
    if (rec.surface.deep) {
        graphics_->palettes_changed();
    }
    if (display_ != nullptr) {
        ++display_->palette_gen;
        if (display_->front_screen == rec.addr) {
            display_->palette_dirty = true;
        }
    }
}

void Intuition::write_theme_palette(ScreenRecord& rec, chrome::Theme theme) {
    u32 palette[chrome::kDerivedCount]{};
    chrome::theme_palette(theme, nullptr, palette);
    write_chrome_palette(rec, palette);
}

void Intuition::update_chrome_palette(u32 screen) {
    ScreenRecord* rec = find_screen_record(screen);
    if (rec == nullptr || chrome::style_for_depth(rec->depth) != chrome::Style::Modern ||
        machine_ == nullptr || graphics_ == nullptr) {
        return;
    }
    u32 pen_rgb[kDriPenCount]{};
    if (!screen_pen_rgb(*rec, pen_rgb)) {
        return;
    }
    u32 palette[chrome::kDerivedCount]{};
    chrome::theme_palette(chrome::theme(), pen_rgb, palette);
    for (u32 i = 0; i < chrome::kDrawInfoPens; ++i) {
        rec->chrome_basis[i] = pen_rgb[i];
    }
    write_chrome_palette(*rec, palette);
    flush_palette();
}

}
