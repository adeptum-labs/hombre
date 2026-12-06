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

#include "types.hpp"

// USB 2.0 descriptors and standard requests: the device descriptor a host
// reads first, the configuration blob a pen drive presents, and the setup
// packets enumeration and the Bulk-Only class requests need. Every walk is
// bounded by the byte count the caller passes.

namespace hombre {

inline constexpr u8 kDescriptorDevice = 1;
inline constexpr u8 kDescriptorConfiguration = 2;
inline constexpr u8 kDescriptorInterface = 4;
inline constexpr u8 kDescriptorEndpoint = 5;
inline constexpr u8 kDescriptorEndpointCompanion = 0x30;

inline constexpr u8 kMassStorageClass = 0x08;
inline constexpr u8 kScsiTransparentSubclass = 0x06;
inline constexpr u8 kBulkOnlyProtocol = 0x50;
inline constexpr u8 kEndpointBulk = 0x02;
inline constexpr u8 kEndpointIn = 0x80;

namespace usb_detail {

constexpr u16 read_u16(const u8* p) {
    return static_cast<u16>(p[0] | (p[1] << 8));
}

}

struct DeviceDescriptor {
    u8 device_class = 0;
    u8 device_subclass = 0;
    u8 device_protocol = 0;
    u8 max_packet0 = 0;
    u16 vendor = 0;
    u16 product = 0;
    u8 configurations = 0;
};

// Reads the fields of a device descriptor. A descriptor that claims more
// bytes than the buffer holds, or is shorter than the standard 18, is
// refused.
constexpr bool parse_device_descriptor(const u8* data, usize bytes, DeviceDescriptor& out) {
    out = DeviceDescriptor{};
    if (data == nullptr || bytes < 18) {
        return false;
    }
    if (data[0] < 18 || static_cast<usize>(data[0]) > bytes ||
        data[1] != kDescriptorDevice) {
        return false;
    }
    out.device_class = data[4];
    out.device_subclass = data[5];
    out.device_protocol = data[6];
    out.max_packet0 = data[7];
    out.vendor = usb_detail::read_u16(data + 8);
    out.product = usb_detail::read_u16(data + 10);
    out.configurations = data[17];
    return true;
}

struct SetupPacket {
    u8 request_type;
    u8 request;
    u16 value;
    u16 index;
    u16 length;
};

static_assert(sizeof(SetupPacket) == 8);
static_assert(__builtin_offsetof(SetupPacket, value) == 2);
static_assert(__builtin_offsetof(SetupPacket, index) == 4);
static_assert(__builtin_offsetof(SetupPacket, length) == 6);

constexpr SetupPacket get_descriptor(u8 descriptor_type, u8 index, u16 length) {
    return {0x80, 6, static_cast<u16>((descriptor_type << 8) | index), 0, length};
}

constexpr SetupPacket set_address(u8 address) {
    return {0x00, 5, static_cast<u16>(address & 0x7Fu), 0, 0};
}

constexpr SetupPacket set_configuration(u8 configuration) {
    return {0x00, 9, configuration, 0, 0};
}

constexpr SetupPacket get_max_lun(u8 interface_number) {
    return {0xA1, 0xFE, 0, interface_number, 1};
}

constexpr SetupPacket bulk_only_mass_storage_reset(u8 interface_number) {
    return {0x21, 0xFF, 0, interface_number, 0};
}

constexpr SetupPacket clear_endpoint_halt(u8 endpoint) {
    return {0x02, 1, 0, endpoint, 0};
}

struct MassStorageInterface {
    bool found = false;
    u8 config_value = 0;
    u8 interface_number = 0;
    u8 alt_setting = 0;
    u8 bulk_in_ep = 0;
    u8 bulk_out_ep = 0;
    u16 bulk_in_max_packet = 0;
    u16 bulk_out_max_packet = 0;
    u8 bulk_in_burst = 0;
    u8 bulk_out_burst = 0;
};

// Walks a configuration descriptor blob and reports the first Bulk-Only
// mass storage interface (class 8, subclass 6, protocol 0x50) with exactly
// one bulk IN and one bulk OUT endpoint. Other mass storage subclasses and
// protocols, such as UAS, are ignored. A SuperSpeed Endpoint Companion that
// follows an endpoint contributes its maximum burst.
constexpr MassStorageInterface find_mass_storage(const u8* config, usize bytes) {
    MassStorageInterface result;
    if (config == nullptr || bytes < 9 || config[0] < 9 ||
        config[1] != kDescriptorConfiguration) {
        return result;
    }
    const usize total = usb_detail::read_u16(config + 2);
    if (total < 9 || total > bytes) {
        return result;
    }
    const u8 configuration_value = config[5];
    bool candidate = false;
    bool inside = false;
    u32 in_endpoints = 0;
    u32 out_endpoints = 0;
    u8 pending_endpoint = 0;
    usize offset = 0;
    while (offset < total) {
        if (total - offset < 2) {
            return result;
        }
        const u8 length = config[offset];
        const u8 type = config[offset + 1];
        if (length < 2 || static_cast<usize>(length) > total - offset) {
            return result;
        }
        if (type == kDescriptorInterface) {
            if (length < 9) {
                return result;
            }
            inside = false;
            pending_endpoint = 0;
            if (!candidate && config[offset + 5] == kMassStorageClass &&
                config[offset + 6] == kScsiTransparentSubclass &&
                config[offset + 7] == kBulkOnlyProtocol) {
                candidate = true;
                inside = true;
                result.config_value = configuration_value;
                result.interface_number = config[offset + 2];
                result.alt_setting = config[offset + 3];
            }
        } else if (type == kDescriptorEndpoint) {
            if (length < 7) {
                return result;
            }
            pending_endpoint = 0;
            if (inside && (config[offset + 3] & 3) == kEndpointBulk) {
                const u8 address = config[offset + 2];
                pending_endpoint = address;
                if ((address & kEndpointIn) != 0) {
                    if (in_endpoints == 0) {
                        result.bulk_in_ep = address;
                        result.bulk_in_max_packet = usb_detail::read_u16(config + offset + 4);
                    }
                    ++in_endpoints;
                } else {
                    if (out_endpoints == 0) {
                        result.bulk_out_ep = address;
                        result.bulk_out_max_packet = usb_detail::read_u16(config + offset + 4);
                    }
                    ++out_endpoints;
                }
            }
        } else if (type == kDescriptorEndpointCompanion) {
            if (length < 6) {
                return result;
            }
            if (inside && pending_endpoint != 0) {
                if ((pending_endpoint & kEndpointIn) != 0) {
                    result.bulk_in_burst = config[offset + 2] & 0x1F;
                } else {
                    result.bulk_out_burst = config[offset + 2] & 0x1F;
                }
            }
            pending_endpoint = 0;
        } else {
            pending_endpoint = 0;
        }
        offset += length;
    }
    result.found = candidate && in_endpoints == 1 && out_endpoints == 1;
    return result;
}

}
