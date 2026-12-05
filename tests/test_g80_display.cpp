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

#include "check.hpp"
#include "g80/g80_display.hpp"
#include "g80_fake.hpp"

#include <string>
#include <utility>
#include <vector>

using namespace hombre;
using namespace hombre::g80;
using g80_test::FakeG84;

namespace {

using Write = std::pair<u32, u32>;

DisplayBoot boot_of(FakeG84& fake) {
    DisplayBoot boot{};
    boot.fb = fake.framebuffer();
    return boot;
}

bool contains_write(const FakeG84& fake, u32 offset, u32 value) {
    for (const Write& write : fake.writes()) {
        if (write.first == offset && write.second == value) {
            return true;
        }
    }
    return false;
}

void expect_writes(const FakeG84& fake, const std::vector<Write>& expected) {
    CHECK_EQ(fake.writes().size(), expected.size());
    for (u32 i = 0; i < expected.size() && i < fake.writes().size(); ++i) {
        CHECK_EQ(fake.writes()[i].first, expected[i].first);
        CHECK_EQ(fake.writes()[i].second, expected[i].second);
    }
}

struct LogCapture {
    std::vector<std::string> lines;

    static void sink(void* context, const char* text) {
        static_cast<LogCapture*>(context)->lines.push_back(text);
    }

    G80Log log() { return G80Log{this, &sink}; }

    bool contains(const char* text) const {
        for (const std::string& line : lines) {
            if (line.find(text) != std::string::npos) {
                return true;
            }
        }
        return false;
    }
};

// The index of the last line that starts with prefix, or -1.
int last_line(const LogCapture& capture, const char* prefix) {
    int found = -1;
    for (usize i = 0; i < capture.lines.size(); ++i) {
        if (capture.lines[i].rfind(prefix, 0) == 0) {
            found = static_cast<int>(i);
        }
    }
    return found;
}

void queue_move(void* context, u32) {
    static_cast<G80Display*>(context)->cursor_move(50, 60);
}

std::vector<Write> takeover_writes() {
    const u32 port = 0x80010001;
    std::vector<Write> expected = {
        {0x610024, 0x00000100}, {0x6194e8, 0x00000002}, {0x610200, 0x00002b00},
        {0x610300, 0x00000001}, {0x610200, 0x01000b03},
        {0x610270, 0x00002000}, {0x610270, 0x00000001},
    };
    // The firmware's PIO limit already covers the reserve, so the memory
    // description is not written; the cleared methods lead the batch.
    static constexpr u32 cleared[5] = {0x0084, 0x0088, 0x0800, 0x0810, 0x082c};
    for (const u32 method : cleared) {
        expected.push_back({0x610304, 0x00000000});
        expected.push_back({0x610300, method | port});
    }
    static constexpr u32 methods[17] = {0x0840, 0x0844, 0x085c, 0x0860, 0x0864,
                                        0x0868, 0x086c, 0x0870, 0x0874, 0x0880,
                                        0x0884, 0x089c, 0x08a4, 0x08c0, 0x08c8,
                                        0x08d8, 0x08dc};
    static constexpr u32 values[17] = {
        0xC0000000, 0x00005F40, 0x00000001, 0x00000000, 0x00000000, 0x038405A0,
        0x00101700, 0x0000CF00, 0x00000001, 0x05000000, 0x00005F00, 0x00000001,
        0x00000000, 0x00000000, 0x038405A0, 0x038405A0, 0x038405A0};
    for (u32 i = 0; i < 17; ++i) {
        expected.push_back({0x610304, values[i]});
        expected.push_back({0x610300, methods[i] | port});
    }
    expected.push_back({0x610304, 0x00000000});
    expected.push_back({0x610300, 0x0080 | port});
    return expected;
}

}

int main() {
    {
        FakeG84 fake;
        G80Display display(fake);
        LogCapture capture;
        display.set_log(capture.log());
        fake.clear_writes();
        CHECK_EQ(display.probe(boot_of(fake)), Refusal::None);
        CHECK(display.state() == DisplayState::Probed);
        for (const Write& write : fake.writes()) {
            CHECK_EQ(write.first, 0x001700u);
        }
        CHECK_EQ(fake.illegal_write(), 0u);
        CHECK_EQ(fake.read_vram32(display.chosen().layout.cursor_offset), 0u);
        CHECK(capture.contains("g80 h0:"));
        CHECK(capture.contains(" 868=38405a0"));
        CHECK(capture.contains("g80 sor0: 600=1 61c004=1"));
        CHECK(capture.contains("g80: vpll="));
        CHECK(!capture.contains("refused"));
        for (const std::string& line : capture.lines) {
            if (line.rfind("g80 ", 0) == 0) {
                CHECK(line.size() <= DisplayDumpLine::kWidth);
            }
        }
    }
    {
        FakeG84 fake;
        G80Display display(fake);
        DisplayBoot boot = boot_of(fake);
        boot.force_vesa = true;
        fake.clear_writes();
        CHECK_EQ(display.probe(boot), Refusal::ForcedVesa);
        CHECK(fake.writes().empty());
        CHECK_EQ(fake.now_us(), 1u);
        CHECK(display.state() == DisplayState::Absent);
        CHECK_EQ(fake.illegal_write(), 0u);
    }
    {
        FakeG84 fake;
        G80Display display(fake);
        DisplayBoot boot = boot_of(fake);
        boot.fb.phys = 0;
        CHECK_EQ(display.probe(boot), Refusal::NoVesaFramebuffer);
        CHECK(fake.writes().empty());
        CHECK_EQ(fake.illegal_write(), 0u);
    }
    {
        FakeG84 fake;
        fake.no_clock = true;
        G80Display display(fake);
        CHECK_EQ(display.probe(boot_of(fake)), Refusal::NoClock);
        CHECK(fake.writes().empty());
        CHECK_EQ(fake.illegal_write(), 0u);
    }
    {
        FakeG84 fake;
        fake.poke(0x000000, 0);
        G80Display display(fake);
        CHECK_EQ(display.probe(boot_of(fake)), Refusal::WrongChipset);
        CHECK(fake.writes().empty());
        CHECK_EQ(fake.illegal_write(), 0u);
    }
    {
        FakeG84 fake;
        fake.map_fail = true;
        G80Display display(fake);
        CHECK_EQ(display.probe(boot_of(fake)), Refusal::VramMapFailed);
        CHECK_EQ(fake.illegal_write(), 0u);
    }
    {
        FakeG84 fake;
        fake.bar1_offset_shift = 4;
        G80Display display(fake);
        CHECK_EQ(display.probe(boot_of(fake)), Refusal::Bar1NotIdentity);
        CHECK_EQ(fake.illegal_write(), 0u);
    }
    {
        FakeG84 fake;
        G80Display display(fake);
        CHECK_EQ(display.probe(boot_of(fake)), Refusal::None);
        fake.clear_writes();
        Framebuffer fb;
        CHECK_EQ(display.take_over(fb), Refusal::None);
        CHECK(display.state() == DisplayState::Native);
        CHECK_EQ(fb.width(), 1440u);
        CHECK_EQ(fb.height(), 900u);
        expect_writes(fake, takeover_writes());
        CHECK_EQ(fake.method_armed(0x0868), 0x038405A0u);
        CHECK_EQ(fake.method_armed(0x086c), 0x00101700u);
        CHECK_EQ(fake.method_armed(0x08a4), 0u);
        CHECK_EQ(fake.method_armed(0x0880), 0x05000000u);
        CHECK_EQ(fake.method_armed(0x0804), 0x00815AAEu);
        CHECK_EQ(fake.method_armed(0x0814), 0x039E0640u);
        CHECK_EQ(fake.method_armed(0x0600), 0x00000001u);
        CHECK(fake.panel_ok());
        CHECK(display.cursor_available());
        const u64 lut = display.chosen().layout.lut_offset;
        CHECK_EQ(fake.read_vram32(lut + 8), 0x00400040u);
        CHECK_EQ(fake.read_vram32(lut + 255 * 8), 0x3FFF3FFFu);
        CHECK_EQ(fake.read_vram32(lut + 256 * 8), 0x3FFF3FFFu);
        CHECK_EQ(fake.read_vram32(display.chosen().layout.cursor_offset), 0u);
        fb.fill(0x123456);
        CHECK_EQ(fake.read_vram32(0), 0x00123456u);
        CHECK_EQ(fake.illegal_write(), 0u);
    }
    {
        FakeG84 fake;
        fake.reset_assembly_on_acquire = true;
        G80Display display(fake);
        CHECK_EQ(display.probe(boot_of(fake)), Refusal::None);
        fake.clear_writes();
        Framebuffer fb;
        CHECK_EQ(display.take_over(fb), Refusal::None);
        CHECK(display.state() == DisplayState::Native);
        CHECK(contains_write(fake, 0x610304, 0x00815AAE));
        CHECK(contains_write(fake, 0x610300, 0x80010805));
        CHECK_EQ(fake.method_armed(0x0804), 0x00815AAEu);
        CHECK(fake.panel_ok());
        CHECK_EQ(fake.illegal_write(), 0u);
    }
    {
        FakeG84 fake;
        fake.dirty_unreplayable = true;
        G80Display display(fake);
        CHECK_EQ(display.probe(boot_of(fake)), Refusal::None);
        fake.clear_writes();
        Framebuffer fb;
        CHECK_EQ(display.take_over(fb), Refusal::AssemblyMismatch);
        CHECK(display.state() == DisplayState::Vesa);
        CHECK(!contains_write(fake, 0x610300, 0x80010081));
        CHECK(fake.armed_unchanged());
        CHECK(fake.panel_ok());
        CHECK_EQ(fake.illegal_write(), 0u);
    }
    {
        FakeG84 fake;
        fake.arm_delay = 500000;
        G80Display display(fake);
        CHECK_EQ(display.probe(boot_of(fake)), Refusal::None);
        Framebuffer fb;
        CHECK_EQ(display.take_over(fb), Refusal::VerifyFailed);
        CHECK(display.state() == DisplayState::Vesa);
        CHECK(fake.armed_unchanged());
        CHECK(fake.panel_ok());
        CHECK_EQ(fake.illegal_write(), 0u);
    }
    {
        FakeG84 fake;
        fake.never_complete = true;
        G80Display display(fake);
        LogCapture capture;
        display.set_log(capture.log());
        CHECK_EQ(display.probe(boot_of(fake)), Refusal::None);
        fake.clear_writes();
        Framebuffer fb;
        CHECK_EQ(display.take_over(fb), Refusal::MethodTimeout);
        CHECK(display.state() == DisplayState::Dead);
        CHECK(contains_write(fake, 0x610300, 0x80010081));
        CHECK(!contains_write(fake, 0x610384, 0x1FEFFFFF));
        CHECK(capture.contains("refused: method timeout"));
        CHECK(capture.contains("g80: compared port="));
        CHECK(capture.contains("g80 h0:"));
        CHECK_EQ(fake.illegal_write(), 0u);
    }
    {
        FakeG84 fake;
        G80Display display(fake);
        CHECK_EQ(display.probe(boot_of(fake)), Refusal::None);
        Framebuffer fb;
        CHECK_EQ(display.take_over(fb), Refusal::None);
        struct Mode {
            u32 width;
            u32 height;
            u32 pitch;
            u32 out_width;
            u32 out_height;
            u32 scaler;
        };
        static constexpr Mode modes[] = {
            {640, 480, 2560, 1200, 900, 9},   {800, 600, 3328, 1200, 900, 9},
            {1024, 768, 4096, 1200, 900, 9},  {1280, 800, 5120, 1440, 900, 9},
            {1440, 900, 5888, 1440, 900, 0},
        };
        for (const Mode& mode : modes) {
            fake.clear_writes();
            CHECK(display.set_mode(mode.width, mode.height, fb));
            CHECK(display.state() == DisplayState::Native);
            CHECK_EQ(fb.width(), mode.width);
            CHECK_EQ(fb.height(), mode.height);
            CHECK_EQ(fake.method_armed(0x0868), (mode.height << 16) | mode.width);
            CHECK_EQ(fake.method_armed(0x086c), mode.pitch | 0x00100000u);
            CHECK_EQ(fake.method_armed(0x08a4), mode.scaler);
            CHECK_EQ(fake.method_armed(0x08d8),
                     (mode.out_height << 16) | mode.out_width);
            CHECK_EQ(fake.method_armed(0x08dc),
                     (mode.out_height << 16) | mode.out_width);
            CHECK(fake.panel_ok());
            CHECK_EQ(fake.illegal_write(), 0u);
        }
        fake.clear_writes();
        CHECK(!display.set_mode(319, 480, fb));
        CHECK(!display.set_mode(640, 199, fb));
        CHECK(!display.set_mode(1441, 900, fb));
        CHECK(!display.set_mode(1440, 901, fb));
        CHECK(fake.writes().empty());
        CHECK_EQ(fake.illegal_write(), 0u);
    }
    {
        FakeG84 fake;
        G80Display display(fake);
        CHECK_EQ(display.probe(boot_of(fake)), Refusal::None);
        Framebuffer fb;
        CHECK_EQ(display.take_over(fb), Refusal::None);
        CHECK(display.cursor_available());
        u32 shape[64 * 64];
        for (u32 i = 0; i < 64 * 64; ++i) {
            shape[i] = 0xFF000000u | i;
        }
        display.cursor_shape(shape);
        const u64 cursor = display.chosen().layout.cursor_offset;
        CHECK_EQ(fake.read_vram32(cursor), shape[0]);
        CHECK_EQ(fake.read_vram32(cursor + 4), shape[1]);
        CHECK_EQ(fake.read_vram32(cursor + 16 * 1024 - 4), shape[64 * 64 - 1]);

        fake.clear_writes();
        display.cursor_move(10, 20);
        expect_writes(fake, {{0x647084, 0x0014000A}, {0x647080, 0x00000000}});
        CHECK_EQ(fake.cursor_positions.size(), 1u);
        CHECK_EQ(fake.cursor_positions[0], 0x0014000Au);

        fake.clear_writes();
        display.cursor_show(true);
        expect_writes(fake,
                      {{0x610304, 0x85000000}, {0x610300, 0x80010881},
                       {0x610304, 0x00005F00}, {0x610300, 0x80010885},
                       {0x610304, 0x00000001}, {0x610300, 0x8001089D},
                       {0x610304, 0x00000000}, {0x610300, 0x80010081}});
        CHECK_EQ(fake.method_armed(0x0880), 0x85000000u);
        CHECK(display.state() == DisplayState::Native);

        fake.clear_writes();
        display.cursor_show(false);
        CHECK_EQ(fake.method_armed(0x0880), 0x05000000u);
        CHECK(display.state() == DisplayState::Native);

        fake.write_hook = &queue_move;
        fake.write_hook_context = &display;
        fake.write_hook_offset = 0x610300;
        CHECK(display.set_mode(800, 600, fb));
        fake.write_hook = nullptr;
        CHECK_EQ(fake.cursor_positions.size(), 2u);
        CHECK_EQ(fake.cursor_positions[1], 0x003C0032u);
        CHECK_EQ(fake.illegal_write(), 0u);
    }
    {
        // A firmware LUT inside the reserve would be zeroed while scanned out.
        FakeG84 fake;
        fake.set_method(0x0844, 0x00001000);
        fake.write_firmware_lut(0x00100000);
        G80Display display(fake);
        LogCapture capture;
        display.set_log(capture.log());
        CHECK_EQ(display.probe(boot_of(fake)), Refusal::FirmwareBufferInReserve);
        CHECK(display.state() == DisplayState::Absent);
        CHECK(capture.lines.back() ==
              "g80: firmware lut=100000 cursor=1010000 (hidden) inside the reserve");
        Framebuffer fb;
        CHECK_EQ(display.take_over(fb), Refusal::NoDevice);
        CHECK(fake.firmware_lut_intact(0x00100000));
        CHECK_EQ(fake.illegal_write(), 0u);
    }
    {
        FakeG84 fake;
        fake.set_method(0x0880, 0x85000000);
        fake.set_method(0x0884, 0x00002000);
        G80Display display(fake);
        LogCapture capture;
        display.set_log(capture.log());
        CHECK_EQ(display.probe(boot_of(fake)), Refusal::FirmwareBufferInReserve);
        CHECK(capture.contains("cursor=200000 inside the reserve"));
    }
    {
        // Outside the reserve the firmware's LUT is never touched.
        FakeG84 fake;
        G80Display display(fake);
        CHECK_EQ(display.probe(boot_of(fake)), Refusal::None);
        Framebuffer fb;
        CHECK_EQ(display.take_over(fb), Refusal::None);
        CHECK(fake.firmware_lut_intact(FakeG84::kFirmwareLut));
    }
    {
        // A failure before the first update puts the memory description back.
        FakeG84 fake;
        fake.poke(0x610384, 0x003FFFFF);
        fake.error_on_method = 0x0840;
        G80Display display(fake);
        LogCapture capture;
        display.set_log(capture.log());
        CHECK_EQ(display.probe(boot_of(fake)), Refusal::None);
        Framebuffer fb;
        CHECK_EQ(display.take_over(fb), Refusal::ChannelError);
        CHECK(display.state() == DisplayState::Vesa);
        CHECK(contains_write(fake, 0x610384, 0x1FEFFFFF));
        CHECK(capture.contains("g80: pio limit 3fffff raised to 1fefffff"));
        CHECK(!contains_write(fake, 0x610380, 0));
        CHECK(!contains_write(fake, 0x610388, 0x00150000));
        CHECK(!contains_write(fake, 0x61038c, 0));
        CHECK_EQ(fake.peek(0x610380), 0u);
        CHECK_EQ(fake.peek(0x610384), 0x003FFFFFu);
        CHECK_EQ(fake.peek(0x610388), 0x00150000u);
        CHECK_EQ(fake.peek(0x61038c), 0u);
        CHECK(fake.panel_ok());
        CHECK_EQ(fake.illegal_write(), 0u);
    }
    {
        // A memory description of another shape is refused at the probe.
        FakeG84 fake;
        fake.poke(0x610388, 0x00140000);
        G80Display display(fake);
        LogCapture capture;
        display.set_log(capture.log());
        fake.clear_writes();
        CHECK_EQ(display.probe(boot_of(fake)), Refusal::PioMemoryUnknown);
        CHECK(capture.contains("g80: compared pio=0/fffffff/140000/0, wanted 0/any/150000/0"));
        for (const Write& write : fake.writes()) {
            CHECK_EQ(write.first, 0x001700u);
        }
    }
    {
        // The fields of HEAD_SET_PARAMS outside the format keep their value.
        FakeG84 fake;
        fake.set_method(0x0870, 0x0011CF01);
        G80Display display(fake);
        CHECK_EQ(display.probe(boot_of(fake)), Refusal::None);
        Framebuffer fb;
        CHECK_EQ(display.take_over(fb), Refusal::None);
        CHECK_EQ(fake.method_armed(0x0870), 0x0011CF01u);
        CHECK(display.set_mode(800, 600, fb));
        CHECK_EQ(fake.method_armed(0x0870), 0x0011CF01u);
    }
    {
        // A failed cursor update puts the firmware's picture back.
        FakeG84 fake;
        G80Display display(fake);
        CHECK_EQ(display.probe(boot_of(fake)), Refusal::None);
        Framebuffer fb;
        CHECK_EQ(display.take_over(fb), Refusal::None);
        fake.error_on_method = 0x0884;
        fake.error_once = true;
        CHECK_EQ(display.cursor_show(true), Refusal::ChannelError);
        CHECK(display.state() == DisplayState::Vesa);
        CHECK(!display.cursor_available());
        CHECK_EQ(fake.method_armed(0x0880), 0x05000000u);
        CHECK_EQ(fake.method_armed(0x086c), 0x00101700u);
        CHECK_EQ(fake.method_armed(0x0844), static_cast<u32>(FakeG84::kFirmwareLut >> 8));
        CHECK_EQ(fake.peek(0x610384), 0x0FFFFFFFu);
        CHECK(fake.panel_ok());
        CHECK_EQ(fake.illegal_write(), 0u);
    }
    {
        // Nothing to restore before a takeover.
        FakeG84 fake;
        G80Display display(fake);
        CHECK_EQ(display.probe(boot_of(fake)), Refusal::None);
        fake.clear_writes();
        CHECK(display.restore_vesa() != Refusal::None);
        CHECK(fake.writes().empty());
        CHECK(display.state() == DisplayState::Probed);
    }
    {
        // A second probe after the takeover leaves the driver as it is.
        FakeG84 fake;
        G80Display display(fake);
        CHECK_EQ(display.probe(boot_of(fake)), Refusal::None);
        Framebuffer fb;
        CHECK_EQ(display.take_over(fb), Refusal::None);
        fake.clear_writes();
        CHECK_EQ(display.probe(boot_of(fake)), Refusal::ChannelBusy);
        CHECK(fake.writes().empty());
        CHECK(display.state() == DisplayState::Native);
        CHECK(display.set_mode(800, 600, fb));
        CHECK(display.state() == DisplayState::Native);
    }
    {
        // Stage 2 reads the head clock register for the log and never
        // writes it.
        FakeG84 fake;
        fake.supervisors_always = true;
        fake.poke(0x614200, 0x00012345);
        G80Display display(fake);
        LogCapture capture;
        display.set_log(capture.log());
        CHECK_EQ(display.probe(boot_of(fake)), Refusal::None);
        Framebuffer fb;
        CHECK_EQ(display.take_over(fb), Refusal::None);
        CHECK(capture.contains("g80: supervisor 2 mask=80 614200=12345"));
        for (const Write& write : fake.writes()) {
            CHECK(write.first != 0x614200u);
        }
        CHECK_EQ(fake.illegal_write(), 0u);
    }

    {
        // A refusal after the chipset check ends the log with the register
        // dump, the panel's head and SOR last, then the reason and the values
        // its check compared.
        FakeG84 fake;
        fake.poke(0x61c004, 0);
        G80Display display(fake);
        LogCapture capture;
        display.set_log(capture.log());
        fake.clear_writes();
        CHECK_EQ(display.probe(boot_of(fake)), Refusal::SorNotPowered);
        for (const Write& write : fake.writes()) {
            CHECK_EQ(write.first, 0x001700u);
        }
        const int count = static_cast<int>(capture.lines.size());
        CHECK(count >= 4);
        CHECK(capture.lines[count - 1] == "g80: compared sor=0 power=0");
        CHECK(capture.lines[count - 2] == "g80: refused: sor not powered");
        CHECK_EQ(last_line(capture, "g80 sor0:"), count - 3);
        CHECK(last_line(capture, "g80 h0:") < count - 3);
        CHECK(last_line(capture, "g80 h1:") < last_line(capture, "g80 h0:"));
        CHECK(last_line(capture, "g80 ctl:") < last_line(capture, "g80 sor1:"));
        CHECK(capture.contains("g80 sor0: 600=1 61c004=0"));
        for (const std::string& line : capture.lines) {
            if (line.rfind("g80 ", 0) == 0) {
                CHECK(line.size() <= DisplayDumpLine::kWidth);
            }
        }
    }
    {
        // Before the chipset is known nothing is dumped.
        FakeG84 fake;
        fake.poke(0x000000, 0);
        G80Display display(fake);
        LogCapture capture;
        display.set_log(capture.log());
        CHECK_EQ(display.probe(boot_of(fake)), Refusal::WrongChipset);
        CHECK(!capture.contains("g80 ctl:"));
        CHECK(!capture.contains("compared"));
        CHECK(capture.contains("g80: refused: wrong chipset"));
    }
    {
        // The state is read before the VBIOS, so a missing VBIOS still shows
        // the firmware's methods.
        FakeG84 fake;
        fake.poke(0x619f04, 0);
        G80Display display(fake);
        LogCapture capture;
        display.set_log(capture.log());
        CHECK_EQ(display.probe(boot_of(fake)), Refusal::VbiosMissing);
        CHECK(capture.contains(" 868=38405a0"));
        CHECK(capture.contains("g80: compared rom window=0"));
        CHECK_EQ(fake.illegal_write(), 0u);
    }
    {
        // A pending value the takeover never writes refuses, with the method.
        FakeG84 fake;
        fake.set_assembly(0x0830, 5);
        G80Display display(fake);
        LogCapture capture;
        display.set_log(capture.log());
        CHECK_EQ(display.probe(boot_of(fake)), Refusal::AssemblyDirty);
        CHECK(capture.contains("g80: compared method=830 pending=5 armed=0"));
        CHECK(capture.contains(" 830=5/0"));
    }
    {
        // A pending scan-out value of the panel's head is overwritten anyway.
        FakeG84 fake;
        fake.set_assembly(0x0868, 0x00100010);
        G80Display display(fake);
        CHECK_EQ(display.probe(boot_of(fake)), Refusal::None);
        Framebuffer fb;
        CHECK_EQ(display.take_over(fb), Refusal::None);
        CHECK_EQ(fake.method_armed(0x0868), 0x038405A0u);
        CHECK(fake.panel_ok());
        CHECK_EQ(fake.illegal_write(), 0u);
    }
    {
        FakeG84 fake;
        fake.set_method(0x0874, 0);
        G80Display display(fake);
        LogCapture capture;
        display.set_log(capture.log());
        CHECK_EQ(display.probe(boot_of(fake)), Refusal::ContextHandleUnknown);
        CHECK(capture.contains("g80: compared iso=0 lut=1 cursor=1"));
    }
    {
        // The cleared methods go to 0 with the takeover, stay there through
        // a mode change and get the firmware's values back on the way out.
        FakeG84 fake;
        fake.set_method(0x0084, 0x40000000);
        fake.set_method(0x082c, 0x00000123);
        fake.set_method(0x0c2c, 0x00000456);
        G80Display display(fake);
        CHECK_EQ(display.probe(boot_of(fake)), Refusal::None);
        Framebuffer fb;
        CHECK_EQ(display.take_over(fb), Refusal::None);
        CHECK_EQ(fake.method_armed(0x0084), 0u);
        CHECK_EQ(fake.method_armed(0x082c), 0u);
        CHECK_EQ(fake.method_armed(0x0c2c), 0x00000456u);
        CHECK(display.set_mode(800, 600, fb));
        CHECK_EQ(fake.method_armed(0x082c), 0u);
        CHECK_EQ(display.restore_vesa(), Refusal::None);
        CHECK(display.state() == DisplayState::Vesa);
        CHECK_EQ(fake.method_armed(0x0084), 0x40000000u);
        CHECK_EQ(fake.method_armed(0x082c), 0x00000123u);
        CHECK_EQ(fake.method_armed(0x0868), 0x038405A0u);
        CHECK(fake.panel_ok());
        CHECK_EQ(fake.illegal_write(), 0u);
    }
    {
        // A short firmware limit is raised for the takeover alone.
        FakeG84 fake;
        fake.poke(0x610384, 0x003FFFFF);
        G80Display display(fake);
        CHECK_EQ(display.probe(boot_of(fake)), Refusal::None);
        Framebuffer fb;
        CHECK_EQ(display.take_over(fb), Refusal::None);
        CHECK_EQ(fake.peek(0x610384), 0x1FEFFFFFu);
        CHECK_EQ(display.restore_vesa(), Refusal::None);
        CHECK_EQ(fake.peek(0x610384), 0x003FFFFFu);
        CHECK_EQ(fake.illegal_write(), 0u);
    }
    {
        // A clock register that moved by the update fails it; the driver
        // never writes one to put it back.
        FakeG84 fake;
        G80Display display(fake);
        LogCapture capture;
        display.set_log(capture.log());
        CHECK_EQ(display.probe(boot_of(fake)), Refusal::None);
        fake.poke(0x614300, 5);
        fake.clear_writes();
        Framebuffer fb;
        CHECK_EQ(display.take_over(fb), Refusal::VerifyFailed);
        CHECK(display.state() == DisplayState::Dead);
        CHECK(capture.contains("g80: 614300 changed from 0 to 5"));
        CHECK(capture.contains("g80: compared 614300 wanted=0 read=5"));
        CHECK(capture.contains("g80: refused: rollback failed"));
        for (const Write& write : fake.writes()) {
            CHECK(write.first < 0x614000u || write.first >= 0x615000u);
            CHECK(write.first < 0x61c000u || write.first >= 0x61e000u);
        }
        CHECK_EQ(fake.illegal_write(), 0u);
    }

    return check::finish("test_g80_display");
}
