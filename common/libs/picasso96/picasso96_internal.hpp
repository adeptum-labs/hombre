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

#include "../native.hpp"
#include "picasso96.hpp"

namespace hombre {

struct Picasso96Natives {
    using Machine = m68k::Machine;

    static Picasso96& of(void* ctx) { return *static_cast<Picasso96*>(ctx); }

    // --- picasso96.cpp: bitmaps, modes, screens and boards
    static void alloc_bitmap(void* ctx, Machine& m);
    static void free_bitmap(void* ctx, Machine& m);
    static void get_bitmap_attr(void* ctx, Machine& m);
    static void lock_bitmap(void* ctx, Machine& m);
    static void unlock_bitmap(void* ctx, Machine& m);
    static void best_mode_id(void* ctx, Machine& m);
    static void request_mode_id(void* ctx, Machine& m);
    static void alloc_mode_list(void* ctx, Machine& m);
    static void free_mode_list(void* ctx, Machine& m);
    static void get_mode_id_attr(void* ctx, Machine& m);
    static void open_screen(void* ctx, Machine& m);
    static void close_screen(void* ctx, Machine& m);
    static void pip_open(void* ctx, Machine& m);
    static void pip_close(void* ctx, Machine& m);
    static void pip_set_tags(void* ctx, Machine& m);
    static void pip_get_tags(void* ctx, Machine& m);
    static void pip_get_imsg(void* ctx, Machine& m);
    static void pip_reply_imsg(void* ctx, Machine& m);
    static void get_rtg_data(void* ctx, Machine& m);
    static void get_board_data(void* ctx, Machine& m);
    static void encode_color(void* ctx, Machine& m);

    // --- picasso96_pixels.cpp: painting
    static void write_pixel_array(void* ctx, Machine& m);
    static void read_pixel_array(void* ctx, Machine& m);
    static void write_pixel(void* ctx, Machine& m);
    static void read_pixel(void* ctx, Machine& m);
    static void rect_fill(void* ctx, Machine& m);
    static void write_true_color_data(void* ctx, Machine& m);
    static void read_true_color_data(void* ctx, Machine& m);
    static void blt_transparent(void* ctx, Machine& m);
};

}
