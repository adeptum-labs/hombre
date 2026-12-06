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

#include "types.hpp"

// What a root port of a USB host controller did since it was last looked
// at, for the hot plug of mass storage devices after boot. The controller
// driver samples the port's status register, connection and Connect Status
// Change, and the watch turns the samples into the two things worth doing:
// bring a device up once its connection has been stable for the debounce
// time, and let go of one that left. Pure logic, so that the rules can be
// tested on the host.
//
// A device that is brought up and found to be no mass storage device, or
// that fails on the way, is not tried again until its port sees a
// disconnect, or a connect change: a dead device is not retried in a loop.

namespace hombre {

// USB 2.0 7.1.7.3: a connection is debounced for at least 100 ms before
// the port is reset.
inline constexpr u64 kUsbPortDebounceUs = 100000;

// One sample of a port.
struct PortSample {
    bool connected = false;  // Current Connect Status
    bool changed = false;    // Connect Status Change, or a device lost
    // False when the port is not the hot plug's to look after: handed to a
    // companion controller, or holding the boot keyboard or mouse.
    bool ours = true;
    // Over-current Active: the port is not powered, so nothing on it is
    // brought up.
    bool overcurrent = false;
};

enum class PortWatchState : u8 {
    Empty,     // nothing connected
    Settling,  // connected, waiting for the debounce time to pass
    Due,       // stable; the device is waiting to be brought up
    Attached,  // brought up; the driver holds its resources
    Idle       // connected but not ours, rejected or failed: wait
};

enum class PortWatchAction : u8 {
    None,
    Attach,  // bring the device up; answer with attached() or rejected()
    Detach   // the device left: free what the driver holds of it
};

struct PortWatch {
    PortWatchState state = PortWatchState::Empty;
    u64 since_us = 0;

    // Sets the state the boot's scan left the port in: a device the driver
    // configured is Attached, any other connected device waits for a
    // disconnect before it is looked at.
    void prime(bool connected, bool has_device) {
        since_us = 0;
        if (has_device) {
            state = PortWatchState::Attached;
        } else {
            state = connected ? PortWatchState::Idle : PortWatchState::Empty;
        }
    }

    // Takes one sample at now_us and says what is to be done. Attach comes
    // again at every step until attached() or rejected() answers it, so a
    // caller busy with another device may leave it for a later step.
    PortWatchAction step(const PortSample& sample, u64 now_us) {
        if (state == PortWatchState::Attached && (sample.changed || !sample.connected)) {
            // Whatever the port holds now is a new connection.
            settle(sample.connected && sample.ours, now_us);
            return PortWatchAction::Detach;
        }
        if (!sample.ours || sample.overcurrent) {
            state = sample.connected ? PortWatchState::Idle : PortWatchState::Empty;
            return PortWatchAction::None;
        }
        if (sample.changed) {
            settle(sample.connected, now_us);
            return PortWatchAction::None;
        }
        if (!sample.connected) {
            state = PortWatchState::Empty;
            return PortWatchAction::None;
        }
        switch (state) {
        case PortWatchState::Empty:
            // A connection whose change bit was taken by someone else.
            settle(true, now_us);
            return PortWatchAction::None;
        case PortWatchState::Settling:
            if (now_us - since_us < kUsbPortDebounceUs) {
                return PortWatchAction::None;
            }
            state = PortWatchState::Due;
            return PortWatchAction::Attach;
        case PortWatchState::Due:
            return PortWatchAction::Attach;
        case PortWatchState::Attached:
        case PortWatchState::Idle:
            return PortWatchAction::None;
        }
        return PortWatchAction::None;
    }

    // The device is up and the driver holds it until a Detach.
    void attached() { state = PortWatchState::Attached; }

    // The device is no mass storage device, or failed: it waits for a
    // disconnect. The driver holds nothing of it.
    void rejected() { state = PortWatchState::Idle; }

private:
    void settle(bool connected, u64 now_us) {
        state = connected ? PortWatchState::Settling : PortWatchState::Empty;
        since_us = now_us;
    }
};

}
