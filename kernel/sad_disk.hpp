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

#include "framebuffer.hpp"

#include "../common/types.hpp"

#include <initializer_list>

namespace hombre {

// The face shown when there is no disk to start from: a floppy that blinks
// and weeps, drawn on a grid of 32 by 32 cells in the middle of the screen.
inline constexpr u32 kSadDiskCells = 32;
inline constexpr u32 kSadDiskFrames = 16;
inline constexpr u64 kSadDiskFrameUs = 140000;

class SadDisk {
public:
    explicit SadDisk(u32 frame) {
        const u32 step = frame % kSadDiskFrames;
        rect(0, 0, 31, 31, kBlack);
        body();
        shutter();
        face(step == 11);
        tear(21 + step % 8);
    }

    // Paints the frame, one filled square a cell, so nothing flickers.
    void paint(Framebuffer& fb) const {
        const u64 fits = fb.height() / (kSadDiskCells * 5);
        const u64 scale = fits > 0 ? fits : 1;
        const u64 side = kSadDiskCells * scale;
        const u64 left = fb.width() > side ? (fb.width() - side) / 2 : 0;
        const u64 top = fb.height() > side ? (fb.height() - side) / 2 : 0;
        for (u32 y = 0; y < kSadDiskCells; ++y) {
            for (u32 x = 0; x < kSadDiskCells; ++x) {
                fb.fill_rect(left + x * scale, top + y * scale, scale, scale, cell_[y][x]);
            }
        }
    }

private:
    static constexpr u32 kBlack = 0x000000;
    static constexpr u32 kLine = 0x14141C;
    static constexpr u32 kBlue = 0x3464BE;
    static constexpr u32 kLight = 0x6EA0EB;
    static constexpr u32 kDark = 0x224282;
    static constexpr u32 kMetal = 0xBEC4CE;
    static constexpr u32 kMetalEdge = 0x82888E;
    static constexpr u32 kPaper = 0xF5F5F5;
    static constexpr u32 kTear = 0x82D7FF;

    void dot(u32 x, u32 y, u32 rgb) { cell_[y][x] = rgb; }

    void rect(u32 x0, u32 y0, u32 x1, u32 y1, u32 rgb) {
        for (u32 y = y0; y <= y1; ++y) {
            for (u32 x = x0; x <= x1; ++x) {
                dot(x, y, rgb);
            }
        }
    }

    void body() {
        rect(2, 2, 29, 29, kLine);
        rect(3, 3, 28, 28, kBlue);
        rect(3, 3, 28, 3, kLight);
        rect(3, 3, 3, 28, kLight);
        rect(3, 28, 28, 28, kDark);
        rect(28, 3, 28, 28, kDark);
        // The cut corner of a 3.5" disk.
        for (u32 i = 0; i < 3; ++i) {
            rect(27 + i, 2 + i, 29, 2 + i, kBlack);
            dot(26 + i, 2 + i, kLine);
        }
    }

    void shutter() {
        rect(9, 3, 23, 11, kMetalEdge);
        rect(10, 3, 22, 10, kMetal);
        rect(17, 4, 20, 9, kLine);
        rect(18, 5, 19, 8, kDark);
    }

    // The label carries the face.
    void face(bool blink) {
        rect(5, 14, 26, 28, kLine);
        rect(6, 15, 25, 28, kPaper);
        for (const u32 eye : {10u, 19u}) {
            if (blink) {
                rect(eye, 19, eye + 2, 19, kLine);
            } else {
                rect(eye, 18, eye + 2, 20, kLine);
                dot(eye, 18, kPaper);
            }
        }
        // Brows raised in the middle.
        dot(9, 17, kLine);
        rect(10, 16, 11, 16, kLine);
        rect(20, 16, 21, 16, kLine);
        dot(22, 17, kLine);
        // The mouth, turned down.
        rect(13, 23, 18, 23, kLine);
        dot(12, 24, kLine);
        dot(19, 24, kLine);
        dot(11, 25, kLine);
        dot(20, 25, kLine);
    }

    void tear(u32 y) {
        if (y <= 27) {
            dot(11, y, kTear);
        }
        if (y + 1 <= 27) {
            rect(10, y + 1, 11, y + 1, kTear);
        }
    }

    u32 cell_[kSadDiskCells][kSadDiskCells];
};

}
