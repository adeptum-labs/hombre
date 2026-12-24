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

#include "../library_lock.hpp"
#include "../types.hpp"

namespace hombre {

// The system monitor's looks, from its interrupt, at what the system's lock
// guards. A host's enter says how a look was let in, its leave drops a lock
// that was taken for it; a host without them has nothing to keep it out.

// How long the lock may be busy before the monitor shows what it can read
// without it instead of waiting.
constexpr u64 kMonitorBusyUs = 500000;

// One look, over when it goes out of scope.
template <typename Host>
class MonitorVisit {
public:
    explicit MonitorVisit(const Host& host)
        : host_(host), entry_(host.enter != nullptr ? host.enter() : LockEntry::Taken) {}

    ~MonitorVisit() {
        if (took() && host_.leave != nullptr) {
            host_.leave();
        }
    }

    MonitorVisit(const MonitorVisit&) = delete;
    MonitorVisit& operator=(const MonitorVisit&) = delete;

    bool may_read() const { return entry_ != LockEntry::Busy; }

    bool took() const { return entry_ == LockEntry::Taken; }

private:
    const Host& host_;
    const LockEntry entry_;
};

enum class MonitorRead : u8 {
    Nothing,  // the lock is busy, and not yet for long
    Tasks,    // it stays busy: the tasks alone were read
    Whole,
};

// Reads the machine into out, then calling more while still let in. With the
// lock busy for busy_us, another processor's hold, only the host's tasks are
// read, which need no lock.
template <typename Host, typename Out, typename More>
MonitorRead monitor_read(const Host& host, Out& out, u64 busy_us, More more) {
    {
        const MonitorVisit<Host> visit(host);
        if (visit.may_read()) {
            if (host.snapshot != nullptr) {
                host.snapshot(out);
            }
            more();
            return MonitorRead::Whole;
        }
    }
    if (busy_us < kMonitorBusyUs) {
        return MonitorRead::Nothing;
    }
    if (host.tasks != nullptr) {
        host.tasks(out);
    }
    return MonitorRead::Tasks;
}

// Asks the host, every every_us at the most, for a task left stranded. Only
// with the lock taken for it: while a processor holds it, the monitor's own
// too, the tasks that wait for the lock cannot run, and would be told of
// falsely. True with such a task in out.
template <typename Host, typename Stranded>
bool monitor_watch(const Host& host, u64 now_us, u64& next_us, u64 every_us, Stranded& out) {
    if (host.stranded == nullptr || now_us < next_us) {
        return false;
    }
    const MonitorVisit<Host> visit(host);
    if (!visit.took()) {
        return false;
    }
    next_us = now_us + every_us;
    return host.stranded(now_us, out);
}

}
