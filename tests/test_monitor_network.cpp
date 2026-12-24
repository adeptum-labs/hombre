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
#include "monitor/bitmap_surface.hpp"
#include "monitor/monitor_paint.hpp"
#include "monitor/monitor_snapshot.hpp"
#include "monitor/monitor_ui.hpp"

#include <array>
#include <cstdio>
#include <string>
#include <vector>

using namespace hombre;

namespace hombre {

struct NetworkPageTest {
    static bool password_clear(const NetworkPage& page) {
        for (usize i = 0; i < sizeof page.password_; ++i) {
            if (page.password_[i] != '\0') {
                return false;
            }
        }
        return true;
    }
};

struct MonitorUiTest {
    static NetworkPage& page(MonitorUi& ui) { return ui.network_; }
};

}

namespace {

constexpr u8 kUsageOne = 0x1E;
constexpr u8 kUsageTwo = 0x1F;
constexpr u8 kUsageThree = 0x20;
constexpr u8 kUsageA = 0x04;
constexpr u8 kUsageD = 0x07;
constexpr u8 kUsageI = 0x0C;
constexpr u8 kUsageL = 0x0F;
constexpr u8 kUsageN = 0x11;
constexpr u8 kUsageO = 0x12;
constexpr u8 kUsageP = 0x13;
constexpr u8 kUsageR = 0x15;
constexpr u8 kUsageW = 0x1A;
constexpr u8 kUsageY = 0x1C;
constexpr u8 kUsageEnter = 0x28;
constexpr u8 kUsageEscape = 0x29;
constexpr u8 kUsageBackspace = 0x2A;
constexpr u8 kUsageTab = 0x2B;
constexpr u8 kUsageSpace = 0x2C;
constexpr u8 kUsageDot = 0x37;
constexpr u8 kUsageDown = 0x51;
constexpr u8 kUsageUp = 0x52;

std::array<u8, 8> report(u8 usage) {
    std::array<u8, 8> bytes{};
    bytes[2] = usage;
    return bytes;
}

MonitorRequest press(MonitorUi& ui, const MonitorSnapshot& snapshot, u8 usage) {
    const std::array<u8, 8> down = report(usage);
    const MonitorRequest request = ui.key_report(down.data(), snapshot);
    const std::array<u8, 8> released{};
    ui.key_report(released.data(), snapshot);
    return request;
}

u8 usage_of(char c) {
    if (c == '.') {
        return kUsageDot;
    }
    if (c == ' ') {
        return kUsageSpace;
    }
    if (c == '0') {
        return 0x27;
    }
    if (c >= '1' && c <= '9') {
        return static_cast<u8>(kUsageOne + (c - '1'));
    }
    return static_cast<u8>(kUsageA + (c - 'a'));
}

void type(MonitorUi& ui, const MonitorSnapshot& snapshot, const char* text) {
    for (u32 i = 0; text[i] != '\0'; ++i) {
        CHECK(press(ui, snapshot, usage_of(text[i])).op == MonitorOp::None);
    }
}

template <usize N>
void set_text(char (&destination)[N], const char* text) {
    usize i = 0;
    for (; i + 1 < N && text[i] != '\0'; ++i) {
        destination[i] = text[i];
    }
    destination[i] = '\0';
}

std::string trimmed_text(const char* text) {
    std::string trimmed(text);
    while (!trimmed.empty() && trimmed.back() == ' ') {
        trimmed.pop_back();
    }
    return trimmed;
}

u32 parts_with_text(const MonitorView& view, const char* text) {
    const std::string wanted = trimmed_text(text);
    u32 found = 0;
    for (u32 i = 0; i < view.count; ++i) {
        found += trimmed_text(view.parts[i].text) == wanted;
    }
    return found;
}

net::wifi::Ssid ssid_of(const char* text) {
    net::wifi::Ssid ssid;
    u32 length = 0;
    for (; text[length] != '\0' && length < net::wifi::kSsidBytes; ++length) {
        ssid.bytes[length] = static_cast<u8>(text[length]);
    }
    ssid.length = static_cast<u8>(length);
    return ssid;
}

std::string ssid_text(const net::wifi::Ssid& ssid) {
    char text[net::wifi::kSsidBytes + 1];
    net::wifi::format_ssid(ssid, text);
    return std::string(text);
}

void add_network(MonitorSnapshot& snapshot, const char* name, i8 signal, u8 channel,
                 net::wifi::Security security) {
    const u32 index = snapshot.network.network_count;
    net::wifi::ScanEntry& entry = snapshot.network.networks[index];
    entry.ssid = ssid_of(name);
    entry.signal_dbm = signal;
    entry.channel = channel;
    entry.security = security;
    ++snapshot.network.network_count;
}

MonitorSnapshot sample_snapshot() {
    MonitorSnapshot snapshot;
    snapshot.network.wired.state = net::IfaceState::Up;
    set_text(snapshot.network.wired.card, "virtio-net");
    const u8 mac[net::kMacBytes] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
    for (u32 i = 0; i < net::kMacBytes; ++i) {
        snapshot.network.wired.mac[i] = mac[i];
    }
    snapshot.network.wired.link = net::LinkStatus{true, 1000, true};
    snapshot.network.wired.address = 0x0A00020Fu;
    snapshot.network.wired.netmask = 0xFFFFFF00u;
    snapshot.network.wired.gateway = 0x0A000202u;
    snapshot.network.wired.dns = 0x0A000203u;
    snapshot.network.wired.gateway_answers = true;

    snapshot.network.wifi.state = net::IfaceState::Up;
    set_text(snapshot.network.wifi.card, "Intel 4965AGN");
    const u8 wifi_mac[net::kMacBytes] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x57};
    for (u32 i = 0; i < net::kMacBytes; ++i) {
        snapshot.network.wifi.mac[i] = wifi_mac[i];
    }
    snapshot.network.wifi.address = 0x0A000210u;
    snapshot.network.wifi.netmask = 0xFFFFFF00u;
    snapshot.network.wifi.gateway = 0x0A000202u;
    snapshot.network.wifi.gateway_answers = true;

    net::wifi::WifiStatus& radio = snapshot.network.wifi_radio;
    radio.state = net::wifi::WifiState::Connected;
    set_text(radio.card, "Intel 4965AGN");
    for (u32 i = 0; i < net::kMacBytes; ++i) {
        radio.mac[i] = wifi_mac[i];
    }
    radio.network = ssid_of("TestNet");
    radio.channel = 6;
    radio.signal_dbm = -42;
    set_text(snapshot.network.wifi_lines[0], "wifi: line one");
    set_text(snapshot.network.wifi_lines[1], "wifi: line two");
    set_text(snapshot.network.wifi_lines[2], "wifi: line three");
    return snapshot;
}

struct Rig {
    MonitorSnapshot snapshot = sample_snapshot();
    MonitorView view;
    MonitorUi ui;

    Rig() { ui.reset(); }

    void layout() { ui.layout(snapshot, view); }

    void open_network() {
        press(ui, snapshot, kUsageThree);
        layout();
    }

    void open_panel() {
        press(ui, snapshot, kUsageN);
        layout();
    }

    void open_devlink() {
        press(ui, snapshot, kUsageD);
        layout();
    }
};

MonitorRequest click(Rig& rig, MonitorAction action, u32 index = 0) {
    rig.layout();
    const MonitorPart* part = rig.view.find(action, index);
    CHECK(part != nullptr);
    if (part == nullptr) {
        return MonitorRequest{};
    }
    const i32 x = (part->box.x0 + part->box.x1) / 2;
    const i32 y = (part->box.y0 + part->box.y1) / 2;
    const MonitorRequest pressed =
        rig.ui.mouse(MonitorMouse{x, y, 1, 0, 0}, rig.snapshot, rig.view);
    const MonitorRequest released =
        rig.ui.mouse(MonitorMouse{x, y, 0, 0, 1}, rig.snapshot, rig.view);
    return pressed.op != MonitorOp::None ? pressed : released;
}

void three_selects_the_network_tab() {
    Rig rig;
    CHECK(rig.ui.tab() == MonitorUi::Tab::Monitor);
    CHECK(press(rig.ui, rig.snapshot, kUsageThree).op == MonitorOp::None);
    CHECK(rig.ui.tab() == MonitorUi::Tab::Network);
    rig.layout();

    const Rect boxes[5] = {{199, 12, 321, 24}, {322, 12, 405, 24}, {406, 12, 481, 24},
                           {482, 12, 565, 24}, {566, 12, 626, 24}};
    const char* texts[5] = {"System Monitor", "Settings", "Network", "Hardware", "Disks"};
    for (u32 i = 0; i < 5; ++i) {
        const MonitorPart* part = rig.view.find(MonitorAction::Tab, i);
        CHECK(part != nullptr);
        if (part == nullptr) {
            continue;
        }
        CHECK(part->kind == MonitorPartKind::Tab);
        CHECK_EQ(part->box.x0, boxes[i].x0);
        CHECK_EQ(part->box.y0, boxes[i].y0);
        CHECK_EQ(part->box.x1, boxes[i].x1);
        CHECK_EQ(part->box.y1, boxes[i].y1);
        CHECK(std::string(part->text) == texts[i]);
        CHECK_EQ(part->selected, i == 2);
    }
    CHECK(rig.view.find(MonitorAction::Tab, 5) == nullptr);
}

void no_card_says_so() {
    Rig rig;
    rig.snapshot.network.wired.state = net::IfaceState::NoCard;
    rig.open_network();
    CHECK_EQ(parts_with_text(rig.view, "No wired network card found."), 1u);
    const MonitorPart* toggle = rig.view.find(MonitorAction::NetToggle);
    CHECK(toggle != nullptr);
    CHECK(toggle->disabled);
    CHECK(std::string(toggle->text) == "On");
    CHECK(press(rig.ui, rig.snapshot, kUsageO).op == MonitorOp::None);
}

void connected_shows_the_address() {
    Rig rig;
    rig.open_network();
    CHECK_EQ(parts_with_text(rig.view, "Connected   10.0.2.15   gateway answers"), 1u);
    CHECK_EQ(parts_with_text(rig.view,
                             "virtio-net   52:54:00:12:34:56   1000 Mbit/s full duplex"),
             1u);
    const char* texts[4] = {"10.0.2.15", "255.255.255.0", "10.0.2.2", "10.0.2.3"};
    for (u32 i = 0; i < 4; ++i) {
        const MonitorPart* field = rig.view.find(MonitorAction::NetField, i);
        CHECK(field != nullptr);
        if (field == nullptr) {
            continue;
        }
        CHECK(field->kind == MonitorPartKind::Field);
        CHECK(std::string(field->text) == texts[i]);
        CHECK(field->disabled);
        CHECK(!field->selected);
    }
}

void o_switches_off_and_on() {
    Rig rig;
    rig.snapshot.network.wired_settings.mode = net::AddressMode::Manual;
    rig.snapshot.network.wired_settings.address = 0x0A00020Fu;
    rig.snapshot.network.wired_settings.netmask = 0xFFFFFF00u;
    rig.open_network();

    MonitorRequest request = press(rig.ui, rig.snapshot, kUsageO);
    CHECK(request.op == MonitorOp::SetNetwork);
    CHECK_EQ(request.iface, 0u);
    CHECK(!request.net.enabled);
    CHECK(request.net.mode == net::AddressMode::Manual);

    rig.snapshot.network.wired_settings.enabled = false;
    request = press(rig.ui, rig.snapshot, kUsageO);
    CHECK(request.op == MonitorOp::SetNetwork);
    CHECK(request.net.enabled);
    CHECK(request.net.mode == net::AddressMode::Manual);
}

void a_and_apply_send_manual_values() {
    Rig rig;
    rig.open_network();
    CHECK(press(rig.ui, rig.snapshot, kUsageA).op == MonitorOp::None);
    type(rig.ui, rig.snapshot, "10.0.2.50");
    CHECK(press(rig.ui, rig.snapshot, kUsageTab).op == MonitorOp::None);
    type(rig.ui, rig.snapshot, "255.255.255.0");
    CHECK(press(rig.ui, rig.snapshot, kUsageTab).op == MonitorOp::None);
    type(rig.ui, rig.snapshot, "10.0.2.2");
    CHECK(press(rig.ui, rig.snapshot, kUsageTab).op == MonitorOp::None);
    type(rig.ui, rig.snapshot, "10.0.2.3");
    CHECK(press(rig.ui, rig.snapshot, kUsageTab).op == MonitorOp::None);

    const MonitorRequest request = press(rig.ui, rig.snapshot, kUsageEnter);
    CHECK(request.op == MonitorOp::SetNetwork);
    CHECK_EQ(request.iface, 0u);
    CHECK(request.net.enabled);
    CHECK(request.net.mode == net::AddressMode::Manual);
    CHECK_EQ(request.net.address, 0x0A000232u);
    CHECK_EQ(request.net.netmask, 0xFFFFFF00u);
    CHECK_EQ(request.net.gateway, 0x0A000202u);
    CHECK_EQ(request.net.dns, 0x0A000203u);

    rig.layout();
    CHECK(rig.view.find(MonitorAction::NetApply)->disabled);
}

void a_bad_netmask_is_refused() {
    Rig rig;
    rig.open_network();
    CHECK(press(rig.ui, rig.snapshot, kUsageA).op == MonitorOp::None);
    type(rig.ui, rig.snapshot, "10.0.2.50");
    CHECK(press(rig.ui, rig.snapshot, kUsageTab).op == MonitorOp::None);
    type(rig.ui, rig.snapshot, "255.0.255.0");
    CHECK(press(rig.ui, rig.snapshot, kUsageTab).op == MonitorOp::None);
    type(rig.ui, rig.snapshot, "10.0.2.2");
    CHECK(press(rig.ui, rig.snapshot, kUsageTab).op == MonitorOp::None);
    type(rig.ui, rig.snapshot, "10.0.2.3");
    CHECK(press(rig.ui, rig.snapshot, kUsageTab).op == MonitorOp::None);

    CHECK(press(rig.ui, rig.snapshot, kUsageEnter).op == MonitorOp::None);
    rig.layout();
    CHECK_EQ(parts_with_text(rig.view, "The address, netmask or gateway is not valid."), 1u);
    CHECK(rig.view.find(MonitorAction::NetField, 1)->selected);
    CHECK(!rig.view.find(MonitorAction::NetField, 0)->selected);
}

void escape_drops_edits_then_leaves() {
    Rig rig;
    rig.open_network();
    CHECK(press(rig.ui, rig.snapshot, kUsageA).op == MonitorOp::None);
    type(rig.ui, rig.snapshot, "9");
    rig.layout();
    CHECK(rig.view.find(MonitorAction::NetField, 0)->selected);
    CHECK(std::string(rig.view.find(MonitorAction::NetField, 0)->text) == "9");

    CHECK(press(rig.ui, rig.snapshot, kUsageEscape).op == MonitorOp::None);
    CHECK(rig.ui.tab() == MonitorUi::Tab::Network);
    rig.layout();
    CHECK(!rig.view.find(MonitorAction::NetField, 0)->selected);
    CHECK(std::string(rig.view.find(MonitorAction::NetField, 0)->text) == "10.0.2.15");

    CHECK(press(rig.ui, rig.snapshot, kUsageEscape).op == MonitorOp::None);
    CHECK(rig.ui.tab() == MonitorUi::Tab::Monitor);

    Rig manual;
    manual.snapshot.network.wired_settings.mode = net::AddressMode::Manual;
    manual.snapshot.network.wired_settings.address = 0x0A000263u;
    manual.snapshot.network.wired_settings.netmask = 0xFFFFFF00u;
    manual.open_network();
    CHECK(press(manual.ui, manual.snapshot, kUsageTab).op == MonitorOp::None);
    manual.layout();
    CHECK(manual.view.find(MonitorAction::NetField, 0)->selected);
    CHECK(std::string(manual.view.find(MonitorAction::NetField, 0)->text) == "10.0.2.99");
}

void digits_go_to_the_field() {
    Rig rig;
    rig.open_network();
    CHECK(press(rig.ui, rig.snapshot, kUsageA).op == MonitorOp::None);
    rig.layout();
    CHECK(std::string(rig.view.find(MonitorAction::NetField, 0)->text) == "10.0.2.15");
    CHECK(press(rig.ui, rig.snapshot, kUsageOne).op == MonitorOp::None);
    CHECK(rig.ui.tab() == MonitorUi::Tab::Network);
    rig.layout();
    CHECK(rig.view.find(MonitorAction::NetField, 0)->selected);
    CHECK(std::string(rig.view.find(MonitorAction::NetField, 0)->text) == "1");

    CHECK(press(rig.ui, rig.snapshot, kUsageTwo).op == MonitorOp::None);
    rig.layout();
    CHECK(std::string(rig.view.find(MonitorAction::NetField, 0)->text) == "12");

    CHECK(press(rig.ui, rig.snapshot, kUsageBackspace).op == MonitorOp::None);
    rig.layout();
    CHECK(std::string(rig.view.find(MonitorAction::NetField, 0)->text) == "1");
}

void a_from_manual_goes_automatic() {
    Rig rig;
    rig.snapshot.network.wired_settings.mode = net::AddressMode::Manual;
    rig.snapshot.network.wired_settings.address = 0x0A00020Fu;
    rig.snapshot.network.wired_settings.netmask = 0xFFFFFF00u;
    rig.open_network();

    const MonitorRequest request = press(rig.ui, rig.snapshot, kUsageA);
    CHECK(request.op == MonitorOp::SetNetwork);
    CHECK_EQ(request.iface, 0u);
    CHECK(request.net.mode == net::AddressMode::Automatic);

    CHECK(press(rig.ui, rig.snapshot, kUsageEscape).op == MonitorOp::None);
    CHECK(rig.ui.tab() == MonitorUi::Tab::Monitor);
}

void clicks_work_like_keys() {
    Rig rig;
    rig.open_network();
    MonitorRequest request = click(rig, MonitorAction::NetToggle);
    CHECK(request.op == MonitorOp::SetNetwork);
    CHECK(!request.net.enabled);

    CHECK(press(rig.ui, rig.snapshot, kUsageA).op == MonitorOp::None);
    rig.layout();
    const MonitorPart* field = rig.view.find(MonitorAction::NetField, 2);
    CHECK(field != nullptr);
    const i32 x = (field->box.x0 + field->box.x1) / 2;
    const i32 y = (field->box.y0 + field->box.y1) / 2;
    rig.ui.mouse(MonitorMouse{x, y, 1, 0, 0}, rig.snapshot, rig.view);
    CHECK(rig.ui.mouse(MonitorMouse{x, y, 0, 0, 1}, rig.snapshot, rig.view).op ==
          MonitorOp::None);
    rig.layout();
    CHECK(rig.view.find(MonitorAction::NetField, 2)->selected);
    CHECK(!rig.view.find(MonitorAction::NetField, 0)->selected);

    Rig manual;
    manual.snapshot.network.wired_settings.mode = net::AddressMode::Manual;
    manual.snapshot.network.wired_settings.address = 0x0A00020Fu;
    manual.snapshot.network.wired_settings.netmask = 0xFFFFFF00u;
    manual.open_network();
    const MonitorPart* unedited = manual.view.find(MonitorAction::NetField, 2);
    CHECK(unedited != nullptr);
    const i32 mx = (unedited->box.x0 + unedited->box.x1) / 2;
    const i32 my = (unedited->box.y0 + unedited->box.y1) / 2;
    manual.ui.mouse(MonitorMouse{mx, my, 1, 0, 0}, manual.snapshot, manual.view);
    CHECK(manual.ui.mouse(MonitorMouse{mx, my, 0, 0, 1}, manual.snapshot, manual.view).op ==
          MonitorOp::None);
    manual.layout();
    CHECK(manual.view.find(MonitorAction::NetField, 2)->selected);
}

void save_texts() {
    Rig rig;
    rig.snapshot.network.saved_on_boot_volume = true;
    rig.open_network();
    CHECK_EQ(parts_with_text(rig.view, "Settings are kept on the boot medium."), 1u);

    rig.snapshot.network.saved_on_boot_volume = false;
    rig.layout();
    CHECK_EQ(parts_with_text(rig.view, "Settings last until the machine is switched off."), 1u);
    CHECK_EQ(parts_with_text(rig.view, "Saving the settings on the boot medium failed."), 0u);

    rig.snapshot.network.save_failures = 1;
    rig.layout();
    CHECK_EQ(parts_with_text(rig.view, "Saving the settings on the boot medium failed."), 1u);
    bool warning = false;
    for (u32 i = 0; i < rig.view.count; ++i) {
        if (trimmed_text(rig.view.parts[i].text) ==
            "Saving the settings on the boot medium failed.") {
            warning = rig.view.parts[i].warning;
        }
    }
    CHECK(warning);
}

void each_wifi_state_has_its_text() {
    struct Case {
        net::wifi::WifiState state;
        const char* text;
    };
    const Case cases[] = {
        {net::wifi::WifiState::NoCard, "No WiFi card found."},
        {net::wifi::WifiState::NoFirmware, "No WiFi firmware on the boot medium."},
        {net::wifi::WifiState::SwitchedOff, "The radio is off: turn on the WiFi switch."},
        {net::wifi::WifiState::Off, "Switched off."},
        {net::wifi::WifiState::Starting, "Starting the radio..."},
        {net::wifi::WifiState::CardFailed,
         "The WiFi card stopped. Press l and see HOMBRE.LOG."},
        {net::wifi::WifiState::NoNetwork, "Choose a network."},
        {net::wifi::WifiState::Deriving, "Preparing the key..."},
        {net::wifi::WifiState::Searching, "Looking for TestNet..."},
        {net::wifi::WifiState::Joining, "Joining TestNet..."},
        {net::wifi::WifiState::Handshaking, "Checking the password..."},
        {net::wifi::WifiState::WrongPassword, "TestNet did not take the password."},
        {net::wifi::WifiState::Unsupported, "TestNet uses security Hombre lacks."},
    };
    for (const Case& item : cases) {
        Rig rig;
        rig.snapshot.network.wifi_radio.state = item.state;
        rig.open_network();
        CHECK_EQ(parts_with_text(rig.view, item.text), 1u);
    }
}

void connected_wifi_shows_its_address() {
    Rig rig;
    rig.open_network();
    CHECK_EQ(parts_with_text(rig.view, "Connected   10.0.2.16   gateway answers"), 1u);
    CHECK_EQ(parts_with_text(rig.view, "10.0.2.16/24 gateway 10.0.2.2"), 1u);
    CHECK_EQ(parts_with_text(rig.view,
                             "Intel 4965AGN   52:54:00:12:34:57   -42 dBm   channel 6"),
             1u);

    rig.snapshot.network.wifi.state = net::IfaceState::Configuring;
    rig.layout();
    CHECK_EQ(parts_with_text(rig.view, "Asking for an address..."), 1u);
}

void the_wifi_lines_are_shown() {
    Rig rig;
    rig.open_network();
    CHECK_EQ(parts_with_text(rig.view, "wifi: line one"), 0u);
    CHECK_EQ(parts_with_text(rig.view, "wifi: line two"), 1u);
    CHECK_EQ(parts_with_text(rig.view, "wifi: line three"), 1u);
}

void w_switches_wifi_off_and_on() {
    Rig rig;
    rig.snapshot.network.wifi_settings.mode = net::AddressMode::Manual;
    rig.snapshot.network.wifi_settings.address = 0x0A000210u;
    rig.snapshot.network.wifi_settings.netmask = 0xFFFFFF00u;
    rig.open_network();

    MonitorRequest request = press(rig.ui, rig.snapshot, kUsageW);
    CHECK(request.op == MonitorOp::SetNetwork);
    CHECK_EQ(request.iface, 1u);
    CHECK(!request.net.enabled);
    CHECK(request.net.mode == net::AddressMode::Manual);

    rig.snapshot.network.wifi_settings.enabled = false;
    request = press(rig.ui, rig.snapshot, kUsageW);
    CHECK(request.op == MonitorOp::SetNetwork);
    CHECK(request.net.enabled);
    CHECK_EQ(request.net.address, 0x0A000210u);
}

void i_switches_the_wifi_address_mode() {
    Rig rig;
    rig.snapshot.network.wifi_settings.mode = net::AddressMode::Manual;
    rig.snapshot.network.wifi_settings.address = 0x0A000210u;
    rig.snapshot.network.wifi_settings.netmask = 0xFFFFFF00u;
    rig.open_network();

    const MonitorRequest request = press(rig.ui, rig.snapshot, kUsageI);
    CHECK(request.op == MonitorOp::SetNetwork);
    CHECK_EQ(request.iface, 1u);
    CHECK(request.net.mode == net::AddressMode::Automatic);

    rig.snapshot.network.wifi_settings.mode = net::AddressMode::Automatic;
    CHECK(press(rig.ui, rig.snapshot, kUsageI).op == MonitorOp::None);
}

void i_opens_the_wifi_address_panel() {
    Rig rig;
    rig.open_network();
    CHECK(press(rig.ui, rig.snapshot, kUsageI).op == MonitorOp::None);
    rig.layout();
    CHECK_EQ(parts_with_text(rig.view, "WIFI ADDRESS"), 1u);

    const MonitorPart* field = rig.view.find(MonitorAction::NetField, 0);
    CHECK(field != nullptr);
    if (field != nullptr) {
        CHECK(field->selected);
        CHECK(std::string(field->text) == "10.0.2.16");
    }

    type(rig.ui, rig.snapshot, "10.0.2.50");
    CHECK(press(rig.ui, rig.snapshot, kUsageTab).op == MonitorOp::None);
    type(rig.ui, rig.snapshot, "255.255.255.0");
    CHECK(press(rig.ui, rig.snapshot, kUsageTab).op == MonitorOp::None);
    type(rig.ui, rig.snapshot, "10.0.2.2");
    CHECK(press(rig.ui, rig.snapshot, kUsageTab).op == MonitorOp::None);
    type(rig.ui, rig.snapshot, "10.0.2.3");
    CHECK(press(rig.ui, rig.snapshot, kUsageTab).op == MonitorOp::None);

    const MonitorRequest request = press(rig.ui, rig.snapshot, kUsageEnter);
    CHECK(request.op == MonitorOp::SetNetwork);
    CHECK_EQ(request.iface, 1u);
    CHECK(request.net.enabled);
    CHECK(request.net.mode == net::AddressMode::Manual);
    CHECK_EQ(request.net.address, 0x0A000232u);
    CHECK_EQ(request.net.netmask, 0xFFFFFF00u);
    CHECK_EQ(request.net.gateway, 0x0A000202u);
    CHECK_EQ(request.net.dns, 0x0A000203u);

    rig.layout();
    CHECK_EQ(parts_with_text(rig.view, "WIFI ADDRESS"), 0u);
    CHECK_EQ(parts_with_text(rig.view, "WIRED"), 1u);
}

void the_wifi_address_starts_from_its_settings() {
    Rig rig;
    rig.snapshot.network.wifi_settings.mode = net::AddressMode::Automatic;
    rig.snapshot.network.wifi_settings.address = 0x0A0002C8u;
    rig.snapshot.network.wifi_settings.netmask = 0xFFFFFF00u;
    rig.snapshot.network.wifi_settings.gateway = 0x0A0002FEu;
    rig.snapshot.network.wifi_settings.dns = 0x0A0002FDu;
    rig.open_network();
    CHECK(press(rig.ui, rig.snapshot, kUsageI).op == MonitorOp::None);
    rig.layout();
    CHECK(std::string(rig.view.find(MonitorAction::NetField, 0)->text) == "10.0.2.200");
    CHECK(std::string(rig.view.find(MonitorAction::NetField, 2)->text) == "10.0.2.254");
    CHECK(std::string(rig.view.find(MonitorAction::NetField, 3)->text) == "10.0.2.253");
}

void a_bad_wifi_netmask_is_refused() {
    Rig rig;
    rig.open_network();
    CHECK(press(rig.ui, rig.snapshot, kUsageI).op == MonitorOp::None);
    type(rig.ui, rig.snapshot, "10.0.2.50");
    CHECK(press(rig.ui, rig.snapshot, kUsageTab).op == MonitorOp::None);
    type(rig.ui, rig.snapshot, "255.0.255.0");
    CHECK(press(rig.ui, rig.snapshot, kUsageTab).op == MonitorOp::None);
    type(rig.ui, rig.snapshot, "10.0.2.2");
    CHECK(press(rig.ui, rig.snapshot, kUsageTab).op == MonitorOp::None);
    type(rig.ui, rig.snapshot, "10.0.2.3");
    CHECK(press(rig.ui, rig.snapshot, kUsageTab).op == MonitorOp::None);

    CHECK(press(rig.ui, rig.snapshot, kUsageEnter).op == MonitorOp::None);
    rig.layout();
    CHECK_EQ(parts_with_text(rig.view, "The address, netmask or gateway is not valid."), 1u);
    CHECK(rig.view.find(MonitorAction::NetField, 1)->selected);
    CHECK(!rig.view.find(MonitorAction::NetField, 0)->selected);
}

void escape_leaves_the_wifi_address_panel() {
    Rig rig;
    rig.open_network();
    CHECK(press(rig.ui, rig.snapshot, kUsageI).op == MonitorOp::None);
    rig.layout();
    CHECK_EQ(parts_with_text(rig.view, "WIFI ADDRESS"), 1u);

    CHECK(press(rig.ui, rig.snapshot, kUsageEscape).op == MonitorOp::None);
    CHECK(rig.ui.tab() == MonitorUi::Tab::Network);
    rig.layout();
    CHECK_EQ(parts_with_text(rig.view, "WIFI ADDRESS"), 0u);
    CHECK_EQ(parts_with_text(rig.view, "WIRED"), 1u);
}

void the_wifi_mode_button_leaves_the_edit() {
    Rig rig;
    rig.open_network();
    CHECK(press(rig.ui, rig.snapshot, kUsageI).op == MonitorOp::None);
    const MonitorRequest request = click(rig, MonitorAction::WifiMode);
    CHECK(request.op == MonitorOp::SetNetwork);
    CHECK_EQ(request.iface, 1u);
    CHECK(request.net.mode == net::AddressMode::Automatic);

    rig.layout();
    CHECK_EQ(parts_with_text(rig.view, "WIFI ADDRESS"), 0u);
}

void l_saves_the_log() {
    Rig rig;
    rig.open_network();
    CHECK(press(rig.ui, rig.snapshot, kUsageL).op == MonitorOp::SaveLog);
}

void d_opens_the_dev_link_panel() {
    Rig rig;
    rig.open_network();
    CHECK(press(rig.ui, rig.snapshot, kUsageD).op == MonitorOp::None);
    rig.layout();
    CHECK_EQ(parts_with_text(rig.view, "DEV LINK"), 1u);
    CHECK(rig.view.find(MonitorAction::NetToggle) == nullptr);

    CHECK(press(rig.ui, rig.snapshot, kUsageEscape).op == MonitorOp::None);
    CHECK(rig.ui.tab() == MonitorUi::Tab::Network);
    rig.layout();
    CHECK_EQ(parts_with_text(rig.view, "DEV LINK"), 0u);
    CHECK_EQ(parts_with_text(rig.view, "WIRED"), 1u);
}

void o_switches_the_dev_link() {
    Rig rig;
    rig.open_network();
    rig.open_devlink();
    MonitorRequest request = press(rig.ui, rig.snapshot, kUsageO);
    CHECK(request.op == MonitorOp::DevLinkSet);
    CHECK_EQ(request.slot, 1u);

    rig.snapshot.network.devlink.on = true;
    request = press(rig.ui, rig.snapshot, kUsageO);
    CHECK(request.op == MonitorOp::DevLinkSet);
    CHECK_EQ(request.slot, 0u);

    request = click(rig, MonitorAction::DevLinkToggle);
    CHECK(request.op == MonitorOp::DevLinkSet);
    CHECK_EQ(request.slot, 0u);
    rig.snapshot.network.devlink.on = false;
    request = click(rig, MonitorAction::DevLinkToggle);
    CHECK(request.op == MonitorOp::DevLinkSet);
    CHECK_EQ(request.slot, 1u);
}

void p_pairs_only_when_the_link_is_ready() {
    Rig rig;
    rig.open_network();
    rig.open_devlink();
    CHECK(press(rig.ui, rig.snapshot, kUsageP).op == MonitorOp::None);

    rig.snapshot.network.devlink.on = true;
    CHECK(press(rig.ui, rig.snapshot, kUsageP).op == MonitorOp::None);

    rig.snapshot.network.devlink.ready = true;
    CHECK(press(rig.ui, rig.snapshot, kUsageP).op == MonitorOp::DevLinkPair);
}

void y_and_n_answer_only_a_pairing_code() {
    Rig rig;
    rig.open_network();
    rig.open_devlink();
    CHECK(press(rig.ui, rig.snapshot, kUsageY).op == MonitorOp::None);
    CHECK(press(rig.ui, rig.snapshot, kUsageN).op == MonitorOp::None);

    rig.snapshot.network.devlink.pairing_asks = true;
    MonitorRequest request = press(rig.ui, rig.snapshot, kUsageY);
    CHECK(request.op == MonitorOp::DevLinkAnswer);
    CHECK_EQ(request.slot, 1u);
    request = press(rig.ui, rig.snapshot, kUsageN);
    CHECK(request.op == MonitorOp::DevLinkAnswer);
    CHECK_EQ(request.slot, 0u);
}

void r_removes_the_selected_pc() {
    Rig rig;
    devlink::DevLinkStatus& status = rig.snapshot.network.devlink;
    status.peer_count = 2;
    set_text(status.peer_names[0], "first");
    set_text(status.peer_names[1], "second");
    status.peer_slots[0] = 2;
    status.peer_slots[1] = 0;
    rig.open_network();
    rig.open_devlink();

    MonitorRequest request = press(rig.ui, rig.snapshot, kUsageR);
    CHECK(request.op == MonitorOp::DevLinkForget);
    CHECK_EQ(request.slot, 2u);

    press(rig.ui, rig.snapshot, kUsageDown);
    request = press(rig.ui, rig.snapshot, kUsageR);
    CHECK(request.op == MonitorOp::DevLinkForget);
    CHECK_EQ(request.slot, 0u);
}

void the_dev_link_status_line_names_the_state() {
    Rig rig;
    rig.open_network();
    rig.open_devlink();
    CHECK_EQ(parts_with_text(rig.view, "Off."), 1u);

    devlink::DevLinkStatus& status = rig.snapshot.network.devlink;
    status.on = true;
    rig.layout();
    CHECK_EQ(parts_with_text(rig.view, "Waiting for a key..."), 1u);

    status.ready = true;
    rig.layout();
    CHECK_EQ(parts_with_text(rig.view, "On, port 6510. Not connected."), 1u);

    status.connected = true;
    set_text(status.peer_name, "test-pc");
    status.peer_addr = 0x0A000202u;
    rig.layout();
    CHECK_EQ(parts_with_text(rig.view, "Connected: test-pc (10.0.2.2)"), 1u);

    status.port_busy = true;
    rig.layout();
    CHECK_EQ(parts_with_text(rig.view, "Port 6510 in use."), 1u);
}

void the_pairing_code_is_a_warning() {
    Rig rig;
    devlink::DevLinkStatus& status = rig.snapshot.network.devlink;
    status.pairing_asks = true;
    status.pairing_code = 811759;
    set_text(status.pairing_name, "test-pc");
    rig.open_network();
    rig.open_devlink();

    const char* code = "Code 811 759 from test-pc. Same on the PC? y/n";
    CHECK_EQ(parts_with_text(rig.view, code), 1u);
    for (u32 i = 0; i < rig.view.count; ++i) {
        const MonitorPart& part = rig.view.parts[i];
        if (trimmed_text(part.text) != code) {
            continue;
        }
        CHECK(part.warning);
        CHECK_EQ(part.box.x0, 26);
        CHECK_EQ(part.box.y0, 172);
        CHECK_EQ(part.box.x1, 613);
        CHECK_EQ(part.box.y1, 181);
    }
}

void a_failed_save_takes_the_event_line() {
    Rig rig;
    set_text(rig.snapshot.network.devlink.last_event, "paired with test-pc");
    rig.open_network();
    rig.open_devlink();
    CHECK_EQ(parts_with_text(rig.view, "paired with test-pc"), 1u);

    rig.snapshot.network.devlink.not_saved = true;
    rig.layout();
    const char* warning = "Not saved to the boot medium; trying again.";
    CHECK_EQ(parts_with_text(rig.view, warning), 1u);
    CHECK_EQ(parts_with_text(rig.view, "paired with test-pc"), 0u);
    for (u32 i = 0; i < rig.view.count; ++i) {
        const MonitorPart& part = rig.view.parts[i];
        if (trimmed_text(part.text) != warning) {
            continue;
        }
        CHECK(part.warning);
        CHECK_EQ(part.box.x0, 26);
        CHECK_EQ(part.box.y0, 196);
        CHECK_EQ(part.box.x1, 613);
        CHECK_EQ(part.box.y1, 205);
    }
}

void wifi_without_a_card_is_disabled() {
    Rig rig;
    rig.snapshot.network.wifi_radio.state = net::wifi::WifiState::NoCard;
    rig.open_network();
    const MonitorPart* toggle = rig.view.find(MonitorAction::WifiToggle);
    CHECK(toggle != nullptr);
    CHECK(toggle->disabled);
    CHECK(std::string(toggle->text) == "On");
    CHECK(press(rig.ui, rig.snapshot, kUsageW).op == MonitorOp::None);

    rig.snapshot.network.wifi_radio.state = net::wifi::WifiState::NoFirmware;
    rig.layout();
    CHECK(rig.view.find(MonitorAction::WifiToggle)->disabled);
}

void wifi_choice_needs_a_ready_radio() {
    const net::wifi::WifiState states[] = {
        net::wifi::WifiState::NoCard,   net::wifi::WifiState::NoFirmware,
        net::wifi::WifiState::SwitchedOff, net::wifi::WifiState::Off,
        net::wifi::WifiState::Starting, net::wifi::WifiState::Connected};
    for (const net::wifi::WifiState state : states) {
        Rig rig;
        rig.snapshot.network.wifi_radio.state = state;
        rig.open_network();
        const MonitorPart* choose = rig.view.find(MonitorAction::WifiChoose);
        CHECK(choose != nullptr);
        const bool blocked =
            state == net::wifi::WifiState::NoCard || state == net::wifi::WifiState::NoFirmware ||
            state == net::wifi::WifiState::SwitchedOff || state == net::wifi::WifiState::Off;
        CHECK_EQ(choose->disabled, blocked);
    }
}

void wifi_clicks_work_like_keys() {
    Rig rig;
    rig.snapshot.network.wifi_settings.mode = net::AddressMode::Manual;
    rig.open_network();
    MonitorRequest request = click(rig, MonitorAction::WifiToggle);
    CHECK(request.op == MonitorOp::SetNetwork);
    CHECK_EQ(request.iface, 1u);
    CHECK(!request.net.enabled);
    request = click(rig, MonitorAction::WifiMode);
    CHECK(request.op == MonitorOp::SetNetwork);
    CHECK(request.net.mode == net::AddressMode::Automatic);
    CHECK(click(rig, MonitorAction::WifiChoose).op == MonitorOp::None);
}

bool overlapping(const Rect& a, const Rect& b) {
    return a.x0 <= b.x1 && b.x0 <= a.x1 && a.y0 <= b.y1 && b.y0 <= a.y1;
}

void no_overlapping_parts(const MonitorView& view) {
    for (u32 i = 0; i < view.count; ++i) {
        const MonitorPart& a = view.parts[i];
        if (a.kind == MonitorPartKind::Window || a.kind == MonitorPartKind::Group) {
            continue;
        }
        for (u32 j = i + 1; j < view.count; ++j) {
            const MonitorPart& b = view.parts[j];
            if (b.kind == MonitorPartKind::Window || b.kind == MonitorPartKind::Group) {
                continue;
            }
            CHECK(!overlapping(a.box, b.box));
        }
    }
}

void text_fits_its_box(const MonitorView& view) {
    for (u32 i = 0; i < view.count; ++i) {
        const MonitorPart& part = view.parts[i];
        const i32 width =
            static_cast<i32>(std::string(part.text).size()) * chrome::Metrics{}.font_width;
        CHECK(width <= part.box.x1 - part.box.x0 + 1);
    }
}

void network_parts_do_not_overlap() {
    Rig rig;
    rig.open_network();
    no_overlapping_parts(rig.view);
}

void network_text_fits_its_box() {
    const char* const help_text = "o a: wired, w i: WiFi, n: networks, d: dev link.";
    Rig rig;
    rig.open_network();
    const MonitorPart* help = nullptr;
    for (u32 i = 0; i < rig.view.count; ++i) {
        const MonitorPart& part = rig.view.parts[i];
        const i32 width =
            static_cast<i32>(std::string(part.text).size()) * chrome::Metrics{}.font_width;
        CHECK(width <= part.box.x1 - part.box.x0 + 1);
        if (std::string(part.text) == help_text) {
            help = &part;
        }
    }
    CHECK(help != nullptr);
    if (help != nullptr) {
        const i32 width =
            static_cast<i32>(std::string(help->text).size()) * chrome::Metrics{}.font_width;
        CHECK(width <= help->box.x1 - help->box.x0 + 1);
    }
}

void opening_the_panel_scans() {
    Rig not_connected;
    not_connected.snapshot.network.wifi_radio.state = net::wifi::WifiState::Searching;
    not_connected.open_network();
    MonitorRequest request = press(not_connected.ui, not_connected.snapshot, kUsageN);
    CHECK(request.op == MonitorOp::ScanWifi);
    not_connected.layout();
    CHECK_EQ(parts_with_text(not_connected.view, "WIFI NETWORKS"), 1u);
    CHECK(not_connected.view.find(MonitorAction::WifiOther) != nullptr);

    Rig connected;
    connected.open_network();
    CHECK(press(connected.ui, connected.snapshot, kUsageN).op == MonitorOp::None);
    connected.layout();
    CHECK(connected.view.find(MonitorAction::WifiOther) != nullptr);

    Rig clicked;
    clicked.snapshot.network.wifi_radio.state = net::wifi::WifiState::NoNetwork;
    clicked.open_network();
    CHECK(click(clicked, MonitorAction::WifiChoose).op == MonitorOp::ScanWifi);
    clicked.layout();
    CHECK(clicked.view.find(MonitorAction::WifiOther) != nullptr);
}

void the_panel_lists_the_found_networks() {
    Rig rig;
    add_network(rig.snapshot, "Cafe", -54, 1, net::wifi::Security::Open);
    add_network(rig.snapshot, "Home", -67, 6, net::wifi::Security::Wpa2Psk);
    add_network(rig.snapshot, "Lab", -80, 11, net::wifi::Security::Unsupported);
    rig.open_network();
    rig.open_panel();

    std::string header = "Network";
    header.resize(38, ' ');
    header += "Signal";
    header.resize(48, ' ');
    header += "Channel";
    header.resize(58, ' ');
    header += "Security";
    CHECK_EQ(parts_with_text(rig.view, header.c_str()), 1u);

    const char* const names[3] = {"Cafe", "Home", "Lab"};
    const char* const signals[3] = {"-54 dBm", "-67 dBm", "-80 dBm"};
    const char* const security[3] = {"Open", "WPA2", "Unsupported"};
    for (u32 i = 0; i < 3; ++i) {
        const MonitorPart* row = rig.view.find(MonitorAction::WifiRow, i);
        CHECK(row != nullptr);
        if (row == nullptr) {
            continue;
        }
        CHECK(row->kind == MonitorPartKind::Button);
        CHECK_EQ(row->box.x0, 26);
        CHECK_EQ(row->box.y0, 58 + 12 * static_cast<i32>(i));
        CHECK_EQ(row->box.x1, 613);
        CHECK_EQ(row->box.y1, 68 + 12 * static_cast<i32>(i));
        CHECK_EQ(row->selected, i == 0);
        const std::string text(row->text);
        CHECK(text.substr(0, std::string(names[i]).size()) == names[i]);
        CHECK_EQ(text.find(signals[i]), 38u);
        CHECK_EQ(text.find(security[i]), 58u);
    }

    const MonitorPart* other = rig.view.find(MonitorAction::WifiOther);
    CHECK(other != nullptr);
    if (other != nullptr) {
        CHECK_EQ(other->box.y0, 94);
        CHECK_EQ(other->box.y1, 104);
        CHECK(!other->selected);
        CHECK(std::string(other->text) == "Other network...");
    }

    CHECK_EQ(parts_with_text(
                 rig.view,
                 "Found 3 networks. Searching again drops the connection for a moment."),
             1u);

    press(rig.ui, rig.snapshot, kUsageDown);
    rig.layout();
    CHECK(rig.view.find(MonitorAction::WifiRow, 1)->selected);
    CHECK(!rig.view.find(MonitorAction::WifiRow, 0)->selected);

    for (u32 i = 0; i < 3; ++i) {
        press(rig.ui, rig.snapshot, kUsageDown);
    }
    rig.layout();
    CHECK(rig.view.find(MonitorAction::WifiOther)->selected);
    press(rig.ui, rig.snapshot, kUsageDown);
    rig.layout();
    CHECK(rig.view.find(MonitorAction::WifiOther)->selected);
    press(rig.ui, rig.snapshot, kUsageUp);
    rig.layout();
    CHECK(rig.view.find(MonitorAction::WifiRow, 2)->selected);
}

void r_scans_again() {
    Rig rig;
    rig.open_network();
    rig.open_panel();
    CHECK(press(rig.ui, rig.snapshot, kUsageR).op == MonitorOp::ScanWifi);
}

// Each row's text starts at the left of the row button, under the header's
// columns.
void wifi_rows_are_left_aligned() {
    Rig rig;
    add_network(rig.snapshot, "Home", -67, 6, net::wifi::Security::Wpa2Psk);
    rig.open_network();
    rig.open_panel();
    const MonitorPart* row = rig.view.find(MonitorAction::WifiRow, 0);
    const MonitorPart* other = rig.view.find(MonitorAction::WifiOther);
    CHECK(row != nullptr && other != nullptr);
    if (row == nullptr || other == nullptr) {
        return;
    }
    CHECK(row->align_left);
    CHECK(other->align_left);
    std::vector<u8> pens(kMonitorWidth * kMonitorHeight, 0xAB);
    BitmapSurface bitmap;
    bitmap.init(pens.data());
    paint_monitor(bitmap.surface(), rig.view);
    const auto pen_at = [&](i32 x, i32 y) {
        return pens[static_cast<usize>(y) * kMonitorWidth + static_cast<usize>(x)];
    };
    bool ink = false;
    for (i32 y = row->box.y0 + 2; y <= row->box.y1 - 2; ++y) {
        for (i32 x = row->box.x0 + 2; x <= row->box.x0 + 64; ++x) {
            ink = ink || pen_at(x, y) == chrome::kFrameDark;
        }
    }
    CHECK(ink);
    for (i32 y = row->box.y0 + 2; y <= row->box.y1 - 2; ++y) {
        for (i32 x = row->box.x0 + 2; x < row->box.x0 + 4; ++x) {
            CHECK(pen_at(x, y) != chrome::kFrameDark);
        }
    }
}

void an_open_network_joins_at_once() {
    Rig rig;
    add_network(rig.snapshot, "Cafe", -54, 1, net::wifi::Security::Open);
    rig.open_network();
    rig.open_panel();

    const MonitorRequest request = press(rig.ui, rig.snapshot, kUsageEnter);
    CHECK(request.op == MonitorOp::JoinWifi);
    CHECK(ssid_text(request.ssid) == "Cafe");
    CHECK_EQ(request.passphrase[0], 0);

    rig.layout();
    CHECK(rig.view.find(MonitorAction::WifiOther) == nullptr);
    CHECK_EQ(parts_with_text(rig.view, "WIRED"), 1u);
}

void a_wpa2_network_takes_a_password() {
    Rig rig;
    add_network(rig.snapshot, "Home", -67, 6, net::wifi::Security::Wpa2Psk);
    rig.open_network();
    rig.open_panel();
    CHECK(press(rig.ui, rig.snapshot, kUsageEnter).op == MonitorOp::None);
    type(rig.ui, rig.snapshot, "correct horse");
    rig.layout();

    const MonitorPart* field = rig.view.find(MonitorAction::WifiPassword);
    CHECK(field != nullptr);
    if (field != nullptr) {
        CHECK(field->kind == MonitorPartKind::Field);
        CHECK(std::string(field->text) == "*************");
        CHECK(field->selected);
    }

    click(rig, MonitorAction::WifiShow);
    rig.layout();
    CHECK(std::string(rig.view.find(MonitorAction::WifiPassword)->text) == "correct horse");
    CHECK(std::string(rig.view.find(MonitorAction::WifiShow)->text) == "Hide");

    const MonitorRequest request = click(rig, MonitorAction::WifiJoin);
    CHECK(request.op == MonitorOp::JoinWifi);
    CHECK(ssid_text(request.ssid) == "Home");
    CHECK(std::string(request.passphrase) == "correct horse");
    CHECK(NetworkPageTest::password_clear(MonitorUiTest::page(rig.ui)));

    rig.layout();
    CHECK(rig.view.find(MonitorAction::WifiPassword) == nullptr);
    CHECK_EQ(parts_with_text(rig.view, "WIRED"), 1u);
}

void escape_wipes_the_password() {
    Rig rig;
    add_network(rig.snapshot, "Home", -67, 6, net::wifi::Security::Wpa2Psk);
    rig.open_network();
    rig.open_panel();
    press(rig.ui, rig.snapshot, kUsageEnter);
    type(rig.ui, rig.snapshot, "correct horse");
    rig.layout();
    CHECK(std::string(rig.view.find(MonitorAction::WifiPassword)->text) == "*************");

    CHECK(press(rig.ui, rig.snapshot, kUsageEscape).op == MonitorOp::None);
    CHECK(NetworkPageTest::password_clear(MonitorUiTest::page(rig.ui)));
    rig.layout();
    CHECK(rig.view.find(MonitorAction::WifiPassword) == nullptr);
    CHECK(rig.view.find(MonitorAction::WifiRow, 0) != nullptr);

    press(rig.ui, rig.snapshot, kUsageEnter);
    type(rig.ui, rig.snapshot, "correct horse");
    CHECK(click(rig, MonitorAction::WifiCancel).op == MonitorOp::None);
    CHECK(NetworkPageTest::password_clear(MonitorUiTest::page(rig.ui)));
}

void a_short_password_warns() {
    Rig rig;
    add_network(rig.snapshot, "Home", -67, 6, net::wifi::Security::Wpa2Psk);
    rig.open_network();
    rig.open_panel();
    press(rig.ui, rig.snapshot, kUsageEnter);
    type(rig.ui, rig.snapshot, "short");

    CHECK(click(rig, MonitorAction::WifiJoin).op == MonitorOp::None);
    rig.layout();
    CHECK_EQ(parts_with_text(rig.view, "The password must be 8 to 63 characters."), 1u);
    CHECK(rig.view.find(MonitorAction::WifiPassword) != nullptr);
}

void a_long_password_warns() {
    Rig rig;
    add_network(rig.snapshot, "Home", -67, 6, net::wifi::Security::Wpa2Psk);
    rig.open_network();
    rig.open_panel();
    press(rig.ui, rig.snapshot, kUsageEnter);
    const std::string long_text(64, 'z');
    type(rig.ui, rig.snapshot, long_text.c_str());
    rig.layout();
    CHECK(std::string(rig.view.find(MonitorAction::WifiPassword)->text) ==
          std::string(34, '*'));

    CHECK(click(rig, MonitorAction::WifiJoin).op == MonitorOp::None);
    rig.layout();
    CHECK_EQ(parts_with_text(rig.view, "The password must be 8 to 63 characters."), 1u);
}

void a_bad_byte_is_refused() {
    Rig rig;
    add_network(rig.snapshot, "Home", -67, 6, net::wifi::Security::Wpa2Psk);
    rig.open_network();
    rig.open_panel();
    press(rig.ui, rig.snapshot, kUsageEnter);

    MonitorRequest request{};
    MonitorUiTest::page(rig.ui).key(NetworkPage::Key::Character, static_cast<char>(0xE5),
                                    rig.snapshot, request);
    CHECK(request.op == MonitorOp::None);
    rig.layout();
    CHECK_EQ(parts_with_text(rig.view, "Only letters, digits and ASCII symbols."), 1u);
    CHECK(std::string(rig.view.find(MonitorAction::WifiPassword)->text).empty());
}

void a_hex_key_is_accepted() {
    Rig rig;
    add_network(rig.snapshot, "Home", -67, 6, net::wifi::Security::Wpa2Psk);
    rig.open_network();
    rig.open_panel();
    press(rig.ui, rig.snapshot, kUsageEnter);

    std::string key;
    for (u32 i = 0; i < 64; ++i) {
        key += "0123456789abcdef"[i % 16];
    }
    type(rig.ui, rig.snapshot, key.c_str());

    const MonitorRequest request = click(rig, MonitorAction::WifiJoin);
    CHECK(request.op == MonitorOp::JoinWifi);
    CHECK(std::string(request.passphrase) == key);
    CHECK(NetworkPageTest::password_clear(MonitorUiTest::page(rig.ui)));
}

void another_network_takes_a_name() {
    Rig rig;
    add_network(rig.snapshot, "Cafe", -54, 1, net::wifi::Security::Open);
    add_network(rig.snapshot, "Home", -67, 6, net::wifi::Security::Wpa2Psk);
    add_network(rig.snapshot, "Lab", -80, 11, net::wifi::Security::Unsupported);
    rig.open_network();
    rig.open_panel();
    for (u32 i = 0; i < 3; ++i) {
        press(rig.ui, rig.snapshot, kUsageDown);
    }
    rig.layout();
    CHECK(rig.view.find(MonitorAction::WifiOther)->selected);

    CHECK(press(rig.ui, rig.snapshot, kUsageEnter).op == MonitorOp::None);
    rig.layout();
    const MonitorPart* name = rig.view.find(MonitorAction::WifiName);
    CHECK(name != nullptr);
    if (name != nullptr) {
        CHECK(name->selected);
        CHECK_EQ(parts_with_text(rig.view, "Name"), 1u);
    }

    type(rig.ui, rig.snapshot, "cafenet");
    rig.layout();
    CHECK(std::string(rig.view.find(MonitorAction::WifiName)->text) == "cafenet");
    CHECK(rig.view.find(MonitorAction::WifiPassword) != nullptr);

    CHECK(press(rig.ui, rig.snapshot, kUsageTab).op == MonitorOp::None);
    rig.layout();
    CHECK(rig.view.find(MonitorAction::WifiPassword)->selected);
    CHECK(std::string(rig.view.find(MonitorAction::WifiName)->text) == "cafenet");

    const MonitorRequest request = click(rig, MonitorAction::WifiJoin);
    CHECK(request.op == MonitorOp::JoinWifi);
    CHECK(ssid_text(request.ssid) == "cafenet");
    CHECK_EQ(request.passphrase[0], 0);

    rig.open_panel();
    for (u32 i = 0; i < 3; ++i) {
        press(rig.ui, rig.snapshot, kUsageDown);
    }
    press(rig.ui, rig.snapshot, kUsageEnter);
    type(rig.ui, rig.snapshot, "cafenet");
    const MonitorRequest again = click(rig, MonitorAction::WifiJoin);
    CHECK(again.op == MonitorOp::JoinWifi);
    CHECK(ssid_text(again.ssid) == "cafenet");
}

void password_keys_are_characters() {
    Rig rig;
    add_network(rig.snapshot, "Home", -67, 6, net::wifi::Security::Wpa2Psk);
    rig.open_network();
    rig.open_panel();
    press(rig.ui, rig.snapshot, kUsageEnter);
    CHECK(rig.ui.tab() == MonitorUi::Tab::Network);
    const MonitorTheme theme = rig.ui.theme();

    type(rig.ui, rig.snapshot, "1t3");
    CHECK(rig.ui.tab() == MonitorUi::Tab::Network);
    CHECK(rig.ui.theme() == theme);
    rig.layout();
    CHECK(std::string(rig.view.find(MonitorAction::WifiPassword)->text) == "***");

    click(rig, MonitorAction::WifiShow);
    rig.layout();
    CHECK(std::string(rig.view.find(MonitorAction::WifiPassword)->text) == "1t3");
}

void forget_forgets_a_network() {
    Rig rig;
    rig.open_network();
    rig.open_panel();
    CHECK(click(rig, MonitorAction::WifiForget).op == MonitorOp::ForgetWifi);
}

void network_panel_parts_do_not_overlap() {
    Rig list;
    add_network(list.snapshot, "Cafe", -54, 1, net::wifi::Security::Open);
    add_network(list.snapshot, "Home", -67, 6, net::wifi::Security::Wpa2Psk);
    add_network(list.snapshot, "Lab", -80, 11, net::wifi::Security::Unsupported);
    list.open_network();
    list.open_panel();
    press(list.ui, list.snapshot, kUsageDown);
    press(list.ui, list.snapshot, kUsageDown);
    press(list.ui, list.snapshot, kUsageEnter);
    list.layout();
    CHECK_EQ(parts_with_text(list.view, "Hombre cannot join this kind of network."), 1u);
    no_overlapping_parts(list.view);
    text_fits_its_box(list.view);

    Rig password;
    add_network(password.snapshot, "Cafe", -54, 1, net::wifi::Security::Open);
    add_network(password.snapshot, "Home", -67, 6, net::wifi::Security::Wpa2Psk);
    add_network(password.snapshot, "Lab", -80, 11, net::wifi::Security::Unsupported);
    password.open_network();
    password.open_panel();
    for (u32 i = 0; i < 3; ++i) {
        press(password.ui, password.snapshot, kUsageDown);
    }
    press(password.ui, password.snapshot, kUsageEnter);
    type(password.ui, password.snapshot, "cafe");
    CHECK(press(password.ui, password.snapshot, kUsageTab).op == MonitorOp::None);
    password.layout();
    CHECK(password.view.find(MonitorAction::WifiName) != nullptr);
    CHECK(password.view.find(MonitorAction::WifiPassword) != nullptr);
    no_overlapping_parts(password.view);
    text_fits_its_box(password.view);
}

// The request without the WiFi fields, to keep their cost in sight.
struct WiredRequest {
    MonitorOp op = MonitorOp::None;
    u32 slot = 0;
    u32 task_addr = 0;
    u32 drive = 0;
    u32 volume = 0;
    bool muted = false;
    u8 theme = 0;
    char path[256]{};
    u8 iface = 0;
    net::IfaceSettings net{};
};

void wifi_adds_little_to_the_request() {
    std::printf("MonitorRequest is %zu bytes, %zu of them WiFi\n", sizeof(MonitorRequest),
                sizeof(MonitorRequest) - sizeof(WiredRequest));
    CHECK(sizeof(MonitorRequest) < sizeof(WiredRequest) + 128u);
}

void wiping_the_request_clears_the_passphrase() {
    MonitorRequest request{};
    request.iface = 1;
    for (char& byte : request.passphrase) {
        byte = 'x';
    }
    wipe_request(request);
    CHECK_EQ(request.iface, 1u);
    for (const char byte : request.passphrase) {
        CHECK_EQ(byte, 0);
    }
}

}

int main() {
    three_selects_the_network_tab();
    no_card_says_so();
    connected_shows_the_address();
    o_switches_off_and_on();
    a_and_apply_send_manual_values();
    a_bad_netmask_is_refused();
    escape_drops_edits_then_leaves();
    digits_go_to_the_field();
    a_from_manual_goes_automatic();
    clicks_work_like_keys();
    save_texts();
    each_wifi_state_has_its_text();
    connected_wifi_shows_its_address();
    the_wifi_lines_are_shown();
    w_switches_wifi_off_and_on();
    i_switches_the_wifi_address_mode();
    i_opens_the_wifi_address_panel();
    the_wifi_address_starts_from_its_settings();
    a_bad_wifi_netmask_is_refused();
    escape_leaves_the_wifi_address_panel();
    the_wifi_mode_button_leaves_the_edit();
    l_saves_the_log();
    d_opens_the_dev_link_panel();
    o_switches_the_dev_link();
    p_pairs_only_when_the_link_is_ready();
    y_and_n_answer_only_a_pairing_code();
    r_removes_the_selected_pc();
    the_dev_link_status_line_names_the_state();
    the_pairing_code_is_a_warning();
    a_failed_save_takes_the_event_line();
    wifi_without_a_card_is_disabled();
    wifi_choice_needs_a_ready_radio();
    wifi_clicks_work_like_keys();
    opening_the_panel_scans();
    the_panel_lists_the_found_networks();
    r_scans_again();
    wifi_rows_are_left_aligned();
    an_open_network_joins_at_once();
    a_wpa2_network_takes_a_password();
    escape_wipes_the_password();
    a_short_password_warns();
    a_long_password_warns();
    a_bad_byte_is_refused();
    a_hex_key_is_accepted();
    another_network_takes_a_name();
    password_keys_are_characters();
    forget_forgets_a_network();
    network_parts_do_not_overlap();
    network_text_fits_its_box();
    network_panel_parts_do_not_overlap();
    wifi_adds_little_to_the_request();
    wiping_the_request_clears_the_passphrase();
    return check::finish("test_monitor_network");
}
