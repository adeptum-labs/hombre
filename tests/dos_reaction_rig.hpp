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

#include "libs/dos/dos.hpp"
#include "libs/dos/dos_lvo.hpp"
#include "libs/keymap_library/keymap_library.hpp"
#include "ofs_writer.hpp"
#include "reaction_rig.hpp"

// The rig of the ReAction classes with dos.library over a floppy of the
// test's, libraries whose functions are the test's own, and guest functions
// that run its code.

namespace reaction_test {

// A function of the test's that the guest can call: code() is where, and
// hook() is a struct Hook that leads there. run gets A0, A2 and A1.
class GuestFunction {
public:
    using Run = std::function<u32(u32 a0, u32 a2, u32 a1)>;
    GuestFunction(ReactionRig& s, const char* name, Run run) : run_(std::move(run)) {
        hook_ = s.boopsi().make_native_class(
            name, s.boopsi().find_class_named("rootclass"), 0,
            [](void* ctx, u32 a0, u32 a2, u32 a1) {
                GuestFunction& f = *static_cast<GuestFunction*>(ctx);
                ++f.calls;
                return f.run_ ? f.run_(a0, a2, a1) : 0u;
            },
            this);
        CHECK(hook_ != 0);
        code_ = s.r.get32(hook_ + h_Entry);
    }
    GuestFunction(const GuestFunction&) = delete;
    GuestFunction& operator=(const GuestFunction&) = delete;
    u32 hook() const { return hook_; }
    u32 code() const { return code_; }
    u32 calls = 0;

private:
    Run run_;
    u32 hook_ = 0;
    u32 code_ = 0;
};

// AllocMem as a program has replaced it: the first block of so many bytes or
// more runs the test's code before it is given.
class PatchedAlloc {
public:
    PatchedAlloc(ReactionRig& s, u32 least, std::function<void()> run)
        : s_(s), code_(s, "allocmem", [this, least, run = std::move(run)](u32, u32, u32) {
              const u32 bytes = s_.r.cpu().d[0];
              const u32 flags = s_.r.cpu().d[1];
              set(before_);
              if (bytes >= least && !std::exchange(ran, true)) {
                  run();
              }
              const u32 at = s_.r.exec.alloc_mem(bytes, flags);
              set(code_.code());
              return at;
          }) {
        before_ = set(code_.code());
    }
    ~PatchedAlloc() { set(before_); }
    PatchedAlloc(const PatchedAlloc&) = delete;
    PatchedAlloc& operator=(const PatchedAlloc&) = delete;
    bool ran = false;

private:
    u32 set(u32 code) {
        Exec& exec = s_.r.exec;
        u32 before = 0;
        CHECK(exec.call_library(exec.exec_base(), exec_lvo::SetFunction,
                                {.d = {code}, .a = {0u - exec_lvo::AllocMem, exec.exec_base()}},
                                before));
        return before;
    }
    ReactionRig& s_;
    GuestFunction code_;
    u32 before_ = 0;
};

class DosReactionRig : public ReactionRig {
public:
    static inline Dos dos;
    KeymapLibrary keymap;

    explicit DosReactionRig(u32 depth = 8, const std::vector<AdfFile>& files = {})
        : ReactionRig(depth), image_(build_adf("TestDisk", false, files)) {
        CHECK(adf_mount(image_.data(), image_.size(), volume_) == FsError::Ok);
        CHECK(dos.init(r.machine, r.exec, volume_, nullptr, nullptr));
        for (const char* name : {"arexx.class", "gadgets/getfile.gadget", "gadgets/getfont.gadget",
                                 "gadgets/getscreenmode.gadget"}) {
            CHECK(r.exec.open_library(name, 0) != 0);
        }
        CHECK(keymap.init(r.machine, r.exec));
        r.intuition.set_keymap_library(&keymap);
        r.exec.set_idle_hook(IdleHook{[](void* ctx) {
                                          const auto& idle =
                                              static_cast<DosReactionRig*>(ctx)->on_idle;
                                          return idle && idle();
                                      },
                                      this});
    }

    // What to do while a task waits; false ends its run.
    std::function<bool()> on_idle;

    // A library exec offers whose functions run the test's code with the
    // registers in the CPU, by their offsets; every other ends the run.
    using Function = std::function<void(m68k::Machine&)>;
    struct Library {
        const char* name;
        u16 version;
        std::vector<std::pair<u32, Function>> functions;
        std::vector<NativeVector> vectors{};
        ReactionRig* rig = nullptr;
        u32 base = 0;
        u32 opens() const { return rig->r.get16(base + LIB_OPENCNT); }
    };
    void offer(Library& library) {
        static constexpr u32 kStandard = 4;
        library.rig = this;
        u32 last = 0;
        for (const auto& [lvo, unused] : library.functions) {
            last = std::max(last, lvo / 6);
        }
        library.vectors.assign(last, NativeVector{nullptr, "none"});
        for (const auto& [lvo, unused] : library.functions) {
            CHECK(lvo / 6 > kStandard);
            library.vectors[lvo / 6 - 1] = {call, "function"};
        }
        r.exec.add_library_provider(
            {library.name, library.version,
             [](void* ctx) {
                 Library& l = *static_cast<Library*>(ctx);
                 l.base = l.rig->r.exec.make_native_library(l.name, l.version, l.vectors.data(),
                                                            static_cast<u32>(l.vectors.size()),
                                                            ctx);
                 return l.base;
             },
             &library});
    }

    std::string text(u32 at) {
        std::string out;
        for (u32 c = r.get8(at); at != 0 && c != 0; c = r.get8(++at)) {
            out += static_cast<char>(c);
        }
        return out;
    }

private:
    // Which vector it was the program counter tells, past its A-line.
    static void call(void* ctx, m68k::Machine& m) {
        Library& l = *static_cast<Library*>(ctx);
        const u32 lvo = l.base - (m.cpu.pc - 2);
        for (const auto& [at, function] : l.functions) {
            if (at == lvo) {
                function(m);
                return;
            }
        }
        CHECK(false);
    }

    std::vector<u8> image_;
    AdfVolume volume_{};
};

}
