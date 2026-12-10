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

#include "format.hpp"
#include "monitor_request.hpp"
#include "monitor_snapshot.hpp"
#include "monitor_view.hpp"
#include "types.hpp"

namespace hombre {

namespace network_page_detail {

inline void copy_into(char (&destination)[80], const char* source) {
    u32 i = 0;
    for (; source[i] != '\0' && i + 1 < sizeof destination; ++i) {
        destination[i] = source[i];
    }
    destination[i] = '\0';
}

struct Text {
    char text[80]{};
    u32 length = 0;

    void add(char c) {
        if (length + 1 < sizeof text) {
            text[length++] = c;
            text[length] = '\0';
        }
    }

    void add(const char* s) {
        for (; *s != '\0'; ++s) {
            add(*s);
        }
    }

    void add_number(u32 value) {
        char digits[11]{};
        format_u64(digits, sizeof digits, value, 10);
        add(digits);
    }

    void add_signed(i32 value) {
        if (value < 0) {
            add('-');
            value = -value;
        }
        add_number(static_cast<u32>(value));
    }
};

inline MonitorPart* add_part(MonitorView& view, MonitorPartKind kind, const Rect& box) {
    if (view.count >= MonitorView::kMaxParts) {
        return nullptr;
    }
    MonitorPart* part = &view.parts[view.count++];
    *part = MonitorPart{};
    part->kind = kind;
    part->box = box;
    return part;
}

inline void add_group(MonitorView& view, const Rect& box, const char* title) {
    if (MonitorPart* part = add_part(view, MonitorPartKind::Group, box)) {
        copy_into(part->text, title);
    }
}

inline void add_text(MonitorView& view, const Rect& box, const char* text, bool warning) {
    if (MonitorPart* part = add_part(view, MonitorPartKind::Text, box)) {
        copy_into(part->text, text);
        part->warning = warning;
    }
}

}

// The Network tab: the wired and wireless cards' state and address, and the
// four fields of a manual address while they are edited. Every request asks
// for one interface with the settings to put in force.
class NetworkPage {
public:
    enum class Key : u8 { Up, Down, Tab, Enter, Escape, Backspace, Character };
    enum class Result : u8 { None, Leave };

    void reset();
    void layout(MonitorView& view, const MonitorSnapshot& snapshot) const;
    Result key(Key key, char ch, const MonitorSnapshot& snapshot, MonitorRequest& request);
    void click(MonitorAction action, u32 index, const MonitorSnapshot& snapshot,
               MonitorRequest& request);
    bool editing() const { return editing_; }

private:
    static constexpr u32 kFieldCount = 4;
    static constexpr u32 kFieldBytes = 16;
    static constexpr u32 kApplyFocus = kFieldCount;
    static constexpr i32 kFieldTop = 93;
    static constexpr i32 kFieldPitch = 18;

    static constexpr Rect kGroupBox{18, 31, 621, 216};
    static constexpr Rect kToggleBox{26, 45, 89, 62};
    static constexpr Rect kStatusBox{98, 49, 613, 58};
    static constexpr Rect kAddressBox{26, 73, 113, 82};
    static constexpr Rect kModeBox{122, 69, 233, 86};
    static constexpr Rect kApplyBox{266, 147, 359, 164};
    static constexpr Rect kCardBox{26, 172, 613, 181};
    static constexpr Rect kSaveBox{26, 184, 613, 193};
    static constexpr Rect kWarningBox{26, 196, 613, 205};
    static constexpr Rect kWifiGroupBox{18, 222, 621, 348};
    static constexpr Rect kWifiToggleBox{26, 236, 89, 253};
    static constexpr Rect kWifiStatusBox{98, 240, 613, 249};
    static constexpr Rect kWifiNetworkLabelBox{26, 262, 113, 271};
    static constexpr Rect kWifiNetworkBox{122, 262, 400, 271};
    static constexpr Rect kWifiChooseBox{410, 258, 503, 275};
    static constexpr Rect kWifiAddressLabelBox{26, 284, 113, 293};
    static constexpr Rect kWifiModeBox{122, 280, 233, 297};
    static constexpr Rect kWifiAddressBox{242, 284, 613, 293};
    static constexpr Rect kWifiCardBox{26, 304, 613, 313};
    static constexpr Rect kHelpBox{26, 352, 613, 361};
    static constexpr Rect kKeysBox{26, 363, 613, 372};
    static constexpr Rect kLogBox{26, 374, 613, 383};
    static constexpr const char* kFieldLabels[kFieldCount] = {"IP address", "Netmask", "Gateway",
                                                              "DNS"};

    static constexpr Rect label_box(u32 field) {
        const i32 y = kFieldTop + static_cast<i32>(field) * kFieldPitch + 3;
        return Rect{26, y, 113, y + 9};
    }

    static constexpr Rect field_box(u32 field) {
        const i32 y = kFieldTop + static_cast<i32>(field) * kFieldPitch;
        return Rect{122, y, 257, y + 14};
    }

    static constexpr Rect wifi_line_box(u32 line) {
        const i32 y = 316 + static_cast<i32>(line) * 11;
        return Rect{26, y, 613, y + 9};
    }

    static char lower(char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    }
    static void format_value(u32 value, char (&out)[kFieldBytes]);
    static u32 status_value(const MonitorSnapshot& snapshot, u32 field);
    static const char* state_text(const MonitorSnapshot& snapshot);
    static void send_automatic(const MonitorSnapshot& snapshot, MonitorRequest& request);
    static void send_wifi_automatic(const MonitorSnapshot& snapshot, MonitorRequest& request);
    static bool wifi_unavailable(const MonitorSnapshot& snapshot);
    static u32 first_bad_field(const net::IfaceSettings& settings);

    void start_editing(u32 address, u32 netmask, u32 gateway, u32 dns, u32 focus);
    void add_toggle(MonitorView& view, const MonitorSnapshot& snapshot) const;
    void add_status(MonitorView& view, const MonitorSnapshot& snapshot) const;
    void add_field(MonitorView& view, u32 field, const MonitorSnapshot& snapshot) const;
    void add_card(MonitorView& view, const MonitorSnapshot& snapshot) const;
    void add_wifi(MonitorView& view, const MonitorSnapshot& snapshot) const;
    void add_wifi_toggle(MonitorView& view, const MonitorSnapshot& snapshot) const;
    void add_wifi_status(MonitorView& view, const MonitorSnapshot& snapshot) const;
    void add_wifi_network(MonitorView& view, const MonitorSnapshot& snapshot) const;
    void add_wifi_choose(MonitorView& view, const MonitorSnapshot& snapshot) const;
    void add_wifi_mode(MonitorView& view, const MonitorSnapshot& snapshot) const;
    void add_wifi_address(MonitorView& view, const MonitorSnapshot& snapshot) const;
    void add_wifi_card(MonitorView& view, const MonitorSnapshot& snapshot) const;
    void add_wifi_lines(MonitorView& view, const MonitorSnapshot& snapshot) const;
    void add_char(char ch);
    void erase_char();
    void apply(MonitorRequest& request);
    void toggle(const MonitorSnapshot& snapshot, MonitorRequest& request);
    void pick_mode(const MonitorSnapshot& snapshot, MonitorRequest& request);
    void toggle_wifi(const MonitorSnapshot& snapshot, MonitorRequest& request);
    void pick_wifi_mode(const MonitorSnapshot& snapshot, MonitorRequest& request);
    Result key_off(Key key, char ch, const MonitorSnapshot& snapshot, MonitorRequest& request);

    char fields_[kFieldCount][kFieldBytes]{};
    bool editing_ = false;
    // The focused field takes the next character in place of what it holds.
    bool replace_ = false;
    bool refused_ = false;
    u32 focus_ = 0;
};

inline void NetworkPage::reset() {
    for (u32 i = 0; i < kFieldCount; ++i) {
        fields_[i][0] = '\0';
    }
    editing_ = false;
    replace_ = false;
    refused_ = false;
    focus_ = 0;
}

inline void NetworkPage::format_value(u32 value, char (&out)[kFieldBytes]) {
    out[0] = '\0';
    if (value != 0) {
        net::format_ip4(value, out, kFieldBytes);
    }
}

inline u32 NetworkPage::status_value(const MonitorSnapshot& snapshot, u32 field) {
    const net::IfaceStatus& wired = snapshot.network.wired;
    switch (field) {
    case 0:
        return wired.address;
    case 1:
        return wired.netmask;
    case 2:
        return wired.gateway;
    default:
        return wired.dns;
    }
}

inline const char* NetworkPage::state_text(const MonitorSnapshot& snapshot) {
    switch (snapshot.network.wired.state) {
    case net::IfaceState::NoCard:
        return "No wired network card found.";
    case net::IfaceState::Off:
        return "Switched off.";
    case net::IfaceState::NoLink:
        return "No cable.";
    case net::IfaceState::Configuring:
        return snapshot.network.wired_settings.mode == net::AddressMode::Automatic
                   ? "Asking for an address..."
                   : "Setting the address...";
    case net::IfaceState::Up:
        break;
    }
    return "";
}

inline void NetworkPage::start_editing(u32 address, u32 netmask, u32 gateway, u32 dns,
                                       u32 focus) {
    const u32 values[kFieldCount] = {address, netmask, gateway, dns};
    for (u32 i = 0; i < kFieldCount; ++i) {
        format_value(values[i], fields_[i]);
    }
    editing_ = true;
    replace_ = true;
    refused_ = false;
    focus_ = focus;
}

inline void NetworkPage::add_toggle(MonitorView& view, const MonitorSnapshot& snapshot) const {
    if (MonitorPart* part =
            network_page_detail::add_part(view, MonitorPartKind::Button, kToggleBox)) {
        part->action = MonitorAction::NetToggle;
        part->disabled = snapshot.network.wired.state == net::IfaceState::NoCard;
        network_page_detail::copy_into(part->text,
                                       snapshot.network.wired_settings.enabled ? "On" : "Off");
    }
}

inline void NetworkPage::add_status(MonitorView& view, const MonitorSnapshot& snapshot) const {
    if (snapshot.network.wired.state != net::IfaceState::Up) {
        network_page_detail::add_text(view, kStatusBox, state_text(snapshot), false);
        return;
    }
    network_page_detail::Text text;
    text.add("Connected   ");
    char address[kFieldBytes];
    format_value(snapshot.network.wired.address, address);
    text.add(address);
    if (snapshot.network.wired.gateway_answers) {
        text.add("   gateway answers");
    }
    network_page_detail::add_text(view, kStatusBox, text.text, false);
}

inline void NetworkPage::add_field(MonitorView& view, u32 field,
                                   const MonitorSnapshot& snapshot) const {
    if (MonitorPart* part =
            network_page_detail::add_part(view, MonitorPartKind::Field, field_box(field))) {
        part->action = MonitorAction::NetField;
        part->index = static_cast<u16>(field);
        part->disabled = !editing_;
        part->selected = editing_ && focus_ == field;
        if (editing_) {
            network_page_detail::copy_into(part->text, fields_[field]);
        } else {
            char text[kFieldBytes];
            format_value(status_value(snapshot, field), text);
            network_page_detail::copy_into(part->text, text);
        }
    }
}

inline void NetworkPage::add_card(MonitorView& view, const MonitorSnapshot& snapshot) const {
    const net::IfaceStatus& wired = snapshot.network.wired;
    if (wired.state == net::IfaceState::NoCard) {
        return;
    }
    network_page_detail::Text text;
    text.add(wired.card);
    text.add("   ");
    char mac[18];
    net::format_mac(wired.mac, mac);
    text.add(mac);
    if (!wired.link.up) {
        text.add("   no link");
    } else if (wired.link.mbps != 0) {
        text.add("   ");
        text.add_number(wired.link.mbps);
        text.add(" Mbit/s ");
        text.add(wired.link.full_duplex ? "full duplex" : "half duplex");
    }
    network_page_detail::add_text(view, kCardBox, text.text, false);
}

inline bool NetworkPage::wifi_unavailable(const MonitorSnapshot& snapshot) {
    const net::wifi::WifiState state = snapshot.network.wifi_radio.state;
    return state == net::wifi::WifiState::NoCard || state == net::wifi::WifiState::NoFirmware;
}

inline void NetworkPage::add_wifi_toggle(MonitorView& view,
                                         const MonitorSnapshot& snapshot) const {
    if (MonitorPart* part =
            network_page_detail::add_part(view, MonitorPartKind::Button, kWifiToggleBox)) {
        part->action = MonitorAction::WifiToggle;
        part->disabled = wifi_unavailable(snapshot);
        network_page_detail::copy_into(part->text,
                                       snapshot.network.wifi_settings.enabled ? "On" : "Off");
    }
}

inline void NetworkPage::add_wifi_status(MonitorView& view,
                                         const MonitorSnapshot& snapshot) const {
    const net::wifi::WifiStatus& radio = snapshot.network.wifi_radio;
    network_page_detail::Text text;
    char ssid[net::wifi::kSsidBytes + 1];
    net::wifi::format_ssid(radio.network, ssid);
    switch (radio.state) {
    case net::wifi::WifiState::NoCard:
        text.add("No WiFi card found.");
        break;
    case net::wifi::WifiState::NoFirmware:
        text.add("No WiFi firmware on the boot stick.");
        break;
    case net::wifi::WifiState::SwitchedOff:
        text.add("The radio is off: turn on the WiFi switch.");
        break;
    case net::wifi::WifiState::Off:
        text.add("Switched off.");
        break;
    case net::wifi::WifiState::Starting:
        text.add("Starting the radio...");
        break;
    case net::wifi::WifiState::CardFailed:
        text.add("The WiFi card stopped. Press l and see HOMBRE.LOG.");
        break;
    case net::wifi::WifiState::NoNetwork:
        text.add("Choose a network.");
        break;
    case net::wifi::WifiState::Deriving:
        text.add("Preparing the key...");
        break;
    case net::wifi::WifiState::Searching:
        text.add("Looking for ");
        text.add(ssid);
        text.add("...");
        break;
    case net::wifi::WifiState::Joining:
        text.add("Joining ");
        text.add(ssid);
        text.add("...");
        break;
    case net::wifi::WifiState::Handshaking:
        text.add("Checking the password...");
        break;
    case net::wifi::WifiState::WrongPassword:
        text.add(ssid);
        text.add(" did not take the password.");
        break;
    case net::wifi::WifiState::Unsupported:
        text.add(ssid);
        text.add(" uses security Hombre lacks.");
        break;
    case net::wifi::WifiState::Connected:
        if (snapshot.network.wifi.state == net::IfaceState::Up) {
            text.add("Connected   ");
            char address[kFieldBytes];
            format_value(snapshot.network.wifi.address, address);
            text.add(address);
            if (snapshot.network.wifi.gateway_answers) {
                text.add("   gateway answers");
            }
        } else {
            text.add("Asking for an address...");
        }
        break;
    }
    network_page_detail::add_text(view, kWifiStatusBox, text.text, false);
}

inline void NetworkPage::add_wifi_network(MonitorView& view,
                                          const MonitorSnapshot& snapshot) const {
    network_page_detail::add_text(view, kWifiNetworkLabelBox, "Network", false);
    network_page_detail::Text text;
    if (snapshot.network.wifi_radio.network.length == 0) {
        text.add("None chosen.");
    } else {
        char ssid[net::wifi::kSsidBytes + 1];
        net::wifi::format_ssid(snapshot.network.wifi_radio.network, ssid);
        text.add(ssid);
    }
    network_page_detail::add_text(view, kWifiNetworkBox, text.text, false);
}

inline void NetworkPage::add_wifi_choose(MonitorView& view,
                                         const MonitorSnapshot& snapshot) const {
    const net::wifi::WifiState state = snapshot.network.wifi_radio.state;
    if (MonitorPart* part =
            network_page_detail::add_part(view, MonitorPartKind::Button, kWifiChooseBox)) {
        part->action = MonitorAction::WifiChoose;
        part->disabled = wifi_unavailable(snapshot) ||
                         state == net::wifi::WifiState::SwitchedOff ||
                         state == net::wifi::WifiState::Off;
        network_page_detail::copy_into(part->text, "Choose");
    }
}

inline void NetworkPage::add_wifi_mode(MonitorView& view,
                                       const MonitorSnapshot& snapshot) const {
    if (MonitorPart* part =
            network_page_detail::add_part(view, MonitorPartKind::Button, kWifiModeBox)) {
        part->action = MonitorAction::WifiMode;
        network_page_detail::copy_into(
            part->text, snapshot.network.wifi_settings.mode == net::AddressMode::Manual
                            ? "Manual"
                            : "Automatic");
    }
}

inline void NetworkPage::add_wifi_address(MonitorView& view,
                                          const MonitorSnapshot& snapshot) const {
    network_page_detail::add_text(view, kWifiAddressLabelBox, "Address", false);
    const net::IfaceStatus& wifi = snapshot.network.wifi;
    if (wifi.state != net::IfaceState::Up) {
        return;
    }
    network_page_detail::Text text;
    char address[kFieldBytes];
    format_value(wifi.address, address);
    text.add(address);
    u32 prefix = 0;
    net::netmask_prefix(wifi.netmask, prefix);
    text.add('/');
    text.add_number(prefix);
    text.add(" gateway ");
    char gateway[kFieldBytes];
    format_value(wifi.gateway, gateway);
    text.add(gateway);
    network_page_detail::add_text(view, kWifiAddressBox, text.text, false);
}

inline void NetworkPage::add_wifi_card(MonitorView& view,
                                       const MonitorSnapshot& snapshot) const {
    const net::wifi::WifiStatus& radio = snapshot.network.wifi_radio;
    if (radio.card[0] == '\0') {
        return;
    }
    network_page_detail::Text text;
    text.add(radio.card);
    text.add("   ");
    char mac[18];
    net::format_mac(radio.mac, mac);
    text.add(mac);
    if (radio.state == net::wifi::WifiState::Connected) {
        text.add("   ");
        text.add_signed(radio.signal_dbm);
        text.add(" dBm   channel ");
        text.add_number(radio.channel);
    }
    network_page_detail::add_text(view, kWifiCardBox, text.text, false);
}

inline void NetworkPage::add_wifi_lines(MonitorView& view,
                                        const MonitorSnapshot& snapshot) const {
    for (u32 i = 0; i < 2; ++i) {
        network_page_detail::add_text(view, wifi_line_box(i),
                                      snapshot.network.wifi_lines[i + 1], false);
    }
}

inline void NetworkPage::add_wifi(MonitorView& view, const MonitorSnapshot& snapshot) const {
    network_page_detail::add_group(view, kWifiGroupBox, "WIFI");
    add_wifi_toggle(view, snapshot);
    add_wifi_status(view, snapshot);
    add_wifi_network(view, snapshot);
    add_wifi_choose(view, snapshot);
    add_wifi_address(view, snapshot);
    add_wifi_mode(view, snapshot);
    add_wifi_card(view, snapshot);
    add_wifi_lines(view, snapshot);
}

inline void NetworkPage::layout(MonitorView& view, const MonitorSnapshot& snapshot) const {
    network_page_detail::add_group(view, kGroupBox, "WIRED");
    add_toggle(view, snapshot);
    add_status(view, snapshot);
    network_page_detail::add_text(view, kAddressBox, "Address", false);
    const bool manual =
        editing_ || snapshot.network.wired_settings.mode == net::AddressMode::Manual;
    if (MonitorPart* part =
            network_page_detail::add_part(view, MonitorPartKind::Button, kModeBox)) {
        part->action = MonitorAction::NetMode;
        network_page_detail::copy_into(part->text, manual ? "Manual" : "Automatic");
    }
    for (u32 i = 0; i < kFieldCount; ++i) {
        network_page_detail::add_text(view, label_box(i), kFieldLabels[i], false);
        add_field(view, i, snapshot);
    }
    if (MonitorPart* part =
            network_page_detail::add_part(view, MonitorPartKind::Button, kApplyBox)) {
        part->action = MonitorAction::NetApply;
        part->disabled = !editing_;
        part->selected = editing_ && focus_ == kApplyFocus;
        network_page_detail::copy_into(part->text, "Apply");
    }
    add_card(view, snapshot);
    if (snapshot.network.save_failures > 0) {
        network_page_detail::add_text(view, kSaveBox,
                                      "Saving the settings on the boot stick failed.", true);
    } else if (snapshot.network.saved_on_stick) {
        network_page_detail::add_text(view, kSaveBox, "Settings are kept on the boot stick.",
                                      false);
    } else {
        network_page_detail::add_text(
            view, kSaveBox, "Settings last until the machine is switched off.", false);
    }
    if (refused_) {
        network_page_detail::add_text(
            view, kWarningBox, "The address, netmask or gateway is not valid.", true);
    }
    add_wifi(view, snapshot);
    network_page_detail::add_text(
        view, kHelpBox,
        "o, a: wired on/off, address. w, i: WiFi on/off, address. n: networks.", false);
    network_page_detail::add_text(
        view, kKeysBox, "Tab steps through the fields, Enter applies, Esc goes back.", false);
    network_page_detail::add_text(view, kLogBox, "l saves the log to the boot stick.", false);
}

inline void NetworkPage::add_char(char ch) {
    if (focus_ >= kFieldCount) {
        return;
    }
    char* field = fields_[focus_];
    if (replace_) {
        field[0] = '\0';
        replace_ = false;
    }
    u32 length = 0;
    while (length < kFieldBytes - 1 && field[length] != '\0') {
        ++length;
    }
    if (length + 1 < kFieldBytes) {
        field[length] = ch;
        field[length + 1] = '\0';
    }
}

inline void NetworkPage::erase_char() {
    if (focus_ >= kFieldCount) {
        return;
    }
    char* field = fields_[focus_];
    u32 length = 0;
    while (field[length] != '\0') {
        ++length;
    }
    if (length != 0) {
        field[length - 1] = '\0';
    }
    replace_ = false;
}

// The first field to fix, in the order the page names them, so a refused
// apply leaves the keys where the editing starts again.
inline u32 NetworkPage::first_bad_field(const net::IfaceSettings& settings) {
    u32 prefix = 0;
    const u32 network = settings.address & settings.netmask;
    const u32 broadcast = network | ~settings.netmask;
    if (settings.address == 0 || (settings.address & 0xFF000000u) == 0x7F000000u ||
        settings.address >= 0xE0000000u || settings.address == network ||
        settings.address == broadcast) {
        return 0;
    }
    if (!net::netmask_prefix(settings.netmask, prefix) || prefix < 1 || prefix > 30) {
        return 1;
    }
    if (settings.gateway != 0 &&
        ((settings.gateway & settings.netmask) != network ||
         settings.gateway == settings.address || settings.gateway == network ||
         settings.gateway == broadcast)) {
        return 2;
    }
    if (settings.dns >= 0xE0000000u) {
        return 3;
    }
    return 0;
}

inline void NetworkPage::apply(MonitorRequest& request) {
    u32 values[kFieldCount]{};
    u32 bad = kFieldCount;
    for (u32 i = 0; i < kFieldCount; ++i) {
        if (fields_[i][0] != '\0' && !net::parse_ip4(fields_[i], values[i])) {
            bad = i;
            break;
        }
    }
    net::IfaceSettings settings{};
    settings.enabled = true;
    settings.mode = net::AddressMode::Manual;
    settings.address = values[0];
    settings.netmask = values[1];
    settings.gateway = values[2];
    settings.dns = values[3];
    if (bad == kFieldCount && !net::manual_settings_valid(settings)) {
        bad = first_bad_field(settings);
    }
    if (bad != kFieldCount) {
        editing_ = true;
        refused_ = true;
        replace_ = true;
        focus_ = bad;
        return;
    }
    request.op = MonitorOp::SetNetwork;
    request.iface = 0;
    request.net = settings;
    editing_ = false;
    refused_ = false;
}

inline void NetworkPage::toggle(const MonitorSnapshot& snapshot, MonitorRequest& request) {
    if (snapshot.network.wired.state == net::IfaceState::NoCard) {
        return;
    }
    request.op = MonitorOp::SetNetwork;
    request.iface = 0;
    request.net = snapshot.network.wired_settings;
    request.net.enabled = !request.net.enabled;
}

inline void NetworkPage::send_automatic(const MonitorSnapshot& snapshot,
                                        MonitorRequest& request) {
    request.op = MonitorOp::SetNetwork;
    request.iface = 0;
    request.net = snapshot.network.wired_settings;
    request.net.mode = net::AddressMode::Automatic;
}

inline void NetworkPage::pick_mode(const MonitorSnapshot& snapshot, MonitorRequest& request) {
    if (snapshot.network.wired_settings.mode == net::AddressMode::Manual) {
        send_automatic(snapshot, request);
        return;
    }
    const net::IfaceStatus& status = snapshot.network.wired;
    start_editing(status.address, status.netmask, status.gateway, status.dns, 0);
}

inline void NetworkPage::send_wifi_automatic(const MonitorSnapshot& snapshot,
                                             MonitorRequest& request) {
    request.op = MonitorOp::SetNetwork;
    request.iface = 1;
    request.net = snapshot.network.wifi_settings;
    request.net.mode = net::AddressMode::Automatic;
}

inline void NetworkPage::toggle_wifi(const MonitorSnapshot& snapshot,
                                     MonitorRequest& request) {
    if (wifi_unavailable(snapshot)) {
        return;
    }
    request.op = MonitorOp::SetNetwork;
    request.iface = 1;
    request.net = snapshot.network.wifi_settings;
    request.net.enabled = !request.net.enabled;
}

inline void NetworkPage::pick_wifi_mode(const MonitorSnapshot& snapshot,
                                        MonitorRequest& request) {
    if (snapshot.network.wifi_settings.mode == net::AddressMode::Manual) {
        send_wifi_automatic(snapshot, request);
    }
}

inline NetworkPage::Result NetworkPage::key_off(Key key, char ch,
                                                const MonitorSnapshot& snapshot,
                                                MonitorRequest& request) {
    if (key == Key::Escape) {
        return Result::Leave;
    }
    if (key == Key::Tab) {
        const net::IfaceSettings& settings = snapshot.network.wired_settings;
        if (settings.mode == net::AddressMode::Manual) {
            start_editing(settings.address, settings.netmask, settings.gateway, settings.dns, 0);
        }
        return Result::None;
    }
    if (key != Key::Character) {
        return Result::None;
    }
    if (lower(ch) == 'o') {
        toggle(snapshot, request);
    } else if (lower(ch) == 'a') {
        pick_mode(snapshot, request);
    } else if (lower(ch) == 'w') {
        toggle_wifi(snapshot, request);
    } else if (lower(ch) == 'i') {
        pick_wifi_mode(snapshot, request);
    } else if (lower(ch) == 'l') {
        request.op = MonitorOp::SaveLog;
    }
    return Result::None;
}

inline NetworkPage::Result NetworkPage::key(Key key, char ch, const MonitorSnapshot& snapshot,
                                            MonitorRequest& request) {
    if (!editing_) {
        return key_off(key, ch, snapshot, request);
    }
    switch (key) {
    case Key::Character:
        if ((ch >= '0' && ch <= '9') || ch == '.') {
            add_char(ch);
        }
        return Result::None;
    case Key::Backspace:
        erase_char();
        return Result::None;
    case Key::Up:
        if (focus_ > 0) {
            --focus_;
            replace_ = true;
        }
        return Result::None;
    case Key::Tab:
    case Key::Down:
        if (focus_ < kApplyFocus) {
            ++focus_;
            replace_ = true;
        }
        return Result::None;
    case Key::Enter:
        if (focus_ < kApplyFocus) {
            ++focus_;
            replace_ = true;
        } else {
            apply(request);
        }
        return Result::None;
    case Key::Escape:
        editing_ = false;
        refused_ = false;
        return Result::None;
    }
    return Result::None;
}

inline void NetworkPage::click(MonitorAction action, u32 index,
                               const MonitorSnapshot& snapshot, MonitorRequest& request) {
    if (action == MonitorAction::NetToggle) {
        toggle(snapshot, request);
    } else if (action == MonitorAction::NetMode) {
        if (editing_) {
            editing_ = false;
            refused_ = false;
            send_automatic(snapshot, request);
        } else {
            pick_mode(snapshot, request);
        }
    } else if (action == MonitorAction::NetField && index < kFieldCount) {
        if (editing_) {
            focus_ = index;
            replace_ = true;
        } else if (snapshot.network.wired_settings.mode == net::AddressMode::Manual) {
            const net::IfaceSettings& settings = snapshot.network.wired_settings;
            start_editing(settings.address, settings.netmask, settings.gateway, settings.dns,
                          index);
        }
    } else if (action == MonitorAction::NetApply && editing_) {
        apply(request);
    } else if (action == MonitorAction::WifiToggle) {
        toggle_wifi(snapshot, request);
    } else if (action == MonitorAction::WifiMode) {
        pick_wifi_mode(snapshot, request);
    }
}

}
