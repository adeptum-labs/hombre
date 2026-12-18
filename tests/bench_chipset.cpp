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
u32 shadow[kScreenWidth * kScreenHeight];
u8 dirty[kScreenHeight];
CustomChips chips{};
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

// A copper list of nothing but its end, and two sprites shown on every line
// of the window, side by side.
constexpr u32 kList = 0x3F000;

void set_up_beam() {
    chip[kList] = 0xFF;
    chip[kList + 1] = 0xFF;
    chip[kList + 2] = 0xFF;
    chip[kList + 3] = 0xFE;
    write(CustomChips::COP1LCH, kList >> 16);
    write(CustomChips::COP1LCL, kList & 0xFFFF);
    write(CustomChips::DMACON, 0x8280);
    for (u32 sprite : {0u, 2u}) {
        const u32 regs = CustomChips::SPR0POS + sprite * 8;
        write(regs, 0x0050 + sprite * 0x10);
        write(regs + 2, 0);
        write(regs + 6, 0x0F0F);
        write(regs + 4, 0xF0F0);
    }
}

// The same frames run as the beam passes them, with collisions looked for
// or not.
void run_beam(u32 frame) {
    scroll_to(frame);
    run_copper_frame(CopperMemory{chip, kChipBytes}, chips, timing_of(VideoStandard::Pal),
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

// The AGA scene: eight planes or HAM8, 256 colours, scrolling in super high
// resolution pixels.
void set_up_aga(u16 con0) {
    chips.set_chipset(Chipset::Aga);
    set_up_chips();
    write(CustomChips::BPLCON0, con0);
    write(CustomChips::FMODE, 3);
    write(CustomChips::DDFSTRT, 0x0018);
    write(CustomChips::DDFSTOP, 0x00B8);
    write(CustomChips::BPL1MOD, 0);
    write(CustomChips::BPL2MOD, 0);
    for (u32 bank = 0; bank < 8; ++bank) {
        write(CustomChips::BPLCON3, (bank << 13) | 0x0C00);
        for (u32 i = 0; i < 32; ++i) {
            write(CustomChips::COLOR00 + i * 2,
                  static_cast<u16>(((bank * 32 + i) * 0x123) & 0xFFF));
        }
    }
    write(CustomChips::BPLCON3, 0x0C00);
}

void scroll_aga(u32 frame) {
    const u32 s = (15 - frame) * 16;
    write(CustomChips::BPLCON1, (((s >> 2) & 0xF) * 0x11) | (((s >> 6) & 3) * 0x4400));
    for (u32 plane = 0; plane < CustomChips::kBitplanes; ++plane) {
        const u32 at = kPlaneStart + plane * kPlaneBytes;
        write(CustomChips::BPL1PTH + plane * 4, at >> 16);
        write(CustomChips::BPL1PTH + plane * 4 + 2, at & 0xFFFF);
    }
}

void fetch_aga(u32 frame) {
    scroll_aga(frame);
    static_copper_frame(CopperMemory{chip, kChipBytes}, chips, timing_of(VideoStandard::Pal),
                        frames[frame]);
}

void set_up_aga_sprites(u16 ctl, u16 con3) {
    set_up_aga(0x0210);
    write(CustomChips::FMODE, 0x000F);
    write(CustomChips::BPLCON3, con3);
    for (u32 sprite : {0u, 2u, 4u, 6u}) {
        const u32 regs = CustomChips::SPR0POS + sprite * 8;
        write(regs, 0x0040 + sprite * 0x10);
        write(regs + 2, ctl);
        write(regs + 6, 0x0F0F);
        write(regs + 4, 0xF0F0);
    }
    for (u32 frame = 0; frame < kFrames; ++frame) {
        fetch_aga(frame);
    }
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
    set_up_beam();
    time_stage("beam: copper, fetches, sprites", [](u32 frame) { run_beam(frame); });
    // A program that reads CLXDAT once a frame, with CLXCON 0 and with
    // planes that rarely match.
    chips.want_collisions();
    time_stage("beam with collisions, CLXCON 0", [](u32 frame) {
        run_beam(frame);
        (void)chips.read_word(CustomChips::CLXDAT, VideoNow{});
    });
    write(CustomChips::CLXCON, 0x0FFF);
    time_stage("beam with collisions, CLXCON 0FFF", [](u32 frame) {
        run_beam(frame);
        (void)chips.read_word(CustomChips::CLXDAT, VideoNow{});
    });
    chips.stop_collisions();
    time_stage("line_collisions of every line, none known", [](u32 frame) {
        u16 found = 0;
        for (u32 line = 0; line < frames[frame].lines; ++line) {
            found |= line_collisions(frames[frame].bitplanes[line], frames[frame].sprites[line],
                                     0x0FFF);
        }
        asm volatile("" : : "r"(found) : "memory");
    });
    write(CustomChips::DMACON, 0x0080);
    for (u32 frame = 0; frame < kFrames; ++frame) {
        fetch(frame);
    }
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
    display.set_shadow(shadow, u64{kScreenWidth} * kScreenHeight, dirty, kScreenHeight);
    // Covering and uncovering marks the chip set picture stale, so the next
    // draw enters it with the shadow and clears the back buffer.
    display.set_covered(true);
    display.set_covered(false);
    time_stage("draw into the back buffer", [](u32 frame) {
        show([frame](auto put, bool) {
            for (u32 row = 0; row < kHeight; ++row) {
                (void)put(row, rows_rgb[frame][row]);
            }
        });
    });
    time_stage("present a whole box", [](u32) {
        for (u32 y = 0; y < kScreenHeight; ++y) {
            dirty[y] = 1;
        }
        (void)display.present_chipset_if_idle();
    });
    set_up_aga(0x0210);
    for (u32 frame = 0; frame < kFrames; ++frame) {
        fetch_aga(frame);
    }
    time_stage("AGA 8 planes: comparing the rows", [](u32 frame) {
        for (u32 row = 0; row < kHeight; ++row) {
            (void)tracker.changed(row, line_of(frame, row), planes_of(frame, row));
        }
    });
    time_stage("AGA 8 planes: window_row", [](u32 frame) {
        for (u32 row = 0; row < kHeight; ++row) {
            window_row(line_of(frame, row), planes_of(frame, row), kWindow, row_rgb);
            asm volatile("" : : : "memory");
        }
    });
    set_up_aga(0x0A10);
    for (u32 frame = 0; frame < kFrames; ++frame) {
        fetch_aga(frame);
    }
    time_stage("AGA HAM8: window_row", [](u32 frame) {
        for (u32 row = 0; row < kHeight; ++row) {
            window_row(line_of(frame, row), planes_of(frame, row), kWindow, row_rgb);
            asm volatile("" : : : "memory");
        }
    });
    set_up_aga_sprites(0, 0x0C00);
    time_stage("AGA 64-pixel sprites, lores: window_row", [](u32 frame) {
        for (u32 row = 0; row < kHeight; ++row) {
            window_row(line_of(frame, row), planes_of(frame, row), kWindow, row_rgb,
                       frames[frame].sprites[kWindow.first_line + row]);
            asm volatile("" : : : "memory");
        }
    });
    set_up_aga_sprites(0x0018, 0x0CC0);
    time_stage("AGA 64-pixel sprites, SHRES: window_row", [](u32 frame) {
        for (u32 row = 0; row < kHeight; ++row) {
            window_row(line_of(frame, row), planes_of(frame, row), kWindow, row_rgb,
                       frames[frame].sprites[kWindow.first_line + row]);
            asm volatile("" : : : "memory");
        }
    });
    time_stage("AGA sprites: line_collisions", [](u32 frame) {
        u16 found = 0;
        for (u32 line = 0; line < frames[frame].lines; ++line) {
            found |= line_collisions(frames[frame].bitplanes[line], frames[frame].sprites[line],
                                     0x0FFF, 0, 0x00C3);
        }
        asm volatile("" : : "r"(found) : "memory");
    });
}
