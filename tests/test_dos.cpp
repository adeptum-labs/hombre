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

#include "libs/dos/datatype_descriptors.hpp"
#include "libs/dos/dos.hpp"
#include "libs/timer_device/timer_device.hpp"
#include "failing_memory.hpp"
#include "fake_private.hpp"
#include "fs_check.hpp"
#include "guest_rig.hpp"
#include "high_store.hpp"
#include "ofs_writer.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <map>
#include <string>
#include <utility>
#include <vector>

using namespace guest_rig;
using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;

namespace {

using i32 = std::int32_t;

constexpr u32 kCall = 0x1800;
constexpr u32 kStack = 0x8000;
constexpr u32 kData = 0x9000;    // test structures up to 0xBFFF
constexpr u32 kArray = 0xC000;   // ReadArgs result arrays
constexpr u32 kOut = 0xC800;     // what test commands store
constexpr u32 kTemplate = 0xD000;
constexpr u32 kFreeStart = 0x10000;
constexpr u64 kBase = 0x100000000ull;
constexpr u64 kBlock = HighStore::kBlockBytes;
constexpr u64 kBlocks = 1000000;

// Static storage, as the kernel keeps them.
Jit g_jit;
Exec g_exec;
TimerDevice g_timer;
Dos g_dos;
std::string g_console;

void console(void* ctx, const u8* data, u32 bytes) {
    CHECK(ctx == &g_console);
    g_console.append(reinterpret_cast<const char*>(data), bytes);
}

struct FakeSource {
    explicit FakeSource(u32 blocks) : memory(blocks * kBlock, 0xEE) {
        for (u32 i = blocks; i-- > 0;) {
            free.push_back(kBase + i * kBlock);
        }
    }
    std::vector<u8> memory;
    std::vector<u64> free;
    u32 out = 0;

    static u64 take(void* ctx) {
        FakeSource& s = *static_cast<FakeSource*>(ctx);
        if (s.free.empty()) {
            return 0;
        }
        const u64 block = s.free.back();
        s.free.pop_back();
        ++s.out;
        return block;
    }
    static void give(void* ctx, u64 phys) {
        FakeSource& s = *static_cast<FakeSource*>(ctx);
        CHECK(phys >= kBase && (phys - kBase) % kBlock == 0);
        s.free.push_back(phys);
        --s.out;
    }
    static u8* at(void* ctx, u64 phys) {
        FakeSource& s = *static_cast<FakeSource*>(ctx);
        CHECK(phys >= kBase && phys - kBase < s.memory.size());
        return s.memory.data() + (phys - kBase);
    }
    HighBlockSource source() { return HighBlockSource{this, &take, &give, &at}; }
};

// A little 68000 assembler for the test commands: code, then the strings
// it takes the address of with LEA d16(PC).
class Asm {
public:
    Asm& op(std::initializer_list<u16> words) {
        for (u16 w : words) {
            words_.push_back(w);
        }
        return *this;
    }

    Asm& label(const std::string& name) {
        labels_[name] = static_cast<u32>(words_.size() * 2);
        return *this;
    }

    // LEA label(PC),An
    Asm& lea(unsigned areg, const std::string& name) {
        words_.push_back(static_cast<u16>(0x41FA | (areg << 9)));
        fixups_.emplace_back(words_.size(), name);
        words_.push_back(0);
        return *this;
    }

    // LEA label(PC),A0 ; MOVE.L A0,Dn
    Asm& address(unsigned dreg, const std::string& name) {
        lea(0, name);
        return op({static_cast<u16>(0x2008 | (dreg << 9))});
    }

    Asm& bsr(const std::string& name) {
        words_.push_back(0x6100);
        fixups_.emplace_back(words_.size(), name);
        words_.push_back(0);
        return *this;
    }

    // BRA label
    Asm& bra(const std::string& name) {
        words_.push_back(0x6000);
        fixups_.emplace_back(words_.size(), name);
        words_.push_back(0);
        return *this;
    }

    Asm& moveq(i32 value, unsigned dreg) {
        return op({static_cast<u16>(0x7000 | (dreg << 9) | (static_cast<u32>(value) & 0xFF))});
    }

    Asm& move_l(u32 value, unsigned dreg) {
        return op({static_cast<u16>(0x203C | (dreg << 9)), static_cast<u16>(value >> 16),
                   static_cast<u16>(value)});
    }

    // MOVE.L D0,Dn
    Asm& from_d0(unsigned dreg) { return op({static_cast<u16>(0x2000 | (dreg << 9))}); }

    // MOVE.L D0,addr.L
    Asm& store_d0(u32 addr) {
        return op({0x23C0, static_cast<u16>(addr >> 16), static_cast<u16>(addr)});
    }

    // MOVE.L #value,addr.L
    Asm& store_imm(u32 value, u32 addr) {
        return op({0x23FC, static_cast<u16>(value >> 16), static_cast<u16>(value),
                   static_cast<u16>(addr >> 16), static_cast<u16>(addr)});
    }

    // A6 = OpenLibrary("dos.library", 0).
    Asm& open_dos() {
        string("dosname", "dos.library");
        op({0x2C78, 0x0004});
        lea(1, "dosname");
        moveq(0, 0);
        return op({0x4EAE, disp(552), 0x2C40});
    }

    Asm& dos(u32 lvo) { return op({0x4EAE, disp(lvo)}); }
    Asm& rts() { return op({0x4E75}); }

    Asm& string(const std::string& name, const std::string& text) {
        if (strings_.count(name) == 0) {
            strings_[name] = text;
        }
        return *this;
    }

    std::vector<u8> build() const {
        std::vector<u8> out;
        for (u16 w : words_) {
            out.push_back(static_cast<u8>(w >> 8));
            out.push_back(static_cast<u8>(w));
        }
        std::map<std::string, u32> where = labels_;
        for (const auto& [name, text] : strings_) {
            where[name] = static_cast<u32>(out.size());
            out.insert(out.end(), text.begin(), text.end());
            out.push_back(0);
            if (out.size() % 2 != 0) {
                out.push_back(0);
            }
        }
        for (const auto& [index, name] : fixups_) {
            CHECK(where.count(name) == 1);
            const i64 d = static_cast<i64>(where[name]) - static_cast<i64>(index * 2);
            out[index * 2] = static_cast<u8>(static_cast<u16>(d) >> 8);
            out[index * 2 + 1] = static_cast<u8>(d);
        }
        return out;
    }

private:
    std::vector<u16> words_;
    std::map<std::string, u32> labels_;
    std::map<std::string, std::string> strings_;
    std::vector<std::pair<usize, std::string>> fixups_;
};

void put_be32(std::vector<u8>& out, u32 v) {
    out.push_back(static_cast<u8>(v >> 24));
    out.push_back(static_cast<u8>(v >> 16));
    out.push_back(static_cast<u8>(v >> 8));
    out.push_back(static_cast<u8>(v));
}

// A one-hunk executable: HUNK_HEADER, HUNK_CODE, HUNK_END.
std::vector<u8> hunk_file(std::vector<u8> code) {
    while (code.size() % 4 != 0) {
        code.push_back(0);
    }
    const u32 longs = static_cast<u32>(code.size() / 4);
    std::vector<u8> out;
    for (u32 v : {1011u, 0u, 1u, 0u, 0u, longs, 1001u, longs}) {
        put_be32(out, v);
    }
    out.insert(out.end(), code.begin(), code.end());
    put_be32(out, 1010);
    return out;
}

std::vector<u8> text(const std::string& s) {
    return std::vector<u8>(s.begin(), s.end());
}

void put_block32(std::vector<u8>& image, u32 block, u32 index, u32 value) {
    u8* p = image.data() + static_cast<usize>(block) * 512 + index * 4;
    p[0] = static_cast<u8>(value >> 24);
    p[1] = static_cast<u8>(value >> 16);
    p[2] = static_cast<u8>(value >> 8);
    p[3] = static_cast<u8>(value);
}

// The bitmap of the test disk, which the writer leaves out: block 881,
// named by the root at 880, with every block used until free_block frees
// one.
void add_bitmap(std::vector<u8>& image) {
    constexpr u32 root = 880;
    constexpr u32 bitmap = 881;
    put_block32(image, root, 78, 0xFFFFFFFFu);
    put_block32(image, root, 79, bitmap);
    adf_fix_checksum(image, root);
}

void free_block(std::vector<u8>& image, u32 block, bool is_free) {
    constexpr u32 bitmap = 881;
    const u32 bit = block - 2;
    u8* word = image.data() + static_cast<usize>(bitmap) * 512 + 4 + (bit / 32) * 4;
    u8& byte = word[3 - (bit % 32) / 8];
    const u8 mask = static_cast<u8>(1u << (bit % 8));
    byte = is_free ? static_cast<u8>(byte | mask) : static_cast<u8>(byte & ~mask);
}

// The bytes of C/Echo on the test volume: more than one OFS data block.
std::vector<u8> echo_bytes() {
    std::vector<u8> out;
    for (u32 i = 0; i < 1000; ++i) {
        out.push_back(static_cast<u8>(i * 7 + 3));
    }
    return out;
}

// The startup every BCPL command of AmigaDOS 1.x begins with, in its first
// hunk: tools/m68k/bcpltest.s, assembled. It makes the command's own
// global vector, installs the segment array's globals and the command's,
// copies the CLI into G134 to G149 and calls G1 with a stop of its own in
// G2; D0 at the end is the code given to stop.
constexpr u16 kBcplStartup[] = {
    0x41EF, 0x0004, 0x2018, 0x91C0, 0x2248, 0x22AA, 0x0070, 0x286A, 0x0164, 0x7010, 0x4E95,
    0x2C01, 0x41FA, 0xFFE6, 0x2A28, 0xFFFC, 0x2E3C, 0x0000, 0x0095, 0x2005, 0xE588, 0x6716,
    0x2040, 0x2228, 0x0004, 0xE589, 0x2230, 0x1800, 0xB287, 0x6F02, 0x2E01, 0x2010, 0x60E6,
    0x2207, 0x0681, 0x0000, 0x0032, 0x286A, 0x0074, 0x7010, 0x4E95, 0x4A81, 0x6700, 0x009A,
    0x0681, 0x0000, 0x0032, 0xE589, 0x2441, 0x204A, 0x20C7, 0x2007, 0x5380, 0x4298, 0x51C8,
    0xFFFC, 0xE58E, 0x2046, 0x2E10, 0x4A87, 0x6716, 0x5886, 0x2046, 0x2210, 0x2851, 0x7010,
    0x4E95, 0x4A81, 0x6700, 0x0064, 0x5387, 0x60E6, 0x2205, 0x2851, 0x7010, 0x4E95, 0x4A81,
    0x6700, 0x0052, 0x286A, 0x0218, 0x7010, 0x4E95, 0x2C01, 0x6710, 0xE589, 0x2041, 0x47EA,
    0x0218, 0x700F, 0x26D8, 0x51C8, 0xFFFC, 0x41FA, 0x0038, 0x2548, 0x0008, 0x91C8, 0x286A,
    0x0004, 0x7010, 0x7200, 0x4E95, 0x7200, 0x2E01, 0x4A86, 0x6712, 0x2206, 0xE589, 0x2041,
    0x47EA, 0x0218, 0x700F, 0x20DB, 0x51C8, 0xFFFC, 0x610C, 0x2007, 0x4E75, 0x6106, 0x7014,
    0x4E75, 0x60DA, 0x220A, 0xE489, 0x0481, 0x0000, 0x0032, 0x286A, 0x0078, 0x7010, 0x4E95,
    0x4E75,
};

// An executable of several hunks: HUNK_HEADER, then each hunk as HUNK_CODE
// and HUNK_END.
std::vector<u8> hunks_file(const std::vector<std::vector<u8>>& hunks) {
    std::vector<u8> out;
    for (u32 v : {1011u, 0u, static_cast<u32>(hunks.size()), 0u,
                  static_cast<u32>(hunks.size() - 1)}) {
        put_be32(out, v);
    }
    const auto longs = [](const std::vector<u8>& h) { return static_cast<u32>((h.size() + 3) / 4); };
    for (const std::vector<u8>& hunk : hunks) {
        put_be32(out, longs(hunk));
    }
    for (const std::vector<u8>& hunk : hunks) {
        put_be32(out, 1001);
        put_be32(out, longs(hunk));
        out.insert(out.end(), hunk.begin(), hunk.end());
        out.resize(out.size() + longs(hunk) * 4 - hunk.size());
        put_be32(out, 1010);
    }
    return out;
}

// The BCPL section of a command: procedures, the BSTRs they name and the
// global table at its end. A procedure's frame holds locals at 0 to 103 and
// calls with D0 = kCall, so that the call linkage is at 108 to 119 and
// arguments 5 on at 136 on.
class BcplProgram {
public:
    static constexpr u32 kCall = 120;

    BcplProgram& procedure(i32 global) {
        globals_.emplace_back(global, static_cast<u32>(words_.size() * 2));
        return *this;
    }

    BcplProgram& op(std::initializer_list<u16> words) {
        words_.insert(words_.end(), words);
        return *this;
    }

    BcplProgram& label(const std::string& name) {
        labels_[name] = static_cast<u32>(words_.size() * 2);
        return *this;
    }

    BcplProgram& bstr(const std::string& name, const std::string& text) {
        strings_[name] = text;
        return *this;
    }

    BcplProgram& imm(unsigned dreg, u32 value) {
        return op({static_cast<u16>(0x203C | (dreg << 9)), static_cast<u16>(value >> 16),
                   static_cast<u16>(value)});
    }

    // LEA label(PC),A3 ; MOVE.L A3,Dn
    BcplProgram& addr(unsigned dreg, const std::string& name) {
        words_.push_back(0x47FA);
        fixups_.emplace_back(words_.size(), name);
        words_.push_back(0);
        return op({static_cast<u16>(0x200B | (dreg << 9))});
    }

    // The BPTR of the BSTR at label: LSR.L #2 of its address.
    BcplProgram& str(unsigned dreg, const std::string& name) {
        return addr(dreg, name).op({static_cast<u16>(0xE488 | dreg)});
    }

    // Argument k >= 5 of the next call.
    BcplProgram& arg_imm(u32 k, u32 value) {
        return op({0x237C, static_cast<u16>(value >> 16), static_cast<u16>(value), argument(k)});
    }

    BcplProgram& arg_str(u32 k, const std::string& name) {
        return str(0, name).op({0x2340, argument(k)});
    }

    BcplProgram& call(i32 global) {
        return op({0x286A, static_cast<u16>(4 * global), static_cast<u16>(0x7000 | kCall), 0x4E95});
    }

    BcplProgram& keep(u32 local) { return op({0x2341, static_cast<u16>(local)}); }

    BcplProgram& load(unsigned dreg, u32 local) {
        return op({static_cast<u16>(0x2029 | (dreg << 9)), static_cast<u16>(local)});
    }

    // MOVE.L D1,addr.L
    BcplProgram& out(u32 at) {
        return op({0x23C1, static_cast<u16>(at >> 16), static_cast<u16>(at)});
    }

    BcplProgram& stop(u32 code) { return imm(1, code).call(2); }
    BcplProgram& ret() { return op({0x4ED6}); }  // JMP (A6)

    std::vector<u8> file() const {
        std::vector<u8> code;
        for (u16 w : words_) {
            code.push_back(static_cast<u8>(w >> 8));
            code.push_back(static_cast<u8>(w));
        }
        std::map<std::string, u32> where = labels_;
        for (const auto& [name, text] : strings_) {
            code.resize((code.size() + 3) & ~usize{3});
            where[name] = static_cast<u32>(code.size());
            code.push_back(static_cast<u8>(text.size()));
            code.insert(code.end(), text.begin(), text.end());
        }
        code.resize((code.size() + 3) & ~usize{3});
        for (const auto& [index, name] : fixups_) {
            CHECK(where.count(name) == 1);
            const i64 d = static_cast<i64>(where[name]) - static_cast<i64>(index * 2);
            code[index * 2] = static_cast<u8>(static_cast<u16>(d) >> 8);
            code[index * 2 + 1] = static_cast<u8>(d);
        }
        std::vector<u8> section;
        put_be32(section, static_cast<u32>(code.size() / 4 + 3 + 2 * globals_.size()));
        section.insert(section.end(), code.begin(), code.end());
        put_be32(section, 0);
        i32 highest = 1;
        for (const auto& [global, offset] : globals_) {
            put_be32(section, static_cast<u32>(global));
            put_be32(section, offset + 4);  // from the length long
            highest = std::max(highest, global);
        }
        put_be32(section, static_cast<u32>(highest));
        std::vector<u8> startup;
        for (u16 w : kBcplStartup) {
            startup.push_back(static_cast<u8>(w >> 8));
            startup.push_back(static_cast<u8>(w));
        }
        return hunks_file({startup, section});
    }

private:
    static u16 argument(u32 k) { return static_cast<u16>(kCall + 16 + 4 * (k - 5)); }

    std::vector<u16> words_;
    std::map<std::string, u32> labels_;
    std::map<std::string, std::string> strings_;
    std::vector<std::pair<i32, u32>> globals_;
    std::vector<std::pair<usize, std::string>> fixups_;
};

// Gets a vector, stores it at kOut, its last long as it came at kOut + 4,
// sets that long and gives the vector back, then frees nothing and then a
// vector getvec never gave.
BcplProgram vector_program() {
    BcplProgram p;
    p.procedure(1).imm(1, 9).call(29).keep(16).out(kOut);
    p.load(2, 16).op({0xE58A, 0x2230, 0x2824}).out(kOut + 4);  // v!9 through A0
    p.op({0x21BC, 0x0000, 0x0005, 0x2824});
    p.load(1, 16).call(30);
    p.imm(1, 0).call(30);
    // A BPTR into the frame, after a long of 0.
    p.op({0x42A9, 0x0014, 0x2209, 0x0681, 0x0000, 0x0018, 0xE489}).call(30);
    return p.stop(0);
}

// writef with every format, then each of the other writers.
BcplProgram format_program() {
    BcplProgram p;
    p.procedure(1);
    const u32 numbers[] = {static_cast<u32>(-42), 123, 0xBEEF, 0x12AB, 8, 7, 99, 5};
    for (u32 k = 5; k <= 12; ++k) {
        p.arg_imm(k, numbers[k - 5]);
    }
    p.arg_str(13, "lo");
    p.str(1, "format").str(2, "ab").str(3, "cd").imm(4, 'x').call(74);
    p.str(1, "ab").imm(2, 4).call(53);
    p.imm(1, static_cast<u32>(-7)).call(70);
    p.imm(1, 255).imm(2, 4).call(71);
    p.imm(1, 8).imm(2, 3).call(72);
    p.imm(1, 5).imm(2, 3).call(69);
    p.imm(1, '!').call(56);
    p.call(68);
    p.bstr("format", "[%S][%T8][%C][%N][%i5][%X4][%X8][%O3][%U4][%$%N][%%][%s]\n");
    p.bstr("ab", "ab").bstr("cd", "cd").bstr("lo", "lo");
    return p.stop(0);
}

// The BCPL command of tools/m68k/bcpltest.s: "bcpltest NAME/A,FAIL/S"
// greets the name with 6 times 7 and returns 0, or 10 with FAIL.
BcplProgram greeting_program() {
    BcplProgram p;
    p.procedure(1);
    p.op({0x2409, 0x0682, 0x0000, 0x0010, 0xE48A, 0x2342, 0x0064});  // v at 16(A1)
    p.str(1, "template").imm(3, 20).call(78);
    p.op({0x4A81, 0x661E});  // TST.L D1 ; BNE past the complaint
    p.str(1, "badargs").call(73).stop(20);
    p.op({0x7206, 0x7407, 0x4EAD, 0x0010, 0x2601});  // D3 = 6 * 7
    p.op({0x2429, 0x0064, 0xE58A, 0x2430, 0x2800});  // D2 = v!0
    p.str(1, "hello").call(74);
    p.op({0x7200, 0x2429, 0x0064, 0xE58A, 0x4AB0, 0x2804, 0x6702, 0x720A}).call(2).ret();
    p.bstr("template", "NAME/A,FAIL/S").bstr("hello", "bcpltest: hello %S, %N\n");
    p.bstr("badargs", "bcpltest: bad arguments\n");
    return p;
}

// Reads "FROM/A,TO/K,ALL/S" into a vector of upb, stores what rdargs gave
// at kOut + 8 and, unless that is 0, v!2 at kOut, v!1 at kOut + 4 and
// writes v!0 and v!1; stores where findarg finds "to" at kOut + 12.
BcplProgram fields_program(u32 upb) {
    BcplProgram p;
    p.procedure(1).imm(1, upb).call(29).keep(16);
    p.str(1, "keys").str(2, "to").call(80).out(kOut + 12);
    p.load(2, 16).str(1, "keys").imm(3, upb).call(78).out(kOut + 8);
    p.op({0x4A81, 0x660E}).stop(0);  // TST.L D1 ; BNE on
    const auto field = [&p](u16 offset) {
        p.load(2, 16).op({0xE58A, 0x2230, static_cast<u16>(0x2800 | offset)});
    };
    field(8);
    p.out(kOut);
    field(4);
    p.out(kOut + 4);
    field(0);
    p.call(73);
    field(4);
    p.call(73);
    p.bstr("keys", "FROM/A,TO/K,ALL/S").bstr("to", "to");
    return p.stop(0);
}

// Reads one item of the argument line into a vector, stores rditem's code
// at kOut and writes the item.
BcplProgram item_program() {
    BcplProgram p;
    p.procedure(1).imm(1, 9).call(29).keep(16);
    p.load(1, 16).imm(2, 9).call(79).out(kOut);
    p.load(1, 16).call(73);
    return p.stop(0);
}

// Counts the characters of S:Data with rdch and stores the count at kOut,
// writes a file in RAM:, copies S:Data to the output through a buffer in
// its frame, reads a number and the character after it from S:Number to
// kOut + 8 on, stores result2 after opening a file that is not there at
// kOut + 4 and writes two bytes through G-6.
BcplProgram streams_program() {
    BcplProgram p;
    p.procedure(1);
    p.str(1, "data").call(59).keep(16).call(61).keep(20);
    p.op({0x42A9, 0x0018});                          // CLR.L 24(A1)
    p.call(54).op({0x0C81, 0xFFFF, 0xFFFF, 0x6706,  // CMPI.L #-1,D1 ; BEQ out
                   0x52A9, 0x0018, 0x60EA});        // ADDQ.L #1,24(A1) ; BRA back
    p.load(1, 24).out(kOut).call(63);
    p.str(1, "file").call(60).keep(16).call(62).keep(28);
    p.str(1, "copied").call(73).call(64).load(1, 28).call(62);
    p.str(1, "data").call(59).call(61);
    const auto buffer = [&p] { p.op({0x2209, 0x0681, 0x0000, 0x0028}); };  // D1 = A1 + 40
    buffer();
    p.imm(2, 60).call(40).keep(32);
    buffer();
    p.load(2, 32).call(43).call(63);
    p.str(1, "number").call(59).call(61);
    p.call(67).out(kOut + 8).call(54).out(kOut + 12).call(63);
    p.str(1, "missing").call(59).imm(1, 0).call(10).out(kOut + 4);
    p.call(66).addr(2, "copied").op({0x5282}).imm(3, 2).call(-6);
    p.bstr("data", "S:Data").bstr("file", "RAM:Out").bstr("copied", "copied");
    p.bstr("number", "S:Number").bstr("missing", "S:None");
    return p.stop(0);
}

// Fails to lock a file and reads IoErr through result2, then works on
// strings, locks, longs and names, storing results at kOut on.
BcplProgram library_program() {
    BcplProgram p;
    p.procedure(1);
    p.str(1, "missing").call(108).imm(1, 0).call(10).out(kOut);
    p.imm(1, 0xFFFFFFFF).imm(2, 1234).call(10).call(-17).out(kOut + 4);
    p.str(1, "abc").str(2, "abd").call(77).out(kOut + 8);
    p.str(1, "abc").str(2, "upper").call(77).out(kOut + 12);
    p.imm(1, 10).call(29).keep(16).imm(1, 10).call(29).keep(28);
    p.load(1, 16).imm(2, ':').str(3, "path").imm(4, 1).call(107).out(kOut + 16);
    p.load(1, 16).call(73);
    p.str(1, "copy").load(2, 16).call(115);
    p.load(1, 16).call(-32).keep(24);
    p.load(1, 24).load(2, 28).call(-31);
    p.call(73);
    p.str(1, "dir").call(108).keep(20).call(35).out(kOut + 20).call(109);
    p.load(1, 20).call(109);
    p.imm(1, 2).imm(2, kOut + 0x100).imm(3, 77).call(111);
    p.imm(1, 2).imm(2, kOut + 0x100).call(110).out(kOut + 24);
    p.str(1, "ram").call(124).out(kOut + 28);
    p.str(1, "none").call(124).out(kOut + 32);
    p.str(1, "made").call(125).call(109);
    p.str(1, "made").call(90).out(kOut + 36);
    p.imm(1, 0).call(51).out(kOut + 40);
    p.imm(1, 'q').call(75).out(kOut + 44);
    p.imm(1, ERROR_OBJECT_NOT_FOUND).call(104);
    p.bstr("missing", "NoSuchFile").bstr("abc", "Abc").bstr("abd", "aBD").bstr("upper", "ABC");
    p.bstr("path", "RAM:x").bstr("copy", "copy").bstr("dir", "C").bstr("ram", "RAM:");
    p.bstr("none", "Nowhere").bstr("made", "RAM:Made");
    return p.stop(0);
}

// G150 goes back with longjump to the level and label start gave it, past
// the stop after the call, or returns with plain true.
BcplProgram jump_program(bool plain) {
    BcplProgram p;
    p.procedure(1).call(17).keep(16);
    p.load(1, 16).addr(2, "back").call(150).stop(1);
    p.label("back").imm(1, 77).out(kOut).stop(0);
    p.procedure(150);
    if (!plain) {
        p.load(1, 0).load(2, 4).call(18);
    }
    p.ret();
    return p;
}

// Stores findtask at kOut, what testflags gives after setflags on its own
// port and once more at kOut + 4 and + 8, the Process's stack size read
// through getlong at kOut + 12, and execLib's FindTask at kOut + 16; a
// byte goes through putbyte and getbyte to kOut + 20.
BcplProgram task_program() {
    BcplProgram p;
    p.procedure(1).call(14).keep(16).out(kOut);
    p.load(1, 16).imm(2, 1).call(36);
    p.imm(1, 1).call(37).out(kOut + 4);
    p.imm(1, 1).call(37).out(kOut + 8);
    p.load(2, 16).op({0x0482, 0x0000, pr_MsgPort}).imm(1, pr_StackSize / 4).call(110);
    p.out(kOut + 12);
    p.arg_imm(5, 0).arg_imm(6, 0).imm(1, static_cast<u32>(-static_cast<i32>(132))).call(88);
    p.imm(1, static_cast<u32>(-static_cast<i32>(138))).call(88);
    p.imm(1, static_cast<u32>(-static_cast<i32>(exec_lvo::FindTask))).call(88).out(kOut + 16);
    p.imm(1, 4).call(29).keep(20);
    p.load(1, 20).imm(2, 3).imm(3, 'z').call(16);
    p.load(1, 20).imm(2, 3).call(15).out(kOut + 20);
    return p.stop(0);
}

// Sends RAM: ACTION_DISK_INFO with an InfoData from getvec and stores the
// result at kOut, the block count and the disk state at kOut + 4 and + 8.
BcplProgram packet_program() {
    BcplProgram p;
    p.procedure(1).imm(1, 9).call(29).keep(16);
    p.str(1, "ram").call(102).keep(20);
    p.load(2, 20).imm(3, ACTION_DISK_INFO);
    p.op({0x2369, 0x0010, static_cast<u16>(BcplProgram::kCall + 20)});  // arg1 = the InfoData
    p.imm(1, 0xFFFFFFFF).call(48).out(kOut);
    p.load(2, 16).op({0xE58A}).imm(1, id_NumBlocks / 4).call(110).out(kOut + 4);
    p.load(2, 16).op({0xE58A}).imm(1, id_DiskState / 4).call(110).out(kOut + 8);
    p.bstr("ram", "RAM:");
    return p.stop(0);
}

// Writes "hi" through G73.
BcplProgram writes_program() {
    BcplProgram p;
    p.procedure(1).str(1, "hi").call(73).bstr("hi", "hi");
    return p.stop(0);
}

// Assign's way of adding a name, as AmigaDOS 1.x does it: a node from
// adddevice made a directory of a lock on RAM:, under Forbid.
BcplProgram assign_add_program() {
    BcplProgram p;
    p.procedure(1).imm(1, static_cast<u32>(-132)).call(88);
    p.str(1, "ram").call(108).keep(16);
    p.str(1, "name").call(85).keep(20);
    p.op({0x4A81, 0x660E}).stop(5);  // TST.L D1 ; BNE on
    p.load(2, 20).op({0xE58A}).load(3, 16).op({0xE58B});
    p.op({0x21BC, 0x0000, 0x0001, 0x2804});  // node!1 := DLT_DIRECTORY
    p.op({0x21B0, 0x380C, 0x2808});          // node!2 := lock!3
    p.op({0x21A9, 0x0010, 0x280C});          // node!3 := lock
    p.imm(1, static_cast<u32>(-138)).call(88);
    p.bstr("ram", "RAM:").bstr("name", "BcplT");
    return p.stop(0);
}

// Assign's way of removing a name: with the node at kOut and the link that
// points at it at kOut + 4, unlinks it and frees its lock, name and node.
BcplProgram assign_remove_program() {
    BcplProgram p;
    p.procedure(1).imm(1, static_cast<u32>(-132)).call(88);
    const auto node_in_a3 = [&p] { p.op({0x2679, 0x0000, static_cast<u16>(kOut)}); };
    node_in_a3();
    p.op({0x2879, 0x0000, static_cast<u16>(kOut + 4), 0x2893});  // !link := node!0
    p.op({0x222B, 0x000C}).call(109);                              // freeobj(node!3)
    node_in_a3();
    p.op({0x222B, 0x0028}).call(30);                               // freevec(node!10)
    p.op({0x2239, 0x0000, static_cast<u16>(kOut), 0xE489}).call(30);
    p.imm(1, static_cast<u32>(-138)).call(88);
    return p.stop(0);
}

// Stores what adddevice gives for "RAM" at kOut and result2 at kOut + 4.
BcplProgram taken_name_program() {
    BcplProgram p;
    p.procedure(1).str(1, "name").call(85).out(kOut);
    p.imm(1, 0).call(10).out(kOut + 4).bstr("name", "RAM");
    return p.stop(0);
}

// Opens timer.device with a request from getvec and asks it the time
// through setIO and doIO; stores what openDevice and doIO gave at kOut and
// kOut + 4, the request's command at kOut + 8, and what openDevice gives
// for a device that is not there at kOut + 12.
BcplProgram device_program() {
    BcplProgram p;
    p.procedure(1).imm(1, 9).call(29).keep(16);
    p.load(1, 16).str(2, "timer").imm(3, UNIT_VBLANK).imm(4, 0).call(31).out(kOut);
    p.load(1, 16).imm(2, TR_GETSYSTIME).imm(3, 0).imm(4, 0).arg_imm(5, 0).call(6);
    p.load(1, 16).call(21).out(kOut + 4);
    p.load(2, 16).op({0xE58A}).imm(1, io_Command / 4).call(110).out(kOut + 8);
    p.load(1, 16).call(32);
    p.load(1, 16).str(2, "none").imm(3, 0).imm(4, 0).call(31).out(kOut + 12);
    p.bstr("timer", "timer.device").bstr("none", "nothing.device");
    return p.stop(0);
}

// Sets the clock to day 1000, minute 61, tick 75 and stores what settime
// gave at kOut.
BcplProgram clock_program() {
    BcplProgram p;
    p.procedure(1).imm(1, 2).call(29).keep(16);
    const u32 stamp[] = {1000, 61, 75};
    for (u32 i = 0; i < 3; ++i) {
        p.imm(1, i).load(2, 16).op({0xE58A}).imm(3, stamp[i]);
        p.call(111);
    }
    p.load(1, 16).call(128).out(kOut);
    return p.stop(0);
}

// Writes "hi\n" to Output() and returns 3.
std::vector<u8> hello_command() {
    Asm a;
    a.open_dos().dos(dos_lvo::Output).from_d0(1).address(2, "hi").moveq(3, 3).dos(dos_lvo::Write);
    a.moveq(3, 0).rts().string("hi", "hi\n");
    return hunk_file(a.build());
}

// ReadArgs(kTemplate, kArray, 0) on the command line: stores the result
// at kOut and IoErr at kOut + 4, returns 0.
std::vector<u8> args_command() {
    Asm a;
    a.open_dos().move_l(kTemplate, 1).move_l(kArray, 2).moveq(0, 3).dos(dos_lvo::ReadArgs);
    a.store_d0(kOut).dos(dos_lvo::IoErr).store_d0(kOut + 4).moveq(0, 0).rts();
    return hunk_file(a.build());
}

// Calls Exit(7) from a subroutine, and would return 1.
std::vector<u8> exit_command() {
    Asm a;
    a.open_dos().bsr("sub").moveq(1, 0).rts();
    a.label("sub").moveq(7, 1).dos(dos_lvo::Exit).moveq(2, 0).rts();
    return hunk_file(a.build());
}

// Calls a private dos vector.
std::vector<u8> unknown_command() {
    Asm a;
    a.open_dos().dos(162).moveq(0, 0).rts();
    return hunk_file(a.build());
}

// Stores GetCurrentDir() at kOut, ErrorOutput() at kOut + 4 and Output()
// at kOut + 8, writes "err\n" with PutErrStr and stores what it returned
// at kOut + 12; returns 0.
std::vector<u8> error_stream_command() {
    Asm a;
    a.open_dos();
    a.dos(dos_lvo::GetCurrentDir).store_d0(kOut);
    a.dos(dos_lvo::ErrorOutput).store_d0(kOut + 4);
    a.dos(dos_lvo::Output).store_d0(kOut + 8);
    a.address(1, "err").dos(dos_lvo::PutErrStr).store_d0(kOut + 12);
    a.moveq(0, 0).rts().string("err", "err\n");
    return hunk_file(a.build());
}

// Calls global 7, which nothing gives, as BCPL code calls one.
std::vector<u8> unsupported_global_command() {
    Asm a;
    // MOVEA.L 28(A2),A4 ; MOVEQ #16,D0 ; JSR (A5) ; MOVEQ #0,D0 ; RTS
    a.op({0x286A, 0x001C, 0x7010, 0x4E95, 0x7000, 0x4E75});
    return hunk_file(a.build());
}

// Multiplies and divides through A5's entries and through G3 to G5, and
// stores each result at kOut on; the last divides by zero.
std::vector<u8> arithmetic_command() {
    Asm a;
    u32 at = kOut;
    const auto operands = [&a](i32 x, i32 y) {
        a.move_l(static_cast<u32>(x), 1).move_l(static_cast<u32>(y), 2);
    };
    const auto store = [&a, &at](unsigned dreg) {
        a.op({static_cast<u16>(0x23C0 | dreg), static_cast<u16>(at >> 16), static_cast<u16>(at)});
        at += 4;
    };
    const auto global = [&a, &store](u32 g) {
        a.op({0x286A, static_cast<u16>(4 * g), 0x7020, 0x4E95});
        store(1);
    };
    operands(-6, 7);
    a.op({0x4EAD, 0x0010});  // JSR 16(A5)
    store(1);
    operands(-7, 2);
    a.op({0x4EAD, 0x0012});  // JSR 18(A5)
    store(1);
    store(2);
    operands(5, 6);
    global(3);
    operands(-9, 4);
    global(4);
    operands(-9, 4);
    global(5);
    operands(8, 0);
    global(4);
    a.moveq(0, 0).rts();
    return hunk_file(a.build());
}

// Stores dl_GV, dl_A2 and G0 of the vector at kOut on.
std::vector<u8> globals_pointers_command() {
    Asm a;
    a.open_dos();
    a.op({0x23EE, 0x0026, 0x0000, 0xC800});  // MOVE.L dl_GV(A6),kOut
    a.op({0x23EE, 0x002A, 0x0000, 0xC804});  // MOVE.L dl_A2(A6),kOut+4
    a.op({0x206E, 0x002A});                  // MOVEA.L dl_A2(A6),A0
    a.op({0x23D0, 0x0000, 0xC808});          // MOVE.L (A0),kOut+8
    a.moveq(0, 0).rts();
    return hunk_file(a.build());
}

// Stores A0, D0, 4(A7), A7 and (A7) at kOut, and A1, A2, A5 and A6 at
// kOut + 20 on.
std::vector<u8> entry_command() {
    Asm a;
    static_assert(kOut == 0xC800);
    a.op({0x23C8, 0x0000, 0xC800});          // MOVE.L A0,kOut
    a.store_d0(kOut + 4);                    // D0
    a.op({0x23EF, 0x0004, 0x0000, 0xC808});  // MOVE.L 4(A7),kOut+8
    a.op({0x23CF, 0x0000, 0xC80C});          // MOVE.L A7,kOut+12
    a.op({0x23EF, 0x0000, 0x0000, 0xC810});  // MOVE.L 0(A7),kOut+16
    a.op({0x23C9, 0x0000, 0xC814});          // MOVE.L A1,kOut+20
    a.op({0x23CA, 0x0000, 0xC818});          // MOVE.L A2,kOut+24
    a.op({0x23CD, 0x0000, 0xC81C});          // MOVE.L A5,kOut+28
    a.op({0x23CE, 0x0000, 0xC820});          // MOVE.L A6,kOut+32
    a.moveq(0, 0).rts();
    return hunk_file(a.build());
}

std::vector<u8> longs(std::initializer_list<u32> values) {
    std::vector<u8> out;
    for (u32 v : values) {
        put_be32(out, v);
    }
    return out;
}

// Stores its Task's TC_SPLOWER and TC_SPUPPER, A7, 4(A7) and pr_StackSize at
// kOut + 20 on.
std::vector<u8> stack_span_command() {
    Asm a;
    static_assert(kOut == 0xC800);
    a.op({0x2C78, 0x0004});                  // MOVEA.L 4.W,A6
    a.op({0x93C9});                          // SUBA.L A1,A1
    a.op({0x4EAE, 0xFEDA});                  // JSR FindTask(A6)
    a.op({0x2040});                          // MOVEA.L D0,A0
    a.op({0x23E8, 0x003A, 0x0000, 0xC814});  // MOVE.L TC_SPLOWER(A0),kOut+20
    a.op({0x23E8, 0x003E, 0x0000, 0xC818});  // MOVE.L TC_SPUPPER(A0),kOut+24
    a.op({0x23CF, 0x0000, 0xC81C});          // MOVE.L A7,kOut+28
    a.op({0x23EF, 0x0004, 0x0000, 0xC820});  // MOVE.L 4(A7),kOut+32
    a.op({0x23E8, 0x0084, 0x0000, 0xC824});  // MOVE.L pr_StackSize(A0),kOut+36
    a.moveq(0, 0).rts();
    return hunk_file(a.build());
}

// Switches to its own supervisor stack in a TRAP #0 handler, clears S and
// goes on in user mode with the caller's vector put back.
std::vector<u8> trap_stack_command() {
    Asm a;
    a.op({0x2C78, 0x0004});  // MOVEA.L 4.W,A6
    a.op({0x2F38, 0x0080});  // MOVE.L $80.W,-(SP)
    a.lea(0, "handler");     // LEA handler(PC),A0
    a.op({0x21C8, 0x0080});  // MOVE.L A0,$80.W
    a.op({0x4E40});          // TRAP #0
    a.label("back");
    a.op({0x21DF, 0x0080});  // MOVE.L (SP)+,$80.W
    a.moveq(0, 0).rts();
    a.label("handler");
    a.lea(7, "top");         // LEA top(PC),A7
    a.op({0x46FC, 0x0000});  // MOVE.W #0,SR
    a.bra("back");
    for (u32 i = 0; i < 64; ++i) {
        a.op({0});
    }
    a.label("top");
    return hunk_file(a.build());
}

// Returns to the shell still in supervisor mode, its function returning on
// the user stack the caller came in on.
std::vector<u8> super_return_command() {
    Asm a;
    a.op({0x2C78, 0x0004});  // MOVEA.L 4.W,A6
    a.lea(5, "fn");          // LEA fn(PC),A5
    a.op({0x4EAE, 0xFFE2});  // JSR Supervisor(A6)
    a.label("fn");
    a.op({0x4E68});  // MOVE.L USP,A0
    a.op({0x2E48});  // MOVEA.L A0,SP
    a.moveq(0, 0).rts();
    return hunk_file(a.build());
}

// Puts an Interrupt of its own, with its handler in its code, in the
// blitter's IntVects entry, stores the entry's iv_Node at kOut + 40 and
// returns without putting the old one back.
std::vector<u8> int_vector_command() {
    Asm a;
    static_assert(kOut == 0xC800);
    a.op({0x2C78, 0x0004});                  // MOVEA.L 4.W,A6
    a.lea(1, "node");                        // LEA node(PC),A1
    a.lea(0, "handler");                     // LEA handler(PC),A0
    a.op({0x2348, 0x0012});                  // MOVE.L A0,is_Code(A1)
    a.moveq(6, 0);                           // INTB_BLIT
    a.op({0x4EAE, disp(162)});               // JSR SetIntVector(A6)
    a.op({0x23EE, 0x00A4, 0x0000, 0xC828});  // MOVE.L IntVects[6].iv_Node(A6),kOut+40
    a.moveq(0, 0).rts();
    a.label("handler").rts();
    a.label("node").op({0, 0, 0, 0, 0x0200, 0, 0, 0, 0, 0, 0});  // struct Interrupt
    return hunk_file(a.build());
}

// Lowers its stack pointer over a 64-byte live frame of pattern, then runs
// C:Hello through RunCommand; the frame address goes to kOut + 8 and the
// result to kOut + 4.
std::vector<u8> run_stack_command() {
    Asm a;
    a.open_dos();
    a.op({0x4FEF, 0xFFC0});  // LEA -64(A7),A7
    a.op({0x23CF, static_cast<u16>((kOut + 8) >> 16), static_cast<u16>(kOut + 8)});  // A7
    a.op({0x41EF, 0x0000});  // LEA (A7),A0
    for (u32 i = 0; i < 16; ++i) {
        const u32 v = 0xC0DE0000u | i;
        a.op({0x20FC, static_cast<u16>(v >> 16), static_cast<u16>(v)});  // MOVE.L #v,(A0)+
    }
    a.address(1, "hello").dos(dos_lvo::LoadSeg).from_d0(1);
    a.address(2, "args").moveq(0, 3).dos(dos_lvo::RunCommand);
    a.store_d0(kOut + 4);
    a.op({0x4FEF, 0x0040});  // LEA 64(A7),A7
    a.moveq(0, 0).rts().string("hello", "C:Hello").string("args", "");
    return hunk_file(a.build());
}

// Runs itself through RunCommand until exec refuses to nest any deeper.
std::vector<u8> nest_command() {
    Asm a;
    a.open_dos();
    a.address(1, "nest").dos(dos_lvo::LoadSeg).from_d0(1);
    a.address(2, "args").moveq(0, 3).dos(dos_lvo::RunCommand);
    a.rts().string("nest", "C:Nest").string("args", "");
    return hunk_file(a.build());
}

// Returns FPCR and 7, which it makes with the floating-point unit.
std::vector<u8> float_command() {
    Asm a;
    // fmove.l fpcr,d1 ; fmove.w #7,fp0 ; fmove.l fp0,d0 ; add.l d1,d0 ; rts
    a.op({0xF201, 0xB000, 0xF23C, 0x5000, 0x0007, 0xF200, 0x6000, 0xD081, 0x4E75});
    return hunk_file(a.build());
}

// Stores FPCR and FP2, as a single, as it found them, and leaves behind
// another FPCR and the exception of a division by zero.
std::vector<u8> float_trap_command() {
    static_assert(kOut == 0xC800);
    Asm a;
    // fmove.l fpcr,kOut+8 ; fmove.s fp2,kOut+12 ; fmove.l #$400,fpcr
    // fmove.w #7,fp2 ; fdiv.w #0,fp2 ; moveq #0,d0 ; rts
    a.op({0xF239, 0xB000, 0x0000, 0xC808, 0xF239, 0x6500, 0x0000, 0xC80C, 0xF23C, 0x9000,
          0x0000, 0x0400, 0xF23C, 0x5100, 0x0007, 0xF23C, 0x5120, 0x0000, 0x7000, 0x4E75});
    return hunk_file(a.build());
}

// Runs C:FloatTrap through RunCommand with an FPCR and FP2 of its own, and
// stores both as they are after it.
std::vector<u8> float_caller_command() {
    static_assert(kOut == 0xC800);
    Asm a;
    a.open_dos();
    // fmove.l #$10,fpcr ; fmove.w #100,fp2
    a.op({0xF23C, 0x9000, 0x0000, 0x0010, 0xF23C, 0x5100, 0x0064});
    a.address(1, "trap").dos(dos_lvo::LoadSeg).from_d0(1);
    a.address(2, "args").moveq(0, 3).dos(dos_lvo::RunCommand);
    // fmove.l fpcr,kOut ; fmove.l fp2,kOut+4
    a.op({0xF239, 0xB000, 0x0000, 0xC800, 0xF239, 0x6100, 0x0000, 0xC804});
    a.moveq(0, 0).rts().string("trap", "C:FloatTrap").string("args", "");
    return hunk_file(a.build());
}

// Opens a console handle and starts a child on it with the close flag set,
// so the handle belongs to the child from then on.
std::vector<u8> spawn_with_own_handle_command() {
    const u32 tags = kData + 0x700;
    Asm a;
    a.open_dos();
    a.address(1, "star").move_l(MODE_OLDFILE, 2).dos(dos_lvo::Open);  // D0 = handle
    a.store_d0(kOut);
    a.store_d0(tags + 20);  // NP_Output's data
    a.address(1, "hello").dos(dos_lvo::LoadSeg);  // D0 = seglist
    a.store_d0(kOut + 4);
    a.store_d0(tags + 4);  // NP_Seglist's data
    a.store_imm(NP_Seglist, tags);
    a.store_imm(NP_FreeSeglist, tags + 8);
    a.store_imm(DOSTRUE, tags + 12);
    a.store_imm(NP_Output, tags + 16);
    a.store_imm(NP_CloseOutput, tags + 24);
    a.store_imm(DOSTRUE, tags + 28);
    a.store_imm(TAG_DONE, tags + 32);
    a.store_imm(0, tags + 36);
    a.move_l(tags, 1).dos(dos_lvo::CreateNewProc);
    a.store_d0(kOut + 8);
    a.moveq(0, 0).rts().string("star", "*").string("hello", "C:Hello");
    return hunk_file(a.build());
}

// Starts a child process on code of its own (NP_Entry) and, with keep set,
// clears its own cli_Module as a program that detaches does, keeping its
// code for the child: the shell then unloads nothing and the child
// outlives it.
std::vector<u8> spawn_child_command(bool keep) {
    const u32 tags = kData + 0x700;
    Asm a;
    a.open_dos();
    a.address(0, "child");
    a.store_d0(tags + 4);
    a.store_imm(NP_Entry, tags);
    a.store_imm(TAG_DONE, tags + 8);
    a.store_imm(0, tags + 12);
    a.move_l(tags, 1).dos(dos_lvo::CreateNewProc);
    a.store_d0(kOut);
    if (keep) {
        a.dos(dos_lvo::Cli);
        a.op({0x2040, 0x42A8, 0x003C});  // MOVEA.L D0,A0 ; CLR.L 60(A0)
    }
    a.moveq(0, 0).rts();
    a.label("child").moveq(0, 0).rts();
    return hunk_file(a.build());
}

// Locks PROGDIR: and SYS:C, storing whether they are the same at kOut and
// the two locks after it.
std::vector<u8> progdir_command() {
    Asm a;
    a.open_dos();
    a.address(1, "prog").move_l(SHARED_LOCK, 2).dos(dos_lvo::Lock);
    a.from_d0(3);  // D3 keeps the PROGDIR: lock across the next call
    a.address(1, "c").move_l(SHARED_LOCK, 2).dos(dos_lvo::Lock);
    a.from_d0(2);
    a.op({0x2203});  // MOVE.L D3,D1
    a.dos(dos_lvo::SameLock);
    a.store_d0(kOut);
    a.op({0x23C3, static_cast<u16>((kOut + 4) >> 16), static_cast<u16>(kOut + 4)});  // MOVE.L D3,kOut+4
    a.op({0x23C2, static_cast<u16>((kOut + 8) >> 16), static_cast<u16>(kOut + 8)});  // MOVE.L D2,kOut+8
    a.moveq(0, 0).rts().string("prog", "PROGDIR:").string("c", "SYS:C");
    return hunk_file(a.build());
}

std::vector<AdfFile> standard_files() {
    return {
        {"C/Echo", echo_bytes()},
        {"C/Hello", hello_command()},
        {"C/Args", args_command()},
        {"C/Exit", exit_command()},
        {"C/Unknown", unknown_command()},
        {"C/Entry", entry_command()},
        {"C/Empty", {}},
        {"LIBS/x", text("not a hunk file at all")},
        {"LIBS/x.library", text("not a hunk file at all")},
        {"S/Startup-Sequence", text("echo hello\n")},
        {"Devs/Sub/Deep", text("deep")},
    };
}

// The Jit, exec and dos over 16 MiB of guest memory, the log and the
// console captured.
class Rig : public GuestRig {
public:
    explicit Rig(const std::vector<AdfFile>& files = standard_files(), bool ffs = false)
        : Rig(build_adf("HombreTest", ffs, files)) {}

    // The first image in DF0:, the second in drive second_drive.
    Rig(std::vector<u8> image, std::vector<u8> second, u32 second_drive)
        : Rig(std::move(image), kTestGuestBytes, std::move(second), second_drive) {}

    // A free_end below the chip memory's end leaves no fast memory.
    explicit Rig(std::vector<u8> image, u32 free_end = kTestGuestBytes,
                 std::vector<u8> second = {}, u32 second_drive = 1)
        : GuestRig(g_jit, g_exec),
          image_(std::move(image)),
          second_image_(std::move(second)) {
        start(free_end);
        CHECK(adf_mount(image_.data(), image_.size(), volume) == FsError::Ok);
        if (second_image_.empty()) {
            CHECK(g_dos.init(m, g_exec, volume, console, &g_console));
        } else {
            CHECK(adf_mount(second_image_.data(), second_image_.size(), second_volume) ==
                  FsError::Ok);
            Drives drives;
            drives.volume[0] = &volume;
            drives.volume[second_drive] = &second_volume;
            CHECK(g_dos.init(m, g_exec, drives, console, &g_console));
        }
        m.cpu.a[7] = kStack;
    }

    // Dos over drives the test mounted itself, which must stay mounted;
    // booted tells whether dos found a volume to boot from.
    explicit Rig(const Drives& drives) : GuestRig(g_jit, g_exec) {
        start(kTestGuestBytes);
        booted = g_dos.init(m, g_exec, drives, console, &g_console);
        m.cpu.a[7] = kStack;
    }

    ~Rig() { g_dos.set_high_store(nullptr); }

    AdfVolume volume{};
    AdfVolume second_volume{};
    bool booted = false;

    u32 base() const { return g_dos.dos_base(); }
    u32 proc() const { return g_dos.process(); }

    std::string read_bstr(u32 bptr) const {
        const u32 at = bptr << 2;
        std::string s;
        for (u32 i = 0; i < get8(at); ++i) {
            s += static_cast<char>(get8(at + 1 + i));
        }
        return s;
    }

    std::vector<u8> bytes(u32 at, u32 count) const {
        return std::vector<u8>(guest_ + at, guest_ + at + count);
    }

    // JSR -lvo(A6) with A6 = DOSBase, from hand-written 68000 code.
    ExitReason dos(u32 lvo) { return call_vec(base(), lvo); }

    ExitReason exec(u32 lvo) { return call_vec(g_exec.exec_base(), lvo); }

    // D1..D7 set, the vector called, D0 returned; the run must halt.
    u32 call(u32 lvo, u32 d1 = 0, u32 d2 = 0, u32 d3 = 0, u32 d4 = 0, u32 d5 = 0, u32 d6 = 0,
             u32 d7 = 0) {
        m.cpu.d[1] = d1;
        m.cpu.d[2] = d2;
        m.cpu.d[3] = d3;
        m.cpu.d[4] = d4;
        m.cpu.d[5] = d5;
        m.cpu.d[6] = d6;
        m.cpu.d[7] = d7;
        CHECK_EQ(dos(lvo), ExitReason::Halt);
        return m.cpu.d[0];
    }

    u32 io_err() { return call(dos_lvo::IoErr); }

    void set_io_err(u32 code) { call(dos_lvo::SetIoErr, code); }

    // The free chunks of exec's memory header as (address, bytes).
    std::vector<std::pair<u32, u32>> chunks() const {
        const u32 header = get32(g_exec.exec_base() + MemList + LH_HEAD);
        std::vector<std::pair<u32, u32>> out;
        for (u32 c = get32(header + MH_FIRST); c != 0 && out.size() < 1000; c = get32(c)) {
            out.emplace_back(c, get32(c + MC_BYTES));
        }
        return out;
    }

private:
    ExitReason call_vec(u32 lib, u32 lvo) {
        m.cpu.a[7] = kStack;
        return call_to_halt(kCall, lib, lvo);
    }

    void start(u32 free_end) {
        g_console.clear();
        CHECK(g_exec.init(m, kFreeStart, std::min(kTestChipEnd, free_end), free_end));
        CHECK(g_timer.init(m, g_exec));
    }

    std::vector<u8> image_;
    std::vector<u8> second_image_;
};

i32 as_signed(u32 v) {
    return static_cast<i32>(v);
}

// Where the FileHandle a BPTR names sits, as BADDR gives it: the generation
// in the top two bits goes with the shift.
u32 handle_at(u32 bptr) { return bptr << 2; }

// --- layout -------------------------------------------------------------

void layout_matches_the_ndk() {
    CHECK_EQ(dos_lvo::Open, 30u);
    CHECK_EQ(dos_lvo::Close, 36u);
    CHECK_EQ(dos_lvo::Read, 42u);
    CHECK_EQ(dos_lvo::Write, 48u);
    CHECK_EQ(dos_lvo::Input, 54u);
    CHECK_EQ(dos_lvo::Output, 60u);
    CHECK_EQ(dos_lvo::Seek, 66u);
    CHECK_EQ(dos_lvo::DeleteFile, 72u);
    CHECK_EQ(dos_lvo::Rename, 78u);
    CHECK_EQ(dos_lvo::Lock, 84u);
    CHECK_EQ(dos_lvo::UnLock, 90u);
    CHECK_EQ(dos_lvo::DupLock, 96u);
    CHECK_EQ(dos_lvo::Examine, 102u);
    CHECK_EQ(dos_lvo::ExNext, 108u);
    CHECK_EQ(dos_lvo::Info, 114u);
    CHECK_EQ(dos_lvo::CreateDir, 120u);
    CHECK_EQ(dos_lvo::CurrentDir, 126u);
    CHECK_EQ(dos_lvo::IoErr, 132u);
    CHECK_EQ(dos_lvo::CreateProc, 138u);
    CHECK_EQ(dos_lvo::Exit, 144u);
    CHECK_EQ(dos_lvo::LoadSeg, 150u);
    CHECK_EQ(dos_lvo::UnLoadSeg, 156u);
    CHECK_EQ(dos_lvo::SetComment, 180u);
    CHECK_EQ(dos_lvo::SetProtection, 186u);
    CHECK_EQ(dos_lvo::DateStamp, 192u);
    CHECK_EQ(dos_lvo::Delay, 198u);
    CHECK_EQ(dos_lvo::WaitForChar, 204u);
    CHECK_EQ(dos_lvo::ParentDir, 210u);
    CHECK_EQ(dos_lvo::IsInteractive, 216u);
    CHECK_EQ(dos_lvo::Execute, 222u);
    CHECK_EQ(dos_lvo::AllocDosObject, 228u);
    CHECK_EQ(dos_lvo::FreeDosObject, 234u);
    CHECK_EQ(dos_lvo::DoPkt, 240u);
    CHECK_EQ(dos_lvo::ReplyPkt, 258u);
    CHECK_EQ(dos_lvo::AbortPkt, 264u);
    CHECK_EQ(dos_lvo::LockRecord, 270u);
    CHECK_EQ(dos_lvo::LockRecords, 276u);
    CHECK_EQ(dos_lvo::UnLockRecord, 282u);
    CHECK_EQ(dos_lvo::UnLockRecords, 288u);
    CHECK_EQ(dos_lvo::Relabel, 720u);
    CHECK_EQ(dos_lvo::Format, 714u);
    CHECK_EQ(dos_lvo::Inhibit, 726u);
    CHECK_EQ(dos_lvo::SelectInput, 294u);
    CHECK_EQ(dos_lvo::SelectOutput, 300u);
    CHECK_EQ(dos_lvo::FGetC, 306u);
    CHECK_EQ(dos_lvo::FPutC, 312u);
    CHECK_EQ(dos_lvo::UnGetC, 318u);
    CHECK_EQ(dos_lvo::FRead, 324u);
    CHECK_EQ(dos_lvo::FWrite, 330u);
    CHECK_EQ(dos_lvo::FGets, 336u);
    CHECK_EQ(dos_lvo::FPuts, 342u);
    CHECK_EQ(dos_lvo::VFWritef, 348u);
    CHECK_EQ(dos_lvo::VFPrintf, 354u);
    CHECK_EQ(dos_lvo::Flush, 360u);
    CHECK_EQ(dos_lvo::SetVBuf, 366u);
    CHECK_EQ(dos_lvo::DupLockFromFH, 372u);
    CHECK_EQ(dos_lvo::OpenFromLock, 378u);
    CHECK_EQ(dos_lvo::ParentOfFH, 384u);
    CHECK_EQ(dos_lvo::ExamineFH, 390u);
    CHECK_EQ(dos_lvo::SetFileDate, 396u);
    CHECK_EQ(dos_lvo::NameFromLock, 402u);
    CHECK_EQ(dos_lvo::NameFromFH, 408u);
    CHECK_EQ(dos_lvo::SplitName, 414u);
    CHECK_EQ(dos_lvo::SameLock, 420u);
    CHECK_EQ(dos_lvo::SetMode, 426u);
    CHECK_EQ(dos_lvo::ExAll, 432u);
    CHECK_EQ(dos_lvo::ChangeMode, 450u);
    CHECK_EQ(dos_lvo::SetFileSize, 456u);
    CHECK_EQ(dos_lvo::SetIoErr, 462u);
    CHECK_EQ(dos_lvo::Fault, 468u);
    CHECK_EQ(dos_lvo::PrintFault, 474u);
    CHECK_EQ(dos_lvo::ErrorReport, 480u);
    CHECK_EQ(dos_lvo::Cli, 492u);
    CHECK_EQ(dos_lvo::CreateNewProc, 498u);
    CHECK_EQ(dos_lvo::RunCommand, 504u);
    CHECK_EQ(dos_lvo::GetConsoleTask, 510u);
    CHECK_EQ(dos_lvo::SetConsoleTask, 516u);
    CHECK_EQ(dos_lvo::GetFileSysTask, 522u);
    CHECK_EQ(dos_lvo::SetFileSysTask, 528u);
    CHECK_EQ(dos_lvo::GetArgStr, 534u);
    CHECK_EQ(dos_lvo::SetArgStr, 540u);
    CHECK_EQ(dos_lvo::FindCliProc, 546u);
    CHECK_EQ(dos_lvo::MaxCli, 552u);
    CHECK_EQ(dos_lvo::SetCurrentDirName, 558u);
    CHECK_EQ(dos_lvo::GetCurrentDirName, 564u);
    CHECK_EQ(dos_lvo::SetProgramName, 570u);
    CHECK_EQ(dos_lvo::GetProgramName, 576u);
    CHECK_EQ(dos_lvo::SetPrompt, 582u);
    CHECK_EQ(dos_lvo::GetPrompt, 588u);
    CHECK_EQ(dos_lvo::SystemTagList, 606u);
    CHECK_EQ(dos_lvo::AssignLock, 612u);
    CHECK_EQ(dos_lvo::AssignLate, 618u);
    CHECK_EQ(dos_lvo::AssignPath, 624u);
    CHECK_EQ(dos_lvo::AssignAdd, 630u);
    CHECK_EQ(dos_lvo::RemAssignList, 636u);
    CHECK_EQ(dos_lvo::DeviceProc, 174u);
    CHECK_EQ(dos_lvo::GetDeviceProc, 642u);
    CHECK_EQ(dos_lvo::FreeDeviceProc, 648u);
    CHECK_EQ(dos_lvo::LockDosList, 654u);
    CHECK_EQ(dos_lvo::UnLockDosList, 660u);
    CHECK_EQ(dos_lvo::AttemptLockDosList, 666u);
    CHECK_EQ(dos_lvo::RemDosEntry, 672u);
    CHECK_EQ(dos_lvo::AddDosEntry, 678u);
    CHECK_EQ(dos_lvo::FindDosEntry, 684u);
    CHECK_EQ(dos_lvo::MakeDosEntry, 696u);
    CHECK_EQ(dos_lvo::FreeDosEntry, 702u);
    CHECK_EQ(dos_lvo::AddBuffers, 732u);
    CHECK_EQ(dos_lvo::NextDosEntry, 690u);
    CHECK_EQ(dos_lvo::IsFileSystem, 708u);
    CHECK_EQ(dos_lvo::CompareDates, 738u);
    CHECK_EQ(dos_lvo::DateToStr, 744u);
    CHECK_EQ(dos_lvo::StrToDate, 750u);
    CHECK_EQ(dos_lvo::NewLoadSeg, 768u);
    CHECK_EQ(dos_lvo::FindSegment, 780u);
    CHECK_EQ(dos_lvo::CheckSignal, 792u);
    CHECK_EQ(dos_lvo::ReadArgs, 798u);
    CHECK_EQ(dos_lvo::FindArg, 804u);
    CHECK_EQ(dos_lvo::ReadItem, 810u);
    CHECK_EQ(dos_lvo::StrToLong, 816u);
    CHECK_EQ(dos_lvo::MatchFirst, 822u);
    CHECK_EQ(dos_lvo::MatchNext, 828u);
    CHECK_EQ(dos_lvo::MatchEnd, 834u);
    CHECK_EQ(dos_lvo::ParsePattern, 840u);
    CHECK_EQ(dos_lvo::MatchPattern, 846u);
    CHECK_EQ(dos_lvo::FreeArgs, 858u);
    CHECK_EQ(dos_lvo::FilePart, 870u);
    CHECK_EQ(dos_lvo::PathPart, 876u);
    CHECK_EQ(dos_lvo::AddPart, 882u);
    CHECK_EQ(dos_lvo::SetVar, 900u);
    CHECK_EQ(dos_lvo::GetVar, 906u);
    CHECK_EQ(dos_lvo::DeleteVar, 912u);
    CHECK_EQ(dos_lvo::FindVar, 918u);
    CHECK_EQ(dos_lvo::WriteChars, 942u);
    CHECK_EQ(dos_lvo::PutStr, 948u);
    CHECK_EQ(dos_lvo::VPrintf, 954u);
    CHECK_EQ(dos_lvo::ParsePatternNoCase, 966u);
    CHECK_EQ(dos_lvo::MatchPatternNoCase, 972u);
    CHECK_EQ(dos_lvo::SameDevice, 984u);
    CHECK_EQ(dos_lvo::ExAllEnd, 990u);
    CHECK_EQ(dos_lvo::SetOwner, 996u);
    CHECK_EQ(dos_lvo::GetCurrentDir, 1026u);
    CHECK_EQ(dos_lvo::PutErrStr, 1128u);
    CHECK_EQ(dos_lvo::ErrorOutput, 1134u);
    CHECK_EQ(dos_lvo::ScanStackToken, 1158u);

    // Task, MsgPort, MinList, SignalSemaphore, DateStamp.
    CHECK_EQ(TC_STATE, 15u);
    CHECK_EQ(TC_SPREG, 54u);
    CHECK_EQ(TC_SPLOWER, 58u);
    CHECK_EQ(TC_SPUPPER, 62u);
    CHECK_EQ(TC_MEMENTRY, 74u);
    CHECK_EQ(MP_FLAGS, LN_SIZE);
    CHECK_EQ(MP_SIGBIT, MP_FLAGS + 1);
    CHECK_EQ(MP_SIGTASK, MP_SIGBIT + 1);
    CHECK_EQ(MP_MSGLIST, MP_SIGTASK + 4);
    CHECK_EQ(MP_SIZE, MP_MSGLIST + LH_SIZE);
    CHECK_EQ(MLH_SIZE, 12u);
    CHECK_EQ(SS_NESTCOUNT, LN_SIZE);
    CHECK_EQ(SS_WAITQUEUE, SS_NESTCOUNT + 2);
    CHECK_EQ(SS_MULTIPLELINK, SS_WAITQUEUE + MLH_SIZE);
    CHECK_EQ(SS_OWNER, SS_MULTIPLELINK + 8 + 4);  // a MinNode and a Task pointer
    CHECK_EQ(SS_QUEUECOUNT, SS_OWNER + 4);
    CHECK_EQ(SS_SIZE, SS_QUEUECOUNT + 2);
    CHECK_EQ(ds_SIZEOF, 12u);

    // Process: a Task, a MsgPort, a WORD, then longwords to the end.
    CHECK_EQ(pr_MsgPort, TC_SIZE);
    CHECK_EQ(pr_Pad, pr_MsgPort + MP_SIZE);
    const u32 longs[] = {pr_SegList,     pr_StackSize,      pr_GlobVec,   pr_TaskNum,
                         pr_StackBase,   pr_Result2,        pr_CurrentDir, pr_CIS,
                         pr_COS,         pr_ConsoleTask,    pr_FileSystemTask, pr_CLI,
                         pr_ReturnAddr,  pr_PktWait,        pr_WindowPtr, pr_HomeDir,
                         pr_Flags,       pr_ExitCode,       pr_ExitData,  pr_Arguments};
    u32 at = pr_Pad + 2;
    for (u32 field : longs) {
        CHECK_EQ(field, at);
        at += 4;
    }
    CHECK_EQ(pr_LocalVars, at);
    CHECK_EQ(pr_ShellPrivate, at + MLH_SIZE);
    CHECK_EQ(pr_CES, at + MLH_SIZE + 4);
    CHECK_EQ(pr_SIZEOF, at + MLH_SIZE + 8);
    // The well-known absolute offsets.
    CHECK_EQ(pr_Result2, 0x94u);
    CHECK_EQ(pr_CIS, 0x9Cu);
    CHECK_EQ(pr_COS, 0xA0u);
    CHECK_EQ(pr_CLI, 0xACu);
    CHECK_EQ(pr_WindowPtr, 0xB8u);
    CHECK_EQ(pr_SIZEOF, 228u);

    // CommandLineInterface, FileHandle, FileLock: all longwords.
    const u32 cli[] = {cli_Result2,       cli_SetName,      cli_CommandDir,   cli_ReturnCode,
                       cli_CommandName,   cli_FailLevel,    cli_Prompt,       cli_StandardInput,
                       cli_CurrentInput,  cli_CommandFile,  cli_Interactive,  cli_Background,
                       cli_CurrentOutput, cli_DefaultStack, cli_StandardOutput, cli_Module};
    for (u32 i = 0; i < 16; ++i) {
        CHECK_EQ(cli[i], i * 4);
    }
    CHECK_EQ(cli_SIZEOF, 64u);
    const u32 fh[] = {fh_Link, fh_Interactive, fh_Type,  fh_Buf,  fh_Pos, fh_End,
                      fh_Funcs, fh_Func2,      fh_Func3, fh_Args, fh_Arg2};
    for (u32 i = 0; i < 11; ++i) {
        CHECK_EQ(fh[i], i * 4);
    }
    CHECK_EQ(fh_SIZEOF, 44u);
    const u32 fl[] = {fl_Link, fl_Key, fl_Access, fl_Task, fl_Volume};
    for (u32 i = 0; i < 5; ++i) {
        CHECK_EQ(fl[i], i * 4);
    }
    CHECK_EQ(fl_SIZEOF, 20u);
    // LocalVar: a Node, a UWORD, a pointer and a length.
    CHECK_EQ(lv_Node, 0u);
    CHECK_EQ(lv_Flags, LN_SIZE);
    CHECK_EQ(lv_Value, LN_SIZE + 2);
    CHECK_EQ(lv_Len, LN_SIZE + 6);
    CHECK_EQ(LocalVar_SIZEOF, LN_SIZE + 10);
    CHECK_EQ(GVF_GLOBAL_ONLY, 1u << 8);
    CHECK_EQ(GVF_LOCAL_ONLY, 1u << 9);
    CHECK_EQ(GVF_BINARY_VAR, 1u << 10);
    CHECK_EQ(GVF_DONT_NULL_TERM, 1u << 11);
    CHECK_EQ(GVF_SAVE_VAR, 1u << 12);

    // DosLibrary: a Library, then longwords.
    const u32 dl[] = {dl_Root,   dl_GV,      dl_A2,          dl_A5,           dl_A6,
                      dl_Errors, dl_TimeReq, dl_UtilityBase, dl_IntuitionBase, dl_SIZEOF};
    for (u32 i = 0; i < 10; ++i) {
        CHECK_EQ(dl[i], LIB_SIZE + i * 4);
    }

    // RootNode and DosInfo.
    CHECK_EQ(rn_TaskArray, 0u);
    CHECK_EQ(rn_ConsoleSegment, 4u);
    CHECK_EQ(rn_Time, 8u);
    CHECK_EQ(rn_RestartSeg, rn_Time + ds_SIZEOF);
    CHECK_EQ(rn_Info, rn_RestartSeg + 4);
    CHECK_EQ(rn_FileHandlerSegment, rn_Info + 4);
    CHECK_EQ(rn_CliList, rn_FileHandlerSegment + 4);
    CHECK_EQ(rn_BootProc, rn_CliList + MLH_SIZE);
    CHECK_EQ(rn_ShellSegment, rn_BootProc + 4);
    CHECK_EQ(rn_Flags, rn_ShellSegment + 4);
    CHECK_EQ(rn_SIZEOF, rn_Flags + 4);
    CHECK_EQ(di_McName, 0u);
    CHECK_EQ(di_DevInfo, 4u);
    CHECK_EQ(di_Devices, 8u);
    CHECK_EQ(di_Handlers, 12u);
    CHECK_EQ(di_NetHand, 16u);
    CHECK_EQ(di_DevLock, 20u);
    CHECK_EQ(di_EntryLock, di_DevLock + SS_SIZE);
    CHECK_EQ(di_DeleteLock, di_EntryLock + SS_SIZE);
    CHECK_EQ(di_SIZEOF, di_DeleteLock + SS_SIZE);

    // DosList for a volume: the handler union is six longwords.
    CHECK_EQ(dol_Next, 0u);
    CHECK_EQ(dol_Type, 4u);
    CHECK_EQ(dol_Task, 8u);
    CHECK_EQ(dol_Lock, 12u);
    CHECK_EQ(dol_VolumeDate, 16u);
    CHECK_EQ(dol_LockList, dol_VolumeDate + ds_SIZEOF);
    CHECK_EQ(dol_DiskType, dol_LockList + 4);
    CHECK_EQ(dol_AssignName, 16u);
    CHECK_EQ(dol_List, 20u);
    CHECK_EQ(dol_Name, dol_VolumeDate + 6 * 4);
    CHECK_EQ(DosList_SIZEOF, dol_Name + 4);
    CHECK_EQ(al_Next, 0u);
    CHECK_EQ(al_Lock, 4u);
    CHECK_EQ(AssignList_SIZEOF, 8u);
    CHECK_EQ(dvp_Port, 0u);
    CHECK_EQ(dvp_Lock, 4u);
    CHECK_EQ(dvp_Flags, 8u);
    CHECK_EQ(dvp_DevNode, 12u);
    CHECK_EQ(DevProc_SIZEOF, 16u);
    CHECK_EQ(DVPF_UNLOCK, 1u);
    CHECK_EQ(DVPF_ASSIGN, 2u);
    CHECK_EQ(LDF_READ, 1u);
    CHECK_EQ(LDF_WRITE, 2u);
    CHECK_EQ(LDF_DEVICES, 4u);
    CHECK_EQ(LDF_VOLUMES, 8u);
    CHECK_EQ(LDF_ASSIGNS, 16u);
    CHECK_EQ(LDF_ENTRY, 32u);
    CHECK_EQ(LDF_DELETE, 64u);
    CHECK_EQ(LDF_ALL, 28u);
    CHECK_EQ(DLT_DEVICE, 0u);
    CHECK_EQ(DLT_DIRECTORY, 1u);
    CHECK_EQ(DLT_VOLUME, 2u);
    CHECK_EQ(DLT_LATE, 3u);
    CHECK_EQ(DLT_NONBINDING, 4u);

    // FileInfoBlock and InfoData.
    CHECK_EQ(fib_DiskKey, 0u);
    CHECK_EQ(fib_DirEntryType, 4u);
    CHECK_EQ(fib_FileName, 8u);
    CHECK_EQ(fib_Protection, fib_FileName + 108);
    CHECK_EQ(fib_EntryType, fib_Protection + 4);
    CHECK_EQ(fib_Size, fib_EntryType + 4);
    CHECK_EQ(fib_NumBlocks, fib_Size + 4);
    CHECK_EQ(fib_DateStamp, fib_NumBlocks + 4);
    CHECK_EQ(fib_Comment, fib_DateStamp + ds_SIZEOF);
    CHECK_EQ(fib_OwnerUID, fib_Comment + 80);
    CHECK_EQ(fib_OwnerGID, fib_OwnerUID + 2);
    CHECK_EQ(fib_Reserved, fib_OwnerGID + 2);
    CHECK_EQ(fib_SIZEOF, fib_Reserved + 32);
    CHECK_EQ(fib_SIZEOF, 260u);
    const u32 id[] = {id_NumSoftErrors, id_UnitNumber, id_DiskState,  id_NumBlocks, id_NumBlocksUsed,
                      id_BytesPerBlock, id_DiskType,   id_VolumeNode, id_InUse,     id_SIZEOF};
    for (u32 i = 0; i < 10; ++i) {
        CHECK_EQ(id[i], i * 4);
    }

    // CSource and RDArgs.
    CHECK_EQ(CS_Buffer, 0u);
    CHECK_EQ(CS_Length, 4u);
    CHECK_EQ(CS_CurChr, 8u);
    CHECK_EQ(RDA_Source, 0u);
    CHECK_EQ(RDA_DAList, 12u);
    CHECK_EQ(RDA_Buffer, 16u);
    CHECK_EQ(RDA_BufSiz, 20u);
    CHECK_EQ(RDA_ExtHelp, 24u);
    CHECK_EQ(RDA_Flags, 28u);
    CHECK_EQ(RDA_SIZEOF, 32u);

    // Values.
    CHECK_EQ(MODE_OLDFILE, 1005u);
    CHECK_EQ(MODE_NEWFILE, 1006u);
    CHECK_EQ(MODE_READWRITE, 1004u);
    CHECK_EQ(as_signed(OFFSET_BEGINNING), -1);
    CHECK_EQ(OFFSET_CURRENT, 0u);
    CHECK_EQ(OFFSET_END, 1u);
    CHECK_EQ(as_signed(SHARED_LOCK), -2);
    CHECK_EQ(as_signed(EXCLUSIVE_LOCK), -1);
    CHECK_EQ(as_signed(ST_FILE), -3);
    CHECK_EQ(ST_ROOT, 1u);
    CHECK_EQ(ST_USERDIR, 2u);
    CHECK_EQ(DLT_VOLUME, 2u);
    CHECK_EQ(ID_WRITE_PROTECTED, 80u);
    CHECK_EQ(NT_PROCESS, 13u);
    CHECK_EQ(ERROR_NO_FREE_STORE, 103u);
    CHECK_EQ(ERROR_BAD_TEMPLATE, 114u);
    CHECK_EQ(ERROR_BAD_NUMBER, 115u);
    CHECK_EQ(ERROR_REQUIRED_ARG_MISSING, 116u);
    CHECK_EQ(ERROR_KEY_NEEDS_ARG, 117u);
    CHECK_EQ(ERROR_TOO_MANY_ARGS, 118u);
    CHECK_EQ(ERROR_LINE_TOO_LONG, 120u);
    CHECK_EQ(ERROR_FILE_NOT_OBJECT, 121u);
    CHECK_EQ(ERROR_OBJECT_NOT_FOUND, 205u);
    CHECK_EQ(ERROR_ACTION_NOT_KNOWN, 209u);
    CHECK_EQ(ERROR_INVALID_COMPONENT_NAME, 210u);
    CHECK_EQ(ERROR_INVALID_LOCK, 211u);
    CHECK_EQ(ERROR_OBJECT_WRONG_TYPE, 212u);
    CHECK_EQ(ERROR_DISK_WRITE_PROTECTED, 214u);
    CHECK_EQ(ERROR_DEVICE_NOT_MOUNTED, 218u);
    CHECK_EQ(ERROR_SEEK_ERROR, 219u);
    CHECK_EQ(ERROR_NOT_A_DOS_DISK, 225u);
    CHECK_EQ(ERROR_NO_MORE_ENTRIES, 232u);
    CHECK_EQ(ERROR_BAD_HUNK, 235u);
    CHECK_EQ(LOCK_SAME, 0u);
    CHECK_EQ(LOCK_SAME_VOLUME, 1u);
    CHECK_EQ(as_signed(LOCK_DIFFERENT), -1);
    CHECK_EQ(as_signed(ITEM_EQUAL), -2);
    CHECK_EQ(as_signed(ITEM_ERROR), -1);
    CHECK_EQ(ITEM_NOTHING, 0u);
    CHECK_EQ(ITEM_UNQUOTED, 1u);
    CHECK_EQ(ITEM_QUOTED, 2u);
    CHECK_EQ(DOS_FILEHANDLE, 0u);
    CHECK_EQ(DOS_EXALLCONTROL, 1u);
    CHECK_EQ(DOS_FIB, 2u);
    CHECK_EQ(DOS_STDPKT, 3u);
    CHECK_EQ(DOS_CLI, 4u);
    CHECK_EQ(DOS_RDARGS, 5u);
    CHECK_EQ(ACTION_DELETE_OBJECT, 16u);
    CHECK_EQ(ACTION_RENAME_OBJECT, 17u);
    CHECK_EQ(ACTION_SET_PROTECT, 21u);
    CHECK_EQ(ACTION_CREATE_DIR, 22u);
    CHECK_EQ(ACTION_SET_COMMENT, 28u);
    CHECK_EQ(ACTION_SET_DATE, 34u);
    CHECK_EQ(ED_NAME, 1u);
    CHECK_EQ(ED_TYPE, 2u);
    CHECK_EQ(ED_SIZE, 3u);
    CHECK_EQ(ED_PROTECTION, 4u);
    CHECK_EQ(ED_DATE, 5u);
    CHECK_EQ(ED_COMMENT, 6u);
    CHECK_EQ(ed_Next, 0u);
    CHECK_EQ(ed_Name, 4u);
    CHECK_EQ(ed_Type, 8u);
    CHECK_EQ(ed_Size, 12u);
    CHECK_EQ(ed_Prot, 16u);
    CHECK_EQ(ed_Days, 20u);
    CHECK_EQ(ed_Mins, 24u);
    CHECK_EQ(ed_Ticks, 28u);
    CHECK_EQ(ed_Comment, 32u);
    CHECK_EQ(eac_Entries, 0u);
    CHECK_EQ(eac_LastKey, 4u);
    CHECK_EQ(eac_MatchString, 8u);
    CHECK_EQ(eac_MatchFunc, 12u);
    CHECK_EQ(eac_SIZEOF, 16u);
    CHECK_EQ(sp_Msg, 0u);
    CHECK_EQ(sp_Pkt, 20u);
    CHECK_EQ(sp_SIZEOF, 68u);

    // DateTime and AnchorPath.
    CHECK_EQ(dat_Stamp, 0u);
    CHECK_EQ(dat_Format, 12u);
    CHECK_EQ(dat_Flags, 13u);
    CHECK_EQ(dat_StrDay, 14u);
    CHECK_EQ(dat_StrDate, 18u);
    CHECK_EQ(dat_StrTime, 22u);
    CHECK_EQ(dat_SIZEOF, 26u);
    CHECK_EQ(ap_Base, 0u);
    CHECK_EQ(ap_Last, 4u);
    CHECK_EQ(ap_Current, 4u);
    CHECK_EQ(ap_BreakBits, 8u);
    CHECK_EQ(ap_FoundBreak, 12u);
    CHECK_EQ(ap_Flags, 16u);
    CHECK_EQ(ap_Reserved, 17u);
    CHECK_EQ(ap_Strlen, 18u);
    CHECK_EQ(ap_Info, 20u);
    CHECK_EQ(ap_Buf, 280u);
    CHECK_EQ(APF_DOWILD, 1u);
    CHECK_EQ(APF_ITSWILD, 2u);
    CHECK_EQ(APF_DODIR, 4u);
    CHECK_EQ(APF_DIDDIR, 8u);
    CHECK_EQ(APF_NOMEMERR, 16u);
    CHECK_EQ(APF_DODOT, 32u);
    CHECK_EQ(APF_DirChanged, 64u);
    CHECK_EQ(APF_FollowHLinks, 128u);
    CHECK_EQ(an_Child, 0u);
    CHECK_EQ(an_Parent, 4u);
    CHECK_EQ(an_Lock, 8u);
    CHECK_EQ(an_Info, 12u);
    CHECK_EQ(an_Flags, 272u);
    CHECK_EQ(an_String, 273u);
    CHECK_EQ(AChain_SIZEOF, 274u);
    CHECK_EQ(DDF_PatternBit, 1u);
    CHECK_EQ(DDF_ExaminedBit, 2u);
    CHECK_EQ(DDF_Completed, 4u);
    CHECK_EQ(DDF_AllBit, 8u);
    CHECK_EQ(DDF_Single, 16u);
    CHECK_EQ(ACTION_CURRENT_VOLUME, 7u);
    CHECK_EQ(ACTION_LOCATE_OBJECT, 8u);
    CHECK_EQ(ACTION_FREE_LOCK, 15u);
    CHECK_EQ(ACTION_COPY_DIR, 19u);
    CHECK_EQ(ACTION_EXAMINE_OBJECT, 23u);
    CHECK_EQ(ACTION_EXAMINE_NEXT, 24u);
    CHECK_EQ(ACTION_DISK_INFO, 25u);
    CHECK_EQ(ACTION_INFO, 26u);
    CHECK_EQ(ACTION_PARENT, 29u);
    CHECK_EQ(ACTION_SAME_LOCK, 40u);
    CHECK_EQ(ACTION_IS_FILESYSTEM, 1027u);
}

// --- the library and its structures -------------------------------------

void dos_library_is_built() {
    Rig r;
    const u32 dos = r.base();
    CHECK(dos != 0);
    CHECK(r.read_str(r.get32(dos + LN_NAME)) == "dos.library");
    CHECK_EQ(r.get8(dos + LN_TYPE), NT_LIBRARY);
    CHECK_EQ(r.get16(dos + LIB_VERSION), kHombreLibVersion);
    CHECK_EQ(r.get16(dos + LIB_REVISION), kHombreLibRevision);
    CHECK(r.read_str(r.get32(dos + LIB_IDSTRING)) == "dos 60.0 (Hombre)\r\n");
    CHECK(r.get16(dos + LIB_POSSIZE) >= dl_SIZEOF);
    CHECK(r.get16(dos + LIB_NEGSIZE) >= dos_lvo::ScanStackToken);

    // Found by name, and opened, from 68000 code.
    r.str(kData, "dos.library");
    r.cpu().a[1] = kData;
    r.cpu().d[0] = kHombreLibVersion;
    r.put16(kCall, 0x4EAE);
    r.put16(kCall + 2, disp(exec_lvo::OpenLibrary));
    r.put16(kCall + 4, 0x4EF8);
    r.put16(kCall + 6, 0x0400);
    g_jit.flush();
    r.cpu().a[6] = g_exec.exec_base();
    r.cpu().a[7] = kStack;
    r.cpu().pc = kCall;
    CHECK_EQ(g_jit.run(kBlocks), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], dos);

    // RootNode, DosInfo and the volume node.
    const u32 root = r.get32(dos + dl_Root);
    CHECK(root != 0);
    const u32 info = r.get32(root + rn_Info) << 2;
    CHECK(info != 0);
    const u32 vol = r.get32(info + di_DevInfo) << 2;
    CHECK(vol != 0);
    CHECK_EQ(r.get32(vol + dol_Type), DLT_VOLUME);
    CHECK(r.read_bstr(r.get32(vol + dol_Name)) == "HombreTest");
    CHECK_EQ(r.get32(vol + dol_DiskType), ID_DOS_DISK);
    const u32 ram_vol = r.get32(vol + dol_Next) << 2;
    CHECK(ram_vol != 0);
    CHECK_EQ(r.get32(ram_vol + dol_Type), DLT_VOLUME);
    CHECK(r.read_bstr(r.get32(ram_vol + dol_Name)) == "Ram Disk");
    CHECK_EQ(r.get32(ram_vol + dol_DiskType), ID_DOS_DISK);
    const u32 dev = r.get32(ram_vol + dol_Next) << 2;
    CHECK(dev != 0);
    CHECK_EQ(r.get32(dev + dol_Type), DLT_DEVICE);
    CHECK(r.read_bstr(r.get32(dev + dol_Name)) == "DF0");
    // DF1: to DF3: are there with no disk in them.
    u32 last_drive = dev;
    for (const char* name : {"DF1", "DF2", "DF3"}) {
        last_drive = r.get32(last_drive + dol_Next) << 2;
        CHECK(last_drive != 0);
        CHECK_EQ(r.get32(last_drive + dol_Type), DLT_DEVICE);
        CHECK(r.read_bstr(r.get32(last_drive + dol_Name)) == name);
    }
    const u32 ram_dev = r.get32(last_drive + dol_Next) << 2;
    CHECK(ram_dev != 0);
    CHECK_EQ(r.get32(ram_dev + dol_Type), DLT_DEVICE);
    CHECK(r.read_bstr(r.get32(ram_dev + dol_Name)) == "RAM");
    const u32 tasks = r.get32(root + rn_TaskArray) << 2;
    CHECK_EQ(r.get32(tasks), Dos::kClisPerBlock);
    CHECK_EQ(r.get32(tasks + 4), r.proc() + pr_MsgPort);
    // The semaphores are initialised: their wait queues are empty lists.
    const u32 queue = info + di_DevLock + SS_WAITQUEUE;
    CHECK_EQ(r.get32(queue + MLH_HEAD), queue + MLH_TAIL);
    CHECK_EQ(r.get32(queue + MLH_TAILPRED), queue + MLH_HEAD);

    // The Process is exec's task.
    const u32 p = r.proc();
    CHECK(p != 0);
    CHECK_EQ(r.get32(g_exec.exec_base() + ThisTask), p);
    CHECK_EQ(r.get8(p + LN_TYPE), NT_PROCESS);
    CHECK_EQ(r.get8(p + pr_MsgPort + LN_TYPE), NT_MSGPORT);
    CHECK_EQ(r.get32(p + pr_MsgPort + MP_SIGTASK), p);
    const u32 list = p + pr_MsgPort + MP_MSGLIST;
    CHECK_EQ(r.get32(list + LH_HEAD), list + LH_TAIL);
    CHECK_EQ(r.get32(p + pr_TaskNum), 1u);
    CHECK_EQ(r.get32(p + pr_CurrentDir), 0u);
    CHECK(r.get32(p + pr_CIS) != 0);
    CHECK(r.get32(p + pr_COS) != 0);
    CHECK(r.get32(p + pr_CIS) != r.get32(p + pr_COS));
    CHECK(r.get32(p + pr_FileSystemTask) != 0);
    const u32 cli = r.get32(p + pr_CLI) << 2;
    CHECK(cli != 0);
    CHECK_EQ(r.get32(cli + cli_StandardInput), r.get32(p + pr_CIS));
    CHECK_EQ(r.get32(cli + cli_CurrentInput), r.get32(p + pr_CIS));
    CHECK_EQ(r.get32(cli + cli_StandardOutput), r.get32(p + pr_COS));
    CHECK_EQ(r.get32(cli + cli_CurrentOutput), r.get32(p + pr_COS));
    CHECK_EQ(r.get32(cli + cli_DefaultStack), Dos::kStackBytes / 4);
    CHECK_EQ(r.get32(cli + cli_Interactive), DOSTRUE);
    CHECK_EQ(r.get32(cli + cli_FailLevel), 10u);
    CHECK(r.read_bstr(r.get32(cli + cli_SetName)) == "HombreTest:");
    CHECK(r.read_bstr(r.get32(cli + cli_CommandName)).empty());

    // The console handles say they are interactive.
    const u32 out = r.get32(p + pr_COS) << 2;
    CHECK_EQ(r.get32(out + fh_Interactive), DOSTRUE);

    // FindTask(0) and Cli().
    r.cpu().a[1] = 0;
    r.put16(kCall + 2, disp(exec_lvo::FindTask));
    g_jit.flush();
    r.cpu().a[6] = g_exec.exec_base();
    r.cpu().a[7] = kStack;
    r.cpu().pc = kCall;
    CHECK_EQ(g_jit.run(kBlocks), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], p);
    CHECK_EQ(r.call(dos_lvo::Cli), cli);
}

// --- running commands ---------------------------------------------------

void command_writes_to_the_console() {
    Rig r;
    u32 result = 0;
    CHECK(g_dos.run_command("C:Hello", "", result, kBlocks));
    CHECK_EQ(result, 3u);
    CHECK(g_console == "hi\n");
    CHECK_EQ(r.cpu().exit, ExitReason::None);
    // The command was unloaded: it can run again, and memory is as it was.
    const auto before = r.chunks();
    CHECK(g_dos.run_command("c:hello", "", result, kBlocks));
    CHECK(g_console == "hi\nhi\n");
    CHECK(r.chunks() == before);
}

void a_command_calls_the_error_stream_functions() {
    Rig r({{"C/ErrStream", error_stream_command()}});
    u32 result = 1;
    CHECK(g_dos.run_command("C:ErrStream", "", result, kBlocks));
    CHECK_EQ(result, 0u);
    CHECK_EQ(r.get32(kOut), r.get32(r.proc() + pr_CurrentDir));
    CHECK(r.get32(kOut + 8) != 0);
    CHECK_EQ(r.get32(kOut + 4), r.get32(kOut + 8));
    CHECK_EQ(r.get32(kOut + 12), 0u);
    CHECK(g_console == "err\n");
}

// A global there is no code for ends the command with a message and return
// code 5, which does not stop a script; the next command runs as ever.
void bcpl_global_without_code_ends_the_command() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Bcpl", unsupported_global_command()});
    Rig r(files);
    u32 result = 0;
    CHECK(g_dos.run_command("C:Bcpl", "", result, kBlocks));
    CHECK_EQ(result, 5u);
    CHECK(g_console == "C:Bcpl called BCPL global 7, which is not supported\n");
    CHECK(logged("dos: C:Bcpl called BCPL global 7, which is not supported"));
    CHECK_EQ(r.cpu().exit, ExitReason::None);
    CHECK(g_dos.run_command("C:Hello", "", result, kBlocks));
    CHECK_EQ(result, 3u);
}

// BCPL code multiplies and divides in longs, toward zero.
// The segment array has room for a program's seglist and module, both none.
void bcpl_segment_array_holds_four_longs() {
    Rig r;
    const u32 array = r.get32(r.proc() + pr_SegList) << 2;
    CHECK_EQ(r.get32(array), 1u);
    CHECK_EQ(r.get32(array + 8), 0u);
    CHECK_EQ(r.get32(array + 12), 0u);
}

// currentdir called by a task with no Process of its own.
void bcpl_globals_are_for_processes() {
    Rig r;
    r.str(kData, "C:");
    const u32 lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    const u32 before = r.get32(r.proc() + pr_CurrentDir);
    const u32 vector = g_dos.bcpl_global_vector();
    r.put32(kData + 0x100, 1);
    r.put32(kData + 0x104, lock);
    r.put16(kData + 0x200, 0x4EF8);  // JMP $400.w
    r.put16(kData + 0x202, 0x0400);
    g_jit.flush();
    r.cpu().a[1] = kData + 0x100;
    r.cpu().a[2] = vector;
    r.cpu().a[6] = kData + 0x200;
    r.cpu().pc = r.get32(vector + 4 * 51);
    g_exec.set_this_task(kData + 0x400);
    CHECK_EQ(g_jit.run(kBlocks), ExitReason::Halt);
    g_exec.set_this_task(r.proc());
    CHECK_EQ(r.get32(r.proc() + pr_CurrentDir), before);
    CHECK(logged_containing("a task that is no process"));
}

void bcpl_multiplies_and_divides() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Sums", arithmetic_command()});
    Rig r(files);
    u32 result = 1;
    CHECK(g_dos.run_command("C:Sums", "", result, kBlocks));
    CHECK_EQ(result, 0u);
    const i32 expected[] = {-42, -3, -1, 30, -2, -1, 0};
    for (u32 i = 0; i < 7; ++i) {
        CHECK_EQ(static_cast<i32>(r.get32(kOut + 4 * i)), expected[i]);
    }
    CHECK(logged("dos: BCPL divide by zero in C:Sums"));
}

// The startup makes the command's vector and calls G1, and stop ends the
// command with its code.
void a_bcpl_command_starts_and_stops() {
    std::vector<AdfFile> files = standard_files();
    BcplProgram program;
    files.push_back({"C/Bcpl", program.procedure(1).stop(3).file()});
    Rig r(files);
    u32 result = 0;
    CHECK(g_dos.run_command("C:Bcpl", "", result, kBlocks));
    CHECK_EQ(result, 3u);
    CHECK(g_console.empty());
    CHECK(!logged_containing("BCPL"));
}

void bcpl_getvec_gives_cleared_memory() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Bcpl", vector_program().file()});
    Rig r(files);
    u32 result = 1;
    CHECK(g_dos.run_command("C:Bcpl", "", result, kBlocks));
    CHECK_EQ(result, 0u);
    CHECK(r.get32(kOut) != 0);
    CHECK_EQ(r.get32(kOut + 4), 0u);
    CHECK_EQ(std::count_if(g_lines.begin(), g_lines.end(),
                           [](const std::string& line) {
                               return line.find("freevec of") != std::string::npos;
                           }),
             1);
}

// The vector at kOut is one of the programs exec records, as the native
// finds while the command runs.
u32 g_vector_owners = 0;

void count_vector_owners(void*, Machine& m) {
    u32 at = 0;
    CHECK(m.mem.read32(kOut, at));
    for (u32 program = 1; program < 64; ++program) {
        g_vector_owners += g_exec.program_holds(program, at << 2) ? 1 : 0;
    }
}

void bcpl_getvec_memory_is_the_program_s() {
    BcplProgram p;
    p.procedure(1).imm(1, 9).call(29).out(kOut);
    p.op({0x2079, 0x0000, static_cast<u16>(kData), 0x4E90});  // jsr the native
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Bcpl", p.stop(0).file()});
    Rig r(files);
    r.put16(kData + 0x10, native::kALine | g_jit.add_native(count_vector_owners, nullptr, "owners"));
    r.put16(kData + 0x12, native::kRts);
    r.put32(kData, kData + 0x10);
    g_vector_owners = 0;
    u32 result = 1;
    CHECK(g_dos.run_command("C:Bcpl", "", result, kBlocks));
    CHECK_EQ(g_vector_owners, 1u);
}

// A block that is not getvec's stays, whatever the long before it says.
void bcpl_freevec_takes_only_getvec_blocks() {
    BcplProgram p;
    p.procedure(1).op({0x2239, 0x0000, static_cast<u16>(kData)}).call(30);
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Bcpl", p.stop(0).file()});
    Rig r(files);
    const u32 block = g_exec.alloc_mem(64, MEMF_PUBLIC | MEMF_CLEAR);
    r.put32(block + 4, 24);
    r.put32(kData, (block + 8) >> 2);
    const u32 free_before = g_exec.avail_mem(0);
    u32 result = 1;
    CHECK(g_dos.run_command("C:Bcpl", "", result, kBlocks));
    CHECK_EQ(g_exec.avail_mem(0), free_before);
    CHECK(logged_containing("it is no getvec block"));
}

// What 1.3's Path does with the CLI's list, which its startup keeps in
// G136 and writes back: RESET unlocks and frees every node, ADD puts a node
// of its own in front.
constexpr u16 kCommandDirGlobal = 4 * 136;

BcplProgram path_reset_program() {
    BcplProgram p;
    p.procedure(1).op({0x222A, kCommandDirGlobal});  // D1 = G136
    p.op({0x4A81, 0x6700, 0x002E});                  // loop: TST.L D1 ; BEQ done
    p.keep(16).op({0xE589, 0x2641, 0x2353, 0x0014, 0x222B, 0x0004}).call(109);
    p.load(1, 16).call(30).load(1, 20).op({0x6000, 0xFFD0});
    p.op({0x42AA, kCommandDirGlobal});               // done: G136 = 0
    return p.stop(0);
}

BcplProgram path_add_program() {
    BcplProgram p;
    p.procedure(1).imm(1, 1).call(29).keep(20);
    p.str(1, "dir").call(108).keep(24);
    p.load(1, 20).op({0xE589, 0x2641, 0x2769, 0x0018, 0x0004});  // node!1 = lock
    p.op({0x26AA, kCommandDirGlobal});                           // node!0 = G136
    p.op({0x2569, 0x0014, kCommandDirGlobal});                   // G136 = node
    p.bstr("dir", "Devs");
    return p.stop(0);
}

void bcpl_path_changes_the_path() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Reset", path_reset_program().file()});
    files.push_back({"C/Add", path_add_program().file()});
    Rig r(files);
    u32 error = 0;
    const u32 free_before = g_exec.avail_mem(0);
    CHECK(g_dos.path_add("S:", error));
    CHECK(g_dos.path_add("C:", error));
    u32 result = 1;
    CHECK(g_dos.run_command("C:Reset", "", result, kBlocks));
    CHECK_EQ(result, 0u);
    CHECK_EQ(g_dos.path_count(), 0u);
    CHECK_EQ(r.get32(r.call(dos_lvo::Cli) + cli_CommandDir), 0u);
    CHECK_EQ(g_exec.avail_mem(0), free_before);
    CHECK(!logged_containing("refused"));

    CHECK(g_dos.path_add("S:", error));
    CHECK(g_dos.run_command("C:Add", "", result, kBlocks));
    CHECK_EQ(result, 0u);
    CHECK_EQ(g_dos.path_count(), 2u);
    char name[128] = {};
    CHECK(g_dos.path_name(0, name, sizeof name));
    CHECK(std::string(name) == "HombreTest:Devs");
    CHECK(g_dos.path_name(1, name, sizeof name));
    CHECK(std::string(name) == "HombreTest:S");
    g_dos.path_reset();
    CHECK_EQ(g_exec.avail_mem(0), free_before);
}

// Locks lie far into dos's block, the global vector in the runtime's own.
void bcpl_freevec_leaves_dos_its_memory() {
    BcplProgram lock;
    lock.procedure(1).str(1, "dir").call(108).call(30);
    lock.bstr("dir", "S:");
    BcplProgram vector;
    vector.procedure(1).op({0x2239, 0x0000, static_cast<u16>(kData)}).call(30);
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Lock", lock.stop(0).file()});
    files.push_back({"C/Vector", vector.stop(0).file()});
    Rig r(files);
    u32 result = 1;
    CHECK(g_dos.run_command("C:Lock", "", result, kBlocks));
    CHECK(logged_containing("refused, dos uses it"));
    g_lines.clear();
    r.put32(kData, g_dos.bcpl_global_vector() >> 2);
    CHECK(g_dos.run_command("C:Vector", "", result, kBlocks));
    CHECK(logged_containing("refused, dos uses it"));
}

// 1.3's CD: currentdir to the new directory, then freeobj of the old one,
// after which a later lock takes the old one's place.
void bcpl_cd_leaves_the_new_directory() {
    BcplProgram p;
    p.procedure(1).str(1, "dir").call(108).keep(16);
    p.imm(1, 0xFFFFFFFF).load(2, 16).call(51).call(109);
    p.str(1, "other").call(108);
    p.bstr("dir", "S:").bstr("other", "C:");
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Bcpl", p.stop(0).file()});
    Rig r(files);
    r.str(kData, "C:");
    r.call(dos_lvo::CurrentDir, r.call(dos_lvo::Lock, kData, SHARED_LOCK));
    u32 result = 1;
    CHECK(g_dos.run_command("C:Bcpl", "", result, kBlocks));
    CHECK_EQ(result, 0u);
    const u32 now = r.get32(r.proc() + pr_CurrentDir);
    CHECK(r.call(dos_lvo::NameFromLock, now, kData + 0x100, 100) != 0);
    CHECK(r.read_str(kData + 0x100) == "HombreTest:S");
}

void bcpl_writef_writes_bcpl_formats() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Bcpl", format_program().file()});
    Rig r(files);
    u32 result = 1;
    CHECK(g_dos.run_command("C:Bcpl", "", result, kBlocks));
    CHECK_EQ(result, 0u);
    CHECK(g_console == "[ab][cd      ][x][-42][  123][BEEF][000012AB][010][   7][5][%][lo]\n"
                       "ab  -700FF010  5!\n");
}

void a_bcpl_command_writes_and_returns() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Bcpl", greeting_program().file()});
    Rig r(files);
    u32 result = 1;
    CHECK(g_dos.run_command("C:Bcpl", "world", result, kBlocks));
    CHECK_EQ(result, 0u);
    CHECK(g_console == "bcpltest: hello world, 42\n");
    CHECK_EQ(r.cpu().exit, ExitReason::None);
    CHECK(g_dos.run_command("C:Bcpl", "world fail", result, kBlocks));
    CHECK_EQ(result, 10u);
    g_console.clear();
    CHECK(g_dos.run_command("C:Bcpl", "", result, kBlocks));
    CHECK_EQ(result, 20u);
    CHECK(g_console == "bcpltest: bad arguments\n");
    CHECK(!logged_containing("not supported"));
}

// The fault of the first %S ends the run, so the output after it, more than
// writef holds at once, cannot be written.
void bcpl_output_that_cannot_be_written_is_dropped() {
    std::string format = "%S";
    for (int i = 0; i < 8; ++i) {
        format += "%TZ";
    }
    format += std::string(200, 'A');
    BcplProgram p;
    p.procedure(1).str(1, "format").imm(2, 0x3FFFFFFF).call(74);
    p.bstr("format", format);
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Bcpl", p.stop(0).file()});
    Rig r(files);
    u32 result = 0;
    CHECK(!g_dos.run_command("C:Bcpl", "", result, kBlocks));
    CHECK(g_console.empty());
}

void bcpl_bounds_the_width_of_a_field() {
    BcplProgram wide;
    wide.procedure(1).str(1, "x").imm(2, 20000000).call(53).bstr("x", "x");
    BcplProgram broken;
    broken.procedure(1).imm(1, 1).imm(2, 100).call(71);
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Wide", wide.stop(0).file()});
    files.push_back({"C/Broken", broken.stop(0).file()});
    Rig r(files);
    u32 result = 1;
    CHECK(g_dos.run_command("C:Wide", "", result, kBlocks));
    CHECK_EQ(result, 0u);
    CHECK_EQ(g_console.size(), 10000u);
    g_console.clear();
    r.put32(r.proc() + TC_SIGRECVD, SIGBREAKF_CTRL_C);
    CHECK(g_dos.run_command("C:Broken", "", result, kBlocks));
    CHECK(g_console.empty());
}

void bcpl_rdargs_fills_the_vector() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Fields", fields_program(30).file()});
    files.push_back({"C/Small", fields_program(2).file()});
    files.push_back({"C/Item", item_program().file()});
    Rig r(files);
    u32 result = 1;
    CHECK(g_dos.run_command("C:Fields", "a TO b all", result, kBlocks));
    CHECK_EQ(result, 0u);
    CHECK(r.get32(kOut + 8) != 0);
    CHECK_EQ(r.get32(kOut), 0xFFFFFFFFu);
    CHECK(g_console == "ab");
    CHECK_EQ(r.get32(kOut + 12), 1u);

    g_console.clear();
    CHECK(g_dos.run_command("C:Fields", "a", result, kBlocks));
    CHECK(g_console == "a");
    CHECK_EQ(r.get32(kOut + 4), 0u);
    CHECK_EQ(r.get32(kOut), 0u);

    g_console.clear();
    CHECK(g_dos.run_command("C:Fields", "TO b", result, kBlocks));
    CHECK_EQ(r.get32(kOut + 8), 0u);
    CHECK(g_dos.run_command("C:Small", "a TO b", result, kBlocks));
    CHECK_EQ(r.get32(kOut + 8), 0u);
    CHECK(g_console.empty());

    CHECK(g_dos.run_command("C:Item", "\"two words\" more", result, kBlocks));
    CHECK_EQ(r.get32(kOut), ITEM_QUOTED);
    CHECK(g_console == "two words");
}

void bcpl_streams_read_and_write_files() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Bcpl", streams_program().file()});
    files.push_back({"S/Data", text("one\ntwo\n")});
    files.push_back({"S/Number", text("  -42x")});
    Rig r(files);
    u32 result = 1;
    CHECK(g_dos.run_command("C:Bcpl", "", result, kBlocks));
    CHECK_EQ(result, 0u);
    CHECK_EQ(r.get32(kOut), 8u);
    CHECK_EQ(r.get32(kOut + 4), ERROR_OBJECT_NOT_FOUND);
    CHECK_EQ(static_cast<i32>(r.get32(kOut + 8)), -42);
    CHECK_EQ(r.get32(kOut + 12), static_cast<u32>('x'));
    CHECK(g_console == "one\ntwo\nco");
    u8 data[16]{};
    u32 got = 0;
    u32 error = 0;
    CHECK(g_dos.read_file("RAM:Out", data, sizeof data, got, error));
    CHECK(std::string(reinterpret_cast<const char*>(data), got) == "copied");
}

void bcpl_globals_work_on_strings_and_files() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Bcpl", library_program().file()});
    Rig r(files);
    u32 result = 1;
    r.put32(kOut + 20, 0);
    CHECK(g_dos.run_command("C:Bcpl", "", result, kBlocks));
    CHECK_EQ(result, 0u);
    CHECK_EQ(r.get32(kOut), ERROR_OBJECT_NOT_FOUND);
    CHECK_EQ(r.get32(kOut + 4), 1234u);
    CHECK_EQ(r.get32(kOut + 8), 0xFFFFFFFFu);
    CHECK_EQ(r.get32(kOut + 12), 0u);
    CHECK_EQ(r.get32(kOut + 16), 5u);
    CHECK(r.get32(kOut + 20) != 0);
    CHECK_EQ(r.get32(kOut + 24), 77u);
    CHECK(r.get32(kOut + 28) != 0);
    CHECK_EQ(r.get32(kOut + 32), 0u);
    CHECK_EQ(r.get32(kOut + 36), DOSTRUE);
    CHECK_EQ(r.get32(kOut + 40), r.get32(r.proc() + pr_CurrentDir));
    CHECK_EQ(r.get32(kOut + 44), static_cast<u32>('Q'));
    CHECK(g_console.starts_with("RAMcopy"));
    CHECK(g_console.size() > 9 && g_console.back() == '\n');
}

void bcpl_longjump_returns_to_its_level() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Jump", jump_program(false).file()});
    files.push_back({"C/Return", jump_program(true).file()});
    Rig r(files);
    u32 result = 1;
    CHECK(g_dos.run_command("C:Jump", "", result, kBlocks));
    CHECK_EQ(result, 0u);
    CHECK_EQ(r.get32(kOut), 77u);
    CHECK(g_dos.run_command("C:Return", "", result, kBlocks));
    CHECK_EQ(result, 1u);
}

void bcpl_signals_and_task() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Bcpl", task_program().file()});
    Rig r(files);
    u32 result = 1;
    CHECK(g_dos.run_command("C:Bcpl", "", result, kBlocks));
    CHECK_EQ(result, 0u);
    CHECK_EQ(r.get32(kOut), r.proc() + pr_MsgPort);
    CHECK_EQ(r.get32(kOut + 4), DOSTRUE);
    CHECK_EQ(r.get32(kOut + 8), 0u);
    CHECK_EQ(r.get32(kOut + 12), r.get32(r.proc() + pr_StackSize));
    CHECK_EQ(r.get32(kOut + 16), r.proc());
    CHECK_EQ(r.get32(kOut + 20), static_cast<u32>('z'));
}

void bcpl_sendpkt_reaches_a_handler() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Bcpl", packet_program().file()});
    Rig r(files);
    u32 result = 1;
    CHECK(g_dos.run_command("C:Bcpl", "", result, kBlocks));
    CHECK_EQ(result, 0u);
    CHECK_EQ(r.get32(kOut), DOSTRUE);
    CHECK(r.get32(kOut + 4) != 0);
    CHECK_EQ(r.get32(kOut + 8), ID_VALIDATED);
}

// A patch of the system vector reaches the commands started after it.
void bcpl_patched_global_reaches_later_commands() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Bcpl", writes_program().file()});
    Rig r(files);
    constexpr u32 kPatch = kOut + 0x100;
    // MOVEQ #77,D1 ; MOVE.L D1,kOut.L ; JMP (A6)
    const u16 patch[] = {0x724D, 0x23C1, 0x0000, static_cast<u16>(kOut), 0x4ED6};
    for (u32 i = 0; i < std::size(patch); ++i) {
        r.put16(kPatch + 2 * i, patch[i]);
    }
    const u32 slot = g_dos.bcpl_global_vector() + 4 * 73;
    const u32 original = r.get32(slot);
    r.put32(slot, kPatch);
    r.put32(kOut, 0);
    u32 result = 1;
    CHECK(g_dos.run_command("C:Bcpl", "", result, kBlocks));
    CHECK_EQ(result, 0u);
    CHECK_EQ(r.get32(kOut), 77u);
    CHECK(g_console.empty());
    r.put32(slot, original);
    CHECK(g_dos.run_command("C:Bcpl", "", result, kBlocks));
    CHECK(g_console == "hi");
}

void bcpl_keeps_code_a_global_points_into() {
    Rig r;
    const u32 seglist = g_dos.load_seg("C:Hello");
    CHECK(seglist != 0);
    const u32 slot = g_dos.bcpl_global_vector() + 4 * 7;
    const u32 original = r.get32(slot);
    r.put32(slot, (seglist << 2) + 4);
    const u32 loaded = g_exec.avail_mem(0);
    g_dos.unload_seg(seglist);
    CHECK(logged_containing("a BCPL global jumps into it"));
    CHECK_EQ(g_exec.avail_mem(0), loaded);
    r.put32(slot, original);
    g_dos.unload_seg(seglist);
    CHECK(g_exec.avail_mem(0) > loaded);
}

// Stores at kOut the node of the name in the guest DOS list and at
// kOut + 4 the link that points at it; false when it is not there.
bool find_in_dos_list(Rig& r, const std::string& name) {
    const u32 root = r.get32(r.base() + dl_Root);
    u32 link = (r.get32(root + rn_Info) << 2) + di_DevInfo;
    for (u32 n = 0; n < 100 && r.get32(link) != 0; ++n) {
        const u32 node = r.get32(link) << 2;
        if (r.read_bstr(r.get32(node + dol_Name)) == name) {
            r.put32(kOut, node);
            r.put32(kOut + 4, link);
            return true;
        }
        link = node + dol_Next;
    }
    return false;
}

void bcpl_assign_adds_a_name() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Add", assign_add_program().file()});
    files.push_back({"C/Taken", taken_name_program().file()});
    Rig r(files);
    u32 result = 1;
    CHECK(g_dos.run_command("C:Add", "", result, kBlocks));
    CHECK_EQ(result, 0u);
    const u32 lock = g_dos.lock_path("BcplT:");
    CHECK(lock != 0);
    g_dos.unlock_path(lock);
    CHECK(find_in_dos_list(r, "BcplT"));
    CHECK_EQ(r.get32(r.get32(kOut) + dol_Type), DLT_DIRECTORY);
    CHECK(g_dos.run_command("C:Taken", "", result, kBlocks));
    CHECK_EQ(r.get32(kOut), 0u);
    CHECK_EQ(r.get32(kOut + 4), ERROR_OBJECT_EXISTS);
}

// 1.x Assign takes names out too, its own and those dos made at boot.
void bcpl_assign_removes_a_name() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Add", assign_add_program().file()});
    files.push_back({"C/Remove", assign_remove_program().file()});
    Rig r(files);
    u32 result = 1;
    const u32 free_before = g_exec.avail_mem(0);
    CHECK(g_dos.run_command("C:Add", "", result, kBlocks));
    CHECK(find_in_dos_list(r, "BcplT"));
    CHECK(g_dos.run_command("C:Remove", "", result, kBlocks));
    CHECK_EQ(result, 0u);
    CHECK_EQ(g_dos.lock_path("BcplT:"), 0u);
    CHECK(!find_in_dos_list(r, "BcplT"));
    CHECK(!logged_containing("refused"));
    CHECK(!logged_containing("bad lock"));
    CHECK(free_before - g_exec.avail_mem(0) <= 64);

    CHECK(find_in_dos_list(r, "S"));
    CHECK(g_dos.run_command("C:Remove", "", result, kBlocks));
    CHECK_EQ(g_dos.lock_path("S:"), 0u);
    CHECK(!logged_containing("refused"));
    CHECK(!logged_containing("bad lock"));
}

// freeobj of the lock AssignLock made an assign of.
void bcpl_freeobj_leaves_an_assign_its_lock() {
    BcplProgram p;
    p.procedure(1).op({0x2239, 0x0000, static_cast<u16>(kData)}).call(109);
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Bcpl", p.stop(0).file()});
    Rig r(files);
    r.str(kData, "RAM:");
    const u32 lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    r.str(kData, "Foo");
    CHECK_EQ(r.call(dos_lvo::AssignLock, kData, lock), DOSTRUE);
    r.put32(kData, lock);
    u32 result = 1;
    CHECK(g_dos.run_command("C:Bcpl", "", result, kBlocks));
    CHECK(logged_containing("freeobj of the lock of an assign"));
    r.str(kData, "S:");
    CHECK(r.call(dos_lvo::Lock, kData, SHARED_LOCK) != lock);
}

// A node taken out with its name spoilt says nothing about the others.
void bcpl_adoption_keeps_what_is_linked() {
    BcplProgram two;
    two.procedure(1).str(1, "a").call(85).str(1, "b").call(85);
    two.bstr("a", "BcplA").bstr("b", "BcplB");
    BcplProgram again;
    again.procedure(1).str(1, "b").call(85).out(kOut + 8);
    again.bstr("b", "BcplB");
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Two", two.stop(0).file()});
    files.push_back({"C/Again", again.stop(0).file()});
    Rig r(files);
    u32 result = 1;
    CHECK(g_dos.run_command("C:Two", "", result, kBlocks));
    CHECK(find_in_dos_list(r, "BcplA"));
    const u32 node = r.get32(kOut);
    r.put32(r.get32(kOut + 4), r.get32(node + dol_Next));
    r.put32(node + dol_Name, 0x3FFFFFFF);
    CHECK(g_dos.run_command("C:Again", "", result, kBlocks));
    CHECK_EQ(r.get32(kOut + 8), 0u);
    CHECK(find_in_dos_list(r, "BcplB"));
}

// A command that calls a BCPL global, runs another and then changes the
// DOS list, calling no global again: adddevice, Execute and the node made a
// directory with the lock the test leaves at kData.
std::vector<u8> adddevice_then_execute_command() {
    constexpr u16 at = static_cast<u16>(kData);
    const u32 name = (kData + 0x100) >> 2;
    const u32 command = kData + 0x200;
    const u16 words[] = {
        0x2479, 0, at + 4,                     // movea.l gv,a2
        0x43F9, 0, at + 0x300,                 // lea frame,a1
        0x22BC, 0, static_cast<u16>(name),     // move.l #name,(a1)
        0x286A, 4 * 85,                        // movea.l G85(a2),a4
        0x4DFA, 0x0004, 0x4ED4,                // lea 1f(pc),a6; jmp (a4)
        0x23C1, 0, at + 8,                     // 1: move.l d1,node
        0x2C79, 0, at + 12,                    // movea.l dosbase,a6
        0x223C, 0, static_cast<u16>(command),  // move.l #command,d1
        0x7400, 0x7600, 0x4EAE, disp(dos_lvo::Execute),
        0x2079, 0, at + 8, 0xD1C8, 0xD1C8,     // movea.l node,a0; BPTR to address
        0x217C, 0, 1, 4,                       // move.l #DLT_DIRECTORY,dol_Type(a0)
        0x2179, 0, at, 12,                     // move.l lock,dol_Lock(a0)
        0x7000, 0x4E75};
    std::vector<u8> code;
    for (const u16 word : words) {
        code.push_back(static_cast<u8>(word >> 8));
        code.push_back(static_cast<u8>(word));
    }
    return hunks_file({code});
}

void bcpl_adopts_after_running_a_command() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Bcpl", adddevice_then_execute_command()});
    files.push_back({"C/Hello", hello_command()});
    Rig r(files);
    r.str(kData + 0x200, "RAM:");
    const u32 lock = r.call(dos_lvo::Lock, kData + 0x200, SHARED_LOCK);
    r.str(kData + 0x200, "C:Hello");
    r.put8(kData + 0x100, 5);
    r.str(kData + 0x101, "BcplT");
    r.put32(kData, lock);
    r.put32(kData + 4, g_dos.bcpl_global_vector());
    r.put32(kData + 12, r.base());
    u32 result = 1;
    CHECK(g_dos.run_command("C:Bcpl", "", result, kBlocks));
    CHECK_EQ(result, 0u);
    const u32 found = g_dos.lock_path("BcplT:");
    CHECK(found != 0);
    g_dos.unlock_path(found);
}

// endread of the input a command was given, as a redirection is.
void bcpl_leaves_its_starting_streams_open() {
    BcplProgram p;
    p.procedure(1).call(63);
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Bcpl", p.stop(0).file()});
    Rig r(files);
    r.str(kData, "C:Bcpl");
    const u32 fh = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK(fh != 0);
    u32 result = 1;
    CHECK(g_dos.run_command_in(r.proc(), "C:Bcpl", "", result, kBlocks, fh, 0));
    CHECK_EQ(result, 0u);
    CHECK_EQ(r.call(dos_lvo::Read, fh, kData + 0x100, 4), 4u);
}

void bcpl_code_does_device_io() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Bcpl", device_program().file()});
    Rig r(files);
    u32 result = 1;
    CHECK(g_dos.run_command("C:Bcpl", "", result, kBlocks));
    CHECK_EQ(result, 0u);
    CHECK_EQ(r.get32(kOut), DOSTRUE);
    CHECK_EQ(r.get32(kOut + 4), 0u);
    CHECK_EQ(r.get32(kOut + 8) >> 16, static_cast<u32>(TR_GETSYSTIME));
    CHECK_EQ(r.get32(kOut + 12), 0u);
}

void bcpl_code_sets_the_clock() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Bcpl", clock_program().file()});
    Rig r(files);
    g_dos.set_clock([]() -> u64 { return g_timer.sys_time_us() / 20000; });
    u32 result = 1;
    CHECK(g_dos.run_command("C:Bcpl", "", result, kBlocks));
    CHECK_EQ(result, 0u);
    CHECK_EQ(r.get32(kOut), DOSTRUE);
    constexpr u64 kSeconds = 1000u * 86400 + 61 * 60 + 1;
    CHECK_EQ(g_timer.sys_time_us() / 1000000, kSeconds);
    g_dos.set_clock(nullptr);
}

// Programs outside BCPL find the system global vector through dos.library.
void bcpl_vector_is_in_dos_base() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Globals", globals_pointers_command()});
    Rig r(files);
    u32 result = 1;
    CHECK(g_dos.run_command("C:Globals", "", result, kBlocks));
    CHECK_EQ(result, 0u);
    const u32 globals = g_dos.bcpl_global_vector();
    CHECK(globals != 0);
    CHECK_EQ(r.get32(kOut), globals);
    CHECK_EQ(r.get32(kOut + 4), globals);
    CHECK_EQ(r.get32(kOut + 8), 149u);
    CHECK_EQ(r.get32(r.proc() + pr_GlobVec), globals);
}

// A CLI whose STACK is larger than the process's stack runs its commands
// on a stack of that size, with the task's bounds and pr_StackSize set to
// it while one runs and put back after; the stack is freed.
void a_cli_stack_size_gives_commands_their_stack() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/StackSpan", stack_span_command()});
    files.push_back({"C/StackD2", longs({1011, 0, 1, 0, 0, 1, 1001, 1, 0x20024E75, 1010})});
    Rig r(files);
    const u32 p = r.proc();
    const u32 lower = r.get32(p + TC_SPLOWER);
    const u32 upper = r.get32(p + TC_SPUPPER);
    const u32 size = r.get32(p + pr_StackSize);
    u32 result = 1;
    CHECK(g_dos.run_command("C:StackSpan", "", result, kBlocks));
    CHECK_EQ(result, 0u);
    CHECK_EQ(r.get32(kOut + 32), Dos::kStackBytes);
    CHECK_EQ(r.get32(kOut + 36), Dos::kStackBytes);

    // The stack size is in D2 as well: MOVE.L D2,D0, RTS.
    CHECK(g_dos.run_command("C:StackD2", "", result, kBlocks));
    CHECK_EQ(result, Dos::kStackBytes);

    const u32 free_before = g_exec.avail_mem(0);
    g_dos.set_default_stack(65600);
    CHECK_EQ(g_dos.default_stack(), 65600u);
    result = 1;
    CHECK(g_dos.run_command("C:StackSpan", "", result, kBlocks));
    CHECK_EQ(result, 0u);
    const u32 sp = r.get32(kOut + 28);
    CHECK_EQ(r.get32(kOut + 32), 65600u);
    CHECK_EQ(r.get32(kOut + 36), 65600u);
    CHECK_EQ(r.get32(kOut + 24), sp + 8);
    CHECK_EQ(r.get32(kOut + 20), sp + 8 - 65600);
    CHECK(r.get32(kOut + 20) != lower);
    CHECK_EQ(r.get32(p + TC_SPLOWER), lower);
    CHECK_EQ(r.get32(p + TC_SPUPPER), upper);
    CHECK_EQ(r.get32(p + pr_StackSize), size);
    CHECK_EQ(g_exec.avail_mem(0), free_before);

    // One that cannot be had leaves the command unrun, with the error.
    g_dos.set_default_stack(Dos::kMaxStackBytes);
    g_lines.clear();
    CHECK(!g_dos.run_command("C:StackSpan", "", result, kBlocks));
    CHECK(logged_containing("dos: no memory for a stack of"));
    CHECK_EQ(g_dos.last_error(), ERROR_NO_FREE_STORE);
    CHECK_EQ(r.get32(p + TC_SPLOWER), lower);
    CHECK_EQ(g_exec.avail_mem(0), free_before);
}

// A command that leaves its Interrupt in IntVects has it taken off before
// its code is unloaded, as nothing may call that code after.
void a_command_s_interrupt_goes_before_its_code() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/IntVec", int_vector_command()});
    Rig r(files);
    const u32 entry = g_exec.exec_base() + 84 + 6 * 12;
    const u32 data = r.get32(entry);
    const u32 code = r.get32(entry + 4);
    const u32 node = r.get32(entry + 8);
    r.put32(kOut + 40, node);
    g_lines.clear();
    u32 result = 1;
    CHECK(g_dos.run_command("C:IntVec", "", result, kBlocks));
    CHECK_EQ(result, 0u);
    CHECK(r.get32(kOut + 40) != node);
    CHECK_EQ(r.get32(entry), data);
    CHECK_EQ(r.get32(entry + 4), code);
    CHECK_EQ(r.get32(entry + 8), node);
    CHECK(logged("exec: interrupt vector 6 given back for an ended program"));
}

void command_entry_state() {
    Rig r;
    u32 result = 1;
    CHECK(g_dos.run_command("C:Entry", "one two", result, kBlocks));
    CHECK_EQ(result, 0u);
    const u32 args = r.get32(kOut);
    CHECK(r.read_str(args) == "one two\n");
    CHECK_EQ(r.get32(kOut + 4), 8u);
    CHECK_EQ(r.get32(kOut + 8), Dos::kStackBytes);
    CHECK_EQ(r.get32(kOut + 16), kReturnStub);
    const u32 p = r.proc();
    const u32 sp = r.get32(kOut + 12);
    CHECK_EQ(r.get32(p + pr_ReturnAddr), sp + 4);
    CHECK_EQ(r.get32(p + pr_StackSize), Dos::kStackBytes);
    CHECK_EQ(r.get32(p + TC_SPUPPER), sp + 8);
    CHECK_EQ(r.get32(p + TC_SPLOWER), sp + 8 - Dos::kStackBytes);
    CHECK_EQ(r.get32(p + pr_Arguments), args);
    // The registers BCPL code starts with.
    CHECK_EQ(r.get32(kOut + 20), r.get32(p + TC_SPLOWER));
    CHECK_EQ(r.get32(kOut + 24), r.get32(p + pr_GlobVec));
    CHECK_EQ(r.get32(p + pr_GlobVec), g_dos.bcpl_global_vector());
    CHECK_EQ(r.get32(kOut + 28), r.get32(r.base() + dl_A5));
    CHECK_EQ(r.get32(kOut + 32), r.get32(r.base() + dl_A6));
    CHECK_EQ(r.get32(r.get32(p + pr_SegList) << 2), 1u);
    const u32 cli = r.get32(p + pr_CLI) << 2;
    CHECK(r.read_bstr(r.get32(cli + cli_CommandName)) == "C:Entry");
    CHECK_EQ(r.get32(cli + cli_Module), 0u);  // cleared once unloaded
    // An argument line that does not fit.
    g_lines.clear();
    CHECK(!g_dos.run_command("C:Entry", std::string(Dos::kMaxArgs + 1, 'a').c_str(), result,
                             kBlocks));
    CHECK(logged_containing("argument line"));
    CHECK(g_dos.run_command("C:Entry", std::string(Dos::kMaxArgs, 'a').c_str(), result, kBlocks));
    // An argument line that already ends in a newline keeps just that one.
    CHECK(g_dos.run_command("C:Entry", "x\n", result, kBlocks));
    CHECK(r.read_str(r.get32(kOut)) == "x\n");
}

// A command that entered supervisor mode, on a supervisor stack of exec's
// or its own, ends on one A7 in user mode with its supervisor stack given
// back, so the next command starts as a fresh task does.
void a_command_that_banked_its_stacks_ends_on_one() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/TrapStack", trap_stack_command()});
    files.push_back({"C/SuperReturn", super_return_command()});
    Rig r(files);
    const u32 free_before = g_exec.avail_mem(0);
    for (const char* path : {"C:TrapStack", "C:SuperReturn"}) {
        u32 result = 1;
        CHECK(g_dos.run_command(path, "", result, kBlocks));
        CHECK_EQ(result, 0u);
        CHECK_EQ(r.cpu().banked, 0u);
        CHECK_EQ(r.cpu().ssp, 0u);
        CHECK_EQ(r.cpu().sr & 0xF700u, 0u);
        u32 lower = 0;
        u32 upper = 0;
        CHECK(!g_exec.supervisor_stack_of(0, lower, upper));
        CHECK_EQ(g_exec.avail_mem(0), free_before);
        result = 1;
        CHECK(g_dos.run_command("C:Entry", "one two", result, kBlocks));
        CHECK_EQ(result, 0u);
        const u32 sp = r.get32(kOut + 12);
        CHECK_EQ(r.get32(r.proc() + TC_SPUPPER), sp + 8);
    }
}

// A command starts with the floating-point unit of a new task, whatever the
// one before it left there: the exception of its last instruction waits for
// the next, which is not another command's.
void a_command_starts_with_a_clear_floating_point_unit() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Float", float_command()});
    files.push_back({"C/FloatTrap", float_trap_command()});
    files.push_back({"C/FloatCaller", float_caller_command()});
    Rig r(files);
    g_jit.set_cpu_model(m68k::CpuModel::M68040);
    for (const char* before : {"C:FloatTrap", "C:Hello", "C:FloatTrap", "C:FloatCaller"}) {
        u32 result = 1;
        CHECK(g_dos.run_command(before, "", result, kBlocks));
        // What cleans up after it starts without its exception too.
        CHECK_EQ(r.cpu().fpu.pending, 0u);
        CHECK_EQ(r.cpu().fpu.used, 0u);
        CHECK(g_dos.run_command("C:Float", "", result, kBlocks));
        CHECK_EQ(result, 7u);
    }
    // The one that ran a command found its own registers after it, and the
    // command a clear unit.
    CHECK_EQ(r.get32(kOut), 0x10u);
    CHECK_EQ(r.get32(kOut + 4), 100u);
    CHECK_EQ(r.get32(kOut + 8), 0u);
    CHECK_EQ(r.get32(kOut + 12), 0x7FFFFFFFu);

    // An exception the caller has waiting stays its own, however it runs
    // the command.
    const u32 command = r.str(kData, "C:Float");
    const u32 seglist = r.call(dos_lvo::LoadSeg, command);
    CHECK(seglist != 0);
    const u32 args = r.str(kData + 0x100, "");
    r.cpu().fpu.used = 1;
    r.cpu().fpu.fpcr = 0x410;
    r.cpu().fpu.pending = 50;
    CHECK_EQ(r.call(dos_lvo::RunCommand, seglist, 4096, args, 0), 7u);
    CHECK_EQ(r.call(dos_lvo::SystemTagList, command, 0), 7u);
    CHECK_EQ(r.call(dos_lvo::Execute, command, 0, 0), DOSTRUE);
    CHECK_EQ(r.cpu().fpu.used, 1u);
    CHECK_EQ(r.cpu().fpu.fpcr, 0x410u);
    CHECK_EQ(r.cpu().fpu.pending, 50u);
    r.cpu().fpu = {};
    g_jit.set_cpu_model(m68k::CpuModel::M68000);
}

void exit_ends_the_command() {
    Rig r;
    u32 result = 0;
    CHECK(g_dos.run_command("C:Exit", "", result, kBlocks));
    CHECK_EQ(result, 7u);
    CHECK_EQ(r.cpu().exit, ExitReason::None);
    // Exit with no command running ends the run, logged.
    g_lines.clear();
    CHECK_EQ(r.dos(dos_lvo::Exit), ExitReason::Halt);
    CHECK(logged("dos: Exit with no command running"));
}

void unknown_vector_ends_the_run() {
    Rig r;
    u32 result = 0;
    CHECK(!g_dos.run_command("C:Unknown", "", result, kBlocks));
    CHECK_EQ(r.cpu().exit, ExitReason::Unimplemented);
    CHECK(logged("dos: unimplemented LVO -162"));
    CHECK(logged_containing("C:Unknown"));
    // The last vector of the table, and one next to implemented ones.
    g_lines.clear();
    CHECK_EQ(r.dos(936), ExitReason::Unimplemented);  // CliInitRun
    CHECK(logged("dos: unimplemented LVO -936"));
    // The 3.2 vectors past the 3.1 table are there too: ScanStackToken,
    // the last, SelectError and a reserved one end the run as unknown.
    CHECK_EQ(r.dos(1158), ExitReason::Unimplemented);
    CHECK(logged("dos: unimplemented LVO -1158"));
    CHECK_EQ(r.dos(1140), ExitReason::Unimplemented);
    CHECK(logged("dos: unimplemented LVO -1140"));
    CHECK_EQ(r.dos(1002), ExitReason::Unimplemented);
    CHECK(logged("dos: unimplemented LVO -1002"));
}

void commands_that_cannot_run() {
    u32 result = 99;
    {
        Rig r;
        const auto before = r.chunks();
        CHECK(!g_dos.run_command("C:Missing", "", result, kBlocks));
        CHECK(logged_containing("C:Missing"));
        CHECK(!g_dos.run_command("LIBS:x", "", result, kBlocks));
        CHECK(!g_dos.run_command("C:Empty", "", result, kBlocks));
        CHECK(!g_dos.run_command("C", "", result, kBlocks));
        CHECK(!g_dos.run_command("Nowhere:Hello", "", result, kBlocks));
        CHECK_EQ(result, 99u);
        CHECK(r.chunks() == before);
    }
    {
        // A command that runs out of blocks.
        Asm a;
        a.label("loop").op({0x60FE});  // BRA.S loop
        Rig r({{"C/Spin", hunk_file(a.build())}});
        CHECK(!g_dos.run_command("C:Spin", "", result, 100));
        CHECK_EQ(r.cpu().exit, ExitReason::Budget);
        CHECK(logged_containing("Budget"));
    }
    {
        // A command that faults.
        Asm a;
        a.op({0x2038, 0x0001});  // MOVE.L $1.W,D0
        Rig r({{"C/Fault", hunk_file(a.build())}});
        CHECK(!g_dos.run_command("C:Fault", "", result, kBlocks));
        CHECK_EQ(r.cpu().exit, ExitReason::AddressError);
    }
}

// --- console --------------------------------------------------------------

void console_input_serves_the_arguments_once() {
    // Read(Input(), buf, 4) twice, then once more at the end, from 68000
    // code run as a command; the counts and the bytes are stored at kOut.
    Asm a;
    a.open_dos();
    for (u32 i = 0; i < 3; ++i) {
        a.dos(dos_lvo::Input).from_d0(1).move_l(kData + i * 16, 2).moveq(4, 3).dos(dos_lvo::Read);
        a.store_d0(kOut + i * 4);
    }
    a.moveq(0, 0).rts();
    Rig rr({{"C/Reader", hunk_file(a.build())}});
    u32 result = 1;
    CHECK(g_dos.run_command("C:Reader", "abcdef", result, kBlocks));
    CHECK_EQ(rr.get32(kOut), 4u);
    CHECK_EQ(rr.get32(kOut + 4), 3u);
    CHECK_EQ(rr.get32(kOut + 8), 0u);
    CHECK(rr.bytes(kData, 4) == text("abcd"));
    CHECK(rr.bytes(kData + 16, 3) == text("ef\n"));
    // Outside a command the console reads end of file.
    CHECK_EQ(rr.call(dos_lvo::Read, rr.call(dos_lvo::Input), kData, 10), 0u);
}

void console_output_functions() {
    Rig r;
    const u32 out = r.call(dos_lvo::Output);
    const u32 in = r.call(dos_lvo::Input);
    CHECK_EQ(out, r.get32(r.proc() + pr_COS));
    CHECK_EQ(in, r.get32(r.proc() + pr_CIS));

    r.str(kData, "hello");
    CHECK_EQ(r.call(dos_lvo::Write, out, kData, 5), 5u);
    CHECK_EQ(r.call(dos_lvo::Write, out, kData, 0), 0u);
    CHECK_EQ(r.call(dos_lvo::PutStr, kData), 0u);
    CHECK_EQ(r.call(dos_lvo::FPutC, out, 0x1255), 0x55u);  // the low byte
    CHECK_EQ(r.call(dos_lvo::FPuts, out, kData), 0u);
    CHECK_EQ(r.call(dos_lvo::Flush, out), DOSTRUE);
    // The input handle writes to the console too.
    CHECK_EQ(r.call(dos_lvo::Write, in, kData, 1), 1u);
    CHECK(g_console == "hellohello" + std::string(1, static_cast<char>(0x55)) + "helloh");

    // VPrintf and VFPrintf format as RawDoFmt does.
    g_console.clear();
    r.str(kData, "%s=%ld,%d,%lx,%c!");
    r.str(kData + 0x100, "n");
    r.put32(kData + 0x200, kData + 0x100);
    r.put32(kData + 0x204, 0xFFFFFFF6);  // -10
    r.put16(kData + 0x208, 7);
    r.put32(kData + 0x20A, 0xBEEF);
    r.put16(kData + 0x20E, 'z');
    CHECK_EQ(r.call(dos_lvo::VPrintf, kData, kData + 0x200), 15u);
    CHECK(g_console == "n=-10,7,BEEF,z!");
    g_console.clear();
    CHECK_EQ(r.call(dos_lvo::VFPrintf, out, kData, kData + 0x200), 15u);
    CHECK(g_console == "n=-10,7,BEEF,z!");
    // Long output goes through in pieces and is counted whole.
    g_console.clear();
    r.str(kData, "%300s|");
    r.put32(kData + 0x200, r.str(kData + 0x100, "x"));
    CHECK_EQ(r.call(dos_lvo::VPrintf, kData, kData + 0x200), 301u);
    CHECK_EQ(g_console.size(), 301u);
    CHECK(g_console.substr(298) == " x|");
    // The output of one format is capped at a MiB; past it VPrintf fails.
    g_console.clear();
    g_lines.clear();
    std::string many;
    for (u32 i = 0; i < 12; ++i) {
        many += "%99999d";
        r.put16(kData + 0x200 + 2 * i, 0);
    }
    r.str(kData, many);
    CHECK_EQ(as_signed(r.call(dos_lvo::VPrintf, kData, kData + 0x200)), -1);
    CHECK_EQ(g_console.size(), 1u << 20);
    CHECK(logged_containing("format output limit"));
}

// A patch on RawDoFmt formats what VPrintf and VFPrintf print.
void printf_goes_through_a_patched_raw_do_fmt() {
    Rig r;
    r.mark_formatted_text();
    r.str(kData, "%ld");
    r.put32(kData + 0x200, 9600);
    g_console.clear();
    CHECK_EQ(r.call(dos_lvo::VPrintf, kData, kData + 0x200), 5u);
    CHECK_EQ(r.call(dos_lvo::VFPrintf, r.call(dos_lvo::Output), kData, kData + 0x200), 5u);
    CHECK(g_console == "=9600=9600");
}

void select_input_and_output() {
    Rig r;
    const u32 out = r.call(dos_lvo::Output);
    const u32 in = r.call(dos_lvo::Input);
    r.str(kData, "*");
    const u32 star = r.call(dos_lvo::Open, kData, MODE_NEWFILE);
    CHECK(star != 0);
    CHECK_EQ(r.call(dos_lvo::SelectOutput, star), out);
    CHECK_EQ(r.call(dos_lvo::Output), star);
    CHECK_EQ(r.get32(r.proc() + pr_COS), star);
    CHECK_EQ(r.call(dos_lvo::SelectInput, star), in);
    CHECK_EQ(r.call(dos_lvo::Input), star);
    r.str(kData, "ok");
    CHECK_EQ(r.call(dos_lvo::PutStr, kData), 0u);
    CHECK(g_console == "ok");
    CHECK_EQ(r.call(dos_lvo::SelectOutput, out), star);
    CHECK_EQ(r.call(dos_lvo::SelectInput, in), star);
    CHECK_EQ(r.call(dos_lvo::Close, star), DOSTRUE);
    // CONSOLE: is the console too.
    r.str(kData, "console:");
    CHECK(r.call(dos_lvo::Open, kData, MODE_OLDFILE) != 0);
}

void get_current_dir_returns_the_lock_itself() {
    Rig r;
    CHECK_EQ(r.call(dos_lvo::GetCurrentDir), r.get32(r.proc() + pr_CurrentDir));
    r.str(kData, "RAM:");
    const u32 lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(lock != 0);
    const u32 old = r.call(dos_lvo::CurrentDir, lock);
    // The current directory's own lock, not a copy.
    CHECK_EQ(r.call(dos_lvo::GetCurrentDir), lock);
    // 0 is the boot volume's root and no error.
    CHECK_EQ(r.call(dos_lvo::CurrentDir, 0), lock);
    r.set_io_err(205);
    CHECK_EQ(r.call(dos_lvo::GetCurrentDir), 0u);
    CHECK_EQ(r.io_err(), 205u);
    CHECK_EQ(r.call(dos_lvo::CurrentDir, old), 0u);
    CHECK_EQ(r.call(dos_lvo::GetCurrentDir), old);
    r.call(dos_lvo::UnLock, lock);
}

void error_output_is_the_error_stream_or_output() {
    Rig r;
    const u32 out = r.call(dos_lvo::Output);
    CHECK_EQ(r.get32(r.proc() + pr_CES), 0u);
    CHECK_EQ(r.call(dos_lvo::ErrorOutput), out);
    // With no error stream it follows Output() as it changes.
    r.str(kData, "*");
    const u32 star = r.call(dos_lvo::Open, kData, MODE_NEWFILE);
    CHECK(star != 0);
    CHECK_EQ(r.call(dos_lvo::SelectOutput, star), out);
    CHECK_EQ(r.call(dos_lvo::ErrorOutput), star);
    CHECK_EQ(r.call(dos_lvo::SelectOutput, out), star);
    CHECK_EQ(r.call(dos_lvo::Close, star), DOSTRUE);
    // A set error stream comes back as it is, unchecked, and IoErr stays.
    r.put32(r.proc() + pr_CES, 0x1234);
    r.set_io_err(205);
    CHECK_EQ(r.call(dos_lvo::ErrorOutput), 0x1234u);
    CHECK_EQ(r.io_err(), 205u);
    CHECK_EQ(r.call(dos_lvo::Output), out);
    // Neither stream set: 0.
    r.put32(r.proc() + pr_CES, 0);
    r.put32(r.proc() + pr_COS, 0);
    CHECK_EQ(r.call(dos_lvo::ErrorOutput), 0u);
    r.put32(r.proc() + pr_COS, out);
}

void set_mode_on_the_console() {
    Rig r;
    CHECK_EQ(r.call(dos_lvo::SetMode, r.call(dos_lvo::Input), 1), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::SetMode, r.call(dos_lvo::Input), 0), DOSTRUE);
    r.str(kData, "C:Echo");
    const u32 fh = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK_EQ(r.call(dos_lvo::SetMode, fh, 1), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_ACTION_NOT_KNOWN);
    g_lines.clear();
    CHECK_EQ(r.call(dos_lvo::SetMode, 0, 1), DOSFALSE);
    CHECK(logged_containing("dos: SetMode on a bad file handle"));
}

void output_to_bad_handles() {
    Rig r;
    r.str(kData, "x");
    g_lines.clear();
    // A handle dos never made: a failed write, logged, nothing printed.
    CHECK_EQ(as_signed(r.call(dos_lvo::Write, (kData + 0x100) >> 2, kData, 1)), -1);
    CHECK(logged_containing("dos: Write to a bad file handle"));
    CHECK_EQ(as_signed(r.call(dos_lvo::FPutC, 0, 'a')), -1);
    CHECK_EQ(as_signed(r.call(dos_lvo::FPuts, 0x3FFFFFFF, kData)), -1);
    CHECK_EQ(as_signed(r.call(dos_lvo::VFPrintf, 1, kData, kData)), -1);
    CHECK_EQ(as_signed(r.call(dos_lvo::Read, 0, kData, 1)), -1);
    // An Output() that is not a handle.
    r.put32(r.proc() + pr_COS, 12345);
    CHECK(r.call(dos_lvo::PutStr, kData) != 0);
    CHECK(g_console.empty());
    // A bad buffer ends the run.
    r.put32(r.proc() + pr_COS, r.get32(r.proc() + pr_CIS));
    r.cpu().d[1] = r.call(dos_lvo::Output);
    r.cpu().d[2] = kTestGuestBytes - 2;
    r.cpu().d[3] = 4;
    CHECK_EQ(r.dos(dos_lvo::Write), ExitReason::BusError);
    // A negative length writes nothing.
    CHECK_EQ(as_signed(r.call(dos_lvo::Write, r.call(dos_lvo::Output), kData, 0xFFFFFFFF)), -1);
    // A string that runs to the end of memory is printed up to there.
    g_console.clear();
    r.str(kTestGuestBytes - 3, "ab");
    r.put8(kTestGuestBytes - 1, 'c');
    r.cpu().d[1] = kTestGuestBytes - 3;
    CHECK_EQ(r.dos(dos_lvo::PutStr), ExitReason::BusError);
    CHECK_EQ(r.cpu().fault_addr, kTestGuestBytes);
    CHECK(g_console == "abc");
}

// --- errors -------------------------------------------------------------

void io_err_and_faults() {
    Rig r;
    r.set_io_err(205);
    CHECK_EQ(r.io_err(), 205u);
    CHECK_EQ(r.get32(r.proc() + pr_Result2), 205u);
    CHECK_EQ(r.call(dos_lvo::SetIoErr, 0), 205u);
    CHECK_EQ(r.io_err(), 0u);

    // Fault: header, ": ", message, cut to the buffer.
    r.str(kData, "Copy");
    CHECK_EQ(r.call(dos_lvo::Fault, 205, kData, kData + 0x100, 80), 31u);
    CHECK(r.read_str(kData + 0x100) == "Copy: no such file or directory");
    CHECK_EQ(r.call(dos_lvo::Fault, 118, 0, kData + 0x100, 80), 25u);
    CHECK(r.read_str(kData + 0x100) == "wrong number of arguments");
    CHECK_EQ(r.call(dos_lvo::Fault, 205, kData, kData + 0x100, 7), 6u);
    CHECK(r.read_str(kData + 0x100) == "Copy: ");
    r.put8(kData + 0x100, 0xEE);
    CHECK_EQ(r.call(dos_lvo::Fault, 205, kData, kData + 0x100, 0), 0u);
    CHECK_EQ(r.get8(kData + 0x100), 0xEEu);
    CHECK_EQ(r.call(dos_lvo::Fault, 999, 0, kData + 0x100, 80), 9u);
    CHECK(r.read_str(kData + 0x100) == "Error 999");
    CHECK_EQ(r.call(dos_lvo::Fault, 0, kData, kData + 0x100, 80), 0u);
    CHECK(r.read_str(kData + 0x100).empty());
    // Every code dos itself sets has a message.
    for (u32 code : {103u, 114u, 115u, 116u, 117u, 118u, 119u, 120u, 121u, 205u, 209u, 210u,
                     211u, 212u, 214u, 218u, 219u, 225u, 232u, 235u}) {
        r.call(dos_lvo::Fault, code, 0, kData + 0x100, 80);
        CHECK(r.read_str(kData + 0x100).rfind("Error ", 0) != 0);
    }

    // PrintFault prints to Output() and leaves the code in IoErr.
    CHECK_EQ(r.call(dos_lvo::PrintFault, 214, kData), DOSTRUE);
    CHECK(g_console == "Copy: volume is read-only\n");
    CHECK_EQ(r.io_err(), 214u);
    g_console.clear();
    CHECK_EQ(r.call(dos_lvo::PrintFault, 116, 0), DOSTRUE);
    CHECK(g_console == "mandatory argument not given\n");
    g_console.clear();
    CHECK_EQ(r.call(dos_lvo::PrintFault, 0, kData), DOSTRUE);
    CHECK(g_console.empty());

    // Bad pointers end the run.
    r.cpu().d[1] = 205;
    r.cpu().d[2] = 0;
    r.cpu().d[3] = kTestGuestBytes - 4;
    r.cpu().d[4] = 80;
    CHECK_EQ(r.dos(dos_lvo::Fault), ExitReason::BusError);
    r.cpu().d[1] = 205;
    r.cpu().d[2] = kTestGuestBytes;
    CHECK_EQ(r.dos(dos_lvo::PrintFault), ExitReason::BusError);
}

void get_var_finds_nothing() {
    Rig r;
    r.str(kData, "Language");
    r.put8(kData + 0x100, 0xEE);
    CHECK_EQ(as_signed(r.call(dos_lvo::GetVar, kData, kData + 0x100, 32, 0)), -1);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_NOT_FOUND);
    CHECK_EQ(r.get8(kData + 0x100), 0u);
    CHECK_EQ(as_signed(r.call(dos_lvo::GetVar, kData, 0, 0, 0)), -1);
}

// GetVar into kData + 0x100 with 0xEE beyond what it writes.
i32 get_var(Rig& r, const std::string& name, u32 size, u32 flags = 0) {
    r.str(kData, name);
    for (u32 i = 0; i < 64; ++i) {
        r.put8(kData + 0x100 + i, 0xEE);
    }
    return as_signed(r.call(dos_lvo::GetVar, kData, kData + 0x100, size, flags));
}

// SetVar of the text in kData + 0x200, its length or -1 as given.
u32 set_var(Rig& r, const std::string& name, const std::string& value, u32 flags = 0,
            u32 size = 0xFFFFFFFF) {
    r.str(kData, name);
    r.str(kData + 0x200, value);
    return r.call(dos_lvo::SetVar, kData, kData + 0x200, size, flags);
}

// The names on pr_LocalVars, in order, with their types.
std::vector<std::pair<std::string, u32>> local_vars(Rig& r) {
    std::vector<std::pair<std::string, u32>> out;
    const u32 list = r.proc() + pr_LocalVars;
    for (u32 n = r.get32(list + LH_HEAD); r.get32(n + LN_SUCC) != 0 && out.size() < 100;
         n = r.get32(n + LN_SUCC)) {
        out.emplace_back(r.read_str(r.get32(n + LN_NAME)), r.get8(n + LN_TYPE));
    }
    return out;
}

void local_variables() {
    Rig r;
    const auto before = r.chunks();
    CHECK_EQ(set_var(r, "Planet", "Mars"), DOSTRUE);
    CHECK(g_lines.empty());
    CHECK_EQ(get_var(r, "planet", 32), 4);
    CHECK(r.read_str(kData + 0x100) == "Mars");
    CHECK_EQ(r.io_err(), 4u);
    CHECK_EQ(get_var(r, "PLANET", 32, GVF_LOCAL_ONLY), 4);

    // The node is a LocalVar on the Process's list.
    const u32 node = r.get32(r.proc() + pr_LocalVars + LH_HEAD);
    CHECK(r.read_str(r.get32(node + LN_NAME)) == "Planet");
    CHECK_EQ(r.get8(node + LN_TYPE), LV_VAR);
    CHECK_EQ(r.get32(node + lv_Len), 4u);
    CHECK(r.bytes(r.get32(node + lv_Value), 4) == text("Mars"));
    CHECK_EQ(r.get32(node + LN_SUCC), r.proc() + pr_LocalVars + LH_TAIL);

    // A short buffer takes what fits and a NUL; IoErr is the whole size.
    CHECK_EQ(set_var(r, "planet", "Jupiter"), DOSTRUE);
    CHECK_EQ(local_vars(r).size(), 1u);
    CHECK_EQ(get_var(r, "Planet", 4), 3);
    CHECK(r.read_str(kData + 0x100) == "Jup");
    CHECK_EQ(r.get8(kData + 0x104), 0xEEu);
    CHECK_EQ(r.io_err(), 7u);
    CHECK_EQ(get_var(r, "Planet", 4, GVF_DONT_NULL_TERM), 4);
    CHECK(r.bytes(kData + 0x100, 5) == (std::vector<u8>{'J', 'u', 'p', 'i', 0xEE}));
    CHECK_EQ(get_var(r, "Planet", 1), 0);
    CHECK_EQ(r.get8(kData + 0x100), 0u);

    // A newline ends the value unless it is binary; the size is given.
    CHECK_EQ(set_var(r, "Two", "one\ntwo", 0, 7), DOSTRUE);
    CHECK_EQ(get_var(r, "two", 32), 3);
    CHECK(r.read_str(kData + 0x100) == "one");
    CHECK_EQ(r.io_err(), 7u);
    CHECK_EQ(get_var(r, "two", 32, GVF_BINARY_VAR), 7);
    CHECK(r.read_str(kData + 0x100) == "one\ntwo");
    CHECK_EQ(set_var(r, "Part", "abcdef", 0, 2), DOSTRUE);
    CHECK_EQ(get_var(r, "Part", 32), 2);
    CHECK(r.read_str(kData + 0x100) == "ab");
    CHECK_EQ(set_var(r, "Empty", "", 0, 0), DOSTRUE);
    CHECK_EQ(get_var(r, "Empty", 32), 0);
    CHECK_EQ(r.get8(kData + 0x100), 0u);

    // An alias is another type of the same name.
    CHECK_EQ(set_var(r, "Planet", "Venus", LV_ALIAS), DOSTRUE);
    CHECK_EQ(get_var(r, "Planet", 32), 7);
    CHECK_EQ(get_var(r, "Planet", 32, LV_ALIAS), 5);
    CHECK(r.read_str(kData + 0x100) == "Venus");
    CHECK((local_vars(r) == std::vector<std::pair<std::string, u32>>{
                                {"Planet", LV_VAR}, {"Two", LV_VAR}, {"Part", LV_VAR},
                                {"Empty", LV_VAR}, {"Planet", LV_ALIAS}}));
    // A node marked LVF_IGNORE is passed over.
    const u32 alias = r.get32(r.proc() + pr_LocalVars + LH_TAILPRED);
    r.put8(alias + LN_TYPE, LV_ALIAS | LVF_IGNORE);
    CHECK_EQ(get_var(r, "Planet", 32, LV_ALIAS), -1);
    r.put8(alias + LN_TYPE, LV_ALIAS);

    // GVF_GLOBAL_ONLY does not see local variables.
    CHECK_EQ(get_var(r, "Planet", 32, GVF_GLOBAL_ONLY), -1);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_NOT_FOUND);
    CHECK_EQ(r.get8(kData + 0x100), 0u);

    // A null buffer deletes, and every block goes back to exec.
    for (const char* name : {"planet", "TWO", "Part", "Empty"}) {
        r.str(kData, name);
        CHECK_EQ(r.call(dos_lvo::SetVar, kData, 0, 0, 0), DOSTRUE);
    }
    r.str(kData, "Planet");
    CHECK_EQ(r.call(dos_lvo::SetVar, kData, 0, 0, LV_ALIAS), DOSTRUE);
    CHECK(local_vars(r).empty());
    CHECK(r.chunks() == before);
    CHECK_EQ(r.call(dos_lvo::SetVar, kData, 0, 0, 0), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_NOT_FOUND);
    CHECK_EQ(get_var(r, "Planet", 32), -1);
    CHECK(g_lines.empty());
}

void variable_arguments_are_checked() {
    Rig r;
    CHECK_EQ(set_var(r, "Name", "value"), DOSTRUE);
    // No buffer or no room: ERROR_BAD_NUMBER, and nothing written.
    r.str(kData, "Name");
    CHECK_EQ(as_signed(r.call(dos_lvo::GetVar, kData, 0, 32, 0)), -1);
    CHECK_EQ(r.io_err(), ERROR_BAD_NUMBER);
    CHECK_EQ(get_var(r, "Name", 0), -1);
    CHECK_EQ(r.io_err(), ERROR_BAD_NUMBER);
    CHECK_EQ(get_var(r, "Name", 0x80000000), -1);
    CHECK_EQ(r.get8(kData + 0x100), 0xEEu);
    // No name, or one too long.
    CHECK_EQ(as_signed(r.call(dos_lvo::GetVar, 0, kData + 0x100, 32, 0)), -1);
    CHECK_EQ(r.io_err(), ERROR_REQUIRED_ARG_MISSING);
    CHECK_EQ(r.call(dos_lvo::SetVar, 0, kData + 0x200, 1, 0), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_REQUIRED_ARG_MISSING);
    const std::string long_name(300, 'n');
    CHECK_EQ(set_var(r, long_name, "x"), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_INVALID_COMPONENT_NAME);
    CHECK_EQ(get_var(r, long_name, 32), -1);
    CHECK_EQ(r.io_err(), ERROR_INVALID_COMPONENT_NAME);
    // Bad pointers end the run.
    r.str(kData, "Name");
    r.cpu().d[1] = kData;
    r.cpu().d[2] = kTestGuestBytes - 2;
    r.cpu().d[3] = 4;
    r.cpu().d[4] = 0;
    CHECK_EQ(r.dos(dos_lvo::SetVar), ExitReason::BusError);
    r.cpu().d[1] = kTestGuestBytes;
    r.cpu().d[2] = kData + 0x100;
    r.cpu().d[3] = 32;
    CHECK_EQ(r.dos(dos_lvo::GetVar), ExitReason::BusError);
    // A list that loops is walked a bounded number of steps.
    const u32 list = r.proc() + pr_LocalVars;
    const u32 node = r.get32(list + LH_HEAD);
    r.put32(node + LN_SUCC, node);
    CHECK_EQ(get_var(r, "Other", 32), -1);
    CHECK(logged("dos: the local variable list has no end"));
}

void str_to_long() {
    Rig r;
    const struct {
        const char* text;
        i32 taken;
        u32 value;
    } cases[] = {
        {"1234", 4, 1234},        {"  \t42 rest", 5, 42},   {"-17", 3, 0xFFFFFFEF},
        {"+8x", 2, 8},            {"007", 3, 7},            {"", -1, 0},
        {"   ", -1, 0},           {"-", -1, 0},             {"x12", -1, 0},
        {"- 5", -1, 0},           {"4294967297", 10, 1},    {"2147483648", 10, 0x80000000},
    };
    for (const auto& c : cases) {
        r.str(kData, c.text);
        r.put32(kData + 0x100, 0xDEADBEEF);
        CHECK_EQ(as_signed(r.call(dos_lvo::StrToLong, kData, kData + 0x100)), c.taken);
        CHECK_EQ(r.get32(kData + 0x100), c.value);
    }
    r.str(kData, "12");
    r.cpu().d[1] = kData;
    r.cpu().d[2] = kData + 0x101;
    CHECK_EQ(r.dos(dos_lvo::StrToLong), ExitReason::AddressError);
    r.put8(kTestGuestBytes - 1, '5');
    r.cpu().d[1] = kTestGuestBytes - 1;
    r.cpu().d[2] = kData + 0x100;
    CHECK_EQ(r.dos(dos_lvo::StrToLong), ExitReason::BusError);
}

void time_and_waiting() {
    Rig r;
    for (u32 i = 0; i < 12; ++i) {
        r.put8(kData + i, 0xEE);
    }
    CHECK_EQ(r.call(dos_lvo::DateStamp, kData), kData);
    for (u32 i = 0; i < 12; ++i) {
        CHECK_EQ(r.get8(kData + i), 0u);
    }
    r.call(dos_lvo::Delay, 50);
    CHECK_EQ(r.call(dos_lvo::WaitForChar, r.call(dos_lvo::Input), 1000000), DOSFALSE);
    r.cpu().d[1] = 1;
    CHECK_EQ(r.dos(dos_lvo::DateStamp), ExitReason::AddressError);
}

// --- files ----------------------------------------------------------------

void open_read_seek_close() {
    Rig r;
    const std::vector<u8> echo = echo_bytes();
    r.str(kData, "C:Echo");
    const u32 fh = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK(fh != 0);
    const u32 at = handle_at(fh);
    CHECK_EQ(r.get32(at + fh_Interactive), 0u);
    CHECK_EQ(r.call(dos_lvo::Read, fh, kData + 0x100, 600), 600u);
    CHECK(r.bytes(kData + 0x100, 600) == std::vector<u8>(echo.begin(), echo.begin() + 600));
    // Seek returns the old position.
    CHECK_EQ(r.call(dos_lvo::Seek, fh, 10, OFFSET_BEGINNING), 600u);
    CHECK_EQ(r.call(dos_lvo::Read, fh, kData + 0x100, 4), 4u);
    CHECK(r.bytes(kData + 0x100, 4) == std::vector<u8>(echo.begin() + 10, echo.begin() + 14));
    CHECK_EQ(r.call(dos_lvo::Seek, fh, 0xFFFFFFFE, OFFSET_CURRENT), 14u);
    CHECK_EQ(r.call(dos_lvo::Read, fh, kData + 0x100, 1), 1u);
    CHECK_EQ(r.get8(kData + 0x100), echo[12]);
    CHECK_EQ(r.call(dos_lvo::Seek, fh, 0xFFFFFFFC, OFFSET_END), 13u);
    CHECK_EQ(r.call(dos_lvo::Read, fh, kData + 0x100, 100), 4u);  // up to the end
    CHECK(r.bytes(kData + 0x100, 4) == std::vector<u8>(echo.end() - 4, echo.end()));
    // Reads past the end give 0.
    CHECK_EQ(r.call(dos_lvo::Read, fh, kData + 0x100, 100), 0u);
    CHECK_EQ(r.call(dos_lvo::Seek, fh, 1000, OFFSET_BEGINNING), 1000u);
    CHECK_EQ(r.call(dos_lvo::Read, fh, kTestGuestBytes - 1, 100), 0u);  // nothing to read: no fault
    // A position outside the file fails and stays where it was.
    CHECK_EQ(as_signed(r.call(dos_lvo::Seek, fh, 1001, OFFSET_BEGINNING)), -1);
    CHECK_EQ(r.io_err(), ERROR_SEEK_ERROR);
    CHECK_EQ(as_signed(r.call(dos_lvo::Seek, fh, 0xFFFFFFFF, OFFSET_BEGINNING)), -1);
    CHECK_EQ(as_signed(r.call(dos_lvo::Seek, fh, 0, 5)), -1);
    CHECK_EQ(r.call(dos_lvo::Seek, fh, 0, OFFSET_CURRENT), 1000u);
    // A read into memory that ends before the bytes do.
    r.call(dos_lvo::Seek, fh, 0, OFFSET_BEGINNING);
    r.cpu().d[1] = fh;
    r.cpu().d[2] = kTestGuestBytes - 2;
    r.cpu().d[3] = 4;
    CHECK_EQ(r.dos(dos_lvo::Read), ExitReason::BusError);
    // The volume is read-only.
    CHECK_EQ(as_signed(r.call(dos_lvo::Write, fh, kData, 1)), -1);
    CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);
    CHECK_EQ(as_signed(r.call(dos_lvo::FPutC, fh, 'a')), -1);
    CHECK_EQ(r.call(dos_lvo::Close, fh), DOSTRUE);

    // Missing files, directories, and files that would be written.
    r.str(kData, "C:Missing");
    CHECK_EQ(r.call(dos_lvo::Open, kData, MODE_OLDFILE), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_NOT_FOUND);
    r.str(kData, "C:");
    CHECK_EQ(r.call(dos_lvo::Open, kData, MODE_OLDFILE), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_WRONG_TYPE);
    r.str(kData, "C:Echo");
    CHECK_EQ(r.call(dos_lvo::Open, kData, MODE_NEWFILE), 0u);
    CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);
    CHECK_EQ(r.call(dos_lvo::Open, kData, MODE_READWRITE), 0u);
    CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);
    r.str(kData, "C:New");
    CHECK_EQ(r.call(dos_lvo::Open, kData, MODE_NEWFILE), 0u);
    CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);
    r.str(kData, "C:Echo");
    CHECK_EQ(r.call(dos_lvo::Open, kData, 42), 0u);
    CHECK_EQ(r.io_err(), ERROR_ACTION_NOT_KNOWN);
    // The console does not seek.
    CHECK_EQ(as_signed(r.call(dos_lvo::Seek, r.call(dos_lvo::Output), 0, OFFSET_BEGINNING)), -1);
    CHECK_EQ(r.io_err(), ERROR_ACTION_NOT_KNOWN);
}

void paths_resolve_like_amigados() {
    Rig r;
    struct Case {
        const char* path;
        u32 error;  // 0: opens
    };
    const Case cases[] = {
        {"C:Echo", 0},
        {"c:ECHO", 0},
        {"SYS:C/Echo", 0},
        {"sys:c/echo", 0},
        {"HombreTest:C/Echo", 0},
        {"hombretest:C/Echo", 0},
        {":C/Echo", 0},
        {"C/Echo", 0},                // relative to the root
        {"Devs/Sub/Deep", 0},
        {"Devs/Sub//Sub/Deep", 0},     // "//" goes up one level
        {"C:/S/Startup-Sequence", 0},  // a leading '/' goes up from C
        {"S:Startup-Sequence", 0},
        {"LIBS:x.library", 0},
        {"C:Echo/x", ERROR_OBJECT_WRONG_TYPE},
        {"/C/Echo", ERROR_OBJECT_NOT_FOUND},  // nothing above the root
        {"Other:C/Echo", ERROR_DEVICE_NOT_MOUNTED},
        {"Work:x", ERROR_DEVICE_NOT_MOUNTED},
        {"C:Ec:ho", ERROR_INVALID_COMPONENT_NAME},
        {"C:0123456789012345678901234567890", ERROR_INVALID_COMPONENT_NAME},
        {"0123456789012345678901234567890:x", ERROR_DEVICE_NOT_MOUNTED},
        {"", ERROR_OBJECT_WRONG_TYPE},  // the root itself
    };
    for (const Case& c : cases) {
        r.str(kData, c.path);
        r.set_io_err(0);
        const u32 fh = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
        if (c.error == 0) {
            CHECK(fh != 0);
            CHECK_EQ(r.call(dos_lvo::Close, fh), DOSTRUE);
        } else {
            CHECK_EQ(fh, 0u);
            CHECK_EQ(r.io_err(), c.error);
        }
    }
    // A path of 30-character names longer than dos keeps.
    std::string deep;
    while (deep.size() < Dos::kMaxPath + 40) {
        deep += "abcdefghijklmnopqrstuvwxyz0123/";
    }
    r.str(kData, deep);
    CHECK_EQ(r.call(dos_lvo::Open, kData, MODE_OLDFILE), 0u);
    CHECK_EQ(r.io_err(), ERROR_INVALID_COMPONENT_NAME);
    // A name longer than dos reads.
    r.str(kData, std::string(2000, 'a'));
    CHECK_EQ(r.call(dos_lvo::Open, kData, MODE_OLDFILE), 0u);
    CHECK_EQ(r.io_err(), ERROR_INVALID_COMPONENT_NAME);
    // A name pointer out of reach.
    r.cpu().d[1] = kTestGuestBytes;
    r.cpu().d[2] = MODE_OLDFILE;
    CHECK_EQ(r.dos(dos_lvo::Open), ExitReason::BusError);
}

// With the 68000's 24-bit mask a pointer with flags in its top byte reaches
// what its low 24 bits reach, in dos's natives as in translated code.
void high_byte_pointers_reach_their_24_bit_alias() {
    Rig r;
    g_jit.set_address_mask(0x00FFFFFF);
    const u32 out = r.call(dos_lvo::Output);
    r.str(kData, "hello");
    CHECK_EQ(r.call(dos_lvo::Write, out, 0x80000000 | kData, 5), 5u);
    CHECK_EQ(r.call(dos_lvo::PutStr, 0xFF000000 | kData), 0u);
    r.str(kData + 0x100, "%s!");
    r.put32(kData + 0x200, 0x40000000 | kData);
    CHECK_EQ(r.call(dos_lvo::VPrintf, 0x80000000 | (kData + 0x100), 0x01000000 | (kData + 0x200)),
             6u);
    CHECK(g_console == "hellohellohello!");

    // Open and Read through tagged pointers.
    r.str(kData, "C:Echo");
    const u32 fh = r.call(dos_lvo::Open, 0x80000000 | kData, MODE_OLDFILE);
    CHECK(fh != 0);
    for (u32 i = 0; i < 8; ++i) {
        r.put8(kData + 0x300 + i, 0xEE);
    }
    CHECK_EQ(r.call(dos_lvo::Read, fh, 0x80000000 | (kData + 0x300), 4), 4u);
    const std::vector<u8> echo = echo_bytes();
    CHECK(r.bytes(kData + 0x300, 4) == std::vector<u8>(echo.begin(), echo.begin() + 4));
    CHECK_EQ(r.get8(kData + 0x304), 0xEEu);
    CHECK_EQ(r.call(dos_lvo::Close, fh), DOSTRUE);

    // ReadArgs: template, array, RDArgs and its buffer all tagged.
    r.str(kTemplate, "FROM/A,TO");
    const u32 rda = kData + 0x800;
    for (u32 j = 0; j < RDA_SIZEOF; ++j) {
        r.put8(rda + j, 0);
    }
    const std::string line = "a b\n";
    r.str(kData + 0x1000, line);
    r.put32(rda + CS_Buffer, 0x80000000 | (kData + 0x1000));
    r.put32(rda + CS_Length, static_cast<u32>(line.size()));
    const u32 got =
        r.call(dos_lvo::ReadArgs, 0x80000000 | kTemplate, 0x80000000 | kArray, 0x80000000 | rda);
    CHECK_EQ(got, 0x80000000 | rda);
    CHECK(r.read_str(r.get32(kArray)) == "a");
    CHECK(r.read_str(r.get32(kArray + 4)) == "b");
    r.call(dos_lvo::FreeArgs, got);

    // A read that runs past the end of memory still faults, at the first
    // byte outside, as the pointer was given.
    r.str(kData, "C:Echo");
    r.cpu().d[1] = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    r.cpu().d[2] = 0x80000000 | (kTestGuestBytes - 2);
    r.cpu().d[3] = 8;
    CHECK_EQ(r.dos(dos_lvo::Read), ExitReason::BusError);
    CHECK_EQ(r.cpu().fault_addr, 0x80000000 | kTestGuestBytes);
}

void a_file_handle_there_is_no_memory_for_is_refused() {
    Rig r;
    r.str(kData, "C:Echo");
    r.str(kData + 0x200, "*");
    std::vector<u32> handles;
    {
        const FailingMemory none(0);
        // The handles dos starts with take no memory.
        for (u32 fh = r.call(dos_lvo::Open, kData, MODE_OLDFILE); fh != 0;
             fh = r.call(dos_lvo::Open, kData, MODE_OLDFILE)) {
            handles.push_back(fh);
            CHECK(handles.size() < Dos::kBlockHandles);
        }
        CHECK_EQ(handles.size(), Dos::kBlockHandles - 2);
        CHECK_EQ(r.io_err(), ERROR_NO_FREE_STORE);
        CHECK(logged("dos: no memory for another file handle"));
        // The console takes a slot too.
        g_lines.clear();
        CHECK_EQ(r.call(dos_lvo::Open, kData + 0x200, MODE_NEWFILE), 0u);
        CHECK_EQ(r.io_err(), ERROR_NO_FREE_STORE);
        CHECK(logged("dos: no memory for another file handle"));
    }
    // Each handle reads on its own.
    CHECK_EQ(r.call(dos_lvo::Read, handles[0], kData + 0x100, 10), 10u);
    CHECK_EQ(r.call(dos_lvo::Read, handles[1], kData + 0x100, 1), 1u);
    CHECK_EQ(r.get8(kData + 0x100), echo_bytes()[0]);
    CHECK_EQ(r.call(dos_lvo::Close, handles[3]), DOSTRUE);
    const u32 again = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK_EQ(handle_at(again), handle_at(handles[3]));
    CHECK(again != handles[3]);  // a new generation

    // Closing what is not open is logged and ignored.
    g_lines.clear();
    CHECK_EQ(r.call(dos_lvo::Close, again), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::Close, again), DOSFALSE);
    CHECK(logged_containing("dos: Close of a bad file handle"));
    CHECK_EQ(r.call(dos_lvo::Close, again + 1), DOSFALSE);  // inside a FileHandle
    CHECK_EQ(r.call(dos_lvo::Close, 0x3FFFFFFF), DOSFALSE);
    CHECK_EQ(r.call(dos_lvo::Close, 0xFFFFFFFF), DOSFALSE);
    CHECK_EQ(r.call(dos_lvo::Close, 0), DOSTRUE);  // Close(0) does nothing
    // A closed handle reads nothing.
    CHECK_EQ(as_signed(r.call(dos_lvo::Read, again, kData + 0x100, 1)), -1);
    // Closing the console leaves it working.
    const u32 out = r.call(dos_lvo::Output);
    CHECK_EQ(r.call(dos_lvo::Close, out), DOSTRUE);
    r.str(kData, "still");
    CHECK_EQ(r.call(dos_lvo::PutStr, kData), 0u);
    CHECK(g_console == "still");
    // The guest scribbling over a FileHandle changes nothing dos relies on.
    for (u32 i = 0; i < fh_SIZEOF; i += 4) {
        r.put32(handle_at(handles[0]) + i, 0xDEADBEEF);
    }
    CHECK_EQ(r.call(dos_lvo::Read, handles[0], kData + 0x100, 2), 2u);
    CHECK_EQ(r.get8(kData + 0x100), echo_bytes()[10]);
}

void ffs_volumes_read_too() {
    Rig r(standard_files(), true);
    r.str(kData, "C:Echo");
    const u32 fh = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK(fh != 0);
    CHECK_EQ(r.call(dos_lvo::Read, fh, kData + 0x100, 1000), 1000u);
    CHECK(r.bytes(kData + 0x100, 1000) == echo_bytes());
    u32 result = 0;
    CHECK(g_dos.run_command("C:Hello", "", result, kBlocks));
    CHECK(g_console == "hi\n");
}

// --- locks ----------------------------------------------------------------

void locks_and_the_current_directory() {
    Rig r;
    r.str(kData, "C:");
    const u32 c = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(c != 0);
    const u32 at = c << 2;
    CHECK_EQ(r.get32(at + fl_Access), SHARED_LOCK);
    CHECK(r.get32(at + fl_Key) != 0);
    CHECK(r.get32(at + fl_Task) != 0);
    CHECK_EQ(r.get32(at + fl_Volume) << 2,
             r.get32((r.get32(r.get32(r.base() + dl_Root) + rn_Info) << 2) + di_DevInfo) << 2);
    // CurrentDir returns the old directory; relative names follow it.
    CHECK_EQ(r.call(dos_lvo::CurrentDir, c), 0u);
    CHECK_EQ(r.get32(r.proc() + pr_CurrentDir), c);
    r.str(kData, "Echo");
    u32 fh = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK(fh != 0);
    r.call(dos_lvo::Close, fh);
    r.str(kData, "/S/Startup-Sequence");
    fh = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK(fh != 0);
    r.call(dos_lvo::Close, fh);
    u32 result = 0;
    CHECK(g_dos.run_command("Hello", "", result, kBlocks));  // LoadSeg follows it too
    // DupLock gives a second lock on the same object.
    const u32 dup = r.call(dos_lvo::DupLock, c);
    CHECK(dup != 0);
    CHECK(dup != c);
    CHECK_EQ(r.get32((dup << 2) + fl_Key), r.get32(at + fl_Key));
    CHECK_EQ(r.call(dos_lvo::DupLock, 0), 0u);
    CHECK_EQ(r.call(dos_lvo::CurrentDir, dup), c);
    r.call(dos_lvo::UnLock, c);
    r.str(kData, "Echo");
    fh = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK(fh != 0);
    r.call(dos_lvo::Close, fh);
    // A current directory that is not a lock.
    r.call(dos_lvo::CurrentDir, c);  // unlocked above
    CHECK_EQ(r.call(dos_lvo::Open, kData, MODE_OLDFILE), 0u);
    CHECK_EQ(r.io_err(), ERROR_INVALID_LOCK);
    r.call(dos_lvo::CurrentDir, 0x12345);
    CHECK_EQ(r.call(dos_lvo::Open, kData, MODE_OLDFILE), 0u);
    CHECK_EQ(r.io_err(), ERROR_INVALID_LOCK);
    // Absolute names do not care.
    r.str(kData, "C:Echo");
    fh = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK(fh != 0);
    r.call(dos_lvo::Close, fh);
    r.call(dos_lvo::CurrentDir, 0);

    // Lock of files, of missing objects, and of "" (the current directory).
    r.str(kData, "C:Echo");
    const u32 file = r.call(dos_lvo::Lock, kData, EXCLUSIVE_LOCK);
    CHECK(file != 0);
    r.str(kData, "C:Missing");
    CHECK_EQ(r.call(dos_lvo::Lock, kData, SHARED_LOCK), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_NOT_FOUND);
    r.str(kData, "");
    const u32 root = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(root != 0);
    CHECK_EQ(r.get32((root << 2) + fl_Key), r.volume.root_block);

    // UnLock of what is not a lock is logged and ignored; UnLock(0) is quiet.
    g_lines.clear();
    r.call(dos_lvo::UnLock, 0);
    CHECK(g_lines.empty());
    r.call(dos_lvo::UnLock, file);
    r.call(dos_lvo::UnLock, file);
    CHECK(logged_containing("dos: UnLock of a bad lock"));
    r.call(dos_lvo::UnLock, kData >> 2);
    r.call(dos_lvo::UnLock, root + 1);
    CHECK_EQ(r.call(dos_lvo::DupLock, file), 0u);
    CHECK_EQ(r.io_err(), ERROR_INVALID_LOCK);

    // A lock there is no memory for is refused.
    r.call(dos_lvo::UnLock, root);
    r.call(dos_lvo::UnLock, dup);
    r.str(kData, "C:");
    const FailingMemory none(0);
    u32 held = 0;
    for (u32 i = 0; i < Dos::kBlockLocks; ++i) {
        const u32 lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
        if (lock == 0) {
            break;
        }
        held = lock;
    }
    g_lines.clear();
    CHECK_EQ(r.call(dos_lvo::Lock, kData, SHARED_LOCK), 0u);
    CHECK_EQ(r.io_err(), ERROR_NO_FREE_STORE);
    CHECK(logged("dos: no memory for another lock"));
    g_lines.clear();
    CHECK_EQ(r.call(dos_lvo::DupLock, held), 0u);
    CHECK_EQ(r.io_err(), ERROR_NO_FREE_STORE);
    CHECK(logged("dos: no memory for another lock"));
}

struct Fib {
    u32 key;
    i32 type;
    std::string name;
    u32 size;
    u32 blocks;
};

Fib read_fib(const Rig& r, u32 at) {
    return Fib{r.get32(at + fib_DiskKey), as_signed(r.get32(at + fib_DirEntryType)),
               r.read_str(at + fib_FileName), r.get32(at + fib_Size), r.get32(at + fib_NumBlocks)};
}

void examine_and_ex_next() {
    Rig r;
    const u32 fib = kData + 0x400;
    r.str(kData, "C:Echo");
    const u32 file = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK_EQ(r.call(dos_lvo::Examine, file, fib), DOSTRUE);
    Fib f = read_fib(r, fib);
    CHECK(f.name == "Echo");
    CHECK_EQ(f.type, -3);
    CHECK_EQ(as_signed(r.get32(fib + fib_EntryType)), -3);
    CHECK_EQ(f.size, 1000u);
    CHECK_EQ(f.blocks, 3u);  // 488 bytes to an OFS block
    CHECK_EQ(f.key, r.get32((file << 2) + fl_Key));
    CHECK(r.read_str(fib + fib_Comment).empty());

    // A directory, then its entries one by one.
    r.str(kData, "C:");
    const u32 dir = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK_EQ(r.call(dos_lvo::Examine, dir, fib), DOSTRUE);
    f = read_fib(r, fib);
    CHECK(f.name == "C");
    CHECK_EQ(f.type, 2);
    std::vector<std::string> names;
    for (u32 i = 0; i < 20 && r.call(dos_lvo::ExNext, dir, fib) == DOSTRUE; ++i) {
        names.push_back(read_fib(r, fib).name);
    }
    CHECK_EQ(r.io_err(), ERROR_NO_MORE_ENTRIES);
    std::sort(names.begin(), names.end());
    CHECK(names == (std::vector<std::string>{"Args", "Echo", "Empty", "Entry", "Exit", "Hello",
                                             "Unknown"}));
    // The root by lock 0, with the volume's name.
    CHECK_EQ(r.call(dos_lvo::Examine, 0, fib), DOSTRUE);
    f = read_fib(r, fib);
    CHECK(f.name == "HombreTest");
    CHECK_EQ(f.type, 1);
    names.clear();
    for (u32 i = 0; i < 20 && r.call(dos_lvo::ExNext, 0, fib) == DOSTRUE; ++i) {
        names.push_back(read_fib(r, fib).name);
        CHECK_EQ(read_fib(r, fib).type, 2);
    }
    std::sort(names.begin(), names.end());
    CHECK(names == (std::vector<std::string>{"C", "Devs", "LIBS", "S"}));

    // ExNext on a file, after a key that is not in the directory, on a
    // bad lock, and with bad pointers.
    CHECK_EQ(r.call(dos_lvo::Examine, file, fib), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::ExNext, file, fib), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_WRONG_TYPE);
    r.put32(fib + fib_DiskKey, 1500);  // no header there
    CHECK_EQ(r.call(dos_lvo::ExNext, dir, fib), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_NO_MORE_ENTRIES);
    CHECK_EQ(r.call(dos_lvo::Examine, 0x777, fib), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_INVALID_LOCK);
    r.cpu().d[1] = dir;
    r.cpu().d[2] = kTestGuestBytes - 8;
    CHECK_EQ(r.dos(dos_lvo::Examine), ExitReason::BusError);
    r.cpu().d[1] = dir;
    r.cpu().d[2] = fib + 1;
    CHECK_EQ(r.dos(dos_lvo::ExNext), ExitReason::AddressError);
}

// --- drives -----------------------------------------------------------------

std::vector<u8> second_disk(const std::string& label) {
    return build_adf(label.c_str(), false, {{"Docs/Readme", text("on the second disk")},
                                   {"Notes", text("notes")}});
}

std::string read_whole(Rig& r, const std::string& name) {
    r.str(kData + 0x600, name);
    const u32 fh = r.call(dos_lvo::Open, kData + 0x600, MODE_OLDFILE);
    CHECK(fh != 0);
    if (fh == 0) {
        return "";
    }
    const u32 n = r.call(dos_lvo::Read, fh, kData + 0x700, 64);
    r.call(dos_lvo::Close, fh);
    std::string text;
    for (u32 i = 0; i < n && i < 64; ++i) {
        text.push_back(static_cast<char>(r.get8(kData + 0x700 + i)));
    }
    return text;
}

// AddBuffers changes the cache of a drive by a number and answers the new
// total in IoErr; an unknown device fails.
// A floppy's disk can be changed under dos: the volume name moves, locks
// and open files of the old disk are dropped, and an empty drive has no
// volume.
void a_disk_can_be_swapped_in_a_drive() {
    Rig r(build_adf("HombreTest", false, standard_files()), second_disk("Second"), 1);
    r.str(kData, "Second:Docs");
    const u32 old_lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(old_lock != 0);
    r.str(kData + 0x100, "Second:Notes");
    const u32 old_file = r.call(dos_lvo::Open, kData + 0x100, MODE_OLDFILE);
    CHECK(old_file != 0);
    CHECK_EQ(g_dos.disk_serial(1), 0u);

    std::vector<u8> third = second_disk("Third");
    AdfVolume third_volume{};
    CHECK(adf_mount(third.data(), third.size(), third_volume) == FsError::Ok);
    CHECK(g_dos.replace_disk(1, &third_volume));
    CHECK(g_dos.has_disk(1));
    CHECK(std::string(g_dos.volume_name(1)) == "Third");
    CHECK_EQ(g_dos.disk_serial(1), 1u);
    CHECK(read_whole(r, "Third:Notes") == "notes");
    CHECK(read_whole(r, "DF1:Docs/Readme") == "on the second disk");
    CHECK_EQ(r.call(dos_lvo::Lock, kData, SHARED_LOCK), 0u);  // Second: is gone
    CHECK_EQ(r.call(dos_lvo::ParentDir, old_lock), 0u);
    CHECK_EQ(r.call(dos_lvo::Read, old_file, kData + 0x700, 4), 0xFFFFFFFFu);

    // The volume list shows Third: and no longer Second:.
    const u32 head = r.call(dos_lvo::LockDosList, LDF_VOLUMES | LDF_READ);
    r.str(kData + 0x200, "Third");
    CHECK(r.call(dos_lvo::FindDosEntry, head, kData + 0x200, LDF_VOLUMES) != 0);
    r.str(kData + 0x200, "Second");
    CHECK_EQ(r.call(dos_lvo::FindDosEntry, head, kData + 0x200, LDF_VOLUMES), 0u);
    r.call(dos_lvo::UnLockDosList, LDF_VOLUMES | LDF_READ);

    CHECK(g_dos.replace_disk(1, nullptr));
    CHECK(!g_dos.has_disk(1));
    CHECK_EQ(g_dos.disk_serial(1), 2u);
    r.str(kData, "Third:Notes");
    CHECK_EQ(r.call(dos_lvo::Open, kData, MODE_OLDFILE), 0u);
    CHECK(!g_dos.replace_disk(Dos::kMaxDrives, &third_volume));
}

// An assign made of a lock outlives the change of its disk: the name finds
// nothing while the disk is out, no new lock takes the place of its own, and
// it is good again when the disk is back.
void an_assign_is_good_again_when_its_disk_is_back() {
    std::vector<u8> second = second_disk("Second");
    Rig r(build_adf("HombreTest", false, standard_files()), second, 1);
    r.str(kData, "Second:Docs");
    r.str(kData + 0x80, "PAPERS");
    const u32 lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(lock != 0);
    CHECK_EQ(r.call(dos_lvo::AssignLock, kData + 0x80, lock), DOSTRUE);
    CHECK(read_whole(r, "PAPERS:Readme") == "on the second disk");

    CHECK(g_dos.replace_disk(1, nullptr));
    r.str(kData, "PAPERS:Readme");
    CHECK_EQ(r.call(dos_lvo::Open, kData, MODE_OLDFILE), 0u);
    r.str(kData, "HombreTest:");
    const u32 other = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(other != 0);
    CHECK(other != lock);
    r.call(dos_lvo::UnLock, other);

    AdfVolume back{};
    CHECK(adf_mount(second.data(), second.size(), back) == FsError::Ok);
    CHECK(g_dos.replace_disk(1, &back));
    CHECK(read_whole(r, "PAPERS:Readme") == "on the second disk");
}

// A disk without a file system is in the drive and is no volume: the drive's
// port says it is not a DOS disk, and every name on it fails so.
void a_disk_without_a_file_system_is_not_a_dos_disk() {
    Rig r(build_adf("HombreTest", false, standard_files()), second_disk("Second"), 1);
    r.str(kData, "Second:Docs");
    CHECK(r.call(dos_lvo::Lock, kData, SHARED_LOCK) != 0);
    CHECK(!g_dos.not_dos_disk(1));

    CHECK(g_dos.replace_disk(1, nullptr, true));
    CHECK(!g_dos.has_disk(1));
    CHECK(g_dos.not_dos_disk(1));
    CHECK_EQ(g_dos.disk_serial(1), 1u);
    CHECK(std::string(g_dos.volume_name(1)) == "");
    r.str(kData, "DF1:");
    CHECK_EQ(r.call(dos_lvo::Lock, kData, SHARED_LOCK), 0u);
    CHECK_EQ(r.io_err(), ERROR_NOT_A_DOS_DISK);
    r.str(kData, "DF1:Notes");
    CHECK_EQ(r.call(dos_lvo::Open, kData, MODE_OLDFILE), 0u);
    CHECK_EQ(r.io_err(), ERROR_NOT_A_DOS_DISK);
    r.str(kData, "DF1:New");
    CHECK_EQ(r.call(dos_lvo::Open, kData, MODE_NEWFILE), 0u);
    CHECK_EQ(r.io_err(), ERROR_NOT_A_DOS_DISK);
    CHECK_EQ(r.call(dos_lvo::CreateDir, kData), 0u);
    CHECK_EQ(r.io_err(), ERROR_NOT_A_DOS_DISK);
    CHECK_EQ(r.call(dos_lvo::DeleteFile, kData), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_NOT_A_DOS_DISK);

    r.str(kData + 0x80, "DF1:");
    const u32 dp = r.call(dos_lvo::GetDeviceProc, kData + 0x80, 0);
    CHECK(dp != 0);
    const u32 port = r.get32(dp + dvp_Port);
    r.call(dos_lvo::FreeDeviceProc, dp);
    const u32 id = kData + 0x400;
    CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_DISK_INFO, id >> 2), DOSTRUE);
    CHECK_EQ(r.get32(id + id_DiskType), ID_NOT_REALLY_DOS);
    CHECK_EQ(r.get32(id + id_UnitNumber), 1u);
    CHECK_EQ(r.get32(id + id_DiskState), ID_WRITE_PROTECTED);
    CHECK_EQ(r.get32(id + id_VolumeNode), 0u);

    const u32 head = r.call(dos_lvo::LockDosList, LDF_VOLUMES | LDF_READ);
    r.str(kData + 0x200, "Second");
    CHECK_EQ(r.call(dos_lvo::FindDosEntry, head, kData + 0x200, LDF_VOLUMES), 0u);
    r.call(dos_lvo::UnLockDosList, LDF_VOLUMES | LDF_READ);

    // Taken out, the drive is empty again.
    CHECK(g_dos.replace_disk(1, nullptr));
    CHECK(!g_dos.not_dos_disk(1));
    r.str(kData, "DF1:");
    CHECK_EQ(r.call(dos_lvo::Lock, kData, SHARED_LOCK), 0u);
    CHECK_EQ(r.io_err(), ERROR_NO_DISK);
}

// A drive may hold such a disk from the start.
void a_start_with_a_disk_without_a_file_system() {
    std::vector<u8> image = build_adf("HombreTest", false, standard_files());
    AdfVolume volume{};
    CHECK(adf_mount(image.data(), image.size(), volume) == FsError::Ok);
    Drives drives;
    drives.volume[0] = &volume;
    drives.not_dos[2] = true;
    Rig r(drives);
    CHECK(r.booted);
    CHECK(g_dos.not_dos_disk(2));
    CHECK(!g_dos.has_disk(2));
    r.str(kData, "DF2:");
    CHECK_EQ(r.call(dos_lvo::Lock, kData, SHARED_LOCK), 0u);
    CHECK_EQ(r.io_err(), ERROR_NOT_A_DOS_DISK);
}

void add_buffers_counts_per_drive() {
    Rig r;
    r.str(kData, "DF0:");
    CHECK_EQ(r.call(dos_lvo::AddBuffers, kData, 10), DOSTRUE);
    const u32 total = r.io_err();
    CHECK(total >= 10u);
    CHECK_EQ(r.call(dos_lvo::AddBuffers, kData, 5), DOSTRUE);
    CHECK_EQ(r.io_err(), total + 5);
    CHECK_EQ(r.call(dos_lvo::AddBuffers, kData, static_cast<u32>(-3)), DOSTRUE);
    CHECK_EQ(r.io_err(), total + 2);
    r.str(kData + 0x40, "Nosuch:");
    CHECK_EQ(r.call(dos_lvo::AddBuffers, kData + 0x40, 5), DOSFALSE);
}

// MakeDosEntry builds a DosList node with a name, AddDosEntry makes it
// show in the list, RemDosEntry takes it out and FreeDosEntry gives it back.
void a_made_dos_entry_joins_the_list_and_leaves_it() {
    Rig r;
    const auto before = r.chunks();
    r.str(kData, "PIPE");
    const u32 node = r.call(dos_lvo::MakeDosEntry, kData, DLT_DEVICE);
    CHECK(node != 0);
    CHECK_EQ(r.get32(node + dol_Type), DLT_DEVICE);
    const u32 name = r.get32(node + dol_Name) << 2;
    CHECK_EQ(r.get8(name), 4u);

    const u32 head = r.call(dos_lvo::LockDosList, LDF_DEVICES | LDF_READ);
    r.str(kData + 0x40, "PIPE");
    CHECK_EQ(r.call(dos_lvo::FindDosEntry, head, kData + 0x40, LDF_DEVICES), 0u);
    r.call(dos_lvo::UnLockDosList, LDF_DEVICES | LDF_READ);

    CHECK_EQ(r.call(dos_lvo::AddDosEntry, node), DOSTRUE);
    const u32 head2 = r.call(dos_lvo::LockDosList, LDF_DEVICES | LDF_READ);
    CHECK_EQ(r.call(dos_lvo::FindDosEntry, head2, kData + 0x40, LDF_DEVICES), node);
    r.call(dos_lvo::UnLockDosList, LDF_DEVICES | LDF_READ);

    CHECK_EQ(r.call(dos_lvo::RemDosEntry, node), DOSTRUE);
    const u32 head3 = r.call(dos_lvo::LockDosList, LDF_DEVICES | LDF_READ);
    CHECK_EQ(r.call(dos_lvo::FindDosEntry, head3, kData + 0x40, LDF_DEVICES), 0u);
    r.call(dos_lvo::UnLockDosList, LDF_DEVICES | LDF_READ);
    r.call(dos_lvo::FreeDosEntry, node);
    CHECK(r.chunks() == before);
}

void a_second_drive_is_its_own_volume() {
    Rig r(build_adf("HombreTest", false, standard_files()), second_disk("Second"), 1);

    // By device and by volume name, read from the second disk.
    CHECK(read_whole(r, "DF1:Docs/Readme") == "on the second disk");
    CHECK(read_whole(r, "Second:Notes") == "notes");
    CHECK(read_whole(r, "DF0:S/Startup-Sequence") == "echo hello\n");

    // Locks and handles carry the second drive's port, not RAM:'s.
    r.str(kData, "DF1:Docs");
    const u32 docs = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(docs != 0);
    r.str(kData + 0x80, "DF1:");
    const u32 dp = r.call(dos_lvo::GetDeviceProc, kData + 0x80, 0);
    CHECK(dp != 0);
    const u32 port1 = r.get32(dp + dvp_Port);
    r.call(dos_lvo::FreeDeviceProc, dp);
    const u32 port0 = r.call(dos_lvo::GetFileSysTask);
    CHECK(port1 != 0);
    CHECK(port1 != port0);
    CHECK_EQ(r.get32((docs << 2) + fl_Task), port1);
    // The old DeviceProc names the same port, and none for an unknown name.
    CHECK_EQ(r.call(dos_lvo::DeviceProc, kData + 0x80), port1);
    r.str(kData + 0x180, "Nosuch:");
    CHECK_EQ(r.call(dos_lvo::DeviceProc, kData + 0x180), 0u);
    r.str(kData + 0x100, "DF1:Notes");
    const u32 fh = r.call(dos_lvo::Open, kData + 0x100, MODE_OLDFILE);
    CHECK(fh != 0);
    CHECK_EQ(r.get32(handle_at(fh) + fh_Type), port1);
    r.call(dos_lvo::Close, fh);

    // The directory lists the second disk's entries.
    const u32 fib = kData + 0x800;
    r.str(kData, "Second:");
    const u32 root1 = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK_EQ(r.call(dos_lvo::Examine, root1, fib), DOSTRUE);
    CHECK(r.read_str(fib + fib_FileName) == "Second");
    std::vector<std::string> names;
    for (u32 i = 0; i < 10 && r.call(dos_lvo::ExNext, root1, fib) == DOSTRUE; ++i) {
        names.push_back(r.read_str(fib + fib_FileName));
    }
    std::sort(names.begin(), names.end());
    CHECK(names == (std::vector<std::string>{"Docs", "Notes"}));

    // Two roots at the same block of different disks are not the same.
    r.str(kData, "DF0:");
    const u32 root0 = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK_EQ(r.call(dos_lvo::SameLock, root0, root1), LOCK_DIFFERENT);

    // Info names the unit and the volume; a packet to the drive's port
    // answers for that drive.
    const u32 id = kData + 0x400;
    CHECK_EQ(r.call(dos_lvo::Info, root1, id), DOSTRUE);
    CHECK_EQ(r.get32(id + id_UnitNumber), 1u);
    CHECK_EQ(r.get32(id + id_DiskType), ID_DOS_DISK);
    const u32 volume1 = r.get32(id + id_VolumeNode);
    CHECK(r.read_bstr(r.get32((volume1 << 2) + dol_Name)) == "Second");
    CHECK_EQ(r.call(dos_lvo::Info, root0, id), DOSTRUE);
    CHECK_EQ(r.get32(id + id_UnitNumber), 0u);
    CHECK_EQ(r.call(dos_lvo::DoPkt, port1, ACTION_DISK_INFO, id >> 2), DOSTRUE);
    CHECK_EQ(r.get32(id + id_UnitNumber), 1u);
    CHECK_EQ(r.get32(id + id_VolumeNode), volume1);

    // The second disk is read-only like the first.
    r.str(kData, "DF1:New");
    CHECK_EQ(r.call(dos_lvo::Open, kData, MODE_NEWFILE), 0u);
    CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);

    // The default assigns stay on the boot disk.
    r.str(kData, "C:");
    const u32 c = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(c != 0);
    CHECK_EQ(r.call(dos_lvo::NameFromLock, c, kData + 0x200, 64), DOSTRUE);
    CHECK(r.read_str(kData + 0x200) == "HombreTest:C");

    // The DosList lists both volumes and every drive.
    const u32 head = r.call(dos_lvo::LockDosList, LDF_ALL | LDF_READ);
    std::vector<std::string> volumes;
    u32 cur = head;
    for (u32 i = 0; i < 64; ++i) {
        cur = r.call(dos_lvo::NextDosEntry, cur, LDF_VOLUMES);
        if (cur == 0) {
            break;
        }
        volumes.push_back(r.read_bstr(r.get32(cur + dol_Name)));
    }
    r.call(dos_lvo::UnLockDosList, LDF_ALL | LDF_READ);
    CHECK(volumes == (std::vector<std::string>{"HombreTest", "Second", "Ram Disk"}));
    for (u32 lock : {docs, root1, root0, c}) {
        r.call(dos_lvo::UnLock, lock);
    }
}

void a_drive_without_a_disk_says_so() {
    Rig r(build_adf("HombreTest", false, standard_files()), second_disk("Third"), 2);

    // DF1: is there but empty; DF2: holds Third.
    r.str(kData, "DF1:");
    CHECK_EQ(r.call(dos_lvo::Lock, kData, SHARED_LOCK), 0u);
    CHECK_EQ(r.io_err(), ERROR_NO_DISK);
    r.str(kData, "DF1:Anything");
    CHECK_EQ(r.call(dos_lvo::Open, kData, MODE_OLDFILE), 0u);
    CHECK_EQ(r.io_err(), ERROR_NO_DISK);
    r.str(kData, "DF1:New");
    CHECK_EQ(r.call(dos_lvo::Open, kData, MODE_NEWFILE), 0u);
    CHECK_EQ(r.io_err(), ERROR_NO_DISK);
    CHECK(read_whole(r, "DF2:Notes") == "notes");
    r.str(kData, "DF3:");
    CHECK_EQ(r.call(dos_lvo::IsFileSystem, kData), DOSTRUE);
    r.str(kData, "DF4:");
    CHECK_EQ(r.call(dos_lvo::Lock, kData, SHARED_LOCK), 0u);
    CHECK_EQ(r.io_err(), ERROR_DEVICE_NOT_MOUNTED);

    // Its port answers DISK_INFO with no disk present.
    r.str(kData + 0x80, "DF1:");
    const u32 dp = r.call(dos_lvo::GetDeviceProc, kData + 0x80, 0);
    CHECK(dp != 0);
    const u32 port = r.get32(dp + dvp_Port);
    CHECK(r.read_bstr(r.get32(r.get32(dp + dvp_DevNode) + dol_Name)) == "DF1");
    r.call(dos_lvo::FreeDeviceProc, dp);
    const u32 id = kData + 0x400;
    CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_DISK_INFO, id >> 2), DOSTRUE);
    CHECK_EQ(r.get32(id + id_DiskType), ID_NO_DISK_PRESENT);
    CHECK_EQ(r.get32(id + id_UnitNumber), 1u);
    CHECK_EQ(r.get32(id + id_VolumeNode), 0u);
}

void the_first_disk_wins_a_shared_name() {
    {
        Rig r(build_adf("HombreTest", false, standard_files()), second_disk("HombreTest"), 1);
        CHECK(read_whole(r, "HombreTest:S/Startup-Sequence") == "echo hello\n");
        CHECK(read_whole(r, "DF1:Notes") == "notes");
    }
    // A disk named RAM is reached before the Ram Disk's device name.
    Rig named_ram(build_adf("HombreTest", false, standard_files()), second_disk("RAM"), 3);
    CHECK(read_whole(named_ram, "RAM:Notes") == "notes");
    CHECK(read_whole(named_ram, "DF3:Docs/Readme") == "on the second disk");
}

// --- hard disk partitions -----------------------------------------------------

bool read_partition_block(void* ctx, u32 block, u8* out) {
    const std::vector<u8>& image = *static_cast<const std::vector<u8>*>(ctx);
    const usize at = static_cast<usize>(block) * 512;
    if (at + 512 > image.size()) {
        return false;
    }
    std::memcpy(out, image.data() + at, 512);
    return true;
}

// A floppy image mounted as the disk in a floppy drive.
struct Floppy {
    explicit Floppy(std::vector<u8> disk) : image(std::move(disk)) {
        CHECK(adf_mount(image.data(), image.size(), volume) == FsError::Ok);
    }
    Floppy(const Floppy&) = delete;
    Floppy& operator=(const Floppy&) = delete;

    std::vector<u8> image;
    AdfVolume volume{};
};

// The drive information of a partition: a device name, a boot priority and
// the DosEnvec of a partition block.
DriveInfo partition_info(const char* device, i32 boot_pri, bool bootable) {
    DriveInfo info;
    std::snprintf(info.device, sizeof info.device, "%s", device);
    info.boot_pri = boot_pri;
    info.bootable = bootable;
    info.has_env = true;
    info.unit = 3;
    info.env[envec::table_size] = envec::dos_type;
    info.env[envec::size_block] = 128;
    info.env[envec::surfaces] = 2;
    info.env[envec::sectors_per_block] = 1;
    info.env[envec::blocks_per_track] = 11;
    info.env[envec::reserved] = 2;
    info.env[envec::high_cyl] = 79;
    info.env[envec::num_buffers] = 30;
    info.env[envec::boot_pri] = static_cast<u32>(boot_pri);
    info.env[envec::dos_type] = ID_DOS_DISK | 1;
    return info;
}

// What dos is given of a hard disk partition: its volume and its drive
// information.
struct PartitionDrive {
    AdfVolume volume{};
    DriveInfo info{};
};

// A floppy image read through a BlockSource as a hard disk partition is.
struct Partition : PartitionDrive {
    Partition(std::vector<u8> disk, const char* device, i32 boot_pri = 0, bool bootable = true)
        : image(std::move(disk)) {
        const BlockSource source{&image, read_partition_block, nullptr};
        CHECK(adf_mount_partition(source, 0, static_cast<u32>(image.size() / 512), 2, volume) ==
              FsError::Ok);
        info = partition_info(device, boot_pri, bootable);
    }
    Partition(const Partition&) = delete;
    Partition& operator=(const Partition&) = delete;

    std::vector<u8> image;
};

// df0 in DF0: (none when null) and the partitions in the hard disk slots.
Drives with_partitions(const AdfVolume* df0,
                       std::initializer_list<const PartitionDrive*> partitions) {
    Drives drives;
    drives.volume[0] = df0;
    u32 slot = kFloppyDrives;
    for (const PartitionDrive* p : partitions) {
        drives.volume[slot] = &p->volume;
        drives.info[slot++] = p->info;
    }
    return drives;
}

std::vector<AdfFile> work_files() {
    return {{"Docs/Readme", text("on the partition")}, {"Notes", text("notes")}};
}

// The drive dos boots from.
u32 boot_volume_of(const Drives& drives) {
    Rig r(drives);
    CHECK(r.booted);
    return g_dos.boot_volume();
}

void a_hard_disk_partition_is_a_volume() {
    Floppy df0(build_adf("HombreTest", false, standard_files()));
    Partition part(build_adf("Work", true, work_files()), "DH0");
    Rig r(with_partitions(&df0.volume, {&part}));
    CHECK(r.booted);

    // By device name, whatever its case, and by volume name.
    CHECK(read_whole(r, "DH0:Docs/Readme") == "on the partition");
    CHECK(read_whole(r, "dh0:Notes") == "notes");
    CHECK(read_whole(r, "Work:Notes") == "notes");
    CHECK(read_whole(r, "DF0:S/Startup-Sequence") == "echo hello\n");

    // Locks carry the partition's own port, which GetDeviceProc finds.
    r.str(kData + 0x80, "DH0:");
    const u32 dp = r.call(dos_lvo::GetDeviceProc, kData + 0x80, 0);
    CHECK(dp != 0);
    const u32 port = r.get32(dp + dvp_Port);
    CHECK(r.read_bstr(r.get32(r.get32(dp + dvp_DevNode) + dol_Name)) == "DH0");
    r.call(dos_lvo::FreeDeviceProc, dp);
    const u32 default_port = r.call(dos_lvo::GetFileSysTask);
    CHECK(port != 0);
    CHECK(port != default_port);
    r.str(kData, "DH0:Docs");
    const u32 docs = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(docs != 0);
    CHECK_EQ(r.get32((docs << 2) + fl_Task), port);

    // The directory lists the partition's entries.
    const u32 fib = kData + 0x800;
    r.str(kData, "Work:");
    const u32 root = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK_EQ(r.call(dos_lvo::Examine, root, fib), DOSTRUE);
    CHECK(r.read_str(fib + fib_FileName) == "Work");
    std::vector<std::string> names;
    for (u32 i = 0; i < 10 && r.call(dos_lvo::ExNext, root, fib) == DOSTRUE; ++i) {
        names.push_back(r.read_str(fib + fib_FileName));
    }
    std::sort(names.begin(), names.end());
    CHECK(names == (std::vector<std::string>{"Docs", "Notes"}));

    // Info gives its real blocks, as does a packet to its port.
    const u32 id = kData + 0x400;
    CHECK_EQ(r.call(dos_lvo::Info, root, id), DOSTRUE);
    CHECK_EQ(r.get32(id + id_DiskState), ID_WRITE_PROTECTED);
    CHECK_EQ(r.get32(id + id_NumBlocks), 1758u);
    CHECK_EQ(r.get32(id + id_BytesPerBlock), 512u);
    CHECK_EQ(r.get32(id + id_DiskType), ID_DOS_DISK | 1);
    const u32 volume = r.get32(id + id_VolumeNode);
    CHECK(r.read_bstr(r.get32((volume << 2) + dol_Name)) == "Work");
    CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_DISK_INFO, id >> 2), DOSTRUE);
    CHECK_EQ(r.get32(id + id_NumBlocks), 1758u);
    CHECK_EQ(r.get32(id + id_VolumeNode), volume);

    // Nothing is written to it.
    r.str(kData, "DH0:New");
    CHECK_EQ(r.call(dos_lvo::Open, kData, MODE_NEWFILE), 0u);
    CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);
    r.str(kData, "DH0:Notes");
    CHECK_EQ(r.call(dos_lvo::DeleteFile, kData), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);
    r.str(kData, "DH0:Sub");
    CHECK_EQ(r.call(dos_lvo::CreateDir, kData), 0u);
    CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);
}

void a_partition_answers_to_any_device_name() {
    Floppy df0(build_adf("HombreTest", false, standard_files()));
    Partition part(build_adf("Data", true, work_files()), "Work");
    Rig r(with_partitions(&df0.volume, {&part}));
    CHECK(read_whole(r, "Work:Notes") == "notes");
    CHECK(read_whole(r, "WORK:Docs/Readme") == "on the partition");
    CHECK(read_whole(r, "Data:Notes") == "notes");
    r.str(kData, "DH0:");
    CHECK_EQ(r.call(dos_lvo::Lock, kData, SHARED_LOCK), 0u);
    CHECK_EQ(r.io_err(), ERROR_DEVICE_NOT_MOUNTED);
}

void a_hard_disk_slot_needs_a_device_name() {
    Floppy df0(build_adf("HombreTest", false, standard_files()));
    Partition nameless(build_adf("Work", true, work_files()), "");
    {
        Rig r(with_partitions(&df0.volume, {&nameless}));
        CHECK(r.booted);
        CHECK(!g_dos.has_disk(kFloppyDrives));
        CHECK(std::string(g_dos.device_name(kFloppyDrives)).empty());
        r.str(kData, "Work:");
        CHECK_EQ(r.call(dos_lvo::Lock, kData, SHARED_LOCK), 0u);
        CHECK_EQ(r.io_err(), ERROR_DEVICE_NOT_MOUNTED);
    }
    CHECK_EQ(boot_volume_of(with_partitions(nullptr, {&nameless})), 0u);
}

void the_boot_volume_follows_the_boot_priority() {
    Floppy df0(build_adf("HombreTest", false, standard_files()));
    Floppy df1(build_adf("Second", false, standard_files()));
    Partition low(build_adf("Low", true, standard_files()), "DH0", 1);
    Partition other_low(build_adf("OtherLow", true, standard_files()), "DH1", 1);
    Partition as_df0(build_adf("AsDf0", true, standard_files()), "DH2", 5);
    Partition high(build_adf("High", true, standard_files()), "DH3", 7);
    Partition off(build_adf("Off", true, standard_files()), "DH4", 100, false);

    // DF0: counts as priority 5, and wins a tie.
    CHECK_EQ(boot_volume_of(with_partitions(&df0.volume, {})), 0u);
    CHECK_EQ(boot_volume_of(with_partitions(&df0.volume, {&low})), 0u);
    CHECK_EQ(boot_volume_of(with_partitions(&df0.volume, {&as_df0})), 0u);
    CHECK_EQ(boot_volume_of(with_partitions(&df0.volume, {&low, &high})), kFloppyDrives + 1);

    // Without a disk in DF0: the bootable partitions decide, the first of
    // equals wins and a partition that is not bootable never does.
    CHECK_EQ(boot_volume_of(with_partitions(nullptr, {&low})), kFloppyDrives);
    CHECK_EQ(boot_volume_of(with_partitions(nullptr, {&low, &high})), kFloppyDrives + 1);
    CHECK_EQ(boot_volume_of(with_partitions(nullptr, {&high, &low})), kFloppyDrives);
    CHECK_EQ(boot_volume_of(with_partitions(nullptr, {&low, &other_low})), kFloppyDrives);
    CHECK_EQ(boot_volume_of(with_partitions(nullptr, {&off, &low})), kFloppyDrives + 1);
    CHECK_EQ(boot_volume_of(with_partitions(&df0.volume, {&off})), 0u);

    // No volume qualifies: a partition that is not bootable alone, or a
    // disk in DF1: only. The empty DF0: is the boot drive then.
    CHECK_EQ(boot_volume_of(with_partitions(nullptr, {&off})), 0u);
    CHECK_EQ(boot_volume_of(with_partitions(nullptr, {})), 0u);
    Drives only_df1;
    only_df1.volume[1] = &df1.volume;
    CHECK_EQ(boot_volume_of(only_df1), 0u);
}

// Without a disk to boot from dos still starts: there are no default
// assigns, nothing waits for a volume, and the boot shell's process works
// in RAM:, where files can be written and found by a relative name.
void without_a_boot_disk_the_shell_starts_in_ram() {
    Rig r{Drives{}};
    CHECK(r.booted);
    CHECK_EQ(g_dos.boot_volume(), 0u);
    CHECK(!g_dos.has_disk(0));
    for (const char* name : {"C:", "SYS:", "LIBS:", "S:Startup-Sequence"}) {
        r.str(kData, name);
        CHECK_EQ(r.call(dos_lvo::Lock, kData, SHARED_LOCK), 0u);
        CHECK_EQ(r.io_err(), ERROR_DEVICE_NOT_MOUNTED);
    }
    r.str(kData, "DF0:");
    CHECK_EQ(r.call(dos_lvo::Lock, kData, SHARED_LOCK), 0u);
    CHECK_EQ(r.io_err(), ERROR_NO_DISK);

    const u32 buf = kData + 0x100;
    CHECK_EQ(r.call(dos_lvo::GetCurrentDirName, buf, 64), DOSTRUE);
    CHECK(r.read_str(buf) == "Ram Disk:");
    const std::string sent = "sent from the PC";
    u32 error = 99;
    CHECK(g_dos.write_file("RAM:Sent", reinterpret_cast<const u8*>(sent.data()),
                           static_cast<u32>(sent.size()), error));
    CHECK_EQ(error, 0u);
    CHECK(read_whole(r, "Sent") == sent);
    CHECK(read_whole(r, ":Sent") == sent);
    CHECK(read_whole(r, "Ram Disk:Sent") == sent);
}

void the_default_assigns_follow_the_boot_volume() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"Prefs/Env-Archive/greeting", text("hello from envarc")});
    Partition boot(build_adf("Work", true, files), "DH0");
    DirEntry greeting{};
    CHECK(adf_find(boot.volume, "Prefs/Env-Archive/greeting", greeting) == FsError::Ok);
    put_block32(boot.image, greeting.header_block, 80, 0x03);  // protection
    adf_fix_checksum(boot.image, greeting.header_block);
    Rig r(with_partitions(nullptr, {&boot}));
    CHECK(r.booted);
    CHECK(g_lines.empty());
    CHECK_EQ(g_dos.boot_volume(), kFloppyDrives);

    // SYS: and the standard directories are the partition's, and so are
    // names with no device and ":" with no current directory.
    CHECK(read_whole(r, "SYS:S/Startup-Sequence") == "echo hello\n");
    CHECK(read_whole(r, "S:Startup-Sequence") == "echo hello\n");
    CHECK(read_whole(r, ":S/Startup-Sequence") == "echo hello\n");
    CHECK(read_whole(r, "S/Startup-Sequence") == "echo hello\n");
    r.str(kData, "C:");
    const u32 c = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(c != 0);
    CHECK_EQ(r.call(dos_lvo::NameFromLock, c, kData + 0x200, 64), DOSTRUE);
    CHECK(r.read_str(kData + 0x200) == "Work:C");

    // ENVARC: is there and copied into ENV: with what the partition holds.
    CHECK(read_whole(r, "ENVARC:greeting") == "hello from envarc");
    CHECK(read_whole(r, "ENV:greeting") == "hello from envarc");
    r.str(kData, "ENV:greeting");
    const u32 greeting_lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    const u32 fib = kData + 0x800;
    CHECK_EQ(r.call(dos_lvo::Examine, greeting_lock, fib), DOSTRUE);
    CHECK_EQ(r.get32(fib + fib_Protection), 0x03u);

    // A zero lock is the partition's root, the Process's file system is
    // the partition's, and the CLI is set to it.
    const u32 id = kData + 0x400;
    CHECK_EQ(r.call(dos_lvo::Info, 0, id), DOSTRUE);
    CHECK_EQ(r.get32(id + id_BytesPerBlock), 512u);
    CHECK(r.read_bstr(r.get32((r.get32(id + id_VolumeNode) << 2) + dol_Name)) == "Work");
    r.str(kData + 0x80, "DH0:");
    const u32 dp = r.call(dos_lvo::GetDeviceProc, kData + 0x80, 0);
    CHECK(dp != 0);
    CHECK_EQ(r.call(dos_lvo::GetFileSysTask), r.get32(dp + dvp_Port));
    r.call(dos_lvo::FreeDeviceProc, dp);
    const u32 cli = r.get32(r.proc() + pr_CLI) << 2;
    CHECK(r.read_bstr(r.get32(cli + cli_SetName)) == "Work:");
}

void the_dos_list_has_the_hard_disk_partitions() {
    Floppy df0(build_adf("HombreTest", false, standard_files()));
    Partition part(build_adf("Work", true, work_files()), "DH0");
    Partition bare(build_adf("Bare", true, work_files()), "DH1");
    bare.info.has_env = false;
    Rig r(with_partitions(&df0.volume, {&part, &bare}));

    // Floppy volumes, hard volumes and the Ram Disk, then the floppy
    // devices, the hard devices and RAM:.
    const u32 head = r.call(dos_lvo::LockDosList, LDF_ALL | LDF_READ);
    std::vector<std::pair<u32, std::string>> entries;
    u32 cur = head;
    for (u32 i = 0; i < 64; ++i) {
        cur = r.call(dos_lvo::NextDosEntry, cur, LDF_VOLUMES | LDF_DEVICES);
        if (cur == 0) {
            break;
        }
        entries.emplace_back(r.get32(cur + dol_Type), r.read_bstr(r.get32(cur + dol_Name)));
    }
    CHECK(entries == (std::vector<std::pair<u32, std::string>>{
                         {DLT_VOLUME, "HombreTest"},
                         {DLT_VOLUME, "Work"},
                         {DLT_VOLUME, "Bare"},
                         {DLT_VOLUME, "Ram Disk"},
                         {DLT_DEVICE, "DF0"},
                         {DLT_DEVICE, "DF1"},
                         {DLT_DEVICE, "DF2"},
                         {DLT_DEVICE, "DF3"},
                         {DLT_DEVICE, "DH0"},
                         {DLT_DEVICE, "DH1"},
                         {DLT_DEVICE, "RAM"},
                     }));

    // The partition's device has a FileSysStartupMsg whose DosEnvec is a
    // copy of the partition's.
    r.str(kData, "DH0");
    const u32 device = r.call(dos_lvo::FindDosEntry, head, kData, LDF_DEVICES);
    CHECK(device != 0);
    CHECK_EQ(r.get32(device + dol_Type), DLT_DEVICE);
    const u32 startup = r.get32(device + dol_Startup) << 2;
    CHECK(startup != 0);
    CHECK_EQ(r.get32(startup + fssm_Unit), 3u);
    CHECK(r.read_bstr(r.get32(startup + fssm_Device)) == "scsi.device");
    CHECK_EQ(r.get32(startup + fssm_Flags), 0u);
    const u32 env = r.get32(startup + fssm_Environ) << 2;
    CHECK(env != 0);
    for (u32 k = 0; k < envec::longs; ++k) {
        CHECK_EQ(r.get32(env + k * 4), part.info.env[k]);
    }

    // A partition without a DosEnvec has none.
    r.str(kData, "DH1");
    const u32 plain = r.call(dos_lvo::FindDosEntry, head, kData, LDF_DEVICES);
    CHECK(plain != 0);
    CHECK_EQ(r.get32(plain + dol_Startup), 0u);
    r.call(dos_lvo::UnLockDosList, LDF_ALL | LDF_READ);
}

// Format lists the drives whose device node tells their geometry.
void a_floppy_drive_tells_its_geometry() {
    Rig r(standard_files());
    const u32 head = r.call(dos_lvo::LockDosList, LDF_DEVICES | LDF_READ);
    for (u32 drive = 0; drive < 2; ++drive) {
        r.str(kData, drive == 0 ? "DF0" : "DF1");
        const u32 device = r.call(dos_lvo::FindDosEntry, head, kData, LDF_DEVICES);
        CHECK(device != 0);
        const u32 startup = r.get32(device + dol_Startup) << 2;
        CHECK(startup != 0);
        CHECK_EQ(r.get32(startup + fssm_Unit), drive);
        CHECK(r.read_bstr(r.get32(startup + fssm_Device)) == "trackdisk.device");
        const u32 env = r.get32(startup + fssm_Environ) << 2;
        CHECK(env != 0);
        const u32 expected[envec::longs] = {
            19, 128, 0, 2,  1,        11,         2, 0, 0, 0,
            79, 5,   1, 0x200000, 0x7FFFFFFE, drive == 0 ? 5u : static_cast<u32>(-10),
            0x444F5300, 0, 0, 2};
        for (u32 k = 0; k < envec::longs; ++k) {
            CHECK_EQ(r.get32(env + k * 4), expected[k]);
        }
    }
    r.call(dos_lvo::UnLockDosList, LDF_DEVICES | LDF_READ);
}

// --- writing hard disk partitions ---------------------------------------------

constexpr AmigaDate kFormatDay{100, 10, 1};

// The dos clock while a disk is written: day 1000, 61 minutes in, tick 7.
u64 disk_clock() {
    return 1000ull * 4320000ull + 61ull * 3000ull + 7ull;
}

// A hard disk partition held in memory: formatted with adf_format, and read
// and written through a block source that counts its writes and flushes.
struct DiskPartition : PartitionDrive {
    explicit DiskPartition(u8 dos_type = 1, u32 block_count = 1760, const char* device = "DH0")
        : blocks(block_count), bytes(static_cast<usize>(block_count) * 512) {
        CHECK(adf_format(source(), 0, blocks, 2, dos_type, "Work", kFormatDay) == FsError::Ok);
        mount();
        info = partition_info(device, 0, true);
    }
    DiskPartition(const DiskPartition&) = delete;
    DiskPartition& operator=(const DiskPartition&) = delete;

    BlockSource source() { return BlockSource{this, read_block, write_block, flush_block}; }

    void mount() { CHECK(adf_mount_partition(source(), 0, blocks, 2, volume) == FsError::Ok); }

    // The volume says DOS\4 from now on, a type the writer leaves alone.
    void make_dos4() {
        bytes[3] = 4;
        mount();
    }

    u32 blocks;
    std::vector<u8> bytes;
    u32 reads = 0;
    u32 writes = 0;
    u32 flushes = 0;

private:
    static bool read_block(void* ctx, u32 block, u8* out) {
        DiskPartition& p = *static_cast<DiskPartition*>(ctx);
        if (block >= p.blocks) {
            return false;
        }
        std::memcpy(out, p.bytes.data() + static_cast<usize>(block) * 512, 512);
        ++p.reads;
        return true;
    }

    static bool write_block(void* ctx, u32 block, const u8* data) {
        DiskPartition& p = *static_cast<DiskPartition*>(ctx);
        if (block >= p.blocks) {
            return false;
        }
        std::memcpy(p.bytes.data() + static_cast<usize>(block) * 512, data, 512);
        ++p.writes;
        return true;
    }

    static bool flush_block(void* ctx) {
        ++static_cast<DiskPartition*>(ctx)->flushes;
        return true;
    }
};

// Every problem fs_check finds is printed; the volume must have none.
void expect_sound(const AdfVolume& volume, int line) {
    const std::vector<std::string> problems = fs_check(volume);
    for (const std::string& problem : problems) {
        std::fprintf(stderr, "line %d: %s\n", line, problem.c_str());
    }
    CHECK(problems.empty());
}

#define CHECK_SOUND(volume) expect_sound((volume), __LINE__)

// Opens the file in the mode, writes the data with one Write call and closes
// it; what Write returned.
u32 write_file_in(Rig& r, const std::string& name, const std::string& data,
                  u32 mode = MODE_NEWFILE) {
    r.str(kData + 0x600, name);
    const u32 fh = r.call(dos_lvo::Open, kData + 0x600, mode);
    CHECK(fh != 0);
    for (usize i = 0; i < data.size(); ++i) {
        r.put8(kArray + static_cast<u32>(i), static_cast<u8>(data[i]));
    }
    const u32 written = r.call(dos_lvo::Write, fh, kArray, static_cast<u32>(data.size()));
    r.call(dos_lvo::Close, fh);
    return written;
}

// The file's first 2048 bytes.
std::string read_file_of(Rig& r, const std::string& name) {
    r.str(kData + 0x600, name);
    const u32 fh = r.call(dos_lvo::Open, kData + 0x600, MODE_OLDFILE);
    CHECK(fh != 0);
    const u32 n = r.call(dos_lvo::Read, fh, kArray, 2048);
    r.call(dos_lvo::Close, fh);
    std::string out;
    for (u32 i = 0; i < n && i < 2048; ++i) {
        out.push_back(static_cast<char>(r.get8(kArray + i)));
    }
    return out;
}

// Fills the FileInfoBlock at fib with what the name has; false when it
// cannot be locked.
bool examine_name(Rig& r, const std::string& name, u32 fib) {
    r.str(kData + 0x600, name);
    const u32 lock = r.call(dos_lvo::Lock, kData + 0x600, SHARED_LOCK);
    if (lock == 0) {
        return false;
    }
    const bool examined = r.call(dos_lvo::Examine, lock, fib) == DOSTRUE;
    r.call(dos_lvo::UnLock, lock);
    return examined;
}

// The blocks Info says are in use on the volume the name is on.
u32 blocks_used(Rig& r, const std::string& name) {
    r.str(kData + 0x600, name);
    const u32 lock = r.call(dos_lvo::Lock, kData + 0x600, SHARED_LOCK);
    CHECK(lock != 0);
    const u32 id = kData + 0x400;
    CHECK_EQ(r.call(dos_lvo::Info, lock, id), DOSTRUE);
    r.call(dos_lvo::UnLock, lock);
    return r.get32(id + id_NumBlocksUsed);
}

// A name written where a call takes it; its address.
u32 name_at(Rig& r, u32 at, const std::string& name) {
    r.str(at, name);
    return at;
}

void put_err_str_writes_to_the_error_stream() {
    Rig r;
    // No error stream: Output() takes it.
    r.str(kData, "oops");
    CHECK_EQ(r.call(dos_lvo::PutErrStr, kData), 0u);
    CHECK(g_console == "oops");
    // An empty string writes nothing and succeeds.
    g_console.clear();
    r.str(kData, "");
    CHECK_EQ(r.call(dos_lvo::PutErrStr, kData), 0u);
    CHECK(g_console.empty());
    // A set error stream takes it, and Output() gets nothing.
    r.str(kData + 0x300, "RAM:err");
    const u32 fh = r.call(dos_lvo::Open, kData + 0x300, MODE_NEWFILE);
    CHECK(fh != 0);
    r.put32(r.proc() + pr_CES, fh);
    r.str(kData, "bad thing\n");
    CHECK_EQ(r.call(dos_lvo::PutErrStr, kData), 0u);
    CHECK(g_console.empty());
    r.put32(r.proc() + pr_CES, 0);
    CHECK_EQ(r.call(dos_lvo::Close, fh), DOSTRUE);
    CHECK(read_file_of(r, "RAM:err") == "bad thing\n");
    // An error stream that is no handle fails, without falling back.
    r.put32(r.proc() + pr_CES, 12345);
    g_lines.clear();
    r.str(kData, "x");
    CHECK_EQ(as_signed(r.call(dos_lvo::PutErrStr, kData)), -1);
    CHECK_EQ(r.io_err(), ERROR_INVALID_LOCK);
    CHECK(logged_containing("dos: PutErrStr to a bad file handle"));
    CHECK(g_console.empty());
    r.put32(r.proc() + pr_CES, 0);
    // A string that runs to the end of memory is printed up to there.
    r.str(kTestGuestBytes - 3, "ab");
    r.put8(kTestGuestBytes - 1, 'c');
    r.cpu().d[1] = kTestGuestBytes - 3;
    CHECK_EQ(r.dos(dos_lvo::PutErrStr), ExitReason::BusError);
    CHECK(g_console == "abc");
}

std::string pattern_text(u32 length) {
    std::string out;
    for (u32 i = 0; i < length; ++i) {
        out.push_back(static_cast<char>('a' + (i * 7) % 26));
    }
    return out;
}

void redirected_output_reaches_a_partition() {
    DiskPartition disk;
    Rig r(with_partitions(nullptr, {&disk}));
    g_dos.set_clock(disk_clock);
    const u32 fh = g_dos.open_redirection("dh0:note", true, false);
    CHECK(fh != 0);
    const u8 text[] = {'h', 'e', 'j', '\n'};
    CHECK(g_dos.write_handle(fh, text, 4));
    g_dos.close_redirection(fh);
    CHECK(read_file_of(r, "DH0:note") == "hej\n");
}

void a_new_file_on_a_partition_is_written_and_flushed() {
    Floppy df0(build_adf("HombreTest", false, standard_files()));
    DiskPartition disk;
    Rig r(with_partitions(&df0.volume, {&disk}));
    g_dos.set_clock(disk_clock);
    CHECK_EQ(disk.flushes, 0u);

    // Open creates the file and flushes once; Write stores without a flush,
    // and Close of the written handle flushes. Read and an Open that changes
    // nothing do not.
    r.str(kData + 0x600, "DH0:Note");
    const u32 fh = r.call(dos_lvo::Open, kData + 0x600, MODE_NEWFILE);
    CHECK(fh != 0);
    CHECK_EQ(disk.flushes, 1u);
    r.str(kData + 0x700, "hello disk");
    CHECK_EQ(r.call(dos_lvo::Write, fh, kData + 0x700, 10), 10u);
    CHECK_EQ(disk.flushes, 1u);
    CHECK_EQ(r.call(dos_lvo::Close, fh), DOSTRUE);
    CHECK(read_file_of(r, "DH0:Note") == "hello disk");
    CHECK(read_file_of(r, "Work:Note") == "hello disk");
    CHECK_EQ(disk.flushes, 2u);

    // The directory entry has the size and the date the clock gave.
    const u32 fib = kData + 0x800;
    CHECK(examine_name(r, "DH0:Note", fib));
    CHECK(r.read_str(fib + fib_FileName) == "Note");
    CHECK_EQ(r.get32(fib + fib_Size), 10u);
    CHECK_EQ(r.get32(fib + fib_DateStamp + ds_Days), 1000u);
    CHECK_EQ(r.get32(fib + fib_DateStamp + ds_Minute), 61u);
    CHECK_EQ(r.get32(fib + fib_DateStamp + ds_Tick), 7u);
    CHECK_SOUND(disk.volume);

    // NEWFILE on a file that is there empties it; READWRITE makes a missing
    // one and opens an existing one as it is; OLDFILE of a missing one fails.
    r.str(kData + 0x600, "DH0:Note");
    const u32 again = r.call(dos_lvo::Open, kData + 0x600, MODE_NEWFILE);
    CHECK(again != 0);
    CHECK_EQ(disk.flushes, 3u);
    r.call(dos_lvo::Close, again);
    CHECK(read_file_of(r, "DH0:Note").empty());
    CHECK_EQ(write_file_in(r, "DH0:Fresh", "abc", MODE_READWRITE), 3u);
    CHECK_EQ(write_file_in(r, "DH0:Fresh", "Z", MODE_READWRITE), 1u);
    CHECK(read_file_of(r, "DH0:Fresh") == "Zbc");
    const u32 flushes = disk.flushes;
    r.str(kData + 0x600, "DH0:Missing");
    CHECK_EQ(r.call(dos_lvo::Open, kData + 0x600, MODE_OLDFILE), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_NOT_FOUND);
    r.str(kData + 0x600, "DH0:Nowhere/File");
    CHECK_EQ(r.call(dos_lvo::Open, kData + 0x600, MODE_NEWFILE), 0u);
    CHECK_EQ(r.io_err(), ERROR_DIR_NOT_FOUND);
    CHECK_EQ(disk.flushes, flushes);
    CHECK_SOUND(disk.volume);
}

void a_file_is_overwritten_extended_and_resized_in_place() {
    for (const u8 dos_type : {u8{0}, u8{1}}) {
        Floppy df0(build_adf("HombreTest", false, standard_files()));
        DiskPartition disk(dos_type);
        Rig r(with_partitions(&df0.volume, {&disk}));
        g_dos.set_clock(disk_clock);
        const std::string content = pattern_text(1300);
        CHECK_EQ(write_file_in(r, "DH0:Big", content), 1300u);
        CHECK(read_file_of(r, "DH0:Big") == content);

        // Seek, and Write over the bytes at the position.
        r.str(kData + 0x600, "DH0:Big");
        u32 fh = r.call(dos_lvo::Open, kData + 0x600, MODE_READWRITE);
        CHECK(fh != 0);
        CHECK_EQ(r.call(dos_lvo::Seek, fh, 600, OFFSET_BEGINNING), 0u);
        r.str(kData + 0x700, "XXXX");
        CHECK_EQ(r.call(dos_lvo::Write, fh, kData + 0x700, 4), 4u);
        std::string expected = content;
        expected.replace(600, 4, "XXXX");

        // Seek to the end and append.
        CHECK_EQ(r.call(dos_lvo::Seek, fh, 0, OFFSET_END), 604u);
        r.str(kData + 0x700, "tail");
        CHECK_EQ(r.call(dos_lvo::Write, fh, kData + 0x700, 4), 4u);
        expected += "tail";
        CHECK_EQ(r.call(dos_lvo::Close, fh), DOSTRUE);
        CHECK(read_file_of(r, "DH0:Big") == expected);
        CHECK_SOUND(disk.volume);

        // SetFileSize shrinks the file and grows it with zeros, in every
        // mode of offset, one flush each.
        fh = r.call(dos_lvo::Open, kData + 0x600, MODE_READWRITE);
        CHECK(fh != 0);
        const u32 flushes = disk.flushes;
        CHECK_EQ(r.call(dos_lvo::SetFileSize, fh, 700, OFFSET_BEGINNING), 700u);
        CHECK_EQ(disk.flushes, flushes + 1);
        CHECK(read_file_of(r, "DH0:Big") == expected.substr(0, 700));
        CHECK_EQ(r.call(dos_lvo::SetFileSize, fh, 1000, OFFSET_CURRENT), 1000u);
        CHECK_EQ(r.call(dos_lvo::SetFileSize, fh, 0xFFFFFFF4, OFFSET_END), 988u);
        CHECK_EQ(disk.flushes, flushes + 3);
        const std::string grown = read_file_of(r, "DH0:Big");
        CHECK_EQ(grown.size(), 988u);
        CHECK(grown.substr(0, 700) == expected.substr(0, 700));
        CHECK(grown.substr(700) == std::string(288, '\0'));
        CHECK_EQ(r.call(dos_lvo::SetFileSize, fh, 0, OFFSET_BEGINNING), 0u);
        CHECK_EQ(r.call(dos_lvo::Close, fh), DOSTRUE);
        CHECK(read_file_of(r, "DH0:Big").empty());
        CHECK_SOUND(disk.volume);
    }
}

// A good Seek or SetFileSize clears the error an earlier call left.
void seek_and_set_file_size_clear_io_err() {
    DiskPartition disk(0);
    Rig r(with_partitions(nullptr, {&disk}));
    g_dos.set_clock(disk_clock);
    for (const char* name : {"DH0:Err", "RAM:Err"}) {
        CHECK_EQ(write_file_in(r, name, "abc"), 3u);
        r.str(kData + 0x600, name);
        const u32 fh = r.call(dos_lvo::Open, kData + 0x600, MODE_READWRITE);
        CHECK(fh != 0);
        CHECK_EQ(as_signed(r.call(dos_lvo::Seek, fh, 100, OFFSET_BEGINNING)), -1);
        CHECK_EQ(r.io_err(), ERROR_SEEK_ERROR);
        CHECK_EQ(r.call(dos_lvo::Seek, fh, 1, OFFSET_BEGINNING), 0u);
        CHECK_EQ(r.io_err(), 0u);
        CHECK_EQ(as_signed(r.call(dos_lvo::Seek, fh, 100, OFFSET_BEGINNING)), -1);
        CHECK_EQ(r.io_err(), ERROR_SEEK_ERROR);
        CHECK_EQ(r.call(dos_lvo::SetFileSize, fh, 2, OFFSET_BEGINNING), 2u);
        CHECK_EQ(r.io_err(), 0u);
        CHECK_EQ(r.call(dos_lvo::Close, fh), DOSTRUE);
    }
}

// A handle locks a record of its file; another handle that overlaps it is
// kept out until the first gives the record back.
void records_of_a_file_are_locked() {
    DiskPartition disk(0);
    Rig r(with_partitions(nullptr, {&disk}));
    g_dos.set_clock(disk_clock);
    for (const char* name : {"DH0:Rec", "RAM:Rec"}) {
        CHECK_EQ(write_file_in(r, name, "0123456789"), 10u);
        r.str(kData + 0x600, name);
        const u32 a = r.call(dos_lvo::Open, kData + 0x600, MODE_OLDFILE);
        const u32 b = r.call(dos_lvo::Open, kData + 0x600, MODE_OLDFILE);
        CHECK(a != 0);
        CHECK(b != 0);
        const auto lock = [&](u32 fh, u32 offset, u32 length, u32 mode, u32 timeout) {
            return r.call(dos_lvo::LockRecord, fh, offset, length, mode, timeout);
        };
        const auto unlock = [&](u32 fh, u32 offset, u32 length) {
            return r.call(dos_lvo::UnLockRecord, fh, offset, length);
        };

        CHECK_EQ(lock(a, 0, 10, 0, 0), DOSTRUE);
        CHECK_EQ(r.io_err(), 0u);
        // Exclusive immediate collides at once; waiting runs out at once.
        CHECK_EQ(lock(b, 5, 10, 1, 0), 0u);
        CHECK_EQ(r.io_err(), ERROR_LOCK_COLLISION);
        CHECK_EQ(lock(b, 5, 10, 0, 0), 0u);
        CHECK_EQ(r.io_err(), ERROR_LOCK_TIMEOUT);
        // Records that only touch do not collide.
        CHECK_EQ(lock(b, 10, 5, 1, 0), DOSTRUE);
        // Records of one handle never collide.
        CHECK_EQ(lock(a, 0, 10, 1, 0), DOSTRUE);
        // UnLockRecord wants the same handle, offset and length.
        CHECK_EQ(unlock(a, 0, 9), 0u);
        CHECK_EQ(r.io_err(), ERROR_RECORD_NOT_LOCKED);
        CHECK_EQ(unlock(b, 0, 10), 0u);
        CHECK_EQ(r.io_err(), ERROR_RECORD_NOT_LOCKED);
        CHECK_EQ(unlock(a, 0, 10), DOSTRUE);
        CHECK_EQ(unlock(a, 0, 10), DOSTRUE);
        CHECK_EQ(unlock(a, 0, 10), 0u);
        CHECK_EQ(r.io_err(), ERROR_RECORD_NOT_LOCKED);
        // Shared with shared does not collide.
        CHECK_EQ(lock(a, 20, 5, 3, 0), DOSTRUE);
        CHECK_EQ(lock(b, 20, 5, 3, 0), DOSTRUE);
        CHECK_EQ(lock(a, 40, 5, 2, 0), DOSTRUE);
        CHECK_EQ(lock(b, 42, 1, 1, 0), 0u);
        CHECK_EQ(r.io_err(), ERROR_LOCK_COLLISION);
        // Closing a handle gives its records back.
        CHECK_EQ(r.call(dos_lvo::Close, a), DOSTRUE);
        CHECK_EQ(lock(b, 42, 1, 1, 0), DOSTRUE);
        CHECK_EQ(r.call(dos_lvo::Close, b), DOSTRUE);
    }

    // No memory for one more record is an error, and the handle still closes.
    r.str(kData + 0x600, "RAM:Rec");
    const u32 many = r.call(dos_lvo::Open, kData + 0x600, MODE_OLDFILE);
    const auto take = TableMemory::take;
    TableMemory::take = [](usize) -> void* { return nullptr; };
    u32 taken = 0;
    while (taken < 1000 && r.call(dos_lvo::LockRecord, many, taken, 1, 1, 0) != 0) {
        ++taken;
    }
    TableMemory::take = take;
    CHECK(taken < 1000);
    CHECK_EQ(r.io_err(), ERROR_NO_FREE_STORE);
    CHECK_EQ(r.call(dos_lvo::LockRecord, many, 0, 1, 1, 0), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::Close, many), DOSTRUE);

    // A handle that is not a file has no records, and no error.
    r.str(kData + 0x600, "NIL:");
    const u32 nil = r.call(dos_lvo::Open, kData + 0x600, MODE_NEWFILE);
    CHECK(nil != 0);
    CHECK_EQ(r.call(dos_lvo::LockRecord, nil, 0, 10, 0, 0), 0u);
    CHECK_EQ(r.io_err(), 0u);
    CHECK_EQ(r.call(dos_lvo::UnLockRecord, nil, 0, 10), 0u);
    CHECK_EQ(r.io_err(), 0u);
    CHECK_EQ(r.call(dos_lvo::Close, nil), DOSTRUE);
    CHECK_SOUND(disk.volume);
}

// A list of records is taken and given back in one call. LockRecords stops at
// the first failure and hands back what that call had locked before it;
// UnLockRecords goes on past failures and reports the last record it handled.
void lists_of_records_are_locked_together() {
    DiskPartition disk(0);
    Rig r(with_partitions(nullptr, {&disk}));
    g_dos.set_clock(disk_clock);
    CHECK_EQ(write_file_in(r, "RAM:Rec", "0123456789"), 10u);
    r.str(kData + 0x600, "RAM:Rec");
    const u32 a = r.call(dos_lvo::Open, kData + 0x600, MODE_OLDFILE);
    const u32 b = r.call(dos_lvo::Open, kData + 0x600, MODE_OLDFILE);
    CHECK(a != 0);
    CHECK(b != 0);

    const u32 array = kData + 0x900;
    const auto put = [&](u32 at, u32 fh, u32 offset, u32 length, u32 mode = 0) {
        r.put32(at, fh);
        r.put32(at + 4, offset);
        r.put32(at + 8, length);
        r.put32(at + 12, mode);
        return at + 16;
    };

    // Every record of the list locked gives DOSTRUE.
    u32 at = put(array, a, 0, 10, 1);
    at = put(at, a, 20, 10, 1);
    r.put32(at, 0);
    CHECK_EQ(r.call(dos_lvo::LockRecords, array, 0), DOSTRUE);
    CHECK_EQ(r.io_err(), 0u);

    // The second record collides, so the first is given back again.
    at = put(array, b, 40, 5, 1);
    at = put(at, b, 25, 1, 1);
    r.put32(at, 0);
    CHECK_EQ(r.call(dos_lvo::LockRecords, array, 0), 0u);
    CHECK_EQ(r.io_err(), ERROR_LOCK_COLLISION);
    CHECK_EQ(r.call(dos_lvo::LockRecord, a, 40, 5, 1, 0), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::UnLockRecord, a, 40, 5), DOSTRUE);

    // Unlocking a record nobody holds fails, and both of them do.
    at = put(array, a, 1, 1);
    at = put(at, a, 2, 2);
    r.put32(at, 0);
    CHECK_EQ(r.call(dos_lvo::UnLockRecords, array), 0u);
    CHECK_EQ(r.io_err(), ERROR_RECORD_NOT_LOCKED);

    // One record in the middle that is not locked leaves the others released.
    at = put(array, a, 0, 10);
    at = put(at, a, 99, 1);
    at = put(at, a, 20, 10);
    r.put32(at, 0);
    CHECK_EQ(r.call(dos_lvo::UnLockRecords, array), 0u);
    CHECK_EQ(r.io_err(), 0u);
    CHECK_EQ(r.call(dos_lvo::LockRecord, b, 0, 30, 1, 0), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::UnLockRecord, b, 0, 30), DOSTRUE);

    // A list with no record in it is done already.
    r.put32(array, 0);
    CHECK_EQ(r.call(dos_lvo::LockRecords, array, 0), DOSTRUE);
    CHECK_EQ(r.io_err(), 0u);
    CHECK_EQ(r.call(dos_lvo::UnLockRecords, array), DOSTRUE);
    CHECK_EQ(r.io_err(), 0u);

    CHECK_EQ(r.call(dos_lvo::Close, a), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::Close, b), DOSTRUE);
    CHECK_SOUND(disk.volume);
}

void a_write_past_the_end_of_a_shortened_file_fills_the_gap_with_zeros() {
    Floppy df0(build_adf("HombreTest", false, standard_files()));
    DiskPartition disk;
    Rig r(with_partitions(&df0.volume, {&disk}));
    CHECK_EQ(write_file_in(r, "DH0:Gap", pattern_text(100)), 100u);

    // The second handle cuts the file below the first one's position.
    r.str(kData + 0x600, "DH0:Gap");
    const u32 first = r.call(dos_lvo::Open, kData + 0x600, MODE_READWRITE);
    const u32 second = r.call(dos_lvo::Open, kData + 0x600, MODE_READWRITE);
    CHECK(first != 0);
    CHECK(second != 0);
    CHECK_EQ(r.call(dos_lvo::Seek, first, 0, OFFSET_END), 0u);
    CHECK_EQ(r.call(dos_lvo::SetFileSize, second, 10, OFFSET_BEGINNING), 10u);
    r.str(kData + 0x700, "Z");
    CHECK_EQ(r.call(dos_lvo::Write, first, kData + 0x700, 1), 1u);
    r.call(dos_lvo::Close, first);
    r.call(dos_lvo::Close, second);
    const std::string got = read_file_of(r, "DH0:Gap");
    CHECK_EQ(got.size(), 101u);
    CHECK(got.substr(0, 10) == pattern_text(100).substr(0, 10));
    CHECK(got.substr(10, 90) == std::string(90, '\0'));
    CHECK_EQ(got[100], 'Z');
    CHECK_SOUND(disk.volume);
}

// Relabel gives the volume of a partition a new name, on the disk and in
// the list, whichever of its two names tells it; the packet does the same.
void relabel_renames_a_volume_on_a_partition() {
    Floppy df0(build_adf("HombreTest", false, standard_files()));
    DiskPartition disk;
    Rig r(with_partitions(&df0.volume, {&disk}));
    const u32 work = r.call(dos_lvo::Lock, name_at(r, kData, "Work:"), SHARED_LOCK);
    CHECK(work != 0);
    r.call(dos_lvo::UnLock, work);

    CHECK_EQ(r.call(dos_lvo::Relabel, name_at(r, kData, "DH0:"), name_at(r, kData + 0x40, "Data")),
             DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::Lock, name_at(r, kData, "Work:"), SHARED_LOCK), 0u);
    const u32 data = r.call(dos_lvo::Lock, name_at(r, kData, "Data:"), SHARED_LOCK);
    CHECK(data != 0);
    r.call(dos_lvo::UnLock, data);
    // The root block carries it: a new mount reads it.
    CHECK(std::string(disk.volume.name) == "Work");
    disk.mount();
    CHECK(std::string(disk.volume.name) == "Data");
    CHECK_SOUND(disk.volume);

    // The volume name tells the drive as well; a change of case is allowed.
    CHECK_EQ(r.call(dos_lvo::Relabel, name_at(r, kData, "Data:"), name_at(r, kData + 0x40, "DATA")),
             DOSTRUE);
    disk.mount();
    CHECK(std::string(disk.volume.name) == "DATA");

    // The packet takes the name as a BSTR.
    const u32 dp = r.call(dos_lvo::GetDeviceProc, name_at(r, kData, "DH0:"), 0);
    CHECK(dp != 0);
    const u32 port = r.get32(dp + dvp_Port);
    const u32 bstr = kData + 0x80;
    r.put8(bstr, 5);
    for (u32 i = 0; i < 5; ++i) {
        r.put8(bstr + 1 + i, static_cast<u8>("Third"[i]));
    }
    CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_RENAME_DISK, bstr >> 2), DOSTRUE);
    r.call(dos_lvo::FreeDeviceProc, dp);
    disk.mount();
    CHECK(std::string(disk.volume.name) == "Third");
    CHECK_EQ(r.call(dos_lvo::Relabel, name_at(r, kData, "Third:"), name_at(r, kData + 0x40, "DATA")),
             DOSTRUE);
    disk.mount();

    // Refused: another volume's name, a name with a colon, an empty or too
    // long one, a drive that is not mounted and a disk that cannot be written.
    CHECK_EQ(r.call(dos_lvo::Relabel, name_at(r, kData, "DH0:"),
                    name_at(r, kData + 0x40, "HombreTest")),
             DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_EXISTS);
    CHECK_EQ(r.call(dos_lvo::Relabel, name_at(r, kData, "DH0:"), name_at(r, kData + 0x40, "A:B")),
             DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_INVALID_COMPONENT_NAME);
    CHECK_EQ(r.call(dos_lvo::Relabel, name_at(r, kData, "DH0:"), name_at(r, kData + 0x40, "")),
             DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_INVALID_COMPONENT_NAME);
    CHECK_EQ(r.call(dos_lvo::Relabel, name_at(r, kData, "DH0:"),
                    name_at(r, kData + 0x40, "ABCDEFGHIJKLMNOPQRSTUVWXYZ012345")),
             DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_INVALID_COMPONENT_NAME);
    CHECK_EQ(r.call(dos_lvo::Relabel, name_at(r, kData, "NoSuch:"), name_at(r, kData + 0x40, "X")),
             DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_DEVICE_NOT_MOUNTED);
    CHECK_EQ(r.call(dos_lvo::Relabel, name_at(r, kData, "DF0:"), name_at(r, kData + 0x40, "X")),
             DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);
    disk.mount();
    CHECK(std::string(disk.volume.name) == "DATA");
}

// Inhibit holds a drive's disk out of use: it reads as no disk and what was
// locked on it is gone. Released, the disk is read in again, as a disk tool
// may have formatted it meanwhile; the packet does the same.
void inhibit_holds_a_disk_out_of_use_and_reads_it_again() {
    Floppy df0(build_adf("HombreTest", false, standard_files()));
    DiskPartition disk;
    Rig r(with_partitions(&df0.volume, {&disk}));
    const u32 lock = r.call(dos_lvo::Lock, name_at(r, kData, "Work:"), SHARED_LOCK);
    CHECK(lock != 0);

    CHECK_EQ(r.call(dos_lvo::Inhibit, name_at(r, kData, "DH0:"), DOSTRUE), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::Lock, name_at(r, kData, "Work:"), SHARED_LOCK), 0u);
    CHECK_EQ(r.call(dos_lvo::Lock, name_at(r, kData, "DH0:"), SHARED_LOCK), 0u);
    CHECK_EQ(r.io_err(), ERROR_NO_DISK);
    // Twice is no harm.
    CHECK_EQ(r.call(dos_lvo::Inhibit, name_at(r, kData, "DH0:"), DOSTRUE), DOSTRUE);
    // A tool formats the disk meanwhile.
    CHECK(adf_format(disk.source(), 0, disk.blocks, 2, 1, "Fresh", kFormatDay) == FsError::Ok);
    CHECK_EQ(r.call(dos_lvo::Inhibit, name_at(r, kData, "DH0:"), DOSFALSE), DOSTRUE);
    const u32 fresh = r.call(dos_lvo::Lock, name_at(r, kData, "Fresh:"), SHARED_LOCK);
    CHECK(fresh != 0);
    r.call(dos_lvo::UnLock, fresh);
    CHECK_EQ(r.call(dos_lvo::Lock, name_at(r, kData, "Work:"), SHARED_LOCK), 0u);
    // Released twice is no harm either.
    CHECK_EQ(r.call(dos_lvo::Inhibit, name_at(r, kData, "DH0:"), DOSFALSE), DOSTRUE);

    // The packet: the disk of a floppy is held and comes back as it was.
    const u32 dp = r.call(dos_lvo::GetDeviceProc, name_at(r, kData, "DF0:"), 0);
    CHECK(dp != 0);
    const u32 port = r.get32(dp + dvp_Port);
    CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_INHIBIT, DOSTRUE), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::Lock, name_at(r, kData, "HombreTest:"), SHARED_LOCK), 0u);
    CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_INHIBIT, DOSFALSE), DOSTRUE);
    r.call(dos_lvo::FreeDeviceProc, dp);
    const u32 back = r.call(dos_lvo::Lock, name_at(r, kData, "HombreTest:"), SHARED_LOCK);
    CHECK(back != 0);
    r.call(dos_lvo::UnLock, back);

    CHECK_EQ(r.call(dos_lvo::Inhibit, name_at(r, kData, "NoSuch:"), DOSTRUE), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_DEVICE_NOT_MOUNTED);
}

// A floppy in DF0: that can be written, formatted with a valid bitmap, as
// the kernel hands one to dos.
struct WritableFloppy {
    explicit WritableFloppy(const char* name = "Scratch") : bytes(901120) {
        CHECK(adf_format(source(), 0, kBlocks, 2, 1, name, kFormatDay) == FsError::Ok);
        CHECK(adf_mount_floppy(source(), kBlocks, volume) == FsError::Ok);
    }
    WritableFloppy(const WritableFloppy&) = delete;
    WritableFloppy& operator=(const WritableFloppy&) = delete;

    static constexpr u32 kBlocks = 1760;

    static bool read(void* ctx, u32 block, u8* out) {
        const WritableFloppy& f = *static_cast<const WritableFloppy*>(ctx);
        if (block >= kBlocks) {
            return false;
        }
        std::memcpy(out, f.bytes.data() + static_cast<usize>(block) * 512, 512);
        return true;
    }
    static bool write(void* ctx, u32 block, const u8* data) {
        WritableFloppy& f = *static_cast<WritableFloppy*>(ctx);
        if (block >= kBlocks) {
            return false;
        }
        std::memcpy(f.bytes.data() + static_cast<usize>(block) * 512, data, 512);
        return true;
    }
    static bool flush(void*) { return true; }

    BlockSource source() {
        return BlockSource{this, read, protect ? nullptr : write, protect ? nullptr : flush};
    }

    static bool get(void* ctx, u32 drive, BlockSource& out, u32& blocks) {
        WritableFloppy& f = *static_cast<WritableFloppy*>(ctx);
        out = f.source();
        blocks = kBlocks;
        return drive == 0;
    }

    FloppyMedium medium() { return FloppyMedium{this, get}; }

    std::vector<u8> bytes;
    AdfVolume volume{};
    bool protect = false;
};

// A floppy that was no DOS disk when held is read again when released.
void inhibit_reads_a_formatted_floppy_in() {
    WritableFloppy floppy;
    std::fill(floppy.bytes.begin(), floppy.bytes.end(), u8{0});
    DiskPartition disk;
    Drives drives = with_partitions(nullptr, {&disk});
    drives.not_dos[0] = true;
    drives.floppy_medium = floppy.medium();
    Rig r(drives);

    CHECK_EQ(r.call(dos_lvo::Inhibit, name_at(r, kData, "DF0:"), DOSTRUE), DOSTRUE);
    CHECK(adf_format(floppy.source(), 0, floppy.kBlocks, 2, 1, "Fresh", kFormatDay) ==
          FsError::Ok);
    CHECK_EQ(r.call(dos_lvo::Inhibit, name_at(r, kData, "DF0:"), DOSFALSE), DOSTRUE);
    const u32 fresh = r.call(dos_lvo::Lock, name_at(r, kData, "Fresh:"), SHARED_LOCK);
    CHECK(fresh != 0);
    r.call(dos_lvo::UnLock, fresh);
}

// Format writes an empty volume on an inhibited floppy, through the call or
// the packet.
void format_writes_an_empty_volume_on_a_floppy() {
    WritableFloppy floppy("Old");
    DiskPartition disk;
    Drives drives = with_partitions(&floppy.volume, {&disk});
    drives.floppy_medium = floppy.medium();
    Rig r(drives);
    const u32 name = name_at(r, kData + 0x40, "Blank");
    const u32 df0 = name_at(r, kData, "DF0:");
    const u32 ffs = ID_DOS_DISK | 1;

    CHECK_EQ(r.call(dos_lvo::Format, df0, name, ffs), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_IN_USE);
    CHECK_EQ(r.call(dos_lvo::Inhibit, df0, DOSTRUE), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::Format, df0, name, ID_DOS_DISK | 4), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_WRONG_TYPE);
    CHECK_EQ(r.call(dos_lvo::Format, df0, name_at(r, kData + 0x80, "A:B"), ffs), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_INVALID_COMPONENT_NAME);
    CHECK_EQ(r.call(dos_lvo::Format, name_at(r, kData + 0x80, "DH0:"), name, ffs), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_IN_USE);
    floppy.protect = true;
    CHECK_EQ(r.call(dos_lvo::Format, df0, name, ffs), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);
    floppy.protect = false;

    CHECK_EQ(r.call(dos_lvo::Format, df0, name, ffs), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::Inhibit, df0, DOSFALSE), DOSTRUE);
    const u32 blank = r.call(dos_lvo::Lock, name_at(r, kData + 0x80, "Blank:"), SHARED_LOCK);
    CHECK(blank != 0);
    r.call(dos_lvo::UnLock, blank);
    Dos::VolumeInfo info{};
    CHECK(g_dos.volume_info("DF0:", info));
    CHECK(info.writable);

    const u32 dp = r.call(dos_lvo::GetDeviceProc, df0, 0);
    CHECK(dp != 0);
    const u32 port = r.get32(dp + dvp_Port);
    const u32 bstr = kData + 0xC0;
    r.put8(bstr, 3);
    for (u32 i = 0; i < 3; ++i) {
        r.put8(bstr + 1 + i, static_cast<u8>("New"[i]));
    }
    CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_INHIBIT, DOSTRUE), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_FORMAT, bstr >> 2, ffs), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_INHIBIT, DOSFALSE), DOSTRUE);
    r.call(dos_lvo::FreeDeviceProc, dp);
    const u32 fresh = r.call(dos_lvo::Lock, name_at(r, kData + 0x80, "New:"), SHARED_LOCK);
    CHECK(fresh != 0);
    r.call(dos_lvo::UnLock, fresh);
}

// The state ACTION_DISK_INFO tells of a device.
u32 disk_state(Rig& r, const char* device) {
    const u32 id = kData + 0x400;
    const u32 dp = r.call(dos_lvo::GetDeviceProc, name_at(r, kData + 0x380, device), 0);
    CHECK(dp != 0);
    CHECK_EQ(r.call(dos_lvo::DoPkt, r.get32(dp + dvp_Port), ACTION_DISK_INFO, id >> 2),
             DOSTRUE);
    r.call(dos_lvo::FreeDeviceProc, dp);
    return r.get32(id + id_DiskState);
}

// Format asks whether a disk without a volume can be written before it makes
// one there.
void a_blank_disk_tells_whether_it_can_be_written() {
    for (const bool protect : {false, true}) {
        const u32 state = protect ? ID_WRITE_PROTECTED : ID_VALIDATED;
        WritableFloppy floppy;
        floppy.protect = protect;
        DiskPartition disk;
        if (protect) {
            disk.volume.source.write = nullptr;
        }
        Drives drives = with_partitions(nullptr, {&disk});
        drives.not_dos[0] = true;
        drives.not_dos[kFloppyDrives] = true;
        drives.floppy_medium = floppy.medium();
        Rig r(drives);
        for (const char* device : {"DF0:", "DH0:"}) {
            CHECK_EQ(disk_state(r, device), state);
            CHECK_EQ(r.call(dos_lvo::Inhibit, name_at(r, kData, device), DOSTRUE), DOSTRUE);
            CHECK_EQ(disk_state(r, device), state);
        }
    }
}

// A partition HDToolBox has just made holds no volume, but it is a device all
// the same, which Format makes a volume on; one that is in use is formatted
// anew.
void format_makes_a_volume_on_a_partition() {
    Floppy df0(build_adf("HombreTest", false, standard_files()));
    DiskPartition disk;
    CHECK(disk.volume.source.write != nullptr);
    Drives drives = with_partitions(&df0.volume, {&disk});
    drives.not_dos[kFloppyDrives] = true;
    Rig r(drives);
    const u32 dh0 = name_at(r, kData, "DH0:");
    const u32 ffs = ID_DOS_DISK | 1;
    CHECK(g_dos.not_dos_disk(kFloppyDrives));
    CHECK_EQ(r.call(dos_lvo::Lock, dh0, SHARED_LOCK), 0u);
    CHECK_EQ(r.io_err(), ERROR_NOT_A_DOS_DISK);

    // Held and released as it is, it stays what it was.
    std::vector<u8> zeros(512);
    CHECK(disk.source().write(disk.source().ctx, 0, zeros.data()));
    CHECK_EQ(r.call(dos_lvo::Inhibit, dh0, DOSTRUE), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::Inhibit, dh0, DOSFALSE), DOSTRUE);
    CHECK(g_dos.not_dos_disk(kFloppyDrives));

    for (const char* name : {"System", "Again"}) {
        CHECK_EQ(r.call(dos_lvo::Inhibit, dh0, DOSTRUE), DOSTRUE);
        CHECK_EQ(r.call(dos_lvo::Format, dh0, name_at(r, kData + 0x40, name), ffs), DOSTRUE);
        CHECK_EQ(r.call(dos_lvo::Inhibit, dh0, DOSFALSE), DOSTRUE);
        CHECK(!g_dos.not_dos_disk(kFloppyDrives));
        const u32 lock = r.call(dos_lvo::Lock,
                                name_at(r, kData + 0x80, (std::string(name) + ":").c_str()),
                                SHARED_LOCK);
        CHECK(lock != 0);
        r.call(dos_lvo::UnLock, lock);
        disk.mount();
        CHECK(std::string(disk.volume.name) == name);
        CHECK_SOUND(disk.volume);
    }
}

// The boot list starts with the drive the system came from; the others follow
// by priority, and a partition that is not bootable comes last.
void the_boot_list_has_every_device() {
    Floppy df0(build_adf("HombreTest", false, standard_files()));
    DiskPartition low;
    DiskPartition high;
    DiskPartition data;
    Drives drives = with_partitions(&df0.volume, {&low, &high, &data});
    for (u32 i = 0; i < 3; ++i) {
        drives.info[kFloppyDrives + i].device[2] = static_cast<char>('0' + i);
    }
    drives.info[kFloppyDrives].boot_pri = -5;
    drives.info[kFloppyDrives].bootable = true;
    drives.info[kFloppyDrives + 1].boot_pri = 2;
    drives.info[kFloppyDrives + 1].bootable = true;
    drives.info[kFloppyDrives + 2].boot_pri = 4;
    drives.info[kFloppyDrives + 2].bootable = false;
    const std::vector<std::pair<std::string, i32>> rest = {
        {"DH1", 2}, {"DH0", -5}, {"DF1", -10}, {"DF2", -20}, {"DF3", -30}, {"DH2", -128}};
    const auto listed = [](Rig& r) {
        std::vector<std::pair<std::string, i32>> all;
        u32 node = 0;
        i32 priority = 0;
        for (u32 i = 0; g_dos.boot_list_device(i, node, priority); ++i) {
            all.emplace_back(r.read_bstr(r.get32(node + dol_Name)), priority);
        }
        return all;
    };
    {
        Rig r(drives);
        auto wanted = rest;
        wanted.insert(wanted.begin(), {"DF0", 5});
        CHECK(listed(r) == wanted);
    }
    drives.volume[0] = nullptr;
    Rig r(drives);
    CHECK_EQ(g_dos.boot_volume(), kFloppyDrives + 1);
    auto wanted = rest;
    wanted.insert(wanted.begin() + 1, {"DF0", 5});
    CHECK(listed(r) == wanted);
}

// What dos writes on a floppy reaches the medium it was mounted from.
void writes_reach_a_writable_floppy() {
    WritableFloppy floppy;
    Drives drives;
    drives.volume[0] = &floppy.volume;
    Rig r(drives);
    const u32 handle = r.call(dos_lvo::Open, name_at(r, kData, "DF0:note"), MODE_NEWFILE);
    CHECK(handle != 0);
    r.str(kData + 0x40, "hej");
    CHECK_EQ(r.call(dos_lvo::Write, handle, kData + 0x40, 3), 3u);
    CHECK_EQ(r.call(dos_lvo::Close, handle), DOSTRUE);
    AdfVolume saved{};
    CHECK(adf_mount(floppy.bytes.data(), floppy.bytes.size(), saved) == FsError::Ok);
    DirEntry note{};
    CHECK(adf_find(saved, "note", note) == FsError::Ok);
    CHECK_EQ(note.size, 3u);
}

// A partition file a floppy drive saves its image to is out of use; its
// name may still change. A disk whose save failed is write-protected.
void a_saved_image_file_is_out_of_use() {
    WritableFloppy floppy;
    DiskPartition disk;
    Drives drives = with_partitions(&floppy.volume, {&disk});
    Rig r(drives);
    r.call(dos_lvo::UnLock,
           r.call(dos_lvo::CreateDir, name_at(r, kData, "DH0:Disks")));
    const u32 made =
        r.call(dos_lvo::Open, name_at(r, kData, "DH0:Disks/x.adf"), MODE_NEWFILE);
    CHECK(made != 0);
    CHECK_EQ(r.call(dos_lvo::Close, made), DOSTRUE);
    const u32 lock =
        r.call(dos_lvo::Lock, name_at(r, kData, "DH0:Disks/x.adf"), SHARED_LOCK);
    CHECK(lock != 0);
    r.call(dos_lvo::UnLock, lock);
    AdfVolume now{};
    CHECK(adf_mount_partition(disk.source(), 0, disk.blocks, 2, now) == FsError::Ok);
    DirEntry file{};
    CHECK(adf_find(now, "Disks/x.adf", file) == FsError::Ok);
    CHECK(!g_dos.file_in_use(kFloppyDrives, file.header_block));

    CHECK(g_dos.replace_disk(1, &floppy.volume, false,
                             ImageFile{true, kFloppyDrives, file.header_block}));
    CHECK(g_dos.file_in_use(kFloppyDrives, file.header_block));
    const u32 path = name_at(r, kData + 0x80, "DH0:Disks/x.adf");
    CHECK_EQ(r.call(dos_lvo::Lock, path, SHARED_LOCK), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_IN_USE);
    CHECK_EQ(r.call(dos_lvo::Open, path, MODE_OLDFILE), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_IN_USE);
    CHECK_EQ(r.call(dos_lvo::DeleteFile, path), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_IN_USE);
    CHECK_EQ(r.call(dos_lvo::Inhibit, name_at(r, kData, "DH0:"), DOSTRUE), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_IN_USE);
    CHECK_EQ(r.call(dos_lvo::Rename, path, name_at(r, kData + 0x40, "DH0:Disks/y.adf")),
             DOSTRUE);

    CHECK(g_dos.replace_disk(1, nullptr));
    const u32 again =
        r.call(dos_lvo::Lock, name_at(r, kData, "DH0:Disks/y.adf"), SHARED_LOCK);
    CHECK(again != 0);
    r.call(dos_lvo::UnLock, again);

    g_dos.protect_disk(0);
    Dos::VolumeInfo info{};
    CHECK(g_dos.volume_info("DF0:", info));
    CHECK(!info.writable);
    CHECK_EQ(r.call(dos_lvo::Open, name_at(r, kData, "DF0:note"), MODE_NEWFILE), 0u);
    CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);
}

void directories_are_made_renamed_and_deleted_on_a_partition() {
    Floppy df0(build_adf("HombreTest", false, standard_files()));
    DiskPartition disk;
    Rig r(with_partitions(&df0.volume, {&disk}));
    u32 seen = 0;
    const auto flushes_since = [&]() {
        const u32 n = disk.flushes - seen;
        seen = disk.flushes;
        return n;
    };

    // CreateDir gives an exclusive lock on the new directory, which keeps
    // other locks off it until it is let go.
    const u32 dir = r.call(dos_lvo::CreateDir, name_at(r, kData, "DH0:Dir"));
    CHECK(dir != 0);
    CHECK_EQ(flushes_since(), 1u);
    CHECK_EQ(r.get32((dir << 2) + fl_Access), static_cast<u32>(EXCLUSIVE_LOCK));
    r.str(kData + 0x40, "DH0:Dir");
    CHECK_EQ(r.call(dos_lvo::Lock, kData + 0x40, SHARED_LOCK), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_IN_USE);
    r.call(dos_lvo::UnLock, dir);
    const u32 fib = kData + 0x800;
    CHECK(examine_name(r, "DH0:Dir", fib));
    CHECK_EQ(as_signed(r.get32(fib + fib_DirEntryType)), 2);
    CHECK_EQ(r.call(dos_lvo::CreateDir, name_at(r, kData, "DH0:Dir")), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_EXISTS);
    CHECK_EQ(r.call(dos_lvo::CreateDir, name_at(r, kData, "DH0:No/Sub")), 0u);
    CHECK_EQ(r.io_err(), ERROR_DIR_NOT_FOUND);
    r.call(dos_lvo::UnLock, r.call(dos_lvo::CreateDir, name_at(r, kData, "DH0:Dir/Inner")));
    seen = disk.flushes;

    // Rename within a directory and into another, one flush each; the
    // object is where its new name says.
    CHECK_EQ(write_file_in(r, "DH0:Note", "contents"), 8u);
    seen = disk.flushes;
    CHECK_EQ(r.call(dos_lvo::Rename, name_at(r, kData, "DH0:Note"),
                    name_at(r, kData + 0x40, "DH0:Note2")),
             DOSTRUE);
    CHECK_EQ(flushes_since(), 1u);
    CHECK(read_file_of(r, "DH0:Note2") == "contents");
    CHECK_EQ(r.call(dos_lvo::Lock, name_at(r, kData, "DH0:Note"), SHARED_LOCK), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_NOT_FOUND);
    CHECK_EQ(r.call(dos_lvo::Rename, name_at(r, kData, "DH0:Note2"),
                    name_at(r, kData + 0x40, "DH0:Dir/Inner/Moved")),
             DOSTRUE);
    CHECK_EQ(flushes_since(), 1u);
    CHECK(read_file_of(r, "DH0:Dir/Inner/Moved") == "contents");
    CHECK_EQ(r.call(dos_lvo::Rename, name_at(r, kData, "DH0:Dir/Inner/Moved"),
                    name_at(r, kData + 0x40, "dh0:dir/MOVED")),
             DOSTRUE);
    CHECK(read_file_of(r, "DH0:Dir/Moved") == "contents");
    seen = disk.flushes;

    // A name that is taken, a directory moved into itself, another volume.
    CHECK_EQ(write_file_in(r, "DH0:Other", "x"), 1u);
    seen = disk.flushes;
    CHECK_EQ(r.call(dos_lvo::Rename, name_at(r, kData, "DH0:Other"),
                    name_at(r, kData + 0x40, "DH0:Dir/Moved")),
             DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_EXISTS);
    CHECK_EQ(r.call(dos_lvo::Rename, name_at(r, kData, "DH0:Dir"),
                    name_at(r, kData + 0x40, "DH0:Dir/Inner/Dir")),
             DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_IN_USE);
    CHECK_EQ(r.call(dos_lvo::Rename, name_at(r, kData, "DH0:Other"),
                    name_at(r, kData + 0x40, "DF0:Other")),
             DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_RENAME_ACROSS_DEVICES);
    CHECK_EQ(r.call(dos_lvo::Rename, name_at(r, kData, "DH0:Other"),
                    name_at(r, kData + 0x40, "RAM:Other")),
             DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_RENAME_ACROSS_DEVICES);
    CHECK_SOUND(disk.volume);

    // A lock on a renamed directory follows it, so names relative to it
    // still resolve.
    r.str(kData, "DH0:Dir");
    const u32 held = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(held != 0);
    CHECK_EQ(r.call(dos_lvo::Rename, name_at(r, kData, "DH0:Dir"),
                    name_at(r, kData + 0x40, "DH0:Folder")),
             DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::NameFromLock, held, kData + 0x200, 64), DOSTRUE);
    CHECK(r.read_str(kData + 0x200) == "Work:Folder");
    const u32 previous = r.call(dos_lvo::CurrentDir, held);
    CHECK(read_file_of(r, "Moved") == "contents");
    r.call(dos_lvo::CurrentDir, previous);
    r.call(dos_lvo::UnLock, held);

    // DeleteFile takes a file or an empty directory, and one flush each; a
    // directory with entries, a file in use and a protected one stay.
    seen = disk.flushes;
    CHECK_EQ(r.call(dos_lvo::DeleteFile, name_at(r, kData, "DH0:Folder/Moved")), DOSTRUE);
    CHECK_EQ(flushes_since(), 1u);
    CHECK_EQ(r.call(dos_lvo::DeleteFile, name_at(r, kData, "DH0:Folder")), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_DIRECTORY_NOT_EMPTY);
    CHECK_EQ(r.call(dos_lvo::DeleteFile, name_at(r, kData, "DH0:Folder/Inner")), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::DeleteFile, name_at(r, kData, "DH0:Folder")), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::DeleteFile, name_at(r, kData, "DH0:Folder")), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_NOT_FOUND);
    r.str(kData + 0x600, "DH0:Other");
    const u32 open = r.call(dos_lvo::Open, kData + 0x600, MODE_OLDFILE);
    CHECK(open != 0);
    CHECK_EQ(r.call(dos_lvo::DeleteFile, name_at(r, kData, "DH0:Other")), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_IN_USE);
    r.call(dos_lvo::Close, open);
    CHECK_EQ(r.call(dos_lvo::SetProtection, name_at(r, kData, "DH0:Other"), 1), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::DeleteFile, name_at(r, kData, "DH0:Other")), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_DELETE_PROTECTED);
    CHECK_EQ(r.call(dos_lvo::SetProtection, name_at(r, kData, "DH0:Other"), 0), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::DeleteFile, name_at(r, kData, "DH0:Other")), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::DeleteFile, name_at(r, kData, "DH0:")), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_WRONG_TYPE);
    CHECK_SOUND(disk.volume);

    // All of it is gone: the disk is as empty as the day it was formatted.
    CHECK_EQ(blocks_used(r, "DH0:"), 2u);
}

void protection_comment_and_date_are_kept_in_the_header() {
    Floppy df0(build_adf("HombreTest", false, standard_files()));
    DiskPartition disk;
    Rig r(with_partitions(&df0.volume, {&disk}));
    g_dos.set_clock(disk_clock);
    CHECK_EQ(write_file_in(r, "DH0:Note", "contents"), 8u);
    u32 seen = disk.flushes;
    const auto flushed_once = [&]() {
        const bool once = disk.flushes == seen + 1;
        seen = disk.flushes;
        return once;
    };

    // Each change is flushed and shows when the file is examined.
    const u32 fib = kData + 0x800;
    CHECK_EQ(r.call(dos_lvo::SetProtection, name_at(r, kData, "DH0:Note"), 0x50), DOSTRUE);
    CHECK(flushed_once());
    r.str(kData + 0x40, "kept in the header");
    CHECK_EQ(r.call(dos_lvo::SetComment, name_at(r, kData, "DH0:Note"), kData + 0x40), DOSTRUE);
    CHECK(flushed_once());
    const u32 stamp = kData + 0x100;
    r.put32(stamp + ds_Days, 4321);
    r.put32(stamp + ds_Minute, 12);
    r.put32(stamp + ds_Tick, 34);
    CHECK_EQ(r.call(dos_lvo::SetFileDate, name_at(r, kData, "DH0:Note"), stamp), DOSTRUE);
    CHECK(flushed_once());
    CHECK(examine_name(r, "DH0:Note", fib));
    CHECK_EQ(r.get32(fib + fib_Protection), 0x50u);
    CHECK(r.read_str(fib + fib_Comment) == "kept in the header");
    CHECK_EQ(r.get32(fib + fib_DateStamp + ds_Days), 4321u);
    CHECK_EQ(r.get32(fib + fib_DateStamp + ds_Minute), 12u);
    CHECK_EQ(r.get32(fib + fib_DateStamp + ds_Tick), 34u);
    CHECK_EQ(r.get32(fib + fib_Size), 8u);

    // SetOwner is accepted and keeps nothing; a missing object is missing.
    const u32 flushes = disk.flushes;
    CHECK_EQ(r.call(dos_lvo::SetOwner, name_at(r, kData, "DH0:Note"), 0x00010002), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::SetOwner, name_at(r, kData, "DH0:Missing"), 1), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_NOT_FOUND);
    CHECK_EQ(disk.flushes, flushes);

    // The protection bits that deny an access are kept to.
    CHECK_EQ(r.call(dos_lvo::SetProtection, name_at(r, kData, "DH0:Note"), 4), DOSTRUE);
    r.str(kData + 0x600, "DH0:Note");
    CHECK_EQ(r.call(dos_lvo::Open, kData + 0x600, MODE_READWRITE), 0u);
    CHECK_EQ(r.io_err(), ERROR_WRITE_PROTECTED);
    CHECK_EQ(r.call(dos_lvo::Open, kData + 0x600, MODE_NEWFILE), 0u);
    CHECK_EQ(r.io_err(), ERROR_WRITE_PROTECTED);
    CHECK_EQ(r.call(dos_lvo::SetProtection, name_at(r, kData, "DH0:Note"), 8), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::Open, kData + 0x600, MODE_OLDFILE), 0u);
    CHECK_EQ(r.io_err(), ERROR_READ_PROTECTED);
    CHECK_EQ(r.call(dos_lvo::SetProtection, name_at(r, kData, "DH0:Note"), 0), DOSTRUE);
    CHECK(read_file_of(r, "DH0:Note") == "contents");
    CHECK_SOUND(disk.volume);
}

void a_full_partition_says_so_and_info_follows_the_blocks() {
    Floppy df0(build_adf("HombreTest", false, standard_files()));
    DiskPartition disk(1, 64);
    Rig r(with_partitions(&df0.volume, {&disk}));
    const u32 id = kData + 0x400;
    const auto info = [&]() {
        r.str(kData, "DH0:");
        const u32 root = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
        CHECK_EQ(r.call(dos_lvo::Info, root, id), DOSTRUE);
        r.call(dos_lvo::UnLock, root);
        CHECK_EQ(r.get32(id + id_DiskState), ID_VALIDATED);
        CHECK_EQ(r.get32(id + id_NumBlocks), 62u);
        CHECK_EQ(r.get32(id + id_BytesPerBlock), 512u);
        return r.get32(id + id_NumBlocksUsed);
    };

    // The root and the bitmap are the blocks in use; a file of a header and
    // three data blocks adds four.
    const u32 empty = info();
    CHECK_EQ(empty, 2u);
    CHECK_EQ(write_file_in(r, "DH0:Small", pattern_text(1300)), 1300u);
    CHECK_EQ(info(), empty + 4);

    // Too much for the disk: Write fails, the file keeps what fitted, and
    // with no block left nothing new can be made.
    const u32 big = g_exec.raw_alloc(40000, MEMF_PUBLIC);
    CHECK(big != 0);
    r.str(kData + 0x600, "DH0:Huge");
    const u32 fh = r.call(dos_lvo::Open, kData + 0x600, MODE_NEWFILE);
    CHECK(fh != 0);
    CHECK_EQ(r.call(dos_lvo::Write, fh, big, 40000), 0xFFFFFFFFu);
    CHECK_EQ(r.io_err(), ERROR_DISK_FULL);
    r.call(dos_lvo::Close, fh);
    const u32 fib = kData + 0x800;
    CHECK(examine_name(r, "DH0:Huge", fib));
    CHECK(r.get32(fib + fib_Size) > 0);
    CHECK(r.get32(fib + fib_Size) < 40000u);
    CHECK_EQ(info(), 62u);
    r.str(kData + 0x600, "DH0:Another");
    CHECK_EQ(r.call(dos_lvo::Open, kData + 0x600, MODE_NEWFILE), 0u);
    CHECK_EQ(r.io_err(), ERROR_DISK_FULL);
    CHECK_EQ(r.call(dos_lvo::CreateDir, name_at(r, kData, "DH0:Another")), 0u);
    CHECK_EQ(r.io_err(), ERROR_DISK_FULL);
    CHECK_SOUND(disk.volume);

    // Deleting the big file gives the blocks back.
    CHECK_EQ(r.call(dos_lvo::DeleteFile, name_at(r, kData, "DH0:Huge")), DOSTRUE);
    CHECK_EQ(info(), empty + 4);
    g_exec.raw_free(big, 40000);
    CHECK_SOUND(disk.volume);
}

void a_disk_that_cannot_be_written_refuses_every_change() {
    Floppy df0(build_adf("HombreTest", false, standard_files()));
    DiskPartition dos4;
    dos4.make_dos4();
    DiskPartition readonly(1, 1760, "DH1");
    readonly.volume.source.write = nullptr;
    const u32 writes = dos4.writes;
    Rig r(with_partitions(&df0.volume, {&dos4, &readonly}));
    for (const char* drive : {"DF0:", "DH0:", "DH1:"}) {
        const std::string prefix = drive;
        r.str(kData + 0x600, prefix + "New");
        CHECK_EQ(r.call(dos_lvo::Open, kData + 0x600, MODE_NEWFILE), 0u);
        CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);
        CHECK_EQ(r.call(dos_lvo::Open, kData + 0x600, MODE_READWRITE), 0u);
        CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);
        CHECK_EQ(r.call(dos_lvo::CreateDir, name_at(r, kData, prefix + "Dir")), 0u);
        CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);
        CHECK_EQ(r.call(dos_lvo::DeleteFile, name_at(r, kData, prefix + "C")), DOSFALSE);
        CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);
        CHECK_EQ(r.call(dos_lvo::Rename, name_at(r, kData, prefix + "C"),
                        name_at(r, kData + 0x40, prefix + "D")),
                 DOSFALSE);
        CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);
        CHECK_EQ(r.call(dos_lvo::SetProtection, name_at(r, kData, prefix + "C"), 0), DOSFALSE);
        CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);
        CHECK_EQ(r.call(dos_lvo::SetComment, name_at(r, kData, prefix + "C"), kData + 0x40),
                 DOSFALSE);
        CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);
        CHECK_EQ(r.call(dos_lvo::SetFileDate, name_at(r, kData, prefix + "C"), kData + 0x100),
                 DOSFALSE);
        CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);
        CHECK_EQ(r.call(dos_lvo::SetOwner, name_at(r, kData, prefix + "C"), 0), DOSFALSE);
        CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);
    }

    // A file that is open there takes no write and no new size.
    r.str(kData + 0x600, "DF0:C/Echo");
    const u32 fh = r.call(dos_lvo::Open, kData + 0x600, MODE_OLDFILE);
    CHECK(fh != 0);
    CHECK_EQ(r.call(dos_lvo::Write, fh, kData + 0x700, 4), 0xFFFFFFFFu);
    CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);
    CHECK_EQ(r.call(dos_lvo::SetFileSize, fh, 0, OFFSET_BEGINNING), 0xFFFFFFFFu);
    CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);
    r.call(dos_lvo::Close, fh);

    // Info says the disks are protected, and nothing was written or flushed.
    const u32 id = kData + 0x400;
    for (const char* drive : {"DF0:", "DH0:", "DH1:"}) {
        r.str(kData, drive);
        const u32 root = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
        CHECK(root != 0);
        CHECK_EQ(r.call(dos_lvo::Info, root, id), DOSTRUE);
        CHECK_EQ(r.get32(id + id_DiskState), ID_WRITE_PROTECTED);
        r.call(dos_lvo::UnLock, root);
    }
    CHECK_EQ(dos4.writes, writes);
    CHECK_EQ(dos4.flushes, 0u);
    CHECK_EQ(readonly.flushes, 0u);
}

void the_public_calls_write_and_delete_files_on_a_partition() {
    Floppy df0(build_adf("HombreTest", false, standard_files()));
    DiskPartition disk;
    Rig r(with_partitions(&df0.volume, {&disk}));
    const std::string content = pattern_text(900);
    const auto bytes_of = [](const std::string& s) {
        return reinterpret_cast<const u8*>(s.data());
    };
    u32 error = 99;

    CHECK(g_dos.write_file("DH0:Api", bytes_of(content), 900, error));
    CHECK_EQ(error, 0u);
    CHECK_EQ(disk.flushes, 1u);
    CHECK(read_file_of(r, "DH0:Api") == content);
    CHECK(g_dos.write_file("DH0:Api", bytes_of("new"), 3, error));
    CHECK(read_file_of(r, "DH0:Api") == "new");
    CHECK_EQ(disk.flushes, 2u);
    CHECK_SOUND(disk.volume);

    CHECK(!g_dos.write_file("DH0:Nowhere/Api", bytes_of(content), 900, error));
    CHECK_EQ(error, ERROR_DIR_NOT_FOUND);
    CHECK(!g_dos.write_file("DH0:", bytes_of(content), 900, error));
    CHECK_EQ(error, ERROR_OBJECT_WRONG_TYPE);
    CHECK(!g_dos.write_file("DF0:Api", bytes_of(content), 900, error));
    CHECK_EQ(error, ERROR_DISK_WRITE_PROTECTED);

    // A file that is open is not replaced or deleted.
    r.str(kData + 0x600, "DH0:Api");
    const u32 fh = r.call(dos_lvo::Open, kData + 0x600, MODE_OLDFILE);
    CHECK(!g_dos.write_file("DH0:Api", bytes_of(content), 900, error));
    CHECK_EQ(error, ERROR_OBJECT_IN_USE);
    CHECK(!g_dos.delete_file("DH0:Api", error));
    CHECK_EQ(error, ERROR_OBJECT_IN_USE);
    r.call(dos_lvo::Close, fh);

    // A directory is not a file for delete_file; a file is.
    r.call(dos_lvo::UnLock, r.call(dos_lvo::CreateDir, name_at(r, kData, "DH0:Dir")));
    CHECK(!g_dos.delete_file("DH0:Dir", error));
    CHECK_EQ(error, ERROR_OBJECT_WRONG_TYPE);
    const u32 flushes = disk.flushes;
    CHECK(g_dos.delete_file("DH0:Api", error));
    CHECK_EQ(disk.flushes, flushes + 1);
    CHECK(!g_dos.delete_file("DH0:Api", error));
    CHECK_EQ(error, ERROR_OBJECT_NOT_FOUND);
    CHECK(!g_dos.delete_file("DF0:C/Echo", error));
    CHECK_EQ(error, ERROR_DISK_WRITE_PROTECTED);
    CHECK_SOUND(disk.volume);
}

void the_public_calls_change_paths_on_ram_and_partitions() {
    Floppy df0(build_adf("HombreTest", false, standard_files()));
    DiskPartition disk;
    Rig r(with_partitions(&df0.volume, {&disk}));
    u32 error = 99;
    const u32 fib = kData + 0x800;
    const u8 x[] = {'x'};

    // make_dir: a new directory on each volume that can be written, not one
    // that is there, and none on a disk that cannot.
    CHECK(g_dos.make_dir("RAM:Made", error));
    CHECK_EQ(error, 0u);
    CHECK(g_dos.examine("RAM:Made").kind == Dos::TargetKind::Dir);
    CHECK(!g_dos.make_dir("RAM:Made", error));
    CHECK_EQ(error, ERROR_OBJECT_EXISTS);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_EXISTS);
    CHECK(g_dos.make_dir("DH0:Made", error));
    CHECK_EQ(error, 0u);
    CHECK(g_dos.examine("DH0:Made").kind == Dos::TargetKind::Dir);
    CHECK(!g_dos.make_dir("DH0:No/Sub", error));
    CHECK_EQ(error, ERROR_DIR_NOT_FOUND);
    CHECK(!g_dos.make_dir("DF0:Made", error));
    CHECK_EQ(error, ERROR_DISK_WRITE_PROTECTED);

    // delete_object: a file or an empty drawer, not one with objects in it.
    CHECK(g_dos.make_dir("DH0:Made/Inner", error));
    CHECK(!g_dos.delete_object("DH0:Made", error));
    CHECK_EQ(error, ERROR_DIRECTORY_NOT_EMPTY);
    CHECK_EQ(r.io_err(), ERROR_DIRECTORY_NOT_EMPTY);
    CHECK(g_dos.delete_object("DH0:Made/Inner", error));
    CHECK_EQ(error, 0u);
    CHECK(g_dos.examine("DH0:Made/Inner").kind == Dos::TargetKind::Missing);
    CHECK(g_dos.make_dir("RAM:Made/Inner", error));
    CHECK(!g_dos.delete_object("RAM:Made", error));
    CHECK_EQ(error, ERROR_DIRECTORY_NOT_EMPTY);
    CHECK(g_dos.delete_object("RAM:Made/Inner", error));
    CHECK(g_dos.examine("RAM:Made/Inner").kind == Dos::TargetKind::Missing);
    CHECK(!g_dos.delete_object("DF0:C/Echo", error));
    CHECK_EQ(error, ERROR_DISK_WRITE_PROTECTED);
    CHECK(!g_dos.delete_object(nullptr, error));
    CHECK_EQ(error, ERROR_REQUIRED_ARG_MISSING);

    // rename_path: to a new name, not onto a name that is taken, not across
    // volumes and not on a disk that cannot be written.
    CHECK(g_dos.write_file("RAM:Before", x, 1, error));
    CHECK(g_dos.rename_path("RAM:Before", "RAM:After", error));
    CHECK_EQ(error, 0u);
    CHECK(g_dos.examine("RAM:Before").kind == Dos::TargetKind::Missing);
    CHECK(g_dos.examine("RAM:After").kind == Dos::TargetKind::File);
    CHECK(!g_dos.rename_path("RAM:After", "RAM:Made", error));
    CHECK_EQ(error, ERROR_OBJECT_EXISTS);
    CHECK(!g_dos.rename_path("RAM:Nope", "RAM:Elsewhere", error));
    CHECK_EQ(error, ERROR_OBJECT_NOT_FOUND);
    CHECK(g_dos.write_file("DH0:Before", x, 1, error));
    CHECK(g_dos.rename_path("DH0:Before", "DH0:After", error));
    CHECK_EQ(error, 0u);
    CHECK(g_dos.examine("DH0:Before").kind == Dos::TargetKind::Missing);
    CHECK(g_dos.examine("DH0:After").kind == Dos::TargetKind::File);
    CHECK(!g_dos.rename_path("DH0:After", "DH0:Made", error));
    CHECK_EQ(error, ERROR_OBJECT_EXISTS);
    CHECK(!g_dos.rename_path("DH0:After", "RAM:After", error));
    CHECK_EQ(error, ERROR_RENAME_ACROSS_DEVICES);
    CHECK(!g_dos.rename_path("DF0:C/Echo", "DF0:C/Moved", error));
    CHECK_EQ(error, ERROR_DISK_WRITE_PROTECTED);

    // A renamed drawer's whole subtree must keep paths that fit: siblings
    // come before a deep chain, and the deepest name decides.
    {
        const std::string name30 = "abcdefghijklmnopqrstuvwxyz0123";
        CHECK(g_dos.make_dir("RAM:Q", error));
        CHECK(g_dos.make_dir("RAM:Q/s1", error));
        CHECK(g_dos.make_dir("RAM:Q/s2", error));
        std::string chain = "RAM:Q";
        for (u32 i = 0; i < 7; ++i) {
            chain += "/" + name30;
            CHECK(g_dos.make_dir(chain.c_str(), error));
        }
        CHECK(g_dos.write_file((chain + "/" + name30).c_str(), x, 1, error));
        CHECK(!g_dos.rename_path("RAM:Q", ("RAM:" + name30).c_str(), error));
        CHECK_EQ(error, ERROR_INVALID_COMPONENT_NAME);
        CHECK(g_dos.examine("RAM:Q").kind == Dos::TargetKind::Dir);
        CHECK(g_dos.examine((chain + "/" + name30).c_str()).kind == Dos::TargetKind::File);
        CHECK(g_dos.rename_path("RAM:Q", "RAM:Qq", error));
        CHECK_EQ(error, 0u);
        CHECK(g_dos.examine("RAM:Qq/s2").kind == Dos::TargetKind::Dir);
    }

    // set_protection_bits and set_file_comment: kept where Examine shows
    // them, refused for a missing object, and for a disk that cannot be
    // written.
    CHECK(g_dos.set_protection_bits("RAM:After", 0x0F, error));
    CHECK_EQ(error, 0u);
    CHECK(g_dos.set_file_comment("RAM:After", "ram note", error));
    CHECK_EQ(error, 0u);
    CHECK(examine_name(r, "RAM:After", fib));
    CHECK_EQ(r.get32(fib + fib_Protection), 0x0Fu);
    CHECK(r.read_str(fib + fib_Comment) == "ram note");
    CHECK(!g_dos.set_protection_bits("RAM:Nope", 0, error));
    CHECK_EQ(error, ERROR_OBJECT_NOT_FOUND);
    CHECK(!g_dos.set_file_comment("RAM:Nope", "x", error));
    CHECK_EQ(error, ERROR_OBJECT_NOT_FOUND);
    CHECK(g_dos.set_protection_bits("DH0:After", 0x50, error));
    CHECK_EQ(error, 0u);
    CHECK(g_dos.set_file_comment("DH0:After", "disk note", error));
    CHECK_EQ(error, 0u);
    CHECK(examine_name(r, "DH0:After", fib));
    CHECK_EQ(r.get32(fib + fib_Protection), 0x50u);
    CHECK(r.read_str(fib + fib_Comment) == "disk note");
    CHECK(!g_dos.set_protection_bits("DH0:Nope", 0, error));
    CHECK_EQ(error, ERROR_OBJECT_NOT_FOUND);
    CHECK(!g_dos.set_file_comment("DH0:Nope", "x", error));
    CHECK_EQ(error, ERROR_OBJECT_NOT_FOUND);
    CHECK(!g_dos.set_protection_bits("DF0:C/Echo", 0, error));
    CHECK_EQ(error, ERROR_DISK_WRITE_PROTECTED);
    CHECK(!g_dos.set_file_comment("DF0:C/Echo", "x", error));
    CHECK_EQ(error, ERROR_DISK_WRITE_PROTECTED);

    // A null argument is missing, and a comment longer than a header keeps
    // is too big on every volume.
    CHECK(!g_dos.rename_path(nullptr, "RAM:After", error));
    CHECK_EQ(error, ERROR_REQUIRED_ARG_MISSING);
    CHECK(!g_dos.make_dir(nullptr, error));
    CHECK_EQ(error, ERROR_REQUIRED_ARG_MISSING);
    CHECK(!g_dos.set_protection_bits(nullptr, 0, error));
    CHECK_EQ(error, ERROR_REQUIRED_ARG_MISSING);
    CHECK(!g_dos.set_file_comment("RAM:After", nullptr, error));
    CHECK_EQ(error, ERROR_REQUIRED_ARG_MISSING);
    const std::string fitting(RamFs::kMaxComment, 'c');
    CHECK(g_dos.set_file_comment("RAM:After", fitting.c_str(), error));
    CHECK_EQ(error, 0u);
    const std::string too_long(RamFs::kMaxComment + 1, 'c');
    CHECK(!g_dos.set_file_comment("RAM:After", too_long.c_str(), error));
    CHECK_EQ(error, ERROR_COMMENT_TOO_BIG);
    CHECK(!g_dos.set_file_comment("DH0:After", too_long.c_str(), error));
    CHECK_EQ(error, ERROR_COMMENT_TOO_BIG);
    CHECK_EQ(r.io_err(), ERROR_COMMENT_TOO_BIG);
    CHECK_SOUND(disk.volume);
}

void file_info_reports_what_examine_fills() {
    Floppy df0(build_adf("HombreTest", false, standard_files()));
    DiskPartition disk;
    Rig r(with_partitions(&df0.volume, {&disk}));
    g_dos.set_clock(disk_clock);
    u32 error = 0;
    const u8 data[] = {'a', 'b', 'c'};

    CHECK(g_dos.write_file("RAM:Info", data, 3, error));
    CHECK(g_dos.set_protection_bits("RAM:Info", 0x11B1, error));
    CHECK(g_dos.set_file_comment("RAM:Info", "ram comment", error));
    const Dos::FileInfo ram = g_dos.file_info("RAM:Info");
    CHECK(ram.kind == Dos::TargetKind::File);
    CHECK_EQ(ram.protection, 0x11B1u);
    CHECK_EQ(ram.size, 3u);
    CHECK_EQ(ram.blocks, 1u);
    CHECK_EQ(ram.days, 1000u);
    CHECK_EQ(ram.minutes, 61u);
    CHECK_EQ(ram.ticks, 7u);
    CHECK(std::string(ram.comment) == "ram comment");
    CHECK_EQ(g_dos.examine("RAM:Info").size, ram.size);

    CHECK(g_dos.make_dir("RAM:InfoDir", error));
    const Dos::FileInfo dir = g_dos.file_info("RAM:InfoDir");
    CHECK(dir.kind == Dos::TargetKind::Dir);
    CHECK_EQ(dir.size, 0u);
    CHECK_EQ(dir.blocks, 0u);
    CHECK(g_dos.file_info("RAM:").kind == Dos::TargetKind::VolumeRoot);

    const Dos::FileInfo missing = g_dos.file_info("RAM:NoInfo");
    CHECK(missing.kind == Dos::TargetKind::Missing);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_NOT_FOUND);

    // A partition file gives the same details Examine's FileInfoBlock has.
    CHECK(g_dos.write_file("DH0:Info", data, 3, error));
    CHECK(g_dos.set_protection_bits("DH0:Info", 0x11B1, error));
    CHECK(g_dos.set_file_comment("DH0:Info", "disk comment", error));
    const Dos::FileInfo partition = g_dos.file_info("DH0:Info");
    CHECK(partition.kind == Dos::TargetKind::File);
    CHECK_EQ(partition.protection, 0x11B1u);
    CHECK_EQ(partition.size, 3u);
    CHECK_EQ(partition.blocks, 1u);
    CHECK_EQ(partition.days, 1000u);
    CHECK_EQ(partition.minutes, 61u);
    CHECK_EQ(partition.ticks, 7u);
    CHECK(std::string(partition.comment) == "disk comment");
    CHECK_SOUND(disk.volume);
}

void a_replacement_that_does_not_fit_keeps_the_old_bytes() {
    Floppy df0(build_adf("HombreTest", false, standard_files()));
    DiskPartition disk(1, 64);
    Rig r(with_partitions(&df0.volume, {&disk}));
    const u8 old[] = {'o', 'l', 'd'};
    const std::vector<u8> too_much(40000, 7);
    u32 error = 0;
    CHECK(g_dos.replace_file("DH0:Kept", old, 3, error));
    CHECK(!g_dos.replace_file("DH0:Kept", too_much.data(), 40000, error));
    CHECK_EQ(error, ERROR_DISK_FULL);
    CHECK_EQ(r.io_err(), ERROR_DISK_FULL);
    u8 back[3]{};
    u32 got = 0;
    CHECK(g_dos.read_file("DH0:Kept", back, 3, got, error));
    CHECK(std::string(reinterpret_cast<char*>(back), got) == "old");
    // A file that was not there is not left behind.
    CHECK(!g_dos.replace_file("DH0:Huge", too_much.data(), 40000, error));
    CHECK(g_dos.examine("DH0:Huge").kind == Dos::TargetKind::Missing);
    CHECK_SOUND(disk.volume);
}

void a_file_that_does_not_fit_is_not_left_behind() {
    Floppy df0(build_adf("HombreTest", false, standard_files()));
    DiskPartition disk(1, 64);
    Rig r(with_partitions(&df0.volume, {&disk}));
    const std::vector<u8> too_much(40000, 7);
    u32 error = 0;
    CHECK(!g_dos.write_file("DH0:Huge", too_much.data(), 40000, error));
    CHECK_EQ(error, ERROR_DISK_FULL);
    r.str(kData, "DH0:Huge");
    CHECK_EQ(r.call(dos_lvo::Lock, kData, SHARED_LOCK), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_NOT_FOUND);
    CHECK_EQ(blocks_used(r, "DH0:"), 2u);
    CHECK_SOUND(disk.volume);
}

void set_var_saves_to_envarc_on_a_writable_boot_partition() {
    DiskPartition disk;
    const AmigaDate day{200, 20, 2};
    DirEntry prefs{};
    DirEntry archive{};
    CHECK(adf_create_dir(disk.volume, disk.volume.root_block, "Prefs", day, prefs) == FsError::Ok);
    CHECK(adf_create_dir(disk.volume, prefs.header_block, "Env-Archive", day, archive) ==
          FsError::Ok);
    Rig r(with_partitions(nullptr, {&disk}));
    CHECK(r.booted);
    CHECK_EQ(g_dos.boot_volume(), kFloppyDrives);

    // The variable goes to ENV: and, with GVF_SAVE_VAR, to ENVARC: on the
    // disk, flushed once; without the flag only to ENV:.
    const u32 flushes = disk.flushes;
    CHECK_EQ(set_var(r, "Foo", "saved", GVF_GLOBAL_ONLY | GVF_SAVE_VAR), DOSTRUE);
    CHECK_EQ(disk.flushes, flushes + 1);
    CHECK(read_file_of(r, "ENV:Foo") == "saved");
    CHECK(read_file_of(r, "ENVARC:Foo") == "saved");
    DirEntry saved{};
    CHECK(adf_find(disk.volume, "Prefs/Env-Archive/Foo", saved) == FsError::Ok);
    CHECK_EQ(saved.size, 5u);
    CHECK_EQ(set_var(r, "Bar", "temporary", GVF_GLOBAL_ONLY), DOSTRUE);
    CHECK(read_file_of(r, "ENV:Bar") == "temporary");
    r.str(kData, "ENVARC:Bar");
    CHECK_EQ(r.call(dos_lvo::Lock, kData, SHARED_LOCK), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_NOT_FOUND);
    CHECK_EQ(disk.flushes, flushes + 1);

    // A new value replaces the saved one, and DeleteVar takes the saved
    // copy away with the other.
    CHECK_EQ(set_var(r, "Foo", "again", GVF_GLOBAL_ONLY | GVF_SAVE_VAR), DOSTRUE);
    CHECK(read_file_of(r, "ENVARC:Foo") == "again");
    r.str(kData, "Foo");
    CHECK_EQ(r.call(dos_lvo::DeleteVar, kData, GVF_GLOBAL_ONLY | GVF_SAVE_VAR), DOSTRUE);
    r.str(kData, "ENV:Foo");
    CHECK_EQ(r.call(dos_lvo::Lock, kData, SHARED_LOCK), 0u);
    r.str(kData, "ENVARC:Foo");
    CHECK_EQ(r.call(dos_lvo::Lock, kData, SHARED_LOCK), 0u);
    CHECK(adf_find(disk.volume, "Prefs/Env-Archive/Foo", saved) == FsError::NotFound);
    CHECK_SOUND(disk.volume);
}

void info_on_the_volume() {
    Rig r;
    const u32 id = kData + 0x400;
    CHECK_EQ(r.call(dos_lvo::Info, 0, id), DOSTRUE);
    CHECK_EQ(r.get32(id + id_DiskState), ID_WRITE_PROTECTED);
    CHECK_EQ(r.get32(id + id_NumBlocks), 1758u);
    CHECK_EQ(r.get32(id + id_BytesPerBlock), 488u);
    CHECK_EQ(r.get32(id + id_DiskType), ID_DOS_DISK);
    const u32 vol =
        r.get32((r.get32(r.get32(r.base() + dl_Root) + rn_Info) << 2) + di_DevInfo);
    CHECK_EQ(r.get32(id + id_VolumeNode), vol);
    r.str(kData, "C:");
    const u32 c = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK_EQ(r.call(dos_lvo::Info, c, id), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::Info, 0x777, id), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_INVALID_LOCK);
    r.cpu().d[1] = c;
    r.cpu().d[2] = kTestGuestBytes - 2;
    CHECK_EQ(r.dos(dos_lvo::Info), ExitReason::BusError);
}

// --- loading ----------------------------------------------------------------

// A library vector that SetFunction pointed into a seglist keeps the seglist
// loaded: unloading it would leave the vector jumping into freed memory.
void a_patched_vector_keeps_its_code_loaded() {
    Rig r;
    r.str(kData, "C:Hello");
    const auto before = r.chunks();
    const u32 seg = r.call(dos_lvo::LoadSeg, kData);
    CHECK(seg != 0);
    r.cpu().a[1] = g_exec.exec_base();
    r.cpu().a[0] = static_cast<u32>(-static_cast<i32>(exec_lvo::SumLibrary));
    r.cpu().d[0] = (seg << 2) + 4;
    CHECK_EQ(r.exec(exec_lvo::SetFunction), ExitReason::Halt);
    r.call(dos_lvo::UnLoadSeg, seg);
    CHECK(r.chunks() != before);
    CHECK_EQ(r.get16((seg << 2) + 4), 0x2C78u);
    CHECK(!g_lines.empty());
    g_lines.clear();
}

// A vector set back to the function it had, as NoFastMem does when started a
// second time, no longer holds the seglist: it unloads.
void a_restored_vector_lets_its_code_go() {
    Rig r;
    auto set_function = [&](u32 function) {
        r.cpu().a[1] = g_exec.exec_base();
        r.cpu().a[0] = static_cast<u32>(-static_cast<i32>(exec_lvo::SumLibrary));
        r.cpu().d[0] = function;
        CHECK_EQ(r.exec(exec_lvo::SetFunction), ExitReason::Halt);
        return r.cpu().d[0];
    };
    // The native function first moves to a stub of its own, which stays.
    const u32 native = set_function(kData);
    CHECK(native != 0);
    CHECK_EQ(set_function(native), kData);
    const auto before = r.chunks();
    r.str(kData, "C:Hello");
    const u32 seg = r.call(dos_lvo::LoadSeg, kData);
    CHECK(seg != 0);
    CHECK_EQ(set_function((seg << 2) + 4), native);
    CHECK_EQ(set_function(native), (seg << 2) + 4);
    r.call(dos_lvo::UnLoadSeg, seg);
    CHECK(r.chunks() == before);
    CHECK(!logged_containing("kept loaded"));

    // With another function set on top, which may call it, the code beneath
    // stays loaded.
    r.str(kData, "C:Hello");
    const u32 under = r.call(dos_lvo::LoadSeg, kData);
    CHECK(under != 0);
    set_function((under << 2) + 4);
    set_function(kData);
    r.call(dos_lvo::UnLoadSeg, under);
    CHECK(logged_containing("kept loaded"));
    g_lines.clear();
}

void load_seg_and_unload_seg() {
    Rig r;
    const auto before = r.chunks();
    r.str(kData, "C:Hello");
    const u32 seg = r.call(dos_lvo::LoadSeg, kData);
    CHECK(seg != 0);
    // D1 has the seglist as well, where the overlay manager reads it.
    CHECK_EQ(r.cpu().d[1], seg);
    // The code is the first segment's data.
    CHECK_EQ(r.get16((seg << 2) + 4), 0x2C78u);
    CHECK(r.chunks() != before);
    r.call(dos_lvo::UnLoadSeg, seg);
    CHECK(r.chunks() == before);
    r.call(dos_lvo::UnLoadSeg, 0);
    // NewLoadSeg ignores its tags.
    const u32 again = r.call(dos_lvo::NewLoadSeg, kData, 0);
    CHECK(again != 0);
    r.call(dos_lvo::UnLoadSeg, again);
    CHECK(r.chunks() == before);
    // Through the host interface too.
    const u32 host = g_dos.load_seg("C:Hello");
    CHECK(host != 0);
    r.call(dos_lvo::UnLoadSeg, host);
    CHECK(r.chunks() == before);
    // Missing.
    r.str(kData, "C:Missing");
    CHECK_EQ(r.call(dos_lvo::LoadSeg, kData), 0u);
    CHECK_EQ(r.cpu().d[1], 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_NOT_FOUND);
    r.str(kData, "C:");
    CHECK_EQ(r.call(dos_lvo::LoadSeg, kData), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_WRONG_TYPE);
    CHECK(r.chunks() == before);
}

// NoFastMem's AllocMem patch: chip memory, never fast. The old function.
u32 patch_alloc_mem_to_chip(Rig& r, u32 at) {
    // BSET #1,D1 ; BCLR #2,D1 ; JMP old.l
    for (const u16 word : {0x08C1, 0x0001, 0x0881, 0x0002, 0x4EF9}) {
        r.put16(at, word);
        at += 2;
    }
    LibraryCall args;
    args.a[1] = g_exec.exec_base();
    args.a[0] = 0 - exec_lvo::AllocMem;
    args.d[0] = at - 10;
    u32 old = 0;
    CHECK(g_exec.call_library(g_exec.exec_base(), exec_lvo::SetFunction, args, old));
    r.put32(at, old);
    g_jit.flush();
    return old;
}

// An overlaid program gets its file, open after the root, and its tables
// after the marker in its first hunk; LoadSeg without a name loads its nodes;
// UnLoadSeg closes the file and frees the tables.
void an_overlaid_program_loads_its_nodes() {
    const std::vector<u8> file = longs(
        {1011, 0, 3, 0, 1, 6, 0, 1001, 6, 0x60000016, 0xABCD, 0, 0, 0, 0, 1010, 1013, 1, 0xAA, 0xBB,
         1014, 1011, 0, 3, 2, 2, 1, 1001, 1, 0, 1004, 1, 0, 0, 0, 1010, 1014});
    Rig r({{"C/Overlaid", file}});
    const auto before = r.chunks();
    r.str(kData, "C:Overlaid");
    const u32 seg = r.call(dos_lvo::LoadSeg, kData);
    CHECK(seg != 0);
    const u32 root = (seg << 2) + 4;
    const u32 fh = r.get32(root + 8);
    const u32 table = r.get32(root + 12);
    const u32 hunks = r.get32(root + 16);
    CHECK(fh != 0);
    CHECK_EQ(r.get32(table), 0xAAu);
    CHECK_EQ(r.get32(table + 4), 0xBBu);
    CHECK_EQ(r.get32(hunks << 2), seg);
    CHECK_EQ(r.get32((hunks << 2) + 4), r.get32(seg << 2));
    CHECK_EQ(r.get32((hunks << 2) + 8), 0u);
    CHECK_EQ(r.get32(root + 20), g_dos.bcpl_global_vector());

    // The manager seeks to a node and asks for it.
    CHECK_EQ(r.call(dos_lvo::Seek, fh, 21 * 4, static_cast<u32>(OFFSET_BEGINNING)), 20u * 4);
    const u32 node = r.call(dos_lvo::LoadSeg, 0, hunks, fh);
    CHECK(node != 0);
    CHECK_EQ(r.cpu().d[1], node);
    CHECK_EQ(r.get32((hunks << 2) + 8), node);
    CHECK_EQ(r.get32((node << 2) + 4), root);
    CHECK_EQ(r.call(dos_lvo::Seek, fh, 0, static_cast<u32>(OFFSET_CURRENT)), 36u * 4);
    r.call(dos_lvo::UnLoadSeg, node);
    // Nothing more to load there but the end of the last node.
    CHECK_EQ(r.call(dos_lvo::LoadSeg, 0, hunks, fh), 0u);
    CHECK_EQ(r.call(dos_lvo::LoadSeg, 0, hunks, 0), 0u);
    CHECK_EQ(r.call(dos_lvo::LoadSeg, 0, 0, fh), 0u);

    r.call(dos_lvo::UnLoadSeg, seg);
    CHECK_EQ(r.call(dos_lvo::Seek, fh, 0, static_cast<u32>(OFFSET_CURRENT)), 0xFFFFFFFFu);
    CHECK(r.chunks() == before);
}

// A program may branch right after a call on the condition codes D0 gives.
void a_result_sets_the_condition_codes() {
    Rig r;
    const auto codes = [&] { return r.cpu().sr & 0xF; };
    r.str(kData, "C:Hello");
    const u32 fh = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK(fh != 0);
    CHECK_EQ(codes(), fh >> 31 != 0 ? 8 : 0);
    CHECK_EQ(r.call(dos_lvo::Seek, fh, 1u << 30, static_cast<u32>(OFFSET_BEGINNING)), 0xFFFFFFFFu);
    CHECK_EQ(codes(), 8);
    r.call(dos_lvo::Close, fh);
    r.str(kData, "C:Missing");
    CHECK_EQ(r.call(dos_lvo::Open, kData, MODE_OLDFILE), 0u);
    CHECK_EQ(codes(), 4);
}

void loaded_segments_come_from_alloc_mem() {
    Rig r;
    r.str(kData, "C:Hello");
    const u32 plain = r.call(dos_lvo::LoadSeg, kData);
    CHECK(plain != 0 && (plain << 2) >= kTestChipEnd);
    r.call(dos_lvo::UnLoadSeg, plain);
    patch_alloc_mem_to_chip(r, g_exec.raw_alloc(32, ndk::MEMF_CHIP));
    const u32 seg = r.call(dos_lvo::LoadSeg, kData);
    CHECK(seg != 0 && (seg << 2) < kTestChipEnd);
    r.call(dos_lvo::UnLoadSeg, seg);
}

void load_seg_of_bad_hunks() {
    // Each of these must give 0 with IoErr set, leave memory as it was and
    // not end the run.
    const std::vector<std::pair<std::vector<u8>, u32>> bad = {
        {text("not a hunk file at all"), ERROR_FILE_NOT_OBJECT},
        {{}, ERROR_FILE_NOT_OBJECT},
        {longs({1011}), ERROR_BAD_HUNK},                          // truncated header
        {longs({1011, 0, 1, 0, 0, 2, 1001, 2, 0}), ERROR_BAD_HUNK},  // truncated code
        {longs({1011, 0, 2, 0, 1, 1, 1, 1001, 1, 0x4E75, 1010}), ERROR_BAD_HUNK},  // hunk 2 missing
        {longs({1011, 0, 1, 0, 0, 1, 1001, 1, 0x4E75, 1004, 1, 0, 100, 0, 1010}),
         ERROR_BAD_HUNK},  // a relocation outside the hunk
        {longs({1011, 0, 1, 0, 0, 1, 1001, 1, 0x4E75, 1004, 1, 7, 0, 0, 1010}),
         ERROR_BAD_HUNK},  // a relocation to a hunk that is not there
        {longs({1011, 0, 1, 0, 0, 1, 1005, 1, 0x4E75, 1010}), ERROR_BAD_HUNK},  // unknown hunk
        {longs({1011, 0, 100, 0, 99}), ERROR_BAD_HUNK},                       // too many hunks
        {longs({1011, 0, 1, 0, 0, 0x00FFFFFF, 1001, 0, 1010}), ERROR_NO_FREE_STORE},
    };
    for (const auto& [file, error] : bad) {
        Rig r({{"LIBS/x", file}, {"LIBS/x.library", file}});
        const auto before = r.chunks();
        r.str(kData, "LIBS:x");
        CHECK_EQ(r.call(dos_lvo::LoadSeg, kData), 0u);
        CHECK_EQ(r.io_err(), error);
        CHECK(r.chunks() == before);
        CHECK_EQ(g_dos.load_seg("LIBS:x"), 0u);
        CHECK(r.chunks() == before);
        // OpenLibrary loads LIBS:x.library through dos, which fails cleanly.
        r.str(kData, "x.library");
        r.cpu().a[1] = kData;
        r.cpu().d[0] = 0;
        r.put16(kCall, 0x4EAE);
        r.put16(kCall + 2, disp(exec_lvo::OpenLibrary));
        r.put16(kCall + 4, 0x4EF8);
        r.put16(kCall + 6, 0x0400);
        g_jit.flush();
        r.cpu().a[6] = g_exec.exec_base();
        r.cpu().a[7] = kStack;
        r.cpu().pc = kCall;
        CHECK_EQ(g_jit.run(kBlocks), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[0], 0u);
        CHECK(logged("exec: cannot load LIBS:x.library"));
        CHECK(r.chunks() == before);
    }
    // A two-hunk file whose second hunk is bad leaves no segment behind.
    Rig r({{"LIBS/x", longs({1011, 0, 2, 0, 1, 1, 1, 1001, 1, 0x4E75, 1010, 1001, 1, 0, 1005})}});
    const auto before = r.chunks();
    r.str(kData, "LIBS:x");
    CHECK_EQ(r.call(dos_lvo::LoadSeg, kData), 0u);
    CHECK(r.chunks() == before);
}

void unload_seg_of_bad_seglists() {
    Rig r;
    const auto before = r.chunks();
    g_lines.clear();
    // A seglist that points into nowhere, at itself, and at memory exec
    // never handed out: logged by exec, nothing freed, no crash.
    r.call(dos_lvo::UnLoadSeg, 0x3FFFFFFF);
    r.put32(kData, 16);
    r.put32(kData + 4, (kData + 4) >> 2);
    r.call(dos_lvo::UnLoadSeg, (kData + 4) >> 2);
    CHECK(r.chunks() == before);
}

// --- ReadArgs -------------------------------------------------------------

struct Parsed {
    u32 rdargs;
    u32 error;
};

// ReadArgs(tmpl, kArray, rdargs) on line through a CSource, with the
// array set to fill first.
Parsed read_args(Rig& r, const std::string& tmpl, const std::string& line,
                 std::initializer_list<u32> fill = {}) {
    for (u32 i = 0; i < 64; ++i) {
        r.put32(kArray + i * 4, 0x0BADBAD0);
    }
    u32 i = 0;
    for (u32 v : fill) {
        r.put32(kArray + 4 * i++, v);
    }
    r.str(kTemplate, tmpl);
    const u32 rda = kData + 0x800;
    for (u32 j = 0; j < RDA_SIZEOF; ++j) {
        r.put8(rda + j, 0);
    }
    const u32 buf = kData + 0x1000;
    for (usize j = 0; j < line.size(); ++j) {
        r.put8(buf + static_cast<u32>(j), static_cast<u8>(line[j]));
    }
    r.put32(rda + CS_Buffer, buf);
    r.put32(rda + CS_Length, static_cast<u32>(line.size()));
    r.put32(rda + CS_CurChr, 0);
    r.set_io_err(0);
    const u32 got = r.call(dos_lvo::ReadArgs, kTemplate, kArray, rda);
    return Parsed{got, r.io_err()};
}

std::string arg(const Rig& r, u32 i) {
    const u32 p = r.get32(kArray + 4 * i);
    return p == 0 ? "<null>" : r.read_str(p);
}

std::vector<std::string> multi(const Rig& r, u32 i) {
    std::vector<std::string> out;
    const u32 list = r.get32(kArray + 4 * i);
    for (u32 p = list; p != 0 && r.get32(p) != 0 && out.size() < 100; p += 4) {
        out.push_back(r.read_str(r.get32(p)));
    }
    return out;
}

i32 number(const Rig& r, u32 i) {
    return as_signed(r.get32(r.get32(kArray + 4 * i)));
}

void read_args_from_the_command_line() {
    Rig r;
    u32 result = 1;
    // Positional arguments.
    r.str(kTemplate, "X,Y");
    CHECK(g_dos.run_command("C:Args", "a b", result, kBlocks));
    CHECK(r.get32(kOut) != 0);
    CHECK_EQ(r.get32(kOut + 4), 0u);
    CHECK(arg(r, 0) == "a");
    CHECK(arg(r, 1) == "b");
    // A switch set by its keyword, before or after the name.
    r.str(kTemplate, "NAME/A,FLAG/S");
    r.put32(kArray + 4, 0);
    CHECK(g_dos.run_command("C:Args", "file FLAG", result, kBlocks));
    CHECK(arg(r, 0) == "file");
    CHECK_EQ(r.get32(kArray + 4), DOSTRUE);
    r.put32(kArray + 4, 0);
    CHECK(g_dos.run_command("C:Args", "flag file", result, kBlocks));
    CHECK(arg(r, 0) == "file");
    CHECK_EQ(r.get32(kArray + 4), DOSTRUE);
    r.put32(kArray + 4, 0);
    CHECK(g_dos.run_command("C:Args", "file", result, kBlocks));
    CHECK_EQ(r.get32(kArray + 4), 0u);
    // A missing /A argument.
    CHECK(g_dos.run_command("C:Args", "FLAG", result, kBlocks));
    CHECK_EQ(r.get32(kOut), 0u);
    CHECK_EQ(r.get32(kOut + 4), ERROR_REQUIRED_ARG_MISSING);
    CHECK(g_dos.run_command("C:Args", "", result, kBlocks));
    CHECK_EQ(r.get32(kOut + 4), ERROR_REQUIRED_ARG_MISSING);
    // A quoted argument is one argument.
    r.str(kTemplate, "X,Y");
    CHECK(g_dos.run_command("C:Args", "\"a b\" c", result, kBlocks));
    CHECK(arg(r, 0) == "a b");
    CHECK(arg(r, 1) == "c");
    // ReadArgs took the line from the console: nothing is left to read.
    // A lone "?" prints the template and reads the next line: there is none.
    r.str(kTemplate, "NAME/A");
    g_console.clear();
    CHECK(g_dos.run_command("C:Args", "?", result, kBlocks));
    CHECK(g_console == "NAME/A: ");
    CHECK_EQ(r.get32(kOut + 4), ERROR_REQUIRED_ARG_MISSING);
}

void read_args_positional_and_keywords() {
    Rig r;
    Parsed p = read_args(r, "X,Y", "a b\n");
    CHECK(p.rdargs != 0);
    CHECK(arg(r, 0) == "a");
    CHECK(arg(r, 1) == "b");
    // Fewer arguments leave the rest as they were.
    p = read_args(r, "X,Y", "a\n");
    CHECK(arg(r, 0) == "a");
    CHECK_EQ(r.get32(kArray + 4), 0x0BADBAD0u);
    // Keywords, with "=" or a space, in any case, out of turn.
    p = read_args(r, "X,Y", "Y=2 1\n");
    CHECK(arg(r, 0) == "1");
    CHECK(arg(r, 1) == "2");
    p = read_args(r, "X,Y", "y 2 1\n");
    CHECK(arg(r, 0) == "1");
    CHECK(arg(r, 1) == "2");
    p = read_args(r, "X,Y", "Y = 2 1\n");
    CHECK(arg(r, 1) == "2");
    // Aliases.
    p = read_args(r, "N=NAME/K,REST", "name foo bar\n");
    CHECK(arg(r, 0) == "foo");
    CHECK(arg(r, 1) == "bar");
    p = read_args(r, "N=NAME/K,REST", "N=foo\n");
    CHECK(arg(r, 0) == "foo");
    // A quoted keyword is a value.
    p = read_args(r, "X,Y", "\"y\" 2\n");
    CHECK(arg(r, 0) == "y");
    CHECK(arg(r, 1) == "2");
    // A keyword for an item already filled is a value.
    p = read_args(r, "X,Y", "a x\n");
    CHECK(arg(r, 1) == "x");
    // /K only by keyword.
    p = read_args(r, "X/K,Y", "foo\n");
    CHECK(arg(r, 1) == "foo");
    CHECK_EQ(r.get32(kArray), 0x0BADBAD0u);
    p = read_args(r, "X/K,Y", "foo bar\n");
    CHECK_EQ(p.rdargs, 0u);
    CHECK_EQ(p.error, ERROR_TOO_MANY_ARGS);
    p = read_args(r, "X/K,Y", "x foo bar\n");
    CHECK(arg(r, 0) == "foo");
    CHECK(arg(r, 1) == "bar");
    // A keyword without its value.
    p = read_args(r, "X/K", "x\n");
    CHECK_EQ(p.rdargs, 0u);
    CHECK_EQ(p.error, ERROR_KEY_NEEDS_ARG);
    p = read_args(r, "X/K", "x=\n");
    CHECK_EQ(p.error, ERROR_KEY_NEEDS_ARG);
    // /A/K that is not given.
    p = read_args(r, "X/A/K,Y", "foo\n");
    CHECK_EQ(p.rdargs, 0u);
    CHECK_EQ(p.error, ERROR_TOO_MANY_ARGS);
    // A stray "=".
    p = read_args(r, "X", "= a\n");
    CHECK_EQ(p.error, ERROR_BAD_TEMPLATE);
    // Too many arguments.
    p = read_args(r, "X", "a b\n");
    CHECK_EQ(p.rdargs, 0u);
    CHECK_EQ(p.error, ERROR_TOO_MANY_ARGS);
    // Tabs separate, ";" ends the line, and so does the end of the source.
    p = read_args(r, "X,Y", "\ta\t b ; c d\n");
    CHECK(arg(r, 0) == "a");
    CHECK(arg(r, 1) == "b");
    p = read_args(r, "X,Y", "a b");
    CHECK(arg(r, 1) == "b");
    p = read_args(r, "X", "");
    CHECK(p.rdargs != 0);
    CHECK_EQ(r.get32(kArray), 0x0BADBAD0u);
}

void read_args_switches_and_toggles() {
    Rig r;
    Parsed p = read_args(r, "Q=QUIET/S,ALL/S,NAME", "q x\n", {0, 0, 0});
    CHECK(p.rdargs != 0);
    CHECK_EQ(r.get32(kArray), DOSTRUE);
    CHECK_EQ(r.get32(kArray + 4), 0u);
    CHECK(arg(r, 2) == "x");
    // A switch is never filled by position.
    p = read_args(r, "A/S,B", "x\n", {0, 0});
    CHECK_EQ(r.get32(kArray), 0u);
    CHECK(arg(r, 1) == "x");
    // A switch cannot take "=value".
    p = read_args(r, "A/S,B", "A=1\n", {0, 0});
    CHECK_EQ(r.get32(kArray), DOSTRUE);
    CHECK(arg(r, 1) == "1");
    // /T inverts what the array held.
    p = read_args(r, "T/T", "t\n", {0});
    CHECK_EQ(r.get32(kArray), DOSTRUE);
    p = read_args(r, "T/T", "t\n", {DOSTRUE});
    CHECK_EQ(r.get32(kArray), 0u);
    p = read_args(r, "T/T", "\n", {5});
    CHECK_EQ(r.get32(kArray), 5u);
}

void read_args_numbers() {
    Rig r;
    struct Case {
        const char* text;
        i32 value;
    };
    const Case good[] = {{"42", 42},     {"-17", -17},       {"+5", 5},          {"0", 0},
                         {"$1F", 31},    {"$ff", 255},       {"0x1f", 31},       {"0XA0", 160},
                         {"-$10", -16},  {"2147483647", 2147483647}, {"-2147483648", INT32_MIN}};
    for (const Case& c : good) {
        Parsed p = read_args(r, "N/N", std::string(c.text) + "\n");
        CHECK(p.rdargs != 0);
        CHECK_EQ(number(r, 0), c.value);
    }
    for (const char* bad : {"abc", "12a", "-", "$", "0x", "$g", "1 2x", "--1", "\"\""}) {
        Parsed p = read_args(r, "N/N,M/N", std::string(bad) + "\n");
        CHECK_EQ(p.rdargs, 0u);
        CHECK_EQ(p.error, ERROR_BAD_NUMBER);
    }
    // A number argument not given stays as it was.
    Parsed p = read_args(r, "N/N,X", "\n");
    CHECK(p.rdargs != 0);
    CHECK_EQ(r.get32(kArray), 0x0BADBAD0u);
    // /N/K and /N/A.
    p = read_args(r, "SIZE/N/K,X/N/A", "size 7 9\n");
    CHECK_EQ(number(r, 0), 7);
    CHECK_EQ(number(r, 1), 9);
    p = read_args(r, "SIZE/N/K,X/N/A", "size=7\n");
    CHECK_EQ(p.error, ERROR_REQUIRED_ARG_MISSING);
}

void read_args_multiple() {
    Rig r;
    Parsed p = read_args(r, "FILES/M", "a b c\n");
    CHECK(p.rdargs != 0);
    CHECK(multi(r, 0) == (std::vector<std::string>{"a", "b", "c"}));
    // No arguments: the /M entry is null.
    p = read_args(r, "FILES/M", "\n");
    CHECK(p.rdargs != 0);
    CHECK_EQ(r.get32(kArray), 0u);
    p = read_args(r, "FILES/M/A", "\n");
    CHECK_EQ(p.rdargs, 0u);
    CHECK_EQ(p.error, ERROR_REQUIRED_ARG_MISSING);
    // /A items after the /M take the last ones.
    p = read_args(r, "FROM/M/A,TO/A", "a b c\n");
    CHECK(multi(r, 0) == (std::vector<std::string>{"a", "b"}));
    CHECK(arg(r, 1) == "c");
    p = read_args(r, "FROM/M/A,TO/A", "a\n");
    CHECK_EQ(p.error, ERROR_REQUIRED_ARG_MISSING);
    p = read_args(r, "FROM/M,TO/A,ALL/S", "a b ALL\n", {0, 0, 0});
    CHECK(multi(r, 0) == (std::vector<std::string>{"a"}));
    CHECK(arg(r, 1) == "b");
    CHECK_EQ(r.get32(kArray + 8), DOSTRUE);
    // A keyword for the /M.
    p = read_args(r, "X,FILES/M", "files a b\n");
    CHECK(multi(r, 1) == (std::vector<std::string>{"a", "b"}));
    CHECK_EQ(r.get32(kArray), 0x0BADBAD0u);
    // /M/N gives pointers to numbers.
    p = read_args(r, "N/M/N", "1 -2 $10\n");
    CHECK(p.rdargs != 0);
    const u32 list = r.get32(kArray);
    CHECK_EQ(as_signed(r.get32(r.get32(list))), 1);
    CHECK_EQ(as_signed(r.get32(r.get32(list + 4))), -2);
    CHECK_EQ(as_signed(r.get32(r.get32(list + 8))), 16);
    CHECK_EQ(r.get32(list + 12), 0u);
    p = read_args(r, "N/M/N", "1 x\n");
    CHECK_EQ(p.error, ERROR_BAD_NUMBER);
    // Many arguments.
    std::string many;
    for (u32 i = 0; i < 200; ++i) {
        many += "a ";
    }
    p = read_args(r, "F/M", many + "\n");
    CHECK(p.rdargs != 0);
    CHECK_EQ(multi(r, 0).size(), 100u);  // multi() stops at 100
    CHECK_EQ(r.get32(r.get32(kArray) + 200 * 4), 0u);
}

void read_args_rest_of_line() {
    Rig r;
    Parsed p = read_args(r, "CMD/F", "  echo  hi=there \"x\"\n");
    CHECK(p.rdargs != 0);
    CHECK(arg(r, 0) == "echo  hi=there \"x\"");
    p = read_args(r, "X,REST/F", "a b c d\n");
    CHECK(arg(r, 0) == "a");
    CHECK(arg(r, 1) == "b c d");
    p = read_args(r, "X/S,REST/F", "x y z\n", {0});
    CHECK_EQ(r.get32(kArray), DOSTRUE);
    CHECK(arg(r, 1) == "y z");
    // A quoted start loses its quotes.
    p = read_args(r, "REST/F", "\"a b\" c\n");
    CHECK(arg(r, 0) == "a b c");
    p = read_args(r, "REST/F/A", "\n");
    CHECK_EQ(p.error, ERROR_REQUIRED_ARG_MISSING);
}

void read_args_quotes() {
    Rig r;
    Parsed p = read_args(r, "X,Y", "\"x*\"y*Nz**w*e\" \"\"\n");
    CHECK(p.rdargs != 0);
    CHECK(arg(r, 0) == "x\"y\nz*w\x1b");
    CHECK(arg(r, 1).empty());
    p = read_args(r, "X,Y", "\"a=b\" c\n");
    CHECK(arg(r, 0) == "a=b");
    p = read_args(r, "X", "\"abc\n");
    CHECK_EQ(p.rdargs, 0u);
    CHECK_EQ(p.error, ERROR_LINE_TOO_LONG);
    p = read_args(r, "X", "\"abc*\n");
    CHECK_EQ(p.error, ERROR_LINE_TOO_LONG);
    // Other characters after '*' are kept as they are.
    p = read_args(r, "X", "\"*x\"\n");
    CHECK(arg(r, 0) == "x");
}

void read_args_templates_and_limits() {
    Rig r;
    // More items than dos takes.
    std::string tmpl = "A0";
    for (u32 i = 1; i < 101; ++i) {
        tmpl += ",A" + std::to_string(i);
    }
    Parsed p = read_args(r, tmpl, "x\n");
    CHECK_EQ(p.rdargs, 0u);
    CHECK_EQ(p.error, ERROR_BAD_TEMPLATE);
    // As many as it takes, in a template of over 512 bytes.
    tmpl = "KEYWORD0/K";
    for (u32 i = 1; i < 100; ++i) {
        tmpl += ",KEYWORD" + std::to_string(i) + "/K";
    }
    p = read_args(r, tmpl, "KEYWORD99=last KEYWORD0 first\n");
    CHECK(p.rdargs != 0);
    CHECK(arg(r, 0) == "first");
    CHECK(arg(r, 99) == "last");
    // A template longer than dos reads.
    p = read_args(r, std::string(3000, 'A'), "x\n");
    CHECK_EQ(p.error, ERROR_BAD_TEMPLATE);
    // Unknown modifiers are ignored, as AmigaDOS does.
    p = read_args(r, "X/Q", "a\n");
    CHECK(arg(r, 0) == "a");
    // An empty template takes nothing.
    p = read_args(r, "", "\n");
    CHECK(p.rdargs != 0);
    // A line longer than dos reads.
    p = read_args(r, "X/F", std::string(2000, 'a') + "\n");
    CHECK_EQ(p.rdargs, 0u);
    CHECK_EQ(p.error, ERROR_LINE_TOO_LONG);
    // A CSource whose position is past its length reads an empty line.
    r.str(kTemplate, "X");
    const u32 rda = kData + 0x800;
    r.put32(rda + CS_CurChr, 50);
    r.put32(rda + CS_Length, 10);
    r.set_io_err(0);
    CHECK_EQ(r.call(dos_lvo::ReadArgs, kTemplate, kArray, rda), rda);
    CHECK_EQ(r.io_err(), 0u);
    // A CSource of absurd length is too long, not a fault.
    r.put32(rda + CS_CurChr, 0);
    r.put32(rda + CS_Length, 0x7FFFFFFF);
    CHECK_EQ(r.call(dos_lvo::ReadArgs, kTemplate, kArray, rda), 0u);
    CHECK_EQ(r.io_err(), ERROR_LINE_TOO_LONG);
    // The CSource position moves past what was read.
    p = read_args(r, "X", "abc");
    CHECK_EQ(r.get32(kData + 0x800 + CS_CurChr), 3u);

    // Bad pointers end the run.
    r.cpu().d[1] = kTestGuestBytes;
    r.cpu().d[2] = kArray;
    r.cpu().d[3] = 0;
    CHECK_EQ(r.dos(dos_lvo::ReadArgs), ExitReason::BusError);
    r.str(kTemplate, "X");
    r.put32(rda + CS_Buffer, kData + 0x1000);
    r.put32(rda + CS_Length, 2);
    r.str(kData + 0x1000, "a\n");
    r.put32(rda + CS_CurChr, 0);
    r.cpu().d[1] = kTemplate;
    r.cpu().d[2] = kArray + 1;
    r.cpu().d[3] = rda;
    CHECK_EQ(r.dos(dos_lvo::ReadArgs), ExitReason::AddressError);
    r.put32(rda + CS_CurChr, 0);
    r.cpu().d[1] = kTemplate;
    r.cpu().d[2] = kTestGuestBytes - 2;
    r.cpu().d[3] = rda;
    CHECK_EQ(r.dos(dos_lvo::ReadArgs), ExitReason::BusError);
    r.cpu().d[1] = kTemplate;
    r.cpu().d[2] = kArray;
    r.cpu().d[3] = kTestGuestBytes - 4;
    CHECK_EQ(r.dos(dos_lvo::ReadArgs), ExitReason::BusError);
    r.put32(rda + CS_Buffer, kTestGuestBytes - 1);
    r.put32(rda + CS_Length, 10);
    r.cpu().d[1] = kTemplate;
    r.cpu().d[2] = kArray;
    r.cpu().d[3] = rda;
    CHECK_EQ(r.dos(dos_lvo::ReadArgs), ExitReason::BusError);
    // A template that runs to the end of memory.
    for (u32 i = 0; i < 16; ++i) {
        r.put8(kTestGuestBytes - 16 + i, 'A');
    }
    r.cpu().d[1] = kTestGuestBytes - 16;
    r.cpu().d[2] = kArray;
    r.cpu().d[3] = 0;
    CHECK_EQ(r.dos(dos_lvo::ReadArgs), ExitReason::BusError);
}

void free_args_returns_the_memory() {
    Rig r;
    const auto before = r.chunks();
    Parsed p = read_args(r, "FILES/M,N/N", "a b c\n");
    CHECK(p.rdargs == kData + 0x800);
    CHECK(r.chunks() != before);
    r.call(dos_lvo::FreeArgs, p.rdargs);
    CHECK(r.chunks() == before);
    // ReadArgs with no RDArgs makes one, and FreeArgs frees it too.
    r.str(kTemplate, "X");
    r.str(kData + 0x1000, "a\n");  // unused: the console is read
    const u32 made = r.call(dos_lvo::ReadArgs, kTemplate, kArray, 0);
    CHECK(made != 0);
    CHECK(made != kData + 0x800);
    r.call(dos_lvo::FreeArgs, made);
    CHECK(r.chunks() == before);
    // A failed ReadArgs keeps nothing.
    p = read_args(r, "X/A", "\n");
    CHECK_EQ(p.rdargs, 0u);
    CHECK(r.chunks() == before);
    r.str(kTemplate, "X");
    CHECK_EQ(r.call(dos_lvo::ReadArgs, kTemplate, kArray, 0), made);  // the console is empty
    r.call(dos_lvo::FreeArgs, made);
    CHECK(r.chunks() == before);
    // FreeArgs of what ReadArgs did not return, twice, and of 0.
    g_lines.clear();
    r.call(dos_lvo::FreeArgs, 0);
    CHECK(g_lines.empty());
    r.call(dos_lvo::FreeArgs, made);
    CHECK(logged_containing("dos: FreeArgs of"));
    r.call(dos_lvo::FreeArgs, 0x12345678);
    CHECK(r.chunks() == before);
    // Two ReadArgs on one RDArgs: one FreeArgs frees both.
    read_args(r, "X", "a\n");
    r.call(dos_lvo::ReadArgs, kTemplate, kArray, kData + 0x800);
    r.call(dos_lvo::FreeArgs, kData + 0x800);
    CHECK(r.chunks() == before);
    // The table of results is bounded.
    for (u32 i = 0; i < Dos::kMaxArgBlocks; ++i) {
        CHECK(read_args(r, "X", "a\n").rdargs != 0);
    }
    g_lines.clear();
    p = read_args(r, "X", "a\n");
    CHECK_EQ(p.rdargs, 0u);
    CHECK_EQ(p.error, ERROR_NO_FREE_STORE);
    CHECK(logged("dos: ReadArgs result table full, 4096 entries in use"));
    r.call(dos_lvo::FreeArgs, kData + 0x800);
    CHECK(r.chunks() == before);
}

// Random templates and lines, through the CSource: every outcome is a
// result or an error code, never a fault or a stray write.
void read_args_survives_any_input() {
    Rig r;
    const auto before = r.chunks();
    const char alphabet[] = "aAxX ,/=\"*\n\t;$-+0123456789MAKSNFT?";
    u32 seed = 12345;
    auto next = [&seed]() {
        seed = seed * 1103515245 + 12345;
        return (seed >> 16) & 0x7FFF;
    };
    for (u32 round = 0; round < 3000; ++round) {
        std::string tmpl;
        std::string line;
        const u32 tl = next() % 24;
        const u32 ll = next() % 40;
        for (u32 i = 0; i < tl; ++i) {
            tmpl += alphabet[next() % (sizeof alphabet - 1)];
        }
        for (u32 i = 0; i < ll; ++i) {
            line += alphabet[next() % (sizeof alphabet - 1)];
        }
        // Guard bytes around the array: only its items may change.
        r.put32(kArray - 4, 0x5A5A5A5A);
        Parsed p = read_args(r, tmpl, line);
        u32 items = 1;
        for (char c : tmpl) {
            items += c == ',' ? 1 : 0;
        }
        CHECK_EQ(r.get32(kArray - 4), 0x5A5A5A5Au);
        for (u32 i = items; i < 64; ++i) {
            CHECK_EQ(r.get32(kArray + 4 * i), 0x0BADBAD0u);
        }
        if (p.rdargs != 0) {
            r.call(dos_lvo::FreeArgs, p.rdargs);
        } else {
            CHECK(p.error != 0);
        }
        CHECK(r.chunks() == before);
    }
}

struct SwitchAsker {
    std::string prompts;
    std::vector<std::string> lines;
    usize next = 0;

    static bool ask(void* ctx, const char* prompt, char* out, u32 size) {
        SwitchAsker& a = *static_cast<SwitchAsker*>(ctx);
        a.prompts += prompt;
        if (a.next >= a.lines.size()) {
            if (size > 0) {
                out[0] = '\0';
            }
            return false;
        }
        const std::string& line = a.lines[a.next++];
        const u32 n = static_cast<u32>(std::min<usize>(line.size(), size > 0 ? size - 1 : 0));
        if (n > 0) {
            std::memcpy(out, line.data(), n);
        }
        if (size > 0) {
            out[n] = '\0';
        }
        return true;
    }
};

void parse_switches_reads_switches_and_prompts() {
    constexpr const char* kTmpl = "CHIP/S,FAST/S,TOTAL/S,FLUSH/S";
    bool set[4] = {};
    CHECK_EQ(Dos::parse_switches(kTmpl, "fast FLUSH", set, 4, nullptr, nullptr), 0u);
    CHECK(!set[0]);
    CHECK(set[1]);
    CHECK(!set[2]);
    CHECK(set[3]);
    // A word the template does not name is an unknown argument (118).
    CHECK_EQ(Dos::parse_switches(kTmpl, "bogus", set, 4, nullptr, nullptr),
             ERROR_TOO_MANY_ARGS);
    CHECK_EQ(ERROR_TOO_MANY_ARGS, 118u);
    // A lone "?" asks for the template, then parses the answer.
    SwitchAsker asker;
    asker.lines = {"CHIP"};
    for (bool& flag : set) {
        flag = true;
    }
    CHECK_EQ(Dos::parse_switches(kTmpl, "?", set, 4, &SwitchAsker::ask, &asker), 0u);
    CHECK(asker.prompts == "CHIP/S,FAST/S,TOTAL/S,FLUSH/S: ");
    CHECK(set[0]);
    CHECK(!set[1]);
    CHECK(!set[2]);
    CHECK(!set[3]);
    // An ask that has no line leaves an empty one.
    asker.lines.clear();
    asker.next = 0;
    asker.prompts.clear();
    for (bool& flag : set) {
        flag = true;
    }
    CHECK_EQ(Dos::parse_switches(kTmpl, "?", set, 4, &SwitchAsker::ask, &asker), 0u);
    CHECK(asker.prompts == "CHIP/S,FAST/S,TOTAL/S,FLUSH/S: ");
    CHECK(!set[0] && !set[1] && !set[2] && !set[3]);
    const std::string too_long(Dos::kMaxArgs + 1, 'a');
    CHECK_EQ(Dos::parse_switches(kTmpl, too_long.c_str(), set, 4, nullptr, nullptr),
             ERROR_LINE_TOO_LONG);
}

// What parse_items told of, one entry an item: "0:text", "1:/S", "2:other".
void note_item(void* ctx, u32 item, Dos::ArgKind kind, const char* text) {
    std::string entry = std::to_string(item) + ":";
    entry += kind == Dos::ArgKind::Switch ? "/S" : kind == Dos::ArgKind::Text ? text : "other";
    static_cast<std::vector<std::string>*>(ctx)->push_back(entry);
}

void parse_items_gives_each_item() {
    using Items = std::vector<std::string>;
    Items got;
    const auto parse = [&](const char* tmpl, const char* line) {
        got.clear();
        return Dos::parse_items(tmpl, line, &note_item, nullptr, &got);
    };
    CHECK_EQ(parse("FROM=F/A,TO/K,ALL/S", "\"a *\"b*\"\" ALL to c"), 0u);
    CHECK(got == (Items{"0:a \"b\"", "1:c", "2:/S"}));
    CHECK_EQ(parse("NAME,STRING/F", "x \"a b\" c \"d\""), 0u);
    CHECK(got == (Items{"0:x", "1:a b c \"d\""}));
    CHECK_EQ(parse("NAME,STRING/F", "x \"\""), 0u);
    CHECK(got == (Items{"0:x", "1:"}));
    CHECK_EQ(parse("NAME,STRING/F", ""), 0u);
    CHECK(got.empty());
    CHECK_EQ(parse("N/N,REST/M", "12 a b"), 0u);
    CHECK(got == (Items{"0:other", "1:other"}));
    CHECK_EQ(parse("A/A,N/N/M", "x 1 $1F"), 0u);
    CHECK(got == (Items{"0:x", "1:other"}));
    // Nothing is told of a line with an error.
    CHECK_EQ(parse("A,N/N", "x y"), ERROR_BAD_NUMBER);
    CHECK_EQ(parse("A/A,N/N/M", "x 1 y"), ERROR_BAD_NUMBER);
    CHECK(got.empty());
    CHECK_EQ(parse("A/A", ""), ERROR_REQUIRED_ARG_MISSING);
    CHECK_EQ(parse("A", "x y"), ERROR_TOO_MANY_ARGS);
    CHECK(got.empty());
}

void template_items_go_by_any_name() {
    constexpr const char* kTmpl = "FROM=F/A,TO/K";
    CHECK_EQ(Dos::template_item(kTmpl, "from"), 0);
    CHECK_EQ(Dos::template_item(kTmpl, "f"), 0);
    CHECK_EQ(Dos::template_item(kTmpl, "To"), 1);
    CHECK_EQ(Dos::template_item(kTmpl, "tom"), -1);
    CHECK_EQ(Dos::template_item(kTmpl, "to/k"), -1);
    CHECK_EQ(Dos::template_item(kTmpl, " to"), -1);
    CHECK_EQ(Dos::template_item(kTmpl, ""), -1);
}

u32 exec_call(Rig& r, u32 lvo, u32 d0 = 0, u32 d1 = 0, u32 a1 = 0) {
    r.cpu().d[0] = d0;
    r.cpu().d[1] = d1;
    r.cpu().a[1] = a1;
    r.put16(kCall, 0x4EAE);
    r.put16(kCall + 2, disp(lvo));
    r.put16(kCall + 4, 0x4EF8);
    r.put16(kCall + 6, 0x0400);
    g_jit.flush();
    r.cpu().a[6] = g_exec.exec_base();
    r.cpu().a[7] = kStack;
    r.cpu().pc = kCall;
    CHECK_EQ(g_jit.run(kBlocks), ExitReason::Halt);
    return r.cpu().d[0];
}

// A buffer in private memory goes through dos's own buffer, in pieces.
void read_and_write_take_private_buffers() {
    std::vector<u8> window(1u << 20, 0);
    Rig r;
    r.m.reach = m68k::PrivateReach{&fake_private::buffer_reach, &window};
    for (u32 i = 0; i < 200000; ++i) {
        window[i] = static_cast<u8>(i * 13);
    }
    r.str(kData, "RAM:priv");
    const u32 out = r.call(dos_lvo::Open, kData, MODE_NEWFILE);
    CHECK(out != 0);
    CHECK_EQ(r.call(dos_lvo::Write, out, kPrivateWindowStart, 200000), 200000u);
    r.call(dos_lvo::Close, out);
    const u32 in = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK(in != 0);
    CHECK_EQ(r.call(dos_lvo::Read, in, kPrivateWindowStart + 0x80000, 200000), 200000u);
    r.call(dos_lvo::Close, in);
    CHECK(std::memcmp(window.data(), window.data() + 0x80000, 200000) == 0);
    CHECK_EQ(r.call(dos_lvo::DeleteFile, kData), DOSTRUE);
    r.m.reach = m68k::PrivateReach{};
}

// A library or device exec looks for on disk and does not find leaves the
// caller's IoErr as it was.
void a_library_or_device_not_on_disk_keeps_io_err() {
    Rig r;
    r.set_io_err(ERROR_DISK_FULL);
    r.str(kData, "nosuch.library");
    CHECK_EQ(exec_call(r, exec_lvo::OpenLibrary, 0, 0, kData), 0u);
    CHECK(logged("exec: cannot load LIBS:nosuch.library"));
    CHECK_EQ(r.io_err(), static_cast<u32>(ERROR_DISK_FULL));
    const u32 req = g_exec.raw_alloc(48, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(req != 0);
    r.str(kData, "nosuch.device");
    r.cpu().a[0] = kData;
    CHECK_EQ(exec_call(r, exec_lvo::OpenDevice, 0, 0, req), static_cast<u32>(-1));
    CHECK(logged("exec: cannot load DEVS:nosuch.device"));
    CHECK_EQ(r.io_err(), static_cast<u32>(ERROR_DISK_FULL));
    g_exec.raw_free(req, 48);
}

// --- names, locks and ExAll -----------------------------------------------

void add_part_file_part_path_part() {
    Rig r;
    const u32 dir = kData;
    const u32 file = kData + 0x100;

    r.str(dir, "SYS:");
    r.str(file, "C");
    CHECK_EQ(r.call(dos_lvo::AddPart, dir, file, 64), DOSTRUE);
    CHECK(r.read_str(dir) == "SYS:C");

    r.str(file, "Dir");
    CHECK_EQ(r.call(dos_lvo::AddPart, dir, file, 64), DOSTRUE);
    CHECK(r.read_str(dir) == "SYS:C/Dir");

    r.str(dir, "SYS:C/");
    r.str(file, "Dir");
    CHECK_EQ(r.call(dos_lvo::AddPart, dir, file, 64), DOSTRUE);
    CHECK(r.read_str(dir) == "SYS:C/Dir");

    r.str(dir, "");
    r.str(file, "Dir");
    CHECK_EQ(r.call(dos_lvo::AddPart, dir, file, 64), DOSTRUE);
    CHECK(r.read_str(dir) == "Dir");

    r.str(dir, "SYS:C");
    r.str(file, "a:b");
    CHECK_EQ(r.call(dos_lvo::AddPart, dir, file, 64), DOSTRUE);
    CHECK(r.read_str(dir) == "a:b");

    // Too small leaves dirname unchanged and sets ERROR_LINE_TOO_LONG.
    r.str(dir, "SYS:C");
    r.str(file, "Dir");
    CHECK_EQ(r.call(dos_lvo::AddPart, dir, file, 9), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_LINE_TOO_LONG);
    CHECK(r.read_str(dir) == "SYS:C");

    // FilePart and PathPart return pointers into the guest string.
    r.str(dir, "SYS:C/Dir");
    CHECK_EQ(r.call(dos_lvo::FilePart, dir), dir + 6);
    CHECK(r.read_str(dir + 6) == "Dir");
    CHECK_EQ(r.call(dos_lvo::PathPart, dir), dir + 5);
    CHECK(r.read_str(dir + 5) == "/Dir");

    r.str(dir, "SYS:C");
    CHECK_EQ(r.call(dos_lvo::FilePart, dir), dir + 4);
    CHECK_EQ(r.call(dos_lvo::PathPart, dir), dir + 4);

    r.str(dir, "SYS:");
    CHECK_EQ(r.call(dos_lvo::FilePart, dir), dir + 4);
    CHECK_EQ(r.call(dos_lvo::PathPart, dir), dir + 4);

    r.str(dir, "Dir");
    CHECK_EQ(r.call(dos_lvo::FilePart, dir), dir);
    CHECK_EQ(r.call(dos_lvo::PathPart, dir), dir);
}

void name_from_lock_and_parent_dir() {
    Rig r;
    const u32 buf = kData + 0x100;

    // Root via 0 and via Lock("").
    CHECK_EQ(r.call(dos_lvo::NameFromLock, 0, buf, 64), DOSTRUE);
    CHECK(r.read_str(buf) == "HombreTest:");
    r.str(kData, "");
    const u32 root = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(root != 0);
    CHECK_EQ(r.call(dos_lvo::NameFromLock, root, buf, 64), DOSTRUE);
    CHECK(r.read_str(buf) == "HombreTest:");
    r.set_io_err(ERROR_INVALID_LOCK);
    CHECK_EQ(r.call(dos_lvo::ParentDir, root), 0u);
    CHECK_EQ(r.io_err(), 0u);
    CHECK_EQ(r.call(dos_lvo::ParentDir, 0), 0u);
    CHECK_EQ(r.io_err(), 0u);
    r.call(dos_lvo::UnLock, root);

    // Subdirectory and walking up to root.
    r.str(kData, "Devs/Sub/Deep");
    const u32 deep = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(deep != 0);
    CHECK_EQ(r.call(dos_lvo::NameFromLock, deep, buf, 64), DOSTRUE);
    CHECK(r.read_str(buf) == "HombreTest:Devs/Sub/Deep");
    CHECK_EQ(r.call(dos_lvo::NameFromLock, deep, buf, 10), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_LINE_TOO_LONG);

    const u32 p1 = r.call(dos_lvo::ParentDir, deep);
    CHECK(p1 != 0);
    CHECK_EQ(r.call(dos_lvo::NameFromLock, p1, buf, 64), DOSTRUE);
    CHECK(r.read_str(buf) == "HombreTest:Devs/Sub");
    const u32 p2 = r.call(dos_lvo::ParentDir, p1);
    CHECK(p2 != 0);
    CHECK_EQ(r.call(dos_lvo::NameFromLock, p2, buf, 64), DOSTRUE);
    CHECK(r.read_str(buf) == "HombreTest:Devs");
    const u32 p3 = r.call(dos_lvo::ParentDir, p2);
    CHECK(p3 != 0);
    CHECK_EQ(r.call(dos_lvo::NameFromLock, p3, buf, 64), DOSTRUE);
    CHECK(r.read_str(buf) == "HombreTest:");
    CHECK_EQ(r.call(dos_lvo::ParentDir, p3), 0u);
    CHECK_EQ(r.io_err(), 0u);

    // OpenFromLock consumes the lock on success, keeps it on failure.
    const u32 dir_fh = r.call(dos_lvo::OpenFromLock, p1);
    CHECK_EQ(dir_fh, 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_WRONG_TYPE);
    const u32 fh = r.call(dos_lvo::OpenFromLock, deep);
    CHECK(fh != 0);
    CHECK_EQ(r.call(dos_lvo::DupLock, deep), 0u);
    CHECK_EQ(r.io_err(), ERROR_INVALID_LOCK);
    CHECK_EQ(r.call(dos_lvo::NameFromFH, fh, buf, 64), DOSTRUE);
    CHECK(r.read_str(buf) == "HombreTest:Devs/Sub/Deep");
    const u32 pfh = r.call(dos_lvo::ParentOfFH, fh);
    CHECK(pfh != 0);
    CHECK_EQ(r.call(dos_lvo::SameLock, pfh, p1), LOCK_SAME);
    r.call(dos_lvo::Close, fh);
    r.call(dos_lvo::UnLock, pfh);
    r.call(dos_lvo::UnLock, p1);
    r.call(dos_lvo::UnLock, p2);
    r.call(dos_lvo::UnLock, p3);

    // IsFileSystem.
    for (const char* name : {"SYS:", "HombreTest:", "C:", "LIBS:", "S:", ":", "C/Echo"}) {
        r.str(kData, name);
        CHECK_EQ(r.call(dos_lvo::IsFileSystem, kData), DOSTRUE);
    }
    for (const char* name : {"CONSOLE:", "*", "Work:"}) {
        r.str(kData, name);
        CHECK_EQ(r.call(dos_lvo::IsFileSystem, kData), DOSFALSE);
    }
}

void same_lock_and_dup_lock_from_fh() {
    Rig r;
    r.str(kData, "C:Echo");
    const u32 lock1 = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    const u32 lock2 = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    r.str(kData + 0x40, "S:Startup-Sequence");
    const u32 other = r.call(dos_lvo::Lock, kData + 0x40, SHARED_LOCK);
    CHECK_EQ(r.call(dos_lvo::SameLock, lock1, lock2), LOCK_SAME);
    CHECK_EQ(r.call(dos_lvo::SameLock, lock1, other), LOCK_SAME_VOLUME);
    CHECK_EQ(r.call(dos_lvo::SameLock, 0x777, lock1), LOCK_DIFFERENT);
    CHECK_EQ(r.io_err(), ERROR_INVALID_LOCK);

    r.str(kData, "");
    const u32 root = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK_EQ(r.call(dos_lvo::SameLock, 0, root), LOCK_SAME);

    const u32 fh = r.call(dos_lvo::Open, kData + 0x40, MODE_OLDFILE);
    CHECK(fh != 0);
    const u32 from_fh = r.call(dos_lvo::DupLockFromFH, fh);
    CHECK(from_fh != 0);
    CHECK_EQ(r.call(dos_lvo::SameLock, from_fh, other), LOCK_SAME);

    const u32 fib = kData + 0x200;
    CHECK_EQ(r.call(dos_lvo::ExamineFH, fh, fib), DOSTRUE);
    CHECK(read_fib(r, fib).name == "Startup-Sequence");
    CHECK_EQ(read_fib(r, fib).size, 11u);

    r.call(dos_lvo::Close, fh);
    r.call(dos_lvo::UnLock, from_fh);
    r.call(dos_lvo::UnLock, root);
    r.call(dos_lvo::UnLock, other);
    r.call(dos_lvo::UnLock, lock2);
    r.call(dos_lvo::UnLock, lock1);
}

void split_name_splits_a_path() {
    Rig r;
    const u32 name = kData;
    const u32 buf = kData + 0x100;

    r.str(name, "SYS:C/Echo");
    CHECK_EQ(r.call(dos_lvo::SplitName, name, ':', buf, 0, 64), 4u);
    CHECK(r.read_str(buf) == "SYS");
    CHECK_EQ(r.call(dos_lvo::SplitName, name, '/', buf, 4, 64), 6u);
    CHECK(r.read_str(buf) == "C");
    CHECK_EQ(as_signed(r.call(dos_lvo::SplitName, name, '/', buf, 6, 64)), -1);
    CHECK(r.read_str(buf) == "Echo");

    // A piece longer than the buffer is cut to size-1, but the position is
    // the one after the separator that ends it.
    r.str(name, "abcdef/gh");
    CHECK_EQ(r.call(dos_lvo::SplitName, name, '/', buf, 0, 4), 7u);
    CHECK(r.read_str(buf) == "abc");
    CHECK_EQ(as_signed(r.call(dos_lvo::SplitName, name, '/', buf, 7, 4)), -1);
    CHECK(r.read_str(buf) == "gh");

    // A size of one leaves just the terminator.
    CHECK_EQ(r.call(dos_lvo::SplitName, name, '/', buf, 0, 1), 7u);
    CHECK(r.read_str(buf).empty());

    // Without a separator the rest of the name comes back with -1.
    r.str(name, "plain");
    CHECK_EQ(as_signed(r.call(dos_lvo::SplitName, name, '/', buf, 0, 64)), -1);
    CHECK(r.read_str(buf) == "plain");

    // The end of the name, reached directly or by the position given.
    r.str(name, "");
    CHECK_EQ(as_signed(r.call(dos_lvo::SplitName, name, '/', buf, 0, 64)), -1);
    CHECK(r.read_str(buf).empty());
    r.str(name, "a/b");
    CHECK_EQ(as_signed(r.call(dos_lvo::SplitName, name, '/', buf, 3, 64)), -1);
    CHECK(r.read_str(buf).empty());

    // A size without room for a byte leaves the buffer untouched.
    const u32 kept = kData + 0x180;
    r.str(kept, "keep");
    CHECK_EQ(as_signed(r.call(dos_lvo::SplitName, name, '/', kept, 0, 0)), -1);
    CHECK(r.read_str(kept) == "keep");
}

void same_device_and_change_mode() {
    Floppy df0(build_adf("HombreTest", false, standard_files()));
    Partition part_a(build_adf("Work", true, work_files()), "DH0");
    Partition part_b(build_adf("Work2", true, work_files()), "DH1");
    Partition part_c(build_adf("Work3", true, work_files()), "DH2");
    part_c.info.unit = 4;
    Rig r(with_partitions(&df0.volume, {&part_a, &part_b, &part_c}));
    CHECK(r.booted);

    r.str(kData, "DH0:");
    const u32 work = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    r.str(kData, "DH1:");
    const u32 same_unit = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    r.str(kData, "DH2:");
    const u32 other_unit = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(work != 0 && same_unit != 0 && other_unit != 0);

    // A second lock on the same volume, two partitions of one device unit,
    // and a partition on another unit.
    r.str(kData, "DH0:");
    const u32 work_again = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK_EQ(r.call(dos_lvo::SameDevice, work, work_again), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::SameDevice, work, same_unit), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::SameDevice, work, other_unit), DOSFALSE);

    // RAM: has a handler of its own.
    r.str(kData, "RAM:");
    const u32 ram = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(ram != 0);
    CHECK_EQ(r.call(dos_lvo::SameDevice, work, ram), DOSFALSE);

    r.set_io_err(ERROR_NO_FREE_STORE);
    CHECK_EQ(r.call(dos_lvo::SameDevice, 0x777, work), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_INVALID_LOCK);

    // A shared lock becomes exclusive only when no other holder is left.
    r.str(kData, "RAM:");
    const u32 ram_again = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(ram_again != 0);
    CHECK_EQ(r.call(dos_lvo::ChangeMode, CHANGE_LOCK, ram, SHARED_LOCK), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::ChangeMode, CHANGE_LOCK, ram, EXCLUSIVE_LOCK), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_IN_USE);
    r.call(dos_lvo::UnLock, ram_again);
    CHECK_EQ(r.call(dos_lvo::ChangeMode, CHANGE_LOCK, ram, EXCLUSIVE_LOCK), DOSTRUE);
    r.str(kData, "RAM:");
    CHECK_EQ(r.call(dos_lvo::Lock, kData, SHARED_LOCK), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_IN_USE);
    CHECK_EQ(r.call(dos_lvo::ChangeMode, CHANGE_LOCK, ram, SHARED_LOCK), DOSTRUE);
    r.str(kData, "RAM:");
    const u32 ram_after = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(ram_after != 0);

    // The same for a file handle.
    r.str(kData + 0x300, "RAM:file");
    const u32 fh = r.call(dos_lvo::Open, kData + 0x300, MODE_READWRITE);
    CHECK(fh != 0);
    CHECK_EQ(r.call(dos_lvo::ChangeMode, CHANGE_FH, fh, SHARED_LOCK), DOSTRUE);
    const u32 fh2 = r.call(dos_lvo::Open, kData + 0x300, MODE_OLDFILE);
    CHECK(fh2 != 0);
    CHECK_EQ(r.call(dos_lvo::ChangeMode, CHANGE_FH, fh, EXCLUSIVE_LOCK), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_IN_USE);
    r.call(dos_lvo::Close, fh2);
    CHECK_EQ(r.call(dos_lvo::ChangeMode, CHANGE_FH, fh, EXCLUSIVE_LOCK), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::Open, kData + 0x300, MODE_OLDFILE), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_IN_USE);
    CHECK_EQ(r.call(dos_lvo::ChangeMode, CHANGE_FH, fh, SHARED_LOCK), DOSTRUE);
    const u32 fh3 = r.call(dos_lvo::Open, kData + 0x300, MODE_OLDFILE);
    CHECK(fh3 != 0);
    r.call(dos_lvo::Close, fh3);
    r.call(dos_lvo::Close, fh);

    // Bad objects, types and modes.
    CHECK_EQ(r.call(dos_lvo::ChangeMode, CHANGE_LOCK, 0x777, EXCLUSIVE_LOCK), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_INVALID_LOCK);
    CHECK_EQ(r.call(dos_lvo::ChangeMode, CHANGE_FH, 0x777, EXCLUSIVE_LOCK), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_INVALID_LOCK);
    const u32 input = r.call(dos_lvo::Input);
    CHECK_EQ(r.call(dos_lvo::ChangeMode, CHANGE_FH, input, EXCLUSIVE_LOCK), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_ACTION_NOT_KNOWN);
    CHECK_EQ(r.call(dos_lvo::ChangeMode, 7, ram, EXCLUSIVE_LOCK), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_ACTION_NOT_KNOWN);
    CHECK_EQ(r.call(dos_lvo::ChangeMode, CHANGE_LOCK, ram, 123), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_BAD_NUMBER);

    r.call(dos_lvo::UnLock, ram_after);
    r.call(dos_lvo::UnLock, ram);
    r.call(dos_lvo::UnLock, work_again);
    r.call(dos_lvo::UnLock, other_unit);
    r.call(dos_lvo::UnLock, same_unit);
    r.call(dos_lvo::UnLock, work);
}

void fgets_fgetc_ungetc_on_a_file() {
    Rig r({{"S/Lines", text("ab\ncde\nf")}});
    CHECK_EQ(r.call(dos_lvo::IsInteractive, r.call(dos_lvo::Input)), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::IsInteractive, r.call(dos_lvo::Output)), DOSTRUE);

    r.str(kData, "S:Lines");
    const u32 fh = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK(fh != 0);
    CHECK_EQ(r.call(dos_lvo::IsInteractive, fh), DOSFALSE);
    CHECK_EQ(r.call(dos_lvo::SetVBuf, fh, 0, 0, 256), 0u);

    // UnGetC(-1) fails before any read; after FGetC it pushes the byte back.
    CHECK_EQ(r.call(dos_lvo::UnGetC, fh, 0xFFFFFFFF), DOSFALSE);
    CHECK_EQ(r.call(dos_lvo::FGetC, fh), static_cast<u32>('a'));
    CHECK_EQ(r.call(dos_lvo::UnGetC, fh, 0xFFFFFFFF), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::UnGetC, fh, 'x'), DOSFALSE);
    CHECK_EQ(r.call(dos_lvo::FGetC, fh), static_cast<u32>('a'));
    CHECK_EQ(r.call(dos_lvo::UnGetC, fh, 'Z'), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::FGetC, fh), static_cast<u32>('Z'));

    const u32 buf = kData + 0x100;
    CHECK_EQ(r.call(dos_lvo::FGets, fh, buf, 16), buf);
    CHECK(r.read_str(buf) == "b\n");
    CHECK_EQ(r.call(dos_lvo::FGets, fh, buf, 4), buf);
    CHECK(r.read_str(buf) == "cde");
    CHECK_EQ(r.call(dos_lvo::FGets, fh, buf, 16), buf);
    CHECK(r.read_str(buf) == "\n");
    CHECK_EQ(r.call(dos_lvo::FGets, fh, buf, 16), buf);
    CHECK(r.read_str(buf) == "f");
    CHECK_EQ(r.call(dos_lvo::FGets, fh, buf, 16), 0u);
    CHECK_EQ(r.io_err(), 0u);
    CHECK_EQ(as_signed(r.call(dos_lvo::FGetC, fh)), -1);
    CHECK_EQ(r.io_err(), 0u);

    r.call(dos_lvo::Close, fh);
}

void fread_fwrite_counts() {
    Rig r;
    const std::vector<u8> echo = echo_bytes();
    r.str(kData, "C:Echo");
    const u32 fh = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK(fh != 0);

    const u32 buf = kData + 0x100;
    CHECK_EQ(r.call(dos_lvo::FRead, fh, buf, 10, 5), 5u);
    CHECK(r.bytes(buf, 50) == std::vector<u8>(echo.begin(), echo.begin() + 50));
    // 950 bytes remain: 3 full blocks of 300 bytes, plus 50 trailing bytes.
    CHECK_EQ(r.call(dos_lvo::FRead, fh, buf, 300, 4), 3u);
    CHECK(r.bytes(buf, 950) == std::vector<u8>(echo.begin() + 50, echo.end()));
    CHECK_EQ(r.call(dos_lvo::FRead, fh, buf, 10, 1), 0u);
    CHECK_EQ(r.call(dos_lvo::FWrite, fh, buf, 4, 2), 0u);
    CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);
    r.call(dos_lvo::Close, fh);

    const u32 out = r.call(dos_lvo::Output);
    r.str(kData, "abcdef");
    CHECK_EQ(r.call(dos_lvo::FWrite, out, kData, 2, 3), 3u);
    CHECK(g_console == "abcdef");

    // VFWritef formats BCPL-style from a 32-bit argument array.
    g_console.clear();
    r.str(kData, "%S:%5N:%4X:%C:%6T:%%");
    r.str(kData + 0x100, "hi");
    r.str(kData + 0x120, "tag");
    r.put32(kData + 0x200, kData + 0x100);
    r.put32(kData + 0x204, 0xFFFFFFF9);  // -7
    r.put32(kData + 0x208, 0x2A);
    r.put32(kData + 0x20C, 'Q');
    r.put32(kData + 0x210, kData + 0x120);
    CHECK_EQ(r.call(dos_lvo::VFWritef, out, kData, kData + 0x200), 24u);
    CHECK(g_console == "hi:   -7:002A:Q:tag   :%");
}

void read_item_and_find_arg() {
    Asm a;
    a.open_dos();
    a.move_l(kOut, 1).moveq(64, 2).moveq(0, 3).dos(dos_lvo::ReadItem).store_d0(kOut + 128);
    a.move_l(kOut + 64, 1).moveq(64, 2).moveq(0, 3).dos(dos_lvo::ReadItem).store_d0(kOut + 132);
    a.moveq(0, 0).rts();
    Rig r({{"C/ItemCmd", hunk_file(a.build())}});

    // FindArg with aliases.
    r.str(kTemplate, "N=NAME/K,ALL/S,TO/A");
    r.str(kData, "name");
    CHECK_EQ(r.call(dos_lvo::FindArg, kTemplate, kData), 0u);
    r.str(kData, "n");
    CHECK_EQ(r.call(dos_lvo::FindArg, kTemplate, kData), 0u);
    r.str(kData, "ALL");
    CHECK_EQ(r.call(dos_lvo::FindArg, kTemplate, kData), 1u);
    r.str(kData, "to");
    CHECK_EQ(r.call(dos_lvo::FindArg, kTemplate, kData), 2u);
    r.str(kData, "other");
    CHECK_EQ(as_signed(r.call(dos_lvo::FindArg, kTemplate, kData)), -1);

    // ReadItem from a CSource.
    const std::string line = "key=\"a*\"b*Nc\" ; rest\n";
    const u32 cs = kData + 0x400;
    const u32 sbuf = kData + 0x500;
    const u32 item = kData + 0x600;
    r.str(sbuf, line);
    r.put32(cs + CS_Buffer, sbuf);
    r.put32(cs + CS_Length, static_cast<u32>(line.size()));
    r.put32(cs + CS_CurChr, 0);
    CHECK_EQ(r.call(dos_lvo::ReadItem, item, 64, cs), ITEM_UNQUOTED);
    CHECK(r.read_str(item) == "key");
    CHECK_EQ(r.call(dos_lvo::ReadItem, item, 64, cs), ITEM_EQUAL);
    CHECK_EQ(r.call(dos_lvo::ReadItem, item, 64, cs), ITEM_QUOTED);
    CHECK(r.read_str(item) == "a\"b\nc");
    CHECK_EQ(r.call(dos_lvo::ReadItem, item, 64, cs), ITEM_NOTHING);

    // Unclosed quote and buffer overflow return ITEM_ERROR.
    const std::string bad = "\"unclosed\n";
    r.str(sbuf, bad);
    r.put32(cs + CS_Length, static_cast<u32>(bad.size()));
    r.put32(cs + CS_CurChr, 0);
    CHECK_EQ(r.call(dos_lvo::ReadItem, item, 64, cs), ITEM_ERROR);

    const std::string long_item = "toolong\n";
    r.str(sbuf, long_item);
    r.put32(cs + CS_Length, static_cast<u32>(long_item.size()));
    r.put32(cs + CS_CurChr, 0);
    CHECK_EQ(r.call(dos_lvo::ReadItem, item, 4, cs), ITEM_ERROR);

    // ReadItem from Input() inside a 68000 command.
    u32 result = 1;
    CHECK(g_dos.run_command("C:ItemCmd", "one \"two three\"", result, kBlocks));
    CHECK_EQ(r.get32(kOut + 128), ITEM_UNQUOTED);
    CHECK(r.read_str(kOut) == "one");
    CHECK_EQ(r.get32(kOut + 132), ITEM_QUOTED);
    CHECK(r.read_str(kOut + 64) == "two three");
}

void alloc_dos_object_fib_and_free() {
    Rig r;
    const auto before = r.chunks();
    const u32 avail_before = exec_call(r, exec_lvo::AvailMem, 0, MEMF_PUBLIC);

    const u32 fib = r.call(dos_lvo::AllocDosObject, DOS_FIB, 0);
    CHECK(fib != 0);
    CHECK_EQ(fib & 3u, 0u);
    for (u32 i = 0; i < fib_SIZEOF; i += 4) {
        CHECK_EQ(r.get32(fib + i), 0u);
    }
    CHECK_EQ(r.call(dos_lvo::Examine, 0, fib), DOSTRUE);
    CHECK(read_fib(r, fib).name == "HombreTest");
    r.call(dos_lvo::FreeDosObject, DOS_FIB, fib);
    CHECK_EQ(exec_call(r, exec_lvo::AvailMem, 0, MEMF_PUBLIC), avail_before);
    CHECK(r.chunks() == before);

    for (u32 type : {DOS_FILEHANDLE, DOS_EXALLCONTROL, DOS_STDPKT, DOS_CLI, DOS_RDARGS}) {
        const u32 obj = r.call(dos_lvo::AllocDosObject, type, 0);
        CHECK(obj != 0);
        CHECK_EQ(obj & 3u, 0u);
        r.call(dos_lvo::FreeDosObject, type, obj);
    }
    r.call(dos_lvo::FreeDosObject, DOS_FIB, 0);
    CHECK_EQ(exec_call(r, exec_lvo::AvailMem, 0, MEMF_PUBLIC), avail_before);
    CHECK(r.chunks() == before);
}

void exall_lists_a_directory() {
    Rig r;
    r.str(kData, "C:");
    const u32 dir = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(dir != 0);
    const u32 eac = r.call(dos_lvo::AllocDosObject, DOS_EXALLCONTROL, 0);
    CHECK(eac != 0);

    // Small buffer forces multiple ExAll calls before ERROR_NO_MORE_ENTRIES.
    const u32 buf = kData + 0x200;
    std::vector<std::string> names;
    u32 more = DOSTRUE;
    for (u32 round = 0; round < 20 && more == DOSTRUE; ++round) {
        r.cpu().d[5] = eac;
        more = r.call(dos_lvo::ExAll, dir, buf, 48, ED_NAME, eac);
        if (more == DOSFALSE) {
            CHECK_EQ(r.io_err(), ERROR_NO_MORE_ENTRIES);
        }
        const u32 count = r.get32(eac + eac_Entries);
        u32 got = 0;
        for (u32 cur = buf; cur != 0 && got < count; cur = r.get32(cur + ed_Next)) {
            names.push_back(r.read_str(r.get32(cur + ed_Name)));
            ++got;
        }
        CHECK_EQ(got, count);
    }
    CHECK_EQ(more, DOSFALSE);
    std::sort(names.begin(), names.end());
    CHECK(names == (std::vector<std::string>{"Args", "Echo", "Empty", "Entry", "Exit", "Hello",
                                             "Unknown"}));

    // ED_COMMENT records include type, size, protection, date and comment.
    r.put32(eac + eac_LastKey, 0);
    r.cpu().d[5] = eac;
    CHECK_EQ(r.call(dos_lvo::ExAll, dir, buf, 512, ED_COMMENT, eac), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_NO_MORE_ENTRIES);
    CHECK_EQ(r.get32(eac + eac_Entries), 7u);
    bool saw_echo = false;
    for (u32 cur = buf; cur != 0; cur = r.get32(cur + ed_Next)) {
        if (r.read_str(r.get32(cur + ed_Name)) == "Echo") {
            CHECK_EQ(as_signed(r.get32(cur + ed_Type)), -3);
            CHECK_EQ(r.get32(cur + ed_Size), 1000u);
            CHECK(r.read_str(r.get32(cur + ed_Comment)).empty());
            saw_echo = true;
        }
    }
    CHECK(saw_echo);

    r.cpu().d[5] = eac;
    r.call(dos_lvo::ExAllEnd, dir, buf, 512, ED_COMMENT, eac);
    r.call(dos_lvo::FreeDosObject, DOS_EXALLCONTROL, eac);
    r.call(dos_lvo::UnLock, dir);
}

void cli_queries() {
    Asm a;
    a.open_dos();
    a.move_l(kOut, 1).moveq(64, 2).dos(dos_lvo::GetProgramName).store_d0(kOut + 64);
    a.dos(dos_lvo::GetArgStr).store_d0(kOut + 68);
    a.dos(dos_lvo::GetProgramDir).store_d0(kOut + 72);
    a.moveq(0, 0).rts();
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/CliInfo", hunk_file(a.build())});
    files.push_back({"C/ProgDir", progdir_command()});
    files.push_back({"C/Sub/Note", text("note")});
    Rig r(files);

    CHECK_EQ(r.call(dos_lvo::MaxCli), 1u);
    CHECK_EQ(r.call(dos_lvo::FindCliProc, 1), r.proc());
    CHECK_EQ(r.call(dos_lvo::FindCliProc, 0), 0u);
    CHECK_EQ(r.call(dos_lvo::FindCliProc, 2), 0u);
    r.str(kData, "Resident");
    CHECK_EQ(r.call(dos_lvo::FindSegment, kData, 0, 0), 0u);

    const u32 buf = kData + 0x100;
    CHECK_EQ(r.call(dos_lvo::GetPrompt, buf, 64), DOSTRUE);
    CHECK(r.read_str(buf) == "%N.%S> ");
    r.str(kData, "Hombre> ");
    CHECK_EQ(r.call(dos_lvo::SetPrompt, kData), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::GetPrompt, buf, 64), DOSTRUE);
    CHECK(r.read_str(buf) == "Hombre> ");

    CHECK_EQ(r.call(dos_lvo::GetCurrentDirName, buf, 64), DOSTRUE);
    CHECK(r.read_str(buf) == "HombreTest:");
    r.str(kData, "HombreTest:C");
    CHECK_EQ(r.call(dos_lvo::SetCurrentDirName, kData), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::GetCurrentDirName, buf, 64), DOSTRUE);
    CHECK(r.read_str(buf) == "HombreTest:C");

    r.str(kData, "MyProg");
    CHECK_EQ(r.call(dos_lvo::SetProgramName, kData), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::GetProgramName, buf, 64), DOSTRUE);
    CHECK(r.read_str(buf) == "MyProg");

    r.str(kData, "first args");
    const u32 old_arg = r.call(dos_lvo::SetArgStr, kData);
    CHECK_EQ(r.call(dos_lvo::GetArgStr), kData);
    CHECK_EQ(r.call(dos_lvo::SetArgStr, old_arg), kData);

    // SetProgramDir hands back the lock it replaces.
    const u32 home = r.get32(r.proc() + pr_HomeDir);
    CHECK_EQ(r.call(dos_lvo::SetProgramDir, 0x1234), home);
    CHECK_EQ(r.call(dos_lvo::GetProgramDir), 0x1234u);
    CHECK_EQ(r.call(dos_lvo::SetProgramDir, home), 0x1234u);

    // PROGDIR: names the directory the program's lock is on.
    r.str(kData, "SYS:C");
    const u32 c = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(c != 0);
    CHECK_EQ(r.call(dos_lvo::SetProgramDir, c), home);
    r.str(kData + 0x100, "PROGDIR:");
    const u32 prog = r.call(dos_lvo::Lock, kData + 0x100, SHARED_LOCK);
    CHECK(prog != 0);
    CHECK_EQ(r.call(dos_lvo::SameLock, prog, c), LOCK_SAME);
    r.call(dos_lvo::UnLock, prog);

    // The name works without regard to case and for Open as well.
    r.str(kData + 0x100, "PROGDIR:Echo");
    const u32 fh = r.call(dos_lvo::Open, kData + 0x100, MODE_OLDFILE);
    CHECK(fh != 0);
    CHECK_EQ(r.call(dos_lvo::Read, fh, kData + 0x200, 1000), 1000u);
    CHECK(r.bytes(kData + 0x200, 1000) == echo_bytes());
    r.call(dos_lvo::Close, fh);
    r.str(kData + 0x100, "progdir:");
    const u32 lower = r.call(dos_lvo::Lock, kData + 0x100, SHARED_LOCK);
    CHECK(lower != 0);
    r.call(dos_lvo::UnLock, lower);

    // Without a program directory PROGDIR: names no device.
    CHECK_EQ(r.call(dos_lvo::SetProgramDir, 0), c);
    r.str(kData + 0x100, "PROGDIR:");
    CHECK_EQ(r.call(dos_lvo::Lock, kData + 0x100, SHARED_LOCK), 0u);
    CHECK_EQ(r.io_err(), ERROR_DEVICE_NOT_MOUNTED);
    CHECK_EQ(r.call(dos_lvo::SetProgramDir, home), 0u);
    r.call(dos_lvo::UnLock, c);

    // GetProgramName, GetArgStr and GetProgramDir inside a command; the
    // program's directory lock goes when it ends.
    u32 result = 1;
    const u32 locks_before = r.chunks().size();
    CHECK(g_dos.run_command("C:CliInfo", "alpha beta", result, kBlocks));
    CHECK(r.get32(kOut + 72) != 0);
    CHECK_EQ(r.get32(r.proc() + pr_HomeDir), home);
    CHECK_EQ(r.chunks().size(), locks_before);
    CHECK_EQ(r.get32(kOut + 64), DOSTRUE);
    CHECK(r.read_str(kOut) == "C:CliInfo");
    CHECK(r.read_str(r.get32(kOut + 68)) == "alpha beta\n");

    // A command's PROGDIR: is the directory it was loaded from.
    CHECK(g_dos.run_command("C:ProgDir", "", result, kBlocks));
    CHECK_EQ(result, 0u);
    CHECK(r.get32(kOut + 4) != 0);
    CHECK(r.get32(kOut + 8) != 0);
    CHECK_EQ(r.get32(kOut), LOCK_SAME);

    // One named from the parent of the current directory has that parent
    // for its PROGDIR:, not the current directory.
    r.str(kData, "SYS:C/Sub");
    const u32 sub = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(sub != 0);
    const u32 old_dir = r.call(dos_lvo::CurrentDir, sub);
    r.put32(kOut, 0);
    CHECK(g_dos.run_command("/ProgDir", "", result, kBlocks));
    CHECK_EQ(result, 0u);
    CHECK_EQ(r.get32(kOut), LOCK_SAME);
    r.call(dos_lvo::CurrentDir, old_dir);
    r.call(dos_lvo::UnLock, sub);

    // CheckSignal uses exec's task signal state.
    exec_call(r, exec_lvo::Signal, SIGBREAKF_CTRL_C | (1u << 13), 0, r.proc());
    CHECK_EQ(r.call(dos_lvo::CheckSignal, SIGBREAKF_CTRL_C), SIGBREAKF_CTRL_C);
    CHECK_EQ(r.call(dos_lvo::CheckSignal, SIGBREAKF_CTRL_C), 0u);
    CHECK_EQ(r.call(dos_lvo::CheckSignal, 1u << 13), 1u << 13);

    // ErrorReport prints the fault text to the console and returns DOSTRUE.
    g_console.clear();
    CHECK_EQ(r.call(dos_lvo::ErrorReport, ERROR_DISK_WRITE_PROTECTED, 0, 0, 0), DOSTRUE);
    CHECK(g_console == "volume is read-only\n");
}

void find_var_and_delete_var() {
    Rig r;
    const auto before = r.chunks();
    CHECK_EQ(set_var(r, "Shell", "Hombre"), DOSTRUE);
    CHECK_EQ(set_var(r, "Shell", "Alias", LV_ALIAS), DOSTRUE);

    r.str(kData, "shell");
    const u32 var_node = r.call(dos_lvo::FindVar, kData, LV_VAR);
    CHECK(var_node != 0);
    CHECK(r.read_str(r.get32(var_node + LN_NAME)) == "Shell");
    CHECK_EQ(r.get32(var_node + lv_Len), 6u);

    const u32 alias_node = r.call(dos_lvo::FindVar, kData, LV_ALIAS);
    CHECK(alias_node != 0);
    CHECK(alias_node != var_node);

    CHECK_EQ(r.call(dos_lvo::DeleteVar, kData, LV_VAR), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::FindVar, kData, LV_VAR), 0u);
    CHECK_EQ(r.call(dos_lvo::DeleteVar, kData, LV_VAR), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_NOT_FOUND);
    CHECK_EQ(r.call(dos_lvo::DeleteVar, kData, LV_ALIAS), DOSTRUE);
    CHECK(r.chunks() == before);
}

// --- patterns, anchors and dates -----------------------------------------

void clear_anchor(Rig& r, u32 anchor, u16 buf_len, u32 break_bits = 0) {
    for (u32 i = 0; i < ap_Buf + buf_len; ++i) {
        r.put8(anchor + i, 0);
    }
    r.put32(anchor + ap_BreakBits, break_bits);
    r.put16(anchor + ap_Strlen, buf_len);
}

void parse_and_match_pattern_lvos() {
    Rig r;
    const u32 pat = kData;
    const u32 tok = kData + 0x200;
    const u32 str = kData + 0x500;

    // Case-sensitive wild pattern.
    r.str(pat, "#?.info");
    CHECK_EQ(r.call(dos_lvo::ParsePattern, pat, tok, 64), 1u);
    r.str(str, "Disk.info");
    CHECK_EQ(r.call(dos_lvo::MatchPattern, tok, str), DOSTRUE);
    r.str(str, "Disk.INFO");
    CHECK_EQ(r.call(dos_lvo::MatchPattern, tok, str), DOSFALSE);

    // Case-sensitive plain pattern returns 0.
    r.str(pat, "Readme");
    CHECK_EQ(r.call(dos_lvo::ParsePattern, pat, tok, 64), 0u);
    r.str(str, "Readme");
    CHECK_EQ(r.call(dos_lvo::MatchPattern, tok, str), DOSTRUE);
    r.str(str, "readme");
    CHECK_EQ(r.call(dos_lvo::MatchPattern, tok, str), DOSFALSE);

    // Case-insensitive variants.
    r.str(pat, "#?.info");
    CHECK_EQ(r.call(dos_lvo::ParsePatternNoCase, pat, tok, 64), 1u);
    r.str(str, "Disk.INFO");
    CHECK_EQ(r.call(dos_lvo::MatchPatternNoCase, tok, str), DOSTRUE);
    r.str(str, "disk.info");
    CHECK_EQ(r.call(dos_lvo::MatchPatternNoCase, tok, str), DOSTRUE);
    r.str(str, "Disk.inf");
    CHECK_EQ(r.call(dos_lvo::MatchPatternNoCase, tok, str), DOSFALSE);

    r.str(pat, "(a|b)?[0-9]");
    CHECK_EQ(r.call(dos_lvo::ParsePatternNoCase, pat, tok, 64), 1u);
    r.str(str, "Bx7");
    CHECK_EQ(r.call(dos_lvo::MatchPatternNoCase, tok, str), DOSTRUE);
    r.str(str, "Cx7");
    CHECK_EQ(r.call(dos_lvo::MatchPatternNoCase, tok, str), DOSFALSE);

    // Buffer too small -> -1 with ERROR_LINE_TOO_LONG.
    r.str(pat, "#?.info");
    CHECK_EQ(as_signed(r.call(dos_lvo::ParsePattern, pat, tok, 4)), -1);
    CHECK_EQ(r.io_err(), ERROR_LINE_TOO_LONG);
    CHECK_EQ(as_signed(r.call(dos_lvo::ParsePatternNoCase, pat, tok, 0)), -1);
    CHECK_EQ(r.io_err(), ERROR_LINE_TOO_LONG);

    // Syntax error -> -1 with ERROR_BAD_TEMPLATE.
    r.str(pat, "(unclosed");
    CHECK_EQ(as_signed(r.call(dos_lvo::ParsePattern, pat, tok, 64)), -1);
    CHECK_EQ(r.io_err(), ERROR_BAD_TEMPLATE);

    // Bad pointer faults.
    r.cpu().d[1] = kTestGuestBytes;
    r.cpu().d[2] = tok;
    r.cpu().d[3] = 64;
    CHECK_EQ(r.dos(dos_lvo::ParsePattern), ExitReason::BusError);
}

void match_first_lists_wild_entries() {
    Rig r;
    const u32 pat = kData;
    const u32 anchor = kData + 0x200;

    // Wild pattern over C: with ap_Strlen set.
    clear_anchor(r, anchor, 64);
    r.str(pat, "C:E#?");
    CHECK_EQ(r.call(dos_lvo::MatchFirst, pat, anchor), 0u);
    CHECK((r.get8(anchor + ap_Flags) & APF_ITSWILD) != 0);

    std::vector<std::string> fib_names;
    std::vector<std::string> buf_paths;
    fib_names.push_back(read_fib(r, anchor + ap_Info).name);
    buf_paths.push_back(r.read_str(anchor + ap_Buf));
    for (u32 i = 0; i < 20; ++i) {
        const u32 rc = r.call(dos_lvo::MatchNext, anchor);
        if (rc != 0) {
            CHECK_EQ(rc, ERROR_NO_MORE_ENTRIES);
            break;
        }
        fib_names.push_back(read_fib(r, anchor + ap_Info).name);
        buf_paths.push_back(r.read_str(anchor + ap_Buf));
    }
    r.call(dos_lvo::MatchEnd, anchor);
    std::sort(fib_names.begin(), fib_names.end());
    std::sort(buf_paths.begin(), buf_paths.end());
    CHECK(fib_names == (std::vector<std::string>{"Echo", "Empty", "Entry", "Exit"}));
    CHECK(buf_paths == (std::vector<std::string>{"C:Echo", "C:Empty", "C:Entry", "C:Exit"}));

    // Subdirectory prefix and case-insensitive extension match.
    clear_anchor(r, anchor, 64);
    r.str(pat, "libs:#?.LIBRARY");
    CHECK_EQ(r.call(dos_lvo::MatchFirst, pat, anchor), 0u);
    CHECK(read_fib(r, anchor + ap_Info).name == "x.library");
    CHECK(r.read_str(anchor + ap_Buf) == "libs:x.library");
    CHECK_EQ(r.call(dos_lvo::MatchNext, anchor), ERROR_NO_MORE_ENTRIES);
    r.call(dos_lvo::MatchEnd, anchor);

    // Relative wild pattern after CurrentDir.
    r.str(pat, "Devs/Sub");
    const u32 sub = r.call(dos_lvo::Lock, pat, SHARED_LOCK);
    CHECK(sub != 0);
    const u32 old_dir = r.call(dos_lvo::CurrentDir, sub);
    clear_anchor(r, anchor, 64);
    r.str(pat, "#?");
    CHECK_EQ(r.call(dos_lvo::MatchFirst, pat, anchor), 0u);
    CHECK(read_fib(r, anchor + ap_Info).name == "Deep");
    CHECK(r.read_str(anchor + ap_Buf) == "Deep");
    CHECK_EQ(r.call(dos_lvo::MatchNext, anchor), ERROR_NO_MORE_ENTRIES);
    r.call(dos_lvo::MatchEnd, anchor);
    r.call(dos_lvo::CurrentDir, old_dir);
    r.call(dos_lvo::UnLock, sub);

    // ap_Strlen == 0 leaves ap_Buf untouched.
    clear_anchor(r, anchor, 0);
    r.put8(anchor + ap_Buf, 0xEE);
    r.str(pat, "S:#?");
    CHECK_EQ(r.call(dos_lvo::MatchFirst, pat, anchor), 0u);
    CHECK(read_fib(r, anchor + ap_Info).name == "Startup-Sequence");
    CHECK_EQ(r.get8(anchor + ap_Buf), 0xEEu);
    r.call(dos_lvo::MatchEnd, anchor);

    // ap_Strlen too small fails with ERROR_BUFFER_OVERFLOW.
    clear_anchor(r, anchor, 4);
    r.str(pat, "S:#?");
    CHECK_EQ(r.call(dos_lvo::MatchFirst, pat, anchor), ERROR_BUFFER_OVERFLOW);

    // Bad directory prefix fails with ERROR_DIR_NOT_FOUND.
    clear_anchor(r, anchor, 64);
    r.str(pat, "NoSuchDir/#?");
    CHECK_EQ(r.call(dos_lvo::MatchFirst, pat, anchor), ERROR_DIR_NOT_FOUND);

    // ap_BreakBits returns ERROR_BREAK and clears pending matching signals.
    exec_call(r, exec_lvo::Signal, SIGBREAKF_CTRL_C | (1u << 13), 0, r.proc());
    clear_anchor(r, anchor, 64, SIGBREAKF_CTRL_C);
    r.str(pat, "C:#?");
    CHECK_EQ(r.call(dos_lvo::MatchFirst, pat, anchor), ERROR_BREAK);
    CHECK_EQ(r.get32(anchor + ap_FoundBreak), SIGBREAKF_CTRL_C);
    CHECK_EQ(r.call(dos_lvo::CheckSignal, SIGBREAKF_CTRL_C), 0u);
    CHECK_EQ(r.call(dos_lvo::CheckSignal, 1u << 13), 1u << 13);
}

void match_first_plain_name() {
    Rig r;
    const u32 pat = kData;
    const u32 anchor = kData + 0x200;

    clear_anchor(r, anchor, 64);
    r.str(pat, "S:Startup-Sequence");
    CHECK_EQ(r.call(dos_lvo::MatchFirst, pat, anchor), 0u);
    CHECK_EQ(r.get8(anchor + ap_Flags) & APF_ITSWILD, 0u);
    const Fib f = read_fib(r, anchor + ap_Info);
    CHECK(f.name == "Startup-Sequence");
    CHECK_EQ(f.size, 11u);
    CHECK(r.read_str(anchor + ap_Buf) == "S:Startup-Sequence");
    CHECK_EQ(r.call(dos_lvo::MatchNext, anchor), ERROR_NO_MORE_ENTRIES);
    r.call(dos_lvo::MatchEnd, anchor);

    // Missing plain object returns ERROR_OBJECT_NOT_FOUND.
    clear_anchor(r, anchor, 64);
    r.str(pat, "C:Missing");
    CHECK_EQ(r.call(dos_lvo::MatchFirst, pat, anchor), ERROR_OBJECT_NOT_FOUND);
    r.call(dos_lvo::MatchEnd, anchor);
}

void match_end_releases_anchor() {
    Rig r;
    const u32 pat = kData;
    r.str(pat, "C:#?");

    // 9 MatchFirst/MatchEnd pairs in a row (with distinct addresses) all work.
    for (u32 i = 0; i < 9; ++i) {
        const u32 anchor = kData + 0x200 + i * 0x200;
        clear_anchor(r, anchor, 32);
        CHECK_EQ(r.call(dos_lvo::MatchFirst, pat, anchor), 0u);
        r.call(dos_lvo::MatchEnd, anchor);
    }

    // Each active anchor holds a user lock, and the lock table grows with
    // them. The anchors sit at the top of guest memory, away from exec's
    // allocations.
    constexpr u32 kAnchorBase = kTestGuestBytes - 0x1000;
    constexpr u32 kAnchorStride = 0x400;
    constexpr u32 kAnchors = Dos::kBlockLocks + 40;
    for (u32 i = 0; i < kAnchors; ++i) {
        const u32 anchor = kAnchorBase - i * kAnchorStride;
        clear_anchor(r, anchor, 32);
        CHECK_EQ(r.call(dos_lvo::MatchFirst, pat, anchor), 0u);
    }

    // Reusing an active anchor resets its slot.
    CHECK_EQ(r.call(dos_lvo::MatchFirst, pat, kAnchorBase), 0u);
    for (u32 i = 0; i < kAnchors; ++i) {
        r.call(dos_lvo::MatchEnd, kAnchorBase - i * kAnchorStride);
    }
}

void match_dodir_enters_directory() {
    Rig r;
    const u32 pat = kData;
    const u32 anchor = kData + 0x200;

    clear_anchor(r, anchor, 64);
    r.str(pat, "C");
    CHECK_EQ(r.call(dos_lvo::MatchFirst, pat, anchor), 0u);
    CHECK_EQ(r.get8(anchor + ap_Flags) & APF_ITSWILD, 0u);
    const Fib c_fib = read_fib(r, anchor + ap_Info);
    CHECK(c_fib.name == "C");
    CHECK(c_fib.type > 0);
    const u32 base_chain = r.get32(anchor + ap_Base);
    CHECK(base_chain != 0);
    CHECK_EQ(r.get32(anchor + ap_Current), base_chain);

    // Ask MatchNext to enter C.
    r.put8(anchor + ap_Flags, r.get8(anchor + ap_Flags) | APF_DODIR);
    std::vector<std::string> entries;
    bool saw_diddir = false;
    for (u32 i = 0; i < 20; ++i) {
        const u32 rc = r.call(dos_lvo::MatchNext, anchor);
        if (rc != 0) {
            CHECK_EQ(rc, ERROR_NO_MORE_ENTRIES);
            break;
        }
        const u32 flags = r.get8(anchor + ap_Flags);
        CHECK_EQ(flags & APF_DODIR, 0u);
        if ((flags & APF_DIDDIR) != 0) {
            CHECK(!saw_diddir);
            saw_diddir = true;
            CHECK(read_fib(r, anchor + ap_Info).name == "C");
            CHECK_EQ(r.get32(anchor + ap_Current), base_chain);
            r.put8(anchor + ap_Flags, flags & ~APF_DIDDIR);
            continue;
        }
        if (entries.empty()) {
            CHECK((flags & APF_DirChanged) != 0);
            const u32 cur_chain = r.get32(anchor + ap_Current);
            CHECK(cur_chain != base_chain);
            CHECK_EQ(r.get32(cur_chain + an_Parent), base_chain);
            CHECK_EQ(r.get32(base_chain + an_Child), cur_chain);
        } else {
            CHECK_EQ(flags & APF_DirChanged, 0u);
        }
        entries.push_back(read_fib(r, anchor + ap_Info).name);
    }
    CHECK(saw_diddir);
    std::sort(entries.begin(), entries.end());
    CHECK(entries ==
          (std::vector<std::string>{"Args", "Echo", "Empty", "Entry", "Exit", "Hello", "Unknown"}));
    r.call(dos_lvo::MatchEnd, anchor);
    CHECK_EQ(r.get32(anchor + ap_Base), 0u);
    CHECK_EQ(r.get32(anchor + ap_Current), 0u);

    // Wild pattern entering a subdirectory keeps the wild pattern at depth 1.
    clear_anchor(r, anchor, 64);
    r.str(pat, "Devs/#?");
    CHECK_EQ(r.call(dos_lvo::MatchFirst, pat, anchor), 0u);
    CHECK(read_fib(r, anchor + ap_Info).name == "Sub");
    r.put8(anchor + ap_Flags, r.get8(anchor + ap_Flags) | APF_DODIR);
    CHECK_EQ(r.call(dos_lvo::MatchNext, anchor), 0u);
    CHECK((r.get8(anchor + ap_Flags) & APF_DirChanged) != 0);
    CHECK(read_fib(r, anchor + ap_Info).name == "Deep");
    CHECK_EQ(r.call(dos_lvo::MatchNext, anchor), 0u);
    CHECK((r.get8(anchor + ap_Flags) & APF_DIDDIR) != 0);
    CHECK(read_fib(r, anchor + ap_Info).name == "Sub");
    r.put8(anchor + ap_Flags, r.get8(anchor + ap_Flags) & ~APF_DIDDIR);
    CHECK_EQ(r.call(dos_lvo::MatchNext, anchor), ERROR_NO_MORE_ENTRIES);
    r.call(dos_lvo::MatchEnd, anchor);
}

void match_wild_sets_achain_lock() {
    Rig r;
    const u32 pat = kData;
    const u32 anchor = kData + 0x200;
    const u32 name_buf = kData + 0x500;
    const u32 read_buf = kData + 0x600;

    clear_anchor(r, anchor, 64);
    r.str(pat, "S:#?");
    CHECK_EQ(r.call(dos_lvo::MatchFirst, pat, anchor), 0u);
    const u32 cur = r.get32(anchor + ap_Current);
    CHECK(cur != 0);
    CHECK_EQ(cur, r.get32(anchor + ap_Base));
    const u32 dir_lock = r.get32(cur + an_Lock);
    CHECK(dir_lock != 0);
    CHECK_EQ(r.call(dos_lvo::NameFromLock, dir_lock, name_buf, 64), DOSTRUE);
    CHECK(r.read_str(name_buf) == "HombreTest:S");
    CHECK(read_fib(r, cur + an_Info).name == "S");

    // CurrentDir to an_Lock + Open(fib_FileName) opens the matched file.
    const u32 old_dir = r.call(dos_lvo::CurrentDir, dir_lock);
    const u32 fh = r.call(dos_lvo::Open, anchor + ap_Info + fib_FileName, MODE_OLDFILE);
    CHECK(fh != 0);
    CHECK_EQ(r.call(dos_lvo::Read, fh, read_buf, 11), 11u);
    CHECK(r.read_str(read_buf) == "echo hello\n");
    r.call(dos_lvo::Close, fh);
    r.call(dos_lvo::CurrentDir, old_dir);
    r.call(dos_lvo::MatchEnd, anchor);
}

void match_buf_has_full_path_after_dodir() {
    Rig r;
    const u32 pat = kData;
    const u32 anchor = kData + 0x200;

    clear_anchor(r, anchor, 64);
    r.str(pat, "C");
    CHECK_EQ(r.call(dos_lvo::MatchFirst, pat, anchor), 0u);
    CHECK(r.read_str(anchor + ap_Buf) == "C");

    r.put8(anchor + ap_Flags, r.get8(anchor + ap_Flags) | APF_DODIR);
    std::vector<std::string> paths;
    for (u32 i = 0; i < 20; ++i) {
        const u32 rc = r.call(dos_lvo::MatchNext, anchor);
        if (rc != 0) {
            CHECK_EQ(rc, ERROR_NO_MORE_ENTRIES);
            break;
        }
        const u32 flags = r.get8(anchor + ap_Flags);
        if ((flags & APF_DIDDIR) != 0) {
            CHECK(r.read_str(anchor + ap_Buf) == "C");
            r.put8(anchor + ap_Flags, flags & ~APF_DIDDIR);
            continue;
        }
        paths.push_back(r.read_str(anchor + ap_Buf));
    }
    std::sort(paths.begin(), paths.end());
    CHECK(paths == (std::vector<std::string>{"C/Args", "C/Echo", "C/Empty", "C/Entry", "C/Exit",
                                            "C/Hello", "C/Unknown"}));
    r.call(dos_lvo::MatchEnd, anchor);
}

void match_end_frees_everything() {
    Rig r;
    const u32 pat = kData;
    const u32 anchor = kData + 0x200;
    const auto chunks_before = r.chunks();
    const u32 avail_before = exec_call(r, exec_lvo::AvailMem, 0, MEMF_PUBLIC);

    // Complete walk with APF_DODIR.
    clear_anchor(r, anchor, 64);
    r.str(pat, "C");
    CHECK_EQ(r.call(dos_lvo::MatchFirst, pat, anchor), 0u);
    r.put8(anchor + ap_Flags, r.get8(anchor + ap_Flags) | APF_DODIR);
    for (u32 i = 0; i < 20; ++i) {
        const u32 rc = r.call(dos_lvo::MatchNext, anchor);
        if (rc != 0) {
            CHECK_EQ(rc, ERROR_NO_MORE_ENTRIES);
            break;
        }
        const u32 flags = r.get8(anchor + ap_Flags);
        if ((flags & APF_DIDDIR) != 0) {
            r.put8(anchor + ap_Flags, flags & ~APF_DIDDIR);
        }
    }
    r.call(dos_lvo::MatchEnd, anchor);
    CHECK_EQ(exec_call(r, exec_lvo::AvailMem, 0, MEMF_PUBLIC), avail_before);
    CHECK(r.chunks() == chunks_before);

    // Aborted walk inside a subdirectory still frees all AChains and locks.
    clear_anchor(r, anchor, 64);
    r.str(pat, "C");
    CHECK_EQ(r.call(dos_lvo::MatchFirst, pat, anchor), 0u);
    r.put8(anchor + ap_Flags, r.get8(anchor + ap_Flags) | APF_DODIR);
    CHECK_EQ(r.call(dos_lvo::MatchNext, anchor), 0u);
    CHECK(r.get32(anchor + ap_Current) != r.get32(anchor + ap_Base));
    r.call(dos_lvo::MatchEnd, anchor);
    CHECK_EQ(r.get32(anchor + ap_Base), 0u);
    CHECK_EQ(r.get32(anchor + ap_Current), 0u);
    CHECK_EQ(exec_call(r, exec_lvo::AvailMem, 0, MEMF_PUBLIC), avail_before);
    CHECK(r.chunks() == chunks_before);

    // Garbage ap_Base on an anchor not in the host table is ignored safely.
    clear_anchor(r, anchor, 64);
    r.put32(anchor + ap_Base, 0xDEAD0001u);
    r.str(pat, "C:Missing");
    CHECK_EQ(r.call(dos_lvo::MatchFirst, pat, anchor), ERROR_OBJECT_NOT_FOUND);
    CHECK_EQ(r.get32(anchor + ap_Base), 0u);
    CHECK_EQ(exec_call(r, exec_lvo::AvailMem, 0, MEMF_PUBLIC), avail_before);
    CHECK(r.chunks() == chunks_before);
}

void put_bstr_at(Rig& r, u32 at, const std::string& s) {
    r.put8(at, static_cast<u8>(s.size()));
    for (usize i = 0; i < s.size(); ++i) {
        r.put8(at + 1 + static_cast<u32>(i), static_cast<u8>(s[i]));
    }
    r.put8(at + 1 + static_cast<u32>(s.size()), 0);
}

void dopkt_disk_info_and_unknown_action() {
    Rig r;
    const u32 port = r.call(dos_lvo::GetFileSysTask);
    CHECK(port != 0);

    const u32 id = kData + 0x100;
    const u32 id2 = kData + 0x200;
    CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_DISK_INFO, id >> 2), DOSTRUE);
    CHECK_EQ(r.io_err(), 0u);
    CHECK_EQ(r.call(dos_lvo::Info, 0, id2), DOSTRUE);
    for (u32 off = 0; off < id_SIZEOF; off += 4) {
        CHECK_EQ(r.get32(id + off), r.get32(id2 + off));
    }

    CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_IS_FILESYSTEM), DOSTRUE);
    CHECK_EQ(r.io_err(), 0u);
    const u32 root = r.get32(r.base() + dl_Root);
    const u32 vol_bptr = r.get32((r.get32(root + rn_Info) << 2) + di_DevInfo);
    CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_CURRENT_VOLUME), vol_bptr);
    CHECK_EQ(r.io_err(), 0u);

    // Locate, Info, CopyDir, SameLock, Parent, Examine, ExamineNext, FreeLock.
    const u32 bstr1 = kData + 0x300;
    const u32 bstr2 = kData + 0x340;
    const u32 fib = kData + 0x400;
    put_bstr_at(r, bstr1, "Devs");
    put_bstr_at(r, bstr2, "Sub");
    const u32 devs = r.call(dos_lvo::DoPkt, port, ACTION_LOCATE_OBJECT, 0, bstr1 >> 2, SHARED_LOCK);
    CHECK(devs != 0);
    const u32 sub =
        r.call(dos_lvo::DoPkt, port, ACTION_LOCATE_OBJECT, devs, bstr2 >> 2, SHARED_LOCK);
    CHECK(sub != 0);

    CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_INFO, devs, id >> 2), DOSTRUE);
    CHECK_EQ(r.get32(id + id_DiskState), ID_WRITE_PROTECTED);

    const u32 dup = r.call(dos_lvo::DoPkt, port, ACTION_COPY_DIR, devs);
    CHECK(dup != 0);
    CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_SAME_LOCK, devs, dup), LOCK_SAME);
    CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_SAME_LOCK, devs, sub), LOCK_SAME_VOLUME);

    const u32 parent = r.call(dos_lvo::DoPkt, port, ACTION_PARENT, sub);
    CHECK(parent != 0);
    CHECK_EQ(r.call(dos_lvo::SameLock, parent, devs), LOCK_SAME);

    // The packets answer with BCPL strings, as a filesystem does.
    CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_EXAMINE_OBJECT, sub, fib >> 2), DOSTRUE);
    CHECK_EQ(r.get8(fib + fib_FileName), 3u);
    CHECK(r.read_str(fib + fib_FileName + 1).substr(0, 3) == "Sub");
    CHECK_EQ(r.get8(fib + fib_Comment), 0u);
    CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_EXAMINE_NEXT, sub, fib >> 2), DOSTRUE);
    CHECK_EQ(r.get8(fib + fib_FileName), 4u);
    CHECK(r.read_str(fib + fib_FileName + 1).substr(0, 4) == "Deep");
    CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_EXAMINE_NEXT, sub, fib >> 2), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_NO_MORE_ENTRIES);

    // SendPkt does the action and replies the packet to the reply port,
    // where WaitPkt finds it.
    const u32 sp = kData + 0x700;
    const u32 packet = sp + MN_SIZE;
    for (u32 i = 0; i < sp_SIZEOF; ++i) {
        r.put8(sp + i, 0);
    }
    r.put32(sp + LN_NAME, packet);
    r.put32(packet + dp_Link, sp);
    r.put32(packet + dp_Type, ACTION_IS_FILESYSTEM);
    const u32 reply = r.proc() + pr_MsgPort;
    r.call(dos_lvo::SendPkt, packet, port, reply);
    CHECK_EQ(r.get32(packet + dp_Res1), DOSTRUE);
    CHECK_EQ(r.get32(packet + dp_Port), reply);
    // AbortPkt has nothing to abort: the reply is still there, unchanged.
    r.call(dos_lvo::AbortPkt, port, packet);
    CHECK_EQ(r.get32(packet + dp_Res1), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::WaitPkt), packet);

    // A packet put straight to the file system port with PutMsg is done
    // the same way and comes back to the message's reply port.
    r.put32(packet + dp_Res1, 0);
    r.put32(packet + dp_Type, ACTION_IS_FILESYSTEM);
    r.put32(sp + mn_ReplyPort, reply);
    r.cpu().a[0] = port;
    exec_call(r, exec_lvo::PutMsg, 0, 0, sp);
    CHECK_EQ(r.get32(packet + dp_Res1), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::WaitPkt), packet);

    // The reply port is the packet's dp_Port, as a handler takes it: a
    // sender may leave the message's own reply port empty.
    r.put32(packet + dp_Res1, 0);
    r.put32(packet + dp_Port, reply);
    r.put32(sp + mn_ReplyPort, 0);
    r.cpu().a[0] = port;
    exec_call(r, exec_lvo::PutMsg, 0, 0, sp);
    CHECK_EQ(r.get32(packet + dp_Res1), DOSTRUE);
    CHECK_EQ(r.get32(sp + mn_ReplyPort), reply);
    CHECK_EQ(r.call(dos_lvo::WaitPkt), packet);

    CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_FREE_LOCK, parent), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_FREE_LOCK, dup), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_FREE_LOCK, sub), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_FREE_LOCK, devs), DOSTRUE);

    // Unknown action fails with ERROR_ACTION_NOT_KNOWN and logs once.
    g_lines.clear();
    CHECK_EQ(r.call(dos_lvo::DoPkt, port, 999), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_ACTION_NOT_KNOWN);
    CHECK_EQ(r.call(dos_lvo::DoPkt, port, 999), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_ACTION_NOT_KNOWN);
    u32 count = 0;
    for (const std::string& line : g_lines) {
        if (line == "dos: DoPkt action 999 not handled") {
            ++count;
        }
    }
    CHECK_EQ(count, 1u);

    // Another port fails with ERROR_ACTION_NOT_KNOWN.
    CHECK_EQ(r.call(dos_lvo::DoPkt, kData + 0x10, ACTION_DISK_INFO, id >> 2), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_ACTION_NOT_KNOWN);
}

void dopkt_reads_and_writes_on_a_file_handle() {
    DiskPartition disk;
    Rig r(with_partitions(nullptr, {&disk}));
    const u32 buf = kData + 0x200;
    const u32 out = kData + 0x300;

    // A Read or Write packet carries the handle's slot in dp_Arg1, its
    // buffer in dp_Arg2 and the length in dp_Arg3. The handle's fh_Type is
    // the port of the file's volume, RAM: and the partition alike.
    struct File {
        const char* path;
        const char* data;
    };
    const File files[] = {{"RAM:PktFile", "0123456789"}, {"DH0:PktFile", "abcdefghij"}};
    u32 handles[2] = {};
    for (u32 i = 0; i < 2; ++i) {
        r.str(kData, files[i].path);
        handles[i] = r.call(dos_lvo::Open, kData, MODE_NEWFILE);
        CHECK(handles[i] != 0);
        const u32 at = handle_at(handles[i]);
        const u32 port = r.get32(at + fh_Type);
        const u32 slot = r.get32(at + fh_Args);
        r.str(buf, files[i].data);
        CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_WRITE, slot, buf, 10), 10u);
        CHECK_EQ(r.call(dos_lvo::Seek, handles[i], 0, OFFSET_BEGINNING), 10u);
        CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_READ, slot, out, 100), 10u);
        CHECK(r.bytes(out, 10) == text(files[i].data));
        // At the end of the file a Read packet reads nothing.
        CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_READ, slot, out, 100), 0u);
    }

    // A slot that is no open file on the packet's volume is a bad handle.
    for (u32 i = 0; i < 2; ++i) {
        const u32 port = r.get32(handle_at(handles[i]) + fh_Type);
        const u32 other = r.get32(handle_at(handles[(i + 1) % 2]) + fh_Args);
        CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_READ, 0xFFFF, out, 10), 0xFFFFFFFF);
        CHECK_EQ(r.io_err(), ERROR_INVALID_LOCK);
        CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_WRITE, other, buf, 10), 0xFFFFFFFF);
        CHECK_EQ(r.io_err(), ERROR_INVALID_LOCK);
    }
    for (u32 fh : handles) {
        CHECK_EQ(r.call(dos_lvo::Close, fh), DOSTRUE);
    }

    // Write and a Write packet go on from the same position; Read from the
    // start sees both.
    r.str(kData, "RAM:PktSeq");
    const u32 seq = r.call(dos_lvo::Open, kData, MODE_NEWFILE);
    CHECK(seq != 0);
    const u32 seq_at = handle_at(seq);
    const u32 seq_port = r.get32(seq_at + fh_Type);
    const u32 seq_slot = r.get32(seq_at + fh_Args);
    r.str(buf, "abcd");
    CHECK_EQ(r.call(dos_lvo::Write, seq, buf, 4), 4u);
    r.str(buf + 4, "efgh");
    CHECK_EQ(r.call(dos_lvo::DoPkt, seq_port, ACTION_WRITE, seq_slot, buf + 4, 4), 4u);
    CHECK_EQ(r.call(dos_lvo::Seek, seq, 0, OFFSET_BEGINNING), 8u);
    CHECK_EQ(r.call(dos_lvo::Read, seq, out, 8), 8u);
    CHECK(r.bytes(out, 8) == text("abcdefgh"));

    // SendPkt does the Write at once and its message comes back with the
    // count in Res1.
    const u32 sp = kData + 0x700;
    const u32 packet = sp + MN_SIZE;
    for (u32 i = 0; i < sp_SIZEOF; ++i) {
        r.put8(sp + i, 0);
    }
    r.put32(sp + LN_NAME, packet);
    r.put32(packet + dp_Link, sp);
    r.put32(packet + dp_Type, ACTION_WRITE);
    r.put32(packet + dp_Arg1, seq_slot);
    r.put32(packet + dp_Arg1 + 4, buf + 8);
    r.put32(packet + dp_Arg1 + 8, 4);
    r.str(buf + 8, "ijkl");
    const u32 reply = r.proc() + pr_MsgPort;
    r.call(dos_lvo::SendPkt, packet, seq_port, reply);
    CHECK_EQ(r.get32(packet + dp_Res1), 4u);
    CHECK_EQ(r.get32(packet + dp_Port), reply);
    CHECK_EQ(r.call(dos_lvo::WaitPkt), packet);
    CHECK_EQ(r.call(dos_lvo::Seek, seq, 0, OFFSET_END), 12u);
    CHECK_EQ(r.call(dos_lvo::Seek, seq, 0, OFFSET_BEGINNING), 12u);
    CHECK_EQ(r.call(dos_lvo::Read, seq, out, 16), 12u);
    CHECK(r.bytes(out, 12) == text("abcdefghijkl"));
    CHECK_EQ(r.call(dos_lvo::Close, seq), DOSTRUE);
    CHECK(!logged("dos: DoPkt action 87 not handled"));
}

void write_chars_and_get_file_sys_task() {
    Rig r;
    g_console.clear();
    r.str(kData, "hello world");
    CHECK_EQ(r.call(dos_lvo::WriteChars, kData, 5), 5u);
    CHECK(g_console == "hello");
    CHECK_EQ(r.call(dos_lvo::WriteChars, kData + 6, 5), 5u);
    CHECK(g_console == "helloworld");
    CHECK_EQ(r.call(dos_lvo::WriteChars, kData, 0), 0u);
    CHECK_EQ(r.call(dos_lvo::WriteChars, kData, 0xFFFFFFFFu), 0xFFFFFFFFu);
    CHECK_EQ(r.io_err(), ERROR_BAD_NUMBER);

    const u32 port = r.call(dos_lvo::GetFileSysTask);
    CHECK(port != 0);
    CHECK_EQ(port, r.get32(r.proc() + pr_FileSystemTask));
    const u32 fake_port = kData + 0x100;
    CHECK_EQ(r.call(dos_lvo::SetFileSysTask, fake_port), port);
    CHECK_EQ(r.call(dos_lvo::GetFileSysTask), fake_port);
    CHECK_EQ(r.call(dos_lvo::SetFileSysTask, port), fake_port);
}

void console_task_is_the_process_console_port() {
    Rig r;
    const u32 port = r.call(dos_lvo::GetConsoleTask);
    CHECK_EQ(port, r.get32(r.proc() + pr_ConsoleTask));
    const u32 fake_port = kData + 0x100;
    CHECK_EQ(r.call(dos_lvo::SetConsoleTask, fake_port), port);
    CHECK_EQ(r.get32(r.proc() + pr_ConsoleTask), fake_port);
    CHECK_EQ(r.call(dos_lvo::GetConsoleTask), fake_port);
    CHECK_EQ(r.call(dos_lvo::SetConsoleTask, 0), fake_port);
    CHECK_EQ(r.call(dos_lvo::GetConsoleTask), 0u);
    CHECK_EQ(r.call(dos_lvo::SetConsoleTask, port), 0u);
}

// ReplyPkt sends a packet back to the port in its dp_Port with the
// results set, and leaves the process's own port there, so that replying
// it again sends it here.
void reply_pkt_returns_a_packet_to_its_sender() {
    Rig r;
    const u32 mine = r.proc() + pr_MsgPort;
    const u32 msg = kData + 0x700;
    const u32 packet = msg + MN_SIZE;
    for (u32 i = 0; i < MN_SIZE + dp_SIZEOF; ++i) {
        r.put8(msg + i, 0);
    }
    r.put32(msg + LN_NAME, packet);
    r.put32(packet + dp_Link, msg);
    r.put32(packet + dp_Port, mine);
    r.call(dos_lvo::ReplyPkt, packet, 7, 9);
    CHECK_EQ(r.get32(packet + dp_Res1), 7u);
    CHECK_EQ(r.get32(packet + dp_Res2), 9u);
    CHECK_EQ(r.get32(packet + dp_Port), mine);
    CHECK_EQ(r.get32(msg + mn_ReplyPort), mine);
    // It arrived at the port it came from, here the process's own, and
    // WaitPkt finds it.
    CHECK_EQ(r.call(dos_lvo::WaitPkt), packet);
    CHECK_EQ(r.io_err(), 9u);
    // A packet without a message is left alone.
    r.put32(packet + dp_Link, 0);
    r.put32(packet + dp_Res1, 3);
    r.call(dos_lvo::ReplyPkt, packet, 7, 9);
    CHECK_EQ(r.get32(packet + dp_Res1), 3u);
}

void exall_honours_match_string() {
    Rig r;
    r.str(kData, "C:");
    const u32 dir = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(dir != 0);
    const u32 eac = r.call(dos_lvo::AllocDosObject, DOS_EXALLCONTROL, 0);
    CHECK(eac != 0);

    const u32 pat = kData + 0x100;
    const u32 tok = kData + 0x180;
    const u32 buf = kData + 0x200;
    r.str(pat, "e#?");
    CHECK_EQ(r.call(dos_lvo::ParsePatternNoCase, pat, tok, 64), 1u);
    r.put32(eac + eac_MatchString, tok);

    std::vector<std::string> names;
    u32 more = DOSTRUE;
    for (u32 round = 0; round < 10 && more == DOSTRUE; ++round) {
        r.cpu().d[5] = eac;
        more = r.call(dos_lvo::ExAll, dir, buf, 32, ED_NAME, eac);
        if (more == DOSFALSE) {
            CHECK_EQ(r.io_err(), ERROR_NO_MORE_ENTRIES);
        }
        const u32 count = r.get32(eac + eac_Entries);
        u32 got = 0;
        for (u32 cur = buf; cur != 0 && got < count; cur = r.get32(cur + ed_Next)) {
            names.push_back(r.read_str(r.get32(cur + ed_Name)));
            ++got;
        }
        CHECK_EQ(got, count);
    }
    CHECK_EQ(more, DOSFALSE);
    std::sort(names.begin(), names.end());
    CHECK(names == (std::vector<std::string>{"Echo", "Empty", "Entry", "Exit"}));

    // A pattern matching no entries ends immediately with 0 entries.
    r.str(pat, "zzz#?");
    CHECK_EQ(r.call(dos_lvo::ParsePatternNoCase, pat, tok, 64), 1u);
    r.put32(eac + eac_LastKey, 0);
    r.cpu().d[5] = eac;
    CHECK_EQ(r.call(dos_lvo::ExAll, dir, buf, 256, ED_NAME, eac), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_NO_MORE_ENTRIES);
    CHECK_EQ(r.get32(eac + eac_Entries), 0u);

    r.call(dos_lvo::FreeDosObject, DOS_EXALLCONTROL, eac);
    r.call(dos_lvo::UnLock, dir);
}

u64 fake_clock_2026() {
    const DosStamp s = dos_stamp_from_civil(CivilTime{2026, 11, 18, 17, 30, 45});
    return static_cast<u64>(s.days) * 1440ull * 3000ull +
           static_cast<u64>(s.minutes) * 3000ull + static_cast<u64>(s.ticks);
}

void date_stamp_uses_the_clock() {
    Rig r;
    CHECK_EQ(r.call(dos_lvo::DateStamp, kData), kData);
    CHECK_EQ(r.get32(kData + ds_Days), 0u);
    CHECK_EQ(r.get32(kData + ds_Minute), 0u);
    CHECK_EQ(r.get32(kData + ds_Tick), 0u);

    g_dos.set_clock(fake_clock_2026);
    CHECK_EQ(r.call(dos_lvo::DateStamp, kData), kData);
    CHECK_EQ(r.get32(kData + ds_Days), 17853u);
    CHECK_EQ(r.get32(kData + ds_Minute), 17u * 60u + 30u);
    CHECK_EQ(r.get32(kData + ds_Tick), 45u * 50u);

    g_dos.set_clock(nullptr);
    CHECK_EQ(r.call(dos_lvo::DateStamp, kData), kData);
    CHECK_EQ(r.get32(kData + ds_Days), 0u);
    CHECK_EQ(r.get32(kData + ds_Minute), 0u);
    CHECK_EQ(r.get32(kData + ds_Tick), 0u);
}

void date_to_str_and_str_to_date() {
    Rig r;
    g_dos.set_clock(fake_clock_2026);

    const u32 dt = kData;
    const u32 day_buf = kData + 0x40;
    const u32 date_buf = kData + 0x60;
    const u32 time_buf = kData + 0x80;

    // 2026-11-18 17:30:45 -> "18-Nov-26", "17:30:45", "Wednesday".
    r.put32(dt + dat_Stamp + ds_Days, 17853u);
    r.put32(dt + dat_Stamp + ds_Minute, 1050u);
    r.put32(dt + dat_Stamp + ds_Tick, 2250u);
    r.put8(dt + dat_Format, FORMAT_DOS);
    r.put8(dt + dat_Flags, 0);
    r.put32(dt + dat_StrDay, day_buf);
    r.put32(dt + dat_StrDate, date_buf);
    r.put32(dt + dat_StrTime, time_buf);
    CHECK_EQ(r.call(dos_lvo::DateToStr, dt), DOSTRUE);
    CHECK(r.read_str(day_buf) == "Wednesday");
    CHECK(r.read_str(date_buf) == "18-Nov-26");
    CHECK(r.read_str(time_buf) == "17:30:45");

    // Round-trip back through StrToDate.
    r.put32(dt + dat_Stamp + ds_Days, 0u);
    r.put32(dt + dat_Stamp + ds_Minute, 0u);
    r.put32(dt + dat_Stamp + ds_Tick, 0u);
    r.put32(dt + dat_StrDay, 0u);
    CHECK_EQ(r.call(dos_lvo::StrToDate, dt), DOSTRUE);
    CHECK_EQ(r.get32(dt + dat_Stamp + ds_Days), 17853u);
    CHECK_EQ(r.get32(dt + dat_Stamp + ds_Minute), 1050u);
    CHECK_EQ(r.get32(dt + dat_Stamp + ds_Tick), 2250u);

    // DTF_SUBST uses the clock's current day as today.
    r.put8(dt + dat_Flags, DTF_SUBST);
    r.put32(dt + dat_StrDay, day_buf);
    r.put32(dt + dat_StrDate, date_buf);
    r.put32(dt + dat_StrTime, 0u);
    CHECK_EQ(r.call(dos_lvo::DateToStr, dt), DOSTRUE);
    CHECK(r.read_str(date_buf) == "Today");
    CHECK(r.read_str(day_buf) == "Wednesday");

    // StrToDate accepts "today" and rejects bad text.
    r.str(date_buf, "today");
    r.put32(dt + dat_Stamp + ds_Days, 0u);
    r.put32(dt + dat_StrDay, 0u);
    r.put32(dt + dat_StrDate, date_buf);
    CHECK_EQ(r.call(dos_lvo::StrToDate, dt), DOSTRUE);
    CHECK_EQ(r.get32(dt + dat_Stamp + ds_Days), 17853u);

    r.str(date_buf, "99-Bad-26");
    CHECK_EQ(r.call(dos_lvo::StrToDate, dt), DOSFALSE);

    r.put8(dt + dat_Format, 99);
    CHECK_EQ(r.call(dos_lvo::DateToStr, dt), DOSFALSE);
}

void compare_dates_sign() {
    Rig r;
    const u32 a = kData;
    const u32 b = kData + 0x20;
    auto put_ds = [&](u32 addr, u32 d, u32 min, u32 t) {
        r.put32(addr + ds_Days, d);
        r.put32(addr + ds_Minute, min);
        r.put32(addr + ds_Tick, t);
    };

    put_ds(a, 100, 500, 1000);
    put_ds(b, 100, 500, 1000);
    CHECK_EQ(as_signed(r.call(dos_lvo::CompareDates, a, b)), 0);

    // date1 earlier than date2 -> > 0.
    put_ds(b, 101, 0, 0);
    CHECK(as_signed(r.call(dos_lvo::CompareDates, a, b)) > 0);
    put_ds(b, 100, 501, 0);
    CHECK(as_signed(r.call(dos_lvo::CompareDates, a, b)) > 0);
    put_ds(b, 100, 500, 1001);
    CHECK(as_signed(r.call(dos_lvo::CompareDates, a, b)) > 0);

    // date1 later than date2 -> < 0.
    put_ds(b, 99, 1400, 2999);
    CHECK(as_signed(r.call(dos_lvo::CompareDates, a, b)) < 0);
    put_ds(b, 100, 499, 2999);
    CHECK(as_signed(r.call(dos_lvo::CompareDates, a, b)) < 0);
    put_ds(b, 100, 500, 999);
    CHECK(as_signed(r.call(dos_lvo::CompareDates, a, b)) < 0);
}

// --- assigns and DosList --------------------------------------------------

void default_assigns_resolve() {
    {
        Rig r;
        const u32 fib = kData + 0x200;
        const u32 buf = kData + 0x400;

        struct Expected {
            const char* path;
            const char* name;
            i32 type;
        };
        const Expected present[] = {
            {"SYS:", "HombreTest", 1},
            {"DF0:", "HombreTest", 1},
            {"C:", "C", 2},
            {"S:", "S", 2},
            {"LIBS:", "LIBS", 2},
            {"DEVS:", "Devs", 2},
        };
        for (const Expected& e : present) {
            r.str(kData, e.path);
            const u32 lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
            CHECK(lock != 0);
            CHECK_EQ(r.call(dos_lvo::Examine, lock, fib), DOSTRUE);
            const Fib f = read_fib(r, fib);
            CHECK(f.name == e.name);
            CHECK_EQ(f.type, e.type);
            r.call(dos_lvo::UnLock, lock);
        }

        // Info and NameFromLock work on DF0: and inside an assigned directory.
        r.str(kData, "DF0:C/Echo");
        const u32 df0_echo = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
        CHECK(df0_echo != 0);
        CHECK_EQ(r.call(dos_lvo::NameFromLock, df0_echo, buf, 64), DOSTRUE);
        CHECK(r.read_str(buf) == "HombreTest:C/Echo");
        CHECK_EQ(r.call(dos_lvo::Info, df0_echo, buf), DOSTRUE);
        CHECK_EQ(r.get32(buf + id_DiskState), ID_WRITE_PROTECTED);
        r.call(dos_lvo::UnLock, df0_echo);

        r.str(kData, "C:Echo");
        const u32 c_echo = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
        CHECK(c_echo != 0);
        CHECK_EQ(r.call(dos_lvo::NameFromLock, c_echo, buf, 64), DOSTRUE);
        CHECK(r.read_str(buf) == "HombreTest:C/Echo");
        r.call(dos_lvo::UnLock, c_echo);

        // Absent directories have no assigns; T: and ENV: point to RAM:.
        for (const char* missing : {"L:", "ENVARC:"}) {
            r.str(kData, missing);
            CHECK_EQ(r.call(dos_lvo::Lock, kData, SHARED_LOCK), 0u);
            CHECK_EQ(r.io_err(), ERROR_DEVICE_NOT_MOUNTED);
        }
        for (const char* ram_assign : {"T:", "ENV:"}) {
            r.str(kData, ram_assign);
            const u32 lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
            CHECK(lock != 0);
            r.call(dos_lvo::UnLock, lock);
        }
    }

    // ENVARC and other standard directories appear when present on the volume.
    std::vector<AdfFile> wb_files = standard_files();
    wb_files.push_back({"Prefs/Env-Archive/sys.prefs", text("ok")});
    wb_files.push_back({"FONTS/topaz.font", text("font")});
    wb_files.push_back({"ENV/var", text("1")});
    wb_files.push_back({"T/tmp", text("1")});
    Rig wb(wb_files);
    const u32 buf = kData + 0x400;
    wb.str(kData, "ENVARC:sys.prefs");
    const u32 envarc = wb.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(envarc != 0);
    CHECK_EQ(wb.call(dos_lvo::NameFromLock, envarc, buf, 64), DOSTRUE);
    CHECK(wb.read_str(buf) == "HombreTest:Prefs/Env-Archive/sys.prefs");
    wb.call(dos_lvo::UnLock, envarc);
    wb.str(kData, "FONTS:topaz.font");
    const u32 font = wb.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(font != 0);
    wb.call(dos_lvo::UnLock, font);
    // ENV: and T: still resolve on RAM:, not DF0:ENV / DF0:T.
    for (const char* on_adf_only : {"ENV:var", "T:tmp"}) {
        wb.str(kData, on_adf_only);
        CHECK_EQ(wb.call(dos_lvo::Lock, kData, SHARED_LOCK), 0u);
        CHECK_EQ(wb.io_err(), ERROR_OBJECT_NOT_FOUND);
    }
}

void assign_lock_and_remove() {
    Rig r;
    const u32 avail_before = exec_call(r, exec_lvo::AvailMem, 0, MEMF_PUBLIC);
    const auto before = r.chunks();

    r.str(kData, "C:");
    const u32 lock_c = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(lock_c != 0);
    r.str(kData, "FOO");
    CHECK_EQ(r.call(dos_lvo::AssignLock, kData, lock_c), DOSTRUE);

    r.str(kData + 0x40, "FOO:Echo");
    const u32 echo_lock = r.call(dos_lvo::Lock, kData + 0x40, SHARED_LOCK);
    CHECK(echo_lock != 0);
    const u32 buf = kData + 0x200;
    CHECK_EQ(r.call(dos_lvo::NameFromLock, echo_lock, buf, 64), DOSTRUE);
    CHECK(r.read_str(buf) == "HombreTest:C/Echo");
    r.call(dos_lvo::UnLock, echo_lock);

    // Removing the assign frees its node and restores AvailMem.
    r.str(kData, "FOO");
    CHECK_EQ(r.call(dos_lvo::AssignLock, kData, 0), DOSTRUE);
    CHECK_EQ(exec_call(r, exec_lvo::AvailMem, 0, MEMF_PUBLIC), avail_before);
    CHECK(r.chunks() == before);

    r.str(kData + 0x40, "FOO:Echo");
    CHECK_EQ(r.call(dos_lvo::Lock, kData + 0x40, SHARED_LOCK), 0u);
    CHECK_EQ(r.io_err(), ERROR_DEVICE_NOT_MOUNTED);
}

// The accented letters of an assign's name match in either case, as those of
// a file's do.
void an_assign_matches_accented_letters_in_either_case() {
    Rig r;
    r.str(kData, "C:");
    const u32 lock_c = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(lock_c != 0);
    r.str(kData, "B\xFC" "cher");
    CHECK_EQ(r.call(dos_lvo::AssignLock, kData, lock_c), DOSTRUE);
    for (const char* const path : {"B\xFC" "cher:Echo", "B\xDC" "CHER:Echo"}) {
        r.str(kData + 0x40, path);
        const u32 lock = r.call(dos_lvo::Lock, kData + 0x40, SHARED_LOCK);
        CHECK(lock != 0);
        r.call(dos_lvo::UnLock, lock);
    }
    // The multiplication and division signs are no pair of letters.
    r.str(kData, "A\xD7");
    r.str(kData + 0x40, "C:");
    const u32 other = r.call(dos_lvo::Lock, kData + 0x40, SHARED_LOCK);
    CHECK_EQ(r.call(dos_lvo::AssignLock, kData, other), DOSTRUE);
    r.str(kData + 0x40, "A\xF7:Echo");
    CHECK_EQ(r.call(dos_lvo::Lock, kData + 0x40, SHARED_LOCK), 0u);
    CHECK_EQ(r.io_err(), ERROR_DEVICE_NOT_MOUNTED);
}

// With a store past the guest, a file in RAM: takes no guest memory.
void ram_files_live_past_the_guest() {
    FakeSource src(8);
    HighStore store;
    CHECK(store.init(src.source()));
    g_dos.set_high_store(&store);
    Rig r;
    const u64 tables = store.pages_used();
    const u32 out = exec_call(r, exec_lvo::AllocMem, 65536, MEMF_PUBLIC);
    const u32 in = exec_call(r, exec_lvo::AllocMem, 65536, MEMF_PUBLIC);
    CHECK(out != 0 && in != 0);
    for (u32 i = 0; i < 65536; ++i) {
        r.put8(out + i, (i * 7) & 0xFF);
    }
    r.str(kData, "RAM:big");
    const u32 fh = r.call(dos_lvo::Open, kData, MODE_NEWFILE);
    CHECK(fh != 0);
    const u32 avail = exec_call(r, exec_lvo::AvailMem, 0, MEMF_PUBLIC);
    CHECK_EQ(r.call(dos_lvo::Write, fh, out, 65536), 65536u);
    CHECK_EQ(exec_call(r, exec_lvo::AvailMem, 0, MEMF_PUBLIC), avail);
    // 16 data pages and the page of addresses above them.
    CHECK_EQ(store.pages_used(), tables + 17u);
    CHECK(r.call(dos_lvo::Close, fh) != 0);
    const u32 back = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK(back != 0);
    CHECK_EQ(r.call(dos_lvo::Read, back, in, 65536), 65536u);
    r.call(dos_lvo::Close, back);
    for (u32 i = 0; i < 65536; ++i) {
        CHECK_EQ(r.get8(in + i), (i * 7) & 0xFFu);
    }
    CHECK_EQ(r.call(dos_lvo::DeleteFile, kData), DOSTRUE);
    CHECK_EQ(store.pages_used(), tables);
}

struct FakeHighFiguresSource {
    FakeSource* source;
    HighStore* store;
    u64 blocks;

    static void read(void* ctx, HighFigures& out) {
        FakeHighFiguresSource& s = *static_cast<FakeHighFiguresSource*>(ctx);
        const u64 block = HighStore::kBlockBytes;
        out.pool = s.blocks * block;
        out.free = static_cast<u64>(s.source->free.size()) * block;
        out.ram_disk = s.store->pages_used() * HighStore::kPageBytes;
        out.ram_spare = u64{s.store->blocks_held()} * block - out.ram_disk;
    }
};

void ram_writes_lower_the_high_figures() {
    FakeSource src(8);
    HighStore store;
    CHECK(store.init(src.source()));
    g_dos.set_high_store(&store);
    Rig r;
    FakeHighFiguresSource ctx{&src, &store, 8};
    g_exec.set_high_figures_source(HighFiguresSource{&ctx, &FakeHighFiguresSource::read});
    const u64 before = g_exec.high_figures().available();
    const u32 out = exec_call(r, exec_lvo::AllocMem, 65536, MEMF_PUBLIC);
    CHECK(out != 0);
    for (u32 i = 0; i < 65536; ++i) {
        r.put8(out + i, static_cast<u8>(i * 7));
    }
    r.str(kData, "RAM:big");
    const u32 fh = r.call(dos_lvo::Open, kData, MODE_NEWFILE);
    CHECK(fh != 0);
    CHECK_EQ(r.call(dos_lvo::Write, fh, out, 65536), 65536u);
    CHECK_EQ(g_exec.high_figures().available(), before - 69632);
    CHECK(r.call(dos_lvo::Close, fh) != 0);
    CHECK_EQ(r.call(dos_lvo::DeleteFile, kData), DOSTRUE);
    CHECK_EQ(g_exec.high_figures().available(), before);
    g_exec.set_high_figures_source(HighFiguresSource{});
}

void system_runs_avail() {
    Rig r;
    g_console.clear();
    CHECK_EQ(r.call(dos_lvo::SystemTagList, r.str(kData, "Avail CHIP"), 0), 0u);
    CHECK(g_console == std::to_string(g_exec.avail_mem(MEMF_CHIP)) + "\n");
    g_console.clear();
    CHECK_EQ(r.call(dos_lvo::SystemTagList, r.str(kData, "C:Avail FAST"), 0), 0u);
    CHECK(g_console == std::to_string(g_exec.avail_mem(MEMF_FAST)) + "\n");
    g_console.clear();
    r.set_io_err(0);
    CHECK_EQ(r.call(dos_lvo::SystemTagList, r.str(kData, "Avail BOGUS"), 0), 20u);
    CHECK(g_console == "wrong number of arguments\nAvail failed returncode 20\n");
    CHECK_EQ(r.io_err(), 118u);
    g_console.clear();
    CHECK_EQ(r.call(dos_lvo::SystemTagList, r.str(kData, "Avail >RAM:a"), 0), 0u);
    CHECK(g_console.empty());
    const std::string table = read_file_of(r, "RAM:a");
    CHECK(std::count(table.begin(), table.end(), '\n') == 4);
    CHECK(table.starts_with("Type  Available    In-Use   Maximum   Largest\n"));
    CHECK_EQ(r.call(dos_lvo::SystemTagList, r.str(kData, "Resident Avail C:Hello"), 0), 0u);
    g_console.clear();
    CHECK_EQ(r.call(dos_lvo::SystemTagList, r.str(kData, "Avail"), 0), 3u);
    CHECK(g_console == "hi\n");
    CHECK_EQ(r.call(dos_lvo::SystemTagList, r.str(kData, "Resident REMOVE Avail"), 0), 0u);
    g_console.clear();
    CHECK_EQ(r.call(dos_lvo::SystemTagList, r.str(kData, "Avail CHIP"), 0), 0u);
    CHECK(g_console == std::to_string(g_exec.avail_mem(MEMF_CHIP)) + "\n");
}

// With no Sys drawer in ENV: yet, the seed makes it.
void assigning_env_without_sys_still_seeds_screenmode_prefs() {
    Rig r;
    r.str(kData, "RAM:Env");
    r.call(dos_lvo::UnLock, r.call(dos_lvo::CreateDir, kData));
    const u32 lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(lock != 0);
    r.str(kData, "ENV");
    CHECK_EQ(r.call(dos_lvo::AssignLock, kData, lock), DOSTRUE);
    u8 data[80] = {};
    u32 got = 0;
    u32 error = 0;
    CHECK(g_dos.read_file("ENV:Sys/screenmode.prefs", data, sizeof data, got, error));
    CHECK_EQ(got, 62u);
}

// Assigning ENV: leaves ENV:Sys/screenmode.prefs describing the Workbench
// screen (PAL:High Res Laced, its own size, 8 planes) when ENV: has none,
// and a screenmode.prefs that is there stays as it is.
void assigning_env_seeds_screenmode_prefs() {
    Rig r;
    // As the Startup-Sequence does: ENV:Sys exists before ENV: is assigned.
    r.str(kData, "RAM:Env/Sys");
    r.call(dos_lvo::UnLock, r.call(dos_lvo::CreateDir, kData));
    const auto assign_env = [&r] {
        r.str(kData, "RAM:Env");
        const u32 lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
        CHECK(lock != 0);
        r.str(kData, "ENV");
        CHECK_EQ(r.call(dos_lvo::AssignLock, kData, lock), DOSTRUE);
    };

    u8 data[80] = {};
    u32 got = 0;
    u32 error = 0;
    CHECK(!g_dos.read_file("ENV:Sys/screenmode.prefs", data, sizeof data, got, error));
    assign_env();
    CHECK(g_dos.read_file("ENV:Sys/screenmode.prefs", data, sizeof data, got, error));
    const std::vector<u8> expected = {
        'F', 'O', 'R', 'M', 0, 0, 0, 54,                  // the FORM, 54 bytes follow
        'P', 'R', 'E', 'F',                                // the prefs form
        'P', 'R', 'H', 'D', 0, 0, 0, 6, 0, 0, 0, 0, 0, 0,  // the header chunk
        'S', 'C', 'R', 'M', 0, 0, 0, 28,                   // the screen mode chunk
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,    // four reserved longs
        0x00, 0x02, 0x90, 0x04,                            // DisplayID 0x29004
        0xFF, 0xFF, 0xFF, 0xFF,                            // Width and Height: its own size
        0x00, 0x08, 0x00, 0x01,                            // Depth 8, Control: autoscroll
    };
    CHECK_EQ(got, 62u);
    CHECK(std::vector<u8>(data, data + got) == expected);

    const u8 mine[] = {'m', 'i', 'n', 'e'};
    CHECK(g_dos.write_file("ENV:Sys/screenmode.prefs", mine, sizeof mine, error));
    assign_env();
    CHECK(g_dos.read_file("ENV:Sys/screenmode.prefs", data, sizeof data, got, error));
    CHECK(std::vector<u8>(data, data + got) == std::vector<u8>(mine, mine + sizeof mine));
}

void assign_add_multi_directory() {
    Rig r;
    const u32 avail_before = exec_call(r, exec_lvo::AvailMem, 0, MEMF_PUBLIC);
    const auto before = r.chunks();

    r.str(kData, "C:");
    const u32 lock_c = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    r.str(kData + 0x40, "S:");
    const u32 lock_s = r.call(dos_lvo::Lock, kData + 0x40, SHARED_LOCK);
    CHECK(lock_c != 0 && lock_s != 0);

    r.str(kData, "FOO");
    CHECK_EQ(r.call(dos_lvo::AssignLock, kData, lock_c), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::AssignAdd, kData, lock_s), DOSTRUE);

    // First directory and second directory both resolve.
    r.str(kData + 0x80, "FOO:Echo");
    const u32 l1 = r.call(dos_lvo::Lock, kData + 0x80, SHARED_LOCK);
    CHECK(l1 != 0);
    r.call(dos_lvo::UnLock, l1);

    r.str(kData + 0x80, "FOO:Startup-Sequence");
    const u32 l2 = r.call(dos_lvo::Lock, kData + 0x80, SHARED_LOCK);
    CHECK(l2 != 0);
    const u32 buf = kData + 0x200;
    CHECK_EQ(r.call(dos_lvo::NameFromLock, l2, buf, 64), DOSTRUE);
    CHECK(r.read_str(buf) == "HombreTest:S/Startup-Sequence");
    r.call(dos_lvo::UnLock, l2);

    const u32 fh = r.call(dos_lvo::Open, kData + 0x80, MODE_OLDFILE);
    CHECK(fh != 0);
    r.call(dos_lvo::Close, fh);

    // RemAssignList removes one directory by lock match.
    r.str(kData + 0x40, "C:");
    const u32 cmp_c = r.call(dos_lvo::Lock, kData + 0x40, SHARED_LOCK);
    CHECK(cmp_c != 0);
    CHECK_EQ(r.call(dos_lvo::RemAssignList, kData, cmp_c), DOSTRUE);
    r.call(dos_lvo::UnLock, cmp_c);

    r.str(kData + 0x80, "FOO:Echo");
    CHECK_EQ(r.call(dos_lvo::Lock, kData + 0x80, SHARED_LOCK), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_NOT_FOUND);
    r.str(kData + 0x80, "FOO:Startup-Sequence");
    const u32 l3 = r.call(dos_lvo::Lock, kData + 0x80, SHARED_LOCK);
    CHECK(l3 != 0);
    r.call(dos_lvo::UnLock, l3);

    // Removing the last directory removes the assign itself.
    r.str(kData + 0x40, "S:");
    const u32 cmp_s = r.call(dos_lvo::Lock, kData + 0x40, SHARED_LOCK);
    CHECK_EQ(r.call(dos_lvo::RemAssignList, kData, cmp_s), DOSTRUE);
    r.call(dos_lvo::UnLock, cmp_s);
    CHECK_EQ(r.call(dos_lvo::Lock, kData + 0x80, SHARED_LOCK), 0u);
    CHECK_EQ(r.io_err(), ERROR_DEVICE_NOT_MOUNTED);
    CHECK_EQ(exec_call(r, exec_lvo::AvailMem, 0, MEMF_PUBLIC), avail_before);
    CHECK(r.chunks() == before);
}

void assign_late_and_path() {
    Rig r;
    const u32 avail_before = exec_call(r, exec_lvo::AvailMem, 0, MEMF_PUBLIC);

    // Late assign stays DLT_LATE until first use, then resolves to DLT_DIRECTORY.
    r.str(kData, "LATE");
    r.str(kData + 0x40, "SYS:S");
    CHECK_EQ(r.call(dos_lvo::AssignLate, kData, kData + 0x40), DOSTRUE);

    u32 dl = r.call(dos_lvo::LockDosList, LDF_ASSIGNS | LDF_READ);
    u32 node = r.call(dos_lvo::FindDosEntry, dl, kData, LDF_ASSIGNS);
    CHECK(node != 0);
    CHECK_EQ(r.get32(node + dol_Type), DLT_LATE);
    CHECK(r.read_str(r.get32(node + dol_AssignName)) == "SYS:S");
    r.call(dos_lvo::UnLockDosList, LDF_ASSIGNS | LDF_READ);

    r.str(kData + 0x80, "LATE:Startup-Sequence");
    const u32 late_lock = r.call(dos_lvo::Lock, kData + 0x80, SHARED_LOCK);
    CHECK(late_lock != 0);
    r.call(dos_lvo::UnLock, late_lock);

    dl = r.call(dos_lvo::LockDosList, LDF_ASSIGNS | LDF_READ);
    node = r.call(dos_lvo::FindDosEntry, dl, kData, LDF_ASSIGNS);
    CHECK(node != 0);
    CHECK_EQ(r.get32(node + dol_Type), DLT_DIRECTORY);
    CHECK(r.get32(node + dol_Lock) != 0);
    r.call(dos_lvo::UnLockDosList, LDF_ASSIGNS | LDF_READ);

    // Non-binding path assign re-evaluates its target path on each use.
    r.str(kData, "TARGET");
    r.str(kData + 0x40, "C:");
    const u32 c_lock = r.call(dos_lvo::Lock, kData + 0x40, SHARED_LOCK);
    CHECK_EQ(r.call(dos_lvo::AssignLock, kData, c_lock), DOSTRUE);

    r.str(kData + 0x20, "PATH");
    r.str(kData + 0x60, "TARGET:");
    CHECK_EQ(r.call(dos_lvo::AssignPath, kData + 0x20, kData + 0x60), DOSTRUE);

    r.str(kData + 0x80, "PATH:Echo");
    const u32 p1 = r.call(dos_lvo::Lock, kData + 0x80, SHARED_LOCK);
    CHECK(p1 != 0);
    r.call(dos_lvo::UnLock, p1);

    // Redirecting TARGET: redirects PATH: too, while PATH stays DLT_NONBINDING.
    r.str(kData + 0x40, "S:");
    const u32 s_lock = r.call(dos_lvo::Lock, kData + 0x40, SHARED_LOCK);
    CHECK_EQ(r.call(dos_lvo::AssignLock, kData, s_lock), DOSTRUE);
    r.str(kData + 0x80, "PATH:Startup-Sequence");
    const u32 p2 = r.call(dos_lvo::Lock, kData + 0x80, SHARED_LOCK);
    CHECK(p2 != 0);
    r.call(dos_lvo::UnLock, p2);

    dl = r.call(dos_lvo::LockDosList, LDF_ASSIGNS | LDF_READ);
    node = r.call(dos_lvo::FindDosEntry, dl, kData + 0x20, LDF_ASSIGNS);
    CHECK(node != 0);
    CHECK_EQ(r.get32(node + dol_Type), DLT_NONBINDING);
    r.call(dos_lvo::UnLockDosList, LDF_ASSIGNS | LDF_READ);

    CHECK_EQ(r.call(dos_lvo::AssignLock, kData, 0), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::AssignLock, kData + 0x20, 0), DOSTRUE);
    r.str(kData, "LATE");
    CHECK_EQ(r.call(dos_lvo::AssignLock, kData, 0), DOSTRUE);
    CHECK_EQ(exec_call(r, exec_lvo::AvailMem, 0, MEMF_PUBLIC), avail_before);
}

void dos_list_walk() {
    Rig r;
    const u32 head = r.call(dos_lvo::LockDosList, LDF_ALL | LDF_READ);
    CHECK(head != 0);
    CHECK_EQ(r.call(dos_lvo::AttemptLockDosList, LDF_ALL | LDF_READ), head);

    std::vector<std::pair<u32, std::string>> entries;
    u32 cur = head;
    for (u32 i = 0; i < 64; ++i) {
        cur = r.call(dos_lvo::NextDosEntry, cur, LDF_ALL);
        if (cur == 0) {
            break;
        }
        entries.emplace_back(r.get32(cur + dol_Type), r.read_bstr(r.get32(cur + dol_Name)));
    }
    CHECK_EQ(cur, 0u);
    CHECK(entries == (std::vector<std::pair<u32, std::string>>{
                         {DLT_VOLUME, "HombreTest"},
                         {DLT_VOLUME, "Ram Disk"},
                         {DLT_DEVICE, "DF0"},
                         {DLT_DEVICE, "DF1"},
                         {DLT_DEVICE, "DF2"},
                         {DLT_DEVICE, "DF3"},
                         {DLT_DEVICE, "RAM"},
                         {DLT_DIRECTORY, "SYS"},
                         {DLT_DIRECTORY, "C"},
                         {DLT_DIRECTORY, "S"},
                         {DLT_DIRECTORY, "LIBS"},
                         {DLT_DIRECTORY, "DEVS"},
                         {DLT_DIRECTORY, "T"},
                         {DLT_DIRECTORY, "ENV"},
                     }));

    // FindDosEntry is case-insensitive and respects flags.
    r.str(kData, "c");
    const u32 c_node = r.call(dos_lvo::FindDosEntry, head, kData, LDF_ASSIGNS);
    CHECK(c_node != 0);
    CHECK_EQ(r.get32(c_node + dol_Type), DLT_DIRECTORY);
    CHECK(r.read_bstr(r.get32(c_node + dol_Name)) == "C");
    CHECK_EQ(r.call(dos_lvo::FindDosEntry, head, kData, LDF_DEVICES), 0u);

    r.str(kData, "df0");
    const u32 df0 = r.call(dos_lvo::FindDosEntry, head, kData, LDF_DEVICES);
    CHECK(df0 != 0);
    CHECK_EQ(r.get32(df0 + dol_Type), DLT_DEVICE);

    r.str(kData, "hombretest");
    const u32 vol = r.call(dos_lvo::FindDosEntry, head, kData, LDF_VOLUMES);
    CHECK(vol != 0);
    CHECK_EQ(r.get32(vol + dol_Type), DLT_VOLUME);

    r.call(dos_lvo::UnLockDosList, LDF_ALL | LDF_READ);
}

void get_device_proc_walks_assign_list() {
    Rig r;
    r.str(kData, "C:");
    const u32 lock_c = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    r.str(kData + 0x40, "S:");
    const u32 lock_s = r.call(dos_lvo::Lock, kData + 0x40, SHARED_LOCK);
    r.str(kData, "FOO");
    CHECK_EQ(r.call(dos_lvo::AssignLock, kData, lock_c), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::AssignAdd, kData, lock_s), DOSTRUE);

    const u32 avail_before = exec_call(r, exec_lvo::AvailMem, 0, MEMF_PUBLIC);
    const auto before = r.chunks();
    const u32 buf = kData + 0x200;

    // Walk every directory of FOO: using the previous DevProc.
    r.str(kData + 0x80, "FOO:Missing");
    u32 dp = r.call(dos_lvo::GetDeviceProc, kData + 0x80, 0);
    CHECK(dp != 0);
    CHECK((r.get32(dp + dvp_Flags) & DVPF_ASSIGN) != 0);
    CHECK(r.get32(dp + dvp_Port) != 0);
    CHECK(r.get32(dp + dvp_DevNode) != 0);
    CHECK_EQ(r.call(dos_lvo::NameFromLock, r.get32(dp + dvp_Lock), buf, 64), DOSTRUE);
    CHECK(r.read_str(buf) == "HombreTest:C");

    dp = r.call(dos_lvo::GetDeviceProc, kData + 0x80, dp);
    CHECK(dp != 0);
    CHECK((r.get32(dp + dvp_Flags) & DVPF_ASSIGN) != 0);
    CHECK_EQ(r.call(dos_lvo::NameFromLock, r.get32(dp + dvp_Lock), buf, 64), DOSTRUE);
    CHECK(r.read_str(buf) == "HombreTest:S");

    CHECK_EQ(r.call(dos_lvo::GetDeviceProc, kData + 0x80, dp), 0u);
    CHECK_EQ(r.io_err(), ERROR_NO_MORE_ENTRIES);
    CHECK_EQ(exec_call(r, exec_lvo::AvailMem, 0, MEMF_PUBLIC), avail_before);
    CHECK(r.chunks() == before);

    // FreeDeviceProc releases a DevProc freed early too.
    r.str(kData + 0x80, "DF0:C/Echo");
    const u32 df0_dp = r.call(dos_lvo::GetDeviceProc, kData + 0x80, 0);
    CHECK(df0_dp != 0);
    CHECK_EQ(r.get32(df0_dp + dvp_Flags), 0u);
    r.call(dos_lvo::FreeDeviceProc, df0_dp);
    r.call(dos_lvo::FreeDeviceProc, 0);
    CHECK_EQ(exec_call(r, exec_lvo::AvailMem, 0, MEMF_PUBLIC), avail_before);
    CHECK(r.chunks() == before);

    CHECK_EQ(r.call(dos_lvo::AssignLock, kData, 0), DOSTRUE);
}

// DeviceProc leaves D2 to D7 as it found them, as every dos call does:
// clipboard.device keeps the Open mode in D2 across its DeviceProc of
// CLIPS:. Whether the name is an assign, a device or unknown, nothing but
// D0 and D1 changes.
void device_proc_keeps_the_callers_registers() {
    Rig r;
    r.str(kData, "RAM:Clipboards");
    const u32 clips = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(clips != 0);
    r.str(kData, "CLIPS");
    CHECK_EQ(r.call(dos_lvo::AssignLock, kData, clips), DOSTRUE);

    const char* const names[] = {"CLIPS:", "DF0:", "RAM:", "Nosuch:"};
    for (const char* name : names) {
        r.str(kData + 0x80, name);
        const u32 port = r.call(dos_lvo::DeviceProc, kData + 0x80, MODE_NEWFILE, 0x33333333,
                                0x44444444, 0x55555555, 0x66666666, 0x77777777);
        CHECK_EQ(port != 0, name[0] != 'N');
        CHECK_EQ(r.m.cpu.d[2], static_cast<u32>(MODE_NEWFILE));
        CHECK_EQ(r.m.cpu.d[3], 0x33333333u);
        CHECK_EQ(r.m.cpu.d[4], 0x44444444u);
        CHECK_EQ(r.m.cpu.d[5], 0x55555555u);
        CHECK_EQ(r.m.cpu.d[6], 0x66666666u);
        CHECK_EQ(r.m.cpu.d[7], 0x77777777u);
    }

    r.str(kData, "CLIPS");
    CHECK_EQ(r.call(dos_lvo::AssignLock, kData, 0), DOSTRUE);
}

// With no assign and no disk named Fonts, FONTS: is the ROM's own empty,
// write-protected directory, so that a search for disk fonts finds none
// instead of failing. An assign or a Fonts disk takes the name over.
void fonts_without_a_disk_is_an_empty_rom_directory() {
    {
        Rig r;
        const u32 fib = kData + 0x200;
        const u32 buf = kData + 0x400;
        const u32 avail_before = exec_call(r, exec_lvo::AvailMem, 0, MEMF_PUBLIC);

        r.str(kData, "FONTS:");
        const u32 dir = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
        CHECK(dir != 0);
        CHECK_EQ(r.call(dos_lvo::Examine, dir, fib), DOSTRUE);
        CHECK_EQ(read_fib(r, fib).type, 1);  // ST_ROOT
        CHECK_EQ(r.call(dos_lvo::ExNext, dir, fib), DOSFALSE);
        CHECK_EQ(r.io_err(), ERROR_NO_MORE_ENTRIES);
        CHECK_EQ(r.call(dos_lvo::NameFromLock, dir, buf, 64), DOSTRUE);
        CHECK(r.read_str(buf) == "Fonts:");
        CHECK_EQ(r.call(dos_lvo::Info, dir, buf), DOSTRUE);
        CHECK_EQ(r.get32(buf + id_DiskState), ID_WRITE_PROTECTED);
        CHECK_EQ(r.get32(buf + id_NumBlocksUsed), 0u);
        r.call(dos_lvo::UnLock, dir);

        r.str(kData, "fonts:topaz.font");
        CHECK_EQ(r.call(dos_lvo::Lock, kData, SHARED_LOCK), 0u);
        CHECK_EQ(r.io_err(), ERROR_OBJECT_NOT_FOUND);
        CHECK_EQ(r.call(dos_lvo::Open, kData, MODE_OLDFILE), 0u);
        CHECK_EQ(r.io_err(), ERROR_OBJECT_NOT_FOUND);
        CHECK_EQ(r.call(dos_lvo::Open, kData, MODE_NEWFILE), 0u);
        CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);

        // GetDeviceProc hands out the directory once, as diskfont and asl
        // walk FONTS:, and a packet to its port finds the directory.
        r.str(kData, "FONTS:");
        const u32 dp = r.call(dos_lvo::GetDeviceProc, kData, 0);
        CHECK(dp != 0);
        CHECK_EQ(r.get32(dp + dvp_Flags) & DVPF_ASSIGN, 0u);
        CHECK(r.get32(dp + dvp_Lock) != 0);
        const u32 empty = kData + 0x300;
        put_bstr_at(r, empty, "");
        const u32 located = r.call(dos_lvo::DoPkt, r.get32(dp + dvp_Port), ACTION_LOCATE_OBJECT,
                                   r.get32(dp + dvp_Lock), empty >> 2, SHARED_LOCK);
        CHECK(located != 0);
        CHECK_EQ(r.call(dos_lvo::Examine, located, fib), DOSTRUE);
        CHECK(read_fib(r, fib).type > 0);
        CHECK_EQ(r.call(dos_lvo::ExNext, located, fib), DOSFALSE);
        r.call(dos_lvo::UnLock, located);
        CHECK_EQ(r.call(dos_lvo::GetDeviceProc, kData, dp), 0u);
        CHECK_EQ(r.io_err(), ERROR_NO_MORE_ENTRIES);
        CHECK_EQ(exec_call(r, exec_lvo::AvailMem, 0, MEMF_PUBLIC), avail_before);

        // An assign takes the name, and gives it back when it is removed.
        r.str(kData, "C:");
        const u32 lock_c = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
        r.str(kData, "FONTS");
        CHECK_EQ(r.call(dos_lvo::AssignLock, kData, lock_c), DOSTRUE);
        r.str(kData + 0x40, "FONTS:Echo");
        const u32 echo = r.call(dos_lvo::Lock, kData + 0x40, SHARED_LOCK);
        CHECK(echo != 0);
        CHECK_EQ(r.call(dos_lvo::NameFromLock, echo, buf, 64), DOSTRUE);
        CHECK(r.read_str(buf) == "HombreTest:C/Echo");
        r.call(dos_lvo::UnLock, echo);
        CHECK_EQ(r.call(dos_lvo::AssignLock, kData, 0), DOSTRUE);
        CHECK_EQ(r.call(dos_lvo::Lock, kData + 0x40, SHARED_LOCK), 0u);
        CHECK_EQ(r.io_err(), ERROR_OBJECT_NOT_FOUND);
    }

    // So does a disk named Fonts in a drive.
    Rig disk(build_adf("HombreTest", false, standard_files()),
             build_adf("Fonts", false, {{"topaz.font", text("font")}}), 1);
    disk.str(kData, "FONTS:topaz.font");
    const u32 font = disk.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(font != 0);
    const u32 buf = kData + 0x400;
    CHECK_EQ(disk.call(dos_lvo::NameFromLock, font, buf, 64), DOSTRUE);
    CHECK(disk.read_str(buf) == "Fonts:topaz.font");
    disk.call(dos_lvo::UnLock, font);
}

void is_file_system_for_assigns_and_df0() {
    Rig r;
    for (const char* name :
         {"DF0:", "df0:C/Echo", "DEVS:", "C:", "SYS:", "HombreTest:", "FONTS:"}) {
        r.str(kData, name);
        CHECK_EQ(r.call(dos_lvo::IsFileSystem, kData), DOSTRUE);
    }
    for (const char* name : {"FOO:", "CONSOLE:", "*"}) {
        r.str(kData, name);
        CHECK_EQ(r.call(dos_lvo::IsFileSystem, kData), DOSFALSE);
    }

    r.str(kData, "C:");
    const u32 lock_c = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    r.str(kData, "FOO");
    CHECK_EQ(r.call(dos_lvo::AssignLock, kData, lock_c), DOSTRUE);
    r.str(kData + 0x40, "FOO:");
    CHECK_EQ(r.call(dos_lvo::IsFileSystem, kData + 0x40), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::AssignLock, kData, 0), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::IsFileSystem, kData + 0x40), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_DEVICE_NOT_MOUNTED);
}

void change_dir_and_current_dir_name() {
    Rig r;
    char buf[128];
    CHECK(g_dos.current_dir_name(buf, sizeof buf));
    CHECK(std::string(buf) == "HombreTest:");

    u32 err = 1;
    CHECK(g_dos.change_dir("C", err));
    CHECK_EQ(err, 0u);
    CHECK(g_dos.current_dir_name(buf, sizeof buf));
    CHECK(std::string(buf) == "HombreTest:C");

    // Up from C, then a subdirectory, with case normalisation.
    CHECK(g_dos.change_dir("/devs/sub", err));
    CHECK(g_dos.current_dir_name(buf, sizeof buf));
    CHECK(std::string(buf) == "HombreTest:Devs/Sub");

    // Parent ("/") and volume root (":").
    CHECK(g_dos.change_dir("/", err));
    CHECK(g_dos.current_dir_name(buf, sizeof buf));
    CHECK(std::string(buf) == "HombreTest:Devs");
    CHECK(g_dos.change_dir(":", err));
    CHECK(g_dos.current_dir_name(buf, sizeof buf));
    CHECK(std::string(buf) == "HombreTest:");

    // Assigns work too.
    CHECK(g_dos.change_dir("S:", err));
    CHECK(g_dos.current_dir_name(buf, sizeof buf));
    CHECK(std::string(buf) == "HombreTest:S");

    // Files and missing directories fail without disturbing the current directory.
    CHECK(!g_dos.change_dir("C:Echo", err));
    CHECK_EQ(err, ERROR_OBJECT_WRONG_TYPE);
    CHECK_EQ(g_dos.last_error(), ERROR_OBJECT_WRONG_TYPE);
    CHECK(g_dos.current_dir_name(buf, sizeof buf));
    CHECK(std::string(buf) == "HombreTest:S");

    CHECK(!g_dos.change_dir("NoSuchDir", err));
    CHECK_EQ(err, ERROR_OBJECT_NOT_FOUND);
    CHECK(g_dos.current_dir_name(buf, sizeof buf));
    CHECK(std::string(buf) == "HombreTest:S");

    // "/" at the root fails.
    CHECK(g_dos.change_dir(":", err));
    CHECK(!g_dos.change_dir("/", err));
    CHECK_EQ(err, ERROR_OBJECT_NOT_FOUND);
}

void find_command_uses_path() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/CmdC", hello_command()});
    files.push_back({"S/CmdS", hello_command()});
    files.push_back({"Devs/Sub/CmdD", hello_command()});
    files.push_back({"TopCmd", hello_command()});
    Rig r(files);

    const u32 avail_before = exec_call(r, exec_lvo::AvailMem, 0, MEMF_PUBLIC);
    const u32 cli = r.call(dos_lvo::Cli);
    CHECK_EQ(r.get32(cli + cli_CommandDir), 0u);
    CHECK_EQ(g_dos.path_count(), 0u);

    char out[128];
    CHECK(g_dos.find_command("CmdC", out, sizeof out));
    CHECK(std::string(out) == "C:CmdC");
    CHECK(g_dos.find_command("S:CmdS", out, sizeof out));
    CHECK(std::string(out) == "S:CmdS");
    CHECK(g_dos.find_command("Devs/Sub/CmdD", out, sizeof out));
    CHECK(std::string(out) == "Devs/Sub/CmdD");
    CHECK(!g_dos.find_command("CmdS", out, sizeof out));
    CHECK(!g_dos.find_command("C:", out, sizeof out));

    u32 err = 0;
    CHECK(g_dos.path_add("S:", err));
    CHECK_EQ(err, 0u);
    CHECK(g_dos.path_add("Devs/Sub", err));
    CHECK(g_dos.path_add(":", err));
    CHECK_EQ(g_dos.path_count(), 3u);
    CHECK(g_dos.path_name(0, out, sizeof out));
    CHECK(std::string(out) == "HombreTest:S");
    CHECK(g_dos.path_name(1, out, sizeof out));
    CHECK(std::string(out) == "HombreTest:Devs/Sub");
    CHECK(g_dos.path_name(2, out, sizeof out));
    CHECK(std::string(out) == "HombreTest:");

    // cli_CommandDir mirrors the path as {next BPTR, lock BPTR}.
    const u32 n0 = r.get32(cli + cli_CommandDir) << 2;
    CHECK(n0 != 0);
    CHECK_EQ(r.call(dos_lvo::NameFromLock, r.get32(n0 + 4), kData, 64), DOSTRUE);
    CHECK(r.read_str(kData) == "HombreTest:S");
    const u32 n1 = r.get32(n0) << 2;
    CHECK(n1 != 0);
    CHECK_EQ(r.call(dos_lvo::NameFromLock, r.get32(n1 + 4), kData, 64), DOSTRUE);
    CHECK(r.read_str(kData) == "HombreTest:Devs/Sub");
    const u32 n2 = r.get32(n1) << 2;
    CHECK(n2 != 0);
    CHECK_EQ(r.get32(n2), 0u);

    CHECK(g_dos.find_command("CmdS", out, sizeof out));
    CHECK(std::string(out) == "HombreTest:S/CmdS");
    CHECK(g_dos.find_command("CmdD", out, sizeof out));
    CHECK(std::string(out) == "HombreTest:Devs/Sub/CmdD");
    CHECK(g_dos.find_command("TopCmd", out, sizeof out));
    CHECK(std::string(out) == "TopCmd");
    CHECK(g_dos.change_dir("LIBS", err));
    CHECK(g_dos.find_command("TopCmd", out, sizeof out));
    CHECK(std::string(out) == "HombreTest:TopCmd");
    CHECK(g_dos.change_dir(":", err));

    // A directory already in the path is not added again.
    const u32 count = g_dos.path_count();
    for (u32 i = 0; i < Dos::kMaxPathDirs + 2; ++i) {
        CHECK(g_dos.path_add("C:", err));
    }
    CHECK_EQ(g_dos.path_count(), count + 1);

    g_dos.path_reset();
    CHECK_EQ(g_dos.path_count(), 0u);
    CHECK_EQ(r.get32(cli + cli_CommandDir), 0u);
    CHECK(!g_dos.find_command("CmdS", out, sizeof out));
    CHECK_EQ(exec_call(r, exec_lvo::AvailMem, 0, MEMF_PUBLIC), avail_before);
}

struct FakeConsole {
    std::vector<std::string> lines;
    usize line_idx = 0;
    std::vector<bool> ready_seq;
    usize ready_idx = 0;
    std::vector<u32> timeouts;
};

u32 fake_console_read(void* ctx, u8* buf, u32 size) {
    FakeConsole& fc = *static_cast<FakeConsole*>(ctx);
    if (fc.line_idx >= fc.lines.size() || size == 0) {
        return 0;
    }
    const std::string& s = fc.lines[fc.line_idx++];
    const u32 n = static_cast<u32>(std::min<usize>(s.size(), size));
    std::memcpy(buf, s.data(), n);
    return n;
}

bool fake_console_ready(void* ctx, u32 timeout_us) {
    FakeConsole& fc = *static_cast<FakeConsole*>(ctx);
    fc.timeouts.push_back(timeout_us);
    if (fc.ready_idx >= fc.ready_seq.size()) {
        return false;
    }
    return fc.ready_seq[fc.ready_idx++];
}

void console_read_uses_the_reader_after_the_arguments() {
    // 1. FGets(Input(), kData, 32) -> "first\n" (from args)
    // 2. FGets(Input(), kData + 32, 32) -> "alpha\n" (from fake reader)
    // 3. FGetC(Input()) x3 -> 'x', 'y', '\n' (from fake reader line 2)
    // 4. FGets(Input(), kData + 64, 32) -> 0 (EOF from fake reader)
    Asm a;
    a.open_dos();
    a.dos(dos_lvo::Input).from_d0(1).move_l(kData, 2).moveq(32, 3).dos(dos_lvo::FGets);
    a.store_d0(kOut);
    a.dos(dos_lvo::Input).from_d0(1).move_l(kData + 32, 2).moveq(32, 3).dos(dos_lvo::FGets);
    a.store_d0(kOut + 4);
    for (u32 i = 0; i < 3; ++i) {
        a.dos(dos_lvo::Input).from_d0(1).dos(dos_lvo::FGetC);
        a.store_d0(kOut + 8 + i * 4);
    }
    a.dos(dos_lvo::Input).from_d0(1).move_l(kData + 64, 2).moveq(32, 3).dos(dos_lvo::FGets);
    a.store_d0(kOut + 20);
    a.moveq(0, 0).rts();

    Rig r({{"C/ConReader", hunk_file(a.build())}});
    FakeConsole fc;
    fc.lines = {"alpha\n", "xy\n"};
    g_dos.set_console_input(fake_console_read, fake_console_ready, &fc);

    u32 result = 1;
    CHECK(g_dos.run_command("C:ConReader", "first", result, kBlocks));
    CHECK_EQ(result, 0u);
    CHECK_EQ(r.get32(kOut), kData);
    CHECK(r.read_str(kData) == "first\n");
    CHECK_EQ(r.get32(kOut + 4), kData + 32);
    CHECK(r.read_str(kData + 32) == "alpha\n");
    CHECK_EQ(r.get32(kOut + 8), static_cast<u32>('x'));
    CHECK_EQ(r.get32(kOut + 12), static_cast<u32>('y'));
    CHECK_EQ(r.get32(kOut + 16), static_cast<u32>('\n'));
    CHECK_EQ(r.get32(kOut + 20), 0u);

    // read_console_line uses the same reader and strips trailing newline.
    fc.lines = {"yes\n"};
    fc.line_idx = 0;
    char line[32];
    CHECK(g_dos.read_console_line(line, sizeof line));
    CHECK(std::string(line) == "yes");
    CHECK(!g_dos.read_console_line(line, sizeof line));
}

void wait_for_char_uses_ready() {
    Rig r;
    FakeConsole fc;
    fc.ready_seq = {true, false};
    g_dos.set_console_input(fake_console_read, fake_console_ready, &fc);

    const u32 in = r.call(dos_lvo::Input);
    CHECK_EQ(r.call(dos_lvo::WaitForChar, in, 12345), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::WaitForChar, in, 67890), DOSFALSE);
    CHECK_EQ(fc.timeouts.size(), 2u);
    CHECK_EQ(fc.timeouts[0], 12345u);
    CHECK_EQ(fc.timeouts[1], 67890u);
}

void fault_text_api() {
    Rig r;
    char buf[64];
    const u32 len = g_dos.fault(ERROR_OBJECT_NOT_FOUND, buf, sizeof buf);
    CHECK(std::string(buf) == "no such file or directory");
    CHECK_EQ(len, std::string("no such file or directory").size());

    CHECK_EQ(g_dos.fault(0, buf, sizeof buf), 0u);
    CHECK(std::string(buf).empty());

    CHECK_EQ(g_dos.fault(999, buf, sizeof buf), 9u);
    CHECK(std::string(buf) == "Error 999");

    CHECK_EQ(g_dos.fault(ERROR_OBJECT_NOT_FOUND, buf, 8), 7u);
    CHECK(std::string(buf) == "no such");
}

void fail_level_and_return_code() {
    Rig r;
    const u32 cli = r.call(dos_lvo::Cli);
    CHECK_EQ(g_dos.fail_level(), 10u);
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK_EQ(g_dos.last_error(), 0u);

    g_dos.set_fail_level(20);
    CHECK_EQ(g_dos.fail_level(), 20u);
    CHECK_EQ(r.get32(cli + cli_FailLevel), 20u);

    g_dos.set_return_code(5);
    CHECK_EQ(g_dos.last_return_code(), 5u);
    CHECK_EQ(r.get32(cli + cli_ReturnCode), 5u);

    g_dos.set_last_error(ERROR_OBJECT_WRONG_TYPE);
    CHECK_EQ(g_dos.last_error(), ERROR_OBJECT_WRONG_TYPE);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_WRONG_TYPE);
    CHECK_EQ(r.get32(cli + cli_Result2), ERROR_OBJECT_WRONG_TYPE);
}

void leaked_match_anchor_is_reclaimed_after_command() {
    auto build_leak = [](int mode) {
        Asm a;
        a.open_dos();
        a.address(1, "pat").move_l(kData + 0x200, 2).dos(dos_lvo::MatchFirst).store_d0(kOut);
        if (mode == 0) {
            a.moveq(0, 0).rts();
        } else if (mode == 1) {
            a.moveq(5, 1).dos(dos_lvo::Exit);
        } else if (mode == 2) {
            a.op({0x2038, 0x0001});
        } else {
            a.label("spin").op({0x60FE});
        }
        a.string("pat", "C:#?");
        return hunk_file(a.build());
    };
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/LeakMatch", build_leak(0)});
    files.push_back({"C/LeakExit", build_leak(1)});
    files.push_back({"C/LeakFault", build_leak(2)});
    files.push_back({"C/LeakBudget", build_leak(3)});
    Rig r(files);

    const auto before = r.chunks();
    const u32 avail_before = exec_call(r, exec_lvo::AvailMem, 0, MEMF_PUBLIC);
    const u32 anchor = kData + 0x200;

    for (u32 i = 0; i < 9; ++i) {
        clear_anchor(r, anchor, 64);
        u32 result = 1;
        CHECK(g_dos.run_command("C:LeakMatch", "", result, kBlocks));
        CHECK_EQ(result, 0u);
        CHECK_EQ(r.get32(kOut), 0u);
        CHECK_EQ(exec_call(r, exec_lvo::AvailMem, 0, MEMF_PUBLIC), avail_before);
        CHECK(r.chunks() == before);
    }

    // Reclaim works on Exit, fault and budget exhaustion too.
    u32 result = 0;
    clear_anchor(r, anchor, 64);
    CHECK(g_dos.run_command("C:LeakExit", "", result, kBlocks));
    CHECK_EQ(result, 5u);
    CHECK_EQ(exec_call(r, exec_lvo::AvailMem, 0, MEMF_PUBLIC), avail_before);
    CHECK(r.chunks() == before);

    clear_anchor(r, anchor, 64);
    CHECK(!g_dos.run_command("C:LeakFault", "", result, kBlocks));
    CHECK_EQ(r.cpu().exit, ExitReason::AddressError);
    r.cpu().exit = ExitReason::None;
    CHECK_EQ(exec_call(r, exec_lvo::AvailMem, 0, MEMF_PUBLIC), avail_before);
    CHECK(r.chunks() == before);

    clear_anchor(r, anchor, 64);
    CHECK(!g_dos.run_command("C:LeakBudget", "", result, 100));
    CHECK_EQ(r.cpu().exit, ExitReason::Budget);
    r.cpu().exit = ExitReason::None;
    CHECK_EQ(exec_call(r, exec_lvo::AvailMem, 0, MEMF_PUBLIC), avail_before);
    CHECK(r.chunks() == before);

    clear_anchor(r, anchor, 64);
    r.str(kData, "C:#?");
    CHECK_EQ(r.call(dos_lvo::MatchFirst, kData, anchor), 0u);
    r.call(dos_lvo::MatchEnd, anchor);
    CHECK_EQ(exec_call(r, exec_lvo::AvailMem, 0, MEMF_PUBLIC), avail_before);
    CHECK(r.chunks() == before);
}

// A command ended before its FreeArgs, as the system monitor ends one,
// leaves nothing of what ReadArgs made. One that returns without FreeArgs
// keeps its arguments, and a later command's end leaves them alone.
void read_args_of_an_ended_command_are_freed() {
    Asm spin;
    spin.open_dos().move_l(kTemplate, 1).move_l(kArray, 2).moveq(0, 3).dos(dos_lvo::ReadArgs);
    spin.store_d0(kOut).label("spin").op({0x60FE});
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/ArgsSpin", hunk_file(spin.build())});
    Rig r(files);
    r.str(kTemplate, "NAME");

    const auto before = r.chunks();
    const u32 avail_before = exec_call(r, exec_lvo::AvailMem, 0, MEMF_PUBLIC);
    u32 result = 0;
    for (u32 i = 0; i < 3; ++i) {
        r.put32(kOut, 0);
        CHECK(!g_dos.run_command("C:ArgsSpin", "file", result, 100));
        CHECK_EQ(r.cpu().exit, ExitReason::Budget);
        r.cpu().exit = ExitReason::None;
        CHECK(r.get32(kOut) != 0);
        CHECK_EQ(exec_call(r, exec_lvo::AvailMem, 0, MEMF_PUBLIC), avail_before);
        CHECK(r.chunks() == before);
    }

    CHECK(g_dos.run_command("C:Args", "kept", result, kBlocks));
    const u32 kept = r.get32(kOut);
    const u32 kept_name = r.get32(kArray);
    CHECK(kept != 0);
    CHECK(r.read_str(kept_name) == "kept");
    CHECK(!g_dos.run_command("C:ArgsSpin", "other", result, 100));
    r.cpu().exit = ExitReason::None;
    CHECK(r.read_str(kept_name) == "kept");
    r.call(dos_lvo::FreeArgs, kept);
    CHECK(!logged_containing("which ReadArgs did not return"));
    CHECK_EQ(exec_call(r, exec_lvo::AvailMem, 0, MEMF_PUBLIC), avail_before);
    CHECK(r.chunks() == before);
}

void leaked_lock_and_file_are_reclaimed() {
    auto build_leak = [](bool exit_via_dos) {
        Asm a;
        a.open_dos();
        a.address(1, "f").move_l(MODE_OLDFILE, 2).dos(dos_lvo::Open).store_d0(kOut);
        a.address(1, "f").move_l(MODE_OLDFILE, 2).dos(dos_lvo::Open).store_d0(kOut + 4);
        a.address(1, "d1").move_l(SHARED_LOCK, 2).dos(dos_lvo::Lock).store_d0(kOut + 8);
        a.address(1, "d2").move_l(SHARED_LOCK, 2).dos(dos_lvo::Lock).store_d0(kOut + 12);
        a.address(1, "d3").move_l(SHARED_LOCK, 2).dos(dos_lvo::Lock).store_d0(kOut + 16);
        a.address(1, "aname").from_d0(2).dos(dos_lvo::AssignLock);
        if (exit_via_dos) {
            a.moveq(0, 1).dos(dos_lvo::Exit);
        } else {
            a.moveq(0, 0).rts();
        }
        a.string("f", "C:Echo").string("d1", "C:").string("d2", "S:").string("d3", "DEVS:");
        a.string("aname", "CMDASS");
        return hunk_file(a.build());
    };
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/LeakRes", build_leak(false)});
    files.push_back({"C/LeakResExit", build_leak(true)});
    Rig r(files);

    // Hold a shell file handle, a shell lock and an assign before the command.
    r.str(kData, "C:Echo");
    const u32 shell_fh = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK(shell_fh != 0);
    r.str(kData, "C:");
    const u32 shell_lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(shell_lock != 0);
    r.str(kData, "S:");
    const u32 ass_lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(ass_lock != 0);
    r.str(kData, "MYASS");
    CHECK_EQ(r.call(dos_lvo::AssignLock, kData, ass_lock), DOSTRUE);

    for (const char* cmd : {"C:LeakRes", "C:LeakResExit"}) {
        u32 result = 1;
        CHECK(g_dos.run_command(cmd, "", result, kBlocks));
        CHECK_EQ(result, 0u);
        const u32 fh1 = r.get32(kOut);
        const u32 fh2 = r.get32(kOut + 4);
        const u32 l1 = r.get32(kOut + 8);
        const u32 l2 = r.get32(kOut + 12);
        CHECK(fh1 != 0 && fh2 != 0 && l1 != 0 && l2 != 0);
        CHECK_EQ(r.call(dos_lvo::Close, fh1), DOSFALSE);
        CHECK_EQ(r.call(dos_lvo::Close, fh2), DOSFALSE);
        CHECK_EQ(r.call(dos_lvo::DupLock, l1), 0u);
        CHECK_EQ(r.io_err(), ERROR_INVALID_LOCK);
        CHECK_EQ(r.call(dos_lvo::DupLock, l2), 0u);
        CHECK_EQ(r.io_err(), ERROR_INVALID_LOCK);
    }

    // Shell's own handle, shell's lock and both assigns stay valid.
    CHECK_EQ(r.call(dos_lvo::Read, shell_fh, kData + 0x100, 4), 4u);
    const std::vector<u8> echo = echo_bytes();
    CHECK(r.bytes(kData + 0x100, 4) == std::vector<u8>(echo.begin(), echo.begin() + 4));
    const u32 dup = r.call(dos_lvo::DupLock, shell_lock);
    CHECK(dup != 0);
    r.call(dos_lvo::UnLock, dup);
    r.str(kData, "MYASS:Startup-Sequence");
    const u32 my_l = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(my_l != 0);
    r.call(dos_lvo::UnLock, my_l);
    r.str(kData, "CMDASS:Sub/Deep");
    const u32 cmd_l = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(cmd_l != 0);
    r.call(dos_lvo::UnLock, cmd_l);

    // The command's handles are free again.
    r.str(kData, "C:Echo");
    std::vector<u32> handles;
    for (u32 i = 1; i < 16; ++i) {
        const u32 fh = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
        CHECK(fh != 0);
        handles.push_back(fh);
    }
    for (u32 fh : handles) {
        r.call(dos_lvo::Close, fh);
    }
    r.call(dos_lvo::Close, shell_fh);
    r.call(dos_lvo::UnLock, shell_lock);
    r.str(kData, "MYASS");
    r.call(dos_lvo::AssignLock, kData, 0);
    r.str(kData, "CMDASS");
    r.call(dos_lvo::AssignLock, kData, 0);
}

void current_dir_restored_after_command() {
    auto build_chdir = [](int mode) {
        Asm a;
        a.open_dos();
        a.address(1, "dir").move_l(SHARED_LOCK, 2).dos(dos_lvo::Lock).store_d0(kOut);
        a.from_d0(1).dos(dos_lvo::CurrentDir).store_d0(kOut + 4);
        if (mode == 0) {
            a.moveq(0, 0).rts();
        } else if (mode == 1) {
            a.moveq(3, 1).dos(dos_lvo::Exit);
        } else {
            a.op({0x2038, 0x0001});
        }
        a.string("dir", ":Devs/Sub");
        return hunk_file(a.build());
    };
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/ChDirRet", build_chdir(0)});
    files.push_back({"C/ChDirExit", build_chdir(1)});
    files.push_back({"C/ChDirFault", build_chdir(2)});
    Rig r(files);

    u32 err = 0;
    CHECK(g_dos.change_dir("S", err));
    const u32 before_dir = r.get32(r.proc() + pr_CurrentDir);
    CHECK(before_dir != 0);

    u32 result = 1;
    CHECK(g_dos.run_command("C:ChDirRet", "", result, kBlocks));
    CHECK_EQ(result, 0u);
    CHECK_EQ(r.get32(kOut + 4), before_dir);
    CHECK_EQ(r.get32(r.proc() + pr_CurrentDir), before_dir);
    CHECK_EQ(r.call(dos_lvo::DupLock, r.get32(kOut)), 0u);
    CHECK_EQ(r.io_err(), ERROR_INVALID_LOCK);

    CHECK(g_dos.run_command("C:ChDirExit", "", result, kBlocks));
    CHECK_EQ(result, 3u);
    CHECK_EQ(r.get32(r.proc() + pr_CurrentDir), before_dir);

    CHECK(!g_dos.run_command("C:ChDirFault", "", result, kBlocks));
    CHECK_EQ(r.cpu().exit, ExitReason::AddressError);
    r.cpu().exit = ExitReason::None;
    CHECK_EQ(r.get32(r.proc() + pr_CurrentDir), before_dir);

    r.str(kData, "Startup-Sequence");
    const u32 fh = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK(fh != 0);
    r.call(dos_lvo::Close, fh);
}

void many_locks_with_assigns_and_path() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"D1/D2/D3/D4/D5/D6/D7/Leaf", text("ok")});
    Rig r(files);

    u32 err = 0;
    const char* path_dirs[] = {
        "D1", "D1/D2", "D1/D2/D3", "D1/D2/D3/D4", "D1/D2/D3/D4/D5", "D1/D2/D3/D4/D5/D6",
        "D1/D2/D3/D4/D5/D6/D7", "C:",
    };
    for (const char* dir : path_dirs) {
        CHECK(g_dos.path_add(dir, err));
    }

    for (u32 i = 0; i < 10; ++i) {
        r.str(kData, "D1");
        const u32 lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
        CHECK(lock != 0);
        const std::string name = "ASS" + std::to_string(i);
        r.str(kData + 0x40, name);
        CHECK_EQ(r.call(dos_lvo::AssignLock, kData + 0x40, lock), DOSTRUE);
    }

    CHECK(g_dos.change_dir("D1", err));

    std::vector<u32> extra;
    r.str(kData, "DF0:C");
    for (u32 i = 0; i < 10; ++i) {
        const u32 lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
        CHECK(lock != 0);
        extra.push_back(lock);
    }

    const u32 anchor = kData + 0x200;
    clear_anchor(r, anchor, 128);
    r.str(kData, "DF0:D1");
    CHECK_EQ(r.call(dos_lvo::MatchFirst, kData, anchor), 0u);
    for (u32 lvl = 1; lvl <= 7; ++lvl) {
        r.put8(anchor + ap_Flags, r.get8(anchor + ap_Flags) | APF_DODIR);
        CHECK_EQ(r.call(dos_lvo::MatchNext, anchor), 0u);
    }
    CHECK(read_fib(r, anchor + ap_Info).name == "Leaf");
    CHECK(r.read_str(anchor + ap_Buf) == "DF0:D1/D2/D3/D4/D5/D6/D7/Leaf");
    r.call(dos_lvo::MatchEnd, anchor);

    for (u32 lock : extra) {
        r.call(dos_lvo::UnLock, lock);
    }
    for (u32 i = 0; i < 10; ++i) {
        r.str(kData + 0x40, "ASS" + std::to_string(i));
        CHECK_EQ(r.call(dos_lvo::AssignLock, kData + 0x40, 0), DOSTRUE);
    }
    g_dos.path_reset();
}

// Adding a directory that is already in the path keeps one entry; removing
// one unlinks it from cli_CommandDir and frees its node and lock.
void path_add_duplicate_and_remove() {
    Rig r;
    const u32 avail_before = exec_call(r, exec_lvo::AvailMem, 0, MEMF_PUBLIC);
    u32 err = 0;
    CHECK(g_dos.path_add("S", err));
    CHECK(g_dos.path_add("Devs", err));
    CHECK(g_dos.path_add("s:", err));
    CHECK_EQ(g_dos.path_count(), 2u);
    CHECK(g_dos.path_remove("S:", err));
    CHECK_EQ(g_dos.path_count(), 1u);
    char name[128];
    CHECK(g_dos.path_name(0, name, sizeof name));
    CHECK(std::string(name) == "HombreTest:Devs");
    const u32 cli = r.call(dos_lvo::Cli);
    const u32 first = r.get32(cli + cli_CommandDir) << 2;
    CHECK(first != 0);
    CHECK_EQ(r.get32(first), 0u);
    CHECK(!g_dos.path_remove("C", err));
    CHECK_EQ(err, ERROR_OBJECT_NOT_FOUND);
    g_dos.path_reset();
    CHECK_EQ(exec_call(r, exec_lvo::AvailMem, 0, MEMF_PUBLIC), avail_before);
}

void find_command_order() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Tool", hello_command()});
    files.push_back({"DirA/Tool", hello_command()});
    files.push_back({"DirB/Tool", hello_command()});
    files.push_back({"C/PathWin", hello_command()});
    files.push_back({"DirB/PathWin", hello_command()});
    files.push_back({"DirA/OrderWin", hello_command()});
    files.push_back({"DirB/OrderWin", hello_command()});
    files.push_back({"C/OnlyC", hello_command()});
    Rig r(files);

    char out[128];
    CHECK(g_dos.find_command("Tool", out, sizeof out));
    CHECK(std::string(out) == "C:Tool");
    CHECK(g_dos.find_command("DirB/Tool", out, sizeof out));
    CHECK(std::string(out) == "DirB/Tool");
    CHECK(g_dos.find_command("C:Tool", out, sizeof out));
    CHECK(std::string(out) == "C:Tool");

    u32 err = 0;
    CHECK(g_dos.path_add("DirB", err));
    CHECK(g_dos.path_add("DirA", err));
    CHECK(g_dos.find_command("PathWin", out, sizeof out));
    CHECK(std::string(out) == "HombreTest:DirB/PathWin");
    CHECK(g_dos.find_command("OrderWin", out, sizeof out));
    CHECK(std::string(out) == "HombreTest:DirB/OrderWin");
    CHECK(g_dos.find_command("OnlyC", out, sizeof out));
    CHECK(std::string(out) == "C:OnlyC");

    // Current directory beats both the path list and C:.
    CHECK(g_dos.change_dir("DirA", err));
    CHECK(g_dos.find_command("Tool", out, sizeof out));
    CHECK(std::string(out) == "Tool");

    g_dos.path_reset();
    CHECK(g_dos.find_command("Tool", out, sizeof out));
    CHECK(std::string(out) == "Tool");

    CHECK(g_dos.change_dir(":", err));
    CHECK(g_dos.find_command("Tool", out, sizeof out));
    CHECK(std::string(out) == "C:Tool");
}

void name_from_lock_uses_disk_case() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Dir/File", text("hi")});
    Rig r(files);
    const u32 buf = kData + 0x200;
    const u32 fib = kData + 0x300;

    r.str(kData, "c:dir");
    const u32 dir_lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(dir_lock != 0);
    CHECK_EQ(r.call(dos_lvo::NameFromLock, dir_lock, buf, 64), DOSTRUE);
    CHECK(r.read_str(buf) == "HombreTest:C/Dir");
    CHECK_EQ(r.call(dos_lvo::Examine, dir_lock, fib), DOSTRUE);
    CHECK(read_fib(r, fib).name == "Dir");
    r.call(dos_lvo::UnLock, dir_lock);

    r.str(kData, "df0:c/dir/file");
    const u32 file_lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(file_lock != 0);
    CHECK_EQ(r.call(dos_lvo::NameFromLock, file_lock, buf, 64), DOSTRUE);
    CHECK(r.read_str(buf) == "HombreTest:C/Dir/File");
    r.call(dos_lvo::UnLock, file_lock);

    r.str(kData, "hombretest:devs/sub/deep");
    const u32 deep_lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(deep_lock != 0);
    CHECK_EQ(r.call(dos_lvo::NameFromLock, deep_lock, buf, 64), DOSTRUE);
    CHECK(r.read_str(buf) == "HombreTest:Devs/Sub/Deep");
    r.call(dos_lvo::UnLock, deep_lock);

    r.str(kData, "c:dir/file");
    const u32 fh = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK(fh != 0);
    CHECK_EQ(r.call(dos_lvo::NameFromFH, fh, buf, 64), DOSTRUE);
    CHECK(r.read_str(buf) == "HombreTest:C/Dir/File");
    r.call(dos_lvo::Close, fh);

    const u32 port = r.call(dos_lvo::GetFileSysTask);
    const u32 bstr = kData + 0x100;
    put_bstr_at(r, bstr, "c/dir");
    const u32 pkt_lock =
        r.call(dos_lvo::DoPkt, port, ACTION_LOCATE_OBJECT, 0, bstr >> 2, SHARED_LOCK);
    CHECK(pkt_lock != 0);
    CHECK_EQ(r.call(dos_lvo::NameFromLock, pkt_lock, buf, 64), DOSTRUE);
    CHECK(r.read_str(buf) == "HombreTest:C/Dir");
    r.call(dos_lvo::UnLock, pkt_lock);

    u32 err = 0;
    CHECK(g_dos.change_dir("c/dir", err));
    char cwd[64];
    CHECK(g_dos.current_dir_name(cwd, sizeof cwd));
    CHECK(std::string(cwd) == "HombreTest:C/Dir");
    CHECK(g_dos.change_dir(":", err));

    const u32 anchor = kData + 0x500;
    clear_anchor(r, anchor, 64);
    r.str(kData, "c:dir/#?");
    CHECK_EQ(r.call(dos_lvo::MatchFirst, kData, anchor), 0u);
    const u32 cur = r.get32(anchor + ap_Current);
    CHECK_EQ(r.call(dos_lvo::NameFromLock, r.get32(cur + an_Lock), buf, 64), DOSTRUE);
    CHECK(r.read_str(buf) == "HombreTest:C/Dir");
    CHECK(read_fib(r, anchor + ap_Info).name == "File");
    r.call(dos_lvo::MatchEnd, anchor);

    r.str(kData, "LATE");
    r.str(kData + 0x40, "SYS:c/dir");
    CHECK_EQ(r.call(dos_lvo::AssignLate, kData, kData + 0x40), DOSTRUE);
    r.str(kData + 0x80, "LATE:file");
    const u32 late_lock = r.call(dos_lvo::Lock, kData + 0x80, SHARED_LOCK);
    CHECK(late_lock != 0);
    CHECK_EQ(r.call(dos_lvo::NameFromLock, late_lock, buf, 64), DOSTRUE);
    CHECK(r.read_str(buf) == "HombreTest:C/Dir/File");
    r.call(dos_lvo::UnLock, late_lock);
    r.str(kData, "LATE");
    CHECK_EQ(r.call(dos_lvo::AssignLock, kData, 0), DOSTRUE);
}

void match_first_sets_d0_on_failure() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"D1/D2/D3/D4/D5/D6/D7/D8/Leaf", text("ok")});
    Rig r(files);

    const u32 anchor = kData + 0x200;
    clear_anchor(r, anchor, 128);
    r.str(kData, "D1");
    CHECK_EQ(r.call(dos_lvo::MatchFirst, kData, anchor), 0u);
    for (u32 lvl = 1; lvl <= 7; ++lvl) {
        r.put8(anchor + ap_Flags, r.get8(anchor + ap_Flags) | APF_DODIR);
        CHECK_EQ(r.call(dos_lvo::MatchNext, anchor), 0u);
    }
    // Exceeding kMaxAnchorDepth fails and sets D0 to ERROR_TOO_MANY_LEVELS.
    r.put8(anchor + ap_Flags, r.get8(anchor + ap_Flags) | APF_DODIR);
    r.cpu().d[0] = 0;
    CHECK_EQ(r.call(dos_lvo::MatchNext, anchor), ERROR_TOO_MANY_LEVELS);
    CHECK_EQ(r.io_err(), ERROR_TOO_MANY_LEVELS);
    r.call(dos_lvo::MatchEnd, anchor);

    struct FailCase {
        const char* pat;
        u16 buf_len;
        u32 expected;
    };
    const FailCase cases[] = {
        {"C:Missing", 64, ERROR_OBJECT_NOT_FOUND},
        {"NoDir/#?", 64, ERROR_DIR_NOT_FOUND},
        {"C:NoSuch#?", 64, ERROR_NO_MORE_ENTRIES},
        {"S:#?", 2, ERROR_BUFFER_OVERFLOW},
        {"(", 64, ERROR_BAD_TEMPLATE},
    };
    for (const FailCase& c : cases) {
        clear_anchor(r, anchor, c.buf_len);
        r.str(kData, c.pat);
        r.cpu().d[0] = 0;
        CHECK_EQ(r.call(dos_lvo::MatchFirst, kData, anchor), c.expected);
        CHECK_EQ(r.io_err(), c.expected);
    }

    // No memory for a lock in alloc_achain_node sets APF_NOMEMERR and D0.
    std::vector<u32> locks;
    r.str(kData, "C:");
    const FailingMemory none(0);
    for (u32 i = 0; i < Dos::kBlockLocks; ++i) {
        const u32 l = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
        if (l == 0) {
            break;
        }
        locks.push_back(l);
    }
    clear_anchor(r, anchor, 64);
    r.str(kData, "C:#?");
    r.cpu().d[0] = 0;
    CHECK_EQ(r.call(dos_lvo::MatchFirst, kData, anchor), ERROR_NO_FREE_STORE);
    CHECK((r.get8(anchor + ap_Flags) & APF_NOMEMERR) != 0);
    CHECK_EQ(r.io_err(), ERROR_NO_FREE_STORE);
    for (u32 l : locks) {
        r.call(dos_lvo::UnLock, l);
    }
}

void ram_volume_read_operations() {
    Rig r;
    RamFs& ram = g_dos.ram();

    u32 dir = RamFs::kNone;
    u32 sub_file = RamFs::kNone;
    u32 top_file = RamFs::kNone;
    CHECK_EQ(ram.create_dir(0, "Dir", dir), 0u);
    CHECK_EQ(ram.create_file(dir, "File", sub_file), 0u);
    CHECK_EQ(ram.create_file(0, "Top", top_file), 0u);

    const std::string payload = "hello from ram disk!";
    CHECK_EQ(ram.write(sub_file, 0, reinterpret_cast<const u8*>(payload.data()),
                       static_cast<u32>(payload.size())),
             0u);
    CHECK_EQ(ram.set_protection(sub_file, 0x03), 0u);
    CHECK_EQ(ram.set_comment(sub_file, "ram note"), 0u);
    CHECK_EQ(ram.set_date(sub_file, 123, 456, 789), 0u);

    const u32 fib = kData + 0x400;
    const u32 buf = kData + 0x600;

    // Lock("RAM:") + Examine -> name "Ram Disk", DirEntryType 1.
    r.str(kData, "RAM:");
    const u32 ram_root = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(ram_root != 0);
    CHECK_EQ(r.call(dos_lvo::Examine, ram_root, fib), DOSTRUE);
    const Fib root_fib = read_fib(r, fib);
    CHECK(root_fib.name == "Ram Disk");
    CHECK_EQ(root_fib.type, static_cast<i32>(ST_ROOT));
    CHECK_EQ(as_signed(r.get32(fib + fib_EntryType)), static_cast<i32>(ST_ROOT));
    CHECK_EQ(r.call(dos_lvo::NameFromLock, ram_root, buf, 64), DOSTRUE);
    CHECK(r.read_str(buf) == "Ram Disk:");

    // ExNext lists RAM root children in order, then ERROR_NO_MORE_ENTRIES.
    std::vector<std::string> root_children;
    while (r.call(dos_lvo::ExNext, ram_root, fib) == DOSTRUE) {
        root_children.push_back(read_fib(r, fib).name);
    }
    CHECK_EQ(r.io_err(), ERROR_NO_MORE_ENTRIES);
    CHECK(root_children == (std::vector<std::string>{"T", "Env", "Clipboards", "Dir", "Top"}));

    // ParentDir of RAM root -> 0 with IoErr 0.
    r.set_io_err(ERROR_OBJECT_NOT_FOUND);
    CHECK_EQ(r.call(dos_lvo::ParentDir, ram_root), 0u);
    CHECK_EQ(r.io_err(), 0u);

    // Lock("Ram Disk:Dir/File") case-insensitive + Examine metadata + NameFromLock + ParentDir.
    r.str(kData, "ram disk:dir/file");
    const u32 file_lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(file_lock != 0);
    CHECK_EQ(r.call(dos_lvo::Examine, file_lock, fib), DOSTRUE);
    const Fib file_fib = read_fib(r, fib);
    CHECK(file_fib.name == "File");
    CHECK_EQ(file_fib.type, static_cast<i32>(ST_FILE));
    CHECK_EQ(file_fib.size, payload.size());
    CHECK_EQ(file_fib.blocks, 1u);
    CHECK_EQ(r.get32(fib + fib_Protection), 0x03u);
    CHECK(r.read_str(fib + fib_Comment) == "ram note");
    CHECK_EQ(r.get32(fib + fib_DateStamp + ds_Days), 123u);
    CHECK_EQ(r.get32(fib + fib_DateStamp + ds_Minute), 456u);
    CHECK_EQ(r.get32(fib + fib_DateStamp + ds_Tick), 789u);
    CHECK_EQ(r.call(dos_lvo::NameFromLock, file_lock, buf, 64), DOSTRUE);
    CHECK(r.read_str(buf) == "Ram Disk:Dir/File");

    const u32 parent = r.call(dos_lvo::ParentDir, file_lock);
    CHECK(parent != 0);
    CHECK_EQ(r.call(dos_lvo::NameFromLock, parent, buf, 64), DOSTRUE);
    CHECK(r.read_str(buf) == "Ram Disk:Dir");
    CHECK_EQ(r.call(dos_lvo::Examine, parent, fib), DOSTRUE);
    CHECK_EQ(read_fib(r, fib).type, static_cast<i32>(ST_USERDIR));
    CHECK_EQ(r.call(dos_lvo::SameLock, file_lock, parent), LOCK_SAME_VOLUME);

    // Open MODE_OLDFILE + Read + live size after writing more via ram().
    r.str(kData, "RAM:Dir/File");
    const u32 fh = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK(fh != 0);
    CHECK_EQ(r.call(dos_lvo::NameFromFH, fh, buf, 64), DOSTRUE);
    CHECK(r.read_str(buf) == "Ram Disk:Dir/File");
    CHECK_EQ(r.call(dos_lvo::Read, fh, buf, 5), 5u);
    CHECK(std::string(reinterpret_cast<const char*>(r.bytes(buf, 5).data()), 5) == "hello");

    const std::string extra = "+more";
    CHECK_EQ(ram.write(sub_file, static_cast<u32>(payload.size()),
                       reinterpret_cast<const u8*>(extra.data()), static_cast<u32>(extra.size())),
             0u);
    CHECK_EQ(as_signed(r.call(dos_lvo::Seek, fh, 0, OFFSET_END)), 5);
    CHECK_EQ(as_signed(r.call(dos_lvo::Seek, fh, -5, OFFSET_END)),
             static_cast<i32>(payload.size() + extra.size()));
    CHECK_EQ(r.call(dos_lvo::Read, fh, buf, 16), extra.size());
    CHECK(std::string(reinterpret_cast<const char*>(
                          r.bytes(buf, static_cast<u32>(extra.size())).data()),
                      extra.size()) == extra);
    r.call(dos_lvo::Close, fh);

    // CurrentDir on a RAM lock -> relative Lock("x") and Lock(":") -> RAM root.
    const u32 prev_cd = r.call(dos_lvo::CurrentDir, parent);
    CHECK_EQ(prev_cd, 0u);
    r.str(kData, "file");
    const u32 rel = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(rel != 0);
    CHECK_EQ(r.call(dos_lvo::SameLock, rel, file_lock), LOCK_SAME);
    r.call(dos_lvo::UnLock, rel);
    r.str(kData, ":");
    const u32 colon_root = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(colon_root != 0);
    CHECK_EQ(r.call(dos_lvo::SameLock, colon_root, ram_root), LOCK_SAME);
    r.call(dos_lvo::UnLock, colon_root);

    // ACTION_CURRENT_VOLUME reflects RAM when CurrentDir is on RAM.
    const u32 port = r.call(dos_lvo::GetFileSysTask);
    const u32 head = r.call(dos_lvo::LockDosList, LDF_VOLUMES | LDF_READ);
    r.str(kData, "Ram Disk");
    const u32 ram_vol_node = r.call(dos_lvo::FindDosEntry, head, kData, LDF_VOLUMES);
    CHECK(ram_vol_node != 0);
    CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_CURRENT_VOLUME), ram_vol_node >> 2);
    r.call(dos_lvo::UnLockDosList, LDF_VOLUMES | LDF_READ);
    r.call(dos_lvo::CurrentDir, prev_cd);

    // Info on RAM lock -> ID_VALIDATED, 512 bytes/block, Ram Disk volume node.
    const u32 id = kData + 0x800;
    CHECK_EQ(r.call(dos_lvo::Info, ram_root, id), DOSTRUE);
    CHECK_EQ(r.get32(id + id_DiskState), ID_VALIDATED);
    CHECK_EQ(r.get32(id + id_BytesPerBlock), 512u);
    CHECK_EQ(r.get32(id + id_DiskType), ID_DOS_DISK);
    CHECK_EQ(r.get32(id + id_UnitNumber), 0u);
    CHECK(r.get32(id + id_NumBlocks) >= 1u);
    CHECK_EQ(r.get32(id + id_NumBlocksUsed), r.get32(id + id_NumBlocks));
    CHECK_EQ(r.get32(id + id_VolumeNode), ram_vol_node >> 2);

    // Assigns pointing into RAM work.
    r.str(kData, "T");
    CHECK_EQ(r.call(dos_lvo::AssignLock, kData, parent), DOSTRUE);
    r.str(kData + 0x40, "T:File");
    const u32 t_lock = r.call(dos_lvo::Lock, kData + 0x40, SHARED_LOCK);
    CHECK(t_lock != 0);
    CHECK_EQ(r.call(dos_lvo::SameLock, t_lock, file_lock), LOCK_SAME);
    r.call(dos_lvo::UnLock, t_lock);
    r.str(kData, "T");
    CHECK_EQ(r.call(dos_lvo::AssignLock, kData, 0), DOSTRUE);

    // SameLock RAM vs ADF with equal keys -> LOCK_DIFFERENT.
    CHECK_EQ(r.call(dos_lvo::Examine, 0, fib), DOSTRUE);
    const u32 adf_root_key = r.get32(fib + fib_DiskKey);
    CHECK(adf_root_key < RamFs::kMaxNodes);
    u32 dummy = RamFs::kNone;
    while (ram.used_nodes() < adf_root_key) {
        char name[16];
        std::snprintf(name, sizeof name, "k%u", ram.used_nodes());
        CHECK_EQ(ram.create_file(0, name, dummy), 0u);
    }
    CHECK_EQ(dummy + 1, adf_root_key);
    r.str(kData, std::string("RAM:") + ram.node(dummy).name);
    const u32 same_key_ram = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(same_key_ram != 0);
    CHECK_EQ(r.call(dos_lvo::Examine, same_key_ram, fib), DOSTRUE);
    CHECK_EQ(r.get32(fib + fib_DiskKey), adf_root_key);
    CHECK_EQ(r.call(dos_lvo::SameLock, same_key_ram, 0), LOCK_DIFFERENT);
    r.call(dos_lvo::UnLock, same_key_ram);

    r.call(dos_lvo::UnLock, file_lock);
    r.call(dos_lvo::UnLock, ram_root);
}

void ram_dos_list_match_and_exall() {
    Rig r;
    RamFs& ram = g_dos.ram();
    u32 d1 = RamFs::kNone;
    u32 f1 = RamFs::kNone;
    u32 f2 = RamFs::kNone;
    CHECK_EQ(ram.create_dir(0, "Alpha", d1), 0u);
    CHECK_EQ(ram.create_file(0, "Beta", f1), 0u);
    CHECK_EQ(ram.create_file(d1, "Inner", f2), 0u);
    const u8 bytes[4] = {'t', 'e', 's', 't'};
    CHECK_EQ(ram.write(f1, 0, bytes, sizeof bytes), 0u);
    CHECK_EQ(ram.set_protection(f1, 0x05), 0u);
    CHECK_EQ(ram.set_comment(f1, "beta comment"), 0u);
    CHECK_EQ(ram.set_date(f1, 50, 60, 70), 0u);

    // DosList walk with LDF_VOLUMES finds both volumes.
    const u32 head = r.call(dos_lvo::LockDosList, LDF_VOLUMES | LDF_READ);
    std::vector<std::string> volumes;
    u32 cur = head;
    for (u32 i = 0; i < 16; ++i) {
        cur = r.call(dos_lvo::NextDosEntry, cur, LDF_VOLUMES);
        if (cur == 0) {
            break;
        }
        volumes.push_back(r.read_bstr(r.get32(cur + dol_Name)));
    }
    CHECK(volumes == (std::vector<std::string>{"HombreTest", "Ram Disk"}));
    r.call(dos_lvo::UnLockDosList, LDF_VOLUMES | LDF_READ);

    // MatchFirst("RAM:#?") lists RAM entries.
    const u32 anchor = kData + 0x200;
    clear_anchor(r, anchor, 64);
    r.str(kData, "RAM:#?");
    CHECK_EQ(r.call(dos_lvo::MatchFirst, kData, anchor), 0u);
    std::vector<std::string> matched;
    matched.push_back(read_fib(r, anchor + ap_Info).name);
    while (r.call(dos_lvo::MatchNext, anchor) == 0u) {
        matched.push_back(read_fib(r, anchor + ap_Info).name);
    }
    CHECK_EQ(r.io_err(), ERROR_NO_MORE_ENTRIES);
    CHECK(matched == (std::vector<std::string>{"T", "Env", "Clipboards", "Alpha", "Beta"}));
    r.call(dos_lvo::MatchEnd, anchor);

    // ExAll on RAM root with ED_COMMENT.
    r.str(kData, "RAM:");
    const u32 ram_lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(ram_lock != 0);
    const u32 eac = r.call(dos_lvo::AllocDosObject, DOS_EXALLCONTROL, 0);
    CHECK(eac != 0);
    const u32 ex_buf = kData + 0x400;
    CHECK_EQ(r.call(dos_lvo::ExAll, ram_lock, ex_buf, 512, ED_COMMENT, eac), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_NO_MORE_ENTRIES);
    CHECK_EQ(r.get32(eac + eac_Entries), 5u);

    std::vector<std::string> ex_names;
    u32 alpha_node = 0;
    u32 beta_node = 0;
    for (u32 cur = ex_buf, i = 0; i < 5 && cur != 0; ++i, cur = r.get32(cur + ed_Next)) {
        const std::string name = r.read_str(r.get32(cur + ed_Name));
        ex_names.push_back(name);
        if (name == "Alpha") {
            alpha_node = cur;
        } else if (name == "Beta") {
            beta_node = cur;
        }
    }
    CHECK(ex_names == (std::vector<std::string>{"T", "Env", "Clipboards", "Alpha", "Beta"}));
    CHECK(alpha_node != 0);
    CHECK_EQ(as_signed(r.get32(alpha_node + ed_Type)), static_cast<i32>(ST_USERDIR));
    CHECK(beta_node != 0);
    CHECK_EQ(r.get32(beta_node + ed_Next), 0u);
    CHECK_EQ(as_signed(r.get32(beta_node + ed_Type)), static_cast<i32>(ST_FILE));
    CHECK_EQ(r.get32(beta_node + ed_Size), 4u);
    CHECK_EQ(r.get32(beta_node + ed_Prot), 0x05u);
    CHECK_EQ(r.get32(beta_node + ed_Days), 50u);
    CHECK_EQ(r.get32(beta_node + ed_Mins), 60u);
    CHECK_EQ(r.get32(beta_node + ed_Ticks), 70u);
    CHECK(r.read_str(r.get32(beta_node + ed_Comment)) == "beta comment");

    r.call(dos_lvo::ExAllEnd, ram_lock, ex_buf, 512, ED_COMMENT, eac);
    r.call(dos_lvo::FreeDosObject, DOS_EXALLCONTROL, eac);
    r.call(dos_lvo::UnLock, ram_lock);
}

void ram_deep_paths_stay_valid() {
    Rig r;
    const u32 buf = kData + 0x200;

    // A chain deeper than 64 directories keeps a correct name.
    std::string path = "RAM:a";
    for (u32 i = 0; i < 70; ++i) {
        r.str(kData, path.c_str());
        const u32 lock = r.call(dos_lvo::CreateDir, kData);
        CHECK(lock != 0);
        if (i + 1 == 70) {
            CHECK_EQ(r.call(dos_lvo::NameFromLock, lock, buf, 256), DOSTRUE);
            CHECK(r.read_str(buf) == "Ram Disk:" + path.substr(4));
        }
        r.call(dos_lvo::UnLock, lock);
        path += "/a";
    }

    // A rename that would push a held descendant past the path limit is
    // refused and changes nothing.
    const std::string part(30, 'p');
    std::string deep = "RAM:d";
    r.str(kData, deep.c_str());
    r.call(dos_lvo::UnLock, r.call(dos_lvo::CreateDir, kData));
    for (u32 i = 0; i < 8; ++i) {
        deep += "/" + part;
        r.str(kData, deep.c_str());
        r.call(dos_lvo::UnLock, r.call(dos_lvo::CreateDir, kData));
    }
    r.str(kData, deep.c_str());
    const u32 held = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(held != 0);
    r.str(kData, "RAM:d");
    r.str(kData + 0x100, ("RAM:" + std::string(25, 'n')).c_str());
    CHECK_EQ(r.call(dos_lvo::Rename, kData, kData + 0x100), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_INVALID_COMPONENT_NAME);
    CHECK_EQ(r.call(dos_lvo::NameFromLock, held, buf, 320), DOSTRUE);
    CHECK(r.read_str(buf) == "Ram Disk:" + deep.substr(4));
    const u32 still = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(still != 0);
    r.call(dos_lvo::UnLock, still);
    r.call(dos_lvo::UnLock, held);
}

// SetOwner keeps a RAM: file's owner, which Examine reports; a disk is
// read-only and a missing name is not found.
void set_owner_on_ram_and_disk() {
    Rig r;
    const u32 fib = kData + 0x400;
    r.str(kData, "RAM:owned");
    const u32 fh = r.call(dos_lvo::Open, kData, MODE_NEWFILE);
    CHECK(fh != 0);
    CHECK_EQ(r.call(dos_lvo::Close, fh), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::SetOwner, kData, 0x00120034), DOSTRUE);
    const u32 lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(lock != 0);
    CHECK_EQ(r.call(dos_lvo::Examine, lock, fib), DOSTRUE);
    CHECK_EQ(r.get16(fib + fib_OwnerUID), 0x12u);
    CHECK_EQ(r.get16(fib + fib_OwnerGID), 0x34u);
    CHECK_EQ(r.call(dos_lvo::UnLock, lock), DOSTRUE);

    r.str(kData, "C:Echo");
    CHECK_EQ(r.call(dos_lvo::SetOwner, kData, 1), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);
    r.str(kData, "RAM:nothing");
    CHECK_EQ(r.call(dos_lvo::SetOwner, kData, 1), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_NOT_FOUND);
}

void ram_protection_bits_are_enforced() {
    Rig r;
    const u32 buf = kData + 0x200;
    r.str(kData, "RAM:locked");
    const u32 fh = r.call(dos_lvo::Open, kData, MODE_NEWFILE);
    CHECK(fh != 0);
    r.str(buf, "abc");
    CHECK_EQ(r.call(dos_lvo::Write, fh, buf, 3), 3u);
    CHECK_EQ(r.call(dos_lvo::Close, fh), DOSTRUE);

    // Without the write bit: no new file over it, no read-write open, and
    // an open handle can neither write nor change the size.
    const u32 reader = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK(reader != 0);
    CHECK_EQ(r.call(dos_lvo::SetProtection, kData, 0x4), DOSTRUE);
    CHECK_EQ(as_signed(r.call(dos_lvo::Write, reader, buf, 3)), -1);
    CHECK_EQ(r.io_err(), ERROR_WRITE_PROTECTED);
    CHECK_EQ(as_signed(r.call(dos_lvo::SetFileSize, reader, 0, OFFSET_BEGINNING)), -1);
    CHECK_EQ(r.io_err(), ERROR_WRITE_PROTECTED);
    CHECK_EQ(r.call(dos_lvo::Close, reader), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::Open, kData, MODE_NEWFILE), 0u);
    CHECK_EQ(r.io_err(), ERROR_WRITE_PROTECTED);
    CHECK_EQ(r.call(dos_lvo::Open, kData, MODE_READWRITE), 0u);
    CHECK_EQ(r.io_err(), ERROR_WRITE_PROTECTED);

    // Without the read bit an old file does not open.
    CHECK_EQ(r.call(dos_lvo::SetProtection, kData, 0x8), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::Open, kData, MODE_OLDFILE), 0u);
    CHECK_EQ(r.io_err(), ERROR_READ_PROTECTED);

    CHECK_EQ(r.call(dos_lvo::SetProtection, kData, 0), DOSTRUE);
    const u32 again = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK(again != 0);
    CHECK_EQ(r.call(dos_lvo::Close, again), DOSTRUE);
}

// A redirection to a RAM: file writes it new, and >> adds to its end.
void redirections_write_and_append_to_ram_files() {
    Rig r;
    const u8 first[] = {'a', 'b'};
    const u8 more[] = {'c'};
    u32 fh = g_dos.open_redirection("RAM:out", true, false);
    CHECK(fh != 0);
    CHECK(g_dos.write_handle(fh, first, 2));
    g_dos.close_redirection(fh);
    fh = g_dos.open_redirection("RAM:out", true, true);
    CHECK(fh != 0);
    CHECK(g_dos.write_handle(fh, more, 1));
    g_dos.close_redirection(fh);
    u8 data[8] = {};
    u32 got = 0;
    u32 error = 0;
    CHECK(g_dos.read_file("RAM:out", data, sizeof data, got, error));
    CHECK_EQ(got, 3u);
    CHECK(data[0] == 'a' && data[1] == 'b' && data[2] == 'c');
    fh = g_dos.open_redirection("RAM:out", true, false);
    g_dos.close_redirection(fh);
    CHECK(g_dos.read_file("RAM:out", data, sizeof data, got, error));
    CHECK_EQ(got, 0u);
    const u32 nil = g_dos.open_redirection("NIL:", true, false);
    CHECK(nil != 0);
    CHECK(g_dos.write_handle(nil, first, 2));
    g_dos.close_redirection(nil);
    CHECK_EQ(g_dos.open_redirection("RAM:missing", false, false), 0u);
}

// The file closed hook hears of a file written to, and of no other.
void closing_a_written_file_calls_the_file_closed_hook() {
    Rig r;
    static std::string heard;
    static u32 calls = 0;
    heard.clear();
    calls = 0;
    g_dos.set_file_closed(
        [](void*, const char* path) {
            heard = path;
            ++calls;
        },
        nullptr);
    const u32 buf = kData + 0x200;
    r.str(kData, "RAM:notes.txt");
    const u32 written = r.call(dos_lvo::Open, kData, MODE_NEWFILE);
    CHECK(written != 0);
    r.str(buf, "hi");
    CHECK_EQ(r.call(dos_lvo::Write, written, buf, 2), 2u);
    CHECK_EQ(calls, 0u);
    CHECK_EQ(r.call(dos_lvo::Close, written), DOSTRUE);
    CHECK_EQ(calls, 1u);
    CHECK(heard.find("notes.txt") != std::string::npos);
    const u32 read = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK(read != 0);
    CHECK_EQ(r.call(dos_lvo::Read, read, buf, 2), 2u);
    CHECK_EQ(r.call(dos_lvo::Close, read), DOSTRUE);
    CHECK_EQ(calls, 1u);
    g_dos.set_file_closed(nullptr, nullptr);
}

void ram_open_write_read_and_seek() {
    Rig r;
    const u32 buf = kData + 0x200;

    // MODE_NEWFILE + Write + Close, then MODE_OLDFILE + Read.
    r.str(kData, "RAM:hello.txt");
    const u32 fh1 = r.call(dos_lvo::Open, kData, MODE_NEWFILE);
    CHECK(fh1 != 0);
    r.str(buf, "hello ram");
    CHECK_EQ(r.call(dos_lvo::Write, fh1, buf, 9), 9u);

    // MODE_NEWFILE while another handle has it open -> ERROR_OBJECT_IN_USE.
    CHECK_EQ(r.call(dos_lvo::Open, kData, MODE_NEWFILE), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_IN_USE);

    // Read after write on same handle sees the bytes; Seek past end fails.
    CHECK_EQ(r.call(dos_lvo::Seek, fh1, 0, OFFSET_BEGINNING), 9u);
    for (u32 i = 0; i < 16; ++i) {
        r.put8(buf + 0x40 + i, 0);
    }
    CHECK_EQ(r.call(dos_lvo::Read, fh1, buf + 0x40, 16), 9u);
    CHECK(r.read_str(buf + 0x40) == "hello ram");
    CHECK_EQ(as_signed(r.call(dos_lvo::Seek, fh1, 10, OFFSET_BEGINNING)), -1);
    CHECK_EQ(r.io_err(), ERROR_SEEK_ERROR);
    CHECK_EQ(r.call(dos_lvo::Seek, fh1, 0, OFFSET_CURRENT), 9u);
    CHECK_EQ(r.call(dos_lvo::Close, fh1), DOSTRUE);

    // Reopen with MODE_OLDFILE and verify contents.
    const u32 fh2 = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK(fh2 != 0);
    for (u32 i = 0; i < 16; ++i) {
        r.put8(buf + 0x40 + i, 0);
    }
    CHECK_EQ(r.call(dos_lvo::Read, fh2, buf + 0x40, 16), 9u);
    CHECK(r.read_str(buf + 0x40) == "hello ram");
    CHECK_EQ(r.call(dos_lvo::Close, fh2), DOSTRUE);

    // MODE_NEWFILE over an existing file truncates it.
    const u32 fh3 = r.call(dos_lvo::Open, kData, MODE_NEWFILE);
    CHECK(fh3 != 0);
    r.str(buf, "xy");
    CHECK_EQ(r.call(dos_lvo::Write, fh3, buf, 2), 2u);
    CHECK_EQ(r.call(dos_lvo::Close, fh3), DOSTRUE);
    const u32 fh4 = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK(fh4 != 0);
    for (u32 i = 0; i < 16; ++i) {
        r.put8(buf + 0x40 + i, 0);
    }
    CHECK_EQ(r.call(dos_lvo::Read, fh4, buf + 0x40, 16), 2u);
    CHECK(r.read_str(buf + 0x40) == "xy");
    CHECK_EQ(r.call(dos_lvo::Close, fh4), DOSTRUE);

    // Missing parent -> ERROR_DIR_NOT_FOUND.
    r.str(kData + 0x80, "RAM:NoSuchDir/file");
    CHECK_EQ(r.call(dos_lvo::Open, kData + 0x80, MODE_NEWFILE), 0u);
    CHECK_EQ(r.io_err(), ERROR_DIR_NOT_FOUND);

    // MODE_READWRITE creates when missing and opens shared when present.
    r.str(kData + 0x80, "RAM:rw.dat");
    const u32 rw1 = r.call(dos_lvo::Open, kData + 0x80, MODE_READWRITE);
    CHECK(rw1 != 0);
    r.str(buf, "abcd");
    CHECK_EQ(r.call(dos_lvo::Write, rw1, buf, 4), 4u);
    const u32 rw2 = r.call(dos_lvo::Open, kData + 0x80, MODE_READWRITE);
    CHECK(rw2 != 0);
    CHECK_EQ(r.call(dos_lvo::Read, rw2, buf + 0x40, 8), 4u);
    CHECK(std::string(reinterpret_cast<const char*>(r.bytes(buf + 0x40, 4).data()), 4) == "abcd");
    CHECK_EQ(r.call(dos_lvo::Close, rw2), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::Close, rw1), DOSTRUE);

    // ADF stays read-only for both write modes and Write.
    r.str(kData + 0x80, "DF0:NewFile");
    CHECK_EQ(r.call(dos_lvo::Open, kData + 0x80, MODE_NEWFILE), 0u);
    CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);
    CHECK_EQ(r.call(dos_lvo::Open, kData + 0x80, MODE_READWRITE), 0u);
    CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);

    // Disk full -> ERROR_DISK_FULL, return -1.
    r.str(kData + 0x80, "RAM:big");
    const u32 big = r.call(dos_lvo::Open, kData + 0x80, MODE_NEWFILE);
    CHECK(big != 0);
    CHECK_EQ(as_signed(r.call(dos_lvo::Seek, big, 0, OFFSET_BEGINNING)), 0);
    // Write 1 byte first, then SetFileSize beyond guest memory capacity.
    CHECK_EQ(as_signed(r.call(dos_lvo::SetFileSize, big, 0x01000000u, OFFSET_BEGINNING)), -1);
    CHECK_EQ(r.io_err(), ERROR_DISK_FULL);
    CHECK_EQ(as_signed(r.call(dos_lvo::Write, big, kData, 0x00800000u)), -1);
    CHECK_EQ(r.io_err(), ERROR_DISK_FULL);
    CHECK_EQ(r.call(dos_lvo::Close, big), DOSTRUE);
}

void ram_buffered_output_and_set_file_size() {
    Rig r;
    r.str(kData, "RAM:stream.txt");
    const u32 fh = r.call(dos_lvo::Open, kData, MODE_NEWFILE);
    CHECK(fh != 0);

    // FPuts, FPutC, FWrite, VFPrintf, VFWritef, PutStr, WriteChars.
    r.str(kData + 0x100, "line1\n");
    CHECK_EQ(r.call(dos_lvo::FPuts, fh, kData + 0x100), 0u);
    CHECK_EQ(r.call(dos_lvo::FPutC, fh, '>'), static_cast<u32>('>'));
    r.str(kData + 0x120, "AB");
    CHECK_EQ(r.call(dos_lvo::FWrite, fh, kData + 0x120, 1, 2), 2u);

    r.str(kData + 0x140, ":%ld:");
    r.put32(kData + 0x160, 42);
    CHECK_EQ(r.call(dos_lvo::VFPrintf, fh, kData + 0x140, kData + 0x160), 4u);

    r.str(kData + 0x180, "%S");
    r.str(kData + 0x190, "end");
    r.put32(kData + 0x1A0, kData + 0x190);
    CHECK_EQ(r.call(dos_lvo::VFWritef, fh, kData + 0x180, kData + 0x1A0), 3u);

    const u32 old_out = r.call(dos_lvo::SelectOutput, fh);
    r.str(kData + 0x1C0, "!");
    CHECK_EQ(r.call(dos_lvo::PutStr, kData + 0x1C0), 0u);
    r.str(kData + 0x1D0, "ok");
    CHECK_EQ(r.call(dos_lvo::WriteChars, kData + 0x1D0, 2), 2u);
    r.call(dos_lvo::SelectOutput, old_out);

    CHECK_EQ(r.call(dos_lvo::Flush, fh), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::Close, fh), DOSTRUE);

    const u32 rd = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK(rd != 0);
    const u32 out_buf = kData + 0x300;
    for (u32 i = 0; i < 64; ++i) {
        r.put8(out_buf + i, 0);
    }
    const u32 got = r.call(dos_lvo::Read, rd, out_buf, 64);
    CHECK_EQ(got, 19u);
    CHECK(r.read_str(out_buf) == "line1\n>AB:42:end!ok");
    CHECK_EQ(r.call(dos_lvo::Close, rd), DOSTRUE);

    // SetFileSize grow and shrink, clamping pos.
    const u32 sz_fh = r.call(dos_lvo::Open, kData, MODE_READWRITE);
    CHECK(sz_fh != 0);
    CHECK_EQ(r.call(dos_lvo::SetFileSize, sz_fh, 24, OFFSET_BEGINNING), 24u);
    CHECK_EQ(r.call(dos_lvo::Seek, sz_fh, 22, OFFSET_BEGINNING), 0u);
    CHECK_EQ(r.call(dos_lvo::SetFileSize, sz_fh, 5, OFFSET_BEGINNING), 5u);
    // Position was clamped to 5.
    CHECK_EQ(r.call(dos_lvo::Seek, sz_fh, 0, OFFSET_CURRENT), 5u);
    CHECK_EQ(r.call(dos_lvo::SetFileSize, sz_fh, 2, OFFSET_CURRENT), 7u);
    CHECK_EQ(r.call(dos_lvo::SetFileSize, sz_fh, static_cast<u32>(-4), OFFSET_END), 3u);
    CHECK_EQ(r.call(dos_lvo::Seek, sz_fh, 0, OFFSET_CURRENT), 3u);
    // Negative target fails with ERROR_SEEK_ERROR.
    CHECK_EQ(as_signed(r.call(dos_lvo::SetFileSize, sz_fh, static_cast<u32>(-10), OFFSET_END)), -1);
    CHECK_EQ(r.io_err(), ERROR_SEEK_ERROR);
    CHECK_EQ(r.call(dos_lvo::Seek, sz_fh, 0, OFFSET_END), 3u);
    CHECK_EQ(r.call(dos_lvo::Close, sz_fh), DOSTRUE);

    // SetFileSize on ADF fails with ERROR_DISK_WRITE_PROTECTED.
    r.str(kData + 0x40, "C:Echo");
    const u32 adf_fh = r.call(dos_lvo::Open, kData + 0x40, MODE_OLDFILE);
    CHECK(adf_fh != 0);
    CHECK_EQ(as_signed(r.call(dos_lvo::SetFileSize, adf_fh, 10, OFFSET_BEGINNING)), -1);
    CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);
    CHECK_EQ(r.call(dos_lvo::Close, adf_fh), DOSTRUE);
}

void ram_delete_createdir_rename_and_metadata() {
    Rig r;
    const u32 fib = kData + 0x400;
    const u32 buf = kData + 0x600;

    // CreateDir returns an EXCLUSIVE_LOCK; duplicate fails; missing parent fails; ADF fails.
    r.str(kData, "RAM:DirA");
    const u32 d_lock = r.call(dos_lvo::CreateDir, kData);
    CHECK(d_lock != 0);
    CHECK_EQ(r.get32((d_lock << 2) + fl_Access), EXCLUSIVE_LOCK);
    // Duplicate CreateDir fails (even after unlock, and while locked).
    CHECK_EQ(r.call(dos_lvo::CreateDir, kData), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_EXISTS);
    // Exclusive lock blocks shared Lock on DirA until unlocked.
    CHECK_EQ(r.call(dos_lvo::Lock, kData, SHARED_LOCK), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_IN_USE);
    r.call(dos_lvo::UnLock, d_lock);

    CHECK_EQ(r.call(dos_lvo::CreateDir, kData), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_EXISTS);
    r.str(kData + 0x40, "RAM:MissingParent/Sub");
    CHECK_EQ(r.call(dos_lvo::CreateDir, kData + 0x40), 0u);
    CHECK_EQ(r.io_err(), ERROR_DIR_NOT_FOUND);
    r.str(kData + 0x40, "DF0:NewDir");
    CHECK_EQ(r.call(dos_lvo::CreateDir, kData + 0x40), 0u);
    CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);

    // Create file inside DirA.
    r.str(kData + 0x40, "RAM:DirA/Item");
    const u32 fh = r.call(dos_lvo::Open, kData + 0x40, MODE_NEWFILE);
    CHECK(fh != 0);
    r.str(buf, "data");
    CHECK_EQ(r.call(dos_lvo::Write, fh, buf, 4), 4u);
    CHECK_EQ(r.call(dos_lvo::Close, fh), DOSTRUE);

    // DeleteFile: non-empty dir fails, open/locked file fails, root fails, ADF fails.
    CHECK_EQ(r.call(dos_lvo::DeleteFile, kData), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_DIRECTORY_NOT_EMPTY);
    r.str(kData + 0x80, "RAM:");
    CHECK_EQ(r.call(dos_lvo::DeleteFile, kData + 0x80), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_WRONG_TYPE);
    r.str(kData + 0x80, "C:Echo");
    CHECK_EQ(r.call(dos_lvo::DeleteFile, kData + 0x80), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);

    const u32 item_lock = r.call(dos_lvo::Lock, kData + 0x40, SHARED_LOCK);
    CHECK(item_lock != 0);
    CHECK_EQ(r.call(dos_lvo::DeleteFile, kData + 0x40), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_IN_USE);
    r.call(dos_lvo::UnLock, item_lock);

    // SetProtection, SetComment, SetFileDate visible via Examine.
    CHECK_EQ(r.call(dos_lvo::SetProtection, kData + 0x40, 0x0F), DOSTRUE);
    r.str(kData + 0x80, "hello comment");
    CHECK_EQ(r.call(dos_lvo::SetComment, kData + 0x40, kData + 0x80), DOSTRUE);
    const u32 ds = kData + 0x100;
    r.put32(ds + ds_Days, 111);
    r.put32(ds + ds_Minute, 222);
    r.put32(ds + ds_Tick, 333);
    CHECK_EQ(r.call(dos_lvo::SetFileDate, kData + 0x40, ds), DOSTRUE);

    const u32 check_lock = r.call(dos_lvo::Lock, kData + 0x40, SHARED_LOCK);
    CHECK(check_lock != 0);
    CHECK_EQ(r.call(dos_lvo::Examine, check_lock, fib), DOSTRUE);
    CHECK_EQ(r.get32(fib + fib_Protection), 0x0Fu);
    CHECK(r.read_str(fib + fib_Comment) == "hello comment");
    CHECK_EQ(r.get32(fib + fib_DateStamp + ds_Days), 111u);
    CHECK_EQ(r.get32(fib + fib_DateStamp + ds_Minute), 222u);
    CHECK_EQ(r.get32(fib + fib_DateStamp + ds_Tick), 333u);
    r.call(dos_lvo::UnLock, check_lock);

    // Delete-protected file refuses delete; clearing protection allows delete.
    CHECK_EQ(r.call(dos_lvo::DeleteFile, kData + 0x40), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_DELETE_PROTECTED);
    CHECK_EQ(r.call(dos_lvo::SetProtection, kData + 0x40, 0), DOSTRUE);

    // Rename within RAM, into a subdir, across volumes, onto existing, and locked parent.
    r.str(kData + 0x80, "RAM:DirB");
    const u32 dir_b = r.call(dos_lvo::CreateDir, kData + 0x80);
    CHECK(dir_b != 0);
    r.call(dos_lvo::UnLock, dir_b);

    // Lock DirA/Item, then rename DirA -> DirX and verify NameFromLock updates!
    const u32 locked_child = r.call(dos_lvo::Lock, kData + 0x40, SHARED_LOCK);
    CHECK(locked_child != 0);
    r.str(kData + 0xC0, "RAM:DirX");
    CHECK_EQ(r.call(dos_lvo::Rename, kData, kData + 0xC0), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::NameFromLock, locked_child, buf, 64), DOSTRUE);
    CHECK(r.read_str(buf) == "Ram Disk:DirX/Item");

    // Rename into DirB while child is locked.
    r.str(kData + 0x100, "RAM:DirX/Item");
    r.str(kData + 0x140, "RAM:DirB/Moved");
    CHECK_EQ(r.call(dos_lvo::Rename, kData + 0x100, kData + 0x140), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::NameFromLock, locked_child, buf, 64), DOSTRUE);
    CHECK(r.read_str(buf) == "Ram Disk:DirB/Moved");
    r.call(dos_lvo::UnLock, locked_child);

    // Rename across volumes, onto existing, on ADF.
    r.str(kData + 0x180, "C:Echo");
    CHECK_EQ(r.call(dos_lvo::Rename, kData + 0x140, kData + 0x180), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_RENAME_ACROSS_DEVICES);
    CHECK_EQ(r.call(dos_lvo::Rename, kData + 0x140, kData + 0xC0), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_EXISTS);
    r.str(kData + 0x1C0, "DF0:Other");
    CHECK_EQ(r.call(dos_lvo::Rename, kData + 0x180, kData + 0x1C0), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);

    // Delete moved file and empty dirs.
    CHECK_EQ(r.call(dos_lvo::DeleteFile, kData + 0x140), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::DeleteFile, kData + 0x80), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::DeleteFile, kData + 0xC0), DOSTRUE);
}

void ram_exclusive_locks_and_dopkt() {
    Rig r;
    const u32 buf = kData + 0x200;
    const u32 fib = kData + 0x400;

    r.str(kData, "RAM:target");
    const u32 fh = r.call(dos_lvo::Open, kData, MODE_NEWFILE);
    CHECK(fh != 0);
    // MODE_NEWFILE handle is exclusive: blocks shared and exclusive locks and opens.
    CHECK_EQ(r.call(dos_lvo::Lock, kData, SHARED_LOCK), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_IN_USE);
    CHECK_EQ(r.call(dos_lvo::Open, kData, MODE_OLDFILE), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_IN_USE);
    CHECK_EQ(r.call(dos_lvo::DupLockFromFH, fh), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_IN_USE);
    r.call(dos_lvo::Close, fh);

    // Shared lock blocks EXCLUSIVE_LOCK; EXCLUSIVE_LOCK blocks shared lock & Open.
    const u32 sh = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(sh != 0);
    CHECK_EQ(r.call(dos_lvo::Lock, kData, EXCLUSIVE_LOCK), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_IN_USE);
    r.call(dos_lvo::UnLock, sh);

    const u32 ex = r.call(dos_lvo::Lock, kData, EXCLUSIVE_LOCK);
    CHECK(ex != 0);
    CHECK_EQ(r.call(dos_lvo::Lock, kData, SHARED_LOCK), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_IN_USE);
    CHECK_EQ(r.call(dos_lvo::Open, kData, MODE_OLDFILE), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_IN_USE);
    CHECK_EQ(r.call(dos_lvo::DupLock, ex), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_IN_USE);
    r.call(dos_lvo::UnLock, ex);
    CHECK_EQ(r.call(dos_lvo::DeleteFile, kData), DOSTRUE);

    // DoPkt: ACTION_CREATE_DIR, ACTION_SET_PROTECT, ACTION_SET_COMMENT,
    // ACTION_SET_DATE, ACTION_RENAME_OBJECT, ACTION_DELETE_OBJECT.
    const u32 port = r.call(dos_lvo::GetFileSysTask);
    r.str(kData, "RAM:");
    const u32 ram_root = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(ram_root != 0);

    const u32 b1 = kData + 0x80;
    const u32 b2 = kData + 0x100;
    const u32 b3 = kData + 0x180;
    put_bstr_at(r, b1, "PktDir");
    const u32 pkt_dir = r.call(dos_lvo::DoPkt, port, ACTION_CREATE_DIR, ram_root, b1 >> 2);
    CHECK(pkt_dir != 0);
    CHECK_EQ(r.get32((pkt_dir << 2) + fl_Access), EXCLUSIVE_LOCK);
    r.call(dos_lvo::UnLock, pkt_dir);

    const u32 pkt_dir_sh =
        r.call(dos_lvo::DoPkt, port, ACTION_LOCATE_OBJECT, ram_root, b1 >> 2, SHARED_LOCK);
    CHECK(pkt_dir_sh != 0);

    r.str(kData + 0x20, "RAM:PktDir/Leaf");
    const u32 leaf_fh = r.call(dos_lvo::Open, kData + 0x20, MODE_NEWFILE);
    CHECK(leaf_fh != 0);
    r.call(dos_lvo::Close, leaf_fh);

    put_bstr_at(r, b2, "Leaf");
    CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_SET_PROTECT, 0, pkt_dir_sh, b2 >> 2, 0x0A),
             DOSTRUE);
    put_bstr_at(r, b3, "pkt note");
    CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_SET_COMMENT, 0, pkt_dir_sh, b2 >> 2, b3 >> 2),
             DOSTRUE);
    const u32 ds = kData + 0x300;
    r.put32(ds + ds_Days, 7);
    r.put32(ds + ds_Minute, 8);
    r.put32(ds + ds_Tick, 9);
    CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_SET_DATE, 0, pkt_dir_sh, b2 >> 2, ds), DOSTRUE);

    const u32 leaf_lock =
        r.call(dos_lvo::DoPkt, port, ACTION_LOCATE_OBJECT, pkt_dir_sh, b2 >> 2, SHARED_LOCK);
    CHECK(leaf_lock != 0);
    CHECK_EQ(r.call(dos_lvo::Examine, leaf_lock, fib), DOSTRUE);
    CHECK_EQ(r.get32(fib + fib_Protection), 0x0Au);
    CHECK(r.read_str(fib + fib_Comment) == "pkt note");
    CHECK_EQ(r.get32(fib + fib_DateStamp + ds_Days), 7u);
    CHECK_EQ(r.get32(fib + fib_DateStamp + ds_Minute), 8u);
    CHECK_EQ(r.get32(fib + fib_DateStamp + ds_Tick), 9u);
    r.call(dos_lvo::UnLock, leaf_lock);

    put_bstr_at(r, b3, "RenamedLeaf");
    CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_RENAME_OBJECT, pkt_dir_sh, b2 >> 2, ram_root,
                    b3 >> 2),
             DOSTRUE);
    r.str(buf, "RAM:RenamedLeaf");
    const u32 moved = r.call(dos_lvo::Lock, buf, SHARED_LOCK);
    CHECK(moved != 0);
    r.call(dos_lvo::UnLock, moved);

    CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_DELETE_OBJECT, ram_root, b3 >> 2), DOSTRUE);
    r.call(dos_lvo::UnLock, pkt_dir_sh);
    CHECK_EQ(r.call(dos_lvo::DoPkt, port, ACTION_DELETE_OBJECT, ram_root, b1 >> 2), DOSTRUE);
    r.call(dos_lvo::UnLock, ram_root);
}

void adf_info_reports_the_used_blocks() {
    auto image = build_adf("HombreTest", false, standard_files());
    add_bitmap(image);
    // Blocks 2 to 9 stay used, as do the root and the bitmap block; every
    // other block is free.
    for (u32 block = 2; block < 1760; ++block) {
        free_block(image, block, block >= 10 && block != 880 && block != 881);
    }
    AdfVolume mounted{};
    CHECK_EQ(adf_mount(image.data(), image.size(), mounted), FsError::Ok);
    Rig r(std::move(image));
    r.str(kData, "HombreTest:");
    const u32 lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(lock != 0);
    const u32 id = kData + 0x800;
    CHECK_EQ(r.call(dos_lvo::Info, lock, id), DOSTRUE);
    CHECK_EQ(r.get32(id + id_NumBlocks), mounted.block_count - 2);
    CHECK_EQ(r.get32(id + id_NumBlocksUsed), adf_used_blocks(mounted));
    CHECK_EQ(r.get32(id + id_NumBlocksUsed), 10u);
    CHECK(r.get32(id + id_NumBlocksUsed) < r.get32(id + id_NumBlocks));
    r.call(dos_lvo::UnLock, lock);
}

void ram_enumeration_after_delete_info_and_cleanup() {
    auto leak_ram_cmd = []() {
        Asm a;
        a.open_dos()
            .address(1, "name")
            .move_l(MODE_NEWFILE, 2)
            .dos(dos_lvo::Open)
            .store_d0(kOut)
            .from_d0(1)
            .address(2, "data")
            .moveq(3, 3)
            .dos(dos_lvo::Write)
            .moveq(0, 0)
            .rts()
            .string("name", "RAM:leaked")
            .string("data", "abc");
        return hunk_file(a.build());
    };
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/LeakRam", leak_ram_cmd()});
    Rig r(files);

    // Info NumBlocksUsed grows after a write.
    r.str(kData, "RAM:");
    const u32 ram_lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(ram_lock != 0);
    const u32 id = kData + 0x200;
    CHECK_EQ(r.call(dos_lvo::Info, ram_lock, id), DOSTRUE);
    CHECK_EQ(r.get32(id + id_DiskState), ID_VALIDATED);
    const u32 initial_used = r.get32(id + id_NumBlocksUsed);

    for (const char* name : {"RAM:A", "RAM:B", "RAM:C"}) {
        r.str(kData + 0x40, name);
        const u32 fh = r.call(dos_lvo::Open, kData + 0x40, MODE_NEWFILE);
        CHECK(fh != 0);
        r.str(kData + 0x80, std::string(1024, 'x'));
        CHECK_EQ(r.call(dos_lvo::Write, fh, kData + 0x80, 1024), 1024u);
        r.call(dos_lvo::Close, fh);
    }
    CHECK_EQ(r.call(dos_lvo::Info, ram_lock, id), DOSTRUE);
    CHECK_EQ(r.get32(id + id_DiskState), ID_VALIDATED);
    CHECK(r.get32(id + id_NumBlocksUsed) > initial_used);

    // ExNext continues after deleting the current entry.
    const u32 fib = kData + 0x500;
    CHECK_EQ(r.call(dos_lvo::Examine, ram_lock, fib), DOSTRUE);
    std::vector<std::string> ex_names;
    while (r.call(dos_lvo::ExNext, ram_lock, fib) == DOSTRUE) {
        const std::string cur = read_fib(r, fib).name;
        ex_names.push_back(cur);
        if (cur == "A") {
            r.str(kData + 0x40, "RAM:A");
            CHECK_EQ(r.call(dos_lvo::DeleteFile, kData + 0x40), DOSTRUE);
        }
    }
    CHECK_EQ(r.io_err(), ERROR_NO_MORE_ENTRIES);
    CHECK(ex_names == (std::vector<std::string>{"T", "Env", "Clipboards", "A", "B", "C"}));

    // ExAll continues after deleting the last returned entry.
    r.str(kData + 0x40, "RAM:A");
    const u32 recreate_a = r.call(dos_lvo::Open, kData + 0x40, MODE_NEWFILE);
    CHECK(recreate_a != 0);
    r.call(dos_lvo::Close, recreate_a);
    const u32 eac = r.call(dos_lvo::AllocDosObject, DOS_EXALLCONTROL, 0);
    CHECK(eac != 0);
    const u32 ex_buf = kData + 0x700;
    std::vector<std::string> exall_names;
    for (;;) {
        const u32 more = r.call(dos_lvo::ExAll, ram_lock, ex_buf, 20, ED_NAME, eac);
        const u32 count = r.get32(eac + eac_Entries);
        for (u32 cur = ex_buf, i = 0; i < count && cur != 0; ++i, cur = r.get32(cur + ed_Next)) {
            exall_names.push_back(r.read_str(r.get32(cur + ed_Name)));
        }
        if (more == DOSFALSE) {
            CHECK_EQ(r.io_err(), ERROR_NO_MORE_ENTRIES);
            break;
        }
        if (!exall_names.empty() && exall_names.back() == "B") {
            r.str(kData + 0x40, "RAM:B");
            CHECK_EQ(r.call(dos_lvo::DeleteFile, kData + 0x40), DOSTRUE);
        }
    }
    CHECK(exall_names == (std::vector<std::string>{"T", "Env", "Clipboards", "A", "B", "C"}));
    r.call(dos_lvo::ExAllEnd, ram_lock, ex_buf, 20, ED_NAME, eac);
    r.call(dos_lvo::FreeDosObject, DOS_EXALLCONTROL, eac);

    // MatchNext continues after deleting the current entry.
    const u32 anchor = kData + 0x800;
    clear_anchor(r, anchor, 64);
    r.str(kData + 0x40, "RAM:#?");
    CHECK_EQ(r.call(dos_lvo::MatchFirst, kData + 0x40, anchor), 0u);
    std::vector<std::string> match_names;
    match_names.push_back(read_fib(r, anchor + ap_Info).name);
    while (r.call(dos_lvo::MatchNext, anchor) == 0u) {
        const std::string cur = read_fib(r, anchor + ap_Info).name;
        match_names.push_back(cur);
        if (cur == "A") {
            r.str(kData + 0x40, "RAM:A");
            CHECK_EQ(r.call(dos_lvo::DeleteFile, kData + 0x40), DOSTRUE);
        }
    }
    CHECK_EQ(r.io_err(), ERROR_NO_MORE_ENTRIES);
    CHECK(match_names == (std::vector<std::string>{"T", "Env", "Clipboards", "A", "C"}));
    r.call(dos_lvo::MatchEnd, anchor);
    r.call(dos_lvo::UnLock, ram_lock);

    // cleanup_command releases a command's leftover RAM handle so the file can be deleted.
    u32 result = 99;
    CHECK(g_dos.run_command("C:LeakRam", "", result, kBlocks));
    CHECK_EQ(result, 0u);
    r.str(kData + 0x40, "RAM:leaked");
    const u32 leaked_rd = r.call(dos_lvo::Open, kData + 0x40, MODE_OLDFILE);
    CHECK(leaked_rd != 0);
    for (u32 i = 0; i < 8; ++i) {
        r.put8(kData + 0x80 + i, 0);
    }
    CHECK_EQ(r.call(dos_lvo::Read, leaked_rd, kData + 0x80, 8), 3u);
    CHECK(r.read_str(kData + 0x80) == "abc");
    CHECK_EQ(r.call(dos_lvo::Close, leaked_rd), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::DeleteFile, kData + 0x40), DOSTRUE);
}

// With the drawers deferred, a Startup-Sequence finds RAM: empty and its
// MakeDir succeeds; what it left out is made afterwards.
void a_deferred_boot_leaves_ram_to_the_startup_sequence() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"Prefs/Env-Archive/greeting", text("hello from envarc")});
    const auto missing = [](const char* name) {
        return g_dos.examine(name).kind == Dos::TargetKind::Missing;
    };
    g_dos.defer_ram_defaults();
    {
        Rig r(files);
        CHECK(missing("RAM:T"));
        CHECK(missing("RAM:Env"));
        CHECK(missing("RAM:Clipboards"));
        u32 error = 0;
        CHECK(g_dos.make_dir("RAM:ENV", error));
        CHECK(g_dos.add_ram_defaults());
        CHECK(!missing("RAM:T"));
        CHECK(!missing("RAM:Clipboards"));
        // The script's own ENV: is not filled behind its back.
        CHECK(missing("RAM:ENV/greeting"));
        CHECK(g_dos.write_file("T:note", nullptr, 0, error));
        CHECK(g_dos.add_ram_defaults());
        CHECK(!missing("T:note"));
    }
    {
        Rig r(files);
        CHECK(g_dos.add_ram_defaults());
        CHECK(!missing("ENV:greeting"));
    }
    g_dos.defer_ram_defaults(false);
}

void t_and_env_assigns_and_envarc_copy() {
    // Default assigns T: and ENV: and RAM:Clipboards exist on Ram Disk.
    {
        Rig r;
        const u32 fib = kData + 0x200;
        const u32 buf = kData + 0x400;

        struct RamDir {
            const char* lock_path;
            const char* name;
            const char* full_path;
        };
        const RamDir dirs[] = {
            {"T:", "T", "Ram Disk:T"},
            {"ENV:", "Env", "Ram Disk:Env"},
            {"RAM:Clipboards", "Clipboards", "Ram Disk:Clipboards"},
        };
        for (const RamDir& d : dirs) {
            r.str(kData, d.lock_path);
            const u32 lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
            CHECK(lock != 0);
            CHECK_EQ(r.call(dos_lvo::Examine, lock, fib), DOSTRUE);
            const Fib f = read_fib(r, fib);
            CHECK(f.name == d.name);
            CHECK_EQ(f.type, static_cast<i32>(ST_USERDIR));
            CHECK_EQ(r.call(dos_lvo::NameFromLock, lock, buf, 64), DOSTRUE);
            CHECK(r.read_str(buf) == d.full_path);
            r.call(dos_lvo::UnLock, lock);
        }

        // Assign locks keep T: and ENV: from being deleted.
        for (const char* busy : {"RAM:T", "RAM:Env"}) {
            r.str(kData, busy);
            CHECK_EQ(r.call(dos_lvo::DeleteFile, kData), DOSFALSE);
            CHECK_EQ(r.io_err(), ERROR_OBJECT_IN_USE);
        }
    }

    // ENVARC: tree (contents, protection, date, comment, subdirs) copies into ENV:.
    {
        std::vector<AdfFile> files = standard_files();
        files.push_back({"Prefs/Env-Archive/greeting", text("hello from envarc")});
        files.push_back({"Prefs/Env-Archive/Empty", {}});
        files.push_back({"Prefs/Env-Archive/Sys/def_disk", {'a', 'b', '\n', 'c'}});
        files.push_back({"Prefs/Env-Archive/Sys/Sub/deep", text("nested")});
        std::vector<u8> image = build_adf("HombreTest", false, files);

        AdfVolume vol{};
        CHECK(adf_mount(image.data(), image.size(), vol) == FsError::Ok);
        DirEntry greeting{};
        CHECK(adf_find(vol, "Prefs/Env-Archive/greeting", greeting) == FsError::Ok);
        const auto put_be32_at = [&](u32 block, u32 long_idx, u32 value) {
            const usize off = static_cast<usize>(block) * 512 + long_idx * 4;
            image[off + 0] = static_cast<u8>(value >> 24);
            image[off + 1] = static_cast<u8>(value >> 16);
            image[off + 2] = static_cast<u8>(value >> 8);
            image[off + 3] = static_cast<u8>(value);
        };
        put_be32_at(greeting.header_block, 80, 0x03);   // protection
        put_be32_at(greeting.header_block, 105, 42);    // days
        put_be32_at(greeting.header_block, 106, 100);   // minute
        put_be32_at(greeting.header_block, 107, 200);   // tick
        const std::string note = "env note";
        const usize c_off = static_cast<usize>(greeting.header_block) * 512 + 82 * 4;
        image[c_off] = static_cast<u8>(note.size());
        for (usize i = 0; i < note.size(); ++i) {
            image[c_off + 1 + i] = static_cast<u8>(note[i]);
        }
        adf_fix_checksum(image, greeting.header_block);

        Rig r(std::move(image));
        CHECK(g_lines.empty());

        const u32 buf = kData + 0x200;
        const u32 fib = kData + 0x400;

        r.str(kData, "ENV:greeting");
        const u32 fh = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
        CHECK(fh != 0);
        CHECK_EQ(r.call(dos_lvo::Read, fh, buf, 32), 17u);
        CHECK(r.bytes(buf, 17) == text("hello from envarc"));
        CHECK_EQ(r.call(dos_lvo::Close, fh), DOSTRUE);

        const u32 g_lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
        CHECK(g_lock != 0);
        CHECK_EQ(r.call(dos_lvo::Examine, g_lock, fib), DOSTRUE);
        CHECK_EQ(r.get32(fib + fib_Protection), 0x03u);
        CHECK_EQ(r.get32(fib + fib_DateStamp + ds_Days), 42u);
        CHECK_EQ(r.get32(fib + fib_DateStamp + ds_Minute), 100u);
        CHECK_EQ(r.get32(fib + fib_DateStamp + ds_Tick), 200u);
        CHECK(r.read_str(fib + fib_Comment) == "env note");
        r.call(dos_lvo::UnLock, g_lock);

        r.str(kData, "ENV:Empty");
        const u32 empty_fh = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
        CHECK(empty_fh != 0);
        CHECK_EQ(r.call(dos_lvo::Read, empty_fh, buf, 16), 0u);
        CHECK_EQ(r.call(dos_lvo::Close, empty_fh), DOSTRUE);

        CHECK_EQ(get_var(r, "Sys/def_disk", 32, GVF_GLOBAL_ONLY | GVF_BINARY_VAR), 4);
        CHECK(r.bytes(kData + 0x100, 4) == (std::vector<u8>{'a', 'b', '\n', 'c'}));

        r.str(kData, "ENV:Sys/Sub/deep");
        const u32 deep_fh = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
        CHECK(deep_fh != 0);
        CHECK_EQ(r.call(dos_lvo::Read, deep_fh, buf, 16), 6u);
        CHECK(r.bytes(buf, 6) == text("nested"));
        CHECK_EQ(r.call(dos_lvo::Close, deep_fh), DOSTRUE);
    }

    // A copy failure from ENVARC: (e.g. disk full) is logged once and non-fatal.
    {
        std::vector<AdfFile> files = standard_files();
        files.push_back({"Prefs/Env-Archive/huge1", std::vector<u8>(32768, 'A')});
        files.push_back({"Prefs/Env-Archive/huge2", std::vector<u8>(32768, 'B')});
        Rig r(build_adf("HombreTest", false, files), kFreeStart + 65536);
        CHECK_EQ(g_lines.size(), 1u);
        CHECK(logged_containing("ENVARC:"));
        r.str(kData, "ENV:");
        const u32 env_lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
        CHECK(env_lock != 0);
        r.call(dos_lvo::UnLock, env_lock);
    }
}

void global_variables() {
    Rig r;
    const u32 buf = kData + 0x400;

    // SetVar GVF_GLOBAL_ONLY creates ENV:<name> readable via Open.
    CHECK_EQ(set_var(r, "Foo", "hello world", GVF_GLOBAL_ONLY), DOSTRUE);
    r.str(kData, "ENV:Foo");
    const u32 fh = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK(fh != 0);
    CHECK_EQ(r.call(dos_lvo::Read, fh, buf, 32), 11u);
    CHECK(r.bytes(buf, 11) == text("hello world"));
    CHECK_EQ(r.call(dos_lvo::Close, fh), DOSTRUE);

    // GVF_SAVE_VAR ignores read-only ENVARC: and succeeds if ENV: worked.
    CHECK_EQ(set_var(r, "Foo", "next", GVF_GLOBAL_ONLY | GVF_SAVE_VAR), DOSTRUE);
    CHECK_EQ(get_var(r, "Foo", 32, GVF_GLOBAL_ONLY), 4);
    CHECK(r.read_str(kData + 0x100) == "next");

    // GetVar GVF_GLOBAL_ONLY round trip, newline truncation, BINARY and DONT_NULL_TERM.
    CHECK_EQ(set_var(r, "Lines", "first\nsecond", GVF_GLOBAL_ONLY, 12), DOSTRUE);
    CHECK_EQ(get_var(r, "lines", 32, GVF_GLOBAL_ONLY), 5);
    CHECK(r.read_str(kData + 0x100) == "first");
    CHECK_EQ(r.io_err(), 12u);

    CHECK_EQ(get_var(r, "Lines", 32, GVF_GLOBAL_ONLY | GVF_BINARY_VAR), 12);
    CHECK(r.bytes(kData + 0x100, 12) == text("first\nsecond"));
    CHECK_EQ(r.io_err(), 12u);

    CHECK_EQ(get_var(r, "Lines", 4, GVF_GLOBAL_ONLY), 3);
    CHECK(r.read_str(kData + 0x100) == "fir");
    CHECK_EQ(r.get8(kData + 0x104), 0xEEu);
    CHECK_EQ(r.io_err(), 12u);

    CHECK_EQ(get_var(r, "Lines", 4, GVF_GLOBAL_ONLY | GVF_DONT_NULL_TERM), 4);
    CHECK(r.bytes(kData + 0x100, 5) == (std::vector<u8>{'f', 'i', 'r', 's', 0xEE}));
    CHECK_EQ(r.io_err(), 12u);

    // Fallback when no local, GVF_LOCAL_ONLY stays local, FindVar stays local-only.
    CHECK_EQ(get_var(r, "Lines", 32, 0), 5);
    CHECK(r.read_str(kData + 0x100) == "first");
    CHECK_EQ(get_var(r, "Lines", 32, GVF_LOCAL_ONLY), -1);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_NOT_FOUND);
    r.str(kData, "Lines");
    CHECK_EQ(r.call(dos_lvo::FindVar, kData, LV_VAR), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_NOT_FOUND);

    // Local shadows global; GVF_GLOBAL_ONLY ignores local.
    CHECK_EQ(set_var(r, "Lines", "localval", 0), DOSTRUE);
    CHECK_EQ(get_var(r, "Lines", 32, 0), 8);
    CHECK(r.read_str(kData + 0x100) == "localval");
    CHECK_EQ(get_var(r, "Lines", 32, GVF_GLOBAL_ONLY), 5);
    CHECK(r.read_str(kData + 0x100) == "first");

    // DeleteVar without flags deletes local first, then global on the next call.
    r.str(kData, "Lines");
    CHECK_EQ(r.call(dos_lvo::DeleteVar, kData, 0), DOSTRUE);
    CHECK_EQ(get_var(r, "Lines", 32, GVF_LOCAL_ONLY), -1);
    CHECK_EQ(get_var(r, "Lines", 32, GVF_GLOBAL_ONLY), 5);
    r.str(kData, "Lines");
    CHECK_EQ(r.call(dos_lvo::DeleteVar, kData, 0), DOSTRUE);
    CHECK_EQ(get_var(r, "Lines", 32, GVF_GLOBAL_ONLY), -1);

    // DeleteVar GVF_GLOBAL_ONLY removes ENV:<name>; SetVar with null buffer also deletes.
    r.str(kData, "Foo");
    CHECK_EQ(r.call(dos_lvo::DeleteVar, kData, GVF_GLOBAL_ONLY), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::DeleteVar, kData, GVF_GLOBAL_ONLY), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_NOT_FOUND);
    r.str(kData, "ENV:Foo");
    CHECK_EQ(r.call(dos_lvo::Open, kData, MODE_OLDFILE), 0u);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_NOT_FOUND);

    CHECK_EQ(set_var(r, "Temp", "123", GVF_GLOBAL_ONLY), DOSTRUE);
    r.str(kData, "Temp");
    CHECK_EQ(r.call(dos_lvo::SetVar, kData, 0, 0, GVF_GLOBAL_ONLY), DOSTRUE);
    CHECK_EQ(get_var(r, "Temp", 32, GVF_GLOBAL_ONLY), -1);

    // Subdirectory variable: missing ENV:a fails; works after CreateDir("ENV:a").
    CHECK_EQ(set_var(r, "a/b", "sub", GVF_GLOBAL_ONLY), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_DIR_NOT_FOUND);
    r.str(kData, "ENV:a");
    const u32 sub_lock = r.call(dos_lvo::CreateDir, kData);
    CHECK(sub_lock != 0);
    r.call(dos_lvo::UnLock, sub_lock);
    CHECK_EQ(set_var(r, "a/b", "sub", GVF_GLOBAL_ONLY), DOSTRUE);
    CHECK_EQ(get_var(r, "a/b", 32, 0), 3);
    CHECK(r.read_str(kData + 0x100) == "sub");

    // Reassigning ENV: follows the assign; pointing ENV: to ADF rejects writes.
    r.str(kData, "RAM:AltEnv");
    const u32 alt_dir = r.call(dos_lvo::CreateDir, kData);
    CHECK(alt_dir != 0);
    r.call(dos_lvo::UnLock, alt_dir);
    const u32 alt_lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(alt_lock != 0);
    r.str(kData, "ENV");
    CHECK_EQ(r.call(dos_lvo::AssignLock, kData, alt_lock), DOSTRUE);
    CHECK_EQ(set_var(r, "Alt", "val", GVF_GLOBAL_ONLY), DOSTRUE);
    r.str(kData, "RAM:AltEnv/Alt");
    const u32 alt_fh = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK(alt_fh != 0);
    CHECK_EQ(r.call(dos_lvo::Read, alt_fh, buf, 16), 3u);
    CHECK(r.bytes(buf, 3) == text("val"));
    CHECK_EQ(r.call(dos_lvo::Close, alt_fh), DOSTRUE);
    r.str(kData, "Alt");
    CHECK_EQ(r.call(dos_lvo::DeleteVar, kData, GVF_GLOBAL_ONLY), DOSTRUE);

    r.str(kData, "DF0:S");
    const u32 adf_s = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(adf_s != 0);
    r.str(kData, "ENV");
    CHECK_EQ(r.call(dos_lvo::AssignLock, kData, adf_s), DOSTRUE);
    CHECK_EQ(get_var(r, "Startup-Sequence", 32, GVF_GLOBAL_ONLY), 10);
    CHECK(r.read_str(kData + 0x100) == "echo hello");
    CHECK_EQ(r.io_err(), 11u);
    CHECK_EQ(set_var(r, "ReadOnly", "x", GVF_GLOBAL_ONLY), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);
    r.str(kData, "Startup-Sequence");
    CHECK_EQ(r.call(dos_lvo::DeleteVar, kData, GVF_GLOBAL_ONLY), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);
}

void ram_handler_port_and_zero_dates() {
    // RAM: has its own MsgPort on DosList nodes, locks, handles, GetDeviceProc and DoPkt.
    {
        Rig r;
        const u32 adf_port = r.call(dos_lvo::GetFileSysTask);
        CHECK(adf_port != 0);

        const u32 head = r.call(dos_lvo::LockDosList, LDF_ALL | LDF_READ);
        r.str(kData, "RAM");
        const u32 ram_dev = r.call(dos_lvo::FindDosEntry, head, kData, LDF_DEVICES);
        CHECK(ram_dev != 0);
        const u32 ram_port = r.get32(ram_dev + dol_Task);
        CHECK(ram_port != 0);
        CHECK(ram_port != adf_port);

        r.str(kData, "Ram Disk");
        const u32 ram_vol = r.call(dos_lvo::FindDosEntry, head, kData, LDF_VOLUMES);
        CHECK(ram_vol != 0);
        CHECK_EQ(r.get32(ram_vol + dol_Task), ram_port);

        r.str(kData, "DF0");
        const u32 df0_dev = r.call(dos_lvo::FindDosEntry, head, kData, LDF_DEVICES);
        CHECK(df0_dev != 0);
        CHECK_EQ(r.get32(df0_dev + dol_Task), adf_port);

        r.str(kData, "HombreTest");
        const u32 adf_vol = r.call(dos_lvo::FindDosEntry, head, kData, LDF_VOLUMES);
        CHECK(adf_vol != 0);
        CHECK_EQ(r.get32(adf_vol + dol_Task), adf_port);
        r.call(dos_lvo::UnLockDosList, LDF_ALL | LDF_READ);

        const u32 id = kData + 0x100;
        CHECK_EQ(r.call(dos_lvo::DoPkt, ram_port, ACTION_DISK_INFO, id >> 2), DOSTRUE);
        CHECK_EQ(r.get32(id + id_DiskState), ID_VALIDATED);
        CHECK_EQ(r.get32(id + id_VolumeNode), ram_vol >> 2);

        CHECK_EQ(r.call(dos_lvo::DoPkt, adf_port, ACTION_DISK_INFO, id >> 2), DOSTRUE);
        CHECK_EQ(r.get32(id + id_DiskState), ID_WRITE_PROTECTED);
        CHECK_EQ(r.get32(id + id_VolumeNode), adf_vol >> 2);

        CHECK_EQ(r.call(dos_lvo::DoPkt, ram_port, ACTION_CURRENT_VOLUME), ram_vol >> 2);

        for (const char* ram_name : {"RAM:", "Ram Disk:", "T:", "ENV:"}) {
            r.str(kData, ram_name);
            const u32 dp = r.call(dos_lvo::GetDeviceProc, kData, 0);
            CHECK(dp != 0);
            CHECK_EQ(r.get32(dp + dvp_Port), ram_port);
            r.call(dos_lvo::FreeDeviceProc, dp);
        }
        for (const char* adf_name : {"SYS:", "DF0:", "HombreTest:"}) {
            r.str(kData, adf_name);
            const u32 dp = r.call(dos_lvo::GetDeviceProc, kData, 0);
            CHECK(dp != 0);
            CHECK_EQ(r.get32(dp + dvp_Port), adf_port);
            r.call(dos_lvo::FreeDeviceProc, dp);
        }

        r.str(kData, "RAM:T");
        const u32 ram_lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
        CHECK(ram_lock != 0);
        CHECK_EQ(r.get32((ram_lock << 2) + fl_Task), ram_port);

        r.str(kData, "RAM:probe");
        const u32 ram_fh = r.call(dos_lvo::Open, kData, MODE_NEWFILE);
        CHECK(ram_fh != 0);
        CHECK_EQ(r.get32(handle_at(ram_fh) + fh_Type), ram_port);
        r.call(dos_lvo::Close, ram_fh);

        const u32 bstr = kData + 0x200;
        const u32 buf = kData + 0x300;
        put_bstr_at(r, bstr, "T");
        const u32 pkt_t =
            r.call(dos_lvo::DoPkt, ram_port, ACTION_LOCATE_OBJECT, 0, bstr >> 2, SHARED_LOCK);
        CHECK(pkt_t != 0);
        CHECK_EQ(r.call(dos_lvo::SameLock, pkt_t, ram_lock), LOCK_SAME);
        CHECK_EQ(r.call(dos_lvo::NameFromLock, pkt_t, buf, 64), DOSTRUE);
        CHECK(r.read_str(buf) == "Ram Disk:T");
        r.call(dos_lvo::UnLock, pkt_t);
        r.call(dos_lvo::UnLock, ram_lock);
    }

    // Boot-time RAM nodes with zero dates receive the clock date when set_clock runs;
    // ENVARC copies keep their non-zero source dates.
    {
        std::vector<AdfFile> files = standard_files();
        files.push_back({"Prefs/Env-Archive/kept", text("v")});
        std::vector<u8> image = build_adf("HombreTest", false, files);
        AdfVolume vol{};
        CHECK(adf_mount(image.data(), image.size(), vol) == FsError::Ok);
        DirEntry kept{};
        CHECK(adf_find(vol, "Prefs/Env-Archive/kept", kept) == FsError::Ok);
        const auto put_be32_at = [&](u32 block, u32 long_idx, u32 value) {
            const usize off = static_cast<usize>(block) * 512 + long_idx * 4;
            image[off + 0] = static_cast<u8>(value >> 24);
            image[off + 1] = static_cast<u8>(value >> 16);
            image[off + 2] = static_cast<u8>(value >> 8);
            image[off + 3] = static_cast<u8>(value);
        };
        put_be32_at(kept.header_block, 105, 42);
        put_be32_at(kept.header_block, 106, 100);
        put_be32_at(kept.header_block, 107, 200);
        adf_fix_checksum(image, kept.header_block);

        Rig r(std::move(image));
        g_dos.set_clock(fake_clock_2026);

        const u32 fib = kData + 0x200;
        r.str(kData, "RAM:T");
        const u32 t_lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
        CHECK(t_lock != 0);
        CHECK_EQ(r.call(dos_lvo::Examine, t_lock, fib), DOSTRUE);
        CHECK_EQ(r.get32(fib + fib_DateStamp + ds_Days), 17853u);
        CHECK_EQ(r.get32(fib + fib_DateStamp + ds_Minute), 17u * 60u + 30u);
        CHECK_EQ(r.get32(fib + fib_DateStamp + ds_Tick), 45u * 50u);
        r.call(dos_lvo::UnLock, t_lock);

        r.str(kData, "ENV:kept");
        const u32 kept_lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
        CHECK(kept_lock != 0);
        CHECK_EQ(r.call(dos_lvo::Examine, kept_lock, fib), DOSTRUE);
        CHECK_EQ(r.get32(fib + fib_DateStamp + ds_Days), 42u);
        CHECK_EQ(r.get32(fib + fib_DateStamp + ds_Minute), 100u);
        CHECK_EQ(r.get32(fib + fib_DateStamp + ds_Tick), 200u);
        r.call(dos_lvo::UnLock, kept_lock);
    }
}

struct FakeDelayHost {
    u64 now_us = 100000;
    u64 step_us = 20000;
    u32 idle_calls = 0;
    bool idle_ok = false;
    bool send_ctrl_c_at_idle = false;
    u32 ctrl_c_on_call = 0;
    std::vector<std::pair<u32, u32>> switches;
};

bool fake_delay_create(void*, u32) { return true; }
void fake_delay_switch(void* ctx, u32 from, u32 to) {
    static_cast<FakeDelayHost*>(ctx)->switches.push_back({from, to});
}
void fake_delay_destroy(void*, u32) {}
bool fake_delay_slice_over(void*) { return false; }
void fake_delay_poll(void*) {}
bool fake_delay_idle(void* ctx) {
    FakeDelayHost& h = *static_cast<FakeDelayHost*>(ctx);
    ++h.idle_calls;
    if (h.send_ctrl_c_at_idle && h.idle_calls == h.ctrl_c_on_call) {
        g_exec.signal_current_task(SIGBREAKF_CTRL_C);
    }
    h.now_us += h.step_us;
    return h.idle_ok;
}
u64 fake_delay_now(void* ctx) { return static_cast<FakeDelayHost*>(ctx)->now_us; }

void delay_blocks_and_wakes_with_fake_host() {
    // Delay(0) returns immediately without idling, and Delay(ticks) idles
    // until now_us reaches deadline even when idle returns false.
    {
        Rig r;
        FakeDelayHost host{};
        g_exec.set_task_host(TaskHost{fake_delay_create, fake_delay_switch, fake_delay_destroy,
                                      fake_delay_slice_over, fake_delay_poll, fake_delay_idle,
                                      fake_delay_now, &host});
        CHECK_EQ(r.call(dos_lvo::Delay, 0), 0u);
        CHECK_EQ(host.idle_calls, 0u);

        CHECK_EQ(r.call(dos_lvo::Delay, 5), 0u);
        CHECK_EQ(host.idle_calls, 5u);
        CHECK_EQ(host.now_us, 200000u);
    }

    // With a child task ready, Delay marks the caller Waiting with a deadline
    // and switches away; Signal does not wake it early, and passing the
    // deadline wakes it back to Ready.
    {
        Rig r;
        FakeDelayHost host{};
        g_exec.set_task_host(TaskHost{fake_delay_create, fake_delay_switch, fake_delay_destroy,
                                      fake_delay_slice_over, fake_delay_poll, fake_delay_idle,
                                      fake_delay_now, &host});
        const u32 boot = r.proc();
        const u32 child = kData + 0x200;
        for (u32 i = 0; i < TC_SIZE; ++i) {
            r.put8(child + i, 0);
        }
        r.put8(child + LN_TYPE, NT_TASK);
        r.put8(child + LN_PRI, 0);
        r.put32(child + TC_SPLOWER, kData + 0x1000);
        r.put32(child + TC_SPUPPER, kData + 0x2000);
        r.put32(child + TC_SPREG, kData + 0x2000);
        r.cpu().a[1] = child;
        r.cpu().a[2] = 0x2000;
        r.cpu().a[3] = 0;
        CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);

        CHECK_EQ(r.call(dos_lvo::Delay, 10), 0u);
        CHECK_EQ(g_exec.scheduler().current(), 1);
        CHECK_EQ(r.get8(boot + TC_STATE), TS_WAIT);
        CHECK(g_exec.scheduler().slot(0).state == TaskState::Waiting);
        CHECK_EQ(host.switches.size(), 1u);
        CHECK_EQ(host.switches[0].first, 0u);
        CHECK_EQ(host.switches[0].second, 1u);

        // Sending a signal (even Ctrl+C) does not wake a sleeping task early.
        r.cpu().a[1] = boot;
        r.cpu().d[0] = SIGBREAKF_CTRL_C;
        CHECK_EQ(r.exec(exec_lvo::Signal), ExitReason::Halt);
        CHECK(g_exec.scheduler().slot(0).state == TaskState::Waiting);

        // Advancing before the deadline keeps it Waiting.
        r.cpu().exit = ExitReason::None;
        host.now_us = 299999;
        CHECK(!g_exec.yield_in_native());
        CHECK(g_exec.scheduler().slot(0).state == TaskState::Waiting);

        // Reaching the deadline wakes boot and switches back on yield.
        host.now_us = 300000;
        CHECK(g_exec.yield_in_native());
        CHECK_EQ(g_exec.scheduler().current(), 0);
        CHECK_EQ(r.get8(boot + TC_STATE), TS_RUN);
        g_exec.end_child_tasks();
    }

    // Ctrl+C arriving on the boot task during Delay ends the run with Break
    // once the delay finishes.
    {
        Rig r;
        FakeDelayHost host{};
        host.send_ctrl_c_at_idle = true;
        host.ctrl_c_on_call = 2;
        g_exec.set_task_host(TaskHost{fake_delay_create, fake_delay_switch, fake_delay_destroy,
                                      fake_delay_slice_over, fake_delay_poll, fake_delay_idle,
                                      fake_delay_now, &host});
        r.cpu().d[1] = 4;
        CHECK_EQ(r.dos(dos_lvo::Delay), ExitReason::Break);
        CHECK_EQ(host.idle_calls, 4u);
        CHECK_EQ(host.now_us, 180000u);
    }
}

// A record lock that cannot have the record waits for its timeout, and the
// task sleeps while it does.
void a_record_lock_waits_until_its_timeout() {
    Rig r;
    FakeDelayHost host{};
    g_exec.set_task_host(TaskHost{fake_delay_create, fake_delay_switch, fake_delay_destroy,
                                  fake_delay_slice_over, fake_delay_poll, fake_delay_idle,
                                  fake_delay_now, &host});
    CHECK_EQ(write_file_in(r, "RAM:Rec", "0123456789"), 10u);
    r.str(kData + 0x600, "RAM:Rec");
    const u32 a = r.call(dos_lvo::Open, kData + 0x600, MODE_OLDFILE);
    const u32 b = r.call(dos_lvo::Open, kData + 0x600, MODE_OLDFILE);
    CHECK(a != 0);
    CHECK(b != 0);
    CHECK_EQ(r.call(dos_lvo::LockRecord, a, 0, 10, 0, 0), DOSTRUE);
    const u64 before = host.now_us;
    CHECK_EQ(r.call(dos_lvo::LockRecord, b, 0, 10, 0, 5), 0u);
    CHECK_EQ(r.io_err(), ERROR_LOCK_TIMEOUT);
    CHECK(host.now_us >= before + 100000);
    // The task waits no more, so the record given back does not cut its next
    // sleep short.
    r.call(dos_lvo::Close, a);
    const u64 asleep = host.now_us;
    NativeWait slept;
    CHECK(g_exec.wait_native(0, 100000, slept));
    CHECK(host.now_us >= asleep + 100000);
    r.call(dos_lvo::Close, b);
}

bool noop_create(void*, u32) { return true; }
void noop_switch(void*, u32, u32) {}
void noop_destroy(void*, u32) {}

void use_noop_task_host() {
    g_exec.set_task_host(TaskHost{noop_create, noop_switch, noop_destroy, nullptr, nullptr,
                                  nullptr, nullptr, nullptr});
}

void idle_task(void*) {}

u32 load_echo_seg(Rig& r) {
    r.str(kData, "C:Hello");
    const u32 seglist = r.call(dos_lvo::LoadSeg, kData);
    CHECK(seglist != 0);
    return seglist;
}

u32 create_cli(Rig& r, u32 seglist, const char* name, const char* args, u32 stack = 0) {
    const u32 tags = kData + 0x400;
    const u32 name_at = kData + 0x500;
    const u32 args_at = kData + 0x600;
    r.str(name_at, name);
    r.str(args_at, args);
    u32 n = 0;
    auto tag = [&](u32 tag_value, u32 data) {
        r.put32(tags + n, tag_value);
        r.put32(tags + n + 4, data);
        n += 8;
    };
    tag(NP_Seglist, seglist);
    tag(NP_FreeSeglist, 0);
    tag(NP_Name, name_at);
    tag(NP_Cli, DOSTRUE);
    tag(NP_Arguments, args_at);
    if (stack != 0) {
        tag(NP_StackSize, stack);
    }
    tag(TAG_DONE, 0);
    return r.call(dos_lvo::CreateNewProc, tags);
}

void contexts_keep_their_state_apart() {
    Rig r;
    use_noop_task_host();
    const u32 seglist = load_echo_seg(r);
    const u32 p2 = create_cli(r, seglist, "two", "alpha beta");
    const u32 p3 = create_cli(r, seglist, "three", "gamma");
    CHECK(p2 != 0);
    CHECK(p3 != 0);
    CHECK_EQ(r.call(dos_lvo::MaxCli), 3u);
    CHECK_EQ(r.call(dos_lvo::FindCliProc, 2), p2);
    CHECK_EQ(r.call(dos_lvo::FindCliProc, 3), p3);
    CHECK_EQ(r.call(dos_lvo::FindCliProc, 4), 0u);

    const u32 root = r.get32(r.base() + dl_Root);
    const u32 tasks = r.get32(root + rn_TaskArray) << 2;
    CHECK_EQ(r.get32(tasks), Dos::kClisPerBlock);
    CHECK_EQ(r.get32(tasks + 2 * 4), p2 + pr_MsgPort);
    CHECK_EQ(r.get32(tasks + 3 * 4), p3 + pr_MsgPort);

    g_exec.set_this_task(p2);
    CHECK(r.read_str(r.call(dos_lvo::GetArgStr)).find("alpha beta") == 0);
    r.str(kData, "RAM:ctx2");
    const u32 h2 = r.call(dos_lvo::Open, kData, MODE_NEWFILE);
    r.str(kData, "RAM:T");
    const u32 l2 = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    g_exec.set_this_task(p3);
    CHECK(r.read_str(r.call(dos_lvo::GetArgStr)).find("gamma") == 0);
    r.str(kData, "RAM:ctx3");
    const u32 h3 = r.call(dos_lvo::Open, kData, MODE_NEWFILE);
    r.str(kData, "RAM:T");
    const u32 l3 = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(h2 != 0);
    CHECK(h3 != 0);
    CHECK(h2 != h3);
    CHECK(l2 != 0);
    CHECK(l3 != 0);
    CHECK(l2 != l3);

    g_exec.set_this_task(p2);
    CHECK_EQ(r.call(dos_lvo::Exit, 7), 7u);
    r.m.cpu.exit = ExitReason::None;
    g_exec.set_this_task(r.proc());
    r.cpu().a[1] = p2;
    CHECK_EQ(r.exec(exec_lvo::RemTask), ExitReason::Halt);
    CHECK(logged("dos: CLI 2 ended, returned 7"));
    CHECK_EQ(r.call(dos_lvo::FindCliProc, 2), 0u);

    CHECK_EQ(r.call(dos_lvo::Read, h3, kData + 0x300, 4), 0u);
    CHECK_EQ(r.call(dos_lvo::Read, h2, kData + 0x300, 4), 0xFFFFFFFFu);

    g_exec.set_this_task(p3);
    CHECK_EQ(r.call(dos_lvo::Exit, 3), 3u);
    r.m.cpu.exit = ExitReason::None;
    g_exec.set_this_task(r.proc());
    r.cpu().a[1] = p3;
    CHECK_EQ(r.exec(exec_lvo::RemTask), ExitReason::Halt);
    CHECK(logged("dos: CLI 3 ended, returned 3"));
}

// The nodes of rn_CliList, each as its first CLI number and the longs of its
// array, the count first.
std::vector<std::pair<u32, std::vector<u32>>> cli_lists(Rig& r) {
    const u32 list = r.get32(r.base() + dl_Root) + rn_CliList;
    std::vector<std::pair<u32, std::vector<u32>>> blocks;
    u32 pred = list;
    for (u32 node = r.get32(list + MLH_HEAD); r.get32(node + LN_SUCC) != 0;
         node = r.get32(node + LN_SUCC)) {
        CHECK_EQ(r.get32(node + LN_PRED), pred);
        pred = node;
        const u32 array = r.get32(node + 12);
        std::vector<u32> longs{r.get32(array)};
        for (u32 i = 1; i <= longs[0]; ++i) {
            longs.push_back(r.get32(array + i * 4));
        }
        blocks.emplace_back(r.get32(node + 8), longs);
        CHECK(blocks.size() < 100);
    }
    CHECK_EQ(r.get32(list + MLH_TAILPRED), pred);
    return blocks;
}

void end_process(Rig& r, u32 process) {
    g_exec.set_this_task(r.proc());
    r.cpu().a[1] = process;
    CHECK_EQ(r.exec(exec_lvo::RemTask), ExitReason::Halt);
}

// Handles and locks past those dos starts with come in further blocks of
// guest memory, and the ones given out before stay what they were.
void file_handles_and_locks_grow_with_their_use() {
    Rig r;
    r.str(kData, "C:Echo");
    const u32 old = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK_EQ(r.call(dos_lvo::Close, old), DOSTRUE);
    const u32 first = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK_EQ(handle_at(first), handle_at(old));
    CHECK(first != old);
    std::vector<u32> handles{first};
    for (u32 i = 0; i < 3 * Dos::kBlockHandles; ++i) {
        const u32 fh = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
        CHECK(fh != 0);
        // A handle's BPTR names an address in the first 16 MiB.
        CHECK_EQ(r.get32(handle_at(fh) + fh_Args), i + 3);
        handles.push_back(fh);
    }
    std::vector<u32> places;
    for (u32 fh : handles) {
        places.push_back(handle_at(fh));
    }
    std::sort(places.begin(), places.end());
    CHECK(std::adjacent_find(places.begin(), places.end()) == places.end());
    // The one closed before is still dead, the one opened before reads.
    CHECK_EQ(r.call(dos_lvo::Read, old, kData + 0x100, 4), 0xFFFFFFFFu);
    for (u32 fh : {handles.front(), handles[Dos::kBlockHandles], handles.back()}) {
        CHECK_EQ(r.call(dos_lvo::Read, fh, kData + 0x100, 4), 4u);
        CHECK_EQ(r.get8(kData + 0x100), echo_bytes()[0]);
    }
    const u32 far = handles[2 * Dos::kBlockHandles];
    CHECK_EQ(r.call(dos_lvo::Close, far), DOSTRUE);
    const u32 again = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK_EQ(handle_at(again), handle_at(far));
    CHECK_EQ(r.call(dos_lvo::Close, far), DOSFALSE);
    CHECK_EQ(r.call(dos_lvo::Close, again), DOSTRUE);
    for (u32 fh : handles) {
        if (fh != far) {
            CHECK_EQ(r.call(dos_lvo::Close, fh), DOSTRUE);
        }
    }

    r.str(kData, "C:");
    std::vector<u32> locks;
    for (u32 i = 0; i < 3 * Dos::kBlockLocks; ++i) {
        locks.push_back(r.call(dos_lvo::Lock, kData, SHARED_LOCK));
        CHECK(locks.back() != 0);
    }
    std::vector<u32> sorted = locks;
    std::sort(sorted.begin(), sorted.end());
    CHECK(std::adjacent_find(sorted.begin(), sorted.end()) == sorted.end());
    const u32 dup = r.call(dos_lvo::DupLock, locks.back());
    CHECK(dup != 0);
    CHECK_EQ(r.call(dos_lvo::SameLock, dup, locks.front()), 0u);
    r.call(dos_lvo::UnLock, dup);
    g_lines.clear();
    for (u32 lock : locks) {
        r.call(dos_lvo::UnLock, lock);
    }
    CHECK(g_lines.empty());
}

// A process there is no memory for is not made, and leaves nothing behind.
void a_process_there_is_no_memory_for_is_not_made() {
    Rig r;
    use_noop_task_host();
    const u32 seglist = load_echo_seg(r);
    u32 made = 0;
    {
        const FailingMemory none(0);
        g_lines.clear();
        while (create_cli(r, seglist, "many", "x") != 0) {
            CHECK(++made < 200);
        }
        CHECK_EQ(r.io_err(), ERROR_NO_FREE_STORE);
        CHECK(logged_containing(": no memory for "));
    }
    CHECK_EQ(r.call(dos_lvo::MaxCli), made + 1);
    CHECK_EQ(r.call(dos_lvo::FindCliProc, made + 2), 0u);
    const u32 after = create_cli(r, seglist, "after", "x");
    CHECK(after != 0);
    CHECK_EQ(r.get32(after + pr_TaskNum), made + 2);
}

// Past the numbers of the first block, a CLI number takes memory for its
// block.
void a_cli_number_there_is_no_memory_for_is_not_given() {
    Rig r;
    use_noop_task_host();
    const u32 seglist = load_echo_seg(r);
    for (u32 number = 2; number <= Dos::kClisPerBlock; ++number) {
        CHECK(create_cli(r, seglist, "many", "x") != 0);
    }
    std::vector<std::pair<u32, u32>> eaten;
    for (;;) {
        const u32 largest = g_exec.avail_mem(MEMF_LARGEST);
        if (largest == 0) {
            break;
        }
        const u32 block = g_exec.raw_alloc(largest, 0);
        CHECK(block != 0);
        eaten.emplace_back(block, largest);
    }
    g_lines.clear();
    CHECK_EQ(create_cli(r, seglist, "more", "x"), 0u);
    CHECK(logged("dos: no memory for CLI number 33"));
    CHECK_EQ(r.io_err(), ERROR_NO_FREE_STORE);
    CHECK_EQ(cli_lists(r).size(), 1u);
    CHECK_EQ(r.call(dos_lvo::MaxCli), Dos::kClisPerBlock);
    for (const auto& [block, bytes] : eaten) {
        g_exec.raw_free(block, bytes);
    }
    const u32 more = create_cli(r, seglist, "more", "x");
    CHECK(more != 0);
    CHECK_EQ(r.get32(more + pr_TaskNum), Dos::kClisPerBlock + 1);
    CHECK_EQ(cli_lists(r).size(), 2u);
}

// Memory is all that bounds the processes: a hundred run beside each other,
// each with a NIL: input, a current directory lock of its own and a CLI
// number, which MaxCli, FindCliProc and the lists on the RootNode tell of.
void a_hundred_processes_run_beside_each_other() {
    Rig r;
    use_noop_task_host();
    const u32 seglist = load_echo_seg(r);
    r.str(kData, "C:");
    const u32 here = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(here != 0);
    r.call(dos_lvo::CurrentDir, here);
    constexpr u32 kCount = 100;
    std::vector<u32> processes;
    std::vector<u32> inputs;
    std::vector<u32> directories;
    for (u32 i = 0; i < kCount; ++i) {
        const u32 p = create_cli(r, seglist, "many", "x");
        CHECK(p != 0);
        CHECK_EQ(r.get32(p + pr_TaskNum), i + 2);
        processes.push_back(p);
        inputs.push_back(r.get32(p + pr_CIS));
        directories.push_back(r.get32(p + pr_CurrentDir));
    }
    for (std::vector<u32>* all : {&inputs, &directories}) {
        std::vector<u32> sorted = *all;
        std::sort(sorted.begin(), sorted.end());
        CHECK(sorted.front() != 0);
        CHECK(std::adjacent_find(sorted.begin(), sorted.end()) == sorted.end());
    }
    CHECK_EQ(r.call(dos_lvo::MaxCli), kCount + 1);
    for (u32 i = 0; i < kCount; ++i) {
        CHECK_EQ(r.call(dos_lvo::FindCliProc, i + 2), processes[i]);
    }
    CHECK_EQ(r.call(dos_lvo::FindCliProc, kCount + 2), 0u);

    // Blocks of 32 numbers, the first of them rn_TaskArray.
    const auto blocks = cli_lists(r);
    CHECK_EQ(blocks.size(), 4u);
    const u32 root = r.get32(r.base() + dl_Root);
    const u32 first_node = r.get32(root + rn_CliList + MLH_HEAD);
    CHECK_EQ(r.get32(first_node + 12), r.get32(root + rn_TaskArray) << 2);
    for (u32 block = 0; block < blocks.size(); ++block) {
        CHECK_EQ(blocks[block].first, 1 + block * 32);
        CHECK_EQ(blocks[block].second[0], 32u);
        for (u32 i = 1; i <= 32; ++i) {
            const u32 number = block * 32 + i;
            const u32 port = number == 1 ? r.proc() + pr_MsgPort
                             : number <= kCount + 1 ? processes[number - 2] + pr_MsgPort
                                                    : 0;
            CHECK_EQ(blocks[block].second[i], port);
        }
    }

    // Each works for itself.
    for (u32 i : {0u, 40u, 99u}) {
        g_exec.set_this_task(processes[i]);
        CHECK_EQ(r.call(dos_lvo::Input), inputs[i]);
        CHECK_EQ(r.call(dos_lvo::Read, inputs[i], kData + 0x100, 4), 0u);
        r.str(kData, "C:Hello");
        const u32 lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
        CHECK(lock != 0);
        r.call(dos_lvo::UnLock, lock);
    }

    // A number that is free again is the next one given out.
    end_process(r, processes[40]);
    CHECK_EQ(r.call(dos_lvo::FindCliProc, 42), 0u);
    CHECK_EQ(cli_lists(r)[1].second[10], 0u);
    const u32 again = create_cli(r, seglist, "again", "x");
    CHECK_EQ(r.get32(again + pr_TaskNum), 42u);
    processes[40] = again;
    for (u32 p : processes) {
        end_process(r, p);
    }
    CHECK_EQ(r.call(dos_lvo::MaxCli), 1u);
    CHECK_EQ(r.call(dos_lvo::FindCliProc, 2), 0u);
    CHECK_EQ(cli_lists(r).size(), 4u);
    CHECK_EQ(cli_lists(r)[3].second[1], 0u);
}

// Writes the items, tag and data in turn, as a tag list at at.
u32 put_tags(Rig& r, u32 at, std::initializer_list<u32> longs) {
    u32 n = at;
    for (u32 value : longs) {
        r.put32(n, value);
        n += 4;
    }
    return at;
}

// CreateNewProc and SystemTagList pass over the control tags, end at a list
// that loops as if it ended there, and fail on one they cannot read.
void process_tag_lists_are_walked_to_their_end() {
    Rig r;
    use_noop_task_host();
    const u32 seglist = load_echo_seg(r);
    r.str(kData + 0x500, "walked");
    r.str(kData + 0x520, "skipped");
    r.str(kData + 0x540, "ignored");
    r.str(kData + 0x560, "past");
    const u32 list = kData + 0x400;
    const u32 more = put_tags(r, kData + 0x480, {TAG_SKIP, 0, NP_Name, kData + 0x500,
                                                TAG_DONE, 0, NP_Name, kData + 0x560});
    put_tags(r, list, {TAG_IGNORE, NP_Seglist, NP_Seglist, seglist, NP_FreeSeglist, 0,
                       TAG_SKIP, 1, NP_Priority, 5, NP_Name, kData + 0x520,
                       TAG_MORE, more, NP_Name, kData + 0x560});
    const u32 process = r.call(dos_lvo::CreateNewProc, list);
    CHECK(process != 0);
    CHECK_EQ(r.get8(process + LN_PRI), 0u);
    CHECK(r.read_str(r.get32(process + LN_NAME)) == "walked");
    end_process(r, process);

    // The tags of a list that loops count, the last of each.
    put_tags(r, list, {NP_Seglist, seglist, NP_FreeSeglist, 0, NP_Name, kData + 0x500,
                       TAG_MORE, list});
    const u32 looped = r.call(dos_lvo::CreateNewProc, list);
    CHECK(looped != 0);
    end_process(r, looped);
    put_tags(r, list, {TAG_MORE, list});
    CHECK_EQ(r.call(dos_lvo::CreateNewProc, list), 0u);
    r.str(kData, "Avail CHIP");
    CHECK_EQ(r.call(dos_lvo::SystemTagList, kData, list), 0u);

    // No list, which is not one at address 0, and one whose TAG_DONE has no
    // data in memory.
    r.put32(0, TAG_IGNORE);
    put_tags(r, 8, {NP_Seglist, seglist});
    CHECK_EQ(r.call(dos_lvo::CreateNewProc, 0), 0u);
    put_tags(r, 8, {0, 0});
    r.put32(0, 0);
    CHECK_EQ(r.call(dos_lvo::SystemTagList, kData, 0), 0u);
    r.put32(kTestGuestBytes - 4, TAG_DONE);
    CHECK_EQ(r.call(dos_lvo::CreateNewProc, kTestGuestBytes - 4), 0u);
    CHECK_EQ(r.call(dos_lvo::SystemTagList, kData, kTestGuestBytes - 4), 0u);

    // A list that runs off the memory, and an item cut in half there.
    put_tags(r, kTestGuestBytes - 8, {NP_Seglist, seglist});
    r.cpu().d[1] = kTestGuestBytes - 8;
    CHECK_EQ(r.dos(dos_lvo::CreateNewProc), ExitReason::BusError);
    CHECK_EQ(r.cpu().fault_addr, kTestGuestBytes);
    r.put32(kTestGuestBytes - 4, SYS_Asynch);
    r.cpu().d[1] = kData;
    r.cpu().d[2] = kTestGuestBytes - 4;
    CHECK_EQ(r.dos(dos_lvo::SystemTagList), ExitReason::BusError);
    CHECK_EQ(r.cpu().fault_addr, kTestGuestBytes);
    r.m.cpu.exit = ExitReason::None;
    CHECK_EQ(r.call(dos_lvo::FindCliProc, 2), 0u);
}

// A Workbench tool such as System/CLI starts without a CLI, makes one with
// AllocDosObject and names its directory with SetCurrentDirName: the names
// go into the buffers that CLI came with, and low memory, AbsExecBase among
// it, stays as it was.
void cli_of_alloc_dos_object_keeps_its_names() {
    Rig r;
    use_noop_task_host();
    const u32 seglist = load_echo_seg(r);
    const u32 tags = kData + 0x400;
    r.str(kData + 0x500, "Tool");
    r.put32(tags, NP_Seglist);
    r.put32(tags + 4, seglist);
    r.put32(tags + 8, NP_FreeSeglist);
    r.put32(tags + 12, 0);
    r.put32(tags + 16, NP_Name);
    r.put32(tags + 20, kData + 0x500);
    r.put32(tags + 24, TAG_DONE);
    r.put32(tags + 28, 0);
    const u32 tool = r.call(dos_lvo::CreateNewProc, tags);
    CHECK(tool != 0);
    CHECK_EQ(r.get32(tool + pr_CLI), 0u);

    const u32 low0 = r.get32(0);
    const u32 low4 = r.get32(4);
    g_exec.set_this_task(tool);
    const u32 cli = r.call(dos_lvo::AllocDosObject, DOS_CLI, 0);
    CHECK(cli != 0);
    for (u32 field : {cli_SetName, cli_CommandName, cli_Prompt, cli_CommandFile}) {
        CHECK(r.get32(cli + field) != 0);
    }
    const u32 set_name = r.get32(cli + cli_SetName);
    const u32 prompt = r.get32(cli + cli_Prompt);
    const u32 command_name = r.get32(cli + cli_CommandName);
    r.put32(tool + pr_CLI, cli >> 2);

    const u32 buf = kData + 0x100;
    r.str(kData, "SYS:");
    CHECK_EQ(r.call(dos_lvo::SetCurrentDirName, kData), DOSTRUE);
    r.str(kData, "%N> ");
    CHECK_EQ(r.call(dos_lvo::SetPrompt, kData), DOSTRUE);
    r.str(kData, "Tool");
    CHECK_EQ(r.call(dos_lvo::SetProgramName, kData), DOSTRUE);
    CHECK_EQ(r.get32(0), low0);
    CHECK_EQ(r.get32(4), low4);
    CHECK_EQ(r.get32(cli + cli_SetName), set_name);
    CHECK_EQ(r.get32(cli + cli_Prompt), prompt);
    CHECK_EQ(r.get32(cli + cli_CommandName), command_name);
    CHECK_EQ(r.call(dos_lvo::GetCurrentDirName, buf, 64), DOSTRUE);
    CHECK(r.read_str(buf) == "SYS:");
    CHECK_EQ(r.call(dos_lvo::GetPrompt, buf, 64), DOSTRUE);
    CHECK(r.read_str(buf) == "%N> ");
    CHECK_EQ(r.call(dos_lvo::GetProgramName, buf, 64), DOSTRUE);
    CHECK(r.read_str(buf) == "Tool");

    // A CLI with no buffer for a name cannot be given that name.
    r.put32(cli + cli_SetName, 0);
    r.str(kData, "SYS:");
    CHECK_EQ(r.call(dos_lvo::SetCurrentDirName, kData), DOSFALSE);
    CHECK_EQ(r.get32(0), low0);
    CHECK_EQ(r.get32(4), low4);
    r.put32(cli + cli_SetName, set_name);

    r.put32(tool + pr_CLI, 0);
    r.call(dos_lvo::FreeDosObject, DOS_CLI, cli);
    g_exec.set_this_task(r.proc());
}

void nil_reads_end_of_file_and_swallows_writes() {
    Rig r;
    r.str(kData, "NIL:");
    const u32 handle = r.call(dos_lvo::Open, kData, MODE_NEWFILE);
    CHECK(handle != 0);
    r.str(kData + 0x100, "abc");
    CHECK_EQ(r.call(dos_lvo::Write, handle, kData + 0x100, 3), 3u);
    CHECK_EQ(r.call(dos_lvo::Read, handle, kData + 0x200, 8), 0u);
    CHECK_EQ(r.call(dos_lvo::Close, handle), DOSTRUE);
}

void create_new_proc_builds_a_process() {
    Rig r;
    use_noop_task_host();
    const u32 seglist = load_echo_seg(r);
    const u32 process = create_cli(r, seglist, "newproc", "arg", 2048);
    CHECK(process != 0);
    CHECK_EQ(r.get8(process + LN_TYPE), NT_PROCESS);
    CHECK(r.read_str(r.get32(process + LN_NAME)) == "newproc");
    CHECK_EQ(r.get32(process + pr_TaskNum), 2u);
    CHECK_EQ(r.get32(process + pr_StackSize), 2048u);
    CHECK(r.read_str(r.get32(process + pr_Arguments)).find("arg") == 0);
    const u32 cli = r.get32(process + pr_CLI) << 2;
    CHECK(cli != 0);
    CHECK_EQ(r.get32(cli + cli_Background), DOSTRUE);
    CHECK_EQ(r.get32(cli + cli_DefaultStack), 512u);
    CHECK_EQ(r.get32(cli + cli_StandardInput), r.get32(process + pr_CIS));
    CHECK_EQ(r.get32(cli + cli_CurrentOutput), r.get32(process + pr_COS));

    const u32 root = r.get32(r.base() + dl_Root);
    const u32 tasks = r.get32(root + rn_TaskArray) << 2;
    CHECK_EQ(r.get32(tasks + 2 * 4), process + pr_MsgPort);

    g_exec.set_this_task(process);
    const u32 in = r.call(dos_lvo::Input);
    CHECK_EQ(in, r.get32(process + pr_CIS));
    r.str(kData + 0x300, "abc");
    CHECK_EQ(r.call(dos_lvo::Read, in, kData + 0x380, 8), 0u);
    CHECK_EQ(r.call(dos_lvo::Write, in, kData + 0x300, 3), 3u);
    g_exec.set_this_task(r.proc());
}

// --- multiple consoles ----------------------------------------------------

struct TestConsole {
    std::string written;
    std::vector<std::string> lines;
    usize next_line = 0;
    std::vector<u32> timeouts;
    bool ready = false;
};

void test_console_write(void* ctx, const u8* data, u32 bytes) {
    static_cast<TestConsole*>(ctx)->written.append(reinterpret_cast<const char*>(data), bytes);
}

u32 test_console_read(void* ctx, u8* buf, u32 size) {
    TestConsole& c = *static_cast<TestConsole*>(ctx);
    if (c.next_line >= c.lines.size() || size == 0) {
        return 0;
    }
    const std::string& s = c.lines[c.next_line++];
    const u32 n = static_cast<u32>(std::min<usize>(s.size(), size));
    std::memcpy(buf, s.data(), n);
    return n;
}

bool test_console_ready(void* ctx, u32 timeout_us) {
    TestConsole& c = *static_cast<TestConsole*>(ctx);
    c.timeouts.push_back(timeout_us);
    return c.ready;
}

void console_handles_write_to_their_console() {
    Rig r;
    TestConsole one;
    g_dos.set_console(1, test_console_write, test_console_read, test_console_ready, &one);

    u32 in0 = 0;
    u32 out0 = 0;
    u32 in1 = 0;
    u32 out1 = 0;
    CHECK(g_dos.open_console_handles(0, in0, out0));
    CHECK(g_dos.open_console_handles(1, in1, out1));
    CHECK(in0 != 0 && out0 != 0 && in1 != 0 && out1 != 0);
    CHECK(in0 != out0 && in1 != out1);

    r.str(kData, "boot");
    CHECK_EQ(r.call(dos_lvo::Write, out0, kData, 4), 4u);
    CHECK_EQ(r.call(dos_lvo::Write, in0, kData, 4), 4u);
    CHECK(g_console == "bootboot");

    r.str(kData + 0x100, "one");
    CHECK_EQ(r.call(dos_lvo::Write, out1, kData + 0x100, 3), 3u);
    CHECK_EQ(r.call(dos_lvo::Write, in1, kData + 0x100, 3), 3u);
    CHECK(one.written == "oneone");
    CHECK(g_console == "bootboot");

    // WaitForChar asks the readiness of the handle's console.
    one.ready = true;
    CHECK_EQ(r.call(dos_lvo::WaitForChar, in1, 1234), DOSTRUE);
    CHECK_EQ(one.timeouts.size(), 1u);
    CHECK_EQ(one.timeouts[0], 1234u);

    u32 bad_in = 1;
    u32 bad_out = 2;
    CHECK(!g_dos.open_console_handles(Dos::kConsoleSlots, bad_in, bad_out));
    CHECK_EQ(bad_in, 0u);
    CHECK_EQ(bad_out, 0u);
}

void a_process_reads_and_writes_its_console() {
    Rig r;
    TestConsole one;
    one.lines = {"line\n"};
    g_dos.set_console(1, test_console_write, test_console_read, nullptr, &one);

    u32 process = 0;
    u32 cli_number = 0;
    CHECK(g_dos.create_shell_process(1, process, cli_number));
    const u32 cis = r.get32(process + pr_CIS);
    const u32 cos = r.get32(process + pr_COS);
    CHECK(cis != 0 && cos != 0);

    g_exec.set_this_task(process);
    r.str(kData, "out");
    CHECK_EQ(r.call(dos_lvo::Write, cos, kData, 3), 3u);
    CHECK(one.written == "out");
    CHECK(g_console.empty());

    // The argument line first, then the console's own reader.
    CHECK_EQ(r.call(dos_lvo::Read, cis, kData + 0x100, 8), 1u);
    CHECK_EQ(r.get8(kData + 0x100), static_cast<u32>('\n'));
    CHECK_EQ(r.call(dos_lvo::Read, cis, kData + 0x100, 8), 5u);
    CHECK(r.bytes(kData + 0x100, 5) == text("line\n"));
    g_exec.set_this_task(r.proc());
}

// The local variables of a process, "name=value", an alias as "name:value".
std::vector<std::string> vars_of(Rig& r, u32 process) {
    std::vector<std::string> out;
    const u32 list = process + pr_LocalVars;
    for (u32 n = r.get32(list + LH_HEAD); r.get32(n + LN_SUCC) != 0 && out.size() < 100;
         n = r.get32(n + LN_SUCC)) {
        const std::vector<u8> value = r.bytes(r.get32(n + lv_Value), r.get32(n + lv_Len));
        out.push_back(r.read_str(r.get32(n + LN_NAME)) +
                      (r.get8(n + LN_TYPE) == LV_ALIAS ? ":" : "=") +
                      std::string(value.begin(), value.end()));
    }
    return out;
}

// A new process starts with copies of its parent's local variables, unless
// NP_CopyVars says no. They are its own, and go when it ends.
void children_copy_the_local_variables() {
    using Vars = std::vector<std::string>;
    Rig r;
    use_noop_task_host();
    const u32 seglist = load_echo_seg(r);
    CHECK(g_dos.set_var("Planet", "Mars"));
    CHECK(g_dos.set_var("Planet", "Echo Venus", LV_ALIAS | GVF_LOCAL_ONLY));
    CHECK(g_dos.set_var("Empty", ""));
    const Vars all{"Planet=Mars", "Planet:Echo Venus", "Empty="};
    CHECK(vars_of(r, r.proc()) == all);
    const auto before = r.chunks();

    const u32 child = create_cli(r, seglist, "two", "");
    CHECK(child != 0);
    CHECK(vars_of(r, child) == all);
    CHECK(g_dos.set_var("Planet", "Earth"));
    CHECK(vars_of(r, child) == all);
    CHECK(g_dos.set_var("Planet", "Mars"));
    r.cpu().a[1] = child;
    CHECK_EQ(r.exec(exec_lvo::RemTask), ExitReason::Halt);

    const u32 tags = put_tags(r, kData + 0x400, {NP_Seglist, seglist, NP_FreeSeglist, 0,
                                                 NP_CopyVars, 0, TAG_DONE, 0});
    const u32 bare = r.call(dos_lvo::CreateNewProc, tags);
    CHECK(bare != 0);
    CHECK(vars_of(r, bare).empty());
    r.cpu().a[1] = bare;
    CHECK_EQ(r.exec(exec_lvo::RemTask), ExitReason::Halt);
    CHECK(r.chunks() == before);
}

// A background process writes to the console of the shell that started it
// and shares that shell's output handle; its end must not close the handle.
void background_process_uses_and_leaves_its_shell_output() {
    Rig r;
    use_noop_task_host();
    TestConsole one;
    g_dos.set_console(1, test_console_write, test_console_read, test_console_ready, &one);
    u32 shell = 0;
    u32 shell_cli = 0;
    CHECK(g_dos.create_shell_process(1, shell, shell_cli));
    g_exec.set_this_task(shell);
    const u32 shell_out = r.call(dos_lvo::Output);

    const u32 cli = g_dos.start_background("C:Hello", "");
    CHECK(cli != 0);
    const u32 process = r.call(dos_lvo::FindCliProc, cli);
    CHECK(process != 0);
    CHECK_EQ(r.get32(process + pr_COS), shell_out);
    r.cpu().a[1] = process;
    CHECK_EQ(r.exec(exec_lvo::RemTask), ExitReason::Halt);
    CHECK(logged_containing(" ended, returned"));

    r.str(kData, "still");
    CHECK_EQ(r.call(dos_lvo::Write, shell_out, kData, 5), 5u);
    CHECK(one.written == "still");
}

// A command started in the background gets the directory it was loaded from
// as its program directory, which PROGDIR: names; the lock goes when the
// process ends.
void background_commands_have_their_program_directory() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/ProgDir", progdir_command()});
    Rig r(files);
    use_noop_task_host();
    const auto before = r.chunks();

    auto check_progdir = [&](u32 process) {
        const u32 home = r.get32(process + pr_HomeDir);
        CHECK(home != 0);
        g_exec.set_this_task(process);
        r.str(kData, "PROGDIR:");
        const u32 prog = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
        CHECK(prog != 0);
        r.str(kData + 0x40, "SYS:C");
        const u32 c = r.call(dos_lvo::Lock, kData + 0x40, SHARED_LOCK);
        CHECK(c != 0);
        CHECK_EQ(r.call(dos_lvo::SameLock, prog, c), LOCK_SAME);
        r.call(dos_lvo::UnLock, prog);
        r.call(dos_lvo::UnLock, c);
        r.str(kData + 0x20, "PROGDIR:");
        CHECK_EQ(r.call(dos_lvo::IsFileSystem, kData + 0x20), DOSTRUE);
        g_exec.set_this_task(r.proc());
        return home;
    };

    // Run starts a command through start_background.
    const u32 run_cli = g_dos.start_background("C:ProgDir", "");
    CHECK(run_cli != 0);
    const u32 run = r.call(dos_lvo::FindCliProc, run_cli);
    CHECK(run != 0);
    const u32 run_home = check_progdir(run);
    end_process(r, run);
    CHECK_EQ(r.call(dos_lvo::DupLock, run_home), 0u);
    CHECK_EQ(r.io_err(), ERROR_INVALID_LOCK);
    CHECK(r.chunks() == before);

    // An asynchronous SystemTagList starts one through run_command_line.
    const u32 tags = kData + 0x400;
    r.put32(tags, SYS_Asynch);
    r.put32(tags + 4, DOSTRUE);
    r.put32(tags + 8, TAG_DONE);
    r.put32(tags + 12, 0);
    r.str(kData, "C:ProgDir");
    CHECK_EQ(r.call(dos_lvo::SystemTagList, kData, tags), 0u);
    const u32 async = r.call(dos_lvo::FindCliProc, 2);
    CHECK(async != 0);
    const u32 async_home = check_progdir(async);
    end_process(r, async);
    CHECK_EQ(r.call(dos_lvo::DupLock, async_home), 0u);
    CHECK_EQ(r.io_err(), ERROR_INVALID_LOCK);
    CHECK(r.chunks() == before);
}

// IsFileSystem answers for PROGDIR: as it does for a device, as long as the
// process has a program directory.
void progdir_is_a_file_system_with_a_home_directory() {
    Rig r;
    r.str(kData, "PROGDIR:");
    CHECK_EQ(r.call(dos_lvo::IsFileSystem, kData), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_DEVICE_NOT_MOUNTED);

    r.str(kData + 0x40, "SYS:C");
    const u32 c = r.call(dos_lvo::Lock, kData + 0x40, SHARED_LOCK);
    CHECK(c != 0);
    CHECK_EQ(r.call(dos_lvo::SetProgramDir, c), 0u);
    CHECK_EQ(r.call(dos_lvo::IsFileSystem, kData), DOSTRUE);
    r.str(kData, "progdir:");
    CHECK_EQ(r.call(dos_lvo::IsFileSystem, kData), DOSTRUE);
    CHECK_EQ(r.call(dos_lvo::SetProgramDir, 0), c);
    r.str(kData, "PROGDIR:");
    CHECK_EQ(r.call(dos_lvo::IsFileSystem, kData), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_DEVICE_NOT_MOUNTED);
    r.call(dos_lvo::UnLock, c);
}

void create_shell_process_builds_a_cli() {
    Rig r;
    TestConsole one;
    g_dos.set_console(1, test_console_write, test_console_read, nullptr, &one);

    u32 err = 0;
    CHECK(g_dos.change_dir("S:", err));
    g_dos.set_prompt("[shell] ");

    u32 process = 0;
    u32 cli_number = 0;
    CHECK(g_dos.create_shell_process(1, process, cli_number));
    CHECK(process != 0);
    CHECK(process != r.proc());
    CHECK_EQ(cli_number, 2u);
    CHECK_EQ(r.get8(process + LN_TYPE), NT_PROCESS);
    CHECK(r.read_str(r.get32(process + LN_NAME)) == "HombreShell");
    CHECK_EQ(r.get32(process + pr_TaskNum), 2u);
    CHECK_EQ(r.get32(process + pr_StackSize), Dos::kStackBytes);

    const u32 cli = r.get32(process + pr_CLI) << 2;
    const u32 cis = r.get32(process + pr_CIS);
    const u32 cos = r.get32(process + pr_COS);
    CHECK(cli != 0);
    CHECK(cis != 0 && cos != 0 && cis != cos);
    CHECK_EQ(r.get32(cli + cli_StandardInput), cis);
    CHECK_EQ(r.get32(cli + cli_CurrentInput), cis);
    CHECK_EQ(r.get32(cli + cli_StandardOutput), cos);
    CHECK_EQ(r.get32(cli + cli_CurrentOutput), cos);
    CHECK_EQ(r.get32(cli + cli_Interactive), DOSTRUE);
    CHECK_EQ(r.get32(cli + cli_Background), DOSFALSE);
    CHECK(r.read_bstr(r.get32(cli + cli_Prompt)) == "[shell] ");

    // The current directory is a copy of the boot shell's.
    const u32 dir = r.get32(process + pr_CurrentDir);
    CHECK(dir != 0);
    CHECK_EQ(r.call(dos_lvo::NameFromLock, dir, kData, 64), DOSTRUE);
    CHECK(r.read_str(kData) == "HombreTest:S");

    const u32 root = r.get32(r.base() + dl_Root);
    const u32 tasks = r.get32(root + rn_TaskArray) << 2;
    CHECK_EQ(r.get32(tasks + cli_number * 4), process + pr_MsgPort);

    // Its console handles are console 1's.
    g_exec.set_this_task(process);
    r.str(kData + 0x200, "shell");
    CHECK_EQ(r.call(dos_lvo::Write, cos, kData + 0x200, 5), 5u);
    CHECK(one.written == "shell");
    CHECK(g_console.empty());
    g_exec.set_this_task(r.proc());
}

// A shell opened from another one starts as that one is.
void a_new_shell_takes_after_its_opener() {
    Rig r;
    TestConsole one;
    TestConsole two;
    g_dos.set_console(1, test_console_write, test_console_read, nullptr, &one);
    g_dos.set_console(2, test_console_write, test_console_read, nullptr, &two);
    u32 first = 0;
    u32 number = 0;
    CHECK(g_dos.create_shell_process(1, first, number));
    g_exec.set_this_task(first);
    u32 err = 0;
    CHECK(g_dos.change_dir("S:", err, first));
    CHECK(g_dos.path_add("LIBS:", err));
    CHECK(g_dos.set_var("foo", "Echo z", LV_ALIAS | GVF_LOCAL_ONLY));
    g_dos.set_prompt("%N: ", first);
    g_dos.set_fail_level(20);
    g_dos.set_default_stack(8192);

    u32 second = 0;
    CHECK(g_dos.create_shell_process(2, second, number, first));
    CHECK_EQ(number, 3u);
    char text[64];
    CHECK(g_dos.current_dir_name(text, sizeof text, second));
    CHECK(std::string(text) == "HombreTest:S");
    CHECK(g_dos.prompt(text, sizeof text, second));
    CHECK(std::string(text) == "%N: ");
    CHECK_EQ(g_dos.fail_level(second), 20u);
    CHECK_EQ(g_dos.default_stack(second), 8192u);
    CHECK(vars_of(r, second) == (std::vector<std::string>{"foo:Echo z"}));
    g_exec.set_this_task(second);
    CHECK_EQ(g_dos.path_count(), 1u);
    g_exec.set_this_task(r.proc());
}

// The dev link's process writes to the link console, is no interactive
// CLI, and leaves the CLI numbers to the shells.
void create_link_process_builds_an_unnumbered_cli() {
    Rig r;
    TestConsole link;
    TestConsole window;
    g_dos.set_console(static_cast<u8>(Dos::kLinkConsole), test_console_write, test_console_read,
                      test_console_ready, &link);
    g_dos.set_console(1, test_console_write, test_console_read, nullptr, &window);

    u32 process = 0;
    CHECK(g_dos.create_link_process(process));
    CHECK(process != 0);
    CHECK(process != r.proc());
    CHECK(r.read_str(r.get32(process + LN_NAME)) == "DevLink");
    CHECK_EQ(r.get32(process + pr_TaskNum), 0u);
    const u32 cli = r.get32(process + pr_CLI) << 2;
    CHECK(cli != 0);
    CHECK_EQ(r.get32(cli + cli_Interactive), DOSFALSE);
    CHECK_EQ(r.get32(cli + cli_Background), DOSFALSE);

    g_exec.set_this_task(process);
    const u32 cos = r.get32(process + pr_COS);
    r.str(kData, "link");
    CHECK_EQ(r.call(dos_lvo::Write, cos, kData, 4), 4u);
    CHECK(link.written == "link");
    CHECK(g_console.empty());
    // The process's input is empty.
    const u32 cis = r.get32(process + pr_CIS);
    CHECK_EQ(r.call(dos_lvo::Read, cis, kData + 0x100, 8), 1u);
    CHECK_EQ(r.call(dos_lvo::Read, cis, kData + 0x100, 8), 0u);
    g_exec.set_this_task(r.proc());

    // The next shell still gets CLI number 2.
    u32 shell = 0;
    u32 shell_cli = 0;
    CHECK(g_dos.create_shell_process(1, shell, shell_cli));
    CHECK_EQ(shell_cli, 2u);
}

void run_command_in_runs_commands_in_the_process() {
    Rig r;
    TestConsole one;
    g_dos.set_console(1, test_console_write, test_console_read, nullptr, &one);
    g_dos.set_fail_level(25);

    u32 process = 0;
    u32 cli_number = 0;
    CHECK(g_dos.create_shell_process(1, process, cli_number));
    g_exec.set_this_task(process);

    u32 result = 0;
    CHECK(g_dos.run_command_in(process, "C:Hello", "", result, kBlocks));
    CHECK_EQ(result, 3u);
    CHECK(one.written == "hi\n");
    CHECK(g_console.empty());
    CHECK_EQ(g_dos.last_return_code(process), 3u);
    CHECK_EQ(g_dos.last_return_code(), 0u);
    CHECK_EQ(g_dos.fail_level(process), 10u);
    CHECK_EQ(g_dos.fail_level(), 25u);

    // The command's cleanup leaves the process's own console handles open.
    r.str(kData + 0x300, "after");
    CHECK_EQ(r.call(dos_lvo::Write, r.get32(process + pr_COS), kData + 0x300, 5), 5u);
    CHECK(one.written == "hi\nafter");

    r.call(dos_lvo::SetIoErr, ERROR_OBJECT_NOT_FOUND);
    CHECK_EQ(g_dos.last_error(process), ERROR_OBJECT_NOT_FOUND);
    CHECK_EQ(g_dos.last_error(), 0u);

    CHECK(!g_dos.run_command_in(r.proc() + 4, "C:Hello", "", result, kBlocks));
    g_exec.set_this_task(r.proc());
}

void run_command_keeps_the_callers_stack() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/RunStack", run_stack_command()});
    Rig r(files);
    u32 result = 1;
    CHECK(g_dos.run_command("C:RunStack", "", result, kBlocks));
    CHECK_EQ(result, 0u);
    const u32 frame = r.get32(kOut + 8);
    for (u32 i = 0; i < 16; ++i) {
        CHECK_EQ(r.get32(frame + i * 4), 0xC0DE0000u | i);
    }
    CHECK_EQ(r.get32(kOut + 4), 3u);  // C:Hello's return code
    CHECK(g_console == "hi\n");
}

void nested_runs_stop_at_the_limit() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Nest", nest_command()});
    Rig r(files);
    u32 result = 0;
    CHECK(g_dos.run_command("C:Nest", "", result, kBlocks));
    CHECK_EQ(result, 0xFFFFFFFFu);
    CHECK_EQ(g_dos.last_error(), ERROR_NO_FREE_STORE);
    CHECK(logged_containing("nested too deep"));
}

// CreateProc, CreateNewProc and an asynchronous System with no output of
// their own share the starter's output and leave it open when they end.
void processes_leave_the_parents_output_open() {
    Rig r;
    use_noop_task_host();
    const u32 original = r.call(dos_lvo::Output);
    r.str(kData + 0x800, "*");
    const u32 shared = r.call(dos_lvo::Open, kData + 0x800, MODE_OLDFILE);
    CHECK(shared != 0);
    CHECK_EQ(r.call(dos_lvo::SelectOutput, shared), original);

    auto end_process = [&](u32 process) {
        CHECK(process != 0);
        r.cpu().a[1] = process;
        CHECK_EQ(r.exec(exec_lvo::RemTask), ExitReason::Halt);
    };
    auto write_still_open = [&](const char* s) {
        r.str(kData + 0x900, s);
        const u32 n = static_cast<u32>(std::strlen(s));
        CHECK_EQ(r.call(dos_lvo::Write, shared, kData + 0x900, n), n);
    };

    const u32 seglist = load_echo_seg(r);
    r.str(kData + 0x400, "createproc");
    const u32 port = r.call(dos_lvo::CreateProc, kData + 0x400, 0, seglist, 4096);
    CHECK(port != 0);
    end_process(port - pr_MsgPort);
    write_still_open("one");

    const u32 child = create_cli(r, seglist, "newproc", "", 0);
    CHECK(child != 0);
    CHECK_EQ(r.get32(child + pr_COS), shared);
    end_process(child);
    write_still_open("two");

    const u32 tags = kData + 0x400;
    r.put32(tags, SYS_Asynch);
    r.put32(tags + 4, DOSTRUE);
    r.put32(tags + 8, TAG_DONE);
    r.put32(tags + 12, 0);
    r.str(kData, "C:Hello");
    CHECK_EQ(r.call(dos_lvo::SystemTagList, kData, tags), 0u);
    const u32 async = r.call(dos_lvo::FindCliProc, 2);
    CHECK(async != 0);
    CHECK_EQ(r.get32(async + pr_COS), shared);
    end_process(async);
    write_still_open("three");

    CHECK(g_console == "onetwothree");
    CHECK_EQ(r.call(dos_lvo::SelectOutput, original), shared);
    r.call(dos_lvo::Close, shared);
    r.call(dos_lvo::UnLoadSeg, seglist);
}

// A command started with Run keeps its code while it is the owner in
// cli_Module. One that cleared cli_Module has handed the code to a process
// it started, which still runs it: the command's end leaves it loaded.
void a_run_command_that_hands_over_its_code_leaves_it_loaded() {
    Rig r;
    use_noop_task_host();
    const u32 tags = kData + 0x400;
    r.put32(tags, SYS_Asynch);
    r.put32(tags + 4, DOSTRUE);
    r.put32(tags + 8, TAG_DONE);
    r.put32(tags + 12, 0);

    auto run_and_end = [&](bool hand_over) {
        const u32 before = g_exec.free_bytes();
        r.str(kData, "C:Hello");
        CHECK_EQ(r.call(dos_lvo::SystemTagList, kData, tags), 0u);
        const u32 async = r.call(dos_lvo::FindCliProc, 2);
        CHECK(async != 0);
        const u32 cli = r.get32(async + pr_CLI) << 2;
        CHECK(r.get32(cli + cli_Module) != 0);
        if (hand_over) {
            r.put32(cli + cli_Module, 0);
        }
        r.cpu().a[1] = async;
        CHECK_EQ(r.exec(exec_lvo::RemTask), ExitReason::Halt);
        return before;
    };
    const u32 before_kept = run_and_end(false);
    CHECK_EQ(g_exec.free_bytes(), before_kept);
    const u32 before_handed = run_and_end(true);
    CHECK(g_exec.free_bytes() < before_handed);
}

void a_passed_handle_belongs_to_the_child() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/SpawnOwn", spawn_with_own_handle_command()});
    Rig r(files);
    use_noop_task_host();
    u32 result = 1;
    CHECK(g_dos.run_command("C:SpawnOwn", "", result, kBlocks));
    CHECK_EQ(result, 0u);
    const u32 handle = r.get32(kOut);
    const u32 child = r.get32(kOut + 8);
    CHECK(handle != 0);
    CHECK(child != 0);
    CHECK_EQ(r.get32(child + pr_COS), handle);

    // The command's cleanup left the handle to the child.
    r.str(kData + 0x100, "live");
    CHECK_EQ(r.call(dos_lvo::Write, handle, kData + 0x100, 4), 4u);

    // The child closes it when it ends.
    r.cpu().a[1] = child;
    CHECK_EQ(r.exec(exec_lvo::RemTask), ExitReason::Halt);
    CHECK_EQ(as_signed(r.call(dos_lvo::Write, handle, kData + 0x100, 4)), -1);
}

// A process made on a ROM resident's seglist outlives the task that
// started it, while one on a loaded seglist ends with it.
void a_process_on_rom_resident_code_outlives_its_starter() {
    Rig r;
    use_noop_task_host();
    const u32 tag = kData + 0x802;
    for (u32 i = 0; i < RT_SIZE; ++i) {
        r.put8(tag + i, 0);
    }
    r.put16(tag + RT_MATCHWORD, RTC_MATCHWORD);
    r.put32(tag + RT_MATCHTAG, tag);
    r.put32(tag + RT_ENDSKIP, tag + 40);
    r.put32(tag + RT_NAME, r.str(kData + 0x880, "rom.task"));
    r.put32(tag + 26, 0);
    r.put16(tag + 30, 0x7000);  // MOVEQ #0,D0
    r.put16(tag + 32, 0x4E75);  // RTS
    CHECK(g_exec.add_rom_resident(tag));

    r.str(kData + 0x400, "romproc");
    const u32 rom_port = r.call(dos_lvo::CreateProc, kData + 0x400, 0, (tag + 26) >> 2, 4096);
    CHECK(rom_port != 0);
    const u32 rom_proc = rom_port - pr_MsgPort;

    const u32 seglist = load_echo_seg(r);
    r.str(kData + 0x420, "loaded");
    const u32 port = r.call(dos_lvo::CreateProc, kData + 0x420, 0, seglist, 4096);
    CHECK(port != 0);
    const u32 proc = port - pr_MsgPort;

    g_exec.end_tasks_of(r.proc());
    CHECK(r.get8(rom_proc + TC_STATE) != TS_REMOVED);
    CHECK_EQ(r.get8(proc + TC_STATE), TS_REMOVED);

    r.cpu().a[1] = rom_proc;
    CHECK_EQ(r.exec(exec_lvo::RemTask), ExitReason::Halt);
    r.call(dos_lvo::UnLoadSeg, seglist);
}

// A child outlives a command that took its code over from the shell, and
// is ended with one that did not.
void a_detaching_command_leaves_its_child_running() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Detach", spawn_child_command(true)});
    files.push_back({"C/Spawn", spawn_child_command(false)});
    Rig r(files);
    use_noop_task_host();
    u32 result = 1;

    g_lines.clear();
    CHECK(g_dos.run_command("C:Detach", "", result, kBlocks));
    CHECK_EQ(result, 0u);
    const u32 kept = r.get32(kOut);
    CHECK(kept != 0);
    CHECK(!logged_containing("exec: ended task"));
    CHECK(r.get8(kept + TC_STATE) != TS_REMOVED);

    g_lines.clear();
    CHECK(g_dos.run_command("C:Spawn", "", result, kBlocks));
    CHECK_EQ(result, 0u);
    const u32 ended = r.get32(kOut);
    CHECK(ended != 0);
    CHECK(logged_containing("exec: ended task"));
    CHECK(r.get8(kept + TC_STATE) != TS_REMOVED);

    r.cpu().a[1] = kept;
    r.exec(exec_lvo::RemTask);
}

void stale_handle_bptrs_are_rejected() {
    Rig r;
    r.str(kData, "C:Echo");
    const u32 first = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK(first != 0);
    CHECK_EQ(r.call(dos_lvo::Close, first), DOSTRUE);
    const u32 second = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK(second != 0);
    CHECK_EQ(handle_at(second), handle_at(first));
    CHECK(second != first);

    g_lines.clear();
    CHECK_EQ(r.call(dos_lvo::Close, first), DOSFALSE);
    CHECK(logged_containing("dos: Close of a bad file handle"));
    CHECK_EQ(as_signed(r.call(dos_lvo::Read, first, kData + 0x100, 1)), -1);
    CHECK_EQ(r.io_err(), ERROR_INVALID_LOCK);
    CHECK_EQ(r.call(dos_lvo::Read, second, kData + 0x100, 1), 1u);
    r.call(dos_lvo::Close, second);
}

// A shell's console pair closes only when the last process using it ends.
void a_shell_console_pair_serves_its_children() {
    Rig r;
    use_noop_task_host();
    TestConsole one;
    g_dos.set_console(1, test_console_write, test_console_read, nullptr, &one);
    u32 shell = 0;
    u32 shell_cli = 0;
    CHECK(g_dos.create_shell_process(1, shell, shell_cli));
    CHECK(g_exec.spawn_native(shell, idle_task, nullptr, 0, false) != 0);
    const u32 cos = r.get32(shell + pr_COS);

    g_exec.set_this_task(shell);
    const u32 child_cli = g_dos.start_background("C:Hello", "");
    CHECK(child_cli != 0);
    const u32 child = r.call(dos_lvo::FindCliProc, child_cli);
    CHECK(child != 0);
    CHECK_EQ(r.get32(child + pr_COS), cos);

    // The shell ends while the child still writes to its output.
    g_exec.set_this_task(r.proc());
    g_exec.end_tasks_of(r.proc());
    CHECK(logged_containing("ended task HombreShell"));
    r.str(kData, "live");
    CHECK_EQ(r.call(dos_lvo::Write, cos, kData, 4), 4u);
    CHECK(one.written == "live");

    // The child's end closes the pair.
    r.cpu().a[1] = child;
    CHECK_EQ(r.exec(exec_lvo::RemTask), ExitReason::Halt);
    CHECK_EQ(as_signed(r.call(dos_lvo::Write, cos, kData, 4)), -1);
}

// A command run in a shell ends the shell's non-detached child tasks and
// resets its Forbid count.
void run_command_in_ends_the_shells_children() {
    Rig r;
    TestConsole one;
    g_dos.set_console(1, test_console_write, test_console_read, nullptr, &one);
    u32 shell = 0;
    u32 shell_cli = 0;
    CHECK(g_dos.create_shell_process(1, shell, shell_cli));
    g_exec.set_this_task(shell);

    const u32 child = kData + 0x1000;
    for (u32 i = 0; i < TC_SIZE; ++i) {
        r.put8(child + i, 0);
    }
    r.put8(child + LN_TYPE, NT_TASK);
    r.put8(child + LN_PRI, 0xFF);
    r.put32(child + TC_SPLOWER, kData + 0x2000);
    r.put32(child + TC_SPUPPER, kData + 0x3000);
    r.put32(child + TC_SPREG, kData + 0x3000);
    r.cpu().a[1] = child;
    r.cpu().a[2] = 0x400;
    r.cpu().a[3] = 0;
    CHECK_EQ(r.exec(exec_lvo::AddTask), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], child);

    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    CHECK_EQ(r.get8(g_exec.exec_base() + TDNestCnt), 0x01u);

    u32 result = 0;
    CHECK(g_dos.run_command_in(shell, "C:Hello", "", result, kBlocks));
    CHECK_EQ(result, 3u);
    CHECK_EQ(r.get8(child + TC_STATE), TS_REMOVED);
    CHECK_EQ(r.get8(g_exec.exec_base() + TDNestCnt), 0xFFu);
    CHECK_EQ(r.get8(shell + TC_TDNESTCNT), 0xFFu);
    g_exec.set_this_task(r.proc());
}

void system_uses_the_shell_process_directory() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"S/CmdS", hello_command()});
    Rig r(files);
    TestConsole one;
    g_dos.set_console(1, test_console_write, test_console_read, nullptr, &one);
    u32 shell = 0;
    u32 shell_cli = 0;
    CHECK(g_dos.create_shell_process(1, shell, shell_cli));
    u32 err = 0;
    CHECK(g_dos.change_dir("S", err, shell));
    g_exec.set_this_task(shell);
    CHECK_EQ(r.call(dos_lvo::SystemTagList, r.str(kData, "CmdS"), 0), 3u);
    CHECK(one.written == "hi\n");
    CHECK(g_console.empty());
    g_exec.set_this_task(r.proc());
}

// The Shell icon's System/CLI starts its shell with System("NewShell ..."):
// NewShell is no file in C:, the new shell opens through the shell's hook.
bool note_new_shell(void* ctx, const char* args) {
    static_cast<std::vector<std::string>*>(ctx)->push_back(args);
    return true;
}

void system_opens_a_new_shell() {
    Rig r;
    const u32 line = r.str(kData, "NewShell \"CON:0/50//130/AmigaShell/CLOSE\" \"S:Shell-Startup\"");
    CHECK_EQ(r.call(dos_lvo::SystemTagList, line, 0), 10u);
    std::vector<std::string> opened;
    g_dos.set_new_shell(note_new_shell, &opened);
    CHECK_EQ(r.call(dos_lvo::SystemTagList, line, 0), 0u);
    CHECK_EQ(r.call(dos_lvo::Execute, r.str(kData, "newshell"), 0, 0), DOSTRUE);
    CHECK(opened == (std::vector<std::string>{
                        "\"CON:0/50//130/AmigaShell/CLOSE\" \"S:Shell-Startup\"", ""}));
    g_dos.set_new_shell(nullptr, nullptr);
}

void system_redirects_output_to_a_file() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"S/CmdS", hello_command()});
    Rig r(files);
    TestConsole one;
    g_dos.set_console(1, test_console_write, test_console_read, nullptr, &one);
    u32 shell = 0;
    u32 shell_cli = 0;
    CHECK(g_dos.create_shell_process(1, shell, shell_cli));
    u32 err = 0;
    CHECK(g_dos.change_dir("S", err, shell));
    g_exec.set_this_task(shell);
    CHECK_EQ(r.call(dos_lvo::SystemTagList, r.str(kData, "CmdS >RAM:out"), 0), 3u);
    CHECK(one.written.empty());
    g_exec.set_this_task(r.proc());
    CHECK(read_whole(r, "RAM:out") == "hi\n");
}

// System gives a program the return code of the shell that was to run the
// command, which says what went wrong where the command would have written.
void system_tells_of_commands_that_fail() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"S/CmdS", hello_command()});
    files.push_back({"S/Text", {'a', '\n'}});
    Rig r(files);
    TestConsole one;
    g_dos.set_console(1, test_console_write, test_console_read, nullptr, &one);
    u32 shell = 0;
    u32 shell_cli = 0;
    CHECK(g_dos.create_shell_process(1, shell, shell_cli));
    u32 err = 0;
    CHECK(g_dos.change_dir("S", err, shell));
    g_exec.set_this_task(shell);
    CHECK_EQ(r.call(dos_lvo::SystemTagList, r.str(kData, "nosuch a b"), 0), 10u);
    CHECK_EQ(g_dos.last_error(shell), ERROR_OBJECT_NOT_FOUND);
    CHECK(one.written == "nosuch: Unknown command\nnosuch failed returncode 10\n");
    one.written.clear();
    CHECK_EQ(r.call(dos_lvo::SystemTagList, r.str(kData, "Text"), 0), 10u);
    CHECK(one.written == "Text: file is not executable\nText failed returncode 10\n");
    // A code under the level of a new CLI is no failure.
    one.written.clear();
    CHECK_EQ(r.call(dos_lvo::SystemTagList, r.str(kData, "CmdS"), 0), 3u);
    CHECK(one.written == "hi\n");
    g_exec.set_this_task(r.proc());
}

// Resident keeps a command by its name, found before the path is searched,
// until it is removed; a file that is not there cannot be made resident.
void resident_commands_are_found_by_name() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"Tools/Prog", hello_command()});
    Rig r(files);
    CHECK_EQ(r.call(dos_lvo::SystemTagList, r.str(kData, "Prog"), 0), 10u);
    CHECK_EQ(r.call(dos_lvo::SystemTagList, r.str(kData, "Resident Tools/Prog PURE"), 0), 0u);
    CHECK_EQ(r.call(dos_lvo::SystemTagList, r.str(kData, "prog"), 0), 3u);
    CHECK_EQ(r.call(dos_lvo::SystemTagList, r.str(kData, "Resident Other Tools/Prog"), 0), 0u);
    CHECK_EQ(r.call(dos_lvo::SystemTagList, r.str(kData, "Other"), 0), 3u);
    CHECK_EQ(r.call(dos_lvo::SystemTagList, r.str(kData, "Resident >NIL: REMOVE Prog"), 0), 0u);
    CHECK_EQ(r.call(dos_lvo::SystemTagList, r.str(kData, "Prog"), 0), 10u);
    CHECK_EQ(r.call(dos_lvo::SystemTagList, r.str(kData, "Other"), 0), 3u);
    CHECK_EQ(r.call(dos_lvo::SystemTagList, r.str(kData, "Resident Foo:C/Bar PURE"), 0), 20u);
    CHECK_EQ(r.call(dos_lvo::SystemTagList, r.str(kData, "Resident REMOVE Nosuch"), 0), 20u);
}

void append_resident_line(void* ctx, const char* line) {
    *static_cast<std::string*>(ctx) += line;
}

void resident_list_and_system_resident() {
    Rig r;
    std::string list;
    g_dos.list_residents(append_resident_line, &list);
    CHECK(list.starts_with("NAME                       USECOUNT\n"));
    CHECK(list.find("Avail                      INTERNAL\n") != std::string::npos);
    CHECK(list.find("CD                         INTERNAL\n") != std::string::npos);
    CHECK_EQ(g_dos.resident_command("RunMe C:Hello"), 0u);
    CHECK(g_dos.has_resident("RunMe"));
    CHECK(!g_dos.has_resident("Avail"));
    list.clear();
    g_dos.list_residents(append_resident_line, &list);
    const usize runme = list.find("RunMe                      0\n");
    const usize ask = list.find("Ask                        INTERNAL\n");
    CHECK(runme != std::string::npos);
    CHECK(ask != std::string::npos);
    CHECK(runme < ask);
    g_console.clear();
    CHECK_EQ(r.call(dos_lvo::SystemTagList, r.str(kData, "Resident"), 0), 0u);
    CHECK(g_console == list);
    g_console.clear();
    CHECK_EQ(r.call(dos_lvo::SystemTagList, r.str(kData, "Resident >RAM:list"), 0), 0u);
    CHECK(g_console.empty());
    CHECK(read_whole(r, "RAM:list").starts_with("NAME                       USECOUNT\n"));
}

u32 g_deepest_preempted = 0;

// The deepest run the preempt hook is called in, in place of exec's own, while
// one call is made.
template <typename Call>
u32 deepest_preempted(Call call) {
    g_deepest_preempted = 0;
    g_jit.set_preempt_hook(
        [](void*) {
            g_deepest_preempted = std::max(g_deepest_preempted, g_jit.run_depth());
        },
        nullptr);
    call();
    return g_deepest_preempted;
}

// Runs C:Hello through System and returns 3 as it does.
std::vector<u8> chain_command() {
    Asm a;
    a.open_dos().address(1, "hello").moveq(0, 2).dos(dos_lvo::SystemTagList);
    a.rts().string("hello", "C:Hello");
    return hunk_file(a.build());
}

// A command System, Execute or RunCommand runs is preempted as the program
// that calls them is, however many such calls lie around it.
void commands_run_by_calls_are_preempted() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"C/Chain", chain_command()});
    Rig r(files);
    const u32 hello = r.str(kData, "C:Hello");
    CHECK_EQ(deepest_preempted([&] { CHECK_EQ(r.call(dos_lvo::SystemTagList, hello, 0), 3u); }),
             2u);
    CHECK_EQ(deepest_preempted([&] {
                 CHECK_EQ(r.call(dos_lvo::Execute, hello, 0, 0), DOSTRUE);
             }),
             2u);
    const u32 seglist = r.call(dos_lvo::LoadSeg, hello);
    CHECK(seglist != 0);
    const u32 args = r.str(kData + 0x100, "");
    CHECK_EQ(deepest_preempted([&] {
                 CHECK_EQ(r.call(dos_lvo::RunCommand, seglist, 4096, args, 0), 3u);
             }),
             2u);
    const u32 chain = r.str(kData + 0x200, "C:Chain");
    CHECK_EQ(deepest_preempted([&] { CHECK_EQ(r.call(dos_lvo::SystemTagList, chain, 0), 3u); }),
             3u);
}

// Under Forbid, and for a task that is no Process of its own and so runs its
// command on the boot Process's state, the command's run keeps the lock.
void commands_that_need_the_others_kept_out_are_not_preempted() {
    Rig r;
    const u32 hello = r.str(kData, "C:Hello");
    const auto run = [&] { CHECK_EQ(r.call(dos_lvo::SystemTagList, hello, 0), 3u); };
    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    CHECK_EQ(deepest_preempted(run), 1u);
    CHECK_EQ(r.exec(exec_lvo::Permit), ExitReason::Halt);
    CHECK_EQ(deepest_preempted(run), 2u);
    constexpr u32 kTask = kData + 0x400;
    for (u32 i = 0; i < TC_SIZE; ++i) {
        r.put8(kTask + i, 0);
    }
    g_exec.set_this_task(kTask);
    CHECK_EQ(deepest_preempted(run), 1u);
    g_exec.set_this_task(r.proc());
}

void console_star_follows_the_process_console() {
    Rig r;
    use_noop_task_host();
    TestConsole one;
    g_dos.set_console(1, test_console_write, test_console_read, nullptr, &one);
    u32 shell = 0;
    u32 shell_cli = 0;
    CHECK(g_dos.create_shell_process(1, shell, shell_cli));
    g_exec.set_this_task(shell);
    const u32 seglist = load_echo_seg(r);
    const u32 child = create_cli(r, seglist, "child", "", 0);
    CHECK(child != 0);

    g_exec.set_this_task(child);
    r.str(kData, "*");
    const u32 out = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK(out != 0);
    r.str(kData + 0x100, "kid");
    CHECK_EQ(r.call(dos_lvo::Write, out, kData + 0x100, 3), 3u);
    CHECK(one.written == "kid");
    CHECK(g_console.empty());
    g_exec.set_this_task(r.proc());
}

void file_helpers_follow_the_volume_rules() {
    Rig r;
    u8 buf[64] = {};
    u32 got = 99;
    u32 error = 99;

    // examine: what a name is.
    const Dos::Target file = g_dos.examine("Devs/Sub/Deep");
    CHECK(file.kind == Dos::TargetKind::File);
    CHECK_EQ(file.size, 4u);
    CHECK(g_dos.examine("Devs/Sub").kind == Dos::TargetKind::Dir);
    CHECK(g_dos.examine("HombreTest:").kind == Dos::TargetKind::VolumeRoot);
    CHECK(g_dos.examine(":").kind == Dos::TargetKind::VolumeRoot);
    CHECK(g_dos.examine("RAM:").kind == Dos::TargetKind::VolumeRoot);
    CHECK(g_dos.examine("Devs/Nope").kind == Dos::TargetKind::Missing);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_NOT_FOUND);
    CHECK(g_dos.examine("Nowhere:x").kind == Dos::TargetKind::Missing);
    CHECK_EQ(r.io_err(), ERROR_DEVICE_NOT_MOUNTED);
    CHECK(g_dos.examine(nullptr).kind == Dos::TargetKind::Missing);

    // read_file: the whole file or nothing.
    CHECK(g_dos.read_file("Devs/Sub/Deep", buf, sizeof buf, got, error));
    CHECK_EQ(got, 4u);
    CHECK_EQ(error, 0u);
    CHECK(std::string(buf, buf + 4) == "deep");
    CHECK(g_dos.read_file("C/Empty", buf, sizeof buf, got, error));
    CHECK_EQ(got, 0u);
    CHECK(!g_dos.read_file("Devs/Sub/Deep", buf, 3, got, error));
    CHECK_EQ(got, 0u);
    CHECK_EQ(error, ERROR_OBJECT_TOO_LARGE);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_TOO_LARGE);
    CHECK(!g_dos.read_file("Devs/Sub", buf, sizeof buf, got, error));
    CHECK_EQ(error, ERROR_OBJECT_WRONG_TYPE);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_WRONG_TYPE);
    CHECK(!g_dos.read_file("Devs/Nope", buf, sizeof buf, got, error));
    CHECK_EQ(error, ERROR_OBJECT_NOT_FOUND);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_NOT_FOUND);

    // write_file: RAM: only, into a directory that is there.
    const u8 first[] = {'o', 'n', 'e', ' ', 'l', 'o', 'n', 'g'};
    const u8 second[] = {'t', 'w', 'o'};
    CHECK(g_dos.write_file("RAM:Note", first, sizeof first, error));
    CHECK_EQ(error, 0u);
    CHECK_EQ(g_dos.examine("RAM:Note").size, 8u);
    CHECK(g_dos.write_file("RAM:Note", second, sizeof second, error));
    CHECK(g_dos.read_file("RAM:Note", buf, sizeof buf, got, error));
    CHECK_EQ(got, 3u);
    CHECK(std::string(buf, buf + 3) == "two");
    CHECK(!g_dos.write_file("S/New", second, sizeof second, error));
    CHECK_EQ(error, ERROR_DISK_WRITE_PROTECTED);
    CHECK_EQ(r.io_err(), ERROR_DISK_WRITE_PROTECTED);
    CHECK(!g_dos.write_file("RAM:NoDir/New", second, sizeof second, error));
    CHECK_EQ(error, ERROR_DIR_NOT_FOUND);
    CHECK_EQ(r.io_err(), ERROR_DIR_NOT_FOUND);
    CHECK(!g_dos.write_file("RAM:Note/New", second, sizeof second, error));
    CHECK_EQ(error, ERROR_DIR_NOT_FOUND);
    CHECK(!g_dos.write_file("RAM:", second, sizeof second, error));
    CHECK_EQ(error, ERROR_OBJECT_WRONG_TYPE);
    CHECK(!g_dos.write_file("Nowhere:x", second, sizeof second, error));
    CHECK_EQ(error, ERROR_DEVICE_NOT_MOUNTED);

    // A file open elsewhere is neither replaced nor deleted.
    r.str(kData, "RAM:Note");
    const u32 fh = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK(fh != 0);
    CHECK(!g_dos.write_file("RAM:Note", first, sizeof first, error));
    CHECK_EQ(error, ERROR_OBJECT_IN_USE);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_IN_USE);
    CHECK(!g_dos.delete_file("RAM:Note", error));
    CHECK_EQ(error, ERROR_OBJECT_IN_USE);
    CHECK_EQ(r.call(dos_lvo::Close, fh), DOSTRUE);
    CHECK_EQ(g_dos.examine("RAM:Note").size, 3u);

    // The protection bits count as they do for Open and DeleteFile.
    CHECK_EQ(r.call(dos_lvo::SetProtection, kData, 0x4), DOSTRUE);
    CHECK(!g_dos.write_file("RAM:Note", first, sizeof first, error));
    CHECK_EQ(error, ERROR_WRITE_PROTECTED);
    CHECK_EQ(r.io_err(), ERROR_WRITE_PROTECTED);
    CHECK_EQ(g_dos.examine("RAM:Note").size, 3u);
    CHECK_EQ(r.call(dos_lvo::SetProtection, kData, 0x8), DOSTRUE);
    CHECK(!g_dos.read_file("RAM:Note", buf, sizeof buf, got, error));
    CHECK_EQ(error, ERROR_READ_PROTECTED);
    CHECK_EQ(r.io_err(), ERROR_READ_PROTECTED);
    CHECK_EQ(r.call(dos_lvo::SetProtection, kData, 0x1), DOSTRUE);
    CHECK(!g_dos.delete_file("RAM:Note", error));
    CHECK_EQ(error, ERROR_DELETE_PROTECTED);
    CHECK_EQ(r.io_err(), ERROR_DELETE_PROTECTED);
    CHECK_EQ(r.call(dos_lvo::SetProtection, kData, 0), DOSTRUE);

    // delete_file: files on RAM: only.
    CHECK(!g_dos.delete_file("S/Startup-Sequence", error));
    CHECK_EQ(error, ERROR_DISK_WRITE_PROTECTED);
    CHECK(!g_dos.delete_file("RAM:Nope", error));
    CHECK_EQ(error, ERROR_OBJECT_NOT_FOUND);
    CHECK_EQ(r.io_err(), ERROR_OBJECT_NOT_FOUND);
    CHECK(!g_dos.delete_file("RAM:", error));
    CHECK_EQ(error, ERROR_OBJECT_WRONG_TYPE);
    r.str(kData + 0x40, "RAM:Dir");
    const u32 dir_lock = r.call(dos_lvo::CreateDir, kData + 0x40);
    CHECK(dir_lock != 0);
    r.call(dos_lvo::UnLock, dir_lock);
    CHECK(!g_dos.delete_file("RAM:Dir", error));
    CHECK_EQ(error, ERROR_OBJECT_WRONG_TYPE);
    CHECK(g_dos.examine("RAM:Dir").kind == Dos::TargetKind::Dir);
    CHECK(g_dos.delete_file("RAM:Note", error));
    CHECK_EQ(error, 0u);
    CHECK(g_dos.examine("RAM:Note").kind == Dos::TargetKind::Missing);
}

void clear_bytes(Rig& r, u32 at, u32 count) {
    for (u32 i = 0; i < count; ++i) {
        r.put8(at + i, 0);
    }
}

// A file written and closed through the LVOs, which is what tells a
// notification request that its path changed.
void write_and_close(Rig& r, const char* name) {
    const u32 path = kData + 0x480;
    const u32 buf = kData + 0x500;
    r.str(path, name);
    const u32 fh = r.call(dos_lvo::Open, path, MODE_NEWFILE);
    CHECK(fh != 0);
    r.str(buf, "x");
    CHECK_EQ(r.call(dos_lvo::Write, fh, buf, 1), 1u);
    CHECK_EQ(r.call(dos_lvo::Close, fh), DOSTRUE);
}

void start_notify_signals_the_watching_task() {
    Rig r;
    const u32 req = kData + 0x300;
    clear_bytes(r, req, NotifyRequest_SIZEOF);
    r.str(kData + 0x400, "RAM:watched");
    r.put32(req + nr_Name, kData + 0x400);
    r.put32(req + nr_Task, r.proc());
    r.put8(req + nr_SignalNum, 10);
    r.put32(req + nr_Flags, NRF_SEND_SIGNAL);
    CHECK_EQ(r.call(dos_lvo::StartNotify, req), DOSTRUE);
    CHECK(r.get32(req + nr_FullName) != 0);

    r.put32(r.proc() + TC_SIGRECVD, 0);
    write_and_close(r, "RAM:watched");
    CHECK_EQ(r.get32(r.proc() + TC_SIGRECVD), 1u << 10);
    r.call(dos_lvo::EndNotify, req);
}

// A NotifyRequest dos still watches for, and the port it sends to, stay
// when the system monitor ends the program they belong to: the next change
// of the file writes into memory that is still the request's.
void notify_request_of_an_ended_program_is_kept() {
    Rig r;
    r.put32(0x17F8, 0x808);
    r.put32(0x17FC, 0);
    CHECK(g_exec.begin_program(r.proc(), 0x17FC >> 2, true) != 0);
    CHECK_EQ(r.exec(exec_lvo::CreateMsgPort), ExitReason::Halt);
    const u32 port = r.cpu().d[0];
    CHECK(port != 0);
    r.cpu().d[0] = NotifyRequest_SIZEOF;
    r.cpu().d[1] = MEMF_CLEAR;
    CHECK_EQ(r.exec(exec_lvo::AllocMem), ExitReason::Halt);
    const u32 req = r.cpu().d[0];
    CHECK(req != 0);
    r.str(kData + 0x400, "RAM:watched");
    r.put32(req + nr_Name, kData + 0x400);
    r.put32(req + nr_Port, port);
    r.put32(req + nr_Flags, NRF_SEND_MESSAGE);
    CHECK_EQ(r.call(dos_lvo::StartNotify, req), DOSTRUE);

    // The monitor ends the program, which spins.
    r.put16(0x1000, 0x60FE);
    g_jit.flush();
    g_exec.request_rescue(Rescue::End, static_cast<u32>(g_exec.scheduler().current()),
                          r.proc());
    r.m.cpu.pc = 0x1000;
    r.m.cpu.a[7] = kStack;
    CHECK_EQ(g_jit.run(100), ExitReason::Stopped);
    g_exec.end_program(r.proc());
    CHECK(logged("exec: freed 0 blocks, 0 bytes, of an ended program; kept 2"));

    // Another program writes the watched file: the message reaches the
    // kept port.
    const u32 path = kData + 0x480;
    const u32 buf = kData + 0x500;
    r.str(path, "RAM:watched");
    r.m.cpu.d[1] = path;
    r.m.cpu.d[2] = MODE_NEWFILE;
    CHECK_EQ(r.dos(dos_lvo::Open), ExitReason::Halt);
    const u32 fh = r.m.cpu.d[0];
    CHECK(fh != 0);
    r.str(buf, "x");
    r.m.cpu.d[1] = fh;
    r.m.cpu.d[2] = buf;
    r.m.cpu.d[3] = 1;
    CHECK_EQ(r.dos(dos_lvo::Write), ExitReason::Halt);
    r.m.cpu.d[1] = fh;
    CHECK_EQ(r.dos(dos_lvo::Close), ExitReason::Halt);
    CHECK_EQ(r.get32(req + nr_MsgCount), 1u);
    CHECK(!logged("exec: memory list is corrupt"));
}

void start_notify_messages_a_port() {
    Rig r;
    CHECK_EQ(r.exec(exec_lvo::CreateMsgPort), ExitReason::Halt);
    const u32 port = r.cpu().d[0];
    CHECK(port != 0);
    const u32 req = kData + 0x300;
    clear_bytes(r, req, NotifyRequest_SIZEOF);
    r.str(kData + 0x400, "RAM:messages");
    r.put32(req + nr_Name, kData + 0x400);
    r.put32(req + nr_Port, port);
    r.put32(req + nr_Flags, NRF_SEND_MESSAGE);
    CHECK_EQ(r.call(dos_lvo::StartNotify, req), DOSTRUE);
    write_and_close(r, "RAM:messages");
    CHECK_EQ(r.get32(req + nr_MsgCount), 1u);

    r.cpu().a[0] = port;
    CHECK_EQ(r.exec(exec_lvo::GetMsg), ExitReason::Halt);
    const u32 msg = r.cpu().d[0];
    CHECK(msg != 0);
    CHECK_EQ(r.get8(msg + LN_TYPE), NT_MESSAGE);
    CHECK_EQ(r.get16(msg + mn_Length), NotifyMessage_SIZEOF);
    CHECK_EQ(r.get32(msg + nm_Class), NOTIFY_CLASS);
    CHECK_EQ(r.get16(msg + nm_Code), NOTIFY_CODE);
    CHECK_EQ(r.get32(msg + nm_NReq), req);

    r.cpu().a[1] = msg;
    CHECK_EQ(r.exec(exec_lvo::ReplyMsg), ExitReason::Halt);
    CHECK_EQ(r.get32(req + nr_MsgCount), 0u);
    r.call(dos_lvo::EndNotify, req);
}

void notify_wait_reply_sends_one_message() {
    Rig r;
    CHECK_EQ(r.exec(exec_lvo::CreateMsgPort), ExitReason::Halt);
    const u32 port = r.cpu().d[0];
    CHECK(port != 0);
    const u32 req = kData + 0x300;
    clear_bytes(r, req, NotifyRequest_SIZEOF);
    r.str(kData + 0x400, "RAM:waited");
    r.put32(req + nr_Name, kData + 0x400);
    r.put32(req + nr_Port, port);
    r.put32(req + nr_Flags, NRF_SEND_MESSAGE | NRF_WAIT_REPLY);
    CHECK_EQ(r.call(dos_lvo::StartNotify, req), DOSTRUE);
    write_and_close(r, "RAM:waited");
    write_and_close(r, "RAM:waited");
    CHECK_EQ(r.get32(req + nr_MsgCount), 1u);

    r.cpu().a[0] = port;
    CHECK_EQ(r.exec(exec_lvo::GetMsg), ExitReason::Halt);
    const u32 msg = r.cpu().d[0];
    CHECK(msg != 0);
    r.cpu().a[0] = port;
    CHECK_EQ(r.exec(exec_lvo::GetMsg), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);

    r.cpu().a[1] = msg;
    CHECK_EQ(r.exec(exec_lvo::ReplyMsg), ExitReason::Halt);
    CHECK_EQ(r.get32(req + nr_MsgCount), 0u);
    r.call(dos_lvo::EndNotify, req);
}

void notify_on_a_directory_hears_new_files() {
    Rig r;
    const u32 req = kData + 0x300;
    clear_bytes(r, req, NotifyRequest_SIZEOF);
    r.str(kData + 0x400, "RAM:");
    r.put32(req + nr_Name, kData + 0x400);
    r.put32(req + nr_Task, r.proc());
    r.put8(req + nr_SignalNum, 11);
    r.put32(req + nr_Flags, NRF_SEND_SIGNAL);
    CHECK_EQ(r.call(dos_lvo::StartNotify, req), DOSTRUE);

    r.put32(r.proc() + TC_SIGRECVD, 0);
    write_and_close(r, "RAM:inside");
    CHECK_EQ(r.get32(r.proc() + TC_SIGRECVD), 1u << 11);
    r.call(dos_lvo::EndNotify, req);
}

void end_notify_stops_notifications() {
    Rig r;
    const u32 req = kData + 0x300;
    clear_bytes(r, req, NotifyRequest_SIZEOF);
    r.str(kData + 0x400, "RAM:gone");
    r.put32(req + nr_Name, kData + 0x400);
    r.put32(req + nr_Task, r.proc());
    r.put8(req + nr_SignalNum, 12);
    r.put32(req + nr_Flags, NRF_SEND_SIGNAL);
    CHECK_EQ(r.call(dos_lvo::StartNotify, req), DOSTRUE);
    r.call(dos_lvo::EndNotify, req);

    r.put32(r.proc() + TC_SIGRECVD, 0);
    write_and_close(r, "RAM:gone");
    CHECK_EQ(r.get32(r.proc() + TC_SIGRECVD), 0u);
}

void notify_initial_sends_at_start() {
    Rig r;
    const u32 req = kData + 0x300;
    clear_bytes(r, req, NotifyRequest_SIZEOF);
    r.str(kData + 0x400, "RAM:initial");
    r.put32(req + nr_Name, kData + 0x400);
    r.put32(req + nr_Task, r.proc());
    r.put8(req + nr_SignalNum, 13);
    r.put32(req + nr_Flags, NRF_SEND_SIGNAL | NRF_NOTIFY_INITIAL);
    r.put32(r.proc() + TC_SIGRECVD, 0);
    CHECK_EQ(r.call(dos_lvo::StartNotify, req), DOSTRUE);
    CHECK_EQ(r.get32(r.proc() + TC_SIGRECVD), 1u << 13);
    r.call(dos_lvo::EndNotify, req);
}

void notify_delete_file_of_the_watched_file() {
    Rig r;
    write_and_close(r, "RAM:doomed");
    const u32 req = kData + 0x300;
    clear_bytes(r, req, NotifyRequest_SIZEOF);
    r.str(kData + 0x400, "RAM:doomed");
    r.put32(req + nr_Name, kData + 0x400);
    r.put32(req + nr_Task, r.proc());
    r.put8(req + nr_SignalNum, 14);
    r.put32(req + nr_Flags, NRF_SEND_SIGNAL);
    CHECK_EQ(r.call(dos_lvo::StartNotify, req), DOSTRUE);

    r.put32(r.proc() + TC_SIGRECVD, 0);
    const u32 path = kData + 0x480;
    r.str(path, "RAM:doomed");
    CHECK_EQ(r.call(dos_lvo::DeleteFile, path), DOSTRUE);
    CHECK_EQ(r.get32(r.proc() + TC_SIGRECVD), 1u << 14);
    r.call(dos_lvo::EndNotify, req);
}

void paths_belong_to_each_process() {
    Rig r;
    u32 err = 0;
    CHECK(g_dos.path_add("S:", err));
    u32 shell = 0;
    u32 shell_cli = 0;
    CHECK(g_dos.create_shell_process(1, shell, shell_cli));

    // The shell copies the boot shell's path and adds to its own.
    g_exec.set_this_task(shell);
    CHECK_EQ(g_dos.path_count(), 1u);
    char name[128];
    CHECK(g_dos.path_name(0, name, sizeof name));
    CHECK(std::string(name) == "HombreTest:S");
    CHECK(g_dos.path_add("Devs", err));
    CHECK_EQ(g_dos.path_count(), 2u);
    const u32 shell_cli_at = r.get32(shell + pr_CLI) << 2;
    const u32 shell_nodes = r.get32(shell_cli_at + cli_CommandDir);
    const u32 shell_node1 = r.get32(shell_nodes << 2) << 2;
    CHECK(shell_node1 != 0);
    CHECK_EQ(r.get32(shell_node1), 0u);

    g_exec.set_this_task(r.proc());
    CHECK_EQ(g_dos.path_count(), 1u);
    CHECK(g_dos.path_name(0, name, sizeof name));
    CHECK(std::string(name) == "HombreTest:S");
    const u32 boot_nodes = r.get32(r.call(dos_lvo::Cli) + cli_CommandDir);
    CHECK(boot_nodes != 0);
    CHECK(shell_nodes != 0);
    CHECK(boot_nodes != shell_nodes);

    // Resetting one shell leaves the other's path alone.
    g_exec.set_this_task(shell);
    g_dos.path_reset();
    CHECK_EQ(g_dos.path_count(), 0u);
    CHECK_EQ(r.get32(shell_cli_at + cli_CommandDir), 0u);
    g_exec.set_this_task(r.proc());
    CHECK_EQ(g_dos.path_count(), 1u);
    CHECK(g_dos.path_name(0, name, sizeof name));
    CHECK(std::string(name) == "HombreTest:S");
    CHECK_EQ(r.get32(r.call(dos_lvo::Cli) + cli_CommandDir), boot_nodes);
    g_dos.path_reset();
}

// --- file handles and built-in files --------------------------------------

void handle_calls_read_seek_and_size_a_disk_file() {
    Rig r;
    r.str(kData, "Devs/Sub/Deep");
    const u32 fh = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK(fh != 0);
    u32 size = 0;
    u32 error = 99;
    CHECK(g_dos.handle_size(fh, size, error));
    CHECK_EQ(size, 4u);
    CHECK_EQ(error, 0u);

    u8 buffer[8]{};
    u32 got = 0;
    CHECK(g_dos.read_handle(fh, buffer, 2, got, error));
    CHECK_EQ(got, 2u);
    CHECK(std::string(buffer, buffer + 2) == "de");
    u32 old = 0;
    CHECK(g_dos.seek_handle(fh, 0, OFFSET_BEGINNING, old, error));
    CHECK_EQ(old, 2u);
    CHECK(g_dos.read_handle(fh, buffer, sizeof buffer, got, error));
    CHECK_EQ(got, 4u);
    CHECK(std::string(buffer, buffer + 4) == "deep");
    CHECK(g_dos.read_handle(fh, buffer, sizeof buffer, got, error));
    CHECK_EQ(got, 0u);

    CHECK(g_dos.seek_handle(fh, -2, OFFSET_END, old, error));
    CHECK_EQ(old, 4u);
    CHECK(g_dos.seek_handle(fh, 0, OFFSET_END, old, error));
    CHECK_EQ(old, 2u);
    CHECK(!g_dos.seek_handle(fh, 1, OFFSET_END, old, error));
    CHECK_EQ(error, ERROR_SEEK_ERROR);
    CHECK_EQ(r.io_err(), ERROR_SEEK_ERROR);
    CHECK_EQ(old, 0u);

    CHECK(!g_dos.read_handle(1, buffer, 1, got, error));
    CHECK_EQ(error, ERROR_INVALID_LOCK);
    CHECK_EQ(got, 0u);
    CHECK(!g_dos.seek_handle(1, 0, OFFSET_BEGINNING, old, error));
    CHECK_EQ(error, ERROR_INVALID_LOCK);
    CHECK(!g_dos.handle_size(1, size, error));
    CHECK_EQ(error, ERROR_INVALID_LOCK);
    CHECK_EQ(size, 0u);

    CHECK_EQ(r.call(dos_lvo::Close, fh), DOSTRUE);
    CHECK(!g_dos.handle_size(fh, size, error));
    CHECK_EQ(error, ERROR_INVALID_LOCK);
}

// A file's bytes, read through the LVOs.
std::vector<u8> read_bytes(Rig& r, const std::string& name) {
    r.str(kData + 0x600, name);
    const u32 fh = r.call(dos_lvo::Open, kData + 0x600, MODE_OLDFILE);
    CHECK(fh != 0);
    const u32 n = r.call(dos_lvo::Read, fh, kArray, 512);
    CHECK(n <= 512u);
    r.call(dos_lvo::Close, fh);
    return r.bytes(kArray, n);
}

std::vector<std::string> ex_all_names(Rig& r, const std::string& dir_name, u32 buffer_bytes) {
    r.str(kData, dir_name);
    const u32 lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(lock != 0);
    const u32 eac = r.call(dos_lvo::AllocDosObject, DOS_EXALLCONTROL, 0);
    CHECK(eac != 0);
    const u32 buffer = kData + 0x200;
    std::vector<std::string> names;
    u32 more = DOSTRUE;
    for (u32 round = 0; round < 20 && more == DOSTRUE; ++round) {
        more = r.call(dos_lvo::ExAll, lock, buffer, buffer_bytes, ED_NAME, eac);
        const u32 count = r.get32(eac + eac_Entries);
        u32 got = 0;
        for (u32 cur = buffer; cur != 0 && got < count; cur = r.get32(cur + ed_Next)) {
            names.push_back(r.read_str(r.get32(cur + ed_Name)));
            ++got;
        }
        CHECK_EQ(got, count);
    }
    CHECK_EQ(more, DOSFALSE);
    r.call(dos_lvo::ExAllEnd, lock, buffer, buffer_bytes, ED_NAME, eac);
    r.call(dos_lvo::FreeDosObject, DOS_EXALLCONTROL, eac);
    r.call(dos_lvo::UnLock, lock);
    return names;
}

void rom_overlay_files_appear_in_devs_datatypes() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"Devs/DataTypes/Disk", text("on disk")});
    Rig r(files);
    CHECK(datatype_descriptors::register_on(g_dos));

    const std::vector<std::string> expected = {"Disk", "ILBM24", "JPEG", "PNG"};
    constexpr u32 kOverlayKey = 0xFFF00000;

    // MatchFirst walks the directory, its built-in files last.
    const u32 pat = kData;
    const u32 anchor = kData + 0x200;
    clear_anchor(r, anchor, 64);
    r.str(pat, "DEVS:DataTypes/#?");
    CHECK_EQ(r.call(dos_lvo::MatchFirst, pat, anchor), 0u);
    std::vector<std::string> names;
    std::vector<std::string> paths;
    std::vector<u32> keys;
    for (;;) {
        const Fib f = read_fib(r, anchor + ap_Info);
        names.push_back(f.name);
        paths.push_back(r.read_str(anchor + ap_Buf));
        keys.push_back(f.key);
        const u32 rc = r.call(dos_lvo::MatchNext, anchor);
        if (rc != 0) {
            CHECK_EQ(rc, ERROR_NO_MORE_ENTRIES);
            break;
        }
    }
    r.call(dos_lvo::MatchEnd, anchor);
    std::sort(names.begin(), names.end());
    std::sort(paths.begin(), paths.end());
    CHECK(names == expected);
    CHECK(paths == (std::vector<std::string>{"DEVS:DataTypes/Disk",
                                             "DEVS:DataTypes/ILBM24",
                                             "DEVS:DataTypes/JPEG",
                                             "DEVS:DataTypes/PNG"}));
    std::vector<u32> distinct = keys;
    std::sort(distinct.begin(), distinct.end());
    CHECK(std::unique(distinct.begin(), distinct.end()) == distinct.end());
    CHECK_EQ(std::count_if(keys.begin(), keys.end(),
                           [](u32 key) { return key >= kOverlayKey; }),
             3);

    // ExNext and ExAll cross from the disk's entry to the built-in ones.
    const u32 fib = kData + 0x400;
    r.str(kData, "DEVS:DataTypes");
    const u32 dir = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(dir != 0);
    CHECK_EQ(r.call(dos_lvo::Examine, dir, fib), DOSTRUE);
    names.clear();
    keys.clear();
    while (r.call(dos_lvo::ExNext, dir, fib) == DOSTRUE) {
        const Fib f = read_fib(r, fib);
        names.push_back(f.name);
        keys.push_back(f.key);
    }
    CHECK_EQ(r.io_err(), ERROR_NO_MORE_ENTRIES);
    r.call(dos_lvo::UnLock, dir);
    std::sort(names.begin(), names.end());
    CHECK(names == expected);
    distinct = keys;
    std::sort(distinct.begin(), distinct.end());
    CHECK(std::unique(distinct.begin(), distinct.end()) == distinct.end());
    CHECK_EQ(std::count_if(keys.begin(), keys.end(),
                           [](u32 key) { return key >= kOverlayKey; }),
             3);
    names = ex_all_names(r, "DEVS:DataTypes", 16);
    std::sort(names.begin(), names.end());
    CHECK(names == expected);

    const u8* jpeg_bytes = datatype_descriptors::kFiles[1].data;
    const u32 jpeg_size = datatype_descriptors::kFiles[1].size;
    const std::vector<u8> jpeg(jpeg_bytes, jpeg_bytes + jpeg_size);
    CHECK(read_bytes(r, "DEVS:DataTypes/JPEG") == jpeg);

    // Open, Read and Seek see the descriptor's own bytes.
    r.str(kData, "DEVS:DataTypes/JPEG");
    const u32 fh = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK(fh != 0);
    u32 size = 0;
    u32 error = 99;
    CHECK(g_dos.handle_size(fh, size, error));
    CHECK_EQ(size, jpeg_size);
    u8 tail[2]{};
    u32 got = 0;
    u32 old = 0;
    CHECK(g_dos.seek_handle(fh, -2, OFFSET_END, old, error));
    CHECK_EQ(old, 0u);
    CHECK(g_dos.read_handle(fh, tail, sizeof tail, got, error));
    CHECK_EQ(got, 2u);
    CHECK_EQ(tail[0], 0x00u);
    CHECK_EQ(tail[1], 0xFFu);
    CHECK_EQ(r.call(dos_lvo::Close, fh), DOSTRUE);

    // Examine, NameFromLock, ParentDir and NameFromFH know the file.
    const u32 file = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(file != 0);
    CHECK_EQ(r.call(dos_lvo::Examine, file, fib), DOSTRUE);
    CHECK_EQ(read_fib(r, fib).size, jpeg_size);
    CHECK_EQ(read_fib(r, fib).type, -3);
    CHECK_EQ(r.call(dos_lvo::NameFromLock, file, kArray, 128), DOSTRUE);
    CHECK(r.read_str(kArray) == "HombreTest:Devs/DataTypes/JPEG");
    const u32 parent = r.call(dos_lvo::ParentDir, file);
    CHECK(parent != 0);
    CHECK_EQ(r.call(dos_lvo::NameFromLock, parent, kArray, 128), DOSTRUE);
    CHECK(r.read_str(kArray) == "HombreTest:Devs/DataTypes");
    r.call(dos_lvo::UnLock, parent);
    r.call(dos_lvo::UnLock, file);
    const u32 named = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK(named != 0);
    CHECK_EQ(r.call(dos_lvo::NameFromFH, named, kArray, 128), DOSTRUE);
    CHECK(r.read_str(kArray) == "HombreTest:Devs/DataTypes/JPEG");
    r.call(dos_lvo::Close, named);
}

void rom_overlay_hides_under_disk_files_and_refuses_changes() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"Devs/DataTypes/PNG", text("disk png")});
    Rig r(files);

    // RAM:DataTypes/PNG comes before the built-in files do, so it hides
    // the built-in PNG.
    u32 err = 0;
    const u8 ram_shadow[] = {'r', 'a', 'm', ' ', 'p', 'n', 'g'};
    CHECK(g_dos.make_dir("RAM:DataTypes", err));
    CHECK(g_dos.write_file("RAM:DataTypes/PNG", ram_shadow, sizeof ram_shadow, err));
    CHECK(datatype_descriptors::register_on(g_dos));

    // On the boot disk the image file hides the built-in one.
    CHECK(read_bytes(r, "DEVS:DataTypes/PNG") == text("disk png"));
    std::vector<std::string> names = ex_all_names(r, "DEVS:DataTypes", 128);
    std::sort(names.begin(), names.end());
    CHECK(names == (std::vector<std::string>{"ILBM24", "JPEG", "PNG"}));

    // A reassigned DEVS: moves the built-in files to RAM:, where the RAM
    // shadow hides PNG.
    r.str(kData, "DEVS");
    r.str(kData + 0x40, "RAM:");
    CHECK_EQ(r.call(dos_lvo::AssignLate, kData, kData + 0x40), DOSTRUE);
    std::vector<u8> shadow(ram_shadow, ram_shadow + sizeof ram_shadow);
    CHECK(read_bytes(r, "DEVS:DataTypes/PNG") == shadow);

    // The disk file stays writable while it hides a built-in one.
    const u8 newer[] = {'n', 'e', 'w'};
    CHECK(g_dos.write_file("DEVS:DataTypes/PNG", newer, sizeof newer, err));
    shadow.assign(newer, newer + sizeof newer);
    CHECK(read_bytes(r, "DEVS:DataTypes/PNG") == shadow);

    // The built-in file takes no change.
    r.str(kData, "DEVS:DataTypes/JPEG");
    CHECK_EQ(r.call(dos_lvo::Open, kData, MODE_READWRITE), 0u);
    CHECK_EQ(r.io_err(), ERROR_WRITE_PROTECTED);
    const u32 fh = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
    CHECK(fh != 0);
    r.str(kData + 0x100, "x");
    CHECK_EQ(as_signed(r.call(dos_lvo::Write, fh, kData + 0x100, 1)), -1);
    CHECK_EQ(r.io_err(), ERROR_WRITE_PROTECTED);
    CHECK_EQ(as_signed(r.call(dos_lvo::SetFileSize, fh, 0, OFFSET_BEGINNING)), -1);
    CHECK_EQ(r.io_err(), ERROR_WRITE_PROTECTED);
    r.call(dos_lvo::Close, fh);

    CHECK_EQ(r.call(dos_lvo::DeleteFile, kData), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_WRITE_PROTECTED);
    CHECK_EQ(r.call(dos_lvo::SetProtection, kData, 0), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_WRITE_PROTECTED);
    r.str(kData + 0x100, "note");
    CHECK_EQ(r.call(dos_lvo::SetComment, kData, kData + 0x100), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_WRITE_PROTECTED);
    const u32 stamp = kData + 0x180;
    for (u32 i = 0; i < ds_SIZEOF; ++i) {
        r.put8(stamp + i, 0);
    }
    CHECK_EQ(r.call(dos_lvo::SetFileDate, kData, stamp), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_WRITE_PROTECTED);
    r.str(kData + 0x200, "DEVS:DataTypes/Other");
    CHECK_EQ(r.call(dos_lvo::Rename, kData, kData + 0x200), DOSFALSE);
    CHECK_EQ(r.io_err(), ERROR_WRITE_PROTECTED);

    const u8* jpeg_bytes = datatype_descriptors::kFiles[1].data;
    const std::vector<u8> jpeg(jpeg_bytes,
                               jpeg_bytes + datatype_descriptors::kFiles[1].size);
    CHECK(read_bytes(r, "DEVS:DataTypes/JPEG") == jpeg);
    names = ex_all_names(r, "DEVS:DataTypes", 128);
    std::sort(names.begin(), names.end());
    CHECK(names == (std::vector<std::string>{"ILBM24", "JPEG", "PNG"}));
}

void rom_overlay_follows_a_reassigned_devs() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"Devs/DataTypes/Disk", text("on disk")});
    Rig r(files);
    CHECK(datatype_descriptors::register_on(g_dos));
    CHECK(g_dos.examine("DEVS:DataTypes/JPEG").kind == Dos::TargetKind::File);
    CHECK(g_dos.examine("DEVS:DataTypes/Disk").kind == Dos::TargetKind::File);

    // DEVS: now names RAM:, where DataTypes is not there.
    r.str(kData, "DEVS");
    r.str(kData + 0x40, "RAM:");
    CHECK_EQ(r.call(dos_lvo::AssignLate, kData, kData + 0x40), DOSTRUE);
    CHECK(g_dos.examine("DEVS:DataTypes/JPEG").kind == Dos::TargetKind::Missing);
    CHECK(g_dos.examine("DEVS:DataTypes/Disk").kind == Dos::TargetKind::Missing);

    // The directory makes the built-in files appear there, and the disk's
    // files stay behind.
    u32 err = 0;
    CHECK(g_dos.make_dir("RAM:DataTypes", err));
    const Dos::Target jpeg = g_dos.examine("DEVS:DataTypes/JPEG");
    CHECK(jpeg.kind == Dos::TargetKind::File);
    CHECK_EQ(jpeg.size, datatype_descriptors::kFiles[1].size);
    CHECK(g_dos.examine("DEVS:DataTypes/Disk").kind == Dos::TargetKind::Missing);
}

void a_file_made_under_a_built_in_name_hides_it() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"Devs/DataTypes/Disk", text("on disk")});
    Rig r(files);
    CHECK(datatype_descriptors::register_on(g_dos));
    r.str(kData, "DEVS");
    r.str(kData + 0x40, "RAM:");
    CHECK_EQ(r.call(dos_lvo::AssignLate, kData, kData + 0x40), DOSTRUE);
    u32 err = 0;
    CHECK(g_dos.make_dir("RAM:DataTypes", err));

    // The built-in file can be neither written nor deleted.
    const u32 fib = kData + 0x400;
    r.str(kData, "DEVS:DataTypes/JPEG");
    const u32 lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
    CHECK(lock != 0);
    CHECK_EQ(r.call(dos_lvo::Examine, lock, fib), DOSTRUE);
    CHECK_EQ(r.get32(fib + fib_Protection), 0x5u);  // FIBF_WRITE and FIBF_DELETE
    r.call(dos_lvo::UnLock, lock);

    // A new file by its name is a file of the directory, which hides it.
    const u32 fh = r.call(dos_lvo::Open, kData, MODE_NEWFILE);
    CHECK(fh != 0);
    r.str(kData + 0x100, "new");
    CHECK_EQ(r.call(dos_lvo::Write, fh, kData + 0x100, 3), 3u);
    CHECK_EQ(r.call(dos_lvo::Close, fh), DOSTRUE);
    CHECK(read_bytes(r, "DEVS:DataTypes/JPEG") == text("new"));
    CHECK(read_bytes(r, "RAM:DataTypes/JPEG") == text("new"));

    // So is one renamed onto a built-in name, and one written there.
    CHECK(g_dos.write_file("RAM:DataTypes/Other", text("other").data(), 5, err));
    r.str(kData, "RAM:DataTypes/Other");
    r.str(kData + 0x40, "DEVS:DataTypes/PNG");
    CHECK_EQ(r.call(dos_lvo::Rename, kData, kData + 0x40), DOSTRUE);
    CHECK(read_bytes(r, "DEVS:DataTypes/PNG") == text("other"));
    CHECK(g_dos.delete_file("RAM:DataTypes/PNG", err));
    CHECK(g_dos.write_file("DEVS:DataTypes/PNG", text("written").data(), 7, err));
    CHECK(read_bytes(r, "RAM:DataTypes/PNG") == text("written"));

    // Deleting the disk file brings the built-in one back.
    CHECK(g_dos.delete_file("RAM:DataTypes/JPEG", err));
    const u8* jpeg_bytes = datatype_descriptors::kFiles[1].data;
    const std::vector<u8> jpeg(jpeg_bytes, jpeg_bytes + datatype_descriptors::kFiles[1].size);
    CHECK(read_bytes(r, "DEVS:DataTypes/JPEG") == jpeg);
}

void a_disk_file_made_under_a_built_in_name_hides_it() {
    DiskPartition part;
    Rig r(with_partitions(nullptr, {&part}));
    CHECK(r.booted);
    u32 err = 0;
    CHECK(g_dos.make_dir("Work:Devs", err));
    CHECK(g_dos.make_dir("Work:Devs/DataTypes", err));
    r.str(kData, "DEVS");
    r.str(kData + 0x40, "Work:Devs");
    CHECK_EQ(r.call(dos_lvo::AssignLate, kData, kData + 0x40), DOSTRUE);
    CHECK(datatype_descriptors::register_on(g_dos));

    r.str(kData, "DEVS:DataTypes/JPEG");
    const u32 fh = r.call(dos_lvo::Open, kData, MODE_NEWFILE);
    CHECK(fh != 0);
    r.str(kData + 0x100, "new");
    CHECK_EQ(r.call(dos_lvo::Write, fh, kData + 0x100, 3), 3u);
    CHECK_EQ(r.call(dos_lvo::Close, fh), DOSTRUE);
    CHECK(read_bytes(r, "Work:Devs/DataTypes/JPEG") == text("new"));

    CHECK(g_dos.write_file("Work:Devs/DataTypes/Other", text("other").data(), 5, err));
    CHECK(g_dos.rename_path("Work:Devs/DataTypes/Other", "DEVS:DataTypes/PNG", err));
    CHECK(read_bytes(r, "DEVS:DataTypes/PNG") == text("other"));
    CHECK(g_dos.delete_file("DEVS:DataTypes/PNG", err));
    CHECK(g_dos.write_file("DEVS:DataTypes/PNG", text("written").data(), 7, err));
    CHECK(read_bytes(r, "Work:Devs/DataTypes/PNG") == text("written"));
    CHECK(g_dos.delete_file("DEVS:DataTypes/PNG", err));
    const u8* png_bytes = datatype_descriptors::kFiles[0].data;
    const std::vector<u8> png(png_bytes, png_bytes + datatype_descriptors::kFiles[0].size);
    CHECK(read_bytes(r, "DEVS:DataTypes/PNG") == png);
    // The built-in file itself stays.
    CHECK(!g_dos.delete_file("DEVS:DataTypes/PNG", err));
    CHECK_EQ(err, ERROR_WRITE_PROTECTED);
}

void looking_up_the_built_in_files_binds_no_late_assign() {
    std::vector<AdfFile> files = standard_files();
    files.push_back({"Devs/DataTypes/Disk", text("on disk")});
    Rig r(files);
    CHECK(datatype_descriptors::register_on(g_dos));
    r.str(kData, "DEVS");
    r.str(kData + 0x40, "SYS:Devs");
    CHECK_EQ(r.call(dos_lvo::AssignLate, kData, kData + 0x40), DOSTRUE);

    // A lookup elsewhere, and one of the built-in files, leave it late.
    r.str(kData + 0x80, "SYS:S/Startup-Sequence");
    const u32 lock = r.call(dos_lvo::Lock, kData + 0x80, SHARED_LOCK);
    CHECK(lock != 0);
    r.call(dos_lvo::UnLock, lock);
    CHECK(g_dos.examine("SYS:Devs/DataTypes/PNG").kind == Dos::TargetKind::File);
    u32 dl = r.call(dos_lvo::LockDosList, LDF_ASSIGNS | LDF_READ);
    u32 node = r.call(dos_lvo::FindDosEntry, dl, kData, LDF_ASSIGNS);
    CHECK(node != 0);
    CHECK_EQ(r.get32(node + dol_Type), DLT_LATE);
    r.call(dos_lvo::UnLockDosList, LDF_ASSIGNS | LDF_READ);

    // Its own use binds it, and the built-in files stay.
    CHECK(g_dos.examine("DEVS:DataTypes/PNG").kind == Dos::TargetKind::File);
    dl = r.call(dos_lvo::LockDosList, LDF_ASSIGNS | LDF_READ);
    node = r.call(dos_lvo::FindDosEntry, dl, kData, LDF_ASSIGNS);
    CHECK_EQ(r.get32(node + dol_Type), DLT_DIRECTORY);
    r.call(dos_lvo::UnLockDosList, LDF_ASSIGNS | LDF_READ);

    // A path assign to a name from the current directory shows no
    // built-in files, whichever process asks; the disk's are there.
    r.str(kData, "DEVS");
    r.str(kData + 0x40, "Devs");
    CHECK_EQ(r.call(dos_lvo::AssignPath, kData, kData + 0x40), DOSTRUE);
    CHECK(g_dos.examine("DEVS:DataTypes/Disk").kind == Dos::TargetKind::File);
    CHECK(g_dos.examine("DEVS:DataTypes/PNG").kind == Dos::TargetKind::Missing);
}

void rom_overlay_costs_other_files_no_disk_reads() {
    DiskPartition part;
    Rig r(with_partitions(nullptr, {&part}));
    CHECK(r.booted);
    u32 err = 0;
    CHECK(g_dos.make_dir("Work:Devs", err));
    CHECK(g_dos.make_dir("Work:Devs/DataTypes", err));
    CHECK(g_dos.make_dir("Work:C", err));
    const u8 tool[] = {'t', 'o', 'o', 'l'};
    CHECK(g_dos.write_file("Work:C/Tool", tool, sizeof tool, err));
    r.str(kData, "DEVS");
    r.str(kData + 0x40, "Work:Devs");
    CHECK_EQ(r.call(dos_lvo::AssignLate, kData, kData + 0x40), DOSTRUE);

    // The blocks eight Locks and Opens of a file elsewhere read.
    const auto reads_for_other_file = [&] {
        const u32 before = part.reads;
        r.str(kData, "Work:C/Tool");
        for (u32 i = 0; i < 8; ++i) {
            const u32 lock = r.call(dos_lvo::Lock, kData, SHARED_LOCK);
            CHECK(lock != 0);
            r.call(dos_lvo::UnLock, lock);
            const u32 fh = r.call(dos_lvo::Open, kData, MODE_OLDFILE);
            CHECK(fh != 0);
            r.call(dos_lvo::Close, fh);
        }
        return part.reads - before;
    };
    const u32 without = reads_for_other_file();
    CHECK(datatype_descriptors::register_on(g_dos));
    // The first use of DEVS: binds it, which looks the built-in files up
    // once more; from then on they cost nothing.
    CHECK(g_dos.examine("DEVS:DataTypes/PNG").kind == Dos::TargetKind::File);
    reads_for_other_file();
    CHECK_EQ(reads_for_other_file(), without);

    // A directory deleted or made on the disk still takes the built-in
    // files away or brings them back.
    CHECK(g_dos.delete_object("Work:Devs/DataTypes", err));
    CHECK(g_dos.examine("DEVS:DataTypes/PNG").kind == Dos::TargetKind::Missing);
    CHECK_EQ(reads_for_other_file(), without);
    CHECK(g_dos.make_dir("Work:Devs/DataTypes", err));
    CHECK(g_dos.examine("DEVS:DataTypes/PNG").kind == Dos::TargetKind::File);
    CHECK(g_dos.rename_path("Work:Devs/DataTypes", "Work:Devs/Other", err));
    CHECK(g_dos.examine("DEVS:DataTypes/PNG").kind == Dos::TargetKind::Missing);
    CHECK(g_dos.examine("DEVS:Other/PNG").kind == Dos::TargetKind::Missing);
}

u16 descriptor_u16(const std::vector<u8>& data, u32 at) {
    return static_cast<u16>((data[at] << 8) | data[at + 1]);
}

u32 descriptor_u32(const std::vector<u8>& data, u32 at) {
    return (static_cast<u32>(data[at]) << 24) | (static_cast<u32>(data[at + 1]) << 16) |
           (static_cast<u32>(data[at + 2]) << 8) | data[at + 3];
}

std::string descriptor_string(const std::vector<u8>& data, u32 at) {
    std::string out;
    while (data[at] != 0) {
        out += static_cast<char>(data[at++]);
    }
    return out;
}

struct ParsedDescriptor {
    std::string name;
    std::string base;
    std::string pattern;
    u32 group = 0;
    u32 id = 0;
    u16 mask_len = 0;
    u16 flags = 0;
    u16 priority = 0;
    std::vector<u16> mask;
};

// Reads the NAME and DTHD chunks of a FORM DTYP file, taking the
// DataTypeHeader's pointers as offsets from the DTHD chunk data.
ParsedDescriptor parse_descriptor(const u8* bytes, u32 size) {
    const std::vector<u8> data(bytes, bytes + size);
    CHECK_EQ(descriptor_u32(data, 0), 0x464F524Du);  // 'FORM'
    CHECK_EQ(descriptor_u32(data, 4), size - 8);
    CHECK_EQ(descriptor_u32(data, 8), 0x44545950u);  // 'DTYP'

    ParsedDescriptor out;
    std::string file_name;
    bool saw_name = false;
    bool saw_dthd = false;
    u32 at = 12;
    while (at + 8 <= data.size()) {
        const u32 id = descriptor_u32(data, at);
        const u32 chunk_bytes = descriptor_u32(data, at + 4);
        CHECK(at + 8 + chunk_bytes <= data.size());
        if (id == 0x4E414D45u) {  // 'NAME'
            file_name = descriptor_string(data, at + 8);
            saw_name = true;
        } else if (id == 0x44544844u) {  // 'DTHD'
            const u32 header = at + 8;
            out.name = descriptor_string(data, header + descriptor_u32(data, header));
            out.base = descriptor_string(data, header + descriptor_u32(data, header + 4));
            out.pattern = descriptor_string(data, header + descriptor_u32(data, header + 8));
            out.group = descriptor_u32(data, header + 16);
            out.id = descriptor_u32(data, header + 20);
            out.mask_len = descriptor_u16(data, header + 24);
            CHECK_EQ(descriptor_u16(data, header + 26), 0u);
            out.flags = descriptor_u16(data, header + 28);
            out.priority = descriptor_u16(data, header + 30);
            const u32 mask_at = header + descriptor_u32(data, header + 12);
            for (u32 i = 0; i < out.mask_len; ++i) {
                out.mask.push_back(descriptor_u16(data, mask_at + i * 2));
            }
            saw_dthd = true;
        }
        at += 8 + chunk_bytes;
        if ((chunk_bytes & 1u) != 0) {
            ++at;
        }
    }
    CHECK_EQ(at, data.size());
    CHECK(saw_name);
    CHECK(saw_dthd);
    CHECK(file_name == out.name);
    return out;
}

void datatype_descriptor_chunks_are_well_formed() {
    CHECK_EQ(datatype_descriptors::kCount, 3u);
    CHECK(std::string(datatype_descriptors::kFiles[0].name) == "PNG");
    CHECK(std::string(datatype_descriptors::kFiles[1].name) == "JPEG");
    CHECK(std::string(datatype_descriptors::kFiles[2].name) == "ILBM24");

    const ParsedDescriptor png =
        parse_descriptor(datatype_descriptors::kFiles[0].data,
                         datatype_descriptors::kFiles[0].size);
    CHECK(png.name == "PNG");
    CHECK(png.base == "png");
    CHECK(png.pattern == "#?");
    CHECK_EQ(png.group, 0x70696374u);
    CHECK_EQ(png.id, 0x706E6720u);
    CHECK_EQ(png.flags, 0x0010u);
    CHECK_EQ(png.priority, 0u);
    CHECK(png.mask == (std::vector<u16>{0x0089, 0x0050, 0x004E, 0x0047,
                                        0x000D, 0x000A, 0x001A, 0x000A}));

    const ParsedDescriptor jpeg =
        parse_descriptor(datatype_descriptors::kFiles[1].data,
                         datatype_descriptors::kFiles[1].size);
    CHECK(jpeg.name == "JFIF");
    CHECK(jpeg.base == "jpeg");
    CHECK(jpeg.pattern == "#?");
    CHECK_EQ(jpeg.group, 0x70696374u);
    CHECK_EQ(jpeg.id, 0x6A666966u);
    CHECK_EQ(jpeg.flags, 0x0010u);
    CHECK_EQ(jpeg.priority, 0u);
    CHECK(jpeg.mask == (std::vector<u16>{0x00FF, 0x00D8, 0x00FF}));

    const ParsedDescriptor ilbm24 =
        parse_descriptor(datatype_descriptors::kFiles[2].data,
                         datatype_descriptors::kFiles[2].size);
    CHECK(ilbm24.name == "ILBM24");
    CHECK(ilbm24.base == "ilbm24");
    CHECK(ilbm24.pattern == "#?");
    CHECK_EQ(ilbm24.group, 0x70696374u);
    CHECK_EQ(ilbm24.id, 0x696C626Du);
    CHECK_EQ(ilbm24.flags, 0x0012u);
    CHECK_EQ(ilbm24.priority, 1u);
    CHECK_EQ(ilbm24.mask_len, 29u);
    CHECK(ilbm24.mask == (std::vector<u16>{
                             0x0046, 0x004F, 0x0052, 0x004D, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF,
                             0x0049, 0x004C, 0x0042, 0x004D, 0x0042, 0x004D, 0x0048, 0x0044,
                             0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF,
                             0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0x0018}));
}

}

int main() {
    a_second_drive_is_its_own_volume();
    add_buffers_counts_per_drive();
    a_disk_can_be_swapped_in_a_drive();
    an_assign_is_good_again_when_its_disk_is_back();
    a_disk_without_a_file_system_is_not_a_dos_disk();
    a_start_with_a_disk_without_a_file_system();
    a_made_dos_entry_joins_the_list_and_leaves_it();
    a_drive_without_a_disk_says_so();
    the_first_disk_wins_a_shared_name();
    a_hard_disk_partition_is_a_volume();
    a_partition_answers_to_any_device_name();
    a_hard_disk_slot_needs_a_device_name();
    the_boot_volume_follows_the_boot_priority();
    without_a_boot_disk_the_shell_starts_in_ram();
    the_default_assigns_follow_the_boot_volume();
    the_dos_list_has_the_hard_disk_partitions();
    a_floppy_drive_tells_its_geometry();
    redirected_output_reaches_a_partition();
    a_new_file_on_a_partition_is_written_and_flushed();
    a_file_is_overwritten_extended_and_resized_in_place();
    a_write_past_the_end_of_a_shortened_file_fills_the_gap_with_zeros();
    seek_and_set_file_size_clear_io_err();
    records_of_a_file_are_locked();
    lists_of_records_are_locked_together();
    relabel_renames_a_volume_on_a_partition();
    inhibit_holds_a_disk_out_of_use_and_reads_it_again();
    inhibit_reads_a_formatted_floppy_in();
    format_makes_a_volume_on_a_partition();
    a_blank_disk_tells_whether_it_can_be_written();
    the_boot_list_has_every_device();
    format_writes_an_empty_volume_on_a_floppy();
    writes_reach_a_writable_floppy();
    a_saved_image_file_is_out_of_use();
    directories_are_made_renamed_and_deleted_on_a_partition();
    protection_comment_and_date_are_kept_in_the_header();
    a_full_partition_says_so_and_info_follows_the_blocks();
    a_disk_that_cannot_be_written_refuses_every_change();
    the_public_calls_write_and_delete_files_on_a_partition();
    the_public_calls_change_paths_on_ram_and_partitions();
    file_info_reports_what_examine_fills();
    a_replacement_that_does_not_fit_keeps_the_old_bytes();
    a_file_that_does_not_fit_is_not_left_behind();
    set_var_saves_to_envarc_on_a_writable_boot_partition();
    layout_matches_the_ndk();
    dos_library_is_built();
    command_writes_to_the_console();
    bcpl_global_without_code_ends_the_command();
    bcpl_vector_is_in_dos_base();
    bcpl_multiplies_and_divides();
    bcpl_globals_are_for_processes();
    bcpl_segment_array_holds_four_longs();
    a_bcpl_command_starts_and_stops();
    bcpl_getvec_gives_cleared_memory();
    bcpl_freevec_takes_only_getvec_blocks();
    bcpl_getvec_memory_is_the_program_s();
    bcpl_path_changes_the_path();
    bcpl_freevec_leaves_dos_its_memory();
    bcpl_cd_leaves_the_new_directory();
    bcpl_writef_writes_bcpl_formats();
    bcpl_output_that_cannot_be_written_is_dropped();
    bcpl_bounds_the_width_of_a_field();
    a_bcpl_command_writes_and_returns();
    bcpl_rdargs_fills_the_vector();
    bcpl_streams_read_and_write_files();
    bcpl_globals_work_on_strings_and_files();
    bcpl_longjump_returns_to_its_level();
    bcpl_signals_and_task();
    bcpl_sendpkt_reaches_a_handler();
    bcpl_patched_global_reaches_later_commands();
    bcpl_keeps_code_a_global_points_into();
    bcpl_assign_adds_a_name();
    bcpl_assign_removes_a_name();
    bcpl_freeobj_leaves_an_assign_its_lock();
    bcpl_adoption_keeps_what_is_linked();
    bcpl_adopts_after_running_a_command();
    bcpl_leaves_its_starting_streams_open();
    bcpl_code_does_device_io();
    bcpl_code_sets_the_clock();
    a_cli_stack_size_gives_commands_their_stack();
    a_command_s_interrupt_goes_before_its_code();
    command_entry_state();
    a_command_that_banked_its_stacks_ends_on_one();
    a_command_starts_with_a_clear_floating_point_unit();
    exit_ends_the_command();
    unknown_vector_ends_the_run();
    commands_that_cannot_run();
    console_input_serves_the_arguments_once();
    console_output_functions();
    printf_goes_through_a_patched_raw_do_fmt();
    select_input_and_output();
    set_mode_on_the_console();
    output_to_bad_handles();
    io_err_and_faults();
    get_current_dir_returns_the_lock_itself();
    error_output_is_the_error_stream_or_output();
    put_err_str_writes_to_the_error_stream();
    a_command_calls_the_error_stream_functions();
    get_var_finds_nothing();
    local_variables();
    variable_arguments_are_checked();
    str_to_long();
    time_and_waiting();
    open_read_seek_close();
    paths_resolve_like_amigados();
    a_file_handle_there_is_no_memory_for_is_refused();
    file_handles_and_locks_grow_with_their_use();
    high_byte_pointers_reach_their_24_bit_alias();
    ffs_volumes_read_too();
    locks_and_the_current_directory();
    examine_and_ex_next();
    info_on_the_volume();
    load_seg_and_unload_seg();
    an_overlaid_program_loads_its_nodes();
    a_result_sets_the_condition_codes();
    loaded_segments_come_from_alloc_mem();
    a_library_or_device_not_on_disk_keeps_io_err();
    a_patched_vector_keeps_its_code_loaded();
    a_restored_vector_lets_its_code_go();
    load_seg_of_bad_hunks();
    unload_seg_of_bad_seglists();
    read_args_from_the_command_line();
    read_args_positional_and_keywords();
    read_args_switches_and_toggles();
    read_args_numbers();
    read_args_multiple();
    read_args_rest_of_line();
    read_args_quotes();
    read_args_templates_and_limits();
    free_args_returns_the_memory();
    read_args_survives_any_input();
    parse_switches_reads_switches_and_prompts();
    parse_items_gives_each_item();
    template_items_go_by_any_name();
    add_part_file_part_path_part();
    name_from_lock_and_parent_dir();
    same_lock_and_dup_lock_from_fh();
    split_name_splits_a_path();
    same_device_and_change_mode();
    fgets_fgetc_ungetc_on_a_file();
    fread_fwrite_counts();
    read_item_and_find_arg();
    alloc_dos_object_fib_and_free();
    exall_lists_a_directory();
    cli_queries();
    find_var_and_delete_var();
    parse_and_match_pattern_lvos();
    match_first_lists_wild_entries();
    match_first_plain_name();
    match_end_releases_anchor();
    match_dodir_enters_directory();
    match_wild_sets_achain_lock();
    match_buf_has_full_path_after_dodir();
    match_end_frees_everything();
    exall_honours_match_string();
    dopkt_disk_info_and_unknown_action();
    dopkt_reads_and_writes_on_a_file_handle();
    write_chars_and_get_file_sys_task();
    console_task_is_the_process_console_port();
    reply_pkt_returns_a_packet_to_its_sender();
    date_stamp_uses_the_clock();
    date_to_str_and_str_to_date();
    compare_dates_sign();
    default_assigns_resolve();
    assign_lock_and_remove();
    an_assign_matches_accented_letters_in_either_case();
    ram_files_live_past_the_guest();
    ram_writes_lower_the_high_figures();
    system_runs_avail();
    read_and_write_take_private_buffers();
    assigning_env_seeds_screenmode_prefs();
    assigning_env_without_sys_still_seeds_screenmode_prefs();
    assign_add_multi_directory();
    assign_late_and_path();
    dos_list_walk();
    get_device_proc_walks_assign_list();
    device_proc_keeps_the_callers_registers();
    fonts_without_a_disk_is_an_empty_rom_directory();
    is_file_system_for_assigns_and_df0();
    change_dir_and_current_dir_name();
    find_command_uses_path();
    path_add_duplicate_and_remove();
    console_read_uses_the_reader_after_the_arguments();
    wait_for_char_uses_ready();
    fault_text_api();
    fail_level_and_return_code();
    leaked_match_anchor_is_reclaimed_after_command();
    read_args_of_an_ended_command_are_freed();
    leaked_lock_and_file_are_reclaimed();
    current_dir_restored_after_command();
    many_locks_with_assigns_and_path();
    find_command_order();
    name_from_lock_uses_disk_case();
    match_first_sets_d0_on_failure();
    ram_volume_read_operations();
    ram_dos_list_match_and_exall();
    ram_open_write_read_and_seek();
    closing_a_written_file_calls_the_file_closed_hook();
    redirections_write_and_append_to_ram_files();
    ram_protection_bits_are_enforced();
    set_owner_on_ram_and_disk();
    ram_deep_paths_stay_valid();
    ram_buffered_output_and_set_file_size();
    ram_delete_createdir_rename_and_metadata();
    ram_exclusive_locks_and_dopkt();
    ram_enumeration_after_delete_info_and_cleanup();
    a_deferred_boot_leaves_ram_to_the_startup_sequence();
    t_and_env_assigns_and_envarc_copy();
    global_variables();
    ram_handler_port_and_zero_dates();
    delay_blocks_and_wakes_with_fake_host();
    a_record_lock_waits_until_its_timeout();
    a_hundred_processes_run_beside_each_other();
    a_process_there_is_no_memory_for_is_not_made();
    a_cli_number_there_is_no_memory_for_is_not_given();
    contexts_keep_their_state_apart();
    process_tag_lists_are_walked_to_their_end();
    cli_of_alloc_dos_object_keeps_its_names();
    children_copy_the_local_variables();
    background_process_uses_and_leaves_its_shell_output();
    background_commands_have_their_program_directory();
    progdir_is_a_file_system_with_a_home_directory();
    nil_reads_end_of_file_and_swallows_writes();
    create_new_proc_builds_a_process();
    console_handles_write_to_their_console();
    a_process_reads_and_writes_its_console();
    create_shell_process_builds_a_cli();
    a_new_shell_takes_after_its_opener();
    create_link_process_builds_an_unnumbered_cli();
    run_command_in_runs_commands_in_the_process();
    run_command_keeps_the_callers_stack();
    nested_runs_stop_at_the_limit();
    processes_leave_the_parents_output_open();
    a_passed_handle_belongs_to_the_child();
    a_detaching_command_leaves_its_child_running();
    a_process_on_rom_resident_code_outlives_its_starter();
    a_run_command_that_hands_over_its_code_leaves_it_loaded();
    stale_handle_bptrs_are_rejected();
    a_shell_console_pair_serves_its_children();
    run_command_in_ends_the_shells_children();
    system_uses_the_shell_process_directory();
    system_opens_a_new_shell();
    system_redirects_output_to_a_file();
    system_tells_of_commands_that_fail();
    resident_commands_are_found_by_name();
    resident_list_and_system_resident();
    commands_run_by_calls_are_preempted();
    commands_that_need_the_others_kept_out_are_not_preempted();
    console_star_follows_the_process_console();
    paths_belong_to_each_process();
    start_notify_signals_the_watching_task();
    start_notify_messages_a_port();
    notify_request_of_an_ended_program_is_kept();
    notify_wait_reply_sends_one_message();
    notify_on_a_directory_hears_new_files();
    end_notify_stops_notifications();
    notify_initial_sends_at_start();
    notify_delete_file_of_the_watched_file();
    file_helpers_follow_the_volume_rules();
    handle_calls_read_seek_and_size_a_disk_file();
    datatype_descriptor_chunks_are_well_formed();
    rom_overlay_files_appear_in_devs_datatypes();
    rom_overlay_hides_under_disk_files_and_refuses_changes();
    rom_overlay_follows_a_reassigned_devs();
    rom_overlay_costs_other_files_no_disk_reads();
    a_file_made_under_a_built_in_name_hides_it();
    a_disk_file_made_under_a_built_in_name_hides_it();
    looking_up_the_built_in_files_binds_no_late_assign();
    adf_info_reports_the_used_blocks();
    return check::finish("test_dos");
}
