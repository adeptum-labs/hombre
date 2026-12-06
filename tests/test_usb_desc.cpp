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
#include "usb_desc.hpp"

using namespace hombre;

namespace {

constexpr u8 kBotStick[] = {
    9, 2, 32, 0, 1, 1, 0, 0x80, 50,
    9, 4, 0, 0, 2, 8, 6, 0x50, 0,
    7, 5, 0x02, 2, 0x00, 0x02, 0,
    7, 5, 0x81, 2, 0x00, 0x02, 0,
};

void find_mass_storage_in_a_bot_stick() {
    const MassStorageInterface interface =
        find_mass_storage(kBotStick, sizeof(kBotStick));
    CHECK(interface.found);
    CHECK_EQ(interface.config_value, 1);
    CHECK_EQ(interface.interface_number, 0);
    CHECK_EQ(interface.alt_setting, 0);
    CHECK_EQ(interface.bulk_in_ep, 0x81);
    CHECK_EQ(interface.bulk_out_ep, 0x02);
    CHECK_EQ(interface.bulk_in_max_packet, 512);
    CHECK_EQ(interface.bulk_out_max_packet, 512);
    CHECK_EQ(interface.bulk_in_burst, 0);
    CHECK_EQ(interface.bulk_out_burst, 0);
}

constexpr u8 kBotStickWithBurst[] = {
    9, 2, 44, 0, 1, 1, 0, 0x80, 50,
    9, 4, 0, 0, 2, 8, 6, 0x50, 0,
    7, 5, 0x02, 2, 0x00, 0x02, 0,
    6, 0x30, 0x03, 0, 0x00, 0x00,
    7, 5, 0x81, 2, 0x00, 0x02, 0,
    6, 0x30, 0xE1, 0, 0x00, 0x00,
};

void companion_descriptors_set_the_bursts() {
    const MassStorageInterface interface =
        find_mass_storage(kBotStickWithBurst, sizeof(kBotStickWithBurst));
    CHECK(interface.found);
    CHECK_EQ(interface.bulk_out_burst, 3);
    CHECK_EQ(interface.bulk_in_burst, 1);
}

constexpr u8 kComposite[] = {
    9, 2, 57, 0, 1, 1, 0, 0x80, 50,
    9, 4, 0, 0, 1, 3, 1, 1, 0,
    9, 0x21, 0x11, 0x01, 0, 1, 0x22, 63, 0,
    7, 5, 0x81, 3, 8, 0, 10,
    9, 4, 1, 0, 2, 8, 6, 0x50, 0,
    7, 5, 0x02, 2, 0x00, 0x02, 0,
    7, 5, 0x81, 2, 0x00, 0x02, 0,
};

void composite_device_finds_the_second_interface() {
    const MassStorageInterface interface = find_mass_storage(kComposite, sizeof(kComposite));
    CHECK(interface.found);
    CHECK_EQ(interface.interface_number, 1);
    CHECK_EQ(interface.bulk_in_ep, 0x81);
    CHECK_EQ(interface.bulk_out_ep, 0x02);
}

constexpr u8 kUasThenBot[] = {
    9, 2, 41, 0, 1, 1, 0, 0x80, 50,
    9, 4, 0, 0, 0, 8, 6, 0x62, 0,
    9, 4, 1, 0, 2, 8, 6, 0x50, 0,
    7, 5, 0x02, 2, 0x00, 0x02, 0,
    7, 5, 0x81, 2, 0x00, 0x02, 0,
};

void uas_is_ignored_and_a_later_bot_interface_is_found() {
    const MassStorageInterface interface = find_mass_storage(kUasThenBot, sizeof(kUasThenBot));
    CHECK(interface.found);
    CHECK_EQ(interface.interface_number, 1);
}

constexpr u8 kUasOnly[] = {
    9, 2, 32, 0, 1, 1, 0, 0x80, 50,
    9, 4, 0, 0, 2, 8, 6, 0x62, 0,
    7, 5, 0x02, 2, 0x00, 0x02, 0,
    7, 5, 0x81, 2, 0x00, 0x02, 0,
};

void a_uas_only_device_is_not_mass_storage() {
    CHECK(!find_mass_storage(kUasOnly, sizeof(kUasOnly)).found);
}

constexpr u8 kSffSubclass[] = {
    9, 2, 32, 0, 1, 1, 0, 0x80, 50,
    9, 4, 0, 0, 2, 8, 5, 0x50, 0,
    7, 5, 0x02, 2, 0x00, 0x02, 0,
    7, 5, 0x81, 2, 0x00, 0x02, 0,
};

constexpr u8 kMmcSubclass[] = {
    9, 2, 32, 0, 1, 1, 0, 0x80, 50,
    9, 4, 0, 0, 2, 8, 2, 0x50, 0,
    7, 5, 0x02, 2, 0x00, 0x02, 0,
    7, 5, 0x81, 2, 0x00, 0x02, 0,
};

void unsupported_mass_storage_subclasses_are_refused() {
    CHECK(!find_mass_storage(kSffSubclass, sizeof(kSffSubclass)).found);
    CHECK(!find_mass_storage(kMmcSubclass, sizeof(kMmcSubclass)).found);
}

constexpr u8 kOneEndpoint[] = {
    9, 2, 25, 0, 1, 1, 0, 0x80, 50,
    9, 4, 0, 0, 1, 8, 6, 0x50, 0,
    7, 5, 0x81, 2, 0x00, 0x02, 0,
};

constexpr u8 kTwoInEndpoints[] = {
    9, 2, 39, 0, 1, 1, 0, 0x80, 50,
    9, 4, 0, 0, 3, 8, 6, 0x50, 0,
    7, 5, 0x02, 2, 0x00, 0x02, 0,
    7, 5, 0x81, 2, 0x00, 0x02, 0,
    7, 5, 0x82, 2, 0x00, 0x02, 0,
};

void bulk_endpoints_must_be_exactly_one_in_and_one_out() {
    CHECK(!find_mass_storage(kOneEndpoint, sizeof(kOneEndpoint)).found);
    CHECK(!find_mass_storage(kTwoInEndpoints, sizeof(kTwoInEndpoints)).found);
}

constexpr u8 kZeroLengthDescriptor[] = {
    9, 2, 11, 0, 1, 1, 0, 0x80, 50,
    0, 4,
};

constexpr u8 kOverlongEndpoint[] = {
    9, 2, 20, 0, 1, 1, 0, 0x80, 50,
    9, 4, 0, 0, 1, 8, 6, 0x50, 0,
    7, 5,
};

constexpr u8 kShortCompanion[] = {
    9, 2, 30, 0, 1, 1, 0, 0x80, 50,
    9, 4, 0, 0, 1, 8, 6, 0x50, 0,
    7, 5, 0x81, 2, 0x00, 0x02, 0,
    5, 0x30, 0x01, 0, 0,
};

void malformed_configuration_descriptors_are_refused() {
    CHECK(!find_mass_storage(kBotStick, sizeof(kBotStick) - 1).found);
    CHECK(!find_mass_storage(kZeroLengthDescriptor, sizeof(kZeroLengthDescriptor)).found);
    CHECK(!find_mass_storage(kOverlongEndpoint, sizeof(kOverlongEndpoint)).found);
    CHECK(!find_mass_storage(kShortCompanion, sizeof(kShortCompanion)).found);
    CHECK(!find_mass_storage(nullptr, 0).found);
}

constexpr u8 kDevice[] = {
    18, 1, 0x00, 0x02, 8, 6, 0x50, 64,
    0x34, 0x12, 0x78, 0x56,
    0x00, 0x01, 1, 2, 3, 1,
};

void parse_a_device_descriptor() {
    DeviceDescriptor device;
    CHECK(parse_device_descriptor(kDevice, sizeof(kDevice), device));
    CHECK_EQ(device.device_class, 8);
    CHECK_EQ(device.device_subclass, 6);
    CHECK_EQ(device.device_protocol, 0x50);
    CHECK_EQ(device.max_packet0, 64);
    CHECK_EQ(device.vendor, 0x1234);
    CHECK_EQ(device.product, 0x5678);
    CHECK_EQ(device.configurations, 1);

    CHECK(!parse_device_descriptor(kDevice, sizeof(kDevice) - 1, device));
    CHECK(!parse_device_descriptor(nullptr, 18, device));

    u8 wrong_type[sizeof(kDevice)] = {};
    for (usize i = 0; i < sizeof(kDevice); ++i) {
        wrong_type[i] = kDevice[i];
    }
    wrong_type[1] = 2;
    CHECK(!parse_device_descriptor(wrong_type, sizeof(wrong_type), device));

    u8 overlong[sizeof(kDevice)] = {};
    for (usize i = 0; i < sizeof(kDevice); ++i) {
        overlong[i] = kDevice[i];
    }
    overlong[0] = 20;
    CHECK(!parse_device_descriptor(overlong, sizeof(overlong), device));
}

void setup_packets_hold_the_standard_and_class_requests() {
    static_assert(sizeof(SetupPacket) == 8);

    const SetupPacket descriptor = get_descriptor(kDescriptorConfiguration, 0, 32);
    CHECK_EQ(descriptor.request_type, 0x80);
    CHECK_EQ(descriptor.request, 6);
    CHECK_EQ(descriptor.value, 0x0200);
    CHECK_EQ(descriptor.index, 0);
    CHECK_EQ(descriptor.length, 32);

    const SetupPacket device = get_descriptor(kDescriptorDevice, 0, 18);
    CHECK_EQ(device.value, 0x0100);

    const SetupPacket address = set_address(5);
    CHECK_EQ(address.request_type, 0x00);
    CHECK_EQ(address.request, 5);
    CHECK_EQ(address.value, 5);
    CHECK_EQ(address.index, 0);
    CHECK_EQ(address.length, 0);

    const SetupPacket configuration = set_configuration(1);
    CHECK_EQ(configuration.request_type, 0x00);
    CHECK_EQ(configuration.request, 9);
    CHECK_EQ(configuration.value, 1);
    CHECK_EQ(configuration.index, 0);
    CHECK_EQ(configuration.length, 0);

    const SetupPacket max_lun = get_max_lun(2);
    CHECK_EQ(max_lun.request_type, 0xA1);
    CHECK_EQ(max_lun.request, 0xFE);
    CHECK_EQ(max_lun.value, 0);
    CHECK_EQ(max_lun.index, 2);
    CHECK_EQ(max_lun.length, 1);

    const SetupPacket reset = bulk_only_mass_storage_reset(2);
    CHECK_EQ(reset.request_type, 0x21);
    CHECK_EQ(reset.request, 0xFF);
    CHECK_EQ(reset.value, 0);
    CHECK_EQ(reset.index, 2);
    CHECK_EQ(reset.length, 0);

    const SetupPacket clear = clear_endpoint_halt(0x81);
    CHECK_EQ(clear.request_type, 0x02);
    CHECK_EQ(clear.request, 1);
    CHECK_EQ(clear.value, 0);
    CHECK_EQ(clear.index, 0x81);
    CHECK_EQ(clear.length, 0);
}

}

int main() {
    find_mass_storage_in_a_bot_stick();
    companion_descriptors_set_the_bursts();
    composite_device_finds_the_second_interface();
    uas_is_ignored_and_a_later_bot_interface_is_found();
    a_uas_only_device_is_not_mass_storage();
    unsupported_mass_storage_subclasses_are_refused();
    bulk_endpoints_must_be_exactly_one_in_and_one_out();
    malformed_configuration_descriptors_are_refused();
    parse_a_device_descriptor();
    setup_packets_hold_the_standard_and_class_requests();
    return check::finish("test_usb_desc");
}
