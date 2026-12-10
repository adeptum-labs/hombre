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
#include "crypto/pbkdf2.hpp"
#include "net/net_settings.hpp"
#include "net/wifi_station.hpp"

#include <initializer_list>
#include <string>

using namespace hombre::net;
using hombre::settings::get;
using hombre::settings::set;
using hombre::settings::Text;
using hombre::u32;
using hombre::u8;

namespace {

std::string body(const Text& text) { return std::string(text.data, text.length); }

std::string hex(const u8* bytes, u32 count) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string out;
    for (u32 i = 0; i < count; ++i) {
        out.push_back(digits[bytes[i] >> 4]);
        out.push_back(digits[bytes[i] & 0x0F]);
    }
    return out;
}

wifi::Ssid make_ssid(const u8* bytes, u32 length) {
    wifi::Ssid ssid;
    for (u32 i = 0; i < length && i < wifi::kSsidBytes; ++i) ssid.bytes[i] = bytes[i];
    ssid.length = static_cast<u8>(length);
    return ssid;
}

void derive_psk(const char* passphrase, const wifi::Ssid& ssid, u8 (&psk)[32]) {
    u32 length = 0;
    while (passphrase[length] != '\0') ++length;
    hombre::crypto::pbkdf2_sha1(reinterpret_cast<const u8*>(passphrase), length, ssid.bytes,
                               ssid.length, hombre::crypto::kWpaPskIterations, psk, sizeof psk);
}

void check_iface_equal(const IfaceSettings& a, const IfaceSettings& b) {
    CHECK_EQ(a.enabled, b.enabled);
    CHECK(a.mode == b.mode);
    CHECK_EQ(a.address, b.address);
    CHECK_EQ(a.netmask, b.netmask);
    CHECK_EQ(a.gateway, b.gateway);
    CHECK_EQ(a.dns, b.dns);
}

void check_equal(const NetSettings& a, const NetSettings& b) {
    check_iface_equal(a.wired, b.wired);
    check_iface_equal(a.wifi, b.wifi);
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

void wired_only_file_has_wifi_on_automatic() {
    Text text;
    CHECK(set(text, "wired.mode", "manual"));
    NetSettings settings;
    load_settings(text, settings);
    CHECK(settings.wifi.enabled);
    CHECK(settings.wifi.mode == AddressMode::Automatic);
}

void wifi_interface_values_load() {
    Text text;
    CHECK(set(text, "wifi.enabled", "off"));
    CHECK(set(text, "wifi.mode", "manual"));
    CHECK(set(text, "wifi.address", "192.168.1.50"));
    CHECK(set(text, "wifi.netmask", "255.255.255.0"));
    CHECK(set(text, "wifi.gateway", "192.168.1.1"));
    CHECK(set(text, "wifi.dns", "192.168.1.53"));
    NetSettings settings;
    load_settings(text, settings);
    CHECK(!settings.wifi.enabled);
    CHECK(settings.wifi.mode == AddressMode::Manual);
    CHECK_EQ(settings.wifi.address, 0xC0A80132u);
    CHECK_EQ(settings.wifi.netmask, 0xFFFFFF00u);
    CHECK_EQ(settings.wifi.gateway, 0xC0A80101u);
    CHECK_EQ(settings.wifi.dns, 0xC0A80135u);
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

NetSettings wifi_example() {
    NetSettings settings;
    settings.wifi.enabled = false;
    settings.wifi.mode = AddressMode::Manual;
    settings.wifi.address = 0x0A000A05u;
    settings.wifi.netmask = 0xFFFFFF00u;
    settings.wifi.gateway = 0x0A000A01u;
    settings.wifi.dns = 0x0A000A02u;
    return settings;
}

void store_writes_every_key() {
    Text text;
    CHECK(store_settings(manual_example(), text));
    CHECK(body(text) == "wired.enabled=on\nwired.mode=manual\nwired.address=10.0.2.50\n"
                        "wired.netmask=255.255.255.0\nwired.gateway=10.0.2.2\n"
                        "wired.dns=10.0.2.3\n"
                        "wifi.enabled=on\nwifi.mode=automatic\nwifi.address=0.0.0.0\n"
                        "wifi.netmask=0.0.0.0\nwifi.gateway=0.0.0.0\nwifi.dns=0.0.0.0\n");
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
    for (const NetSettings& original : {NetSettings{}, manual_example(), wifi_example()}) {
        Text text;
        CHECK(store_settings(original, text));
        NetSettings loaded;
        load_settings(text, loaded);
        check_equal(loaded, original);
    }
}

void network_round_trips() {
    const u8 ssid_bytes[] = {0x00, 0xFF, 0x41};
    wifi::SavedNetwork network;
    network.ssid = make_ssid(ssid_bytes, sizeof(ssid_bytes));
    network.security = wifi::Security::Wpa2Psk;
    network.has_psk = true;
    for (u32 i = 0; i < 32; ++i) network.psk[i] = static_cast<u8>(0xA0 + i);

    Text text;
    CHECK(store_wifi_network(network, text));
    char value[80];
    CHECK(get(text, "wifi.ssid", value, sizeof(value)));
    CHECK(std::string(value) == "00ff41");
    CHECK(get(text, "wifi.security", value, sizeof(value)));
    CHECK(std::string(value) == "wpa2");

    wifi::SavedNetwork loaded;
    load_wifi_network(text, loaded);
    CHECK_EQ(loaded.ssid.length, network.ssid.length);
    const u32 ssid_length = network.ssid.length;
    for (u32 i = 0; i < ssid_length; ++i)
        CHECK_EQ(loaded.ssid.bytes[i], network.ssid.bytes[i]);
    CHECK(loaded.security == wifi::Security::Wpa2Psk);
    CHECK(loaded.has_psk);
    for (u32 i = 0; i < 32; ++i) CHECK_EQ(loaded.psk[i], network.psk[i]);
}

void bad_ssid_hex_means_no_network() {
    wifi::SavedNetwork loaded;
    const std::string too_long(66, 'a');  // 33 bytes
    Text long_text;
    CHECK(set(long_text, "wifi.ssid", too_long.c_str()));
    load_wifi_network(long_text, loaded);
    CHECK_EQ(loaded.ssid.length, u8{0});

    Text odd_text;
    CHECK(set(odd_text, "wifi.ssid", "00f"));
    load_wifi_network(odd_text, loaded);
    CHECK_EQ(loaded.ssid.length, u8{0});
}

void wpa2_with_a_bad_psk_has_no_key() {
    Text text;
    CHECK(set(text, "wifi.ssid", "00ff41"));
    CHECK(set(text, "wifi.security", "wpa2"));
    const std::string short_psk(63, 'a');
    CHECK(set(text, "wifi.psk", short_psk.c_str()));
    wifi::SavedNetwork loaded;
    load_wifi_network(text, loaded);
    CHECK(loaded.security == wifi::Security::Wpa2Psk);
    CHECK(!loaded.has_psk);
}

void open_network_ignores_a_psk() {
    Text text;
    CHECK(set(text, "wifi.ssid", "00ff41"));
    CHECK(set(text, "wifi.security", "open"));
    const std::string psk_hex(64, 'a');
    CHECK(set(text, "wifi.psk", psk_hex.c_str()));
    wifi::SavedNetwork loaded;
    load_wifi_network(text, loaded);
    CHECK(loaded.security == wifi::Security::Open);
    CHECK(!loaded.has_psk);
}

void empty_ssid_removes_the_network_keys() {
    Text text;
    CHECK(set(text, "wifi.ssid", "00ff41"));
    CHECK(set(text, "wifi.security", "wpa2"));
    const std::string psk_hex(64, 'a');
    CHECK(set(text, "wifi.psk", psk_hex.c_str()));
    CHECK(set(text, "wired.mode", "manual"));
    CHECK(store_wifi_network(wifi::SavedNetwork{}, text));
    char value[80];
    CHECK(!get(text, "wifi.ssid", value, sizeof(value)));
    CHECK(!get(text, "wifi.security", value, sizeof(value)));
    CHECK(!get(text, "wifi.psk", value, sizeof(value)));
    CHECK(get(text, "wired.mode", value, sizeof(value)));
    CHECK(std::string(value) == "manual");
}

void only_the_derived_key_reaches_the_file() {
    const char* passphrase = "correct horse battery";
    const u8 ssid_bytes[] = {'H', 'o', 'm', 'b', 'r', 'e'};
    wifi::SavedNetwork network;
    network.ssid = make_ssid(ssid_bytes, sizeof(ssid_bytes));
    network.security = wifi::Security::Wpa2Psk;
    network.has_psk = true;
    derive_psk(passphrase, network.ssid, network.psk);

    Text text;
    CHECK(store_wifi_network(network, text));
    const std::string stored = body(text);
    CHECK(stored.find(passphrase) == std::string::npos);
    CHECK(stored.find(hex(network.psk, 32)) != std::string::npos);
}

}

int main() {
    empty_text_gives_defaults();
    manual_values_load();
    off_loads();
    wired_only_file_has_wifi_on_automatic();
    wifi_interface_values_load();
    bad_values_fall_back();
    store_writes_every_key();
    store_keeps_other_lines();
    round_trips();
    network_round_trips();
    bad_ssid_hex_means_no_network();
    wpa2_with_a_bad_psk_has_no_key();
    open_network_ignores_a_psk();
    empty_ssid_removes_the_network_keys();
    only_the_derived_key_reaches_the_file();
    return check::finish("test_net_settings");
}
