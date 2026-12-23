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

#include "workbench_internal.hpp"

#include "../chrome_theme.hpp"
#include "toolbar_icons.hpp"

namespace hombre {

using namespace workbench_detail;
using namespace workbench_list;

static_assert(chrome::toolbar_icons::kIconCount == workbench_list::kButtons &&
              chrome::toolbar_icons::kSide ==
                  static_cast<u32>(workbench_list::kIconSide));

// The images of the six toolbar buttons, plain and pressed, which the
// drawer windows showing a toolbar share. They stay as long as the library,
// with room for the deepest screen, and take the look of the screen's
// depth, theme and pens each time a window gets them.
bool Workbench::build_toolbar_images() {
    const u32 data_bytes = kToolbarPlaneBytes * kMaxToolbarDepth;
    const u32 block_bytes = kToolbarImages * (Image_SIZEOF + data_bytes);
    const u32 block = exec_->alloc_mem(block_bytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (block == 0) {
        return false;
    }
    toolbar_images_ = block;
    toolbar_depth_ = 0;
    return true;
}

u32 Workbench::toolbar_image(u32 button, bool pressed) const {
    return toolbar_images_ + (button * 2 + (pressed ? 1u : 0u)) * Image_SIZEOF;
}

// Paints the toolbar images for the screen as it is now, unless they
// already show its depth, theme and pens. A screen mode change closes every
// window first, so no window shows the images while they change.
void Workbench::paint_toolbar_images() {
    Bus b(*machine_);
    const u32 draw_info = intuition_->screen_draw_info(screen_);
    u32 depth = draw_info != 0 ? b.r16(draw_info + dri_Depth) : 2;
    if (depth == 0 || !b.ok()) {
        depth = 2;
    }
    depth = depth > kMaxToolbarDepth ? kMaxToolbarDepth : depth;
    chrome::DrawInfoPens drawinfo;
    sysimage::read_pens(b, draw_info, drawinfo.pen);
    const chrome::Skin skin = chrome::skin_for_depth(depth);
    const chrome::Theme theme = chrome::theme();
    bool same = depth == toolbar_depth_ && skin == toolbar_skin_ && theme == toolbar_theme_;
    for (u32 i = 0; same && i < sysimage::kPenCount; ++i) {
        same = drawinfo.pen[i] == toolbar_pens_.pen[i];
    }
    if (same) {
        return;
    }
    const u32 (*icons)[chrome::toolbar_icons::kSide * chrome::toolbar_icons::kSide] = nullptr;
    for (u32 i = 0; i < chrome::toolbar_icons::kSetCount; ++i) {
        if (chrome::toolbar_icons::kSets[i].skin == skin) {
            icons = chrome::toolbar_icons::kSets[i].icons;
            break;
        }
    }
    // The screen's pens, to draw the icons' colours in the nearest of them.
    const u32 colormap = b.r32(screen_ + ndk::sc_ViewPort + ndk::vp_ColorMap);
    u8 rgb[256][3]{};
    u32 pen_count = 0;
    for (; pen_count < (1u << depth); ++pen_count) {
        if (!graphics_->color_of(colormap, pen_count, rgb[pen_count][0], rgb[pen_count][1],
                                 rgb[pen_count][2])) {
            break;
        }
    }
    struct Mapped {
        u32 colour;
        u8 pen;
    };
    Mapped mapped[32]{};
    u32 mapped_count = 0;
    const auto nearest = [&](u32 colour) {
        for (u32 i = 0; i < mapped_count; ++i) {
            if (mapped[i].colour == colour) {
                return static_cast<u32>(mapped[i].pen);
            }
        }
        const u32 red = (colour >> 16) & 0xFF;
        const u32 green = (colour >> 8) & 0xFF;
        const u32 blue = colour & 0xFF;
        u32 best = 0;
        u32 best_distance = 0xFFFFFFFFu;
        for (u32 pen = 0; pen < pen_count; ++pen) {
            const i32 dr = static_cast<i32>(red) - rgb[pen][0];
            const i32 dg = static_cast<i32>(green) - rgb[pen][1];
            const i32 db = static_cast<i32>(blue) - rgb[pen][2];
            const u32 distance = static_cast<u32>(dr * dr + dg * dg + db * db);
            if (distance < best_distance) {
                best_distance = distance;
                best = pen;
            }
        }
        if (mapped_count < 32) {
            mapped[mapped_count++] = Mapped{colour, static_cast<u8>(best)};
        }
        return best;
    };
    const u32 data_bytes = kToolbarPlaneBytes * kMaxToolbarDepth;
    const u32 data_at = toolbar_images_ + kToolbarImages * Image_SIZEOF;
    u8 pens[kButtonSide * kButtonSide];
    for (u32 i = 0; i < kToolbarImages; ++i) {
        const u32 button = i / 2;
        const bool pressed = (i & 1) != 0;
        chrome::paint_toolbar_button(pens, kButtonSide, kButtonSide, pressed, skin, depth,
                                     drawinfo);
        if (icons != nullptr) {
            const u32* icon = icons[button];
            const i32 p = pressed ? 1 : 0;
            for (i32 y = 0; y < kIconSide; ++y) {
                for (i32 x = 0; x < kIconSide; ++x) {
                    const u32 argb = icon[y * kIconSide + x];
                    if ((argb >> 24) < 128) {
                        continue;
                    }
                    pens[(kIconInset + p + y) * kButtonSide + kIconInset + p + x] =
                        static_cast<u8>(nearest(argb & 0xFFFFFF));
                }
            }
        }
        const u32 image = toolbar_image(button, pressed);
        const u32 data = data_at + i * data_bytes;
        b.w16(image + im_Width, static_cast<u32>(kButtonSide));
        b.w16(image + im_Height, static_cast<u32>(kButtonSide));
        b.w16(image + im_Depth, depth);
        b.w32(image + im_ImageData, data);
        b.w8(image + im_PlanePick, (1u << depth) - 1);
        for (u32 plane = 0; plane < depth; ++plane) {
            for (i32 y = 0; y < kButtonSide; ++y) {
                u32 bits = 0;
                for (i32 x = 0; x < kButtonSide; ++x) {
                    if ((pens[y * kButtonSide + x] & (1u << plane)) != 0) {
                        bits |= 0x80000000u >> x;
                    }
                }
                b.w32(data + plane * kToolbarPlaneBytes + static_cast<u32>(y) * kToolbarRowBytes,
                      bits);
            }
        }
    }
    if (b.ok()) {
        toolbar_depth_ = depth;
        toolbar_skin_ = skin;
        toolbar_theme_ = theme;
        toolbar_pens_ = drawinfo;
    }
}

// The six boolean gadgets of a drawer window's toolbar, in the order of
// kButtonNames, with the view's icon latched and the buttons that cannot
// act ghosted.
u32 Workbench::make_toolbar(bool has_parent, u8 view, i32 bar_height) {
    const u32 block = exec_->alloc_mem(kToolbarBlockBytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (block == 0) {
        return 0;
    }
    Bus b(*machine_);
    const bool list = workbench_list::is_list(view);
    for (u32 i = 0; i < kButtons; ++i) {
        const u32 gadget = block + i * ndk::Gadget_SIZEOF;
        const bool last = i + 1 == kButtons;
        b.w32(gadget + ndk::gg_NextGadget, last ? 0 : gadget + ndk::Gadget_SIZEOF);
        b.w16(gadget + ndk::gg_LeftEdge, static_cast<u32>(kButtonLeft[i]));
        b.w16(gadget + ndk::gg_TopEdge, static_cast<u32>(toolbar_top(bar_height)));
        b.w16(gadget + ndk::gg_Width, static_cast<u32>(kButtonSide));
        b.w16(gadget + ndk::gg_Height, static_cast<u32>(kButtonSide));
        u32 flags = ndk::GFLG_GADGIMAGE | ndk::GFLG_GADGHIMAGE;
        if ((i == kParent && !has_parent) || i == kInformation || i == kDelete) {
            flags |= ndk::GFLG_DISABLED;
        }
        b.w16(gadget + ndk::gg_Flags, flags);
        b.w16(gadget + ndk::gg_Activation, ndk::GACT_RELVERIFY | ndk::GACT_TOPBORDER);
        b.w16(gadget + ndk::gg_GadgetType, ndk::GTYP_BOOLGADGET);
        b.w16(gadget + ndk::gg_GadgetID, kFirstButtonId + i);
        const bool latched = (i == kViewIcons && !list) || (i == kViewList && list);
        b.w32(gadget + ndk::gg_GadgetRender, toolbar_image(i, latched));
        b.w32(gadget + ndk::gg_SelectRender, toolbar_image(i, true));
    }
    if (!b.ok()) {
        exec_->free_mem(block, kToolbarBlockBytes);
        return 0;
    }
    return block;
}

u32 Workbench::toolbar_gadget(u32 window_id, u32 button) const {
    const DrawerWindow* window = find_window(window_id);
    if (window == nullptr || window->toolbar == 0 || button >= kButtons) {
        return 0;
    }
    return window->toolbar + button * ndk::Gadget_SIZEOF;
}

u32 Workbench::toolbar_button(u32 window_id, u32 address) const {
    const DrawerWindow* window = find_window(window_id);
    const u32 block = window != nullptr ? window->toolbar : 0;
    if (block == 0 || address < block) {
        return kNoButton;
    }
    const u32 offset = address - block;
    if (offset % ndk::Gadget_SIZEOF != 0 || offset / ndk::Gadget_SIZEOF >= kButtons) {
        return kNoButton;
    }
    return offset / ndk::Gadget_SIZEOF;
}

void Workbench::update_toolbar(u32 window_id) {
    const DrawerWindow* found = find_window(window_id);
    if (found == nullptr || found->toolbar == 0) {
        return;
    }
    const bool has_parent = !is_volume_root(found->path);
    const u32 allowed = icons_items_allowed(window_id);
    const bool list = workbench_list::is_list(found->view);
    for (u32 i = 0; i < kButtons; ++i) {
        // An OnGadget or an OffGadget may close the window.
        const DrawerWindow* window = find_window(window_id);
        if (window == nullptr || window->toolbar == 0) {
            return;
        }
        const u32 gadget = window->toolbar + i * ndk::Gadget_SIZEOF;
        Bus b(*machine_);
        const bool latched = (i == kViewIcons && !list) || (i == kViewList && list);
        const u32 image = toolbar_image(i, latched);
        const bool image_changed = b.r32(gadget + ndk::gg_GadgetRender) != image;
        if (image_changed) {
            b.w32(gadget + ndk::gg_GadgetRender, image);
        }
        const bool enabled =
            i == kParent        ? has_parent
            : i == kInformation ? (allowed & icons_bit(IconsItem::Information)) != 0
            : i == kDelete      ? (allowed & icons_bit(IconsItem::Delete)) != 0
                                : true;
        const bool want_disabled = !enabled;
        const bool disabled = (b.r16(gadget + ndk::gg_Flags) & ndk::GFLG_DISABLED) != 0;
        if (want_disabled != disabled) {
            if (want_disabled) {
                intuition_->off_gadget(gadget, window->window);
            } else {
                intuition_->on_gadget(gadget, window->window);
            }
        } else if (image_changed) {
            intuition_->refresh_glist(gadget, window->window, 1);
        }
    }
}

void Workbench::toolbar_pick(u32 window_id, u32 button) {
    if (button == kParent) {
        open_parent(window_id);
    } else if (button == kViewIcons) {
        set_view(window_id, kViewIcon);
    } else if (button == kViewList) {
        const DrawerWindow* window = find_window(window_id);
        if (window != nullptr && window->view == kViewIcon) {
            set_view(window_id, kViewName);
        }
    } else if (button == kNewDrawer) {
        ask_new_drawer(window_id);
    } else if (button == kInformation || button == kDelete) {
        const IconsItem item =
            button == kInformation ? IconsItem::Information : IconsItem::Delete;
        if ((icons_items_allowed(window_id) & icons_bit(item)) != 0) {
            const std::vector<u32> selected = selected_icons(window_id);
            if (button == kInformation) {
                information_icons(window_id, selected);
            } else {
                delete_icons(window_id, selected);
            }
        }
    }
    update_toolbar(window_id);
}

// Window > Toolbar: the drawer window's top border takes the strip's rows
// or gives them back, the toolbar's gadgets join the window's list or go,
// and the contents, the sliders and the gauge follow the new inner area.
void Workbench::set_toolbar(u32 window_id, bool on) {
    DrawerWindow* found = find_window(window_id);
    if (!desktop_open_ || found == nullptr || window_id == kRootWindow || found->gadgets == 0) {
        return;
    }
    DrawerWindow& w = *found;
    if ((w.toolbar != 0) == on) {
        sync_toolbar_item();
        return;
    }
    Bus b(*machine_);
    const i32 bar_height = static_cast<i32>(b.r8(screen_ + ndk::sc_BarHeight));
    u32 toolbar = 0;
    if (on) {
        const bool images = toolbar_images_ != 0 || build_toolbar_images();
        if (!images) {
            return;
        }
        paint_toolbar_images();
        toolbar = make_toolbar(!is_volume_root(w.path), w.view, bar_height);
        if (toolbar == 0) {
            return;
        }
    }
    // The vertical slider gives the strip its rows from its top.
    const i32 delta = on ? workbench_list::kToolbarRows : -workbench_list::kToolbarRows;
    b.w16(w.gadgets + ndk::gg_TopEdge, b.r16(w.gadgets + ndk::gg_TopEdge) + delta);
    b.w16(w.gadgets + ndk::gg_Height, b.r16(w.gadgets + ndk::gg_Height) - delta);
    const u32 window = w.window;
    if (on) {
        u32 last = b.r32(window + ndk::wd_FirstGadget);
        for (ListLoop loop; last != 0;) {
            const u32 next = b.r32(last + ndk::gg_NextGadget);
            if (!b.ok() || next == 0) {
                break;
            }
            if (loop.met(next)) {
                last = 0;
                break;
            }
            last = next;
        }
        if (b.ok() && last != 0) {
            b.w32(last + ndk::gg_NextGadget, toolbar);
        }
    } else {
        u32 prev = 0;
        u32 at = b.r32(window + ndk::wd_FirstGadget);
        for (ListLoop loop; at != 0 && at != w.toolbar && !loop.met(at);) {
            prev = at;
            at = b.r32(at + ndk::gg_NextGadget);
            if (!b.ok()) {
                break;
            }
        }
        if (b.ok() && at == w.toolbar && prev != 0) {
            b.w32(prev + ndk::gg_NextGadget, 0);
        }
    }
    b.w8(window + ndk::wd_BorderTop,
         static_cast<u32>(on ? workbench_list::toolbar_border_top(bar_height)
                             : bar_height + 1));
    intuition_->window_limits(
        window,
        on ? workbench_list::kToolbarMinWidth : static_cast<i32>(kMinDrawerWidth),
        on ? static_cast<i32>(kMinDrawerHeight + workbench_list::kToolbarRows)
           : static_cast<i32>(kMinDrawerHeight),
        0, 0);
    const u32 old_toolbar = w.toolbar;
    w.toolbar = toolbar;
    measure_window(w);
    layout_gauge(w);
    // A patch run by the gauge may have closed the window.
    if (find_window(window_id) == nullptr) {
        if (old_toolbar != 0) {
            exec_->free_mem(old_toolbar, kToolbarBlockBytes);
        }
        return;
    }
    lay_out(w);
    update_scroll(w);
    update_toolbar(window_id);
    draw_window(window_id);
    if (const DrawerWindow* shown = find_window(window_id); shown != nullptr) {
        intuition_->refresh_window_frame(shown->window);
        intuition_->refresh_glist(b.r32(shown->window + ndk::wd_FirstGadget), shown->window,
                                 -1);
    }
    if (old_toolbar != 0) {
        exec_->free_mem(old_toolbar, kToolbarBlockBytes);
    }
    sync_toolbar_item();
}

}
