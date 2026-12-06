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
#include "usb_bot.hpp"

#include <cstring>

using namespace hombre;

namespace {

inline u32 le32(const u8* p) {
    return static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8) |
           (static_cast<u32>(p[2]) << 16) | (static_cast<u32>(p[3]) << 24);
}

inline void put_le32(u8* p, u32 v) {
    p[0] = static_cast<u8>(v);
    p[1] = static_cast<u8>(v >> 8);
    p[2] = static_cast<u8>(v >> 16);
    p[3] = static_cast<u8>(v >> 24);
}

inline u32 be32(const u8* p) {
    return (static_cast<u32>(p[0]) << 24) | (static_cast<u32>(p[1]) << 16) |
           (static_cast<u32>(p[2]) << 8) | p[3];
}

constexpr u32 kTag = 0x11223344;

// Answers command blocks against a four block image. Data-in reads walk the
// image, fixed replies come from response, and injection flags stall a data
// read, stall a status read, change the status or the tag, or fail outright.
struct FakeTransport {
    static constexpr u32 kBlocks = 4;
    static constexpr u32 kBlockBytes = 512;

    u8 disk[kBlocks * kBlockBytes] = {};
    u8 bulk_in_ep = 0x81;
    u8 bulk_out_ep = 0x02;

    int stall_data_reads = 0;
    int stall_csw_reads = 0;
    bool error_in = false;
    bool fail_clear = false;
    bool fail_reset = false;
    bool fail_command = false;
    int not_ready_commands = 0;
    int override_status = -1;
    bool bad_tag = false;
    u32 forced_residue = 0;

    u32 clear_calls = 0;
    u8 last_cleared = 0;
    u32 reset_calls = 0;
    u32 sense_commands = 0;

    bool command_active = false;
    u32 tag = 0;
    u32 data_length = 0;
    u32 data_sent = 0;
    u8 cdb[16] = {};
    bool data_in = false;
    bool write_pending = false;
    u32 read_lba = 0;
    u32 write_lba = 0;
    u8 response[36] = {};
    u32 response_length = 0;
    bool status_ready = false;
    u8 status = 0;
    u32 residue = 0;

    u8 sense_key = 0;
    u8 sense_asc = 0;
    u8 sense_ascq = 0;

    FakeTransport() {
        for (u32 block = 0; block < kBlocks; ++block) {
            for (u32 i = 0; i < kBlockBytes; ++i) {
                disk[block * kBlockBytes + i] = static_cast<u8>(block * 17 + i);
            }
        }
    }

    u8 bulk_in_endpoint() const { return bulk_in_ep; }

    u8 bulk_out_endpoint() const { return bulk_out_ep; }

    TransportResult bulk_in(u8* out, u32 length, u32& got) {
        got = 0;
        if (error_in) {
            return TransportResult::Error;
        }
        if (command_active && data_in && data_sent < data_length) {
            if (stall_data_reads > 0) {
                --stall_data_reads;
                return TransportResult::Stall;
            }
            u32 count = data_length - data_sent;
            if (count > length) {
                count = length;
            }
            for (u32 i = 0; i < count; ++i) {
                out[i] = byte_at(data_sent + i);
            }
            data_sent += count;
            got = count;
            if (data_sent == data_length) {
                status_ready = true;
            }
            return TransportResult::Ok;
        }
        if (!status_ready || length < kCswBytes) {
            return TransportResult::Error;
        }
        if (stall_csw_reads > 0) {
            --stall_csw_reads;
            return TransportResult::Stall;
        }
        put_le32(out, kCswSignature);
        put_le32(out + 4, bad_tag ? tag + 1 : tag);
        put_le32(out + 8, residue);
        out[12] = status;
        got = kCswBytes;
        status_ready = false;
        command_active = false;
        return TransportResult::Ok;
    }

    bool bulk_out(const u8* data, u32 length) {
        if (length == kCbwBytes && data[0] == 0x55 && data[1] == 0x53 && data[2] == 0x42 &&
            data[3] == 0x43) {
            start_command(data);
            return true;
        }
        if (write_pending && length == data_length) {
            for (u32 i = 0; i < length; ++i) {
                disk[write_lba * kBlockBytes + i] = data[i];
            }
            write_pending = false;
            status_ready = true;
            return true;
        }
        return false;
    }

    bool clear_halt(u8 endpoint) {
        ++clear_calls;
        last_cleared = endpoint;
        if (fail_clear) {
            return false;
        }
        if (endpoint == bulk_in_ep && command_active && data_in && data_sent < data_length) {
            data_sent = data_length;
            status_ready = true;
        }
        return true;
    }

    bool reset_recovery() {
        ++reset_calls;
        command_active = false;
        return !fail_reset;
    }

    u8 byte_at(u32 offset) const {
        if (response_length != 0) {
            return offset < response_length ? response[offset] : 0;
        }
        return disk[read_lba * kBlockBytes + offset];
    }

    void start_command(const u8* cbw) {
        command_active = true;
        write_pending = false;
        data_sent = 0;
        response_length = 0;
        status_ready = false;
        status = 0;
        residue = forced_residue;
        tag = le32(cbw + 4);
        data_length = le32(cbw + 8);
        data_in = (cbw[12] & 0x80) != 0;
        for (u32 i = 0; i < 16; ++i) {
            cdb[i] = cbw[15 + i];
        }
        switch (cdb[0]) {
        case 0x28:
            read_lba = be32(cdb + 2);
            status_ready = data_length == 0;
            break;
        case 0x2A:
            write_lba = be32(cdb + 2);
            write_pending = true;
            break;
        case 0x12:
            make_inquiry();
            status_ready = data_length == 0;
            break;
        case 0x25:
            make_capacity();
            status_ready = data_length == 0;
            break;
        case 0x03:
            ++sense_commands;
            make_sense();
            status_ready = data_length == 0;
            break;
        case 0x00:
            status_ready = true;
            if (not_ready_commands > 0) {
                --not_ready_commands;
                status = 1;
            }
            break;
        default:
            status = 1;
            status_ready = true;
            break;
        }
        if (cdb[0] != 0x03) {
            if (override_status >= 0) {
                status = static_cast<u8>(override_status);
            }
            if (fail_command) {
                status = 1;
            }
        }
        if (status != 0 && cdb[0] != 0x03) {
            residue = data_length;
        }
    }

    void make_inquiry() {
        response_length = 36;
        response[0] = 0x00;
        response[1] = 0x80;
        response[4] = 31;
        const char vendor[9] = "FAKEVEND";
        const char product[17] = "FAKE STICK";
        for (u32 i = 0; i < 8; ++i) {
            response[8 + i] = static_cast<u8>(vendor[i]);
        }
        for (u32 i = 0; i < 16; ++i) {
            response[16 + i] = static_cast<u8>(product[i]);
        }
    }

    void make_capacity() {
        response_length = 8;
        response[0] = 0;
        response[1] = 0;
        response[2] = 0;
        response[3] = static_cast<u8>(kBlocks - 1);
        response[4] = 0;
        response[5] = 0;
        response[6] = 0x02;
        response[7] = 0x00;
    }

    void make_sense() {
        response_length = 18;
        response[0] = 0x70;
        response[2] = sense_key;
        response[7] = 10;
        response[12] = sense_asc;
        response[13] = sense_ascq;
    }
};

BotResult run(FakeTransport& transport, const Cdb& command, u8* data, u32 data_len,
              DataDirection direction, u32 tag) {
    return run_bot_command(transport, 0, command.bytes, command.length, data, data_len, direction,
                           tag);
}

void cbw_layout() {
    constexpr u8 kCdb[10] = {0x28, 0, 0x00, 0x00, 0x00, 0x02, 0, 0x00, 0x01, 0};
    const Cbw cbw = build_cbw(0x11223344, 512, DataDirection::In, 3, kCdb, sizeof(kCdb));
    CHECK_EQ(static_cast<u32>(sizeof(Cbw)), 31u);
    CHECK_EQ(cbw.bytes[0], 0x55);
    CHECK_EQ(cbw.bytes[1], 0x53);
    CHECK_EQ(cbw.bytes[2], 0x42);
    CHECK_EQ(cbw.bytes[3], 0x43);
    CHECK_EQ(le32(cbw.bytes + 4), 0x11223344u);
    CHECK_EQ(le32(cbw.bytes + 8), 512u);
    CHECK_EQ(cbw.bytes[12], 0x80);
    CHECK_EQ(cbw.bytes[13], 3);
    CHECK_EQ(cbw.bytes[14], 10);
    for (u32 i = 0; i < 10; ++i) {
        CHECK_EQ(cbw.bytes[15 + i], kCdb[i]);
    }
    CHECK_EQ(cbw.bytes[25], 0);

    CHECK_EQ(build_cbw(1, 0, DataDirection::Out, 0, kCdb, 10).bytes[12], 0x00);
    CHECK_EQ(build_cbw(1, 0, DataDirection::Out, 0x13, kCdb, 10).bytes[13], 3);

    constexpr u8 kLongCdb[20] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10,
                                 11, 12, 13, 14, 15, 16, 17, 18, 19, 20};
    const Cbw long_cbw = build_cbw(1, 0, DataDirection::In, 0, kLongCdb, sizeof(kLongCdb));
    CHECK_EQ(long_cbw.bytes[14], 16);
    CHECK_EQ(long_cbw.bytes[30], 16);
    CHECK_EQ(build_cbw(1, 0, DataDirection::In, 0, nullptr, 10).bytes[14], 0);
}

void csw_validation() {
    u8 csw[kCswBytes] = {};
    put_le32(csw, kCswSignature);
    put_le32(csw + 4, kTag);
    put_le32(csw + 8, 7);
    u32 residue = 0;
    CHECK_EQ(validate_csw(csw, sizeof(csw), kTag, residue), CswStatus::Ok);
    CHECK_EQ(residue, 7u);

    csw[12] = 1;
    CHECK_EQ(validate_csw(csw, sizeof(csw), kTag, residue), CswStatus::Failed);
    CHECK_EQ(residue, 7u);

    csw[12] = 2;
    CHECK_EQ(validate_csw(csw, sizeof(csw), kTag, residue), CswStatus::PhaseError);
    csw[12] = 3;
    CHECK_EQ(validate_csw(csw, sizeof(csw), kTag, residue), CswStatus::PhaseError);

    csw[0] = 0;
    CHECK_EQ(validate_csw(csw, sizeof(csw), kTag, residue), CswStatus::BadSignature);
    CHECK_EQ(residue, 0u);

    put_le32(csw, kCswSignature);
    CHECK_EQ(validate_csw(csw, sizeof(csw), kTag + 1, residue), CswStatus::BadTag);
    CHECK_EQ(residue, 7u);

    CHECK_EQ(validate_csw(csw, kCswBytes - 1, kTag, residue), CswStatus::Short);
    CHECK_EQ(residue, 0u);
    CHECK_EQ(validate_csw(nullptr, kCswBytes, kTag, residue), CswStatus::Short);
}

void read_command_succeeds() {
    FakeTransport transport;
    u8 data[512] = {};
    const BotResult result = run(transport, build_read10(1, 1), data, sizeof(data),
                                 DataDirection::In, kTag);
    CHECK_EQ(result.status, BotStatus::Ok);
    CHECK_EQ(result.residue, 0u);
    for (u32 i = 0; i < sizeof(data); ++i) {
        CHECK_EQ(data[i], transport.disk[512 + i]);
    }
}

void write_command_succeeds() {
    FakeTransport transport;
    u8 data[512] = {};
    for (u32 i = 0; i < sizeof(data); ++i) {
        data[i] = static_cast<u8>(i * 7 + 3);
    }
    const BotResult result = run(transport, build_write10(2, 1), data, sizeof(data),
                                 DataDirection::Out, kTag);
    CHECK_EQ(result.status, BotStatus::Ok);
    for (u32 i = 0; i < sizeof(data); ++i) {
        CHECK_EQ(transport.disk[2 * 512 + i], data[i]);
    }
}

void inquiry_and_capacity_commands() {
    FakeTransport transport;
    u8 inquiry_data[36] = {};
    BotResult result =
        run(transport, build_inquiry(), inquiry_data, sizeof(inquiry_data), DataDirection::In,
            kTag);
    CHECK_EQ(result.status, BotStatus::Ok);
    Inquiry inquiry;
    CHECK(parse_inquiry(inquiry_data, sizeof(inquiry_data), inquiry));
    CHECK(inquiry.removable);
    CHECK_EQ(std::strcmp(inquiry.vendor, "FAKEVEND"), 0);
    CHECK_EQ(std::strcmp(inquiry.product, "FAKE STICK"), 0);

    u8 capacity_data[8] = {};
    result = run(transport, build_read_capacity10(), capacity_data, sizeof(capacity_data),
                 DataDirection::In, kTag);
    CHECK_EQ(result.status, BotStatus::Ok);
    Capacity10 capacity;
    CHECK(parse_capacity10(capacity_data, sizeof(capacity_data), capacity));
    CHECK_EQ(capacity.last_lba, FakeTransport::kBlocks - 1);
    CHECK_EQ(capacity.block_size, 512u);
}

void a_stalled_data_read_enters_the_status_stage() {
    FakeTransport transport;
    transport.stall_data_reads = 1;
    transport.fail_command = true;
    u8 data[512] = {};
    const BotResult result =
        run(transport, build_read10(1, 1), data, sizeof(data), DataDirection::In, kTag);
    CHECK_EQ(result.status, BotStatus::Failed);
    CHECK_EQ(transport.clear_calls, 1u);
    CHECK_EQ(transport.last_cleared, 0x81);
    CHECK_EQ(transport.reset_calls, 0u);
}

void a_stalled_status_read_is_retried_once() {
    FakeTransport transport;
    transport.stall_csw_reads = 1;
    u8 data[8] = {};
    const BotResult result = run(transport, build_read_capacity10(), data, sizeof(data),
                                 DataDirection::In, kTag);
    CHECK_EQ(result.status, BotStatus::Ok);
    CHECK_EQ(transport.clear_calls, 1u);
    CHECK_EQ(transport.last_cleared, 0x81);
    CHECK_EQ(transport.reset_calls, 0u);
}

void two_stalled_status_reads_recover_the_device() {
    FakeTransport transport;
    transport.stall_csw_reads = 2;
    u8 data[8] = {};
    const BotResult result = run(transport, build_read_capacity10(), data, sizeof(data),
                                 DataDirection::In, kTag);
    CHECK_EQ(result.status, BotStatus::TransportError);
    CHECK_EQ(transport.clear_calls, 1u);
    CHECK_EQ(transport.reset_calls, 1u);
}

void a_status_error_recovers_the_device() {
    FakeTransport transport;
    transport.override_status = 2;
    const BotResult result =
        run(transport, build_test_unit_ready(), nullptr, 0, DataDirection::In, kTag);
    CHECK_EQ(result.status, BotStatus::PhaseError);
    CHECK_EQ(transport.reset_calls, 1u);
}

void a_bad_tag_recovers_the_device() {
    FakeTransport transport;
    transport.bad_tag = true;
    const BotResult result =
        run(transport, build_test_unit_ready(), nullptr, 0, DataDirection::In, kTag);
    CHECK_EQ(result.status, BotStatus::PhaseError);
    CHECK_EQ(transport.reset_calls, 1u);
}

void a_transport_error_recovers_the_device() {
    FakeTransport transport;
    transport.error_in = true;
    const BotResult result =
        run(transport, build_test_unit_ready(), nullptr, 0, DataDirection::In, kTag);
    CHECK_EQ(result.status, BotStatus::TransportError);
    CHECK_EQ(transport.reset_calls, 1u);
}

void a_failed_clear_halts_the_command() {
    FakeTransport transport;
    transport.stall_csw_reads = 1;
    transport.fail_clear = true;
    const BotResult result =
        run(transport, build_test_unit_ready(), nullptr, 0, DataDirection::In, kTag);
    CHECK_EQ(result.status, BotStatus::TransportError);
    CHECK_EQ(transport.reset_calls, 1u);
}

void residue_is_reported() {
    FakeTransport transport;
    transport.forced_residue = 10;
    u8 data[512] = {};
    const BotResult result =
        run(transport, build_read10(1, 1), data, sizeof(data), DataDirection::In, kTag);
    CHECK_EQ(result.status, BotStatus::Ok);
    CHECK_EQ(result.residue, 10u);
}

void scsi_success_needs_no_sense() {
    FakeTransport transport;
    u8 data[512] = {};
    const ScsiRunResult result =
        run_scsi_with_sense(transport, 0, build_read10(1, 1), data, sizeof(data),
                            DataDirection::In, kTag, 3, [] {});
    CHECK_EQ(result.status, BotStatus::Ok);
    CHECK_EQ(result.sense, SenseClass::Ok);
    CHECK_EQ(transport.sense_commands, 0u);
}

void a_medium_error_is_classified_without_a_retry() {
    FakeTransport transport;
    transport.fail_command = true;
    transport.sense_key = 3;
    transport.sense_asc = 0x11;
    u32 delays = 0;
    u8 data[512] = {};
    const ScsiRunResult result =
        run_scsi_with_sense(transport, 0, build_read10(1, 1), data, sizeof(data),
                            DataDirection::In, kTag, 3, [&delays] { ++delays; });
    CHECK_EQ(result.status, BotStatus::Failed);
    CHECK_EQ(result.sense, SenseClass::MediumError);
    CHECK_EQ(delays, 0u);
    CHECK_EQ(transport.sense_commands, 1u);
}

void becoming_ready_is_retried_until_the_device_answers() {
    FakeTransport transport;
    transport.not_ready_commands = 2;
    transport.sense_key = 2;
    transport.sense_asc = 0x04;
    transport.sense_ascq = 1;
    u32 delays = 0;
    const ScsiRunResult result =
        run_scsi_with_sense(transport, 0, build_test_unit_ready(), nullptr, 0, DataDirection::In,
                            kTag, 3, [&delays] { ++delays; });
    CHECK_EQ(result.status, BotStatus::Ok);
    CHECK_EQ(result.sense, SenseClass::Ok);
    CHECK_EQ(delays, 2u);
    CHECK_EQ(transport.sense_commands, 2u);
}

void becoming_ready_gives_up_after_the_retries() {
    FakeTransport transport;
    transport.not_ready_commands = 10;
    transport.sense_key = 2;
    transport.sense_asc = 0x04;
    transport.sense_ascq = 2;
    u32 delays = 0;
    const ScsiRunResult result =
        run_scsi_with_sense(transport, 0, build_test_unit_ready(), nullptr, 0, DataDirection::In,
                            kTag, 2, [&delays] { ++delays; });
    CHECK_EQ(result.status, BotStatus::Failed);
    CHECK_EQ(result.sense, SenseClass::NotReadyBecomingReady);
    CHECK_EQ(delays, 2u);
    CHECK_EQ(transport.sense_commands, 3u);
}

void a_unit_attention_is_not_retried() {
    FakeTransport transport;
    transport.fail_command = true;
    transport.sense_key = 6;
    transport.sense_asc = 0x28;
    u32 delays = 0;
    u8 data[512] = {};
    const ScsiRunResult result =
        run_scsi_with_sense(transport, 0, build_read10(1, 1), data, sizeof(data),
                            DataDirection::In, kTag, 3, [&delays] { ++delays; });
    CHECK_EQ(result.status, BotStatus::Failed);
    CHECK_EQ(result.sense, SenseClass::UnitAttention);
    CHECK_EQ(delays, 0u);
}

}

int main() {
    cbw_layout();
    csw_validation();
    read_command_succeeds();
    write_command_succeeds();
    inquiry_and_capacity_commands();
    a_stalled_data_read_enters_the_status_stage();
    a_stalled_status_read_is_retried_once();
    two_stalled_status_reads_recover_the_device();
    a_status_error_recovers_the_device();
    a_bad_tag_recovers_the_device();
    a_transport_error_recovers_the_device();
    a_failed_clear_halts_the_command();
    residue_is_reported();
    scsi_success_needs_no_sense();
    a_medium_error_is_classified_without_a_retry();
    becoming_ready_is_retried_until_the_device_answers();
    becoming_ready_gives_up_after_the_retries();
    a_unit_attention_is_not_retried();
    return check::finish("test_usb_bot");
}
