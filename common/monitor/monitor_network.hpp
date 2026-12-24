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

#include "../crypto/pbkdf2.hpp"
#include "../crypto/wipe.hpp"
#include "../devlink/pairing.hpp"
#include "../format.hpp"
#include "../types.hpp"
#include "monitor_request.hpp"
#include "monitor_snapshot.hpp"
#include "monitor_view.hpp"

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

    void add_field(const char* s, u32 width) {
        bool ended = false;
        for (u32 i = 0; i < width; ++i) {
            char c = ' ';
            if (!ended) {
                c = s[i];
                if (c == '\0') {
                    ended = true;
                    c = ' ';
                }
            }
            add(c);
        }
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

// What the Network, Theme and Hardware tabs say of where their settings
// live.
inline const char* save_status_text(const MonitorNetwork& network) {
    if (network.save_failures > 0) {
        return "Saving the settings on the boot medium failed.";
    }
    return network.saved_on_boot_volume ? "Settings are kept on the boot medium."
                                        : "Settings last until the machine is switched off.";
}

}

// The Network tab: the wired and wireless cards' state and address, the four
// fields of a manual address while they are edited, and the panel that picks
// a wireless network and takes its password.
class NetworkPage {
public:
    enum class Key : u8 { Up, Down, Tab, Enter, Escape, Backspace, Character };
    enum class Result : u8 { None, Leave };
    enum class Panel : u8 { Main, Networks, Address, DevLink };
    enum class Step : u8 { List, Name, Password };

    void reset();
    void layout(MonitorView& view, const MonitorSnapshot& snapshot) const;
    Result key(Key key, char ch, const MonitorSnapshot& snapshot, MonitorRequest& request);
    void click(MonitorAction action, u32 index, const MonitorSnapshot& snapshot,
               MonitorRequest& request);
    // True while a field takes every key, so that digits are typed rather
    // than pick tabs.
    bool editing() const {
        return panel_ == Panel::Address || step_ == Step::Name || step_ == Step::Password;
    }

private:
    static constexpr u32 kFieldCount = 4;
    static constexpr u32 kFieldBytes = 16;
    static constexpr u32 kApplyFocus = kFieldCount;
    static constexpr u32 kPasswordFocusCount = 4;
    static constexpr u32 kPasswordShownBytes = 34;
    static constexpr u32 kPeerRows = 4;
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
    static constexpr Rect kNetworksGroupBox{18, 31, 621, 348};
    static constexpr Rect kNetworksHeaderBox{30, 45, 613, 54};
    static constexpr Rect kNetworksStatusBox{26, 262, 613, 271};
    static constexpr Rect kNameLabelBox{26, 280, 113, 289};
    static constexpr Rect kNameBox{122, 276, 400, 293};
    static constexpr Rect kPasswordLabelBox{26, 298, 113, 307};
    static constexpr Rect kPasswordBox{122, 294, 400, 311};
    static constexpr Rect kShowBox{410, 294, 470, 311};
    static constexpr Rect kJoinBox{480, 294, 540, 311};
    static constexpr Rect kCancelBox{548, 294, 613, 311};
    static constexpr Rect kForgetBox{26, 318, 160, 335};
    static constexpr Rect kNetworksWarningBox{170, 322, 613, 331};
    static constexpr Rect kDevLinkGroupBox{18, 31, 621, 348};
    static constexpr Rect kDevLinkToggleBox{26, 45, 89, 62};
    static constexpr Rect kDevLinkStatusBox{98, 49, 613, 58};
    static constexpr Rect kDevLinkIdentityBox{26, 70, 613, 79};
    static constexpr Rect kDevLinkHeaderBox{26, 90, 613, 99};
    static constexpr Rect kDevLinkPairingBox{26, 160, 613, 169};
    static constexpr Rect kDevLinkPairCodeBox{26, 172, 613, 181};
    static constexpr Rect kDevLinkEventBox{26, 196, 613, 205};
    static constexpr const char* kFieldLabels[kFieldCount] = {"IP address", "Netmask", "Gateway",
                                                              "DNS"};
    static constexpr const char* kUnsupportedWarning =
        "Hombre cannot join this kind of network.";
    static constexpr const char* kByteWarning = "Only letters, digits and ASCII symbols.";
    static constexpr const char* kLengthWarning = "The password must be 8 to 63 characters.";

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

    static constexpr Rect network_row_box(u32 row) {
        const i32 y = 58 + static_cast<i32>(row) * 12;
        return Rect{26, y, 613, y + 10};
    }

    static constexpr Rect devlink_row_box(u32 row) {
        const i32 y = 102 + static_cast<i32>(row) * 12;
        return Rect{26, y, 613, y + 8};
    }

    static char lower(char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    }
    static void format_value(u32 value, char (&out)[kFieldBytes]);
    static u32 status_value(const MonitorSnapshot& snapshot, u32 field);
    static const char* state_text(const MonitorSnapshot& snapshot);
    static const char* security_text(net::wifi::Security security);
    static u32 network_count(const MonitorSnapshot& snapshot);
    static u32 devlink_row_count(const MonitorSnapshot& snapshot);
    static bool wifi_unavailable(const MonitorSnapshot& snapshot);
    static bool wifi_can_choose(const MonitorSnapshot& snapshot);
    static u32 first_bad_field(const net::IfaceSettings& settings);
    static void add_network_text(network_page_detail::Text& text,
                                 const net::wifi::ScanEntry& entry);

    bool other_chosen(const MonitorSnapshot& snapshot) const;
    bool password_valid() const;
    void start_editing(const MonitorSnapshot& snapshot, u32 focus);
    void add_main(MonitorView& view, const MonitorSnapshot& snapshot) const;
    void add_address(MonitorView& view, const MonitorSnapshot& snapshot) const;
    void add_networks(MonitorView& view, const MonitorSnapshot& snapshot) const;
    void add_devlink(MonitorView& view, const MonitorSnapshot& snapshot) const;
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
    void send_automatic(const MonitorSnapshot& snapshot, MonitorRequest& request);
    void pick_mode(const MonitorSnapshot& snapshot, MonitorRequest& request);
    void toggle_wifi(const MonitorSnapshot& snapshot, MonitorRequest& request);
    void pick_wifi_mode(const MonitorSnapshot& snapshot, MonitorRequest& request);
    Result key_off(Key key, char ch, const MonitorSnapshot& snapshot, MonitorRequest& request);
    Result key_devlink(Key key, char ch, const MonitorSnapshot& snapshot,
                       MonitorRequest& request);
    static void toggle_devlink(const MonitorSnapshot& snapshot, MonitorRequest& request);
    Result key_address(Key key, char ch, MonitorRequest& request);
    Result key_networks(Key key, char ch, const MonitorSnapshot& snapshot,
                        MonitorRequest& request);
    Result key_list(Key key, char ch, const MonitorSnapshot& snapshot, MonitorRequest& request);
    Result key_name(Key key, char ch, const MonitorSnapshot& snapshot, MonitorRequest& request);
    Result key_password(Key key, char ch, const MonitorSnapshot& snapshot,
                        MonitorRequest& request);
    void open_networks(const MonitorSnapshot& snapshot, MonitorRequest& request);
    void rescan(MonitorRequest& request);
    void move_row(i32 delta, const MonitorSnapshot& snapshot);
    void move_devlink_row(i32 delta, const MonitorSnapshot& snapshot);
    void pick(u32 index, const MonitorSnapshot& snapshot, MonitorRequest& request);
    void to_name();
    void to_password();
    void join(MonitorRequest& request);
    void cancel();
    void wipe_password();

    char fields_[kFieldCount][kFieldBytes]{};
    Panel panel_ = Panel::Main;
    // The interface the address editor works on: 0 wired, 1 WiFi.
    u8 iface_ = 0;
    Step step_ = Step::List;
    u32 row_ = 0;
    net::wifi::Ssid other_ssid_{};
    char name_[net::wifi::kSsidBytes + 1]{};
    char password_[net::wifi::kPassphraseMax + 1]{};
    u32 password_length_ = 0;
    bool show_ = false;
    // The focused field takes the next character in place of what it holds.
    bool replace_ = false;
    bool refused_ = false;
    u32 focus_ = 0;
    const char* warning_ = nullptr;

    friend struct NetworkPageTest;
};

inline void NetworkPage::reset() {
    for (u32 i = 0; i < kFieldCount; ++i) {
        fields_[i][0] = '\0';
    }
    panel_ = Panel::Main;
    iface_ = 0;
    step_ = Step::List;
    row_ = 0;
    other_ssid_ = net::wifi::Ssid{};
    name_[0] = '\0';
    wipe_password();
    show_ = false;
    replace_ = false;
    refused_ = false;
    focus_ = 0;
    warning_ = nullptr;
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

inline void NetworkPage::start_editing(const MonitorSnapshot& snapshot, u32 focus) {
    const bool wireless = iface_ == 1;
    const net::IfaceSettings& settings =
        wireless ? snapshot.network.wifi_settings : snapshot.network.wired_settings;
    const net::IfaceStatus& status =
        wireless ? snapshot.network.wifi : snapshot.network.wired;
    const u32 values[kFieldCount] = {
        settings.address != 0 ? settings.address : status.address,
        settings.address != 0 ? settings.netmask : status.netmask,
        settings.address != 0 ? settings.gateway : status.gateway,
        settings.address != 0 ? settings.dns : status.dns};
    for (u32 i = 0; i < kFieldCount; ++i) {
        format_value(values[i], fields_[i]);
    }
    panel_ = Panel::Address;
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
        part->disabled = panel_ != Panel::Address;
        part->selected = panel_ == Panel::Address && focus_ == field;
        if (panel_ == Panel::Address) {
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

inline bool NetworkPage::wifi_can_choose(const MonitorSnapshot& snapshot) {
    const net::wifi::WifiState state = snapshot.network.wifi_radio.state;
    return !wifi_unavailable(snapshot) && state != net::wifi::WifiState::SwitchedOff &&
           state != net::wifi::WifiState::Off;
}

inline const char* NetworkPage::security_text(net::wifi::Security security) {
    switch (security) {
    case net::wifi::Security::Open:
        return "Open";
    case net::wifi::Security::Wpa2Psk:
        return "WPA2";
    case net::wifi::Security::Unsupported:
        break;
    }
    return "Unsupported";
}

inline u32 NetworkPage::network_count(const MonitorSnapshot& snapshot) {
    const u32 count = snapshot.network.network_count;
    return count < net::wifi::kMaxScanEntries ? count : net::wifi::kMaxScanEntries;
}

inline u32 NetworkPage::devlink_row_count(const MonitorSnapshot& snapshot) {
    const u32 count = snapshot.network.devlink.peer_count;
    return count < kPeerRows ? count : kPeerRows;
}

inline bool NetworkPage::other_chosen(const MonitorSnapshot& snapshot) const {
    return row_ >= network_count(snapshot);
}

inline bool NetworkPage::password_valid() const {
    u8 psk[32];
    const bool valid =
        crypto::wpa_passphrase_valid(password_) || crypto::wpa_parse_hex_psk(password_, psk);
    crypto::secure_zero(psk, sizeof psk);
    return valid;
}

inline void NetworkPage::wipe_password() {
    crypto::secure_zero(password_, sizeof password_);
    password_length_ = 0;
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
        text.add("No WiFi firmware on the boot medium.");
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
    if (MonitorPart* part =
            network_page_detail::add_part(view, MonitorPartKind::Button, kWifiChooseBox)) {
        part->action = MonitorAction::WifiChoose;
        part->disabled = !wifi_can_choose(snapshot);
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

inline void NetworkPage::add_address(MonitorView& view,
                                     const MonitorSnapshot& snapshot) const {
    network_page_detail::add_group(view, kGroupBox,
                                   iface_ == 1 ? "WIFI ADDRESS" : "WIRED");
    network_page_detail::add_text(view, kAddressBox, "Address", false);
    if (MonitorPart* part =
            network_page_detail::add_part(view, MonitorPartKind::Button, kModeBox)) {
        part->action = iface_ == 1 ? MonitorAction::WifiMode : MonitorAction::NetMode;
        network_page_detail::copy_into(part->text, "Manual");
    }
    for (u32 i = 0; i < kFieldCount; ++i) {
        network_page_detail::add_text(view, label_box(i), kFieldLabels[i], false);
        add_field(view, i, snapshot);
    }
    if (MonitorPart* part =
            network_page_detail::add_part(view, MonitorPartKind::Button, kApplyBox)) {
        part->action = MonitorAction::NetApply;
        part->selected = focus_ == kApplyFocus;
        network_page_detail::copy_into(part->text, "Apply");
    }
    if (refused_) {
        network_page_detail::add_text(
            view, kWarningBox, "The address, netmask or gateway is not valid.", true);
    }
}

inline void NetworkPage::add_main(MonitorView& view, const MonitorSnapshot& snapshot) const {
    network_page_detail::add_group(view, kGroupBox, "WIRED");
    add_toggle(view, snapshot);
    add_status(view, snapshot);
    network_page_detail::add_text(view, kAddressBox, "Address", false);
    if (MonitorPart* part =
            network_page_detail::add_part(view, MonitorPartKind::Button, kModeBox)) {
        part->action = MonitorAction::NetMode;
        network_page_detail::copy_into(
            part->text, snapshot.network.wired_settings.mode == net::AddressMode::Manual
                            ? "Manual"
                            : "Automatic");
    }
    for (u32 i = 0; i < kFieldCount; ++i) {
        network_page_detail::add_text(view, label_box(i), kFieldLabels[i], false);
        add_field(view, i, snapshot);
    }
    if (MonitorPart* part =
            network_page_detail::add_part(view, MonitorPartKind::Button, kApplyBox)) {
        part->action = MonitorAction::NetApply;
        part->disabled = true;
        network_page_detail::copy_into(part->text, "Apply");
    }
    add_card(view, snapshot);
    network_page_detail::add_text(view, kSaveBox,
                                  network_page_detail::save_status_text(snapshot.network),
                                  snapshot.network.save_failures > 0);
    if (refused_) {
        network_page_detail::add_text(
            view, kWarningBox, "The address, netmask or gateway is not valid.", true);
    }
    add_wifi(view, snapshot);
    network_page_detail::add_text(
        view, kHelpBox, "o a: wired, w i: WiFi, n: networks, d: dev link.", false);
    network_page_detail::add_text(
        view, kKeysBox, "Tab steps through the fields, Enter applies, Esc goes back.", false);
    network_page_detail::add_text(view, kLogBox, "l saves the log to the boot medium.", false);
}

inline void NetworkPage::add_network_text(network_page_detail::Text& text,
                                          const net::wifi::ScanEntry& entry) {
    char ssid[net::wifi::kSsidBytes + 1];
    net::wifi::format_ssid(entry.ssid, ssid);
    text.add_field(ssid, 36);
    text.add("  ");
    text.add_signed(entry.signal_dbm);
    text.add(" dBm");
    while (text.length < 48) {
        text.add(' ');
    }
    text.add_number(entry.channel);
    while (text.length < 58) {
        text.add(' ');
    }
    text.add(security_text(entry.security));
}

inline void NetworkPage::add_networks(MonitorView& view,
                                      const MonitorSnapshot& snapshot) const {
    network_page_detail::add_group(view, kNetworksGroupBox, "WIFI NETWORKS");
    network_page_detail::Text header;
    header.add_field("Network", 38);
    header.add_field("Signal", 10);
    header.add_field("Channel", 10);
    header.add("Security");
    network_page_detail::add_text(view, kNetworksHeaderBox, header.text, false);

    const u32 count = network_count(snapshot);
    for (u32 i = 0; i < count; ++i) {
        if (MonitorPart* part = network_page_detail::add_part(view, MonitorPartKind::Button,
                                                              network_row_box(i))) {
            part->action = MonitorAction::WifiRow;
            part->index = static_cast<u16>(i);
            part->selected = row_ == i;
            part->align_left = true;
            network_page_detail::Text text;
            add_network_text(text, snapshot.network.networks[i]);
            network_page_detail::copy_into(part->text, text.text);
        }
    }
    if (MonitorPart* part = network_page_detail::add_part(view, MonitorPartKind::Button,
                                                          network_row_box(count))) {
        part->action = MonitorAction::WifiOther;
        part->selected = row_ == count;
        part->align_left = true;
        network_page_detail::copy_into(part->text, "Other network...");
    }

    network_page_detail::Text status;
    if (snapshot.network.wifi_radio.scanning) {
        status.add("Searching...");
    } else if (count == 0) {
        status.add("No networks found.");
    } else {
        status.add("Found ");
        status.add_number(count);
        status.add(" networks.");
    }
    if (snapshot.network.wifi_radio.state == net::wifi::WifiState::Connected) {
        status.add(" Searching again drops the connection for a moment.");
    }
    network_page_detail::add_text(view, kNetworksStatusBox, status.text, false);

    if (step_ != Step::List && other_chosen(snapshot)) {
        network_page_detail::add_text(view, kNameLabelBox, "Name", false);
        if (MonitorPart* part =
                network_page_detail::add_part(view, MonitorPartKind::Field, kNameBox)) {
            part->action = MonitorAction::WifiName;
            part->selected = step_ == Step::Name;
            part->disabled = step_ != Step::Name;
            network_page_detail::copy_into(part->text, name_);
        }
    }

    if (step_ != Step::List) {
        network_page_detail::add_text(view, kPasswordLabelBox, "Password", false);
        if (MonitorPart* part =
                network_page_detail::add_part(view, MonitorPartKind::Field, kPasswordBox)) {
            part->action = MonitorAction::WifiPassword;
            part->selected = step_ == Step::Password && focus_ == 0;
            network_page_detail::Text text;
            const u32 first = password_length_ > kPasswordShownBytes
                                  ? password_length_ - kPasswordShownBytes
                                  : 0;
            for (u32 i = first; i < password_length_; ++i) {
                text.add(show_ ? password_[i] : '*');
            }
            network_page_detail::copy_into(part->text, text.text);
            crypto::secure_zero(&text, sizeof text);
        }
        if (MonitorPart* part =
                network_page_detail::add_part(view, MonitorPartKind::Button, kShowBox)) {
            part->action = MonitorAction::WifiShow;
            part->selected = step_ == Step::Password && focus_ == 1;
            network_page_detail::copy_into(part->text, show_ ? "Hide" : "Show");
        }
        if (MonitorPart* part =
                network_page_detail::add_part(view, MonitorPartKind::Button, kJoinBox)) {
            part->action = MonitorAction::WifiJoin;
            part->selected = step_ == Step::Password && focus_ == 2;
            network_page_detail::copy_into(part->text, "Join");
        }
        if (MonitorPart* part =
                network_page_detail::add_part(view, MonitorPartKind::Button, kCancelBox)) {
            part->action = MonitorAction::WifiCancel;
            part->selected = step_ == Step::Password && focus_ == 3;
            network_page_detail::copy_into(part->text, "Cancel");
        }
    }

    if (snapshot.network.wifi_radio.network.length != 0) {
        if (MonitorPart* part =
                network_page_detail::add_part(view, MonitorPartKind::Button, kForgetBox)) {
            part->action = MonitorAction::WifiForget;
            network_page_detail::copy_into(part->text, "Forget network");
        }
    }
    if (warning_ != nullptr) {
        network_page_detail::add_text(view, kNetworksWarningBox, warning_, true);
    }
    network_page_detail::add_text(
        view, kHelpBox, "Up, Down and Enter pick a network. r searches again. Esc goes back.",
        false);
    network_page_detail::add_text(
        view, kKeysBox, "Tab steps through the fields, Enter joins, Esc goes back.", false);
}

inline void NetworkPage::add_devlink(MonitorView& view,
                                     const MonitorSnapshot& snapshot) const {
    const devlink::DevLinkStatus& status = snapshot.network.devlink;
    network_page_detail::add_group(view, kDevLinkGroupBox, "DEV LINK");
    if (MonitorPart* part = network_page_detail::add_part(view, MonitorPartKind::Button,
                                                          kDevLinkToggleBox)) {
        network_page_detail::copy_into(part->text, status.on ? "On" : "Off");
        part->action = MonitorAction::DevLinkToggle;
    }
    {
        network_page_detail::Text text;
        if (!status.on) {
            text.add("Off.");
        } else if (status.port_busy) {
            text.add("Port 6510 in use.");
        } else if (!status.ready) {
            text.add("Waiting for a key...");
        } else if (status.connected) {
            char address[16];
            net::format_ip4(status.peer_addr, address, sizeof address);
            text.add("Connected: ");
            text.add(status.peer_name);
            text.add(" (");
            text.add(address);
            text.add(")");
        } else {
            text.add("On, port 6510. Not connected.");
        }
        network_page_detail::add_text(view, kDevLinkStatusBox, text.text, false);
    }
    {
        char fingerprint[20];
        devlink::format_fingerprint(status.fingerprint, fingerprint);
        network_page_detail::Text text;
        text.add("This machine: ");
        text.add(fingerprint);
        network_page_detail::add_text(view, kDevLinkIdentityBox, text.text, false);
    }
    network_page_detail::add_text(view, kDevLinkHeaderBox, "Paired PCs", false);
    const u32 rows = devlink_row_count(snapshot);
    for (u32 row = 0; row < rows; ++row) {
        if (MonitorPart* part = network_page_detail::add_part(
                view, MonitorPartKind::Row, devlink_row_box(row))) {
            part->selected = row_ == row;
            char fingerprint[20];
            devlink::format_fingerprint(status.peer_fps[row], fingerprint);
            network_page_detail::Text text;
            text.add(status.peer_names[row]);
            text.add("   ");
            text.add(fingerprint);
            network_page_detail::copy_into(part->text, text.text);
        }
    }
    if (status.pairing_open) {
        network_page_detail::add_text(view, kDevLinkPairingBox,
                                      "Pairing open: run devlink.py pair on the PC.", false);
    }
    if (status.pairing_asks) {
        char code[8];
        devlink::format_code(status.pairing_code, code);
        network_page_detail::Text text;
        text.add("Code ");
        text.add(code);
        text.add(" from ");
        text.add(status.pairing_name);
        text.add(". Same on the PC? y/n");
        network_page_detail::add_text(view, kDevLinkPairCodeBox, text.text, true);
    }
    if (status.not_saved) {
        network_page_detail::add_text(view, kDevLinkEventBox,
                                      "Not saved to the boot medium; trying again.", true);
    } else {
        network_page_detail::add_text(view, kDevLinkEventBox, status.last_event, false);
    }
    network_page_detail::add_text(
        view, kHelpBox, "o: on/off. p: pair a PC. Up, Down, r: remove a PC. Esc goes back.",
        false);
    network_page_detail::add_text(
        view, kKeysBox, "The link takes programs and kernels only from paired PCs.", false);
}

inline void NetworkPage::layout(MonitorView& view, const MonitorSnapshot& snapshot) const {
    if (panel_ == Panel::Networks) {
        add_networks(view, snapshot);
    } else if (panel_ == Panel::Address) {
        add_address(view, snapshot);
    } else if (panel_ == Panel::DevLink) {
        add_devlink(view, snapshot);
    } else {
        add_main(view, snapshot);
    }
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
        panel_ = Panel::Address;
        refused_ = true;
        replace_ = true;
        focus_ = bad;
        return;
    }
    request.op = MonitorOp::SetNetwork;
    request.iface = iface_;
    request.net = settings;
    panel_ = Panel::Main;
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
    request.iface = iface_;
    request.net = iface_ == 1 ? snapshot.network.wifi_settings
                              : snapshot.network.wired_settings;
    request.net.mode = net::AddressMode::Automatic;
}

inline void NetworkPage::pick_mode(const MonitorSnapshot& snapshot, MonitorRequest& request) {
    iface_ = 0;
    if (snapshot.network.wired_settings.mode == net::AddressMode::Manual) {
        send_automatic(snapshot, request);
        return;
    }
    start_editing(snapshot, 0);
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
    iface_ = 1;
    if (snapshot.network.wifi_settings.mode == net::AddressMode::Manual) {
        send_automatic(snapshot, request);
        return;
    }
    start_editing(snapshot, 0);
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
            iface_ = 0;
            start_editing(snapshot, 0);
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
    } else if (lower(ch) == 'n') {
        open_networks(snapshot, request);
    } else if (lower(ch) == 'd') {
        panel_ = Panel::DevLink;
        row_ = 0;
        warning_ = nullptr;
    } else if (lower(ch) == 'l') {
        request.op = MonitorOp::SaveLog;
    }
    return Result::None;
}

inline NetworkPage::Result NetworkPage::key(Key key, char ch, const MonitorSnapshot& snapshot,
                                            MonitorRequest& request) {
    if (panel_ == Panel::DevLink) {
        return key_devlink(key, ch, snapshot, request);
    }
    if (panel_ == Panel::Networks) {
        return key_networks(key, ch, snapshot, request);
    }
    if (panel_ == Panel::Address) {
        return key_address(key, ch, request);
    }
    return key_off(key, ch, snapshot, request);
}

inline void NetworkPage::toggle_devlink(const MonitorSnapshot& snapshot,
                                        MonitorRequest& request) {
    request.op = MonitorOp::DevLinkSet;
    request.slot = snapshot.network.devlink.on ? 0 : 1;
}

inline NetworkPage::Result NetworkPage::key_devlink(Key key, char ch,
                                                    const MonitorSnapshot& snapshot,
                                                    MonitorRequest& request) {
    const devlink::DevLinkStatus& status = snapshot.network.devlink;
    switch (key) {
    case Key::Escape:
        panel_ = Panel::Main;
        return Result::None;
    case Key::Up:
        move_devlink_row(-1, snapshot);
        return Result::None;
    case Key::Down:
        move_devlink_row(1, snapshot);
        return Result::None;
    case Key::Character:
        break;
    default:
        return Result::None;
    }
    if (lower(ch) == 'o') {
        toggle_devlink(snapshot, request);
    } else if (lower(ch) == 'p') {
        if (status.on && status.ready) {
            request.op = MonitorOp::DevLinkPair;
        }
    } else if (status.pairing_asks && lower(ch) == 'y') {
        request.op = MonitorOp::DevLinkAnswer;
        request.slot = 1;
    } else if (status.pairing_asks && lower(ch) == 'n') {
        request.op = MonitorOp::DevLinkAnswer;
        request.slot = 0;
    } else if (lower(ch) == 'r' && row_ < devlink_row_count(snapshot)) {
        request.op = MonitorOp::DevLinkForget;
        request.slot = status.peer_slots[row_];
    }
    return Result::None;
}

inline NetworkPage::Result NetworkPage::key_address(Key key, char ch, MonitorRequest& request) {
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
        panel_ = Panel::Main;
        refused_ = false;
        return Result::None;
    }
    return Result::None;
}

inline NetworkPage::Result NetworkPage::key_networks(Key key, char ch,
                                                     const MonitorSnapshot& snapshot,
                                                     MonitorRequest& request) {
    switch (step_) {
    case Step::List:
        return key_list(key, ch, snapshot, request);
    case Step::Name:
        return key_name(key, ch, snapshot, request);
    case Step::Password:
        break;
    }
    return key_password(key, ch, snapshot, request);
}

inline NetworkPage::Result NetworkPage::key_list(Key key, char ch,
                                                 const MonitorSnapshot& snapshot,
                                                 MonitorRequest& request) {
    switch (key) {
    case Key::Up:
        move_row(-1, snapshot);
        return Result::None;
    case Key::Down:
        move_row(1, snapshot);
        return Result::None;
    case Key::Enter:
        pick(row_, snapshot, request);
        return Result::None;
    case Key::Escape:
        panel_ = Panel::Main;
        warning_ = nullptr;
        return Result::None;
    case Key::Character:
        if (lower(ch) == 'r') {
            rescan(request);
        }
        return Result::None;
    default:
        return Result::None;
    }
}

inline NetworkPage::Result NetworkPage::key_name(Key key, char ch,
                                                 const MonitorSnapshot&,
                                                 MonitorRequest&) {
    switch (key) {
    case Key::Character:
        if (ch >= 0x20 && ch <= 0x7E) {
            u32 length = 0;
            while (name_[length] != '\0') {
                ++length;
            }
            if (length < net::wifi::kSsidBytes) {
                name_[length] = ch;
                name_[length + 1] = '\0';
            }
        }
        return Result::None;
    case Key::Backspace: {
        u32 length = 0;
        while (name_[length] != '\0') {
            ++length;
        }
        if (length != 0) {
            name_[length - 1] = '\0';
        }
        return Result::None;
    }
    case Key::Enter:
    case Key::Tab:
        to_password();
        return Result::None;
    case Key::Escape:
        step_ = Step::List;
        warning_ = nullptr;
        return Result::None;
    default:
        return Result::None;
    }
}

inline NetworkPage::Result NetworkPage::key_password(Key key, char ch,
                                                     const MonitorSnapshot&,
                                                     MonitorRequest& request) {
    switch (key) {
    case Key::Character:
        if (ch == 0) {
            return Result::None;
        }
        if (ch < 0x20 || ch > 0x7E) {
            warning_ = kByteWarning;
            return Result::None;
        }
        if (password_length_ < net::wifi::kPassphraseMax) {
            password_[password_length_++] = ch;
            password_[password_length_] = '\0';
            warning_ = nullptr;
        }
        return Result::None;
    case Key::Backspace:
        if (password_length_ != 0) {
            --password_length_;
            password_[password_length_] = '\0';
        }
        return Result::None;
    case Key::Tab:
        focus_ = (focus_ + 1) % kPasswordFocusCount;
        return Result::None;
    case Key::Enter:
        switch (focus_) {
        case 0:
        case 2:
            join(request);
            break;
        case 1:
            show_ = !show_;
            break;
        default:
            cancel();
            break;
        }
        return Result::None;
    case Key::Escape:
        cancel();
        return Result::None;
    default:
        return Result::None;
    }
}

inline void NetworkPage::open_networks(const MonitorSnapshot& snapshot,
                                       MonitorRequest& request) {
    if (!wifi_can_choose(snapshot)) {
        return;
    }
    panel_ = Panel::Networks;
    step_ = Step::List;
    row_ = 0;
    wipe_password();
    warning_ = nullptr;
    if (snapshot.network.wifi_radio.state != net::wifi::WifiState::Connected) {
        request.op = MonitorOp::ScanWifi;
    }
}

inline void NetworkPage::rescan(MonitorRequest& request) {
    request.op = MonitorOp::ScanWifi;
    row_ = 0;
    warning_ = nullptr;
}

inline void NetworkPage::move_row(i32 delta, const MonitorSnapshot& snapshot) {
    const u32 count = network_count(snapshot);
    if (delta < 0) {
        if (row_ > 0) {
            --row_;
        }
    } else if (row_ < count) {
        ++row_;
    }
    warning_ = nullptr;
}

inline void NetworkPage::move_devlink_row(i32 delta, const MonitorSnapshot& snapshot) {
    const u32 count = devlink_row_count(snapshot);
    if (row_ >= count) {
        row_ = 0;
    }
    if (delta < 0) {
        if (row_ > 0) {
            --row_;
        }
    } else if (row_ + 1 < count) {
        ++row_;
    }
}

inline void NetworkPage::pick(u32 index, const MonitorSnapshot& snapshot,
                              MonitorRequest& request) {
    const u32 count = network_count(snapshot);
    if (index >= count) {
        row_ = count;
        to_name();
        return;
    }
    row_ = index;
    other_ssid_ = snapshot.network.networks[index].ssid;
    warning_ = nullptr;
    switch (snapshot.network.networks[index].security) {
    case net::wifi::Security::Open:
        request.op = MonitorOp::JoinWifi;
        request.ssid = other_ssid_;
        panel_ = Panel::Main;
        step_ = Step::List;
        break;
    case net::wifi::Security::Wpa2Psk:
        step_ = Step::Password;
        focus_ = 0;
        show_ = false;
        break;
    case net::wifi::Security::Unsupported:
        warning_ = kUnsupportedWarning;
        break;
    }
}

inline void NetworkPage::to_name() {
    step_ = Step::Name;
    focus_ = 0;
    name_[0] = '\0';
    warning_ = nullptr;
}

inline void NetworkPage::to_password() {
    u32 length = 0;
    while (name_[length] != '\0') {
        ++length;
    }
    other_ssid_ = net::wifi::Ssid{};
    other_ssid_.length = static_cast<u8>(length);
    for (u32 i = 0; i < length; ++i) {
        other_ssid_.bytes[i] = static_cast<u8>(name_[i]);
    }
    step_ = Step::Password;
    focus_ = 0;
    show_ = false;
    warning_ = nullptr;
}

inline void NetworkPage::join(MonitorRequest& request) {
    if (step_ == Step::Name) {
        to_password();
    }
    if (password_length_ != 0 && !password_valid()) {
        warning_ = kLengthWarning;
        return;
    }
    request.ssid = other_ssid_;
    for (u32 i = 0; i < password_length_; ++i) {
        request.passphrase[i] = password_[i];
    }
    request.op = MonitorOp::JoinWifi;
    wipe_password();
    panel_ = Panel::Main;
    step_ = Step::List;
    warning_ = nullptr;
}

inline void NetworkPage::cancel() {
    wipe_password();
    step_ = Step::List;
    focus_ = 0;
    warning_ = nullptr;
}

inline void NetworkPage::click(MonitorAction action, u32 index,
                               const MonitorSnapshot& snapshot, MonitorRequest& request) {
    if (action == MonitorAction::DevLinkToggle) {
        toggle_devlink(snapshot, request);
    } else if (action == MonitorAction::NetToggle) {
        toggle(snapshot, request);
    } else if (action == MonitorAction::NetMode) {
        if (panel_ == Panel::Address) {
            panel_ = Panel::Main;
            refused_ = false;
            send_automatic(snapshot, request);
        } else {
            pick_mode(snapshot, request);
        }
    } else if (action == MonitorAction::NetField && index < kFieldCount) {
        if (panel_ == Panel::Address) {
            focus_ = index;
            replace_ = true;
        } else if (snapshot.network.wired_settings.mode == net::AddressMode::Manual) {
            iface_ = 0;
            start_editing(snapshot, index);
        }
    } else if (action == MonitorAction::NetApply && panel_ == Panel::Address) {
        apply(request);
    } else if (action == MonitorAction::WifiToggle) {
        toggle_wifi(snapshot, request);
    } else if (action == MonitorAction::WifiMode) {
        if (panel_ == Panel::Address) {
            iface_ = 1;
            panel_ = Panel::Main;
            refused_ = false;
            send_automatic(snapshot, request);
        } else {
            pick_wifi_mode(snapshot, request);
        }
    } else if (action == MonitorAction::WifiChoose) {
        open_networks(snapshot, request);
    } else if (action == MonitorAction::WifiRow) {
        if (panel_ == Panel::Networks && step_ == Step::List &&
            index < network_count(snapshot)) {
            pick(index, snapshot, request);
        }
    } else if (action == MonitorAction::WifiOther) {
        if (panel_ == Panel::Networks && step_ == Step::List) {
            row_ = network_count(snapshot);
            to_name();
        }
    } else if (action == MonitorAction::WifiPassword) {
        if (step_ == Step::Name) {
            to_password();
        } else if (step_ == Step::Password) {
            focus_ = 0;
        }
    } else if (action == MonitorAction::WifiShow) {
        if (step_ != Step::List) {
            show_ = !show_;
        }
    } else if (action == MonitorAction::WifiJoin) {
        if (step_ != Step::List) {
            join(request);
        }
    } else if (action == MonitorAction::WifiCancel) {
        if (step_ != Step::List) {
            cancel();
        }
    } else if (action == MonitorAction::WifiForget) {
        request.op = MonitorOp::ForgetWifi;
        wipe_password();
        panel_ = Panel::Main;
        step_ = Step::List;
    } else if (action == MonitorAction::WifiRescan) {
        rescan(request);
    }
}

}
