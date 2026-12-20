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
#include "devlink/link_settings.hpp"
#include "monitor_store.hpp"
#include "net/net_settings.hpp"

#include <string>

using namespace hombre;
using hombre::settings::get;
using hombre::settings::Text;

namespace {

std::string value_of(const Text& text, const char* key) {
    char value[128];
    return get(text, key, value, sizeof value) ? std::string(value) : std::string("-");
}

void themes_round_trip_and_unknown_names_are_refused() {
    Text empty;
    chrome::Theme kept = chrome::Theme::OS4;
    CHECK(!monitor_store::load_theme(empty, kept));
    CHECK(kept == chrome::Theme::OS4);

    for (u32 index = 0; index < chrome::kThemeCount; ++index) {
        const chrome::Theme theme = static_cast<chrome::Theme>(index);
        Text text;
        CHECK(monitor_store::store_theme(theme, text));
        CHECK(value_of(text, monitor_store::kThemeKey) == monitor_prefs::kName[index]);
        chrome::Theme loaded = chrome::Theme::Hombre;
        CHECK(monitor_store::load_theme(text, loaded));
        CHECK(loaded == theme);
    }

    Text aliases;
    CHECK(settings::set(aliases, monitor_store::kThemeKey, "WORKBENCH 31"));
    chrome::Theme alias = chrome::Theme::Hombre;
    CHECK(monitor_store::load_theme(aliases, alias));
    CHECK(alias == chrome::Theme::Workbench31);

    for (const char* value : {"", "blue", "amigaos4", "theme=hombre"}) {
        Text text;
        CHECK(settings::set(text, monitor_store::kThemeKey, value));
        chrome::Theme refused = chrome::Theme::Elementary;
        CHECK(!monitor_store::load_theme(text, refused));
        CHECK(refused == chrome::Theme::Elementary);
    }
}

void volumes_round_trip_and_bad_values_are_refused() {
    Text empty;
    monitor_prefs::Volume kept{12, true};
    CHECK(!monitor_store::load_volume(empty, kept));
    CHECK_EQ(kept.level, 12u);
    CHECK(kept.muted);

    for (u32 level = 0; level <= monitor_prefs::kFullVolume; ++level) {
        for (const bool muted : {false, true}) {
            const monitor_prefs::Volume volume{level, muted};
            Text text;
            CHECK(monitor_store::store_volume(volume, text));
            CHECK(value_of(text, monitor_store::kVolumeKey) ==
                  std::to_string(level) + (muted ? " muted" : ""));
            monitor_prefs::Volume loaded{0, !muted};
            CHECK(monitor_store::load_volume(text, loaded));
            CHECK_EQ(loaded.level, level);
            CHECK(loaded.muted == muted);
        }
    }

    for (const char* value :
         {"", "101", "-1", "40 louder", "volume=40", "40 50", "40muted"}) {
        Text text;
        CHECK(settings::set(text, monitor_store::kVolumeKey, value));
        monitor_prefs::Volume refused{12, true};
        CHECK(!monitor_store::load_volume(text, refused));
        CHECK_EQ(refused.level, 12u);
        CHECK(refused.muted);
    }

    Text spaces;
    CHECK(settings::set(spaces, monitor_store::kVolumeKey, "7 MUTED "));
    monitor_prefs::Volume loaded;
    CHECK(monitor_store::load_volume(spaces, loaded));
    CHECK_EQ(loaded.level, 7u);
    CHECK(loaded.muted);
}

void hardware_round_trips_and_bad_values_are_refused() {
    using monitor_prefs::Hardware;
    Text empty;
    const Hardware kept{monitor_prefs::CpuChoice::M68020, monitor_prefs::ChipsetChoice::Aga,
                        monitor_prefs::FloppyChoice::Normal, monitor_prefs::JoystickChoice::Off};
    Hardware refused = kept;
    CHECK(!monitor_store::load_hardware(empty, refused));
    CHECK(refused == kept);

    for (u32 cpu = 0; cpu < monitor_prefs::kCpuChoices; ++cpu) {
        for (u32 chipset = 0; chipset < monitor_prefs::kChipsetChoices; ++chipset) {
            for (u32 floppy = 0; floppy < monitor_prefs::kFloppyChoices; ++floppy) {
                for (u32 joystick = 0; joystick < monitor_prefs::kJoystickChoices;
                     ++joystick) {
                    for (u32 max68000 = 0; max68000 < monitor_prefs::kMaxSpeedChoices;
                         ++max68000) {
                        for (u32 max68020 = 0; max68020 < monitor_prefs::kMaxSpeedChoices;
                             ++max68020) {
                            const Hardware written = monitor_prefs::hardware_from_codes(
                                cpu, chipset, floppy, joystick, max68000, max68020);
                            Text text;
                            CHECK(monitor_store::store_hardware(written, text));
                            Hardware loaded;
                            CHECK(monitor_store::load_hardware(text, loaded));
                            CHECK(loaded == written);
                        }
                    }
                }
            }
        }
    }

    Text one;
    CHECK(settings::set(one, monitor_store::kHardwareKey,
                        "cpu=68000 max68000=on max68020=on"));
    Hardware loaded{monitor_prefs::CpuChoice::M68020, monitor_prefs::ChipsetChoice::Aga,
                    monitor_prefs::FloppyChoice::Normal, monitor_prefs::JoystickChoice::Off};
    CHECK(monitor_store::load_hardware(one, loaded));
    CHECK(loaded ==
          (Hardware{monitor_prefs::CpuChoice::M68000, monitor_prefs::ChipsetChoice::Ecs,
                    monitor_prefs::FloppyChoice::Turbo, monitor_prefs::JoystickChoice::On,
                    monitor_prefs::MaxSpeedChoice::On, monitor_prefs::MaxSpeedChoice::On}));

    for (const char* value : {"", "cpu=68030", "floppy=fast", "max68000=yes", "volume=40",
                              "theme=hombre"}) {
        Text text;
        CHECK(settings::set(text, monitor_store::kHardwareKey, value));
        refused = kept;
        CHECK(!monitor_store::load_hardware(text, refused));
        CHECK(refused == kept);
    }
}

void network_and_devlink_lines_survive_storing_all_three() {
    net::NetSettings settings;
    settings.wired.mode = net::AddressMode::Manual;
    settings.wired.address = 0x0A000232u;
    settings.wired.netmask = 0xFFFFFF00u;
    settings.wired.gateway = 0x0A000202u;
    settings.wired.dns = 0x0A000203u;
    settings.wifi.enabled = false;
    devlink::LinkSettings link;
    link.on = true;
    link.has_key = true;
    for (u32 i = 0; i < devlink::kKeyBytes; ++i) {
        link.secret[i] = static_cast<u8>(i + 1);
    }
    u8 peer_key[devlink::kKeyBytes]{};
    peer_key[0] = 7;
    CHECK(devlink::add_peer(link, peer_key, "test-pc"));

    Text text;
    CHECK(net::store_settings(settings, text));
    CHECK(devlink::store_settings(link, text));
    CHECK(monitor_store::store_theme(chrome::Theme::OS4, text));
    CHECK(monitor_store::store_volume({65, true}, text));
    CHECK(monitor_store::store_hardware(
        {monitor_prefs::CpuChoice::M68000, monitor_prefs::ChipsetChoice::Ocs,
         monitor_prefs::FloppyChoice::Normal, monitor_prefs::JoystickChoice::Off,
         monitor_prefs::MaxSpeedChoice::On, monitor_prefs::MaxSpeedChoice::On},
        text));

    CHECK(value_of(text, "wired.mode") == "manual");
    CHECK(value_of(text, "wired.address") == "10.0.2.50");
    CHECK(value_of(text, "wired.dns") == "10.0.2.3");
    CHECK(value_of(text, "wifi.enabled") == "off");
    CHECK(value_of(text, "devlink.on") == "1");
    CHECK(value_of(text, "devlink.peer.0").find(" test-pc") != std::string::npos);
    CHECK(value_of(text, "monitor.theme") == "os4");
    CHECK(value_of(text, "monitor.volume") == "65 muted");
    CHECK(value_of(text, "monitor.hardware") ==
          "cpu=68000 chipset=ocs floppy=normal joystick=off max68000=on max68020=on");

    net::NetSettings net_loaded;
    net::load_settings(text, net_loaded);
    CHECK(net_loaded.wired.mode == net::AddressMode::Manual);
    CHECK_EQ(net_loaded.wired.address, settings.wired.address);
    CHECK(!net_loaded.wifi.enabled);
    devlink::LinkSettings link_loaded;
    devlink::load_settings(text, link_loaded);
    CHECK(link_loaded.on && link_loaded.has_key);
    CHECK(link_loaded.peers[0].used);
    CHECK(std::string(link_loaded.peers[0].name) == "test-pc");
    chrome::Theme theme;
    CHECK(monitor_store::load_theme(text, theme) && theme == chrome::Theme::OS4);
    monitor_prefs::Volume volume;
    CHECK(monitor_store::load_volume(text, volume) && volume.level == 65 && volume.muted);
    monitor_prefs::Hardware hardware;
    CHECK(monitor_store::load_hardware(text, hardware) &&
          hardware == (monitor_prefs::Hardware{
                          monitor_prefs::CpuChoice::M68000, monitor_prefs::ChipsetChoice::Ocs,
                          monitor_prefs::FloppyChoice::Normal,
                          monitor_prefs::JoystickChoice::Off, monitor_prefs::MaxSpeedChoice::On,
                          monitor_prefs::MaxSpeedChoice::On}));
}

}

int main() {
    themes_round_trip_and_unknown_names_are_refused();
    volumes_round_trip_and_bad_values_are_refused();
    hardware_round_trips_and_bad_values_are_refused();
    network_and_devlink_lines_survive_storing_all_three();
    return check::finish("test_monitor_store");
}
