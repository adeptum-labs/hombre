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

#include "abi/hombre_patch.h"
#include "libs/chrome/chrome.hpp"
#include "libs/chrome_palette.hpp"
#include "libs/display_modes.hpp"
#include "libs/dos/dos.hpp"
#include "libs/exec/exec.hpp"
#include "libs/gadtools/gadtools.hpp"
#include "libs/graphics/graphics.hpp"
#include "libs/icon/icon.hpp"
#include "libs/icon/icon_internal.hpp"
#include "libs/icon/icon_png.hpp"
#include "libs/intuition/intuition.hpp"
#include "libs/workbench/workbench.hpp"
#include "toolbar_icons.hpp"
#include "image/decode.hpp"
#include "image/remap.hpp"
#include "check.hpp"
#include "guest_rig.hpp"
#include "image_fixtures.hpp"
#include "ofs_writer.hpp"
#include "png_icon_fixtures.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using namespace guest_rig;
using namespace hombre::png_icon_fixtures;
namespace icon_tag = hombre::icon_detail::tag;

namespace {

constexpr u32 kCall = 0x1800;
constexpr u32 kStack = 0x8000;
constexpr u32 kData = 0x9000;  // test structures and strings up to 0xFFFF
constexpr u32 kFreeStart = 0x10000;

constexpr u8 kWBDisk = 1;
constexpr u8 kWBDrawer = 2;
constexpr u8 kWBTool = 3;
constexpr u8 kWBProject = 4;
constexpr u8 kWBGarbage = 5;
constexpr u32 kNoIconPosition = 0x80000000;
// An icon's .info keeps the corner of the frame round its image. The places
// in these tests are the image's own.
constexpr u32 kFrameLeft = 4;
constexpr u32 kFrameTop = 3;
constexpr u32 framed(u32 place, u32 frame) {
    return place == kNoIconPosition ? place : place - frame;
}
constexpr i32 kDefaultDrawerWidth = 320;
constexpr i32 kDefaultDrawerHeight = 160;
constexpr u32 kMinimumDrawerWidth = 90;
constexpr u32 kMinimumDrawerHeight = 56;

// struct Menu and struct MenuItem
constexpr u32 mu_NextMenu = 0;
constexpr u32 mu_Flags = 12;
constexpr u32 mu_MenuName = 14;
constexpr u32 mu_FirstItem = 18;
constexpr u32 mi_NextItem = 0;
constexpr u32 mi_Flags = 12;
constexpr u32 mi_MutualExclude = 14;
constexpr u32 mi_ItemFill = 18;
constexpr u32 mi_SubItem = 28;
constexpr u16 MENUENABLED = 0x0001;
constexpr u16 ITEMTEXT = 0x0002;
constexpr u16 ITEMENABLED = 0x0010;
constexpr u16 CHECKIT = 0x0001;
constexpr u16 MENUTOGGLE = 0x0008;
constexpr u16 CHECKED = 0x0100;
constexpr u32 it_IText = 12;

// struct DiskObject and its DrawerData's NewWindow
constexpr u32 do_Gadget = 4;
constexpr u32 do_Type = 48;
constexpr u32 do_DefaultTool = 50;
constexpr u32 do_ToolTypes = 54;
constexpr u32 do_CurrentX = 58;
constexpr u32 do_CurrentY = 62;
constexpr u32 do_DrawerData = 66;
constexpr u32 do_StackSize = 74;
constexpr u32 dd_Flags = 56;

// Window > Toolbar, the last item of the Window menu.
constexpr u32 kToolbarItem = 9;
constexpr u32 toolbar_pick() { return 1 | (kToolbarItem << 5) | (31 << 11); }

// struct WBStartup and struct WBArg
constexpr u32 sm_Process = 20;
constexpr u32 sm_Segment = 24;
constexpr u32 sm_NumArgs = 28;
constexpr u32 sm_ToolWindow = 32;
constexpr u32 sm_ArgList = 36;
constexpr u32 WBStartup_SIZEOF = 40;
constexpr u32 wa_Lock = 0;
constexpr u32 wa_Name = 4;

// struct AppMessage
constexpr u32 am_Type = 20;
constexpr u32 am_UserData = 22;
constexpr u32 am_ID = 26;
constexpr u32 am_NumArgs = 30;
constexpr u32 am_ArgList = 34;
constexpr u32 am_Version = 38;
constexpr u32 am_Class = 40;
constexpr u32 am_MouseX = 42;
constexpr u32 am_MouseY = 44;
constexpr u32 am_Seconds = 46;
constexpr u32 am_Micros = 50;
constexpr u32 am_Reserved = 54;

// The private struct IPrefs passes WBConfig for the icon and system fonts.
constexpr u32 fc_TextAttr = 0;
constexpr u32 fc_TextFont = 4;
constexpr u32 fc_DrawMode = 8;
constexpr u32 fc_FrontPen = 10;
constexpr u32 fc_BackPen = 11;

// Static storage, as the kernel keeps them.
Jit g_jit;
Exec g_exec;
Dos g_dos;
Icon g_icon;
Graphics g_graphics;
Intuition g_intuition;
GadTools g_gadtools;
DisplayState g_display;

u32 logged_count(const std::string& text) {
    u32 count = 0;
    for (const std::string& line : g_lines) {
        if (line == text) {
            ++count;
        }
    }
    return count;
}

std::vector<u8> load_bytes(const char* path) {
    std::FILE* f = std::fopen(path, "rb");
    CHECK(f != nullptr);
    if (f == nullptr) {
        return {};
    }
    std::fseek(f, 0, SEEK_END);
    const long end = std::ftell(f);
    std::rewind(f);
    std::vector<u8> data(end > 0 ? static_cast<usize>(end) : 0);
    if (!data.empty()) {
        CHECK(std::fread(data.data(), 1, data.size(), f) == data.size());
    }
    std::fclose(f);
    return data;
}

struct FakeHighSource {
    static void read(void* ctx, HighFigures& out) {
        const HighFigures& f = *static_cast<const HighFigures*>(ctx);
        out.pool = f.pool;
        out.free = f.free;
        out.ram_disk = f.ram_disk;
        out.ram_spare = f.ram_spare;
        out.caches = f.caches;
    }
};

struct MemoryFigure {
    u64 milli = 0;
    u64 unit = 0;
};

MemoryFigure parse_memory_figure(const std::string& text) {
    const usize dot = text.find('.');
    CHECK(dot != std::string::npos && dot > 0);
    const usize space = text.find(' ', dot);
    CHECK(space != std::string::npos);
    CHECK_EQ(space - dot - 1, 3u);
    MemoryFigure f;
    for (usize i = 0; i < dot; ++i) {
        CHECK(text[i] >= '0' && text[i] <= '9');
        f.milli = f.milli * 10 + static_cast<u64>(text[i] - '0');
    }
    u64 fraction = 0;
    for (usize i = dot + 1; i < space; ++i) {
        CHECK(text[i] >= '0' && text[i] <= '9');
        fraction = fraction * 10 + static_cast<u64>(text[i] - '0');
    }
    f.milli = f.milli * 1000 + fraction;
    const std::string suffix = text.substr(space + 1);
    if (suffix == "KB") {
        f.unit = 1024;
    } else if (suffix == "MB") {
        f.unit = u64{1024} * 1024;
    } else if (suffix == "GB") {
        f.unit = u64{1024} * 1024 * 1024;
    } else {
        CHECK(false);
    }
    return f;
}

// --- the .info files of the test disk ------------------------------------

struct Info {
    std::vector<u8> bytes;

    void byte(u32 v) { bytes.push_back(static_cast<u8>(v)); }

    void word(u32 v) {
        byte(v >> 8);
        byte(v);
    }

    void u32v(u32 v) {
        word(v >> 16);
        word(v);
    }
};

void put_gadget(Info& f, u32 width, u32 height, u32 user_data = 1) {
    f.u32v(0);  // NextGadget
    f.word(0);  // LeftEdge
    f.word(0);  // TopEdge
    f.word(width);
    f.word(height);
    f.word(0);  // Flags
    f.word(1);  // Activation
    f.word(1);  // GadgetType
    f.u32v(1);  // GadgetRender
    f.u32v(0);  // SelectRender
    f.u32v(0);  // GadgetText
    f.u32v(0);  // MutualExclude
    f.u32v(0);  // SpecialInfo
    f.word(0);  // GadgetID
    f.u32v(user_data);  // UserData: WB_DISKREVISION
}

void put_image(Info& f, u32 width, u32 height, u32 depth, u32 rows) {
    f.word(0);  // LeftEdge
    f.word(0);  // TopEdge
    f.word(width);
    f.word(height);
    f.word(depth);
    f.u32v(1);  // ImageData
    f.byte((1u << depth) - 1);  // PlanePick
    f.byte(0);                  // PlaneOnOff
    f.u32v(0);                  // NextImage
    const u32 row_bytes = (width + 15) / 16 * 2;
    for (u32 i = 0; i < row_bytes * rows * depth; ++i) {
        f.byte((i * 37 + 11) & 0xFF);
    }
}

// The DiskObject every icon of the test disk starts with. drawer_data adds
// the old DrawerData NewWindow, default_tool a DefaultTool string after the
// image.
void put_header(Info& f, u8 type, i32 current_x, i32 current_y, bool drawer_data,
                bool default_tool, u32 revision = 1, bool tool_types = false) {
    f.word(0xE310);
    f.word(1);
    put_gadget(f, 32, 12, revision);
    f.byte(type);
    f.byte(0);
    f.u32v(default_tool ? 1 : 0);
    f.u32v(tool_types ? 1 : 0);
    f.u32v(framed(static_cast<u32>(current_x), kFrameLeft));
    f.u32v(framed(static_cast<u32>(current_y), kFrameTop));
    f.u32v(drawer_data ? 1 : 0);
    f.u32v(0);  // ToolWindow
    f.u32v(4096);
}

std::vector<u8> icon_info(u8 type, i32 current_x, i32 current_y) {
    Info f;
    put_header(f, type, current_x, current_y, false, false);
    put_image(f, 32, 12, 1, 12);
    return std::move(f.bytes);
}

std::vector<u8> drawer_icon_info(i32 current_x, i32 current_y, i32 left, i32 top, i32 width,
                                 i32 height, i32 scroll_x = 0, i32 scroll_y = 0,
                                 u32 dd_flags = 0, u32 revision = 1, u32 view_modes = 0,
                                 const std::vector<std::string>* tool_types = nullptr) {
    Info f;
    put_header(f, kWBDrawer, current_x, current_y, true, false, revision,
               tool_types != nullptr);
    // OldDrawerData: the NewWindow of the drawer.
    f.word(static_cast<u32>(left));
    f.word(static_cast<u32>(top));
    f.word(static_cast<u32>(width));
    f.word(static_cast<u32>(height));
    f.byte(0);   // DetailPen
    f.byte(1);   // BlockPen
    f.u32v(0);   // IDCMPFlags
    f.u32v(0);   // Flags
    f.u32v(0);   // FirstGadget
    f.u32v(0);   // CheckMark
    f.u32v(0);   // Title
    f.u32v(0);   // Screen
    f.u32v(0);   // BitMap
    f.word(0);   // MinWidth
    f.word(0);   // MinHeight
    f.word(0);   // MaxWidth
    f.word(0);   // MaxHeight
    f.word(1);   // Type: WBENCHSCREEN
    f.u32v(static_cast<u32>(scroll_x));  // CurrentX
    f.u32v(static_cast<u32>(scroll_y));  // CurrentY
    put_image(f, 32, 12, 2, 12);
    if (tool_types != nullptr) {
        f.u32v(static_cast<u32>((tool_types->size() + 1) * 4));
        for (const std::string& type : *tool_types) {
            f.u32v(static_cast<u32>(type.size()) + 1);
            f.bytes.insert(f.bytes.end(), type.begin(), type.end());
            f.byte(0);
        }
    }
    // The OS 2 disk revision follows the other parts.
    if (revision != 0) {
        f.u32v(dd_flags);        // dd_Flags
        f.word(view_modes);      // dd_ViewModes
    }
    return std::move(f.bytes);
}

std::vector<u8> project_info(const std::string& default_tool, i32 current_x, i32 current_y) {
    Info f;
    put_header(f, kWBProject, current_x, current_y, false, true);
    put_image(f, 32, 12, 1, 12);
    f.u32v(static_cast<u32>(default_tool.size()) + 1);
    f.bytes.insert(f.bytes.end(), default_tool.begin(), default_tool.end());
    f.byte(0);
    if (f.bytes.size() % 2 != 0) {
        f.byte(0);
    }
    return std::move(f.bytes);
}

// A project icon with both a default tool and tool types.
std::vector<u8> typed_project_info(const std::string& default_tool,
                                   const std::vector<std::string>& types, i32 stack,
                                   i32 current_x, i32 current_y) {
    Info f;
    f.word(0xE310);
    f.word(1);
    put_gadget(f, 32, 12);
    f.byte(kWBProject);
    f.byte(0);
    f.u32v(1);  // DefaultTool
    f.u32v(1);  // ToolTypes
    f.u32v(framed(static_cast<u32>(current_x), kFrameLeft));
    f.u32v(framed(static_cast<u32>(current_y), kFrameTop));
    f.u32v(0);  // DrawerData
    f.u32v(0);  // ToolWindow
    f.u32v(static_cast<u32>(stack));
    put_image(f, 32, 12, 1, 12);
    f.u32v(static_cast<u32>(default_tool.size()) + 1);
    f.bytes.insert(f.bytes.end(), default_tool.begin(), default_tool.end());
    f.byte(0);
    f.u32v(static_cast<u32>((types.size() + 1) * 4));
    for (const std::string& type : types) {
        f.u32v(static_cast<u32>(type.size()) + 1);
        f.bytes.insert(f.bytes.end(), type.begin(), type.end());
        f.byte(0);
    }
    return std::move(f.bytes);
}

// A hunk file whose code is one RTS.
std::vector<u8> hunk_rts() {
    std::vector<u8> out;
    auto put = [&](u32 v) {
        out.push_back(static_cast<u8>(v >> 24));
        out.push_back(static_cast<u8>(v >> 16));
        out.push_back(static_cast<u8>(v >> 8));
        out.push_back(static_cast<u8>(v));
    };
    for (u32 v : {1011u, 0u, 1u, 0u, 0u, 1u, 1001u, 1u, 0x4E750000u, 1010u}) {
        put(v);
    }
    return out;
}

std::vector<u8> text(const std::string& s) { return std::vector<u8>(s.begin(), s.end()); }

// A dual 24 by 16 PNG icon: magenta normal, cyan selected, the pattern's
// alpha. Type 0 leaves the type to the icon's object.
std::vector<u8> dual_png_icon(u32 type, bool has_place) {
    IconChunk icon;
    if (type != 0) {
        icon.num(icon_png::attr::Type, type);
    }
    if (has_place) {
        icon.num(icon_png::attr::IconX, 10 - kFrameLeft)
            .num(icon_png::attr::IconY, 10 - kFrameTop);
    }
    return png_icon(24, 16, pattern(24, 16, 0xFF00FF), pattern(24, 16, 0x00FFFF), &icon);
}

std::vector<u8> single_png_icon() {
    return png_icon(24, 16, pattern(24, 16, 0xFFFF00), {}, nullptr);
}

// A classic tool icon with an OS 3.5 colour image appended: four by two
// magenta pixels, frameless.
std::vector<u8> classic_colour_icon() {
    IffIcon colour;
    colour.chunk("FACE", face(4, 2, 1))
        .chunk("IMAG", imag(1, 0, 2, 2, 0, std::vector<u8>(8, 0),
                            {255, 0, 255, 0, 0, 0}));
    std::vector<u8> bytes = icon_info(kWBTool, 10, 10);
    const std::vector<u8> tail = colour.form();
    bytes.insert(bytes.end(), tail.begin(), tail.end());
    return bytes;
}

std::vector<AdfFile> test_files() {
    return {
        {"S/Startup-Sequence", text("echo hello\n")},
        {"Disk.info", icon_info(kWBDisk, static_cast<i32>(kNoIconPosition),
                                static_cast<i32>(kNoIconPosition))},
        {"Tools.info", drawer_icon_info(static_cast<i32>(kNoIconPosition),
                                        static_cast<i32>(kNoIconPosition), 30, 50, 300, 120)},
        {"Tools/Tool.info", icon_info(kWBTool, 100, 40)},
        {"Tools/Free.info", icon_info(kWBTool, static_cast<i32>(kNoIconPosition),
                                      static_cast<i32>(kNoIconPosition))},
        {"Tools/Put.info", icon_info(kWBTool, 20, 100)},
        {"Tools/Tiny", hunk_rts()},
        {"Tools/Proj.info", project_info("Tiny", 60, 80)},
        {"Tools/Proj", text("a project")},
        {"Utilities/Finder", hunk_rts()},
        {"Tools/Lost.info", project_info("Finder", 90, 80)},
        {"Tools/Lost", text("a project")},
        {"Tools/Up.info", project_info("/Tiny2", 120, 80)},
        {"Tools/Up", text("a project")},
        {"Tiny2", hunk_rts()},
        {"Tools/Sub.info", drawer_icon_info(200, 20, 60, 70, 200, 90)},
        {"Tools/Sub/Deep.info", icon_info(kWBTool, 10, 10)},
        {"Tools/Fake.info", icon_info(kWBDisk, 250, 10)},
        {"Tools/Fake/Inside.info", icon_info(kWBTool, 10, 10)},
        {"Png.info", drawer_icon_info(static_cast<i32>(kNoIconPosition),
                                      static_cast<i32>(kNoIconPosition), 40, 60, 300, 120)},
        {"Png/Dual", text("a dual icon")},
        {"Png/Dual.info", dual_png_icon(0, true)},
        {"Png/Single", text("a single icon")},
        {"Png/Single.info", single_png_icon()},
        {"Png/Tool", hunk_rts()},
        {"Png/Tool.info", dual_png_icon(kWBTool, false)},
    };
}

// Reads one block of the disk image a hard disk partition is served from.
bool read_image_block(void* ctx, u32 block, u8* out) {
    const std::vector<u8>& image = *static_cast<const std::vector<u8>*>(ctx);
    const usize at = static_cast<usize>(block) * 512;
    if (at + 512 > image.size()) {
        return false;
    }
    std::memcpy(out, image.data() + at, 512);
    return true;
}

// The shared rig with the native libraries over it and the Workbench's
// screen open and made the default one. A second drive after the floppy
// drives holds its image as a hard disk partition.
class Rig : public GuestRig {
public:
    explicit Rig(const std::vector<AdfFile>& files = test_files(),
                 std::vector<u8> second = {}, u32 second_drive = 1, u32 depth = 2,
                 u32 screen_height = 400, u32 mode_id = 0)
        : GuestRig(g_jit, g_exec),
          image_(build_adf("HombreTest", false, files)),
          second_image_(std::move(second)) {
        CHECK(g_exec.init(m, kFreeStart, kTestChipEnd, kTestGuestBytes));
        CHECK(adf_mount(image_.data(), image_.size(), volume) == FsError::Ok);
        if (second_image_.empty()) {
            CHECK(g_dos.init(m, g_exec, volume, nullptr, nullptr));
        } else {
            Drives drives;
            drives.volume[0] = &volume;
            drives.volume[second_drive] = &second_volume;
            if (second_drive < kFloppyDrives) {
                CHECK(adf_mount(second_image_.data(), second_image_.size(), second_volume) ==
                      FsError::Ok);
            } else {
                const BlockSource source{&second_image_, read_image_block, nullptr};
                CHECK(adf_mount_partition(source, 0, static_cast<u32>(second_image_.size() / 512),
                                          2, second_volume) == FsError::Ok);
                char* device = drives.info[second_drive].device;
                std::strcpy(device, "DH0");
                device[2] = static_cast<char>('0' + second_drive - kFloppyDrives);
            }
            CHECK(g_dos.init(m, g_exec, drives, nullptr, nullptr));
        }
        CHECK(g_icon.init(m, g_exec, g_dos));
        g_display = DisplayState{};
        CHECK(g_graphics.init(m, g_exec, g_display));
        CHECK(g_intuition.init(m, g_exec, g_graphics, g_display));
        g_icon.set_drawing(&g_graphics, &g_intuition);
        CHECK(g_gadtools.init(m, g_exec, g_graphics));
        g_gadtools.set_intuition(&g_intuition);
        g_intuition.set_gadget_renderer(&GadTools::render_gadget, &g_gadtools);
        g_intuition.set_gadget_release(&GadTools::release_gadget);
        CHECK(workbench.init(m, g_exec, g_dos, g_graphics, g_intuition, g_gadtools, g_icon));
        m.cpu.a[7] = kStack;
        screen = open_screen(depth, screen_height, mode_id);
        g_intuition.set_default_screen(screen);
    }

    ~Rig() {
        g_intuition.set_default_screen(0);
    }

    AdfVolume volume{};
    AdfVolume second_volume{};
    Workbench workbench;
    u32 screen = 0;
    u32 free_bytes() const { return g_exec.free_bytes(); }

    u32 open_screen(u32 depth, u32 height, u32 mode_id = 0) {
        put16(kData + ns_Width, 640);
        put16(kData + ns_Height, height);
        put16(kData + ns_Depth, depth);
        put16(kData + ns_Type, CUSTOMSCREEN);
        const u32 tags = kData + 0xC00;
        if (mode_id != 0) {
            put32(tags, SA_DisplayID);
            put32(tags + 4, mode_id);
            put32(tags + 8, SA_Depth);
            put32(tags + 12, depth);
            put32(tags + 16, TAG_DONE);
            put32(tags + 20, 0);
        }
        const u32 opened = g_intuition.open_screen(kData, mode_id != 0 ? tags : 0);
        CHECK(opened != 0);
        return opened;
    }

    u32 find_icon(const std::string& name) const {
        for (const Workbench::IconEntry& icon : workbench.icons()) {
            if (name == icon.name) {
                return icon.id;
            }
        }
        return Workbench::kNoIcon;
    }

    u32 find_window(const std::string& path) const {
        for (const Workbench::DrawerWindow& w : workbench.windows()) {
            if (path == w.path) {
                return w.id;
            }
        }
        return Workbench::kNoWindow;
    }

    const Workbench::RunningTool* find_tool(const std::string& name) const {
        for (const Workbench::RunningTool& tool : workbench.tools()) {
            if (name == tool.name) {
                return &tool;
            }
        }
        return nullptr;
    }

    std::string window_title(u32 window) const { return read_str(get32(window + wd_Title)); }

    // JSR -lvo(A6) with A6 = base, from hand-written 68000 code.
    ExitReason call(u32 base, u32 lvo) {
        m.cpu.a[7] = kStack;
        return call_to_halt(kCall, base, lvo);
    }

    // Calls the vector, which must return; D0 is what it gave.
    u32 result(u32 base, u32 lvo) {
        CHECK_EQ(call(base, lvo), ExitReason::Halt);
        return m.cpu.d[0];
    }

    // The pen at x, y of a bitmap.
    u32 bitmap_pixel(u32 bitmap, i32 x, i32 y) const {
        const u32 at = static_cast<u32>(y) * get16(bitmap + bm_BytesPerRow) +
                       (static_cast<u32>(x) >> 3);
        const u32 mask = 0x80u >> (static_cast<u32>(x) & 7);
        u32 pen = 0;
        for (u32 plane = 0; plane < get8(bitmap + bm_Depth); ++plane) {
            if ((get8(get32(bitmap + bm_Planes + plane * 4) + at) & mask) != 0) {
                pen |= 1u << plane;
            }
        }
        return pen;
    }

    // The pen at x, y of the window's own bitmap.
    u32 window_pixel(u32 window, i32 x, i32 y) const {
        return bitmap_pixel(get32(get32(window + wd_RPort) + rp_BitMap), x, y);
    }

    // The value at x, y of a deep bitmap: its RGB16 word, ARGB32 long or
    // LUT8 pen.
    u32 deep_value(u32 bitmap, i32 x, i32 y) const {
        const DeepBitmap* deep = g_graphics.deep(bitmap);
        if (deep == nullptr) {
            return 0;
        }
        const u32 at = deep->pixels + static_cast<u32>(y) * deep->bytes_per_row +
                       static_cast<u32>(x) * bytes_per_pixel(deep->fmt);
        if (deep->fmt == PixFmt::Rgb16) {
            return get16(at);
        }
        if (deep->fmt == PixFmt::Argb32) {
            return get32(at);
        }
        return get8(at);
    }

    // The value at x, y of the window's bitmap, deep or planar.
    u32 window_value(u32 window, i32 x, i32 y) const {
        const u32 bitmap = get32(get32(window + wd_RPort) + rp_BitMap);
        return g_graphics.deep(bitmap) != nullptr ? deep_value(bitmap, x, y)
                                                 : bitmap_pixel(bitmap, x, y);
    }

    // The pen at x, y of the screen's composed bitmap.
    u32 screen_pixel(u32 screen, i32 x, i32 y) const {
        return bitmap_pixel(screen + sc_BitMap, x, y);
    }

    // A gadget's box in its window, its edges and size taken from the
    // window's as Intuition takes them; x1 and y1 are its last pixels.
    struct Box {
        i32 x0;
        i32 y0;
        i32 x1;
        i32 y1;
        bool holds(i32 x, i32 y) const { return x >= x0 && x <= x1 && y >= y0 && y <= y1; }
    };
    Box gadget_box(u32 window, u32 gadget) const {
        const i32 width = static_cast<i16>(get16(window + wd_Width));
        const i32 height = static_cast<i16>(get16(window + wd_Height));
        const u32 flags = get16(gadget + gg_Flags);
        i32 x = static_cast<i16>(get16(gadget + gg_LeftEdge));
        i32 y = static_cast<i16>(get16(gadget + gg_TopEdge));
        i32 w = static_cast<i16>(get16(gadget + gg_Width));
        i32 h = static_cast<i16>(get16(gadget + gg_Height));
        x += (flags & GFLG_RELRIGHT) != 0 ? width - 1 : 0;
        y += (flags & GFLG_RELBOTTOM) != 0 ? height - 1 : 0;
        w += (flags & GFLG_RELWIDTH) != 0 ? width : 0;
        h += (flags & GFLG_RELHEIGHT) != 0 ? height : 0;
        return Box{x, y, x + w - 1, y + h - 1};
    }

    // The screen point at the middle of a window's scroll gadget.
    std::pair<i32, i32> gadget_middle(u32 window_index, u16 id) const {
        const u32 window = workbench.window(window_index).window;
        const Box box = gadget_box(window, workbench.scroll_gadget(window_index, id));
        return {static_cast<i16>(get16(window + wd_LeftEdge)) + (box.x0 + box.x1) / 2,
                static_cast<i16>(get16(window + wd_TopEdge)) + (box.y0 + box.y1) / 2};
    }

    // The screen point at the middle of a drawer window's toolbar button.
    std::pair<i32, i32> toolbar_middle(u32 window_index, u32 button) const {
        const u32 window = workbench.window(window_index).window;
        const Box box = gadget_box(window, workbench.toolbar_gadget(window_index, button));
        return {static_cast<i16>(get16(window + wd_LeftEdge)) + (box.x0 + box.x1) / 2,
                static_cast<i16>(get16(window + wd_TopEdge)) + (box.y0 + box.y1) / 2};
    }

    // One press and release of the left button at x, y of the window's
    // inner area, and the desktop's answer to it.
    void click(u32 window_index, i32 x, i32 y) {
        const Workbench::DrawerWindow& w = workbench.window(window_index);
        const i32 sx = static_cast<i32>(get16(w.window + wd_LeftEdge)) + w.inner_left + x;
        const i32 sy = static_cast<i32>(get16(w.window + wd_TopEdge)) + w.inner_top + y;
        g_intuition.pointer_event(sx, sy, 1, 1, 0, true);
        g_intuition.pointer_event(sx, sy, 0, 0, 1, false);
        workbench.pump();
    }

    // The screen point of x, y in the window's inner area.
    i32 screen_x(u32 window_index, i32 x) const {
        const Workbench::DrawerWindow& w = workbench.window(window_index);
        return static_cast<i16>(get16(w.window + wd_LeftEdge)) + w.inner_left + x;
    }
    i32 screen_y(u32 window_index, i32 y) const {
        const Workbench::DrawerWindow& w = workbench.window(window_index);
        return static_cast<i16>(get16(w.window + wd_TopEdge)) + w.inner_top + y;
    }

    // The left button pressed at x, y of the window's inner area, the
    // pointer moved with it held to the screen point sx, sy, and released
    // there; the desktop answers each step.
    void press(u32 window_index, i32 x, i32 y) {
        g_intuition.pointer_event(screen_x(window_index, x), screen_y(window_index, y), 1, 1, 0,
                                  true);
        workbench.pump();
    }
    void move_held(i32 sx, i32 sy) {
        g_intuition.pointer_event(sx, sy, 1, 0, 0, true);
        workbench.pump();
    }
    void release(i32 sx, i32 sy) {
        g_intuition.pointer_event(sx, sy, 0, 0, 1, false);
        workbench.pump();
    }
    void drag(u32 window_index, i32 x, i32 y, i32 sx, i32 sy) {
        press(window_index, x, y);
        move_held((screen_x(window_index, x) + sx) / 2, (screen_y(window_index, y) + sy) / 2);
        move_held(sx, sy);
        release(sx, sy);
    }

    u32 find_icon_in(u32 window_index, const std::string& name) const {
        for (const Workbench::IconEntry& icon : workbench.icons()) {
            if (icon.owner == window_index && name == icon.name) {
                return icon.id;
            }
        }
        return Workbench::kNoIcon;
    }

    bool exists(const std::string& path) const {
        return g_dos.examine(path.c_str()).kind != Dos::TargetKind::Missing;
    }

    // The place of the icon's image, from the frame's that its .info keeps.
    std::pair<u32, u32> saved_place(const std::string& path) const {
        const u32 object = g_icon.load_object(path.c_str());
        CHECK(object != 0);
        if (object == 0) {
            return {0, 0};
        }
        const u32 x = get32(object + do_CurrentX);
        const u32 y = get32(object + do_CurrentY);
        g_icon.free_object(object);
        return x == kNoIconPosition ? std::pair{x, y}
                                    : std::pair{x + kFrameLeft, y + kFrameTop};
    }

    void rescan(const std::string& path) {
        CHECK(workbench.update_workbench(str(kData + 0x400, path)));
    }

    // CreateDir and UnLock through dos.library.
    void make_dir(const std::string& path) {
        m.cpu.d[1] = str(kData + 0x500, path);
        const u32 lock = result(g_dos.dos_base(), dos_lvo::CreateDir);
        CHECK(lock != 0);
        m.cpu.d[1] = lock;
        result(g_dos.dos_base(), dos_lvo::UnLock);
    }

private:
    std::vector<u8> image_;
    std::vector<u8> second_image_;
};

// The Icons menu's items, one bit for each, Open in bit 0.
constexpr u32 kOpenBit = 1u << 0, kCopyBit = 1u << 1, kRenameBit = 1u << 2, kInfoBit = 1u << 3,
              kSnapshotBit = 1u << 4, kUnsnapshotBit = 1u << 5, kLeaveOutBit = 1u << 6,
              kPutAwayBit = 1u << 7, kDeleteBit = 1u << 8, kFormatBit = 1u << 9,
              kEmptyTrashBit = 1u << 10;

// The Icons menu's enabled items.
u32 icons_items_on(Rig& r) {
    const u32 icons = r.get32(r.get32(r.workbench.menu() + mu_NextMenu) + mu_NextMenu);
    u32 on = 0;
    u32 item = r.get32(icons + mu_FirstItem);
    for (u32 i = 0; item != 0; ++i, item = r.get32(item + mi_NextItem)) {
        on |= (r.get16(item + mi_Flags) & ITEMENABLED) != 0 ? 1u << i : 0u;
    }
    return on;
}

// WBConfig through the vector: D0 the kind and D1 its data.
u32 wbconfig(Rig& r, u32 kind, u32 data) {
    r.m.cpu.d[0] = kind;
    r.m.cpu.d[1] = data;
    return r.result(r.workbench.base(), workbench_lvo::WBConfig);
}

// The hasklig font of y_size opened through graphics.library, as IPrefs
// opens the font it passes over.
u32 open_hasklig(Rig& r, u32 attr, u32 name, u32 y_size) {
    r.put32(attr + ta_Name, name);
    r.put16(attr + ta_YSize, y_size);
    r.put8(attr + ta_Style, 0);
    r.put8(attr + ta_Flags, 0);
    r.str(name, "hasklig.font");
    const u32 font = g_graphics.open_font(attr);
    CHECK(font != 0);
    return font;
}

// A font struct at at as IPrefs builds it: the TextFont, the draw mode and
// pens to draw with, and a TextAttr and name of its own.
u32 put_font_config(Rig& r, u32 at, u32 font, u32 mode, u32 front, u32 back) {
    r.put32(at + fc_TextAttr, at + 12);
    r.put32(at + fc_TextFont, font);
    r.put16(at + fc_DrawMode, mode);
    r.put8(at + fc_FrontPen, front);
    r.put8(at + fc_BackPen, back);
    r.put32(at + 12 + ta_Name, at + 20);
    r.put16(at + 12 + ta_YSize, 8);
    r.put8(at + 12 + ta_Style, 0);
    r.put8(at + 12 + ta_Flags, 0);
    r.str(at + 20, "topaz.font");
    return at;
}

// --- the vectors ---------------------------------------------------------

void layout_matches_the_ndk() {
    CHECK_EQ(workbench_lvo::UpdateWorkbench, 30u);
    CHECK_EQ(workbench_lvo::QuoteWorkbench, 36u);
    CHECK_EQ(workbench_lvo::StartWorkbench, 42u);
    CHECK_EQ(workbench_lvo::AddAppWindowA, 48u);
    CHECK_EQ(workbench_lvo::RemoveAppWindow, 54u);
    CHECK_EQ(workbench_lvo::AddAppIconA, 60u);
    CHECK_EQ(workbench_lvo::RemoveAppIcon, 66u);
    CHECK_EQ(workbench_lvo::AddAppMenuItemA, 72u);
    CHECK_EQ(workbench_lvo::RemoveAppMenuItem, 78u);
    CHECK_EQ(workbench_lvo::WBConfig, 84u);
    CHECK_EQ(workbench_lvo::WBInfo, 90u);
    CHECK_EQ(sm_Process, 20u);
    CHECK_EQ(WBStartup_SIZEOF, 40u);
}

// IPrefs hands the fonts it opened over through WBConfig, which keeps each
// struct and gives back the one of its kind it replaces, 0 the first time.
void wb_config_keeps_the_fonts() {
    Rig r;
    const u32 hasklig13 = open_hasklig(r, kData + 0x100, kData + 0x140, 13);
    const u32 s1 = put_font_config(r, kData + 0x600, hasklig13, JAM2, 2, 3);
    const u32 s2 = put_font_config(r, kData + 0x700, 0, JAM1, 1, 0);
    const u32 t1 = put_font_config(r, kData + 0x800, hasklig13, JAM2, 2, 3);
    const u32 t2 = put_font_config(r, kData + 0x900, 0, JAM1, 1, 0);

    CHECK_EQ(wbconfig(r, 3, s1), 0u);
    CHECK_EQ(r.workbench.icon_font(), hasklig13);
    CHECK_EQ(r.workbench.system_font(), 0u);
    CHECK_EQ(r.get16(hasklig13 + tf_Accessors), 1u);  // still IPrefs' to close
    CHECK_EQ(wbconfig(r, 4, t1), 0u);
    CHECK_EQ(r.workbench.system_font(), hasklig13);
    CHECK_EQ(r.workbench.icon_font(), hasklig13);

    // Each kind hands back its own previous struct, which Workbench does
    // not close.
    CHECK_EQ(wbconfig(r, 3, s2), s1);
    CHECK_EQ(r.get16(hasklig13 + tf_Accessors), 1u);
    CHECK_EQ(r.workbench.icon_font(), 0u);
    CHECK_EQ(r.workbench.system_font(), hasklig13);
    CHECK_EQ(wbconfig(r, 4, t2), t1);
    CHECK_EQ(r.workbench.system_font(), 0u);
    CHECK_EQ(wbconfig(r, 3, s1), s2);
    CHECK_EQ(r.workbench.icon_font(), hasklig13);

    // The other kinds answer 0 and leave the fonts alone.
    CHECK_EQ(wbconfig(r, 1, 0), 0u);
    CHECK_EQ(wbconfig(r, 2, 0), 0u);
    CHECK_EQ(wbconfig(r, 5, s1), 0u);
    CHECK_EQ(r.workbench.icon_font(), hasklig13);
    CHECK_EQ(r.workbench.system_font(), 0u);
    CHECK(!logged("workbench: unimplemented LVO -84"));
}

// A backdrop kind wakes the Workbench to read the pattern prefs; a font
// kind only hands its struct back.
void wb_config_wakes_the_workbench_for_the_backdrops() {
    Rig r;
    r.workbench.open_desktop();
    CHECK_EQ(r.workbench.start(0, 0), DOSTRUE);
    const u32 process = r.workbench.process();
    const u32 bit = r.get8(r.workbench.reply_port() + mp_SigBit);
    CHECK(bit < 32);
    for (u32 kind = 1; kind <= 2; ++kind) {
        r.put32(process + TC_SIGRECVD, 0);
        CHECK_EQ(r.workbench.wb_config(kind, 0), 0u);
        CHECK_EQ(r.get32(process + TC_SIGRECVD), 1u << bit);
    }
    r.put32(process + TC_SIGRECVD, 0);
    CHECK_EQ(r.workbench.wb_config(3, 0), 0u);
    CHECK_EQ(r.get32(process + TC_SIGRECVD), 0u);
}

// The icon text font IPrefs passes over draws the labels in its own font,
// pens and draw mode, as tall as its cells and from the same top line.
void an_icon_font_draws_and_lays_out_the_labels() {
    std::vector<AdfFile> files = test_files();
    files.push_back({"Fonts.info", drawer_icon_info(static_cast<i32>(kNoIconPosition),
                                                    static_cast<i32>(kNoIconPosition), 30,
                                                    50, 300, 120)});
    files.push_back({"Fonts/WideLabel.info", icon_info(kWBTool, 10, 10)});
    Rig r(files);
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    const u32 root = r.find_window("HombreTest:");
    r.workbench.open_icon(root, r.find_icon_in(root, "Fonts"));
    const u32 labels = r.find_window("HombreTest:Fonts");
    CHECK(labels != Workbench::kNoWindow);
    const Workbench::DrawerWindow& w = r.workbench.window(labels);
    const u32 window = w.window;
    const u32 hasklig13 = open_hasklig(r, kData + 0x100, kData + 0x140, 13);

    struct LabelPixels {
        i32 first = -1;
        i32 last = -1;
        u32 front = 0;
        u32 back = 0;
    };
    auto label_pixels = [&]() {
        LabelPixels pixels;
        for (i32 y = w.inner_top + 25; y <= w.inner_top + 50; ++y) {
            for (i32 x = w.inner_left; x < w.inner_left + w.inner_width; ++x) {
                const u32 pen = r.window_pixel(window, x, y);
                if (pen == 2 || pen == 3) {
                    pixels.first = pixels.first < 0 ? y : pixels.first;
                    pixels.last = y;
                }
                pixels.front += pen == 2 ? 1 : 0;
                pixels.back += pen == 3 ? 1 : 0;
            }
        }
        return pixels;
    };

    const Workbench::Extent topaz = r.workbench.extent(labels);
    // The label in the built-in font, in the struct's pens and draw mode:
    // JAM2 fills every row of its eight-row cell.
    CHECK_EQ(wbconfig(r, 3, put_font_config(r, kData + 0x600, 0, JAM2, 2, 3)), 0u);
    const LabelPixels topaz_pixels = label_pixels();
    CHECK_EQ(topaz_pixels.first, w.inner_top + 26);
    CHECK_EQ(topaz_pixels.last, w.inner_top + 33);
    CHECK(topaz_pixels.front > 0);
    CHECK(topaz_pixels.back > 0);

    // hasklig 13 starts the label on the same row and is five rows taller;
    // the icon's box grows with the label and narrows with its width.
    CHECK_EQ(wbconfig(r, 3, put_font_config(r, kData + 0x700, hasklig13, JAM2, 2, 3)),
             kData + 0x600);
    CHECK_EQ(r.workbench.icon_font(), hasklig13);
    const LabelPixels hasklig_pixels = label_pixels();
    CHECK_EQ(hasklig_pixels.first, topaz_pixels.first);
    CHECK_EQ(hasklig_pixels.last, topaz_pixels.last + 5);
    CHECK(hasklig_pixels.front > 0);
    CHECK(hasklig_pixels.back > 0);
    const Workbench::Extent taller = r.workbench.extent(labels);
    CHECK_EQ(taller.max_y, topaz.max_y + 5);
    CHECK_EQ(taller.max_x, topaz.max_x - 4);
}

void start_starts_the_workbench_once() {
    Rig r;
    CHECK_EQ(r.workbench.start(0, 0), DOSTRUE);
    CHECK(r.workbench.running());
    CHECK(r.workbench.process() != 0);
    CHECK_EQ(logged_count("workbench: started"), 1u);

    const u32 process = r.workbench.process();
    CHECK_EQ(r.workbench.start(0, 0), DOSTRUE);
    CHECK_EQ(logged_count("workbench: started"), 1u);
    CHECK_EQ(r.workbench.process(), process);
}

u32 workbench_task_tag(Rig& r) {
    r.m.cpu.a[1] = r.str(kData + 0x400, "workbench.task");
    return r.result(g_exec.exec_base(), exec_lvo::FindResident);
}

void workbench_task_resident_is_on_the_array() {
    Rig r;
    const u32 tag = workbench_task_tag(r);
    CHECK(tag != 0);
    CHECK_EQ(tag % 4, 2u);
    CHECK_EQ(r.get8(tag + RT_FLAGS), 0u);
    CHECK_EQ(r.get32(tag + RT_INIT), 0u);
    CHECK_EQ(r.get8(tag + RT_TYPE), NT_TASK);
    CHECK(r.read_str(r.get32(tag + RT_NAME)) == "workbench.task");
    for (const u32 entry : {26u, 34u, 42u}) {
        CHECK_EQ(r.get32(tag + entry), 0u);
        const u32 opcode = r.get16(tag + entry + 4);
        CHECK(opcode >= 0xA000 && opcode <= 0xAFFF);
        CHECK_EQ(r.get16(tag + entry + 6), 0x4E75u);
    }
    CHECK(g_exec.in_rom_resident(tag + 46));

    r.m.cpu.a[1] = tag;
    r.m.cpu.d[1] = 0;
    CHECK_EQ(r.result(g_exec.exec_base(), exec_lvo::InitResident), 0u);
    CHECK(!r.workbench.running());
    CHECK_EQ(logged_count("workbench: started"), 0u);
}

void workbench_task_12_entry_starts_the_workbench() {
    Rig r;
    const u32 tag = workbench_task_tag(r);
    CHECK(tag != 0);
    r.m.cpu.a[7] = kStack - 4;
    r.put32(kStack - 4, 0x400);
    r.m.cpu.pc = tag + 30;
    g_jit.flush();
    CHECK_EQ(g_jit.run(1000000), ExitReason::Halt);
    CHECK_EQ(r.m.cpu.d[0], 0u);
    CHECK(r.workbench.running());
    CHECK(r.workbench.process() != 0);
    CHECK_EQ(logged_count("workbench: started"), 1u);
}

void workbench_task_13_entry_starts_the_workbench_and_replies() {
    Rig r;
    const u32 tag = workbench_task_tag(r);
    CHECK(tag != 0);
    const u32 task = g_exec.this_task();
    CHECK(task != 0);
    CHECK_EQ(r.get8(task + LN_TYPE), NT_PROCESS);
    const u32 port = task + pr_MsgPort;
    const u32 reply = g_exec.create_port();
    CHECK(reply != 0);
    const u32 message = kData + 0x600;
    for (u32 i = 0; i < MN_SIZE + 8; ++i) {
        r.put8(message + i, 0);
    }
    r.put32(message + mn_ReplyPort, reply);
    CHECK(g_exec.post_message(port, message));

    r.m.cpu.a[7] = kStack - 4;
    r.put32(kStack - 4, 0x400);
    r.m.cpu.pc = tag + 46;
    g_jit.flush();
    CHECK_EQ(g_jit.run(1000000), ExitReason::Halt);
    CHECK_EQ(r.m.cpu.d[0], 0u);
    CHECK(r.workbench.running());
    CHECK_EQ(logged_count("workbench: started"), 1u);
    CHECK_EQ(g_exec.get_message(reply), message);
    CHECK_EQ(g_exec.get_message(port), 0u);
}

// NoFastMem's AvailMem patch shows no fast memory on the title bar.
void the_title_asks_avail_mem() {
    Rig r;
    const u32 code = g_exec.raw_alloc(16, ndk::MEMF_PUBLIC);
    // BSET #1,D1 ; JMP old.l
    r.put16(code, 0x08C1);
    r.put16(code + 2, 0x0001);
    r.put16(code + 4, 0x4EF9);
    LibraryCall args;
    args.a[1] = g_exec.exec_base();
    args.a[0] = 0 - exec_lvo::AvailMem;
    args.d[0] = code;
    u32 old = 0;
    CHECK(g_exec.call_library(g_exec.exec_base(), exec_lvo::SetFunction, args, old));
    r.put32(code + 6, old);
    g_jit.flush();
    HighFigures source;
    source.pool = 3ull << 30;
    source.free = 3ull << 30;
    g_exec.set_high_figures_source(HighFiguresSource{&source, &FakeHighSource::read});
    r.workbench.open_desktop();
    const std::string title = r.read_str(r.get32(r.screen + sc_Title));
    CHECK(title.find(" graphics mem  0.000 KB other mem") != std::string::npos);
    CHECK(logged("workbench: title other mem 0"));
    g_exec.set_high_figures_source(HighFiguresSource{});
}

void the_title_counts_high_memory() {
    Rig r;
    const u32 code = g_exec.raw_alloc(8, ndk::MEMF_PUBLIC);
    r.put16(code, 0x203C);  // MOVE.L #$00100000,D0
    r.put32(code + 2, 0x00100000u);
    r.put16(code + 6, 0x4E75);  // RTS
    LibraryCall args;
    args.a[1] = g_exec.exec_base();
    args.a[0] = 0 - exec_lvo::AvailMem;
    args.d[0] = code;
    u32 old = 0;
    CHECK(g_exec.call_library(g_exec.exec_base(), exec_lvo::SetFunction, args, old));
    g_jit.flush();
    HighFigures source;
    source.pool = 3ull << 30;
    source.free = 3ull << 30;
    g_exec.set_high_figures_source(HighFiguresSource{&source, &FakeHighSource::read});
    r.workbench.open_desktop();
    const std::string title = r.read_str(r.get32(r.screen + sc_Title));
    CHECK(title == "Hombre Workbench  1.000 MB graphics mem  3.000 GB other mem");
    g_exec.write_vector(g_exec.exec_base(), g_exec.exec_base() - exec_lvo::AvailMem, old);
    g_exec.set_high_figures_source(HighFiguresSource{});
}

void desktop_shows_the_volumes_and_their_menus() {
    Rig r;
    r.workbench.open_desktop();
    CHECK(r.workbench.desktop_open());
    CHECK(logged("workbench: volume HombreTest"));
    CHECK(logged("workbench: volume Ram Disk"));

    const u32 volume = r.find_icon("HombreTest");
    CHECK(volume != Workbench::kNoIcon);
    CHECK_EQ(r.workbench.icon(volume).type, kWBDisk);
    CHECK(r.workbench.icon(volume).object != 0);
    const u32 ram = r.find_icon("Ram Disk");
    CHECK(ram != Workbench::kNoIcon);
    CHECK_EQ(r.workbench.icon(ram).type, kWBDisk);

    CHECK(r.workbench.has_window(Workbench::kRootWindow));
    const Workbench::DrawerWindow& backdrop = r.workbench.window(Workbench::kRootWindow);
    CHECK(backdrop.window != 0);
    CHECK(r.window_title(backdrop.window) == "Workbench");
    CHECK_EQ(r.get16(backdrop.window + wd_LeftEdge), 0u);
    CHECK_EQ(r.get16(backdrop.window + wd_TopEdge), 14u);
    CHECK_EQ(r.get16(backdrop.window + wd_Width), 640u);
    CHECK_EQ(r.get16(backdrop.window + wd_Height), 386u);
    CHECK_EQ(r.get32(backdrop.window + 28), r.workbench.menu());  // wd_MenuStrip

    const std::string title = r.read_str(r.get32(r.screen + sc_Title));
    // "<free chip> graphics mem  <free fast> other mem", each a share of its region.
    const std::string prefix = "Hombre Workbench  ";
    const std::string chip_label = " graphics mem  ";
    const std::string fast_label = " other mem";
    CHECK(title.rfind(prefix, 0) == 0);
    const usize chip_end = title.find(chip_label);
    CHECK(chip_end != std::string::npos);
    const usize fast_begin = chip_end + chip_label.size();
    const usize fast_end = title.find(fast_label, fast_begin);
    CHECK(fast_end != std::string::npos);
    CHECK_EQ(fast_end + fast_label.size(), title.size());
    const usize chip_begin = prefix.size();
    const std::string chip_text = title.substr(chip_begin, chip_end - chip_begin);
    const std::string fast_text = title.substr(fast_begin, fast_end - fast_begin);
    const MemoryFigure chip = parse_memory_figure(chip_text);
    const MemoryFigure other = parse_memory_figure(fast_text);
    const u64 chip_bytes = chip.milli * chip.unit / 1000;
    const u64 fast_bytes = other.milli * other.unit / 1000;
    CHECK(chip_bytes > 0 && chip_bytes <= kTestChipEnd - kFreeStart);
    CHECK(fast_bytes > 0 && fast_bytes <= kTestGuestBytes - kTestChipEnd);
}

void drawer_icons_keep_their_positions_and_use_the_grid() {
    Rig r;
    r.workbench.open_desktop();
    const u32 volume = r.find_icon("HombreTest");
    CHECK(volume != Workbench::kNoIcon);

    r.workbench.open_icon(0, volume);
    const u32 root = r.find_window("HombreTest:");
    CHECK(root != Workbench::kNoWindow);
    const u32 tools = r.find_icon("Tools");
    CHECK(tools != Workbench::kNoIcon);
    CHECK_EQ(r.workbench.icon(tools).type, kWBDrawer);

    r.workbench.open_icon(root, tools);
    const u32 drawer = r.find_window("HombreTest:Tools");
    CHECK(drawer != Workbench::kNoWindow);
    const u32 window = r.workbench.window(drawer).window;
    CHECK(r.window_title(window) == "Tools");
    CHECK_EQ(r.get16(window + wd_LeftEdge), 30u);
    CHECK_EQ(r.get16(window + wd_TopEdge), 50u);
    CHECK_EQ(r.get16(window + wd_Width), 300u);
    CHECK_EQ(r.get16(window + wd_Height), 120u);
    CHECK_EQ(r.get32(window + 28), r.workbench.menu());

    const u32 tool = r.find_icon("Tool");
    CHECK(tool != Workbench::kNoIcon);
    CHECK_EQ(r.workbench.icon(tool).left, 100);
    CHECK_EQ(r.workbench.icon(tool).top, 40);
    const u32 put = r.find_icon("Put");
    CHECK(put != Workbench::kNoIcon);
    CHECK_EQ(r.workbench.icon(put).left, 20);
    CHECK_EQ(r.workbench.icon(put).top, 100);

    const u32 free = r.find_icon("Free");
    CHECK(free != Workbench::kNoIcon);
    CHECK_EQ(r.workbench.icon(free).left, 19 + 4);
    CHECK_EQ(r.workbench.icon(free).top, 4 + 3);

    // Opening the same drawer again brings its window forward instead of
    // opening a second one.
    r.workbench.open_icon(root, tools);
    CHECK_EQ(r.find_window("HombreTest:Tools"), drawer);
}

// A place in an .info is the top left corner of the frame, as on 3.1: the
// image stands four pixels in and three down from it.
void an_icons_place_is_its_frames_corner() {
    Rig r;
    u32 error = 0;
    std::vector<u8> info = icon_info(kWBTool, 0, 0);
    const u8 place[8] = {0, 0, 0, 50, 0, 0, 0, 20};
    std::memcpy(info.data() + do_CurrentX, place, sizeof place);
    CHECK(g_dos.write_file("RAM:Placed.info", info.data(), static_cast<u32>(info.size()),
                           error));
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("Ram Disk"));
    const u32 ram = r.find_window("Ram Disk:");
    CHECK(ram != Workbench::kNoWindow);
    const u32 icon = r.find_icon_in(ram, "Placed");
    CHECK(icon != Workbench::kNoIcon);
    CHECK_EQ(r.workbench.icon(icon).left, 54);
    CHECK_EQ(r.workbench.icon(icon).top, 23);
    const Workbench::DrawerWindow& w = r.workbench.window(ram);
    // The frame's light corner, the blank rows inside it and nothing outside.
    CHECK_EQ(r.window_pixel(w.window, w.inner_left + 50, w.inner_top + 20), 2u);
    CHECK_EQ(r.window_pixel(w.window, w.inner_left + 52, w.inner_top + 21), 0u);
    CHECK_EQ(r.window_pixel(w.window, w.inner_left + 49, w.inner_top + 20), 0u);

    CHECK(r.workbench.snapshot_icon(ram, icon));
    std::vector<u8> saved(info.size() + 64);
    u32 got = 0;
    CHECK(g_dos.read_file("RAM:Placed.info", saved.data(), static_cast<u32>(saved.size()), got,
                          error));
    CHECK(got > do_CurrentX + sizeof place);
    CHECK(std::memcmp(saved.data() + do_CurrentX, place, sizeof place) == 0);
}

// An icon for the drawers below: its name, the size of its image, and the
// place its frame has, or is to get when fixed is not set.
struct PlacedIcon {
    std::string name;
    u32 width;
    u32 height;
    i32 left;
    i32 top;
    bool fixed = false;
};

// The places 3.1 gives the icons of a drawer whose window has room for 109
// rows, or 129, inside.
void icons_without_a_place_go_where_3_1_puts_them() {
    const struct {
        i32 inner_height;
        std::vector<PlacedIcon> icons;
    } drawers[] = {
        // The label is wider than the image, and shows whole.
        {109, {{"Intellifont", 54, 26, 19, 4}}},
        {109,
         {{"a", 20, 10, 25, 4},
          {"bb", 54, 22, 8, 32},
          {"cccccccccccccccc", 30, 14, 51, 72},
          {"dddd", 20, 30, 103, 4},
          {"eeeeeeeeeeee", 60, 10, 176, 4},
          {"ff", 20, 10, 181, 32},
          {"gggggggg", 40, 20, 171, 60},
          {"hhhhhhhhhhhh", 20, 10, 274, 32},
          {"ii", 30, 10, 254, 60}}},
        {129,
         {{"aaa", 40, 20, 15, 4},
          {"bbbbbbbbbbbb", 40, 20, 30, 42},
          {"ccc", 40, 20, 15, 80},
          {"ddd", 40, 20, 93, 4},
          {"eeeeeeeeeeeeee", 40, 20, 116, 80},
          {"fff", 40, 20, 171, 4},
          {"ggg", 40, 20, 171, 42},
          {"hhh", 40, 20, 249, 4},
          {"iiiiiiiiii", 40, 20, 256, 42},
          {"jjj", 40, 20, 249, 80}}},
        // A frame wider than the column, and one it is too close to.
        {109,
         {{"a", 62, 5, 6, 4},
          {"b", 63, 5, 6, 27},
          {"c", 80, 5, 6, 50},
          {"d", 121, 5, 6, 73},
          {"e", 61, 5, 162, 4},
          {"ggggggggg", 41, 5, 174, 27},
          {"hhhhhhhhh", 31, 5, 179, 50},
          {"iiiiiiii", 31, 5, 176, 73},
          {"jj", 21, 5, 259, 73}}},
        // What fits under the first icon and what does not; a later icon
        // still takes the room that was left.
        {109, {{"p0", 40, 42, 15, 4, true}, {"p1", 40, 41, 93, 4, true}, {"aaa", 40, 28, 93, 63}}},
        {109, {{"p0", 40, 65, 15, 4, true}, {"p1", 40, 64, 93, 4, true}, {"aaa", 40, 5, 93, 86}}},
        {109,
         {{"aaa", 40, 40, 15, 4}, {"bbb", 40, 33, 93, 4}, {"ccc", 40, 10, 15, 62}}},
        // Taller than the window.
        {109,
         {{"aaa", 40, 10, 15, 4}, {"ttt", 40, 150, 93, 4}, {"uuu", 40, 10, 15, 32}}},
        // Round icons that have a place, labels included.
        {109,
         {{"pppppppppppppppppppp", 20, 10, 100, 4, true},
          {"aaa", 40, 20, 15, 32},
          {"bbb", 40, 20, 15, 70},
          {"ccc", 40, 20, 93, 32},
          {"ddd", 40, 20, 93, 70},
          {"zzz", 40, 20, 171, 32}}},
        {109,
         {{"p0", 40, 20, 15, 42, true},
          {"p1", 40, 20, 93, 41, true},
          {"p2", 40, 20, 171, 40, true},
          {"aaa", 40, 20, 15, 4},
          {"bbb", 40, 20, 249, 4}}},
        {109,
         {{"p1", 40, 10, 15, 32, true},
          {"p2", 40, 10, 15, 100, true},
          {"p3", 40, 10, 60, 74, true},
          {"aaa", 40, 10, 15, 4},
          {"bbb", 40, 10, 93, 4},
          {"ccc", 40, 20, 93, 32},
          {"ddd", 40, 20, 171, 4}}},
        {109, {{"p0", 40, 20, 84, 4, true}, {"aaa", 40, 20, 15, 4}}},
    };
    for (const auto& drawer : drawers) {
        Rig r;
        r.make_dir("RAM:Room");
        u32 error = 0;
        const std::vector<u8> room =
            drawer_icon_info(static_cast<i32>(kNoIconPosition), static_cast<i32>(kNoIconPosition),
                             100, 60, 300, drawer.inner_height + 29);
        CHECK(g_dos.write_file("RAM:Room.info", room.data(), static_cast<u32>(room.size()),
                               error));
        for (const PlacedIcon& icon : drawer.icons) {
            Info f;
            const i32 none = static_cast<i32>(kNoIconPosition);
            put_header(f, kWBTool, icon.fixed ? icon.left + 4 : none,
                       icon.fixed ? icon.top + 3 : none, false, false);
            const u32 size = do_Gadget + 8;  // gg_Width, gg_Height
            f.bytes[size + 1] = static_cast<u8>(icon.width);
            f.bytes[size + 3] = static_cast<u8>(icon.height + 1);
            put_image(f, icon.width, icon.height, 1, icon.height);
            CHECK(g_dos.write_file(("RAM:Room/" + icon.name + ".info").c_str(), f.bytes.data(),
                                   static_cast<u32>(f.bytes.size()), error));
        }
        r.workbench.open_desktop();
        r.workbench.open_icon(0, r.find_icon("Ram Disk"));
        const u32 ram = r.find_window("Ram Disk:");
        r.workbench.open_icon(ram, r.find_icon_in(ram, "Room"));
        const u32 id = r.find_window("Ram Disk:Room");
        CHECK(id != Workbench::kNoWindow);
        CHECK_EQ(r.workbench.window(id).inner_height, drawer.inner_height);
        for (const PlacedIcon& want : drawer.icons) {
            const u32 icon = r.find_icon_in(id, want.name);
            CHECK(icon != Workbench::kNoIcon);
            CHECK_EQ(r.workbench.icon(icon).left, want.left + 4);
            CHECK_EQ(r.workbench.icon(icon).top, want.top + 3);
        }
        // What fits to the last row leaves nothing to scroll to.
        if (drawer.icons[0].name == "p0" && drawer.icons[0].height == 42) {
            const u32 vert = r.workbench.window(id).gadgets;
            CHECK_EQ(r.get16(r.get32(vert + gg_SpecialInfo) + pi_VertBody), MAXBODY);
        }
    }
}

void clicks_select_and_double_click_opens() {
    Workbench::Clicks clicks;
    CHECK_EQ(clicks.click(3, false, 1000), Workbench::ClickAction::Select);
    CHECK(clicks.is_selected(3));
    CHECK_EQ(clicks.click(3, false, 1000 + 400000), Workbench::ClickAction::Open);
    CHECK_EQ(clicks.click(7, false, 2000000), Workbench::ClickAction::Select);
    CHECK(clicks.is_selected(7));
    CHECK_EQ(clicks.click(7, false, 2100000), Workbench::ClickAction::Open);
    // A third quick click does not open the icon a second time.
    CHECK_EQ(clicks.click(7, false, 2150000), Workbench::ClickAction::None);
    CHECK_EQ(clicks.click(7, false, 2200000), Workbench::ClickAction::Open);
    const u64 late = 2200000 + Workbench::kDoubleClickUs + 1;
    CHECK_EQ(clicks.click(7, false, late), Workbench::ClickAction::None);
    CHECK_EQ(clicks.click(7, false, late + 200000), Workbench::ClickAction::Open);
    CHECK_EQ(clicks.click(Workbench::kNoIcon, false, late + 2000000),
            Workbench::ClickAction::Clear);
    CHECK(clicks.selected().empty());
    CHECK_EQ(clicks.click(Workbench::kNoIcon, false, late + 2100000),
             Workbench::ClickAction::None);

    // A second click stops being a double click after kDoubleClickUs.
    Workbench::Clicks slow;
    CHECK_EQ(slow.click(2, false, 0), Workbench::ClickAction::Select);
    CHECK_EQ(slow.click(2, false, Workbench::kDoubleClickUs + 1), Workbench::ClickAction::None);
    const u64 base = 3 * Workbench::kDoubleClickUs;
    CHECK_EQ(slow.click(5, false, base), Workbench::ClickAction::Select);
    CHECK_EQ(slow.click(5, false, base + Workbench::kDoubleClickUs),
             Workbench::ClickAction::Open);
}

void clicks_shift_adds_and_removes_on_release() {
    Workbench::Clicks clicks;
    CHECK_EQ(clicks.click(3, false, 0), Workbench::ClickAction::Select);
    CHECK_EQ(clicks.click(7, true, 100), Workbench::ClickAction::Select);
    CHECK_EQ(clicks.selected().size(), 2u);
    CHECK_EQ(clicks.selected()[0], 3u);
    CHECK_EQ(clicks.selected()[1], 7u);

    // Shift on a selected icon takes it away when the button comes up.
    CHECK_EQ(clicks.click(7, true, 200), Workbench::ClickAction::None);
    CHECK(clicks.is_selected(7));
    CHECK(clicks.release());
    CHECK(!clicks.is_selected(7));
    CHECK(clicks.is_selected(3));
    CHECK_EQ(clicks.selected().size(), 1u);

    // A release with nothing put off changes nothing.
    CHECK(!clicks.release());
}

void clicks_plain_press_on_a_member_collapses_on_release() {
    Workbench::Clicks clicks;
    clicks.select(3);
    clicks.add(7);
    clicks.add(9);
    // The press keeps the whole selection so that it can be dragged.
    CHECK_EQ(clicks.click(7, false, 0), Workbench::ClickAction::None);
    CHECK_EQ(clicks.selected().size(), 3u);
    CHECK(clicks.release());
    CHECK_EQ(clicks.selected().size(), 1u);
    CHECK(clicks.is_selected(7));

    // A press on the only selected icon has nothing to collapse.
    CHECK_EQ(clicks.click(7, false, 2 * Workbench::kDoubleClickUs),
             Workbench::ClickAction::None);
    CHECK(!clicks.release());
    CHECK_EQ(clicks.selected().size(), 1u);
}

void clicks_shift_on_empty_keeps_the_selection() {
    Workbench::Clicks clicks;
    CHECK_EQ(clicks.click(3, false, 0), Workbench::ClickAction::Select);
    CHECK_EQ(clicks.click(Workbench::kNoIcon, true, 100), Workbench::ClickAction::None);
    CHECK(clicks.is_selected(3));
    CHECK_EQ(clicks.selected().size(), 1u);
    // Without shift the empty space clears the selection.
    CHECK_EQ(clicks.click(Workbench::kNoIcon, false, 200), Workbench::ClickAction::Clear);
    CHECK(clicks.selected().empty());
}

void clicks_forget_drops_a_pending_change() {
    Workbench::Clicks clicks;
    clicks.select(3);
    clicks.add(7);
    // Shift on a selected icon puts its removal off; forget drops that.
    CHECK_EQ(clicks.click(7, true, 0), Workbench::ClickAction::None);
    clicks.forget();
    CHECK(!clicks.release());
    CHECK_EQ(clicks.selected().size(), 2u);
    CHECK(clicks.is_selected(7));

    // A plain press on a member puts its collapse off; forget drops that.
    CHECK_EQ(clicks.click(7, false, 2 * Workbench::kDoubleClickUs),
             Workbench::ClickAction::None);
    clicks.forget();
    CHECK(!clicks.release());
    CHECK_EQ(clicks.selected().size(), 2u);

    // Forget drops the double click memory too.
    CHECK_EQ(clicks.click(3, false, 4 * Workbench::kDoubleClickUs),
             Workbench::ClickAction::None);
    clicks.forget();
    CHECK_EQ(clicks.click(3, false, 4 * Workbench::kDoubleClickUs + 100000),
             Workbench::ClickAction::None);
}

void shift_clicks_select_several_icons_in_a_drawer() {
    Rig r;
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    const u32 root = r.find_window("HombreTest:");
    r.workbench.open_icon(root, r.find_icon("Tools"));
    const u32 tools = r.find_window("HombreTest:Tools");
    CHECK(tools != Workbench::kNoWindow);
    // Taller than its icon keeps, so both icons lie inside the window.
    g_intuition.size_window_to(r.workbench.window(tools).window, 300, 160);
    r.workbench.pump();
    const Workbench::DrawerWindow drawer = r.workbench.window(tools);
    const Workbench::IconEntry tool = r.workbench.icon(r.find_icon("Tool"));
    const Workbench::IconEntry proj = r.workbench.icon(r.find_icon("Proj"));

    auto image = [&](const Workbench::IconEntry& icon) {
        std::vector<u32> pens;
        for (i32 y = 0; y < 12; ++y) {
            for (i32 x = 0; x < 32; ++x) {
                pens.push_back(r.window_pixel(drawer.window, drawer.inner_left + icon.left + x,
                                              drawer.inner_top + icon.top + y));
            }
        }
        return pens;
    };
    auto inverted = [](const std::vector<u32>& plain) {
        std::vector<u32> pens;
        for (const u32 pen : plain) {
            pens.push_back(pen ^ 3u);
        }
        return pens;
    };
    const std::vector<u32> tool_plain = image(tool);
    const std::vector<u32> proj_plain = image(proj);

    // A plain click selects one icon.
    r.click(tools, tool.left + 3, tool.top + 3);
    CHECK(r.workbench.window(tools).clicks.is_selected(tool.id));
    CHECK(image(tool) == inverted(tool_plain));
    CHECK(image(proj) == proj_plain);

    // Shift adds the other one: both are drawn selected.
    g_intuition.set_qualifier(1);
    r.click(tools, proj.left + 3, proj.top + 3);
    g_intuition.set_qualifier(0);
    CHECK(r.workbench.window(tools).clicks.is_selected(proj.id));
    CHECK_EQ(r.workbench.window(tools).clicks.selected().size(), 2u);
    CHECK(image(tool) == inverted(tool_plain));
    CHECK(image(proj) != proj_plain);

    // Shift on a selected icon takes it away when the button comes up.
    g_intuition.set_qualifier(1);
    r.click(tools, proj.left + 3, proj.top + 3);
    g_intuition.set_qualifier(0);
    CHECK(!r.workbench.window(tools).clicks.is_selected(proj.id));
    CHECK(r.workbench.window(tools).clicks.is_selected(tool.id));
    CHECK(image(proj) == proj_plain);
    CHECK(image(tool) == inverted(tool_plain));

    // A plain click on empty space clears the selection.
    r.click(tools, 170, 62);
    CHECK(r.workbench.window(tools).clicks.selected().empty());
    CHECK(image(tool) == tool_plain);
}

void select_contents_selects_every_icon() {
    Rig r;
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    const u32 root = r.find_window("HombreTest:");
    r.workbench.open_icon(root, r.find_icon("Tools"));
    const u32 tools = r.find_window("HombreTest:Tools");
    CHECK(tools != Workbench::kNoWindow);
    std::vector<u32> ids;
    for (const Workbench::IconEntry& icon : r.workbench.icons()) {
        if (icon.owner == tools) {
            ids.push_back(icon.id);
        }
    }
    CHECK(ids.size() > 1u);

    // Window > Select Contents.
    r.workbench.menu_pick(tools, (4 << 5) | 1 | (31 << 11));
    const Workbench::Clicks& clicks = r.workbench.window(tools).clicks;
    CHECK_EQ(clicks.selected().size(), ids.size());
    for (const u32 id : ids) {
        CHECK(clicks.is_selected(id));
    }
}

void tool_startup_message_has_the_documented_layout() {
    Rig r;
    r.workbench.open_desktop();
    const Workbench::StartupArg args[1] = {{"HombreTest:Tools", "Tiny"}};
    std::vector<Workbench::HeldLock> locks;
    u32 bytes = 0;
    const u32 message = r.workbench.build_startup(0x1234, 0x5678, args, 1, "CON:0/0/100/50/Tiny",
                                                  locks, bytes);
    CHECK(message != 0);
    CHECK_EQ(locks.size(), 1u);
    CHECK(locks[0].lock != 0);

    CHECK_EQ(r.get32(message + mn_ReplyPort), r.workbench.reply_port());
    CHECK_EQ(r.get16(message + mn_Length), WBStartup_SIZEOF);
    CHECK_EQ(r.get32(message + sm_Process), 0x1234u + pr_MsgPort);
    CHECK_EQ(r.get32(message + sm_Segment), 0x5678u);
    CHECK_EQ(r.get32(message + sm_NumArgs), 1u);
    CHECK(r.read_str(r.get32(message + sm_ToolWindow)) == "CON:0/0/100/50/Tiny");

    const u32 arglist = r.get32(message + sm_ArgList);
    CHECK_EQ(arglist, message + WBStartup_SIZEOF);
    CHECK_EQ(r.get32(arglist + wa_Lock), locks[0].lock);
    CHECK(r.read_str(r.get32(arglist + wa_Name)) == "Tiny");
    CHECK_EQ(bytes, WBStartup_SIZEOF + 8 + 5 + 20);

    CHECK(g_dos.unlock_path(locks[0].lock));
}

void project_startup_names_the_tool_and_the_project() {
    Rig r;
    r.workbench.open_desktop();
    const Workbench::StartupArg args[2] = {{"HombreTest:Tools", "Tiny"}, {"HombreTest:Tools", "Proj"}};
    std::vector<Workbench::HeldLock> locks;
    u32 bytes = 0;
    const u32 message =
        r.workbench.build_startup(0x2000, 0x3000, args, 2, nullptr, locks, bytes);
    CHECK(message != 0);
    CHECK_EQ(locks.size(), 2u);
    CHECK(locks[0].lock != 0 && locks[1].lock != 0 && locks[0].lock != locks[1].lock);
    CHECK_EQ(r.get32(message + sm_NumArgs), 2u);
    CHECK_EQ(r.get32(message + sm_ToolWindow), 0u);

    const u32 arglist = r.get32(message + sm_ArgList);
    CHECK_EQ(r.get32(arglist + wa_Lock), locks[0].lock);
    CHECK(r.read_str(r.get32(arglist + wa_Name)) == "Tiny");
    CHECK_EQ(r.get32(arglist + 8 + wa_Lock), locks[1].lock);
    CHECK(r.read_str(r.get32(arglist + 8 + wa_Name)) == "Proj");
    CHECK_EQ(bytes, WBStartup_SIZEOF + 16 + 5 + 5);

    CHECK(g_dos.unlock_path(locks[0].lock));
    CHECK(g_dos.unlock_path(locks[1].lock));
}

void reply_unloads_the_seglist_and_unlocks() {
    Rig r;
    r.workbench.open_desktop();
    Workbench::IconEntry icon;
    std::strcpy(icon.file, "Tiny");
    std::strcpy(icon.name, "Tiny");
    icon.stack_size = 4096;
    CHECK(r.workbench.start_tool(icon, "HombreTest:Tools"));
    CHECK(logged("workbench: started Tiny"));

    const Workbench::RunningTool* started = r.find_tool("Tiny");
    CHECK(started != nullptr);
    const Workbench::RunningTool tool = *started;
    CHECK(tool.message != 0);
    CHECK(tool.seglist != 0);
    CHECK(tool.process != 0);
    CHECK_EQ(tool.locks.size(), 1u);
    CHECK(tool.locks[0].lock != 0);
    const u32 message = r.get32(tool.message + sm_ArgList);
    CHECK(r.read_str(r.get32(message + wa_Name)) == "Tiny");
    // It starts in the root of the boot disk, and PROGDIR: is its drawer.
    CHECK_EQ(r.get32(tool.process + pr_CurrentDir), 0u);
    const u32 home = r.get32(tool.process + pr_HomeDir);
    CHECK(home != 0);
    CHECK(home != tool.locks[0].lock);
    CHECK_EQ(r.get32((home << 2) + fl_Key), r.get32((tool.locks[0].lock << 2) + fl_Key));

    const u32 before = r.free_bytes();
    CHECK(r.workbench.tool_reply(tool.message));
    CHECK(r.free_bytes() > before);
    CHECK(!g_dos.unlock_path(tool.locks[0].lock));
    CHECK(r.find_tool("Tiny") == nullptr);
    CHECK(logged("workbench: Tiny ended"));
    CHECK(!r.workbench.tool_reply(0x12345678));
}

void a_project_starts_its_default_tool() {
    Rig r;
    r.workbench.open_desktop();
    const u32 volume = r.find_icon("HombreTest");
    r.workbench.open_icon(0, volume);
    const u32 root = r.find_window("HombreTest:");
    r.workbench.open_icon(root, r.find_icon("Tools"));
    const u32 tools_window = r.find_window("HombreTest:Tools");
    CHECK(tools_window != Workbench::kNoWindow);

    const u32 project = r.find_icon("Proj");
    CHECK(project != Workbench::kNoIcon);
    CHECK_EQ(r.workbench.icon(project).type, kWBProject);
    r.workbench.open_icon(tools_window, project);

    const Workbench::RunningTool* started = r.find_tool("Tiny");
    CHECK(started != nullptr);
    const Workbench::RunningTool tool = *started;
    const u32 arglist = r.get32(tool.message + sm_ArgList);
    CHECK_EQ(r.get32(tool.message + sm_NumArgs), 2u);
    CHECK(r.read_str(r.get32(arglist + wa_Name)) == "Tiny");
    CHECK(r.read_str(r.get32(arglist + 8 + wa_Name)) == "Proj");
    CHECK(r.workbench.tool_reply(tool.message));
}

void a_bare_default_tool_is_found_on_the_command_path() {
    Rig r;
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    r.workbench.open_icon(r.find_window("HombreTest:"), r.find_icon("Tools"));
    const u32 tools_window = r.find_window("HombreTest:Tools");
    r.workbench.open_icon(tools_window, r.find_icon("Lost"));
    const Workbench::RunningTool* started = r.find_tool("Finder");
    CHECK(started != nullptr);
    CHECK(r.workbench.tool_reply(started->message));
}

void a_leading_slash_default_tool_is_in_the_parent_drawer() {
    Rig r;
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    r.workbench.open_icon(r.find_window("HombreTest:"), r.find_icon("Tools"));
    r.workbench.open_icon(r.find_window("HombreTest:Tools"), r.find_icon("Up"));
    const Workbench::RunningTool* started = r.find_tool("Tiny2");
    CHECK(started != nullptr);
    CHECK(r.workbench.tool_reply(started->message));
}

// A disk changed in a drive changes the icon on the desktop: the old disk's
// icon and open window go and the new disk's icon comes; an empty drive has
// no icon.
void a_swapped_disk_changes_the_desktop() {
    Rig r(test_files(), build_adf("Second", false, test_files()), 1);
    r.workbench.open_desktop();
    const u32 second = r.find_icon("Second");
    CHECK(second != Workbench::kNoIcon);
    r.workbench.open_icon(0, second);
    CHECK(r.find_window("Second:") != Workbench::kNoWindow);

    std::vector<u8> third = build_adf("Third", false, test_files());
    AdfVolume third_volume{};
    CHECK(adf_mount(third.data(), third.size(), third_volume) == FsError::Ok);
    CHECK(g_dos.replace_disk(1, &third_volume));
    r.workbench.refresh_volumes();
    CHECK_EQ(r.find_icon("Second"), Workbench::kNoIcon);
    CHECK(r.find_icon("Third") != Workbench::kNoIcon);
    CHECK_EQ(r.find_window("Second:"), Workbench::kNoWindow);
    CHECK(r.find_icon("HombreTest") != Workbench::kNoIcon);

    // Nothing changed: the icons stay as they are.
    const u32 third_icon = r.find_icon("Third");
    r.workbench.refresh_volumes();
    CHECK_EQ(r.find_icon("Third"), third_icon);

    CHECK(g_dos.replace_disk(1, nullptr));
    r.workbench.refresh_volumes();
    CHECK_EQ(r.find_icon("Third"), Workbench::kNoIcon);
    CHECK(r.find_icon("Ram Disk") != Workbench::kNoIcon);
}

// A disk without a file system has an icon named after its drive, which
// opens nothing, and goes when the disk is taken out or changed.
void a_disk_without_a_file_system_shows_an_ndos_icon() {
    Rig r(test_files(), build_adf("Second", false, test_files()), 1);
    r.workbench.open_desktop();
    CHECK(g_dos.replace_disk(1, nullptr, true));
    r.workbench.refresh_volumes();
    CHECK_EQ(r.find_icon("Second"), Workbench::kNoIcon);
    const u32 ndos = r.find_icon("DF1:NDOS");
    CHECK(ndos != Workbench::kNoIcon);
    r.workbench.refresh_volumes();
    CHECK_EQ(r.find_icon("DF1:NDOS"), ndos);
    r.workbench.open_icon(0, ndos);
    CHECK_EQ(r.find_window("DF1:NDOS:"), Workbench::kNoWindow);
    CHECK_EQ(r.find_window("DF1:"), Workbench::kNoWindow);

    std::vector<u8> third = build_adf("Third", false, test_files());
    AdfVolume third_volume{};
    CHECK(adf_mount(third.data(), third.size(), third_volume) == FsError::Ok);
    CHECK(g_dos.replace_disk(1, &third_volume));
    r.workbench.refresh_volumes();
    CHECK_EQ(r.find_icon("DF1:NDOS"), Workbench::kNoIcon);
    CHECK(r.find_icon("Third") != Workbench::kNoIcon);

    CHECK(g_dos.replace_disk(1, nullptr, true));
    r.workbench.refresh_volumes();
    CHECK(r.find_icon("DF1:NDOS") != Workbench::kNoIcon);
    CHECK(g_dos.replace_disk(1, nullptr));
    r.workbench.refresh_volumes();
    CHECK_EQ(r.find_icon("DF1:NDOS"), Workbench::kNoIcon);
}

// The DiskObject an AppIcon shows and the port of its messages stay when
// the system monitor ends the program they came from: the Workbench still
// draws the one and sends to the other.
void an_app_icons_object_outlives_an_ended_program() {
    Rig r;
    r.workbench.open_desktop();
    // A one-segment seglist holding the code at 0x1800 the call returns to.
    r.put32(0x17F8, 0x808);
    r.put32(0x17FC, 0);
    const u32 task = g_exec.this_task();
    CHECK(g_exec.begin_program(task, 0x17FC >> 2, true) != 0);
    const u32 object = g_icon.default_object(kWBDisk);
    CHECK(object != 0);
    r.put32(kStack - 4, 0x1804);
    r.m.cpu.a[7] = kStack - 4;
    g_exec.claim_for_program(object, 64);
    const u32 port = g_exec.create_port();
    g_exec.claim_for_program(port, MP_SIZE);
    r.m.cpu.a[7] = kStack;
    const u32 name = kData + 0x400;
    for (u32 i = 0; i < 5; ++i) {
        r.put8(name + i, static_cast<u32>("App\0"[i]));
    }
    CHECK(r.workbench.add_app_icon(9, 0x22, name, port, 0, object, 0) != 0);

    r.put16(0x1000, 0x60FE);
    g_jit.flush();
    g_exec.request_rescue(Rescue::End, static_cast<u32>(g_exec.scheduler().current()), task);
    r.m.cpu.pc = 0x1000;
    CHECK_EQ(g_jit.run(100), ExitReason::Stopped);
    g_exec.end_program(task);
    CHECK(logged("exec: freed 0 blocks, 0 bytes, of an ended program; kept 2"));
    r.workbench.open_icon(0, r.find_icon("App"));
    CHECK_EQ(r.workbench.app_messages().size(), 1u);
}

void app_registrations_add_and_remove() {
    Rig r;
    r.workbench.open_desktop();
    const u32 window = r.workbench.add_app_window(7, 0x11, 0, 0, 0);
    CHECK(window != 0);
    CHECK_EQ(r.get32(window), 0u);
    CHECK_EQ(r.workbench.apps().size(), 1u);
    CHECK_EQ(r.workbench.apps()[0].id, 7u);
    CHECK_EQ(r.workbench.apps()[0].user, 0x11u);
    CHECK(r.workbench.remove_app_window(window));
    CHECK(r.workbench.apps().empty());
    CHECK(!r.workbench.remove_app_window(window));

    const u32 object = g_icon.default_object(kWBDisk);
    CHECK(object != 0);
    const u32 name = kData + 0x400;
    for (u32 i = 0; i < 5; ++i) {
        r.put8(name + i, static_cast<u32>("App\0"[i]));
    }
    const u32 app_icon = r.workbench.add_app_icon(9, 0x22, name, 0, 0, object, 0);
    CHECK(app_icon != 0);
    const u32 icon = r.find_icon("App");
    CHECK(icon != Workbench::kNoIcon);
    CHECK_EQ(r.workbench.icon(icon).type, Workbench::kAppIcon);
    r.workbench.remove_app_icon(app_icon);
    CHECK_EQ(r.find_icon("App"), Workbench::kNoIcon);
    g_icon.free_object(object);

    const u32 item = r.workbench.add_app_menu_item(11, 0x33, 0, 0, 0);
    CHECK(item != 0);
    r.workbench.remove_app_menu_item(item);
    CHECK(r.workbench.apps().empty());
}

void app_vectors_take_their_arguments_from_the_documented_registers() {
    Rig r;
    r.workbench.open_desktop();
    const u32 object = g_icon.default_object(kWBDisk);
    CHECK(object != 0);
    const u32 name = kData + 0x400;
    for (u32 i = 0; i < 6; ++i) {
        r.put8(name + i, static_cast<u32>("Hatch"[i]));
    }

    // AddAppIconA: the lock, which is always 0, is in A2 and the
    // DiskObject in A3.
    r.m.cpu.d[0] = 9;
    r.m.cpu.d[1] = 0x22;
    r.m.cpu.d[2] = 0x7777;
    r.m.cpu.a[0] = name;
    r.m.cpu.a[1] = kData + 0x500;
    r.m.cpu.a[2] = 0;
    r.m.cpu.a[3] = object;
    r.m.cpu.a[4] = 0;
    const u32 app_icon = r.result(r.workbench.base(), workbench_lvo::AddAppIconA);
    CHECK(app_icon != 0);
    const u32 icon = r.find_icon("Hatch");
    CHECK(icon != Workbench::kNoIcon);
    CHECK_EQ(r.workbench.icon(icon).object, object);
    CHECK_EQ(r.workbench.apps()[0].id, 9u);
    CHECK_EQ(r.workbench.apps()[0].user, 0x22u);

    // RemoveAppIcon is TRUE for the handle and FALSE once it is gone.
    r.m.cpu.a[0] = app_icon;
    CHECK_EQ(r.result(r.workbench.base(), workbench_lvo::RemoveAppIcon), 1u);
    CHECK_EQ(r.find_icon("Hatch"), Workbench::kNoIcon);
    r.m.cpu.a[0] = app_icon;
    CHECK_EQ(r.result(r.workbench.base(), workbench_lvo::RemoveAppIcon), 0u);

    // Without a DiskObject there is no AppIcon.
    r.m.cpu.a[0] = name;
    r.m.cpu.a[2] = object;
    r.m.cpu.a[3] = 0;
    CHECK_EQ(r.result(r.workbench.base(), workbench_lvo::AddAppIconA), 0u);

    r.m.cpu.d[0] = 3;
    r.m.cpu.d[1] = 4;
    r.m.cpu.a[0] = 0;
    r.m.cpu.a[1] = 0;
    r.m.cpu.a[2] = 0;
    const u32 app_window = r.result(r.workbench.base(), workbench_lvo::AddAppWindowA);
    CHECK(app_window != 0);
    r.m.cpu.a[0] = app_window;
    CHECK_EQ(r.result(r.workbench.base(), workbench_lvo::RemoveAppMenuItem), 0u);
    r.m.cpu.a[0] = app_window;
    CHECK_EQ(r.result(r.workbench.base(), workbench_lvo::RemoveAppWindow), 1u);
    g_icon.free_object(object);
}

void a_drawer_window_keeps_its_title_when_the_memory_it_came_from_is_reused() {
    Rig r;
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    const u32 root = r.find_window("HombreTest:");
    CHECK(root != Workbench::kNoWindow);
    const u32 window = r.workbench.window(root).window;
    // Blocks of the size the title was built in, filled with other bytes.
    for (u32 i = 0; i < 16; ++i) {
        const u32 block = g_exec.raw_alloc(11, MEMF_PUBLIC);
        CHECK(block != 0);
        for (u32 k = 0; k < 11; ++k) {
            r.put8(block + k, '#');
        }
    }
    CHECK(r.window_title(window) == "HombreTest");
    CHECK(r.window_title(r.workbench.window(0).window) == "Workbench");
}

void open_parent_opens_the_drawer_above() {
    Rig r;
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    const u32 root = r.find_window("HombreTest:");
    r.workbench.open_icon(root, r.find_icon("Tools"));
    const u32 tools = r.find_window("HombreTest:Tools");
    CHECK(tools != Workbench::kNoWindow);
    r.workbench.open_icon(tools, r.find_icon("Sub"));
    const u32 sub = r.find_window("HombreTest:Tools/Sub");
    CHECK(sub != Workbench::kNoWindow);
    CHECK(r.find_icon("Deep") != Workbench::kNoIcon);

    // With the drawers above closed, Open Parent opens each again at the
    // place its icon gives it.
    r.workbench.close_drawer(tools);
    r.workbench.close_drawer(root);
    CHECK_EQ(r.find_window("HombreTest:Tools"), Workbench::kNoWindow);
    r.workbench.open_parent(sub);
    const u32 tools_again = r.find_window("HombreTest:Tools");
    CHECK(tools_again != Workbench::kNoWindow);
    const u32 tools_window = r.workbench.window(tools_again).window;
    CHECK(r.window_title(tools_window) == "Tools");
    CHECK_EQ(r.get16(tools_window + wd_LeftEdge), 30u);
    CHECK_EQ(r.get16(tools_window + wd_TopEdge), 50u);
    CHECK_EQ(r.get16(tools_window + wd_Width), 300u);
    CHECK(r.find_icon("Proj") != Workbench::kNoIcon);

    r.workbench.open_parent(tools_again);
    const u32 root_again = r.find_window("HombreTest:");
    CHECK(root_again != Workbench::kNoWindow);
    CHECK(r.window_title(r.workbench.window(root_again).window) == "HombreTest");

    // An open parent only comes forward, and a disk has none.
    const usize open_before = r.workbench.windows().size();
    r.workbench.open_parent(sub);
    r.workbench.open_parent(root_again);
    r.workbench.open_parent(0);
    CHECK_EQ(r.workbench.windows().size(), open_before);
}

void a_click_shows_the_icon_selected_and_a_rescan_drops_the_selection() {
    Rig r;
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    const u32 root = r.find_window("HombreTest:");
    r.workbench.open_icon(root, r.find_icon("Tools"));
    const u32 tools = r.find_window("HombreTest:Tools");
    CHECK(tools != Workbench::kNoWindow);
    const Workbench::DrawerWindow drawer = r.workbench.window(tools);
    const Workbench::IconEntry tool = r.workbench.icon(r.find_icon("Tool"));

    auto image = [&]() {
        std::vector<u32> pens;
        for (i32 y = 0; y < 12; ++y) {
            for (i32 x = 0; x < 32; ++x) {
                pens.push_back(r.window_pixel(drawer.window, drawer.inner_left + tool.left + x,
                                              drawer.inner_top + tool.top + y));
            }
        }
        return pens;
    };
    const std::vector<u32> plain = image();

    // A mark where no icon is: a click must paint only the icons it
    // changes, so the mark stays.
    const i32 mark_x = drawer.inner_left + 170;
    const i32 mark_y = drawer.inner_top + 62;
    g_graphics.set_pens(drawer.rp, 3, 0, ndk::JAM1);
    g_graphics.rect_fill(drawer.rp, mark_x, mark_y, mark_x, mark_y);
    CHECK_EQ(r.window_pixel(drawer.window, mark_x, mark_y), 3u);

    // The icon has no second image: selected, every pen of it is inverted.
    r.click(tools, tool.left + 3, tool.top + 3);
    const std::vector<u32> selected = image();
    CHECK(selected != plain);
    for (usize i = 0; i < plain.size(); ++i) {
        CHECK_EQ(selected[i], plain[i] ^ 3u);
    }
    CHECK_EQ(r.window_pixel(drawer.window, mark_x, mark_y), 3u);

    // A click beside every icon lets it go.
    r.click(tools, 170, 62);
    CHECK(image() == plain);
    CHECK_EQ(r.window_pixel(drawer.window, mark_x, mark_y), 3u);
    r.click(tools, tool.left + 3, tool.top + 3);

    // Rescanning the drawer draws it unselected again.
    r.put8(kData + 0x400, 0);
    const char path[] = "HombreTest:Tools";
    for (u32 i = 0; i < sizeof path; ++i) {
        r.put8(kData + 0x400 + i, static_cast<u32>(path[i]));
    }
    CHECK(r.workbench.update_workbench(kData + 0x400));
    CHECK(image() == plain);

    // A click on the icon and one beside it: selected, then cleared.
    r.click(tools, tool.left + 3, tool.top + 3);
    CHECK(image() == selected);
    r.click(tools, 250, 5);
    CHECK(image() == plain);
}

void the_desktop_waits_on_the_signals_of_its_ports() {
    Rig r;
    r.workbench.open_desktop();
    const u32 reply_bit = r.get8(r.workbench.reply_port() + mp_SigBit);
    const u32 window_bit = r.get8(r.workbench.window_port() + mp_SigBit);
    CHECK(reply_bit != window_bit);
    CHECK_EQ(r.workbench.wait_mask(), (1u << reply_bit) | (1u << window_bit));
    CHECK_EQ(r.get32(r.workbench.window(0).window + wd_UserPort), r.workbench.window_port());

    // Every window of the desktop uses the one port, so another window adds
    // no signal to wait on.
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    const u32 root = r.find_window("HombreTest:");
    CHECK_EQ(r.get32(r.workbench.window(root).window + wd_UserPort), r.workbench.window_port());
    CHECK_EQ(r.workbench.wait_mask(), (1u << reply_bit) | (1u << window_bit));

    // Nothing waits at the ports once they are read; a click in the
    // window raises its signal again.
    r.workbench.pump();
    g_exec.wait_for(r.workbench.wait_mask(), 0);
    CHECK_EQ(g_exec.wait_for(r.workbench.wait_mask(), 0), 0u);
    const Workbench::DrawerWindow& w = r.workbench.window(root);
    const i32 x = static_cast<i32>(r.get16(w.window + wd_LeftEdge)) + w.inner_left + 250;
    const i32 y = static_cast<i32>(r.get16(w.window + wd_TopEdge)) + w.inner_top + 100;
    g_intuition.pointer_event(x, y, 1, 1, 0, true);
    CHECK_EQ(g_exec.wait_for(r.workbench.wait_mask(), 0), 1u << window_bit);
    CHECK(!r.workbench.pump());

    // A message still queued for a window goes with it when it closes, and
    // the port stays.
    g_intuition.pointer_event(x, y, 0, 0, 1, false);
    CHECK_EQ(g_exec.wait_for(r.workbench.wait_mask(), 0), 1u << window_bit);
    r.workbench.close_drawer(root);
    CHECK_EQ(g_exec.get_message(r.workbench.window_port()), 0u);
    CHECK_EQ(r.workbench.wait_mask(), (1u << reply_bit) | (1u << window_bit));
    CHECK(!r.workbench.pump());
}

// With more replies at the port than one pass takes, as with that many
// programs ending at once, the pass asks for another.
void replies_a_pass_leaves_ask_for_another_pass() {
    Rig r;
    r.workbench.open_desktop();
    r.workbench.pump();
    constexpr u32 kMessages = 300;
    for (u32 i = 0; i < kMessages; ++i) {
        CHECK(g_exec.post_message(r.workbench.reply_port(), kData + 0x1000 + i * 32));
    }
    CHECK(r.workbench.pump());
    CHECK(!r.workbench.pump());
    CHECK_EQ(g_exec.get_message(r.workbench.reply_port()), 0u);
}

void a_resized_drawer_is_measured_again() {
    Rig r;
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    const u32 root = r.find_window("HombreTest:");
    const Workbench::DrawerWindow before = r.workbench.window(root);
    g_intuition.size_window_to(before.window, 400, 200);
    r.workbench.pump();
    const Workbench::DrawerWindow& after = r.workbench.window(root);
    CHECK_EQ(after.inner_width, before.inner_width + 400 - kDefaultDrawerWidth);
    CHECK_EQ(after.inner_height, before.inner_height + 200 - kDefaultDrawerHeight);
}

void the_startup_message_signals_the_started_process() {
    Rig r;
    r.workbench.open_desktop();
    Workbench::IconEntry icon;
    std::strcpy(icon.file, "Tiny");
    std::strcpy(icon.name, "Tiny");
    icon.stack_size = 4096;
    CHECK(r.workbench.start_tool(icon, "HombreTest:Tools"));
    const Workbench::RunningTool tool = *r.find_tool("Tiny");

    // The message is the one on the process's port, and the port's signal
    // is set in the task for a program that waits for it.
    const u32 port = tool.process + pr_MsgPort;
    CHECK_EQ(r.get32(port + mp_MsgList), tool.message);
    CHECK_EQ(r.get32(tool.process + TC_SIGRECVD) & (1u << r.get8(port + mp_SigBit)),
             1u << r.get8(port + mp_SigBit));
    for (const std::string& line : g_lines) {
        CHECK(line.find("Signal to unknown task") == std::string::npos);
    }
    CHECK(r.workbench.tool_reply(tool.message));
}

void a_program_that_ends_without_replying_gives_back_what_it_held() {
    Rig r;
    r.workbench.open_desktop();
    Workbench::IconEntry icon;
    std::strcpy(icon.file, "Tiny");
    std::strcpy(icon.name, "Tiny");
    icon.stack_size = 4096;
    const u32 before = r.free_bytes();
    CHECK(r.workbench.start_tool(icon, "HombreTest:Tools"));
    const Workbench::RunningTool tool = *r.find_tool("Tiny");

    // While its process lives the program keeps its record.
    r.workbench.reap_tools();
    CHECK(r.find_tool("Tiny") != nullptr);

    // The process is removed as a faulted one is, its message unanswered.
    r.m.cpu.a[1] = tool.process;
    CHECK_EQ(r.call(g_exec.exec_base(), exec_lvo::RemTask), ExitReason::Halt);
    r.workbench.pump();
    CHECK(r.find_tool("Tiny") == nullptr);
    CHECK(logged("workbench: Tiny ended without a reply"));
    CHECK(!g_dos.unlock_path(tool.locks[0].lock));
    CHECK_EQ(r.free_bytes(), before);
}

void menu_strip_lists_the_titles_and_disabled_items() {
    Rig r;
    r.workbench.open_desktop();
    u32 menu = r.workbench.menu();
    CHECK(menu != 0);
    const char* titles[] = {"Workbench", "Window", "Icons", "Tools"};
    for (const char* want : titles) {
        CHECK(menu != 0);
        CHECK(r.read_str(r.get32(menu + mu_MenuName)) == want);
        CHECK_EQ(r.get16(menu + mu_Flags), MENUENABLED);
        menu = r.get32(menu + mu_NextMenu);
    }
    CHECK_EQ(menu, 0u);

    const u32 first = r.workbench.menu();
    const u32 windows = r.get32(first + mu_NextMenu);
    const u32 icons = r.get32(windows + mu_NextMenu);
    CHECK(windows != 0 && icons != 0);

    const u32 new_drawer = r.get32(windows + mu_FirstItem);
    const u32 open_parent = r.get32(new_drawer + mi_NextItem);
    CHECK(r.read_str(r.get32(r.get32(new_drawer + mi_ItemFill) + it_IText)) == "New Drawer");
    CHECK_EQ(r.get16(new_drawer + mi_Flags) & ITEMENABLED, ITEMENABLED);
    CHECK(r.read_str(r.get32(r.get32(open_parent + mi_ItemFill) + it_IText)) == "Open Parent");
    CHECK_EQ(r.get16(open_parent + mi_Flags) & ITEMENABLED, ITEMENABLED);
    CHECK_EQ(r.get16(open_parent + mi_Flags) & ITEMTEXT, ITEMTEXT);

    const u32 open = r.get32(icons + mu_FirstItem);
    CHECK(r.read_str(r.get32(r.get32(open + mi_ItemFill) + it_IText)) == "Open");
    CHECK_EQ(r.get16(open + mi_Flags) & ITEMENABLED, 0u);
    const u32 copy = r.get32(open + mi_NextItem);
    CHECK_EQ(r.get16(copy + mi_Flags) & ITEMENABLED, 0u);
    const u32 rename = r.get32(copy + mi_NextItem);
    CHECK(r.read_str(r.get32(r.get32(rename + mi_ItemFill) + it_IText)) == "Rename...");
    CHECK_EQ(r.get16(rename + mi_Flags) & ITEMENABLED, 0u);
    const u32 information = r.get32(rename + mi_NextItem);
    CHECK(r.read_str(r.get32(r.get32(information + mi_ItemFill) + it_IText)) == "Information...");
    CHECK_EQ(r.get16(information + mi_Flags) & ITEMENABLED, 0u);

    const u32 workbench_items = r.get32(first + mu_FirstItem);
    const u32 redraw_all = r.get32(r.get32(workbench_items + mi_NextItem) + mi_NextItem);
    CHECK(r.read_str(r.get32(r.get32(redraw_all + mi_ItemFill) + it_IText)) == "Redraw All");
    CHECK_EQ(r.get16(redraw_all + mi_Flags) & ITEMENABLED, ITEMENABLED);
    const u32 update_all = r.get32(redraw_all + mi_NextItem);
    CHECK(r.read_str(r.get32(r.get32(update_all + mi_ItemFill) + it_IText)) == "Update All");
    CHECK_EQ(r.get16(update_all + mi_Flags) & ITEMENABLED, ITEMENABLED);
    const u32 last_message = r.get32(update_all + mi_NextItem);
    CHECK_EQ(r.get16(last_message + mi_Flags) & ITEMENABLED, ITEMENABLED);
    const u32 about = r.get32(last_message + mi_NextItem);
    CHECK(r.read_str(r.get32(r.get32(about + mi_ItemFill) + it_IText)) == "About...");
    CHECK_EQ(r.get16(about + mi_Flags) & ITEMENABLED, ITEMENABLED);
    CHECK_EQ(r.get16(about + mi_Flags) & ITEMTEXT, ITEMTEXT);

    const u32 update = r.get32(r.get32(open_parent + mi_NextItem) + mi_NextItem);
    CHECK(r.read_str(r.get32(r.get32(update + mi_ItemFill) + it_IText)) == "Update");
    CHECK_EQ(r.get16(update + mi_Flags) & ITEMENABLED, ITEMENABLED);

    // Window > Snapshot opens Window and All; Icons > Snapshot and
    // Unsnapshot are ghosted while no icon is selected.
    u32 window_item = r.get32(windows + mu_FirstItem);
    for (u32 i = 0; i < 6; ++i) {
        window_item = r.get32(window_item + mi_NextItem);
    }
    CHECK(r.read_str(r.get32(r.get32(window_item + mi_ItemFill) + it_IText)) == "Snapshot");
    CHECK_EQ(r.get16(window_item + mi_Flags) & ITEMENABLED, ITEMENABLED);
    const u32 sub_window = r.get32(window_item + mi_SubItem);
    CHECK(sub_window != 0);
    CHECK(r.read_str(r.get32(r.get32(sub_window + mi_ItemFill) + it_IText)) == "Window");
    const u32 sub_all = r.get32(sub_window + mi_NextItem);
    CHECK(r.read_str(r.get32(r.get32(sub_all + mi_ItemFill) + it_IText)) == "All");
    CHECK_EQ(r.get32(sub_all + mi_NextItem), 0u);
    u32 icon_item = r.get32(icons + mu_FirstItem);
    for (u32 i = 0; i < 4; ++i) {
        icon_item = r.get32(icon_item + mi_NextItem);
    }
    CHECK(r.read_str(r.get32(r.get32(icon_item + mi_ItemFill) + it_IText)) == "Snapshot");
    CHECK_EQ(r.get16(icon_item + mi_Flags) & ITEMENABLED, 0u);
    const u32 unsnapshot = r.get32(icon_item + mi_NextItem);
    CHECK(r.read_str(r.get32(r.get32(unsnapshot + mi_ItemFill) + it_IText)) == "Unsnapshot");
    CHECK_EQ(r.get16(unsnapshot + mi_Flags) & ITEMENABLED, 0u);

    // Window > View By opens the five views, Icon checked.
    u32 view_by = r.get32(windows + mu_FirstItem);
    for (u32 i = 0; i < 8; ++i) {
        view_by = r.get32(view_by + mi_NextItem);
    }
    CHECK(r.read_str(r.get32(r.get32(view_by + mi_ItemFill) + it_IText)) == "View By");
    CHECK_EQ(r.get16(view_by + mi_Flags) & ITEMENABLED, ITEMENABLED);
    u32 view = r.get32(view_by + mi_SubItem);
    CHECK(r.read_str(r.get32(r.get32(view + mi_ItemFill) + it_IText)) == "Icon");
    CHECK_EQ(r.get16(view + mi_Flags) & CHECKED, CHECKED);
    const char* views[] = {"Name", "Date", "Size", "Type"};
    for (const char* want : views) {
        view = r.get32(view + mi_NextItem);
        CHECK(view != 0);
        CHECK(r.read_str(r.get32(r.get32(view + mi_ItemFill) + it_IText)) == want);
        CHECK_EQ(r.get16(view + mi_Flags) & CHECKED, 0u);
        CHECK_EQ(r.get16(view + mi_Flags) & ITEMENABLED, ITEMENABLED);
    }
    CHECK_EQ(r.get32(view + mi_NextItem), 0u);
}

void backdrop_toggles_the_root_window() {
    Rig r;
    r.workbench.open_desktop();
    CHECK(r.workbench.backdrop());
    const u32 backdrop_window = r.workbench.window(0).window;
    CHECK_EQ(r.get32(backdrop_window + wd_Flags) & WFLG_BACKDROP, WFLG_BACKDROP);

    const u32 item = r.get32(r.workbench.menu() + mu_FirstItem);
    CHECK(r.read_str(r.get32(r.get32(item + mi_ItemFill) + it_IText)) == "Backdrop");
    const u32 flags = r.get16(item + mi_Flags);
    CHECK_EQ(flags & ITEMENABLED, ITEMENABLED);
    CHECK_EQ(flags & (CHECKIT | MENUTOGGLE | CHECKED), static_cast<u32>(CHECKIT | MENUTOGGLE | CHECKED));

    const u32 volume = r.find_icon("HombreTest");
    const u32 ram = r.find_icon("Ram Disk");
    const i32 volume_left = r.workbench.icon(volume).left;
    const i32 volume_top = r.workbench.icon(volume).top;
    const i32 ram_left = r.workbench.icon(ram).left;
    const i32 ram_top = r.workbench.icon(ram).top;

    r.workbench.open_icon(0, volume);
    const u32 drawer = r.find_window("HombreTest:");
    CHECK(drawer != Workbench::kNoWindow);
    const u32 drawer_window = r.workbench.window(drawer).window;
    const u32 before = r.free_bytes();

    // Intuition turns the check mark off before the pick reaches the
    // desktop.
    r.put16(item + mi_Flags, r.get16(item + mi_Flags) & ~CHECKED);
    r.workbench.menu_pick(0, 0);
    CHECK(!r.workbench.backdrop());
    CHECK(logged("workbench: backdrop off"));
    CHECK(r.workbench.has_window(Workbench::kRootWindow));
    const Workbench::DrawerWindow& root = r.workbench.window(Workbench::kRootWindow);
    CHECK(r.window_title(root.window) == "Workbench");
    const u32 window_flags = r.get32(root.window + wd_Flags);
    CHECK_EQ(window_flags & (WFLG_BACKDROP | WFLG_BORDERLESS | WFLG_CLOSEGADGET), 0u);
    CHECK_EQ(window_flags & (WFLG_SIZEGADGET | WFLG_DRAGBAR | WFLG_DEPTHGADGET),
             WFLG_SIZEGADGET | WFLG_DRAGBAR | WFLG_DEPTHGADGET);
    CHECK(root.inner_left > 0 && root.inner_top > 0);
    CHECK_EQ(r.get32(root.window + 28), r.workbench.menu());  // wd_MenuStrip
    CHECK_EQ(r.get16(item + mi_Flags) & CHECKED, 0u);
    CHECK_EQ(r.find_icon("HombreTest"), volume);
    CHECK_EQ(r.find_icon("Ram Disk"), ram);
    for (u32 icon : {volume, ram}) {
        const Workbench::IconEntry& entry = r.workbench.icon(icon);
        CHECK(entry.left >= 0 && entry.left + entry.width <= root.inner_width);
        CHECK(entry.top >= 0 && entry.top + entry.height <= root.inner_height);
    }
    CHECK_EQ(r.find_window("HombreTest:"), drawer);
    CHECK_EQ(r.workbench.window(drawer).window, drawer_window);
    CHECK(r.read_str(r.get32(r.screen + sc_Title)).rfind("Hombre Workbench", 0) == 0);

    // A double click on the disk in the window finds its drawer open.
    const Workbench::IconEntry& disk = r.workbench.icon(volume);
    r.click(0, disk.left + 1, disk.top + 1);
    r.click(0, disk.left + 1, disk.top + 1);
    CHECK_EQ(r.find_window("HombreTest:"), drawer);
    CHECK_EQ(r.workbench.window(drawer).window, drawer_window);

    // A second pick off the menu is not needed to come back.
    r.workbench.set_backdrop(false);
    CHECK(!r.workbench.backdrop());
    r.workbench.set_backdrop(true);
    CHECK(r.workbench.backdrop());
    CHECK(logged("workbench: backdrop on"));
    const Workbench::DrawerWindow& again = r.workbench.window(0);
    CHECK_EQ(r.get32(again.window + wd_Flags) & WFLG_BACKDROP, WFLG_BACKDROP);
    CHECK_EQ(r.get16(again.window + wd_Width), 640u);
    CHECK_EQ(r.get16(again.window + wd_Height), 386u);
    CHECK_EQ(r.get16(item + mi_Flags) & CHECKED, CHECKED);
    CHECK_EQ(r.workbench.icon(volume).left, volume_left);
    CHECK_EQ(r.workbench.icon(volume).top, volume_top);
    CHECK_EQ(r.workbench.icon(ram).left, ram_left);
    CHECK_EQ(r.workbench.icon(ram).top, ram_top);
    // The window that closed made another active, which its message tells.
    r.workbench.pump();
    CHECK_EQ(r.free_bytes(), before);
}



// The ADF's drawer and the Ram Disk's window side by side.
struct TwoWindows {
    u32 tools = Workbench::kNoWindow;
    u32 ram = Workbench::kNoWindow;
};

TwoWindows open_tools_and_ram(Rig& r) {
    TwoWindows w;
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    const u32 root = r.find_window("HombreTest:");
    r.workbench.open_icon(root, r.find_icon_in(root, "Tools"));
    w.tools = r.find_window("HombreTest:Tools");
    CHECK(w.tools != Workbench::kNoWindow);
    r.workbench.close_drawer(root);
    g_intuition.move_window_to(r.workbench.window(w.tools).window, 20, 30);
    r.workbench.open_icon(0, r.find_icon_in(0, "Ram Disk"));
    w.ram = r.find_window("Ram Disk:");
    CHECK(w.ram != Workbench::kNoWindow);
    g_intuition.move_window_to(r.workbench.window(w.ram).window, 330, 200);
    return w;
}

// Windows taller than their icons keep, so the icons lie inside them.
void make_tall(Rig& r, const TwoWindows& w) {
    for (const u32 id : {w.tools, w.ram}) {
        g_intuition.size_window_to(r.workbench.window(id).window, 300, 160);
    }
    r.workbench.pump();
}

void put_ram_project(const std::string& name) {
    u32 error = 0;
    const u8 byte = 'x';
    CHECK(g_dos.write_file(("RAM:" + name).c_str(), &byte, 1, error));
    const u32 object = g_icon.default_object(kWBProject);
    CHECK(object != 0);
    CHECK(g_icon.save_object(("RAM:" + name).c_str(), object, error));
    g_icon.free_object(object);
}

// A project icon with a default tool and tool types; with_object adds the
// file it stands for, without it the icon has only the .info.
void put_ram_typed(const std::string& name, const std::vector<std::string>& types,
                   bool with_object = true) {
    u32 error = 0;
    const std::vector<u8> info = typed_project_info("OldTool", types, 4096, 10, 10);
    CHECK(g_dos.write_file(("RAM:" + name + ".info").c_str(), info.data(),
                           static_cast<u32>(info.size()), error));
    if (with_object) {
        const u8 byte = 'x';
        CHECK(g_dos.write_file(("RAM:" + name).c_str(), &byte, 1, error));
    }
}

// One click with Shift held at x, y of the window's inner area.
void shift_click_at(Rig& r, u32 window, i32 x, i32 y) {
    g_intuition.set_qualifier(1);
    r.click(window, x, y);
    g_intuition.set_qualifier(0);
}

// A pen 3 pixel written straight into the window's bitmap at x, y of its
// inner area: no repaint should touch it.
void mark_pixel(Rig& r, u32 window_index, i32 x, i32 y) {
    const Workbench::DrawerWindow& w = r.workbench.window(window_index);
    g_graphics.set_pens(w.rp, 3, 0, ndk::JAM1);
    g_graphics.rect_fill(w.rp, w.inner_left + x, w.inner_top + y, w.inner_left + x,
                         w.inner_top + y);
}

// The pens of a window's inner area, leaving out the points a test marked
// a full redraw would paint over.
std::vector<u32> inner_snapshot(const Rig& r, u32 window_index,
                                const std::vector<std::pair<i32, i32>>& skip) {
    const Workbench::DrawerWindow& w = r.workbench.window(window_index);
    std::vector<u32> pens;
    for (i32 y = 0; y < w.inner_height; ++y) {
        for (i32 x = 0; x < w.inner_width; ++x) {
            bool marked = false;
            for (const std::pair<i32, i32>& point : skip) {
                if (point.first == x && point.second == y) {
                    marked = true;
                    break;
                }
            }
            if (!marked) {
                pens.push_back(r.window_pixel(w.window, w.inner_left + x, w.inner_top + y));
            }
        }
    }
    return pens;
}

void an_icon_dragged_in_its_window_takes_the_new_place() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    make_tall(r, w);
    const u32 window = r.workbench.window(w.tools).window;

    // A press with a pixel of movement stays a click.
    const u32 tool = r.find_icon_in(w.tools, "Tool");
    r.press(w.tools, 103, 43);
    CHECK(r.workbench.drag().armed);
    CHECK_EQ(r.get32(window + wd_Flags) & WFLG_REPORTMOUSE, WFLG_REPORTMOUSE);
    r.move_held(r.screen_x(w.tools, 104), r.screen_y(w.tools, 43));
    CHECK(!r.workbench.drag().active);
    r.release(r.screen_x(w.tools, 104), r.screen_y(w.tools, 43));
    CHECK(!r.workbench.drag().armed);
    CHECK_EQ(r.get32(window + wd_Flags) & WFLG_REPORTMOUSE, 0u);
    CHECK_EQ(r.workbench.icon(tool).left, 100);
    CHECK_EQ(r.workbench.icon(tool).top, 40);

    // A drag moves the icon by where the pointer went.
    const u32 proj = r.find_icon_in(w.tools, "Proj");
    r.press(w.tools, 63, 83);
    r.move_held(r.screen_x(w.tools, 120), r.screen_y(w.tools, 30));
    CHECK(r.workbench.drag().active);
    r.release(r.screen_x(w.tools, 160), r.screen_y(w.tools, 23));
    CHECK(!r.workbench.drag().armed);
    CHECK_EQ(r.get32(window + wd_Flags) & WFLG_REPORTMOUSE, 0u);
    CHECK_EQ(r.workbench.icon(proj).left, 157);
    CHECK_EQ(r.workbench.icon(proj).top, 20);
    CHECK(r.workbench.icon(proj).placed);
    // Only in memory: the disk keeps the old place.
    CHECK(r.saved_place("HombreTest:Tools/Proj") == std::make_pair(60u, 80u));
}

void a_dragged_file_is_copied_moved_or_refused() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    make_tall(r, w);

    // From the disk to the Ram Disk: a copy, the icon where it was dropped.
    r.drag(w.tools, 63, 83, r.screen_x(w.ram, 153), r.screen_y(w.ram, 43));
    CHECK(logged("workbench: copied HombreTest:Tools/Proj to Ram Disk:"));
    CHECK(r.exists("RAM:Proj"));
    CHECK(r.exists("RAM:Proj.info"));
    CHECK(r.exists("HombreTest:Tools/Proj"));
    CHECK(r.saved_place("RAM:Proj") == std::make_pair(150u, 40u));
    const u32 copy = r.find_icon_in(w.ram, "Proj");
    CHECK(copy != Workbench::kNoIcon);
    CHECK_EQ(r.workbench.icon(copy).left, 150);
    CHECK_EQ(r.workbench.icon(copy).top, 40);
    CHECK(r.find_icon_in(w.tools, "Proj") != Workbench::kNoIcon);

    // Back to the disk: it cannot be written, and nothing changes.
    r.drag(w.ram, 153, 43, r.screen_x(w.tools, 200), r.screen_y(w.tools, 20));
    CHECK(logged("workbench: cannot copy Proj: Disk is write-protected"));
    CHECK(r.exists("RAM:Proj"));
    CHECK_EQ(r.workbench.icon(r.find_icon_in(w.ram, "Proj")).left, 150);

    // Onto a drawer of the same volume: a move, the icon without a place.
    r.make_dir("RAM:Box");
    u32 error = 0;
    const u32 drawer = g_icon.default_object(kWBDrawer);
    CHECK(g_icon.save_object("RAM:Box", drawer, error));
    g_icon.free_object(drawer);
    r.rescan("Ram Disk:");
    const Workbench::IconEntry box = r.workbench.icon(r.find_icon_in(w.ram, "Box"));
    r.drag(w.ram, 153, 43, r.screen_x(w.ram, box.left + 3), r.screen_y(w.ram, box.top + 3));
    CHECK(logged("workbench: moved Ram Disk:Proj to Ram Disk:Box"));
    CHECK(!r.exists("RAM:Proj"));
    CHECK(!r.exists("RAM:Proj.info"));
    CHECK(r.exists("RAM:Box/Proj"));
    CHECK(r.saved_place("RAM:Box/Proj") == std::make_pair(kNoIconPosition, kNoIconPosition));
    CHECK_EQ(r.find_icon_in(w.ram, "Proj"), Workbench::kNoIcon);

    // A drawer is no file to move.
    r.drag(w.tools, 203, 23, r.screen_x(w.ram, 200), r.screen_y(w.ram, 60));
    CHECK(logged("workbench: Sub cannot be moved there"));
}

void a_drag_ends_when_its_window_is_filled_again() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    make_tall(r, w);
    const u32 window = r.workbench.window(w.tools).window;
    r.press(w.tools, 63, 83);
    r.move_held(r.screen_x(w.tools, 120), r.screen_y(w.tools, 30));
    CHECK(r.workbench.drag().active);
    r.rescan("HombreTest:Tools");
    CHECK(!r.workbench.drag().armed);
    CHECK_EQ(r.get32(window + wd_Flags) & WFLG_REPORTMOUSE, 0u);
    r.release(r.screen_x(w.tools, 120), r.screen_y(w.tools, 30));
    const u32 proj = r.find_icon_in(w.tools, "Proj");
    CHECK_EQ(r.workbench.icon(proj).left, 60);
    CHECK_EQ(r.workbench.icon(proj).top, 80);
}

void a_dragged_icon_leaves_the_rest_of_its_window_painted() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    const Workbench::DrawerWindow tools = r.workbench.window(w.tools);
    const u32 tool = r.find_icon_in(w.tools, "Tool");
    const Workbench::IconEntry before = r.workbench.icon(tool);

    mark_pixel(r, w.tools, 170, 62);
    CHECK_EQ(r.window_pixel(tools.window, tools.inner_left + 170, tools.inner_top + 62), 3u);

    // The press selects the icon, so its moved copy shows selected too.
    r.press(w.tools, before.left + 3, before.top + 3);
    std::vector<u32> image;
    for (i32 y = 0; y < before.height; ++y) {
        for (i32 x = 0; x < before.width; ++x) {
            image.push_back(r.window_pixel(tools.window, tools.inner_left + before.left + x,
                                           tools.inner_top + before.top + y));
        }
    }
    r.move_held(r.screen_x(w.tools, 160), r.screen_y(w.tools, 23));
    r.release(r.screen_x(w.tools, 160), r.screen_y(w.tools, 23));
    const Workbench::IconEntry after = r.workbench.icon(tool);
    CHECK_EQ(after.left, 157);
    CHECK_EQ(after.top, 20);

    // The old place shows the background again.
    CHECK_EQ(r.window_pixel(tools.window, tools.inner_left + before.left + 3,
                            tools.inner_top + before.top + 3), 0u);
    CHECK_EQ(r.window_pixel(tools.window, tools.inner_left + before.left + 28,
                            tools.inner_top + before.top + 8), 0u);

    // The icon shows at the new place exactly as it did before the move.
    for (i32 y = 0; y < before.height; ++y) {
        for (i32 x = 0; x < before.width; ++x) {
            CHECK_EQ(r.window_pixel(tools.window, tools.inner_left + after.left + x,
                                    tools.inner_top + after.top + y),
                     image[static_cast<usize>(y * before.width + x)]);
        }
    }
    // The mark stood outside both places and survives.
    CHECK_EQ(r.window_pixel(tools.window, tools.inner_left + 170, tools.inner_top + 62), 3u);
}

void a_drag_between_windows_repaints_only_what_changed() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    make_tall(r, w);
    const Workbench::DrawerWindow tools = r.workbench.window(w.tools);
    const Workbench::DrawerWindow ram = r.workbench.window(w.ram);
    mark_pixel(r, w.tools, 170, 62);
    mark_pixel(r, w.ram, 40, 60);
    CHECK_EQ(r.window_pixel(tools.window, tools.inner_left + 170, tools.inner_top + 62), 3u);
    CHECK_EQ(r.window_pixel(ram.window, ram.inner_left + 40, ram.inner_top + 60), 3u);

    // A project copied to the Ram Disk window takes its icon along.
    r.drag(w.tools, 63, 83, r.screen_x(w.ram, 153), r.screen_y(w.ram, 43));
    CHECK(r.find_icon_in(w.ram, "Proj") != Workbench::kNoIcon);

    // Both marks stood clear of the icons that changed.
    CHECK_EQ(r.window_pixel(tools.window, tools.inner_left + 170, tools.inner_top + 62), 3u);
    CHECK_EQ(r.window_pixel(ram.window, ram.inner_left + 40, ram.inner_top + 60), 3u);

    // What the drop painted matches a full redraw, the marks aside.
    const std::vector<std::pair<i32, i32>> tools_mark{{170, 62}};
    const std::vector<std::pair<i32, i32>> ram_mark{{40, 60}};
    const std::vector<u32> tools_before = inner_snapshot(r, w.tools, tools_mark);
    const std::vector<u32> ram_before = inner_snapshot(r, w.ram, ram_mark);
    r.workbench.menu_pick(0, (2 << 5) | (31 << 11));  // Workbench > Redraw All
    CHECK(inner_snapshot(r, w.tools, tools_mark) == tools_before);
    CHECK(inner_snapshot(r, w.ram, ram_mark) == ram_before);
}

void a_grown_drawer_keeps_its_paint_and_paints_the_new_strips() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    const Workbench::DrawerWindow before = r.workbench.window(w.tools);
    mark_pixel(r, w.tools, 170, 62);
    CHECK_EQ(r.window_pixel(before.window, before.inner_left + 170, before.inner_top + 62), 3u);

    g_intuition.size_window_to(before.window, 400, 200);
    r.workbench.pump();
    const Workbench::DrawerWindow after = r.workbench.window(w.tools);
    CHECK_EQ(after.inner_width, before.inner_width + 100);
    CHECK_EQ(after.inner_height, before.inner_height + 80);
    // The mark lay in the part the window kept.
    CHECK_EQ(r.window_pixel(after.window, after.inner_left + 170, after.inner_top + 62), 3u);

    // The new strips match a full redraw, the mark aside.
    const std::vector<std::pair<i32, i32>> mark{{170, 62}};
    const std::vector<u32> grown = inner_snapshot(r, w.tools, mark);
    r.workbench.menu_pick(0, (2 << 5) | (31 << 11));
    CHECK(inner_snapshot(r, w.tools, mark) == grown);
}

void a_shrink_and_grow_before_the_message_paints_what_was_lost() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    const Workbench::DrawerWindow before = r.workbench.window(w.tools);
    mark_pixel(r, w.tools, 170, 20);
    CHECK_EQ(r.window_pixel(before.window, before.inner_left + 170, before.inner_top + 20), 3u);

    // Shrunk and grown again before the one NEWSIZE is handled.
    g_intuition.size_window_to(before.window, 200, 80);
    g_intuition.size_window_to(before.window, 400, 200);
    r.workbench.pump();
    const Workbench::DrawerWindow after = r.workbench.window(w.tools);
    CHECK_EQ(after.inner_width, before.inner_width + 100);
    CHECK_EQ(after.inner_height, before.inner_height + 80);
    // The mark lay inside the smallest the window was and survives.
    CHECK_EQ(r.window_pixel(after.window, after.inner_left + 170, after.inner_top + 20), 3u);

    // What the shrink cut off matches a full redraw, the mark aside.
    const std::vector<std::pair<i32, i32>> mark{{170, 20}};
    const std::vector<u32> grown = inner_snapshot(r, w.tools, mark);
    r.workbench.menu_pick(0, (2 << 5) | (31 << 11));
    CHECK(inner_snapshot(r, w.tools, mark) == grown);
}

void a_box_selects_the_icons_it_touches() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    const u32 window = r.workbench.window(w.tools).window;
    const u32 free = r.find_icon_in(w.tools, "Free");
    const u32 tool = r.find_icon_in(w.tools, "Tool");
    const i32 corner_x = r.screen_x(w.tools, 150);
    const i32 corner_y = r.screen_y(w.tools, 60);
    const u32 plain = r.screen_pixel(r.screen, corner_x, corner_y);

    // A box from the empty corner over Free and Tool.
    r.press(w.tools, 150, 60);
    r.move_held(r.screen_x(w.tools, 5), r.screen_y(w.tools, 5));
    CHECK(r.workbench.box().active);
    CHECK_EQ(r.workbench.window(w.tools).clicks.selected().size(), 2u);
    CHECK(r.workbench.window(w.tools).clicks.is_selected(free));
    CHECK(r.workbench.window(w.tools).clicks.is_selected(tool));
    CHECK_EQ(r.get32(window + wd_Flags) & WFLG_REPORTMOUSE, WFLG_REPORTMOUSE);
    CHECK(r.screen_pixel(r.screen, corner_x, corner_y) != plain);

    // Shrinking the box drops the icon it left.
    r.move_held(r.screen_x(w.tools, 5), r.screen_y(w.tools, 45));
    CHECK(r.workbench.window(w.tools).clicks.is_selected(tool));
    CHECK(!r.workbench.window(w.tools).clicks.is_selected(free));
    CHECK_EQ(r.workbench.window(w.tools).clicks.selected().size(), 1u);

    // The release takes the box away and leaves the selection.
    r.release(r.screen_x(w.tools, 5), r.screen_y(w.tools, 45));
    CHECK(!r.workbench.box().armed);
    CHECK_EQ(r.get32(window + wd_Flags) & WFLG_REPORTMOUSE, 0u);
    CHECK(r.workbench.window(w.tools).clicks.is_selected(tool));
    CHECK_EQ(r.screen_pixel(r.screen, corner_x, corner_y), plain);
}

void a_box_adds_to_the_selection_with_shift() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    const u32 tool = r.find_icon_in(w.tools, "Tool");
    const u32 free = r.find_icon_in(w.tools, "Free");
    r.click(w.tools, 103, 43);
    CHECK(r.workbench.window(w.tools).clicks.is_selected(tool));

    g_intuition.set_qualifier(1);
    r.press(w.tools, 50, 30);
    g_intuition.set_qualifier(0);
    r.move_held(r.screen_x(w.tools, 5), r.screen_y(w.tools, 5));
    CHECK_EQ(r.workbench.window(w.tools).clicks.selected().size(), 2u);
    CHECK_EQ(r.workbench.window(w.tools).clicks.selected()[0], tool);
    CHECK_EQ(r.workbench.window(w.tools).clicks.selected()[1], free);
    CHECK(r.workbench.window(w.tools).clicks.is_selected(tool));
    CHECK(r.workbench.window(w.tools).clicks.is_selected(free));
    r.release(r.screen_x(w.tools, 5), r.screen_y(w.tools, 5));
}

void a_box_without_shift_starts_from_nothing() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    const u32 tool = r.find_icon_in(w.tools, "Tool");
    const u32 free = r.find_icon_in(w.tools, "Free");
    r.click(w.tools, 103, 43);
    CHECK(r.workbench.window(w.tools).clicks.is_selected(tool));

    r.press(w.tools, 50, 30);
    r.move_held(r.screen_x(w.tools, 5), r.screen_y(w.tools, 5));
    CHECK(!r.workbench.window(w.tools).clicks.is_selected(tool));
    CHECK(r.workbench.window(w.tools).clicks.is_selected(free));
    CHECK_EQ(r.workbench.window(w.tools).clicks.selected().size(), 1u);
    r.release(r.screen_x(w.tools, 5), r.screen_y(w.tools, 5));
}

void a_box_is_clamped_to_the_inner_area() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    const u32 free = r.find_icon_in(w.tools, "Free");
    const u32 put = r.find_icon_in(w.tools, "Put");
    r.press(w.tools, 5, 5);
    r.move_held(r.screen_x(w.tools, 2000), r.screen_y(w.tools, 2000));
    CHECK(r.workbench.box().active);
    CHECK(r.workbench.window(w.tools).clicks.is_selected(free));
    // Put is below the visible inner area and so outside the clamped box.
    CHECK(!r.workbench.window(w.tools).clicks.is_selected(put));
    r.release(r.screen_x(w.tools, 2000), r.screen_y(w.tools, 2000));
}

void a_one_pixel_move_arms_a_box_without_activating_it() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    r.press(w.tools, 50, 30);
    CHECK(r.workbench.box().armed);
    CHECK(!r.workbench.box().active);
    r.move_held(r.screen_x(w.tools, 51), r.screen_y(w.tools, 30));
    CHECK(r.workbench.box().armed);
    CHECK(!r.workbench.box().active);
    r.release(r.screen_x(w.tools, 51), r.screen_y(w.tools, 30));
    CHECK(!r.workbench.box().armed);
}

void selected_icons_drag_together() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    const u32 tool = r.find_icon_in(w.tools, "Tool");
    const u32 free = r.find_icon_in(w.tools, "Free");
    r.click(w.tools, 103, 43);
    shift_click_at(r, w.tools, 26, 10);
    CHECK_EQ(r.workbench.window(w.tools).clicks.selected().size(), 2u);

    r.press(w.tools, 103, 43);
    r.move_held(r.screen_x(w.tools, 120), r.screen_y(w.tools, 60));
    r.release(r.screen_x(w.tools, 123), r.screen_y(w.tools, 63));
    CHECK_EQ(r.workbench.icon(tool).left, 120);
    CHECK_EQ(r.workbench.icon(tool).top, 60);
    CHECK_EQ(r.workbench.icon(free).left, 43);
    CHECK_EQ(r.workbench.icon(free).top, 27);
    CHECK(r.workbench.icon(tool).placed);
    CHECK(r.workbench.icon(free).placed);
}

void a_dragged_group_keeps_its_offset_at_the_edge() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    const u32 tool = r.find_icon_in(w.tools, "Tool");
    const u32 free = r.find_icon_in(w.tools, "Free");
    r.click(w.tools, 103, 43);
    shift_click_at(r, w.tools, 26, 10);

    r.press(w.tools, 103, 43);
    r.move_held(r.screen_x(w.tools, 13), r.screen_y(w.tools, 13));
    r.release(r.screen_x(w.tools, 13), r.screen_y(w.tools, 13));
    CHECK_EQ(r.workbench.icon(free).left, 0);
    CHECK_EQ(r.workbench.icon(free).top, 0);
    CHECK_EQ(r.workbench.icon(tool).left, 77);
    CHECK_EQ(r.workbench.icon(tool).top, 33);
    CHECK_EQ(r.workbench.icon(tool).left - r.workbench.icon(free).left, 77);
    CHECK_EQ(r.workbench.icon(tool).top - r.workbench.icon(free).top, 33);
}

void two_projects_dragged_to_a_window_arrive_there() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    make_tall(r, w);
    r.click(w.tools, 63, 83);
    shift_click_at(r, w.tools, 93, 83);
    CHECK_EQ(r.workbench.window(w.tools).clicks.selected().size(), 2u);

    r.press(w.tools, 63, 83);
    r.move_held(r.screen_x(w.ram, 153), r.screen_y(w.ram, 43));
    r.release(r.screen_x(w.ram, 153), r.screen_y(w.ram, 43));
    CHECK(r.exists("RAM:Proj"));
    CHECK(r.exists("RAM:Lost"));
    const u32 proj = r.find_icon_in(w.ram, "Proj");
    const u32 lost = r.find_icon_in(w.ram, "Lost");
    CHECK(proj != Workbench::kNoIcon);
    CHECK(lost != Workbench::kNoIcon);
    CHECK_EQ(r.workbench.icon(proj).left, 150);
    CHECK_EQ(r.workbench.icon(proj).top, 40);
    CHECK_EQ(r.workbench.icon(lost).left, 180);
    CHECK_EQ(r.workbench.icon(lost).top, 40);
    CHECK(r.saved_place("RAM:Proj") == std::make_pair(150u, 40u));
    CHECK(r.saved_place("RAM:Lost") == std::make_pair(180u, 40u));
}

void two_projects_dropped_on_a_drawer_icon_go_into_it() {
    Rig r;
    put_ram_project("Note");
    put_ram_project("Other");
    r.make_dir("RAM:Box");
    u32 error = 0;
    const u32 drawer = g_icon.default_object(kWBDrawer);
    CHECK(drawer != 0);
    CHECK(g_icon.save_object("RAM:Box", drawer, error));
    g_icon.free_object(drawer);
    const TwoWindows w = open_tools_and_ram(r);
    const Workbench::IconEntry note = r.workbench.icon(r.find_icon_in(w.ram, "Note"));
    const Workbench::IconEntry other = r.workbench.icon(r.find_icon_in(w.ram, "Other"));
    const Workbench::IconEntry box = r.workbench.icon(r.find_icon_in(w.ram, "Box"));

    r.click(w.ram, note.left + 3, note.top + 3);
    shift_click_at(r, w.ram, other.left + 3, other.top + 3);
    r.press(w.ram, note.left + 3, note.top + 3);
    r.move_held(r.screen_x(w.ram, box.left + 3), r.screen_y(w.ram, box.top + 3));
    r.release(r.screen_x(w.ram, box.left + 3), r.screen_y(w.ram, box.top + 3));
    CHECK(!r.exists("RAM:Note"));
    CHECK(!r.exists("RAM:Other"));
    CHECK(r.exists("RAM:Box/Note"));
    CHECK(r.exists("RAM:Box/Other"));
    CHECK(r.saved_place("RAM:Box/Note") ==
          std::make_pair(kNoIconPosition, kNoIconPosition));
    CHECK(r.saved_place("RAM:Box/Other") ==
          std::make_pair(kNoIconPosition, kNoIconPosition));
    CHECK_EQ(r.find_icon_in(w.ram, "Note"), Workbench::kNoIcon);
    CHECK_EQ(r.find_icon_in(w.ram, "Other"), Workbench::kNoIcon);
}

void a_row_dropped_in_its_own_list_keeps_every_row_in_place() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    r.workbench.set_view(w.tools, 2);
    const Workbench::DrawerWindow tools = r.workbench.window(w.tools);
    const Workbench::IconEntry proj = r.workbench.icon(r.find_icon_in(w.tools, "Proj"));
    const auto rows = [&] {
        std::vector<i32> tops;
        for (const Workbench::IconEntry& icon : r.workbench.icons()) {
            if (icon.owner == w.tools) {
                tops.push_back(icon.top);
            }
        }
        return tops;
    };
    const std::vector<i32> before = rows();
    r.drag(w.tools, proj.left + 3, proj.top + 3, r.screen_x(w.tools, 150),
           r.screen_y(w.tools, tools.inner_height + 13));
    CHECK(rows() == before);
}

void a_row_dropped_on_a_drawer_row_moves_its_file() {
    Rig r;
    put_ram_project("Proj");
    r.make_dir("RAM:Box");
    u32 error = 0;
    const u32 box_object = g_icon.default_object(kWBDrawer);
    CHECK(g_icon.save_object("RAM:Box", box_object, error));
    g_icon.free_object(box_object);
    const TwoWindows w = open_tools_and_ram(r);
    r.workbench.set_view(w.ram, 2);
    const Workbench::IconEntry proj = r.workbench.icon(r.find_icon_in(w.ram, "Proj"));
    const Workbench::IconEntry box = r.workbench.icon(r.find_icon_in(w.ram, "Box"));
    r.drag(w.ram, proj.left + 3, proj.top + 3, r.screen_x(w.ram, box.left + 3),
           r.screen_y(w.ram, box.top + 3));
    CHECK(!r.exists("RAM:Proj"));
    CHECK(r.exists("RAM:Box/Proj"));

    // Sub opened from the list takes its view, the file no place.
    r.workbench.open_icon(w.ram, r.find_icon_in(w.ram, "Box"));
    const u32 box_window = r.find_window("Ram Disk:Box");
    CHECK(box_window != Workbench::kNoWindow);
    CHECK_EQ(r.workbench.window(box_window).view, 2u);
    r.workbench.set_view(box_window, 1);
    const u32 moved = r.find_icon_in(box_window, "Proj");
    CHECK(moved != Workbench::kNoIcon);
    CHECK(!r.workbench.icon(moved).placed);
    CHECK_EQ(r.workbench.icon(moved).left, 19);
    CHECK_EQ(r.workbench.icon(moved).top, 7);
}

void an_icon_from_an_icon_view_dropped_in_a_list_gets_no_place() {
    Rig r;
    put_ram_project("Proj");
    r.make_dir("RAM:Dest");
    u32 error = 0;
    const u32 dest_object = g_icon.default_object(kWBDrawer);
    CHECK(g_icon.save_object("RAM:Dest", dest_object, error));
    g_icon.free_object(dest_object);
    const TwoWindows w = open_tools_and_ram(r);
    r.workbench.open_icon(w.ram, r.find_icon_in(w.ram, "Dest"));
    const u32 dest = r.find_window("Ram Disk:Dest");
    CHECK(dest != Workbench::kNoWindow);
    r.workbench.set_view(dest, 2);
    const Workbench::IconEntry proj = r.workbench.icon(r.find_icon_in(w.ram, "Proj"));
    r.drag(w.ram, proj.left + 3, proj.top + 3, r.screen_x(dest, 100),
           r.screen_y(dest, r.workbench.window(dest).inner_height + 13));
    CHECK(!r.exists("RAM:Proj"));
    CHECK(r.exists("RAM:Dest/Proj"));
    r.workbench.set_view(dest, 1);
    const u32 moved = r.find_icon_in(dest, "Proj");
    CHECK(moved != Workbench::kNoIcon);
    CHECK(!r.workbench.icon(moved).placed);
}

void a_shift_press_on_a_selected_icon_drags_the_selection() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    const u32 tool = r.find_icon_in(w.tools, "Tool");
    const u32 free = r.find_icon_in(w.tools, "Free");
    r.click(w.tools, 103, 43);
    shift_click_at(r, w.tools, 26, 10);
    CHECK_EQ(r.workbench.window(w.tools).clicks.selected().size(), 2u);

    g_intuition.set_qualifier(1);
    r.press(w.tools, 103, 43);
    g_intuition.set_qualifier(0);
    r.move_held(r.screen_x(w.tools, 120), r.screen_y(w.tools, 60));
    r.release(r.screen_x(w.tools, 123), r.screen_y(w.tools, 63));
    CHECK_EQ(r.workbench.icon(tool).left, 120);
    CHECK_EQ(r.workbench.icon(tool).top, 60);
    CHECK_EQ(r.workbench.icon(free).left, 43);
    CHECK_EQ(r.workbench.icon(free).top, 27);
    CHECK_EQ(r.workbench.window(w.tools).clicks.selected().size(), 2u);
}

void a_box_on_the_root_window_selects_disks() {
    Rig r;
    r.workbench.open_desktop();
    const u32 disk = r.find_icon("HombreTest");
    const u32 ram = r.find_icon("Ram Disk");
    const Workbench::IconEntry a = r.workbench.icon(disk);
    const Workbench::IconEntry b = r.workbench.icon(ram);
    const i32 right = std::max(a.left + a.width, b.left + b.width) + 2;
    const i32 bottom = std::max(a.top + a.height, b.top + b.height) + 2;
    r.press(0, 0, 0);
    r.move_held(r.screen_x(0, right), r.screen_y(0, bottom));
    CHECK(r.workbench.box().active);
    CHECK(r.workbench.window(0).clicks.is_selected(disk));
    CHECK(r.workbench.window(0).clicks.is_selected(ram));
    CHECK_EQ(r.workbench.window(0).clicks.selected().size(), 2u);
    r.release(r.screen_x(0, right), r.screen_y(0, bottom));
    CHECK(!r.workbench.box().armed);
}

void a_rescan_ends_a_box() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    const u32 window = r.workbench.window(w.tools).window;
    r.press(w.tools, 50, 30);
    r.move_held(r.screen_x(w.tools, 5), r.screen_y(w.tools, 5));
    CHECK(r.workbench.box().active);
    r.rescan("HombreTest:Tools");
    CHECK(!r.workbench.box().armed);
    CHECK_EQ(r.get32(window + wd_Flags) & WFLG_REPORTMOUSE, 0u);
}

void a_dragged_disk_keeps_its_place_over_a_backdrop_toggle() {
    Rig r;
    r.workbench.open_desktop();
    const u32 disk = r.find_icon("HombreTest");
    const Workbench::IconEntry before = r.workbench.icon(disk);
    r.drag(0, before.left + 3, before.top + 3, r.screen_x(0, 103), r.screen_y(0, 123));
    CHECK_EQ(r.workbench.icon(disk).left, 100);
    CHECK_EQ(r.workbench.icon(disk).top, 120);
    CHECK(r.workbench.window(Workbench::kRootWindow).clicks.is_selected(disk));
    r.workbench.set_backdrop(false);
    CHECK_EQ(r.workbench.icon(disk).left, 100);
    CHECK_EQ(r.workbench.icon(disk).top, 120);
    CHECK(r.workbench.window(Workbench::kRootWindow).clicks.is_selected(disk));
    r.workbench.set_backdrop(true);
    CHECK_EQ(r.workbench.icon(disk).left, 100);
    CHECK_EQ(r.workbench.icon(disk).top, 120);
    CHECK(r.workbench.window(Workbench::kRootWindow).clicks.is_selected(disk));
}

void a_disk_icon_inside_a_drawer_is_no_volume() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    const u32 fake = r.find_icon_in(w.tools, "Fake");
    CHECK(fake != Workbench::kNoIcon);
    r.workbench.open_icon(w.tools, fake);
    CHECK(r.find_window("HombreTest:Tools/Fake") != Workbench::kNoWindow);
    CHECK_EQ(r.find_window("Fake:"), Workbench::kNoWindow);
}

void a_resized_drawer_clips_its_icons_and_keeps_their_places() {
    std::vector<AdfFile> files = test_files();
    files.push_back({"Labels.info", drawer_icon_info(static_cast<i32>(kNoIconPosition),
                                                    static_cast<i32>(kNoIconPosition), 30,
                                                    50, 300, 120)});
    files.push_back({"Labels/LongLabelName.info", icon_info(kWBTool, 10, 10)});
    files.push_back({"Labels/Right.info", icon_info(kWBTool, 200, 10)});
    Rig r(files);
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    const u32 root = r.find_window("HombreTest:");
    r.workbench.open_icon(root, r.find_icon_in(root, "Labels"));
    const u32 labels = r.find_window("HombreTest:Labels");
    CHECK(labels != Workbench::kNoWindow);
    const u32 window = r.workbench.window(labels).window;
    const u32 layer = r.get32(r.workbench.window(labels).rp + rp_Layer);
    CHECK(layer != 0);

    // The pixels of the label rows under icons placed at top 10.
    auto label_pixels = [&]() {
        const Workbench::DrawerWindow& w = r.workbench.window(labels);
        u32 count = 0;
        for (i32 y = w.inner_top + 22; y <= w.inner_top + 34; ++y) {
            for (i32 x = w.inner_left; x < w.inner_left + w.inner_width; ++x) {
                count += r.window_pixel(window, x, y) == 1 ? 1 : 0;
            }
        }
        return count;
    };

    // A label wider than the room left of its icon is cut at the inner
    // edge, not moved inside it.
    const u32 cut = label_pixels();
    const u32 wide = r.find_icon_in(labels, "LongLabelName");
    const u32 right = r.find_icon_in(labels, "Right");
    r.drag(labels, 13, 13, r.screen_x(labels, 103), r.screen_y(labels, 13));
    CHECK_EQ(r.workbench.icon(wide).left, 100);
    const u32 whole = label_pixels();
    CHECK(cut < whole);
    CHECK(cut > 0);

    // Narrower than the right icon reaches: the frame keeps its pixels and
    // the icons keep their places.
    g_intuition.size_window_to(window, 215, 70);
    const u32 width = r.get16(window + wd_Width);
    const u32 height = r.get16(window + wd_Height);
    // The frame as Intuition drew it, before the desktop draws again.
    const i32 left = static_cast<i32>(r.get8(window + wd_BorderLeft));
    const i32 top = static_cast<i32>(r.get8(window + wd_BorderTop));
    const i32 inner_right = static_cast<i32>(width) - static_cast<i32>(r.get8(window + wd_BorderRight));
    const i32 inner_bottom =
        static_cast<i32>(height) - static_cast<i32>(r.get8(window + wd_BorderBottom));
    // The sliders show the new size once the desktop has measured it.
    const Rig::Box vert =
        r.gadget_box(window, r.workbench.scroll_gadget(labels, Workbench::kScrollVert));
    const Rig::Box horiz =
        r.gadget_box(window, r.workbench.scroll_gadget(labels, Workbench::kScrollHoriz));
    auto read_frame = [&]() {
        std::vector<u32> pens;
        for (i32 y = 0; y < static_cast<i32>(height); ++y) {
            for (i32 x = 0; x < static_cast<i32>(width); ++x) {
                if (vert.holds(x, y) || horiz.holds(x, y)) {
                    continue;
                }
                if (x < left || x >= inner_right || y < top || y >= inner_bottom) {
                    pens.push_back(r.window_pixel(window, x, y));
                }
            }
        }
        return pens;
    };
    const std::vector<u32> frame = read_frame();
    r.workbench.pump();
    CHECK(read_frame() == frame);
    CHECK(r.workbench.window(labels).inner_width < 200 + 32);
    CHECK_EQ(r.workbench.icon(right).left, 200);
    CHECK_EQ(r.workbench.icon(right).top, 10);
    CHECK_EQ(r.workbench.icon(wide).left, 100);
    // Drawing again draws nothing on the frame.
    r.rescan("HombreTest:Labels");
    CHECK(read_frame() == frame);
    CHECK_EQ(r.get32(layer + ly_ClipRegion), 0u);

    // Closing the drawer gives its clip region back.
    const u32 before = r.free_bytes();
    r.workbench.open_icon(root, r.find_icon_in(root, "Tools"));
    r.workbench.close_drawer(r.find_window("HombreTest:Tools"));
    r.workbench.pump();
    CHECK_EQ(r.free_bytes(), before);
}

// A drawer of two icons, one far below the other, in a window too short
// for both.
std::vector<AdfFile> scroll_files(i32 scroll_x = 0, i32 scroll_y = 0) {
    std::vector<AdfFile> files = test_files();
    files.push_back({"Long.info", drawer_icon_info(static_cast<i32>(kNoIconPosition),
                                                   static_cast<i32>(kNoIconPosition), 40, 50,
                                                   240, 110, scroll_x, scroll_y)});
    files.push_back({"Long/Top.info", icon_info(kWBTool, 10, 10)});
    files.push_back({"Long/Bottom.info", icon_info(kWBTool, 10, 300)});
    return files;
}

void a_resize_that_scrolls_repaints_the_whole_window() {
    Rig r(scroll_files(0, 200));
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    const u32 root = r.find_window("HombreTest:");
    r.workbench.open_icon(root, r.find_icon_in(root, "Long"));
    const u32 long_drawer = r.find_window("HombreTest:Long");
    CHECK(long_drawer != Workbench::kNoWindow);
    const Workbench::DrawerWindow before = r.workbench.window(long_drawer);
    CHECK_EQ(before.scroll_y, 200);
    mark_pixel(r, long_drawer, 200, 20);
    CHECK_EQ(r.window_pixel(before.window, before.inner_left + 200, before.inner_top + 20), 3u);

    // Growing the window to fit more of the icons pulls the view back.
    g_intuition.size_window_to(before.window, 400, 250);
    r.workbench.pump();
    const Workbench::DrawerWindow after = r.workbench.window(long_drawer);
    CHECK(after.scroll_y < before.scroll_y);
    // A moved view repaints everything, so the mark is gone.
    CHECK_EQ(r.window_pixel(after.window, after.inner_left + 200, after.inner_top + 20), 0u);
}

u32 open_long(Rig& r) {
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    const u32 root = r.find_window("HombreTest:");
    r.workbench.open_icon(root, r.find_icon_in(root, "Long"));
    const u32 long_drawer = r.find_window("HombreTest:Long");
    CHECK(long_drawer != Workbench::kNoWindow);
    return long_drawer;
}

// The left button pressed and released at a screen point.
void click_at(Rig& r, std::pair<i32, i32> at) {
    g_intuition.pointer_event(at.first, at.second, 1, 1, 0, true);
    r.workbench.pump();
    g_intuition.pointer_event(at.first, at.second, 0, 0, 1, false);
    r.workbench.pump();
}

void drawers_have_scroll_gadgets_in_their_borders() {
    Rig r;
    r.workbench.open_desktop();
    // The backdrop has none.
    CHECK_EQ(r.workbench.window(0).gadgets, 0u);
    CHECK_EQ(r.get32(r.workbench.window(0).window + wd_FirstGadget), 0u);
    // The first window makes the arrows and toolbar images every window
    // shares.
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    r.workbench.menu_pick(r.find_window("HombreTest:"), toolbar_pick());
    r.workbench.close_drawer(r.find_window("HombreTest:"));
    const u32 before = r.free_bytes();

    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    const u32 drawer = r.find_window("HombreTest:");
    r.workbench.menu_pick(drawer, toolbar_pick());
    const u32 window = r.workbench.window(drawer).window;
    CHECK_EQ(r.get32(window + wd_FirstGadget), r.workbench.scroll_gadget(drawer, 1));
    const i32 width = static_cast<i16>(r.get16(window + wd_Width));
    const i32 height = static_cast<i16>(r.get16(window + wd_Height));
    const Rect size = Intuition::size_box_rect(0, 0, width, height, r.get32(window + wd_Flags));
    const Workbench::DrawerWindow& w = r.workbench.window(drawer);
    u32 gadget = r.get32(window + wd_FirstGadget);
    for (u16 id = 1; id <= Workbench::kScrollGadgets; ++id) {
        CHECK_EQ(gadget, r.workbench.scroll_gadget(drawer, id));
        CHECK_EQ(r.get16(gadget + gg_GadgetID), static_cast<u32>(id));
        const Rig::Box box = r.gadget_box(window, gadget);
        CHECK(box.x0 <= box.x1 && box.y0 <= box.y1);
        // In the borders, clear of the size gadget and the title bar.
        CHECK(box.x0 >= 0 && box.x1 < width && box.y0 >= w.inner_top && box.y1 < height);
        CHECK(box.x1 < size.x0 || box.y1 < size.y0);
        const bool right = box.x0 >= w.inner_left + w.inner_width;
        const bool bottom = box.y0 >= w.inner_top + w.inner_height;
        CHECK(right || bottom);
        gadget = r.get32(gadget + gg_NextGadget);
    }
    // A volume window adds its fuel gauge after the scroll gadgets and its
    // toolbar after the gauge.
    CHECK_EQ(gadget, w.gauge);
    CHECK(gadget != 0);
    CHECK_EQ(r.get16(gadget + gg_GadgetType) & GTYP_GTYPEMASK, GTYP_BOOLGADGET);
    CHECK_EQ(r.get16(gadget + gg_Activation), GACT_LEFTBORDER);
    CHECK_EQ(r.get32(gadget + gg_NextGadget), r.workbench.toolbar_gadget(drawer, 0));
    CHECK_EQ(r.get16(r.workbench.scroll_gadget(drawer, Workbench::kScrollVert) + gg_GadgetType) &
                 GTYP_GTYPEMASK,
             GTYP_PROPGADGET);
    CHECK_EQ(r.get16(r.workbench.scroll_gadget(drawer, Workbench::kScrollUp) + gg_GadgetType) &
                 GTYP_GTYPEMASK,
             GTYP_BOOLGADGET);

    // Closing the drawer gives its gadgets back.
    r.workbench.close_drawer(drawer);
    CHECK_EQ(r.free_bytes(), before);

    // The root window has them while it is no backdrop.
    r.workbench.set_backdrop(false);
    CHECK(r.workbench.scroll_gadget(0, Workbench::kScrollVert) != 0);
    CHECK_EQ(r.get32(r.workbench.window(0).window + wd_FirstGadget),
             r.workbench.scroll_gadget(0, Workbench::kScrollVert));
    r.workbench.set_backdrop(true);
    CHECK_EQ(r.workbench.scroll_gadget(0, Workbench::kScrollVert), 0u);
}

// The pens of an Image's planes, row by row, as Workbench's arrow images
// hold them: one word to a row of a plane.
// struct Image: Width, Height, Depth and ImageData.
constexpr u32 kImageWidth = 4;
constexpr u32 kImageHeight = 6;
constexpr u32 kImageDepth = 8;
constexpr u32 kImageData = 10;

void put_image32(std::vector<u8>& image, u32 block, u32 index, u32 value) {
    u8* p = image.data() + static_cast<usize>(block) * 512 + index * 4;
    p[0] = static_cast<u8>(value >> 24);
    p[1] = static_cast<u8>(value >> 16);
    p[2] = static_cast<u8>(value >> 8);
    p[3] = static_cast<u8>(value);
}

// The bitmap the writer leaves out, in the block after the root: the root
// names it, and every block starts used until free_image_block frees one.
void add_image_bitmap(std::vector<u8>& image) {
    put_image32(image, 880, 78, 0xFFFFFFFFu);
    put_image32(image, 880, 79, 881);
    adf_fix_checksum(image, 880);
}

void free_image_block(std::vector<u8>& image, u32 block, bool is_free) {
    // A bitmap block is a checksum and longs of bits from block 2 on, the
    // lowest bit of each long first.
    const u32 bit = block - 2;
    u8* word = image.data() + static_cast<usize>(881) * 512 + 4 + (bit / 32) * 4;
    u8& byte = word[3 - (bit % 32) / 8];
    const u8 mask = static_cast<u8>(1u << (bit % 8));
    byte = is_free ? static_cast<u8>(byte | mask) : static_cast<u8>(byte & ~mask);
}

std::vector<u8> image_pens(const Rig& r, u32 image) {
    const u32 width = r.get16(image + kImageWidth);
    const u32 height = r.get16(image + kImageHeight);
    const u32 depth = r.get16(image + kImageDepth);
    const u32 data = r.get32(image + kImageData);
    const u32 words = (width + 15) / 16;
    std::vector<u8> pens(width * height);
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < width; ++x) {
            for (u32 plane = 0; plane < depth; ++plane) {
                const u32 word =
                    r.get16(data + ((plane * height + y) * words + x / 16) * 2);
                pens[y * width + x] |= static_cast<u8>(((word >> (15 - x % 16)) & 1u) << plane);
            }
        }
    }
    return pens;
}

// A drawer window's toolbar carries six image buttons in the top border it
// grew for them: parent, view icons, view list, new drawer, information,
// delete.
void drawers_have_a_toolbar_under_the_title_bar() {
    Rig r;
    r.workbench.open_desktop();
    const u32 bar = r.get8(r.screen + sc_BarHeight);
    const i32 top = static_cast<i32>(bar) + 3;
    // The first drawer makes the images every toolbar shares.
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    r.workbench.menu_pick(r.find_window("HombreTest:"), toolbar_pick());
    r.workbench.close_drawer(r.find_window("HombreTest:"));
    CHECK_EQ(r.workbench.window(0).toolbar, 0u);
    CHECK_EQ(r.workbench.toolbar_gadget(0, 0), 0u);
    r.workbench.set_backdrop(false);
    CHECK_EQ(r.workbench.window(0).toolbar, 0u);
    CHECK_EQ(r.workbench.toolbar_gadget(0, 0), 0u);
    r.workbench.set_backdrop(true);
    const u32 before = r.free_bytes();

    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    const u32 volume = r.find_window("HombreTest:");
    CHECK(volume != Workbench::kNoWindow);
    r.workbench.menu_pick(volume, toolbar_pick());
    const Workbench::DrawerWindow& w = r.workbench.window(volume);
    const u32 window = w.window;
    const u32 gauge = w.gauge;
    CHECK_EQ(r.get8(window + wd_BorderTop), bar + 25);
    CHECK_EQ(w.inner_top, top + 22);
    CHECK_EQ(r.get16(window + wd_MinWidth), 164u);
    CHECK_EQ(r.get16(window + wd_MinHeight), 80u);
    u32 first = 0;
    for (u32 i = 0; i < 6; ++i) {
        const u32 button = r.workbench.toolbar_gadget(volume, i);
        CHECK(button != 0);
        if (i == 0) {
            first = button;
        }
        CHECK_EQ(button, first + i * Gadget_SIZEOF);
        CHECK_EQ(r.get16(button + gg_LeftEdge),
                 static_cast<u32>(workbench_list::kButtonLeft[i]));
        CHECK_EQ(r.get16(button + gg_TopEdge), static_cast<u32>(top));
        CHECK_EQ(r.get16(button + gg_Width), 20u);
        CHECK_EQ(r.get16(button + gg_Height), 20u);
        CHECK_EQ(r.get16(button + gg_GadgetID), 7u + i);
        CHECK_EQ(r.get16(button + gg_Activation), GACT_RELVERIFY | GACT_TOPBORDER);
        CHECK_EQ(r.get16(button + gg_GadgetType) & GTYP_GTYPEMASK, GTYP_BOOLGADGET);
        if (i == 5) {
            CHECK_EQ(r.get32(button + gg_NextGadget), 0u);
        } else {
            CHECK_EQ(r.get32(button + gg_NextGadget), r.workbench.toolbar_gadget(volume, i + 1));
        }
    }
    CHECK_EQ(r.get32(gauge + gg_NextGadget), first);
    const u32 vert = r.workbench.scroll_gadget(volume, Workbench::kScrollVert);
    CHECK_EQ(r.get16(vert + gg_TopEdge), 40u);
    CHECK_EQ(static_cast<i16>(r.get16(vert + gg_Height)), -74);

    // Pens, read as the arrows are.
    native::Bus bus(r.m);
    chrome::DrawInfoPens drawinfo;
    sysimage::read_pens(bus, g_intuition.screen_draw_info(r.screen), drawinfo.pen);
    // View Icons is latched in icon view: its pressed image shows.
    CHECK_EQ(r.window_pixel(window, 32, top),
             static_cast<u32>(drawinfo.pen[sysimage::ShadowPen]));
    // View List's face is the plain classic button.
    CHECK_EQ(r.window_pixel(window, 54, top),
             static_cast<u32>(drawinfo.pen[sysimage::ShinePen]));
    CHECK_EQ(r.window_pixel(window, 55, top + 1),
             static_cast<u32>(drawinfo.pen[sysimage::BackgroundPen]));
    // A disabled Parent is ghosted with DetailPen dots on its face.
    const i32 first_dot = (top & 1) == 0 ? 1 : 3;
    const i32 dot = 4 + ((first_dot - 4) & 3);
    CHECK_EQ(r.window_pixel(window, dot, top),
             static_cast<u32>(r.get8(window + wd_DetailPen)));
    CHECK_EQ(r.window_pixel(window, dot - 1, top),
             static_cast<u32>(drawinfo.pen[sysimage::ShinePen]));

    // In a drawer's own window Parent acts, so it is not ghosted.
    r.workbench.open_icon(volume, r.find_icon_in(volume, "Tools"));
    const u32 tools = r.find_window("HombreTest:Tools");
    CHECK(tools != Workbench::kNoWindow);
    r.workbench.menu_pick(tools, toolbar_pick());
    const u32 tools_window = r.workbench.window(tools).window;
    CHECK_EQ(r.window_pixel(tools_window, dot, top),
             static_cast<u32>(drawinfo.pen[sysimage::ShinePen]));

    // The icons are the skin's, in the nearest of the screen's pens.
    const u32 parent = r.workbench.toolbar_gadget(tools, workbench_list::kParent);
    const u32 image = r.get32(parent + gg_GadgetRender);
    const std::vector<u8> pens = image_pens(r, image);
    const u32 colormap = r.get32(r.screen + sc_ViewPort + vp_ColorMap);
    u8 rgb[4][3]{};
    for (u32 pen = 0; pen < 4; ++pen) {
        CHECK(g_graphics.color_of(colormap, pen, rgb[pen][0], rgb[pen][1], rgb[pen][2]));
    }
    const auto nearest = [&](u32 colour) {
        const i32 red = static_cast<i32>((colour >> 16) & 0xFF);
        const i32 green = static_cast<i32>((colour >> 8) & 0xFF);
        const i32 blue = static_cast<i32>(colour & 0xFF);
        u32 best = 0;
        u32 best_distance = 0xFFFFFFFFu;
        for (u32 pen = 0; pen < 4; ++pen) {
            const i32 dr = red - rgb[pen][0];
            const i32 dg = green - rgb[pen][1];
            const i32 db = blue - rgb[pen][2];
            const u32 distance = static_cast<u32>(dr * dr + dg * dg + db * db);
            if (distance < best_distance) {
                best_distance = distance;
                best = pen;
            }
        }
        return best;
    };
    for (i32 y = 0; y < 16; ++y) {
        for (i32 x = 0; x < 16; ++x) {
            const u32 argb =
                chrome::toolbar_icons::classic::kIcons[workbench_list::kParent][y * 16 + x];
            const u32 expected =
                (argb >> 24) < 128
                    ? static_cast<u32>(drawinfo.pen[sysimage::BackgroundPen])
                    : nearest(argb & 0xFFFFFF);
            CHECK_EQ(static_cast<u32>(pens[(2 + y) * 20 + (2 + x)]), expected);
        }
    }

    // Closing the drawers gives their gadgets back; the images stay.
    r.workbench.close_drawer(tools);
    r.workbench.close_drawer(volume);
    CHECK_EQ(r.free_bytes(), before);
}

std::vector<AdfFile> gauge_files() {
    return {
        {"Sub.info", drawer_icon_info(static_cast<i32>(kNoIconPosition),
                                      static_cast<i32>(kNoIconPosition), 40, 50, 160, 100)},
        {"Sub/Deep.info", icon_info(kWBTool, 10, 10)},
    };
}

// A disk whose bitmap leaves exactly used_blocks blocks in use.
std::vector<u8> gauge_disk(const char* name, u32 used_blocks) {
    auto image = build_adf(name, false, gauge_files());
    add_image_bitmap(image);
    for (u32 block = 2; block < 1760; ++block) {
        const bool used = block < used_blocks || block == 880 || block == 881;
        free_image_block(image, block, !used);
    }
    return image;
}

// The gauge a volume window shows when used of its volume's total blocks are
// in use: in the look of the screen's depth and the screen's pens, as high as
// its gadget and for the window as it is, active or not.
chrome::FuelGauge gauge_of(Rig& r, u32 drawer, u32 used, u32 total) {
    const Workbench::DrawerWindow& w = r.workbench.window(drawer);
    chrome::FuelGauge gauge;
    gauge.depth = r.get8(r.screen + sc_BitMap + bm_Depth);
    gauge.style = chrome::style_for_depth(gauge.depth);
    gauge.skin = chrome::skin_for_depth(gauge.depth);
    gauge.width = chrome::fuel_gauge_width(gauge.style);
    gauge.height = static_cast<i32>(r.get16(w.gauge + gg_Height));
    gauge.filled = chrome::fuel_gauge_filled(gauge.height, used, total);
    gauge.active = g_intuition.active_window() == w.window;
    native::Bus bus(r.m);
    sysimage::read_pens(bus, g_intuition.screen_draw_info(r.screen), gauge.pens.pen);
    return gauge;
}

// The window's gauge gadget is in the left border, from two pixels below the
// inner top to the inner bottom, and its image and the window's border show
// the gauge pixel for pixel. The image's pens, row by row.
std::vector<u8> check_gauge_shown(Rig& r, u32 drawer, const chrome::FuelGauge& gauge) {
    const Workbench::DrawerWindow& w = r.workbench.window(drawer);
    const u32 window = w.window;
    const i32 left = chrome::fuel_gauge_left(gauge.style);
    const i32 top = static_cast<i32>(r.get8(window + wd_BorderTop)) + 2;
    CHECK_EQ(r.get16(w.gauge + gg_LeftEdge), static_cast<u32>(left));
    CHECK_EQ(r.get16(w.gauge + gg_Width), static_cast<u32>(gauge.width));
    CHECK_EQ(r.get16(w.gauge + gg_TopEdge), static_cast<u32>(top));
    CHECK_EQ(gauge.height, static_cast<i16>(r.get16(window + wd_Height)) - top -
                               static_cast<i32>(r.get8(window + wd_BorderBottom)));
    CHECK_EQ(r.get8(window + wd_BorderLeft), static_cast<u32>(left + gauge.width + 2));
    CHECK_EQ(w.inner_left, left + gauge.width + 2);
    const u32 image = r.get32(w.gauge + gg_GadgetRender);
    CHECK_EQ(r.get16(image + kImageWidth), static_cast<u32>(gauge.width));
    CHECK_EQ(r.get16(image + kImageHeight), static_cast<u32>(gauge.height));
    CHECK_EQ(r.get16(image + kImageDepth), gauge.depth);
    const std::vector<u8> pens = image_pens(r, image);
    for (i32 y = 0; y < gauge.height; ++y) {
        for (i32 x = 0; x < gauge.width; ++x) {
            const u32 pen = chrome::fuel_gauge_pen(gauge, x, y);
            CHECK_EQ(static_cast<u32>(pens[static_cast<usize>(y * gauge.width + x)]), pen);
            CHECK_EQ(r.window_pixel(window, left + x, top + y), pen);
        }
    }
    return pens;
}

// The rows a gauge fills follow the used share of the volume: none of an
// empty volume, every row inside the track's edge of a full one or one whose
// size is unknown, and at least two as soon as anything is stored.
void the_fuel_gauge_fills_by_the_used_share() {
    CHECK_EQ(chrome::fuel_gauge_filled(102, 0, 1000), 0);
    CHECK_EQ(chrome::fuel_gauge_filled(102, 250, 1000), 25);
    CHECK_EQ(chrome::fuel_gauge_filled(102, 500, 1000), 50);
    CHECK_EQ(chrome::fuel_gauge_filled(102, 1000, 1000), 100);
    CHECK_EQ(chrome::fuel_gauge_filled(102, 2000, 1000), 100);
    CHECK_EQ(chrome::fuel_gauge_filled(102, 7, 0), 100);
    CHECK_EQ(chrome::fuel_gauge_filled(102, 1, 1000), 2);
    CHECK_EQ(chrome::fuel_gauge_filled(102, 0xFFFFFFF0u, 0xFFFFFFFFu), 100);
    CHECK_EQ(chrome::fuel_gauge_filled(3, 1, 1000), 1);
    CHECK_EQ(chrome::fuel_gauge_filled(2, 1, 2), 0);

    // The classic gauge of an empty volume has no box, that of a full one a
    // box over the whole inside of its track, whose marks it covers.
    chrome::FuelGauge gauge;
    gauge.width = chrome::fuel_gauge_width(chrome::Style::Classic);
    gauge.height = 102;
    gauge.depth = 2;
    gauge.pens.pen[sysimage::ShinePen] = 2;
    gauge.pens.pen[sysimage::ShadowPen] = 1;
    gauge.pens.pen[sysimage::FillPen] = 3;
    const i32 mark = chrome::fuel_gauge_mark_row(gauge.height, 9);
    CHECK_EQ(mark, 91);
    CHECK_EQ(chrome::fuel_gauge_pen(gauge, 1, mark), 1u);
    CHECK_EQ(chrome::fuel_gauge_pen(gauge, 1, mark + 1), 2u);
    for (i32 y = mark + 2; y <= 100; ++y) {
        CHECK_EQ(chrome::fuel_gauge_pen(gauge, 1, y), 0u);
    }
    gauge.filled = 100;
    CHECK_EQ(chrome::fuel_gauge_pen(gauge, 1, 1), 2u);
    CHECK_EQ(chrome::fuel_gauge_pen(gauge, 9, 100), 1u);
    for (i32 y = 2; y < 100; ++y) {
        CHECK_EQ(chrome::fuel_gauge_pen(gauge, 1, y), 2u);
        CHECK_EQ(chrome::fuel_gauge_pen(gauge, 4, y), 0u);
        CHECK_EQ(chrome::fuel_gauge_pen(gauge, 9, y), 1u);
    }
    // A gauge too short for a scale has none, and one of any size, however
    // small, is drawn in the look's pens only.
    gauge.filled = 0;
    gauge.height = 40;
    for (i32 y = 1; y < 39; ++y) {
        CHECK_EQ(chrome::fuel_gauge_pen(gauge, 1, y), 0u);
    }
    for (const chrome::Style style : {chrome::Style::Classic, chrome::Style::Modern}) {
        gauge.style = style;
        gauge.skin = style == chrome::Style::Modern ? chrome::Skin::Hombre
                                                    : chrome::Skin::Classic;
        gauge.depth = style == chrome::Style::Modern ? 8 : 2;
        gauge.width = chrome::fuel_gauge_width(style);
        for (i32 height = 1; height <= 12; ++height) {
            gauge.height = height;
            gauge.filled = chrome::fuel_gauge_filled(height, 1, 2);
            for (i32 y = 0; y < height; ++y) {
                for (i32 x = 0; x < gauge.width; ++x) {
                    const u32 pen = chrome::fuel_gauge_pen(gauge, x, y);
                    CHECK(style == chrome::Style::Modern ? pen >= chrome::kScreenBar0 : pen < 4);
                }
            }
        }
    }
    CHECK_EQ(chrome::fuel_gauge_pen(gauge, -1, 0), 0u);
    CHECK_EQ(chrome::fuel_gauge_pen(gauge, 0, gauge.height), 0u);
}

// A volume window of the classic look carries the gauge of the 3.2 Workbench
// in a left border of 19 pixels: a sunken track on the border's face with a
// scale of long and short marks, and the used share of the disk as a raised
// box at its bottom. A drawer below the volume has no gauge.
void volume_windows_show_a_fuel_gauge() {
    constexpr u32 kUsed = 440;
    Rig r(test_files(), gauge_disk("Second", kUsed), 1);
    CHECK_EQ(adf_used_blocks(r.second_volume), kUsed);
    r.workbench.open_desktop();
    const u32 volume = r.find_icon("Second");
    CHECK(volume != Workbench::kNoIcon);
    r.workbench.open_icon(0, volume);
    const u32 drawer = r.find_window("Second:");
    CHECK(drawer != Workbench::kNoWindow);
    const Workbench::DrawerWindow& w = r.workbench.window(drawer);
    const u32 window = w.window;
    CHECK_EQ(r.get8(window + wd_BorderLeft), 19u);
    CHECK_EQ(w.inner_left, 19);
    CHECK(w.gauge != 0);

    // The gauge follows the scroll gadgets in the window's list.
    u32 gadget = r.get32(window + wd_FirstGadget);
    for (u32 i = 0; i < Workbench::kScrollGadgets; ++i) {
        gadget = r.get32(gadget + gg_NextGadget);
    }
    CHECK_EQ(gadget, w.gauge);
    CHECK_EQ(r.get16(gadget + gg_GadgetType) & GTYP_GTYPEMASK, GTYP_BOOLGADGET);
    CHECK_EQ(r.get16(gadget + gg_Activation), GACT_LEFTBORDER);
    CHECK_EQ(r.get16(gadget + gg_Flags), GFLG_GADGIMAGE | GFLG_GADGHNONE);
    CHECK_EQ(r.get16(gadget + gg_LeftEdge), 4u);
    CHECK_EQ(r.get16(gadget + gg_Width), 13u);
    // A window without a toolbar ends its list with the gauge.
    CHECK_EQ(r.get32(gadget + gg_NextGadget), 0u);

    const u32 total = r.second_volume.block_count - 2;
    const chrome::FuelGauge gauge = gauge_of(r, drawer, kUsed, total);
    CHECK(gauge.active);
    CHECK(gauge.style == chrome::Style::Classic);
    const i32 height = gauge.height;
    const i32 filled = gauge.filled;
    CHECK_EQ(filled, static_cast<i32>((kUsed * static_cast<u32>(height - 2) + total / 2) / total));
    CHECK(filled > 3 && filled < height / 2);
    const std::vector<u8> pens = check_gauge_shown(r, drawer, gauge);
    const auto pen_at = [&](i32 x, i32 y) {
        return static_cast<u32>(pens[static_cast<usize>(y) * 13 + static_cast<usize>(x)]);
    };
    const u32 face = gauge.pens.pen[sysimage::FillPen];
    const u32 shine = gauge.pens.pen[sysimage::ShinePen];
    const u32 shadow = gauge.pens.pen[sysimage::ShadowPen];
    // The track is 11 columns, dark at its top and left and light at its
    // bottom and right, with two columns of the border's face beside it.
    CHECK_EQ(pen_at(0, 0), shadow);
    CHECK_EQ(pen_at(9, 0), shadow);
    CHECK_EQ(pen_at(10, 0), face);
    CHECK_EQ(pen_at(0, height - 2), shadow);
    CHECK_EQ(pen_at(0, height - 1), face);
    CHECK_EQ(pen_at(1, height - 1), shine);
    CHECK_EQ(pen_at(10, height - 1), shine);
    CHECK_EQ(pen_at(10, 1), shine);
    CHECK_EQ(pen_at(11, 1), face);
    CHECK_EQ(pen_at(12, height - 1), face);
    CHECK_EQ(pen_at(5, 1), face);
    // The scale starts with a long mark of four pixels, a dark row over a
    // light one, and goes on with a short one of two.
    const i32 long_mark = chrome::fuel_gauge_mark_row(height, 1);
    const i32 short_mark = chrome::fuel_gauge_mark_row(height, 2);
    CHECK_EQ(long_mark, 1 + (height - 1) / 10);
    CHECK(short_mark + 1 < height - 1 - filled);
    for (i32 x = 1; x <= 4; ++x) {
        CHECK_EQ(pen_at(x, long_mark - 1), face);
        CHECK_EQ(pen_at(x, long_mark), shadow);
        CHECK_EQ(pen_at(x, long_mark + 1), shine);
        CHECK_EQ(pen_at(x, long_mark + 2), face);
        CHECK_EQ(pen_at(x, short_mark), x <= 2 ? shadow : face);
        CHECK_EQ(pen_at(x, short_mark + 1), x <= 2 ? shine : face);
    }
    CHECK_EQ(pen_at(5, long_mark), face);
    // The box of the used share is as wide as the track's inside, light at
    // its top and left and dark at its bottom and right.
    const i32 box_top = height - 1 - filled;
    CHECK_EQ(pen_at(1, box_top - 1), face);
    CHECK_EQ(pen_at(1, box_top), shine);
    CHECK_EQ(pen_at(8, box_top), shine);
    CHECK_EQ(pen_at(9, box_top), face);
    CHECK_EQ(pen_at(1, box_top + 1), shine);
    CHECK_EQ(pen_at(5, box_top + 1), face);
    CHECK_EQ(pen_at(9, box_top + 1), shadow);
    CHECK_EQ(pen_at(1, height - 2), face);
    CHECK_EQ(pen_at(2, height - 2), shadow);
    CHECK_EQ(pen_at(9, height - 2), shadow);

    // A drawer below the volume keeps the default left border, has no
    // gauge and, without a toolbar, no gadgets past its scroll gadgets.
    r.workbench.open_icon(drawer, r.find_icon_in(drawer, "Sub"));
    const u32 sub = r.find_window("Second:Sub");
    CHECK(sub != Workbench::kNoWindow);
    CHECK_EQ(r.workbench.window(sub).gauge, 0u);
    CHECK_EQ(r.workbench.window(sub).toolbar, 0u);
    CHECK_EQ(r.get8(r.workbench.window(sub).window + wd_BorderLeft), 2u);
    u32 sub_gadget = r.get32(r.workbench.window(sub).window + wd_FirstGadget);
    for (u32 i = 0; i < Workbench::kScrollGadgets; ++i) {
        sub_gadget = r.get32(sub_gadget + gg_NextGadget);
    }
    CHECK_EQ(sub_gadget, 0u);

    // Opening and closing the volume window gives the gauge's memory back.
    r.workbench.close_drawer(sub);
    r.workbench.close_drawer(drawer);
    const u32 before = r.free_bytes();
    r.workbench.open_icon(0, volume);
    const u32 again = r.find_window("Second:");
    CHECK(again != Workbench::kNoWindow);
    r.workbench.close_drawer(again);
    CHECK_EQ(r.free_bytes(), before);
}

// A click on the desktop beside every drawer, which makes the root window
// the active one.
void click_desktop(Rig& r) {
    const Workbench::DrawerWindow& root = r.workbench.window(0);
    r.click(0, 4 - root.inner_left, 380 - root.inner_top);
    CHECK_EQ(g_intuition.active_window(), root.window);
}

// The classic gauge's face is the border's: the fill pen while its window is
// active and the background pen while it is not. The gauge is painted again
// and stays shown over the frame each time the window's state changes.
void the_classic_fuel_gauge_follows_its_window_state() {
    constexpr u32 kUsed = 600;
    Rig r(test_files(), gauge_disk("Second", kUsed), 1);
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("Second"));
    const u32 drawer = r.find_window("Second:");
    CHECK(drawer != Workbench::kNoWindow);
    const Workbench::DrawerWindow& w = r.workbench.window(drawer);
    const u32 window = w.window;
    const u32 total = r.second_volume.block_count - 2;
    const u32 image = r.get32(w.gauge + gg_GadgetRender);
    const i32 top = static_cast<i32>(r.get16(w.gauge + gg_TopEdge));
    CHECK_EQ(g_intuition.active_window(), window);
    const chrome::FuelGauge active = gauge_of(r, drawer, kUsed, total);
    CHECK(active.active);
    const u32 fill = active.pens.pen[sysimage::FillPen];
    const u32 background = active.pens.pen[sysimage::BackgroundPen];
    CHECK(fill != background);
    const std::vector<u8> lit = check_gauge_shown(r, drawer, active);
    CHECK_EQ(static_cast<u32>(lit[13 + 5]), fill);
    CHECK_EQ(r.window_pixel(window, 2, top + 1), fill);

    const u32 before = r.free_bytes();
    click_desktop(r);
    const chrome::FuelGauge inactive = gauge_of(r, drawer, kUsed, total);
    CHECK(!inactive.active);
    const std::vector<u8> dim = check_gauge_shown(r, drawer, inactive);
    CHECK_EQ(static_cast<u32>(dim[13 + 5]), background);
    CHECK_EQ(static_cast<u32>(dim[13 + 12]), background);
    CHECK_EQ(r.window_pixel(window, 2, top + 1), background);
    // The edges, the marks and the box are where they were.
    CHECK_EQ(lit.size(), dim.size());
    for (usize i = 0; i < lit.size(); ++i) {
        CHECK_EQ(lit[i] == fill, dim[i] == background);
        CHECK(lit[i] == fill || lit[i] == dim[i]);
    }

    // A click in the window makes it active again.
    r.click(drawer, 150, 50);
    CHECK_EQ(g_intuition.active_window(), window);
    CHECK(check_gauge_shown(r, drawer, active) == lit);
    // The image is the one the window opened with, painted in place.
    CHECK_EQ(r.get32(w.gauge + gg_GadgetRender), image);
    CHECK_EQ(r.free_bytes(), before);
}

// A click on the middle of the window's zoom button, and the desktop's
// answer to what it sets going.
void click_zoom(Rig& r, u32 window) {
    const Rect box = Intuition::zoom_box_rect(
        static_cast<i16>(r.get16(window + wd_LeftEdge)),
        static_cast<i16>(r.get16(window + wd_TopEdge)),
        static_cast<i16>(r.get16(window + wd_Width)), r.get32(window + wd_Flags));
    click_at(r, {(box.x0 + box.x1) / 2, (box.y0 + box.y1) / 2});
}

// A volume window of the modern look carries a gauge in the look of the
// sliders, in a left border of 15 pixels: a rounded, outlined track as wide
// as a slider's knob with short marks, and the used share shaded from its top
// to the track's bottom under a line of the outline's pen. It looks the same
// in an active and an inactive window.
void the_modern_fuel_gauge_is_in_the_look_of_the_sliders() {
    for (const u32 depth : {5u, 8u}) {
        constexpr u32 kUsed = 700;
        Rig r(test_files(), gauge_disk("Second", kUsed), 1, depth);
        r.workbench.open_desktop();
        const u32 volume = r.find_icon("Second");
        r.workbench.open_icon(0, volume);
        const u32 drawer = r.find_window("Second:");
        CHECK(drawer != Workbench::kNoWindow);
        const Workbench::DrawerWindow& w = r.workbench.window(drawer);
        const u32 window = w.window;
        CHECK_EQ(r.get8(window + wd_BorderLeft), 15u);
        CHECK_EQ(r.get16(w.gauge + gg_LeftEdge), 3u);
        CHECK_EQ(r.get16(w.gauge + gg_Width), 10u);
        const u32 total = r.second_volume.block_count - 2;
        const chrome::FuelGauge gauge = gauge_of(r, drawer, kUsed, total);
        CHECK(gauge.style == chrome::Style::Modern);
        CHECK(gauge.active);
        const i32 height = gauge.height;
        const i32 filled = gauge.filled;
        CHECK_EQ(filled,
                 static_cast<i32>((kUsed * static_cast<u32>(height - 2) + total / 2) / total));
        CHECK(filled > 8 && filled < height / 2);
        const std::vector<u8> pens = check_gauge_shown(r, drawer, gauge);
        const auto pen_at = [&](i32 x, i32 y) {
            return static_cast<u32>(pens[static_cast<usize>(y) * 10 + static_cast<usize>(x)]);
        };
        const auto pen = [&](u8 chrome_pen) {
            return static_cast<u32>(chrome::physical_pen(chrome_pen, depth));
        };
        // The outline is rounded as a knob's, on the border's face.
        CHECK_EQ(pen_at(0, 0), pen(chrome::kInactiveBar5));
        CHECK_EQ(pen_at(1, 0), pen(chrome::kInactiveBar5));
        CHECK_EQ(pen_at(2, 0), pen(chrome::kFrameDark));
        CHECK_EQ(pen_at(7, 0), pen(chrome::kFrameDark));
        CHECK_EQ(pen_at(9, 0), pen(chrome::kInactiveBar5));
        CHECK_EQ(pen_at(1, 1), pen(chrome::kFrameDark));
        CHECK_EQ(pen_at(0, 2), pen(chrome::kFrameDark));
        CHECK_EQ(pen_at(9, height / 2), pen(chrome::kFrameDark));
        CHECK_EQ(pen_at(0, height - 1), pen(chrome::kInactiveBar5));
        CHECK_EQ(pen_at(4, height - 1), pen(chrome::kFrameDark));
        // The empty part is the sliders' track with a mark of three pixels
        // and one of two in turn.
        CHECK_EQ(pen_at(4, 2), pen(chrome::kTrack));
        const i32 long_mark = chrome::fuel_gauge_mark_row(height, 1);
        const i32 short_mark = chrome::fuel_gauge_mark_row(height, 2);
        CHECK(short_mark < height - 2 - filled);
        for (i32 x = 1; x <= 4; ++x) {
            CHECK_EQ(pen_at(x, long_mark - 1), pen(chrome::kTrack));
            CHECK_EQ(pen_at(x, long_mark), pen(x <= 3 ? chrome::kKnob2 : chrome::kTrack));
            CHECK_EQ(pen_at(x, long_mark + 1), pen(chrome::kTrack));
            CHECK_EQ(pen_at(x, short_mark), pen(x <= 2 ? chrome::kKnob2 : chrome::kTrack));
        }
        // The used share is shaded as a held knob, from its top to the
        // track's bottom, under a line across the track.
        const i32 fill_top = height - 1 - filled;
        CHECK_EQ(pen_at(4, fill_top - 2), pen(chrome::kTrack));
        for (i32 x = 1; x <= 8; ++x) {
            CHECK_EQ(pen_at(x, fill_top - 1), pen(chrome::kFrameDark));
            CHECK_EQ(pen_at(x, fill_top), pen(chrome::kActiveBar2));
            CHECK_EQ(pen_at(x, fill_top + (filled + 1) / 2), pen(chrome::kActiveBar4));
        }
        CHECK_EQ(pen_at(4, height - 2), pen(chrome::kActiveBar5));
        CHECK_EQ(pen_at(0, fill_top), pen(chrome::kFrameDark));

        // An inactive window shows the same gauge.
        click_desktop(r);
        CHECK(!gauge_of(r, drawer, kUsed, total).active);
        CHECK(check_gauge_shown(r, drawer, gauge) == pens);

        // The gauge follows the window to the small box of the zoom gadget
        // and back, and all its memory goes back when the window closes.
        r.workbench.close_drawer(drawer);
        const u32 before = r.free_bytes();
        r.workbench.open_icon(0, volume);
        const u32 again = r.find_window("Second:");
        CHECK(again != Workbench::kNoWindow);
        const Workbench::DrawerWindow& zoomed = r.workbench.window(again);
        click_zoom(r, zoomed.window);
        CHECK(static_cast<i32>(r.get16(zoomed.gauge + gg_Height)) < height);
        CHECK_EQ(r.get16(r.get32(zoomed.gauge + gg_GadgetRender) + kImageHeight),
                 r.get16(zoomed.gauge + gg_Height));
        click_zoom(r, zoomed.window);
        CHECK(check_gauge_shown(r, again, gauge_of(r, again, kUsed, total)) == pens);
        click_desktop(r);
        r.workbench.close_drawer(again);
        CHECK_EQ(r.free_bytes(), before);
    }
}

// The pens of the window's borders, row by row: its frame and the gadgets
// there, without its inner area.
std::vector<u32> border_pens(Rig& r, u32 window) {
    const i32 width = static_cast<i16>(r.get16(window + wd_Width));
    const i32 height = static_cast<i16>(r.get16(window + wd_Height));
    const i32 x0 = static_cast<i32>(r.get8(window + wd_BorderLeft));
    const i32 y0 = static_cast<i32>(r.get8(window + wd_BorderTop));
    const i32 x1 = width - static_cast<i32>(r.get8(window + wd_BorderRight));
    const i32 y1 = height - static_cast<i32>(r.get8(window + wd_BorderBottom));
    std::vector<u32> pens;
    for (i32 y = 0; y < height; ++y) {
        for (i32 x = 0; x < width; ++x) {
            if (x < x0 || x >= x1 || y < y0 || y >= y1) {
                pens.push_back(r.window_pixel(window, x, y));
            }
        }
    }
    return pens;
}

// The gauge ends at the window's inner bottom or has no rows at all, and the
// window's borders show what Intuition draws there from the frame and the
// gadgets as they are: nothing of a gauge that was higher is left in them.
// The gauge's rows.
i32 check_gauge_fits(Rig& r, u32 drawer) {
    const Workbench::DrawerWindow& w = r.workbench.window(drawer);
    const u32 window = w.window;
    const i32 inner_top = static_cast<i32>(r.get8(window + wd_BorderTop));
    const i32 inner_bottom = static_cast<i16>(r.get16(window + wd_Height)) -
                             static_cast<i32>(r.get8(window + wd_BorderBottom));
    const i32 top = static_cast<i32>(r.get16(w.gauge + gg_TopEdge));
    const i32 rows = static_cast<i32>(r.get16(w.gauge + gg_Height));
    CHECK_EQ(top, inner_top + 2);
    CHECK(rows == 0 || rows >= 6);
    CHECK(top + rows <= inner_bottom || rows == 0);
    if (rows != 0) {
        CHECK_EQ(r.get16(r.get32(w.gauge + gg_GadgetRender) + kImageHeight),
                 static_cast<u32>(rows));
    }
    const std::vector<u32> shown = border_pens(r, window);
    g_intuition.refresh_window_frame(window);
    g_intuition.refresh_glist(r.get32(window + wd_FirstGadget), window, -1);
    CHECK(border_pens(r, window) == shown);
    return rows;
}

// A volume window that gets smaller, by its zoom gadget, ZipWindow or
// ChangeWindowBox, never shows its gauge in the bottom border: the gauge is
// as high as the smaller window's inner area before the screen shows the
// window, and the bottom border and its gadgets are whole. A window with no
// room for a gauge shows none. The gauge grows again with the window.
void the_fuel_gauge_stays_out_of_the_bottom_border() {
    for (const u32 depth : {2u, 8u}) {
        constexpr u32 kUsed = 900;
        Rig r(test_files(), gauge_disk("Second", kUsed), 1, depth);
        r.workbench.open_desktop();
        const u32 volume = r.find_icon("Second");
        r.workbench.open_icon(0, volume);
        r.workbench.close_drawer(r.find_window("Second:"));
        const u32 before = r.free_bytes();
        r.workbench.open_icon(0, volume);
        const u32 drawer = r.find_window("Second:");
        CHECK(drawer != Workbench::kNoWindow);
        const Workbench::DrawerWindow& w = r.workbench.window(drawer);
        const u32 window = w.window;
        const u32 total = r.second_volume.block_count - 2;
        const i32 border_top = static_cast<i32>(r.get8(window + wd_BorderTop));
        const i32 border_bottom = static_cast<i32>(r.get8(window + wd_BorderBottom));
        const i32 left = static_cast<i16>(r.get16(window + wd_LeftEdge));
        const i32 top = static_cast<i16>(r.get16(window + wd_TopEdge));
        const i32 width = static_cast<i16>(r.get16(window + wd_Width));
        const i32 height = static_cast<i16>(r.get16(window + wd_Height));
        const i32 full = check_gauge_fits(r, drawer);
        CHECK_EQ(full, height - border_top - 2 - border_bottom);
        const std::vector<u8> pens =
            check_gauge_shown(r, drawer, gauge_of(r, drawer, kUsed, total));

        // The small box of the zoom gadget: the gauge fits it at once, before
        // the desktop hears of the new size.
        g_intuition.zip_window(window);
        const i32 small = static_cast<i16>(r.get16(window + wd_Height));
        CHECK(small < height);
        CHECK_EQ(check_gauge_fits(r, drawer), small - border_top - 2 - border_bottom);
        r.workbench.pump();
        CHECK_EQ(check_gauge_fits(r, drawer), small - border_top - 2 - border_bottom);
        check_gauge_shown(r, drawer, gauge_of(r, drawer, kUsed, total));

        // Back in its box the window still has the short gauge until the
        // desktop answers, and then the one it had.
        g_intuition.zip_window(window);
        CHECK_EQ(static_cast<i16>(r.get16(window + wd_Height)), height);
        CHECK_EQ(check_gauge_fits(r, drawer), small - border_top - 2 - border_bottom);
        r.workbench.pump();
        CHECK_EQ(check_gauge_fits(r, drawer), full);
        CHECK(check_gauge_shown(r, drawer, gauge_of(r, drawer, kUsed, total)) == pens);

        // The zoom gadget itself, and a box set from outside.
        click_zoom(r, window);
        CHECK_EQ(check_gauge_fits(r, drawer), small - border_top - 2 - border_bottom);
        click_zoom(r, window);
        CHECK_EQ(check_gauge_fits(r, drawer), full);
        g_intuition.change_window_box(window, left + 10, top + 5, width, height - 20);
        CHECK_EQ(check_gauge_fits(r, drawer), full - 20);
        r.workbench.pump();
        CHECK_EQ(check_gauge_fits(r, drawer), full - 20);
        check_gauge_shown(r, drawer, gauge_of(r, drawer, kUsed, total));

        // A window of four rows between its bar and its bottom border has no
        // room for a gauge: the gadget has no rows and the border is plain.
        CHECK(g_intuition.window_limits(window, 0, 20, 0, 0));
        g_intuition.change_window_box(window, left, top, width, border_top + 4 + border_bottom);
        CHECK_EQ(static_cast<i16>(r.get16(window + wd_Height)), border_top + 4 + border_bottom);
        CHECK_EQ(check_gauge_fits(r, drawer), 0);
        r.workbench.pump();
        CHECK_EQ(check_gauge_fits(r, drawer), 0);
        const chrome::FuelGauge none = gauge_of(r, drawer, kUsed, total);
        const u32 face = none.style == chrome::Style::Modern
                             ? chrome::physical_pen(chrome::kInactiveBar5, depth)
                             : none.pens.pen[none.active ? sysimage::FillPen
                                                         : sysimage::BackgroundPen];
        for (i32 y = border_top; y < border_top + 4; ++y) {
            for (i32 x = 2; x < w.inner_left - 1; ++x) {
                CHECK_EQ(r.window_pixel(window, x, y), face);
            }
        }

        // With room again the gauge is back, whole.
        g_intuition.change_window_box(window, left, top, width, height);
        CHECK_EQ(check_gauge_fits(r, drawer), 0);
        r.workbench.pump();
        CHECK_EQ(check_gauge_fits(r, drawer), full);
        CHECK(check_gauge_shown(r, drawer, gauge_of(r, drawer, kUsed, total)) == pens);

        r.workbench.close_drawer(drawer);
        CHECK_EQ(r.free_bytes(), before);
    }
}

// The arrow buttons of the drawer are as deep as depth and in the look of
// that depth, in the pens of the screen's DrawInfo.
void check_drawer_arrows(Rig& r, u32 drawer, u32 depth) {
    native::Bus bus(r.m);
    chrome::DrawInfoPens drawinfo;
    sysimage::read_pens(bus, g_intuition.screen_draw_info(r.screen), drawinfo.pen);
    for (u16 id = Workbench::kScrollUp; id <= Workbench::kScrollRight; ++id) {
        const u32 gadget = r.workbench.scroll_gadget(drawer, id);
        const auto arrow = static_cast<chrome::Arrow>(id - Workbench::kScrollUp);
        for (const bool pressed : {false, true}) {
            const u32 image = r.get32(gadget + (pressed ? gg_SelectRender : gg_GadgetRender));
            const i32 width = static_cast<i32>(r.get16(image + kImageWidth));
            const i32 height = static_cast<i32>(r.get16(image + kImageHeight));
            CHECK_EQ(r.get16(image + kImageDepth), depth);
            std::vector<u8> expected(static_cast<size_t>(width * height));
            chrome::paint_arrow_button(expected.data(), width, height, arrow, pressed,
                                       chrome::skin_for_depth(depth), depth, drawinfo);
            const std::vector<u8> pens = image_pens(r, image);
            CHECK(pens == expected);
            if (chrome::style_for_depth(depth) == chrome::Style::Classic) {
                const u32 light = pressed ? sysimage::ShadowPen : sysimage::ShinePen;
                CHECK_EQ(static_cast<u32>(pens[0]), static_cast<u32>(drawinfo.pen[light]));
            } else {
                CHECK_EQ(static_cast<u32>(pens[0]),
                         static_cast<u32>(chrome::physical_pen(chrome::kTrack, depth)));
                for (const u8 pen : pens) {
                    CHECK(pen >= chrome::physical_pen(chrome::kScreenBar0, depth));
                }
            }
        }
    }
}

// The arrow buttons in a drawer's borders are as deep as the screen and in
// the look of its depth: the 3.1 arrow image in the screen's DrawInfo pens on
// 2 and 4 planes, the modern button in the chrome pens of that depth on 5, 6
// and 7.
void drawer_arrows_take_the_look_of_the_screen() {
    for (const u32 depth : {2u, 4u, 5u, 6u, 7u}) {
        Rig r(test_files(), {}, 1, depth);
        r.workbench.open_desktop();
        r.workbench.open_icon(0, r.find_icon("HombreTest"));
        const u32 drawer = r.find_window("HombreTest:");
        CHECK(drawer != Workbench::kNoWindow);
        check_drawer_arrows(r, drawer, depth);
    }
}

// A screen mode change resets the Workbench, and the drawers it opens again
// get arrows in the look of the screen's new depth and pens, not the first.
void drawer_arrows_follow_the_screen_through_a_reset() {
    Rig r(test_files(), {}, 1, 8);
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    CHECK(r.find_window("HombreTest:") != Workbench::kNoWindow);
    const u32 draw_info = g_intuition.screen_draw_info(r.screen);
    const u32 pens = r.get32(draw_info + 4);
    // struct DrawInfo: dri_Depth.
    constexpr u32 kDriDepth = 12;
    const auto reset_to = [&](u32 depth, u32 shine) {
        CHECK(r.workbench.close_for_reset());
        r.put16(draw_info + kDriDepth, depth);
        r.put16(pens + sysimage::ShinePen * 2, shine);
        r.workbench.open_after_reset();
        const u32 drawer = r.find_window("HombreTest:");
        CHECK(drawer != Workbench::kNoWindow);
        check_drawer_arrows(r, drawer, depth);
    };
    reset_to(5, 2);
    reset_to(4, 2);
    // The same depth with other pens.
    reset_to(4, 3);
    reset_to(8, 2);
}

// On a screen of the classic look a window's whole frame is repainted in
// the pens of its new state when it turns inactive, and the arrows and the
// sliders in its borders come back on top of it.
void border_gadgets_stay_when_a_drawer_turns_inactive() {
    Rig r(test_files(), {}, 1, 2);
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    const u32 drawer = r.find_window("HombreTest:");
    CHECK(drawer != Workbench::kNoWindow);
    const u32 window = r.workbench.window(drawer).window;
    CHECK_EQ(g_intuition.active_window(), window);

    const auto arrows_shown = [&] {
        for (u16 id = Workbench::kScrollUp; id <= Workbench::kScrollRight; ++id) {
            const u32 gadget = r.workbench.scroll_gadget(drawer, id);
            const u32 image = r.get32(gadget + gg_GadgetRender);
            const std::vector<u8> pens = image_pens(r, image);
            const i32 width = static_cast<i32>(r.get16(image + kImageWidth));
            const Rig::Box box = r.gadget_box(window, gadget);
            for (i32 y = box.y0; y <= box.y1; ++y) {
                for (i32 x = box.x0; x <= box.x1; ++x) {
                    CHECK_EQ(r.window_pixel(window, x, y),
                             static_cast<u32>(pens[(y - box.y0) * width + (x - box.x0)]));
                }
            }
        }
    };
    // The slider's raised knob has its light edge at its top left.
    const auto knob_shown = [&] {
        native::Bus bus(r.m);
        chrome::DrawInfoPens drawinfo;
        sysimage::read_pens(bus, g_intuition.screen_draw_info(r.screen), drawinfo.pen);
        const u32 slider = r.workbench.scroll_gadget(drawer, Workbench::kScrollVert);
        const Rig::Box box = r.gadget_box(window, slider);
        bool lit = false;
        for (i32 y = box.y0; y <= box.y1 && !lit; ++y) {
            for (i32 x = box.x0; x <= box.x1 && !lit; ++x) {
                lit = r.window_pixel(window, x, y) == drawinfo.pen[sysimage::ShinePen];
            }
        }
        CHECK(lit);
    };
    arrows_shown();
    knob_shown();

    // A click on the desktop beside the drawer makes the root window active.
    const i32 left = static_cast<i16>(r.get16(window + wd_LeftEdge));
    const i32 width = static_cast<i16>(r.get16(window + wd_Width));
    const Workbench::DrawerWindow& root = r.workbench.window(0);
    const i32 x = left > 8 ? 2 : left + width + 4;
    r.click(0, x - root.inner_left, 300 - root.inner_top);
    CHECK(g_intuition.active_window() != window);
    arrows_shown();
    knob_shown();
}

void the_arrows_and_sliders_scroll_a_drawer() {
    Rig r(scroll_files());
    const u32 drawer = open_long(r);
    const Workbench::DrawerWindow& w = r.workbench.window(drawer);
    const u32 window = w.window;
    const u32 top_icon = r.find_icon_in(drawer, "Top");
    const u32 vert = r.workbench.scroll_gadget(drawer, Workbench::kScrollVert);
    const u32 horiz = r.workbench.scroll_gadget(drawer, Workbench::kScrollHoriz);
    const u32 vert_info = r.get32(vert + gg_SpecialInfo);
    const u32 horiz_info = r.get32(horiz + gg_SpecialInfo);
    CHECK_EQ(w.scroll_x, 0);
    CHECK_EQ(w.scroll_y, 0);
    // Taller than the window, as wide as it.
    const Workbench::Extent e = r.workbench.extent(drawer);
    CHECK(e.max_y > 300);
    CHECK(r.get16(vert_info + pi_VertBody) < MAXBODY);
    CHECK_EQ(r.get16(vert_info + pi_VertPot), 0u);
    CHECK_EQ(r.get16(horiz_info + pi_HorizBody), MAXBODY);

    // The icon's image, where it is drawn with the view scrolled down by.
    auto image = [&](i32 down) {
        std::vector<u32> pens;
        for (i32 y = 0; y < 12; ++y) {
            for (i32 x = 0; x < 32; ++x) {
                pens.push_back(r.window_pixel(window, w.inner_left + 10 + x,
                                              w.inner_top + 10 - down + y));
            }
        }
        return pens;
    };
    const std::vector<u32> plain = image(0);

    // Up and left go nowhere from the origin.
    click_at(r, r.gadget_middle(drawer, Workbench::kScrollUp));
    click_at(r, r.gadget_middle(drawer, Workbench::kScrollLeft));
    click_at(r, r.gadget_middle(drawer, Workbench::kScrollRight));
    CHECK_EQ(w.scroll_x, 0);
    CHECK_EQ(w.scroll_y, 0);

    // Down moves the view, the icons with it, and the slider's knob.
    click_at(r, r.gadget_middle(drawer, Workbench::kScrollDown));
    CHECK_EQ(w.scroll_y, Workbench::kScrollStep);
    CHECK(image(Workbench::kScrollStep) == plain);
    CHECK(r.get16(vert_info + pi_VertPot) > 0u);
    // A click where the icon shows now selects it.
    r.click(drawer, 13, 13 - Workbench::kScrollStep);
    const std::vector<u32> selected = image(Workbench::kScrollStep);
    for (usize i = 0; i < plain.size(); ++i) {
        CHECK_EQ(selected[i], plain[i] ^ 3u);
    }
    r.click(drawer, 200, 50);

    // An icon dragged within the window lands where the view shows it.
    r.drag(drawer, 13, 13 - Workbench::kScrollStep, r.screen_x(drawer, 113),
           r.screen_y(drawer, 25));
    CHECK_EQ(r.workbench.icon(top_icon).left, 110);
    CHECK_EQ(r.workbench.icon(top_icon).top, 25 + Workbench::kScrollStep - 3);

    // The knob dragged to the bottom shows the end of the icons.
    const Rig::Box track = r.gadget_box(window, vert);
    const i32 left = static_cast<i16>(r.get16(window + wd_LeftEdge));
    const i32 top = static_cast<i16>(r.get16(window + wd_TopEdge));
    const i32 knob_x = left + (track.x0 + track.x1) / 2;
    // The knob's top, a little below where the view's scroll puts it.
    const i32 knob_y = top + track.y0 + 2 +
                       static_cast<i32>((track.y1 - track.y0) *
                                        static_cast<u64>(r.get16(vert_info + pi_VertPot)) /
                                        MAXPOT / 8);
    g_intuition.pointer_event(knob_x, knob_y, 1, 1, 0, true);
    r.workbench.pump();
    g_intuition.pointer_event(knob_x, top + track.y1 + 200, 1, 0, 0, true);
    r.workbench.pump();
    g_intuition.pointer_event(knob_x, top + track.y1 + 200, 0, 0, 1, false);
    r.workbench.pump();
    const Workbench::Extent end = r.workbench.extent(drawer);
    CHECK_EQ(w.scroll_y, end.max_y - w.inner_height);
    CHECK_EQ(r.get16(vert_info + pi_VertPot), MAXPOT);
    // Down goes no further.
    click_at(r, r.gadget_middle(drawer, Workbench::kScrollDown));
    CHECK_EQ(w.scroll_y, end.max_y - w.inner_height);

    // A click on the track above the knob pages back towards the top.
    g_intuition.pointer_event(knob_x, top + track.y0 + 1, 1, 1, 0, true);
    r.workbench.pump();
    g_intuition.pointer_event(knob_x, top + track.y0 + 1, 0, 0, 1, false);
    r.workbench.pump();
    CHECK(w.scroll_y < end.max_y - w.inner_height);

    // A taller window needs less of a scroll, and the view stays inside.
    g_intuition.move_window_to(window, 40, 12);
    g_intuition.size_window_to(window, 240, 388);
    r.workbench.pump();
    const Workbench::Extent fits = r.workbench.extent(drawer);
    CHECK(w.inner_height >= fits.max_y);
    CHECK_EQ(w.scroll_y, 0);
    CHECK_EQ(r.get16(vert_info + pi_VertBody), MAXBODY);
}

// The wheel over a drawer scrolls its view three arrow steps a notch, down
// for down, and moves the slider's knob with it.
void the_wheel_scrolls_a_drawer() {
    Rig r(scroll_files());
    const u32 drawer = open_long(r);
    const Workbench::DrawerWindow& w = r.workbench.window(drawer);
    const u32 window = w.window;
    CHECK_EQ(g_intuition.active_window(), window);
    // Typed keys still go to the shell, not the drawer.
    CHECK(!g_intuition.wants_keys(window));
    const u32 vert = r.workbench.scroll_gadget(drawer, Workbench::kScrollVert);
    const u32 vert_info = r.get32(vert + gg_SpecialInfo);
    g_intuition.pointer_event(r.screen_x(drawer, 100), r.screen_y(drawer, 60), 0, 0, 0, true);
    r.workbench.pump();

    g_intuition.wheel_event(1);
    r.workbench.pump();
    CHECK_EQ(w.scroll_y, 0);
    g_intuition.wheel_event(-2);
    r.workbench.pump();
    CHECK_EQ(w.scroll_y, 2 * Workbench::kWheelStep);
    CHECK(r.get16(vert_info + pi_VertPot) > 0u);
    g_intuition.wheel_event(1);
    r.workbench.pump();
    CHECK_EQ(w.scroll_y, Workbench::kWheelStep);
    CHECK_EQ(w.scroll_x, 0);
}

// A drawer saved with its view before its first icon opens with it. The
// sliders cover that view until it is left.
void a_drawer_opens_with_its_view_before_the_icons() {
    {
        Rig r(scroll_files(-2, -20));
        const u32 drawer = open_long(r);
        const Workbench::DrawerWindow& w = r.workbench.window(drawer);
        CHECK_EQ(w.scroll_x, -2);
        CHECK_EQ(w.scroll_y, -20);
        // The icons show that much further right and down.
        const u32 icon = r.find_icon_in(drawer, "Top");
        r.click(drawer, 10 + 2 + 1, 10 + 20 + 1);
        CHECK(w.clicks.is_selected(icon));

        const u32 vert_info =
            r.get32(r.workbench.scroll_gadget(drawer, Workbench::kScrollVert) + gg_SpecialInfo);
        const u32 horiz_info =
            r.get32(r.workbench.scroll_gadget(drawer, Workbench::kScrollHoriz) + gg_SpecialInfo);
        CHECK_EQ(r.get16(horiz_info + pi_HorizBody), MAXBODY);
        CHECK_EQ(r.get16(vert_info + pi_VertPot), 0u);
        const u32 body = r.get16(vert_info + pi_VertBody);
        CHECK(body < MAXBODY);

        // Another size leaves the view where it is.
        g_intuition.size_window_to(w.window, 300, 130);
        r.workbench.pump();
        CHECK_EQ(w.scroll_x, -2);
        CHECK_EQ(w.scroll_y, -20);
        g_intuition.size_window_to(w.window, 240, 110);
        r.workbench.pump();
        CHECK_EQ(r.get16(vert_info + pi_VertBody), body);

        // The arrows go no further out, and back to the icons.
        click_at(r, r.gadget_middle(drawer, Workbench::kScrollUp));
        click_at(r, r.gadget_middle(drawer, Workbench::kScrollLeft));
        CHECK_EQ(w.scroll_x, -2);
        CHECK_EQ(w.scroll_y, -20);
        click_at(r, r.gadget_middle(drawer, Workbench::kScrollRight));
        CHECK_EQ(w.scroll_x, 0);
        click_at(r, r.gadget_middle(drawer, Workbench::kScrollDown));
        click_at(r, r.gadget_middle(drawer, Workbench::kScrollDown));
        CHECK_EQ(w.scroll_y, -20 + 2 * Workbench::kScrollStep);
        CHECK(r.get16(vert_info + pi_VertBody) > body);
        for (i32 i = 0; i < 4; ++i) {
            click_at(r, r.gadget_middle(drawer, Workbench::kScrollUp));
        }
        CHECK(w.scroll_y >= -Workbench::kScrollStep && w.scroll_y <= 0);
    }
    // A click on the track leaves the view, and the slider lets go of it.
    {
        Rig r(scroll_files(0, -60));
        const u32 drawer = open_long(r);
        const Workbench::DrawerWindow& w = r.workbench.window(drawer);
        const u32 vert = r.workbench.scroll_gadget(drawer, Workbench::kScrollVert);
        CHECK_EQ(w.scroll_y, -60);
        CHECK_EQ(w.travel_y.first, -60);
        const Rig::Box track = r.gadget_box(w.window, vert);
        const i32 x = static_cast<i16>(r.get16(w.window + wd_LeftEdge)) + (track.x0 + track.x1) / 2;
        const i32 y = static_cast<i16>(r.get16(w.window + wd_TopEdge)) + track.y1 - 1;
        click_at(r, {x, y});
        CHECK(w.scroll_y > -60);
        CHECK_EQ(w.travel_y.first, std::min(w.scroll_y, 0));
    }
    // One no window coordinate reaches is brought back to the first.
    {
        Rig r(scroll_files(static_cast<i32>(0x80000000u), 0));
        const u32 drawer = open_long(r);
        CHECK_EQ(r.workbench.window(drawer).scroll_x, -32768);
    }
}

void a_window_snapshot_keeps_its_scroll() {
    // A drawer kept scrolled opens scrolled, as far as its icons reach.
    {
        Rig r(scroll_files(0, 40));
        const u32 drawer = open_long(r);
        CHECK_EQ(r.workbench.window(drawer).scroll_y, 40);
    }
    {
        Rig r(scroll_files(0, 5000));
        const u32 drawer = open_long(r);
        const Workbench::DrawerWindow& w = r.workbench.window(drawer);
        CHECK_EQ(w.scroll_y, r.workbench.extent(drawer).max_y - w.inner_height);
    }

    Rig r;
    for (const char* name : {"A", "B", "C", "D", "E", "F", "G", "H"}) {
        put_ram_project(name);
    }
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon_in(0, "Ram Disk"));
    const u32 ram = r.find_window("Ram Disk:");
    CHECK(ram != Workbench::kNoWindow);
    const u32 window = r.workbench.window(ram).window;
    g_intuition.size_window_to(window, 200, 90);
    r.workbench.pump();
    CHECK(r.workbench.extent(ram).max_x > r.workbench.window(ram).inner_width + 16);
    click_at(r, r.gadget_middle(ram, Workbench::kScrollRight));
    click_at(r, r.gadget_middle(ram, Workbench::kScrollRight));
    CHECK_EQ(r.workbench.window(ram).scroll_x, 2 * Workbench::kScrollStep);

    CHECK(r.workbench.snapshot_window(ram, false));
    const u32 object = g_icon.load_object("RAM:Disk");
    CHECK(object != 0);
    const u32 data = r.get32(object + do_DrawerData);
    CHECK_EQ(r.get32(data + 48), static_cast<u32>(2 * Workbench::kScrollStep));
    CHECK_EQ(r.get32(data + 52), 0u);
    g_icon.free_object(object);

    r.workbench.close_drawer(ram);
    r.workbench.open_icon(0, r.find_icon_in(0, "Ram Disk"));
    const u32 again = r.find_window("Ram Disk:");
    CHECK_EQ(r.workbench.window(again).scroll_x, 2 * Workbench::kScrollStep);
}

void drawers_open_below_the_screen_bar() {
    std::vector<AdfFile> files = test_files();
    files.push_back({"High.info", drawer_icon_info(static_cast<i32>(kNoIconPosition),
                                                   static_cast<i32>(kNoIconPosition), 30, 3,
                                                   240, 110)});
    Rig r(files);
    r.workbench.open_desktop();
    const u32 screen = r.get32(r.workbench.window(0).window + wd_WScreen);
    const u32 bar = r.get8(screen + sc_BarHeight);
    CHECK(bar > 0);

    // The Ram Disk has no Disk.info: its default box at the corner is no
    // place, so its window cascades.
    r.workbench.open_icon(0, r.find_icon_in(0, "Ram Disk"));
    const u32 ram = r.workbench.window(r.find_window("Ram Disk:")).window;
    CHECK(r.get16(ram + wd_LeftEdge) != 0);
    CHECK(r.get16(ram + wd_TopEdge) > bar);

    // A box kept over the bar opens just below it.
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    const u32 root = r.find_window("HombreTest:");
    r.workbench.open_icon(root, r.find_icon_in(root, "High"));
    const u32 high = r.workbench.window(r.find_window("HombreTest:High")).window;
    CHECK_EQ(r.get16(high + wd_LeftEdge), 30u);
    CHECK_EQ(r.get16(high + wd_TopEdge), bar);
}

void every_disk_in_a_drive_gets_an_icon() {
    {
        const i32 nowhere = static_cast<i32>(kNoIconPosition);
        const std::vector<AdfFile> second_files = {
            {"Docs.info", drawer_icon_info(nowhere, nowhere, 30, 50, 300, 120)},
            {"Docs/Readme", text("second")},
        };
        Rig r(test_files(), build_adf("Second", false, second_files), 2);
        r.workbench.open_desktop();
        const u32 first = r.find_icon_in(0, "HombreTest");
        const u32 second = r.find_icon_in(0, "Second");
        const u32 ram = r.find_icon_in(0, "Ram Disk");
        CHECK(first != Workbench::kNoIcon);
        CHECK(second != Workbench::kNoIcon);
        CHECK(ram != Workbench::kNoIcon);
        CHECK(first < second && second < ram);
        CHECK(logged("workbench: volume Second"));
        r.workbench.open_icon(0, second);
        const u32 window = r.find_window("Second:");
        CHECK(window != Workbench::kNoWindow);
        CHECK(r.find_icon_in(window, "Docs") != Workbench::kNoIcon);
        CHECK(r.window_title(r.workbench.window(window).window) == "Second");
    }

    // Two disks of one name open their own drives.
    const std::vector<AdfFile> twin_files = {{"Only.info", icon_info(kWBTool, 10, 10)}};
    Rig twins(test_files(), build_adf("HombreTest", false, twin_files), 1);
    twins.workbench.open_desktop();
    u32 disks[2] = {Workbench::kNoIcon, Workbench::kNoIcon};
    u32 found = 0;
    for (const Workbench::IconEntry& icon : twins.workbench.icons()) {
        if (found < 2 && icon.owner == Workbench::kRootWindow &&
            std::string(icon.name) == "HombreTest") {
            disks[found++] = icon.id;
        }
    }
    CHECK_EQ(found, 2u);
    twins.workbench.open_icon(0, disks[0]);
    twins.workbench.open_icon(0, disks[1]);
    const u32 df0 = twins.find_window("DF0:");
    const u32 df1 = twins.find_window("DF1:");
    CHECK(df0 != Workbench::kNoWindow);
    CHECK(df1 != Workbench::kNoWindow);
    CHECK(twins.find_icon_in(df1, "Only") != Workbench::kNoIcon);
    CHECK(twins.find_icon_in(df0, "Tools") != Workbench::kNoIcon);
    CHECK(twins.window_title(twins.workbench.window(df1).window) == "HombreTest");
}

void a_hard_disk_partition_gets_an_icon_after_the_floppies() {
    {
        const i32 nowhere = static_cast<i32>(kNoIconPosition);
        const std::vector<AdfFile> work_files = {
            {"Docs.info", drawer_icon_info(nowhere, nowhere, 30, 50, 300, 120)},
            {"Docs/Readme", text("on the partition")},
        };
        Rig r(test_files(), build_adf("Work", true, work_files), kFloppyDrives);
        r.workbench.open_desktop();
        const u32 floppy = r.find_icon_in(0, "HombreTest");
        const u32 hard = r.find_icon_in(0, "Work");
        const u32 ram = r.find_icon_in(0, "Ram Disk");
        CHECK(floppy != Workbench::kNoIcon);
        CHECK(hard != Workbench::kNoIcon);
        CHECK(ram != Workbench::kNoIcon);
        CHECK(floppy < hard && hard < ram);
        CHECK(logged("workbench: volume Work"));
        r.workbench.open_icon(0, hard);
        const u32 window = r.find_window("Work:");
        CHECK(window != Workbench::kNoWindow);
        CHECK(r.find_icon_in(window, "Docs") != Workbench::kNoIcon);
    }

    // Two disks of one name open their own drives, by device name.
    const std::vector<AdfFile> twin_files = {{"Only.info", icon_info(kWBTool, 10, 10)}};
    Rig twins(test_files(), build_adf("HombreTest", true, twin_files), kFloppyDrives);
    twins.workbench.open_desktop();
    u32 disks[2] = {Workbench::kNoIcon, Workbench::kNoIcon};
    u32 found = 0;
    for (const Workbench::IconEntry& icon : twins.workbench.icons()) {
        if (found < 2 && icon.owner == Workbench::kRootWindow &&
            std::string(icon.name) == "HombreTest") {
            disks[found++] = icon.id;
        }
    }
    CHECK_EQ(found, 2u);
    twins.workbench.open_icon(0, disks[0]);
    twins.workbench.open_icon(0, disks[1]);
    const u32 df0 = twins.find_window("DF0:");
    const u32 dh0 = twins.find_window("DH0:");
    CHECK(df0 != Workbench::kNoWindow);
    CHECK(dh0 != Workbench::kNoWindow);
    CHECK(twins.find_icon_in(dh0, "Only") != Workbench::kNoIcon);
    CHECK(twins.find_icon_in(df0, "Tools") != Workbench::kNoIcon);
}

// An archive whose volume name an assign takes opens its device; one whose
// volume name is reached opens by that name.
void archive_icons_open_by_device_when_their_volume_name_is_taken() {
    Rig r;
    const std::vector<u8> fixture = load_bytes("tests/fixtures/lha/lha_amiga_122/subdir.lzh");
    const Dos::MountResult shadowed =
        g_dos.mount_archive(new SpanSource(fixture.data(), fixture.size()), "Sys.lzh", -1);
    CHECK(shadowed.error == ArchiveError::None);
    const Dos::MountResult plain =
        g_dos.mount_archive(new SpanSource(fixture.data(), fixture.size()), "Plain.lzh", -1);
    CHECK(plain.error == ArchiveError::None);
    r.workbench.open_desktop();
    const u32 shadowed_icon = r.find_icon_in(0, "Sys");
    const u32 plain_icon = r.find_icon_in(0, "Plain");
    CHECK(shadowed_icon != Workbench::kNoIcon);
    CHECK(plain_icon != Workbench::kNoIcon);
    CHECK_EQ(r.workbench.icon(shadowed_icon).drive, shadowed.vol);
    CHECK_EQ(r.workbench.icon(plain_icon).drive, plain.vol);
    r.workbench.open_icon(0, shadowed_icon);
    r.workbench.open_icon(0, plain_icon);
    CHECK(r.find_window("LH0:") != Workbench::kNoWindow);
    CHECK_EQ(r.find_window("Sys:"), Workbench::kNoWindow);
    CHECK(r.find_window("Plain:") != Workbench::kNoWindow);
    CHECK(g_dos.unmount_archive(shadowed.vol));
    CHECK(g_dos.unmount_archive(plain.vol));
}

void snapshot_and_unsnapshot_store_the_icon_place() {
    Rig r;
    put_ram_project("Note");
    const TwoWindows w = open_tools_and_ram(r);
    const u32 note = r.find_icon_in(w.ram, "Note");
    CHECK(note != Workbench::kNoIcon);
    const Workbench::IconEntry start = r.workbench.icon(note);
    r.drag(w.ram, start.left + 3, start.top + 3, r.screen_x(w.ram, 123), r.screen_y(w.ram, 33));

    // Icons > Snapshot on the selected icon.
    r.workbench.menu_pick(w.ram, 2 | (4 << 5) | (31 << 11));
    CHECK(r.saved_place("RAM:Note") == std::make_pair(120u, 30u));
    r.rescan("Ram Disk:");
    const u32 again = r.find_icon_in(w.ram, "Note");
    CHECK(r.workbench.icon(again).placed);
    CHECK_EQ(r.workbench.icon(again).left, 120);
    CHECK_EQ(r.workbench.icon(again).top, 30);

    CHECK(r.workbench.unsnapshot_icon(w.ram, again));
    CHECK(r.saved_place("RAM:Note") == std::make_pair(kNoIconPosition, kNoIconPosition));
    CHECK(!r.workbench.icon(again).placed);
    CHECK_EQ(r.workbench.icon(again).left, start.left);
    CHECK_EQ(r.workbench.icon(again).top, start.top);

    // The disk cannot keep one.
    CHECK(!r.workbench.snapshot_icon(w.tools, r.find_icon_in(w.tools, "Tool")));
    CHECK(logged("workbench: cannot snapshot Tool: Disk is write-protected"));
}

// The screen position of a point of a request's gadget.
std::pair<i32, i32> gadget_point(const Rig& r, const Workbench::TextRequest& request, u16 id) {
    u32 gadget = request.gadgets;
    while (gadget != 0 && r.get16(gadget + ndk::gg_GadgetID) != id) {
        gadget = r.get32(gadget);
    }
    CHECK(gadget != 0);
    const auto word = [&](u32 at) { return static_cast<i32>(static_cast<i16>(r.get16(at))); };
    return {word(request.window + ndk::wd_LeftEdge) + word(gadget + ndk::gg_LeftEdge) + 4,
            word(request.window + ndk::wd_TopEdge) + word(gadget + ndk::gg_TopEdge) + 4};
}

void click_gadget(Rig& r, const Workbench::TextRequest& request, u16 id) {
    const std::pair<i32, i32> at = gadget_point(r, request, id);
    g_intuition.pointer_event(at.first, at.second, 1, 1, 0, true);
    g_intuition.pointer_event(at.first, at.second, 0, 0, 1, false);
}

void a_text_request_answers_return_and_its_buttons() {
    Rig r;
    r.workbench.open_desktop();
    char text[32]{};
    Workbench::TextRequest request{};
    const auto open = [&] {
        CHECK(r.workbench.open_text_request("Rename", "New name", "Old", sizeof text, request));
        CHECK(r.workbench.text_request_input(request, text, sizeof text) ==
              Workbench::Reply::Waiting);
    };
    const auto answered = [&](Workbench::Reply want) {
        CHECK(r.workbench.text_request_input(request, text, sizeof text) == want);
        r.workbench.close_dialog(request);
        CHECK_EQ(request.window, 0u);
    };
    open();
    const u32 free = r.free_bytes();
    // Return in the string gadget, which is being edited from the start.
    g_intuition.string_key('\r');
    answered(Workbench::Reply::Accepted);
    CHECK(std::string(text) == "Old");
    CHECK(r.free_bytes() > free);

    text[0] = '\0';
    open();
    click_gadget(r, request, Workbench::kRequestOk);
    answered(Workbench::Reply::Accepted);
    CHECK(std::string(text) == "Old");

    open();
    click_gadget(r, request, Workbench::kRequestCancel);
    answered(Workbench::Reply::Cancelled);

    // Opening and closing it again and again keeps no memory.
    open();
    r.workbench.close_dialog(request);
    const u32 before = r.free_bytes();
    open();
    r.workbench.close_dialog(request);
    CHECK_EQ(r.free_bytes(), before);
}

void a_set_answer_stands_in_for_the_requesters() {
    Rig r;
    r.workbench.open_desktop();
    char text[32]{};
    // Without a user to answer, a requester is cancelled.
    CHECK(!r.workbench.confirm("Delete", "Really?"));
    CHECK(!r.workbench.ask_text("Rename", "New name", "Old", text, sizeof text));
    std::string seen;
    r.workbench.set_answer(
        [](void* ctx, const char* title, const char*, char* out, u32 size) {
            *static_cast<std::string*>(ctx) += title;
            if (out != nullptr && size > 4) {
                __builtin_memcpy(out, "New", 4);
            }
            return true;
        },
        &seen);
    CHECK(r.workbench.confirm("Delete", "Really?"));
    CHECK(r.workbench.ask_text("Rename", "New name", "Old", text, sizeof text));
    CHECK(std::string(text) == "New");
    CHECK(seen == "DeleteRename");
}

// --- Icons > Information -------------------------------------------------

u32 info_gadget_at(const Rig& r, const Workbench::InfoRequest& request, u16 id) {
    for (u32 gadget = request.gadgets; gadget != 0; gadget = r.get32(gadget)) {
        if (r.get16(gadget + ndk::gg_GadgetID) == id) {
            return gadget;
        }
    }
    return 0;
}

u32 info_gadget(const Rig& r, const Workbench::InfoRequest& request, u16 id) {
    const u32 gadget = info_gadget_at(r, request, id);
    CHECK(gadget != 0);
    return gadget;
}

// Where a GadTools gadget keeps the text GTTX_Text gave it.
constexpr u32 kGadgetText = 52;

std::string info_value(const Rig& r, const Workbench::InfoRequest& request, u16 id) {
    return r.read_str(r.get32(info_gadget(r, request, id) + kGadgetText));
}

bool info_checked(const Rig& r, const Workbench::InfoRequest& request, u16 id) {
    return (r.get16(info_gadget(r, request, id) + ndk::gg_Flags) & GFLG_SELECTED) != 0;
}

bool info_disabled(const Rig& r, const Workbench::InfoRequest& request, u16 id) {
    return (r.get16(info_gadget(r, request, id) + ndk::gg_Flags) & ndk::GFLG_DISABLED) != 0;
}

// Where a GadTools gadget keeps its label and where the label goes.
constexpr u32 kGadgetPlace = 46;
constexpr u32 kGadgetLabel = 48;

std::string info_label(const Rig& r, const Workbench::InfoRequest& request, u16 id) {
    return r.read_str(r.get32(info_gadget(r, request, id) + kGadgetLabel));
}

u32 info_place(const Rig& r, const Workbench::InfoRequest& request, u16 id) {
    return r.get16(info_gadget(r, request, id) + kGadgetPlace);
}

struct GadgetBox {
    i32 left;
    i32 top;
    i32 width;
    i32 height;
};

GadgetBox gadget_box(const Rig& r, u32 gadget) {
    const auto word = [&](u32 at) { return static_cast<i32>(static_cast<i16>(r.get16(at))); };
    return {word(gadget + ndk::gg_LeftEdge), word(gadget + ndk::gg_TopEdge),
            word(gadget + ndk::gg_Width), word(gadget + ndk::gg_Height)};
}

std::string info_gadget_text(const Rig& r, u32 gadget) {
    const u32 string_info = r.get32(gadget + ndk::gg_SpecialInfo);
    return r.read_str(r.get32(string_info + ndk::si_Buffer));
}

std::string info_comment(const Rig& r, const Workbench::InfoRequest& request) {
    return info_gadget_text(r, request.comment_gadget);
}

std::string info_default_tool(const Rig& r, const Workbench::InfoRequest& request) {
    return info_gadget_text(r, info_gadget(r, request, Workbench::kInfoDefaultTool));
}

std::string info_tool_editor(const Rig& r, const Workbench::InfoRequest& request) {
    return info_gadget_text(r, info_gadget(r, request, Workbench::kInfoTool));
}

i32 info_stack(const Rig& r, const Workbench::InfoRequest& request) {
    const u32 gadget = info_gadget(r, request, Workbench::kInfoStack);
    const u32 string_info = r.get32(gadget + ndk::gg_SpecialInfo);
    return static_cast<i32>(r.get32(string_info + ndk::si_LongInt));
}

std::string info_row(const Rig& r, const Workbench::InfoRequest& request, u32 row) {
    return r.read_str(request.rows + row * (Workbench::kMaxToolTypeLength + 1));
}

void click_info(Rig& r, const Workbench::InfoRequest& request, u16 id) {
    const u32 gadget = info_gadget(r, request, id);
    const auto word = [&](u32 at) { return static_cast<i32>(static_cast<i16>(r.get16(at))); };
    const i32 x = word(request.window + ndk::wd_LeftEdge) + word(gadget + ndk::gg_LeftEdge) + 4;
    const i32 y = word(request.window + ndk::wd_TopEdge) + word(gadget + ndk::gg_TopEdge) + 4;
    g_intuition.pointer_event(x, y, 1, 1, 0, true);
    g_intuition.pointer_event(x, y, 0, 0, 1, false);
}

void click_info_row(Rig& r, const Workbench::InfoRequest& request, u32 row) {
    const u32 list = info_gadget(r, request, Workbench::kInfoToolTypes);
    const auto word = [&](u32 at) { return static_cast<i32>(static_cast<i16>(r.get16(at))); };
    const Graphics::FontMetrics font =
        g_graphics.font_metrics(g_intuition.font_of_screen(r.screen));
    const i32 row_height = font.y_size + 1;
    const i32 x = word(request.window + ndk::wd_LeftEdge) + word(list + ndk::gg_LeftEdge) + 4;
    const i32 y = word(request.window + ndk::wd_TopEdge) + word(list + ndk::gg_TopEdge) +
                  gadtools_defs::kListViewFrame + static_cast<i32>(row) * row_height +
                  row_height / 2;
    g_intuition.pointer_event(x, y, 1, 1, 0, true);
    g_intuition.pointer_event(x, y, 0, 0, 1, false);
}

// Types a value into an integer gadget, replacing what it held, and ends
// the editing with Return.
// Empties the string being edited, wherever the cursor is in it.
void erase_string(u32 length) {
    for (u32 i = 0; i < length; ++i) {
        g_intuition.string_key(0x08);
        g_intuition.string_key(0x7F);
    }
}

void set_info_integer(Rig& r, const Workbench::InfoRequest& request, u16 id, u32 value) {
    click_info(r, request, id);
    erase_string(12);
    for (const char c : std::to_string(value)) {
        g_intuition.string_key(static_cast<u8>(c));
    }
    g_intuition.string_key('\r');
}

// Types text into the active string gadget and ends it with Return.
void type_info_text(const std::string& text, bool erase = false) {
    if (erase) {
        erase_string(130);
    }
    for (const char c : text) {
        g_intuition.string_key(static_cast<u8>(c));
    }
    g_intuition.string_key('\r');
}

// The icon fields an .info file has.
u32 load_ram_object(const std::string& name) { return g_icon.load_object(("RAM:" + name).c_str()); }

std::string object_default_tool(const Rig& r, u32 object) {
    const u32 text = r.get32(object + do_DefaultTool);
    return text != 0 ? r.read_str(text) : std::string();
}

std::vector<std::string> object_tool_types(const Rig& r, u32 object) {
    std::vector<std::string> types;
    const u32 array = r.get32(object + do_ToolTypes);
    for (u32 i = 0; array != 0 && i < 2 * Workbench::kMaxToolTypes; ++i) {
        const u32 entry = r.get32(array + i * 4);
        if (entry == 0) {
            break;
        }
        types.push_back(r.read_str(entry));
    }
    return types;
}

void the_information_window_shows_a_file() {
    Rig r;
    put_ram_project("Note");
    u32 error = 0;
    CHECK(g_dos.set_file_comment("RAM:Note", "old note", error));
    CHECK(g_dos.set_protection_bits("RAM:Note", 0x11B1, error));
    const TwoWindows w = open_tools_and_ram(r);
    const u32 note = r.find_icon_in(w.ram, "Note");

    // The title is the drawer the file is in, the name and type one line.
    Workbench::InfoRequest request{};
    CHECK(r.workbench.open_info(w.ram, note, request));
    CHECK(request.has_object);
    CHECK(r.window_title(request.window) == "Ram Disk:");
    CHECK_EQ(r.get32(request.window + wd_Flags) & WFLG_CLOSEGADGET, WFLG_CLOSEGADGET);

    CHECK(info_value(r, request, Workbench::kInfoName) == "Note (Project)");
    CHECK(info_label(r, request, Workbench::kInfoBlocks) == "Blocks:");
    CHECK(info_value(r, request, Workbench::kInfoBlocks) == "1");
    CHECK(info_label(r, request, Workbench::kInfoBytes) == "Bytes:");
    CHECK(info_value(r, request, Workbench::kInfoBytes) == "1");
    CHECK(info_label(r, request, Workbench::kInfoDate) == "Last Changed:");
    CHECK(!info_value(r, request, Workbench::kInfoDate).empty());
    CHECK(info_label(r, request, Workbench::kInfoComment) == "Comment:");
    CHECK(info_comment(r, request) == "old note");
    CHECK(info_label(r, request, Workbench::kInfoStack) == "Stack:");
    CHECK_EQ(info_stack(r, request), 4096);
    CHECK(info_label(r, request, Workbench::kInfoDefaultTool) == "Default Tool:");
    CHECK(info_default_tool(r, request).empty());
    CHECK_EQ(request.row_count, 0u);
    CHECK(info_label(r, request, Workbench::kInfoToolTypes) == "Tool Types:");
    CHECK(!info_checked(r, request, Workbench::kInfoScript));
    CHECK(info_checked(r, request, Workbench::kInfoArchived));
    CHECK(info_checked(r, request, Workbench::kInfoReadable));
    CHECK(info_checked(r, request, Workbench::kInfoWritable));
    CHECK(info_checked(r, request, Workbench::kInfoExecutable));
    CHECK(!info_checked(r, request, Workbench::kInfoDeletable));
    CHECK(!info_disabled(r, request, Workbench::kInfoScript));
    CHECK(!info_disabled(r, request, Workbench::kInfoComment));
    // A disk's lines are not a file's.
    CHECK_EQ(info_gadget_at(r, request, Workbench::kInfoUsed), 0u);
    CHECK_EQ(info_gadget_at(r, request, Workbench::kInfoStatus), 0u);

    // It fits the 640 by 400 screen with all its rows of tool types.
    const auto word = [&](u32 at) { return static_cast<i32>(static_cast<i16>(r.get16(at))); };
    const i32 left = word(request.window + ndk::wd_LeftEdge);
    const i32 top = word(request.window + ndk::wd_TopEdge);
    const i32 width = word(request.window + ndk::wd_Width);
    const i32 height = word(request.window + ndk::wd_Height);
    CHECK(left >= 0 && top >= 0 && left + width <= 640 && top + height <= 400);
    CHECK(height < 260);
    CHECK_EQ(request.visible_rows, Workbench::kInfoToolTypeRows);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Waiting);
    r.workbench.close_dialog(request);
    CHECK_EQ(request.window, 0u);
    CHECK_EQ(request.gadgets, 0u);

    // Opening and closing it again and again keeps no memory.
    CHECK(r.workbench.open_info(w.ram, note, request));
    r.workbench.close_dialog(request);
    r.workbench.pump();
    const u32 before = r.free_bytes();
    CHECK(r.workbench.open_info(w.ram, note, request));
    r.workbench.close_dialog(request);
    r.workbench.pump();
    CHECK_EQ(r.free_bytes(), before);
}

void the_information_window_is_laid_out_around_the_image() {
    Rig r;
    put_ram_typed("Typed", {"ONE=1"});
    const TwoWindows w = open_tools_and_ram(r);
    Workbench::InfoRequest request{};
    CHECK(r.workbench.open_info(w.ram, r.find_icon_in(w.ram, "Typed"), request));
    const auto box = [&](u16 id) { return gadget_box(r, info_gadget(r, request, id)); };
    const i32 width = static_cast<i16>(r.get16(request.window + ndk::wd_Width));
    const i32 height = static_cast<i16>(r.get16(request.window + ndk::wd_Height));

    // The check boxes go down the right edge, a row each, in this order.
    const u16 boxes[] = {Workbench::kInfoScript,   Workbench::kInfoArchived,
                         Workbench::kInfoReadable, Workbench::kInfoWritable,
                         Workbench::kInfoExecutable, Workbench::kInfoDeletable};
    const i32 pitch = box(boxes[1]).top - box(boxes[0]).top;
    CHECK(pitch >= box(boxes[0]).height);
    for (u32 i = 0; i < 6; ++i) {
        const GadgetBox at = box(boxes[i]);
        CHECK_EQ(at.left + at.width, width - 8);
        CHECK_EQ(at.top, box(boxes[0]).top + static_cast<i32>(i) * pitch);
        CHECK_EQ(info_place(r, request, boxes[i]), gadtools_defs::PLACETEXT_LEFT);
    }
    // The left block shares their rows: blocks, bytes, then the stack.
    CHECK_EQ(box(Workbench::kInfoBlocks).top, box(Workbench::kInfoArchived).top);
    CHECK_EQ(box(Workbench::kInfoBytes).top, box(Workbench::kInfoReadable).top);
    CHECK_EQ(box(Workbench::kInfoBlocks).left, box(Workbench::kInfoStack).left);
    const GadgetBox stack = box(Workbench::kInfoStack);
    CHECK(stack.top >= box(Workbench::kInfoWritable).top);
    CHECK(stack.top + stack.height <= box(Workbench::kInfoDeletable).top);
    CHECK_EQ(box(Workbench::kInfoDate).top, box(Workbench::kInfoDeletable).top);

    // The frame stands between the stack and the labels of the boxes, the
    // name in the middle above it.
    CHECK(request.frame_left > stack.left + stack.width);
    CHECK(request.frame_left + request.frame_width <
          box(Workbench::kInfoExecutable).left - 10 * 8);
    CHECK(request.frame_width > 100);
    CHECK(request.frame_top + request.frame_height <= box(Workbench::kInfoDeletable).top);
    const GadgetBox name = box(Workbench::kInfoName);
    CHECK(name.top + name.height <= request.frame_top);
    const i32 off_middle =
        2 * name.left + name.width - (2 * request.frame_left + request.frame_width);
    CHECK(off_middle >= -1 && off_middle <= 1);
    // It is recessed, and the image is drawn in the middle of it.
    const i32 x1 = request.frame_left + request.frame_width - 1;
    const i32 y1 = request.frame_top + request.frame_height - 1;
    CHECK_EQ(r.window_pixel(request.window, request.frame_left, request.frame_top), 1u);
    CHECK_EQ(r.window_pixel(request.window, x1, y1), 2u);
    u32 drawn = 0;
    for (i32 y = request.frame_top + 1; y < y1; ++y) {
        for (i32 x = request.frame_left + 1; x < x1; ++x) {
            drawn += r.window_pixel(request.window, x, y) != 0 ? 1 : 0;
        }
    }
    CHECK(drawn > 0);
    CHECK_EQ(r.window_pixel(request.window, request.frame_left + 2, request.frame_top + 2), 0u);

    // Under the rows: the comment, the default tool and the tool types
    // share a column, their labels left of them.
    const GadgetBox comment = box(Workbench::kInfoComment);
    const GadgetBox tool = box(Workbench::kInfoDefaultTool);
    const GadgetBox list = box(Workbench::kInfoToolTypes);
    const GadgetBox edit = box(Workbench::kInfoTool);
    CHECK(comment.top >= box(Workbench::kInfoDeletable).top + pitch);
    CHECK(tool.top >= comment.top + comment.height);
    CHECK(list.top >= tool.top + tool.height);
    CHECK_EQ(comment.left, box(Workbench::kInfoDate).left);
    CHECK_EQ(tool.left, comment.left);
    CHECK_EQ(list.left, comment.left);
    CHECK_EQ(comment.left + comment.width, width - 8);
    for (const u16 id : {Workbench::kInfoComment, Workbench::kInfoDefaultTool,
                         Workbench::kInfoToolTypes, Workbench::kInfoStack,
                         Workbench::kInfoBlocks, Workbench::kInfoDate}) {
        CHECK_EQ(info_place(r, request, id), gadtools_defs::PLACETEXT_LEFT);
    }
    // The string that edits a row is right under the rows, as wide as the
    // list with its scroller, with New and Del left of it.
    CHECK_EQ(edit.top, list.top + list.height);
    CHECK_EQ(edit.left, list.left);
    CHECK_EQ(edit.left + edit.width, width - 8);
    const GadgetBox add = box(Workbench::kInfoNew);
    const GadgetBox del = box(Workbench::kInfoDel);
    CHECK_EQ(add.top, edit.top);
    CHECK_EQ(del.top, edit.top);
    CHECK_EQ(add.left, 8);
    CHECK(del.left > add.left + add.width);
    CHECK(del.left + del.width < edit.left);
    // Save and Cancel are the last row, at the two edges.
    const GadgetBox save = box(Workbench::kInfoSave);
    const GadgetBox cancel = box(Workbench::kInfoCancel);
    CHECK(save.top >= edit.top + edit.height);
    CHECK_EQ(cancel.top, save.top);
    CHECK_EQ(save.left, 8);
    CHECK_EQ(cancel.left + cancel.width, width - 8);
    CHECK(save.top + save.height < height);
    r.workbench.close_dialog(request);
}

void the_information_window_groups_the_digits_of_a_size() {
    Rig r;
    u32 error = 0;
    const std::vector<u8> bytes(83248, 'x');
    CHECK(g_dos.write_file("RAM:Big", bytes.data(), static_cast<u32>(bytes.size()), error));
    const u32 object = g_icon.default_object(kWBTool);
    CHECK(object != 0);
    CHECK(g_icon.save_object("RAM:Big", object, error));
    g_icon.free_object(object);
    const TwoWindows w = open_tools_and_ram(r);
    Workbench::InfoRequest request{};
    CHECK(r.workbench.open_info(w.ram, r.find_icon_in(w.ram, "Big"), request));
    CHECK(info_value(r, request, Workbench::kInfoName) == "Big (Tool)");
    CHECK(info_value(r, request, Workbench::kInfoBytes) == "83 248");
    // A tool has no default tool to name.
    CHECK_EQ(info_gadget_at(r, request, Workbench::kInfoDefaultTool), 0u);
    r.workbench.close_dialog(request);
}

void a_check_box_and_the_comment_save_to_the_file() {
    Rig r;
    put_ram_project("Note");
    u32 error = 0;
    CHECK(g_dos.set_file_comment("RAM:Note", "old note", error));
    CHECK(g_dos.set_protection_bits("RAM:Note", 0x11B1, error));
    const TwoWindows w = open_tools_and_ram(r);
    const u32 note = r.find_icon_in(w.ram, "Note");

    Workbench::InfoRequest request{};
    CHECK(r.workbench.open_info(w.ram, note, request));
    click_info(r, request, Workbench::kInfoScript);
    click_info(r, request, Workbench::kInfoReadable);
    CHECK(info_checked(r, request, Workbench::kInfoScript));
    CHECK(!info_checked(r, request, Workbench::kInfoReadable));
    click_info(r, request, Workbench::kInfoSave);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Accepted);
    CHECK(r.workbench.save_info(request));
    CHECK(logged("workbench: saved Ram Disk:Note"));
    CHECK_EQ(g_dos.file_info("RAM:Note").protection, 0x11F9u);
    CHECK(std::string(g_dos.file_info("RAM:Note").comment) == "old note");
    r.workbench.close_dialog(request);

    // The comment the window shows can be edited and saved.
    CHECK(r.workbench.open_info(w.ram, note, request));
    CHECK(info_comment(r, request) == "old note");
    CHECK(g_intuition.activate_string(request.comment_gadget, request.window));
    g_intuition.string_key('!');
    click_info(r, request, Workbench::kInfoSave);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Accepted);
    CHECK(r.workbench.save_info(request));
    CHECK(std::string(g_dos.file_info("RAM:Note").comment) == "old note!");
    CHECK_EQ(g_dos.file_info("RAM:Note").protection, 0x11F9u);
    r.workbench.close_dialog(request);
}

void information_saves_only_what_changed() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    const u32 proj = r.find_icon_in(w.tools, "Proj");
    Workbench::InfoRequest request{};
    CHECK(r.workbench.open_info(w.tools, proj, request));
    CHECK(r.window_title(request.window) == "HombreTest:Tools");
    click_info(r, request, Workbench::kInfoSave);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Accepted);
    CHECK(r.workbench.save_info(request));
    CHECK(!logged("workbench: cannot save Proj: Disk is write-protected"));
    r.workbench.close_dialog(request);

    // A protection bit that changed cannot be written to the floppy.
    CHECK(r.workbench.open_info(w.tools, proj, request));
    click_info(r, request, Workbench::kInfoScript);
    click_info(r, request, Workbench::kInfoSave);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Accepted);
    CHECK(!r.workbench.save_info(request));
    CHECK(logged("workbench: cannot save Proj: Disk is write-protected"));
    r.workbench.close_dialog(request);
}

void information_cancels_without_changing_anything() {
    Rig r;
    put_ram_project("Note");
    u32 error = 0;
    CHECK(g_dos.set_file_comment("RAM:Note", "old", error));
    CHECK(g_dos.set_protection_bits("RAM:Note", 0x11B1, error));
    const TwoWindows w = open_tools_and_ram(r);
    const u32 note = r.find_icon_in(w.ram, "Note");

    Workbench::InfoRequest request{};
    CHECK(r.workbench.open_info(w.ram, note, request));
    CHECK(g_intuition.activate_string(request.comment_gadget, request.window));
    g_intuition.string_key('!');
    click_info(r, request, Workbench::kInfoScript);
    click_info(r, request, Workbench::kInfoCancel);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Cancelled);
    r.workbench.close_dialog(request);
    const Dos::FileInfo info = g_dos.file_info("RAM:Note");
    CHECK_EQ(info.protection, 0x11B1u);
    CHECK(std::string(info.comment) == "old");
}

void the_information_window_shows_a_drawer() {
    Rig r;
    u32 error = 0;
    CHECK(g_dos.make_dir("RAM:Box", error));
    const u32 object = g_icon.default_object(kWBDrawer);
    CHECK(object != 0);
    CHECK(g_icon.save_object("RAM:Box", object, error));
    g_icon.free_object(object);
    // The script and execute bits, which a drawer has no box for.
    CHECK(g_dos.set_protection_bits("RAM:Box", 0x42, error));
    CHECK(g_dos.make_dir("RAM:Trashcan", error));
    const u32 trashcan = g_icon.default_object(kWBGarbage);
    CHECK(trashcan != 0);
    CHECK(g_icon.save_object("RAM:Trashcan", trashcan, error));
    g_icon.free_object(trashcan);
    const TwoWindows w = open_tools_and_ram(r);
    const u32 box = r.find_icon_in(w.ram, "Box");
    CHECK(box != Workbench::kNoIcon);

    // A drawer has no sizes or stack and no Script or Executable box, but
    // a date, the other check boxes in their rows, a comment and tool types.
    Workbench::InfoRequest request{};
    CHECK(r.workbench.open_info(w.ram, box, request));
    CHECK(info_value(r, request, Workbench::kInfoName) == "Box (Drawer)");
    CHECK_EQ(info_gadget_at(r, request, Workbench::kInfoBlocks), 0u);
    CHECK_EQ(info_gadget_at(r, request, Workbench::kInfoBytes), 0u);
    CHECK(!info_value(r, request, Workbench::kInfoDate).empty());
    CHECK(info_gadget_at(r, request, Workbench::kInfoComment) != 0u);
    CHECK_EQ(info_gadget_at(r, request, Workbench::kInfoScript), 0u);
    CHECK_EQ(info_gadget_at(r, request, Workbench::kInfoExecutable), 0u);
    CHECK(info_gadget_at(r, request, Workbench::kInfoArchived) != 0u);
    CHECK(info_gadget_at(r, request, Workbench::kInfoReadable) != 0u);
    CHECK(info_gadget_at(r, request, Workbench::kInfoWritable) != 0u);
    CHECK(info_gadget_at(r, request, Workbench::kInfoDeletable) != 0u);
    CHECK_EQ(info_gadget_at(r, request, Workbench::kInfoStack), 0u);
    CHECK_EQ(info_gadget_at(r, request, Workbench::kInfoDefaultTool), 0u);
    CHECK(info_gadget_at(r, request, Workbench::kInfoToolTypes) != 0u);
    const i32 pitch = gadget_box(r, info_gadget(r, request, Workbench::kInfoReadable)).top -
                      gadget_box(r, info_gadget(r, request, Workbench::kInfoArchived)).top;
    CHECK_EQ(gadget_box(r, info_gadget(r, request, Workbench::kInfoDeletable)).top,
             gadget_box(r, info_gadget(r, request, Workbench::kInfoWritable)).top + 2 * pitch);

    // A box that changes leaves the bits without one as they were.
    click_info(r, request, Workbench::kInfoArchived);
    click_info(r, request, Workbench::kInfoSave);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Accepted);
    CHECK(r.workbench.save_info(request));
    CHECK_EQ(g_dos.file_info("RAM:Box").protection, 0x52u);
    r.workbench.close_dialog(request);

    // A Trashcan shows what a drawer does, under its own type.
    CHECK(r.workbench.open_info(w.ram, r.find_icon_in(w.ram, "Trashcan"), request));
    CHECK(info_value(r, request, Workbench::kInfoName) == "Trashcan (Trashcan)");
    CHECK_EQ(info_gadget_at(r, request, Workbench::kInfoBlocks), 0u);
    CHECK_EQ(info_gadget_at(r, request, Workbench::kInfoStack), 0u);
    CHECK_EQ(info_gadget_at(r, request, Workbench::kInfoScript), 0u);
    CHECK_EQ(info_gadget_at(r, request, Workbench::kInfoExecutable), 0u);
    CHECK(info_gadget_at(r, request, Workbench::kInfoDeletable) != 0u);
    CHECK(info_gadget_at(r, request, Workbench::kInfoComment) != 0u);
    CHECK_EQ(info_gadget_at(r, request, Workbench::kInfoDefaultTool), 0u);
    CHECK(info_gadget_at(r, request, Workbench::kInfoToolTypes) != 0u);
    r.workbench.close_dialog(request);
}

void information_shows_an_icon_without_an_object() {
    Rig r;
    u32 error = 0;
    const u32 object = g_icon.default_object(kWBTool);
    CHECK(object != 0);
    CHECK(g_icon.save_object("RAM:Lonely", object, error));
    g_icon.free_object(object);
    const TwoWindows w = open_tools_and_ram(r);
    r.rescan("Ram Disk:");
    const u32 lonely = r.find_icon_in(w.ram, "Lonely");
    CHECK(lonely != Workbench::kNoIcon);

    // Only the .info is there: the window is a tool's, with no sizes or
    // date to show and its check boxes and comment ghosted, and Save has
    // nothing to write.
    Workbench::InfoRequest request{};
    CHECK(r.workbench.open_info(w.ram, lonely, request));
    CHECK(!request.has_object);
    CHECK(info_value(r, request, Workbench::kInfoName) == "Lonely (Tool)");
    CHECK(info_value(r, request, Workbench::kInfoBlocks).empty());
    CHECK(info_value(r, request, Workbench::kInfoBytes).empty());
    CHECK(info_value(r, request, Workbench::kInfoDate).empty());
    CHECK(info_disabled(r, request, Workbench::kInfoComment));
    for (const u16 id : {Workbench::kInfoScript, Workbench::kInfoArchived,
                         Workbench::kInfoReadable, Workbench::kInfoWritable,
                         Workbench::kInfoExecutable, Workbench::kInfoDeletable}) {
        CHECK(info_disabled(r, request, id));
        CHECK(!info_checked(r, request, id));
        click_info(r, request, id);
        CHECK(!info_checked(r, request, id));
    }
    CHECK(!info_disabled(r, request, Workbench::kInfoStack));
    click_info(r, request, Workbench::kInfoSave);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Accepted);
    CHECK(r.workbench.save_info(request));
    CHECK(!r.exists("RAM:Lonely"));
    r.workbench.close_dialog(request);

    // A disk's icon in a drawer and an icon that is not there are nothing
    // to show.
    CHECK(!r.workbench.open_info(w.tools, r.find_icon_in(w.tools, "Fake"), request));
    CHECK(logged("workbench: cannot show Fake: Error 212"));
    CHECK(!r.workbench.open_info(w.ram, Workbench::kNoIcon, request));
    CHECK(logged("workbench: cannot show ?: Error 212"));
}

void the_information_window_shows_a_tool_and_a_project() {
    Rig r;
    put_ram_typed("Typed", {"ONE=1", "TWO=2", "THREE=3"});
    const TwoWindows w = open_tools_and_ram(r);

    // The tool has no file: its icon fields still show.
    const u32 tool = r.find_icon_in(w.tools, "Tool");
    Workbench::InfoRequest request{};
    CHECK(r.workbench.open_info(w.tools, tool, request));
    CHECK(!request.has_object);
    CHECK(info_value(r, request, Workbench::kInfoName) == "Tool (Tool)");
    CHECK_EQ(info_stack(r, request), 4096);
    CHECK_EQ(info_gadget_at(r, request, Workbench::kInfoDefaultTool), 0u);
    CHECK(info_gadget_at(r, request, Workbench::kInfoToolTypes) != 0u);
    CHECK_EQ(request.row_count, 0u);
    const i32 tool_height = static_cast<i16>(r.get16(request.window + ndk::wd_Height));
    r.workbench.close_dialog(request);

    // The project shows its default tool, stack and tool types, and is a
    // row taller for the default tool.
    const u32 typed = r.find_icon_in(w.ram, "Typed");
    CHECK(r.workbench.open_info(w.ram, typed, request));
    CHECK(request.has_object);
    CHECK(info_value(r, request, Workbench::kInfoName) == "Typed (Project)");
    CHECK(info_default_tool(r, request) == "OldTool");
    CHECK_EQ(info_stack(r, request), 4096);
    CHECK_EQ(request.row_count, 3u);
    CHECK(info_row(r, request, 0) == "ONE=1");
    CHECK(info_row(r, request, 1) == "TWO=2");
    CHECK(info_row(r, request, 2) == "THREE=3");
    CHECK(static_cast<i16>(r.get16(request.window + ndk::wd_Height)) > tool_height);
    r.workbench.close_dialog(request);
}

void tool_types_are_picked_edited_added_and_deleted() {
    Rig r;
    put_ram_typed("Typed", {"ONE=1", "TWO=2", "THREE=3"});
    const TwoWindows w = open_tools_and_ram(r);
    u32 typed = r.find_icon_in(w.ram, "Typed");
    Workbench::InfoRequest request{};
    CHECK(r.workbench.open_info(w.ram, typed, request));

    // With no row selected, Del and the string are ghosted and do nothing;
    // New is not.
    CHECK(info_disabled(r, request, Workbench::kInfoDel));
    CHECK(info_disabled(r, request, Workbench::kInfoTool));
    CHECK(!info_disabled(r, request, Workbench::kInfoNew));
    click_info(r, request, Workbench::kInfoDel);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Waiting);
    CHECK_EQ(request.row_count, 3u);
    click_info(r, request, Workbench::kInfoTool);
    g_intuition.string_key('Z');
    g_intuition.string_key('\r');
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Waiting);
    CHECK_EQ(request.row_count, 3u);
    CHECK(info_row(r, request, 0) == "ONE=1");
    CHECK(info_tool_editor(r, request).empty());

    // A picked row's text is put in the string gadget, which works on it
    // with Del from then on.
    click_info_row(r, request, 1);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Waiting);
    CHECK_EQ(request.selected, 1u);
    CHECK(info_tool_editor(r, request) == "TWO=2");
    CHECK(!info_disabled(r, request, Workbench::kInfoDel));
    CHECK(!info_disabled(r, request, Workbench::kInfoTool));

    // Return in it replaces the row.
    type_info_text("X");
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Waiting);
    CHECK(info_row(r, request, 1) == "TWO=2X");

    // New adds an empty row at the end, selected and being edited.
    click_info(r, request, Workbench::kInfoNew);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Waiting);
    CHECK_EQ(request.row_count, 4u);
    CHECK_EQ(request.selected, 3u);
    CHECK(info_tool_editor(r, request).empty());
    type_info_text("FOUR=4");
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Waiting);
    CHECK(info_row(r, request, 3) == "FOUR=4");

    // Del removes the selected row and selects the one now in its place.
    click_info(r, request, Workbench::kInfoDel);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Waiting);
    CHECK_EQ(request.row_count, 3u);
    CHECK_EQ(request.selected, 2u);
    CHECK(info_tool_editor(r, request) == "THREE=3");

    click_info(r, request, Workbench::kInfoSave);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Accepted);
    CHECK(r.workbench.save_info(request));
    r.workbench.close_dialog(request);
    const u32 object = load_ram_object("Typed");
    CHECK(object_tool_types(r, object) ==
          (std::vector<std::string>{"ONE=1", "TWO=2X", "THREE=3"}));
    g_icon.free_object(object);

    // With the last row deleted there is none to work on: both are
    // ghosted again, until New adds one.
    typed = r.find_icon_in(w.ram, "Typed");
    CHECK(r.workbench.open_info(w.ram, typed, request));
    click_info_row(r, request, 0);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Waiting);
    for (u32 left = 3; left > 0; --left) {
        CHECK(!info_disabled(r, request, Workbench::kInfoDel));
        click_info(r, request, Workbench::kInfoDel);
        CHECK(r.workbench.info_input(request) == Workbench::Reply::Waiting);
        CHECK_EQ(request.row_count, left - 1);
    }
    CHECK_EQ(request.selected, Workbench::kNoToolType);
    CHECK(info_disabled(r, request, Workbench::kInfoDel));
    CHECK(info_disabled(r, request, Workbench::kInfoTool));
    CHECK(info_tool_editor(r, request).empty());
    click_info(r, request, Workbench::kInfoNew);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Waiting);
    CHECK(!info_disabled(r, request, Workbench::kInfoDel));
    CHECK(!info_disabled(r, request, Workbench::kInfoTool));
    r.workbench.close_dialog(request);

    // New and Del keep no memory either.
    CHECK(r.workbench.open_info(w.ram, typed, request));
    r.workbench.close_dialog(request);
    r.workbench.pump();
    const u32 before = r.free_bytes();
    CHECK(r.workbench.open_info(w.ram, typed, request));
    click_info(r, request, Workbench::kInfoNew);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Waiting);
    click_info(r, request, Workbench::kInfoDel);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Waiting);
    r.workbench.close_dialog(request);
    r.workbench.pump();
    CHECK_EQ(r.free_bytes(), before);
}

void a_long_tool_type_and_a_typed_one_survive_a_save() {
    Rig r;
    const std::string long_type(200, 'L');
    put_ram_typed("Typed", {long_type, "TWO=2"});
    const TwoWindows w = open_tools_and_ram(r);
    Workbench::InfoRequest request{};
    CHECK(r.workbench.open_info(w.ram, r.find_icon_in(w.ram, "Typed"), request));
    // A new row typed into and saved without Return, past a long one that
    // was only looked at.
    click_info_row(r, request, 0);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Waiting);
    click_info(r, request, Workbench::kInfoNew);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Waiting);
    for (const char c : std::string("TYPED")) {
        g_intuition.string_key(static_cast<u8>(c));
    }
    click_info(r, request, Workbench::kInfoSave);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Accepted);
    CHECK(r.workbench.save_info(request));
    r.workbench.close_dialog(request);
    u32 object = load_ram_object("Typed");
    CHECK(object_tool_types(r, object) ==
          std::vector<std::string>({long_type, "TWO=2", "TYPED"}));
    g_icon.free_object(object);

    // A new row left empty is not saved.
    CHECK(r.workbench.open_info(w.ram, r.find_icon_in(w.ram, "Typed"), request));
    click_info(r, request, Workbench::kInfoNew);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Waiting);
    click_info(r, request, Workbench::kInfoSave);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Accepted);
    CHECK(r.workbench.save_info(request));
    r.workbench.close_dialog(request);
    object = load_ram_object("Typed");
    CHECK_EQ(object_tool_types(r, object).size(), 3u);
    g_icon.free_object(object);
}

void tool_types_past_the_cap_survive_a_save() {
    Rig r;
    std::vector<std::string> types;
    for (u32 i = 0; i < Workbench::kMaxToolTypes + 2; ++i) {
        types.push_back("TYPE" + std::to_string(i));
    }
    put_ram_typed("Many", types);
    const TwoWindows w = open_tools_and_ram(r);
    const u32 many = r.find_icon_in(w.ram, "Many");
    Workbench::InfoRequest request{};
    CHECK(r.workbench.open_info(w.ram, many, request));
    CHECK_EQ(request.row_count, Workbench::kMaxToolTypes);
    click_info_row(r, request, 0);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Waiting);
    type_info_text("X");
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Waiting);
    click_info(r, request, Workbench::kInfoSave);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Accepted);
    CHECK(r.workbench.save_info(request));
    r.workbench.close_dialog(request);
    const u32 object = load_ram_object("Many");
    const std::vector<std::string> saved = object_tool_types(r, object);
    CHECK_EQ(saved.size(), Workbench::kMaxToolTypes + 2);
    CHECK(saved[0] == "TYPE0X");
    CHECK(saved[Workbench::kMaxToolTypes] == "TYPE64");
    CHECK(saved[Workbench::kMaxToolTypes + 1] == "TYPE65");
    g_icon.free_object(object);
}

void information_saves_the_icon_fields() {
    Rig r;
    put_ram_typed("Typed", {"ONE=1", "TWO=2"});
    const TwoWindows w = open_tools_and_ram(r);
    Workbench::InfoRequest request{};
    u32 typed = r.find_icon_in(w.ram, "Typed");

    // Stack: 4096 to 8192.
    CHECK(r.workbench.open_info(w.ram, typed, request));
    set_info_integer(r, request, Workbench::kInfoStack, 8192);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Waiting);
    click_info(r, request, Workbench::kInfoSave);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Accepted);
    CHECK(r.workbench.save_info(request));
    r.workbench.close_dialog(request);
    u32 object = load_ram_object("Typed");
    CHECK_EQ(r.get32(object + do_StackSize), 8192u);
    g_icon.free_object(object);

    // Default tool: OldTool to NewTool.
    typed = r.find_icon_in(w.ram, "Typed");
    CHECK(r.workbench.open_info(w.ram, typed, request));
    click_info(r, request, Workbench::kInfoDefaultTool);
    type_info_text("NewTool", true);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Waiting);
    click_info(r, request, Workbench::kInfoSave);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Accepted);
    CHECK(r.workbench.save_info(request));
    r.workbench.close_dialog(request);
    object = load_ram_object("Typed");
    CHECK(object_default_tool(r, object) == "NewTool");
    CHECK_EQ(r.get32(object + do_StackSize), 8192u);
    g_icon.free_object(object);

    // Tool types: the first row gains Z.
    typed = r.find_icon_in(w.ram, "Typed");
    CHECK(r.workbench.open_info(w.ram, typed, request));
    click_info_row(r, request, 0);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Waiting);
    type_info_text("Z");
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Waiting);
    click_info(r, request, Workbench::kInfoSave);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Accepted);
    CHECK(r.workbench.save_info(request));
    r.workbench.close_dialog(request);
    object = load_ram_object("Typed");
    CHECK(object_tool_types(r, object) == (std::vector<std::string>{"ONE=1Z", "TWO=2"}));
    CHECK(object_default_tool(r, object) == "NewTool");
    g_icon.free_object(object);
}

void information_cancels_the_icon_fields() {
    Rig r;
    put_ram_typed("Typed", {"ONE=1"});
    const TwoWindows w = open_tools_and_ram(r);
    const u32 typed = r.find_icon_in(w.ram, "Typed");
    Workbench::InfoRequest request{};
    CHECK(r.workbench.open_info(w.ram, typed, request));
    set_info_integer(r, request, Workbench::kInfoStack, 8192);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Waiting);
    click_info(r, request, Workbench::kInfoDefaultTool);
    type_info_text("Changed", true);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Waiting);
    click_info_row(r, request, 0);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Waiting);
    type_info_text("ONE=2");
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Waiting);
    click_info(r, request, Workbench::kInfoCancel);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Cancelled);
    r.workbench.close_dialog(request);
    const u32 object = load_ram_object("Typed");
    CHECK_EQ(r.get32(object + do_StackSize), 4096u);
    CHECK(object_default_tool(r, object) == "OldTool");
    CHECK(object_tool_types(r, object) == (std::vector<std::string>{"ONE=1"}));
    g_icon.free_object(object);
}

void an_icon_without_an_object_saves_its_icon_fields() {
    Rig r;
    put_ram_typed("Lonely", {"LONE=1"}, false);
    const TwoWindows w = open_tools_and_ram(r);
    const u32 lonely = r.find_icon_in(w.ram, "Lonely");
    CHECK(lonely != Workbench::kNoIcon);

    Workbench::InfoRequest request{};
    CHECK(r.workbench.open_info(w.ram, lonely, request));
    CHECK(!request.has_object);
    CHECK_EQ(info_stack(r, request), 4096);
    CHECK_EQ(request.row_count, 1u);
    CHECK(info_row(r, request, 0) == "LONE=1");
    set_info_integer(r, request, Workbench::kInfoStack, 2048);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Waiting);
    click_info(r, request, Workbench::kInfoSave);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Accepted);
    CHECK(r.workbench.save_info(request));
    r.workbench.close_dialog(request);
    CHECK(!r.exists("RAM:Lonely"));
    const u32 object = load_ram_object("Lonely");
    CHECK_EQ(r.get32(object + do_StackSize), 2048u);
    CHECK(object_tool_types(r, object) == (std::vector<std::string>{"LONE=1"}));
    g_icon.free_object(object);
}

void the_information_window_shows_a_disk() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    (void)w;
    const u32 ram = r.find_icon_in(0, "Ram Disk");
    Workbench::InfoRequest request{};
    CHECK(r.workbench.open_info(0, ram, request));
    CHECK(request.has_object);
    CHECK(request.is_disk);
    CHECK(r.window_title(request.window) == "Ram Disk:");
    CHECK(info_value(r, request, Workbench::kInfoName) == "Ram Disk (Volume)");

    // Its blocks, those used and free and the size of one, each on a row,
    // the date it was made and whether it can be written.
    u32 blocks = 0;
    u32 used = 0;
    CHECK(g_dos.volume_usage("RAM:", blocks, used));
    CHECK(info_label(r, request, Workbench::kInfoBlocks) == "Blocks:");
    CHECK(info_value(r, request, Workbench::kInfoBlocks) == std::to_string(blocks));
    CHECK(info_label(r, request, Workbench::kInfoUsed) == "Used:");
    CHECK(info_value(r, request, Workbench::kInfoUsed) == std::to_string(used));
    CHECK(info_label(r, request, Workbench::kInfoFree) == "Free:");
    CHECK(info_value(r, request, Workbench::kInfoFree) == std::to_string(blocks - used));
    CHECK(info_label(r, request, Workbench::kInfoBlockSize) == "Block size:");
    CHECK(info_value(r, request, Workbench::kInfoBlockSize) == "512");
    CHECK(info_label(r, request, Workbench::kInfoDate) == "Created:");
    CHECK(!info_value(r, request, Workbench::kInfoDate).empty());
    CHECK(info_label(r, request, Workbench::kInfoStatus) == "Status:");
    CHECK(info_value(r, request, Workbench::kInfoStatus) == "Read/Write");
    const auto top_of = [&](u16 id) { return gadget_box(r, info_gadget(r, request, id)).top; };
    const i32 pitch = top_of(Workbench::kInfoUsed) - top_of(Workbench::kInfoBlocks);
    CHECK(pitch > 0);
    CHECK_EQ(top_of(Workbench::kInfoFree), top_of(Workbench::kInfoUsed) + pitch);
    CHECK_EQ(top_of(Workbench::kInfoBlockSize), top_of(Workbench::kInfoFree) + pitch);
    CHECK_EQ(top_of(Workbench::kInfoDate), top_of(Workbench::kInfoBlockSize) + pitch);
    CHECK_EQ(top_of(Workbench::kInfoStatus), top_of(Workbench::kInfoDate));

    // It has no file's lines, check boxes or comment, but a default tool
    // and tool types.
    for (const u16 id : {Workbench::kInfoBytes, Workbench::kInfoStack, Workbench::kInfoComment,
                         Workbench::kInfoScript, Workbench::kInfoArchived,
                         Workbench::kInfoReadable, Workbench::kInfoWritable,
                         Workbench::kInfoExecutable, Workbench::kInfoDeletable}) {
        CHECK_EQ(info_gadget_at(r, request, id), 0u);
    }
    CHECK(info_gadget_at(r, request, Workbench::kInfoDefaultTool) != 0u);
    CHECK(info_gadget_at(r, request, Workbench::kInfoToolTypes) != 0u);
    CHECK(request.frame_width > 100);

    // Saved unchanged it writes nothing; a tool type added gives the Ram
    // Disk a Disk.info, which its icon then shows.
    click_info(r, request, Workbench::kInfoSave);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Accepted);
    CHECK(r.workbench.save_info(request));
    CHECK(!r.exists("RAM:Disk.info"));
    r.workbench.close_dialog(request);
    CHECK(r.workbench.open_info(0, ram, request));
    click_info(r, request, Workbench::kInfoNew);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Waiting);
    type_info_text("KEEP=1");
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Waiting);
    click_info(r, request, Workbench::kInfoSave);
    CHECK(r.workbench.info_input(request) == Workbench::Reply::Accepted);
    CHECK(r.workbench.save_info(request));
    r.workbench.close_dialog(request);
    CHECK(r.exists("RAM:Disk.info"));
    const u32 object = load_ram_object("Disk");
    CHECK(object != 0);
    CHECK_EQ(r.get8(object + do_Type), kWBDisk);
    CHECK(object_tool_types(r, object) == (std::vector<std::string>{"KEEP=1"}));
    g_icon.free_object(object);
    CHECK(r.workbench.open_info(0, ram, request));
    CHECK_EQ(request.row_count, 1u);
    CHECK(info_row(r, request, 0) == "KEEP=1");
    r.workbench.close_dialog(request);

    // A disk that cannot be written says so.
    const u32 floppy = r.find_icon_in(0, "HombreTest");
    CHECK(r.workbench.open_info(0, floppy, request));
    CHECK(r.window_title(request.window) == "HombreTest:");
    CHECK(info_value(r, request, Workbench::kInfoName) == "HombreTest (Volume)");
    CHECK(info_value(r, request, Workbench::kInfoBlocks) == "1 758");
    CHECK(info_value(r, request, Workbench::kInfoBlockSize) == "488");
    CHECK(info_value(r, request, Workbench::kInfoStatus) == "Read Only");
    r.workbench.close_dialog(request);

    // Opening and closing a disk's window keeps no memory.
    r.workbench.pump();
    const u32 before = r.free_bytes();
    CHECK(r.workbench.open_info(0, ram, request));
    r.workbench.close_dialog(request);
    r.workbench.pump();
    CHECK_EQ(r.free_bytes(), before);
}

void the_information_window_fits_a_short_screen() {
    for (const u32 screen_height : {200u, 256u}) {
        Rig r(test_files(), {}, 1, 2, screen_height);
        put_ram_typed("Typed", {"ONE=1", "TWO=2", "THREE=3", "FOUR=4", "FIVE=5", "SIX=6"});
        r.workbench.open_desktop();
        r.workbench.open_icon(0, r.find_icon_in(0, "Ram Disk"));
        const u32 ram = r.find_window("Ram Disk:");
        CHECK(ram != Workbench::kNoWindow);

        // The project's window is the tallest: it stays on the screen, with
        // fewer rows of tool types on the shorter one, all its gadgets
        // inside it.
        Workbench::InfoRequest request{};
        CHECK(r.workbench.open_info(ram, r.find_icon_in(ram, "Typed"), request));
        const i32 top = static_cast<i16>(r.get16(request.window + ndk::wd_TopEdge));
        const i32 height = static_cast<i16>(r.get16(request.window + ndk::wd_Height));
        CHECK(top >= 0);
        CHECK(top + height <= static_cast<i32>(screen_height));
        CHECK(request.visible_rows >= 1u);
        if (screen_height == 200) {
            CHECK(request.visible_rows < Workbench::kInfoToolTypeRows);
        } else {
            CHECK_EQ(request.visible_rows, Workbench::kInfoToolTypeRows);
        }
        const GadgetBox save = gadget_box(r, info_gadget(r, request, Workbench::kInfoSave));
        CHECK(save.top + save.height < height);

        // The rows that do not show are scrolled to.
        click_info_row(r, request, 0);
        CHECK(r.workbench.info_input(request) == Workbench::Reply::Waiting);
        CHECK_EQ(request.selected, 0u);
        CHECK(info_tool_editor(r, request) == "ONE=1");
        r.workbench.close_dialog(request);
    }
}

// A drawer in RAM: holding a file and a drawer with a file, with its icon.
void put_ram_drawer(Rig& r, const std::string& name) {
    r.make_dir("RAM:" + name);
    r.make_dir("RAM:" + name + "/Deep");
    put_ram_project(name + "/One");
    u32 error = 0;
    const u8 byte = 'y';
    CHECK(g_dos.write_file(("RAM:" + name + "/Deep/Two").c_str(), &byte, 1, error));
    const u32 object = g_icon.default_object(kWBDrawer);
    CHECK(object != 0);
    CHECK(g_icon.save_object(("RAM:" + name).c_str(), object, error));
    g_icon.free_object(object);
}

void click_icon(Rig& r, u32 window, u32 icon) {
    const Workbench::IconEntry at = r.workbench.icon(icon);
    r.press(window, at.left + 3, at.top + 3);
    r.release(r.screen_x(window, at.left + 3), r.screen_y(window, at.top + 3));
}

// A double click opens its icon when the second press comes up, so that
// a program it starts does not find the button still held. The pointer
// moved meanwhile drags nothing.
void a_double_click_opens_when_the_button_comes_up() {
    Rig r;
    r.workbench.open_desktop();
    const u32 volume = r.find_icon("HombreTest");
    const Workbench::IconEntry at = r.workbench.icon(volume);
    click_icon(r, 0, volume);
    CHECK_EQ(r.find_window("HombreTest:"), Workbench::kNoWindow);
    r.press(0, at.left + 3, at.top + 3);
    CHECK_EQ(r.find_window("HombreTest:"), Workbench::kNoWindow);
    CHECK(!r.workbench.drag().armed);
    r.move_held(r.screen_x(0, at.left + 40), r.screen_y(0, at.top + 30));
    CHECK(!r.workbench.drag().active);
    CHECK_EQ(r.find_window("HombreTest:"), Workbench::kNoWindow);
    r.release(r.screen_x(0, at.left + 40), r.screen_y(0, at.top + 30));
    CHECK(r.find_window("HombreTest:") != Workbench::kNoWindow);
    CHECK_EQ(r.workbench.icon(volume).left, at.left);
    CHECK_EQ(r.workbench.icon(volume).top, at.top);

    // The next press is the first of a pair again and drags the icon.
    r.workbench.close_drawer(r.find_window("HombreTest:"));
    r.drag(0, at.left + 3, at.top + 3, r.screen_x(0, at.left - 57), r.screen_y(0, at.top + 3));
    CHECK_EQ(r.workbench.icon(volume).left, at.left - 60);
    CHECK_EQ(r.find_window("HombreTest:"), Workbench::kNoWindow);
}

// A click with Shift held, adding the icon to the selection.
void shift_click_icon(Rig& r, u32 window, u32 icon) {
    g_intuition.set_qualifier(1);
    click_icon(r, window, icon);
    g_intuition.set_qualifier(0);
}

// The number of the Icons menu's item.
u32 icons_pick(u32 item) { return 2 | (item << 5) | (31 << 11); }

// Takes the next message off an application's port and checks what every
// AppMessage says: whose it is, its type and the number of its arguments.
u32 take_app_message(Rig& r, u32 port, u32 type, u32 id, u32 user, u32 args) {
    const u32 message = g_exec.get_message(port);
    CHECK(message != 0);
    if (message == 0) {
        return 0;
    }
    CHECK_EQ(r.get8(message + LN_TYPE), NT_MESSAGE);
    CHECK_EQ(r.get32(message + mn_ReplyPort), r.workbench.reply_port());
    CHECK_EQ(r.get16(message + mn_Length), 0u);
    CHECK_EQ(r.get16(message + am_Type), type);
    CHECK_EQ(r.get32(message + am_UserData), user);
    CHECK_EQ(r.get32(message + am_ID), id);
    CHECK_EQ(r.get32(message + am_NumArgs), args);
    CHECK_EQ(r.get32(message + am_ArgList) != 0, args != 0);
    CHECK_EQ(r.get16(message + am_Version), 1u);
    CHECK_EQ(r.get16(message + am_Class), 0u);
    for (u32 i = 0; i < 8; ++i) {
        CHECK_EQ(r.get32(message + am_Reserved + i * 4), 0u);
    }
    return message;
}

// An AppIcon of the disk's image named name, whose messages go to port.
u32 add_app_icon(Rig& r, const std::string& name, u32 port, u32 object) {
    return r.workbench.add_app_icon(9, 0x22, r.str(kData + 0x400, name), port, 0, object, 0);
}

void opening_an_app_icon_sends_its_application_a_message() {
    Rig r;
    r.workbench.open_desktop();
    const u32 port = g_exec.create_port();
    const u32 object = g_icon.default_object(kWBDisk);
    const u32 before = r.free_bytes();
    const u32 handle = add_app_icon(r, "App", port, object);
    const u32 icon = r.find_icon("App");

    // A click only selects it; the double click sends.
    click_icon(r, 0, icon);
    CHECK_EQ(g_exec.get_message(port), 0u);
    click_icon(r, 0, icon);
    const u32 message = take_app_message(r, port, 8, 9, 0x22, 0);
    CHECK_EQ(g_exec.get_message(port), 0u);
    CHECK_EQ(r.get32(message + am_MouseX), 0u);
    CHECK_EQ(r.get32(message + am_Seconds), 0u);
    CHECK_EQ(r.get32(message + am_Micros), 0u);

    // Icons > Open does the same, and is the only item it takes.
    CHECK_EQ(icons_items_on(r), kOpenBit);
    r.workbench.menu_pick(0, icons_pick(0));
    const u32 second = take_app_message(r, port, 8, 9, 0x22, 0);
    CHECK_EQ(r.workbench.app_messages().size(), 2u);

    // The message is still good once the icon is gone, until the reply.
    CHECK(r.workbench.remove_app_icon(handle));
    CHECK_EQ(r.get32(message + am_ID), 9u);
    CHECK(g_exec.reply_message(message));
    CHECK(g_exec.reply_message(second));
    r.workbench.pump();
    CHECK(r.workbench.app_messages().empty());
    CHECK(!logged("workbench: reply to no running program"));
    CHECK(!r.workbench.app_reply(message));
    CHECK_EQ(r.free_bytes(), before);
    g_icon.free_object(object);
    g_exec.delete_port(port);
}

// The path of the drawer an AppMessage's argument locks, "" for no lock.
std::string arg_drawer(Rig& r, u32 message, u32 index) {
    const u32 lock = r.get32(r.get32(message + am_ArgList) + index * 8 + wa_Lock);
    if (lock == 0) {
        return "";
    }
    const u32 buffer = kData + 0x600;
    r.m.cpu.d[1] = lock;
    r.m.cpu.d[2] = buffer;
    r.m.cpu.d[3] = 256;
    CHECK(r.result(g_dos.dos_base(), dos_lvo::NameFromLock) != 0);
    return r.read_str(buffer);
}

std::string arg_name(Rig& r, u32 message, u32 index) {
    const u32 name = r.get32(r.get32(message + am_ArgList) + index * 8 + wa_Name);
    CHECK(name != 0);
    return r.read_str(name);
}

// A program's window of 200 by 80 at left, top of the Workbench's screen.
u32 open_app_window(Rig& r, i32 left, i32 top) {
    const u32 tags = r.tags(kData + 0xC00, {{WA_Left, static_cast<u32>(left)},
                                            {WA_Top, static_cast<u32>(top)},
                                            {WA_Width, 200},
                                            {WA_Height, 80},
                                            {WA_CustomScreen, r.screen},
                                            {TAG_DONE, 0}});
    const u32 window = g_intuition.open_window(0, tags);
    CHECK(window != 0);
    return window;
}

void icons_dropped_on_an_app_window_are_told_to_its_application() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    make_tall(r, w);
    const u32 port = g_exec.create_port();
    const u32 window = open_app_window(r, 340, 40);
    const u32 handle = r.workbench.add_app_window(7, 0x11, window, port, 0);
    // A second registration of the window hears nothing.
    const u32 again = r.workbench.add_app_window(8, 0x12, window, port, 0);
    CHECK(handle != 0 && again != 0);

    // A file and a drawer: the file by its drawer and name, the drawer by
    // itself. They come in the order they were selected and stay in place.
    const u32 proj = r.find_icon_in(w.tools, "Proj");
    const u32 sub = r.find_icon_in(w.tools, "Sub");
    const Workbench::IconEntry at = r.workbench.icon(proj);
    click_icon(r, w.tools, sub);
    shift_click_icon(r, w.tools, proj);
    const u32 before = r.free_bytes();
    g_intuition.set_clock([] { return u64{5000007}; });
    r.drag(w.tools, at.left + 3, at.top + 3, 420, 70);
    g_intuition.set_clock(nullptr);
    u32 message = take_app_message(r, port, 7, 7, 0x11, 2);
    CHECK_EQ(g_exec.get_message(port), 0u);
    CHECK_EQ(r.get16(message + am_MouseX), 80u);
    CHECK_EQ(r.get16(message + am_MouseY), 30u);
    CHECK_EQ(r.get32(message + am_Seconds), 5u);
    CHECK_EQ(r.get32(message + am_Micros), 7u);
    CHECK(arg_drawer(r, message, 0) == "HombreTest:Tools/Sub");
    CHECK(arg_name(r, message, 0) == "");
    CHECK(arg_drawer(r, message, 1) == "HombreTest:Tools");
    CHECK(arg_name(r, message, 1) == "Proj");
    CHECK_EQ(r.workbench.icon(proj).left, at.left);
    CHECK_EQ(r.workbench.icon(proj).top, at.top);
    CHECK_EQ(r.workbench.window(w.tools).clicks.selected().size(), 2u);

    // The reply gives the locks and the memory back.
    const u32 lock = r.get32(r.get32(message + am_ArgList) + wa_Lock);
    CHECK(g_exec.reply_message(message));
    r.workbench.pump();
    CHECK(r.workbench.app_messages().empty());
    CHECK(!g_dos.unlock_path(lock));
    CHECK_EQ(r.free_bytes(), before);

    // A disk is its root; the title bar takes a drop as well.
    const Workbench::IconEntry disk = r.workbench.icon(r.find_icon_in(0, "HombreTest"));
    r.drag(0, disk.left + 3, disk.top + 3, 390, 43);
    message = take_app_message(r, port, 7, 7, 0x11, 1);
    CHECK_EQ(r.get16(message + am_MouseX), 50u);
    CHECK_EQ(r.get16(message + am_MouseY), 3u);
    CHECK(arg_drawer(r, message, 0) == "HombreTest:");
    CHECK(arg_name(r, message, 0) == "");
    CHECK(g_exec.reply_message(message));

    // An AppIcon has no lock, only its label.
    const u32 object = g_icon.default_object(kWBDisk);
    const u32 app_icon = add_app_icon(r, "App", 0, object);
    const Workbench::IconEntry app = r.workbench.icon(r.find_icon("App"));
    r.drag(0, app.left + 3, app.top + 3, 420, 70);
    message = take_app_message(r, port, 7, 7, 0x11, 1);
    CHECK(arg_drawer(r, message, 0) == "");
    CHECK(arg_name(r, message, 0) == "App");
    CHECK(g_exec.reply_message(message));
    CHECK(r.workbench.remove_app_icon(app_icon));
    g_icon.free_object(object);

    // Once both registrations are gone the window takes nothing.
    CHECK(r.workbench.remove_app_window(handle));
    CHECK(r.workbench.remove_app_window(again));
    r.drag(w.tools, at.left + 3, at.top + 3, 420, 70);
    CHECK_EQ(g_exec.get_message(port), 0u);
    CHECK(logged("workbench: Proj dropped nowhere"));
    r.workbench.pump();
    CHECK(r.workbench.app_messages().empty());
    g_intuition.close_window(window);
    g_exec.delete_port(port);
}

void icons_dropped_on_an_app_icon_are_told_to_its_application() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    make_tall(r, w);
    const u32 port = g_exec.create_port();
    const u32 object = g_icon.default_object(kWBDisk);
    const u32 handle = add_app_icon(r, "App", port, object);
    const Workbench::IconEntry app = r.workbench.icon(r.find_icon("App"));
    const i32 sx = r.screen_x(0, app.left + 3);
    const i32 sy = r.screen_y(0, app.top + 3);

    // From a drawer's window.
    const u32 proj = r.find_icon_in(w.tools, "Proj");
    const Workbench::IconEntry at = r.workbench.icon(proj);
    r.drag(w.tools, at.left + 3, at.top + 3, sx, sy);
    u32 message = take_app_message(r, port, 8, 9, 0x22, 1);
    CHECK_EQ(r.get32(message + am_MouseX), 0u);
    CHECK_EQ(r.get32(message + am_Seconds), 0u);
    CHECK_EQ(r.get32(message + am_Micros), 0u);
    CHECK(arg_drawer(r, message, 0) == "HombreTest:Tools");
    CHECK(arg_name(r, message, 0) == "Proj");
    CHECK(g_exec.reply_message(message));
    CHECK_EQ(r.workbench.icon(proj).left, at.left);

    // From the window the AppIcon is in: the disk's icon does not move.
    const u32 volume = r.find_icon_in(0, "HombreTest");
    const Workbench::IconEntry disk = r.workbench.icon(volume);
    r.drag(0, disk.left + 3, disk.top + 3, sx, sy);
    message = take_app_message(r, port, 8, 9, 0x22, 1);
    CHECK(arg_drawer(r, message, 0) == "HombreTest:");
    CHECK(arg_name(r, message, 0) == "");
    CHECK(g_exec.reply_message(message));
    CHECK_EQ(r.workbench.icon(volume).left, disk.left);
    CHECK_EQ(r.workbench.icon(volume).top, disk.top);

    // The AppIcon itself is dragged to a new place and sends nothing.
    r.drag(0, app.left + 3, app.top + 3, sx - 60, sy);
    CHECK_EQ(g_exec.get_message(port), 0u);
    CHECK_EQ(r.workbench.icon(app.id).left, app.left - 60);

    r.workbench.pump();
    CHECK(r.workbench.app_messages().empty());
    CHECK(r.workbench.remove_app_icon(handle));
    g_icon.free_object(object);
    g_exec.delete_port(port);
}

void an_app_icon_takes_the_place_its_object_names() {
    Rig r;
    r.workbench.open_desktop();
    const u32 object = g_icon.default_object(kWBDisk);
    r.put32(object + do_CurrentX, 200);
    r.put32(object + do_CurrentY, 150);
    const u32 handle = add_app_icon(r, "Here", 0, object);
    const Workbench::IconEntry here = r.workbench.icon(r.find_icon("Here"));
    CHECK_EQ(here.left, static_cast<i32>(200 + kFrameLeft));
    CHECK_EQ(here.top, static_cast<i32>(150 + kFrameTop));
    CHECK(here.placed);
    CHECK(r.workbench.remove_app_icon(handle));

    // Without one it goes where the disks' icons go, below them.
    r.put32(object + do_CurrentX, kNoIconPosition);
    r.put32(object + do_CurrentY, kNoIconPosition);
    const u32 again = add_app_icon(r, "There", 0, object);
    const Workbench::IconEntry there = r.workbench.icon(r.find_icon("There"));
    const Workbench::IconEntry disk = r.workbench.icon(r.find_icon("Ram Disk"));
    CHECK(!there.placed);
    CHECK(there.top > disk.top);
    CHECK(r.workbench.remove_app_icon(again));
    g_icon.free_object(object);
}

void an_app_icon_without_a_port_sends_nothing() {
    Rig r;
    r.workbench.open_desktop();
    const u32 object = g_icon.default_object(kWBDisk);
    const u32 handle = add_app_icon(r, "App", 0, object);
    r.workbench.open_icon(0, r.find_icon("App"));
    CHECK(r.workbench.app_messages().empty());
    CHECK(r.workbench.remove_app_icon(handle));
    g_icon.free_object(object);
}

void delete_removes_a_file_or_a_drawer_and_its_icon() {
    Rig r;
    put_ram_project("Note");
    const TwoWindows w = open_tools_and_ram(r);
    put_ram_drawer(r, "Box");
    r.rescan("Ram Disk:");
    CHECK(r.workbench.delete_icon(w.ram, r.find_icon_in(w.ram, "Note")));
    CHECK(!r.exists("RAM:Note"));
    CHECK(!r.exists("RAM:Note.info"));
    CHECK_EQ(r.find_icon_in(w.ram, "Note"), Workbench::kNoIcon);

    // A drawer goes with all that is in it, and its window closes.
    r.workbench.open_icon(w.ram, r.find_icon_in(w.ram, "Box"));
    const u32 box = r.find_window("Ram Disk:Box");
    CHECK(box != Workbench::kNoWindow);
    CHECK(r.workbench.delete_icon(w.ram, r.find_icon_in(w.ram, "Box")));
    CHECK(!r.workbench.has_window(box));
    CHECK(!r.exists("RAM:Box"));
    CHECK(!r.exists("RAM:Box.info"));
    CHECK(logged("workbench: deleted Ram Disk:Box"));
}

void delete_refuses_disks_and_what_cannot_be_written() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    CHECK(!r.workbench.delete_icon(0, r.find_icon_in(0, "Ram Disk")));
    CHECK(!r.workbench.delete_icon(w.tools, r.find_icon_in(w.tools, "Tool")));
    CHECK(logged("workbench: cannot delete Tool: Disk is write-protected"));
    CHECK(r.find_icon_in(w.tools, "Tool") != Workbench::kNoIcon);
}

void the_delete_item_asks_before_it_deletes() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    put_ram_drawer(r, "Box");
    r.rescan("Ram Disk:");
    struct Asked {
        bool answer = false;
        std::string text;
    } asked;
    r.workbench.set_answer(
        [](void* ctx, const char*, const char* body, char*, u32) {
            Asked& a = *static_cast<Asked*>(ctx);
            a.text = body;
            return a.answer;
        },
        &asked);
    click_icon(r, w.ram, r.find_icon_in(w.ram, "Box"));
    r.workbench.menu_pick(w.ram, icons_pick(8));
    CHECK(asked.text.find("OK to delete Box") != std::string::npos);
    // One, One.info, Deep and Two.
    CHECK(asked.text.find("and the 4 objects in it?") != std::string::npos);
    CHECK(r.exists("RAM:Box/Deep/Two"));
    asked.answer = true;
    r.workbench.menu_pick(w.ram, icons_pick(8));
    CHECK(!r.exists("RAM:Box"));
}

void rename_gives_the_file_and_its_icon_the_new_name() {
    Rig r;
    put_ram_project("Note");
    put_ram_project("Other");
    const TwoWindows w = open_tools_and_ram(r);
    CHECK(r.workbench.rename_icon(w.ram, r.find_icon_in(w.ram, "Note"), "Memo"));
    CHECK(r.exists("RAM:Memo"));
    CHECK(r.exists("RAM:Memo.info"));
    CHECK(!r.exists("RAM:Note"));
    CHECK(!r.exists("RAM:Note.info"));
    const u32 memo = r.find_icon_in(w.ram, "Memo");
    CHECK(memo != Workbench::kNoIcon);

    // A name that is taken or no name leaves things as they were.
    CHECK(!r.workbench.rename_icon(w.ram, memo, "Other"));
    CHECK(logged("workbench: cannot rename Memo: Object already exists"));
    CHECK(!r.workbench.rename_icon(w.ram, r.find_icon_in(w.ram, "Memo"), ""));
    CHECK(!r.workbench.rename_icon(w.ram, r.find_icon_in(w.ram, "Memo"), "a/b"));
    CHECK(!r.workbench.rename_icon(w.ram, r.find_icon_in(w.ram, "Memo"),
                                   std::string(31, 'n').c_str()));
    CHECK(r.exists("RAM:Memo"));
    CHECK(!r.workbench.rename_icon(0, r.find_icon_in(0, "Ram Disk"), "Disk"));
}

void a_rename_that_loses_the_icon_name_is_undone() {
    Rig r;
    put_ram_project("Note");
    u32 error = 0;
    const u8 byte = 'z';
    CHECK(g_dos.write_file("RAM:Taken.info", &byte, 1, error));
    const TwoWindows w = open_tools_and_ram(r);
    CHECK(!r.workbench.rename_icon(w.ram, r.find_icon_in(w.ram, "Note"), "Taken"));
    CHECK(r.exists("RAM:Note"));
    CHECK(r.exists("RAM:Note.info"));
    CHECK(!r.exists("RAM:Taken"));
}

void the_rename_item_asks_for_the_name() {
    Rig r;
    put_ram_project("Note");
    const TwoWindows w = open_tools_and_ram(r);
    r.workbench.set_answer(
        [](void*, const char*, const char*, char* text, u32 size) {
            CHECK(std::string(text) == "Note");
            CHECK(size > 4);
            __builtin_memcpy(text, "Memo", 5);
            return true;
        },
        nullptr);
    click_icon(r, w.ram, r.find_icon_in(w.ram, "Note"));
    r.workbench.menu_pick(w.ram, icons_pick(2));
    CHECK(r.exists("RAM:Memo"));
}

void new_drawer_makes_a_drawer_with_its_icon() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    CHECK(r.workbench.new_drawer(w.ram, "Box"));
    CHECK(r.exists("RAM:Box"));
    CHECK(r.exists("RAM:Box.info"));
    const u32 box = r.find_icon_in(w.ram, "Box");
    CHECK(box != Workbench::kNoIcon);
    CHECK_EQ(r.workbench.icon(box).type, kWBDrawer);

    CHECK(!r.workbench.new_drawer(w.ram, "Box"));
    CHECK(!r.workbench.new_drawer(w.ram, "a:b"));
    CHECK(!r.workbench.new_drawer(0, "Root"));
    CHECK(!r.workbench.new_drawer(w.tools, "NotHere"));
    CHECK(logged("workbench: cannot make NotHere: Disk is write-protected"));
}

void the_new_drawer_item_suggests_a_free_name() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    r.workbench.set_answer([](void*, const char*, const char*, char*, u32) { return true; },
                           nullptr);
    // Window > New Drawer, twice with the suggested name.
    r.workbench.menu_pick(w.ram, 1 | (0 << 5) | (31 << 11));
    r.workbench.menu_pick(w.ram, 1 | (0 << 5) | (31 << 11));
    CHECK(r.exists("RAM:Unnamed1"));
    CHECK(r.exists("RAM:Unnamed2"));
}

void copy_duplicates_a_file_or_a_drawer_under_a_new_name() {
    Rig r;
    put_ram_project("Note");
    const TwoWindows w = open_tools_and_ram(r);
    put_ram_drawer(r, "Box");
    r.rescan("Ram Disk:");
    const u32 note = r.find_icon_in(w.ram, "Note");
    CHECK(r.workbench.copy_icon(w.ram, note));
    CHECK(r.exists("RAM:copy_of_Note"));
    CHECK(r.exists("RAM:copy_of_Note.info"));
    CHECK(r.saved_place("RAM:copy_of_Note") ==
          std::make_pair(kNoIconPosition, kNoIconPosition));
    CHECK(r.find_icon_in(w.ram, "copy_of_Note") != Workbench::kNoIcon);
    CHECK(r.workbench.copy_icon(w.ram, r.find_icon_in(w.ram, "Note")));
    CHECK(r.exists("RAM:copy_2_of_Note"));

    // A drawer with all that is in it, picked from the menu.
    click_icon(r, w.ram, r.find_icon_in(w.ram, "Box"));
    r.workbench.menu_pick(w.ram, icons_pick(1));
    CHECK(r.exists("RAM:copy_of_Box/One.info"));
    CHECK(r.exists("RAM:copy_of_Box/Deep/Two"));
    CHECK(r.exists("RAM:copy_of_Box.info"));
    CHECK(r.exists("RAM:Box/Deep/Two"));
}

void copy_keeps_attributes_and_all_of_the_icon() {
    Rig r;
    u32 error = 0;
    const u8 byte = 'x';
    CHECK(g_dos.write_file("RAM:Run", &byte, 1, error));
    std::vector<u8> info = icon_info(kWBTool, 20, 30);
    const std::string trailer = "FORMtrailer";
    info.insert(info.end(), trailer.begin(), trailer.end());
    CHECK(g_dos.write_file("RAM:Run.info", info.data(), static_cast<u32>(info.size()), error));
    CHECK(g_dos.set_file_comment("RAM:Run", "kept", error));
    CHECK(g_dos.set_protection_bits("RAM:Run", 0x41, error));
    const TwoWindows w = open_tools_and_ram(r);
    CHECK(r.workbench.copy_icon(w.ram, r.find_icon_in(w.ram, "Run")));
    const Dos::FileInfo copy = g_dos.file_info("RAM:copy_of_Run");
    CHECK_EQ(copy.protection, 0x41u);
    CHECK(std::string(copy.comment) == "kept");
    CHECK_EQ(g_dos.examine("RAM:copy_of_Run.info").size, static_cast<u32>(info.size()));
    CHECK(r.saved_place("RAM:copy_of_Run") ==
          std::make_pair(kNoIconPosition, kNoIconPosition));
}

void copy_refuses_disks_and_keeps_names_short() {
    Rig r;
    const std::string long_name(25, 'n');
    put_ram_project(long_name);
    const TwoWindows w = open_tools_and_ram(r);
    CHECK(r.workbench.copy_icon(w.ram, r.find_icon_in(w.ram, long_name)));
    CHECK(r.exists("RAM:copy_of_" + std::string(17, 'n') + ".info"));
    CHECK(!r.workbench.copy_icon(0, r.find_icon_in(0, "Ram Disk")));
    CHECK(!r.workbench.copy_icon(w.tools, r.find_icon_in(w.tools, "Tool")));
    CHECK(logged("workbench: cannot copy Tool: Disk is write-protected"));
}

void the_copy_item_copies_every_selected_icon() {
    Rig r;
    put_ram_project("Note");
    put_ram_project("Other");
    const TwoWindows w = open_tools_and_ram(r);
    click_icon(r, w.ram, r.find_icon_in(w.ram, "Note"));
    shift_click_icon(r, w.ram, r.find_icon_in(w.ram, "Other"));
    CHECK_EQ(r.workbench.window(w.ram).clicks.selected().size(), 2u);
    r.workbench.menu_pick(w.ram, icons_pick(1));
    CHECK(r.exists("RAM:copy_of_Note"));
    CHECK(r.exists("RAM:copy_of_Other"));
    CHECK(r.find_icon_in(w.ram, "copy_of_Note") != Workbench::kNoIcon);
    CHECK(r.find_icon_in(w.ram, "copy_of_Other") != Workbench::kNoIcon);
}

void the_delete_item_asks_once_for_several_icons() {
    Rig r;
    put_ram_project("Note");
    put_ram_drawer(r, "Box");
    put_ram_project("Memo");
    put_ram_project("Other");
    const TwoWindows w = open_tools_and_ram(r);
    struct Asked {
        u32 calls = 0;
        std::string text;
        bool answer = false;
    } asked;
    r.workbench.set_answer(
        [](void* ctx, const char*, const char* body, char*, u32) {
            Asked& a = *static_cast<Asked*>(ctx);
            ++a.calls;
            a.text = body;
            return a.answer;
        },
        &asked);
    click_icon(r, w.ram, r.find_icon_in(w.ram, "Note"));
    shift_click_icon(r, w.ram, r.find_icon_in(w.ram, "Box"));

    r.workbench.menu_pick(w.ram, icons_pick(8));
    CHECK_EQ(asked.calls, 1u);
    CHECK(asked.text == "Warning: you cannot get back\nwhat you delete!\n"
                        "OK to delete 1 file and 1 drawer\nand the 4 objects in them?");
    CHECK(r.exists("RAM:Note"));
    CHECK(r.exists("RAM:Box"));

    asked.answer = true;
    r.workbench.menu_pick(w.ram, icons_pick(8));
    CHECK_EQ(asked.calls, 2u);
    CHECK(!r.exists("RAM:Note"));
    CHECK(!r.exists("RAM:Box"));
    CHECK_EQ(r.find_icon_in(w.ram, "Note"), Workbench::kNoIcon);
    CHECK_EQ(r.find_icon_in(w.ram, "Box"), Workbench::kNoIcon);

    asked.answer = false;
    click_icon(r, w.ram, r.find_icon_in(w.ram, "Memo"));
    shift_click_icon(r, w.ram, r.find_icon_in(w.ram, "Other"));
    r.workbench.menu_pick(w.ram, icons_pick(8));
    CHECK(asked.text == "Warning: you cannot get back\nwhat you delete!\nOK to delete 2 files?");
}

void the_rename_item_renames_every_selected_icon() {
    Rig r;
    put_ram_project("Note");
    put_ram_project("Other");
    const TwoWindows w = open_tools_and_ram(r);
    std::vector<std::string> asked;
    r.workbench.set_answer(
        [](void* ctx, const char*, const char*, char* text, u32 size) {
            auto& names = *static_cast<std::vector<std::string>*>(ctx);
            names.push_back(text);
            const char* name = names.size() == 1u ? "Memo" : "Later";
            const usize length = std::strlen(name) + 1;
            CHECK(length <= size);
            __builtin_memcpy(text, name, length);
            return true;
        },
        &asked);
    click_icon(r, w.ram, r.find_icon_in(w.ram, "Note"));
    shift_click_icon(r, w.ram, r.find_icon_in(w.ram, "Other"));
    r.workbench.menu_pick(w.ram, icons_pick(2));
    CHECK(asked == std::vector<std::string>({"Note", "Other"}));
    CHECK(r.exists("RAM:Memo"));
    CHECK(r.exists("RAM:Later"));
    CHECK(!r.exists("RAM:Note"));
    CHECK(!r.exists("RAM:Other"));
}

void the_snapshot_item_snapshots_every_selected_icon() {
    Rig r;
    put_ram_project("Note");
    put_ram_project("Other");
    const TwoWindows w = open_tools_and_ram(r);
    const Workbench::IconEntry note = r.workbench.icon(r.find_icon_in(w.ram, "Note"));
    const Workbench::IconEntry other = r.workbench.icon(r.find_icon_in(w.ram, "Other"));
    r.drag(w.ram, note.left + 3, note.top + 3, r.screen_x(w.ram, 43), r.screen_y(w.ram, 33));
    r.drag(w.ram, other.left + 3, other.top + 3, r.screen_x(w.ram, 143),
           r.screen_y(w.ram, 33));
    click_icon(r, w.ram, r.find_icon_in(w.ram, "Note"));
    shift_click_icon(r, w.ram, r.find_icon_in(w.ram, "Other"));
    r.workbench.menu_pick(w.ram, icons_pick(4));
    CHECK(r.saved_place("RAM:Note") == std::make_pair(40u, 30u));
    CHECK(r.saved_place("RAM:Other") == std::make_pair(140u, 30u));
}

constexpr u32 kFileBits = kOpenBit | kCopyBit | kRenameBit | kInfoBit | kSnapshotBit |
                          kUnsnapshotBit | kLeaveOutBit | kDeleteBit;

void the_icons_menu_follows_the_selection() {
    Rig r;
    put_ram_project("Note");
    put_ram_project("Other");
    const TwoWindows w = open_tools_and_ram(r);
    CHECK_EQ(g_intuition.active_window(), r.workbench.window(w.ram).window);
    CHECK_EQ(icons_items_on(r), 0u);
    click_icon(r, w.ram, r.find_icon_in(w.ram, "Note"));
    CHECK_EQ(icons_items_on(r), kFileBits);
    shift_click_icon(r, w.ram, r.find_icon_in(w.ram, "Other"));
    CHECK_EQ(icons_items_on(r), kFileBits);
    r.click(w.ram, 200, 20);
    CHECK(r.workbench.window(w.ram).clicks.selected().empty());
    CHECK_EQ(icons_items_on(r), 0u);

    // A box over Free and Tool.
    r.press(w.tools, 150, 60);
    r.move_held(r.screen_x(w.tools, 5), r.screen_y(w.tools, 5));
    r.release(r.screen_x(w.tools, 5), r.screen_y(w.tools, 5));
    CHECK_EQ(r.workbench.window(w.tools).clicks.selected().size(), 2u);
    CHECK_EQ(icons_items_on(r), kFileBits);
    r.click(w.tools, 150, 60);
    CHECK_EQ(icons_items_on(r), 0u);
}

void execute_command_hands_the_line_to_a_shell() {
    Rig r;
    r.workbench.open_desktop();
    // With no shell to run it in, the command is refused.
    CHECK(!r.workbench.execute_command("Dir"));
    std::vector<std::string> ran;
    r.workbench.set_run_command(
        [](void* ctx, const char* command) {
            static_cast<std::vector<std::string>*>(ctx)->push_back(command);
            return true;
        },
        &ran);
    CHECK(!r.workbench.execute_command(""));
    std::vector<std::string> offered;
    r.workbench.set_answer(
        [](void* ctx, const char*, const char*, char* text, u32 size) {
            static_cast<std::vector<std::string>*>(ctx)->push_back(text);
            CHECK(size > 16);
            __builtin_memcpy(text, "List RAM:", 10);
            return true;
        },
        &offered);
    // Workbench > Execute Command, twice: the last line is offered again.
    r.workbench.menu_pick(0, 0 | (1 << 5) | (31 << 11));
    r.workbench.menu_pick(0, 0 | (1 << 5) | (31 << 11));
    CHECK(ran == std::vector<std::string>({"List RAM:", "List RAM:"}));
    CHECK(offered == std::vector<std::string>({"", "List RAM:"}));
}

void an_icon_without_a_place_keeps_clear_of_the_others() {
    Rig r;
    put_ram_project("Loose");
    const TwoWindows w = open_tools_and_ram(r);
    const Workbench::IconEntry first = r.workbench.icon(r.find_icon_in(w.ram, "Loose"));

    // An icon snapshot where the grid would put the other one.
    put_ram_project("Fixed");
    r.rescan("Ram Disk:");
    const u32 fixed = r.find_icon_in(w.ram, "Fixed");
    const Workbench::IconEntry at = r.workbench.icon(fixed);
    r.drag(w.ram, at.left + 3, at.top + 3, r.screen_x(w.ram, first.left + 3),
           r.screen_y(w.ram, first.top + 3));
    CHECK(r.workbench.snapshot_icon(w.ram, fixed));
    r.rescan("Ram Disk:");

    const Workbench::IconEntry kept = r.workbench.icon(r.find_icon_in(w.ram, "Fixed"));
    const Workbench::IconEntry loose = r.workbench.icon(r.find_icon_in(w.ram, "Loose"));
    CHECK_EQ(kept.left, first.left);
    CHECK_EQ(kept.top, first.top);
    CHECK(loose.left >= kept.left + kept.width || loose.top >= kept.top + kept.height);
}

std::string ram_text(const std::string& path) {
    u8 data[256]{};
    u32 got = 0;
    u32 error = 0;
    if (!g_dos.read_file(path.c_str(), data, sizeof data, got, error)) {
        return "";
    }
    return std::string(reinterpret_cast<char*>(data), got);
}

void leave_out_keeps_an_icon_on_the_root_window() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    put_ram_drawer(r, "Box");
    put_ram_project("Note");
    r.rescan("Ram Disk:");
    CHECK(r.workbench.leave_out(w.ram, r.find_icon_in(w.ram, "Note")));
    CHECK(ram_text("RAM:.backdrop") == ":Note\n");
    const u32 out = r.find_icon_in(0, "Note");
    CHECK(out != Workbench::kNoIcon);
    CHECK(r.find_icon_in(w.ram, "Note") != Workbench::kNoIcon);
    // Once is enough.
    CHECK(r.workbench.leave_out(w.ram, r.find_icon_in(w.ram, "Note")));
    CHECK(ram_text("RAM:.backdrop") == ":Note\n");

    // An icon in a drawer is listed with its path from the volume.
    r.workbench.open_icon(w.ram, r.find_icon_in(w.ram, "Box"));
    const u32 box = r.find_window("Ram Disk:Box");
    CHECK(r.workbench.leave_out(box, r.find_icon_in(box, "One")));
    CHECK(ram_text("RAM:.backdrop") == ":Note\n:Box/One\n");

    // A left out icon keeps no snapshot and is no file to delete.
    CHECK(!r.workbench.snapshot_icon(0, out));
    CHECK(!r.workbench.delete_icon(0, out));
    CHECK(!r.workbench.put_away(r.find_icon_in(0, "Ram Disk")));

    CHECK(r.workbench.put_away(out));
    CHECK(ram_text("RAM:.backdrop") == ":Box/One\n");
    CHECK_EQ(r.find_icon_in(0, "Note"), Workbench::kNoIcon);
    CHECK(r.workbench.put_away(r.find_icon_in(0, "One")));
    CHECK(!r.exists("RAM:.backdrop"));
    CHECK(!r.workbench.leave_out(w.tools, r.find_icon_in(w.tools, "Tool")));
    CHECK(logged("workbench: cannot leave out Tool: Disk is write-protected"));
}

void a_left_out_icon_follows_its_file() {
    Rig r;
    r.workbench.open_desktop();
    r.make_dir("RAM:Box");
    u32 error = 0;
    const u32 object = g_icon.default_object(kWBDrawer);
    CHECK(g_icon.save_object("RAM:Box", object, error));
    g_icon.free_object(object);
    put_ram_project("Box/One");
    put_ram_project("Note");
    const TwoWindows w = open_tools_and_ram(r);
    r.workbench.open_icon(w.ram, r.find_icon_in(w.ram, "Box"));
    const u32 box = r.find_window("Ram Disk:Box");
    CHECK(r.workbench.leave_out(box, r.find_icon_in(box, "One")));
    CHECK(r.workbench.leave_out(w.ram, r.find_icon_in(w.ram, "Note")));

    // Renaming a file, or a drawer above one, renames its line and icon.
    CHECK(r.workbench.rename_icon(w.ram, r.find_icon_in(w.ram, "Note"), "Memo"));
    CHECK(r.workbench.rename_icon(w.ram, r.find_icon_in(w.ram, "Box"), "Case"));
    CHECK(ram_text("RAM:.backdrop") == ":Memo\n:Case/One\n");
    CHECK(r.find_icon_in(0, "Memo") != Workbench::kNoIcon);
    CHECK(r.find_icon_in(0, "One") != Workbench::kNoIcon);
    CHECK_EQ(r.find_icon_in(0, "Note"), Workbench::kNoIcon);

    // Deleting takes both away.
    CHECK(r.workbench.delete_icon(w.ram, r.find_icon_in(w.ram, "Case")));
    CHECK(r.workbench.delete_icon(w.ram, r.find_icon_in(w.ram, "Memo")));
    CHECK(!r.exists("RAM:.backdrop"));
    CHECK_EQ(r.find_icon_in(0, "Memo"), Workbench::kNoIcon);
    CHECK_EQ(r.find_icon_in(0, "One"), Workbench::kNoIcon);
}

void the_backdrop_file_brings_icons_back() {
    Rig r;
    u32 error = 0;
    r.make_dir("RAM:Box");
    put_ram_project("Box/One");
    put_ram_project("Note");
    const std::string list = ":Box/One\n:Gone\n:note\n";
    CHECK(g_dos.write_file("RAM:.backdrop", reinterpret_cast<const u8*>(list.data()),
                           static_cast<u32>(list.size()), error));
    r.workbench.open_desktop();
    CHECK(r.find_icon_in(0, "One") != Workbench::kNoIcon);
    CHECK(r.find_icon_in(0, "note") != Workbench::kNoIcon);
    CHECK_EQ(r.find_icon_in(0, "Gone"), Workbench::kNoIcon);
    // Put Away drops its line whatever its case; the others stay.
    click_icon(r, 0, r.find_icon_in(0, "note"));
    r.workbench.menu_pick(0, icons_pick(7));
    CHECK(ram_text("RAM:.backdrop") == ":Box/One\n:Gone\n");
}

// A Trashcan in RAM: holding a file and a drawer with a file.
void put_ram_trash(Rig& r) {
    put_ram_drawer(r, "Trashcan");
    u32 error = 0;
    const u32 object = g_icon.default_object(Workbench::kGarbage);
    CHECK(object != 0);
    CHECK(g_icon.save_object("RAM:Trashcan", object, error));
    g_icon.free_object(object);
}

void delete_and_leave_out_refuse_the_trashcan() {
    Rig r;
    put_ram_trash(r);
    const TwoWindows w = open_tools_and_ram(r);
    CHECK(!r.workbench.delete_icon(w.ram, r.find_icon_in(w.ram, "Trashcan")));
    CHECK(r.exists("RAM:Trashcan/One"));
    CHECK(r.exists("RAM:Trashcan.info"));
    CHECK(logged("workbench: cannot delete Trashcan: Error 212"));
    CHECK(!r.workbench.leave_out(w.ram, r.find_icon_in(w.ram, "Trashcan")));
    CHECK(!r.exists("RAM:.backdrop"));
    CHECK_EQ(r.find_icon_in(0, "Trashcan"), Workbench::kNoIcon);
}

void a_ghosted_icons_item_does_nothing() {
    Rig r;
    put_ram_project("Note");
    put_ram_trash(r);
    const TwoWindows w = open_tools_and_ram(r);
    u32 asked = 0;
    r.workbench.set_answer(
        [](void* ctx, const char*, const char*, char*, u32) {
            ++*static_cast<u32*>(ctx);
            return true;
        },
        &asked);
    click_icon(r, w.ram, r.find_icon_in(w.ram, "Trashcan"));
    r.workbench.menu_pick(w.ram, icons_pick(8));
    CHECK_EQ(asked, 0u);
    CHECK(std::string(r.workbench.last_message()).empty());
    CHECK(r.exists("RAM:Trashcan/One"));

    click_icon(r, w.ram, r.find_icon_in(w.ram, "Note"));
    r.workbench.menu_pick(w.ram, icons_pick(10));
    r.workbench.menu_pick(w.ram, icons_pick(7));
    CHECK_EQ(asked, 0u);
    CHECK(r.find_icon_in(w.ram, "Note") != Workbench::kNoIcon);
    CHECK(!r.exists("RAM:.backdrop"));

    r.click(w.ram, 200, 20);
    r.workbench.menu_pick(w.ram, icons_pick(1));
    CHECK(!r.exists("RAM:copy_of_Note"));

    click_icon(r, 0, r.find_icon_in(0, "HombreTest"));
    r.workbench.menu_pick(0, icons_pick(9));
    CHECK(logged("workbench: cannot find SYS:System/Format: Object not found"));
}

// Format is told of a disk by a lock on its root, or by its device's name when
// it has no volume; a lock that ended meanwhile is not taken from its next
// owner.
void format_disk_starts_the_format_tool() {
    std::vector<AdfFile> files = test_files();
    for (const AdfFile& file : test_files()) {
        if (file.path == "Tools/Tiny") {
            files.push_back({"System/Format", file.data});
        }
    }
    Rig r(files);
    r.workbench.open_desktop();
    const auto start = [&](const char* icon) {
        click_icon(r, 0, r.find_icon_in(0, icon));
        r.workbench.menu_pick(0, icons_pick(9));
        const Workbench::RunningTool* started = r.find_tool("Format");
        CHECK(started != nullptr);
        CHECK_EQ(r.get32(started->message + sm_NumArgs), 2u);
        return *started;
    };
    const Workbench::RunningTool whole = start("HombreTest");
    const u32 disk = r.get32(whole.message + sm_ArgList) + 8;
    const u32 lock = r.get32(disk + wa_Lock);
    CHECK_EQ(whole.locks.size(), 2u);
    CHECK_EQ(lock, whole.locks[1].lock);
    CHECK(lock != 0);
    CHECK(r.read_str(r.get32(disk + wa_Name)).empty());
    CHECK(g_dos.unlock_path(lock));
    CHECK_EQ(g_dos.lock_path("RAM:"), lock);
    CHECK(r.workbench.tool_reply(whole.message));
    CHECK(g_dos.unlock_path(lock));

    CHECK(g_dos.replace_disk(1, nullptr, true));
    r.workbench.refresh_volumes();
    const Workbench::RunningTool blank = start("DF1:NDOS");
    const u32 device = r.get32(blank.message + sm_ArgList) + 8;
    CHECK_EQ(r.get32(device + wa_Lock), 0u);
    CHECK(r.read_str(r.get32(device + wa_Name)) == "DF1:");
    CHECK(r.workbench.tool_reply(blank.message));
}

void icons_items_take_every_selected_icon() {
    Rig r;
    put_ram_project("Note");
    put_ram_project("Other");
    const TwoWindows w = open_tools_and_ram(r);
    const auto select_both = [&](u32 window, const char* first, const char* second) {
        click_icon(r, window, r.find_icon_in(window, first));
        shift_click_icon(r, window, r.find_icon_in(window, second));
    };

    const Workbench::IconEntry note = r.workbench.icon(r.find_icon_in(w.ram, "Note"));
    const Workbench::IconEntry other = r.workbench.icon(r.find_icon_in(w.ram, "Other"));
    r.drag(w.ram, note.left + 3, note.top + 3, r.screen_x(w.ram, 43), r.screen_y(w.ram, 33));
    r.drag(w.ram, other.left + 3, other.top + 3, r.screen_x(w.ram, 143), r.screen_y(w.ram, 33));
    select_both(w.ram, "Note", "Other");
    r.workbench.menu_pick(w.ram, icons_pick(4));
    r.workbench.menu_pick(w.ram, icons_pick(5));
    const auto nowhere = std::make_pair(kNoIconPosition, kNoIconPosition);
    CHECK(r.saved_place("RAM:Note") == nowhere);
    CHECK(r.saved_place("RAM:Other") == nowhere);

    select_both(w.ram, "Note", "Other");
    r.workbench.menu_pick(w.ram, icons_pick(6));
    CHECK(ram_text("RAM:.backdrop") == ":Note\n:Other\n");
    CHECK(r.find_icon_in(0, "Note") != Workbench::kNoIcon);
    CHECK(r.find_icon_in(0, "Other") != Workbench::kNoIcon);
    select_both(0, "Note", "Other");
    r.workbench.menu_pick(0, icons_pick(7));
    CHECK(!r.exists("RAM:.backdrop"));
    CHECK_EQ(r.find_icon_in(0, "Note"), Workbench::kNoIcon);
    CHECK_EQ(r.find_icon_in(0, "Other"), Workbench::kNoIcon);

    put_ram_drawer(r, "Box");
    put_ram_drawer(r, "Case");
    r.rescan("Ram Disk:");
    select_both(w.ram, "Box", "Case");
    r.workbench.menu_pick(w.ram, icons_pick(0));
    CHECK(r.find_window("Ram Disk:Box") != Workbench::kNoWindow);
    CHECK(r.find_window("Ram Disk:Case") != Workbench::kNoWindow);
}

void empty_trash_deletes_what_the_trashcan_holds() {
    Rig r;
    put_ram_project("Note");
    put_ram_project("Kept");
    put_ram_trash(r);
    const TwoWindows w = open_tools_and_ram(r);
    const u32 trash = r.find_icon_in(w.ram, "Trashcan");
    CHECK(!r.workbench.empty_trash(w.ram, r.find_icon_in(w.ram, "Note")));
    r.workbench.open_icon(w.ram, trash);
    const u32 inside = r.find_window("Ram Disk:Trashcan");
    CHECK(r.find_icon_in(inside, "One") != Workbench::kNoIcon);

    // A project dropped on the Trashcan moves into it.
    r.workbench.close_drawer(inside);
    const Workbench::IconEntry from = r.workbench.icon(r.find_icon_in(w.ram, "Note"));
    const Workbench::IconEntry can = r.workbench.icon(trash);
    r.drag(w.ram, from.left + 3, from.top + 3, r.screen_x(w.ram, can.left + 3),
           r.screen_y(w.ram, can.top + 3));
    CHECK(r.exists("RAM:Trashcan/Note"));
    CHECK(!r.exists("RAM:Note"));
    // The drop filled the drawer anew, with new icons.
    const u32 again = r.find_icon_in(w.ram, "Trashcan");

    // Icons > Empty Trash asks first.
    bool answer = false;
    r.workbench.set_answer(
        [](void* ctx, const char*, const char*, char*, u32) { return *static_cast<bool*>(ctx); },
        &answer);
    click_icon(r, w.ram, again);
    r.workbench.menu_pick(w.ram, icons_pick(10));
    CHECK(r.exists("RAM:Trashcan/Deep/Two"));
    answer = true;
    r.workbench.menu_pick(w.ram, icons_pick(10));
    CHECK(!r.exists("RAM:Trashcan/Deep"));
    CHECK(!r.exists("RAM:Trashcan/One"));
    CHECK(r.exists("RAM:Trashcan"));
    CHECK(r.exists("RAM:Trashcan.info"));
    CHECK(!r.exists("RAM:Trashcan/Note"));
    CHECK(r.exists("RAM:Kept"));
}

void last_message_keeps_the_error_shown_last() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    CHECK(std::string(r.workbench.last_message()).empty());
    CHECK(!r.workbench.delete_icon(w.tools, r.find_icon_in(w.tools, "Tool")));
    CHECK(std::string(r.workbench.last_message()) == "Tool: Disk is write-protected");
}

void quit_closes_the_desktop_and_it_can_open_again() {
    Rig r;
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("Ram Disk"));
    bool answer = false;
    r.workbench.set_answer(
        [](void* ctx, const char*, const char*, char*, u32) { return *static_cast<bool*>(ctx); },
        &answer);
    // Workbench > Quit asks, and the task quits after it.
    r.workbench.menu_pick(0, 0 | (6 << 5) | (31 << 11));
    CHECK(!r.workbench.quit_pending());
    answer = true;
    r.workbench.menu_pick(0, 0 | (6 << 5) | (31 << 11));
    CHECK(r.workbench.quit_pending());
    CHECK(r.workbench.quit());
    CHECK(!r.workbench.desktop_open());
    CHECK(r.workbench.windows().empty());
    CHECK(r.workbench.icons().empty());
    CHECK(!r.workbench.quit());

    // Opened and quit again it keeps no memory.
    r.workbench.open_desktop();
    CHECK(r.workbench.has_window(Workbench::kRootWindow));
    CHECK(r.find_icon("Ram Disk") != Workbench::kNoIcon);
    CHECK(r.workbench.quit());
    const u32 before = r.free_bytes();
    r.workbench.open_desktop();
    CHECK(r.workbench.quit());
    CHECK_EQ(r.free_bytes(), before);
}

void quit_waits_for_the_programs_it_started() {
    Rig r;
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    const u32 volume = r.find_window("HombreTest:");
    r.workbench.open_icon(volume, r.find_icon_in(volume, "Tools"));
    const u32 tools = r.find_window("HombreTest:Tools");
    r.workbench.open_icon(tools, r.find_icon_in(tools, "Proj"));
    CHECK(!r.workbench.tools().empty());
    CHECK(!r.workbench.quit());
    CHECK(r.workbench.desktop_open());
    CHECK(logged("workbench: cannot quit, programs are using it"));
}

void quit_waits_for_registrations() {
    Rig r;
    r.workbench.open_desktop();
    const u32 item = r.workbench.add_app_menu_item(1, 0, 0, 0, 0);
    CHECK(item != 0);
    CHECK(!r.workbench.quit());
    CHECK(r.workbench.remove_app_menu_item(item));
    CHECK(r.workbench.quit());
}

void quit_waits_for_the_replies_of_app_messages() {
    Rig r;
    r.workbench.open_desktop();
    const u32 port = g_exec.create_port();
    const u32 object = g_icon.default_object(kWBDisk);
    const u32 handle = add_app_icon(r, "App", port, object);
    r.workbench.open_icon(0, r.find_icon("App"));
    CHECK(r.workbench.remove_app_icon(handle));
    CHECK(!r.workbench.quit());
    CHECK(g_exec.reply_message(take_app_message(r, port, 8, 9, 0x22, 0)));
    r.workbench.pump();
    CHECK(r.workbench.quit());
    g_icon.free_object(object);
    g_exec.delete_port(port);
}

// A one-segment seglist, as a BPTR, for a program begun on the running task.
u32 test_seglist(Rig& r) {
    r.put32(0x17F8, 0x808);
    r.put32(0x17FC, 0);
    return 0x17FC >> 2;
}

// A shell's task outlives the command it ran: the command's end is what
// gives its AppMessages back, the one it took and the one still queued.
void quit_does_not_wait_for_the_app_messages_of_an_ended_program() {
    Rig r;
    r.workbench.open_desktop();
    const u32 task = g_exec.this_task();
    CHECK(g_exec.begin_program(task, test_seglist(r), true) != 0);
    const u32 port = g_exec.create_port();
    const u32 object = g_icon.default_object(kWBDisk);
    const u32 handle = add_app_icon(r, "App", port, object);
    r.workbench.open_icon(0, r.find_icon("App"));
    r.workbench.open_icon(0, r.find_icon("App"));
    CHECK(r.workbench.remove_app_icon(handle));
    CHECK(take_app_message(r, port, 8, 9, 0x22, 0) != 0);
    CHECK_EQ(r.workbench.app_messages().size(), 2u);
    CHECK(!r.workbench.quit());
    CHECK_EQ(r.workbench.app_messages().size(), 2u);

    g_exec.end_program(task);
    CHECK(r.workbench.quit());
    CHECK(r.workbench.app_messages().empty());
    CHECK_EQ(logged_count("workbench: took back an AppMessage of an ended program"), 2u);
    // The queued one is off the port as well.
    CHECK_EQ(g_exec.get_message(port), 0u);
    g_icon.free_object(object);
    g_exec.delete_port(port);
}

void an_ended_programs_app_message_gives_back_what_it_held() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    make_tall(r, w);
    const u32 task = g_exec.this_task();
    CHECK(g_exec.begin_program(task, test_seglist(r), true) != 0);
    const u32 port = g_exec.create_port();
    const u32 object = g_icon.default_object(kWBDisk);
    add_app_icon(r, "App", port, object);
    const Workbench::IconEntry app = r.workbench.icon(r.find_icon("App"));
    const Workbench::IconEntry at = r.workbench.icon(r.find_icon_in(w.tools, "Proj"));
    const u32 before = r.free_bytes();
    r.drag(w.tools, at.left + 3, at.top + 3, r.screen_x(0, app.left + 3),
           r.screen_y(0, app.top + 3));
    const u32 message = take_app_message(r, port, 8, 9, 0x22, 1);
    const u32 lock = r.get32(r.get32(message + am_ArgList) + wa_Lock);
    CHECK(lock != 0);
    r.workbench.pump();
    CHECK_EQ(r.workbench.app_messages().size(), 1u);

    g_exec.end_program(task);
    r.workbench.pump();
    CHECK(r.workbench.app_messages().empty());
    CHECK(!g_dos.unlock_path(lock));
    CHECK_EQ(r.free_bytes(), before);
    // The registration stays and is still sent to.
    CHECK_EQ(r.workbench.apps().size(), 1u);
    r.workbench.open_icon(0, r.find_icon("App"));
    CHECK(take_app_message(r, port, 8, 9, 0x22, 0) != 0);
    g_icon.free_object(object);
}

// The last thing the program did was to reply: the message is on the
// Workbench's own port when the program is found to be gone.
void a_reply_of_an_ended_program_is_taken_once() {
    Rig r;
    r.workbench.open_desktop();
    const u32 task = g_exec.this_task();
    CHECK(g_exec.begin_program(task, test_seglist(r), true) != 0);
    const u32 port = g_exec.create_port();
    const u32 object = g_icon.default_object(kWBDisk);
    const u32 handle = add_app_icon(r, "App", port, object);
    CHECK(r.workbench.remove_app_icon(handle));
    const u32 before = r.free_bytes();
    const u32 again = add_app_icon(r, "App", port, object);
    r.workbench.open_icon(0, r.find_icon("App"));
    CHECK(r.workbench.remove_app_icon(again));
    const u32 message = take_app_message(r, port, 8, 9, 0x22, 0);
    const u32 reply_port = r.get32(message + mn_ReplyPort);
    CHECK(g_exec.reply_message(message));
    g_exec.end_program(task);
    r.workbench.reap_app_messages();
    CHECK(r.workbench.app_messages().empty());
    CHECK_EQ(g_exec.get_message(reply_port), 0u);
    CHECK_EQ(r.free_bytes(), before);
    CHECK(r.workbench.quit());
    g_icon.free_object(object);
    g_exec.delete_port(port);
}

// The system monitor's End frees the port the messages wait on before the
// Workbench takes them back.
void quit_does_not_wait_for_the_app_messages_of_a_program_the_monitor_ended() {
    Rig r;
    r.workbench.open_desktop();
    const u32 task = g_exec.this_task();
    CHECK(g_exec.begin_program(task, test_seglist(r), true) != 0);
    const u32 object = g_icon.default_object(kWBDisk);
    const u32 port = g_exec.create_port();
    // As if the program's code had asked for the port.
    r.put32(kStack - 4, 0x1804);
    r.m.cpu.a[7] = kStack - 4;
    g_exec.claim_for_program(port, MP_SIZE);
    r.m.cpu.a[7] = kStack;
    const u32 handle = add_app_icon(r, "App", port, object);
    r.workbench.open_icon(0, r.find_icon("App"));
    r.workbench.open_icon(0, r.find_icon("App"));
    CHECK(r.workbench.remove_app_icon(handle));
    CHECK_EQ(r.workbench.app_messages().size(), 2u);

    r.put16(0x1000, 0x60FE);
    g_jit.flush();
    g_exec.request_rescue(Rescue::End, static_cast<u32>(g_exec.scheduler().current()), task);
    r.m.cpu.pc = 0x1000;
    CHECK_EQ(g_jit.run(100), ExitReason::Stopped);
    g_exec.end_program(task);
    CHECK(logged("exec: freed 1 blocks, 40 bytes, of an ended program; kept 0"));
    r.m.cpu.exit = ExitReason::None;
    CHECK(r.workbench.quit());
    CHECK(r.workbench.app_messages().empty());
    CHECK_EQ(r.m.cpu.exit, ExitReason::None);
    g_icon.free_object(object);
}

// A task that belongs to no program is gone with its own end.
void a_removed_tasks_app_message_is_taken_back() {
    Rig r;
    r.workbench.open_desktop();
    const u32 task = kData + 0x800;
    for (u32 i = 0; i < TC_SIZE; ++i) {
        r.put8(task + i, 0);
    }
    r.put8(task + LN_TYPE, NT_TASK);
    r.put32(task + TC_SPLOWER, kData + 0x900);
    r.put32(task + TC_SPUPPER, kData + 0xB00);
    r.put32(task + TC_SPREG, kData + 0xB00);
    CHECK(g_exec.spawn(task, 0x1000, 0, false) != 0);
    CHECK_EQ(g_exec.program_of(task), 0u);
    const u32 port = g_exec.create_port();
    const u32 own = r.get32(port + mp_SigTask);
    r.put32(port + mp_SigTask, task);
    const u32 object = g_icon.default_object(kWBDisk);
    const u32 handle = add_app_icon(r, "App", port, object);
    r.workbench.open_icon(0, r.find_icon("App"));
    CHECK(r.workbench.remove_app_icon(handle));
    r.workbench.pump();
    CHECK_EQ(r.workbench.app_messages().size(), 1u);

    r.m.cpu.a[1] = task;
    CHECK_EQ(r.call(g_exec.exec_base(), exec_lvo::RemTask), ExitReason::Halt);
    r.workbench.pump();
    CHECK(r.workbench.app_messages().empty());
    CHECK_EQ(g_exec.get_message(port), 0u);
    CHECK(r.workbench.quit());
    r.put32(port + mp_SigTask, own);
    g_icon.free_object(object);
    g_exec.delete_port(port);
}

void nothing_registers_without_a_desktop() {
    Rig r;
    const u32 object = g_icon.default_object(kWBDisk);
    const auto refused = [&] {
        CHECK_EQ(r.workbench.add_app_window(7, 0x11, 0, 0, 0), 0u);
        CHECK_EQ(add_app_icon(r, "App", 0, object), 0u);
        CHECK_EQ(r.workbench.add_app_menu_item(11, 0x33, 0, 0, 0), 0u);
        CHECK(r.workbench.apps().empty());
    };
    refused();
    r.workbench.open_desktop();
    CHECK(r.workbench.quit());
    refused();
    g_icon.free_object(object);
}

void reset_wb_reopens_the_windows() {
    Rig r;
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("Ram Disk"));
    const u32 first = r.workbench.window(0).window;
    CHECK(first != 0);
    // Tools > ResetWB.
    r.workbench.menu_pick(0, 3 | (0 << 5) | (31 << 11));
    CHECK(r.workbench.has_window(Workbench::kRootWindow));
    CHECK_EQ(r.workbench.windows().size(), 2u);
    CHECK(r.find_window("Ram Disk:") != Workbench::kNoWindow);
}

void window_update_rescans_the_drawer() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    put_ram_project("Late");
    CHECK_EQ(r.find_icon_in(w.ram, "Late"), Workbench::kNoIcon);

    // Window > Update.
    r.workbench.menu_pick(w.ram, 1 | (3 << 5) | (31 << 11));
    CHECK(r.find_icon_in(w.ram, "Late") != Workbench::kNoIcon);
}

void a_window_snapshot_is_used_when_the_window_opens_again() {
    Rig r;
    put_ram_project("Note");
    const TwoWindows w = open_tools_and_ram(r);
    const u32 window = r.workbench.window(w.ram).window;
    g_intuition.move_window_to(window, 100, 120);
    g_intuition.size_window_to(window, 250, 90);
    r.workbench.pump();

    // Window > Snapshot > Window.
    r.workbench.menu_pick(w.ram, 1 | (6 << 5) | (0 << 11));
    CHECK(r.exists("RAM:Disk.info"));
    const u32 object = g_icon.load_object("RAM:Disk");
    CHECK(object != 0);
    const u32 data = r.get32(object + do_DrawerData);
    CHECK(data != 0);
    CHECK_EQ(r.get16(data + nw_LeftEdge), 100u);
    CHECK_EQ(r.get16(data + nw_TopEdge), 120u);
    CHECK_EQ(r.get16(data + nw_Width), 250u);
    CHECK_EQ(r.get16(data + nw_Height), 90u);
    g_icon.free_object(object);
    // Window alone leaves the icons' places as they were.
    CHECK(r.saved_place("RAM:Note") == std::make_pair(kNoIconPosition, kNoIconPosition));

    r.workbench.close_drawer(w.ram);
    r.workbench.open_icon(0, r.find_icon_in(0, "Ram Disk"));
    const u32 ram = r.find_window("Ram Disk:");
    CHECK(ram != Workbench::kNoWindow);
    const u32 reopened = r.workbench.window(ram).window;
    CHECK_EQ(r.get16(reopened + wd_LeftEdge), 100u);
    CHECK_EQ(r.get16(reopened + wd_TopEdge), 120u);
    CHECK_EQ(r.get16(reopened + wd_Width), 250u);
    CHECK_EQ(r.get16(reopened + wd_Height), 90u);

    // Window > Snapshot > All also keeps every icon's place.
    r.workbench.menu_pick(ram, 1 | (6 << 5) | (1 << 11));
    const Workbench::IconEntry note = r.workbench.icon(r.find_icon_in(ram, "Note"));
    CHECK(r.saved_place("RAM:Note") ==
          std::make_pair(static_cast<u32>(note.left), static_cast<u32>(note.top)));

    // The disk's drawer cannot keep one.
    CHECK(!r.workbench.snapshot_window(w.tools, false));
    CHECK(logged("workbench: cannot snapshot Tools: Disk is write-protected"));
    CHECK(!r.workbench.snapshot_window(0, false));
}
}

// WBPattern's prefs: a FORM PREF with a PRHD and one PTRN for the root
// window, a 16 by 16 pattern of one plane in vertical stripes.
std::vector<u8> pattern_prefs() {
    std::vector<u8> f;
    auto id = [&](const char* s) { f.insert(f.end(), s, s + 4); };
    auto u32v = [&](u32 v) {
        for (int i = 3; i >= 0; --i) {
            f.push_back(static_cast<u8>(v >> (i * 8)));
        }
    };
    auto u16v = [&](u32 v) {
        f.push_back(static_cast<u8>(v >> 8));
        f.push_back(static_cast<u8>(v));
    };
    id("FORM");
    u32v(4 + 8 + 6 + 8 + 24 + 32);
    id("PREF");
    id("PRHD");
    u32v(6);
    u16v(0);
    u32v(0);
    id("PTRN");
    u32v(24 + 32);
    for (int i = 0; i < 4; ++i) {
        u32v(0);
    }
    u16v(0);   // WBP_ROOT
    u16v(1);   // WBPF_PATTERN
    f.push_back(0);   // revision
    f.push_back(1);   // depth
    u16v(32);  // data length
    for (int row = 0; row < 16; ++row) {
        u16v(0xAAAA);
    }
    return f;
}

void the_backdrop_shows_the_wbpattern_pattern() {
    Rig r;
    const char dir[] = "ENV:Sys";
    for (u32 i = 0; i < sizeof dir; ++i) {
        r.put8(kData + i, static_cast<u8>(dir[i]));
    }
    r.m.cpu.d[1] = kData;
    CHECK(r.result(g_dos.dos_base(), dos_lvo::CreateDir) != 0);
    const std::vector<u8> prefs = pattern_prefs();
    u32 error = 0;
    CHECK(g_dos.write_file("ENV:Sys/WBPattern.prefs", prefs.data(),
                           static_cast<u32>(prefs.size()), error));
    r.workbench.open_desktop();
    CHECK(logged("workbench: backdrop patterns read"));
    const Workbench::DrawerWindow& root = r.workbench.window(0);
    // Away from the icons: pen 1 at even columns, pen 0 at odd ones.
    CHECK_EQ(r.window_pixel(root.window, root.inner_left + 20, root.inner_top + 300), 1u);
    CHECK_EQ(r.window_pixel(root.window, root.inner_left + 21, root.inner_top + 300), 0u);
    CHECK_EQ(r.window_pixel(root.window, root.inner_left + 36, root.inner_top + 301), 1u);

    // Selecting an icon and letting it go leaves the tiles as a full paint
    // laid them, under the icon and around it.
    const Workbench::IconEntry disk = r.workbench.icon(r.find_icon("HombreTest"));
    auto around = [&]() {
        std::vector<u32> pens;
        for (i32 y = disk.top - 8; y < disk.top + disk.height + 24; ++y) {
            for (i32 x = disk.left - 40; x < disk.left + disk.width + 8; ++x) {
                pens.push_back(r.window_pixel(root.window, root.inner_left + x,
                                              root.inner_top + y));
            }
        }
        return pens;
    };
    const std::vector<u32> before = around();
    r.click(0, disk.left + 3, disk.top + 3);
    CHECK(around() != before);
    r.click(0, 20, 300);
    CHECK(around() == before);
}

// An ILBM of one plane, 16 by 8, in vertical stripes: colour 1 (white)
// at even columns, colour 0 (black) at odd ones, packed with ByteRun1.
std::vector<u8> stripe_ilbm() {
    std::vector<u8> body;
    for (int row = 0; row < 8; ++row) {
        body.push_back(static_cast<u8>(257 - 2));  // two of
        body.push_back(0xAA);
    }
    std::vector<u8> f;
    auto id = [&](const char* s) { f.insert(f.end(), s, s + 4); };
    auto u32v = [&](u32 v) {
        for (int i = 3; i >= 0; --i) {
            f.push_back(static_cast<u8>(v >> (i * 8)));
        }
    };
    id("FORM");
    u32v(4 + 8 + 20 + 8 + 6 + 8 + static_cast<u32>(body.size()));
    id("ILBM");
    id("BMHD");
    u32v(20);
    for (u8 v : {0, 16, 0, 8, 0, 0, 0, 0, 1, 0, 1, 0, 0, 0, 10, 11, 1, 64, 0, 200}) {
        f.push_back(v);
    }
    id("CMAP");
    u32v(6);
    for (u8 v : {0, 0, 0, 255, 255, 255}) {
        f.push_back(v);
    }
    id("BODY");
    u32v(static_cast<u32>(body.size()));
    f.insert(f.end(), body.begin(), body.end());
    return f;
}

// WBPattern's prefs naming a picture for the root window.
std::vector<u8> picture_prefs(const std::string& name) {
    std::vector<u8> f;
    auto id = [&](const char* s) { f.insert(f.end(), s, s + 4); };
    auto u32v = [&](u32 v) {
        for (int i = 3; i >= 0; --i) {
            f.push_back(static_cast<u8>(v >> (i * 8)));
        }
    };
    const u32 data = 24 + static_cast<u32>(name.size()) + 1;
    id("FORM");
    u32v(4 + 8 + data + (data & 1));
    id("PREF");
    id("PTRN");
    u32v(data);
    for (int i = 0; i < 16; ++i) {
        f.push_back(0);
    }
    f.push_back(0);  // WBP_ROOT
    f.push_back(0);
    f.push_back(0);  // a picture, no WBPF_PATTERN
    f.push_back(0);
    f.push_back(0);  // revision
    f.push_back(0);  // depth
    f.push_back(0);
    f.push_back(static_cast<u8>(name.size() + 1));
    f.insert(f.end(), name.begin(), name.end());
    f.push_back(0);
    if (data & 1) {
        f.push_back(0);
    }
    return f;
}

void the_backdrop_shows_a_wbpattern_picture() {
    Rig r;
    const char dir[] = "ENV:Sys";
    for (u32 i = 0; i < sizeof dir; ++i) {
        r.put8(kData + i, static_cast<u8>(dir[i]));
    }
    r.m.cpu.d[1] = kData;
    CHECK(r.result(g_dos.dos_base(), dos_lvo::CreateDir) != 0);
    const std::vector<u8> picture = stripe_ilbm();
    const std::vector<u8> prefs = picture_prefs("RAM:Stripes.ilbm");
    u32 error = 0;
    CHECK(g_dos.write_file("RAM:Stripes.ilbm", picture.data(), static_cast<u32>(picture.size()),
                           error));
    CHECK(g_dos.write_file("ENV:Sys/WBPattern.prefs", prefs.data(),
                           static_cast<u32>(prefs.size()), error));
    r.workbench.open_desktop();
    CHECK(logged("workbench: backdrop picture RAM:Stripes.ilbm"));
    const Workbench::DrawerWindow& root = r.workbench.window(0);
    // White is pen 2 and black pen 1 of the screen, the picture tiled.
    CHECK_EQ(r.window_pixel(root.window, root.inner_left + 20, root.inner_top + 300), 2u);
    CHECK_EQ(r.window_pixel(root.window, root.inner_left + 21, root.inner_top + 300), 1u);
    CHECK_EQ(r.window_pixel(root.window, root.inner_left + 36, root.inner_top + 301), 2u);
}

// WBPattern's prefs with no picture: the plain backdrop.
std::vector<u8> plain_prefs() {
    std::vector<u8> f;
    auto id = [&](const char* s) { f.insert(f.end(), s, s + 4); };
    auto u32v = [&](u32 v) {
        for (int i = 3; i >= 0; --i) {
            f.push_back(static_cast<u8>(v >> (i * 8)));
        }
    };
    id("FORM");
    u32v(4);
    id("PREF");
    return f;
}

// An ILBM of true colour: planes 0 to 7 hold red from the least
// significant bit, 8 to 15 green and 16 to 23 blue. With mask, a mask row
// with the bits where alpha is at least half follows the planes of each
// row.
template <typename Pixel, typename Alpha>
std::vector<u8> true_colour_ilbm_rows(u32 width, u32 height, Pixel pixel, Alpha alpha,
                                     bool mask) {
    const auto big_endian = [](std::vector<u8>& out, u32 v, u32 bytes) {
        for (u32 i = bytes; i != 0; --i) {
            out.push_back(static_cast<u8>(v >> ((i - 1) * 8)));
        }
    };
    const u32 row_bytes = (width + 15) / 16 * 2;
    std::vector<u8> body;
    for (u32 y = 0; y < height; ++y) {
        for (u32 plane = 0; plane < 24; ++plane) {
            std::vector<u8> row(row_bytes, 0);
            for (u32 x = 0; x < width; ++x) {
                const u32 rgb = pixel(x, y);
                const u32 channel = plane < 8 ? (rgb >> 16) & 0xFF
                                    : (plane < 16 ? (rgb >> 8) & 0xFF : rgb & 0xFF);
                if (((channel >> (plane % 8)) & 1u) != 0) {
                    row[x / 8] = static_cast<u8>(row[x / 8] | (0x80u >> (x & 7)));
                }
            }
            body.insert(body.end(), row.begin(), row.end());
        }
        if (mask) {
            std::vector<u8> row(row_bytes, 0);
            for (u32 x = 0; x < width; ++x) {
                if (alpha(x, y) >= 128) {
                    row[x / 8] = static_cast<u8>(row[x / 8] | (0x80u >> (x & 7)));
                }
            }
            body.insert(body.end(), row.begin(), row.end());
        }
    }
    std::vector<u8> header;
    big_endian(header, width, 2);
    big_endian(header, height, 2);
    big_endian(header, 0, 4);  // left, top
    header.push_back(24);      // planes
    header.push_back(mask ? 1 : 0);
    header.push_back(0);  // compression
    header.push_back(0);
    big_endian(header, 0, 2);  // transparent
    header.push_back(10);      // aspect
    header.push_back(11);
    big_endian(header, 320, 2);
    big_endian(header, 200, 2);
    std::vector<u8> form = {'I', 'L', 'B', 'M'};
    const auto chunk = [&](const char* name, const std::vector<u8>& data) {
        form.insert(form.end(), name, name + 4);
        big_endian(form, static_cast<u32>(data.size()), 4);
        form.insert(form.end(), data.begin(), data.end());
        if ((data.size() & 1) != 0) {
            form.push_back(0);
        }
    };
    chunk("BMHD", header);
    chunk("BODY", body);
    std::vector<u8> file = {'F', 'O', 'R', 'M'};
    big_endian(file, static_cast<u32>(form.size()), 4);
    file.insert(file.end(), form.begin(), form.end());
    return file;
}

template <typename Pixel>
std::vector<u8> true_colour_ilbm(u32 width, u32 height, Pixel pixel) {
    return true_colour_ilbm_rows(width, height, pixel, [](u32, u32) { return 255u; }, false);
}

template <typename Pixel, typename Alpha>
std::vector<u8> masked_true_colour_ilbm(u32 width, u32 height, Pixel pixel, Alpha alpha) {
    return true_colour_ilbm_rows(width, height, pixel, alpha, true);
}

// The pixels true_colour_ilbm wrote, as R, G, B, A bytes.
template <typename Pixel, typename Alpha>
std::vector<u8> true_colour_rgba_rows(u32 width, u32 height, Pixel pixel, Alpha alpha) {
    std::vector<u8> rgba(static_cast<usize>(width) * height * 4);
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < width; ++x) {
            const u32 rgb = pixel(x, y);
            u8* at = rgba.data() + (static_cast<usize>(y) * width + x) * 4;
            at[0] = static_cast<u8>(rgb >> 16);
            at[1] = static_cast<u8>(rgb >> 8);
            at[2] = static_cast<u8>(rgb);
            at[3] = static_cast<u8>(alpha(x, y));
        }
    }
    return rgba;
}

template <typename Pixel>
std::vector<u8> true_colour_rgba(u32 width, u32 height, Pixel pixel) {
    return true_colour_rgba_rows(width, height, pixel, [](u32, u32) { return 255u; });
}

void* heap_alloc(void*, usize bytes) { return std::malloc(bytes); }
void heap_release(void*, void* block, usize) { std::free(block); }
bool keep_decoding(void*) { return true; }

// What image::decode makes of an encoded picture, as the load does.
std::vector<u8> encoded_pixels(const std::vector<u8>& file, u32 width, u32 height) {
    std::vector<u8> pixels(static_cast<usize>(width) * height * 4);
    const image::Allocator allocator{nullptr, heap_alloc, heap_release};
    const image::Progress progress{nullptr, keep_decoding};
    const image::Status status = image::decode(file.data(), file.size(), allocator, allocator,
                                               pixels.data(), pixels.size(), progress);
    CHECK(status == image::Status::Ok || status == image::Status::Partial);
    return pixels;
}

u32 nearest_screen_pen(const Rig& r, u8 red, u8 green, u8 blue) {
    const u32 bitmap = r.screen + sc_BitMap;
    const DeepBitmap* deep = g_graphics.deep(bitmap);
    const u32 depth = deep != nullptr ? 8 : r.get8(bitmap + bm_Depth);
    const u32 colormap = r.get32(r.screen + sc_ViewPort + vp_ColorMap);
    u32 best = 0;
    i32 best_distance = -1;
    for (u32 pen = 0; pen < (1u << depth); ++pen) {
        u8 pr = 0;
        u8 pg = 0;
        u8 pb = 0;
        if (!g_graphics.color_of(colormap, pen, pr, pg, pb)) {
            break;
        }
        const i32 dr = static_cast<i32>(red) - pr;
        const i32 dg = static_cast<i32>(green) - pg;
        const i32 db = static_cast<i32>(blue) - pb;
        const i32 distance = dr * dr + dg * dg + db * db;
        if (best_distance < 0 || distance < best_distance) {
            best_distance = distance;
            best = pen;
        }
    }
    return best;
}

// The window value the backdrop shows at x, y of its inner area for the
// picture's pixel there, composited over pen 0 and dithered where the
// screen takes pens or is RGB16. A clear pixel shows pen 0 as it is.
u32 expected_picture_value(Rig& r, const std::vector<u8>& rgba, u32 picture_width,
                           u32 picture_height, u32 x, u32 y) {
    const u32 sx = x % picture_width;
    const u32 sy = y % picture_height;
    const u8* pixel = rgba.data() + (static_cast<usize>(sy) * picture_width + sx) * 4;
    const u32 colormap = r.get32(r.screen + sc_ViewPort + vp_ColorMap);
    u8 background_r = 0;
    u8 background_g = 0;
    u8 background_b = 0;
    g_graphics.color_of(colormap, 0, background_r, background_g, background_b);
    const u8 red = image::remap::blend(pixel[0], background_r, pixel[3]);
    const u8 green = image::remap::blend(pixel[1], background_g, pixel[3]);
    const u8 blue = image::remap::blend(pixel[2], background_b, pixel[3]);
    const u32 bitmap = r.screen + sc_BitMap;
    const DeepBitmap* deep = g_graphics.deep(bitmap);
    if (deep != nullptr && deep->fmt != PixFmt::Lut8) {
        if (pixel[3] == 0) {
            return encode_rgb(deep->fmt, background_r, background_g, background_b);
        }
        if (deep->fmt == PixFmt::Rgb16) {
            return image::remap::rgb16(red, green, blue, sx, sy);
        }
        return encode_rgb(deep->fmt, red, green, blue);
    }
    if (pixel[3] == 0) {
        return 0;
    }
    const u32 levels = image::remap::levels(r.get8(bitmap + bm_Depth));
    const u32 index = image::remap::cube_index(red, green, blue, sx, sy, levels);
    u8 cube_r = 0;
    u8 cube_g = 0;
    u8 cube_b = 0;
    image::remap::cube_colour(index, levels, cube_r, cube_g, cube_b);
    return nearest_screen_pen(r, cube_r, cube_g, cube_b);
}

enum class ScreenKind : u8 { Planar, Lut8, Rgb16, Argb32 };

u32 screen_mode(ScreenKind kind) {
    switch (kind) {
    case ScreenKind::Planar:
        return 0;
    case ScreenKind::Lut8:
        return display_modes::hombre_id(display_modes::kNativeSize, 0);
    case ScreenKind::Rgb16:
        return display_modes::hombre_id(display_modes::kNativeSize, 1);
    case ScreenKind::Argb32:
        return display_modes::hombre_id(display_modes::kNativeSize, 2);
    }
    return 0;
}

// Opens a desktop with the picture named for the root window on the kind
// of screen, checks its pixels at points of the window's inner area, and
// checks that a prefs file without a picture gives the memory back.
void run_picture_case(ScreenKind kind, const std::vector<u8>& picture, const std::string& name,
                      const std::vector<u8>& rgba, u32 width, u32 height,
                      const std::vector<std::pair<u32, u32>>& points = {{20, 300}}) {
    const u32 mode_id = screen_mode(kind);
    if (mode_id != 0) {
        display_modes::configure_hombre(640, 400, 8u << 20);
    }
    Rig r(test_files(), {}, 1, 8, 400, mode_id);
    const char dir[] = "ENV:Sys";
    for (u32 i = 0; i < sizeof dir; ++i) {
        r.put8(kData + i, static_cast<u8>(dir[i]));
    }
    r.m.cpu.d[1] = kData;
    CHECK(r.result(g_dos.dos_base(), dos_lvo::CreateDir) != 0);
    const std::vector<u8> plain = plain_prefs();
    u32 error = 0;
    CHECK(g_dos.write_file("ENV:Sys/WBPattern.prefs", plain.data(),
                           static_cast<u32>(plain.size()), error));
    // The picture's file is there before memory is counted: RAM: takes some.
    const std::string path = "RAM:" + name;
    CHECK(g_dos.write_file(path.c_str(), picture.data(), static_cast<u32>(picture.size()),
                           error));
    r.workbench.open_desktop();
    CHECK(r.workbench.quit());
    r.workbench.open_desktop();
    const u32 baseline = r.free_bytes();
    CHECK(r.workbench.quit());

    const std::vector<u8> prefs = picture_prefs(path);
    CHECK(g_dos.write_file("ENV:Sys/WBPattern.prefs", prefs.data(),
                           static_cast<u32>(prefs.size()), error));
    r.workbench.open_desktop();
    CHECK(logged("workbench: backdrop picture " + path));
    const Workbench::DrawerWindow& root = r.workbench.window(Workbench::kRootWindow);
    for (const auto& [x, y] : points) {
        CHECK_EQ(r.window_value(root.window, root.inner_left + static_cast<i32>(x),
                                root.inner_top + static_cast<i32>(y)),
                 expected_picture_value(r, rgba, width, height, x, y));
    }
    CHECK(r.free_bytes() < baseline);

    CHECK(g_dos.write_file("ENV:Sys/WBPattern.prefs", plain.data(),
                           static_cast<u32>(plain.size()), error));
    CHECK(r.workbench.quit());
    r.workbench.open_desktop();
    CHECK_EQ(r.free_bytes(), baseline);
    if (mode_id != 0) {
        display_modes::configure_hombre(0, 0, 0);
    }
}

void a_png_with_alpha_tiles_a_planar_backdrop() {
    const std::vector<u8> file(image_fixtures::rgba8_png_file,
                               image_fixtures::rgba8_png_file +
                                   sizeof image_fixtures::rgba8_png_file);
    run_picture_case(ScreenKind::Planar, file, "Tile.png",
                     encoded_pixels(file, 23, 17), 23, 17);
}

void a_png_with_alpha_tiles_a_deep_backdrop() {
    const std::vector<u8> file(image_fixtures::rgba8_png_file,
                               image_fixtures::rgba8_png_file +
                                   sizeof image_fixtures::rgba8_png_file);
    run_picture_case(ScreenKind::Argb32, file, "Tile.png",
                     encoded_pixels(file, 23, 17), 23, 17);
}

void a_jpeg_tiles_a_planar_backdrop() {
    const std::vector<u8> file(image_fixtures::b444_jpg_file,
                               image_fixtures::b444_jpg_file +
                                   sizeof image_fixtures::b444_jpg_file);
    run_picture_case(ScreenKind::Planar, file, "Photo.jpg",
                     encoded_pixels(file, 41, 33), 41, 33);
}

void a_jpeg_tiles_a_deep_backdrop() {
    const std::vector<u8> file(image_fixtures::b444_jpg_file,
                               image_fixtures::b444_jpg_file +
                                   sizeof image_fixtures::b444_jpg_file);
    run_picture_case(ScreenKind::Rgb16, file, "Photo.jpg",
                     encoded_pixels(file, 41, 33), 41, 33);
}

void a_true_colour_ilbm_tiles_a_planar_backdrop() {
    const auto pixel = [](u32 x, u32 y) {
        return ((x * 255 / 31) << 16) | ((y * 255 / 15) << 8) | ((x + y) * 255 / 46);
    };
    run_picture_case(ScreenKind::Planar, true_colour_ilbm(32, 16, pixel), "True.ilbm",
                     true_colour_rgba(32, 16, pixel), 32, 16);
}

void a_true_colour_ilbm_tiles_a_deep_backdrop() {
    const auto pixel = [](u32 x, u32 y) {
        return ((x * 255 / 31) << 16) | ((y * 255 / 15) << 8) | ((x + y) * 255 / 46);
    };
    run_picture_case(ScreenKind::Argb32, true_colour_ilbm(32, 16, pixel), "True.ilbm",
                     true_colour_rgba(32, 16, pixel), 32, 16);
}

// A clear mask bit of a true colour picture shows the plain backdrop's pen
// 0, as a PNG's clear pixel does, and a set one the picture's colour: the
// checked window pixels, across two tiles and two rows, are of both kinds.
void a_masked_true_colour_ilbm_tiles_the_backdrop(ScreenKind kind) {
    const auto pixel = [](u32 x, u32 y) {
        return ((x * 255 / 31) << 16) | ((y * 255 / 15) << 8) | ((x + y) * 255 / 46);
    };
    const auto alpha = [](u32 x, u32 y) { return (x + 2 * y) % 3 == 0 ? 0u : 255u; };
    std::vector<std::pair<u32, u32>> points;
    for (u32 x = 16; x < 56; ++x) {
        points.emplace_back(x, 300);
        points.emplace_back(x, 301);
    }
    run_picture_case(kind, masked_true_colour_ilbm(32, 16, pixel, alpha), "Masked.ilbm",
                     true_colour_rgba_rows(32, 16, pixel, alpha), 32, 16, points);
}

// An indexed picture on a deep screen keeps its own colours, and takes the
// screen's nearest pens on a LUT8 one.
void an_indexed_picture_keeps_its_colours_on_a_deep_screen() {
    const std::vector<u8> picture = stripe_ilbm();
    for (const ScreenKind kind : {ScreenKind::Lut8, ScreenKind::Argb32}) {
        const u32 mode_id = screen_mode(kind);
        display_modes::configure_hombre(640, 400, 8u << 20);
        Rig r(test_files(), {}, 1, 8, 400, mode_id);
        const char dir[] = "ENV:Sys";
        for (u32 i = 0; i < sizeof dir; ++i) {
            r.put8(kData + i, static_cast<u8>(dir[i]));
        }
        r.m.cpu.d[1] = kData;
        CHECK(r.result(g_dos.dos_base(), dos_lvo::CreateDir) != 0);
        u32 error = 0;
        CHECK(g_dos.write_file("RAM:Stripes.ilbm", picture.data(),
                               static_cast<u32>(picture.size()), error));
        const std::vector<u8> prefs = picture_prefs("RAM:Stripes.ilbm");
        CHECK(g_dos.write_file("ENV:Sys/WBPattern.prefs", prefs.data(),
                               static_cast<u32>(prefs.size()), error));
        r.workbench.open_desktop();
        CHECK(logged("workbench: backdrop picture RAM:Stripes.ilbm"));
        const Workbench::DrawerWindow& root = r.workbench.window(Workbench::kRootWindow);
        // Colour 1 is white, at the even columns of the 16 pixel tile.
        const u32 expected = kind == ScreenKind::Lut8 ? nearest_screen_pen(r, 255, 255, 255)
                                                      : encode_rgb(PixFmt::Argb32, 255, 255, 255);
        CHECK_EQ(r.window_value(root.window, root.inner_left + 20, root.inner_top + 300),
                 expected);
        display_modes::configure_hombre(0, 0, 0);
    }
}

void a_damaged_picture_leaves_the_plain_backdrop(ScreenKind kind) {
    const u32 mode_id = screen_mode(kind);
    if (mode_id != 0) {
        display_modes::configure_hombre(640, 400, 8u << 20);
    }
    Rig r(test_files(), {}, 1, 8, 400, mode_id);
    const char dir[] = "ENV:Sys";
    for (u32 i = 0; i < sizeof dir; ++i) {
        r.put8(kData + i, static_cast<u8>(dir[i]));
    }
    r.m.cpu.d[1] = kData;
    CHECK(r.result(g_dos.dos_base(), dos_lvo::CreateDir) != 0);
    const std::vector<u8> plain = plain_prefs();
    u32 error = 0;
    CHECK(g_dos.write_file("ENV:Sys/WBPattern.prefs", plain.data(),
                           static_cast<u32>(plain.size()), error));
    // The picture's file is there before memory is counted: RAM: takes some.
    const std::vector<u8> broken(image_fixtures::rgba8_png_file,
                                 image_fixtures::rgba8_png_file + 20);
    CHECK(g_dos.write_file("RAM:Broken.png", broken.data(),
                           static_cast<u32>(broken.size()), error));
    r.workbench.open_desktop();
    CHECK(r.workbench.quit());
    r.workbench.open_desktop();
    const u32 baseline = r.free_bytes();
    CHECK(r.workbench.quit());

    const std::vector<u8> prefs = picture_prefs("RAM:Broken.png");
    CHECK(g_dos.write_file("ENV:Sys/WBPattern.prefs", prefs.data(),
                           static_cast<u32>(prefs.size()), error));
    r.workbench.open_desktop();
    CHECK(logged("workbench: cannot show the picture RAM:Broken.png"));
    CHECK(!logged("workbench: backdrop picture RAM:Broken.png"));
    CHECK_EQ(r.free_bytes(), baseline);
    if (mode_id != 0) {
        display_modes::configure_hombre(0, 0, 0);
    }
}

// Makes ENV:Sys for the prefs.
void make_env_sys(Rig& r) {
    const char dir[] = "ENV:Sys";
    for (u32 i = 0; i < sizeof dir; ++i) {
        r.put8(kData + i, static_cast<u8>(dir[i]));
    }
    r.m.cpu.d[1] = kData;
    CHECK(r.result(g_dos.dos_base(), dos_lvo::CreateDir) != 0);
}

void write_env_file(const char* name, const std::vector<u8>& data) {
    u32 error = 0;
    CHECK(g_dos.write_file(name, data.data(), static_cast<u32>(data.size()), error));
}

// An indexed picture with a mask plane shows its pens as its colour map
// says, every mask bit clear here: the mask is not used, as the disk's
// ilbm.datatype does not use it either.
void an_indexed_masked_ilbm_shows_its_pens(ScreenKind kind) {
    std::vector<u8> picture = stripe_ilbm();
    std::vector<u8> body;
    for (int row = 0; row < 8; ++row) {
        body.insert(body.end(), {0xAA, 0xAA, 0x00, 0x00});
    }
    const auto body_at = std::search(picture.begin(), picture.end(), "BODY", "BODY" + 4);
    CHECK(body_at != picture.end());
    picture.erase(body_at + 8, picture.end());
    picture.insert(picture.end(), body.begin(), body.end());
    const u32 body_size = static_cast<u32>(body.size());
    const u32 form_size = static_cast<u32>(picture.size()) - 8;
    for (int i = 0; i < 4; ++i) {
        picture[picture.size() - body.size() - 4 + i] =
            static_cast<u8>(body_size >> ((3 - i) * 8));
        picture[4 + i] = static_cast<u8>(form_size >> ((3 - i) * 8));
    }
    // BMHD's masking, uncompressed.
    picture[12 + 8 + 9] = 1;
    picture[12 + 8 + 10] = 0;
    const u32 mode_id = screen_mode(kind);
    if (mode_id != 0) {
        display_modes::configure_hombre(640, 400, 8u << 20);
    }
    Rig r(test_files(), {}, 1, 8, 400, mode_id);
    make_env_sys(r);
    write_env_file("RAM:Masked.ilbm", picture);
    write_env_file("ENV:Sys/WBPattern.prefs", picture_prefs("RAM:Masked.ilbm"));
    r.workbench.open_desktop();
    CHECK(logged("workbench: backdrop picture RAM:Masked.ilbm"));
    const Workbench::DrawerWindow& root = r.workbench.window(Workbench::kRootWindow);
    // Colour 1 (white) at even columns, colour 0 (black) at odd ones.
    const auto expected = [&](bool white) {
        const u8 level = white ? 255 : 0;
        return kind == ScreenKind::Planar ? nearest_screen_pen(r, level, level, level)
                                          : encode_rgb(PixFmt::Argb32, level, level, level);
    };
    for (i32 x = 16; x < 40; ++x) {
        for (const i32 y : {300, 301}) {
            CHECK_EQ(r.window_value(root.window, root.inner_left + x, root.inner_top + y),
                     expected((x & 1) == 0));
        }
    }
    if (mode_id != 0) {
        display_modes::configure_hombre(0, 0, 0);
    }
}

void append_be32(std::vector<u8>& out, u32 value) {
    for (int i = 3; i >= 0; --i) {
        out.push_back(static_cast<u8>(value >> (i * 8)));
    }
}

u32 png_crc(const u8* data, usize bytes) {
    u32 crc = 0xFFFFFFFFu;
    for (usize i = 0; i < bytes; ++i) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

void append_png_chunk(std::vector<u8>& png, const char* type, const std::vector<u8>& data) {
    append_be32(png, static_cast<u32>(data.size()));
    const usize start = png.size();
    png.insert(png.end(), type, type + 4);
    png.insert(png.end(), data.begin(), data.end());
    append_be32(png, png_crc(png.data() + start, png.size() - start));
}

// A PNG of R, G, B, A pixels, pixel(x, y) giving 0xRRGGBBAA, its zlib
// stream of one stored deflate block.
template <typename Pixel>
std::vector<u8> rgba_png(u32 width, u32 height, Pixel pixel) {
    std::vector<u8> raw;
    for (u32 y = 0; y < height; ++y) {
        raw.push_back(0);  // filter: none
        for (u32 x = 0; x < width; ++x) {
            const u32 value = pixel(x, y);
            for (int i = 3; i >= 0; --i) {
                raw.push_back(static_cast<u8>(value >> (i * 8)));
            }
        }
    }
    CHECK(raw.size() < 65536);
    std::vector<u8> zlib = {0x78, 0x01, 0x01};
    const u32 length = static_cast<u32>(raw.size());
    zlib.push_back(static_cast<u8>(length));
    zlib.push_back(static_cast<u8>(length >> 8));
    zlib.push_back(static_cast<u8>(~length));
    zlib.push_back(static_cast<u8>(~length >> 8));
    zlib.insert(zlib.end(), raw.begin(), raw.end());
    u32 a = 1;
    u32 b = 0;
    for (const u8 byte : raw) {
        a = (a + byte) % 65521u;
        b = (b + a) % 65521u;
    }
    append_be32(zlib, b << 16 | a);
    std::vector<u8> png = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    std::vector<u8> header;
    append_be32(header, width);
    append_be32(header, height);
    header.insert(header.end(), {8, 6, 0, 0, 0});  // 8 bits of RGBA
    append_png_chunk(png, "IHDR", header);
    append_png_chunk(png, "IDAT", zlib);
    append_png_chunk(png, "IEND", {});
    return png;
}

// 16 by 16 pixels: a clear 5 by 4 block at the top left, whose colour is
// not pen 0's, a half clear column, and opaque colours elsewhere.
u32 clear_corner_pixel(u32 x, u32 y) {
    if (x < 5 && y < 4) {
        return 0x20C04000u;  // a colour no one sees
    }
    const u32 alpha = x == 9 ? 0x80 : 0xFF;
    return ((x * 16) << 24) | ((y * 16) << 16) | (((x + y) * 8) << 8) | alpha;
}

// The window's values over a box of its inner area against what the
// picture puts there.
void check_picture_box(Rig& r, const Workbench::DrawerWindow& drawer,
                       const std::vector<u8>& rgba, u32 width, u32 height, u32 left, u32 top,
                       u32 box_width, u32 box_height) {
    for (u32 y = top; y < top + box_height; ++y) {
        for (u32 x = left; x < left + box_width; ++x) {
            CHECK_EQ(r.window_value(drawer.window, drawer.inner_left + static_cast<i32>(x),
                                    drawer.inner_top + static_cast<i32>(y)),
                     expected_picture_value(r, rgba, width, height, x, y));
        }
    }
}

// On RGB16 a picture of true colour is dithered into the screen's colours,
// as picture.datatype does, and an indexed one keeps its colours as
// RGB16 holds them.
void a_true_colour_picture_is_dithered_on_rgb16() {
    display_modes::configure_hombre(640, 400, 8u << 20);
    Rig r(test_files(), {}, 1, 8, 400, screen_mode(ScreenKind::Rgb16));
    make_env_sys(r);
    const auto pixel = [](u32 x, u32 y) {
        return ((x * 255 / 31) << 16) | ((y * 255 / 15) << 8) | ((x + y) * 255 / 46);
    };
    write_env_file("RAM:True.ilbm", true_colour_ilbm(32, 16, pixel));
    write_env_file("RAM:Drawer.png", rgba_png(16, 16, clear_corner_pixel));
    write_env_file("ENV:Sys/WBPattern.prefs", picture_prefs("RAM:True.ilbm"));
    r.workbench.open_desktop();
    const DeepBitmap* deep = g_graphics.deep(r.screen + sc_BitMap);
    CHECK(deep != nullptr);
    CHECK(deep->fmt == PixFmt::Rgb16);
    const std::vector<u8> rgba = true_colour_rgba(32, 16, pixel);
    const Workbench::DrawerWindow& root = r.workbench.window(Workbench::kRootWindow);
    check_picture_box(r, root, rgba, 32, 16, 32, 288, 64, 32);
    // The dither, not the plain truncation, gives some pixel.
    bool dithered = false;
    for (u32 y = 288; y < 320; ++y) {
        for (u32 x = 32; x < 96; ++x) {
            const u8* at = rgba.data() + ((y % 16) * 32 + x % 32) * 4;
            const u32 value = r.window_value(root.window, root.inner_left + static_cast<i32>(x),
                                             root.inner_top + static_cast<i32>(y));
            dithered = dithered || value != encode_rgb(PixFmt::Rgb16, at[0], at[1], at[2]);
        }
    }
    CHECK(dithered);
    CHECK(r.workbench.quit());

    // A PNG's clear pixels show pen 0's colour, the rest dithered.
    write_env_file("ENV:Sys/WBPattern.prefs", picture_prefs("RAM:Drawer.png"));
    r.workbench.open_desktop();
    check_picture_box(r, r.workbench.window(Workbench::kRootWindow),
                      encoded_pixels(rgba_png(16, 16, clear_corner_pixel), 16, 16), 16, 16, 32,
                      288, 32, 32);
    CHECK(r.workbench.quit());
    display_modes::configure_hombre(0, 0, 0);
}

// A clear pixel shows pen 0 on a screen of pens, however few the levels of
// its colour cube, and so does the clear rest of a PNG that ends early.
void clear_pixels_show_pen_0(u32 depth) {
    Rig r(test_files(), {}, 1, depth, 400);
    make_env_sys(r);
    const std::vector<u8> png = rgba_png(16, 16, clear_corner_pixel);
    // Cut in the middle of IDAT: the rows after the cut are clear.
    const std::vector<u8> cut(png.begin(), png.begin() + 33 + 8 + 2 + 5 + 7 * 65);
    write_env_file("RAM:Clear.png", png);
    write_env_file("RAM:Cut.png", cut);
    struct Case {
        const char* name;
        const std::vector<u8>& file;
    };
    for (const Case& c : {Case{"RAM:Clear.png", png}, Case{"RAM:Cut.png", cut}}) {
        const char* name = c.name;
        const std::vector<u8>& file = c.file;
        const std::vector<u8> rgba = encoded_pixels(file, 16, 16);
        write_env_file("ENV:Sys/WBPattern.prefs", picture_prefs(name));
        r.workbench.open_desktop();
        CHECK(logged(std::string("workbench: backdrop picture ") + name));
        const Workbench::DrawerWindow& root = r.workbench.window(Workbench::kRootWindow);
        // Two tiles across and down, away from the icons.
        check_picture_box(r, root, rgba, 16, 16, 32, 288, 32, 32);
        CHECK_EQ(r.window_pixel(root.window, root.inner_left + 33, root.inner_top + 289), 0u);
        if (file.size() != png.size()) {
            CHECK_EQ(r.window_pixel(root.window, root.inner_left + 40, root.inner_top + 303), 0u);
        }
        CHECK(r.workbench.quit());
    }
}

// A file whose header is sound but whose pixels cannot be decoded fails
// once the memory of its pixels is taken: it all goes back, and the
// backdrop is the plain one. So with an ILBM whose rows end early.
void a_picture_that_fails_late_gives_its_memory_back(ScreenKind kind) {
    const u32 mode_id = screen_mode(kind);
    if (mode_id != 0) {
        display_modes::configure_hombre(640, 400, 8u << 20);
    }
    Rig r(test_files(), {}, 1, 8, 400, mode_id);
    make_env_sys(r);
    std::vector<u8> corrupt = rgba_png(16, 16, clear_corner_pixel);
    // The stored block's length and its complement no longer match.
    corrupt[33 + 8 + 2 + 3] ^= 0x01;
    const usize crc_at = 33 + 8 + 2 + 5 + 16 * 65 + 4;
    const u32 crc = png_crc(corrupt.data() + 37, crc_at - 37);
    for (int i = 0; i < 4; ++i) {
        corrupt[crc_at + i] = static_cast<u8>(crc >> ((3 - i) * 8));
    }
    std::vector<u8> pixels(16 * 16 * 4);
    const image::Allocator allocator{nullptr, heap_alloc, heap_release};
    const image::Progress progress{nullptr, keep_decoding};
    const image::Status status = image::decode(corrupt.data(), corrupt.size(), allocator,
                                               allocator, pixels.data(), pixels.size(), progress);
    CHECK(status != image::Status::Ok && status != image::Status::Partial);
    image::Info info;
    CHECK(image::probe(corrupt.data(), corrupt.size(), allocator, info) == image::Status::Ok);
    std::vector<u8> short_ilbm =
        true_colour_ilbm(32, 16, [](u32 x, u32 y) { return (x * 8) << 16 | y * 16; });
    // Three rows short, BODY's length saying so.
    short_ilbm.resize(short_ilbm.size() - 3 * 24 * 4);
    const auto body = std::search(short_ilbm.begin(), short_ilbm.end(), "BODY", "BODY" + 4);
    CHECK(body != short_ilbm.end());
    const u32 body_bytes = static_cast<u32>(short_ilbm.end() - body) - 8;
    for (int i = 0; i < 4; ++i) {
        body[4 + i] = static_cast<u8>(body_bytes >> ((3 - i) * 8));
    }
    // Three rows short again, BODY's length still saying the whole: the
    // file ends inside BODY.
    std::vector<u8> cut_ilbm =
        true_colour_ilbm(32, 16, [](u32 x, u32 y) { return (x * 8) << 16 | y * 16; });
    cut_ilbm.resize(cut_ilbm.size() - 3 * 24 * 4);
    write_env_file("RAM:Corrupt.png", corrupt);
    write_env_file("RAM:Short.ilbm", short_ilbm);
    write_env_file("RAM:Cut.ilbm", cut_ilbm);
    write_env_file("ENV:Sys/WBPattern.prefs", plain_prefs());

    r.workbench.open_desktop();
    CHECK(r.workbench.quit());
    r.workbench.open_desktop();
    const u32 baseline = r.free_bytes();
    const Workbench::DrawerWindow& plain = r.workbench.window(Workbench::kRootWindow);
    const u32 backdrop =
        r.window_value(plain.window, plain.inner_left + 40, plain.inner_top + 300);
    CHECK(r.workbench.quit());

    for (const char* name : {"RAM:Corrupt.png", "RAM:Short.ilbm", "RAM:Cut.ilbm"}) {
        write_env_file("ENV:Sys/WBPattern.prefs", picture_prefs(name));
        r.workbench.open_desktop();
        CHECK(!logged(std::string("workbench: backdrop picture ") + name));
        CHECK_EQ(r.free_bytes(), baseline);
        const Workbench::DrawerWindow& root = r.workbench.window(Workbench::kRootWindow);
        for (i32 x = 32; x < 64; ++x) {
            CHECK_EQ(r.window_value(root.window, root.inner_left + x, root.inner_top + 300),
                     backdrop);
        }
        CHECK(r.workbench.quit());
    }
    CHECK(logged("workbench: cannot show the picture RAM:Corrupt.png"));
    CHECK(logged("workbench: the picture RAM:Short.ilbm is cut short"));
    CHECK(logged("workbench: the picture RAM:Cut.ilbm is cut short"));
    if (mode_id != 0) {
        display_modes::configure_hombre(0, 0, 0);
    }
}

// SetRGB4 on the Workbench screen changes the colours its pens show: the
// next look at the prefs makes the picture again from the pens nearest its
// colours now.
void a_palette_change_makes_the_picture_again() {
    Rig r;
    make_env_sys(r);
    write_env_file("RAM:Stripes.ilbm", stripe_ilbm());
    write_env_file("ENV:Sys/WBPattern.prefs", picture_prefs("RAM:Stripes.ilbm"));
    r.workbench.open_desktop();
    const Workbench::DrawerWindow& root = r.workbench.window(Workbench::kRootWindow);
    CHECK_EQ(r.window_pixel(root.window, root.inner_left + 20, root.inner_top + 300), 2u);
    CHECK_EQ(r.window_pixel(root.window, root.inner_left + 21, root.inner_top + 300), 1u);

    // Nothing changed: the picture stays.
    r.workbench.refresh_patterns();
    CHECK_EQ(r.window_pixel(root.window, root.inner_left + 20, root.inner_top + 300), 2u);

    // Pen 3 becomes white and pen 2 dark blue.
    const auto set_rgb4 = [&](u32 pen, u32 red, u32 green, u32 blue) {
        r.m.cpu.a[0] = r.screen + sc_ViewPort;
        r.m.cpu.d[0] = pen;
        r.m.cpu.d[1] = red;
        r.m.cpu.d[2] = green;
        r.m.cpu.d[3] = blue;
        CHECK_EQ(r.call(g_graphics.graphics_base(), graphics_lvo::SetRGB4), ExitReason::Halt);
    };
    set_rgb4(3, 15, 15, 15);
    set_rgb4(2, 0, 0, 5);
    CHECK_EQ(nearest_screen_pen(r, 255, 255, 255), 3u);
    r.workbench.refresh_patterns();
    CHECK_EQ(r.window_pixel(root.window, root.inner_left + 20, root.inner_top + 300), 3u);
    CHECK_EQ(r.window_pixel(root.window, root.inner_left + 21, root.inner_top + 300), 1u);
    CHECK(r.workbench.quit());
}

// A reset into a mode of another format makes the picture again for it.
void a_reset_to_another_format_makes_the_picture_again() {
    display_modes::configure_hombre(640, 400, 8u << 20);
    Rig r(test_files(), {}, 1, 8, 400);
    make_env_sys(r);
    const auto pixel = [](u32 x, u32 y) {
        return ((x * 255 / 31) << 16) | ((y * 255 / 15) << 8) | ((x + y) * 255 / 46);
    };
    write_env_file("RAM:True.ilbm", true_colour_ilbm(32, 16, pixel));
    write_env_file("ENV:Sys/WBPattern.prefs", picture_prefs("RAM:True.ilbm"));
    const std::vector<u8> rgba = true_colour_rgba(32, 16, pixel);
    r.workbench.open_desktop();
    CHECK(g_graphics.deep(r.screen + sc_BitMap) == nullptr);
    check_picture_box(r, r.workbench.window(Workbench::kRootWindow), rgba, 32, 16, 32, 300,
                      40, 4);

    // IPrefs sends an ARGB32 mode and resets the Workbench.
    r.put32(kData, screen_mode(ScreenKind::Argb32));
    r.put16(kData + 4, 640);
    r.put16(kData + 6, 400);
    r.put16(kData + 8, 24);
    r.put16(kData + 10, 3);
    r.m.cpu.a[0] = kData;
    r.m.cpu.d[0] = 12;
    r.m.cpu.d[1] = 1;
    r.result(g_intuition.intuition_base(), intuition_lvo::SetIPrefs);
    r.m.cpu.a[0] = 0;
    CHECK_EQ(r.result(g_intuition.intuition_base(), intuition_lvo::CloseWorkBench), 1u);
    r.m.cpu.a[0] = 0;
    CHECK_EQ(r.result(g_intuition.intuition_base(), intuition_lvo::OpenWorkBench), r.screen);
    const DeepBitmap* deep = g_graphics.deep(r.screen + sc_BitMap);
    CHECK(deep != nullptr);
    CHECK(deep->fmt == PixFmt::Argb32);
    check_picture_box(r, r.workbench.window(Workbench::kRootWindow), rgba, 32, 16, 32, 300,
                      40, 4);
    CHECK(r.workbench.quit());
    display_modes::configure_hombre(0, 0, 0);
}

// WBPattern's prefs naming a picture for the root window and one for the
// drawers.
std::vector<u8> two_picture_prefs(const std::string& root, const std::string& drawer) {
    std::vector<u8> f = picture_prefs(root);
    const std::vector<u8> second = picture_prefs(drawer);
    // The second file's PTRN chunk, its which made WBP_DRAWER.
    std::vector<u8> chunk(second.begin() + 12, second.end());
    chunk[8 + 17] = 1;
    f.insert(f.end(), chunk.begin(), chunk.end());
    const u32 size = static_cast<u32>(f.size()) - 8;
    for (int i = 0; i < 4; ++i) {
        f[4 + i] = static_cast<u8>(size >> ((3 - i) * 8));
    }
    return f;
}

// A drawer window shows the drawers' picture, the root window its own.
void a_drawer_window_shows_the_drawers_picture() {
    Rig r(test_files(), {}, 1, 8, 400);
    make_env_sys(r);
    write_env_file("RAM:Stripes.ilbm", stripe_ilbm());
    write_env_file("RAM:Drawer.png", rgba_png(16, 16, clear_corner_pixel));
    write_env_file("ENV:Sys/WBPattern.prefs",
                   two_picture_prefs("RAM:Stripes.ilbm", "RAM:Drawer.png"));
    r.workbench.open_desktop();
    CHECK(logged("workbench: backdrop picture RAM:Stripes.ilbm"));
    CHECK(logged("workbench: backdrop picture RAM:Drawer.png"));
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    const u32 disk = r.find_window("HombreTest:");
    CHECK(disk != Workbench::kNoWindow);
    const Workbench::DrawerWindow& drawer = r.workbench.window(disk);
    const std::vector<u8> rgba = encoded_pixels(rgba_png(16, 16, clear_corner_pixel), 16, 16);
    // The bottom right of the inner area, below and right of the icons.
    const u32 left = static_cast<u32>(drawer.inner_width) - 34;
    const u32 top = static_cast<u32>(drawer.inner_height) - 20;
    check_picture_box(r, drawer, rgba, 16, 16, left, top, 32, 18);
    const Workbench::DrawerWindow& root = r.workbench.window(Workbench::kRootWindow);
    CHECK_EQ(r.window_pixel(root.window, root.inner_left + 20, root.inner_top + 300),
             nearest_screen_pen(r, 255, 255, 255));
    CHECK(r.workbench.quit());
}

// Painting a small part of the backdrop, away from the picture's corner,
// lays the pixels a full paint lays: each tile is blitted from the offset
// the part starts at.
void a_small_repaint_lays_the_tiles_a_full_paint_lays(ScreenKind kind) {
    const u32 mode_id = screen_mode(kind);
    if (mode_id != 0) {
        display_modes::configure_hombre(640, 400, 8u << 20);
    }
    Rig r(test_files(), {}, 1, 8, 400, mode_id);
    make_env_sys(r);
    // Wider and taller than the icon, so that its box starts inside a tile.
    const auto pixel = [](u32 x, u32 y) {
        return ((x * 3) << 16) | ((y * 5) << 8) | ((x * 7 + y * 11) & 0xFF);
    };
    constexpr u32 kWidth = 77;
    constexpr u32 kHeight = 45;
    write_env_file("RAM:Big.ilbm", true_colour_ilbm(kWidth, kHeight, pixel));
    write_env_file("ENV:Sys/WBPattern.prefs", picture_prefs("RAM:Big.ilbm"));
    const std::vector<u8> rgba = true_colour_rgba(kWidth, kHeight, pixel);
    r.workbench.open_desktop();
    CHECK(logged("workbench: backdrop picture RAM:Big.ilbm"));
    const Workbench::DrawerWindow& root = r.workbench.window(Workbench::kRootWindow);
    check_picture_box(r, root, rgba, kWidth, kHeight, 20, 290, 160, 30);
    const Workbench::IconEntry icon = r.workbench.icon(r.find_icon("HombreTest"));
    CHECK(icon.left % static_cast<i32>(kWidth) != 0);
    CHECK(icon.top % static_cast<i32>(kHeight) != 0);
    auto around = [&]() {
        std::vector<u32> values;
        for (i32 y = icon.top - 8; y < icon.top + icon.height + 24; ++y) {
            for (i32 x = icon.left - 40; x < icon.left + icon.width + 8; ++x) {
                values.push_back(r.window_value(root.window, root.inner_left + x,
                                                root.inner_top + y));
            }
        }
        return values;
    };
    const std::vector<u32> full = around();
    r.click(0, icon.left + 3, icon.top + 3);
    CHECK(around() != full);
    r.click(0, 20, 300);
    CHECK(around() == full);
    CHECK(r.workbench.quit());
    if (mode_id != 0) {
        display_modes::configure_hombre(0, 0, 0);
    }
}

void a_reset_closes_and_reopens_the_windows() {
    Rig r;
    r.workbench.open_desktop();
    CHECK(r.workbench.has_window(Workbench::kRootWindow));
    CHECK_EQ(r.get32(r.workbench.window(0).window + wd_Flags) & WFLG_WBENCHWINDOW,
             WFLG_WBENCHWINDOW);

    const u32 volume = r.find_icon("HombreTest");
    CHECK(volume != Workbench::kNoIcon);
    r.workbench.open_icon(0, volume);
    const u32 drawer = r.find_window("HombreTest:");
    CHECK(drawer != Workbench::kNoWindow);
    const u32 window = r.workbench.window(drawer).window;
    CHECK_EQ(r.get32(window + wd_Flags) & WFLG_WBENCHWINDOW, WFLG_WBENCHWINDOW);
    const u32 left = r.get16(window + wd_LeftEdge);
    const u32 top = r.get16(window + wd_TopEdge);
    const u32 width = r.get16(window + wd_Width);
    const u32 height = r.get16(window + wd_Height);

    CHECK(r.workbench.close_for_reset());
    CHECK(r.workbench.windows().empty());
    CHECK_EQ(r.find_window("HombreTest:"), Workbench::kNoWindow);

    r.workbench.open_after_reset();
    CHECK(r.workbench.has_window(Workbench::kRootWindow));
    CHECK_EQ(r.get32(r.workbench.window(0).window + wd_Flags) & WFLG_WBENCHWINDOW,
             WFLG_WBENCHWINDOW);
    const u32 reopened = r.find_window("HombreTest:");
    CHECK(reopened != Workbench::kNoWindow);
    const u32 again = r.workbench.window(reopened).window;
    CHECK_EQ(r.get16(again + wd_LeftEdge), left);
    CHECK_EQ(r.get16(again + wd_TopEdge), top);
    CHECK_EQ(r.get16(again + wd_Width), width);
    CHECK_EQ(r.get16(again + wd_Height), height);
    CHECK_EQ(r.get32(again + wd_Flags) & WFLG_WBENCHWINDOW, WFLG_WBENCHWINDOW);
}

// Resets with a drawer open leave the memory as it was.
void resets_give_back_their_memory() {
    Rig r;
    r.workbench.open_desktop();
    const u32 volume = r.find_icon("HombreTest");
    r.workbench.open_icon(0, volume);
    CHECK(r.workbench.close_for_reset());
    r.workbench.open_after_reset();
    const u32 before = r.free_bytes();
    for (int i = 0; i < 5; ++i) {
        CHECK(r.workbench.close_for_reset());
        r.workbench.open_after_reset();
    }
    CHECK_EQ(r.free_bytes(), before);
}

// A disk whose root holds count drawers, Many0 and on, each with one icon.
std::vector<AdfFile> drawer_files(u32 count) {
    const i32 nowhere = static_cast<i32>(kNoIconPosition);
    std::vector<AdfFile> files = test_files();
    for (u32 i = 0; i < count; ++i) {
        const std::string name = "Many" + std::to_string(i);
        files.push_back({name + ".info", drawer_icon_info(nowhere, nowhere, 0, 0, 0, 0)});
        files.push_back({name + "/Item.info", icon_info(kWBTool, nowhere, nowhere)});
    }
    return files;
}

// The window of the drawer opened from the window of the disk, or kNoWindow.
u32 open_drawer_named(Rig& r, u32 disk_window, const std::string& name) {
    r.workbench.open_icon(disk_window, r.find_icon_in(disk_window, name));
    return r.find_window("HombreTest:" + name);
}

// A task for the rig to run the desktop in, as the Workbench task does, so
// the signal bits its ports take can be read from the task.
u32 enter_task(Rig& r) {
    const u32 task = g_exec.raw_alloc(TC_SIZE, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(task != 0);
    r.put8(task + LN_TYPE, NT_TASK);
    r.put32(task + TC_SIGALLOC, 0x0000FFFF);
    g_exec.set_this_task(task);
    return task;
}

void more_drawers_open_than_the_old_table_held() {
    constexpr u32 kDrawers = 20;
    Rig r(drawer_files(kDrawers));
    const u32 task = enter_task(r);
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    const u32 disk = r.find_window("HombreTest:");
    CHECK(disk != Workbench::kNoWindow);
    // The windows share one port: more of them take no more signal bits.
    const u32 signals = r.get32(task + TC_SIGALLOC);

    std::vector<u32> drawers;
    std::vector<u32> windows;
    for (u32 i = 0; i < kDrawers; ++i) {
        drawers.push_back(open_drawer_named(r, disk, "Many" + std::to_string(i)));
        CHECK(drawers.back() != Workbench::kNoWindow);
        CHECK(r.find_icon_in(drawers.back(), "Item") != Workbench::kNoIcon);
        windows.push_back(r.workbench.window(drawers.back()).window);
    }
    // The root window, the disk's drawer and the others.
    CHECK_EQ(r.workbench.windows().size(), 2 + kDrawers);
    CHECK_EQ(r.get32(task + TC_SIGALLOC), signals);
    for (const u32 window : windows) {
        CHECK_EQ(r.get32(window + wd_UserPort), r.workbench.window_port());
    }

    // Each drawer opens a step below and right of the one before, and the
    // steps start over after seven.
    for (u32 i = 0; i < kDrawers; ++i) {
        CHECK_EQ(r.get16(windows[i] + wd_LeftEdge), 40u + 20u * ((i + 1) % 7));
    }

    // Closing some leaves the others as they were: an id names its window,
    // and the record it holds stays where it is.
    const Workbench::DrawerWindow& kept = r.workbench.window(drawers[1]);
    const Workbench::IconEntry& kept_icon = r.workbench.icon(r.find_icon_in(drawers[1], "Item"));
    u32 closed_count = 0;
    for (u32 i = 0; i < kDrawers; i += 3) {
        r.workbench.close_drawer(drawers[i]);
        ++closed_count;
    }
    for (u32 i = 0; i < kDrawers; ++i) {
        const bool closed = i % 3 == 0;
        CHECK_EQ(r.workbench.has_window(drawers[i]), !closed);
        CHECK_EQ(r.find_icon_in(drawers[i], "Item") == Workbench::kNoIcon, closed);
        if (!closed) {
            CHECK_EQ(r.workbench.window(drawers[i]).window, windows[i]);
        }
    }
    CHECK(&r.workbench.window(drawers[1]) == &kept);
    CHECK(&r.workbench.icon(kept_icon.id) == &kept_icon);

    // A drawer opened again is a new window, and a reset reopens the drawers
    // in the order they were opened.
    const u32 again = open_drawer_named(r, disk, "Many0");
    CHECK(again != Workbench::kNoWindow);
    CHECK(again > drawers.back());
    auto open_paths = [&]() {
        std::vector<std::string> paths;
        for (const Workbench::DrawerWindow& w : r.workbench.windows()) {
            if (w.id != Workbench::kRootWindow) {
                paths.push_back(w.path);
            }
        }
        return paths;
    };
    const std::vector<std::string> before = open_paths();
    // The disk's drawer, the drawers still open and the one opened again.
    CHECK_EQ(before.size(), 1 + (kDrawers - closed_count) + 1);
    CHECK(r.workbench.close_for_reset());
    CHECK(r.workbench.windows().empty());
    r.workbench.open_after_reset();
    CHECK(open_paths() == before);
    CHECK_EQ(r.get32(task + TC_SIGALLOC), signals);
}

void no_window_is_left_once_the_table_is_full() {
    Rig r(drawer_files(Workbench::kMaxWindows));
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    const u32 disk = r.find_window("HombreTest:");
    // The root window and the disk's drawer take two of the places.
    const u32 room = Workbench::kMaxWindows - 2;
    std::vector<u32> drawers;
    for (u32 i = 0; i < Workbench::kMaxWindows; ++i) {
        drawers.push_back(open_drawer_named(r, disk, "Many" + std::to_string(i)));
    }
    CHECK_EQ(r.workbench.windows().size(), Workbench::kMaxWindows);
    for (u32 i = 0; i < Workbench::kMaxWindows; ++i) {
        CHECK_EQ(drawers[i] != Workbench::kNoWindow, i < room);
    }
    CHECK_EQ(logged_count("workbench: no window left for Many" + std::to_string(room)), 1u);

    // A closed drawer makes room for the next.
    r.workbench.close_drawer(drawers[0]);
    CHECK(open_drawer_named(r, disk, "Many" + std::to_string(room)) != Workbench::kNoWindow);
    CHECK_EQ(r.workbench.windows().size(), Workbench::kMaxWindows);
}

void a_drawer_shows_more_icons_than_the_old_table_held() {
    constexpr u32 kEntries = 150;
    constexpr usize kOldTable = 96;
    const i32 nowhere = static_cast<i32>(kNoIconPosition);
    std::vector<AdfFile> files = test_files();
    files.push_back({"Crowd.info", drawer_icon_info(nowhere, nowhere, 30, 50, 300, 120)});
    for (u32 i = 0; i < kEntries; ++i) {
        files.push_back({"Crowd/E" + std::to_string(i) + ".info",
                         icon_info(kWBTool, nowhere, nowhere)});
    }
    Rig r(files);
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    const u32 disk = r.find_window("HombreTest:");
    r.workbench.open_icon(disk, r.find_icon_in(disk, "Crowd"));
    const u32 crowd = r.find_window("HombreTest:Crowd");
    CHECK(crowd != Workbench::kNoWindow);

    u32 shown = 0;
    u32 newest = 0;
    for (const Workbench::IconEntry& icon : r.workbench.icons()) {
        shown += icon.owner == crowd ? 1 : 0;
        newest = icon.id > newest ? icon.id : newest;
        CHECK(&r.workbench.icon(icon.id) == &icon);
    }
    CHECK_EQ(shown, kEntries);
    CHECK(r.workbench.icons().size() > kOldTable);

    // A rescan gives the icons back and makes them again under new ids.
    r.rescan("HombreTest:Crowd");
    shown = 0;
    for (const Workbench::IconEntry& icon : r.workbench.icons()) {
        if (icon.owner == crowd) {
            ++shown;
            CHECK(icon.id > newest);
        }
    }
    CHECK_EQ(shown, kEntries);

    // Icons of another window coming and going leave an icon where it is.
    const Workbench::IconEntry& kept = r.workbench.icon(r.find_icon_in(crowd, "E7"));
    r.workbench.open_icon(disk, r.find_icon_in(disk, "Tools"));
    const u32 tools = r.find_window("HombreTest:Tools");
    CHECK(tools != Workbench::kNoWindow);
    r.workbench.close_drawer(tools);
    CHECK_EQ(r.find_icon_in(tools, "Tool"), Workbench::kNoIcon);
    CHECK(&r.workbench.icon(kept.id) == &kept);
    CHECK(std::string(kept.name) == "E7");
}

void more_applications_register_than_the_old_table_held() {
    Rig r;
    r.workbench.open_desktop();
    std::vector<u32> handles;
    for (u32 i = 0; i < Workbench::kMaxApps; ++i) {
        handles.push_back(r.workbench.add_app_window(i, 0, 0, 0, 0));
        CHECK(handles.back() != 0);
    }
    CHECK_EQ(r.workbench.apps().size(), Workbench::kMaxApps);
    CHECK_EQ(logged_count("workbench: application table full"), 0u);

    // A full table refuses another registration, until one is removed.
    CHECK_EQ(r.workbench.add_app_window(1, 0, 0, 0, 0), 0u);
    CHECK_EQ(logged_count("workbench: application table full"), 1u);
    CHECK(r.workbench.remove_app_window(handles[500]));
    CHECK_EQ(r.workbench.apps().size(), Workbench::kMaxApps - 1);
    const u32 again = r.workbench.add_app_window(2, 0, 0, 0, 0);
    CHECK(again != 0);
    CHECK_EQ(r.workbench.apps().size(), Workbench::kMaxApps);

    // Every other handle still names its own registration.
    for (u32 i = 0; i < Workbench::kMaxApps; ++i) {
        if (i != 500) {
            CHECK(r.workbench.remove_app_window(handles[i]));
        }
    }
    CHECK(r.workbench.remove_app_window(again));
    CHECK(r.workbench.apps().empty());
}

void several_programs_run_at_once() {
    Rig r;
    r.workbench.open_desktop();
    Workbench::IconEntry icon;
    std::strcpy(icon.file, "Tiny");
    std::strcpy(icon.name, "Tiny");
    icon.stack_size = 4096;
    constexpr u32 kPrograms = 4;
    for (u32 i = 0; i < kPrograms; ++i) {
        CHECK(r.workbench.start_tool(icon, "HombreTest:Tools"));
    }
    CHECK_EQ(r.workbench.tools().size(), kPrograms);
    std::vector<Workbench::RunningTool> started;
    for (const Workbench::RunningTool& tool : r.workbench.tools()) {
        started.push_back(tool);
    }

    // The reply to one message ends that program and no other.
    CHECK(r.workbench.tool_reply(started[1].message));
    CHECK(!g_dos.unlock_path(started[1].locks[0].lock));
    CHECK_EQ(r.workbench.tools().size(), kPrograms - 1);

    // So does a program that ends without a reply.
    r.m.cpu.a[1] = started[0].process;
    CHECK_EQ(r.call(g_exec.exec_base(), exec_lvo::RemTask), ExitReason::Halt);
    r.workbench.reap_tools();
    CHECK(!g_dos.unlock_path(started[0].locks[0].lock));
    CHECK_EQ(r.workbench.tools().size(), kPrograms - 2);
    CHECK_EQ(r.workbench.tools()[0].message, started[2].message);
    CHECK_EQ(r.workbench.tools()[1].message, started[3].message);

    CHECK(r.workbench.tool_reply(started[3].message));
    CHECK(r.workbench.tool_reply(started[2].message));
    CHECK(r.workbench.tools().empty());
}

// The pens of the window's inner area, row by row.
std::vector<u32> inner_pens(Rig& r, u32 window_index) {
    const Workbench::DrawerWindow& w = r.workbench.window(window_index);
    std::vector<u32> pens;
    for (i32 y = w.inner_top; y < w.inner_top + w.inner_height; ++y) {
        for (i32 x = w.inner_left; x < w.inner_left + w.inner_width; ++x) {
            pens.push_back(r.window_pixel(w.window, x, y));
        }
    }
    return pens;
}

void a_drawer_zooms_to_a_small_box_and_back_with_its_icons_in_place() {
    Rig r;
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    const u32 root = r.find_window("HombreTest:");
    r.workbench.open_icon(root, r.find_icon_in(root, "Tools"));
    const u32 tools = r.find_window("HombreTest:Tools");
    CHECK(tools != Workbench::kNoWindow);
    const u32 window = r.workbench.window(tools).window;
    const u32 flags = r.get32(window + wd_Flags);
    CHECK_EQ(flags & WFLG_HASZOOM, WFLG_HASZOOM);
    const u32 tool = r.find_icon("Tool");
    const u32 put = r.find_icon("Put");
    const Workbench::DrawerWindow before = r.workbench.window(tools);
    const std::vector<u32> shown = inner_pens(r, tools);

    // The small box is at the drawer's place, wide enough for its title and
    // the bar buttons and no higher than the drawer's smallest size and the
    // title bar and bottom border need.
    click_zoom(r, window);
    const i32 small_width = static_cast<i32>(r.get16(window + wd_Width));
    const i32 small_height = static_cast<i32>(r.get16(window + wd_Height));
    const u8 title[] = {'T', 'o', 'o', 'l', 's'};
    const i32 fit = chrome::title_bar_width(
        static_cast<i32>(g_graphics.text_width(g_intuition.font_of_screen(r.screen), title, 5)),
        flags);
    CHECK_EQ(r.get16(window + wd_LeftEdge), 30u);
    CHECK_EQ(r.get16(window + wd_TopEdge), 50u);
    CHECK(small_width >= fit && small_width < 300);
    CHECK(small_height >= chrome::Metrics{}.border_top() +
                              static_cast<i32>(chrome::kSizeBorderBottom) &&
          small_height < 120);
    // The desktop measured it again and kept every icon where it was.
    const Workbench::DrawerWindow& zoomed = r.workbench.window(tools);
    CHECK_EQ(zoomed.inner_width, small_width - zoomed.inner_left -
                                     static_cast<i32>(r.get8(window + wd_BorderRight)));
    CHECK(zoomed.inner_width < before.inner_width);
    CHECK(zoomed.inner_height < before.inner_height);
    CHECK_EQ(r.workbench.icon(tool).left, 100);
    CHECK_EQ(r.workbench.icon(tool).top, 40);
    CHECK_EQ(r.workbench.icon(put).left, 20);
    CHECK_EQ(r.workbench.icon(put).top, 100);

    // Back in the box it had, the window shows what it showed.
    click_zoom(r, window);
    CHECK_EQ(r.get16(window + wd_LeftEdge), 30u);
    CHECK_EQ(r.get16(window + wd_TopEdge), 50u);
    CHECK_EQ(r.get16(window + wd_Width), 300u);
    CHECK_EQ(r.get16(window + wd_Height), 120u);
    CHECK_EQ(r.workbench.window(tools).inner_width, before.inner_width);
    CHECK_EQ(r.workbench.window(tools).inner_height, before.inner_height);
    CHECK_EQ(r.workbench.icon(tool).left, 100);
    CHECK_EQ(r.workbench.icon(tool).top, 40);
    CHECK_EQ(r.workbench.icon(put).left, 20);
    CHECK_EQ(r.workbench.icon(put).top, 100);
    CHECK(inner_pens(r, tools) == shown);
}

void the_root_window_has_a_zoom_gadget_only_when_it_is_not_a_backdrop() {
    Rig r;
    r.workbench.open_desktop();
    CHECK(r.workbench.backdrop());
    CHECK_EQ(r.get32(r.workbench.window(Workbench::kRootWindow).window + wd_Flags) & WFLG_HASZOOM,
             0u);
    r.workbench.set_backdrop(false);
    CHECK(!r.workbench.backdrop());
    CHECK_EQ(r.get32(r.workbench.window(Workbench::kRootWindow).window + wd_Flags) & WFLG_HASZOOM,
             WFLG_HASZOOM);
}

// --- Window > Show -------------------------------------------------------

u32 show_parent(const Rig& r) {
    const u32 window_menu = r.get32(r.workbench.menu() + mu_NextMenu);
    u32 item = r.get32(window_menu + mu_FirstItem);
    for (u32 i = 0; i < 7; ++i) {
        item = r.get32(item + mi_NextItem);
    }
    return item;
}

u32 show_entry(const Rig& r, u32 index) {
    u32 item = r.get32(show_parent(r) + mi_SubItem);
    for (u32 i = 0; i < index; ++i) {
        item = r.get32(item + mi_NextItem);
    }
    return item;
}

constexpr u32 show_pick(u32 sub) { return 1 | (7 << 5) | (sub << 11); }

u32 view_entry(const Rig& r, u32 sub) {
    const u32 window_menu = r.get32(r.workbench.menu() + mu_NextMenu);
    u32 item = r.get32(window_menu + mu_FirstItem);
    for (u32 i = 0; i < 8; ++i) {
        item = r.get32(item + mi_NextItem);
    }
    item = r.get32(item + mi_SubItem);
    for (u32 i = 0; i < sub; ++i) {
        item = r.get32(item + mi_NextItem);
    }
    return item;
}

constexpr u32 view_pick(u32 sub) { return 1 | (8 << 5) | (sub << 11); }

u32 toolbar_entry(const Rig& r) {
    const u32 window_menu = r.get32(r.workbench.menu() + mu_NextMenu);
    u32 item = r.get32(window_menu + mu_FirstItem);
    for (u32 i = 0; i < kToolbarItem; ++i) {
        item = r.get32(item + mi_NextItem);
    }
    return item;
}

void the_show_menu_offers_only_icons_and_all_files() {
    Rig r;
    r.workbench.open_desktop();
    const u32 show = show_parent(r);
    CHECK(r.read_str(r.get32(r.get32(show + mi_ItemFill) + it_IText)) == "Show");
    CHECK_EQ(r.get16(show + mi_Flags) & ITEMENABLED, ITEMENABLED);
    const u32 only = r.get32(show + mi_SubItem);
    const u32 all = r.get32(only + mi_NextItem);
    CHECK(only != 0 && all != 0);
    CHECK(r.read_str(r.get32(r.get32(only + mi_ItemFill) + it_IText)) == "Only Icons");
    CHECK(r.read_str(r.get32(r.get32(all + mi_ItemFill) + it_IText)) == "All Files");
    CHECK_EQ(r.get32(all + mi_NextItem), 0u);
    for (u32 item : {only, all}) {
        const u16 flags = r.get16(item + mi_Flags);
        CHECK_EQ(flags & ITEMENABLED, ITEMENABLED);
        CHECK_EQ(flags & CHECKIT, CHECKIT);
        CHECK_EQ(flags & MENUTOGGLE, 0);
    }
    CHECK_EQ(r.get16(only + mi_Flags) & CHECKED, CHECKED);
    CHECK_EQ(r.get16(all + mi_Flags) & CHECKED, 0u);
    CHECK_EQ(r.get32(only + mi_MutualExclude), 2u);
    CHECK_EQ(r.get32(all + mi_MutualExclude), 1u);
}

void the_show_items_toggle_a_drawer_and_follow_the_active_window() {
    Rig r;
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    const u32 volume = r.find_window("HombreTest:");
    CHECK(volume != Workbench::kNoWindow);
    CHECK(!r.workbench.window(volume).show_all);
    CHECK_EQ(r.get16(show_entry(r, 0) + mi_Flags) & CHECKED, CHECKED);
    CHECK_EQ(r.get16(show_entry(r, 1) + mi_Flags) & CHECKED, 0u);
    CHECK_EQ(r.find_icon_in(volume, "S"), Workbench::kNoIcon);

    // All Files adds an icon for what has no .info, after the others and
    // in name order.
    r.workbench.menu_pick(volume, show_pick(1));
    CHECK(r.workbench.window(volume).show_all);
    CHECK_EQ(r.get16(show_entry(r, 0) + mi_Flags) & CHECKED, 0u);
    CHECK_EQ(r.get16(show_entry(r, 1) + mi_Flags) & CHECKED, CHECKED);
    const u32 s = r.find_icon_in(volume, "S");
    const u32 tiny2 = r.find_icon_in(volume, "Tiny2");
    const u32 utilities = r.find_icon_in(volume, "Utilities");
    CHECK(s != Workbench::kNoIcon && tiny2 != Workbench::kNoIcon &&
          utilities != Workbench::kNoIcon);
    CHECK(r.workbench.icon(s).plain);
    CHECK_EQ(r.workbench.icon(s).type, kWBDrawer);
    CHECK_EQ(r.workbench.icon(tiny2).type, kWBTool);
    CHECK_EQ(r.workbench.icon(utilities).type, kWBDrawer);
    // .info files are no files of their own.
    CHECK_EQ(r.find_icon_in(volume, "Disk"), Workbench::kNoIcon);
    CHECK_EQ(r.find_icon_in(volume, "Tools.info"), Workbench::kNoIcon);
    std::vector<std::string> plain_names;
    for (const Workbench::IconEntry& icon : r.workbench.icons()) {
        if (icon.owner != volume) {
            continue;
        }
        if (icon.plain) {
            plain_names.push_back(icon.name);
        } else {
            CHECK(plain_names.empty());
        }
    }
    CHECK(plain_names == std::vector<std::string>({"S", "Tiny2", "Utilities"}));
    // All Files fills rows across the window: the icons without a place
    // stay inside its width.
    for (const Workbench::IconEntry& icon : r.workbench.icons()) {
        if (icon.owner == volume && !icon.placed) {
            CHECK(icon.left + icon.width <= r.workbench.window(volume).inner_width);
        }
    }
    // The refilled window drew the new icon.
    const Workbench::DrawerWindow& w = r.workbench.window(volume);
    const Workbench::IconEntry& s_icon = r.workbench.icon(s);
    CHECK_EQ(r.window_pixel(w.window, w.inner_left + s_icon.left, w.inner_top + s_icon.top), 1u);

    // Picking the checked item changes nothing, the icons included.
    const usize before = r.workbench.icons().size();
    r.workbench.menu_pick(volume, show_pick(1));
    CHECK_EQ(r.workbench.icons().size(), before);
    CHECK_EQ(r.find_icon_in(volume, "S"), s);
    CHECK(r.workbench.window(volume).show_all);

    // Only Icons takes them away again.
    r.workbench.menu_pick(volume, show_pick(0));
    CHECK(!r.workbench.window(volume).show_all);
    CHECK_EQ(r.find_icon_in(volume, "S"), Workbench::kNoIcon);
    CHECK_EQ(r.get16(show_entry(r, 0) + mi_Flags) & CHECKED, CHECKED);
    r.workbench.menu_pick(volume, show_pick(1));

    // The root window always shows only icons, even when it is active and
    // All Files is picked.
    r.click(Workbench::kRootWindow, 2, 2);
    CHECK_EQ(r.get16(show_entry(r, 0) + mi_Flags) & CHECKED, CHECKED);
    // Intuition checks the picked item before the desktop sees the pick.
    const u32 root_only = show_entry(r, 0);
    const u32 root_all = show_entry(r, 1);
    r.put16(root_only + mi_Flags, r.get16(root_only + mi_Flags) & ~CHECKED);
    r.put16(root_all + mi_Flags, r.get16(root_all + mi_Flags) | CHECKED);
    r.workbench.menu_pick(Workbench::kRootWindow, show_pick(1));
    CHECK(!r.workbench.window(Workbench::kRootWindow).show_all);
    CHECK_EQ(r.get16(root_only + mi_Flags) & CHECKED, CHECKED);
    CHECK_EQ(r.get16(root_all + mi_Flags) & CHECKED, 0u);

    // Active again, the drawer's All Files shows.
    r.click(volume, 2, 2);
    CHECK_EQ(r.get16(show_entry(r, 1) + mi_Flags) & CHECKED, CHECKED);

    // A plain drawer opens, with the setting of the window it came from.
    const u32 s_again_id = r.find_icon_in(volume, "S");
    CHECK(s_again_id != Workbench::kNoIcon);
    const Workbench::IconEntry& s_again = r.workbench.icon(s_again_id);
    r.click(volume, s_again.left + 1, s_again.top + 1);
    r.click(volume, s_again.left + 1, s_again.top + 1);
    const u32 s_window = r.find_window("HombreTest:S");
    CHECK(s_window != Workbench::kNoWindow);
    CHECK(r.workbench.window(s_window).show_all);
    const u32 startup = r.find_icon_in(s_window, "Startup-Sequence");
    CHECK(startup != Workbench::kNoIcon);
    CHECK_EQ(r.workbench.icon(startup).type, kWBProject);
}

void the_icons_menu_follows_the_kind_of_icon() {
    Rig r;
    put_ram_project("Note");
    put_ram_trash(r);
    const TwoWindows w = open_tools_and_ram(r);
    constexpr u32 kDiskBits = kOpenBit | kInfoBit | kSnapshotBit | kUnsnapshotBit;
    click_icon(r, 0, r.find_icon_in(0, "HombreTest"));
    CHECK_EQ(icons_items_on(r), kDiskBits | kFormatBit);
    click_icon(r, 0, r.find_icon_in(0, "Ram Disk"));
    CHECK_EQ(icons_items_on(r), kDiskBits);
    // An item must be able to act on every selected icon.
    shift_click_icon(r, 0, r.find_icon_in(0, "HombreTest"));
    CHECK_EQ(icons_items_on(r), kDiskBits);

    constexpr u32 kKeptBits = kOpenBit | kCopyBit | kRenameBit | kInfoBit | kSnapshotBit |
                              kUnsnapshotBit;
    click_icon(r, w.ram, r.find_icon_in(w.ram, "Trashcan"));
    CHECK_EQ(icons_items_on(r), kKeptBits | kEmptyTrashBit);
    shift_click_icon(r, w.ram, r.find_icon_in(w.ram, "Note"));
    CHECK_EQ(icons_items_on(r), kKeptBits);

    CHECK(r.workbench.leave_out(w.ram, r.find_icon_in(w.ram, "Note")));
    click_icon(r, 0, r.find_icon_in(0, "Note"));
    CHECK_EQ(icons_items_on(r), kOpenBit | kPutAwayBit);

    u32 error = 0;
    const u8 byte = 'x';
    CHECK(g_dos.write_file("RAM:Bare", &byte, 1, error));
    r.workbench.menu_pick(w.ram, show_pick(1));
    click_icon(r, w.ram, r.find_icon_in(w.ram, "Bare"));
    CHECK_EQ(icons_items_on(r),
             kOpenBit | kCopyBit | kRenameBit | kInfoBit | kSnapshotBit | kDeleteBit);
}

// The labels of the Tools menu, a space between them.
std::string tools_labels(Rig& r) {
    u32 menu = r.workbench.menu();
    for (u32 i = 0; i < 3; ++i) {
        menu = r.get32(menu + mu_NextMenu);
    }
    CHECK(r.read_str(r.get32(menu + mu_MenuName)) == "Tools");
    std::string labels;
    for (u32 item = r.get32(menu + mu_FirstItem); item != 0; item = r.get32(item + mi_NextItem)) {
        CHECK_EQ(r.get16(item + mi_Flags) & ITEMENABLED, ITEMENABLED);
        labels += (labels.empty() ? "" : " ") +
                  r.read_str(r.get32(r.get32(item + mi_ItemFill) + it_IText));
    }
    return labels;
}

void app_menu_items_show_in_the_tools_menu() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    CHECK(tools_labels(r) == "ResetWB");
    r.workbench.menu_pick(w.ram, view_pick(1));
    const u32 before = r.free_bytes();
    const u32 text = r.str(kData + 0x500, "Pack");
    const u32 pack = r.workbench.add_app_menu_item(1, 0, text, 0, 0);
    // The text is the program's to reuse at once.
    const u32 unpack = r.workbench.add_app_menu_item(2, 0, r.str(text, "Unpack"), 0, 0);
    CHECK(pack != 0 && unpack != 0);
    r.workbench.pump();
    CHECK(tools_labels(r) == "ResetWB Pack Unpack");
    // Every window has the new strip, and its marks are as they were.
    for (const Workbench::DrawerWindow& window : r.workbench.windows()) {
        CHECK_EQ(r.get32(window.window + 28), r.workbench.menu());  // wd_MenuStrip
    }
    CHECK_EQ(r.get16(view_entry(r, 1) + mi_Flags) & CHECKED, CHECKED);
    CHECK_EQ(r.get16(r.get32(r.workbench.menu() + mu_FirstItem) + mi_Flags) & CHECKED, CHECKED);

    CHECK(r.workbench.remove_app_menu_item(pack));
    r.workbench.pump();
    CHECK(tools_labels(r) == "ResetWB Unpack");
    CHECK(r.workbench.remove_app_menu_item(unpack));
    r.workbench.pump();
    CHECK(tools_labels(r) == "ResetWB");
    CHECK_EQ(r.free_bytes(), before);

    // A menu numbers 63 items; the others wait for a place.
    std::vector<u32> handles;
    for (u32 i = 0; i < 70; ++i) {
        handles.push_back(r.workbench.add_app_menu_item(i, 0, r.str(text, "X"), 0, 0));
        CHECK(handles.back() != 0);
    }
    r.workbench.pump();
    CHECK_EQ(tools_labels(r).size(), std::strlen("ResetWB") + 62 * 2);
    for (const u32 handle : handles) {
        CHECK(r.workbench.remove_app_menu_item(handle));
    }

    // A desktop that quits before the menu is made again opens without them.
    CHECK(r.workbench.quit());
    r.workbench.open_desktop();
    CHECK(tools_labels(r) == "ResetWB");
}

// The number of the Tools menu's item.
u32 tools_pick(u32 item) { return 3 | (item << 5) | (31 << 11); }

void picking_an_app_menu_item_tells_its_application() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    make_tall(r, w);
    const u32 port = g_exec.create_port();
    const u32 text = r.str(kData + 0x500, "Pack");
    const u32 pack = r.workbench.add_app_menu_item(1, 0x11, text, port, 0);
    const u32 unpack = r.workbench.add_app_menu_item(2, 0x22, text, port, 0);
    r.workbench.pump();

    // Nothing selected.
    r.workbench.menu_pick(w.tools, tools_pick(1));
    u32 message = take_app_message(r, port, 9, 1, 0x11, 0);
    CHECK_EQ(r.get32(message + am_MouseX), 0u);
    CHECK(g_exec.reply_message(message));

    // The selected icons, in the order they were selected.
    click_icon(r, w.tools, r.find_icon_in(w.tools, "Proj"));
    shift_click_icon(r, w.tools, r.find_icon_in(w.tools, "Sub"));
    r.workbench.menu_pick(w.tools, tools_pick(2));
    message = take_app_message(r, port, 9, 2, 0x22, 2);
    CHECK(arg_drawer(r, message, 0) == "HombreTest:Tools");
    CHECK(arg_name(r, message, 0) == "Proj");
    CHECK(arg_drawer(r, message, 1) == "HombreTest:Tools/Sub");
    CHECK(arg_name(r, message, 1) == "");
    CHECK(g_exec.reply_message(message));

    // A pick from the old strip names the item it showed, or none.
    CHECK(r.workbench.remove_app_menu_item(pack));
    r.workbench.menu_pick(w.tools, tools_pick(1));
    CHECK_EQ(g_exec.get_message(port), 0u);
    r.workbench.menu_pick(w.tools, tools_pick(2));
    message = take_app_message(r, port, 9, 2, 0x22, 2);
    CHECK(g_exec.reply_message(message));
    r.workbench.pump();
    r.workbench.menu_pick(w.tools, tools_pick(1));
    message = take_app_message(r, port, 9, 2, 0x22, 2);
    CHECK(g_exec.reply_message(message));
    r.workbench.menu_pick(w.tools, tools_pick(2));
    CHECK_EQ(g_exec.get_message(port), 0u);

    CHECK(r.workbench.remove_app_menu_item(unpack));
    r.workbench.pump();
    CHECK(r.workbench.app_messages().empty());
    g_exec.delete_port(port);
}

// An AllocMem patch that, when the memory of an AppMessage without
// arguments is asked for, takes the registration back and makes another in
// the record it leaves.
struct Registrar {
    Workbench* workbench = nullptr;
    u32 taken = 0;  // the handle to give back
    u32 port = 0;   // the port of the registration made instead
    u32 made = 0;
};

void register_another_on_alloc(HombreCall* call, HombreRegs* regs, void* user) {
    constexpr u32 kAppMessageBytes = 86;
    Registrar& registrar = *static_cast<Registrar*>(user);
    if (regs->d[0] == kAppMessageBytes && registrar.made == 0) {
        CHECK(registrar.workbench->remove_app_menu_item(registrar.taken));
        registrar.made = registrar.workbench->add_app_window(2, 0x22, 0, registrar.port, 0);
    }
    hombre_patch_api(HOMBRE_PATCH_ABI)->call_old(call, regs);
}

void a_registration_replaced_while_its_message_is_made_keeps_its_own_values() {
    Rig r;
    r.workbench.open_desktop();
    const u32 port = g_exec.create_port();
    const u32 other_port = g_exec.create_port();
    const u32 item =
        r.workbench.add_app_menu_item(1, 0x11, r.str(kData + 0x500, "Pack"), port, 0);
    CHECK(item != 0);
    r.workbench.pump();

    Registrar registrar{&r.workbench, item, other_port, 0};
    const HombrePatchDesc desc{sizeof(HombrePatchDesc), g_exec.exec_base(),
                               -static_cast<i32>(exec_lvo::AllocMem), 0,
                               register_another_on_alloc, &registrar, "registrar"};
    u32 handle = 0;
    u32 old = 0;
    CHECK_EQ(hombre_patch_api(HOMBRE_PATCH_ABI)->install(&desc, &handle, &old), HOMBRE_OK);
    r.workbench.menu_pick(0, tools_pick(1));
    CHECK_EQ(hombre_patch_api(HOMBRE_PATCH_ABI)->remove(handle), HOMBRE_OK);

    // The message is the picked item's, not the new registration's.
    CHECK(registrar.made != 0);
    CHECK_EQ(r.workbench.apps().size(), 1u);
    const u32 message = take_app_message(r, port, 9, 1, 0x11, 0);
    CHECK_EQ(g_exec.get_message(other_port), 0u);
    CHECK(g_exec.reply_message(message));
    r.workbench.pump();
    CHECK(r.workbench.app_messages().empty());
    CHECK(r.workbench.remove_app_window(registrar.made));
    g_exec.delete_port(port);
    g_exec.delete_port(other_port);
}

void the_view_by_menu_switches_a_drawer_between_icons_and_lists() {
    Rig r;
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    const u32 volume = r.find_window("HombreTest:");
    CHECK(volume != Workbench::kNoWindow);
    CHECK_EQ(r.workbench.window(volume).view, 1u);
    CHECK_EQ(r.get16(view_entry(r, 0) + mi_Flags) & CHECKED, CHECKED);
    for (u32 i = 1; i < 5; ++i) {
        CHECK_EQ(r.get16(view_entry(r, i) + mi_Flags) & CHECKED, 0u);
    }

    // Name is the list view by name; a list keeps no icon places.
    r.workbench.menu_pick(volume, view_pick(1));
    CHECK_EQ(r.workbench.window(volume).view, 2u);
    CHECK_EQ(r.get16(view_entry(r, 0) + mi_Flags) & CHECKED, 0u);
    CHECK_EQ(r.get16(view_entry(r, 1) + mi_Flags) & CHECKED, CHECKED);
    for (u32 i = 2; i < 5; ++i) {
        CHECK_EQ(r.get16(view_entry(r, i) + mi_Flags) & CHECKED, 0u);
    }
    const u32 window_menu = r.get32(r.workbench.menu() + mu_NextMenu);
    u32 clean_up = r.get32(window_menu + mu_FirstItem);
    for (u32 i = 0; i < 5; ++i) {
        clean_up = r.get32(clean_up + mi_NextItem);
    }
    CHECK_EQ(r.get16(clean_up + mi_Flags) & ITEMENABLED, 0u);
    click_icon(r, volume, r.find_icon_in(volume, "Tools"));
    CHECK_EQ(icons_items_on(r),
             kOpenBit | kCopyBit | kRenameBit | kInfoBit | kLeaveOutBit | kDeleteBit);

    // Icon gives them back.
    r.workbench.menu_pick(volume, view_pick(0));
    CHECK_EQ(r.workbench.window(volume).view, 1u);
    CHECK_EQ(r.get16(view_entry(r, 0) + mi_Flags) & CHECKED, CHECKED);
    CHECK_EQ(r.get16(clean_up + mi_Flags) & ITEMENABLED, ITEMENABLED);
    // The refill dropped the selection.
    CHECK_EQ(icons_items_on(r), 0u);
    click_icon(r, volume, r.find_icon_in(volume, "Tools"));
    CHECK_EQ(icons_items_on(r) & (kSnapshotBit | kUnsnapshotBit), kSnapshotBit | kUnsnapshotBit);

    // A pick in the root window keeps its icons.
    r.click(0, 2, 2);
    r.workbench.menu_pick(0, view_pick(1));
    CHECK_EQ(r.workbench.window(0).view, 1u);
    CHECK_EQ(r.get16(view_entry(r, 0) + mi_Flags) & CHECKED, CHECKED);

    // The marks follow the active window, a drawer just opened included.
    r.click(volume, 2, 2);
    r.workbench.menu_pick(volume, view_pick(1));
    CHECK_EQ(r.get16(view_entry(r, 1) + mi_Flags) & CHECKED, CHECKED);
    r.workbench.open_icon(volume, r.find_icon_in(volume, "Tools"));
    const u32 tools = r.find_window("HombreTest:Tools");
    CHECK(tools != Workbench::kNoWindow);
    CHECK_EQ(r.workbench.window(tools).view, 2u);
    CHECK_EQ(r.get16(view_entry(r, 1) + mi_Flags) & CHECKED, CHECKED);
    r.workbench.menu_pick(tools, view_pick(0));
    CHECK_EQ(r.get16(view_entry(r, 0) + mi_Flags) & CHECKED, CHECKED);
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    r.click(volume, 2, 2);
    CHECK_EQ(r.get16(view_entry(r, 1) + mi_Flags) & CHECKED, CHECKED);
    r.click(tools, 2, 2);
    CHECK_EQ(r.get16(view_entry(r, 0) + mi_Flags) & CHECKED, CHECKED);

    // Clean Up in a list view leaves the rows where they are.
    r.workbench.menu_pick(tools, view_pick(1));
    const i32 before = r.workbench.icon(r.find_icon_in(tools, "Proj")).top;
    r.workbench.menu_pick(tools, 1 | (5 << 5));
    CHECK_EQ(r.workbench.icon(r.find_icon_in(tools, "Proj")).top, before);
}

// A drawer window opens without a toolbar, whatever the window it is opened
// from shows; Window > Toolbar is enabled for an active drawer and its check
// mark tells whether that window has one.
void drawers_open_without_a_toolbar() {
    Rig r;
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    const u32 volume = r.find_window("HombreTest:");
    CHECK(volume != Workbench::kNoWindow);
    const Workbench::DrawerWindow& w = r.workbench.window(volume);
    const u32 window = w.window;
    const i32 bar = static_cast<i32>(r.get8(r.screen + sc_BarHeight));
    CHECK_EQ(w.toolbar, 0u);
    CHECK_EQ(r.workbench.toolbar_gadget(volume, 0), 0u);
    CHECK_EQ(r.get8(window + wd_BorderTop), static_cast<u32>(bar + 1));
    CHECK_EQ(w.inner_top, bar + 1);
    CHECK_EQ(r.get16(window + wd_MinWidth), kMinimumDrawerWidth);
    CHECK_EQ(r.get16(window + wd_MinHeight), kMinimumDrawerHeight);
    // The scroll gadgets come first, the volume's gauge after them, and
    // nothing else.
    u32 last = r.get32(window + wd_FirstGadget);
    for (u32 i = 0; i < Workbench::kScrollGadgets; ++i) {
        last = r.get32(last + gg_NextGadget);
    }
    CHECK(last != 0);
    CHECK_EQ(last, w.gauge);
    CHECK_EQ(r.get32(last + gg_NextGadget), 0u);

    const u32 item = toolbar_entry(r);
    CHECK_EQ(r.get16(item + mi_Flags) & ITEMENABLED, ITEMENABLED);
    CHECK_EQ(r.get16(item + mi_Flags) & CHECKED, 0u);

    // A toolbar is the window's own: the drawer opened from it starts bare.
    r.workbench.menu_pick(volume, toolbar_pick());
    r.workbench.open_icon(volume, r.find_icon_in(volume, "Tools"));
    const u32 tools = r.find_window("HombreTest:Tools");
    CHECK(tools != Workbench::kNoWindow);
    CHECK_EQ(r.workbench.window(tools).toolbar, 0u);
    CHECK_EQ(r.get16(toolbar_entry(r) + mi_Flags) & CHECKED, 0u);

    // With the desktop active there is no drawer to act on.
    click_desktop(r);
    CHECK_EQ(r.get16(toolbar_entry(r) + mi_Flags) & ITEMENABLED, 0u);
    CHECK_EQ(r.get16(toolbar_entry(r) + mi_Flags) & CHECKED, 0u);
}

// Window > Toolbar gives the active drawer its strip and takes it away
// again: the border, the gadget list, the slider and the gauge follow, and
// a toolbar that goes leaves no memory behind.
void window_toolbar_toggles_the_active_drawer() {
    Rig r;
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    const u32 volume = r.find_window("HombreTest:");
    CHECK(volume != Workbench::kNoWindow);
    const i32 bar = static_cast<i32>(r.get8(r.screen + sc_BarHeight));
    const u32 window = r.workbench.window(volume).window;
    const u32 vert = r.workbench.scroll_gadget(volume, Workbench::kScrollVert);
    const u32 vert_top = r.get16(vert + gg_TopEdge);
    const u32 vert_height = r.get16(vert + gg_Height);
    const u32 height = r.get16(window + wd_Height);
    const i32 inner_height = r.workbench.window(volume).inner_height;

    // The first toolbar makes the images every toolbar shares, which stay.
    r.workbench.menu_pick(volume, toolbar_pick());
    const Workbench::DrawerWindow& on = r.workbench.window(volume);
    CHECK(on.toolbar != 0);
    CHECK_EQ(r.get8(window + wd_BorderTop), static_cast<u32>(bar + 25));
    CHECK_EQ(on.inner_top, bar + 25);
    CHECK_EQ(on.inner_height, inner_height - workbench_list::kToolbarRows);
    CHECK_EQ(r.get16(window + wd_Height), height);
    CHECK_EQ(r.get16(window + wd_MinWidth), 164u);
    CHECK_EQ(r.get16(window + wd_MinHeight), 80u);
    CHECK_EQ(r.get16(vert + gg_TopEdge), vert_top + workbench_list::kToolbarRows);
    CHECK_EQ(r.get16(vert + gg_Height), vert_height - workbench_list::kToolbarRows);
    CHECK_EQ(r.get16(toolbar_entry(r) + mi_Flags) & CHECKED, CHECKED);
    // The buttons follow the gauge and the gauge fits the taller border.
    CHECK_EQ(r.get32(on.gauge + gg_NextGadget), r.workbench.toolbar_gadget(volume, 0));
    CHECK_EQ(r.get16(on.gauge + gg_TopEdge), static_cast<u32>(bar + 25 + 2));
    CHECK_EQ(r.get16(on.gauge + gg_Height),
             height - static_cast<u32>(bar + 25 + 2) - chrome::kSizeBorderBottom);

    // Off gives the border, the slider and the list back as they were.
    r.workbench.menu_pick(volume, toolbar_pick());
    const Workbench::DrawerWindow& off = r.workbench.window(volume);
    CHECK_EQ(off.toolbar, 0u);
    CHECK_EQ(r.workbench.toolbar_gadget(volume, 0), 0u);
    CHECK_EQ(r.get8(window + wd_BorderTop), static_cast<u32>(bar + 1));
    CHECK_EQ(off.inner_top, bar + 1);
    CHECK_EQ(off.inner_height, inner_height);
    CHECK_EQ(r.get16(window + wd_MinWidth), kMinimumDrawerWidth);
    CHECK_EQ(r.get16(window + wd_MinHeight), kMinimumDrawerHeight);
    CHECK_EQ(r.get16(vert + gg_TopEdge), vert_top);
    CHECK_EQ(r.get16(vert + gg_Height), vert_height);
    u32 last = r.get32(window + wd_FirstGadget);
    for (u32 i = 0; i < Workbench::kScrollGadgets; ++i) {
        last = r.get32(last + gg_NextGadget);
    }
    CHECK_EQ(last, off.gauge);
    CHECK_EQ(r.get32(last + gg_NextGadget), 0u);
    CHECK_EQ(r.get16(toolbar_entry(r) + mi_Flags) & CHECKED, 0u);
    const u32 before = r.free_bytes();

    // A second toolbar takes and gives back its memory as the first did.
    r.workbench.menu_pick(volume, toolbar_pick());
    CHECK(r.workbench.window(volume).toolbar != 0);
    r.workbench.menu_pick(volume, toolbar_pick());
    CHECK_EQ(r.workbench.window(volume).toolbar, 0u);
    CHECK_EQ(r.free_bytes(), before);
}

// Window > Snapshot stores the toolbar in the drawer's icon as a TOOLBAR
// tool type, beside the other tool types; without a toolbar it takes the
// tool type away.
void a_window_snapshot_stores_the_toolbar() {
    const i32 nowhere = static_cast<i32>(kNoIconPosition);
    std::vector<std::string> types = {"KEEP=1", "OTHER=two", "TOOLBAR"};
    Rig r;
    r.make_dir("RAM:Typed");
    u32 error = 0;
    const std::vector<u8> info =
        drawer_icon_info(nowhere, nowhere, 40, 50, 300, 120, 0, 0, 0, 1, 0, &types);
    CHECK(g_dos.write_file("RAM:Typed.info", info.data(), static_cast<u32>(info.size()), error));
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("Ram Disk"));
    const u32 ram = r.find_window("Ram Disk:");
    CHECK(ram != Workbench::kNoWindow);
    r.workbench.open_icon(ram, r.find_icon_in(ram, "Typed"));
    const u32 typed = r.find_window("Ram Disk:Typed");
    CHECK(typed != Workbench::kNoWindow);
    const i32 bar = static_cast<i32>(r.get8(r.screen + sc_BarHeight));
    // The icon's tool type opened the window with a toolbar.
    CHECK(r.workbench.window(typed).toolbar != 0);
    CHECK_EQ(r.get8(r.workbench.window(typed).window + wd_BorderTop),
             static_cast<u32>(bar + 25));

    // Snapshotting with the toolbar off takes the tool type away and keeps
    // the other ones.
    r.workbench.menu_pick(typed, toolbar_pick());
    CHECK(r.workbench.snapshot_window(typed, false));
    u32 object = g_icon.load_object("RAM:Typed");
    CHECK(object != 0);
    CHECK(object_tool_types(r, object) == (std::vector<std::string>{"KEEP=1", "OTHER=two"}));
    g_icon.free_object(object);

    // The drawer opens without a toolbar again.
    r.workbench.close_drawer(typed);
    r.workbench.open_icon(ram, r.find_icon_in(ram, "Typed"));
    const u32 again = r.find_window("Ram Disk:Typed");
    CHECK(again != Workbench::kNoWindow);
    CHECK_EQ(r.workbench.window(again).toolbar, 0u);
    CHECK_EQ(r.get8(r.workbench.window(again).window + wd_BorderTop),
             static_cast<u32>(bar + 1));

    // Snapshotting with the toolbar on stores TOOLBAR last, and the drawer
    // opens with its toolbar again.
    r.workbench.menu_pick(again, toolbar_pick());
    CHECK(r.workbench.snapshot_window(again, false));
    object = g_icon.load_object("RAM:Typed");
    CHECK(object != 0);
    CHECK(object_tool_types(r, object) ==
          (std::vector<std::string>{"KEEP=1", "OTHER=two", "TOOLBAR"}));
    g_icon.free_object(object);
    r.workbench.close_drawer(again);
    r.workbench.open_icon(ram, r.find_icon_in(ram, "Typed"));
    const u32 last = r.find_window("Ram Disk:Typed");
    CHECK(last != Workbench::kNoWindow);
    CHECK(r.workbench.window(last).toolbar != 0);
    CHECK_EQ(r.get8(r.workbench.window(last).window + wd_BorderTop),
             static_cast<u32>(bar + 25));
}

void a_list_view_lays_out_rows_in_order() {
    Rig r;
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    const u32 volume = r.find_window("HombreTest:");
    r.workbench.open_icon(volume, r.find_icon_in(volume, "Tools"));
    const u32 tools = r.find_window("HombreTest:Tools");
    CHECK(tools != Workbench::kNoWindow);
    r.workbench.set_view(tools, 2);
    const i32 row = g_graphics.font_metrics(r.workbench.icon_font()).y_size + 2;
    const auto expect_order = [&](const char* const* names) {
        i32 width = 0;
        for (u32 i = 0; i < 8; ++i) {
            const Workbench::IconEntry& icon =
                r.workbench.icon(r.find_icon_in(tools, names[i]));
            CHECK_EQ(icon.top, 4 + static_cast<i32>(i) * row);
            CHECK_EQ(icon.left, 4);
            CHECK_EQ(icon.height, row);
            CHECK(!icon.placed);
            if (i == 0) {
                width = icon.width;
            }
            CHECK_EQ(icon.width, width);
        }
    };
    const char* const by_name[8] = {"Fake", "Free", "Lost", "Proj",
                                    "Put", "Sub", "Tool", "Up"};
    expect_order(by_name);
    CHECK(r.workbench.icon(r.find_icon_in(tools, "Proj")).facts.has_file);
    CHECK_EQ(r.workbench.icon(r.find_icon_in(tools, "Proj")).facts.size, 9u);
    CHECK(!r.workbench.icon(r.find_icon_in(tools, "Tool")).facts.has_file);
    CHECK(r.workbench.icon(r.find_icon_in(tools, "Sub")).facts.has_file);

    const char* const by_size[8] = {"Fake", "Sub", "Free", "Put",
                                    "Tool", "Lost", "Proj", "Up"};
    r.workbench.set_view(tools, 4);
    expect_order(by_size);
    r.workbench.set_view(tools, 5);
    expect_order(by_size);
}

void list_rows_select_open_and_scroll() {
    Rig r;
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    const u32 volume = r.find_window("HombreTest:");
    r.workbench.open_icon(volume, r.find_icon_in(volume, "Tools"));
    const u32 tools = r.find_window("HombreTest:Tools");
    CHECK(tools != Workbench::kNoWindow);
    r.workbench.set_view(tools, 2);
    // Wide enough for every column of the rows.
    g_intuition.size_window_to(r.workbench.window(tools).window, 400, 170);
    r.workbench.pump();
    const Workbench::DrawerWindow w = r.workbench.window(tools);
    const Workbench::IconEntry proj = r.workbench.icon(r.find_icon_in(tools, "Proj"));
    const Workbench::IconEntry sub = r.workbench.icon(r.find_icon_in(tools, "Sub"));
    native::Bus bus(r.m);
    chrome::DrawInfoPens drawinfo;
    sysimage::read_pens(bus, g_intuition.screen_draw_info(r.screen), drawinfo.pen);
    const u32 fill = drawinfo.pen[sysimage::FillPen];

    r.click(tools, proj.left + 3, proj.top + 3);
    CHECK(r.workbench.window(tools).clicks.is_selected(proj.id));
    const i32 right = w.inner_left + proj.left + proj.width - 1;
    const i32 middle = w.inner_top + proj.top;
    CHECK_EQ(r.window_pixel(w.window, right, middle), fill);
    // A click at the window's empty bottom lets the row go.
    r.click(tools, 150, w.inner_height - 4);
    CHECK(r.workbench.window(tools).clicks.selected().empty());
    CHECK(r.window_pixel(w.window, right, middle) != fill);

    // A drawer's row is written in the highlight pen, a project's in the
    // text pen.
    const auto row_pens = [&](const Workbench::IconEntry& icon, u32 pen) {
        u32 count = 0;
        for (i32 y = w.inner_top + icon.top; y < w.inner_top + icon.top + icon.height; ++y) {
            for (i32 x = w.inner_left + icon.left; x < w.inner_left + icon.left + icon.width;
                 ++x) {
                count += r.window_pixel(w.window, x, y) == pen ? 1 : 0;
            }
        }
        return count;
    };
    CHECK(row_pens(sub, drawinfo.pen[sysimage::HighlightTextPen]) > 0);
    CHECK_EQ(row_pens(sub, drawinfo.pen[sysimage::TextPen]), 0u);
    CHECK(row_pens(proj, drawinfo.pen[sysimage::TextPen]) > 0);
    CHECK_EQ(row_pens(proj, drawinfo.pen[sysimage::HighlightTextPen]), 0u);

    // Two clicks on its row open Sub, which takes the list view.
    click_icon(r, tools, r.find_icon_in(tools, "Sub"));
    click_icon(r, tools, r.find_icon_in(tools, "Sub"));
    const u32 sub_window = r.find_window("HombreTest:Tools/Sub");
    CHECK(sub_window != Workbench::kNoWindow);
    CHECK_EQ(r.workbench.window(sub_window).view, 2u);

    // More rows than a short window holds make the vertical slider travel.
    g_intuition.size_window_to(r.workbench.window(tools).window, 400, 80);
    r.workbench.pump();
    const u32 vert = r.workbench.scroll_gadget(tools, Workbench::kScrollVert);
    const u32 vert_info = r.get32(vert + gg_SpecialInfo);
    CHECK(r.get16(vert_info + pi_VertBody) < MAXBODY);
    r.workbench.scroll_by(tools, 0, 10);
    CHECK_EQ(r.workbench.window(tools).scroll_y, 10);

    // All Files adds a row for Tiny, the ten longs of its hunk.
    r.workbench.menu_pick(tools, show_pick(1));
    const u32 tiny = r.find_icon_in(tools, "Tiny");
    CHECK(tiny != Workbench::kNoIcon);
    const Workbench::IconEntry& tiny_icon = r.workbench.icon(tiny);
    CHECK(tiny_icon.facts.has_file);
    CHECK_EQ(tiny_icon.facts.size, 40u);
    char size[16]{};
    workbench_list::format_size(tiny_icon.type, tiny_icon.facts, size);
    CHECK(std::string(size) == "40");
}

void toolbar_buttons_follow_the_selection_and_act() {
    Rig r;
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    const u32 volume = r.find_window("HombreTest:");
    CHECK(volume != Workbench::kNoWindow);
    r.workbench.menu_pick(volume, toolbar_pick());
    const auto disabled = [&](u32 window, u32 button) {
        return r.get16(r.workbench.toolbar_gadget(window, button) + gg_Flags) &
               GFLG_DISABLED;
    };
    CHECK_EQ(disabled(volume, workbench_list::kParent), GFLG_DISABLED);

    r.workbench.open_icon(volume, r.find_icon_in(volume, "Tools"));
    const u32 tools = r.find_window("HombreTest:Tools");
    CHECK(tools != Workbench::kNoWindow);
    r.workbench.menu_pick(tools, toolbar_pick());
    CHECK_EQ(disabled(tools, workbench_list::kParent), 0u);
    CHECK_EQ(disabled(tools, workbench_list::kInformation), GFLG_DISABLED);
    CHECK_EQ(disabled(tools, workbench_list::kDelete), GFLG_DISABLED);
    const u32 tool = r.find_icon_in(tools, "Tool");
    click_icon(r, tools, tool);
    CHECK_EQ(disabled(tools, workbench_list::kInformation), 0u);
    CHECK_EQ(disabled(tools, workbench_list::kDelete), 0u);

    // A press on the strip between the buttons keeps the selection.
    const Workbench::DrawerWindow w = r.workbench.window(tools);
    const i32 left = static_cast<i16>(r.get16(w.window + wd_LeftEdge));
    const i32 top = static_cast<i16>(r.get16(w.window + wd_TopEdge));
    const i32 bar = static_cast<i32>(r.get8(r.screen + sc_BarHeight));
    click_at(r, {left + 27, top + bar + 12});
    CHECK(r.workbench.window(tools).clicks.is_selected(tool));
    r.click(tools, 170, 62);
    CHECK(!r.workbench.window(tools).clicks.is_selected(tool));
    CHECK_EQ(disabled(tools, workbench_list::kInformation), GFLG_DISABLED);
    CHECK_EQ(disabled(tools, workbench_list::kDelete), GFLG_DISABLED);

    // Parent opens the drawer above the window again.
    r.workbench.close_drawer(volume);
    click_at(r, r.toolbar_middle(tools, workbench_list::kParent));
    const u32 parent = r.find_window("HombreTest:");
    CHECK(parent != Workbench::kNoWindow);
    // Bring the Tools window back in front of it.
    r.workbench.open_icon(parent, r.find_icon_in(parent, "Tools"));

    // View List switches to the list and latches; a second click does
    // nothing.
    const u32 view_icons = r.workbench.toolbar_gadget(tools, workbench_list::kViewIcons);
    const u32 view_list = r.workbench.toolbar_gadget(tools, workbench_list::kViewList);
    CHECK_EQ(r.get32(view_icons + gg_GadgetRender), r.get32(view_icons + gg_SelectRender));
    const u32 list_plain = r.get32(view_list + gg_GadgetRender);
    CHECK(list_plain != r.get32(view_list + gg_SelectRender));
    click_at(r, r.toolbar_middle(tools, workbench_list::kViewList));
    CHECK_EQ(r.workbench.window(tools).view, 2u);
    CHECK_EQ(r.get16(view_entry(r, 1) + mi_Flags) & CHECKED, CHECKED);
    CHECK_EQ(r.get32(view_list + gg_GadgetRender), r.get32(view_list + gg_SelectRender));
    CHECK(r.get32(view_icons + gg_GadgetRender) != r.get32(view_icons + gg_SelectRender));
    click_at(r, r.toolbar_middle(tools, workbench_list::kViewList));
    CHECK_EQ(r.workbench.window(tools).view, 2u);
    click_at(r, r.toolbar_middle(tools, workbench_list::kViewIcons));
    CHECK_EQ(r.workbench.window(tools).view, 1u);
}

void toolbar_images_follow_a_theme_change() {
    Rig r(test_files(), {}, 1, 8);
    r.workbench.open_desktop();
    g_intuition.set_theme(chrome::Theme::Hombre);
    g_intuition.run_input();
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    const u32 volume = r.find_window("HombreTest:");
    CHECK(volume != Workbench::kNoWindow);
    r.workbench.menu_pick(volume, toolbar_pick());
    native::Bus bus(r.m);
    const auto verify_skin = [&](chrome::Skin skin) {
        chrome::DrawInfoPens drawinfo;
        sysimage::read_pens(bus, g_intuition.screen_draw_info(r.screen), drawinfo.pen);
        for (u32 button = 0; button < workbench_list::kButtons; ++button) {
            const u32 gadget = r.workbench.toolbar_gadget(volume, button);
            // The button of the current view stays pressed in.
            const bool latched =
                r.get32(gadget + gg_GadgetRender) == r.get32(gadget + gg_SelectRender);
            for (const bool down : {false, true}) {
                const bool pressed = down || latched;
                const u32 image =
                    r.get32(gadget + (down ? gg_SelectRender : gg_GadgetRender));
                const std::vector<u8> pens = image_pens(r, image);
                std::vector<u8> face(20 * 20);
                chrome::paint_toolbar_button(face.data(), 20, 20, pressed, skin, 8, drawinfo);
                const i32 inset = pressed ? 3 : 2;
                bool icon = false;
                for (i32 y = 0; y < 20; ++y) {
                    for (i32 x = 0; x < 20; ++x) {
                        const usize at = static_cast<usize>(y * 20 + x);
                        const bool covered =
                            x >= inset && x < inset + workbench_list::kIconSide &&
                            y >= inset && y < inset + workbench_list::kIconSide;
                        if (!covered) {
                            CHECK_EQ(static_cast<u32>(pens[at]), static_cast<u32>(face[at]));
                        } else if (pens[at] != face[at]) {
                            icon = true;
                        }
                    }
                }
                CHECK(icon);
            }
        }
    };
    verify_skin(chrome::Skin::Hombre);
    g_intuition.set_theme(chrome::Theme::OS4);
    g_intuition.run_input();
    verify_skin(chrome::Skin::OS4);
    g_intuition.set_theme(chrome::Theme::Hombre);
    g_intuition.run_input();
}

void a_drawer_opens_with_the_show_setting_in_its_icon() {
    const i32 nowhere = static_cast<i32>(kNoIconPosition);
    std::vector<AdfFile> files = test_files();
    files.push_back({"Wide.info", drawer_icon_info(nowhere, nowhere, 30, 50, 300, 120, 0, 0, 2)});
    files.push_back(
        {"Wide/Inner.info", drawer_icon_info(nowhere, nowhere, 30, 50, 300, 120, 0, 0, 0)});
    files.push_back({"Wide/Inner/Loose", text("plain")});
    files.push_back(
        {"Wide/Strict.info", drawer_icon_info(nowhere, nowhere, 30, 50, 300, 120, 0, 0, 1)});
    files.push_back({"Wide/Strict/Hidden", text("plain")});
    files.push_back({"Wide/Bare", text("plain")});
    Rig r(files);
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    const u32 volume = r.find_window("HombreTest:");
    r.workbench.open_icon(volume, r.find_icon_in(volume, "Wide"));
    const u32 wide = r.find_window("HombreTest:Wide");
    CHECK(wide != Workbench::kNoWindow);
    CHECK(r.workbench.window(wide).show_all);
    CHECK_EQ(r.get16(show_entry(r, 1) + mi_Flags) & CHECKED, CHECKED);
    CHECK(r.find_icon_in(wide, "Bare") != Workbench::kNoIcon);

    // 0 is the setting of the window it was opened from.
    r.workbench.open_icon(wide, r.find_icon_in(wide, "Inner"));
    const u32 inner = r.find_window("HombreTest:Wide/Inner");
    CHECK(inner != Workbench::kNoWindow);
    CHECK(r.workbench.window(inner).show_all);
    CHECK(r.find_icon_in(inner, "Loose") != Workbench::kNoIcon);

    // 1 is only icons, whatever the window it was opened from.
    r.workbench.open_icon(wide, r.find_icon_in(wide, "Strict"));
    const u32 strict = r.find_window("HombreTest:Wide/Strict");
    CHECK(strict != Workbench::kNoWindow);
    CHECK(!r.workbench.window(strict).show_all);
    CHECK(r.find_icon_in(strict, "Hidden") == Workbench::kNoIcon);
    CHECK_EQ(r.get16(show_entry(r, 1) + mi_Flags) & CHECKED, 0u);

    // Opened from the root, a drawer with 0 shows only icons.
    r.workbench.close_drawer(volume);
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    const u32 again = r.find_window("HombreTest:");
    r.workbench.open_icon(again, r.find_icon_in(again, "Tools"));
    const u32 tools = r.find_window("HombreTest:Tools");
    CHECK(tools != Workbench::kNoWindow);
    CHECK(!r.workbench.window(tools).show_all);
}

void a_drawer_opens_in_the_view_its_icon_keeps() {
    const i32 nowhere = static_cast<i32>(kNoIconPosition);
    Rig r;
    r.workbench.open_desktop();
    u32 error = 0;
    r.make_dir("RAM:Listed");
    r.make_dir("RAM:Listed/Inner");
    r.make_dir("RAM:Listed/Iconic");
    r.make_dir("RAM:Listed/Old");
    const auto write_info = [&](const char* path, const std::vector<u8>& info) {
        CHECK(g_dos.write_file(path, info.data(), static_cast<u32>(info.size()), error));
    };
    write_info("RAM:Listed.info",
               drawer_icon_info(nowhere, nowhere, 30, 50, 300, 120, 0, 0, 0, 1, 2));
    write_info("RAM:Listed/Inner.info",
               drawer_icon_info(nowhere, nowhere, 30, 50, 300, 120));
    write_info("RAM:Listed/Iconic.info",
               drawer_icon_info(nowhere, nowhere, 30, 50, 300, 120, 0, 0, 0, 1, 1));
    write_info("RAM:Listed/Old.info",
               drawer_icon_info(nowhere, nowhere, 30, 50, 300, 120, 0, 0, 0, 0, 0));
    const std::vector<u8> plain = text("a file");
    CHECK(g_dos.write_file("RAM:Listed/Inner/A", plain.data(),
                           static_cast<u32>(plain.size()), error));

    r.workbench.open_icon(0, r.find_icon("Ram Disk"));
    const u32 volume = r.find_window("Ram Disk:");
    CHECK(volume != Workbench::kNoWindow);
    r.workbench.open_icon(volume, r.find_icon_in(volume, "Listed"));
    const u32 listed = r.find_window("Ram Disk:Listed");
    CHECK(listed != Workbench::kNoWindow);
    CHECK_EQ(r.workbench.window(listed).view, 2u);

    // An icon that names no view of its own takes the window's.
    r.workbench.open_icon(listed, r.find_icon_in(listed, "Inner"));
    const u32 inner = r.find_window("Ram Disk:Listed/Inner");
    CHECK(inner != Workbench::kNoWindow);
    CHECK_EQ(r.workbench.window(inner).view, 2u);

    r.workbench.open_icon(listed, r.find_icon_in(listed, "Iconic"));
    const u32 iconic = r.find_window("Ram Disk:Listed/Iconic");
    CHECK(iconic != Workbench::kNoWindow);
    CHECK_EQ(r.workbench.window(iconic).view, 1u);

    // An icon without revision 1 data names no view either.
    r.workbench.open_icon(listed, r.find_icon_in(listed, "Old"));
    const u32 old = r.find_window("Ram Disk:Listed/Old");
    CHECK(old != Workbench::kNoWindow);
    CHECK_EQ(r.workbench.window(old).view, 2u);

    // A view picked for the window is the one the drawers inside it inherit.
    r.workbench.set_view(listed, 4);
    r.workbench.close_drawer(inner);
    r.workbench.open_icon(listed, r.find_icon_in(listed, "Inner"));
    const u32 inner_again = r.find_window("Ram Disk:Listed/Inner");
    CHECK(inner_again != Workbench::kNoWindow);
    CHECK_EQ(r.workbench.window(inner_again).view, 4u);

    // The root window keeps its icons.
    r.workbench.set_view(0, 2);
    CHECK_EQ(r.workbench.window(0).view, 1u);

    // A reset reopens the drawer in its own view.
    CHECK(r.workbench.close_for_reset());
    r.workbench.open_after_reset();
    const u32 listed_again = r.find_window("Ram Disk:Listed");
    CHECK(listed_again != Workbench::kNoWindow);
    CHECK_EQ(r.workbench.window(listed_again).view, 4u);

    // A snapshot stores the view; closing and opening reads it back.
    r.workbench.set_view(listed_again, 3);
    CHECK(r.workbench.snapshot_window(listed_again, false));
    r.workbench.close_drawer(listed_again);
    r.workbench.open_icon(0, r.find_icon("Ram Disk"));
    const u32 volume_again = r.find_window("Ram Disk:");
    CHECK(volume_again != Workbench::kNoWindow);
    r.workbench.open_icon(volume_again, r.find_icon_in(volume_again, "Listed"));
    const u32 listed_last = r.find_window("Ram Disk:Listed");
    CHECK(listed_last != Workbench::kNoWindow);
    CHECK_EQ(r.workbench.window(listed_last).view, 3u);
}

void a_window_snapshot_stores_the_show_setting() {
    Rig r;
    r.workbench.open_desktop();
    put_ram_project("Note");
    u32 error = 0;
    const u8 byte = 'x';
    CHECK(g_dos.write_file("RAM:Bare", &byte, 1, error));
    r.workbench.open_icon(0, r.find_icon("Ram Disk"));
    const u32 ram = r.find_window("Ram Disk:");
    CHECK(ram != Workbench::kNoWindow);
    r.workbench.menu_pick(ram, show_pick(1));
    CHECK(r.workbench.window(ram).show_all);
    CHECK(r.find_icon_in(ram, "Bare") != Workbench::kNoIcon);

    // Window > Snapshot > Window.
    r.workbench.menu_pick(ram, 1 | (6 << 5) | (0 << 11));
    u32 object = g_icon.load_object("RAM:Disk");
    CHECK(object != 0);
    u32 data = r.get32(object + do_DrawerData);
    CHECK(data != 0);
    CHECK_EQ(r.get32(data + dd_Flags), 2u);
    CHECK_EQ(r.get32(object + do_Gadget + gg_UserData) & 0xFF, 1u);
    g_icon.free_object(object);

    // The drawer opens again with the setting.
    r.workbench.close_drawer(ram);
    r.workbench.open_icon(0, r.find_icon_in(0, "Ram Disk"));
    const u32 again = r.find_window("Ram Disk:");
    CHECK(again != Workbench::kNoWindow);
    CHECK(r.workbench.window(again).show_all);
    CHECK(r.find_icon_in(again, "Bare") != Workbench::kNoIcon);

    // Only Icons snapshots as 1.
    r.workbench.menu_pick(again, show_pick(0));
    r.workbench.menu_pick(again, 1 | (6 << 5) | (0 << 11));
    object = g_icon.load_object("RAM:Disk");
    CHECK(object != 0);
    data = r.get32(object + do_DrawerData);
    CHECK(data != 0);
    CHECK_EQ(r.get32(data + dd_Flags), 1u);
    g_icon.free_object(object);
}

void an_old_style_drawer_icon_keeps_the_show_setting() {
    const i32 nowhere = static_cast<i32>(kNoIconPosition);
    Rig r;
    r.workbench.open_desktop();
    u32 error = 0;
    r.make_dir("RAM:Old");
    const std::vector<u8> old_info =
        drawer_icon_info(nowhere, nowhere, 30, 50, 300, 120, 0, 0, 0, 0);
    CHECK(g_dos.write_file("RAM:Old.info", old_info.data(), static_cast<u32>(old_info.size()),
                           error));
    const std::vector<u8> one_info = icon_info(kWBTool, 10, 10);
    CHECK(g_dos.write_file("RAM:Old/One.info", one_info.data(),
                           static_cast<u32>(one_info.size()), error));
    const std::vector<u8> bare = text("plain");
    CHECK(g_dos.write_file("RAM:Old/Bare", bare.data(), static_cast<u32>(bare.size()), error));
    r.workbench.open_icon(0, r.find_icon_in(0, "Ram Disk"));
    const u32 volume = r.find_window("Ram Disk:");
    r.workbench.open_icon(volume, r.find_icon_in(volume, "Old"));
    const u32 old = r.find_window("Ram Disk:Old");
    CHECK(old != Workbench::kNoWindow);
    CHECK(!r.workbench.window(old).show_all);
    CHECK(r.find_icon_in(old, "Bare") == Workbench::kNoIcon);
    r.workbench.menu_pick(old, show_pick(1));
    CHECK(r.workbench.window(old).show_all);
    CHECK(r.workbench.snapshot_window(old, false));

    // The revision byte makes the flags part of the saved icon.
    const u32 object = g_icon.load_object("RAM:Old");
    CHECK(object != 0);
    CHECK_EQ(r.get32(object + do_Gadget + gg_UserData) & 0xFF, 1u);
    const u32 data = r.get32(object + do_DrawerData);
    CHECK(data != 0);
    CHECK_EQ(r.get32(data + dd_Flags), 2u);
    CHECK_EQ(r.get16(data + nw_LeftEdge), 30u);
    CHECK_EQ(r.get16(data + nw_Width), 300u);
    g_icon.free_object(object);

    r.workbench.close_drawer(old);
    r.workbench.open_icon(volume, r.find_icon_in(volume, "Old"));
    const u32 again = r.find_window("Ram Disk:Old");
    CHECK(again != Workbench::kNoWindow);
    CHECK(r.workbench.window(again).show_all);
    CHECK(r.find_icon_in(again, "Bare") != Workbench::kNoIcon);
}

void plain_icons_come_after_the_real_ones_in_name_order() {
    Rig r;
    r.workbench.open_desktop();
    u32 error = 0;
    r.make_dir("RAM:Names");
    const u32 drawer = g_icon.default_object(kWBDrawer);
    CHECK(g_icon.save_object("RAM:Names", drawer, error));
    g_icon.free_object(drawer);
    r.make_dir("RAM:Names/dir");
    const std::vector<u8> a_info = icon_info(kWBTool, 10, 10);
    const std::vector<u8> d_info = icon_info(kWBTool, 40, 10);
    const std::vector<u8> mixed_info = icon_info(kWBTool, 70, 10);
    CHECK(g_dos.write_file("RAM:Names/A.info", a_info.data(),
                           static_cast<u32>(a_info.size()), error));
    CHECK(g_dos.write_file("RAM:Names/D.info", d_info.data(),
                           static_cast<u32>(d_info.size()), error));
    CHECK(g_dos.write_file("RAM:Names/MIXED.INFO", mixed_info.data(),
                           static_cast<u32>(mixed_info.size()), error));
    const std::vector<u8> b = text("b");
    const std::vector<u8> e = text("e");
    const std::vector<u8> c = hunk_rts();
    CHECK(g_dos.write_file("RAM:Names/b", b.data(), static_cast<u32>(b.size()), error));
    CHECK(g_dos.write_file("RAM:Names/c", c.data(), static_cast<u32>(c.size()), error));
    CHECK(g_dos.write_file("RAM:Names/E", e.data(), static_cast<u32>(e.size()), error));
    CHECK(g_dos.write_file("RAM:Names/mixed", b.data(), static_cast<u32>(b.size()), error));

    r.workbench.open_icon(0, r.find_icon("Ram Disk"));
    const u32 ram = r.find_window("Ram Disk:");
    r.workbench.open_icon(ram, r.find_icon_in(ram, "Names"));
    const u32 names = r.find_window("Ram Disk:Names");
    CHECK(names != Workbench::kNoWindow);
    r.workbench.menu_pick(names, show_pick(1));

    std::vector<std::string> plain_names;
    for (const Workbench::IconEntry& icon : r.workbench.icons()) {
        if (icon.owner != names) {
            continue;
        }
        if (icon.plain) {
            plain_names.push_back(icon.name);
        } else {
            CHECK(plain_names.empty());
        }
    }
    CHECK(plain_names == std::vector<std::string>({"b", "c", "dir", "E"}));
    const u32 b_icon = r.find_icon_in(names, "b");
    const u32 c_icon = r.find_icon_in(names, "c");
    const u32 dir_icon = r.find_icon_in(names, "dir");
    const u32 e_icon = r.find_icon_in(names, "E");
    CHECK(b_icon != Workbench::kNoIcon && c_icon != Workbench::kNoIcon &&
          dir_icon != Workbench::kNoIcon && e_icon != Workbench::kNoIcon);
    CHECK_EQ(r.workbench.icon(b_icon).type, kWBProject);
    CHECK_EQ(r.workbench.icon(c_icon).type, kWBTool);
    CHECK_EQ(r.workbench.icon(dir_icon).type, kWBDrawer);
    CHECK_EQ(r.workbench.icon(e_icon).type, kWBProject);
    // The .info matches its file without regard to case.
    CHECK_EQ(r.find_icon_in(names, "mixed"), Workbench::kNoIcon);
    CHECK(r.find_icon_in(names, "MIXED") != Workbench::kNoIcon);
}

void a_plain_icon_is_copied_renamed_and_deleted() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    make_tall(r, w);
    u32 error = 0;
    const u8 byte = 'x';
    CHECK(g_dos.write_file("RAM:Plain", &byte, 1, error));
    r.rescan("Ram Disk:");
    CHECK_EQ(r.find_icon_in(w.ram, "Plain"), Workbench::kNoIcon);
    r.workbench.menu_pick(w.ram, show_pick(1));
    const u32 plain = r.find_icon_in(w.ram, "Plain");
    CHECK(plain != Workbench::kNoIcon);
    CHECK(r.workbench.icon(plain).plain);
    CHECK_EQ(r.workbench.icon(plain).type, kWBProject);
    CHECK(!r.exists("RAM:Plain.info"));

    // It drags within its window like any other icon.
    const Workbench::IconEntry start = r.workbench.icon(plain);
    r.drag(w.ram, start.left + 3, start.top + 3, r.screen_x(w.ram, start.left + 7),
           r.screen_y(w.ram, start.top + 7));
    CHECK_EQ(r.workbench.icon(plain).left, start.left + 4);
    CHECK_EQ(r.workbench.icon(plain).top, start.top + 4);

    // Icons > Copy needs no .info and writes none.
    r.click(w.ram, start.left + 7, start.top + 7);
    r.workbench.menu_pick(w.ram, icons_pick(1));
    CHECK(logged("workbench: copied Ram Disk:Plain to Ram Disk:copy_of_Plain"));
    CHECK(r.exists("RAM:copy_of_Plain"));
    CHECK(!r.exists("RAM:copy_of_Plain.info"));
    const u32 copy = r.find_icon_in(w.ram, "copy_of_Plain");
    CHECK(copy != Workbench::kNoIcon);
    CHECK(r.workbench.icon(copy).plain);

    // Rename and delete it without an .info appearing.
    CHECK(r.workbench.rename_icon(w.ram, copy, "Renamed"));
    CHECK(r.exists("RAM:Renamed"));
    CHECK(!r.exists("RAM:Renamed.info"));
    CHECK(!r.exists("RAM:copy_of_Plain"));
    const u32 renamed = r.find_icon_in(w.ram, "Renamed");
    CHECK(renamed != Workbench::kNoIcon);
    CHECK(r.workbench.delete_icon(w.ram, renamed));
    CHECK(!r.exists("RAM:Renamed"));
    CHECK(!r.exists("RAM:Renamed.info"));
}

void a_plain_icon_moves_and_copies_between_drawers() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    make_tall(r, w);

    // All Files shows the tool without an .info, in the lowest row; to
    // another volume it is copied without one.
    g_intuition.size_window_to(r.workbench.window(w.tools).window, 300, 190);
    r.workbench.pump();
    r.workbench.menu_pick(w.tools, show_pick(1));
    const u32 tiny = r.find_icon_in(w.tools, "Tiny");
    CHECK(tiny != Workbench::kNoIcon);
    CHECK(r.workbench.icon(tiny).plain);
    const Workbench::IconEntry t = r.workbench.icon(tiny);
    r.drag(w.tools, t.left + 3, t.top + 3, r.screen_x(w.ram, 153), r.screen_y(w.ram, 43));
    CHECK(logged("workbench: copied HombreTest:Tools/Tiny to Ram Disk:"));
    CHECK(r.exists("RAM:Tiny"));
    CHECK(!r.exists("RAM:Tiny.info"));
    CHECK(r.exists("HombreTest:Tools/Tiny"));

    // On one volume a drop on a drawer moves it.
    r.workbench.menu_pick(w.ram, show_pick(1));
    u32 error = 0;
    r.make_dir("RAM:Box");
    const u32 drawer = g_icon.default_object(kWBDrawer);
    CHECK(g_icon.save_object("RAM:Box", drawer, error));
    g_icon.free_object(drawer);
    const u8 byte = 'x';
    CHECK(g_dos.write_file("RAM:Moved", &byte, 1, error));
    r.rescan("Ram Disk:");
    const u32 moved = r.find_icon_in(w.ram, "Moved");
    const u32 box_id = r.find_icon_in(w.ram, "Box");
    CHECK(moved != Workbench::kNoIcon && box_id != Workbench::kNoIcon);
    const Workbench::IconEntry m = r.workbench.icon(moved);
    const Workbench::IconEntry box = r.workbench.icon(box_id);
    r.drag(w.ram, m.left + 3, m.top + 3, r.screen_x(w.ram, box.left + 3),
           r.screen_y(w.ram, box.top + 3));
    CHECK(logged("workbench: moved Ram Disk:Moved to Ram Disk:Box"));
    CHECK(!r.exists("RAM:Moved"));
    CHECK(r.exists("RAM:Box/Moved"));
    CHECK(!r.exists("RAM:Box/Moved.info"));
}

void toolbar_buttons_follow_what_the_selection_takes() {
    Rig r;
    put_ram_project("Note");
    put_ram_trash(r);
    const TwoWindows w = open_tools_and_ram(r);
    r.workbench.menu_pick(w.ram, toolbar_pick());
    const auto disabled = [&](u32 button) {
        return r.get16(r.workbench.toolbar_gadget(w.ram, button) + gg_Flags) & GFLG_DISABLED;
    };
    click_icon(r, w.ram, r.find_icon_in(w.ram, "Trashcan"));
    CHECK_EQ(disabled(workbench_list::kInformation), 0u);
    CHECK_EQ(disabled(workbench_list::kDelete), GFLG_DISABLED);
    shift_click_icon(r, w.ram, r.find_icon_in(w.ram, "Note"));
    CHECK_EQ(disabled(workbench_list::kDelete), GFLG_DISABLED);
    click_icon(r, w.ram, r.find_icon_in(w.ram, "Note"));
    CHECK_EQ(disabled(workbench_list::kInformation), 0u);
    CHECK_EQ(disabled(workbench_list::kDelete), 0u);
}

void snapshots_and_leave_out_treat_a_plain_icon() {
    Rig r;
    put_ram_project("Note");
    const TwoWindows w = open_tools_and_ram(r);
    u32 error = 0;
    const u8 byte = 'x';
    CHECK(g_dos.write_file("RAM:Bare", &byte, 1, error));
    r.workbench.menu_pick(w.ram, show_pick(1));
    const u32 bare = r.find_icon_in(w.ram, "Bare");
    CHECK(bare != Workbench::kNoIcon);

    // Leave Out is ghosted for it, and refused with a log line, not a
    // requester.
    r.click(w.ram, r.workbench.icon(bare).left + 1, r.workbench.icon(bare).top + 1);
    CHECK_EQ(icons_items_on(r) & kLeaveOutBit, 0u);
    CHECK(!r.workbench.leave_out(w.ram, bare));
    CHECK(logged("workbench: Bare cannot be left out"));
    CHECK(std::string(r.workbench.last_message()).empty());
    CHECK(!r.exists("RAM:.backdrop"));
    CHECK(!r.exists("RAM:Bare.info"));

    // Unsnapshot keeps no snapshot.
    CHECK(!r.workbench.unsnapshot_icon(w.ram, bare));
    CHECK(logged("workbench: Bare keeps no snapshot"));
    CHECK(!r.exists("RAM:Bare.info"));

    // Snapshot All skips the plain icon but keeps the others' places.
    const u32 note = r.find_icon_in(w.ram, "Note");
    CHECK(note != Workbench::kNoIcon);
    r.workbench.menu_pick(w.ram, 1 | (6 << 5) | (1 << 11));
    CHECK(!r.exists("RAM:Bare.info"));
    CHECK(r.saved_place("RAM:Note") ==
          std::make_pair(static_cast<u32>(r.workbench.icon(note).left),
                         static_cast<u32>(r.workbench.icon(note).top)));
    const u32 disk = g_icon.load_object("RAM:Disk");
    CHECK(disk != 0);
    const u32 disk_data = r.get32(disk + do_DrawerData);
    CHECK(disk_data != 0);
    CHECK_EQ(r.get32(disk_data + dd_Flags), 2u);
    g_icon.free_object(disk);

    // Snapshot on the plain icon writes its .info; a refill makes it a
    // normal icon.
    CHECK(r.workbench.snapshot_icon(w.ram, bare));
    CHECK(r.exists("RAM:Bare.info"));
    CHECK(r.workbench.icon(bare).plain);
    r.rescan("Ram Disk:");
    const u32 normal = r.find_icon_in(w.ram, "Bare");
    CHECK(normal != Workbench::kNoIcon);
    CHECK(!r.workbench.icon(normal).plain);
}

void a_reset_keeps_each_drawers_show_setting() {
    Rig r;
    const TwoWindows w = open_tools_and_ram(r);
    u32 error = 0;
    const u8 byte = 'x';
    CHECK(g_dos.write_file("RAM:Bare", &byte, 1, error));
    r.workbench.menu_pick(w.ram, show_pick(1));
    CHECK(r.find_icon_in(w.ram, "Bare") != Workbench::kNoIcon);
    CHECK(!r.workbench.window(w.tools).show_all);

    // Update keeps the setting and shows a new file.
    CHECK(g_dos.write_file("RAM:Late", &byte, 1, error));
    r.workbench.menu_pick(w.ram, 1 | (3 << 5) | (31 << 11));
    const u32 late = r.find_icon_in(w.ram, "Late");
    CHECK(late != Workbench::kNoIcon);
    CHECK(r.workbench.icon(late).plain);
    CHECK(!r.exists("RAM:Late.info"));

    // Tools > ResetWB.
    r.workbench.menu_pick(0, 3 | (0 << 5) | (31 << 11));
    const u32 ram = r.find_window("Ram Disk:");
    CHECK(ram != Workbench::kNoWindow);
    CHECK(r.workbench.window(ram).show_all);
    CHECK(r.find_icon_in(ram, "Bare") != Workbench::kNoIcon);
    CHECK(r.find_icon_in(ram, "Late") != Workbench::kNoIcon);
    const u32 tools = r.find_window("HombreTest:Tools");
    CHECK(tools != Workbench::kNoWindow);
    CHECK(!r.workbench.window(tools).show_all);
    CHECK_EQ(r.find_icon_in(tools, "Tiny"), Workbench::kNoIcon);
}

// On a 24-bit HOMBRE screen, whose BitMap says depth 24 but which has 256
// pens, a volume window still gets its fuel gauge.
void the_fuel_gauge_shows_on_a_24_bit_screen() {
    constexpr u32 kUsed = 700;
    Rig r(test_files(), gauge_disk("Second", kUsed), 1, 8);
    display_modes::configure_hombre(1280, 800, 8u * 1024 * 1024);
    constexpr u32 kTags = kData + 0x200;
    r.put32(kTags, SA_DisplayID);
    r.put32(kTags + 4, display_modes::hombre_id(0, 2));
    r.put32(kTags + 8, 0);
    const u32 deep = g_intuition.open_screen(0, kTags);
    CHECK(deep != 0);
    CHECK_EQ(r.get8(deep + sc_BitMap + bm_Depth), 24u);
    g_intuition.set_default_screen(deep);
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("Second"));
    const u32 drawer = r.find_window("Second:");
    CHECK(drawer != Workbench::kNoWindow);
    const Workbench::DrawerWindow& w = r.workbench.window(drawer);
    CHECK(w.gauge != 0);
    CHECK(w.gauge_image != 0);
    CHECK(r.get16(w.gauge + gg_Height) > 0u);
    display_modes::configure_hombre(0, 0, 0);
}

std::vector<u8> bitmap_planes(Rig& r, u32 bitmap) {
    const u32 bpr = r.get16(bitmap + bm_BytesPerRow);
    const u32 rows = r.get16(bitmap + bm_Rows);
    const u32 depth = r.get8(bitmap + bm_Depth);
    const u32 plane_bytes = bpr * rows;
    std::vector<u8> out(plane_bytes * depth);
    for (u32 plane = 0; plane < depth; ++plane) {
        const u32 at = r.get32(bitmap + bm_Planes + plane * 4);
        for (u32 i = 0; i < plane_bytes; ++i) {
            out[plane * plane_bytes + i] = static_cast<u8>(r.get8(at + i));
        }
    }
    return out;
}

// --- colour icons and DrawIconStateA -------------------------------------

// The value a pixel of an icon's colour has on a screen of the kind,
// blended over the background and dithered where the screen takes pens.
u32 icon_pixel_value(Rig& r, ScreenKind kind, u32 local_x, u32 local_y, u8 red, u8 green,
                     u8 blue, u8 alpha, u32 background) {
    if (alpha < 128) {
        return background;
    }
    if (kind == ScreenKind::Argb32 || kind == ScreenKind::Rgb16) {
        const PixFmt fmt = kind == ScreenKind::Argb32 ? PixFmt::Argb32 : PixFmt::Rgb16;
        u8 back_red = 0;
        u8 back_green = 0;
        u8 back_blue = 0;
        decode_rgb(fmt, background, back_red, back_green, back_blue);
        return encode_rgb(fmt, image::remap::blend(red, back_red, alpha),
                          image::remap::blend(green, back_green, alpha),
                          image::remap::blend(blue, back_blue, alpha));
    }
    if (kind == ScreenKind::Lut8) {
        return nearest_screen_pen(r, red, green, blue);
    }
    const u32 colormap = r.get32(r.screen + sc_ViewPort + vp_ColorMap);
    u8 back_red = 0;
    u8 back_green = 0;
    u8 back_blue = 0;
    g_graphics.color_of(colormap, 0, back_red, back_green, back_blue);
    const u32 depth = r.get8(r.screen + sc_BitMap + bm_Depth);
    const u32 levels = image::remap::levels(depth);
    const u32 index = image::remap::cube_index(
        image::remap::blend(red, back_red, alpha),
        image::remap::blend(green, back_green, alpha),
        image::remap::blend(blue, back_blue, alpha), local_x, local_y, levels);
    u8 cube_red = 0;
    u8 cube_green = 0;
    u8 cube_blue = 0;
    image::remap::cube_colour(index, levels, cube_red, cube_green, cube_blue);
    return nearest_screen_pen(r, cube_red, cube_green, cube_blue);
}

// DrawIconStateA through its vector, with the tag list at kData + 0x300 and
// the label at kData + 0x500.
void draw_icon_from_68k(Rig& r, u32 rp, u32 object, const char* label, i32 left, i32 top,
                        u32 state, const std::vector<std::pair<u32, u32>>& tags = {}) {
    u32 at = kData + 0x300;
    for (const std::pair<u32, u32>& item : tags) {
        r.put32(at, item.first);
        r.put32(at + 4, item.second);
        at += 8;
    }
    r.put32(at, TAG_DONE);
    r.put32(at + 4, 0);
    r.m.cpu.a[0] = rp;
    r.m.cpu.a[1] = object;
    r.m.cpu.a[2] = label != nullptr ? r.str(kData + 0x500, label) : 0;
    r.m.cpu.d[0] = static_cast<u32>(left);
    r.m.cpu.d[1] = static_cast<u32>(top);
    r.m.cpu.d[2] = state;
    r.m.cpu.a[3] = kData + 0x300;
    CHECK_EQ(r.call(g_icon.base(), icon_lvo::DrawIconStateA), ExitReason::Halt);
}

u32 load_ram_icon(const std::vector<u8>& file, const char* file_name, const char* name) {
    u32 error = 0;
    CHECK(g_dos.write_file(file_name, file.data(), static_cast<u32>(file.size()), error));
    const u32 object = g_icon.load_object(name);
    CHECK(object != 0);
    return object;
}

void draw_icon_state_draws_a_colour_icon(ScreenKind kind) {
    const u32 mode_id = screen_mode(kind);
    if (mode_id != 0) {
        display_modes::configure_hombre(640, 400, 8u << 20);
    }
    Rig r(test_files(), {}, 1, kind == ScreenKind::Planar ? 2 : 8, 400, mode_id);
    IconChunk icon;
    icon.num(icon_png::attr::Type, kWBTool);
    const u32 object = load_ram_icon(
        png_icon(24, 16, pattern(24, 16, 0xFF00FF), pattern(24, 16, 0x00FFFF), &icon),
        "RAM:Dual.info", "RAM:Dual");
    r.workbench.open_desktop();
    const Workbench::DrawerWindow& root = r.workbench.window(Workbench::kRootWindow);
    const i32 left = root.inner_left + 50;
    const i32 top = root.inner_top + 300;
    const u32 background = r.window_value(root.window, left + 40, top + 2);

    draw_icon_from_68k(r, root.rp, object, nullptr, left, top, IDS_NORMAL,
                       {{icon_tag::draw::Frameless, 1}});
    CHECK_EQ(r.window_value(root.window, left + 2, top + 2),
             icon_pixel_value(r, kind, 2, 2, 255, 0, 255, 255, background));
    // The last column is clear: the backdrop stays.
    CHECK_EQ(r.window_value(root.window, left + 23, top + 2), background);
    // Half clear blends over the backdrop.
    CHECK_EQ(r.window_value(root.window, left + 16, top + 2),
             icon_pixel_value(r, kind, 16, 2, 255, 0, 255, 128, background));

    draw_icon_from_68k(r, root.rp, object, nullptr, left, top, IDS_SELECTED,
                       {{icon_tag::draw::Frameless, 1}});
    CHECK_EQ(r.window_value(root.window, left + 2, top + 2),
             icon_pixel_value(r, kind, 2, 2, 0, 255, 255, 255, background));

    g_icon.free_object(object);
    if (mode_id != 0) {
        display_modes::configure_hombre(0, 0, 0);
    }
}

void a_classic_colour_icon_shows_its_colours_on_a_deep_screen() {
    const u32 mode_id = screen_mode(ScreenKind::Argb32);
    if (mode_id != 0) {
        display_modes::configure_hombre(640, 400, 8u << 20);
    }
    Rig r(test_files(), {}, 1, 8, 400, mode_id);
    u32 error = 0;
    const std::vector<u8> hunk = hunk_rts();
    CHECK(g_dos.write_file("RAM:Classic", hunk.data(), static_cast<u32>(hunk.size()), error));
    const std::vector<u8> bytes = classic_colour_icon();
    CHECK(g_dos.write_file("RAM:Classic.info", bytes.data(),
                           static_cast<u32>(bytes.size()), error));
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon_in(0, "Ram Disk"));
    const u32 ram = r.find_window("Ram Disk:");
    CHECK(ram != Workbench::kNoWindow);
    r.workbench.menu_pick(ram, show_pick(1));
    const u32 id = r.find_icon_in(ram, "Classic");
    CHECK(id != Workbench::kNoIcon);
    CHECK_EQ(r.workbench.icon(id).type, kWBTool);
    const Workbench::DrawerWindow& drawer = r.workbench.window(ram);
    const Workbench::IconEntry& icon = r.workbench.icon(id);
    const i32 left = drawer.inner_left + icon.left;
    const i32 top = drawer.inner_top + icon.top;
    // A point clear of the icon's box, where the window's own background
    // shows.
    const u32 background =
        r.window_value(drawer.window, left + static_cast<i32>(icon.width) + 8, top);

    CHECK_EQ(r.window_value(drawer.window, left + 1, top + 1),
             icon_pixel_value(r, ScreenKind::Argb32, 1, 1, 255, 0, 255, 255, background));
    // The FACE says frameless: the pixel beside the image is the window's.
    CHECK_EQ(r.window_value(drawer.window, left - 1, top - 1), background);

    r.click(ram, icon.left + 1, icon.top + 1);
    CHECK_EQ(r.window_value(drawer.window, left + 1, top + 1),
             icon_pixel_value(r, ScreenKind::Argb32, 1, 1, 170, 0, 170, 255, background));

    if (mode_id != 0) {
        display_modes::configure_hombre(0, 0, 0);
    }
}

void draw_icon_state_draws_the_generated_selected_image(ScreenKind kind) {
    const u32 mode_id = screen_mode(kind);
    if (mode_id != 0) {
        display_modes::configure_hombre(640, 400, 8u << 20);
    }
    Rig r(test_files(), {}, 1, kind == ScreenKind::Planar ? 2 : 8, 400, mode_id);
    const u32 object = load_ram_icon(single_png_icon(), "RAM:Single.info", "RAM:Single");
    r.workbench.open_desktop();
    const Workbench::DrawerWindow& root = r.workbench.window(Workbench::kRootWindow);
    const i32 left = root.inner_left + 50;
    const i32 top = root.inner_top + 300;
    const u32 background = r.window_value(root.window, left + 40, top + 2);

    draw_icon_from_68k(r, root.rp, object, nullptr, left, top, IDS_SELECTED,
                       {{icon_tag::draw::Frameless, 1}});
    // The single image is yellow; two thirds of each channel is 170,170,0.
    CHECK_EQ(r.window_value(root.window, left + 2, top + 2),
             icon_pixel_value(r, kind, 2, 2, 170, 170, 0, 255, background));

    g_icon.free_object(object);
    if (mode_id != 0) {
        display_modes::configure_hombre(0, 0, 0);
    }
}

void draw_icon_state_draws_the_frame() {
    Rig r;
    r.workbench.open_desktop();
    const Workbench::DrawerWindow& root = r.workbench.window(Workbench::kRootWindow);
    // A classic icon: a PNG icon is frameless of its own.
    const u32 object = g_icon.load_object("Tools/Tool");
    CHECK(object != 0);
    const i32 left = root.inner_left + 50;
    const i32 top = root.inner_top + 300;

    draw_icon_from_68k(r, root.rp, object, nullptr, left, top, IDS_NORMAL);
    // Light along the top and left, dark along the bottom and right.
    CHECK_EQ(r.window_value(root.window, left, top), 2u);
    CHECK_EQ(r.window_value(root.window, left + 3 + 32 - 1 + 3, top + 3 + 12 - 1 + 3), 1u);

    g_icon.free_object(object);
}

void a_classic_icon_draws_as_draw_icon_did() {
    Rig r;
    r.workbench.open_desktop();
    const Workbench::DrawerWindow& root = r.workbench.window(Workbench::kRootWindow);
    const u32 object = g_icon.load_object("Tools/Tool");
    CHECK(object != 0);
    const u32 render = r.get32(object + do_Gadget + gg_GadgetRender);
    CHECK(render != 0);
    const i32 left = root.inner_left + 80;
    const i32 top = root.inner_top + 300;
    draw_icon_from_68k(r, root.rp, object, nullptr, left, top, IDS_NORMAL,
                       {{icon_tag::draw::Frameless, 1}});
    std::vector<u32> drawn;
    for (i32 y = 0; y < 12; ++y) {
        for (i32 x = 0; x < 32; ++x) {
            drawn.push_back(r.window_value(root.window, left + x, top + y));
        }
    }
    g_intuition.draw_image(root.rp, render, left, top);
    for (i32 y = 0; y < 12; ++y) {
        for (i32 x = 0; x < 32; ++x) {
            CHECK_EQ(r.window_value(root.window, left + x, top + y),
                     drawn[static_cast<usize>(y) * 32 + x]);
        }
    }
    g_icon.free_object(object);
}

void get_icon_rectangle_reports_the_icon_and_its_label() {
    Rig r;
    r.workbench.open_desktop();
    const Workbench::DrawerWindow& root = r.workbench.window(Workbench::kRootWindow);
    const u32 object = g_icon.load_object("Tools/Tool");
    CHECK(object != 0);
    const u32 rect = kData + 0x700;
    const u32 tags = kData + 0x800;
    r.put32(tags, TAG_DONE);
    r.put32(tags + 4, 0);

    auto rectangle = [&](u32 label, u32 tag_list) {
        r.m.cpu.a[0] = root.rp;
        r.m.cpu.a[1] = object;
        r.m.cpu.a[2] = label;
        r.m.cpu.a[3] = rect;
        r.m.cpu.a[4] = tag_list;
        CHECK_EQ(r.result(g_icon.base(), icon_lvo::GetIconRectangleA), 1u);
        return Rect{static_cast<i16>(r.get16(rect)), static_cast<i16>(r.get16(rect + 2)),
                    static_cast<i16>(r.get16(rect + 4)),
                    static_cast<i16>(r.get16(rect + 6))};
    };

    // The 32 by 12 image with its three pixel border on every side.
    const Rect plain = rectangle(0, tags);
    CHECK_EQ(plain.x0, 0);
    CHECK_EQ(plain.y0, 0);
    CHECK_EQ(plain.x1, 32 - 1 + 3 + 3);
    CHECK_EQ(plain.y1, 12 - 1 + 3 + 3);

    // Borderless counts no border, as the autodoc says, frameless or not.
    r.put32(tags, icon_tag::draw::Borderless);
    r.put32(tags + 4, 1);
    r.put32(tags + 8, TAG_DONE);
    r.put32(tags + 12, 0);
    const Rect borderless = rectangle(0, tags);
    CHECK_EQ(borderless.x1, 32 - 1);
    CHECK_EQ(borderless.y1, 12 - 1);

    // The label widens the box and adds its height below the image.
    r.put32(tags, TAG_DONE);
    r.put32(tags + 4, 0);
    const u32 label = r.str(kData + 0x500, "Tool");
    const u32 font = r.get32(root.rp + rp_Font);
    const u32 text_width =
        g_graphics.text_width(font, reinterpret_cast<const u8*>("Tool"), 4);
    const Graphics::FontMetrics metrics = g_graphics.font_metrics(font);
    const i32 text_x = (32 - 1 + 3 + 3 + 1 - static_cast<i32>(text_width)) / 2;
    const Rect labelled = rectangle(label, tags);
    CHECK_EQ(labelled.x0, text_x < 0 ? text_x : 0);
    if (text_x + static_cast<i32>(text_width) - 1 > 32 - 1 + 3 + 3) {
        CHECK_EQ(labelled.x1, text_x + static_cast<i32>(text_width) - 1);
    } else {
        CHECK_EQ(labelled.x1, 32 - 1 + 3 + 3);
    }
    CHECK_EQ(labelled.y1, 12 - 1 + 3 + 3 + 2 + metrics.y_size);

    g_icon.free_object(object);
}

// A PNG drawer on the Workbench: its two project icons and its tool icon
// carry their colours onto the screen, the selected ones their selected
// image, and no frame stands round the PNG images.
void png_icons_show_their_colours(ScreenKind kind) {
    const u32 mode_id = screen_mode(kind);
    if (mode_id != 0) {
        display_modes::configure_hombre(640, 400, 8u << 20);
    }
    Rig r(test_files(), {}, 1, kind == ScreenKind::Planar ? 2 : 8, 400, mode_id);
    r.workbench.open_desktop();
    r.workbench.open_icon(0, r.find_icon("HombreTest"));
    const u32 volume = r.find_window("HombreTest:");
    r.workbench.open_icon(volume, r.find_icon("Png"));
    const u32 drawer_id = r.find_window("HombreTest:Png");
    CHECK(drawer_id != Workbench::kNoWindow);
    const Workbench::DrawerWindow& drawer = r.workbench.window(drawer_id);
    const u32 dual_id = r.find_icon_in(drawer_id, "Dual");
    const u32 single_id = r.find_icon_in(drawer_id, "Single");
    const u32 tool_id = r.find_icon_in(drawer_id, "Tool");
    CHECK(dual_id != Workbench::kNoIcon);
    CHECK(single_id != Workbench::kNoIcon);
    CHECK(tool_id != Workbench::kNoIcon);
    CHECK_EQ(r.workbench.icon(dual_id).type, kWBProject);
    CHECK_EQ(r.workbench.icon(single_id).type, kWBProject);
    CHECK_EQ(r.workbench.icon(tool_id).type, kWBTool);

    const Workbench::IconEntry& dual = r.workbench.icon(dual_id);
    const i32 dual_left = drawer.inner_left + dual.left;
    const i32 dual_top = drawer.inner_top + dual.top;
    const u32 background =
        r.window_value(drawer.window, drawer.inner_left + drawer.inner_width - 10,
                       drawer.inner_top + drawer.inner_height - 10);
    CHECK_EQ(r.window_value(drawer.window, dual_left + 2, dual_top + 2),
             icon_pixel_value(r, kind, 2, 2, 255, 0, 255, 255, background));
    CHECK_EQ(r.window_value(drawer.window, dual_left + 23, dual_top + 2), background);
    CHECK_EQ(r.window_value(drawer.window, dual_left + 16, dual_top + 2),
             icon_pixel_value(r, kind, 16, 2, 255, 0, 255, 128, background));
    // No frame: the pixel beside the image is the drawer's own.
    CHECK_EQ(r.window_value(drawer.window, dual_left - 1, dual_top - 1), background);

    // A click selects the icon and draws its selected image.
    r.click(drawer_id, dual.left + 2, dual.top + 2);
    CHECK_EQ(r.window_value(drawer.window, dual_left + 2, dual_top + 2),
             icon_pixel_value(r, kind, 2, 2, 0, 255, 255, 255, background));
    const Workbench::IconEntry& single = r.workbench.icon(single_id);
    const i32 single_left = drawer.inner_left + single.left;
    const i32 single_top = drawer.inner_top + single.top;
    r.click(drawer_id, single.left + 2, single.top + 2);
    CHECK_EQ(r.window_value(drawer.window, single_left + 2, single_top + 2),
             icon_pixel_value(r, kind, 2, 2, 170, 170, 0, 255, background));

    if (kind == ScreenKind::Planar) {
        // The label is drawn in pen 1, below the image as before.
        bool label = false;
        for (i32 y = dual_top + 17; y < dual_top + 32 && !label; ++y) {
            for (i32 x = dual_left; x < dual_left + 24; ++x) {
                label = label || r.window_value(drawer.window, x, y) == 1;
            }
        }
        CHECK(label);
    }

    // A classic icon of the test disk keeps the Workbench's frame.
    r.workbench.open_icon(volume, r.find_icon("Tools"));
    const u32 tools_id = r.find_window("HombreTest:Tools");
    CHECK(tools_id != Workbench::kNoWindow);
    const Workbench::DrawerWindow& tools = r.workbench.window(tools_id);
    const u32 classic_id = r.find_icon_in(tools_id, "Tool");
    CHECK(classic_id != Workbench::kNoIcon);
    const Workbench::IconEntry& classic = r.workbench.icon(classic_id);
    u32 light = 2;
    if (kind == ScreenKind::Argb32 || kind == ScreenKind::Rgb16) {
        u8 red = 0;
        u8 green = 0;
        u8 blue = 0;
        g_graphics.color_of(r.get32(r.screen + sc_ViewPort + vp_ColorMap), 2, red, green, blue);
        light = encode_rgb(kind == ScreenKind::Argb32 ? PixFmt::Argb32 : PixFmt::Rgb16, red,
                           green, blue);
    }
    CHECK_EQ(r.window_value(tools.window, tools.inner_left + classic.left - 4,
                            tools.inner_top + classic.top - 3),
             light);  // the frame's light pen

    // A snapshot writes the icon back as the PNG it is, with its new place.
    // The test disk is read-only, so this takes a copy in RAM:.
    u32 error = 0;
    for (const AdfFile& file : test_files()) {
        if (file.path == "Png/Dual.info") {
            CHECK(g_dos.write_file("RAM:Dual.info", file.data.data(),
                                   static_cast<u32>(file.data.size()), error));
        }
    }
    r.workbench.open_icon(0, r.find_icon_in(0, "Ram Disk"));
    const u32 ram_id = r.find_window("Ram Disk:");
    CHECK(ram_id != Workbench::kNoWindow);
    r.workbench.menu_pick(ram_id, show_pick(1));
    const u32 copy_id = r.find_icon_in(ram_id, "Dual");
    CHECK(copy_id != Workbench::kNoIcon);
    CHECK(r.workbench.snapshot_icon(ram_id, copy_id));
    std::vector<u8> saved(1 << 16);
    u32 got = 0;
    CHECK(g_dos.read_file("RAM:Dual.info", saved.data(), static_cast<u32>(saved.size()), got,
                          error));
    CHECK(got > 8);
    CHECK(std::memcmp(saved.data(), icon_png::kSignature, 8) == 0);
    icon_png::Layout layout;
    CHECK(icon_png::split(saved.data(), got, layout) == icon_png::Split::Ok);
    CHECK(layout.first.icon_chunk != 0);
    icon_png::Attrs attrs;
    icon_png::parse(saved.data() + layout.first.icon_data, layout.first.icon_bytes, attrs);
    const u32 x_index = static_cast<u32>(icon_png::number_index(icon_png::attr::IconX));
    const u32 y_index = static_cast<u32>(icon_png::number_index(icon_png::attr::IconY));
    CHECK(attrs.has[x_index]);
    CHECK(attrs.has[y_index]);
    CHECK_EQ(attrs.value[x_index] + kFrameLeft,
             static_cast<u32>(r.workbench.icon(copy_id).left));
    CHECK_EQ(attrs.value[y_index] + kFrameTop,
             static_cast<u32>(r.workbench.icon(copy_id).top));
    if (mode_id != 0) {
        display_modes::configure_hombre(0, 0, 0);
    }
}

// Writes every plane of a bitmap full, as a program with the display might.
void scribble_bitmap(Rig& r, u32 bitmap) {
    const u32 bpr = r.get16(bitmap + bm_BytesPerRow);
    const u32 rows = r.get16(bitmap + bm_Rows);
    const u32 depth = r.get8(bitmap + bm_Depth);
    for (u32 plane = 0; plane < depth; ++plane) {
        const u32 at = r.get32(bitmap + bm_Planes + plane * 4);
        for (u32 i = 0; i < bpr * rows; ++i) {
            r.put8(at + i, 0xFF);
        }
    }
}

u32 window_bitmap(const Rig& r, u32 window) {
    return r.get32(r.get32(window + wd_RPort) + rp_BitMap);
}

// A program that owned the copper may have written over the screen, the
// backdrop and the Workbench's own bitmaps: the redraw draws the desktop,
// its windows and its icons again.
void a_redraw_brings_the_desktop_and_its_icons_back() {
    Rig r;
    r.workbench.open_desktop();
    r.workbench.open_icon(Workbench::kRootWindow, r.find_icon("HombreTest"));
    const u32 disk = r.find_window("HombreTest:");
    CHECK(disk != Workbench::kNoWindow);
    r.workbench.open_icon(disk, r.find_icon("Tools"));
    const u32 tools = r.find_window("HombreTest:Tools");
    CHECK(tools != Workbench::kNoWindow);

    g_intuition.redraw_workbench_screen();
    const u32 root = r.workbench.window(Workbench::kRootWindow).window;
    const u32 disk_window = r.workbench.window(disk).window;
    const u32 tools_window = r.workbench.window(tools).window;
    const u32 backdrop = r.get32(g_intuition.backdrop_rastport(r.screen) + rp_BitMap);
    const std::vector<u8> screen_before = bitmap_planes(r, r.screen + sc_BitMap);
    const std::vector<u8> backdrop_before = bitmap_planes(r, backdrop);

    scribble_bitmap(r, r.screen + sc_BitMap);
    scribble_bitmap(r, backdrop);
    scribble_bitmap(r, window_bitmap(r, root));
    scribble_bitmap(r, window_bitmap(r, disk_window));
    scribble_bitmap(r, window_bitmap(r, tools_window));

    g_intuition.redraw_workbench_screen();

    CHECK(bitmap_planes(r, r.screen + sc_BitMap) == screen_before);
    CHECK(bitmap_planes(r, backdrop) == backdrop_before);
}

int main() {
    a_redraw_brings_the_desktop_and_its_icons_back();
    draw_icon_state_draws_a_colour_icon(ScreenKind::Planar);
    draw_icon_state_draws_a_colour_icon(ScreenKind::Lut8);
    draw_icon_state_draws_a_colour_icon(ScreenKind::Rgb16);
    draw_icon_state_draws_a_colour_icon(ScreenKind::Argb32);
    draw_icon_state_draws_the_generated_selected_image(ScreenKind::Planar);
    draw_icon_state_draws_the_generated_selected_image(ScreenKind::Argb32);
    a_classic_colour_icon_shows_its_colours_on_a_deep_screen();
    draw_icon_state_draws_the_frame();
    a_classic_icon_draws_as_draw_icon_did();
    get_icon_rectangle_reports_the_icon_and_its_label();
    png_icons_show_their_colours(ScreenKind::Planar);
    png_icons_show_their_colours(ScreenKind::Lut8);
    png_icons_show_their_colours(ScreenKind::Rgb16);
    png_icons_show_their_colours(ScreenKind::Argb32);
    the_fuel_gauge_shows_on_a_24_bit_screen();
    resets_give_back_their_memory();
    the_backdrop_shows_a_wbpattern_picture();
    a_png_with_alpha_tiles_a_planar_backdrop();
    a_png_with_alpha_tiles_a_deep_backdrop();
    a_jpeg_tiles_a_planar_backdrop();
    a_jpeg_tiles_a_deep_backdrop();
    a_true_colour_ilbm_tiles_a_planar_backdrop();
    a_true_colour_ilbm_tiles_a_deep_backdrop();
    a_masked_true_colour_ilbm_tiles_the_backdrop(ScreenKind::Planar);
    a_masked_true_colour_ilbm_tiles_the_backdrop(ScreenKind::Lut8);
    a_masked_true_colour_ilbm_tiles_the_backdrop(ScreenKind::Argb32);
    an_indexed_masked_ilbm_shows_its_pens(ScreenKind::Planar);
    an_indexed_masked_ilbm_shows_its_pens(ScreenKind::Argb32);
    an_indexed_picture_keeps_its_colours_on_a_deep_screen();
    a_damaged_picture_leaves_the_plain_backdrop(ScreenKind::Planar);
    a_damaged_picture_leaves_the_plain_backdrop(ScreenKind::Argb32);
    a_true_colour_picture_is_dithered_on_rgb16();
    clear_pixels_show_pen_0(2);
    clear_pixels_show_pen_0(5);
    clear_pixels_show_pen_0(6);
    a_picture_that_fails_late_gives_its_memory_back(ScreenKind::Planar);
    a_picture_that_fails_late_gives_its_memory_back(ScreenKind::Argb32);
    a_palette_change_makes_the_picture_again();
    a_reset_to_another_format_makes_the_picture_again();
    a_drawer_window_shows_the_drawers_picture();
    a_small_repaint_lays_the_tiles_a_full_paint_lays(ScreenKind::Planar);
    a_small_repaint_lays_the_tiles_a_full_paint_lays(ScreenKind::Argb32);
    the_backdrop_shows_the_wbpattern_pattern();
    layout_matches_the_ndk();
    wb_config_keeps_the_fonts();
    wb_config_wakes_the_workbench_for_the_backdrops();
    an_icon_font_draws_and_lays_out_the_labels();
    start_starts_the_workbench_once();
    workbench_task_resident_is_on_the_array();
    workbench_task_12_entry_starts_the_workbench();
    workbench_task_13_entry_starts_the_workbench_and_replies();
    desktop_shows_the_volumes_and_their_menus();
    the_title_asks_avail_mem();
    the_title_counts_high_memory();
    drawer_icons_keep_their_positions_and_use_the_grid();
    an_icons_place_is_its_frames_corner();
    icons_without_a_place_go_where_3_1_puts_them();
    clicks_select_and_double_click_opens();
    a_double_click_opens_when_the_button_comes_up();
    clicks_shift_adds_and_removes_on_release();
    clicks_plain_press_on_a_member_collapses_on_release();
    clicks_shift_on_empty_keeps_the_selection();
    clicks_forget_drops_a_pending_change();
    shift_clicks_select_several_icons_in_a_drawer();
    select_contents_selects_every_icon();
    tool_startup_message_has_the_documented_layout();
    project_startup_names_the_tool_and_the_project();
    reply_unloads_the_seglist_and_unlocks();
    a_project_starts_its_default_tool();
    a_swapped_disk_changes_the_desktop();
    a_disk_without_a_file_system_shows_an_ndos_icon();
    a_bare_default_tool_is_found_on_the_command_path();
    a_leading_slash_default_tool_is_in_the_parent_drawer();
    app_registrations_add_and_remove();
    opening_an_app_icon_sends_its_application_a_message();
    an_app_icon_without_a_port_sends_nothing();
    icons_dropped_on_an_app_window_are_told_to_its_application();
    icons_dropped_on_an_app_icon_are_told_to_its_application();
    an_app_icon_takes_the_place_its_object_names();
    app_menu_items_show_in_the_tools_menu();
    picking_an_app_menu_item_tells_its_application();
    a_registration_replaced_while_its_message_is_made_keeps_its_own_values();
    an_app_icons_object_outlives_an_ended_program();
    menu_strip_lists_the_titles_and_disabled_items();
    the_show_menu_offers_only_icons_and_all_files();
    the_show_items_toggle_a_drawer_and_follow_the_active_window();
    the_view_by_menu_switches_a_drawer_between_icons_and_lists();
    drawers_open_without_a_toolbar();
    window_toolbar_toggles_the_active_drawer();
    a_window_snapshot_stores_the_toolbar();
    a_list_view_lays_out_rows_in_order();
    list_rows_select_open_and_scroll();
    toolbar_buttons_follow_the_selection_and_act();
    toolbar_buttons_follow_what_the_selection_takes();
    toolbar_images_follow_a_theme_change();
    a_drawer_opens_with_the_show_setting_in_its_icon();
    a_drawer_opens_in_the_view_its_icon_keeps();
    a_window_snapshot_stores_the_show_setting();
    an_old_style_drawer_icon_keeps_the_show_setting();
    plain_icons_come_after_the_real_ones_in_name_order();
    a_plain_icon_is_copied_renamed_and_deleted();
    a_plain_icon_moves_and_copies_between_drawers();
    snapshots_and_leave_out_treat_a_plain_icon();
    a_reset_keeps_each_drawers_show_setting();
    app_vectors_take_their_arguments_from_the_documented_registers();
    a_drawer_window_keeps_its_title_when_the_memory_it_came_from_is_reused();
    open_parent_opens_the_drawer_above();
    a_click_shows_the_icon_selected_and_a_rescan_drops_the_selection();
    the_desktop_waits_on_the_signals_of_its_ports();
    replies_a_pass_leaves_ask_for_another_pass();
    a_resized_drawer_is_measured_again();
    the_startup_message_signals_the_started_process();
    a_program_that_ends_without_replying_gives_back_what_it_held();
    backdrop_toggles_the_root_window();
    an_icon_dragged_in_its_window_takes_the_new_place();
    a_dragged_file_is_copied_moved_or_refused();
    a_drag_ends_when_its_window_is_filled_again();
    a_dragged_icon_leaves_the_rest_of_its_window_painted();
    a_drag_between_windows_repaints_only_what_changed();
    a_grown_drawer_keeps_its_paint_and_paints_the_new_strips();
    a_shrink_and_grow_before_the_message_paints_what_was_lost();
    a_resize_that_scrolls_repaints_the_whole_window();
    selected_icons_drag_together();
    a_dragged_group_keeps_its_offset_at_the_edge();
    two_projects_dragged_to_a_window_arrive_there();
    two_projects_dropped_on_a_drawer_icon_go_into_it();
    a_row_dropped_in_its_own_list_keeps_every_row_in_place();
    a_row_dropped_on_a_drawer_row_moves_its_file();
    an_icon_from_an_icon_view_dropped_in_a_list_gets_no_place();
    a_shift_press_on_a_selected_icon_drags_the_selection();
    a_box_selects_the_icons_it_touches();
    a_box_adds_to_the_selection_with_shift();
    a_box_without_shift_starts_from_nothing();
    a_box_is_clamped_to_the_inner_area();
    a_one_pixel_move_arms_a_box_without_activating_it();
    a_box_on_the_root_window_selects_disks();
    a_rescan_ends_a_box();
    a_dragged_disk_keeps_its_place_over_a_backdrop_toggle();
    a_disk_icon_inside_a_drawer_is_no_volume();
    a_resized_drawer_clips_its_icons_and_keeps_their_places();
    drawers_have_scroll_gadgets_in_their_borders();
    drawers_have_a_toolbar_under_the_title_bar();
    the_fuel_gauge_fills_by_the_used_share();
    volume_windows_show_a_fuel_gauge();
    the_classic_fuel_gauge_follows_its_window_state();
    the_modern_fuel_gauge_is_in_the_look_of_the_sliders();
    the_fuel_gauge_stays_out_of_the_bottom_border();
    drawer_arrows_take_the_look_of_the_screen();
    drawer_arrows_follow_the_screen_through_a_reset();
    border_gadgets_stay_when_a_drawer_turns_inactive();
    the_arrows_and_sliders_scroll_a_drawer();
    the_wheel_scrolls_a_drawer();
    a_drawer_opens_with_its_view_before_the_icons();
    a_window_snapshot_keeps_its_scroll();
    drawers_open_below_the_screen_bar();
    every_disk_in_a_drive_gets_an_icon();
    a_hard_disk_partition_gets_an_icon_after_the_floppies();
    archive_icons_open_by_device_when_their_volume_name_is_taken();
    snapshot_and_unsnapshot_store_the_icon_place();
    the_snapshot_item_snapshots_every_selected_icon();
    the_icons_menu_follows_the_selection();
    the_icons_menu_follows_the_kind_of_icon();
    a_ghosted_icons_item_does_nothing();
    format_disk_starts_the_format_tool();
    icons_items_take_every_selected_icon();
    window_update_rescans_the_drawer();
    empty_trash_deletes_what_the_trashcan_holds();
    delete_and_leave_out_refuse_the_trashcan();
    last_message_keeps_the_error_shown_last();
    quit_closes_the_desktop_and_it_can_open_again();
    quit_waits_for_the_programs_it_started();
    quit_waits_for_registrations();
    quit_waits_for_the_replies_of_app_messages();
    quit_does_not_wait_for_the_app_messages_of_an_ended_program();
    an_ended_programs_app_message_gives_back_what_it_held();
    a_reply_of_an_ended_program_is_taken_once();
    quit_does_not_wait_for_the_app_messages_of_a_program_the_monitor_ended();
    a_removed_tasks_app_message_is_taken_back();
    nothing_registers_without_a_desktop();
    reset_wb_reopens_the_windows();
    leave_out_keeps_an_icon_on_the_root_window();
    a_left_out_icon_follows_its_file();
    the_backdrop_file_brings_icons_back();
    an_icon_without_a_place_keeps_clear_of_the_others();
    execute_command_hands_the_line_to_a_shell();
    copy_duplicates_a_file_or_a_drawer_under_a_new_name();
    copy_keeps_attributes_and_all_of_the_icon();
    copy_refuses_disks_and_keeps_names_short();
    the_copy_item_copies_every_selected_icon();
    new_drawer_makes_a_drawer_with_its_icon();
    the_new_drawer_item_suggests_a_free_name();
    rename_gives_the_file_and_its_icon_the_new_name();
    a_rename_that_loses_the_icon_name_is_undone();
    the_rename_item_asks_for_the_name();
    the_rename_item_renames_every_selected_icon();
    delete_removes_a_file_or_a_drawer_and_its_icon();
    delete_refuses_disks_and_what_cannot_be_written();
    the_delete_item_asks_before_it_deletes();
    the_delete_item_asks_once_for_several_icons();
    a_text_request_answers_return_and_its_buttons();
    a_set_answer_stands_in_for_the_requesters();
    the_information_window_shows_a_file();
    the_information_window_is_laid_out_around_the_image();
    the_information_window_groups_the_digits_of_a_size();
    a_check_box_and_the_comment_save_to_the_file();
    information_saves_only_what_changed();
    information_cancels_without_changing_anything();
    the_information_window_shows_a_drawer();
    the_information_window_shows_a_tool_and_a_project();
    tool_types_are_picked_edited_added_and_deleted();
    a_long_tool_type_and_a_typed_one_survive_a_save();
    tool_types_past_the_cap_survive_a_save();
    information_saves_the_icon_fields();
    information_cancels_the_icon_fields();
    an_icon_without_an_object_saves_its_icon_fields();
    information_shows_an_icon_without_an_object();
    the_information_window_shows_a_disk();
    the_information_window_fits_a_short_screen();
    a_window_snapshot_is_used_when_the_window_opens_again();
    a_reset_closes_and_reopens_the_windows();
    more_drawers_open_than_the_old_table_held();
    no_window_is_left_once_the_table_is_full();
    a_drawer_shows_more_icons_than_the_old_table_held();
    more_applications_register_than_the_old_table_held();
    several_programs_run_at_once();
    a_drawer_zooms_to_a_small_box_and_back_with_its_icons_in_place();
    the_root_window_has_a_zoom_gadget_only_when_it_is_not_a_backdrop();
    return check::finish("test_workbench");
}
