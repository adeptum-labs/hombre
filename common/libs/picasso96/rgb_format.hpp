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

#include "../rtg/array_format.hpp"

// The numbers Picasso96 has for pixel formats.

namespace hombre::p96 {

constexpr u32 RGBFB_NONE = 0;
constexpr u32 RGBFB_CLUT = 1;
constexpr u32 RGBFB_R8G8B8 = 2;
constexpr u32 RGBFB_B8G8R8 = 3;
constexpr u32 RGBFB_R5G6B5PC = 4;
constexpr u32 RGBFB_R5G5B5PC = 5;
constexpr u32 RGBFB_A8R8G8B8 = 6;
constexpr u32 RGBFB_A8B8G8R8 = 7;
constexpr u32 RGBFB_R8G8B8A8 = 8;
constexpr u32 RGBFB_B8G8R8A8 = 9;
constexpr u32 RGBFB_R5G6B5 = 10;
constexpr u32 RGBFB_R5G5B5 = 11;
constexpr u32 RGBFB_B5G6R5PC = 12;
constexpr u32 RGBFB_B5G5R5PC = 13;

constexpr u32 rgb_format(PixFmt fmt) { return rtg::info_of(rtg::array_format(fmt)).rgbfb; }

// The formats of the bitmaps Hombre has.
constexpr u32 kBitmapFormats = 1u << rgb_format(PixFmt::Lut8) | 1u << rgb_format(PixFmt::Rgb16) |
                               1u << rgb_format(PixFmt::Argb32);

static_assert(rtg::from_rgbfb(RGBFB_NONE) == rtg::ArrayFormat::None);
static_assert(rtg::from_rgbfb(RGBFB_CLUT) == rtg::ArrayFormat::Clut);
static_assert(rtg::from_rgbfb(RGBFB_R8G8B8) == rtg::ArrayFormat::R8G8B8);
static_assert(rtg::from_rgbfb(RGBFB_B8G8R8) == rtg::ArrayFormat::B8G8R8);
static_assert(rtg::from_rgbfb(RGBFB_R5G6B5PC) == rtg::ArrayFormat::R5G6B5PC);
static_assert(rtg::from_rgbfb(RGBFB_R5G5B5PC) == rtg::ArrayFormat::R5G5B5PC);
static_assert(rtg::from_rgbfb(RGBFB_A8R8G8B8) == rtg::ArrayFormat::A8R8G8B8);
static_assert(rtg::from_rgbfb(RGBFB_A8B8G8R8) == rtg::ArrayFormat::A8B8G8R8);
static_assert(rtg::from_rgbfb(RGBFB_R8G8B8A8) == rtg::ArrayFormat::R8G8B8A8);
static_assert(rtg::from_rgbfb(RGBFB_B8G8R8A8) == rtg::ArrayFormat::B8G8R8A8);
static_assert(rtg::from_rgbfb(RGBFB_R5G6B5) == rtg::ArrayFormat::R5G6B5);
static_assert(rtg::from_rgbfb(RGBFB_R5G5B5) == rtg::ArrayFormat::R5G5B5);
static_assert(rtg::from_rgbfb(RGBFB_B5G6R5PC) == rtg::ArrayFormat::B5G6R5PC);
static_assert(rtg::from_rgbfb(RGBFB_B5G5R5PC) == rtg::ArrayFormat::B5G5R5PC);

}
