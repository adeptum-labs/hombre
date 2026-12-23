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

// The colours of the screen's chrome pens now, each in its chrome pen's
// place; false when the ColorMap cannot be read. A pen several chrome pens
// share counts once, for the one it takes its colour from.
bool read_chrome_pens(Graphics& graphics, u32 colormap, u32 depth, u32* out) {
    for (u32 chrome_pen = chrome::kDerivedBase; chrome_pen < chrome::kTopPenBase;
         ++chrome_pen) {
        const u32 pen = chrome::physical_pen(static_cast<u8>(chrome_pen), depth);
        if (chrome::logical_pen(pen, depth) != chrome_pen) {
            out[chrome_pen - chrome::kDerivedBase] = 0;
            continue;
        }
        u8 red = 0;
        u8 green = 0;
        u8 blue = 0;
        if (!graphics.color_of(colormap, pen, red, green, blue)) {
            return false;
        }
        out[chrome_pen - chrome::kDerivedBase] =
            (static_cast<u32>(red) << 16) | (static_cast<u32>(green) << 8) | blue;
    }
    return true;
}

}

void Intuition::record_chrome_pens(ScreenRecord& rec) {
    if (rec.depth < 5 || rec.colors == 0 || graphics_ == nullptr) {
        return;
    }
    u32 now[chrome::kDerivedCount]{};
    if (!read_chrome_pens(*graphics_, rec.colormap, rec.depth, now)) {
        return;
    }
    for (u32 i = 0; i < chrome::kDerivedCount; ++i) {
        const u32 chrome_pen = chrome::kDerivedBase + i;
        const u32 pen = chrome::physical_pen(static_cast<u8>(chrome_pen), rec.depth);
        if (chrome::logical_pen(pen, rec.depth) == chrome_pen) {
            rec.chrome_written[i] = now[i];
        }
    }
}

chrome::Skin Intuition::gadget_skin(u32 rp) {
    if (machine_ == nullptr || rp == 0) {
        return chrome::Skin::Classic;
    }
    Bus b(*machine_);
    const chrome::Skin skin = chrome::skin_for_depth(chrome::rastport_depth(b, rp));
    if (skin != chrome::Skin::OS4 && skin != chrome::Skin::Elementary) {
        return skin;
    }
    return gadget_chrome_owned(rp) ? skin : chrome::Skin::Classic;
}

bool Intuition::gadget_chrome_owned(u32 rp) {
    if (machine_ == nullptr || rp == 0) {
        return false;
    }
    Bus b(*machine_);
    const u32 bitmap = b.r32(rp + ndk::rp_BitMap);
    if (!b.ok() || bitmap == 0) {
        return false;
    }
    u32 screen = 0;
    for (const WindowRecord& wrec : window_records_) {
        if (wrec.bitmap == bitmap) {
            screen = wrec.screen;
            break;
        }
    }
    const ScreenRecord* srec = nullptr;
    if (screen != 0) {
        srec = find_screen_record(screen);
    } else {
        for (const ScreenRecord& rec : screen_records_) {
            if (rec.addr + ndk::sc_BitMap == bitmap || rec.shown == bitmap ||
                rec.backdrop_bitmap == bitmap) {
                srec = &rec;
                break;
            }
        }
    }
    return srec != nullptr && srec->chrome_owned;
}

void Intuition::set_pen_watch(void (*watch)(void* ctx, const u32* pen_rgb), void* ctx) {
    pen_watch_ = watch;
    pen_watch_ctx_ = ctx;
    pen_rgb_published_ = false;
}

void Intuition::publish_pens() {
    if (pen_watch_ == nullptr || machine_ == nullptr) {
        return;
    }
    const u32 screen = default_screen_ != 0 ? default_screen_ : front_;
    ScreenRecord* rec = screen != 0 ? find_screen_record(screen) : nullptr;
    if (rec == nullptr) {
        return;
    }
    u32 pen_rgb[chrome::kDrawInfoPens]{};
    if (!screen_pen_rgb(*rec, pen_rgb)) {
        return;
    }
    if (pen_rgb_published_ &&
        std::equal(std::begin(pen_rgb), std::end(pen_rgb), std::begin(published_pen_rgb_))) {
        return;
    }
    for (u32 i = 0; i < chrome::kDrawInfoPens; ++i) {
        published_pen_rgb_[i] = pen_rgb[i];
    }
    pen_rgb_published_ = true;
    pen_watch_(pen_watch_ctx_, published_pen_rgb_);
}

// The input task makes the change, where it may wait for every lock it
// takes: the one asking may be a poll that interrupted a program in the
// middle of its drawing. Every pick is queued, one back to the theme in use
// too, as a pick queued before it may not have been made yet.
void Intuition::set_theme(chrome::Theme theme) {
    Change change{Change::Kind::Retheme, 0};
    change.theme = static_cast<u8>(theme);
    ask_later(change);
}

void Intuition::refresh_screen_gadgets(u32 screen) {
    const ScreenRecord* srec = find_screen_record(screen);
    if (srec == nullptr || machine_ == nullptr) {
        return;
    }
    std::vector<u32> windows;
    u32 window = srec->first_window;
    for (u32 step = 0; step <= window_records_.size() && window != 0; ++step) {
        windows.push_back(window);
        const WindowRecord* wrec = find_window_record(window);
        if (wrec == nullptr) {
            break;
        }
        window = wrec->next_window;
    }
    Bus b(*machine_);
    for (const u32 id : windows) {
        if (!window_open(id)) {
            continue;
        }
        if (const Requester* req = find_requester(id)) {
            paint_requester_body(*req);
        }
        const u32 first = b.r32(id + ndk::wd_FirstGadget);
        if (b.ok() && first != 0) {
            draw_gadget_list(b, id, first, kAllGadgets);
        }
        // The window's requesters lie over its gadgets, the oldest lowest;
        // each is drawn again whole, its gadgets with it.
        std::vector<Block> requests;
        for (const Block& block : blocks_) {
            if (block.window == id) {
                requests.push_back(block);
            }
        }
        for (const Block& block : requests) {
            if (window_open(id) && block.box.x1 >= block.box.x0 &&
                block.box.y1 >= block.box.y0) {
                draw_requester(b, block);
            }
        }
    }
}

void Intuition::retheme_now(chrome::Theme theme) {
    const chrome::Theme old = chrome::theme();
    if (old == theme || machine_ == nullptr || graphics_ == nullptr) {
        return;
    }
    struct ScreenState {
        u32 addr;
        bool owned;
    };
    std::vector<ScreenState> screens;
    screens.reserve(screen_records_.size());
    for (ScreenRecord& srec : screen_records_) {
        if (srec.addr == 0) {
            continue;
        }
        screens.push_back(ScreenState{srec.addr, srec.chrome_owned});
    }
    chrome::set_theme(theme);
    begin_batch();
    for (const ScreenState& state : screens) {
        if (!state.owned) {
            continue;
        }
        ScreenRecord* rec = find_screen_record(state.addr);
        if (rec == nullptr) {
            continue;
        }
        if (default_candidate(rec->addr)) {
            update_chrome_palette(rec->addr);
        } else {
            write_theme_palette(*rec, theme);
        }
    }
    if (workbench_retheme_ != nullptr) {
        workbench_retheme_(workbench_retheme_ctx_);
    }
    for (const ScreenState& state : screens) {
        const ScreenRecord* srec = find_screen_record(state.addr);
        if (srec == nullptr || srec->depth == 0 ||
            !chrome::chrome_differs(old, theme, srec->depth)) {
            continue;
        }
        const u32 screen = state.addr;
        std::vector<u32> windows;
        u32 window = srec->first_window;
        for (u32 step = 0; step <= window_records_.size() && window != 0; ++step) {
            windows.push_back(window);
            const WindowRecord* wrec = find_window_record(window);
            if (wrec == nullptr) {
                break;
            }
            window = wrec->next_window;
        }
        if (!srec->quiet) {
            redraw_screen_bar(screen);
        }
        for (const u32 id : windows) {
            if (window_open(id)) {
                refresh_window_frame_now(id);
            }
        }
        refresh_screen_gadgets(screen);
        const ScreenRecord* after = find_screen_record(screen);
        if (after != nullptr) {
            compose(screen, Rect{0, 0, static_cast<i32>(after->width) - 1,
                                 static_cast<i32>(after->height) - 1});
        }
    }
    end_batch();
    publish_pens();
}

void Intuition::palette_moved_now(u32 screen) {
    ScreenRecord* rec = find_screen_record(screen);
    if (rec != nullptr && rec->depth >= 5) {
        bool taken = false;
        if (rec->chrome_owned && rec->colors != 0 && graphics_ != nullptr) {
            for (u32 i = 0; i < chrome::kDerivedCount && !taken; ++i) {
                const u32 chrome_pen = chrome::kDerivedBase + i;
                const u32 pen = chrome::physical_pen(static_cast<u8>(chrome_pen), rec->depth);
                if (chrome::logical_pen(pen, rec->depth) != chrome_pen) {
                    continue;
                }
                u8 red = 0;
                u8 green = 0;
                u8 blue = 0;
                if (graphics_->color_of(rec->colormap, pen, red, green, blue)) {
                    const u32 colour = (static_cast<u32>(red) << 16) |
                                       (static_cast<u32>(green) << 8) | blue;
                    taken = colour != rec->chrome_written[i];
                }
            }
        }
        if (taken) {
            rec->chrome_owned = false;
            refresh_screen_gadgets(screen);
        }
        if (default_candidate(screen) && rec->chrome_owned) {
            u32 pen_rgb[chrome::kDrawInfoPens]{};
            rec = find_screen_record(screen);
            if (rec != nullptr && screen_pen_rgb(*rec, pen_rgb) &&
                !std::equal(std::begin(pen_rgb), std::end(pen_rgb),
                            std::begin(rec->chrome_basis))) {
                update_chrome_palette(screen);
            }
        }
    }
    publish_pens();
}

void Intuition::reset_screen(u32 screen) {
    ScreenRecord* rec = find_screen_record(screen);
    if (rec == nullptr || machine_ == nullptr || graphics_ == nullptr) {
        return;
    }
    const u32 background = background_pen(screen);
    Bus b(*machine_);
    const i32 right = static_cast<i32>(rec->width) - 1;
    const i32 bottom = static_cast<i32>(rec->height) - 1;
    begin_batch();
    graphics_->set_pens(rec->backdrop_rp, background, background, ndk::JAM2);
    graphics_->rect_fill(rec->backdrop_rp, 0, 0, right, bottom);
    if (!rec->quiet) {
        chrome::draw_screen_bar(*graphics_, b, rec->backdrop_rp, rec->width, rec->title,
                                screen_pens(b, rec->draw_info, pen_prefs_for(rec->depth)),
                                rec->metrics, screen_depth_held(screen));
    }
    compose(screen, Rect{0, 0, right, bottom});
    end_batch();
}

void Intuition::redraw_workbench_screen_now(u32 screen) {
    ScreenRecord* rec = find_screen_record(screen);
    if (rec == nullptr || screen != default_screen_ || machine_ == nullptr ||
        graphics_ == nullptr) {
        return;
    }
    // What a program wrote into the screen bitmap while it had the display
    // is no window's or backdrop's drawing: it is dropped rather than
    // adopted, so that compose replaces it with what their owners drew.
    rec->composed.clear();
    reset_screen(screen);
    rec = find_screen_record(screen);
    if (rec == nullptr) {
        return;
    }
    std::vector<u32> windows;
    for (u32 window = rec->first_window;
         window != 0 && windows.size() <= window_records_.size();) {
        const WindowRecord* wrec = find_window_record(window);
        if (wrec == nullptr) {
            break;
        }
        windows.push_back(window);
        window = wrec->next_window;
    }
    begin_batch();
    Bus b(*machine_);
    for (const u32 window : windows) {
        if (!window_open(window)) {
            continue;
        }
        // The Workbench paints inside its windows' borders only: what a
        // window held from its opening is cleared first.
        const WindowRecord* held = find_window_record(window);
        if (held != nullptr && (held->flags & ndk::WFLG_WBENCHWINDOW) != 0) {
            graphics_->set_pens(held->rp, 0, 0, ndk::JAM2);
            graphics_->rect_fill(held->rp, 0, 0, held->width - 1, held->height - 1);
        }
        refresh_window_frame_now(window);
        const WindowRecord* wrec = find_window_record(window);
        if (wrec == nullptr || wrec->screen != screen) {
            continue;
        }
        const u32 first = b.r32(window + ndk::wd_FirstGadget);
        if (b.ok() && first != 0) {
            draw_gadget_list(b, window, first, kAllGadgets);
        }
    }
    if (workbench_redraw_ != nullptr) {
        workbench_redraw_(workbench_redraw_ctx_, screen);
    }
    if (screen_redraw_ != nullptr) {
        screen_redraw_(screen_redraw_ctx_, screen);
    }
    for (const u32 window : windows) {
        const WindowRecord* wrec = find_window_record(window);
        if (wrec == nullptr || wrec->screen != screen || wrec->closing ||
            (wrec->flags & ndk::WFLG_REFRESHBITS) != ndk::WFLG_SIMPLE_REFRESH) {
            continue;
        }
        post_intuimessage(window, ndk::IDCMP_REFRESHWINDOW, 0);
    }
    end_batch();
    LogLine().text("intuition: Workbench screen redrawn").send();
}

}
