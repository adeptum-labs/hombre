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
#include "monitor_snapshot.hpp"
#include "monitor_ui.hpp"

#include <array>
#include <cstdio>
#include <string>

using namespace hombre;

namespace {

constexpr u8 kUsageOne = 0x1E;
constexpr u8 kUsageTwo = 0x1F;
constexpr u8 kUsageThree = 0x20;
constexpr u8 kUsageA = 0x04;
constexpr u8 kUsageI = 0x0C;
constexpr u8 kUsageL = 0x0F;
constexpr u8 kUsageO = 0x12;
constexpr u8 kUsageW = 0x1A;
constexpr u8 kUsageEnter = 0x28;
constexpr u8 kUsageEscape = 0x29;
constexpr u8 kUsageBackspace = 0x2A;
constexpr u8 kUsageTab = 0x2B;
constexpr u8 kUsageDot = 0x37;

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
    if (c == '0') {
        return 0x27;
    }
    return static_cast<u8>(kUsageOne + (c - '1'));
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

    const Rect boxes[3] = {{343, 12, 466, 24}, {467, 12, 550, 24}, {551, 12, 626, 24}};
    const char* texts[3] = {"System Monitor", "Settings", "Network"};
    for (u32 i = 0; i < 3; ++i) {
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
    CHECK(rig.view.find(MonitorAction::Tab, 3) == nullptr);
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
    rig.snapshot.network.saved_on_stick = true;
    rig.open_network();
    CHECK_EQ(parts_with_text(rig.view, "Settings are kept on the boot stick."), 1u);

    rig.snapshot.network.saved_on_stick = false;
    rig.layout();
    CHECK_EQ(parts_with_text(rig.view, "Settings last until the machine is switched off."), 1u);
    CHECK_EQ(parts_with_text(rig.view, "Saving the settings on the boot stick failed."), 0u);

    rig.snapshot.network.save_failures = 1;
    rig.layout();
    CHECK_EQ(parts_with_text(rig.view, "Saving the settings on the boot stick failed."), 1u);
    bool warning = false;
    for (u32 i = 0; i < rig.view.count; ++i) {
        if (trimmed_text(rig.view.parts[i].text) ==
            "Saving the settings on the boot stick failed.") {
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
        {net::wifi::WifiState::NoFirmware, "No WiFi firmware on the boot stick."},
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

void l_saves_the_log() {
    Rig rig;
    rig.open_network();
    CHECK(press(rig.ui, rig.snapshot, kUsageL).op == MonitorOp::SaveLog);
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

void network_parts_do_not_overlap() {
    Rig rig;
    rig.open_network();
    for (u32 i = 0; i < rig.view.count; ++i) {
        const MonitorPart& a = rig.view.parts[i];
        if (a.kind == MonitorPartKind::Window || a.kind == MonitorPartKind::Group) {
            continue;
        }
        for (u32 j = i + 1; j < rig.view.count; ++j) {
            const MonitorPart& b = rig.view.parts[j];
            if (b.kind == MonitorPartKind::Window || b.kind == MonitorPartKind::Group) {
                continue;
            }
            CHECK(!overlapping(a.box, b.box));
        }
    }
}

void network_text_fits_its_box() {
    const char* const help_text =
        "o, a: wired on/off, address. w, i: WiFi on/off, address. n: networks.";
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
    l_saves_the_log();
    wifi_without_a_card_is_disabled();
    wifi_choice_needs_a_ready_radio();
    wifi_clicks_work_like_keys();
    network_parts_do_not_overlap();
    network_text_fits_its_box();
    wifi_adds_little_to_the_request();
    wiping_the_request_clears_the_passphrase();
    return check::finish("test_monitor_network");
}
