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

#include "gfx_rig.hpp"
#include "libs/input_device/input_device.hpp"
#include "libs/sombrero/reaction/reaction.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

// The ReAction classes over the graphics rig, for their tests: objects are
// made with tags whose strings and lists the rig keeps in guest memory, a
// window holds a group as a program without window.class does it, and the
// pointer presses what lies at a place of the window.

namespace reaction_test {

using namespace hombre;
using namespace hombre::ndk;
using namespace hombre::reaction;
using gfx_test::Base;
using hombre::m68k::ExitReason;
using gfx_test::GfxRig;
using gfx_test::kData;

struct Tag {
    u32 tag;
    u32 data;
};
using TagList = std::vector<Tag>;

class ReactionRig {
public:
    GfxRig r;
    Reaction classes;
    u32 screen = 0;
    u32 window = 0;
    u32 button_class = 0;
    std::vector<u32> gone;
    // Run when a watched object is disposed of, before its class does it.
    std::function<void(u32)> on_dispose;

    static u32 watch(void* ctx, u32 cl, u32 object, u32 msg) {
        ReactionRig& rig = *static_cast<ReactionRig*>(ctx);
        if (rig.r.get32(msg) == OM_DISPOSE) {
            CHECK(!rig.is_gone(object));
            rig.gone.push_back(object);
            if (rig.on_dispose) {
                rig.on_dispose(object);
            }
        }
        return rig.boopsi().call_super(cl, object, msg);
    }

    explicit ReactionRig(u32 depth = 8) {
        CHECK(classes.init(r.machine, r.exec, r.intuition, r.graphics));
        for (const char* name :
             {"images/bevel.image", "images/label.image", "gadgets/space.gadget",
              "gadgets/button.gadget", "gadgets/layout.gadget", "gadgets/clicktab.gadget",
              "window.class"}) {
            CHECK(r.exec.open_library(name, 0) != 0);
        }
        r.put16(kData + ns_Width, 640);
        r.put16(kData + ns_Height, 400);
        r.put16(kData + ns_Depth, depth);
        r.put8(kData + ns_BlockPen, 1);
        r.put16(kData + ns_Type, CUSTOMSCREEN);
        r.cpu().a[0] = kData;
        screen = r.result(Base::Intuition, intuition_lvo::OpenScreen);
        CHECK(screen != 0);
        r.intuition.set_default_screen(screen);
    }

    u32 guest(u32 bytes) {
        const u32 at = r.exec.alloc_mem(bytes, MEMF_PUBLIC | MEMF_CLEAR);
        CHECK(at != 0);
        return at;
    }
    u32 str(const char* text) {
        return r.str(guest(static_cast<u32>(std::strlen(text)) + 1), text);
    }
    u32 list(const TagList& tags) {
        const u32 at = guest(static_cast<u32>(tags.size() + 1) * 8);
        u32 to = at;
        for (const Tag& tag : tags) {
            r.put32(to, tag.tag);
            r.put32(to + 4, tag.data);
            to += 8;
        }
        return at;
    }
    Boopsi& boopsi() { return r.intuition.boopsi(); }
    u32 make(u32 cl, const TagList& tags) {
        const u32 object = boopsi().new_object(cl, 0, list(tags));
        CHECK(object != 0);
        return object;
    }
    u32 group(u32 orientation, TagList tags) {
        tags.insert(tags.begin(), Tag{LAYOUT_Orientation, orientation});
        return make(classes.layout.LAYOUT_GetClass(), tags);
    }
    u32 row(const TagList& tags) { return group(LORIENT_HORIZ, tags); }
    u32 column(const TagList& tags) { return group(LORIENT_VERT, tags); }
    u32 pages(const TagList& tags) { return make(classes.layout.PAGE_GetClass(), tags); }
    u32 button(const char* text, u32 id, TagList tags = {}) {
        tags.insert(tags.begin(), {{GA_Text, str(text)}, {GA_ID, id}, {GA_RelVerify, 1}});
        if (button_class == 0) {
            button_class = watched(classes.button.BUTTON_GetClass(), "watchedbutton");
        }
        const u32 object = make(button_class, tags);
        std::erase(gone, object);
        return object;
    }
    // A class made from super whose objects is_gone tells of.
    u32 watched(u32 super, const char* name) {
        return boopsi().make_native_class(name, super, 0, watch, this);
    }
    // Whether the object of a watched class was disposed of.
    bool is_gone(u32 object) const {
        return std::find(gone.begin(), gone.end(), object) != gone.end();
    }
    u32 label(const char* text, TagList tags = {}) {
        tags.push_back({LABEL_Text, str(text)});
        return make(classes.label.LABEL_GetClass(), tags);
    }
    u32 bevel(const TagList& tags) { return make(classes.bevel.BEVEL_GetClass(), tags); }
    u32 space(const TagList& tags) { return make(classes.space.SPACE_GetClass(), tags); }

    u32 set(u32 object, const TagList& tags, u32 info = 0) {
        return boopsi().set_attrs(object, list(tags), info);
    }
    u32 get(u32 object, u32 attr) {
        const u32 storage = guest(4);
        r.put32(storage, 0xDEADBEEF);
        const bool known = boopsi().get_attr(attr, object, storage) != 0;
        const u32 value = r.get32(storage);
        r.exec.free_mem(storage, 4);
        return known ? value : 0xDEADBEEF;
    }
    u32 send(u32 object, std::initializer_list<u32> longs) {
        return boopsi().send(boopsi().class_of(object), object, longs.begin(),
                             static_cast<u32>(longs.size()));
    }
    i32 left(u32 object) { return static_cast<i32>(get(object, GA_Left)); }
    i32 top(u32 object) { return static_cast<i32>(get(object, GA_Top)); }
    i32 width(u32 object) { return static_cast<i32>(get(object, GA_Width)); }
    i32 height(u32 object) { return static_cast<i32>(get(object, GA_Height)); }

    u32 open_window(i32 width, i32 height, u32 idcmp, u32 flags = 0) {
        const u32 nw = kData + 0x100;
        r.put16(nw + nw_LeftEdge, 20);
        r.put16(nw + nw_TopEdge, 20);
        r.put16(nw + nw_Width, static_cast<u32>(width));
        r.put16(nw + nw_Height, static_cast<u32>(height));
        r.put8(nw + nw_DetailPen, 0);
        r.put8(nw + nw_BlockPen, 1);
        r.put32(nw + nw_IDCMPFlags, idcmp);
        r.put32(nw + nw_Flags, WFLG_ACTIVATE | flags);
        r.cpu().a[0] = nw;
        window = r.result(Base::Intuition, intuition_lvo::OpenWindow);
        CHECK(window != 0);
        CHECK(r.intuition.window_limits(window, 40, 30, 600, 380));
        return window;
    }
    // Puts the group into the window, inside its borders and with its size.
    void attach(u32 root) {
        const u32 l = r.get8(window + wd_BorderLeft);
        const u32 t = r.get8(window + wd_BorderTop);
        const u32 w = l + r.get8(window + wd_BorderRight);
        const u32 h = t + r.get8(window + wd_BorderBottom);
        set(root, {{GA_Left, l},
                   {GA_Top, t},
                   {GA_RelWidth, 0u - w},
                   {GA_RelHeight, 0u - h},
                   {GA_RelVerify, 1}});
        CHECK(r.intuition.add_glist(window, root, -1, 1) != 0xFFFFFFFF);
        CHECK(classes.layout.RethinkLayout(root, window, 0, 1));
    }

    // The pointer over a place of the window; the button goes down and up.
    void pointer(i32 x, i32 y, bool down, bool pressed, bool released) {
        const i32 wx = static_cast<__INT16_TYPE__>(r.get16(window + wd_LeftEdge));
        const i32 wy = static_cast<__INT16_TYPE__>(r.get16(window + wd_TopEdge));
        r.intuition.pointer_event(wx + x, wy + y, down ? 1 : 0, pressed ? 1 : 0, released ? 1 : 0,
                                  true);
    }
    void press(i32 x, i32 y) {
        pointer(x, y, false, false, false);
        pointer(x, y, true, true, false);
    }
    void release(i32 x, i32 y) { pointer(x, y, false, false, true); }
    void middle(u32 object, i32& x, i32& y) {
        x = left(object) + width(object) / 2;
        y = top(object) + height(object) / 2;
    }
    void click(u32 object) {
        i32 x = 0;
        i32 y = 0;
        middle(object, x, y);
        press(x, y);
        release(x, y);
    }
    void key(u16 code, u16 qualifier = 0) { r.intuition.raw_key(code, qualifier); }

    // The window's next message, replied: its class, its code and what the
    // IAddress names.
    struct Message {
        u32 cls = 0;
        u32 code = 0;
        u32 address = 0;
        u32 id = 0;  // of the gadget, for a gadget's message
        TagList tags;  // for an IDCMP_IDCMPUPDATE
        u32 tag(u32 which) const {
            for (const Tag& t : tags) {
                if (t.tag == which) {
                    return t.data;
                }
            }
            return 0xDEADBEEF;
        }
    };
    Message next() {
        Message m;
        const u32 msg = r.exec.get_message(r.get32(window + wd_UserPort));
        if (msg == 0) {
            return m;
        }
        m.cls = r.get32(msg + im_Class);
        m.code = r.get16(msg + im_Code);
        m.address = r.get32(msg + im_IAddress);
        if (m.cls == IDCMP_GADGETUP || m.cls == IDCMP_GADGETDOWN) {
            m.id = r.get16(m.address + gg_GadgetID);
        }
        for (u32 at = m.address; m.cls == IDCMP_IDCMPUPDATE && r.get32(at) != 0; at += 8) {
            m.tags.push_back({r.get32(at), r.get32(at + 4)});
        }
        r.exec.reply_message(msg);
        return m;
    }

    u32 pixel(i32 x, i32 y) {
        r.cpu().a[1] = r.get32(window + wd_RPort);
        r.cpu().d[0] = static_cast<u32>(x);
        r.cpu().d[1] = static_cast<u32>(y);
        return r.result(Base::Graphics, graphics_lvo::ReadPixel);
    }
    // The window's pixels, read from the planes it draws in.
    std::vector<u8> picture() {
        const u32 bitmap = r.get32(r.get32(window + wd_RPort) + rp_BitMap);
        const u32 row = r.get16(bitmap + bm_BytesPerRow);
        const u32 depth = r.get8(bitmap + bm_Depth);
        const u32 w = r.get16(window + wd_Width);
        const u32 h = r.get16(window + wd_Height);
        std::vector<u8> pixels(usize{w} * h);
        for (u32 plane = 0; plane < depth; ++plane) {
            const u8* bits = r.host(r.get32(bitmap + bm_Planes + plane * 4));
            for (u32 y = 0; y < h; ++y) {
                for (u32 x = 0; x < w; ++x) {
                    const u32 bit = bits[y * row + x / 8] >> (7 - x % 8) & 1;
                    pixels[y * w + x] |= static_cast<u8>(bit << plane);
                }
            }
        }
        return pixels;
    }
    // The colours of the screen's pens, as three bytes each.
    std::vector<std::array<u8, 3>> colours() {
        const u32 count = 1u << r.get8(r.get32(r.get32(window + wd_RPort) + rp_BitMap) + bm_Depth);
        const u32 table = guest(count * 12);
        r.cpu().a[0] = r.get32(screen + sc_ViewPort + vp_ColorMap);
        r.cpu().a[1] = table;
        r.cpu().d[0] = 0;
        r.cpu().d[1] = count;
        CHECK_EQ(r.call(Base::Graphics, graphics_lvo::GetRGB32), ExitReason::Halt);
        std::vector<std::array<u8, 3>> rgb(count);
        for (u32 pen = 0; pen < count; ++pen) {
            for (u32 part = 0; part < 3; ++part) {
                rgb[pen][part] = static_cast<u8>(r.get8(table + pen * 12 + part * 4));
            }
        }
        r.exec.free_mem(table, count * 12);
        return rgb;
    }
    // The window as a picture file in the directory HOMBRE_PICTURES names,
    // to be looked at; nothing without it.
    void save(const char* name) {
        const char* dir = std::getenv("HOMBRE_PICTURES");
        if (dir == nullptr) {
            return;
        }
        const auto rgb = colours();
        const u32 w = r.get16(window + wd_Width);
        const u32 h = r.get16(window + wd_Height);
        std::FILE* f = std::fopen((std::string(dir) + "/" + name + ".ppm").c_str(), "wb");
        if (f == nullptr) {
            return;
        }
        std::fprintf(f, "P6 %u %u 255\n", w, h);
        for (const u8 pen : picture()) {
            std::fwrite(rgb[pen].data(), 1, 3, f);
        }
        std::fclose(f);
    }
};

}
