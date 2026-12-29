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

#include "guest_rig.hpp"
#include "libs/dos/dos.hpp"
#include "libs/timer_device/timer_device.hpp"
#include "ofs_writer.hpp"
#include "shell/shell_commands.hpp"

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

using namespace guest_rig;
using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;

namespace {

constexpr u32 kFreeStart = 0x10000;

Jit g_jit;
Exec g_exec;
TimerDevice g_timer;
Dos g_dos;

void print_sink(void* ctx, const char* text) {
    *static_cast<std::string*>(ctx) += text;
}

// HUNK_HEADER with one HUNK_CODE holding RTS.
std::vector<u8> rts_hunk() {
    return {
        0x00, 0x00, 0x03, 0xF3,  // HUNK_HEADER
        0x00, 0x00, 0x00, 0x00,  // no names
        0x00, 0x00, 0x00, 0x01,  // one hunk
        0x00, 0x00, 0x00, 0x00,  // first hunk 0
        0x00, 0x00, 0x00, 0x00,  // last hunk 0
        0x00, 0x00, 0x00, 0x01,  // hunk 0 size in longs
        0x00, 0x00, 0x03, 0xE9,  // HUNK_CODE
        0x00, 0x00, 0x00, 0x01,  // one long
        0x00, 0x00, 0x4E, 0x75,  // RTS
        0x00, 0x00, 0x03, 0xF2,  // HUNK_END
    };
}

class Rig : public GuestRig {
public:
    Rig()
        : GuestRig(g_jit, g_exec),
          image_(build_adf("HombreTest", false,
                           {
                               {"C/Echo", {'x'}},
                               {"C/RunMe", rts_hunk()},
                               {"S/Startup-Sequence", {'e', 'c', 'h', 'o', '\n'}},
                               {"Devs/Sub/Deep", {'d'}},
                           })) {
        CHECK(g_exec.init(m, kFreeStart, kTestChipEnd, kTestGuestBytes));
        CHECK(g_timer.init(m, g_exec));
        CHECK(adf_mount(image_.data(), image_.size(), volume_) == FsError::Ok);
        CHECK(g_dos.init(m, g_exec, volume_, nullptr, nullptr));
    }

private:
    std::vector<u8> image_;
    AdfVolume volume_{};
};

struct FakeReader {
    std::vector<std::string> lines;
    usize index = 0;
};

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

std::vector<std::string> split_fields(const std::string& line) {
    std::vector<std::string> out;
    usize i = 0;
    while (i < line.size()) {
        while (i < line.size() && line[i] == ' ') {
            ++i;
        }
        if (i >= line.size()) {
            break;
        }
        const usize start = i;
        while (i < line.size() && line[i] != ' ') {
            ++i;
        }
        out.push_back(line.substr(start, i - start));
    }
    return out;
}

u32 read_fake_line(void* ctx, u8* buf, u32 size) {
    FakeReader& r = *static_cast<FakeReader*>(ctx);
    if (r.index >= r.lines.size() || size == 0) {
        return 0;
    }
    const std::string& line = r.lines[r.index++];
    const u32 n = static_cast<u32>(std::min<usize>(line.size(), size));
    std::memcpy(buf, line.data(), n);
    return n;
}

void cd_prints_and_changes() {
    Rig rig;
    std::string out;
    ShellCommands cmds(g_dos, print_sink, &out);

    CHECK(cmds.run("cd", ""));
    CHECK(out == "HombreTest:\n");
    CHECK_EQ(g_dos.last_return_code(), 0u);

    out.clear();
    CHECK(cmds.run("cd", "c"));
    CHECK(out.empty());
    CHECK_EQ(g_dos.last_return_code(), 0u);

    CHECK(cmds.run("CD", ""));
    CHECK(out == "HombreTest:C\n");

    out.clear();
    CHECK(cmds.run("cd", "/"));
    CHECK(cmds.run("cd", ""));
    CHECK(out == "HombreTest:\n");

    out.clear();
    CHECK(cmds.run("Cd", "Devs/Sub"));
    CHECK(cmds.run("cd", ""));
    CHECK(out == "HombreTest:Devs/Sub\n");

    out.clear();
    CHECK(cmds.run("cd", ":"));
    CHECK(cmds.run("cd", ""));
    CHECK(out == "HombreTest:\n");
}

void cd_errors() {
    Rig rig;
    std::string out;
    ShellCommands cmds(g_dos, print_sink, &out);

    CHECK(cmds.run("cd", "Missing"));
    CHECK(out == "Can't find Missing\n");
    CHECK_EQ(g_dos.last_return_code(), 20u);
    CHECK_EQ(g_dos.last_error(), ERROR_OBJECT_NOT_FOUND);

    out.clear();
    CHECK(cmds.run("cd", "C:Echo"));
    CHECK(out == "C:Echo is not a directory\n");
    CHECK_EQ(g_dos.last_return_code(), 20u);
    CHECK_EQ(g_dos.last_error(), ERROR_OBJECT_WRONG_TYPE);

    CHECK(!cmds.run("version", ""));

    // As a command alone, a directory is entered and nothing else is said.
    out.clear();
    CHECK(!cmds.enter_dir("Missing"));
    CHECK(!cmds.enter_dir("C:Echo"));
    CHECK(cmds.enter_dir("C:"));
    CHECK(out.empty());
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK(cmds.run("cd", ""));
    CHECK(out == "HombreTest:C\n");
}

void echo_noline_and_escapes() {
    Rig rig;
    std::string out;
    ShellCommands cmds(g_dos, print_sink, &out);

    CHECK(cmds.run("echo", ""));
    CHECK(out == "\n");

    out.clear();
    CHECK(cmds.run("ECHO", "hello world"));
    CHECK(out == "hello world\n");

    out.clear();
    CHECK(cmds.run("echo", "\"hello world\""));
    CHECK(out == "hello world\n");

    out.clear();
    CHECK(cmds.run("echo", "\"a*Nb**c*\"d\""));
    CHECK(out == "a\nb*c\"d\n");

    out.clear();
    CHECK(cmds.run("echo", "hello NOLINE"));
    CHECK(out == "hello");

    out.clear();
    CHECK(cmds.run("echo", "\"hello\" noline"));
    CHECK(out == "hello");

    out.clear();
    CHECK(cmds.run("echo", "\"hello NOLINE\""));
    CHECK(out == "hello NOLINE\n");

    out.clear();
    CHECK(cmds.run("echo", "NOLINE"));
    CHECK(out.empty());
    CHECK_EQ(g_dos.last_return_code(), 0u);
}

void echo_star_outside_quotes_is_literal() {
    Rig rig;
    std::string out;
    ShellCommands cmds(g_dos, print_sink, &out);

    CHECK(cmds.run("echo", "a*nb"));
    CHECK(out == "a*nb\n");

    out.clear();
    CHECK(cmds.run("echo", "a*eb **"));
    CHECK(out == "a*eb **\n");

    out.clear();
    CHECK(cmds.run("echo", "a*nb \"c*nd\" e**f NOLINE"));
    CHECK(out == "a*nb c\nd e**f");
}

void path_show_add_reset() {
    Rig rig;
    std::string out;
    ShellCommands cmds(g_dos, print_sink, &out);

    CHECK(cmds.run("path", ""));
    CHECK(out == "Current_directory\nC:\n");

    out.clear();
    CHECK(cmds.run("PATH", "SHOW"));
    CHECK(out == "Current_directory\nC:\n");

    out.clear();
    CHECK(cmds.run("path", "ADD S:"));
    CHECK(out.empty());
    CHECK_EQ(g_dos.last_return_code(), 0u);

    CHECK(cmds.run("path", "Devs/Sub"));
    CHECK(cmds.run("path", ""));
    CHECK(out == "Current_directory\nHombreTest:S\nHombreTest:Devs/Sub\nC:\n");

    out.clear();
    CHECK(cmds.run("path", "NoSuchDir"));
    CHECK(out == "NoSuchDir not found\n");
    CHECK_EQ(g_dos.last_return_code(), 10u);

    // A missing directory does not keep the ones after it out.
    out.clear();
    CHECK(cmds.run("path", "NoSuchDir C:"));
    CHECK(out == "NoSuchDir not found\n");
    CHECK_EQ(g_dos.last_return_code(), 10u);
    out.clear();
    CHECK(cmds.run("path", ""));
    CHECK(out == "Current_directory\nHombreTest:S\nHombreTest:Devs/Sub\nHombreTest:C\nC:\n");

    out.clear();
    CHECK(cmds.run("path", "RESET"));
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK(cmds.run("path", ""));
    CHECK(out == "Current_directory\nC:\n");
}

void path_keywords_not_directories() {
    Rig rig;
    std::string out;
    ShellCommands cmds(g_dos, print_sink, &out);

    CHECK(cmds.run("path", "ADD"));
    CHECK(out.empty());
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK_EQ(g_dos.path_count(), 0u);

    CHECK(cmds.run("path", "HEAD"));
    CHECK(out.empty());
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK_EQ(g_dos.path_count(), 0u);

    CHECK(cmds.run("path", "QUIET"));
    CHECK(out.empty());
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK_EQ(g_dos.path_count(), 0u);

    CHECK(cmds.run("path", "QUIET NoSuchDir"));
    CHECK(out.empty());
    CHECK_EQ(g_dos.last_return_code(), 10u);

    CHECK(cmds.run("path", "NoSuchDir QUIET"));
    CHECK(out.empty());
    CHECK_EQ(g_dos.last_return_code(), 10u);

    // S: is not in the path yet.
    CHECK(cmds.run("path", "REMOVE S:"));
    CHECK(out == "S: not found\n");
    CHECK_EQ(g_dos.last_return_code(), 10u);
    CHECK_EQ(g_dos.path_count(), 0u);

    out.clear();
    CHECK(cmds.run("path", "QUIET REMOVE S:"));
    CHECK(out.empty());
    CHECK_EQ(g_dos.last_return_code(), 10u);
    CHECK_EQ(g_dos.path_count(), 0u);

    CHECK(cmds.run("path", "HEAD S: SHOW"));
    CHECK(out == "Current_directory\nHombreTest:S\nC:\n");
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK_EQ(g_dos.path_count(), 1u);

    out.clear();
    CHECK(cmds.run("path", "SHOW Devs/Sub"));
    CHECK(out == "Current_directory\nHombreTest:S\nHombreTest:Devs/Sub\nC:\n");

    out.clear();
    CHECK(cmds.run("path", "REMOVE S: SHOW"));
    CHECK(out == "Current_directory\nHombreTest:Devs/Sub\nC:\n");
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK_EQ(g_dos.path_count(), 1u);

    out.clear();
    CHECK(cmds.run("path", "RESET"));
    CHECK(out.empty());
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK_EQ(g_dos.path_count(), 0u);
}

void path_add_duplicate_once() {
    Rig rig;
    std::string out;
    ShellCommands cmds(g_dos, print_sink, &out);

    CHECK(cmds.run("path", "ADD S:"));
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK_EQ(g_dos.path_count(), 1u);

    CHECK(cmds.run("path", "S:"));
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK_EQ(g_dos.path_count(), 1u);

    CHECK(cmds.run("path", "HombreTest:s"));
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK_EQ(g_dos.path_count(), 1u);

    CHECK(cmds.run("path", "Devs/Sub devs/sub"));
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK_EQ(g_dos.path_count(), 2u);

    CHECK(cmds.run("path", "SHOW"));
    CHECK(out == "Current_directory\nHombreTest:S\nHombreTest:Devs/Sub\nC:\n");
}

void why_messages() {
    Rig rig;
    std::string out;
    ShellCommands cmds(g_dos, print_sink, &out);

    g_dos.set_return_code(0);
    g_dos.set_last_error(0);
    CHECK(cmds.run("why", ""));
    CHECK(out == "The last command did not set a return code\n");
    CHECK_EQ(g_dos.last_return_code(), 0u);

    out.clear();
    g_dos.set_return_code(20);
    g_dos.set_last_error(0);
    CHECK(cmds.run("WHY", ""));
    CHECK(out == "The last command did not set a reason for failure\n");
    CHECK_EQ(g_dos.last_return_code(), 0u);

    out.clear();
    g_dos.set_return_code(20);
    g_dos.set_last_error(ERROR_OBJECT_NOT_FOUND);
    CHECK(cmds.run("why", ""));
    CHECK(out == "Last command failed because no such file or directory\n");
    CHECK_EQ(g_dos.last_return_code(), 0u);
}

void prompt_format() {
    Rig rig;
    std::string out;
    ShellCommands cmds(g_dos, print_sink, &out);

    char buf[128];
    format_prompt(g_dos, 1, buf, sizeof buf);
    CHECK(std::string(buf) == "1.HombreTest:> ");

    CHECK(cmds.run("cd", "c"));
    format_prompt(g_dos, 1, buf, sizeof buf);
    CHECK(std::string(buf) == "1.HombreTest:C> ");

    CHECK(cmds.run("prompt", "\"[%N:%S]%% %X \""));
    CHECK_EQ(g_dos.last_return_code(), 0u);
    format_prompt(g_dos, 4, buf, sizeof buf);
    CHECK(std::string(buf) == "[4:HombreTest:C]% %X ");

    CHECK(cmds.run("PROMPT", ""));
    CHECK_EQ(g_dos.last_return_code(), 0u);
    format_prompt(g_dos, 1, buf, sizeof buf);
    CHECK(std::string(buf) == "1.HombreTest:C> ");
}

void ask_yes_and_no() {
    Rig rig;
    std::string out;
    ShellCommands cmds(g_dos, print_sink, &out);

    FakeReader reader;
    reader.lines = {"y\n", "YES\n", "n\n", "no\n", "\n"};
    g_dos.set_console_input(read_fake_line, nullptr, &reader);

    CHECK(cmds.run("ask", "\"Continue?\""));
    CHECK(out == "Continue? ");
    CHECK_EQ(g_dos.last_return_code(), 5u);

    out.clear();
    CHECK(cmds.run("ASK", "\"Sure?\""));
    CHECK(out == "Sure? ");
    CHECK_EQ(g_dos.last_return_code(), 5u);

    for (int i = 0; i < 4; ++i) {
        out.clear();
        CHECK(cmds.run("ask", "\"Go?\""));
        CHECK(out == "Go? ");
        CHECK_EQ(g_dos.last_return_code(), 0u);
    }
}

void failat() {
    Rig rig;
    std::string out;
    ShellCommands cmds(g_dos, print_sink, &out);

    CHECK(cmds.run("failat", ""));
    CHECK(out == "Fail limit: 10\n");
    CHECK_EQ(g_dos.last_return_code(), 0u);

    out.clear();
    CHECK(cmds.run("FAILAT", "20"));
    CHECK(out.empty());
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK_EQ(g_dos.fail_level(), 20u);

    CHECK(cmds.run("failat", ""));
    CHECK(out == "Fail limit: 20\n");

    out.clear();
    CHECK(cmds.run("failat", "bad"));
    CHECK_EQ(g_dos.last_return_code(), 20u);
    CHECK_EQ(g_dos.last_error(), ERROR_BAD_NUMBER);
    CHECK_EQ(g_dos.fail_level(), 20u);
}

void failat_minimum_is_one() {
    Rig rig;
    std::string out;
    ShellCommands cmds(g_dos, print_sink, &out);

    CHECK(cmds.run("failat", "0"));
    CHECK(out.empty());
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK_EQ(g_dos.fail_level(), 1u);

    CHECK(cmds.run("failat", ""));
    CHECK(out == "Fail limit: 1\n");
}

// STACK shows and sets the stack the CLI's commands run on; a size out of
// range or not a number leaves it as it was.
void stack_sets_the_command_stack() {
    Rig rig;
    std::string out;
    ShellCommands cmds(g_dos, print_sink, &out);

    CHECK(cmds.run("stack", ""));
    CHECK(out == "Current stack size is 4096 bytes\n");
    CHECK_EQ(g_dos.last_return_code(), 0u);

    out.clear();
    CHECK(cmds.run("STACK", "65600"));
    CHECK(out.empty());
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK_EQ(g_dos.default_stack(), 65600u);
    CHECK(cmds.run("Stack", ""));
    CHECK(out == "Current stack size is 65600 bytes\n");

    out.clear();
    CHECK(cmds.run("stack", "SIZE 20000"));
    CHECK_EQ(g_dos.default_stack(), 20000u);

    out.clear();
    CHECK(cmds.run("stack", "1000"));
    CHECK(out == "Suggested stack size too small\n");
    CHECK_EQ(g_dos.last_return_code(), 10u);
    CHECK_EQ(g_dos.default_stack(), 20000u);

    out.clear();
    CHECK(cmds.run("stack", "4000000000"));
    CHECK(out == "Suggested stack size too large\n");
    CHECK_EQ(g_dos.last_return_code(), 10u);
    CHECK_EQ(g_dos.default_stack(), 20000u);

    out.clear();
    CHECK(cmds.run("stack", "lots"));
    CHECK(out == "Bad number\n");
    CHECK_EQ(g_dos.last_return_code(), 20u);
    CHECK_EQ(g_dos.last_error(), ERROR_BAD_NUMBER);
    CHECK_EQ(g_dos.default_stack(), 20000u);
}

void env_variable_builtins() {
    Rig rig;
    std::string out;
    ShellCommands cmds(g_dos, print_sink, &out);

    CHECK(cmds.run("setenv", "Greeting \"hello world\""));
    CHECK(out.empty());
    CHECK_EQ(g_dos.last_return_code(), 0u);

    CHECK(cmds.run("GETENV", "greeting"));
    CHECK(out == "hello world\n");
    CHECK_EQ(g_dos.last_return_code(), 0u);

    // Readable through ENV:<name> via dos Open/Read.
    u32 node = RamFs::kNone;
    CHECK_EQ(g_dos.ram().find_path("Env/Greeting", node), 0u);
    std::vector<u8> buf(g_dos.ram().node(node).size);
    u32 got = 0;
    CHECK_EQ(g_dos.ram().read(node, 0, buf.data(), static_cast<u32>(buf.size()), got), 0u);
    CHECK(std::string(reinterpret_cast<const char*>(buf.data()), got) == "hello world");

    // Empty value when STRING is omitted; listing prints top-level ENV: names.
    out.clear();
    CHECK(cmds.run("setenv", "EmptyVar"));
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK(cmds.run("getenv", "EmptyVar"));
    CHECK(out == "\n");
    CHECK_EQ(g_dos.last_return_code(), 0u);

    out.clear();
    CHECK(cmds.run("setenv", ""));
    CHECK(out == "Greeting\nEmptyVar\n");
    CHECK_EQ(g_dos.last_return_code(), 0u);

    // Missing variable: no output, rc 5, IoErr ERROR_OBJECT_NOT_FOUND so WHY explains it.
    out.clear();
    CHECK(cmds.run("getenv", "NoSuchVar"));
    CHECK(out.empty());
    CHECK_EQ(g_dos.last_return_code(), 5u);
    CHECK_EQ(g_dos.last_error(), ERROR_OBJECT_NOT_FOUND);
    CHECK(cmds.run("why", ""));
    CHECK(out == "Last command failed because no such file or directory\n");

    // UNSETENV removes the variable and ignores missing ones silently.
    out.clear();
    CHECK(cmds.run("unsetenv", "Greeting"));
    CHECK(out.empty());
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK(cmds.run("getenv", "Greeting"));
    CHECK(out.empty());
    CHECK_EQ(g_dos.last_return_code(), 5u);

    CHECK(cmds.run("unsetenv", "Greeting"));
    CHECK(out.empty());
    CHECK_EQ(g_dos.last_return_code(), 0u);
}

void env_variable_readable_via_dos_open() {
    Rig rig;
    std::string out;
    ShellCommands cmds(g_dos, print_sink, &out);

    CHECK(cmds.run("setenv", "Editor \"C:Ed *\"fast*\"\""));
    CHECK_EQ(g_dos.last_return_code(), 0u);

    // Call dos.library Open/Read on ENV:Editor from m68k code via Rig's Machine.
    Machine& m = rig.m;
    const u32 block = g_exec.raw_alloc(0x1000, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(block != 0);
    const u32 name_addr = block;
    const u32 buf_addr = block + 0x100;
    const u32 code_addr = block + 0x200;
    const u32 sp = block + 0xF00;
    const char env_name[] = "ENV:Editor";
    for (u32 i = 0; i < sizeof env_name; ++i) {
        m.mem.write8(name_addr + i, static_cast<u8>(env_name[i]));
    }

    // Minimal 68k snippet: Open("ENV:Editor", MODE_OLDFILE), Read(fh, buf, 32), Close(fh), RTS.
    std::vector<u16> opcodes;
    auto emit16 = [&](u16 w) { opcodes.push_back(w); };
    auto emit32 = [&](u32 v) {
        emit16(static_cast<u16>(v >> 16));
        emit16(static_cast<u16>(v));
    };
    // move.l g_dos.dos_base(), a6
    emit16(0x2C7C);
    emit32(g_dos.dos_base());
    // move.l #name_addr, d1; move.l #MODE_OLDFILE, d2; jsr -30(a6) (Open)
    emit16(0x223C);
    emit32(name_addr);
    emit16(0x243C);
    emit32(MODE_OLDFILE);
    emit16(0x4EAE);
    emit16(static_cast<u16>(-static_cast<i32>(dos_lvo::Open)));
    // move.l d0, d4 (save fh); move.l d0, d1; move.l #buf_addr, d2; moveq #32, d3; jsr -42(a6) (Read)
    emit16(0x2800);
    emit16(0x2200);
    emit16(0x243C);
    emit32(buf_addr);
    emit16(0x7620);
    emit16(0x4EAE);
    emit16(static_cast<u16>(-static_cast<i32>(dos_lvo::Read)));
    // move.l d0, d5 (save count); move.l d4, d1; jsr -36(a6) (Close)
    emit16(0x2A00);
    emit16(0x2204);
    emit16(0x4EAE);
    emit16(static_cast<u16>(-static_cast<i32>(dos_lvo::Close)));
    // move.l d5, d0; rts
    emit16(0x2005);
    emit16(0x4E75);

    for (usize i = 0; i < opcodes.size(); ++i) {
        m.mem.write16(code_addr + static_cast<u32>(i * 2), opcodes[i]);
    }
    m.cpu.a[7] = sp;
    g_jit.flush();
    CHECK(g_jit.call_guest(code_addr, 10000) == ExitReason::Returned);
    CHECK_EQ(m.cpu.d[0], 11u);
    std::string read_back;
    for (u32 i = 0; i < 11; ++i) {
        u32 ch = 0;
        CHECK(m.mem.read8(buf_addr + i, ch));
        read_back.push_back(static_cast<char>(ch));
    }
    CHECK(read_back == "C:Ed \"fast\"");
    g_exec.raw_free(block, 0x1000);
}

void local_variable_builtins() {
    Rig rig;
    std::string out;
    ShellCommands cmds(g_dos, print_sink, &out);

    CHECK(cmds.run("setenv", "OnlyGlobal gval"));
    CHECK(cmds.run("get", "OnlyGlobal"));
    CHECK(out.empty());
    CHECK_EQ(g_dos.last_return_code(), 5u);
    CHECK_EQ(g_dos.last_error(), ERROR_OBJECT_NOT_FOUND);

    CHECK(cmds.run("set", "Foo \"bar baz\""));
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK(cmds.run("set", "Empty"));
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK(cmds.run("set", "Multi \"first*Nsecond\""));
    CHECK_EQ(g_dos.last_return_code(), 0u);

    CHECK(cmds.run("get", "foo"));
    CHECK(out == "bar baz\n");
    CHECK_EQ(g_dos.last_return_code(), 0u);

    out.clear();
    CHECK(cmds.run("get", "Empty"));
    CHECK(out == "\n");
    CHECK_EQ(g_dos.last_return_code(), 0u);

    out.clear();
    CHECK(cmds.run("SET", ""));
    CHECK(out == "Foo bar baz\nEmpty \nMulti first\n");
    CHECK_EQ(g_dos.last_return_code(), 0u);

    out.clear();
    CHECK(cmds.run("unset", "Foo"));
    CHECK(out.empty());
    CHECK_EQ(g_dos.last_return_code(), 0u);

    CHECK(cmds.run("get", "Foo"));
    CHECK(out.empty());
    CHECK_EQ(g_dos.last_return_code(), 5u);

    CHECK(cmds.run("unset", "Foo"));
    CHECK(out.empty());
    CHECK_EQ(g_dos.last_return_code(), 0u);

    // Unsetting local does not remove global OnlyGlobal.
    CHECK(cmds.run("unset", "OnlyGlobal"));
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK(cmds.run("getenv", "OnlyGlobal"));
    CHECK(out == "gval\n");
}

void the_result_is_kept_in_variables() {
    Rig rig;
    std::string out;
    ShellCommands cmds(g_dos, print_sink, &out);
    CHECK(cmds.run("cd", "nosuch"));
    cmds.keep_result();
    out.clear();
    CHECK(cmds.run("get", "RC"));
    CHECK(cmds.run("get", "Result2"));
    CHECK(out == "20\n205\n");
    // Why still knows the error, and a command that works leaves 0.
    CHECK(cmds.run("cd", "nosuch"));
    cmds.keep_result();
    out.clear();
    CHECK(cmds.run("why", ""));
    CHECK(out == "Last command failed because no such file or directory\n");
    cmds.keep_result();
    out.clear();
    CHECK(cmds.run("get", "RC"));
    CHECK(out == "0\n");
}

void run_starts_a_background_cli() {
    Rig rig;
    std::string out;
    ShellCommands cmds(g_dos, print_sink, &out);

    CHECK(cmds.run("run", ""));
    CHECK(out == "Run: no command\n");
    CHECK_EQ(g_dos.last_return_code(), 10u);

    out.clear();
    CHECK(cmds.run("run", "nosuch"));
    CHECK(out == "nosuch: Unknown command\nnosuch failed returncode 10\n");
    CHECK_EQ(g_dos.last_return_code(), 0u);

    out.clear();
    CHECK(cmds.run("run", "echo hi"));
    CHECK(out == "echo: Unknown command\n");
    CHECK_EQ(g_dos.last_return_code(), 10u);

    out.clear();
    CHECK(cmds.run("run", "RunMe one"));
    CHECK(out == "[CLI 2]\n");
    CHECK_EQ(g_dos.last_return_code(), 0u);
}

// Run cannot start the shell's own commands, and knows each one that Resident
// lists. Avail, Execute and the dot words go other ways.
void run_knows_every_internal_command() {
    Rig rig;
    std::string listed;
    ShellCommands lister(g_dos, print_sink, &listed);
    CHECK(lister.run("resident", ""));
    u32 seen = 0;
    for (usize at = 0; at < listed.size();) {
        const usize end = listed.find('\n', at);
        CHECK(end != std::string::npos);
        const std::string line = listed.substr(at, end - at);
        at = end + 1;
        if (!line.ends_with("INTERNAL")) {
            continue;
        }
        const std::string name = line.substr(0, line.find(' '));
        if (name[0] == '.' || name == "Avail" || name == "Execute") {
            continue;
        }
        std::string out;
        ShellCommands cmds(g_dos, print_sink, &out);
        CHECK(cmds.run("run", name.c_str()));
        CHECK(out == name + ": Unknown command\n");
        CHECK_EQ(g_dos.last_return_code(), 10u);
        ++seen;
    }
    CHECK_EQ(seen, 22u);
}

struct NewShellHook {
    u32 calls = 0;
    std::string args;
    bool result = true;
};

bool open_test_shell(void* ctx, const char* args) {
    NewShellHook& hook = *static_cast<NewShellHook*>(ctx);
    ++hook.calls;
    hook.args = args;
    return hook.result;
}

void newshell_calls_the_hook() {
    Rig rig;
    std::string out;
    ShellCommands cmds(g_dos, print_sink, &out);
    NewShellHook hook;
    cmds.set_new_shell(open_test_shell, &hook);

    CHECK(cmds.run("newcli", "FROM S:x"));
    CHECK_EQ(hook.calls, 1u);
    CHECK(hook.args == "FROM S:x");
    CHECK(out.empty());
    CHECK_EQ(g_dos.last_return_code(), 0u);

    out.clear();
    hook.result = false;
    CHECK(cmds.run("NewShell", ""));
    CHECK_EQ(hook.calls, 2u);
    CHECK(out == "NewShell: cannot open a new shell\n");
    CHECK_EQ(g_dos.last_return_code(), 20u);
}

void newshell_without_a_hook_fails() {
    Rig rig;
    std::string out;
    ShellCommands cmds(g_dos, print_sink, &out);

    CHECK(cmds.run("newshell", ""));
    CHECK(out == "NewShell: cannot open a new shell\n");
    CHECK_EQ(g_dos.last_return_code(), 20u);
}

void endcli_ends_the_boot_shell() {
    Rig rig;
    std::string out;
    ShellCommands cmds(g_dos, print_sink, &out);
    g_dos.set_return_code(5);
    CHECK(!cmds.ended());
    CHECK(cmds.run("endcli", ""));
    CHECK(out == "Process 1 ending\n");
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK(cmds.ended());
}

// Resident makes a file a command by name, REMOVE takes it out, and a file
// that is not there gives the return code 20.
void resident_keeps_commands() {
    Rig rig;
    std::string out;
    ShellCommands cmds(g_dos, print_sink, &out);
    g_dos.set_return_code(5);
    CHECK(cmds.run("Resident", "C:RunMe PURE"));
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK(cmds.run("RESIDENT", "RunMe REMOVE"));
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK(cmds.run("Resident", "C:Missing PURE"));
    CHECK_EQ(g_dos.last_return_code(), 20u);
    CHECK(out.empty());
}

void alias_makes_prints_and_lists() {
    Rig rig;
    std::string out;
    ShellCommands cmds(g_dos, print_sink, &out);
    const auto run = [&](const char* word, const char* args) {
        out.clear();
        CHECK(cmds.run(word, args));
        return g_dos.last_return_code();
    };
    CHECK_EQ(run("alias", ""), 0u);
    CHECK(out.empty());
    CHECK_EQ(run("Alias", "XCopy \"Copy CLONE \""), 0u);
    CHECK_EQ(run("alias", "clear Echo \"*E[0;0H\""), 0u);
    CHECK_EQ(run("alias", "Esc \"a*Eb\" c"), 0u);
    CHECK_EQ(run("alias", "none \"\""), 0u);
    CHECK_EQ(run("alias", "NAME=k STRING=Echo  z"), 0u);
    CHECK_EQ(run("alias", "aNameOfTwentyLetters x"), 0u);
    CHECK_EQ(run("set", "plain x"), 0u);
    CHECK_EQ(run("alias", "xcopy"), 0u);
    CHECK(out == "Copy CLONE \n");
    CHECK_EQ(run("alias", "esc"), 0u);
    CHECK(out == "a\x1B" "b c\n");
    // By name, control characters as the byte $7F.
    CHECK_EQ(run("alias", ""), 0u);
    CHECK(out == "aNameOfTwentyLetters x\n"
                 "clear             Echo \"*E[0;0H\"\n"
                 "Esc               a\x7F" "b c\n"
                 "k                 Echo  z\n"
                 "none              \n"
                 "XCopy             Copy CLONE \n");
    // A second one with the name takes its place.
    CHECK_EQ(run("alias", "K other"), 0u);
    CHECK_EQ(run("alias", "k"), 0u);
    CHECK(out == "other\n");
    CHECK_EQ(run("alias", "nope"), 5u);
    CHECK(out.empty());
    CHECK_EQ(g_dos.last_error(), ERROR_OBJECT_NOT_FOUND);
    // A variable is no alias.
    CHECK_EQ(run("alias", "plain"), 5u);
}

void unalias_takes_one_out() {
    Rig rig;
    std::string out;
    ShellCommands cmds(g_dos, print_sink, &out);
    CHECK(cmds.run("alias", "k Echo"));
    CHECK(cmds.run("Unalias", "K"));
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK(cmds.run("alias", "k"));
    CHECK_EQ(g_dos.last_return_code(), 5u);
    for (const char* args : {"k", ""}) {
        CHECK(cmds.run("unalias", args));
        CHECK_EQ(g_dos.last_return_code(), 0u);
        CHECK_EQ(g_dos.last_error(), 0u);
    }
    CHECK(out.empty());
    CHECK(cmds.run("unalias", "a b"));
    CHECK(out == "wrong number of arguments\n");
    CHECK_EQ(g_dos.last_return_code(), 10u);
    CHECK_EQ(g_dos.last_error(), ERROR_TOO_MANY_ARGS);
}

// Outside Execute .KEY, .BRA and .KET are commands that do nothing; the
// other directives are no commands at all.
void key_bra_and_ket_do_nothing() {
    Rig rig;
    std::string out;
    ShellCommands cmds(g_dos, print_sink, &out);
    for (const char* word : {".key", ".BRA", ".Ket"}) {
        g_dos.set_return_code(5);
        CHECK(cmds.run(word, "a/A b"));
        CHECK_EQ(g_dos.last_return_code(), 0u);
    }
    for (const char* word : {".def", ".dot", ".dollar", ".k", "."}) {
        CHECK(!cmds.run(word, "a"));
    }
    CHECK(out.empty());
}

void avail_prints_the_classic_table() {
    Rig rig;
    std::string out;
    ShellCommands cmds(g_dos, print_sink, &out);
    CHECK(cmds.run("avail", ""));
    CHECK_EQ(g_dos.last_return_code(), 0u);
    std::vector<std::string> lines;
    usize start = 0;
    while (start < out.size()) {
        const usize nl = out.find('\n', start);
        CHECK(nl != std::string::npos);
        lines.push_back(out.substr(start, nl - start));
        start = nl + 1;
    }
    CHECK_EQ(lines.size(), 4u);
    CHECK(lines[0] == "Type  Available    In-Use   Maximum   Largest");
    const u32 chip_total = g_exec.avail_mem(MEMF_CHIP | MEMF_TOTAL);
    const u32 chip_free = g_exec.avail_mem(MEMF_CHIP);
    const u32 chip_largest = g_exec.avail_mem(MEMF_CHIP | MEMF_LARGEST);
    const u32 fast_total = g_exec.avail_mem(MEMF_FAST | MEMF_TOTAL);
    const u32 fast_free = g_exec.avail_mem(MEMF_FAST);
    const u32 fast_largest = g_exec.avail_mem(MEMF_FAST | MEMF_LARGEST);
    const std::vector<std::string> chip = split_fields(lines[1]);
    CHECK_EQ(chip.size(), 5u);
    CHECK(chip[0] == "chip");
    CHECK(chip[1] == std::to_string(chip_free));
    CHECK(chip[2] == std::to_string(chip_total - chip_free));
    CHECK(chip[3] == std::to_string(chip_total));
    CHECK(chip[4] == std::to_string(chip_largest));
    const std::vector<std::string> fast = split_fields(lines[2]);
    CHECK_EQ(fast.size(), 5u);
    CHECK(fast[0] == "fast");
    CHECK(fast[1] == std::to_string(fast_free));
    CHECK(fast[2] == std::to_string(fast_total - fast_free));
    CHECK(fast[3] == std::to_string(fast_total));
    CHECK(fast[4] == std::to_string(fast_largest));
    const u32 total_free = chip_free + fast_free;
    const u32 total_max = chip_total + fast_total;
    const u32 total_largest = chip_largest > fast_largest ? chip_largest : fast_largest;
    const std::vector<std::string> total = split_fields(lines[3]);
    CHECK_EQ(total.size(), 5u);
    CHECK(total[0] == "total");
    CHECK(total[1] == std::to_string(total_free));
    CHECK(total[2] == std::to_string(total_max - total_free));
    CHECK(total[3] == std::to_string(total_max));
    CHECK(total[4] == std::to_string(total_largest));
}

void avail_switches_and_errors() {
    Rig rig;
    std::string out;
    ShellCommands cmds(g_dos, print_sink, &out);
    CHECK(cmds.run("avail", "chip"));
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK(out == std::to_string(g_exec.avail_mem(MEMF_CHIP)) + "\n");
    out.clear();
    CHECK(cmds.run("avail", "FAST"));
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK(out == std::to_string(g_exec.avail_mem(MEMF_FAST)) + "\n");
    out.clear();
    CHECK(cmds.run("avail", "total"));
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK(out ==
          std::to_string(g_exec.avail_mem(MEMF_CHIP) + g_exec.avail_mem(MEMF_FAST)) + "\n");
    out.clear();
    CHECK(cmds.run("avail", "chip fast"));
    CHECK_EQ(g_dos.last_return_code(), 5u);
    CHECK(out == "only one of CHIP, FAST, or TOTAL allowed\n");
    out.clear();
    CHECK(cmds.run("avail", "bogus"));
    CHECK_EQ(g_dos.last_return_code(), 20u);
    CHECK(out == "wrong number of arguments\n");
    CHECK_EQ(g_dos.last_error(), 118u);
    out.clear();
    CHECK(cmds.run("why", ""));
    CHECK(out.find("wrong number of arguments") != std::string::npos);
    out.clear();
    CHECK(cmds.run("C:Avail", "chip"));
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK(out == std::to_string(g_exec.avail_mem(MEMF_CHIP)) + "\n");
    out.clear();
    CHECK(cmds.run("avail", "flush"));
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK(std::count(out.begin(), out.end(), '\n') == 4);
    CHECK(out.starts_with("Type  Available    In-Use   Maximum   Largest\n"));
}

void avail_shows_high_memory() {
    Rig rig;
    std::string out;
    ShellCommands cmds(g_dos, print_sink, &out);
    HighFigures source;
    source.pool = 1073741824;
    source.free = 536870912;
    source.ram_disk = 4096000;
    source.ram_spare = 98304;
    source.caches = 532676608;
    g_exec.set_high_figures_source(HighFiguresSource{&source, &FakeHighSource::read});
    CHECK(cmds.run("avail", ""));
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK(out.find("\nhigh  536969216 536772608 1073741824         0\n") != std::string::npos);
    CHECK(out.find("High memory in use:\n"
                   "  Ram Disk             4096000\n"
                   "  disk caches        532676608\n"
                   "  private memory             0\n") != std::string::npos);
    CHECK(out.find("Private memory,") == std::string::npos);
    g_exec.set_high_figures_source(HighFiguresSource{});
}

void run_avail_runs_at_once() {
    Rig rig;
    std::string out;
    ShellCommands cmds(g_dos, print_sink, &out);
    CHECK(cmds.run("run", "avail chip"));
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK(out == std::to_string(g_exec.avail_mem(MEMF_CHIP)) + "\n");
    CHECK(out.find("[CLI") == std::string::npos);
}

void a_resident_avail_file_wins() {
    Rig rig;
    std::string out;
    ShellCommands cmds(g_dos, print_sink, &out);
    CHECK(cmds.run("Resident", "Avail C:RunMe"));
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK(!cmds.run("avail", ""));
    CHECK(cmds.run("Resident", "REMOVE Avail"));
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK(cmds.run("avail", ""));
    CHECK_EQ(g_dos.last_return_code(), 0u);
}

void resident_lists() {
    Rig rig;
    std::string out;
    ShellCommands cmds(g_dos, print_sink, &out);
    g_dos.set_return_code(5);
    CHECK(cmds.run("resident", ""));
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK(out.starts_with("NAME                       USECOUNT\n"));
    CHECK(out.find("Avail                      INTERNAL\n") != std::string::npos);
    CHECK(out.find("CD                         INTERNAL\n") != std::string::npos);
    CHECK(out.find(".key                       INTERNAL\n") != std::string::npos);
    out.clear();
    CHECK(cmds.run("Resident", "RunMe C:RunMe"));
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK(out.empty());
    out.clear();
    CHECK(cmds.run("resident", ""));
    const usize runme = out.find("RunMe                      0\n");
    const usize ask = out.find("Ask                        INTERNAL\n");
    CHECK(runme != std::string::npos);
    CHECK(ask != std::string::npos);
    CHECK(runme < ask);
}

void set_process_uses_that_cli() {
    Rig rig;
    std::string out;
    ShellCommands cmds(g_dos, print_sink, &out);
    u32 process = 0;
    u32 cli = 0;
    CHECK(g_dos.create_shell_process(1, process, cli));
    CHECK(process != 0);
    CHECK(process != g_dos.process());
    g_exec.set_this_task(process);
    cmds.set_process(process);

    CHECK(cmds.run("cd", "c"));
    CHECK_EQ(g_dos.last_return_code(process), 0u);
    char buf[128];
    CHECK(g_dos.current_dir_name(buf, sizeof buf, process));
    CHECK(std::string(buf) == "HombreTest:C");
    CHECK(g_dos.current_dir_name(buf, sizeof buf));
    CHECK(std::string(buf) == "HombreTest:");

    out.clear();
    CHECK(cmds.run("cd", ""));
    CHECK(out == "HombreTest:C\n");

    out.clear();
    CHECK(cmds.run("prompt", "\"[%N] \""));
    CHECK_EQ(g_dos.last_return_code(process), 0u);
    format_prompt(g_dos, cli, buf, sizeof buf, process);
    CHECK(std::string(buf) == "[2] ");
    format_prompt(g_dos, 1, buf, sizeof buf);
    CHECK(std::string(buf) == "1.HombreTest:> ");

    g_dos.set_return_code(20);
    g_dos.set_last_error(ERROR_OBJECT_NOT_FOUND);
    out.clear();
    CHECK(cmds.run("why", ""));
    CHECK(out == "Last command failed because no such file or directory\n");
    CHECK_EQ(g_dos.last_return_code(process), 0u);
    CHECK_EQ(g_dos.last_return_code(), 0u);

    out.clear();
    CHECK(cmds.run("endcli", ""));
    CHECK(out.empty());
    CHECK_EQ(g_dos.last_return_code(process), 0u);
    CHECK(cmds.ended());
    g_exec.set_this_task(g_dos.process());
}

u64 made_sectors = 0;

// AmigaPart lists the disks, and makes a partition only when told YES.
void amigapart_asks_for_yes() {
    std::vector<u8> image = build_adf("HombreTest", false, {{"C/Echo", {'x'}}});
    AdfVolume volume{};
    CHECK(adf_mount(image.data(), image.size(), volume) == FsError::Ok);
    Rig rig;
    Drives drives;
    drives.volume[0] = &volume;
    drives.hard_disk_room.kind = [](u32 n, u64& sectors) -> const char* {
        sectors = 1u << 21;
        return n == 1 ? "ide" : nullptr;
    };
    drives.hard_disk_room.find = [](u32) { return AmigaRoom{AmigaRoomResult::Ok, 1, 2048, 1u << 20}; };
    drives.hard_disk_room.make = [](u32, u64 sectors) {
        made_sectors = sectors;
        return AmigaRoom{AmigaRoomResult::Ok, 1, 2048, static_cast<u32>(sectors)};
    };
    CHECK(g_dos.init(rig.m, g_exec, drives, nullptr, nullptr));
    std::string out;
    ShellCommands cmds(g_dos, print_sink, &out);
    CHECK(cmds.run("amigapart", ""));
    CHECK(out.find("1: ide, 1024 MB: room for an Amiga partition, 512 MB\n") == 0);
    for (const char* wrong : {"1", "1 no", "x yes", "1 yes many", "1 yes 0", "1 yes 100 200", "2 yes"}) {
        CHECK(cmds.run("AmigaPart", wrong));
        CHECK_EQ(g_dos.last_return_code(), 20u);
        CHECK_EQ(made_sectors, 0u);
    }
    CHECK(cmds.run("amigapart", "1 YES"));
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK_EQ(made_sectors, u64{4000} * 2048);
    CHECK(cmds.run("amigapart", "1 yes 100"));
    CHECK_EQ(made_sectors, u64{100} * 2048);
}

}

int main() {
    amigapart_asks_for_yes();
    cd_prints_and_changes();
    cd_errors();
    echo_noline_and_escapes();
    echo_star_outside_quotes_is_literal();
    path_show_add_reset();
    path_keywords_not_directories();
    path_add_duplicate_once();
    why_messages();
    prompt_format();
    ask_yes_and_no();
    failat();
    failat_minimum_is_one();
    stack_sets_the_command_stack();
    env_variable_builtins();
    env_variable_readable_via_dos_open();
    local_variable_builtins();
    the_result_is_kept_in_variables();
    run_starts_a_background_cli();
    run_knows_every_internal_command();
    newshell_calls_the_hook();
    newshell_without_a_hook_fails();
    endcli_ends_the_boot_shell();
    resident_keeps_commands();
    alias_makes_prints_and_lists();
    unalias_takes_one_out();
    key_bra_and_ket_do_nothing();
    avail_prints_the_classic_table();
    avail_switches_and_errors();
    avail_shows_high_memory();
    run_avail_runs_at_once();
    a_resident_avail_file_wins();
    resident_lists();
    set_process_uses_that_cli();
    return check::finish("test_shell_commands");
}
