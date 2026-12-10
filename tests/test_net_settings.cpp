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
#include "net/net_settings.hpp"

#include <initializer_list>
#include <string>

using namespace hombre::net;
using hombre::settings::get;
using hombre::settings::set;
using hombre::settings::Text;
using hombre::u32;

namespace {

std::string body(const Text& text) { return std::string(text.data, text.length); }

void check_equal(const NetSettings& a, const NetSettings& b) {
    CHECK_EQ(a.wired.enabled, b.wired.enabled);
    CHECK(a.wired.mode == b.wired.mode);
    CHECK_EQ(a.wired.address, b.wired.address);
    CHECK_EQ(a.wired.netmask, b.wired.netmask);
    CHECK_EQ(a.wired.gateway, b.wired.gateway);
    CHECK_EQ(a.wired.dns, b.wired.dns);
}

void empty_text_gives_defaults() {
    const Text text;
    NetSettings settings;
    load_settings(text, settings);
    CHECK(settings.wired.enabled);
    CHECK(settings.wired.mode == AddressMode::Automatic);
    CHECK_EQ(settings.wired.address, 0u);
    CHECK_EQ(settings.wired.netmask, 0u);
    CHECK_EQ(settings.wired.gateway, 0u);
    CHECK_EQ(settings.wired.dns, 0u);
}

void manual_values_load() {
    Text text;
    CHECK(set(text, "wired.enabled", "on"));
    CHECK(set(text, "wired.mode", "manual"));
    CHECK(set(text, "wired.address", "10.0.2.50"));
    CHECK(set(text, "wired.netmask", "255.255.255.0"));
    CHECK(set(text, "wired.gateway", "10.0.2.2"));
    CHECK(set(text, "wired.dns", "10.0.2.3"));
    NetSettings settings;
    load_settings(text, settings);
    CHECK(settings.wired.enabled);
    CHECK(settings.wired.mode == AddressMode::Manual);
    CHECK_EQ(settings.wired.address, 0x0A000232u);
    CHECK_EQ(settings.wired.netmask, 0xFFFFFF00u);
    CHECK_EQ(settings.wired.gateway, 0x0A000202u);
    CHECK_EQ(settings.wired.dns, 0x0A000203u);
}

void off_loads() {
    Text text;
    CHECK(set(text, "wired.enabled", "off"));
    NetSettings settings;
    load_settings(text, settings);
    CHECK(!settings.wired.enabled);
}

void bad_values_fall_back() {
    Text manual;
    CHECK(set(manual, "wired.mode", "manual"));
    CHECK(set(manual, "wired.address", "300.1.1.1"));
    NetSettings settings;
    load_settings(manual, settings);
    CHECK(settings.wired.enabled);
    CHECK(settings.wired.mode == AddressMode::Automatic);
    CHECK_EQ(settings.wired.address, 0u);

    Text dhcp;
    CHECK(set(dhcp, "wired.mode", "dhcp"));
    load_settings(dhcp, settings);
    CHECK(settings.wired.mode == AddressMode::Automatic);

    Text yes;
    CHECK(set(yes, "wired.enabled", "yes"));
    load_settings(yes, settings);
    CHECK(settings.wired.enabled);
}

NetSettings manual_example() {
    NetSettings settings;
    settings.wired.enabled = true;
    settings.wired.mode = AddressMode::Manual;
    settings.wired.address = 0x0A000232u;
    settings.wired.netmask = 0xFFFFFF00u;
    settings.wired.gateway = 0x0A000202u;
    settings.wired.dns = 0x0A000203u;
    return settings;
}

void store_writes_six_keys() {
    Text text;
    CHECK(store_settings(manual_example(), text));
    CHECK(body(text) == "wired.enabled=on\nwired.mode=manual\nwired.address=10.0.2.50\n"
                        "wired.netmask=255.255.255.0\nwired.gateway=10.0.2.2\n"
                        "wired.dns=10.0.2.3\n");
}

void store_keeps_other_lines() {
    Text text;
    CHECK(set(text, "link.peer", "abc"));
    CHECK(store_settings(manual_example(), text));
    char peer[16];
    CHECK(get(text, "link.peer", peer, sizeof(peer)));
    CHECK(std::string(peer) == "abc");
}

void round_trips() {
    for (const NetSettings& original : {NetSettings{}, manual_example()}) {
        Text text;
        CHECK(store_settings(original, text));
        NetSettings loaded;
        load_settings(text, loaded);
        check_equal(loaded, original);
    }
}

}

int main() {
    empty_text_gives_defaults();
    manual_values_load();
    off_loads();
    bad_values_fall_back();
    store_writes_six_keys();
    store_keeps_other_lines();
    round_trips();
    return check::finish("test_net_settings");
}
