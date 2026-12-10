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

// Replays instructions a 68020 ran, as tools/m68k020_vectors.py recorded
// them, and compares what the translator leaves behind. Without arguments
// the groups in kGroups run; otherwise those named.
//
// An exception ends a run with its vector, the pc to stack and the frame
// those make, which is what is compared of it. The recordings stack the
// address of a trapping TRAPcc or CHK2 itself; the 68020's manual stacks the
// next instruction's, as the recordings do for CHK and TRAPV, and a handler
// that returned to the former would trap for ever. The manual's is expected
// here, in the frame too.

#include "jit020_rig.hpp"
#include "m68k_frame.hpp"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace hombre;
using namespace hombre::m68k;

namespace {

// The groups the translator handles.
constexpr const char* kGroups[] = {"harness", "ea_brief", "ea_full", "ea_indirect",
                                   "misaligned", "bcc_long", "extb", "move_ccr",
                                   "tst_cmpi", "link_rtd", "chk_long", "trapcc",
                                   "mull", "divl", "bounds", "pack_unpk", "bf_reg", "bf_mem",
                                   "cas", "cas2", "movec_moves", "frames"};

// Where the recorded instructions lay.
constexpr u32 kAt = 0x10000;

struct Window {
    u32 address = 0;
    std::vector<u8> bytes;
};

struct State {
    u32 d[8]{};
    u32 a[8]{};
    u32 sr = 0;
};

struct Case {
    u32 number = 0;
    std::vector<u16> code;
    State init;
    State final;
    u32 final_pc = 0;
    std::vector<Window> memory;
    std::vector<Window> final_memory;
    bool traps = false;
    u32 vector = 0;
    std::vector<u8> frame;
    u32 undefined = 0;
};

u32 hex(std::istringstream& in) {
    std::string word;
    in >> word;
    return static_cast<u32>(std::stoul(word, nullptr, 16));
}

void read_state(std::istringstream& in, State& s) {
    std::string label;
    in >> label;  // d
    for (u32& r : s.d) {
        r = hex(in);
    }
    in >> label;  // a
    for (u32& r : s.a) {
        r = hex(in);
    }
    in >> label;  // sr
    s.sr = hex(in);
}

Window read_window(std::istringstream& in) {
    Window w;
    w.address = hex(in);
    std::string bytes;
    in >> bytes;
    for (usize i = 0; i + 1 < bytes.size(); i += 2) {
        w.bytes.push_back(static_cast<u8>(std::stoul(bytes.substr(i, 2), nullptr, 16)));
    }
    return w;
}

// A signed DIVS.L of a 64-bit dividend by a data register whose quotient
// takes more than 32 bits. FS-UAE misses that overflow, writing 0 to Dq with
// V clear, where the manual sets V and leaves both registers alone.
bool quotient_beyond_32_bits(const Case& c) {
    if (c.code.size() < 2 || (c.code[0] & 0xFFF8) != 0x4C40 || (c.code[1] & 0x0C00) != 0x0C00) {
        return false;
    }
    const u32 divisor = c.init.d[c.code[0] & 7];
    const u64 dividend = (static_cast<u64>(c.init.d[c.code[1] & 7]) << 32) |
                         c.init.d[(c.code[1] >> 12) & 7];
    if (divisor == 0) {
        return false;
    }
    const u64 magnitude = (dividend >> 63) != 0 ? 0 - dividend : dividend;
    const u32 by = (divisor >> 31) != 0 ? 0 - divisor : divisor;
    return magnitude / by >= (u64{1} << 32);
}

// A CHK2 or CMP2 through (An) that the manual and FS-UAE judge differently.
// FS-UAE compares as signed only, so a value inside an unsigned range, such
// as $80 between $10 and $F0, is out of bounds to it.
bool bounds_judged_differently(const Case& c) {
    if (c.code.size() < 2 || (c.code[0] & 0xF9F8) != 0x00D0 || (c.code[0] & 0x0600) == 0x0600) {
        return false;
    }
    const u32 size = 1u << ((c.code[0] >> 9) & 3);
    const u32 at = c.init.a[c.code[0] & 7];
    u64 bounds = 0;
    for (const Window& w : c.memory) {
        if (at >= w.address && at + 2 * size <= w.address + w.bytes.size()) {
            for (u32 i = 0; i < 2 * size; ++i) {
                bounds = (bounds << 8) | w.bytes[at - w.address + i];
            }
        }
    }
    const bool address = (c.code[1] & 0x8000) != 0;
    const u32 reg = (c.code[1] >> 12) & 7;
    const u32 value = address ? c.init.a[reg] : c.init.d[reg];
    const u32 shift = 32 - 8 * size;
    auto extend = [shift](u32 v) { return static_cast<i32>(v << shift) >> shift; };
    const i32 lower = extend(static_cast<u32>(bounds >> (8 * size)));
    const i32 upper = extend(static_cast<u32>(bounds));
    const i32 tested = address ? static_cast<i32>(value) : extend(value);
    const bool signed_out = tested < lower || tested > upper;
    const u32 mask = address ? ~0u : ~0u >> shift;
    const u32 span = (static_cast<u32>(upper) - static_cast<u32>(lower)) & mask;
    const u32 above = (static_cast<u32>(tested) - static_cast<u32>(lower)) & mask;
    return signed_out != (above > span);
}

std::vector<Case> read_group(const std::string& path) {
    std::ifstream file(path);
    std::vector<Case> cases;
    Case c;
    std::string line;
    while (std::getline(file, line)) {
        std::istringstream in(line);
        std::string key;
        in >> key;
        if (key == "case") {
            c = Case{};
            in >> c.number;
        } else if (key == "code") {
            std::string word;
            while (in >> word) {
                c.code.push_back(static_cast<u16>(std::stoul(word, nullptr, 16)));
            }
        } else if (key == "init") {
            read_state(in, c.init);
        } else if (key == "mem") {
            c.memory.push_back(read_window(in));
        } else if (key == "final") {
            read_state(in, c.final);
            std::string label;
            in >> label;  // pc
            c.final_pc = hex(in);
        } else if (key == "fmem") {
            c.final_memory.push_back(read_window(in));
        } else if (key == "trap") {
            c.traps = true;
            in >> c.vector;
            std::string bytes;
            in >> bytes;
            for (usize i = 0; i + 1 < bytes.size(); i += 2) {
                c.frame.push_back(static_cast<u8>(std::stoul(bytes.substr(i, 2), nullptr, 16)));
            }
        } else if (key == "undef") {
            c.undefined = hex(in);
        } else if (key == "end") {
            if (quotient_beyond_32_bits(c)) {
                c.final = c.init;
                c.final.sr = (c.init.sr & ~1u) | 2;  // V set, C clear
                c.undefined = 0x0C;                  // N and Z
            }
            // The manual has a divide clear C, by zero too. The recordings
            // keep it.
            if (c.traps && c.vector == 5) {
                c.undefined |= 1;
            }
            // A CAS2.W that misses loads only the low words of its compare
            // registers. The recordings give them the upper words of the
            // update registers.
            if (c.code[0] == 0x0CFC && (c.final.sr & 4) == 0) {
                for (const u16 word : {c.code[1], c.code[2]}) {
                    u32& d = c.final.d[word & 7];
                    d = (c.init.d[word & 7] & 0xFFFF0000) | (d & 0xFFFF);
                }
            }
            if (!bounds_judged_differently(c)) {
                cases.push_back(c);
            }
        }
    }
    return cases;
}

// TRAPcc, or CHK2, whose extension word has bit 11 set.
bool stacks_the_next_instruction(const std::vector<u16>& code) {
    const u16 op = code[0];
    if ((op & 0xF0F8) == 0x50F8 && (op & 7) >= 2 && (op & 7) <= 4) {
        return true;
    }
    return (op & 0xF9C0) == 0x00C0 && (op & 0x0600) != 0x0600 && code.size() > 1 &&
           (code[1] & 0x0800) != 0;
}

// True when the translator leaves what the 68020 left; says what differs.
bool run_case(Rig020& r, const Case& c, const char* group) {
    g_jit020.flush();
    for (const Window& w : c.memory) {
        for (usize i = 0; i < w.bytes.size(); ++i) {
            r.put8(w.address + static_cast<u32>(i), w.bytes[i]);
        }
    }
    // The runner entered each case through RTE, whose frame covers the eight
    // bytes below A7; it overwrites a window there before the instruction runs.
    if ((c.init.sr & 0x2000) != 0) {
        const u32 frame = c.init.a[7] - 8;
        r.put16(frame, c.init.sr);
        r.put32(frame + 2, kAt);
        r.put16(frame + 6, 0);
    }
    u32 end = kAt;
    for (u16 word : c.code) {
        r.put16(end, word);
        end += 2;
    }
    CpuState& cpu = r.cpu();
    cpu = CpuState{};
    for (u32 i = 0; i < 8; ++i) {
        cpu.d[i] = c.init.d[i];
        cpu.a[i] = c.init.a[i];
    }
    cpu.sr = static_cast<u16>(c.init.sr);

    // One instruction to a block, until the code is left.
    ExitReason why = r.go(kAt, 1);
    while (why == ExitReason::Budget && cpu.pc >= kAt && cpu.pc < end) {
        why = r.go(cpu.pc, 1);
    }

    bool same = true;
    auto differ = [&](const char* what, u32 got, u32 want) {
        if (got != want) {
            std::fprintf(stderr, "%s case %u (%04X %04X): %s is %08X, a 68020 has %08X\n",
                         group, c.number, c.code[0], c.code.size() > 1 ? c.code[1] : 0, what,
                         got, want);
            same = false;
        }
    };
    if (c.traps) {
        differ("vector", cpu.trap_number, c.vector);
        const bool next_instruction = stacks_the_next_instruction(c.code);
        const u32 stacked = next_instruction ? end : c.final_pc;
        differ("stacked pc", cpu.pc, stacked);
        // The frame the recorded pc and instruction make, as the manual
        // stacks them rather than as the recorder did, with the flags it
        // leaves undefined out of both.
        const u32 defined = ~c.undefined & 0xFFFF;
        const ExceptionFrame frame =
            exception_frame(CpuModel::M68020, static_cast<u16>(cpu.sr & defined), cpu.pc,
                            c.vector, cpu.insn_pc);
        std::vector<u8> want = c.frame;
        if (want.size() >= 2) {
            const u16 sr = static_cast<u16>(((want[0] << 8) | want[1]) & defined);
            want[0] = static_cast<u8>(sr >> 8);
            want[1] = static_cast<u8>(sr);
        }
        if (next_instruction && want.size() >= 6) {
            for (u32 i = 0; i < 4; ++i) {
                want[2 + i] = static_cast<u8>(stacked >> (24 - 8 * i));
            }
        }
        differ("frame bytes", frame.bytes, static_cast<u32>(want.size()));
        for (usize i = 0; i < want.size() && i < frame.bytes; ++i) {
            if (frame.data[i] != want[i]) {
                differ("frame byte at", static_cast<u32>(i), 0);
                differ("the byte there", frame.data[i], want[i]);
                break;
            }
        }
        return same;
    }
    differ("exit", static_cast<u32>(why), static_cast<u32>(ExitReason::Budget));
    differ("pc", cpu.pc, c.final_pc);
    static const char* const kD[8] = {"d0", "d1", "d2", "d3", "d4", "d5", "d6", "d7"};
    static const char* const kA[8] = {"a0", "a1", "a2", "a3", "a4", "a5", "a6", "a7"};
    for (u32 i = 0; i < 8; ++i) {
        differ(kD[i], cpu.d[i], c.final.d[i]);
        differ(kA[i], cpu.a[i], c.final.a[i]);
    }
    differ("sr", cpu.sr & ~c.undefined, c.final.sr & ~c.undefined);
    for (const Window& w : c.final_memory) {
        for (usize i = 0; i < w.bytes.size(); ++i) {
            const u32 at = w.address + static_cast<u32>(i);
            if (r.get8(at) != w.bytes[i]) {
                differ("memory at", at, 0);
                differ("the byte there", r.get8(at), w.bytes[i]);
                break;
            }
        }
    }
    return same;
}

void run_group(const char* group) {
    const std::vector<Case> cases =
        read_group(std::string("tests/fixtures/m68k020/") + group + ".txt");
    CHECK(!cases.empty());
    Rig020 r;
    g_jit020.set_block_limit(1);
    u32 failed = 0;
    for (const Case& c : cases) {
        if (!run_case(r, c, group) && ++failed >= 8) {
            break;  // enough to see what is wrong
        }
    }
    CHECK_EQ(failed, 0u);
}

}

int main(int argc, char** argv) {
    if (argc > 1) {
        for (int i = 1; i < argc; ++i) {
            run_group(argv[i]);
        }
    } else {
        for (const char* group : kGroups) {
            run_group(group);
        }
    }
    return check::finish("test_m68k_020_vectors");
}
