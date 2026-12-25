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

#include "graphics.hpp"

#include "../../hardware/custom_chips.hpp"
#include "graphics_internal.hpp"

// The simple sprites: GetSprite, FreeSprite, ChangeSprite and MoveSprite.
// The system's copper list points the chips at their images, so they show
// over a View a program loads. The screens are not drawn by the chips: over
// them only the pointer's sprite shows, as the pointer.
// TODO: show the other sprites over the screens too.

namespace hombre {

using namespace graphics_detail;

namespace {

// struct SimpleSprite (graphics/sprite.h).
constexpr u32 ss_posctldata = 0;
constexpr u32 ss_height = 4;
constexpr u32 ss_x = 6;
constexpr u32 ss_y = 8;
constexpr u32 ss_num = 10;

constexpr u32 kNoSprite = 0xFFFFFFFF;
constexpr u32 kAttached = 0x80;  // SPRxCTL ATT, the program's to set

constexpr u32 kLace = 0x0004;
constexpr u32 kSuperHires = 0x0020;
constexpr u32 kHires = 0x8000;

i32 word(Bus& b, u32 at) { return static_cast<i16>(b.r16(at)); }

}

// GetSprite(sprite A0, pick D0): the sprite asked for, or the first free
// one for -1. Returns its number, or -1 when it is taken.
void GraphicsNatives::get_sprite(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    const u32 simple = m.cpu.a[0];
    const i32 pick = static_cast<i16>(m.cpu.d[0]);
    Bus b(m);
    const u32 taken = b.r8(g.base_ + gb_SpriteReserved);
    u32 found = kNoSprite;
    for (u32 i = 0; i < Graphics::kSprites && found == kNoSprite; ++i) {
        if ((pick == -1 || pick == static_cast<i32>(i)) && (taken >> i & 1) == 0) {
            found = i;
        }
    }
    if (found != kNoSprite) {
        b.w8(g.base_ + gb_SpriteReserved, taken | 1u << found);
    }
    if (simple != 0 && (found != kNoSprite || pick == -1)) {
        b.w16(simple + ss_num, found & 0xFFFF);
    }
    native::set_result(m, found);
}

// FreeSprite(pick D0). Its image goes too: the program may free it next.
void GraphicsNatives::free_sprite(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    const u32 sprite = m.cpu.d[0] & 0xFFFF;
    if (sprite >= Graphics::kSprites) {
        return;
    }
    Bus b(m);
    b.w8(g.base_ + gb_SpriteReserved, b.r8(g.base_ + gb_SpriteReserved) & ~(1u << sprite));
    g.point_sprite(sprite, 0);
}

// ChangeSprite(vp A0, sprite A1, newdata A2)
void GraphicsNatives::change_sprite(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    const u32 simple = m.cpu.a[1];
    const u32 data = native::guest_address(m, m.cpu.a[2]);
    if (simple == 0) {
        return;
    }
    Bus b(m);
    const u32 sprite = b.r16(simple + ss_num);
    b.w32(simple + ss_posctldata, m.cpu.a[2]);
    if (!b.ok() || sprite >= Graphics::kSprites) {
        return;
    }
    g.place_sprite(m.cpu.a[0], simple);
    g.point_sprite(sprite, data);
    if (sprite == kPointerSprite && data != 0 && g.pointer_sprite_ != nullptr) {
        g.pointer_sprite_(g.pointer_sprite_ctx_, data, b.r16(simple + ss_height));
    }
}

// MoveSprite(vp A0, sprite A1, x D0, y D1)
void GraphicsNatives::move_sprite(void* ctx, Machine& m) {
    const u32 simple = m.cpu.a[1];
    if (simple == 0) {
        return;
    }
    Bus b(m);
    b.w16(simple + ss_x, m.cpu.d[0] & 0xFFFF);
    b.w16(simple + ss_y, m.cpu.d[1] & 0xFFFF);
    of(ctx).place_sprite(m.cpu.a[0], simple);
}

u32 Graphics::system_sprite(u32 sprite) const {
    const u32 data = sprite < kSprites ? sprite_data_[sprite] : 0;
    return data != 0 ? data : system_blank_sprite();
}

// Has the system's list point the sprite at data, or at the blank one for 0.
void Graphics::point_sprite(u32 sprite, u32 data) {
    if (machine_ == nullptr || copinit_ == 0) {
        return;
    }
    sprite_data_[sprite] = data;
    const u32 shown = system_sprite(sprite);
    Bus b(*machine_);
    b.w16(copinit_ + sprite * 8 + 2, shown >> 16);
    b.w16(copinit_ + sprite * 8 + 6, shown & 0xFFFF);
}

// Writes the control words of a SimpleSprite's image from its position in
// the ViewPort's pixels, or from the View's corner without one. The chips
// count a sprite's place from a pixel before the display window's.
void Graphics::place_sprite(u32 vp, u32 simple) {
    Bus b(*machine_);
    const u32 image = b.r32(simple + ss_posctldata);
    if (!b.ok() || image == 0) {
        return;
    }
    i32 x = word(b, simple + ss_x);
    i32 y = word(b, simple + ss_y);
    if (vp != 0) {
        const u32 modes = b.r16(vp + ndk::vp_Modes);
        const u32 finer = (modes & kSuperHires) != 0 ? 2 : (modes & kHires) != 0 ? 1 : 0;
        const u32 laced = (modes & kLace) != 0 ? 1 : 0;
        x = (x + word(b, vp + ndk::vp_DxOffset)) >> finer;
        y = (y + word(b, vp + ndk::vp_DyOffset)) >> laced;
    }
    const u32 view = b.r32(base_ + gb_ActiView);
    if (view != 0) {
        x += word(b, view + ndk::v_DxOffset);
        y += word(b, view + ndk::v_DyOffset);
    }
    const u32 across = static_cast<u32>(x - 1);
    const u32 start = static_cast<u32>(y);
    const u32 stop = start + b.r16(simple + ss_height);
    const u32 attached = b.r16(image + 2) & kAttached;
    b.w16(image, (start & 0xFF) << 8 | (across >> 1 & 0xFF));
    b.w16(image + 2, (stop & 0xFF) << 8 | attached | (start >> 8 & 1) << 2 |
                         (stop >> 8 & 1) << 1 | (across & 1));
}

// The sprites whose image lies in memory of a program that ended show
// nothing and are free again; the pointer's is Intuition's again.
void Graphics::drop_sprites_of(u32 program) {
    Bus b(*machine_);
    for (u32 i = 0; i < kSprites; ++i) {
        if (sprite_data_[i] == 0 || !exec_->program_holds(program, sprite_data_[i])) {
            continue;
        }
        point_sprite(i, 0);
        if (i != kPointerSprite) {
            b.w8(base_ + gb_SpriteReserved, b.r8(base_ + gb_SpriteReserved) & ~(1u << i));
        } else if (pointer_sprite_ != nullptr) {
            pointer_sprite_(pointer_sprite_ctx_, 0, 0);
        }
    }
}

}
