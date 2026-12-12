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

namespace hombre::devlink {

// When the tick sends what a stream holds: once a full message's worth
// waits, or once the first byte has waited kStreamWaitMs.
inline constexpr usize kStreamChunk = 4096;
inline constexpr u64 kStreamWaitMs = 10;

inline bool stream_due(usize held, u64 waited_ms) {
    return held >= kStreamChunk || (held != 0 && waited_ms >= kStreamWaitMs);
}

// The bytes of one stream on their way to the PC, in storage its owner
// gives: a writer adds, the tick takes. It never grows and never waits:
// what does not fit is counted as lost, and the loss is reported where the
// bytes went missing, after the bytes held before them. A later loss while
// one is still to be reported adds to it. It has no lock of its own.
class StreamRing {
public:
    void init(u8* storage, usize capacity) {
        data_ = storage;
        capacity_ = storage != nullptr ? capacity : 0;
        clear();
    }

    // Keeps what fits and returns its count.
    usize put(const u8* data, usize bytes) {
        const usize room = capacity_ - held_;
        const usize keep = bytes < room ? bytes : room;
        usize at = head_ + held_;
        for (usize i = 0; i < keep; ++i, ++at) {
            data_[at < capacity_ ? at : at - capacity_] = data[i];
        }
        held_ += keep;
        if (keep < bytes) {
            if (lost_ == 0) {
                loss_at_ = held_;
            }
            const usize missing = bytes - keep;
            lost_ = missing < 0xFFFFFFFFu - lost_ ? static_cast<u32>(lost_ + missing)
                                                  : 0xFFFFFFFFu;
        }
        return keep;
    }

    // The bytes take gives before a loss is due.
    usize readable() const { return lost_ != 0 ? loss_at_ : held_; }

    usize take(u8* out, usize max) {
        const usize ready = readable();
        const usize n = max < ready ? max : ready;
        for (usize i = 0; i < n; ++i) {
            out[i] = data_[head_];
            head_ = head_ + 1 < capacity_ ? head_ + 1 : 0;
        }
        held_ -= n;
        if (lost_ != 0) {
            loss_at_ -= n;
        }
        return n;
    }

    // True, with the count, once every byte held before the loss is taken;
    // the loss is then reported and forgotten.
    bool take_loss(u32& bytes) {
        bytes = 0;
        if (lost_ == 0 || loss_at_ != 0) {
            return false;
        }
        bytes = lost_;
        lost_ = 0;
        return true;
    }

    bool empty() const { return held_ == 0 && lost_ == 0; }

    void clear() {
        head_ = 0;
        held_ = 0;
        loss_at_ = 0;
        lost_ = 0;
    }

private:
    u8* data_ = nullptr;
    usize capacity_ = 0;
    usize head_ = 0;
    usize held_ = 0;
    usize loss_at_ = 0;
    u32 lost_ = 0;
};

}
