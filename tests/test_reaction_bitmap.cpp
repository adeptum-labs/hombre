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

// bitmap.image: pictures from datatypes.library, here a stand-in that hands
// out the test's bitmaps, and bitmaps of the program's, in their states and
// sizes, on screens of pens and of true colour.

#include "failing_memory.hpp"
#include "reaction_rig.hpp"

using namespace reaction_test;

namespace {

constexpr u32 kIdcmp = IDCMP_GADGETUP | IDCMP_IDCMPUPDATE;
constexpr u32 kNowhere = 0xFFFFFF00;
constexpr u32 kPictureHeader = 0x80001000 + 201;
constexpr u32 kPictureDest = 0x80001000 + 215;
constexpr u32 kPictureAlpha = 0x80001000 + 256;
constexpr u32 kPictureMask = 0x80001000 + 258;
constexpr u32 kPictureScreen = 0x80001000 + 212;
constexpr u32 kPrecision = 0x84000000;
constexpr u32 kGroup = 0x80001000 + 31;
constexpr u32 kHandle = 0x80001000 + 102;
constexpr u32 kPictures = 0x70696374;  // "pict"
constexpr u32 kLayoutPicture = 0x602;

struct Picture {
    std::string name;
    u32 bitmap = 0;
    u32 width = 0;
    u32 height = 0;
    u32 mask = 0;
    bool alpha = false;
};

struct BitmapRig : ReactionRig {
    std::vector<Picture> files;
    std::vector<std::pair<u32, Picture>> open;  // the pictures' objects
    u32 picture_class = 0;
    u32 laid_out = 0;
    u32 screen_given = 0;
    u32 precision_given = 0;
    std::function<void()> on_load;

    static BitmapRig& of(void* ctx) { return *static_cast<BitmapRig*>(ctx); }

    static u32 picture_dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
        BitmapRig& s = of(ctx);
        const u32 method = s.r.get32(msg);
        s.laid_out += method == kLayoutPicture ? 1 : 0;
        for (const auto& [at, picture] : s.open) {
            if (method != OM_GET || at != object) {
                continue;
            }
            const u32 to = s.r.get32(msg + 8);
            switch (s.r.get32(msg + 4)) {
            case kPictureHeader: {
                const u32 header = s.guest(20);
                s.r.put16(header, picture.width);
                s.r.put16(header + 2, picture.height);
                s.r.put32(to, header);
                return 1;
            }
            case kPictureDest:
                s.r.put32(to, picture.bitmap);
                return 1;
            case kPictureMask:
                s.r.put32(to, picture.mask);
                return 1;
            case kPictureAlpha:
                s.r.put32(to, picture.alpha ? 1 : 0);
                return 1;
            default:
                return 0;
            }
        }
        return method == kLayoutPicture ? 1 : s.boopsi().call_super(cl, object, msg);
    }
    static void new_picture(void* ctx, m68k::Machine& m) {
        BitmapRig& s = of(ctx);
        const std::string name = reinterpret_cast<const char*>(s.r.host(m.cpu.d[0]));
        native::Bus b(m);
        s.screen_given = tags::data(b, kPictureScreen, m.cpu.a[0], 0);
        s.precision_given = tags::data(b, kPrecision, m.cpu.a[0], 0);
        // Pictures alone are wanted, and of a file, not of an open one.
        CHECK_EQ(tags::data(b, kGroup, m.cpu.a[0], 0), kPictures);
        CHECK_EQ(tags::data(b, kHandle, m.cpu.a[0], 0), 0u);
        if (s.on_load) {
            s.on_load();
        }
        u32 made = 0;
        for (const Picture& picture : s.files) {
            if (picture.name == name) {
                made = s.boopsi().new_object(s.picture_class, 0, 0);
                s.open.push_back({made, picture});
            }
        }
        native::set_result(m, made);
    }
    static void dispose_picture(void* ctx, m68k::Machine& m) {
        BitmapRig& s = of(ctx);
        const u32 object = m.cpu.a[0];
        CHECK_EQ(std::erase_if(s.open, [&](const auto& o) { return o.first == object; }), 1u);
        s.boopsi().dispose_object(object);
    }

    explicit BitmapRig(bool datatypes = true, u32 depth = 8) : ReactionRig(depth) {
        CHECK(r.exec.open_library("images/bitmap.image", 0) != 0);
        picture_class = boopsi().make_native_class(
            "standinpicture", boopsi().find_class_named("rootclass"), 0, picture_dispatch, this);
        static NativeVector fns[9] = {};
        fns[7] = NativeVector{new_picture, "NewDTObjectA"};
        fns[8] = NativeVector{dispose_picture, "DisposeDTObject"};
        if (datatypes) {
            CHECK(r.exec.make_native_library("datatypes.library", 40, fns, 9, this) != 0);
        }
    }
    u32 bitmap_class() { return classes.bitmap.BITMAP_GetClass(); }
    u32 try_image(const TagList& tags) {
        return boopsi().new_object(bitmap_class(), 0, list(tags));
    }
    i32 image_width(u32 image) { return r.get16(image + ig_Width); }
    i32 image_height(u32 image) { return r.get16(image + ig_Height); }

    // A bitmap of planes whose pixels are paint(x, y).
    u32 planar(u32 width, u32 height, const std::function<u32(u32, u32)>& paint) {
        const u32 bitmap = r.graphics.alloc_bitmap(width, height, 8, BMF_CLEAR, 0);
        CHECK(bitmap != 0);
        const u32 row = r.get16(bitmap + bm_BytesPerRow);
        for (u32 y = 0; y < height; ++y) {
            for (u32 x = 0; x < width; ++x) {
                for (u32 plane = 0; plane < 8; ++plane) {
                    if ((paint(x, y) >> plane & 1) != 0) {
                        const u32 at = r.get32(bitmap + bm_Planes + plane * 4) + y * row + x / 8;
                        r.put8(at, r.get8(at) | 0x80u >> x % 8);
                    }
                }
            }
        }
        return bitmap;
    }
    u32 mask(u32 width, u32 height, const std::function<bool(u32, u32)>& paint) {
        const u32 row = (width + 15) / 16 * 2;
        const u32 plane = guest(row * height);
        for (u32 y = 0; y < height; ++y) {
            for (u32 x = 0; x < width; ++x) {
                if (paint(x, y)) {
                    const u32 at = plane + y * row + x / 8;
                    r.put8(at, r.get8(at) | 0x80u >> x % 8);
                }
            }
        }
        return plane;
    }
    u32 deep(u32 width, u32 height, const std::function<u32(u32, u32)>& paint) {
        const u32 bitmap = r.graphics.alloc_deep_bitmap(width, height, PixFmt::Argb32);
        CHECK(bitmap != 0);
        const DeepBitmap d = *r.graphics.deep(bitmap);
        for (u32 y = 0; y < height; ++y) {
            for (u32 x = 0; x < width; ++x) {
                r.put32(d.pixels + y * d.bytes_per_row + x * 4, paint(x, y));
            }
        }
        return bitmap;
    }
    u32 rastport(u32 bitmap) {
        const u32 rp = guest(100);
        r.graphics.init_rastport(rp);
        r.put32(rp + rp_BitMap, bitmap);
        return rp;
    }
    u32 argb(u32 bitmap, u32 x, u32 y) {
        const DeepBitmap d = *r.graphics.deep(bitmap);
        return r.get32(d.pixels + y * d.bytes_per_row + x * 4) & 0xFFFFFF;
    }
    void draw(u32 image, i32 x, i32 y, u32 state = IDS_NORMAL) {
        r.intuition.draw_image_state(r.get32(window + wd_RPort), image, x, y, state, 0);
    }
};

u32 quarters(u32 x, u32 y) { return 4 + (x >= 8 ? 1 : 0) + (y >= 8 ? 2 : 0); }

void a_file_becomes_an_image() {
    BitmapRig s;
    s.open_window(200, 120, kIdcmp);
    s.files.push_back({"PROGDIR:Icon", s.planar(16, 16, quarters), 16, 16});
    const u32 name = s.str("PROGDIR:Icon");
    const u32 image = s.make(s.bitmap_class(),
                             {{BITMAP_SourceFile, name}, {BITMAP_Screen, s.screen}});
    CHECK_EQ(s.laid_out, 1u);
    CHECK_EQ(s.screen_given, s.screen);
    CHECK_EQ(s.precision_given, PRECISION_ICON);
    CHECK_EQ(s.image_width(image), 16);
    CHECK_EQ(s.image_height(image), 16);
    CHECK_EQ(s.get(image, BITMAP_Width), 16u);
    CHECK_EQ(s.get(image, BITMAP_SourceFile), name);
    CHECK_EQ(s.get(image, BITMAP_BitMap), s.files[0].bitmap);
    s.draw(image, 40, 40);
    CHECK_EQ(s.pixel(40, 40), 4u);
    CHECK_EQ(s.pixel(55, 40), 5u);
    CHECK_EQ(s.pixel(40, 55), 6u);
    CHECK_EQ(s.pixel(55, 55), 7u);
    CHECK(s.pixel(56, 55) != 7u);
    s.boopsi().dispose_object(image);
    CHECK(s.open.empty());
}

void what_cannot_be_read_is_no_image() {
    BitmapRig s;
    const u32 plain = s.planar(16, 16, quarters);
    s.files.push_back({"good", plain, 16, 16});
    s.files.push_back({"empty", plain, 0, 0});
    s.files.push_back({"nothing", 0, 16, 16});
    const u32 good = s.str("good");
    CHECK_EQ(s.try_image({{BITMAP_SourceFile, s.str("missing")}, {BITMAP_Screen, s.screen}}), 0u);
    CHECK_EQ(s.try_image({{BITMAP_SourceFile, s.str("empty")}, {BITMAP_Screen, s.screen}}), 0u);
    CHECK_EQ(s.try_image({{BITMAP_SourceFile, s.str("nothing")}, {BITMAP_Screen, s.screen}}), 0u);
    CHECK_EQ(s.try_image({{BITMAP_SourceFile, good}}), 0u);
    CHECK_EQ(s.try_image({}), 0u);
    CHECK_EQ(s.try_image({{BITMAP_BitMap, plain}}), 0u);
    CHECK_EQ(s.try_image({{BITMAP_BitMap, kNowhere}, {BITMAP_Width, 9}, {BITMAP_Height, 9}}), 0u);
    CHECK(s.open.empty());
    // Of the other states' pictures the missing ones are left out.
    const u32 image = s.try_image({{BITMAP_SelectSourceFile, s.str("missing")},
                                   {BITMAP_DisabledSourceFile, good},
                                   {BITMAP_SourceFile, good},
                                   {BITMAP_Screen, s.screen}});
    CHECK(image != 0);
    CHECK_EQ(s.get(image, BITMAP_SelectBitMap), 0u);
    CHECK_EQ(s.open.size(), 2u);
    s.boopsi().dispose_object(image);
    CHECK(s.open.empty());

    BitmapRig none(false);
    CHECK_EQ(none.try_image({{BITMAP_SourceFile, none.str("good")},
                             {BITMAP_Screen, none.screen}}),
             0u);
}

void each_state_has_its_picture() {
    BitmapRig s;
    s.open_window(200, 120, kIdcmp);
    for (u32 pen = 4; pen < 7; ++pen) {
        s.files.push_back({std::to_string(pen), s.planar(16, 16, [=](u32, u32) { return pen; }),
                           pen + 4, pen + 4});
    }
    const u32 image = s.make(s.bitmap_class(), {{BITMAP_SourceFile, s.str("4")},
                                                {BITMAP_SelectSourceFile, s.str("5")},
                                                {BITMAP_DisabledSourceFile, s.str("6")},
                                                {BITMAP_Screen, s.screen}});
    CHECK_EQ(s.image_width(image), 10);
    s.draw(image, 40, 40, IDS_SELECTED);
    CHECK_EQ(s.pixel(45, 45), 5u);
    s.draw(image, 40, 40, IDS_DISABLED);
    CHECK_EQ(s.pixel(40, 40), 6u);
    // The smaller one stands in the middle and leaves what is round it.
    s.draw(image, 40, 40, IDS_NORMAL);
    CHECK_EQ(s.pixel(40, 40), 6u);
    CHECK_EQ(s.pixel(41, 41), 4u);
    CHECK_EQ(s.pixel(48, 48), 4u);
    CHECK_EQ(s.pixel(49, 49), 6u);
    // Without one for the state, it is dotted over.
    const u32 plain = s.make(s.bitmap_class(),
                             {{BITMAP_SourceFile, s.str("4")}, {BITMAP_Screen, s.screen}});
    s.draw(plain, 80, 40, IDS_DISABLED);
    u32 dots = 0;
    for (i32 x = 80; x < 88; ++x) {
        dots += s.pixel(x, 40) != 4 ? 1 : 0;
    }
    CHECK_EQ(dots, 2u);
}

void a_mask_lets_the_ground_through() {
    BitmapRig s;
    s.open_window(200, 120, kIdcmp);
    const u32 mask = s.mask(16, 16, [](u32 x, u32) { return x < 8; });
    s.files.push_back({"icon", s.planar(16, 16, quarters), 16, 16, mask});
    for (const bool masking : {false, true}) {
        const u32 image = s.make(s.bitmap_class(), {{BITMAP_SourceFile, s.str("icon")},
                                                    {BITMAP_Screen, s.screen},
                                                    {BITMAP_Masking, masking ? 1u : 0u}});
        const i32 x = masking ? 40 : 80;
        s.draw(image, x, 40);
        CHECK_EQ(s.pixel(x + 2, 42), 4u);
        CHECK_EQ(s.pixel(x + 12, 42) == 5u, !masking);
    }
    // The same with the program's own bitmap and mask, and a part of it.
    const u32 own = s.make(s.bitmap_class(), {{BITMAP_BitMap, s.files[0].bitmap},
                                              {BITMAP_MaskPlane, mask},
                                              {BITMAP_Masking, 1},
                                              {BITMAP_OffsetX, 4},
                                              {BITMAP_OffsetY, 6},
                                              {BITMAP_Width, 8},
                                              {BITMAP_Height, 4}});
    CHECK_EQ(s.image_width(own), 8);
    s.draw(own, 40, 80);
    CHECK_EQ(s.pixel(40, 80), 4u);
    CHECK_EQ(s.pixel(43, 83), 6u);
    CHECK(s.pixel(44, 80) != 5u);
}

void a_scalable_image_fills_its_size() {
    BitmapRig s;
    s.open_window(200, 120, kIdcmp);
    const u32 mask = s.mask(16, 16, [](u32 x, u32 y) { return x < 8 || y < 8; });
    s.files.push_back({"icon", s.planar(16, 16, quarters), 16, 16, mask});
    const u32 image = s.make(s.bitmap_class(), {{IA_Scalable, 1},
                                                {BITMAP_Screen, s.screen},
                                                {BITMAP_SourceFile, s.str("icon")},
                                                {BITMAP_Masking, 1}});
    s.set(image, {{IA_Width, 48}, {IA_Height, 32}});
    s.draw(image, 40, 40);
    CHECK_EQ(s.pixel(40, 40), 4u);
    CHECK_EQ(s.pixel(63, 55), 4u);
    CHECK_EQ(s.pixel(64, 55), 5u);
    CHECK_EQ(s.pixel(87, 40), 5u);
    CHECK_EQ(s.pixel(40, 71), 6u);
    CHECK(s.pixel(87, 71) != 7u);
    const std::vector<u8> before = s.picture();
    s.draw(image, 40, 40);
    CHECK(s.picture() == before);
    // The size a program gives a picture of a file afterwards.
    s.set(image, {{BITMAP_Width, 4}, {BITMAP_Height, 4}});
    CHECK_EQ(s.image_width(image), 4);
    s.draw(image, 120, 40);
    CHECK_EQ(s.pixel(121, 41), 4u);
    CHECK_EQ(s.pixel(122, 41), 5u);
    CHECK_EQ(s.pixel(121, 42), 6u);
    s.set(image, {{IA_Width, 0u - 1}, {IA_Height, 0u - 1}});
    CHECK_EQ(s.image_width(image), 16);
}

void colours_blend_on_a_true_colour_screen() {
    BitmapRig s;
    // A red whose alpha falls from left to right.
    const u32 bitmap = s.deep(32, 32, [](u32 x, u32) {
        return (x < 16 ? 0xFF000000u : x < 24 ? 0x80000000u : 0u) | 0xFF0000u;
    });
    s.files.push_back({"icon", bitmap, 32, 32, s.mask(32, 32, [](u32 x, u32) { return x < 24; }),
                       true});
    const u32 ground = s.deep(64, 64, [](u32, u32) { return 0xFF0000FFu; });
    const u32 rp = s.rastport(ground);
    const u32 image = s.make(s.bitmap_class(), {{IA_Scalable, 1},
                                                {BITMAP_Screen, s.screen},
                                                {BITMAP_SourceFile, s.str("icon")},
                                                {BITMAP_Masking, 1}});
    const auto draw = [&](u32 of, i32 x, i32 y) {
        s.r.intuition.draw_image_state(rp, of, x, y, IDS_NORMAL, 0);
    };
    draw(image, 0, 0);
    CHECK_EQ(s.argb(ground, 2, 2), 0xFF0000u);
    const u32 half = s.argb(ground, 20, 2);
    CHECK((half >> 16) > 0x70 && (half >> 16) < 0x90);
    CHECK((half & 0xFF) > 0x70 && (half & 0xFF) < 0x90);
    CHECK_EQ(s.argb(ground, 30, 2), 0x0000FFu);
    // Scaled down, a pixel is the mean of those it stands for.
    s.set(image, {{IA_Width, 2}, {IA_Height, 2}});
    draw(image, 40, 40);
    CHECK_EQ(s.argb(ground, 40, 40), 0xFF0000u);
    const u32 quarter = s.argb(ground, 41, 41);
    CHECK((quarter >> 16) > 0x38 && (quarter >> 16) < 0x48);
    CHECK((quarter & 0xFF) > 0xB8 && (quarter & 0xFF) < 0xC8);
    // Without masking, what is transparent is not left out.
    const u32 opaque = s.make(s.bitmap_class(),
                              {{BITMAP_Screen, s.screen}, {BITMAP_SourceFile, s.str("icon")}});
    draw(opaque, 0, 32);
    CHECK_EQ(s.argb(ground, 30, 34), 0xFF0000u);
    // A bitmap of the program's says itself that it has an alpha channel.
    const u32 own = s.make(s.bitmap_class(), {{BITMAP_BitMap, bitmap},
                                              {BITMAP_Width, 32},
                                              {BITMAP_Height, 20},
                                              {BITMAP_HasAlpha, 1}});
    s.r.graphics.set_pens(rp, 0, 0, 0);
    draw(own, 32, 0);
    CHECK_EQ(s.argb(ground, 33, 2), 0xFF0000u);
    CHECK_EQ(s.argb(ground, 62, 2), 0x0000FFu);
}

void an_image_of_any_size_is_drawn() {
    BitmapRig s;
    s.open_window(300, 200, kIdcmp);
    s.files.push_back({"icon", s.planar(16, 16, quarters), 16, 16});
    const u32 image = s.make(s.bitmap_class(), {{IA_Scalable, 1},
                                                {BITMAP_Screen, s.screen},
                                                {BITMAP_SourceFile, s.str("icon")},
                                                {IA_Width, 32000},
                                                {IA_Height, 32000}});
    const u32 before = s.r.exec.avail_mem(0);
    s.draw(image, 150 - 16000, 100 - 16000);
    CHECK_EQ(s.pixel(100, 60), 4u);
    CHECK_EQ(s.pixel(200, 60), 5u);
    CHECK_EQ(s.pixel(100, 150), 6u);
    CHECK_EQ(s.pixel(200, 150), 7u);
    CHECK_EQ(s.r.exec.avail_mem(0), before);
    s.draw(image, 5000, 5000);
}

void it_stands_in_a_button() {
    BitmapRig s;
    s.open_window(200, 120, kIdcmp);
    s.files.push_back({"icon", s.planar(16, 16, quarters), 16, 16});
    s.files.push_back({"held", s.planar(16, 16, [](u32, u32) { return 9; }), 16, 16});
    const u32 image = s.make(s.bitmap_class(), {{BITMAP_Screen, s.screen},
                                                {BITMAP_SelectSourceFile, s.str("held")},
                                                {BITMAP_SourceFile, s.str("icon")}});
    const u32 button = s.make(s.classes.button.BUTTON_GetClass(),
                              {{GA_ID, 3}, {GA_RelVerify, 1}, {GA_Image, image}});
    const u32 root = s.row({{LAYOUT_AddChild, button}});
    s.attach(root);
    i32 x = 0;
    i32 y = 0;
    s.middle(button, x, y);
    CHECK_EQ(s.pixel(x - 4, y - 4), 4u);
    s.press(x, y);
    CHECK_EQ(s.pixel(x - 4, y - 4), 9u);
    s.release(x, y);
    CHECK_EQ(s.pixel(x - 4, y - 4), 4u);
    CHECK_EQ(s.next().id, 3u);
}

void trouble_does_no_harm() {
    BitmapRig s;
    s.open_window(200, 120, kIdcmp);
    const u32 bitmap = s.planar(16, 16, quarters);
    s.files.push_back({"icon", bitmap, 16, 16});
    const u32 name = s.str("icon");
    const TagList tags{{BITMAP_SourceFile, name}, {BITMAP_Screen, s.screen}, {IA_Scalable, 1}};
    const u32 image = s.make(s.bitmap_class(), tags);
    // The program's own bitmap is not the size it says.
    const u32 liar = s.make(s.bitmap_class(), {{BITMAP_BitMap, bitmap},
                                               {BITMAP_MaskPlane, kNowhere},
                                               {BITMAP_Masking, 1},
                                               {BITMAP_Width, 5000},
                                               {BITMAP_Height, 5000}});
    CHECK_EQ(s.image_width(liar), 16);
    s.draw(liar, 20, 20);
    s.set(liar, {{BITMAP_OffsetX, 0u - 90}, {BITMAP_OffsetY, 900}});
    s.draw(liar, 20, 20);
    s.set(liar, {{BITMAP_BitMap, 0}});
    s.draw(liar, 20, 20);
    s.boopsi().set_attrs(image, kNowhere, 0);
    for (const u32 method : {IM_DRAW, IM_DRAWFRAME, IM_ERASE, IM_HITTEST}) {
        s.send(image, {method, kNowhere, kNowhere, kNowhere, kNowhere, kNowhere, kNowhere});
        s.send(image, {method, 0, 0, 0, 0, 0, 0});
        s.send(image, {method, s.r.get32(s.window + wd_RPort), 0x00300030, 0, 0, 0xFFFFFFFF, 0});
    }
    s.set(image, {{IA_Width, 40}, {IA_Height, 0}});
    s.draw(image, 20, 20);
    // The file's reader does away with other images.
    const u32 other = s.make(s.bitmap_class(), tags);
    s.on_load = [&] {
        s.on_load = nullptr;
        s.boopsi().dispose_object(other);
    };
    CHECK(s.try_image(tags) != 0);
    CHECK_EQ(s.open.size(), 2u);
    const u32 list = s.list(tags);
    u32 made = 1;
    {
        const FailingMemory none(0);
        for (u32 i = 0; i < 80 && made != 0; ++i) {
            made = s.boopsi().new_object(s.bitmap_class(), 0, list);
        }
    }
    CHECK_EQ(made, 0u);
}

}

int main() {
    a_file_becomes_an_image();
    what_cannot_be_read_is_no_image();
    each_state_has_its_picture();
    a_mask_lets_the_ground_through();
    a_scalable_image_fills_its_size();
    colours_blend_on_a_true_colour_screen();
    an_image_of_any_size_is_drawn();
    it_stands_in_a_button();
    trouble_does_no_harm();
    return check::finish("test_reaction_bitmap");
}
