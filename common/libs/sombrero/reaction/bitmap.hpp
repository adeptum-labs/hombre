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

#include "class_library.hpp"
#include "reaction_ndk.hpp"

// images/bitmap.image: a picture from a file, read by datatypes.library, or a
// BitMap of the program's, with others for the selected and the disabled
// state. A disabled image without a picture of its own is dotted over.
//
// An object whose BITMAP_SourceFile cannot be read, because the file, the
// screen, datatypes.library or a datatype for it is missing, is not made:
// NewObject returns 0. A missing picture for one of the other states is left
// out. Files are only read when the object is made.
//
// A picture of a file with transparent parts is drawn through them with
// BITMAP_Masking or BITMAP_HasAlpha: smoothly on a true colour screen, and
// through a mask on others. BITMAP_Width and BITMAP_Height name the part of
// the bitmap to use; set after the object was made from a file with
// IA_Scalable, they are the size the picture is scaled to. Scaling down
// averages colours on true colour screens and takes the nearest pixel on
// others. The work takes a small, fixed amount of memory, however large the
// image is.
//
// BITMAP_AlphaBitMap and those of the other states, and BITMAP_Transparent,
// are taken and ignored: an alpha channel is part of the bitmap.

namespace hombre::reaction {

inline constexpr u32 BITMAP_Dummy = REACTION_Dummy + 0x19000;
inline constexpr u32 BITMAP_SourceFile = BITMAP_Dummy + 1;
inline constexpr u32 BITMAP_Screen = BITMAP_Dummy + 2;
inline constexpr u32 BITMAP_Precision = BITMAP_Dummy + 3;
inline constexpr u32 BITMAP_Masking = BITMAP_Dummy + 4;
inline constexpr u32 BITMAP_BitMap = BITMAP_Dummy + 5;
inline constexpr u32 BITMAP_Width = BITMAP_Dummy + 6;
inline constexpr u32 BITMAP_Height = BITMAP_Dummy + 7;
inline constexpr u32 BITMAP_MaskPlane = BITMAP_Dummy + 8;
inline constexpr u32 BITMAP_SelectSourceFile = BITMAP_Dummy + 9;
inline constexpr u32 BITMAP_SelectBitMap = BITMAP_Dummy + 10;
inline constexpr u32 BITMAP_SelectWidth = BITMAP_Dummy + 11;
inline constexpr u32 BITMAP_SelectHeight = BITMAP_Dummy + 12;
inline constexpr u32 BITMAP_SelectMaskPlane = BITMAP_Dummy + 13;
inline constexpr u32 BITMAP_OffsetX = BITMAP_Dummy + 14;
inline constexpr u32 BITMAP_OffsetY = BITMAP_Dummy + 15;
inline constexpr u32 BITMAP_SelectOffsetX = BITMAP_Dummy + 16;
inline constexpr u32 BITMAP_SelectOffsetY = BITMAP_Dummy + 17;
inline constexpr u32 BITMAP_Transparent = BITMAP_Dummy + 18;
inline constexpr u32 BITMAP_DisabledSourceFile = BITMAP_Dummy + 19;
inline constexpr u32 BITMAP_DisabledBitMap = BITMAP_Dummy + 20;
inline constexpr u32 BITMAP_DisabledWidth = BITMAP_Dummy + 21;
inline constexpr u32 BITMAP_DisabledHeight = BITMAP_Dummy + 22;
inline constexpr u32 BITMAP_DisabledMaskPlane = BITMAP_Dummy + 23;
inline constexpr u32 BITMAP_DisabledOffsetX = BITMAP_Dummy + 24;
inline constexpr u32 BITMAP_DisabledOffsetY = BITMAP_Dummy + 25;
inline constexpr u32 BITMAP_HasAlpha = BITMAP_Dummy + 26;
inline constexpr u32 BITMAP_AlphaBitMap = BITMAP_Dummy + 27;
inline constexpr u32 IA_Scalable = ndk::IA_Dummy + 0x1D;
inline constexpr u32 PRECISION_ICON = 16;

class Bitmap : public ClassLibrary {
public:
    static constexpr const char* kLeaf = "bitmap.image";

    // helper: sets Hombre up
    bool init(const Host&);

    u32 BITMAP_GetClass();  // gate: BITMAP_GetClass

private:
    // A size that is the pictures' own.
    static constexpr i32 kOwnSize = -1;

    // A bitmap and its mask, in the class's own memory.
    struct Copy {
        u32 bitmap = 0;
        u32 mask = 0;
        u32 mask_bytes = 0;
        i32 width = 0;
        i32 height = 0;
    };
    struct Picture {
        u32 name = 0;     // the program's string
        u32 library = 0;  // datatypes.library, open while object is there
        u32 object = 0;
        u32 bitmap = 0;
        u32 mask = 0;
        bool alpha = false;
        i32 full_width = 0;  // of a file's picture
        i32 full_height = 0;
        i32 width = 0;       // what is asked for, 0 for all of a file's
        i32 height = 0;
        i32 x = 0;
        i32 y = 0;
        // As it was drawn last, when it is scaled and small.
        Copy scaled;
    };
    enum Which : u32 { kNormal, kSelected, kDisabled, kPictures };
    struct Record {
        Picture pictures[kPictures];
        u32 screen = 0;
        u32 precision = PRECISION_ICON;
        bool masking = false;
        bool has_alpha = false;
        bool scalable = false;
        i32 width = kOwnSize;
        i32 height = kOwnSize;
    };
    struct Pixels;

    static void get_class_vector(void* ctx, m68k::Machine& m);
    u32 get_class_body() const { return class_ptr(); }
    static u32 dispatch(void* ctx, u32 cl, u32 object, u32 msg);
    u32 make(native::Bus& b, u32 cl, u32 object, u32 msg);
    void dispose(u32 object);
    u32 set(native::Bus& b, u32 object, u32 list, bool fresh);
    bool get(u32 object, u32 attr, u32& value) const;
    bool load(native::Bus& b, Picture&, u32 screen, u32 precision);
    void unload(Picture&);
    void drop(Copy&);
    void size(native::Bus& b, u32 object, const Record&);
    // The part of the picture's bitmap that is used.
    Rect part_of(native::Bus& b, const Picture&) const;
    void draw(native::Bus& b, u32 object, u32 msg, bool framed);
    void draw_scaled(native::Bus& b, u32 object, u32 rp, Which, const Rect& part, const Rect& to,
                     bool see_through);
    // Rows first to last of the part scaled to width by height, in a bitmap
    // of their own. Its bitmap is 0 when there is no memory.
    Copy scale(native::Bus& b, const Picture&, const Rect& part, i32 width, i32 height,
               const Rect& piece, bool see_through);
    void blit(u32 rp, u32 bitmap, u32 mask, bool alpha, i32 sx, i32 sy, const Rect& to);

    Records<Record> records_;
};

}
