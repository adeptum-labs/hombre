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

// How long the chip set's display takes for a scrolling PAL picture, stage by
// stage, with the kernel's own code, compiler flags and mem* routines (make
// bench-chipset). The framebuffer here is ordinary memory: video memory takes
// the stores more slowly. It times and does not judge.

#include "../common/hardware/copper.hpp"
#include "../kernel/amiga_display.hpp"

#include <cstdio>
#include <ctime>

using namespace hombre;

namespace {

constexpr u32 kPlanes = 5;
constexpr u32 kHeight = 256;
// 320 pixels and the word a scroll needs before them.
constexpr u32 kRowBytes = 42;
constexpr u32 kPlaneStart = 0x10000;
constexpr u32 kPlaneBytes = 0x3000;
constexpr u32 kChipBytes = 0x40000;
constexpr u32 kScreenWidth = 1440;
constexpr u32 kScreenHeight = 900;
// The scroll positions of the picture, and the times each stage runs them all.
constexpr u32 kFrames = 16;
constexpr u32 kRounds = 40;

u8 chip[kChipBytes];
u32 video[kScreenWidth * kScreenHeight];
CustomChips chips;
CopperFrame frames[kFrames];
WindowTracker tracker;
AmigaDisplay display;
u32 rows_rgb[kFrames][kHeight][kMaxWindowColumns];
u8 columns_out[kMaxWindowColumns];
u32 row_rgb[kMaxWindowColumns];

u64 now_ns() {
    timespec at{};
    clock_gettime(CLOCK_MONOTONIC, &at);
    return static_cast<u64>(at.tv_sec) * 1000000000 + static_cast<u64>(at.tv_nsec);
}

void write(u32 reg, u32 value) {
    chips.write_word(reg, static_cast<u16>(value));
}

void set_up_chips() {
    u32 noise = 0x2545F491;
    for (u8& byte : chip) {
        noise ^= noise << 13;
        noise ^= noise >> 17;
        noise ^= noise << 5;
        byte = static_cast<u8>(noise);
    }
    chips.reset();
    chips.set_chip_memory(chip, kChipBytes);
    write(CustomChips::DMACON, 0x8300);
    write(CustomChips::BPLCON0, 0x0200 | (kPlanes << 12));
    write(CustomChips::DIWSTRT, 0x2C81);
    write(CustomChips::DIWSTOP, 0x2CC1);
    write(CustomChips::DDFSTRT, 0x0030);
    write(CustomChips::DDFSTOP, 0x00D0);
    write(CustomChips::BPL1MOD, 0);
    write(CustomChips::BPL2MOD, 0);
    for (u32 colour = 0; colour < 32; ++colour) {
        write(CustomChips::COLOR00 + colour * 2, colour * 0x123);
    }
}

// The registers of scroll position frame: a pixel on each time, a word on
// after sixteen.
void scroll_to(u32 frame) {
    const u32 delay = 15 - frame % 16;
    write(CustomChips::BPLCON1, delay | (delay << 4));
    for (u32 plane = 0; plane < kPlanes; ++plane) {
        const u32 at = kPlaneStart + plane * kPlaneBytes + frame / 16 * 2;
        write(CustomChips::BPL1PTH + plane * 4, at >> 16);
        write(CustomChips::BPL1PTH + plane * 4 + 2, at & 0xFFFF);
    }
}

const DisplayWindow kWindow = display_window(VideoStandard::Pal);

void fetch(u32 frame) {
    scroll_to(frame);
    static_copper_frame(CopperMemory{chip, kChipBytes}, chips, timing_of(VideoStandard::Pal),
                        frames[frame]);
}

const CopperLine& line_of(u32 frame, u32 row) {
    return frames[frame].line[kWindow.first_line + row];
}

const BitplaneLine& planes_of(u32 frame, u32 row) {
    return frames[frame].bitplanes[kWindow.first_line + row];
}

// Runs stage over every frame kRounds times and prints the microseconds one
// frame took on average.
template <typename Stage>
void time_stage(const char* name, Stage stage) {
    const u64 from = now_ns();
    for (u32 round = 0; round < kRounds; ++round) {
        for (u32 frame = 0; frame < kFrames; ++frame) {
            stage(frame);
            asm volatile("" : : : "memory");
        }
    }
    const u64 each = (now_ns() - from) / (u64{kRounds} * kFrames);
    std::printf("%-44s %6llu us a frame\n", name, static_cast<unsigned long long>(each / 1000));
}

// The display's own scaling and storing, with draw choosing the rows.
template <typename Rows>
void show(Rows rows) {
    display.draw_chipset_if_idle(kWindow.columns(), kWindow.height, kWindow.width,
                                 [&rows](auto put, bool whole) { rows(put, whole); });
}

}

int main() {
    set_up_chips();
    display.init(Framebuffer(reinterpret_cast<u8*>(video), kScreenWidth, kScreenHeight,
                             kScreenWidth * 4, kFramebufferBgrx8));
    for (u32 frame = 0; frame < kFrames; ++frame) {
        fetch(frame);
        for (u32 row = 0; row < kHeight; ++row) {
            window_row(line_of(frame, row), planes_of(frame, row), kWindow, rows_rgb[frame][row]);
        }
    }
    std::printf("chipset: %ux%u, %u planes, scrolling, into %ux%u\n", kWindow.width,
                kWindow.height, kPlanes, kScreenWidth, kScreenHeight);
    time_stage("copper and bitplane fetches", [](u32 frame) { fetch(frame); });
    time_stage("comparing the rows with those drawn", [](u32 frame) {
        for (u32 row = 0; row < kHeight; ++row) {
            (void)tracker.changed(row, line_of(frame, row), planes_of(frame, row));
        }
    });
    time_stage("plane_pixels", [](u32 frame) {
        for (u32 row = 0; row < kHeight; ++row) {
            plane_pixels(planes_of(frame, row), kWindow.left * 2, kWindow.columns(), columns_out);
            asm volatile("" : : : "memory");
        }
    });
    time_stage("window_row, plane_pixels included", [](u32 frame) {
        for (u32 row = 0; row < kHeight; ++row) {
            window_row(line_of(frame, row), planes_of(frame, row), kWindow, row_rgb);
            asm volatile("" : : : "memory");
        }
    });
    u64 stored = 0;
    time_stage("scaling and storing the rows", [&stored](u32 frame) {
        show([&stored, frame](auto put, bool) {
            for (u32 row = 0; row < kHeight; ++row) {
                stored += put(row, rows_rgb[frame][row]);
            }
        });
    });
    time_stage("the whole draw: compare, colour, store", [](u32 frame) {
        show([frame](auto put, bool) {
            for (u32 row = 0; row < kHeight; ++row) {
                if (tracker.changed(row, line_of(frame, row), planes_of(frame, row))) {
                    window_row(line_of(frame, row), planes_of(frame, row), kWindow, row_rgb);
                    (void)put(row, row_rgb);
                }
            }
        });
    });
    std::printf("host pixels stored a frame: %llu\n",
                static_cast<unsigned long long>(stored / (u64{kRounds} * kFrames)));
}
