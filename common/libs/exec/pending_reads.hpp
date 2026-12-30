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

#include "../../nothrow_array.hpp"
#include "../../types.hpp"
#include "device_common.hpp"

// The requests a device could not answer yet, in the order they came. A
// device that waits on something outside exec keeps them here and answers
// them when that something happens.

namespace hombre {

class PendingReads {
public:
    void clear() { reads_.clear(); }

    // Whether a read of the unit waits.
    bool waiting(u32 unit) const { return first(unit) < reads_.size(); }

    // Keeps the request BeginIO was given until the unit can answer it. With
    // no memory for it, it ends with an error at once.
    void wait(Exec& exec, native::Bus& b, u32 request, u8 flags, u32 unit) {
        const u32 at = native::guest_address(b.machine(), request);
        // Queued before IOF_QUICK is cleared, so that one that fails is still
        // answered the way its sender expects.
        if (!reads_.push_back(Read{at, exec.this_task(), unit})) {
            native::complete_now(exec, b, request, flags, -1);
            return;
        }
        b.w8(at + ndk::io_Flags, flags & ~ndk::IOF_QUICK);
        b.w8(at + ndk::LN_TYPE, ndk::NT_MESSAGE);
    }

    // CMD_FLUSH: ends every read of the unit that waits.
    void flush(Exec& exec, native::Bus& b, u32 unit) {
        for (u32 i = first(unit); i < reads_.size(); i = first(unit)) {
            const u32 request = reads_[i].request;
            reads_.erase(i);
            end_aborted(exec, b, request);
        }
    }

    // AbortIO of the request in A1.
    void abort_io(Exec& exec, m68k::Machine& m) {
        native::Bus b(m);
        const u32 request = native::guest_address(m, m.cpu.a[1]);
        if (request == 0) {
            native::fault_null(b);
            return;
        }
        for (u32 i = 0; i < reads_.size(); ++i) {
            if (reads_[i].request == request) {
                reads_.erase(i);
                end_aborted(exec, b, request);
                if (b.ok()) {
                    native::set_result(m, 0);
                }
                return;
            }
        }
        native::set_result(m, static_cast<u32>(-1));
    }

    // Takes the unit's oldest read out and answers it from the machine's
    // poll: fill(b, request) writes what the read asked for. One whose task
    // is gone is dropped, and so is one whose buffer cannot be written. False
    // when no read of the unit waits.
    template <typename Fill>
    bool answer(Exec& exec, m68k::Machine& m, u32 unit, Fill fill) {
        const u32 i = first(unit);
        if (i == reads_.size()) {
            return false;
        }
        const Read read = reads_[i];
        reads_.erase(i);
        if (exec.scheduler().find(read.task) < 0) {
            return true;
        }
        const m68k::CpuState saved = m.cpu;
        m.cpu.exit = m68k::ExitReason::None;
        native::Bus b(m);
        fill(b, read.request);
        const bool faulted = !b.ok();
        m.cpu = saved;
        if (faulted) {
            native::LogLine().text("exec: the buffer of a waiting read is gone").send();
        } else {
            exec.reply_timer_message(read.request);
        }
        return true;
    }

    // Forgets the reads of the task, without replying to any of them.
    void drop_task(u32 task) {
        reads_.remove_if([task](const Read& read) { return read.task == task; });
    }

private:
    struct Read {
        u32 request = 0;
        u32 task = 0;
        u32 unit = 0;
    };

    // The index of the unit's oldest read, the size when it has none.
    u32 first(u32 unit) const {
        u32 i = 0;
        while (i < reads_.size() && reads_[i].unit != unit) {
            ++i;
        }
        return i;
    }

    static void end_aborted(Exec& exec, native::Bus& b, u32 request) {
        b.w8(request + ndk::io_Error, static_cast<u8>(ndk::IOERR_ABORTED));
        if (b.ok()) {
            exec.reply_message(request);
        }
    }

    NothrowArray<Read> reads_;
};

}
