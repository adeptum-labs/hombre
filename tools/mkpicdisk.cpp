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

// Host only: writes the picture disks the boot checks mount.
//
//   mkpicdisk <out.adf>
//   mkpicdisk --large <out.adf>
//   mkpicdisk --image-datatypes <out.adf>
//   mkpicdisk --backdrops <dir>
//   mkpicdisk --list-view <dir>
//
// An OFS volume named Pics whose drawer Pics holds sixteen small IFF ILBM
// pictures, Pic01.ilbm to Pic16.ilbm, plain, and Zz.ilbm, rings of three
// planes packed with ByteRun1. Zz.ilbm sorts last, so a file requester of
// ten rows shows it only when scrolled to its end.
//
// With --large, the disk the MultiView boot check mounts: an OFS volume
// named BigPics holding Large.ilbm, 1024 by 768 pixels of five planes
// packed with ByteRun1, larger than the screen either way: bands of 32
// pens across, crossed by a diagonal stripe and a ring about its middle.
//
// With --image-datatypes, the disk the png.datatype and jpeg.datatype boot
// check mounts: an OFS volume named Images holding Gradient.png, 640 by 480
// pixels of a 256 colour palette whose first colour the tRNS chunk makes
// clear, and Photo.jpg, a baseline JPEG. The PNG's zlib stream is stored
// blocks, and only its bottom right corner, 48 columns by 32 rows, is
// clear, so that loading it yields while the file is read, while its
// pixels are scanned for alpha and while they are written into the object.
//
// With --backdrops, the files the backdrop boot check copies into its hard
// disk: Tile.png, a 16 by 16 pixel picture with an alpha channel, Photo.jpg,
// True.ilbm, a 24 plane picture of true colour, and the two WBPattern prefs
// files that name them for the root window and the drawers.
//
// With --png-icons, the icons the PNG icon boot check mounts: Disk.info, a
// dual 32 by 24 PNG drawer icon, wbpng.info, a dual PNG tool icon, and
// Hello.info, a single PNG icon without an icOn chunk.
//
// With --list-view, the Disk.info the list view boot check mounts: a dual
// 32 by 24 PNG drawer icon whose DrawerData names a 400 by 200 window at
// 40, 40 that shows every file by name in a list, with a TOOLBAR tool type
// for the buttons the check clicks.

#include "ofs_writer.hpp"
#include "../common/libs/icon/icon_png.hpp"
#include "../tests/image_fixtures.hpp"
#include "../tests/png_icon_fixtures.hpp"
#include "../tests/png_writer.hpp"

#include <cstdio>
#include <exception>
#include <stdexcept>
#include <string>
#include <vector>

using namespace hombre;
using namespace hombre::png_icon_fixtures;

namespace {

using namespace hombre::png_writer;

void chunk(std::vector<u8>& f, const char* id, const std::vector<u8>& data) {
    f.insert(f.end(), id, id + 4);
    be32(f, static_cast<u32>(data.size()));
    f.insert(f.end(), data.begin(), data.end());
    if (data.size() % 2 != 0) {
        f.push_back(0);
    }
}

// A 640 by 480 gradient over a palette of 15 by 17 colours and colour 0,
// which is clear and fills the bottom right corner, 48 columns by 32 rows.
std::vector<u8> gradient_png() {
    constexpr u32 width = 640;
    constexpr u32 height = 480;
    constexpr u32 across = 15;
    constexpr u32 down = 17;
    std::vector<u8> raw;
    raw.reserve(height * (1 + width));
    for (u32 y = 0; y < height; ++y) {
        raw.push_back(0);  // filter: none
        for (u32 x = 0; x < width; ++x) {
            const bool clear = x >= width - 48 && y >= height - 32;
            raw.push_back(clear ? 0 : static_cast<u8>(1 + x * across / width * down +
                                                      y * down / height));
        }
    }

    std::vector<u8> ihdr;
    be32(ihdr, width);
    be32(ihdr, height);
    ihdr.push_back(8);  // bit depth
    ihdr.push_back(3);  // colour type: palette
    ihdr.push_back(0);
    ihdr.push_back(0);
    ihdr.push_back(0);

    std::vector<u8> palette = {0, 0, 0};
    for (u32 i = 0; i < across * down; ++i) {
        const u32 column = i / down;
        const u32 row = i % down;
        palette.push_back(static_cast<u8>(column * 255 / (across - 1)));
        palette.push_back(static_cast<u8>(row * 255 / (down - 1)));
        palette.push_back(static_cast<u8>((column * 3 + row * 5) * 255 / (3 * 14 + 5 * 16)));
    }

    std::vector<u8> png = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    chunk_png(png, "IHDR", ihdr);
    chunk_png(png, "PLTE", palette);
    // Colour 0 is clear, the others opaque.
    chunk_png(png, "tRNS", std::vector<u8>{0});
    chunk_png(png, "IDAT", stored_zlib(raw));
    chunk_png(png, "IEND", std::vector<u8>());
    return png;
}

// A 16 by 16 pixel picture of true colour and an alpha channel: red across,
// green down, blue from both, the left half translucent and the top left
// corner clear.
std::vector<u8> tile_png() {
    constexpr u32 width = 16;
    constexpr u32 height = 16;
    std::vector<u8> raw;
    raw.reserve(height * (1 + width * 4));
    for (u32 y = 0; y < height; ++y) {
        raw.push_back(0);  // filter: none
        for (u32 x = 0; x < width; ++x) {
            raw.push_back(static_cast<u8>(x * 255 / (width - 1)));
            raw.push_back(static_cast<u8>(y * 255 / (height - 1)));
            raw.push_back(static_cast<u8>((x + y) * 255 / (width + height - 2)));
            const bool clear = x < 2 && y < 2;
            raw.push_back(clear ? 0 : (x < width / 2 ? 128 : 255));
        }
    }
    std::vector<u8> ihdr;
    be32(ihdr, width);
    be32(ihdr, height);
    ihdr.push_back(8);  // bit depth
    ihdr.push_back(6);  // colour type: RGBA
    ihdr.push_back(0);
    ihdr.push_back(0);
    ihdr.push_back(0);
    std::vector<u8> png = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    chunk_png(png, "IHDR", ihdr);
    chunk_png(png, "IDAT", stored_zlib(raw));
    chunk_png(png, "IEND", std::vector<u8>());
    return png;
}

// ByteRun1: runs of three or more as repeats, the rest as literals.
std::vector<u8> byte_run(const std::vector<u8>& row) {
    std::vector<u8> out;
    usize i = 0;
    while (i < row.size()) {
        usize run = 1;
        while (i + run < row.size() && row[i + run] == row[i] && run < 128) {
            ++run;
        }
        if (run >= 3) {
            out.push_back(static_cast<u8>(257 - run));
            out.push_back(row[i]);
            i += run;
            continue;
        }
        usize literal = 0;
        while (i + literal < row.size() && literal < 128) {
            usize same = 1;
            while (i + literal + same < row.size() &&
                   row[i + literal + same] == row[i + literal] && same < 3) {
                ++same;
            }
            if (same >= 3) {
                break;
            }
            ++literal;
        }
        out.push_back(static_cast<u8>(literal - 1));
        out.insert(out.end(), row.begin() + static_cast<long>(i),
                   row.begin() + static_cast<long>(i + literal));
        i += literal;
    }
    return out;
}

// An ILBM of width by height pixels of planes planes, its pen at x, y
// from pen(x, y), plain or packed.
template <typename Pen>
std::vector<u8> ilbm(u32 width, u32 height, u32 planes, bool packed, Pen pen) {
    std::vector<u8> header;
    be16(header, width);
    be16(header, height);
    be16(header, 0);
    be16(header, 0);
    header.push_back(static_cast<u8>(planes));
    header.push_back(0);                   // no mask
    header.push_back(packed ? 1 : 0);      // ByteRun1 or none
    header.push_back(0);
    be16(header, 0);
    header.push_back(10);
    header.push_back(11);
    be16(header, 320);
    be16(header, 200);
    std::vector<u8> colors;
    for (u32 c = 0; c < (1u << planes); ++c) {
        colors.push_back(static_cast<u8>((c * 53) & 0xF0));
        colors.push_back(static_cast<u8>((c * 97) & 0xF0));
        colors.push_back(static_cast<u8>((255 - c * 37) & 0xF0));
    }
    const u32 row_bytes = (width + 15) / 16 * 2;
    std::vector<u8> body;
    for (u32 y = 0; y < height; ++y) {
        for (u32 p = 0; p < planes; ++p) {
            std::vector<u8> row(row_bytes, 0);
            for (u32 x = 0; x < width; ++x) {
                if (((pen(x, y) >> p) & 1) != 0) {
                    row[x / 8] = static_cast<u8>(row[x / 8] | (0x80 >> (x & 7)));
                }
            }
            if (packed) {
                const std::vector<u8> run = byte_run(row);
                body.insert(body.end(), run.begin(), run.end());
            } else {
                body.insert(body.end(), row.begin(), row.end());
            }
        }
    }
    std::vector<u8> form = {'I', 'L', 'B', 'M'};
    chunk(form, "BMHD", header);
    chunk(form, "CMAP", colors);
    chunk(form, "BODY", body);
    std::vector<u8> file = {'F', 'O', 'R', 'M'};
    be32(file, static_cast<u32>(form.size()));
    file.insert(file.end(), form.begin(), form.end());
    return file;
}

// An ILBM of width by height pixels of true colour: planes 0 to 7 hold red
// from the least significant bit, 8 to 15 green and 16 to 23 blue.
template <typename Pixel>
std::vector<u8> true_colour_ilbm(u32 width, u32 height, Pixel pixel) {
    constexpr u32 kPlanes = 24;
    std::vector<u8> header;
    be16(header, width);
    be16(header, height);
    be16(header, 0);
    be16(header, 0);
    header.push_back(kPlanes);
    header.push_back(0);  // no mask
    header.push_back(0);  // plain rows
    header.push_back(0);
    be16(header, 0);
    header.push_back(10);
    header.push_back(11);
    be16(header, 320);
    be16(header, 200);
    const u32 row_bytes = (width + 15) / 16 * 2;
    std::vector<u8> body;
    for (u32 y = 0; y < height; ++y) {
        for (u32 plane = 0; plane < kPlanes; ++plane) {
            std::vector<u8> row(row_bytes, 0);
            for (u32 x = 0; x < width; ++x) {
                const u32 rgb = pixel(x, y);
                const u32 channel = plane < 8 ? (rgb >> 16) & 0xFF
                                    : (plane < 16 ? (rgb >> 8) & 0xFF : rgb & 0xFF);
                if (((channel >> (plane % 8)) & 1) != 0) {
                    row[x / 8] = static_cast<u8>(row[x / 8] | (0x80 >> (x & 7)));
                }
            }
            body.insert(body.end(), row.begin(), row.end());
        }
    }
    std::vector<u8> form = {'I', 'L', 'B', 'M'};
    chunk(form, "BMHD", header);
    chunk(form, "BODY", body);
    std::vector<u8> file = {'F', 'O', 'R', 'M'};
    be32(file, static_cast<u32>(form.size()));
    file.insert(file.end(), form.begin(), form.end());
    return file;
}

// The PTRN chunk of a WBPattern prefs file naming a picture for which.
std::vector<u8> picture_chunk(u16 which, const std::string& name) {
    std::vector<u8> data(16, 0);  // the four reserved longs
    be16(data, which);
    be16(data, 0);  // flags: a picture, no WBPF_PATTERN
    data.push_back(0);  // revision
    data.push_back(0);  // depth
    be16(data, static_cast<u32>(name.size()) + 1);
    data.insert(data.end(), name.begin(), name.end());
    data.push_back(0);
    return data;
}

// WBPattern's prefs with the pictures the root window and the drawers show.
std::vector<u8> backdrop_prefs(const std::string& root, const std::string& drawer) {
    std::vector<u8> form = {'P', 'R', 'E', 'F'};
    chunk(form, "PTRN", picture_chunk(0, root));
    chunk(form, "PTRN", picture_chunk(1, drawer));
    std::vector<u8> file = {'F', 'O', 'R', 'M'};
    be32(file, static_cast<u32>(form.size()));
    file.insert(file.end(), form.begin(), form.end());
    return file;
}

// A width by height picture of one colour, its four 8 by 8 corners clear.
std::vector<u8> icon_picture(u32 width, u32 height, u32 colour) {
    std::vector<u8> rgba(static_cast<usize>(width) * height * 4);
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < width; ++x) {
            u8* pixel = rgba.data() + (static_cast<usize>(y) * width + x) * 4;
            const bool corner = (x < 8 || x + 8 >= width) && (y < 8 || y + 8 >= height);
            pixel[0] = static_cast<u8>(colour >> 16);
            pixel[1] = static_cast<u8>(colour >> 8);
            pixel[2] = static_cast<u8>(colour);
            pixel[3] = corner ? 0 : 255;
        }
    }
    return rgba;
}

void write_file(const std::string& path, const std::vector<u8>& data) {
    std::FILE* out = std::fopen(path.c_str(), "wb");
    if (out == nullptr) {
        throw std::runtime_error("cannot write " + path);
    }
    // The file is closed whether or not every byte went out; fclose
    // flushes what is buffered and can fail too.
    const bool written = std::fwrite(data.data(), 1, data.size(), out) == data.size();
    const bool closed = std::fclose(out) == 0;
    if (!written || !closed) {
        throw std::runtime_error("cannot write " + path);
    }
}

}

int main(int argc, char** argv) {
    const bool large = argc == 3 && std::string(argv[1]) == "--large";
    const bool images = argc == 3 && std::string(argv[1]) == "--image-datatypes";
    const bool backdrops = argc == 3 && std::string(argv[1]) == "--backdrops";
    const bool png_icons = argc == 3 && std::string(argv[1]) == "--png-icons";
    const bool list_view = argc == 3 && std::string(argv[1]) == "--list-view";
    if (argc != 2 && !large && !images && !backdrops && !png_icons && !list_view) {
        std::fprintf(stderr,
                     "usage: mkpicdisk [--large|--image-datatypes] <out.adf>\n"
                     "       mkpicdisk --backdrops <dir>\n"
                     "       mkpicdisk --png-icons <dir>\n"
                     "       mkpicdisk --list-view <dir>\n");
        return 2;
    }
    const char* path = argv[argc - 1];
    try {
        if (list_view) {
            std::string dir = path;
            if (dir.empty() || dir.back() != '/') {
                dir += '/';
            }
            IconChunk disk_icon;
            disk_icon.num(hombre::icon_png::attr::Type, 1)
                .num(hombre::icon_png::attr::DrawerX, 40)
                .num(hombre::icon_png::attr::DrawerY, 40)
                .num(hombre::icon_png::attr::DrawerWidth, 400)
                .num(hombre::icon_png::attr::DrawerHeight, 200)
                .num(hombre::icon_png::attr::DrawerFlags2, 2)
                .num(hombre::icon_png::attr::ViewModes, 2)
                .text(hombre::icon_png::attr::ToolType, "TOOLBAR");
            write_file(dir + "Disk.info",
                       png_icon(32, 24, icon_picture(32, 24, 0xFFFFFF),
                                icon_picture(32, 24, 0x000000), &disk_icon));
            return 0;
        }
        if (png_icons) {
            std::string dir = path;
            if (dir.empty() || dir.back() != '/') {
                dir += '/';
            }
            IconChunk disk_icon;
            disk_icon.num(hombre::icon_png::attr::Type, 1)
                .num(hombre::icon_png::attr::DrawerX, 40)
                .num(hombre::icon_png::attr::DrawerY, 40)
                .num(hombre::icon_png::attr::DrawerWidth, 320)
                .num(hombre::icon_png::attr::DrawerHeight, 150);
            write_file(dir + "Disk.info",
                       png_icon(32, 24, icon_picture(32, 24, 0xFFFFFF),
                                icon_picture(32, 24, 0x000000), &disk_icon));
            IconChunk tool_icon;
            tool_icon.num(hombre::icon_png::attr::Type, 3)
                .num(hombre::icon_png::attr::StackSize, 8192)
                .text(hombre::icon_png::attr::ToolType, "DONOTWAIT");
            write_file(dir + "wbpng.info",
                       png_icon(32, 24, icon_picture(32, 24, 0xFF00FF),
                                icon_picture(32, 24, 0x00FFFF), &tool_icon));
            write_file(dir + "Hello.info",
                       png_icon(32, 24, icon_picture(32, 24, 0xFFFF00), {}, nullptr));
            return 0;
        }
        if (backdrops) {
            std::string dir = path;
            if (dir.empty() || dir.back() != '/') {
                dir += '/';
            }
            write_file(dir + "Tile.png", tile_png());
            write_file(dir + "Photo.jpg",
                       std::vector<u8>(image_fixtures::b444_jpg_file,
                                       image_fixtures::b444_jpg_file +
                                           sizeof image_fixtures::b444_jpg_file));
            write_file(dir + "True.ilbm", true_colour_ilbm(32, 16, [](u32 x, u32 y) {
                           return ((x * 255 / 31) << 16) | ((y * 255 / 15) << 8) |
                                  ((x + y) * 255 / 46);
                       }));
            write_file(dir + "WBPattern.prefs",
                       backdrop_prefs("DH0:Pics/Tile.png", "DH0:Pics/Photo.jpg"));
            write_file(dir + "Pictures.prefs",
                       backdrop_prefs("DH0:Pics/True.ilbm", "DH0:Pics/Tile.png"));
            return 0;
        }
        std::vector<AdfFile> files;
        if (large) {
            files.push_back({"Large.ilbm", ilbm(1024, 768, 5, true, [](u32 x, u32 y) {
                                 const i32 dx = static_cast<i32>(x) - 512;
                                 const i32 dy = static_cast<i32>(y) - 384;
                                 const i32 d2 = dx * dx + dy * dy;
                                 if (d2 > 200 * 200 && d2 < 216 * 216) {
                                     return 31u;
                                 }
                                 if ((x + y) % 256 < 12) {
                                     return 1u;
                                 }
                                 return (x / 32) % 32;
                             })});
        }
        if (images) {
            files.push_back({"Gradient.png", gradient_png()});
            files.push_back({"Photo.jpg",
                             std::vector<u8>(image_fixtures::b444_jpg_file,
                                             image_fixtures::b444_jpg_file +
                                                 sizeof image_fixtures::b444_jpg_file)});
        }
        for (u32 n = 1; !large && !images && n <= 16; ++n) {
            char name[32];
            std::snprintf(name, sizeof name, "Pics/Pic%02u.ilbm", n);
            files.push_back({name, ilbm(16, 16, 2, false, [n](u32 x, u32 y) {
                                 return (x / 4 + y / 4 + n) % 4;
                             })});
        }
        if (!large && !images) {
            files.push_back({"Pics/Zz.ilbm", ilbm(48, 48, 3, true, [](u32 x, u32 y) {
                                 const i32 dx = static_cast<i32>(x) - 24;
                                 const i32 dy = static_cast<i32>(y) - 24;
                                 return static_cast<u32>((dx * dx + dy * dy) / 40) % 8;
                             })});
        }
        const std::vector<u8> image =
            build_adf(large ? "BigPics" : images ? "Images" : "Pics", false, files);
        std::FILE* out = std::fopen(path, "wb");
        if (out == nullptr || std::fwrite(image.data(), 1, image.size(), out) != image.size()) {
            std::fprintf(stderr, "mkpicdisk: cannot write %s\n", path);
            return 1;
        }
        std::fclose(out);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "mkpicdisk: %s\n", e.what());
        return 1;
    }
    return 0;
}
