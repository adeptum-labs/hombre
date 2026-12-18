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

#include "../dos_date.hpp"
#include "../types.hpp"

namespace hombre {

class ArchiveSource {
public:
    enum class Status : u8 { Ok, Gone, Error };

    virtual ~ArchiveSource() = default;
    virtual u64 size() const = 0;
    virtual Status read(u64 pos, u8* dst, u32 n) = 0;
    virtual bool present() const = 0;
    virtual void describe(char* out, u32 cap) const = 0;
    virtual bool date(DosStamp& out) const = 0;
    // The file the archive lies in on a DOS volume (its volume id and header
    // block), false for a source that is no such file. DOS then keeps the
    // file from being deleted or rewritten while the archive is mounted.
    virtual bool dos_file(u32& volume, u32& header_block) const {
        (void)volume;
        (void)header_block;
        return false;
    }
};

class SpanSource final : public ArchiveSource {
public:
    SpanSource(const u8* data, u64 size) : data_(data), size_(size) {}

    void set_date(const DosStamp& date) {
        date_ = date;
        has_date_ = true;
    }
    void set_present(bool present) { present_ = present; }
    u32 reads() const { return reads_; }

    u64 size() const override { return size_; }
    bool present() const override { return present_; }

    Status read(u64 pos, u8* dst, u32 n) override {
        if (!present_) {
            return Status::Gone;
        }
        ++reads_;
        if (pos > size_ || static_cast<u64>(n) > size_ - pos ||
            (n != 0 && (dst == nullptr || data_ == nullptr))) {
            return Status::Error;
        }
        for (u32 i = 0; i < n; ++i) {
            dst[i] = data_[static_cast<usize>(pos) + i];
        }
        return Status::Ok;
    }

    void describe(char* out, u32 cap) const override {
        if (out == nullptr || cap == 0) {
            return;
        }
        const char name[] = "memory";
        u32 i = 0;
        while (i + 1 < cap && name[i] != '\0') {
            out[i] = name[i];
            ++i;
        }
        out[i] = '\0';
    }

    bool date(DosStamp& out) const override {
        if (!has_date_) {
            return false;
        }
        out = date_;
        return true;
    }

private:
    const u8* data_ = nullptr;
    u64 size_ = 0;
    bool present_ = true;
    bool has_date_ = false;
    DosStamp date_{};
    u32 reads_ = 0;
};

}
