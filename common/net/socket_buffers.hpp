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

#include "../types.hpp"

#include <cstring>

namespace hombre::net {

// A first-in first-out byte buffer over caller storage. It never allocates.
class ByteRing {
public:
    void attach(u8* storage, u32 capacity) {
        storage_ = storage;
        capacity_ = capacity;
        head_ = 0;
        size_ = 0;
    }

    void clear() {
        head_ = 0;
        size_ = 0;
    }

    u32 size() const { return size_; }
    u32 room() const { return capacity_ - size_; }
    u32 capacity() const { return capacity_; }

    u32 write(const u8* data, u32 len) {
        const u32 count = len < room() ? len : room();
        if (count == 0) {
            return 0;
        }
        const u32 start = (head_ + size_) % capacity_;
        const u32 first = count < capacity_ - start ? count : capacity_ - start;
        std::memcpy(storage_ + start, data, first);
        std::memcpy(storage_, data + first, count - first);
        size_ += count;
        return count;
    }

    u32 read(u8* out, u32 len) {
        const u32 count = copy(out, len);
        if (count != 0) {
            head_ = (head_ + count) % capacity_;
            size_ -= count;
        }
        return count;
    }

    u32 peek(u8* out, u32 len) const { return copy(out, len); }

    u32 drop(u32 len) {
        const u32 count = len < size_ ? len : size_;
        if (count != 0) {
            head_ = (head_ + count) % capacity_;
            size_ -= count;
        }
        return count;
    }

private:
    u32 copy(u8* out, u32 len) const {
        const u32 count = len < size_ ? len : size_;
        if (count == 0) {
            return 0;
        }
        const u32 first = count < capacity_ - head_ ? count : capacity_ - head_;
        std::memcpy(out, storage_ + head_, first);
        std::memcpy(out + first, storage_, count - first);
        return count;
    }

    u8* storage_ = nullptr;
    u32 capacity_ = 0;
    u32 head_ = 0;
    u32 size_ = 0;
};

struct DatagramInfo {
    u32 length;
    u32 from_ip;
    u16 from_port;
};

// A first-in first-out queue of datagrams over caller storage. Each record is
// a 12-byte header and its payload, and no record is split across the end of
// the storage. A record that would end past the last byte is placed at the
// start, with a padding record left in the gap when one fits. The queue never
// allocates.
class DatagramQueue {
public:
    void attach(u8* storage, u32 capacity) {
        storage_ = storage;
        capacity_ = capacity;
        clear();
    }

    void clear() {
        head_ = 0;
        tail_ = 0;
        count_ = 0;
        queued_bytes_ = 0;
        dropped_ = 0;
        pending_ = false;
    }

    u32 count() const { return count_; }
    bool empty() const { return count_ == 0; }
    u32 queued_bytes() const { return queued_bytes_; }

    u8* reserve(const DatagramInfo& info) {
        if (storage_ == nullptr || capacity_ < kHeaderBytes ||
            info.length > capacity_ - kHeaderBytes) {
            return nullptr;
        }
        const u32 total = kHeaderBytes + round_up4(info.length);
        u32 offset = 0;
        bool wrap = false;
        if (count_ == 0) {
            if (total > capacity_) {
                return nullptr;
            }
        } else if (head_ < tail_) {
            if (tail_ + total <= capacity_) {
                offset = tail_;
            } else if (head_ != 0 && total <= head_) {
                wrap = true;
            } else {
                return nullptr;
            }
        } else if (tail_ + total > head_) {
            return nullptr;
        } else {
            offset = tail_;
        }
        pending_offset_ = offset;
        pending_total_ = total;
        pending_length_ = info.length;
        pending_ip_ = info.from_ip;
        pending_port_ = info.from_port;
        pending_wrap_ = wrap;
        pending_ = true;
        return storage_ + offset + kHeaderBytes;
    }

    void commit() {
        if (!pending_) {
            return;
        }
        if (pending_wrap_) {
            const u32 remaining = capacity_ - tail_;
            if (remaining >= kHeaderBytes) {
                store_u32(tail_, remaining - kHeaderBytes);
                store_u32(tail_ + 4, 0);
                store_u16(tail_ + 8, 0);
                store_u16(tail_ + 10, kPadding);
            }
        }
        store_u32(pending_offset_, pending_length_);
        store_u32(pending_offset_ + 4, pending_ip_);
        store_u16(pending_offset_ + 8, pending_port_);
        store_u16(pending_offset_ + 10, kData);
        tail_ = pending_offset_ + pending_total_;
        queued_bytes_ += pending_length_;
        ++count_;
        pending_ = false;
    }

    bool front(DatagramInfo& info, const u8*& data) const {
        if (count_ == 0) {
            return false;
        }
        u32 at = head_;
        for (;;) {
            const u32 length = load_u32(at);
            if (load_u16(at + 10) != kPadding) {
                info.length = length;
                info.from_ip = load_u32(at + 4);
                info.from_port = load_u16(at + 8);
                data = storage_ + at + kHeaderBytes;
                return true;
            }
            at += kHeaderBytes + round_up4(length);
            if (at + kHeaderBytes > capacity_) {
                at = 0;
            }
        }
    }

    void pop() {
        if (count_ == 0) {
            return;
        }
        u32 at = head_;
        for (;;) {
            const u32 length = load_u32(at);
            const bool padding = load_u16(at + 10) == kPadding;
            at += kHeaderBytes + round_up4(length);
            if (at + kHeaderBytes > capacity_) {
                at = 0;
            }
            if (padding) {
                continue;
            }
            queued_bytes_ -= length;
            --count_;
            head_ = at;
            break;
        }
        if (count_ == 0) {
            head_ = 0;
            tail_ = 0;
        }
    }

    u32 dropped() const { return dropped_; }
    void count_drop() { ++dropped_; }

private:
    static constexpr u32 kHeaderBytes = 12;
    static constexpr u16 kData = 0;
    static constexpr u16 kPadding = 1;

    static u32 round_up4(u32 value) { return (value + 3u) & ~3u; }

    u32 load_u32(u32 at) const {
        u32 value;
        std::memcpy(&value, storage_ + at, sizeof value);
        return value;
    }

    u16 load_u16(u32 at) const {
        u16 value;
        std::memcpy(&value, storage_ + at, sizeof value);
        return value;
    }

    void store_u32(u32 at, u32 value) { std::memcpy(storage_ + at, &value, sizeof value); }
    void store_u16(u32 at, u16 value) { std::memcpy(storage_ + at, &value, sizeof value); }

    u8* storage_ = nullptr;
    u32 capacity_ = 0;
    u32 head_ = 0;
    u32 tail_ = 0;
    u32 count_ = 0;
    u32 queued_bytes_ = 0;
    u32 dropped_ = 0;
    bool pending_ = false;
    u32 pending_offset_ = 0;
    u32 pending_total_ = 0;
    u32 pending_length_ = 0;
    u32 pending_ip_ = 0;
    u16 pending_port_ = 0;
    bool pending_wrap_ = false;
};

}
