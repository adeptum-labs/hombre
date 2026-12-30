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

// Exec with every native library, device and resource in it.

#include "libs/audio_device/audio_device.hpp"
#include "libs/battclock_resource/battclock_resource.hpp"
#include "libs/bsdsocket/bsdsocket.hpp"
#include "libs/cia_resource/cia_resource.hpp"
#include "libs/sombrero/reaction/reaction.hpp"
#include "libs/console_device/console_device.hpp"
#include "libs/cybergraphics/cybergraphics.hpp"
#include "libs/diskfont/diskfont.hpp"
#include "libs/dos/con_handler.hpp"
#include "libs/dos/dos.hpp"
#include "libs/expansion_library/expansion_library.hpp"
#include "libs/gadtools/gadtools.hpp"
#include "libs/gameport_device/gameport_device.hpp"
#include "libs/graphics/graphics.hpp"
#include "libs/icon/icon.hpp"
#include "libs/image_dt/image_dt.hpp"
#include "libs/input_device/input_device.hpp"
#include "libs/intuition/intuition.hpp"
#include "libs/keyboard_device/keyboard_device.hpp"
#include "libs/keymap_library/keymap_library.hpp"
#include "libs/layers/layers.hpp"
#include "libs/mathffp_library/mathffp_library.hpp"
#include "libs/mathieeesingbas_library/mathieeesingbas_library.hpp"
#include "libs/picasso96/picasso96.hpp"
#include "libs/picture_dt/picture_dt.hpp"
#include "libs/potgo_resource/potgo_resource.hpp"
#include "libs/scsi_device/scsi_device.hpp"
#include "libs/timer_device/timer_device.hpp"
#include "libs/utility/utility.hpp"
#include "libs/version_library/version_library.hpp"
#include "libs/workbench/workbench.hpp"
#include "exec_rig.hpp"
#include "ofs_writer.hpp"

#include <cstring>

namespace exec_rig {

// Static storage, as the kernel keeps them.
TimerDevice g_timer;
AudioDevice g_audio;
ScsiDevice g_scsi;
ScsiDevice g_trackdisk;
DiskUnits g_floppy_units;
Utility g_utility;
Layers g_layers;
VersionLibrary g_version;
ExpansionLibrary g_expansion;
MathIeeeSingBasLibrary g_math;
MathFfpLibrary g_mathffp;
BsdSocket g_bsdsocket;
BattClockResource g_battclock;
PotgoResource g_potgo;
CiaResource g_cia;
KeymapLibrary g_keymap;
ConsoleDevice g_console;
ConHandler g_con;
InputDevice g_input;
GameportDevice g_gameport;
KeyboardDevice g_keyboard;
Dos g_dos;
Icon g_icon;
DisplayState g_display;
Graphics g_graphics;
DiskFont g_diskfont;
Intuition g_intuition;
GadTools g_gadtools;
reaction::Reaction g_reaction;
CyberGraphics g_cybergraphics;
Picasso96 g_picasso96;
PictureDataType g_picture;
ImageDataType g_images;
Workbench g_workbench;

// A whole DD floppy whose byte at an offset tells its sector.
std::vector<u8> make_floppy_image() {
    std::vector<u8> image(901120);
    for (usize i = 0; i < image.size(); ++i) {
        image[i] = static_cast<u8>((i / 512) & 0xFF);
    }
    return image;
}

bool read_floppy(void* ctx, u64 sector, u8* out) {
    const std::vector<u8>& image = *static_cast<const std::vector<u8>*>(ctx);
    if (sector >= image.size() / 512) {
        return false;
    }
    std::memcpy(out, image.data() + sector * 512, 512);
    return true;
}

void name_product(DiskUnit& unit, const char* name) {
    for (usize i = 0; i < sizeof(unit.product) - 1 && name[i] != '\0'; ++i) {
        unit.product[i] = name[i];
    }
}

// What DF2: holds, and how often it was flushed.
std::vector<u8> g_writable_floppy;
u32 g_floppy_flushes = 0;

bool write_floppy(void* ctx, u64 sector, const u8* data) {
    std::vector<u8>& image = *static_cast<std::vector<u8>*>(ctx);
    if (sector >= image.size() / 512) {
        return false;
    }
    std::memcpy(image.data() + sector * 512, data, 512);
    return true;
}

bool flush_floppy(void*) {
    ++g_floppy_flushes;
    return true;
}

// DF0: holds a protected floppy, DF1: none, DF2: a writable one, as the test
// of trackdisk.device needs.
void make_floppy_units() {
    static std::vector<u8> image = make_floppy_image();
    g_floppy_units = DiskUnits{};
    g_floppy_units.count = 3;
    DiskUnit& df0 = g_floppy_units.unit[0];
    df0.ctx = &image;
    df0.read = &read_floppy;
    df0.sectors = image.size() / 512;
    df0.changes = 1;
    name_product(df0, "DF0");
    DiskUnit& df1 = g_floppy_units.unit[1];
    df1.read = &read_floppy;
    name_product(df1, "DF1");
    g_writable_floppy = image;
    g_floppy_flushes = 0;
    DiskUnit& df2 = g_floppy_units.unit[2];
    df2.ctx = &g_writable_floppy;
    df2.read = &read_floppy;
    df2.write = &write_floppy;
    df2.flush = &flush_floppy;
    df2.sectors = g_writable_floppy.size() / 512;
    df2.changes = 1;
    name_product(df2, "DF2");
}

u64 clock_at_zero(void*) {
    return 0;
}

void make_every_library(Rig& r) {
    static std::vector<u8> image = build_adf("Cover", false, {});
    static AdfVolume volume;
    CHECK(adf_mount(image.data(), image.size(), volume) == FsError::Ok);
    CHECK(g_timer.init(r.m, g_exec));
    CHECK(g_audio.init(r.m, g_exec));
    CHECK(g_scsi.init(r.m, g_exec, nullptr));
    make_floppy_units();
    CHECK(g_trackdisk.init(r.m, g_exec, &g_floppy_units, "trackdisk.device", true));
    CHECK(g_utility.init(r.m, g_exec));
    CHECK(g_layers.init(r.m, g_exec));
    CHECK(g_version.init(r.m, g_exec));
    CHECK(g_math.init(r.m, g_exec));
    CHECK(g_mathffp.init(r.m, g_exec));
    CHECK(g_bsdsocket.init(r.m, g_exec));
    CHECK(g_expansion.init(r.m, g_exec));
    CHECK(g_battclock.init(r.m, g_exec, &clock_at_zero, nullptr));
    CHECK(g_potgo.init(r.m, g_exec, nullptr, nullptr));
    CHECK(g_cia.init(r.m, g_exec, CiaResource::Host{}));
    CHECK(g_keymap.init(r.m, g_exec));
    CHECK(g_console.init(r.m, g_exec, g_keymap));
    CHECK(g_input.init(r.m, g_exec));
    CHECK(g_gameport.init(r.m, g_exec, [](void*, u32) { return u8{0}; }, nullptr));
    CHECK(g_keyboard.init(r.m, g_exec,
                          [](void*, u8 (&matrix)[16]) { __builtin_memset(matrix, 0, 16); },
                          nullptr));
    CHECK(g_dos.init(r.m, g_exec, volume, nullptr, nullptr));
    CHECK(g_icon.init(r.m, g_exec, g_dos));
    CHECK(g_graphics.init(r.m, g_exec, g_display));
    CHECK(g_diskfont.init(r.m, g_exec, g_dos, g_graphics));
    CHECK(g_intuition.init(r.m, g_exec, g_graphics, g_display));
    g_icon.set_drawing(&g_graphics, &g_intuition);
    g_console.set_display(g_graphics, g_intuition);
    g_con = ConHandler{};
    g_con.init(r.m, g_exec, g_intuition, g_console, g_keymap);
    g_dos.set_con_handler(&g_con);
    CHECK(g_gadtools.init(r.m, g_exec, g_graphics));
    CHECK(g_reaction.init(r.m, g_exec, g_intuition, g_graphics));
    CHECK(g_cybergraphics.init(r.m, g_exec, g_graphics));
    CHECK(g_picasso96.init(r.m, g_exec, g_graphics, g_intuition));
    CHECK(g_picture.init(r.m, g_exec, g_graphics, g_intuition));
    CHECK(g_images.init(r.m, g_exec, g_intuition, g_dos));
    CHECK(g_workbench.init(r.m, g_exec, g_dos, g_graphics, g_intuition, g_gadtools, g_icon));
}

}  // namespace exec_rig
