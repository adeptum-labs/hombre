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

#include "libs/dos/dos.hpp"
#include "libs/exec/exec.hpp"
#include "libs/gfx.hpp"
#include "libs/icon/icon.hpp"
#include "libs/icon/icon_internal.hpp"
#include "libs/icon/icon_png.hpp"
#include "check.hpp"
#include "ofs_writer.hpp"
#include "png_icon_fixtures.hpp"
#include "test_guest.hpp"

#include <algorithm>
#include <string>
#include <sys/mman.h>
#include <unistd.h>
#include <utility>
#include <vector>

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using namespace hombre::png_icon_fixtures;
namespace tag = hombre::icon_detail::tag;

namespace hombre {
struct IconTest {
    struct Colour {
        u32 addr = 0;
        u32 argb = 0;
        u32 mask[2]{};
        u32 width = 0;
        u32 height = 0;
        u32 real = 0;
        bool palette_mapped = false;
        u32 chunky[2]{};
        u32 palette[2]{};
        u32 palette_colours[2]{};
        u32 transparent[2]{};
    };

    static void set_max_objects(Icon& icon, u32 cap) { icon.max_objects_ = cap; }
    static bool is_default(Icon& icon, u32 object) {
        const Icon::Block* block = icon.find_block(object);
        return block != nullptr && block->is_default;
    }
    static bool colour(Icon& icon, u32 object, Colour& out) {
        const Icon::Block* block = icon.find_block(object);
        if (block == nullptr) {
            return false;
        }
        out.addr = block->addr;
        out.argb = block->argb;
        out.mask[0] = block->mask[0];
        out.mask[1] = block->mask[1];
        out.width = block->width;
        out.height = block->height;
        out.real = block->real_images;
        out.palette_mapped = block->palette_mapped;
        for (u32 i = 0; i < 2; ++i) {
            out.chunky[i] = block->chunky[i];
            out.palette[i] = block->palette[i];
            out.palette_colours[i] = block->palette_colours[i];
            out.transparent[i] = block->transparent[i];
        }
        return true;
    }
};
}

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
constexpr u8 kWBKick = 7;

// struct DiskObject
constexpr u32 do_Magic = 0;
constexpr u32 do_Version = 2;
constexpr u32 do_Gadget = 4;
constexpr u32 do_Type = 48;
constexpr u32 do_DefaultTool = 50;
constexpr u32 do_ToolTypes = 54;
constexpr u32 do_CurrentX = 58;
constexpr u32 do_CurrentY = 62;
constexpr u32 do_DrawerData = 66;
constexpr u32 do_ToolWindow = 70;
constexpr u32 do_StackSize = 74;

// struct Image
constexpr u32 img_LeftEdge = 0;
constexpr u32 img_TopEdge = 2;
constexpr u32 img_Width = 4;
constexpr u32 img_Height = 6;
constexpr u32 img_Depth = 8;
constexpr u32 img_ImageData = 10;
constexpr u32 img_PlanePick = 14;
constexpr u32 img_PlaneOnOff = 15;
constexpr u32 img_NextImage = 16;

// struct DrawerData
constexpr u32 dd_CurrentX = 48;
constexpr u32 dd_CurrentY = 52;
constexpr u32 dd_Flags = 56;
constexpr u32 dd_ViewModes = 60;

// Static storage, as the kernel keeps them.
Jit g_jit;
Exec g_exec;
Dos g_dos;
Icon g_icon;
std::vector<std::string> g_lines;

void capture(const char* line) { g_lines.push_back(line); }

bool logged_containing(const std::string& text) {
    for (const std::string& line : g_lines) {
        if (line.find(text) != std::string::npos) {
            return true;
        }
    }
    return false;
}

u16 disp(u32 offset) { return static_cast<u16>(0x10000 - offset); }

// A big-endian .info builder: a DiskObject and the parts that follow it.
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

    void blob(const std::vector<u8>& data) { bytes.insert(bytes.end(), data.begin(), data.end()); }

    // A LONG length including the NUL and the bytes.
    void string(const std::string& text) {
        u32v(static_cast<u32>(text.size()) + 1);
        for (char c : text) {
            byte(static_cast<u8>(c));
        }
        byte(0);
    }
};

// The gadget of a DiskObject. render and select say whether an Image
// follows, as the file format stores the pointers.
void put_gadget(Info& f, u32 left, u32 top, u32 width, u32 height, u32 flags, u32 render,
                u32 select, u32 user_data) {
    f.u32v(0);  // NextGadget
    f.word(left);
    f.word(top);
    f.word(width);
    f.word(height);
    f.word(flags);
    f.word(1);  // Activation
    f.word(1);  // GadgetType
    f.u32v(render);
    f.u32v(select);
    f.u32v(0);  // GadgetText
    f.u32v(0);  // MutualExclude
    f.u32v(0);  // SpecialInfo
    f.word(0);   // GadgetID
    f.u32v(user_data);
}

void put_image(Info& f, u32 left, u32 top, u32 width, u32 height, u32 depth, bool with_data,
               const std::vector<u8>& data, u32 plane_pick, u32 plane_on_off) {
    f.word(left);
    f.word(top);
    f.word(width);
    f.word(height);
    f.word(depth);
    f.u32v(with_data ? 1 : 0);
    f.byte(plane_pick);
    f.byte(plane_on_off);
    f.u32v(0);  // NextImage
    if (with_data) {
        f.blob(data);
    }
}

std::vector<u8> tool_info() {
    Info f;
    f.word(0xE310);
    f.word(1);
    put_gadget(f, 5, 6, 16, 9, 0, 1, 0, 0);
    f.byte(kWBTool);
    f.byte(0);
    f.u32v(1);           // do_DefaultTool
    f.u32v(1);           // do_ToolTypes
    f.u32v(0x00010002);  // do_CurrentX
    f.u32v(0xFFFFFFFE);  // do_CurrentY
    f.u32v(0);           // do_DrawerData
    f.u32v(0);           // do_ToolWindow
    f.u32v(8192);        // do_StackSize
    std::vector<u8> planes(18);
    for (u32 i = 0; i < 18; ++i) {
        planes[i] = static_cast<u8>(i == 0 ? 0xA5 : i * 3);
    }
    put_image(f, 1, 2, 16, 9, 1, true, planes, 1, 0);
    f.string("C:Editor");
    f.u32v((3 + 1) * 4);
    f.string("FONT=topaz");
    f.string("PUBSCREEN=Workbench");
    f.string("STACK");
    return std::move(f.bytes);
}

// user_data's low byte 1 is WB_DISKREVISION.
std::vector<u8> drawer_info(u32 user_data = 1) {
    Info f;
    f.word(0xE310);
    f.word(1);
    put_gadget(f, 0, 0, 8, 4, 0, 1, 0, user_data);
    f.byte(kWBDrawer);
    f.byte(0);
    f.u32v(0);            // do_DefaultTool
    f.u32v(0);            // do_ToolTypes
    f.u32v(0x01020304);   // do_CurrentX
    f.u32v(0x05060708);   // do_CurrentY
    f.u32v(1);            // do_DrawerData
    f.u32v(0);            // do_ToolWindow
    f.u32v(4096);         // do_StackSize
    // OldDrawerData
    f.word(10);
    f.word(20);
    f.word(300);
    f.word(120);
    f.byte(1);
    f.byte(2);
    f.u32v(0x1234);  // IDCMPFlags
    f.u32v(0x5678);  // Flags
    f.u32v(0);       // FirstGadget
    f.u32v(0);       // CheckMark
    f.u32v(0);       // Title
    f.u32v(0);       // Screen
    f.u32v(0);       // BitMap
    f.word(100);
    f.word(50);
    f.word(400);
    f.word(200);
    f.word(1);  // Type
    f.u32v(0x11223344);
    f.u32v(0x55667788);
    std::vector<u8> planes(16);
    for (u32 i = 0; i < 16; ++i) {
        planes[i] = static_cast<u8>(0x80 + i);
    }
    put_image(f, 0, 0, 8, 4, 2, true, planes, 3, 0);
    // The OS 2 disk revision comes after every other part.
    if ((user_data & 255) == 1) {
        f.u32v(0x0000ABCD);  // dd_Flags
        f.word(0x0F0F);       // dd_ViewModes
    }
    return std::move(f.bytes);
}

// The DiskObject of a tool icon with no drawer data; the flags say which
// parts follow.
void put_header(Info& f, u32 gadget_flags, u32 render, u32 select, u32 default_tool,
                u32 tool_types, u32 tool_window) {
    f.word(0xE310);
    f.word(1);
    put_gadget(f, 0, 0, 16, 2, gadget_flags, render, select, 0);
    f.byte(kWBTool);
    f.byte(0);
    f.u32v(default_tool);
    f.u32v(tool_types);
    f.u32v(0);  // do_CurrentX
    f.u32v(0);  // do_CurrentY
    f.u32v(0);  // do_DrawerData
    f.u32v(tool_window);
    f.u32v(0);  // do_StackSize
}

const std::vector<u8> kSmallPlane = {0x11, 0x22, 0x33, 0x44};

// A tool icon with a default tool, count tool types "T<i>=<i>" and a tool
// window.
std::vector<u8> many_types_info(u32 count) {
    Info f;
    put_header(f, 0, 1, 0, 1, 1, 1);
    put_image(f, 0, 0, 16, 2, 1, true, kSmallPlane, 1, 0);
    f.string("SYS:Tool");
    f.u32v((count + 1) * 4);
    for (u32 i = 0; i < count; ++i) {
        f.string("T" + std::to_string(i) + "=" + std::to_string(i));
    }
    f.string("CON:0/0/100/50/Window");
    return std::move(f.bytes);
}

// SelectRender set although the gadget does not highlight by image: the
// second Image is in the file all the same, as SelectRender says.
std::vector<u8> select_without_highlight_info() {
    Info f;
    put_header(f, 0, 1, 1, 1, 0, 0);
    put_image(f, 0, 0, 16, 2, 1, true, kSmallPlane, 1, 0);
    put_image(f, 0, 0, 16, 2, 1, true, kSmallPlane, 1, 0);
    f.string("Tool");
    return std::move(f.bytes);
}

// A drawer icon as icon editors of the NewIcons kind save it: complemented
// highlighting (GFLG_GADGIMAGE alone) with a second Image still stored,
// tool types after the images and the OS 2 extension at the end.
std::vector<u8> complemented_drawer_info() {
    Info f;
    f.word(0xE310);
    f.word(1);
    put_gadget(f, 218, 138, 5, 6, 4, 1, 1, 1);
    f.byte(kWBDrawer);
    f.byte(0);
    f.u32v(0);    // do_DefaultTool
    f.u32v(1);    // do_ToolTypes
    f.u32v(214);  // do_CurrentX
    f.u32v(122);  // do_CurrentY
    f.u32v(1);    // do_DrawerData
    f.u32v(0);    // do_ToolWindow
    f.u32v(0);    // do_StackSize
    // OldDrawerData
    f.word(157);
    f.word(137);
    f.word(394);
    f.word(163);
    f.byte(0xFF);
    f.byte(0xFF);
    for (u32 i = 0; i < 7; ++i) {
        f.u32v(0);  // IDCMPFlags to BitMap
    }
    f.word(102);
    f.word(72);
    f.word(0xFFFF);
    f.word(0xFFFF);
    f.word(1);  // Type
    f.u32v(0);  // dd_CurrentX
    f.u32v(0);  // dd_CurrentY
    const std::vector<u8> planes(30, 0xF8);
    put_image(f, 0, 0, 5, 5, 3, true, planes, 7, 0);
    put_image(f, 0, 0, 5, 5, 3, true, planes, 7, 0);
    f.u32v((2 + 1) * 4);
    f.string(" ");
    f.string("*** DON'T EDIT THE FOLLOWING LINES!! ***");
    f.u32v(0x0000ABCD);  // dd_Flags
    f.word(0x0F0F);       // dd_ViewModes
    return std::move(f.bytes);
}

// An Image whose ImageData is null has no plane data after it.
std::vector<u8> image_without_data_info() {
    Info f;
    put_header(f, 0, 1, 0, 1, 0, 0);
    put_image(f, 0, 0, 16, 2, 0, false, {}, 0, 2);
    f.string("Tool");
    return std::move(f.bytes);
}

std::vector<u8> project_info() {
    Info f;
    f.word(0xE310);
    f.word(1);
    put_gadget(f, 0, 0, 12, 6, 2, 1, 1, 0);  // GFLG_GADGHIMAGE
    f.byte(kWBProject);
    f.byte(0);
    f.u32v(0);
    f.u32v(0);
    f.u32v(0);
    f.u32v(0);
    f.u32v(0);
    f.u32v(0);
    f.u32v(0);
    std::vector<u8> render(12);
    std::vector<u8> select(12);
    for (u32 i = 0; i < 12; ++i) {
        render[i] = static_cast<u8>(0x10 + i);
        select[i] = static_cast<u8>(0xF0 - i);
    }
    put_image(f, 0, 0, 12, 6, 1, true, render, 1, 0);
    put_image(f, 0, 0, 12, 6, 1, true, select, 1, 0);
    return std::move(f.bytes);
}

std::vector<u8> text(const std::string& s) { return std::vector<u8>(s.begin(), s.end()); }

std::vector<AdfFile> test_files() {
    std::vector<u8> bad = tool_info();
    bad[0] = 0x12;
    bad[1] = 0x34;
    std::vector<u8> truncated = tool_info();
    truncated.pop_back();
    return {
        {"Tools/Tool.info", tool_info()},
        {"Tools/Drawer.info", drawer_info()},
        {"Tools/Project.info", project_info()},
        {"Tools/BadMagic.info", bad},
        {"Tools/Truncated.info", truncated},
        {"Tools/Many.info", many_types_info(300)},
        {"Tools/NoHighlight.info", select_without_highlight_info()},
        {"Tools/Complemented.info", complemented_drawer_info()},
        {"Tools/NoData.info", image_without_data_info()},
        {"Tools/HighRev.info", drawer_info(0x12345601)},
        {"Tools/OldRev.info", drawer_info(0)},
        {"Tools/NoIcon", text("plain file")},
        {"Tools/Sub/Deep", text("deep")},
    };
}

// One memfd mapped twice for the code region, 16 MiB of guest memory, the
// Jit, exec, dos and icon.library over them.
class Rig {
public:
    explicit Rig(const std::vector<AdfFile>& files = test_files())
        : memory_(kTestGuestBytes), image_(build_adf("TestDisk", false, files)) {
        fd_ = memfd_create("icon", 0);
        CHECK(fd_ >= 0);
        CHECK(ftruncate(fd_, static_cast<off_t>(kRegion)) == 0);
        void* rw = mmap(nullptr, kRegion, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0);
        void* rx = mmap(nullptr, kRegion, PROT_READ | PROT_EXEC, MAP_SHARED, fd_, 0);
        CHECK(rw != MAP_FAILED);
        CHECK(rx != MAP_FAILED);
        rw_ = static_cast<u8*>(rw);
        rx_ = static_cast<const u8*>(rx);
        m.cpu = CpuState{};
        m.mem = GuestMemory{memory_.data(), kTestGuestBytes};
        m.jit = nullptr;
        CHECK(g_jit.init(CodeRegion{rw_, rx_, kRegion}, m));
        g_lines.clear();
        g_log = capture;
        CHECK(g_exec.init(m, kFreeStart, kTestChipEnd, kTestGuestBytes));
        CHECK(adf_mount(image_.data(), image_.size(), volume) == FsError::Ok);
        CHECK(g_dos.init(m, g_exec, volume, nullptr, nullptr));
        CHECK(g_icon.init(m, g_exec, g_dos));
        m.cpu.a[7] = kStack;
    }

    ~Rig() {
        g_exec.set_this_task(0);
        g_exec.set_segment_loader(SegmentLoader{nullptr, nullptr});
        g_exec.set_task_host(TaskHost{});
        g_log = nullptr;
        munmap(rw_, kRegion);
        munmap(const_cast<u8*>(rx_), kRegion);
        close(fd_);
    }

    Rig(const Rig&) = delete;
    Rig& operator=(const Rig&) = delete;

    Machine m;
    AdfVolume volume{};

    u32 put8(u32 at, u32 v) {
        memory_[at] = static_cast<u8>(v);
        return at;
    }

    u32 put16(u32 at, u32 v) {
        put8(at, v >> 8);
        put8(at + 1, v);
        return at;
    }

    u32 put32(u32 at, u32 v) {
        put16(at, v >> 16);
        put16(at + 2, v);
        return at;
    }

    u32 get8(u32 at) const { return memory_[at]; }
    u32 get16(u32 at) const { return (get8(at) << 8) | get8(at + 1); }
    u32 get32(u32 at) const { return (get16(at) << 16) | get16(at + 2); }

    u32 str(u32 at, const std::string& s) {
        for (usize i = 0; i < s.size(); ++i) {
            put8(at + static_cast<u32>(i), static_cast<u8>(s[i]));
        }
        put8(at + static_cast<u32>(s.size()), 0);
        return at;
    }

    std::string read_str(u32 at) const {
        std::string s;
        while (memory_[at] != 0 && s.size() < 4096) {
            s += static_cast<char>(memory_[at++]);
        }
        return s;
    }

    // JSR -lvo(A6) with A6 = the library base, from hand-written 68000 code.
    ExitReason call(u32 base, u32 lvo) {
        put16(kCall, 0x4EAE);
        put16(kCall + 2, disp(lvo));
        put16(kCall + 4, 0x4EF8);  // JMP $400.w
        put16(kCall + 6, 0x0400);
        g_jit.flush();
        m.cpu.a[6] = base;
        m.cpu.a[7] = kStack;
        m.cpu.pc = kCall;
        return g_jit.run(1000000);
    }

    u32 result(u32 base, u32 lvo) {
        CHECK_EQ(call(base, lvo), ExitReason::Halt);
        return m.cpu.d[0];
    }

    u32 icon_call(u32 lvo, u32 a0 = 0, u32 a1 = 0, u32 d0 = 0, u32 a2 = 0) {
        m.cpu.a[0] = a0;
        m.cpu.a[1] = a1;
        m.cpu.a[2] = a2;
        m.cpu.d[0] = d0;
        return result(g_icon.base(), lvo);
    }

    u32 avail_mem() {
        m.cpu.a[0] = 0;
        m.cpu.d[1] = 0;
        return result(g_exec.exec_base(), exec_lvo::AvailMem);
    }

    u32 io_err() { return g_dos.last_error(); }

    u32 dos_call(u32 lvo, u32 d1, u32 d2 = 0) {
        m.cpu.d[1] = d1;
        m.cpu.d[2] = d2;
        return result(g_dos.dos_base(), lvo);
    }

private:
    static constexpr usize kRegion = 1 << 20;

    std::vector<u8> memory_;
    std::vector<u8> image_;
    int fd_ = -1;
    u8* rw_ = nullptr;
    const u8* rx_ = nullptr;
};

u32 get_disk_object(Rig& r, const std::string& name) {
    return r.icon_call(icon_lvo::GetDiskObject, r.str(kData, name));
}

u32 get_disk_object_new(Rig& r, const std::string& name) {
    return r.icon_call(icon_lvo::GetDiskObjectNew, r.str(kData, name));
}

u32 free_disk_object(Rig& r, u32 object) {
    r.m.cpu.a[0] = object;
    r.m.cpu.d[0] = 0;
    CHECK_EQ(r.call(g_icon.base(), icon_lvo::FreeDiskObject), ExitReason::Halt);
    return r.m.cpu.d[0];
}

// Writes the bytes as RAM:<name>.info.
void ram_icon(const std::string& name, const std::vector<u8>& bytes) {
    const u8 none = 0;
    u32 error = 0;
    CHECK(g_dos.write_file(("RAM:" + name + ".info").c_str(),
                           bytes.empty() ? &none : bytes.data(), static_cast<u32>(bytes.size()),
                           error));
}

std::vector<u8> ram_file(const std::string& path) {
    std::vector<u8> bytes(Icon::kMaxInfoBytes);
    u32 got = 0;
    u32 error = 0;
    CHECK(g_dos.read_file(path.c_str(), bytes.data(), static_cast<u32>(bytes.size()), got, error));
    bytes.resize(got);
    return bytes;
}

u32 be32_at(const std::vector<u8>& bytes, usize at) {
    return (u32{bytes[at]} << 24) | (u32{bytes[at + 1]} << 16) | (u32{bytes[at + 2]} << 8) |
           bytes[at + 3];
}

constexpr u32 kTagArea = kData + 0x1000;

// Writes a tag list with its TAG_DONE and gives its guest address.
u32 tag_list(Rig& r, const std::vector<std::pair<u32, u32>>& tags) {
    for (usize i = 0; i < tags.size(); ++i) {
        r.put32(kTagArea + static_cast<u32>(i) * 8, tags[i].first);
        r.put32(kTagArea + static_cast<u32>(i) * 8 + 4, tags[i].second);
    }
    r.put32(kTagArea + static_cast<u32>(tags.size()) * 8, 0);
    return kTagArea;
}

// The Attrs of a PNG icon file's first icOn chunk.
bool first_attrs(const std::vector<u8>& file, icon_png::Attrs& attrs) {
    icon_png::Layout layout;
    if (file.size() < sizeof icon_png::kSignature ||
        icon_png::split(file.data(), static_cast<u32>(file.size()), layout) !=
            icon_png::Split::Ok ||
        layout.first.icon_chunk == 0) {
        return false;
    }
    icon_png::parse(file.data() + layout.first.icon_data, layout.first.icon_bytes, attrs);
    return true;
}

// Whether the first icOn chunk holds the tag with the value, byte for byte.
bool has_icon_item(const std::vector<u8>& file, u32 tag, u32 value) {
    icon_png::Layout layout;
    if (icon_png::split(file.data(), static_cast<u32>(file.size()), layout) !=
            icon_png::Split::Ok ||
        layout.first.icon_chunk == 0) {
        return false;
    }
    icon_png::Reader reader{file.data() + layout.first.icon_data, layout.first.icon_bytes};
    icon_png::Item item;
    while (reader.next(item)) {
        if (item.tag == tag && item.value == value) {
            return true;
        }
    }
    return false;
}

// The bytes of a stream without its icOn chunks.
std::vector<u8> stripped_stream(const std::vector<u8>& file, const icon_png::Stream& s) {
    std::vector<u8> out(s.end - s.start);
    const u32 bytes = icon_png::strip_icon_chunks(file.data(), s, out.data());
    out.resize(bytes);
    return out;
}

// A guest Image for tests that replace an icon's render.
void put_guest_image(Rig& r, u32 at, u32 width, u32 height) {
    r.put16(at + img_LeftEdge, 0);
    r.put16(at + img_TopEdge, 0);
    r.put16(at + img_Width, width);
    r.put16(at + img_Height, height);
    r.put16(at + img_Depth, 0);
    r.put32(at + img_ImageData, 0);
    r.put8(at + img_PlanePick, 0);
    r.put8(at + img_PlaneOnOff, 2);
    r.put32(at + img_NextImage, 0);
}

void tool_icon_has_every_field() {
    Rig r;
    const u32 obj = get_disk_object(r, "Tools/Tool");
    CHECK(obj != 0);
    CHECK_EQ(r.get16(obj + do_Magic), 0xE310u);
    CHECK_EQ(r.get16(obj + do_Version), 1u);
    CHECK_EQ(r.get16(obj + do_Gadget + gg_LeftEdge), 5u);
    CHECK_EQ(r.get16(obj + do_Gadget + gg_TopEdge), 6u);
    CHECK_EQ(r.get16(obj + do_Gadget + gg_Width), 16u);
    CHECK_EQ(r.get16(obj + do_Gadget + gg_Height), 9u);
    CHECK_EQ(r.get16(obj + do_Gadget + gg_Flags), 0u);
    CHECK_EQ(r.get16(obj + do_Gadget + gg_Activation), 1u);
    CHECK_EQ(r.get16(obj + do_Gadget + gg_GadgetType), 1u);
    CHECK_EQ(r.get32(obj + do_Gadget + gg_GadgetText), 0u);
    CHECK_EQ(r.get32(obj + do_Gadget + gg_MutualExclude), 0u);
    CHECK_EQ(r.get32(obj + do_Gadget + gg_SpecialInfo), 0u);
    CHECK_EQ(r.get16(obj + do_Gadget + gg_GadgetID), 0u);
    CHECK_EQ(r.get32(obj + do_Gadget + gg_UserData), 0u);

    CHECK_EQ(r.get8(obj + do_Type), kWBTool);
    CHECK_EQ(r.get8(obj + do_Type + 1), 0u);
    CHECK_EQ(r.get32(obj + do_CurrentX), 0x00010002u);
    CHECK_EQ(r.get32(obj + do_CurrentY), 0xFFFFFFFEu);
    CHECK_EQ(r.get32(obj + do_DrawerData), 0u);
    CHECK_EQ(r.get32(obj + do_ToolWindow), 0u);
    CHECK_EQ(r.get32(obj + do_StackSize), 8192u);

    const u32 default_tool = r.get32(obj + do_DefaultTool);
    CHECK(default_tool != 0);
    CHECK(r.read_str(default_tool) == "C:Editor");

    const u32 tool_types = r.get32(obj + do_ToolTypes);
    CHECK(tool_types != 0);
    const u32 font = r.get32(tool_types);
    const u32 pubscreen = r.get32(tool_types + 4);
    const u32 stack = r.get32(tool_types + 8);
    CHECK(font != 0 && pubscreen != 0 && stack != 0);
    CHECK_EQ(r.get32(tool_types + 12), 0u);
    CHECK(r.read_str(font) == "FONT=topaz");
    CHECK(r.read_str(pubscreen) == "PUBSCREEN=Workbench");
    CHECK(r.read_str(stack) == "STACK");

    const u32 render = r.get32(obj + do_Gadget + gg_GadgetRender);
    CHECK(render != 0);
    CHECK_EQ(r.get32(obj + do_Gadget + gg_SelectRender), 0u);
    CHECK_EQ(r.get16(render + img_LeftEdge), 1u);
    CHECK_EQ(r.get16(render + img_TopEdge), 2u);
    CHECK_EQ(r.get16(render + img_Width), 16u);
    CHECK_EQ(r.get16(render + img_Height), 9u);
    CHECK_EQ(r.get16(render + img_Depth), 1u);
    CHECK_EQ(r.get8(render + img_PlanePick), 1u);
    CHECK_EQ(r.get8(render + img_PlaneOnOff), 0u);
    CHECK_EQ(r.get32(render + img_NextImage), 0u);
    const u32 data = r.get32(render + img_ImageData);
    CHECK(data != 0);
    CHECK_EQ(r.get8(data), 0xA5u);
    CHECK_EQ(r.get8(data + 1), 3u);
    CHECK_EQ(r.get8(data + 17), static_cast<u32>(17 * 3));

    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void drawer_icon_carries_the_drawer_data_and_extension() {
    Rig r;
    const u32 obj = get_disk_object(r, "Tools/Drawer");
    CHECK(obj != 0);
    CHECK_EQ(r.get8(obj + do_Type), kWBDrawer);
    CHECK_EQ(r.get32(obj + do_Gadget + gg_UserData), 1u);
    const u32 drawer = r.get32(obj + do_DrawerData);
    CHECK(drawer != 0);
    CHECK_EQ(r.get16(drawer + nw_LeftEdge), 10u);
    CHECK_EQ(r.get16(drawer + nw_TopEdge), 20u);
    CHECK_EQ(r.get16(drawer + nw_Width), 300u);
    CHECK_EQ(r.get16(drawer + nw_Height), 120u);
    CHECK_EQ(r.get8(drawer + nw_DetailPen), 1u);
    CHECK_EQ(r.get8(drawer + nw_BlockPen), 2u);
    CHECK_EQ(r.get32(drawer + nw_IDCMPFlags), 0x1234u);
    CHECK_EQ(r.get32(drawer + nw_Flags), 0x5678u);
    CHECK_EQ(r.get32(drawer + nw_FirstGadget), 0u);
    CHECK_EQ(r.get16(drawer + nw_MinWidth), 100u);
    CHECK_EQ(r.get16(drawer + nw_MinHeight), 50u);
    CHECK_EQ(r.get16(drawer + nw_MaxWidth), 400u);
    CHECK_EQ(r.get16(drawer + nw_MaxHeight), 200u);
    CHECK_EQ(r.get16(drawer + nw_Type), 1u);
    CHECK_EQ(r.get32(drawer + dd_CurrentX), 0x11223344u);
    CHECK_EQ(r.get32(drawer + dd_CurrentY), 0x55667788u);
    CHECK_EQ(r.get32(drawer + dd_Flags), 0x0000ABCDu);
    CHECK_EQ(r.get16(drawer + dd_ViewModes), 0x0F0Fu);

    const u32 render = r.get32(obj + do_Gadget + gg_GadgetRender);
    CHECK(render != 0);
    CHECK_EQ(r.get16(render + img_Width), 8u);
    CHECK_EQ(r.get16(render + img_Height), 4u);
    CHECK_EQ(r.get16(render + img_Depth), 2u);
    CHECK_EQ(r.get8(render + img_PlanePick), 3u);
    const u32 data = r.get32(render + img_ImageData);
    CHECK(data != 0);
    CHECK_EQ(r.get8(data), 0x80u);
    CHECK_EQ(r.get8(data + 8), 0x88u);
    CHECK_EQ(r.get8(data + 15), 0x8Fu);
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

// The second Image of a complemented icon is passed over, not taken for
// the tool types, and the icon keeps complementing.
void complemented_icon_skips_its_second_image() {
    Rig r;
    const u32 obj = get_disk_object(r, "Tools/Complemented");
    CHECK(obj != 0);
    CHECK_EQ(r.get8(obj + do_Type), kWBDrawer);
    CHECK_EQ(r.get32(obj + do_CurrentX), 214u);
    CHECK_EQ(r.get32(obj + do_CurrentY), 122u);
    CHECK(r.get32(obj + do_Gadget + gg_GadgetRender) != 0);
    CHECK_EQ(r.get32(obj + do_Gadget + gg_SelectRender), 0u);
    const u32 types = r.get32(obj + do_ToolTypes);
    CHECK(types != 0);
    CHECK(r.read_str(r.get32(types)) == " ");
    CHECK(r.read_str(r.get32(types + 4)) == "*** DON'T EDIT THE FOLLOWING LINES!! ***");
    CHECK_EQ(r.get32(types + 8), 0u);
    const u32 drawer = r.get32(obj + do_DrawerData);
    CHECK(drawer != 0);
    CHECK_EQ(r.get32(drawer + dd_Flags), 0x0000ABCDu);
    CHECK_EQ(r.get16(drawer + dd_ViewModes), 0x0F0Fu);
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void project_icon_has_both_images() {
    Rig r;
    const u32 obj = get_disk_object(r, "Tools/Project");
    CHECK(obj != 0);
    CHECK_EQ(r.get8(obj + do_Type), kWBProject);
    CHECK_EQ(r.get16(obj + do_Gadget + gg_Flags), 2u);
    const u32 render = r.get32(obj + do_Gadget + gg_GadgetRender);
    const u32 select = r.get32(obj + do_Gadget + gg_SelectRender);
    CHECK(render != 0);
    CHECK(select != 0);
    CHECK(render != select);
    for (u32 image : {render, select}) {
        CHECK_EQ(r.get16(image + img_Width), 12u);
        CHECK_EQ(r.get16(image + img_Height), 6u);
        CHECK_EQ(r.get16(image + img_Depth), 1u);
        CHECK_EQ(r.get8(image + img_PlanePick), 1u);
        CHECK_EQ(r.get32(image + img_NextImage), 0u);
    }
    const u32 render_data = r.get32(render + img_ImageData);
    const u32 select_data = r.get32(select + img_ImageData);
    CHECK(render_data != 0 && select_data != 0);
    CHECK_EQ(r.get8(render_data), 0x10u);
    CHECK_EQ(r.get8(render_data + 11), 0x1Bu);
    CHECK_EQ(r.get8(select_data), 0xF0u);
    CHECK_EQ(r.get8(select_data + 11), 0xE5u);
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void malformed_and_missing_icons_fail() {
    Rig r;
    const u32 magic = get_disk_object(r, "Tools/BadMagic");
    CHECK_EQ(magic, 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_WRONG_TYPE);
    const u32 truncated = get_disk_object(r, "Tools/Truncated");
    CHECK_EQ(truncated, 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_WRONG_TYPE);
    const u32 missing = get_disk_object(r, "Tools/Absent");
    CHECK_EQ(missing, 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_NOT_FOUND);
}

void free_disk_object_returns_the_memory() {
    Rig r;
    const u32 before = r.avail_mem();
    const u32 obj = get_disk_object(r, "Tools/Tool");
    CHECK(obj != 0);
    CHECK(r.avail_mem() < before);
    CHECK_EQ(free_disk_object(r, obj), 0u);
    CHECK_EQ(r.avail_mem(), before);

    // A second free of the same object frees nothing more.
    CHECK(!logged_containing("FreeDiskObject"));
    CHECK_EQ(free_disk_object(r, obj), 0u);
    CHECK(logged_containing("FreeDiskObject"));
    CHECK_EQ(r.avail_mem(), before);

    // Memory this library did not hand out is logged and left alone.
    g_lines.clear();
    CHECK_EQ(free_disk_object(r, kData + 0x100), 0u);
    CHECK(logged_containing("FreeDiskObject"));
    CHECK_EQ(free_disk_object(r, 0), 0u);
}

void dummy_release(void*, u32) {}

// With exec's table of releases full, objects still come back, unrecorded.
void objects_come_back_when_exec_has_no_release_left() {
    Rig r;
    CHECK(g_exec.init(r.m, kFreeStart, kTestChipEnd, kTestGuestBytes));
    int contexts[Exec::kMaxReleasers];
    for (u32 i = 0; i < Exec::kMaxReleasers; ++i) {
        CHECK(g_exec.add_program_releaser(&dummy_release, &contexts[i]) != 0);
    }
    CHECK(g_dos.init(r.m, g_exec, r.volume, nullptr, nullptr));
    CHECK(g_icon.init(r.m, g_exec, g_dos));
    const u32 obj = get_disk_object(r, "Tools/Tool");
    CHECK(obj != 0);
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void null_name_gives_an_empty_disk_object() {
    Rig r;
    const u32 before = r.avail_mem();
    for (u32 lvo : {icon_lvo::GetDiskObject, icon_lvo::GetDiskObjectNew}) {
        const u32 obj = r.icon_call(lvo, 0);
        CHECK(obj != 0);
        CHECK_EQ(r.get16(obj + do_Magic), 0xE310u);
        CHECK_EQ(r.get16(obj + do_Version), 1u);
        for (u32 at = do_Gadget; at < do_StackSize + 4; ++at) {
            CHECK_EQ(r.get8(obj + at), 0u);
        }
        CHECK(r.avail_mem() < before);
        CHECK_EQ(free_disk_object(r, obj), 0u);
        CHECK_EQ(r.avail_mem(), before);
    }
}

void disk_object_table_fills_without_leaking() {
    Rig r;
    IconTest::set_max_objects(g_icon, 256);
    std::vector<u32> objects;
    for (;;) {
        const u32 obj = r.icon_call(icon_lvo::GetDefDiskObject, 0, 0, kWBTool);
        if (obj == 0) {
            break;
        }
        objects.push_back(obj);
        CHECK(objects.size() < 100000);
    }
    CHECK(objects.size() >= 256);
    CHECK_EQ(r.io_err(), ERROR_NO_FREE_STORE);
    const u32 full = r.avail_mem();
    CHECK_EQ(get_disk_object(r, "Tools/Tool"), 0u);
    CHECK_EQ(r.io_err(), ERROR_NO_FREE_STORE);
    CHECK_EQ(r.avail_mem(), full);

    CHECK_EQ(free_disk_object(r, objects.back()), 0u);
    objects.pop_back();
    const u32 again = get_disk_object(r, "Tools/Tool");
    CHECK(again != 0);
    objects.push_back(again);
    for (u32 obj : objects) {
        CHECK_EQ(free_disk_object(r, obj), 0u);
    }
    CHECK(!logged_containing("FreeDiskObject"));
}

void disk_revision_is_the_low_byte_of_user_data() {
    Rig r;
    const u32 high = get_disk_object(r, "Tools/HighRev");
    CHECK(high != 0);
    CHECK_EQ(r.get32(high + do_Gadget + gg_UserData), 0x12345601u);
    const u32 high_drawer = r.get32(high + do_DrawerData);
    CHECK(high_drawer != 0);
    CHECK_EQ(r.get32(high_drawer + dd_Flags), 0x0000ABCDu);
    CHECK_EQ(r.get16(high_drawer + dd_ViewModes), 0x0F0Fu);
    CHECK_EQ(r.icon_call(icon_lvo::PutDiskObject, r.str(kData, "RAM:HighRev"), high), 1u);
    CHECK(ram_file("RAM:HighRev.info") == drawer_info(0x12345601));
    CHECK_EQ(free_disk_object(r, high), 0u);

    // An icon of revision 0 has no dd_Flags and dd_ViewModes on disk.
    const u32 old = get_disk_object(r, "Tools/OldRev");
    CHECK(old != 0);
    const u32 old_drawer = r.get32(old + do_DrawerData);
    CHECK(old_drawer != 0);
    CHECK_EQ(r.get32(old_drawer + dd_CurrentY), 0x55667788u);
    CHECK_EQ(r.get32(old_drawer + dd_Flags), 0u);
    CHECK_EQ(r.get16(old_drawer + dd_ViewModes), 0u);
    CHECK_EQ(r.icon_call(icon_lvo::PutDiskObject, r.str(kData, "RAM:OldRev"), old), 1u);
    CHECK(ram_file("RAM:OldRev.info") == drawer_info(0));
    CHECK_EQ(free_disk_object(r, old), 0u);
}

void save_object_writes_a_host_path_and_refuses_the_disk() {
    Rig r;
    const u32 object = g_icon.load_object("Tools/HighRev");
    CHECK(object != 0);
    r.put32(object + do_CurrentX, 123);
    r.put32(object + do_CurrentY, 45);
    u32 error = 0;
    CHECK(g_icon.save_object("RAM:Saved", object, error));
    CHECK_EQ(error, 0u);
    const u32 saved = g_icon.load_object("RAM:Saved");
    CHECK(saved != 0);
    CHECK_EQ(r.get32(saved + do_CurrentX), 123u);
    CHECK_EQ(r.get32(saved + do_CurrentY), 45u);
    g_icon.free_object(saved);

    CHECK(!g_icon.save_object("TestDisk:Tools/HighRev", object, error));
    CHECK_EQ(error, ERROR_DISK_WRITE_PROTECTED);
    CHECK(!g_icon.save_object("RAM:Nothing", 0, error));
    CHECK_EQ(error, ERROR_REQUIRED_ARG_MISSING);
    g_icon.free_object(object);
}

void many_tool_types_load_and_are_found() {
    Rig r;
    const u32 obj = get_disk_object(r, "Tools/Many");
    CHECK(obj != 0);
    CHECK(r.read_str(r.get32(obj + do_DefaultTool)) == "SYS:Tool");
    CHECK(r.read_str(r.get32(obj + do_ToolWindow)) == "CON:0/0/100/50/Window");
    const u32 array = r.get32(obj + do_ToolTypes);
    CHECK(array != 0);
    CHECK_EQ(array % 4, 0u);
    for (u32 i = 0; i < 300; ++i) {
        const u32 entry = r.get32(array + i * 4);
        CHECK(entry != 0);
        CHECK(r.read_str(entry) == "T" + std::to_string(i) + "=" + std::to_string(i));
    }
    CHECK_EQ(r.get32(array + 300 * 4), 0u);

    const u32 last = r.icon_call(icon_lvo::FindToolType, array, r.str(kData + 0x100, "t299"));
    CHECK(last != 0);
    CHECK(r.read_str(last) == "299");
    const u32 two = r.icon_call(icon_lvo::FindToolType, array, r.str(kData + 0x100, "T2"));
    CHECK(two != 0);
    CHECK(r.read_str(two) == "2");
    CHECK_EQ(r.icon_call(icon_lvo::FindToolType, array, r.str(kData + 0x100, "T300")), 0u);
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void an_icon_over_64_kib_loads() {
    Rig r;
    const u32 count = 6000;
    const std::vector<u8> bytes = many_types_info(count);
    CHECK(bytes.size() > 64u * 1024u);
    ram_icon("Big", bytes);
    const u32 obj = get_disk_object(r, "RAM:Big");
    CHECK(obj != 0);
    const u32 types = r.get32(obj + do_ToolTypes);
    CHECK(types != 0);
    CHECK(r.read_str(r.get32(types)) == "T0=0");
    CHECK(r.read_str(r.get32(types + (count - 1) * 4)) == "T5999=5999");
    CHECK_EQ(r.get32(types + count * 4), 0u);
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void an_icon_over_the_limit_fails_too_large() {
    Rig r;
    const std::vector<u8> bytes(Icon::kMaxInfoBytes + 1, 0);
    ram_icon("Huge", bytes);
    CHECK_EQ(get_disk_object(r, "RAM:Huge"), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_TOO_LARGE);
}

void find_tool_type_skips_entries_it_does_not_match() {
    Rig r;
    const u32 array = kData + 0x400;
    const u32 long_entry = r.str(kData + 0x1000, std::string(600, 'x'));
    const u32 key = r.str(kData + 0x1400, "KEY=value");
    const u32 keys = r.str(kData + 0x1500, "KEYS");
    const u32 empty = r.str(kData + 0x1600, "EMPTY=");
    r.put32(array, long_entry);
    r.put32(array + 4, key);
    r.put32(array + 8, keys);
    r.put32(array + 12, empty);
    r.put32(array + 16, 0);
    const u32 name = kData + 0x100;
    CHECK_EQ(r.icon_call(icon_lvo::FindToolType, array, r.str(name, "key")), key + 4);
    CHECK_EQ(r.icon_call(icon_lvo::FindToolType, array, r.str(name, "KEYS")), keys + 4);
    CHECK_EQ(r.icon_call(icon_lvo::FindToolType, array, r.str(name, "empty")), empty + 6);
    CHECK_EQ(r.icon_call(icon_lvo::FindToolType, array, r.str(name, "KE")), 0u);
    CHECK_EQ(r.icon_call(icon_lvo::FindToolType, array, r.str(name, "KEY=value")), 0u);
    CHECK_EQ(r.icon_call(icon_lvo::FindToolType, array, r.str(name, "value")), 0u);
    CHECK_EQ(r.icon_call(icon_lvo::FindToolType, array, 0), 0u);
}

void optional_parts_follow_the_gadget_flags() {
    Rig r;
    const u32 plain = get_disk_object(r, "Tools/NoHighlight");
    CHECK(plain != 0);
    CHECK(r.get32(plain + do_Gadget + gg_GadgetRender) != 0);
    CHECK_EQ(r.get32(plain + do_Gadget + gg_SelectRender), 0u);
    CHECK(r.read_str(r.get32(plain + do_DefaultTool)) == "Tool");
    CHECK_EQ(free_disk_object(r, plain), 0u);

    const u32 solid = get_disk_object(r, "Tools/NoData");
    CHECK(solid != 0);
    const u32 render = r.get32(solid + do_Gadget + gg_GadgetRender);
    CHECK(render != 0);
    CHECK_EQ(r.get16(render + img_Width), 16u);
    CHECK_EQ(r.get16(render + img_Height), 2u);
    CHECK_EQ(r.get16(render + img_Depth), 0u);
    CHECK_EQ(r.get32(render + img_ImageData), 0u);
    CHECK_EQ(r.get8(render + img_PlaneOnOff), 2u);
    CHECK(r.read_str(r.get32(solid + do_DefaultTool)) == "Tool");
    CHECK_EQ(free_disk_object(r, solid), 0u);
}

// No icon comes of the bytes, IoErr says they are no icon, and no memory
// stays allocated.
void expect_no_icon(Rig& r, const std::vector<u8>& bytes) {
    ram_icon("Bad", bytes);
    const u32 before = r.avail_mem();
    CHECK_EQ(get_disk_object(r, "RAM:Bad"), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_WRONG_TYPE);
    CHECK_EQ(r.avail_mem(), before);
}

void truncated_icons_fail_at_every_length() {
    Rig r;
    for (const std::vector<u8>& whole :
         {tool_info(), drawer_info(), project_info(), many_types_info(3)}) {
        for (usize length = 0; length < whole.size(); ++length) {
            expect_no_icon(r, std::vector<u8>(whole.begin(), whole.begin() + length));
        }
        ram_icon("Whole", whole);
        const u32 obj = get_disk_object(r, "RAM:Whole");
        CHECK(obj != 0);
        CHECK_EQ(free_disk_object(r, obj), 0u);
    }
}

void hostile_sizes_fail() {
    Rig r;
    {
        // More plane data than any file holds.
        Info f;
        put_header(f, 0, 1, 0, 0, 0, 0);
        put_image(f, 0, 0, 0x7FFF, 0x7FFF, 8, true, kSmallPlane, 1, 0);
        expect_no_icon(r, f.bytes);
    }
    {
        Info f;
        put_header(f, 0, 1, 0, 0, 0, 0);
        put_image(f, 0, 0, 0xFFF0, 2, 1, true, kSmallPlane, 1, 0);  // Width -16
        expect_no_icon(r, f.bytes);
    }
    {
        Info f;
        put_header(f, 0, 1, 0, 0, 0, 0);
        put_image(f, 0, 0, 16, 0xFFFF, 1, true, kSmallPlane, 1, 0);  // Height -1
        expect_no_icon(r, f.bytes);
    }
    {
        Info f;
        put_header(f, 0, 1, 0, 0, 0, 0);
        put_image(f, 0, 0, 16, 2, 9, true, std::vector<u8>(36), 1, 0);
        expect_no_icon(r, f.bytes);
    }
    for (u32 length : {0u, 5u, 0x7FFFFFFFu, 0xFFFFFFFFu}) {
        // A default tool with no bytes, or more than the file has.
        Info f;
        put_header(f, 0, 1, 0, 1, 0, 0);
        put_image(f, 0, 0, 16, 2, 1, true, kSmallPlane, 1, 0);
        f.u32v(length);
        f.blob({'a', 'b', 'c', 0});
        expect_no_icon(r, f.bytes);
    }
    {
        // A string the file does not terminate.
        Info f;
        put_header(f, 0, 1, 0, 1, 0, 0);
        put_image(f, 0, 0, 16, 2, 1, true, kSmallPlane, 1, 0);
        f.u32v(4);
        f.blob({'a', 'b', 'c', 'd'});
        expect_no_icon(r, f.bytes);
    }
    for (u32 table : {0u, 2u, 6u, 12u, 0x40000000u, 0xFFFFFFFCu}) {
        // A tool type table of no entries at all, of a size that is no
        // count, or of more entries than strings follow.
        Info f;
        put_header(f, 0, 1, 0, 0, 1, 0);
        put_image(f, 0, 0, 16, 2, 1, true, kSmallPlane, 1, 0);
        f.u32v(table);
        f.string("ONE=1");
        expect_no_icon(r, f.bytes);
    }
}

void put_disk_object_writes_the_bytes_it_read() {
    Rig r;
    const std::pair<const char*, std::vector<u8>> icons[] = {
        {"Tools/Tool", tool_info()},
        {"Tools/Drawer", drawer_info()},
        {"Tools/Project", project_info()},
        {"Tools/Many", many_types_info(300)},
        {"Tools/NoData", image_without_data_info()},
    };
    for (const auto& [name, bytes] : icons) {
        const u32 obj = get_disk_object(r, name);
        CHECK(obj != 0);
        CHECK_EQ(r.icon_call(icon_lvo::PutDiskObject, r.str(kData, "RAM:Out"), obj), 1u);
        CHECK_EQ(free_disk_object(r, obj), 0u);
        CHECK(ram_file("RAM:Out.info") == bytes);
    }
}

void put_disk_object_writes_every_tool_type() {
    Rig r;
    const u32 obj = get_disk_object(r, "Tools/Tool");
    CHECK(obj != 0);
    // A tool type array the program built itself, longer than the icon's.
    const u32 array = kData + 0x2000;
    const u32 strings = kData + 0x3000;
    const u32 count = 300;
    for (u32 i = 0; i < count; ++i) {
        r.put32(array + i * 4, r.str(strings + i * 8, "A" + std::to_string(i)));
    }
    r.put32(array + count * 4, 0);
    r.put32(obj + do_ToolTypes, array);
    CHECK_EQ(r.icon_call(icon_lvo::PutDiskObject, r.str(kData, "RAM:Long"), obj), 1u);
    CHECK_EQ(free_disk_object(r, obj), 0u);

    // The table follows the DiskObject, the Image, its 18 bytes of plane
    // data and the default tool "C:Editor".
    const std::vector<u8> file = ram_file("RAM:Long.info");
    const usize table = 78 + 20 + 18 + 4 + 9;
    CHECK(file.size() > table + 4);
    const u32 table_bytes = (u32{file[table]} << 24) | (u32{file[table + 1]} << 16) |
                            (u32{file[table + 2]} << 8) | file[table + 3];
    CHECK_EQ(table_bytes, (count + 1) * 4);

    const u32 copy = get_disk_object(r, "RAM:Long");
    CHECK(copy != 0);
    const u32 types = r.get32(copy + do_ToolTypes);
    CHECK(types != 0);
    CHECK(r.read_str(r.get32(types)) == "A0");
    CHECK(r.read_str(r.get32(types + (count - 1) * 4)) == "A299");
    CHECK_EQ(r.get32(types + count * 4), 0u);
    CHECK_EQ(free_disk_object(r, copy), 0u);

    // An array without an end that a file could hold is refused.
    const u32 big = get_disk_object(r, "Tools/Tool");
    CHECK(big != 0);
    const u32 scratch = g_exec.raw_alloc(128 + 20000 * 4, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(scratch != 0);
    const u32 endless = scratch + 128;
    const std::string long_type(100, 'X');
    const u32 word = r.str(scratch, long_type.c_str());
    for (u32 i = 0; i < 20000; ++i) {
        r.put32(endless + i * 4, word);
    }
    r.put32(big + do_ToolTypes, endless);
    CHECK_EQ(r.icon_call(icon_lvo::PutDiskObject, r.str(kData, "RAM:Endless"), big), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_TOO_LARGE);
    CHECK_EQ(g_dos.examine("RAM:Endless.info").kind, Dos::TargetKind::Missing);
    CHECK_EQ(free_disk_object(r, big), 0u);
}

void put_disk_object_respects_write_protection() {
    Rig r;
    const u32 obj = get_disk_object(r, "Tools/Tool");
    CHECK(obj != 0);
    CHECK_EQ(r.icon_call(icon_lvo::PutDiskObject, r.str(kData, "RAM:Kept"), obj), 1u);
    CHECK(r.dos_call(dos_lvo::SetProtection, r.str(kData + 0x100, "RAM:Kept.info"), 4) != 0);
    r.put32(obj + do_StackSize, 99999);
    CHECK_EQ(r.icon_call(icon_lvo::PutDiskObject, r.str(kData, "RAM:Kept"), obj), 0u);
    CHECK_EQ(r.io_err(), ERROR_WRITE_PROTECTED);
    CHECK(ram_file("RAM:Kept.info") == tool_info());
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void put_disk_object_refuses_what_it_cannot_write() {
    Rig r;
    const u32 obj = get_disk_object(r, "Tools/Tool");
    CHECK(obj != 0);
    CHECK_EQ(r.icon_call(icon_lvo::PutDiskObject, r.str(kData, "RAM:None"), 0), 0u);
    CHECK_EQ(r.io_err(), ERROR_REQUIRED_ARG_MISSING);
    CHECK_EQ(r.icon_call(icon_lvo::PutDiskObject, r.str(kData, "RAM:NoDir/Icon"), obj), 0u);
    CHECK_EQ(r.io_err(), ERROR_DIR_NOT_FOUND);

    // An image larger than an icon file may be.
    const u32 render = r.get32(obj + do_Gadget + gg_GadgetRender);
    r.put16(render + img_Width, 4000);
    r.put16(render + img_Height, 4000);
    r.put32(render + img_ImageData, 0x100000);
    CHECK_EQ(r.icon_call(icon_lvo::PutDiskObject, r.str(kData, "RAM:Huge"), obj), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_TOO_LARGE);
    CHECK_EQ(g_dos.examine("RAM:Huge.info").kind, Dos::TargetKind::Missing);
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void tool_type_calls_match_case_blind() {
    Rig r;
    const u32 obj = get_disk_object(r, "Tools/Tool");
    CHECK(obj != 0);
    const u32 array = r.get32(obj + do_ToolTypes);
    CHECK(array != 0);

    const u32 value = r.icon_call(icon_lvo::FindToolType, array, r.str(kData + 0x100, "font"));
    CHECK(value != 0);
    CHECK(r.read_str(value) == "topaz");
    const u32 alone = r.icon_call(icon_lvo::FindToolType, array, r.str(kData + 0x100, "STACK"));
    CHECK(alone != 0);
    CHECK(r.read_str(alone) == "");
    CHECK_EQ(r.icon_call(icon_lvo::FindToolType, array, r.str(kData + 0x100, "ABSENT")), 0u);
    CHECK_EQ(r.icon_call(icon_lvo::FindToolType, 0, r.str(kData + 0x100, "FONT")), 0u);
    CHECK_EQ(free_disk_object(r, obj), 0u);

    const u32 types = r.str(kData + 0x200, "one|Two|three");
    CHECK_EQ(r.icon_call(icon_lvo::MatchToolValue, types, r.str(kData + 0x300, "two")), 1u);
    CHECK_EQ(r.icon_call(icon_lvo::MatchToolValue, types, r.str(kData + 0x300, "THREE")), 1u);
    CHECK_EQ(r.icon_call(icon_lvo::MatchToolValue, types, r.str(kData + 0x300, "four")), 0u);
    CHECK_EQ(r.icon_call(icon_lvo::MatchToolValue, types, r.str(kData + 0x300, "tw")), 0u);
    CHECK_EQ(r.icon_call(icon_lvo::MatchToolValue, types, r.str(kData + 0x300, "twoo")), 0u);
    CHECK_EQ(r.icon_call(icon_lvo::MatchToolValue, types, r.str(kData + 0x300, "one|Two")), 0u);
    CHECK_EQ(r.icon_call(icon_lvo::MatchToolValue, types, r.str(kData + 0x300, "")), 0u);
    const u32 single = r.str(kData + 0x200, "text");
    CHECK_EQ(r.icon_call(icon_lvo::MatchToolValue, single, r.str(kData + 0x300, "TEXT")), 1u);
    CHECK_EQ(r.icon_call(icon_lvo::MatchToolValue, single, r.str(kData + 0x300, "data")), 0u);
    CHECK_EQ(r.icon_call(icon_lvo::MatchToolValue, 0, r.str(kData + 0x300, "text")), 0u);
    CHECK_EQ(r.icon_call(icon_lvo::MatchToolValue, single, 0), 0u);
}

void bump_revision_counts_copies_and_truncates() {
    Rig r;
    const u32 result = kData + 0x100;
    const u32 old = kData + 0x200;
    // The names of the BumpRevision autodoc.
    const std::pair<const char*, const char*> names[] = {
        {"foo", "copy_of_foo"},
        {"copy_of_foo", "copy_2_of_foo"},
        {"copy_2_of_foo", "copy_3_of_foo"},
        {"copy_199_of_foo", "copy_200_of_foo"},
        {"copy foo", "copy_of_copy foo"},
        {"copy_0_of_foo", "copy_1_of_foo"},
        {"012345678901234567890123456789", "copy_of_0123456789012345678901"},
        // And names that only look like copies.
        {"copy of foo", "copy_of_copy of foo"},
        {"copy_of", "copy_of_copy_of"},
        {"copy_x_of_foo", "copy_of_copy_x_of_foo"},
        {"copy_9_foo", "copy_of_copy_9_foo"},
        {"copy_99999_of_a_name_that_is_long", "copy_100000_of_a_name_that_is_"},
        {"", "copy_of_"},
    };
    for (const auto& [from, to] : names) {
        r.str(result, "the buffer holds something else before the call");
        CHECK_EQ(r.icon_call(icon_lvo::BumpRevision, result, r.str(old, from)), result);
        CHECK(r.read_str(result) == to);
        CHECK(r.read_str(result).size() <= 30);
    }
    // The new name may be built over the old one.
    CHECK_EQ(r.icon_call(icon_lvo::BumpRevision, old, r.str(old, "copy_of_foo")), old);
    CHECK(r.read_str(old) == "copy_2_of_foo");
}

void default_icons_cover_the_types() {
    Rig r;
    const struct {
        u32 type;
        u32 width;
        u32 height;
        bool drawer;
    } expected[] = {
        {kWBDisk, 35, 18, true},   {kWBDrawer, 54, 23, true}, {kWBTool, 40, 23, false},
        {kWBProject, 40, 23, false}, {kWBGarbage, 54, 23, true}, {kWBKick, 35, 18, false},
    };
    for (const auto& want : expected) {
        const u32 obj = r.icon_call(icon_lvo::GetDefDiskObject, 0, 0, want.type);
        CHECK(obj != 0);
        CHECK_EQ(r.get8(obj + do_Type), want.type);
        // The gadget renders an Image, and the icon is of the revision
        // that keeps dd_Flags and dd_ViewModes.
        CHECK_EQ(r.get16(obj + do_Gadget + gg_Flags), 4u);
        CHECK_EQ(r.get32(obj + do_Gadget + gg_UserData), 1u);
        CHECK_EQ(r.get16(obj + do_Gadget + gg_Width), want.width);
        CHECK_EQ(r.get16(obj + do_Gadget + gg_Height), want.height);
        CHECK_EQ(r.get32(obj + do_CurrentX), 0x80000000u);
        CHECK_EQ(r.get32(obj + do_CurrentY), 0x80000000u);
        CHECK_EQ(r.get32(obj + do_StackSize) != 0, true);
        const u32 render = r.get32(obj + do_Gadget + gg_GadgetRender);
        CHECK(render != 0);
        CHECK_EQ(r.get16(render + img_Width), want.width);
        CHECK_EQ(r.get16(render + img_Height), want.height);
        CHECK_EQ(r.get16(render + img_Depth), 2u);
        CHECK_EQ(r.get8(render + img_PlanePick), 3u);
        CHECK(r.get32(render + img_ImageData) != 0);
        CHECK_EQ(r.get32(obj + do_DrawerData) != 0, want.drawer);
        CHECK_EQ(free_disk_object(r, obj), 0u);
    }
    // The Ram Disk's own picture: a disk object the size of its module.
    const u32 ram = g_icon.ram_disk_object();
    CHECK(ram != 0);
    CHECK_EQ(r.get8(ram + do_Type), kWBDisk);
    CHECK_EQ(r.get16(ram + do_Gadget + gg_Width), 36u);
    CHECK_EQ(r.get16(ram + do_Gadget + gg_Height), 18u);
    CHECK(r.get32(ram + do_DrawerData) != 0);
    CHECK_EQ(free_disk_object(r, ram), 0u);
    for (u32 type : {0u, 6u, 8u, 99u}) {  // WBDEVICE and WBAPPICON have no default
        CHECK_EQ(r.icon_call(icon_lvo::GetDefDiskObject, 0, 0, type), 0u);
        CHECK_EQ(r.io_err(), ERROR_OBJECT_WRONG_TYPE);
    }

    const u32 tool = r.icon_call(icon_lvo::GetDefDiskObject, 0, 0, kWBTool);
    CHECK(tool != 0);
    CHECK_EQ(r.icon_call(icon_lvo::PutDefDiskObject, tool), 0u);
    CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);
    CHECK_EQ(free_disk_object(r, tool), 0u);
}

void get_disk_object_new_falls_back_to_defaults() {
    Rig r;
    const u32 file = get_disk_object_new(r, "Tools/NoIcon");
    CHECK(file != 0);
    CHECK_EQ(r.get8(file + do_Type), kWBProject);
    CHECK(r.get32(file + do_Gadget + gg_GadgetRender) != 0);
    CHECK_EQ(free_disk_object(r, file), 0u);

    const u32 dir = get_disk_object_new(r, "Tools/Sub");
    CHECK(dir != 0);
    CHECK_EQ(r.get8(dir + do_Type), kWBDrawer);
    CHECK(r.get32(dir + do_DrawerData) != 0);
    CHECK_EQ(free_disk_object(r, dir), 0u);

    const u32 volume = get_disk_object_new(r, "TestDisk:");
    CHECK(volume != 0);
    CHECK_EQ(r.get8(volume + do_Type), kWBDisk);
    CHECK(r.get32(volume + do_DrawerData) != 0);
    CHECK_EQ(free_disk_object(r, volume), 0u);

    const u32 missing = get_disk_object_new(r, "Tools/Nope");
    CHECK(missing != 0);
    CHECK_EQ(r.get8(missing + do_Type), kWBProject);
    CHECK_EQ(free_disk_object(r, missing), 0u);

    // An icon that is there but does not load is replaced by a default too.
    CHECK_EQ(get_disk_object(r, "Tools/Truncated"), 0u);
    const u32 malformed = get_disk_object_new(r, "Tools/Truncated");
    CHECK(malformed != 0);
    CHECK_EQ(r.get8(malformed + do_Type), kWBProject);
    CHECK_EQ(free_disk_object(r, malformed), 0u);

    // A real icon wins over the default.
    const u32 real = get_disk_object_new(r, "Tools/Drawer");
    CHECK(real != 0);
    CHECK_EQ(r.get16(real + do_Gadget + gg_Width), 8u);
    CHECK_EQ(free_disk_object(r, real), 0u);

    // A name too long for a path has no object to take a type from.
    CHECK_EQ(get_disk_object_new(r, std::string(300, 'n')), 0u);
    CHECK_EQ(r.io_err(), ERROR_INVALID_COMPONENT_NAME);
}

void put_disk_object_round_trips_on_ram() {
    Rig r;
    const u32 obj = get_disk_object(r, "Tools/Tool");
    CHECK(obj != 0);
    CHECK_EQ(r.icon_call(icon_lvo::PutDiskObject, r.str(kData, "RAM:Copy"), obj), 1u);
    CHECK_EQ(g_dos.examine("RAM:Copy.info").kind, Dos::TargetKind::File);

    const u32 copy = get_disk_object(r, "RAM:Copy");
    CHECK(copy != 0);
    CHECK(copy != obj);
    CHECK_EQ(r.get16(copy + do_Magic), 0xE310u);
    CHECK_EQ(r.get16(copy + do_Version), 1u);
    CHECK_EQ(r.get8(copy + do_Type), kWBTool);
    CHECK_EQ(r.get16(copy + do_Gadget + gg_LeftEdge), 5u);
    CHECK_EQ(r.get16(copy + do_Gadget + gg_TopEdge), 6u);
    CHECK_EQ(r.get16(copy + do_Gadget + gg_Width), 16u);
    CHECK_EQ(r.get16(copy + do_Gadget + gg_Height), 9u);
    CHECK_EQ(r.get32(copy + do_CurrentX), 0x00010002u);
    CHECK_EQ(r.get32(copy + do_CurrentY), 0xFFFFFFFEu);
    CHECK_EQ(r.get32(copy + do_StackSize), 8192u);
    CHECK(r.read_str(r.get32(copy + do_DefaultTool)) == "C:Editor");
    const u32 types = r.get32(copy + do_ToolTypes);
    CHECK(types != 0);
    CHECK(r.read_str(r.get32(types)) == "FONT=topaz");
    CHECK(r.read_str(r.get32(types + 4)) == "PUBSCREEN=Workbench");
    CHECK(r.read_str(r.get32(types + 8)) == "STACK");
    CHECK_EQ(r.get32(types + 12), 0u);
    const u32 a = r.get32(obj + do_Gadget + gg_GadgetRender);
    const u32 b = r.get32(copy + do_Gadget + gg_GadgetRender);
    CHECK_EQ(r.get16(b + img_Width), r.get16(a + img_Width));
    CHECK_EQ(r.get16(b + img_Height), r.get16(a + img_Height));
    CHECK_EQ(r.get16(b + img_Depth), r.get16(a + img_Depth));
    CHECK_EQ(r.get8(b + img_PlanePick), r.get8(a + img_PlanePick));
    CHECK_EQ(r.get8(b + img_PlaneOnOff), r.get8(a + img_PlaneOnOff));
    const u32 ad = r.get32(a + img_ImageData);
    const u32 bd = r.get32(b + img_ImageData);
    for (u32 i = 0; i < 18; ++i) {
        CHECK_EQ(r.get8(bd + i), r.get8(ad + i));
    }
    CHECK_EQ(free_disk_object(r, copy), 0u);
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

// The bytes an OS 3.5 or OS 4 icon appends after its classic parts: an IFF
// FORM ICON with a FACE chunk.
std::vector<u8> form_icon_tail() {
    std::vector<u8> tail = {'F', 'O', 'R', 'M', 0, 0, 0, 0x20, 'I', 'C', 'O', 'N',
                            'F', 'A', 'C', 'E', 0, 0, 0, 0x1C};
    for (u32 i = 0; i < 20; ++i) {
        tail.push_back(static_cast<u8>(0x40 + i));
    }
    return tail;
}

std::vector<u8> tool_info_with_tail() {
    std::vector<u8> bytes = tool_info();
    const std::vector<u8> tail = form_icon_tail();
    bytes.insert(bytes.end(), tail.begin(), tail.end());
    return bytes;
}

std::vector<u8> tool_info_with_colour(const std::vector<u8>& tail) {
    std::vector<u8> bytes = tool_info();
    bytes.insert(bytes.end(), tail.begin(), tail.end());
    return bytes;
}

void a_classic_icon_keeps_its_form_icon_on_put() {
    Rig r;
    const std::vector<u8> bytes = tool_info_with_tail();
    const usize classic = tool_info().size();
    CHECK_EQ(bytes.size(), classic + 40);
    ram_icon("Tail", bytes);
    const u32 obj = get_disk_object(r, "RAM:Tail");
    CHECK(obj != 0);
    r.put32(obj + do_CurrentX, 0x11223344);
    CHECK_EQ(r.icon_call(icon_lvo::PutDiskObject, r.str(kData, "RAM:Copy"), obj), 1u);
    const std::vector<u8> saved = ram_file("RAM:Copy.info");
    CHECK_EQ(saved.size(), bytes.size());
    CHECK(std::equal(bytes.begin() + static_cast<long>(classic), bytes.end(),
                     saved.begin() + static_cast<long>(classic)));
    const u32 copy = get_disk_object(r, "RAM:Copy");
    CHECK(copy != 0);
    CHECK_EQ(r.get32(copy + do_CurrentX), 0x11223344u);
    CHECK_EQ(free_disk_object(r, copy), 0u);
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void a_replaced_image_drops_the_form_icon() {
    Rig r;
    ram_icon("Tail", tool_info_with_tail());
    const u32 obj = get_disk_object(r, "RAM:Tail");
    CHECK(obj != 0);
    const u32 image = kData + 0x2000;
    r.put16(image + img_LeftEdge, 0);
    r.put16(image + img_TopEdge, 0);
    r.put16(image + img_Width, 16);
    r.put16(image + img_Height, 9);
    r.put16(image + img_Depth, 0);
    r.put32(image + img_ImageData, 0);
    r.put8(image + img_PlanePick, 0);
    r.put8(image + img_PlaneOnOff, 2);
    r.put32(image + img_NextImage, 0);
    r.put32(obj + do_Gadget + gg_GadgetRender, image);
    CHECK_EQ(r.icon_call(icon_lvo::PutDiskObject, r.str(kData, "RAM:Copy"), obj), 1u);
    // The new Image has no plane data, and the tail is gone.
    CHECK_EQ(ram_file("RAM:Copy.info").size(), tool_info().size() - 18);
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void a_changed_plane_drops_the_form_icon() {
    Rig r;
    ram_icon("Tail", tool_info_with_tail());
    const u32 obj = get_disk_object(r, "RAM:Tail");
    CHECK(obj != 0);
    const u32 render = r.get32(obj + do_Gadget + gg_GadgetRender);
    const u32 data = r.get32(render + img_ImageData);
    CHECK(data != 0);
    r.put8(data, r.get8(data) ^ 0xFF);
    CHECK_EQ(r.icon_call(icon_lvo::PutDiskObject, r.str(kData, "RAM:Copy"), obj), 1u);
    CHECK_EQ(ram_file("RAM:Copy.info").size(), tool_info().size());
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

// The palette run length encoded, as OS 3.5 writes it, and an ARGB image
// that does not inflate next to IMAG ones.
void a_packed_palette_and_a_damaged_argb_still_show() {
    Rig r;
    const std::vector<u8> packed = {5, 10, 20, 30, 40, 50, 60};
    const std::vector<u8> bad_argb(14, 0);
    IffIcon colour;
    colour.chunk("FACE", face(2, 1, 1, 5))
        .chunk("IMAG", imag(1, 0, 2, 2, 0, {1, 0}, packed, 1))
        .chunk("ARGB", bad_argb);
    ram_icon("ColourPacked", tool_info_with_colour(colour.form()));
    const u32 obj = get_disk_object(r, "RAM:ColourPacked");
    CHECK(obj != 0);
    IconTest::Colour block;
    CHECK(IconTest::colour(g_icon, obj, block));
    CHECK(block.palette_mapped);
    CHECK_EQ(block.palette_colours[0], 2u);
    CHECK_EQ(r.get8(block.addr + block.argb + 1), 40u);
    CHECK_EQ(r.get8(block.addr + block.argb + 5), 10u);
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void a_classic_imag_icon_shows_its_colours() {
    Rig r;
    const std::vector<u8> palette = {10, 20, 30, 40, 50, 60, 70, 80, 90, 100, 110, 120};
    const std::vector<u8> indices = {0, 1, 2, 3, 3, 2, 1, 0};
    IffIcon colour;
    colour.chunk("FACE", face(4, 2, 1, 11))
        .chunk("IMAG", imag(2, 0, 3, 4, 1, indices, palette));
    ram_icon("ColourRaw", tool_info_with_colour(colour.form()));
    const u32 obj = get_disk_object(r, "RAM:ColourRaw");
    CHECK(obj != 0);
    CHECK_EQ(r.get32(obj + do_StackSize), 8192u);
    IconTest::Colour block;
    CHECK(IconTest::colour(g_icon, obj, block));
    CHECK_EQ(block.real, 1u);
    CHECK_EQ(block.width, 4u);
    CHECK_EQ(block.height, 2u);
    CHECK(block.palette_mapped);
    CHECK_EQ(block.palette_colours[0], 4u);
    CHECK_EQ(block.transparent[0], 1u);
    CHECK_EQ(r.get8(block.addr + block.argb), 255u);
    CHECK_EQ(r.get8(block.addr + block.argb + 1), 10u);
    CHECK_EQ(r.get8(block.addr + block.argb + 2), 20u);
    CHECK_EQ(r.get8(block.addr + block.argb + 3), 30u);
    // Index 1 is the transparent colour: its alpha is zero.
    CHECK_EQ(r.get8(block.addr + block.argb + 4), 0u);
    CHECK_EQ(r.get8(block.addr + block.argb + 5), 40u);
    // The selected image is made from the normal one.
    const u32 image_bytes = block.width * block.height * 4;
    CHECK_EQ(r.get8(block.addr + block.argb + image_bytes), 255u);
    CHECK_EQ(r.get8(block.addr + block.argb + image_bytes + 1), 6u);
    CHECK_EQ(r.get8(block.addr + block.argb + image_bytes + 2), 13u);
    for (u32 i = 0; i < 8; ++i) {
        CHECK_EQ(r.get8(block.addr + block.chunky[0] + i), static_cast<u32>(indices[i]));
    }
    for (u32 i = 0; i < 12; ++i) {
        CHECK_EQ(r.get8(block.addr + block.palette[0] + i), static_cast<u32>(palette[i]));
    }
    const u32 row = icon_png::row_bytes(4);
    CHECK_EQ(r.get8(block.addr + block.mask[0]), 0xB0u);
    CHECK_EQ(r.get8(block.addr + block.mask[0] + row), 0xD0u);

    const u32 out = kData + 0x1800;
    CHECK_EQ(r.icon_call(icon_lvo::IconControlA, obj,
                         tag_list(r, {{tag::ctrl::IsPaletteMapped, out},
                                      {tag::ctrl::GetPaletteSize1, out + 4},
                                      {tag::ctrl::GetPalette1, out + 8},
                                      {tag::ctrl::GetImageData1, out + 12},
                                      {tag::ctrl::GetTransparentColor1, out + 16},
                                      {tag::ctrl::GetPaletteSize2, out + 20},
                                      {tag::ctrl::GetPalette2, out + 24},
                                      {tag::ctrl::GetImageData2, out + 28},
                                      {tag::ctrl::GetTransparentColor2, out + 32}})),
             9u);
    CHECK_EQ(r.get32(out), 1u);
    CHECK_EQ(r.get32(out + 4), 4u);
    CHECK_EQ(r.get32(out + 8), block.addr + block.palette[0]);
    CHECK_EQ(r.get32(out + 12), block.addr + block.chunky[0]);
    CHECK_EQ(r.get32(out + 16), 1u);
    CHECK_EQ(r.get32(out + 20), 0u);
    CHECK_EQ(r.get32(out + 24), 0u);
    CHECK_EQ(r.get32(out + 28), 0u);
    CHECK_EQ(r.get32(out + 32), 0xFFFFFFFFu);
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void a_classic_rle_imag_icon_decodes() {
    Rig r;
    const std::vector<u8> palette = {0, 0, 0, 200, 100, 50, 9, 9, 9, 1, 2, 3};
    // One value repeated three times, then one copied: 1, 1, 1, 0.
    const std::vector<u8> image = {0xFE, 0x40, 0x00};
    IffIcon colour;
    colour.chunk("FACE", face(4, 1))
        .chunk("IMAG", imag(2, 1, 2, 4, 0, image, palette));
    ram_icon("ColourRle", tool_info_with_colour(colour.form()));
    const u32 obj = get_disk_object(r, "RAM:ColourRle");
    CHECK(obj != 0);
    IconTest::Colour block;
    CHECK(IconTest::colour(g_icon, obj, block));
    CHECK_EQ(block.real, 1u);
    CHECK(block.palette_mapped);
    for (u32 i = 0; i < 4; ++i) {
        CHECK_EQ(r.get8(block.addr + block.chunky[0] + i), i == 3 ? 0u : 1u);
    }
    CHECK_EQ(r.get8(block.addr + block.argb), 255u);
    CHECK_EQ(r.get8(block.addr + block.argb + 1), 200u);
    CHECK_EQ(r.get8(block.addr + block.argb + 2), 100u);
    CHECK_EQ(r.get8(block.addr + block.argb + 3), 50u);
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void a_second_classic_imag_reuses_the_palette() {
    Rig r;
    const std::vector<u8> palette = {0, 0, 0, 255, 0, 255};
    const std::vector<u8> first = {0, 1, 1, 0};
    const std::vector<u8> second = {1, 1, 0, 0};
    IffIcon colour;
    colour.chunk("FACE", face(4, 1))
        .chunk("IMAG", imag(1, 0, 2, 2, 0, first, palette))
        .chunk("IMAG", imag(1, 0, 0, 2, 0, second, {}));
    ram_icon("ColourReuse", tool_info_with_colour(colour.form()));
    const u32 obj = get_disk_object(r, "RAM:ColourReuse");
    CHECK(obj != 0);
    IconTest::Colour block;
    CHECK(IconTest::colour(g_icon, obj, block));
    CHECK_EQ(block.real, 2u);
    CHECK(block.palette_mapped);
    CHECK_EQ(block.palette_colours[0], 2u);
    CHECK_EQ(block.palette_colours[1], 2u);
    for (u32 i = 0; i < 6; ++i) {
        CHECK_EQ(r.get8(block.addr + block.palette[1] + i),
                 r.get8(block.addr + block.palette[0] + i));
    }
    CHECK_EQ(block.transparent[0], 0xFFFFFFFFu);
    CHECK_EQ(block.transparent[1], 0xFFFFFFFFu);
    for (u32 i = 0; i < 4; ++i) {
        CHECK_EQ(r.get8(block.addr + block.chunky[1] + i), static_cast<u32>(second[i]));
    }
    const u32 second_argb = block.argb + block.width * block.height * 4;
    CHECK_EQ(r.get8(block.addr + second_argb), 255u);
    CHECK_EQ(r.get8(block.addr + second_argb + 1), 255u);
    CHECK_EQ(r.get8(block.addr + second_argb + 2), 0u);
    CHECK_EQ(r.get8(block.addr + second_argb + 3), 255u);
    const u32 out = kData + 0x1800;
    CHECK_EQ(r.icon_call(icon_lvo::IconControlA, obj,
                         tag_list(r, {{tag::ctrl::GetPaletteSize2, out},
                                      {tag::ctrl::GetPalette2, out + 4},
                                      {tag::ctrl::GetImageData2, out + 8},
                                      {tag::ctrl::GetTransparentColor2, out + 12}})),
             4u);
    CHECK_EQ(r.get32(out), 2u);
    CHECK_EQ(r.get32(out + 4), block.addr + block.palette[1]);
    CHECK_EQ(r.get32(out + 8), block.addr + block.chunky[1]);
    CHECK_EQ(r.get32(out + 12), 0xFFFFFFFFu);
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void a_classic_argb_icon_shows_its_colours() {
    Rig r;
    std::vector<u8> normal(4 * 2 * 4);
    std::vector<u8> selected(4 * 2 * 4);
    for (u32 i = 0; i < 8; ++i) {
        normal[i * 4] = 255;
        normal[i * 4 + 1] = 255;
        normal[i * 4 + 2] = 0;
        normal[i * 4 + 3] = 255;
        selected[i * 4] = 255;
        selected[i * 4 + 1] = 0;
        selected[i * 4 + 2] = 255;
        selected[i * 4 + 3] = 255;
    }
    IffIcon colour;
    colour.chunk("FACE", face(4, 2, 1))
        .chunk("ARGB", argb_chunk(normal))
        .chunk("ARGB", argb_chunk(selected));
    ram_icon("ColourArgb", tool_info_with_colour(colour.form()));
    const u32 obj = get_disk_object(r, "RAM:ColourArgb");
    CHECK(obj != 0);
    IconTest::Colour block;
    CHECK(IconTest::colour(g_icon, obj, block));
    CHECK_EQ(block.real, 2u);
    CHECK(!block.palette_mapped);
    const u32 image_bytes = block.width * block.height * 4;
    for (u32 i = 0; i < image_bytes; ++i) {
        CHECK_EQ(r.get8(block.addr + block.argb + i), static_cast<u32>(normal[i]));
        CHECK_EQ(r.get8(block.addr + block.argb + image_bytes + i),
                 static_cast<u32>(selected[i]));
    }
    const u32 row = icon_png::row_bytes(4);
    for (u32 i = 0; i < 2 * row; ++i) {
        // Four pixels set in the first byte of each row, the rest padding.
        const u32 expected = i % row == 0 ? 0xF0u : 0u;
        CHECK_EQ(r.get8(block.addr + block.mask[0] + i), expected);
        CHECK_EQ(r.get8(block.addr + block.mask[1] + i), expected);
    }
    const u32 out = kData + 0x1800;
    CHECK_EQ(r.icon_call(icon_lvo::IconControlA, obj,
                         tag_list(r, {{tag::ctrl::IsPaletteMapped, out},
                                      {tag::ctrl::GetPaletteSize1, out + 4},
                                      {tag::ctrl::GetPalette1, out + 8},
                                      {tag::ctrl::GetImageData1, out + 12},
                                      {tag::ctrl::GetTransparentColor1, out + 16}})),
             5u);
    CHECK_EQ(r.get32(out), 0u);
    CHECK_EQ(r.get32(out + 4), 0u);
    CHECK_EQ(r.get32(out + 8), 0u);
    CHECK_EQ(r.get32(out + 12), 0u);
    CHECK_EQ(r.get32(out + 16), 0xFFFFFFFFu);
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void broken_classic_colour_parts_are_ignored() {
    Rig r;
    const std::vector<u8> palette = {0, 0, 0, 255, 0, 255, 1, 2, 3, 4, 5, 6};
    IffIcon no_face;
    no_face.chunk("FACE", {}).chunk(
        "IMAG", imag(2, 0, 2, 4, 0, {0, 1, 2, 3}, palette));
    ram_icon("ColourNoFace", tool_info_with_colour(no_face.form()));
    const u32 no_face_obj = get_disk_object(r, "RAM:ColourNoFace");
    CHECK(no_face_obj != 0);
    CHECK_EQ(r.get32(no_face_obj + do_StackSize), 8192u);
    IconTest::Colour block;
    CHECK(IconTest::colour(g_icon, no_face_obj, block));
    CHECK_EQ(block.real, 0u);
    CHECK(logged_containing("damaged colour part"));
    CHECK_EQ(free_disk_object(r, no_face_obj), 0u);

    // A copy run of 128 values past the four the image holds.
    IffIcon overrun;
    overrun.chunk("FACE", face(4, 1))
        .chunk("IMAG", imag(2, 1, 2, 4, 0, {127}, palette));
    ram_icon("ColourOverrun", tool_info_with_colour(overrun.form()));
    const u32 overrun_obj = get_disk_object(r, "RAM:ColourOverrun");
    CHECK(overrun_obj != 0);
    CHECK_EQ(r.get32(overrun_obj + do_StackSize), 8192u);
    CHECK(IconTest::colour(g_icon, overrun_obj, block));
    CHECK_EQ(block.real, 0u);
    CHECK_EQ(free_disk_object(r, overrun_obj), 0u);

    // A FORM whose length runs past the kept tail.
    IffIcon cut;
    cut.chunk("FACE", face(4, 1));
    std::vector<u8> form = cut.form();
    form[7] = 0xFF;
    ram_icon("ColourCut", tool_info_with_colour(form));
    const u32 cut_obj = get_disk_object(r, "RAM:ColourCut");
    CHECK(cut_obj != 0);
    CHECK(IconTest::colour(g_icon, cut_obj, block));
    CHECK_EQ(block.real, 0u);
    CHECK_EQ(free_disk_object(r, cut_obj), 0u);
}

void a_default_icon_is_marked_default() {
    Rig r;
    const u32 def = r.icon_call(icon_lvo::GetDefDiskObject, 0, 0, kWBTool);
    CHECK(def != 0);
    CHECK(IconTest::is_default(g_icon, def));
    CHECK_EQ(free_disk_object(r, def), 0u);
    const u32 load = get_disk_object(r, "Tools/Tool");
    CHECK(load != 0);
    CHECK(!IconTest::is_default(g_icon, load));
    CHECK_EQ(free_disk_object(r, load), 0u);
    const u32 fallback = get_disk_object_new(r, "Tools/Nope");
    CHECK(fallback != 0);
    CHECK(IconTest::is_default(g_icon, fallback));
    CHECK_EQ(free_disk_object(r, fallback), 0u);
}

void put_disk_object_writes_only_ram() {
    Rig r;
    const u32 obj = get_disk_object(r, "Tools/Tool");
    CHECK(obj != 0);
    CHECK_EQ(r.icon_call(icon_lvo::PutDiskObject, r.str(kData, "Tools/Written"), obj), 0u);
    CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void delete_disk_object_removes_the_icon() {
    Rig r;
    const u32 obj = get_disk_object(r, "Tools/Tool");
    CHECK(obj != 0);
    CHECK_EQ(r.icon_call(icon_lvo::PutDiskObject, r.str(kData, "RAM:Gone"), obj), 1u);
    CHECK_EQ(free_disk_object(r, obj), 0u);
    const u32 again = get_disk_object(r, "RAM:Gone");
    CHECK(again != 0);
    CHECK_EQ(free_disk_object(r, again), 0u);
    CHECK_EQ(r.icon_call(icon_lvo::DeleteDiskObject, r.str(kData, "RAM:Gone")), 1u);
    CHECK_EQ(get_disk_object(r, "RAM:Gone"), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_NOT_FOUND);
    CHECK_EQ(r.icon_call(icon_lvo::DeleteDiskObject, r.str(kData, "RAM:Gone")), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_NOT_FOUND);

    // An icon on the read-only volume stays.
    CHECK_EQ(r.icon_call(icon_lvo::DeleteDiskObject, r.str(kData, "Tools/Tool")), 0u);
    CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);
    const u32 kept = get_disk_object(r, "Tools/Tool");
    CHECK(kept != 0);
    CHECK_EQ(free_disk_object(r, kept), 0u);
    CHECK_EQ(r.icon_call(icon_lvo::DeleteDiskObject, 0), 0u);
    CHECK_EQ(r.io_err(), ERROR_INVALID_COMPONENT_NAME);
}

void a_dual_png_tool_icon_has_every_field() {
    Rig r;
    IconChunk icon;
    icon.num(icon_png::attr::StackSize, 8192)
        .num(icon_png::attr::Type, kWBTool)
        .num(icon_png::attr::IconX, 40)
        .num(icon_png::attr::IconY, 50)
        .text(icon_png::attr::DefaultTool, "C:More")
        .text(icon_png::attr::ToolType, "DONOTWAIT")
        .text(icon_png::attr::ToolType, "WINDOW=CON:")
        .text(icon_png::attr::ToolWindow, "CON:0/0/200/100");
    ram_icon("PngTool", png_icon(24, 16, pattern(24, 16, 0xFF00FF),
                                 pattern(24, 16, 0x00FFFF), &icon));
    const u32 obj = get_disk_object(r, "RAM:PngTool");
    CHECK(obj != 0);
    CHECK_EQ(r.get16(obj + do_Magic), 0xE310u);
    CHECK_EQ(r.get16(obj + do_Version), 1u);
    CHECK_EQ(r.get8(obj + do_Type), kWBTool);
    CHECK_EQ(r.get32(obj + do_CurrentX), 40u);
    CHECK_EQ(r.get32(obj + do_CurrentY), 50u);
    CHECK_EQ(r.get32(obj + do_StackSize), 8192u);
    CHECK_EQ(r.get32(obj + do_DrawerData), 0u);
    CHECK_EQ(r.get16(obj + do_Gadget + gg_LeftEdge), 0u);
    CHECK_EQ(r.get16(obj + do_Gadget + gg_TopEdge), 0u);
    CHECK_EQ(r.get16(obj + do_Gadget + gg_Width), 24u);
    CHECK_EQ(r.get16(obj + do_Gadget + gg_Height), 16u);
    CHECK_EQ(r.get16(obj + do_Gadget + gg_Flags), 6u);
    CHECK_EQ(r.get16(obj + do_Gadget + gg_Activation), 1u);
    CHECK_EQ(r.get16(obj + do_Gadget + gg_GadgetType), 1u);
    CHECK_EQ(r.get32(obj + do_Gadget + gg_UserData), 1u);
    CHECK(r.read_str(r.get32(obj + do_DefaultTool)) == "C:More");
    const u32 window = r.get32(obj + do_ToolWindow);
    CHECK(window != 0);
    CHECK(r.read_str(window) == "CON:0/0/200/100");
    const u32 types = r.get32(obj + do_ToolTypes);
    CHECK(types != 0);
    CHECK(r.read_str(r.get32(types)) == "DONOTWAIT");
    CHECK(r.read_str(r.get32(types + 4)) == "WINDOW=CON:");
    CHECK_EQ(r.get32(types + 8), 0u);
    for (u32 which : {ndk::gg_GadgetRender, ndk::gg_SelectRender}) {
        const u32 image = r.get32(obj + do_Gadget + which);
        CHECK(image != 0);
        CHECK_EQ(r.get16(image + img_Width), 24u);
        CHECK_EQ(r.get16(image + img_Height), 16u);
        CHECK_EQ(r.get16(image + img_Depth), 2u);
        CHECK_EQ(r.get8(image + img_PlanePick), 3u);
        CHECK(r.get32(image + img_ImageData) != 0);
    }
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void a_single_png_without_icon_chunk_is_typed_by_its_object() {
    Rig r;
    u32 error = 0;
    const char plain[] = "plain";
    CHECK(g_dos.write_file("RAM:Plain", reinterpret_cast<const u8*>(plain),
                           static_cast<u32>(sizeof plain - 1), error));
    const std::vector<u8> hunk = {0x00, 0x00, 0x03, 0xF3, 0, 0, 0, 0};
    CHECK(g_dos.write_file("RAM:Hunk", hunk.data(), static_cast<u32>(hunk.size()), error));
    CHECK(g_dos.make_dir("RAM:Dir", error));
    const std::vector<u8> png = png_icon(16, 16, pattern(16, 16, 0x112233), {}, nullptr);
    ram_icon("Plain", png);
    ram_icon("Hunk", png);
    ram_icon("Dir", png);
    ram_icon("Disk", png);
    const struct {
        const char* name;
        u32 type;
        bool drawer;
    } cases[] = {
        {"RAM:Plain", kWBProject, false},
        {"RAM:Hunk", kWBTool, false},
        {"RAM:Dir", kWBDrawer, true},
        {"RAM:Disk", kWBDisk, true},
    };
    for (const auto& want : cases) {
        const u32 obj = get_disk_object(r, want.name);
        CHECK(obj != 0);
        CHECK_EQ(r.get8(obj + do_Type), want.type);
        CHECK_EQ(r.get32(obj + do_CurrentX), 0x80000000u);
        CHECK_EQ(r.get32(obj + do_CurrentY), 0x80000000u);
        CHECK_EQ(r.get32(obj + do_StackSize), 4096u);
        CHECK_EQ(r.get16(obj + do_Gadget + gg_Flags), 4u);
        const u32 drawer = r.get32(obj + do_DrawerData);
        CHECK_EQ(drawer != 0, want.drawer);
        if (want.drawer) {
            CHECK_EQ(r.get16(drawer + nw_Width), 305u);
            CHECK_EQ(r.get16(drawer + nw_Height), 100u);
        }
        CHECK_EQ(free_disk_object(r, obj), 0u);
    }
}

void a_project_type_on_a_directory_becomes_a_drawer() {
    Rig r;
    u32 error = 0;
    CHECK(g_dos.make_dir("RAM:TypedDir", error));
    IconChunk icon;
    icon.num(icon_png::attr::Type, kWBProject);
    ram_icon("TypedDir", png_icon(8, 8, pattern(8, 8, 0x334455), {}, &icon));
    const u32 obj = get_disk_object(r, "RAM:TypedDir");
    CHECK(obj != 0);
    CHECK_EQ(r.get8(obj + do_Type), kWBDrawer);
    CHECK(r.get32(obj + do_DrawerData) != 0);
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void drawer_items_fill_the_drawer_data() {
    Rig r;
    IconChunk icon;
    icon.num(icon_png::attr::Type, kWBDrawer)
        .num(icon_png::attr::DrawerX, 20)
        .num(icon_png::attr::DrawerY, 30)
        .num(icon_png::attr::DrawerWidth, 600)
        .num(icon_png::attr::DrawerHeight, 199)
        .num(icon_png::attr::DrawerCurrentX, 5)
        .num(icon_png::attr::DrawerCurrentY, 6)
        .num(icon_png::attr::DrawerFlags2, 2)
        .num(icon_png::attr::ViewModes, 1);
    ram_icon("PngDrawer", png_icon(16, 16, pattern(16, 16, 0x667788), {}, &icon));
    const u32 obj = get_disk_object(r, "RAM:PngDrawer");
    CHECK(obj != 0);
    const u32 drawer = r.get32(obj + do_DrawerData);
    CHECK(drawer != 0);
    CHECK_EQ(r.get16(drawer + nw_LeftEdge), 20u);
    CHECK_EQ(r.get16(drawer + nw_TopEdge), 30u);
    CHECK_EQ(r.get16(drawer + nw_Width), 600u);
    CHECK_EQ(r.get16(drawer + nw_Height), 199u);
    CHECK_EQ(r.get32(drawer + dd_CurrentX), 5u);
    CHECK_EQ(r.get32(drawer + dd_CurrentY), 6u);
    CHECK_EQ(r.get32(drawer + dd_Flags), 2u);
    CHECK_EQ(r.get16(drawer + dd_ViewModes), 1u);
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void a_second_image_of_another_size_is_not_used() {
    Rig r;
    std::vector<u8> file = png_icon(24, 16, pattern(24, 16, 0xFF00FF), {}, nullptr);
    const std::vector<u8> second = png_writer::rgba_png(8, 8, pattern(8, 8, 0x00FFFF));
    file.insert(file.end(), second.begin(), second.end());
    ram_icon("Mismatch", file);
    const u32 obj = get_disk_object(r, "RAM:Mismatch");
    CHECK(obj != 0);
    CHECK_EQ(r.get16(obj + do_Gadget + gg_Flags), 4u);
    CHECK_EQ(r.get32(obj + do_Gadget + gg_SelectRender), 0u);
    IconTest::Colour block;
    CHECK(IconTest::colour(g_icon, obj, block));
    CHECK_EQ(block.real, 1u);
    CHECK(logged_containing("cannot show it"));
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void png_icons_that_fail_are_wrong_type() {
    Rig r;
    const std::vector<u8> good = png_writer::rgba_png(16, 16, pattern(16, 16, 0x3366CC));
    const std::vector<u8> no_iend(good.begin(), good.end() - 12);
    const std::vector<u8> cut(good.begin(), good.begin() + 8 + 25 + 12 + 4);
    std::vector<u8> wide = good;
    wide[16] = 0;
    wide[17] = 0;
    wide[18] = 1;
    wide[19] = 0x2C;  // 300 pixels wide
    std::vector<u8> bad_idat = good;
    bad_idat[45] ^= 0xFF;
    for (const std::vector<u8>& bytes :
         {no_iend, cut, wide, bad_idat, std::vector<u8>{}}) {
        expect_no_icon(r, bytes);
    }
}

void an_unterminated_tool_type_keeps_the_items_before_it() {
    Rig r;
    IconChunk icon;
    icon.num(icon_png::attr::StackSize, 0x1000).text(icon_png::attr::ToolType, "A");
    png_writer::be32(icon.bytes, icon_png::attr::ToolType);
    icon.bytes.push_back('B');
    ram_icon("CutToolType", png_icon(8, 8, pattern(8, 8, 0x123456), {}, &icon));
    const u32 obj = get_disk_object(r, "RAM:CutToolType");
    CHECK(obj != 0);
    CHECK_EQ(r.get32(obj + do_StackSize), 0x1000u);
    const u32 types = r.get32(obj + do_ToolTypes);
    CHECK(types != 0);
    CHECK(r.read_str(r.get32(types)) == "A");
    CHECK_EQ(r.get32(types + 4), 0u);
    CHECK(logged_containing("damaged icOn chunk"));
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void a_bad_icon_crc_still_loads() {
    Rig r;
    IconChunk icon;
    icon.num(icon_png::attr::StackSize, 0x2000);
    std::vector<u8> file = png_icon(8, 8, pattern(8, 8, 0x234567), {}, &icon);
    icon_png::Layout layout;
    CHECK(icon_png::split(file.data(), static_cast<u32>(file.size()), layout) ==
          icon_png::Split::Ok);
    CHECK(layout.first.icon_chunk != 0);
    file[layout.first.icon_chunk + 8 + layout.first.icon_bytes + 3] ^= 0xFF;
    ram_icon("BadCrc", file);
    const u32 obj = get_disk_object(r, "RAM:BadCrc");
    CHECK(obj != 0);
    CHECK_EQ(r.get32(obj + do_StackSize), 0x2000u);
    CHECK(logged_containing("damaged icOn chunk"));
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void an_unknown_tag_is_passed_over() {
    Rig r;
    IconChunk icon;
    icon.num(0x8000120D, 4).text(icon_png::attr::DefaultTool, "C:X");
    ram_icon("Unknown", png_icon(8, 8, pattern(8, 8, 0x345678), {}, &icon));
    const u32 obj = get_disk_object(r, "RAM:Unknown");
    CHECK(obj != 0);
    CHECK(r.read_str(r.get32(obj + do_DefaultTool)) == "C:X");
    CHECK_EQ(r.get32(obj + do_StackSize), 4096u);
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void the_colour_images_follow_the_block() {
    Rig r;
    ram_icon("Colour", png_icon(8, 4, pattern(8, 4, 0xFF00FF), {}, nullptr));
    const u32 obj = get_disk_object(r, "RAM:Colour");
    CHECK(obj != 0);
    IconTest::Colour block;
    CHECK(IconTest::colour(g_icon, obj, block));
    CHECK_EQ(block.real, 1u);
    CHECK_EQ(block.width, 8u);
    CHECK_EQ(block.height, 4u);
    CHECK_EQ(r.get8(block.addr + block.argb + 0), 0xFFu);
    CHECK_EQ(r.get8(block.addr + block.argb + 1), 0xFFu);
    CHECK_EQ(r.get8(block.addr + block.argb + 2), 0x00u);
    CHECK_EQ(r.get8(block.addr + block.argb + 3), 0xFFu);
    const u32 selected = block.addr + block.argb + block.width * block.height * 4;
    CHECK_EQ(r.get8(selected + 0), 0xFFu);
    CHECK_EQ(r.get8(selected + 1), 0xAAu);
    CHECK_EQ(r.get8(selected + 2), 0x00u);
    CHECK_EQ(r.get8(selected + 3), 0xAAu);
    CHECK_EQ(block.mask[1], 0u);
    const u32 row = icon_png::row_bytes(block.width);
    for (u32 y = 0; y < block.height; ++y) {
        for (u32 x = 0; x < block.width; ++x) {
            const u8 bit = static_cast<u8>(0x80u >> (x & 7));
            const bool set =
                (r.get8(block.addr + block.mask[0] + y * row + (x >> 3)) & bit) != 0;
            CHECK_EQ(set, x < block.width - 1);
        }
    }
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void free_disk_object_returns_png_memory() {
    Rig r;
    ram_icon("FreePng", png_icon(16, 16, pattern(16, 16, 0x456789), {}, nullptr));
    const u32 before = r.avail_mem();
    const u32 obj = get_disk_object(r, "RAM:FreePng");
    CHECK(obj != 0);
    CHECK(r.avail_mem() < before);
    CHECK_EQ(free_disk_object(r, obj), 0u);
    CHECK_EQ(r.avail_mem(), before);
}

void put_keeps_the_png_images_byte_for_byte() {
    Rig r;
    IconChunk icon;
    icon.num(icon_png::attr::StackSize, 0x1000)
        .num(icon_png::attr::Type, kWBTool)
        .num(icon_png::attr::IconX, 40)
        .num(icon_png::attr::IconY, 50)
        .text(icon_png::attr::ToolType, "OLD=1");
    const std::vector<u8> original =
        png_icon(24, 16, pattern(24, 16, 0xFF00FF), pattern(24, 16, 0x00FFFF), &icon);
    ram_icon("KeepPng", original);
    const u32 obj = get_disk_object(r, "RAM:KeepPng");
    CHECK(obj != 0);
    r.put32(obj + do_CurrentX, 77);
    r.put32(obj + do_StackSize, 0x2000);
    const u32 array = kData + 0x3000;
    r.put32(array, r.str(kData + 0x3100, "CHANGED=1"));
    r.put32(array + 4, 0);
    r.put32(obj + do_ToolTypes, array);
    CHECK_EQ(r.icon_call(icon_lvo::PutDiskObject, r.str(kData, "RAM:CopyPng"), obj), 1u);
    const std::vector<u8> saved = ram_file("RAM:CopyPng.info");
    CHECK(saved.size() >= sizeof icon_png::kSignature);
    CHECK(std::equal(icon_png::kSignature, icon_png::kSignature + sizeof icon_png::kSignature,
                     saved.begin()));
    icon_png::Layout before;
    icon_png::Layout after;
    CHECK(icon_png::split(original.data(), static_cast<u32>(original.size()), before) ==
          icon_png::Split::Ok);
    CHECK(icon_png::split(saved.data(), static_cast<u32>(saved.size()), after) ==
          icon_png::Split::Ok);
    CHECK(stripped_stream(original, before.first) == stripped_stream(saved, after.first));
    CHECK_EQ(original.size() - before.first.end, saved.size() - after.first.end);
    CHECK(std::equal(original.begin() + before.first.end, original.end(),
                     saved.begin() + after.first.end));
    icon_png::Attrs attrs;
    CHECK(first_attrs(saved, attrs));
    CHECK_EQ(attrs.value[static_cast<u32>(
                 icon_png::number_index(icon_png::attr::StackSize))],
             0x2000u);
    CHECK_EQ(attrs.value[static_cast<u32>(icon_png::number_index(icon_png::attr::IconX))],
             77u);
    CHECK_EQ(attrs.tool_type_count, 1u);
    const u32 copy = get_disk_object(r, "RAM:CopyPng");
    CHECK(copy != 0);
    CHECK_EQ(r.get32(copy + do_StackSize), 0x2000u);
    CHECK_EQ(r.get32(copy + do_CurrentX), 77u);
    CHECK(r.read_str(r.get32(r.get32(copy + do_ToolTypes))) == "CHANGED=1");
    CHECK_EQ(free_disk_object(r, copy), 0u);
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void put_keeps_unknown_icon_items() {
    Rig r;
    IconChunk icon;
    icon.num(icon_png::attr::Frameless, 0)
        .num(icon_png::attr::DrawerFlags, 0xFFFFFFF8)
        .num(0x8000120D, 4)
        .num(icon_png::attr::Type, kWBTool);
    ram_icon("UnknownPut", png_icon(8, 8, pattern(8, 8, 0x56789A), {}, &icon));
    const u32 obj = get_disk_object(r, "RAM:UnknownPut");
    CHECK(obj != 0);
    CHECK_EQ(r.icon_call(icon_lvo::PutDiskObject, r.str(kData, "RAM:UnknownCopy"), obj), 1u);
    const std::vector<u8> saved = ram_file("RAM:UnknownCopy.info");
    icon_png::Attrs attrs;
    CHECK(first_attrs(saved, attrs));
    CHECK(attrs.has[static_cast<u32>(icon_png::number_index(icon_png::attr::Frameless))]);
    CHECK_EQ(attrs.value[static_cast<u32>(
                 icon_png::number_index(icon_png::attr::Frameless))],
             0u);
    CHECK_EQ(attrs.value[static_cast<u32>(
                 icon_png::number_index(icon_png::attr::DrawerFlags))],
             0xFFFFFFF8u);
    CHECK(has_icon_item(saved, 0x8000120D, 4));
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void put_of_a_png_with_a_replaced_image_stays_png() {
    Rig r;
    IconChunk icon;
    icon.num(icon_png::attr::Type, kWBTool);
    ram_icon("PngEdit", png_icon(16, 16, pattern(16, 16, 0xFF00FF),
                                 pattern(16, 16, 0x00FFFF), &icon));
    const u32 obj = get_disk_object(r, "RAM:PngEdit");
    CHECK(obj != 0);
    const u32 image = kData + 0x2000;
    put_guest_image(r, image, 16, 9);
    r.put32(obj + do_Gadget + gg_GadgetRender, image);
    CHECK_EQ(r.icon_call(icon_lvo::PutDiskObject, r.str(kData, "RAM:PngEdited"), obj), 1u);
    const std::vector<u8> saved = ram_file("RAM:PngEdited.info");
    CHECK(saved.size() >= sizeof icon_png::kSignature);
    CHECK(std::equal(icon_png::kSignature, icon_png::kSignature + sizeof icon_png::kSignature,
                     saved.begin()));
    CHECK_EQ(free_disk_object(r, obj), 0u);
    const u32 copy = get_disk_object(r, "RAM:PngEdited");
    CHECK(copy != 0);
    IconTest::Colour block;
    CHECK(IconTest::colour(g_icon, copy, block));
    CHECK_EQ(block.real, 2u);
    CHECK_EQ(free_disk_object(r, copy), 0u);
}

void a_png_icon_copied_by_put_to_another_name_stays_png() {
    Rig r;
    ram_icon("PngCopy", png_icon(8, 8, pattern(8, 8, 0x6789AB),
                                 pattern(8, 8, 0xABCDEF), nullptr));
    const u32 obj = get_disk_object(r, "RAM:PngCopy");
    CHECK(obj != 0);
    CHECK_EQ(r.icon_call(icon_lvo::PutDiskObject, r.str(kData, "RAM:PngCopied"), obj), 1u);
    const std::vector<u8> saved = ram_file("RAM:PngCopied.info");
    CHECK(saved.size() >= sizeof icon_png::kSignature);
    CHECK(std::equal(icon_png::kSignature, icon_png::kSignature + sizeof icon_png::kSignature,
                     saved.begin()));
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void an_unsnapshotted_icon_writes_no_position() {
    Rig r;
    IconChunk icon;
    icon.num(icon_png::attr::StackSize, 0x1000);
    ram_icon("NoPos", png_icon(8, 8, pattern(8, 8, 0x789ABC), {}, &icon));
    const u32 obj = get_disk_object(r, "RAM:NoPos");
    CHECK(obj != 0);
    CHECK_EQ(r.get32(obj + do_CurrentX), 0x80000000u);
    CHECK_EQ(r.icon_call(icon_lvo::PutDiskObject, r.str(kData, "RAM:NoPosCopy"), obj), 1u);
    const std::vector<u8> saved = ram_file("RAM:NoPosCopy.info");
    icon_png::Attrs attrs;
    CHECK(first_attrs(saved, attrs));
    CHECK(!attrs.has[static_cast<u32>(icon_png::number_index(icon_png::attr::IconX))]);
    CHECK(!attrs.has[static_cast<u32>(icon_png::number_index(icon_png::attr::IconY))]);
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void every_v44_vector_exists() {
    Rig r;
    const u32 sample = r.get16(g_icon.base() - icon_lvo::GetDiskObject);
    CHECK_EQ(sample & 0xF000u, 0xA000u);
    for (u32 lvo : {icon_lvo::FreeFree, icon_lvo::DupDiskObjectA, icon_lvo::IconControlA,
                    icon_lvo::DrawIconStateA, icon_lvo::GetIconRectangleA,
                    icon_lvo::NewDiskObject, icon_lvo::GetIconTagList,
                    icon_lvo::PutIconTagList, icon_lvo::LayoutIconA,
                    icon_lvo::ChangeToSelectedIconColor, icon_lvo::BumpRevisionLength}) {
        const u32 opcode = r.get16(g_icon.base() - lvo);
        CHECK_EQ(opcode & 0xF000u, sample & 0xF000u);
        CHECK(opcode != 0);
    }
}

void bump_revision_length_cuts_the_name() {
    Rig r;
    const u32 result = kData + 0x100;
    const u32 old = kData + 0x200;
    const std::pair<const char*, const char*> names[] = {
        {"foo", "copy_of_foo"},
        {"copy_of_foo", "copy_2_of_foo"},
        {"copy_2_of_foo", "copy_3_of_foo"},
        {"012345678901234567890123456789", "copy_of_0123456789012345678901"},
    };
    for (const auto& [from, to] : names) {
        r.str(result, "something else before the call");
        CHECK_EQ(r.icon_call(icon_lvo::BumpRevisionLength, result, r.str(old, from), 30), result);
        CHECK(r.read_str(result) == to);
    }
    r.str(result, "kept");
    CHECK_EQ(r.icon_call(icon_lvo::BumpRevisionLength, result, r.str(old, "foo"), 5), 0u);
    CHECK(r.read_str(result) == "kept");
    CHECK_EQ(r.icon_call(icon_lvo::BumpRevisionLength, 0, r.str(old, "foo"), 30), 0u);
}

void change_to_selected_icon_color_takes_two_thirds() {
    Rig r;
    const u32 at = kData + 0x100;
    r.put8(at, 200);
    r.put8(at + 1, 3);
    r.put8(at + 2, 255);
    CHECK_EQ(r.icon_call(icon_lvo::ChangeToSelectedIconColor, at), 0u);
    CHECK_EQ(r.get8(at), 133u);
    CHECK_EQ(r.get8(at + 1), 2u);
    CHECK_EQ(r.get8(at + 2), 170u);
    CHECK_EQ(r.icon_call(icon_lvo::ChangeToSelectedIconColor, 0), 0u);
}

void new_disk_object_has_an_empty_image() {
    Rig r;
    const u32 drawer = r.icon_call(icon_lvo::NewDiskObject, 0, 0, kWBDrawer);
    CHECK(drawer != 0);
    CHECK_EQ(r.get8(drawer + do_Type), kWBDrawer);
    CHECK_EQ(r.get16(drawer + do_Gadget + gg_Width), 0u);
    CHECK_EQ(r.get16(drawer + do_Gadget + gg_Height), 0u);
    CHECK_EQ(r.get16(drawer + do_Gadget + gg_Flags), 4u);
    CHECK_EQ(r.get16(drawer + do_Gadget + gg_Activation), 1u);
    CHECK_EQ(r.get32(drawer + do_Gadget + gg_UserData), 1u);
    CHECK_EQ(r.get32(drawer + do_CurrentX), 0x80000000u);
    CHECK_EQ(r.get32(drawer + do_CurrentY), 0x80000000u);
    CHECK_EQ(r.get32(drawer + do_StackSize), 4096u);
    const u32 render = r.get32(drawer + do_Gadget + gg_GadgetRender);
    CHECK(render != 0);
    CHECK_EQ(r.get16(render + img_Width), 0u);
    CHECK_EQ(r.get16(render + img_Height), 0u);
    CHECK_EQ(r.get16(render + img_Depth), 0u);
    CHECK_EQ(r.get32(render + img_ImageData), 0u);
    CHECK(r.get32(drawer + do_DrawerData) != 0);
    CHECK_EQ(free_disk_object(r, drawer), 0u);
    const u32 tool = r.icon_call(icon_lvo::NewDiskObject, 0, 0, kWBTool);
    CHECK(tool != 0);
    CHECK_EQ(r.get32(tool + do_DrawerData), 0u);
    CHECK_EQ(free_disk_object(r, tool), 0u);
    CHECK_EQ(r.icon_call(icon_lvo::NewDiskObject, 0, 0, 0), 0u);
    CHECK_EQ(r.io_err(), ERROR_BAD_NUMBER);
    CHECK_EQ(r.icon_call(icon_lvo::LayoutIconA, 0), 0u);
    CHECK_EQ(r.io_err(), ERROR_REQUIRED_ARG_MISSING);
    CHECK_EQ(r.icon_call(icon_lvo::LayoutIconA, kData), 1u);
}

void icon_control_global_screen_set_and_reset() {
    Rig r;
    const u32 screen = kData + 0x1800;
    const u32 err = kData + 0x1804;
    CHECK_EQ(r.icon_call(icon_lvo::IconControlA, 0,
                         tag_list(r, {{tag::ctrl::SetGlobalScreen, 0x1234},
                                      {tag::ctrl::GetGlobalScreen, screen}})),
             2u);
    CHECK_EQ(r.get32(screen), 0x1234u);
    CHECK_EQ(r.icon_call(icon_lvo::IconControlA, 0,
                         tag_list(r, {{tag::ctrl::SetGlobalScreen, 0x5678},
                                      {tag::ctrl::ErrorCode, err}})),
             0u);
    CHECK_EQ(r.get32(err), ERROR_OBJECT_IN_USE);
    CHECK_EQ(r.icon_call(icon_lvo::IconControlA, 0,
                         tag_list(r, {{tag::ctrl::SetGlobalScreen, 0},
                                      {tag::ctrl::SetGlobalScreen, 0x5678},
                                      {tag::ctrl::GetGlobalScreen, screen}})),
             3u);
    CHECK_EQ(r.get32(screen), 0x5678u);
}

void icon_control_emboss_rect_bounds() {
    Rig r;
    const u32 rect = kData + 0x1800;
    const u32 out = kData + 0x1810;
    const u32 err = kData + 0x1820;
    r.put16(rect, 0xFFFD);
    r.put16(rect + 2, 0xFFFD);
    r.put16(rect + 4, 3);
    r.put16(rect + 6, 3);
    CHECK_EQ(r.icon_call(icon_lvo::IconControlA, 0,
                         tag_list(r, {{tag::ctrl::SetGlobalEmbossRect, rect},
                                      {tag::ctrl::GetGlobalEmbossRect, out}})),
             2u);
    CHECK_EQ(r.get16(out), 0xFFFDu);
    CHECK_EQ(r.get16(out + 2), 0xFFFDu);
    CHECK_EQ(r.get16(out + 4), 3u);
    CHECK_EQ(r.get16(out + 6), 3u);
    r.put16(rect, 0xFF00);  // -256
    CHECK_EQ(r.icon_call(icon_lvo::IconControlA, 0,
                         tag_list(r, {{tag::ctrl::SetGlobalEmbossRect, rect},
                                      {tag::ctrl::ErrorCode, err}})),
             0u);
    CHECK_EQ(r.get32(err), ERROR_BAD_NUMBER);
}

void icon_control_frameless_follows_the_block() {
    Rig r;
    ram_icon("Frameless", png_icon(8, 8, pattern(8, 8, 0x89ABCD), {}, nullptr));
    const u32 png = get_disk_object(r, "RAM:Frameless");
    CHECK(png != 0);
    const u32 out = kData + 0x1800;
    const u32 err = kData + 0x1804;
    CHECK_EQ(r.icon_call(icon_lvo::IconControlA, png,
                         tag_list(r, {{tag::ctrl::GetFrameless, out}})),
             1u);
    CHECK_EQ(r.get32(out), 1u);
    CHECK_EQ(r.icon_call(icon_lvo::IconControlA, png,
                         tag_list(r, {{tag::ctrl::SetFrameless, 0},
                                      {tag::ctrl::GetFrameless, out}})),
             2u);
    CHECK_EQ(r.get32(out), 0u);
    const u32 classic = get_disk_object(r, "Tools/Tool");
    CHECK(classic != 0);
    CHECK_EQ(r.icon_call(icon_lvo::IconControlA, classic,
                         tag_list(r, {{tag::ctrl::GetFrameless, out}})),
             1u);
    CHECK_EQ(r.get32(out), 0u);
    CHECK_EQ(r.icon_call(icon_lvo::IconControlA, kData + 0x2000,
                         tag_list(r, {{tag::ctrl::SetFrameless, 1},
                                      {tag::ctrl::ErrorCode, err}})),
             0u);
    CHECK_EQ(r.get32(err), ERROR_OBJECT_WRONG_TYPE);
    CHECK_EQ(free_disk_object(r, classic), 0u);
    CHECK_EQ(free_disk_object(r, png), 0u);
}

void icon_control_has_real_image2() {
    Rig r;
    const u32 out = kData + 0x1800;
    ram_icon("DualImage", png_icon(8, 8, pattern(8, 8, 0xFF00FF),
                                   pattern(8, 8, 0x00FFFF), nullptr));
    ram_icon("SingleImage", png_icon(8, 8, pattern(8, 8, 0xFF00FF), {}, nullptr));
    const struct {
        const char* name;
        u32 expected;
    } cases[] = {
        {"RAM:DualImage", 1},
        {"RAM:SingleImage", 0},
        {"Tools/Project", 1},
    };
    for (const auto& want : cases) {
        const u32 obj = get_disk_object(r, want.name);
        CHECK(obj != 0);
        CHECK_EQ(r.icon_call(icon_lvo::IconControlA, obj,
                             tag_list(r, {{tag::ctrl::HasRealImage2, out}})),
                 1u);
        CHECK_EQ(r.get32(out), want.expected);
        CHECK_EQ(free_disk_object(r, obj), 0u);
    }
}

void icon_control_is_native_icon() {
    Rig r;
    const u32 out = kData + 0x1800;
    const u32 plain = kData + 0x2000;
    r.put16(plain + do_Magic, 0xE310);
    r.put16(plain + do_Version, 1);
    r.put8(plain + do_Type, kWBTool);
    CHECK_EQ(r.icon_call(icon_lvo::IconControlA, plain,
                         tag_list(r, {{tag::ctrl::IsNativeIcon, out}})),
             1u);
    CHECK_EQ(r.get32(out), 0u);
    const u32 loaded = get_disk_object(r, "Tools/Tool");
    CHECK(loaded != 0);
    CHECK_EQ(r.icon_call(icon_lvo::IconControlA, loaded,
                         tag_list(r, {{tag::ctrl::IsNativeIcon, out}})),
             1u);
    CHECK_EQ(r.get32(out), 1u);
    CHECK_EQ(free_disk_object(r, loaded), 0u);
}

void icon_control_argb_pointers_point_into_the_block() {
    Rig r;
    ram_icon("Argb", png_icon(8, 4, pattern(8, 4, 0xFF00FF),
                              pattern(8, 4, 0x00FFFF), nullptr));
    const u32 obj = get_disk_object(r, "RAM:Argb");
    CHECK(obj != 0);
    IconTest::Colour block;
    CHECK(IconTest::colour(g_icon, obj, block));
    const u32 out1 = kData + 0x1800;
    const u32 out2 = kData + 0x1804;
    CHECK_EQ(r.icon_call(icon_lvo::IconControlA, obj,
                         tag_list(r, {{tag::get::GetArgbImageData1, out1},
                                      {tag::get::GetArgbImageData2, out2}})),
             2u);
    CHECK_EQ(r.get32(out1), block.addr + block.argb);
    CHECK_EQ(r.get32(out2),
             block.addr + block.argb + block.width * block.height * 4);
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void icon_control_error_code_stops_the_walk() {
    Rig r;
    const u32 err = kData + 0x1800;
    const u32 where = kData + 0x1804;
    const u32 rect = kData + 0x1810;
    const u32 out = kData + 0x1820;
    r.put16(rect, 0xFF00);
    r.put16(rect + 2, 0xFFFD);
    r.put16(rect + 4, 3);
    r.put16(rect + 6, 3);
    const u32 list = tag_list(r, {{tag::ctrl::SetGlobalPrecision, 20},
                                  {tag::ctrl::ErrorCode, err},
                                  {tag::ctrl::SetGlobalEmbossRect, rect},
                                  {tag::ctrl::SetGlobalFrameless, 1},
                                  {tag::ctrl::ErrorTagItem, where}});
    CHECK_EQ(r.icon_call(icon_lvo::IconControlA, 0, list), 1u);
    CHECK_EQ(r.get32(err), ERROR_BAD_NUMBER);
    CHECK_EQ(r.get32(where), list + 2 * 8);
    CHECK_EQ(r.icon_call(icon_lvo::IconControlA, 0,
                         tag_list(r, {{tag::ctrl::GetGlobalFrameless, out}})),
             1u);
    CHECK_EQ(r.get32(out), 0u);
    CHECK_EQ(r.icon_call(icon_lvo::IconControlA, 0,
                         tag_list(r, {{tag::ctrl::GetFrameless, out},
                                      {tag::ctrl::ErrorCode, err}})),
             0u);
    CHECK_EQ(r.get32(err), ERROR_REQUIRED_ARG_MISSING);
}

void get_icon_tag_list_of_a_dual_png() {
    Rig r;
    IconChunk icon;
    icon.num(icon_png::attr::Type, kWBTool)
        .num(icon_png::attr::StackSize, 7000)
        .num(icon_png::attr::IconX, 11)
        .num(icon_png::attr::IconY, 22);
    ram_icon("GetPng", png_icon(16, 16, pattern(16, 16, 0xFF00FF),
                                pattern(16, 16, 0x00FFFF), &icon));
    const u32 err = kData + 0x1800;
    const u32 obj = r.icon_call(icon_lvo::GetIconTagList,
                                r.str(kData + 0x100, "RAM:GetPng"),
                                tag_list(r, {{tag::ctrl::ErrorCode, err}}));
    CHECK(obj != 0);
    CHECK_EQ(r.get32(err), 0u);
    CHECK_EQ(r.get8(obj + do_Type), kWBTool);
    CHECK_EQ(r.get32(obj + do_StackSize), 7000u);
    CHECK_EQ(r.get32(obj + do_CurrentX), 11u);
    CHECK_EQ(r.get32(obj + do_CurrentY), 22u);
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void get_icon_tag_list_falls_back_to_a_default() {
    Rig r;
    u32 error = 0;
    CHECK(g_dos.make_dir("RAM:NoIconDir", error));
    const u32 is_default = kData + 0x1800;
    const u32 err = kData + 0x1804;
    const u32 obj = r.icon_call(icon_lvo::GetIconTagList,
                                r.str(kData + 0x100, "RAM:NoIconDir"),
                                tag_list(r, {{tag::get::FailIfUnavailable, 0},
                                             {tag::get::IsDefaultIcon, is_default},
                                             {tag::ctrl::ErrorCode, err}}));
    CHECK(obj != 0);
    CHECK_EQ(r.get8(obj + do_Type), kWBDrawer);
    CHECK(r.get32(obj + do_DrawerData) != 0);
    CHECK_EQ(r.get32(is_default), 1u);
    CHECK_EQ(r.get32(err), 0u);
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void get_icon_tag_list_default_type_alone() {
    Rig r;
    const u32 is_default = kData + 0x1800;
    const u32 err = kData + 0x1804;
    const u32 obj = r.icon_call(icon_lvo::GetIconTagList, 0,
                                tag_list(r, {{tag::get::GetDefaultType, kWBTool},
                                             {tag::get::IsDefaultIcon, is_default},
                                             {tag::ctrl::ErrorCode, err}}));
    CHECK(obj != 0);
    CHECK_EQ(r.get8(obj + do_Type), kWBTool);
    CHECK_EQ(r.get32(is_default), 1u);
    CHECK_EQ(r.get32(err), 0u);
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void get_icon_tag_list_default_name() {
    Rig r;
    u32 dir_error = 0;
    if (g_dos.examine("ENV:Sys").kind != Dos::TargetKind::Dir) {
        CHECK(g_dos.make_dir("ENV:Sys", dir_error));
    }
    const u32 err = kData + 0x1800;
    const u32 name = r.str(kData + 0x300, "hombre-no-default");
    const u32 missing = r.icon_call(icon_lvo::GetIconTagList, 0,
                                    tag_list(r, {{tag::get::GetDefaultName, name},
                                                 {tag::ctrl::ErrorCode, err}}));
    CHECK_EQ(missing, 0u);
    CHECK_EQ(r.get32(err), ERROR_OBJECT_NOT_FOUND);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_NOT_FOUND);
    const u32 fallback = r.icon_call(icon_lvo::GetIconTagList, 0,
                                     tag_list(r, {{tag::get::GetDefaultName, name},
                                                  {tag::get::GetDefaultType, kWBDrawer},
                                                  {tag::ctrl::ErrorCode, err}}));
    CHECK(fallback != 0);
    CHECK_EQ(r.get8(fallback + do_Type), kWBDrawer);
    CHECK_EQ(r.get32(err), 0u);
    CHECK_EQ(free_disk_object(r, fallback), 0u);
}

void get_icon_tag_list_error_code() {
    Rig r;
    const u32 err = kData + 0x1800;
    const u32 obj = r.icon_call(icon_lvo::GetIconTagList,
                                r.str(kData + 0x100, "RAM:Absent"),
                                tag_list(r, {{tag::get::FailIfUnavailable, 1},
                                             {tag::ctrl::ErrorCode, err}}));
    CHECK_EQ(obj, 0u);
    CHECK_EQ(r.get32(err), ERROR_OBJECT_NOT_FOUND);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_NOT_FOUND);

    // Failing is what the tag asks for when it is left out.
    r.put32(err, 0xDEADBEEF);
    CHECK_EQ(r.icon_call(icon_lvo::GetIconTagList, r.str(kData + 0x100, "RAM:Absent"),
                         tag_list(r, {{tag::ctrl::ErrorCode, err}})),
             0u);
    CHECK_EQ(r.get32(err), ERROR_OBJECT_NOT_FOUND);
    // Identify Only without a buffer is ignored.
    ram_icon("Ignored", png_icon(8, 8, pattern(8, 8, 0x135790), {}, nullptr));
    const u32 loaded = r.icon_call(icon_lvo::GetIconTagList,
                                   r.str(kData + 0x100, "RAM:Ignored"),
                                   tag_list(r, {{tag::get::IdentifyOnly, 1}}));
    CHECK(loaded != 0);
    // Saving and copying report their success too.
    r.put32(err, 0xDEADBEEF);
    const u32 copy = r.icon_call(icon_lvo::DupDiskObjectA, loaded,
                                 tag_list(r, {{tag::ctrl::ErrorCode, err}}));
    CHECK(copy != 0);
    CHECK_EQ(r.get32(err), 0u);
    CHECK_EQ(free_disk_object(r, copy), 0u);
    CHECK_EQ(free_disk_object(r, loaded), 0u);
}

void get_icon_tag_list_identify_only() {
    Rig r;
    ram_icon("Ident", png_icon(8, 8, pattern(8, 8, 0x9ABCDE), {}, nullptr));
    const u32 buffer = kData + 0x1800;
    r.put8(buffer, 0xAA);
    const u32 obj = r.icon_call(icon_lvo::GetIconTagList,
                                r.str(kData + 0x100, "RAM:Ident"),
                                tag_list(r, {{tag::get::IdentifyBuffer, buffer},
                                             {tag::get::IdentifyOnly, 1}}));
    CHECK_EQ(obj, 0u);
    CHECK_EQ(r.get8(buffer), 0u);
    CHECK_EQ(r.io_err(), 0u);
    const u32 loaded = r.icon_call(icon_lvo::GetIconTagList,
                                   r.str(kData + 0x100, "RAM:Ident"),
                                   tag_list(r, {{tag::get::IdentifyBuffer, buffer}}));
    CHECK(loaded != 0);
    CHECK_EQ(r.get8(buffer), 0u);
    CHECK_EQ(free_disk_object(r, loaded), 0u);
}

void put_icon_tag_list_only_updates_the_position_classic() {
    Rig r;
    const std::vector<u8> original = tool_info();
    ram_icon("Pos", original);
    const u32 obj = get_disk_object(r, "RAM:Pos");
    CHECK(obj != 0);
    r.put32(obj + do_CurrentX, 0x11223344);
    r.put32(obj + do_CurrentY, 0x55667788);
    CHECK_EQ(r.icon_call(icon_lvo::PutIconTagList, r.str(kData + 0x100, "RAM:Pos"), obj, 0,
                         tag_list(r, {{tag::put::OnlyUpdatePosition, 1}})),
             1u);
    const std::vector<u8> saved = ram_file("RAM:Pos.info");
    CHECK_EQ(saved.size(), original.size());
    CHECK(std::equal(original.begin(), original.begin() + 58, saved.begin()));
    CHECK_EQ(be32_at(saved, 58), 0x11223344u);
    CHECK_EQ(be32_at(saved, 62), 0x55667788u);
    CHECK(std::equal(original.begin() + 66, original.end(), saved.begin() + 66));
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void put_icon_tag_list_only_updates_the_position_png() {
    Rig r;
    IconChunk icon;
    icon.num(icon_png::attr::StackSize, 0x1111)
        .num(icon_png::attr::IconX, 1)
        .num(icon_png::attr::IconY, 2);
    const std::vector<u8> original =
        png_icon(16, 16, pattern(16, 16, 0xFF00FF), pattern(16, 16, 0x00FFFF), &icon);
    ram_icon("PosPng", original);
    const u32 obj = get_disk_object(r, "RAM:PosPng");
    CHECK(obj != 0);
    r.put32(obj + do_CurrentX, 300);
    r.put32(obj + do_CurrentY, 400);
    CHECK_EQ(r.icon_call(icon_lvo::PutIconTagList, r.str(kData + 0x100, "RAM:PosPng"), obj, 0,
                         tag_list(r, {{tag::put::OnlyUpdatePosition, 1}})),
             1u);
    const std::vector<u8> saved = ram_file("RAM:PosPng.info");
    icon_png::Layout before;
    icon_png::Layout after;
    CHECK(icon_png::split(original.data(), static_cast<u32>(original.size()), before) ==
          icon_png::Split::Ok);
    CHECK(icon_png::split(saved.data(), static_cast<u32>(saved.size()), after) ==
          icon_png::Split::Ok);
    CHECK(stripped_stream(original, before.first) == stripped_stream(saved, after.first));
    CHECK_EQ(original.size() - before.first.end, saved.size() - after.first.end);
    CHECK(std::equal(original.begin() + before.first.end, original.end(),
                     saved.begin() + after.first.end));
    icon_png::Attrs attrs;
    CHECK(first_attrs(saved, attrs));
    CHECK_EQ(attrs.value[static_cast<u32>(icon_png::number_index(icon_png::attr::IconX))],
             300u);
    CHECK_EQ(attrs.value[static_cast<u32>(icon_png::number_index(icon_png::attr::IconY))],
             400u);
    CHECK_EQ(attrs.value[static_cast<u32>(
                 icon_png::number_index(icon_png::attr::StackSize))],
             0x1111u);
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void put_icon_tag_list_preserve_old_images_false_writes_classic() {
    Rig r;
    IconChunk icon;
    icon.num(icon_png::attr::Type, kWBTool);
    ram_icon("Preserve", png_icon(16, 16, pattern(16, 16, 0xFF00FF),
                                  pattern(16, 16, 0x00FFFF), &icon));
    const u32 obj = get_disk_object(r, "RAM:Preserve");
    CHECK(obj != 0);
    const u32 image = kData + 0x2000;
    put_guest_image(r, image, 16, 9);
    r.put32(obj + do_Gadget + gg_GadgetRender, image);
    CHECK_EQ(r.icon_call(icon_lvo::PutIconTagList, r.str(kData + 0x100, "RAM:Preserve"),
                         obj, 0,
                         tag_list(r, {{tag::put::PreserveOldIconImages, 0}})),
             1u);
    const std::vector<u8> saved = ram_file("RAM:Preserve.info");
    CHECK(saved.size() >= 2);
    CHECK_EQ(saved[0], 0xE3u);
    CHECK_EQ(saved[1], 0x10u);
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void put_icon_tag_list_drop_chunky_icon_image() {
    Rig r;
    ram_icon("TailPut", tool_info_with_tail());
    const u32 obj = get_disk_object(r, "RAM:TailPut");
    CHECK(obj != 0);
    CHECK_EQ(r.icon_call(icon_lvo::PutIconTagList, r.str(kData + 0x100, "RAM:TailPut"),
                         obj, 0,
                         tag_list(r, {{tag::put::DropChunkyIconImage, 1}})),
             1u);
    CHECK_EQ(ram_file("RAM:TailPut.info").size(), tool_info().size());
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void dup_disk_object_copies_a_png_icon() {
    Rig r;
    IconChunk icon;
    icon.num(icon_png::attr::Type, kWBTool).num(icon_png::attr::StackSize, 9000);
    ram_icon("Dup", png_icon(8, 4, pattern(8, 4, 0xFF00FF),
                             pattern(8, 4, 0x00FFFF), &icon));
    const u32 obj = get_disk_object(r, "RAM:Dup");
    CHECK(obj != 0);
    const u32 copy = r.icon_call(icon_lvo::DupDiskObjectA, obj, 0);
    CHECK(copy != 0);
    CHECK(copy != obj);
    CHECK_EQ(r.get8(copy + do_Type), kWBTool);
    CHECK_EQ(r.get32(copy + do_StackSize), 9000u);
    IconTest::Colour a;
    IconTest::Colour b;
    CHECK(IconTest::colour(g_icon, obj, a));
    CHECK(IconTest::colour(g_icon, copy, b));
    CHECK_EQ(a.real, 2u);
    CHECK_EQ(b.real, 2u);
    for (u32 i = 0; i < a.width * a.height * 4 * 2; ++i) {
        CHECK_EQ(r.get8(a.addr + a.argb + i), r.get8(b.addr + b.argb + i));
    }
    CHECK_EQ(free_disk_object(r, copy), 0u);
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void dup_disk_object_without_tool_types() {
    Rig r;
    IconChunk icon;
    icon.num(icon_png::attr::Type, kWBTool).text(icon_png::attr::ToolType, "KEEP=1");
    ram_icon("DupTypes", png_icon(8, 8, pattern(8, 8, 0xFF00FF), {}, &icon));
    const u32 obj = get_disk_object(r, "RAM:DupTypes");
    CHECK(obj != 0);
    CHECK(r.get32(obj + do_ToolTypes) != 0);
    const u32 copy = r.icon_call(icon_lvo::DupDiskObjectA, obj,
                                 tag_list(r, {{tag::dup::DuplicateToolTypes, 0}}));
    CHECK(copy != 0);
    CHECK_EQ(r.get32(copy + do_ToolTypes), 0u);
    CHECK_EQ(r.get8(copy + do_Type), kWBTool);
    CHECK_EQ(free_disk_object(r, copy), 0u);
    CHECK_EQ(free_disk_object(r, obj), 0u);
}

void dup_of_a_static_disk_object() {
    Rig r;
    const u32 at = kData + 0x3000;
    r.put16(at + do_Magic, 0xE310);
    r.put16(at + do_Version, 1);
    r.put16(at + do_Gadget + gg_LeftEdge, 0);
    r.put16(at + do_Gadget + gg_TopEdge, 0);
    r.put16(at + do_Gadget + gg_Width, 10);
    r.put16(at + do_Gadget + gg_Height, 8);
    r.put16(at + do_Gadget + gg_Flags, 4);
    r.put16(at + do_Gadget + gg_Activation, 1);
    r.put16(at + do_Gadget + gg_GadgetType, 1);
    r.put32(at + do_Gadget + gg_GadgetRender, 0);
    r.put32(at + do_Gadget + gg_SelectRender, 0);
    r.put32(at + do_Gadget + gg_UserData, 0);
    r.put8(at + do_Type, kWBTool);
    r.put8(at + do_Type + 1, 0);
    r.put32(at + do_DefaultTool, 0);
    r.put32(at + do_ToolTypes, 0);
    r.put32(at + do_CurrentX, 5);
    r.put32(at + do_CurrentY, 6);
    r.put32(at + do_DrawerData, 0);
    r.put32(at + do_ToolWindow, 0);
    r.put32(at + do_StackSize, 4096);
    const u32 copy = r.icon_call(icon_lvo::DupDiskObjectA, at, 0);
    CHECK(copy != 0);
    CHECK(copy != at);
    CHECK_EQ(r.get8(copy + do_Type), kWBTool);
    CHECK_EQ(r.get32(copy + do_CurrentX), 5u);
    CHECK_EQ(r.get32(copy + do_CurrentY), 6u);
    CHECK_EQ(r.get32(copy + do_StackSize), 4096u);
    const u32 out = kData + 0x1800;
    CHECK_EQ(r.icon_call(icon_lvo::IconControlA, copy,
                         tag_list(r, {{tag::ctrl::IsNativeIcon, out}})),
             1u);
    CHECK_EQ(r.get32(out), 1u);
    CHECK_EQ(free_disk_object(r, copy), 0u);
}

}

int main() {
    tool_icon_has_every_field();
    drawer_icon_carries_the_drawer_data_and_extension();
    complemented_icon_skips_its_second_image();
    project_icon_has_both_images();
    malformed_and_missing_icons_fail();
    free_disk_object_returns_the_memory();
    objects_come_back_when_exec_has_no_release_left();
    null_name_gives_an_empty_disk_object();
    disk_object_table_fills_without_leaking();
    disk_revision_is_the_low_byte_of_user_data();
    save_object_writes_a_host_path_and_refuses_the_disk();
    many_tool_types_load_and_are_found();
    an_icon_over_64_kib_loads();
    an_icon_over_the_limit_fails_too_large();
    find_tool_type_skips_entries_it_does_not_match();
    optional_parts_follow_the_gadget_flags();
    truncated_icons_fail_at_every_length();
    hostile_sizes_fail();
    put_disk_object_writes_the_bytes_it_read();
    put_disk_object_writes_every_tool_type();
    put_disk_object_respects_write_protection();
    put_disk_object_refuses_what_it_cannot_write();
    tool_type_calls_match_case_blind();
    bump_revision_counts_copies_and_truncates();
    default_icons_cover_the_types();
    get_disk_object_new_falls_back_to_defaults();
    put_disk_object_round_trips_on_ram();
    a_classic_icon_keeps_its_form_icon_on_put();
    a_replaced_image_drops_the_form_icon();
    a_changed_plane_drops_the_form_icon();
    a_classic_imag_icon_shows_its_colours();
    a_packed_palette_and_a_damaged_argb_still_show();
    a_classic_rle_imag_icon_decodes();
    a_second_classic_imag_reuses_the_palette();
    a_classic_argb_icon_shows_its_colours();
    broken_classic_colour_parts_are_ignored();
    a_default_icon_is_marked_default();
    put_disk_object_writes_only_ram();
    delete_disk_object_removes_the_icon();
    a_dual_png_tool_icon_has_every_field();
    a_single_png_without_icon_chunk_is_typed_by_its_object();
    a_project_type_on_a_directory_becomes_a_drawer();
    drawer_items_fill_the_drawer_data();
    a_second_image_of_another_size_is_not_used();
    png_icons_that_fail_are_wrong_type();
    an_unterminated_tool_type_keeps_the_items_before_it();
    a_bad_icon_crc_still_loads();
    an_unknown_tag_is_passed_over();
    the_colour_images_follow_the_block();
    free_disk_object_returns_png_memory();
    put_keeps_the_png_images_byte_for_byte();
    put_keeps_unknown_icon_items();
    put_of_a_png_with_a_replaced_image_stays_png();
    a_png_icon_copied_by_put_to_another_name_stays_png();
    an_unsnapshotted_icon_writes_no_position();
    every_v44_vector_exists();
    bump_revision_length_cuts_the_name();
    change_to_selected_icon_color_takes_two_thirds();
    new_disk_object_has_an_empty_image();
    icon_control_global_screen_set_and_reset();
    icon_control_emboss_rect_bounds();
    icon_control_frameless_follows_the_block();
    icon_control_has_real_image2();
    icon_control_is_native_icon();
    icon_control_argb_pointers_point_into_the_block();
    icon_control_error_code_stops_the_walk();
    get_icon_tag_list_of_a_dual_png();
    get_icon_tag_list_falls_back_to_a_default();
    get_icon_tag_list_default_type_alone();
    get_icon_tag_list_default_name();
    get_icon_tag_list_error_code();
    get_icon_tag_list_identify_only();
    put_icon_tag_list_only_updates_the_position_classic();
    put_icon_tag_list_only_updates_the_position_png();
    put_icon_tag_list_preserve_old_images_false_writes_classic();
    put_icon_tag_list_drop_chunky_icon_image();
    dup_disk_object_copies_a_png_icon();
    dup_disk_object_without_tool_types();
    dup_of_a_static_disk_object();
    return check::finish("test_icon");
}
