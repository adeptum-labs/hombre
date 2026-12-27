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

#include "libs/sombrero/core/paint.hpp"
#include "check.hpp"

#include <string>
#include <vector>

// A picture of pens for the tests of Sombrero's core, with a font of eight by
// eight pixels, and the text that was drawn on it.

namespace sombrero_test {

using namespace hombre;
using namespace hombre::sombrero;

constexpr u8 kUntouched = 0xEE;

struct Drawn {
    i32 x;
    i32 baseline;
    u8 pen;
    std::string text;
};

class Picture {
public:
    Picture(i32 width, i32 height, u32 depth = 8, chrome::Skin skin = chrome::Skin::Classic)
        : width_(width), height_(height),
          pixels_(static_cast<usize>(width * height), kUntouched), depth_(depth), skin_(skin) {}

    Canvas canvas() {
        const chrome::Surface surface{this, depth_, fill, fit, wide, draw};
        const u16 pens[sysimage::kPenCount] = {0, 1, 1, 2, 1, 3, 2, 0, 2, 1, 2, 1};
        return make_canvas(surface, skin_, pens);
    }

    u8 at(i32 x, i32 y) const { return pixels_[static_cast<usize>(y * width_ + x)]; }

    // Whether anything was drawn outside the box, or outside the picture.
    bool only_in(const Rect& box) const {
        for (i32 y = 0; y < height_; ++y) {
            for (i32 x = 0; x < width_; ++x) {
                const bool in = x >= box.x0 && x <= box.x1 && y >= box.y0 && y <= box.y1;
                if (!in && at(x, y) != kUntouched) {
                    return false;
                }
            }
        }
        return !outside;
    }

    u32 count(const Rect& box, u8 pen) const {
        u32 n = 0;
        for (i32 y = box.y0; y <= box.y1; ++y) {
            for (i32 x = box.x0; x <= box.x1; ++x) {
                n += at(x, y) == pen ? 1 : 0;
            }
        }
        return n;
    }

    const Drawn* find(const std::string& text) const {
        for (const Drawn& d : drawn) {
            if (d.text == text) {
                return &d;
            }
        }
        return nullptr;
    }

    std::vector<Drawn> drawn;
    bool outside = false;

private:
    static Picture& of(void* ctx) { return *static_cast<Picture*>(ctx); }

    static void fill(void* ctx, const Rect& r, u8 pen) {
        Picture& p = of(ctx);
        for (i32 y = r.y0; y <= r.y1; ++y) {
            for (i32 x = r.x0; x <= r.x1; ++x) {
                if (x < 0 || y < 0 || x >= p.width_ || y >= p.height_) {
                    p.outside = true;
                } else {
                    p.pixels_[static_cast<usize>(y * p.width_ + x)] = pen;
                }
            }
        }
    }

    static u32 fit(void*, u32, const u8*, u32 count, i32 room) {
        const u32 most = room < 0 ? 0 : static_cast<u32>(room / 8);
        return count < most ? count : most;
    }

    static i32 wide(void*, u32, const u8*, u32 count) { return static_cast<i32>(count) * 8; }

    static void draw(void* ctx, u32, i32 x, i32 baseline, u8 pen, const u8* chars, u32 count) {
        of(ctx).drawn.push_back(
            Drawn{x, baseline, pen, std::string(reinterpret_cast<const char*>(chars), count)});
        for (u32 i = 0; i < count; ++i) {
            const i32 left = x + static_cast<i32>(i) * 8;
            fill(ctx, Rect{left + 1, baseline - 5, left + 5, baseline}, pen);
        }
    }

    i32 width_;
    i32 height_;
    std::vector<u8> pixels_;
    u32 depth_;
    chrome::Skin skin_;
};

inline const u8* chars(const char* text) { return reinterpret_cast<const u8*>(text); }

inline Text text_of(const std::string& s) {
    return Text{chars(s.c_str()), static_cast<u32>(s.size()), -1};
}

constexpr chrome::Skin kSkins[] = {chrome::Skin::Classic, chrome::Skin::Hombre,
                                   chrome::Skin::OS4, chrome::Skin::Elementary};

}
