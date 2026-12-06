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


#include "check.hpp"
#include "usb_port_watch.hpp"

using namespace hombre;

namespace {

constexpr PortSample kEmpty{false, false, true, false};
constexpr PortSample kConnect{true, true, true, false};
constexpr PortSample kConnected{true, false, true, false};
constexpr PortSample kDisconnect{false, true, true, false};

void attach_after_debounce() {
    PortWatch watch;
    CHECK(watch.step(kEmpty, 0) == PortWatchAction::None);
    CHECK(watch.step(kConnect, 1000) == PortWatchAction::None);
    CHECK(watch.state == PortWatchState::Settling);
    CHECK(watch.step(kConnected, 1000 + kUsbPortDebounceUs - 1) == PortWatchAction::None);
    CHECK(watch.step(kConnected, 1000 + kUsbPortDebounceUs) == PortWatchAction::Attach);
    // A caller busy elsewhere is asked again.
    CHECK(watch.step(kConnected, 1000 + kUsbPortDebounceUs + 5) == PortWatchAction::Attach);
    watch.attached();
    CHECK(watch.state == PortWatchState::Attached);
    CHECK(watch.step(kConnected, 500000) == PortWatchAction::None);
    CHECK(watch.step(kDisconnect, 600000) == PortWatchAction::Detach);
    CHECK(watch.state == PortWatchState::Empty);
    CHECK(watch.step(kEmpty, 700000) == PortWatchAction::None);
}

// A bounce while settling starts the debounce time again.
void bounce_restarts_debounce() {
    PortWatch watch;
    watch.step(kConnect, 0);
    CHECK(watch.step(kConnect, 60000) == PortWatchAction::None);
    CHECK(watch.step(kConnected, 120000) == PortWatchAction::None);
    CHECK(watch.step(kConnected, 160000) == PortWatchAction::Attach);
    // Pulled out before it was brought up: nothing to free.
    PortWatch gone;
    gone.step(kConnect, 0);
    CHECK(gone.step(kEmpty, 50000) == PortWatchAction::None);
    CHECK(gone.state == PortWatchState::Empty);
    CHECK(gone.step(kEmpty, 500000) == PortWatchAction::None);
}

// A rejected device is not tried again until its port goes through a
// disconnect or a connect change.
void rejected_waits_for_disconnect() {
    PortWatch watch;
    watch.step(kConnect, 0);
    CHECK(watch.step(kConnected, kUsbPortDebounceUs) == PortWatchAction::Attach);
    watch.rejected();
    for (u64 t = 1; t < 50; ++t) {
        CHECK(watch.step(kConnected, kUsbPortDebounceUs + t * 100000) == PortWatchAction::None);
    }
    CHECK(watch.step(kDisconnect, 10000000) == PortWatchAction::None);
    CHECK(watch.step(kConnect, 10100000) == PortWatchAction::None);
    CHECK(watch.step(kConnected, 10100000 + kUsbPortDebounceUs) == PortWatchAction::Attach);
    // A connect change with the device still there also counts.
    watch.rejected();
    CHECK(watch.step(kConnect, 20000000) == PortWatchAction::None);
    CHECK(watch.step(kConnected, 20000000 + kUsbPortDebounceUs) == PortWatchAction::Attach);
}

// Out and in again between two samples: the old device is let go and the
// new one settles.
void replug_between_samples() {
    PortWatch watch;
    watch.prime(true, true);
    CHECK(watch.state == PortWatchState::Attached);
    CHECK(watch.step(kConnect, 1000) == PortWatchAction::Detach);
    CHECK(watch.state == PortWatchState::Settling);
    CHECK(watch.step(kConnected, 1000 + kUsbPortDebounceUs) == PortWatchAction::Attach);
}

// Ports the boot's scan left a device on that is not the watch's wait for a
// disconnect; one with nothing on it is Empty.
void prime_states() {
    PortWatch idle;
    idle.prime(true, false);
    CHECK(idle.state == PortWatchState::Idle);
    CHECK(idle.step(kConnected, 1000000) == PortWatchAction::None);
    CHECK(idle.step(kEmpty, 2000000) == PortWatchAction::None);
    CHECK(idle.state == PortWatchState::Empty);
    PortWatch empty;
    empty.prime(false, false);
    CHECK(empty.state == PortWatchState::Empty);
}

// A port that is not ours is never brought up, whatever it shows.
void foreign_port() {
    PortWatch watch;
    const PortSample keyboard{true, true, false, false};
    for (u64 t = 0; t < 10; ++t) {
        CHECK(watch.step(keyboard, t * 100000) == PortWatchAction::None);
    }
    CHECK(watch.state == PortWatchState::Idle);
    CHECK(watch.step(PortSample{false, true, false, false}, 2000000) == PortWatchAction::None);
    CHECK(watch.state == PortWatchState::Empty);
    // Once the port is ours again a new device is looked at.
    CHECK(watch.step(kConnect, 3000000) == PortWatchAction::None);
    CHECK(watch.step(kConnected, 3000000 + kUsbPortDebounceUs) == PortWatchAction::Attach);
}

// Nothing is brought up on a port in over-current; once it is over, the
// device settles again.
void overcurrent_port() {
    PortWatch watch;
    const PortSample hot{true, true, true, true};
    CHECK(watch.step(hot, 0) == PortWatchAction::None);
    CHECK(watch.step(PortSample{true, false, true, true}, 500000) == PortWatchAction::None);
    CHECK(watch.state == PortWatchState::Idle);
    CHECK(watch.step(kConnect, 1000000) == PortWatchAction::None);
    CHECK(watch.step(kConnected, 1000000 + kUsbPortDebounceUs) == PortWatchAction::Attach);
}

// A connection whose change bit someone else cleared still settles.
void missed_change() {
    PortWatch watch;
    CHECK(watch.step(kConnected, 0) == PortWatchAction::None);
    CHECK(watch.state == PortWatchState::Settling);
    CHECK(watch.step(kConnected, kUsbPortDebounceUs) == PortWatchAction::Attach);
}

}

int main() {
    attach_after_debounce();
    bounce_restarts_debounce();
    rejected_waits_for_disconnect();
    replug_between_samples();
    prime_states();
    foreign_port();
    missed_change();
    overcurrent_port();
    return check::finish("test_usb_port_watch");
}
