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
#include "devlink/system_want.hpp"

using namespace hombre;
using namespace hombre::devlink;

namespace {

void nothing_is_wanted_until_asked() {
    SystemWant want;
    CHECK(!want.wanted());
    want.expire(100000);
    want.released(1);
    CHECK(!want.wanted());
}

void an_ask_is_kept_and_logged_once_per_connection() {
    SystemWant want;
    CHECK(want.ask(1, 1000, false) == SystemWant::Ask::First);
    CHECK(want.wanted());
    CHECK(want.ask(1, 2000, false) == SystemWant::Ask::Again);
    CHECK(want.wanted());
    want.released(1);
    CHECK(!want.wanted());
    CHECK(want.ask(2, 3000, false) == SystemWant::Ask::First);
    CHECK(want.wanted());
}

void an_ask_lapses_unless_it_is_repeated() {
    SystemWant want;
    want.ask(1, 1000, false);
    want.expire(1000 + kSystemWantMs - 1);
    CHECK(want.wanted());
    want.expire(1000 + kSystemWantMs);
    CHECK(!want.wanted());

    // A repeat every second keeps it for as long as the PC waits.
    want.ask(2, 10000, false);
    for (u64 now = 11000; now <= 20000; now += 1000) {
        want.expire(now);
        CHECK(want.wanted());
        CHECK(want.ask(2, now, false) == SystemWant::Ask::Again);
    }
    want.expire(20000 + kSystemWantMs);
    CHECK(!want.wanted());
}

void an_ask_ends_with_its_connection() {
    SystemWant want;
    want.ask(3, 0, false);
    want.released(2);
    CHECK(want.wanted());
    want.released(3);
    CHECK(!want.wanted());
    // The ask stays gone: only a new ask brings it back.
    want.expire(1);
    CHECK(!want.wanted());
}

void nothing_is_kept_while_the_monitor_is_open() {
    SystemWant want;
    CHECK(want.ask(1, 0, true) == SystemWant::Ask::Covered);
    CHECK(!want.wanted());
    CHECK(want.ask(1, 1000, true) == SystemWant::Ask::Covered);
    CHECK(!want.wanted());
    // Closed: the next repeat of the same connection is kept, and logged.
    CHECK(want.ask(1, 2000, false) == SystemWant::Ask::First);
    CHECK(want.wanted());
}

void a_monitor_opened_after_the_ask_drops_it() {
    SystemWant want;
    want.ask(1, 0, false);
    CHECK(want.ask(1, 1000, true) == SystemWant::Ask::Covered);
    CHECK(!want.wanted());
    // Closing the monitor does not bring it back by itself.
    want.expire(1500);
    CHECK(!want.wanted());
}

void a_stale_ask_does_not_start_a_later_boot() {
    // The monitor was open, the PC gave up: nothing was kept, and the
    // monitor closing minutes later finds nothing.
    SystemWant want;
    want.ask(1, 0, true);
    want.ask(1, 1000, true);
    want.released(1);
    want.expire(300000);
    CHECK(!want.wanted());
}

void clear_drops_any_ask() {
    SystemWant want;
    want.ask(4, 0, false);
    want.clear();
    CHECK(!want.wanted());
}

}

int main() {
    nothing_is_wanted_until_asked();
    an_ask_is_kept_and_logged_once_per_connection();
    an_ask_lapses_unless_it_is_repeated();
    an_ask_ends_with_its_connection();
    nothing_is_kept_while_the_monitor_is_open();
    a_monitor_opened_after_the_ask_drops_it();
    a_stale_ask_does_not_start_a_later_boot();
    clear_drops_any_ask();
    return check::finish("test_devlink_system_want");
}
