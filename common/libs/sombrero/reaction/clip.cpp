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

#include "clip.hpp"

#include "../../dos/dos.hpp"
#include "../../dos/dos_ndk.hpp"

#include <algorithm>

namespace hombre::reaction {

using namespace ndk;
using native::Bus;
using sombrero::Chars;

namespace {

constexpr char kDevice[] = "clipboard.device";
constexpr char kProcess[] = "Sombrero clipboard";
constexpr u32 kStackBytes = 16384;
constexpr u32 kSignal = 1u << 15;  // one a process never has to allocate
constexpr u32 io_ClipID = 48;      // struct IOClipReq
constexpr u32 kRequestBytes = 52;
constexpr u32 kHeaderBytes = 12;   // FORM, its size and its type
constexpr u32 kMostBytes = 1u << 17;
constexpr u32 kPieceBytes = 1024;

constexpr u32 kForm = 0x464F524D;
constexpr u32 kFtxt = 0x46545854;
constexpr u32 kChrs = 0x43485253;

u32 long_at(const u8* p) { return u32{p[0]} << 24 | u32{p[1]} << 16 | u32{p[2]} << 8 | p[3]; }

u8* put_long(u8* p, u32 value) {
    for (i32 shift = 24; shift >= 0; shift -= 8) {
        *p++ = static_cast<u8>(value >> shift);
    }
    return p;
}

// Each chunk of the FORM: with(id, bytes, length).
template <typename With>
void each_chunk(const u8* bytes, u32 length, const With& with) {
    for (u32 at = kHeaderBytes; length >= 8 && at <= length - 8;) {
        const u32 size = std::min(long_at(bytes + at + 4), length - at - 8);
        with(long_at(bytes + at), bytes + at + 8, size);
        at += 8 + size + (size & 1);
    }
}

}

void Clip::init(m68k::Machine& m, Exec& exec, Dos* dos) {
    machine_ = &m;
    exec_ = &exec;
    dos_ = dos;
    process_ = 0;
    starting_ = write_ = device_ = false;
    copied_ = Chars{};
    found_ = Chars{};
    asked_ = answered_ = 0;
}

void Clip::start() {
    if (process_ != 0 || starting_ || dos_ == nullptr) {
        return;
    }
    starting_ = true;
    u32 process = 0;
    if (dos_->create_native_process(kProcess, kStackBytes, process)) {
        // No requester asks for a disk nobody has.
        Bus(*machine_).w32(process + pr_WindowPtr, 0xFFFFFFFF);
        if (exec_->spawn_native(process, body, this, 0, true) != 0) {
            process_ = process;
        } else {
            dos_->end_process(process);
        }
    }
    starting_ = false;
}

void Clip::body(void* ctx) {
    Clip& clip = *static_cast<Clip*>(ctx);
    for (;;) {
        clip.work();
        clip.exec_->wait_for(kSignal, ~u64{0});
        clip.machine_->cpu.exit = m68k::ExitReason::None;
    }
}

void Clip::copy(const Chars& text) {
    copied_ = text;
    device_ = false;
    if (process_ != 0) {
        write_ = true;
        exec_->signal_task(process_, kSignal);
    }
}

u32 Clip::ask() {
    ++asked_;
    if (process_ != 0) {
        exec_->signal_task(process_, kSignal);
    } else {
        found_ = copied_;
        answered_ = asked_;
    }
    return asked_;
}

bool Clip::answer(u32 number, Chars& text) const {
    if (static_cast<i32>(answered_ - number) < 0) {
        return false;
    }
    text = found_;
    return true;
}

// What was asked for up to now is done, and what comes while it is done
// after it.
void Clip::work() {
    while (write_ || answered_ != asked_) {
        if (write_) {
            write_ = false;
            Chars bytes;
            device_ = make_clip(copied_, bytes) && transfer(true, bytes) && !write_;
            continue;
        }
        const u32 number = asked_;
        Chars bytes;
        Chars text;
        // Where the device did not take the text it is still here.
        if (!transfer(false, bytes) || (!device_ && !copied_.empty())) {
            found_ = copied_;
        } else {
            found_ = read_clip(bytes.data(), bytes.size(), text) ? text : Chars{};
        }
        answered_ = number;
    }
}

bool Clip::read_clip(const u8* bytes, u32 length, Chars& text) {
    if (length < kHeaderBytes || long_at(bytes) != kForm || long_at(bytes + 8) != kFtxt) {
        return false;
    }
    u32 all = 0;
    each_chunk(bytes, length,
               [&](u32 id, const u8*, u32 size) { all += id == kChrs ? size : 0; });
    u8* to = nullptr;
    if (!text.start(all, to)) {
        return false;
    }
    each_chunk(bytes, length, [&](u32 id, const u8* from, u32 size) {
        if (id == kChrs) {
            to = std::copy_n(from, size, to);
        }
    });
    return true;
}

bool Clip::make_clip(const Chars& text, Chars& bytes) {
    const u32 padded = text.size() + (text.size() & 1);
    u8* to = nullptr;
    if (!bytes.start(kHeaderBytes + 8 + padded, to)) {
        return false;
    }
    to = put_long(to, kForm);
    to = put_long(to, 4 + 8 + padded);
    to = put_long(to, kFtxt);
    to = put_long(to, kChrs);
    to = put_long(to, text.size());
    to = std::copy_n(text.data(), text.size(), to);
    if (padded != text.size()) {
        *to = 0;
    }
    return true;
}

// OpenDevice, DoIO or CloseDevice. held is left set when the run ended with
// the request in the device's hands.
bool Clip::call(u32 lvo, u32 name, u32 request, bool& held) {
    LibraryCall args;
    args.a[0] = name;
    args.a[1] = request;
    u32 d0 = 0;
    held = true;
    if (!exec_->call_library(exec_->exec_base(), lvo, args, d0)) {
        return false;
    }
    held = false;
    Bus b(*machine_);
    return b.r8(request + io_Error) == 0 && b.ok();
}

bool Clip::transfer(bool write, Chars& bytes) {
    Bus b(*machine_);
    const u32 port = exec_->create_port();
    const u32 room = kRequestBytes + sizeof kDevice + 1 + kPieceBytes;
    const u32 request = port != 0 ? exec_->alloc_mem(room, MEMF_PUBLIC | MEMF_CLEAR) : 0;
    if (request == 0) {
        exec_->delete_port(port);
        return false;
    }
    const u32 name = request + kRequestBytes;
    const u32 piece = name + ((sizeof kDevice + 1) & ~1u);
    b.w8(request + LN_TYPE, NT_REPLYMSG);
    b.w32(request + mn_ReplyPort, port);
    b.w16(request + mn_Length, kRequestBytes);
    for (u32 i = 0; i < sizeof kDevice; ++i) {
        b.w8(name + i, static_cast<u8>(kDevice[i]));
    }
    bool held = false;
    const auto command = [&](u32 what, u32 data, u32 length) {
        b.w16(request + io_Command, what);
        b.w32(request + io_Data, data);
        b.w32(request + io_Length, length);
        return call(exec_lvo::DoIO, 0, request, held) ? b.r32(request + io_Actual) : 0;
    };
    bool done = false;
    if (call(exec_lvo::OpenDevice, name, request, held)) {
        u32 at = 0;
        if (write) {
            while (at < bytes.size()) {
                const u32 length = std::min(kPieceBytes, bytes.size() - at);
                for (u32 i = 0; i < length; ++i) {
                    b.w8(piece + i, bytes[at + i]);
                }
                if (!b.ok() || command(CMD_WRITE, piece, length) != length || held) {
                    break;
                }
                at += length;
            }
            done = at == bytes.size();
            // A clip that was begun is ended whatever became of it.
            if (!held && b.r32(request + io_ClipID) != 0) {
                command(CMD_UPDATE, 0, 0);
                done = done && !held && b.r8(request + io_Error) == 0;
            }
        } else {
            NothrowArray<u8> all;
            bool room_left = true;
            for (u32 got = kPieceBytes; got == kPieceBytes && !held && b.ok(); at += got) {
                got = std::min(command(CMD_READ, piece, kPieceBytes), kPieceBytes);
                for (u32 i = 0; room_left && i < got; ++i) {
                    room_left = all.size() < kMostBytes &&
                                all.push_back(static_cast<u8>(b.r8(piece + i)));
                }
                // The rest of one too long is passed over in one go.
                if (!room_left && !held) {
                    command(CMD_READ, 0, 0x7FFFFFFF);
                    break;
                }
            }
            // Reading past the end lets others write.
            if (!held) {
                command(CMD_READ, piece, 1);
            }
            done = !held && b.ok() && !all.empty() && bytes.copy(all.begin(), all.size());
        }
        if (!held) {
            call(exec_lvo::CloseDevice, 0, request, held);
        }
    }
    // What the device may still have stays.
    if (!held) {
        exec_->free_mem(request, room);
        exec_->delete_port(port);
    }
    return done && b.ok();
}

}
