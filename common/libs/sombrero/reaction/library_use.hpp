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

#include "../../exec/exec.hpp"
#include "../../native.hpp"
#include "../core/shared.hpp"

#include <utility>

// What the classes share that work with libraries from disk.

namespace hombre::reaction {

// A library that stays open for as long as this lives.
class LibraryUse {
public:
    LibraryUse(Exec& exec, const char* name, u16 version = 0)
        : exec_(exec), base_(exec.open_library(name, version)) {}
    ~LibraryUse() {
        if (base_ != 0) {
            exec_.close_library(base_);
        }
    }
    LibraryUse(const LibraryUse&) = delete;
    LibraryUse& operator=(const LibraryUse&) = delete;

    explicit operator bool() const { return base_ != 0; }
    u32 version() const {
        native::Bus b(*exec_.machine());
        return base_ != 0 ? b.r16(base_ + ndk::LIB_VERSION) : 0;
    }
    // The function's D0, 0 when it could not be called. It may run a
    // program's code; with endless for as long as it likes.
    u32 call(u32 lvo, const LibraryCall& args, bool endless = false) const {
        u32 d0 = 0;
        return base_ != 0 && exec_.call_library(base_, lvo, args, d0, endless) ? d0 : 0;
    }
    // The base, for the caller to close.
    u32 release() { return std::exchange(base_, 0); }

private:
    Exec& exec_;
    u32 base_;
};

// The characters and a NUL behind them.
inline void write_text(native::Bus& b, u32 at, const u8* chars, u32 length) {
    for (u32 i = 0; i < length; ++i) {
        b.w8(at + i, chars[i]);
    }
    b.w8(at + length, 0);
}

// Them in guest memory, for the caller to free with free_vec. 0 when there
// is no memory.
inline u32 put_text(Exec& exec, const u8* chars, u32 length) {
    const u32 at = exec.alloc_vec(length + 1, ndk::MEMF_PUBLIC);
    if (at != 0) {
        native::Bus b(*exec.machine());
        write_text(b, at, chars, length);
    }
    return at;
}
// By value: a program that replaced AllocMem may dispose of the object that
// has the text.
inline u32 put_text(Exec& exec, sombrero::Chars chars) {
    return put_text(exec, chars.data(), chars.size());
}

// Such characters for as long as this lives.
class GuestText {
public:
    GuestText(Exec& exec, sombrero::Chars chars)
        : exec_(exec), at_(put_text(exec, std::move(chars))) {}
    GuestText(Exec& exec, const u8* chars, u32 length)
        : exec_(exec), at_(put_text(exec, chars, length)) {}
    GuestText(Exec& exec, const char* chars)
        : exec_(exec), at_(put_text(exec, reinterpret_cast<const u8*>(chars),
                                    static_cast<u32>(__builtin_strlen(chars)))) {}
    ~GuestText() {
        if (at_ != 0) {
            exec_.free_vec(at_);
        }
    }
    GuestText(const GuestText&) = delete;
    GuestText& operator=(const GuestText&) = delete;
    u32 at() const { return at_; }

private:
    Exec& exec_;
    u32 at_;
};

}
