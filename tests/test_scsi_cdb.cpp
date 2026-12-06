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
#include "scsi_cdb.hpp"

#include <cstring>

using namespace hombre;

namespace {

void expect_cdb(const Cdb& cdb, u8 length, const u8* expected) {
    CHECK_EQ(cdb.length, length);
    for (u8 i = 0; i < length; ++i) {
        CHECK_EQ(cdb.bytes[i], expected[i]);
    }
}

void inquiry_cdb() {
    constexpr u8 kInquiry[6] = {0x12, 0, 0, 0, 36, 0};
    expect_cdb(build_inquiry(), 6, kInquiry);
    CHECK_EQ(build_inquiry(96).bytes[4], 96);
}

void test_unit_ready_and_request_sense_cdbs() {
    constexpr u8 kTestUnitReady[6] = {0x00, 0, 0, 0, 0, 0};
    constexpr u8 kRequestSense[6] = {0x03, 0, 0, 0, 18, 0};
    expect_cdb(build_test_unit_ready(), 6, kTestUnitReady);
    expect_cdb(build_request_sense(), 6, kRequestSense);
    CHECK_EQ(build_request_sense(252).bytes[4], 252);
}

void capacity_cdbs() {
    constexpr u8 kCapacity10[10] = {0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    constexpr u8 kCapacity16[16] = {0x9E, 0x10, 0, 0, 0, 0, 0, 0,
                                    0,    0,    0, 0, 0, 0, 0, 0};
    expect_cdb(build_read_capacity10(), 10, kCapacity10);
    expect_cdb(build_read_capacity16(), 16, kCapacity16);
}

void read_write_and_cache_cdbs() {
    constexpr u8 kRead10[10] = {0x28, 0, 0x12, 0x34, 0x56, 0x78, 0, 0x01, 0x02, 0};
    constexpr u8 kWrite10[10] = {0x2A, 0, 0x12, 0x34, 0x56, 0x78, 0, 0x01, 0x02, 0};
    constexpr u8 kSynchronize[10] = {0x35, 0, 0x01, 0x02, 0x03, 0x04, 0, 0x00, 0x05, 0};
    expect_cdb(build_read10(0x12345678, 0x0102), 10, kRead10);
    const u8 kRead16[16] = {0x88, 0, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06,
                            0x07, 0x08, 0x00, 0x01, 0x00, 0x02, 0, 0};
    expect_cdb(build_read16(0x0102030405060708ull, 0x00010002), 16, kRead16);
    const u8 kWrite16[16] = {0x8A, 0, 0, 0, 0, 0, 0x80, 0, 0, 0, 0, 0, 0, 0x08, 0, 0};
    expect_cdb(build_write16(0x80000000ull, 8), 16, kWrite16);
    expect_cdb(build_write10(0x12345678, 0x0102), 10, kWrite10);
    expect_cdb(build_synchronize_cache10(0x01020304, 5), 10, kSynchronize);
}

void parse_an_inquiry_response() {
    u8 data[36] = {};
    data[0] = 0x00;
    data[1] = 0x80;
    data[4] = 31;
    const char vendor[9] = "ACME";
    const char product[17] = "USB DISK";
    for (u32 i = 0; i < 8; ++i) {
        data[8 + i] = static_cast<u8>(vendor[i]);
    }
    for (u32 i = 0; i < 16; ++i) {
        data[16 + i] = static_cast<u8>(product[i]);
    }
    Inquiry inquiry;
    CHECK(parse_inquiry(data, sizeof(data), inquiry));
    CHECK_EQ(inquiry.peripheral_device_type, 0);
    CHECK(inquiry.removable);
    CHECK_EQ(std::strcmp(inquiry.vendor, "ACME"), 0);
    CHECK_EQ(std::strcmp(inquiry.product, "USB DISK"), 0);

    data[0] = 0xFF;
    data[1] = 0x00;
    CHECK(parse_inquiry(data, sizeof(data), inquiry));
    CHECK_EQ(inquiry.peripheral_device_type, 0x1F);
    CHECK(!inquiry.removable);

    data[8] = 'A';
    data[9] = 'B';
    data[10] = 0x01;
    data[11] = 'C';
    data[12] = 'D';
    CHECK(parse_inquiry(data, sizeof(data), inquiry));
    CHECK_EQ(std::strcmp(inquiry.vendor, "AB CD"), 0);
}

void malformed_inquiry_responses_are_refused() {
    u8 data[36] = {};
    data[4] = 31;
    Inquiry inquiry;
    CHECK(!parse_inquiry(data, 35, inquiry));
    CHECK(!parse_inquiry(nullptr, 36, inquiry));
    data[4] = 20;
    CHECK(!parse_inquiry(data, sizeof(data), inquiry));
    data[4] = 40;
    CHECK(!parse_inquiry(data, sizeof(data), inquiry));
}

void parse_fixed_sense_data() {
    constexpr u8 kCurrent[18] = {0x70, 0, 0x02, 0, 0, 0, 0, 10, 0, 0, 0, 0, 0x3A, 0x00};
    constexpr u8 kDeferred[18] = {0x71, 0, 0x06, 0, 0, 0, 0, 10, 0, 0, 0, 0, 0x28, 0x01};
    SenseData sense;
    CHECK(parse_sense(kCurrent, sizeof(kCurrent), sense));
    CHECK_EQ(sense.response_code, 0x70);
    CHECK_EQ(sense.key, 2);
    CHECK_EQ(sense.asc, 0x3A);
    CHECK_EQ(sense.ascq, 0);
    CHECK(parse_sense(kDeferred, sizeof(kDeferred), sense));
    CHECK_EQ(sense.response_code, 0x71);
    CHECK_EQ(sense.key, 6);
    CHECK_EQ(sense.asc, 0x28);
    CHECK_EQ(sense.ascq, 1);
}

// A device with more sense data than the 18 bytes asked for says so in the
// additional length; the bytes read still hold the key and codes.
void parse_fixed_sense_data_longer_than_read() {
    u8 data[18] = {0x70, 0, 0x02, 0, 0, 0, 0, 0xF4, 0, 0, 0, 0, 0x04, 0x01};
    SenseData sense;
    CHECK(parse_sense(data, sizeof(data), sense));
    CHECK_EQ(sense.key, 2);
    CHECK_EQ(sense.asc, 0x04);
    CHECK_EQ(sense.ascq, 1);
    CHECK(classify_sense(sense.key, sense.asc, sense.ascq) ==
          SenseClass::NotReadyBecomingReady);
    data[7] = 10;
    CHECK(parse_sense(data, 17, sense));
    CHECK_EQ(sense.asc, 0x04);
    CHECK(parse_sense(data, 14, sense));
    CHECK_EQ(sense.ascq, 1);
}

void parse_descriptor_sense_data() {
    u8 data[12] = {};
    data[0] = 0x72;
    data[1] = 10;
    data[2] = 0x06;
    data[3] = 0x29;
    data[4] = 0x02;
    SenseData sense;
    CHECK(parse_sense(data, sizeof(data), sense));
    CHECK_EQ(sense.response_code, 0x72);
    CHECK_EQ(sense.key, 6);
    CHECK_EQ(sense.asc, 0x29);
    CHECK_EQ(sense.ascq, 2);

    data[0] = 0x73;
    CHECK(parse_sense(data, sizeof(data), sense));
    CHECK_EQ(sense.response_code, 0x73);
}

void malformed_sense_data_is_refused() {
    u8 fixed[18] = {};
    fixed[0] = 0x70;
    fixed[7] = 10;
    SenseData sense;
    CHECK(!parse_sense(fixed, 13, sense));
    fixed[7] = 4;
    CHECK(!parse_sense(fixed, sizeof(fixed), sense));
    CHECK(!parse_sense(nullptr, 18, sense));

    u8 descriptor[12] = {};
    descriptor[0] = 0x72;
    descriptor[1] = 10;
    CHECK(!parse_sense(descriptor, 8, sense));
    descriptor[1] = 5;
    CHECK(!parse_sense(descriptor, sizeof(descriptor), sense));
    descriptor[1] = 10;
    descriptor[0] = 0x74;
    CHECK(!parse_sense(descriptor, sizeof(descriptor), sense));
}

void parse_capacity_data() {
    constexpr u8 kCapacity10[8] = {0x00, 0x00, 0x0F, 0xFF, 0x00, 0x00, 0x02, 0x00};
    Capacity10 capacity10;
    CHECK(parse_capacity10(kCapacity10, sizeof(kCapacity10), capacity10));
    CHECK_EQ(capacity10.last_lba, 4095u);
    CHECK_EQ(capacity10.block_size, 512u);
    CHECK(!parse_capacity10(kCapacity10, 7, capacity10));
    CHECK(!parse_capacity10(nullptr, 8, capacity10));

    u8 capacity16_bytes[32] = {};
    capacity16_bytes[4] = 0xFF;
    capacity16_bytes[5] = 0xFF;
    capacity16_bytes[6] = 0xFF;
    capacity16_bytes[7] = 0xFF;
    capacity16_bytes[8] = 0x00;
    capacity16_bytes[9] = 0x00;
    capacity16_bytes[10] = 0x10;
    capacity16_bytes[11] = 0x00;
    Capacity16 capacity16;
    CHECK(parse_capacity16(capacity16_bytes, sizeof(capacity16_bytes), capacity16));
    CHECK_EQ(capacity16.last_lba, 0x00000000FFFFFFFFull);
    CHECK_EQ(capacity16.block_size, 4096u);
    CHECK(!parse_capacity16(capacity16_bytes, 11, capacity16));
}

void classify_sense_keys() {
    CHECK_EQ(classify_sense(0, 0, 0), SenseClass::Ok);
    CHECK_EQ(classify_sense(2, 0x04, 0), SenseClass::NotReadyBecomingReady);
    CHECK_EQ(classify_sense(2, 0x04, 1), SenseClass::NotReadyBecomingReady);
    CHECK_EQ(classify_sense(2, 0x04, 2), SenseClass::NotReadyBecomingReady);
    CHECK_EQ(classify_sense(2, 0x04, 3), SenseClass::Other);
    CHECK_EQ(classify_sense(2, 0x3A, 0), SenseClass::NotReadyNoMedium);
    CHECK_EQ(classify_sense(6, 0x28, 0), SenseClass::UnitAttention);
    CHECK_EQ(classify_sense(6, 0x29, 3), SenseClass::UnitAttention);
    CHECK_EQ(classify_sense(6, 0x00, 0), SenseClass::Other);
    CHECK_EQ(classify_sense(3, 0x11, 0), SenseClass::MediumError);
    CHECK_EQ(classify_sense(7, 0x27, 0), SenseClass::DataProtect);
    CHECK_EQ(classify_sense(5, 0x24, 0), SenseClass::Other);
    CHECK_EQ(classify_sense(1, 0x18, 0), SenseClass::Other);
}

}

int main() {
    inquiry_cdb();
    test_unit_ready_and_request_sense_cdbs();
    capacity_cdbs();
    read_write_and_cache_cdbs();
    parse_an_inquiry_response();
    malformed_inquiry_responses_are_refused();
    parse_fixed_sense_data();
    parse_fixed_sense_data_longer_than_read();
    parse_descriptor_sense_data();
    malformed_sense_data_is_refused();
    parse_capacity_data();
    classify_sense_keys();
    return check::finish("test_scsi_cdb");
}
