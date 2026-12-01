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

// Patches seen by Hombre's own calls to dos.library.

#include "all_libs_rig.hpp"
#include "abi/hombre_patch.h"

#include <algorithm>
#include <cstring>

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using namespace exec_rig;

namespace {

constexpr u32 kMarker = 0x2A2A2A2A;

// A patch that notes its registers, reads the strings it was handed while it
// runs, then answers with the marker or calls on.
struct Seen {
    u32 calls = 0;
    HombreRegs regs{};
    bool pass = false;
    u32 answer = kMarker;
    u32 text1_bytes = 0;
    u32 text2_bytes = 0;
    char text1[64]{};
    char text2[64]{};
};

void read_text(HombreCall* call, u32 guest, u32 bytes, char (&out)[64]) {
    const u8* from = hombre_patch_api(HOMBRE_PATCH_ABI)->guest_bytes(call, guest, bytes);
    CHECK(from != nullptr);
    const u32 n = bytes < sizeof out ? bytes : sizeof out;
    for (u32 i = 0; i < n; ++i) {
        out[i] = static_cast<char>(from[i]);
    }
}

void record(HombreCall* call, HombreRegs* regs, void* user) {
    Seen& seen = *static_cast<Seen*>(user);
    ++seen.calls;
    seen.regs = *regs;
    if (seen.text1_bytes != 0) {
        read_text(call, regs->d[1], seen.text1_bytes, seen.text1);
    }
    if (seen.text2_bytes != 0) {
        read_text(call, regs->d[2], seen.text2_bytes, seen.text2);
    }
    if (seen.pass) {
        hombre_patch_api(HOMBRE_PATCH_ABI)->call_old(call, regs);
        return;
    }
    regs->d[0] = seen.answer;
}

// A rig with every library in it and the base of dos.
struct Libraries {
    Rig r;
    u32 dos = 0;

    Libraries() {
        make_every_library(r);
        dos = g_dos.dos_base();
    }
};

void install(u32 library, u32 lvo, Seen& seen) {
    const HombrePatchDesc desc{sizeof(HombrePatchDesc), library, -static_cast<i32>(lvo), 0,
                               record, &seen, "dos probe"};
    u32 handle = 0;
    u32 old = 0;
    CHECK_EQ(hombre_patch_api(HOMBRE_PATCH_ABI)->install(&desc, &handle, &old), HOMBRE_OK);
}

// Each gated function called through the C++ method that runs its vector,
// with the values the method hands it.
void call_open() { g_dos.open_redirection("RAM:Probe", true, false); }
void call_close() { g_dos.close_redirection(0x1111); }
void call_read() {
    u8 buffer[4];
    u32 got = 0;
    u32 error = 0;
    g_dos.read_handle(0x2222, buffer, sizeof buffer, got, error);
}
void call_write() {
    const u8 data[] = {'a', 'b', 'c', 'd'};
    g_dos.write_handle(0x3333, data, sizeof data);
}
void call_seek() {
    u32 old = 0;
    u32 error = 0;
    g_dos.seek_handle(0x4444, -2, OFFSET_CURRENT, old, error);
}
void call_delete_file() {
    u32 error = 0;
    g_dos.delete_file("RAM:Gone", error);
}
void call_delete_object() {
    u32 error = 0;
    g_dos.delete_object("RAM:Gone", error);
}
void call_rename() {
    u32 error = 0;
    g_dos.rename_path("RAM:Old", "RAM:New", error);
}
void call_lock() { g_dos.lock_path("RAM:Probe"); }
void call_unlock() { g_dos.unlock_path(0x5555); }
void call_examine() { g_dos.examine("RAM:"); }
void call_file_info() { g_dos.file_info("RAM:"); }

void count_entry(void*, const char*, bool) {}
void call_list_dir() {
    u32 error = 0;
    g_dos.list_dir("RAM:", count_entry, nullptr, error);
}

void call_volume_info() {
    Dos::VolumeInfo info;
    g_dos.volume_info("RAM:", info);
}
void call_volume_usage() {
    u32 blocks = 0;
    u32 used = 0;
    g_dos.volume_usage("RAM:", blocks, used);
}
void call_load_seg() { g_dos.load_seg("RAM:Probe"); }
void call_unload_seg() { g_dos.unload_seg(0x6666); }
void call_create_dir() {
    u32 error = 0;
    g_dos.make_dir("RAM:ProbeDir", error);
}
void call_set_protection() {
    u32 error = 0;
    g_dos.set_protection_bits("RAM:Probe", 0xF, error);
}
void call_set_comment() {
    u32 error = 0;
    g_dos.set_file_comment("RAM:Probe", "hello", error);
}
void call_set_var() { g_dos.set_var("Probe", "Value"); }
void call_get_var() {
    char out[8];
    g_dos.get_var("Probe", out, sizeof out);
}
void call_delete_var() { g_dos.delete_var("Probe"); }
void call_set_io_err() { g_dos.set_io_err(0x1234); }
void call_io_err() { g_dos.last_error(); }
void call_fault() {
    char out[16];
    g_dos.fault(ERROR_OBJECT_NOT_FOUND, out, sizeof out);
}
void call_change_dir() {
    u32 error = 0;
    g_dos.change_dir("RAM:", error);
}
void call_current_dir_name() {
    char out[8];
    g_dos.current_dir_name(out, sizeof out);
}
void call_prompt() {
    char out[8];
    g_dos.prompt(out, sizeof out);
}
void call_set_prompt() { g_dos.set_prompt("Probe>"); }

// A register the method's call must have given the patch: any nonzero value,
// or one exact value.
struct Check {
    u8 reg;  // D0 to D7 are 0 to 7, A0 to A5 are 8 to 13
    u32 value;
    bool any;
};

struct Probe {
    u32 lvo;
    void (*call)();
    u32 answer;
    const char* text1;
    u32 text1_bytes;
    const char* text2;
    u32 text2_bytes;
    Check checks[4];
    u8 check_count;
};

constexpr Probe kProbes[] = {
    {dos_lvo::Open, call_open, kMarker, "RAM:Probe", 9, nullptr, 0,
     {{2, MODE_NEWFILE, false}}, 1},
    {dos_lvo::Close, call_close, kMarker, nullptr, 0, nullptr, 0,
     {{1, 0x1111, false}}, 1},
    {dos_lvo::Read, call_read, 4, nullptr, 0, nullptr, 0,
     {{1, 0x2222, false}, {2, 0, true}, {3, 4, false}}, 3},
    {dos_lvo::Write, call_write, 4, nullptr, 0, nullptr, 0,
     {{1, 0x3333, false}, {2, 0, true}, {3, 4, false}}, 3},
    {dos_lvo::Seek, call_seek, 0x100, nullptr, 0, nullptr, 0,
     {{1, 0x4444, false}, {2, 0xFFFFFFFE, false}, {3, OFFSET_CURRENT, false}}, 3},
    {dos_lvo::DeleteFile, call_delete_file, kMarker, "RAM:Gone", 8, nullptr, 0, {}, 0},
    {dos_lvo::DeleteFile, call_delete_object, kMarker, "RAM:Gone", 8, nullptr, 0, {}, 0},
    {dos_lvo::Rename, call_rename, kMarker, "RAM:Old", 7, "RAM:New", 7, {}, 0},
    {dos_lvo::Lock, call_lock, kMarker, "RAM:Probe", 9, nullptr, 0,
     {{2, SHARED_LOCK, false}}, 1},
    {dos_lvo::UnLock, call_unlock, kMarker, nullptr, 0, nullptr, 0,
     {{1, 0x5555, false}}, 1},
    {dos_lvo::Examine, call_examine, kMarker, nullptr, 0, nullptr, 0,
     {{1, 0, true}, {2, 0, true}}, 2},
    {dos_lvo::Examine, call_file_info, kMarker, nullptr, 0, nullptr, 0,
     {{1, 0, true}, {2, 0, true}}, 2},
    {dos_lvo::ExNext, call_list_dir, 0, nullptr, 0, nullptr, 0,
     {{1, 0, true}, {2, 0, true}}, 2},
    {dos_lvo::Info, call_volume_info, kMarker, nullptr, 0, nullptr, 0,
     {{1, 0, true}, {2, 0, true}}, 2},
    {dos_lvo::Info, call_volume_usage, kMarker, nullptr, 0, nullptr, 0,
     {{1, 0, true}, {2, 0, true}}, 2},
    {dos_lvo::CreateDir, call_create_dir, kMarker, "RAM:ProbeDir", 12, nullptr, 0, {}, 0},
    {dos_lvo::CurrentDir, call_change_dir, kMarker, nullptr, 0, nullptr, 0,
     {{1, 0, true}}, 1},
    {dos_lvo::IoErr, call_io_err, kMarker, nullptr, 0, nullptr, 0, {}, 0},
    {dos_lvo::LoadSeg, call_load_seg, kMarker, "RAM:Probe", 9, nullptr, 0, {}, 0},
    {dos_lvo::UnLoadSeg, call_unload_seg, kMarker, nullptr, 0, nullptr, 0,
     {{1, 0x6666, false}}, 1},
    {dos_lvo::SetComment, call_set_comment, kMarker, "RAM:Probe", 9, "hello", 5, {}, 0},
    {dos_lvo::SetProtection, call_set_protection, kMarker, "RAM:Probe", 9, nullptr, 0,
     {{2, 0xF, false}}, 1},
    {dos_lvo::SetVar, call_set_var, kMarker, "Probe", 5, "Value", 5,
     {{3, 5, false}, {4, LV_VAR, false}}, 2},
    {dos_lvo::GetVar, call_get_var, 5, "Probe", 5, nullptr, 0,
     {{2, 0, true}, {3, 8, false}, {4, LV_VAR, false}}, 3},
    {dos_lvo::DeleteVar, call_delete_var, kMarker, "Probe", 5, nullptr, 0,
     {{2, LV_VAR, false}}, 1},
    {dos_lvo::SetIoErr, call_set_io_err, kMarker, nullptr, 0, nullptr, 0,
     {{1, 0x1234, false}}, 1},
    {dos_lvo::Fault, call_fault, 5, nullptr, 0, nullptr, 0,
     {{1, ERROR_OBJECT_NOT_FOUND, false}, {2, 0, false}, {3, 0, true}, {4, 16, false}}, 4},
    {dos_lvo::GetCurrentDirName, call_current_dir_name, kMarker, nullptr, 0, nullptr, 0,
     {{1, 0, true}, {2, 8, false}}, 2},
    {dos_lvo::GetPrompt, call_prompt, kMarker, nullptr, 0, nullptr, 0,
     {{1, 0, true}, {2, 8, false}}, 2},
    {dos_lvo::SetPrompt, call_set_prompt, kMarker, "Probe>", 6, nullptr, 0, {}, 0},
};

void the_gate_runs_the_patch(const Probe& probe) {
    Libraries l;
    Seen seen;
    seen.answer = probe.answer;
    seen.text1_bytes = probe.text1_bytes;
    seen.text2_bytes = probe.text2_bytes;
    install(l.dos, probe.lvo, seen);
    probe.call();
    CHECK_EQ(seen.calls, 1u);
    for (u32 i = 0; i < probe.check_count; ++i) {
        const Check& check = probe.checks[i];
        const u32 value = check.reg < 8 ? seen.regs.d[check.reg] : seen.regs.a[check.reg - 8];
        if (check.any) {
            CHECK(value != 0);
        } else {
            CHECK_EQ(value, check.value);
        }
    }
    if (probe.text1_bytes != 0) {
        CHECK_EQ(std::strncmp(seen.text1, probe.text1, probe.text1_bytes), 0);
    }
    if (probe.text2_bytes != 0) {
        CHECK_EQ(std::strncmp(seen.text2, probe.text2, probe.text2_bytes), 0);
    }
}

void guest_copies_are_freed() {
    Libraries l;
    Seen seen;
    install(l.dos, dos_lvo::Lock, seen);
    const u32 before = g_exec.free_bytes();
    CHECK_EQ(g_dos.lock_path("RAM:Probe"), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(g_exec.free_bytes(), before);
}

void a_patched_read_file_goes_through_open_read_close() {
    Libraries l;
    const u8 content[] = "the same bytes either way";
    u32 error = 0;
    CHECK(g_dos.write_file("RAM:Patched.txt", content, sizeof content - 1, error));
    u8 plain[32]{};
    u32 got = 0;
    CHECK(g_dos.read_file("RAM:Patched.txt", plain, sizeof plain, got, error));
    CHECK_EQ(got, sizeof content - 1);
    Seen open_seen;
    Seen read_seen;
    Seen close_seen;
    open_seen.pass = true;
    read_seen.pass = true;
    close_seen.pass = true;
    install(l.dos, dos_lvo::Open, open_seen);
    install(l.dos, dos_lvo::Read, read_seen);
    install(l.dos, dos_lvo::Close, close_seen);
    u8 patched[32]{};
    CHECK(g_dos.read_file("RAM:Patched.txt", patched, sizeof patched, got, error));
    CHECK_EQ(got, sizeof content - 1);
    CHECK_EQ(open_seen.calls, 1u);
    CHECK(read_seen.calls != 0);
    CHECK_EQ(close_seen.calls, 1u);
    CHECK_EQ(std::memcmp(plain, patched, sizeof content - 1), 0);
}

struct Fail {
    u32 library = 0;
};

void fail_read(HombreCall* call, HombreRegs* regs, void* user) {
    const Fail& fail = *static_cast<Fail*>(user);
    HombreRegs args{};
    args.d[1] = ERROR_OBJECT_NOT_FOUND;
    hombre_patch_api(HOMBRE_PATCH_ABI)
        ->call(call, fail.library, -static_cast<i32>(dos_lvo::SetIoErr), &args);
    regs->d[0] = 0xFFFFFFFF;
}

void a_failing_patch_sets_the_error() {
    Libraries l;
    Fail fail{l.dos};
    const HombrePatchDesc desc{sizeof(HombrePatchDesc), l.dos, -static_cast<i32>(dos_lvo::Read), 0,
                               fail_read, &fail, "failing read"};
    u32 handle = 0;
    u32 old = 0;
    CHECK_EQ(hombre_patch_api(HOMBRE_PATCH_ABI)->install(&desc, &handle, &old), HOMBRE_OK);
    u8 buffer[4];
    u32 got = 0;
    u32 error = 0;
    CHECK(!g_dos.read_handle(0x7777, buffer, sizeof buffer, got, error));
    CHECK_EQ(error, ERROR_OBJECT_NOT_FOUND);
}

// Answers success with a buffer filled to its last byte, no NUL in it.
struct Fill {
    u32 buffer_reg = 1;  // the data register holding the buffer
    u32 size_reg = 2;
    u32 answer = 0xFFFFFFFF;
};

void fill_buffer(HombreCall* call, HombreRegs* regs, void* user) {
    const Fill& fill = *static_cast<Fill*>(user);
    const u32 size = regs->d[fill.size_reg];
    uint8_t* at = hombre_patch_api(HOMBRE_PATCH_ABI)
                      ->guest_bytes(call, regs->d[fill.buffer_reg], size);
    CHECK(at != nullptr);
    for (u32 i = 0; at != nullptr && i < size; ++i) {
        at[i] = 'x';
    }
    regs->d[0] = fill.answer;
}

void install_fill(u32 dos, u32 lvo, Fill& fill) {
    const HombrePatchDesc desc{sizeof(HombrePatchDesc), dos, -static_cast<i32>(lvo), 0,
                               fill_buffer, &fill, "unterminated"};
    u32 handle = 0;
    u32 old = 0;
    CHECK_EQ(hombre_patch_api(HOMBRE_PATCH_ABI)->install(&desc, &handle, &old), HOMBRE_OK);
}

void strings_a_patch_leaves_unterminated_are_ended() {
    Libraries l;
    Fill name{1, 2, 0xFFFFFFFF};
    Fill prompt{1, 2, 0xFFFFFFFF};
    Fill fault{3, 4, 100};
    Fill var{2, 3, 100};
    install_fill(l.dos, dos_lvo::GetCurrentDirName, name);
    install_fill(l.dos, dos_lvo::GetPrompt, prompt);
    install_fill(l.dos, dos_lvo::Fault, fault);
    install_fill(l.dos, dos_lvo::GetVar, var);
    char out[8];
    std::memset(out, 'y', sizeof out);
    CHECK(g_dos.current_dir_name(out, sizeof out));
    CHECK_EQ(out[7], '\0');
    std::memset(out, 'y', sizeof out);
    CHECK(g_dos.prompt(out, sizeof out));
    CHECK_EQ(out[7], '\0');
    std::memset(out, 'y', sizeof out);
    CHECK_EQ(g_dos.fault(ERROR_OBJECT_NOT_FOUND, out, sizeof out), 7u);
    CHECK_EQ(out[7], '\0');
    std::memset(out, 'y', sizeof out);
    CHECK_EQ(g_dos.get_var("Probe", out, sizeof out), 7);
    CHECK_EQ(out[7], '\0');
}

void a_patched_change_dir_refuses_a_file() {
    Libraries l;
    const u8 content[] = {'a'};
    u32 error = 0;
    CHECK(g_dos.write_file("RAM:Plain.txt", content, sizeof content, error));
    Seen seen;
    seen.pass = true;
    install(l.dos, dos_lvo::Lock, seen);
    char before[64]{};
    char after[64]{};
    g_dos.current_dir_name(before, sizeof before);
    CHECK(!g_dos.change_dir("RAM:Plain.txt", error));
    CHECK_EQ(error, ERROR_OBJECT_WRONG_TYPE);
    g_dos.current_dir_name(after, sizeof after);
    CHECK(std::strcmp(before, after) == 0);
    // The lock taken to look at it is given back.
    CHECK(g_dos.delete_file("RAM:Plain.txt", error));
}

constexpr u32 kSegment = kData + 0x1000;  // a loaded command's one segment
constexpr u32 kRan = kData + 0x1100;      // what the command stores
constexpr u32 kPatch = kSub;
constexpr u32 kProgram = kSub + 0x100;

// The deepest run the preempt hook is called in, in place of exec's own, while
// the boot process has a command at kSegment to run.
struct Commands {
    Libraries l;
    u32 deepest = 0;

    Commands() {
        g_exec.set_this_task(g_dos.process());
        // MOVE.L #kRan,kRan.L ; RTS
        l.r.code(kSegment + 4, {0x23FC, 0x0000, kRan, 0x0000, kRan, 0x4E75});
        l.r.put32(kRan, 0);
        g_jit.set_preempt_hook(
            [](void* ctx) {
                u32& deepest = static_cast<Commands*>(ctx)->deepest;
                deepest = std::max(deepest, g_jit.run_depth());
            },
            this);
    }

    // Writes code that calls RunCommand on the command, with A6 DOSBase as it
    // is there; the address past it.
    u32 call_run_command(u32 at) {
        l.r.str(kData, "");
        return l.r.code(at, {0x223C, 0x0000, kSegment >> 2,   // MOVE.L #segment,D1
                             0x243C, 0x0000, 0x1000,          // MOVE.L #4096,D2
                             0x263C, 0x0000, kData, 0x7800,   // D3 the arguments, D4 0
                             0x4EAE, disp(dos_lvo::RunCommand)});
    }

    // A program calls RunCommand.
    void run_program() {
        l.r.code(call_run_command(kProgram), {0x4EF8, 0x0400});
        g_jit.flush();
        l.r.cpu().a[6] = l.dos;
        CHECK_EQ(l.r.go(kProgram), ExitReason::Halt);
        CHECK_EQ(l.r.get32(kRan), kRan);
    }

    u32 set_function(u32 lvo, u32 function) {
        l.r.cpu().a[0] = 0u - lvo;
        l.r.cpu().a[1] = l.dos;
        l.r.cpu().d[0] = function;
        CHECK_EQ(l.r.exec(exec_lvo::SetFunction), ExitReason::Halt);
        return l.r.cpu().d[0];
    }
};

// A command is preempted as the program that starts it, through a patch in
// 68000 code too.
void a_command_run_through_a_68000_patch_is_preempted() {
    Commands c;
    const u32 old = c.set_function(dos_lvo::RunCommand, kPatch);
    // JSR old ; RTS
    c.l.r.code(kPatch, {0x4EB9, static_cast<u16>(old >> 16), static_cast<u16>(old), 0x4E75});
    c.deepest = 0;
    c.run_program();
    CHECK_EQ(c.deepest, 2u);
}

// Behind an x86-64 patch its host code is under the command's run, which keeps
// the lock.
void a_command_run_through_an_x86_patch_is_not_preempted() {
    Commands c;
    Seen seen;
    seen.pass = true;
    install(c.l.dos, dos_lvo::RunCommand, seen);
    c.deepest = 0;
    c.run_program();
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(c.deepest, 1u);
}

// Nor is a command a patched function runs, here a LoadSeg that Hombre calls.
void a_command_a_patched_function_runs_is_not_preempted() {
    Commands c;
    // MOVEQ #0,D0 ; RTS
    c.l.r.code(c.call_run_command(kPatch), {0x7000, 0x4E75});
    c.set_function(dos_lvo::LoadSeg, kPatch);
    c.deepest = 0;
    CHECK_EQ(g_dos.load_seg("RAM:Probe"), 0u);
    CHECK_EQ(c.l.r.get32(kRan), kRan);
    CHECK_EQ(c.deepest, 1u);
}

}  // namespace

int main() {
    a_command_run_through_a_68000_patch_is_preempted();
    a_command_run_through_an_x86_patch_is_not_preempted();
    a_command_a_patched_function_runs_is_not_preempted();
    strings_a_patch_leaves_unterminated_are_ended();
    a_patched_change_dir_refuses_a_file();
    for (const Probe& probe : kProbes) {
        the_gate_runs_the_patch(probe);
    }
    guest_copies_are_freed();
    a_patched_read_file_goes_through_open_read_close();
    a_failing_patch_sets_the_error();
    return check::finish("test_patch_dos");
}
