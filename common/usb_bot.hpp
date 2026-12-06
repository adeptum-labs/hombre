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

#include "scsi_cdb.hpp"
#include "types.hpp"

// The USB Mass Storage Bulk-Only Transport: command, data and status
// blocks, the command runner with its stall recovery, and the request sense
// step a failed command needs. The transport is the caller's: the runner
// only sends bytes and asks it to clear a halt or to perform reset
// recovery. A transport provides bulk_out, bulk_in returning
// TransportResult, clear_halt, reset_recovery, and bulk_in_endpoint and
// bulk_out_endpoint naming the endpoints the command uses.

namespace hombre {

inline constexpr u32 kCbwSignature = 0x43425355;
inline constexpr u32 kCswSignature = 0x53425355;
inline constexpr usize kCbwBytes = 31;
inline constexpr usize kCswBytes = 13;

struct Cbw {
    u8 bytes[kCbwBytes] = {};
};

struct Csw {
    u8 bytes[kCswBytes] = {};
};

static_assert(sizeof(Cbw) == 31);
static_assert(sizeof(Csw) == 13);

enum class DataDirection : u8 {
    Out,
    In,
};

enum class TransportResult : u8 {
    Ok,
    Stall,
    Error,
};

enum class CswStatus : u8 {
    Ok,
    Failed,
    PhaseError,
    BadSignature,
    BadTag,
    Short,
};

enum class BotStatus : u8 {
    Ok,
    Failed,
    PhaseError,
    TransportError,
};

struct BotResult {
    BotStatus status = BotStatus::Ok;
    u32 residue = 0;
};

namespace bot_detail {

constexpr u32 get_u32(const u8* p) {
    return static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8) |
           (static_cast<u32>(p[2]) << 16) | (static_cast<u32>(p[3]) << 24);
}

constexpr void put_u32(u8* p, u32 v) {
    p[0] = static_cast<u8>(v);
    p[1] = static_cast<u8>(v >> 8);
    p[2] = static_cast<u8>(v >> 16);
    p[3] = static_cast<u8>(v >> 24);
}

}

constexpr Cbw build_cbw(u32 tag, u32 data_len, DataDirection direction, u8 lun, const u8* cdb,
                        u32 cdb_len) {
    Cbw cbw;
    bot_detail::put_u32(cbw.bytes, kCbwSignature);
    bot_detail::put_u32(cbw.bytes + 4, tag);
    bot_detail::put_u32(cbw.bytes + 8, data_len);
    cbw.bytes[12] = direction == DataDirection::In ? 0x80 : 0x00;
    cbw.bytes[13] = static_cast<u8>(lun & 0x0F);
    u32 length = cdb_len > 16 ? 16 : cdb_len;
    if (cdb == nullptr) {
        length = 0;
    }
    cbw.bytes[14] = static_cast<u8>(length);
    for (u32 i = 0; i < length; ++i) {
        cbw.bytes[15 + i] = cdb[i];
    }
    return cbw;
}

// Checks a command status block against the tag of the command that asked
// for it. The residue is reported whenever the block is long enough to hold
// one; a block shorter than 13 bytes, a wrong signature, a wrong tag or a
// status other than 0 or 1 is a protocol error.
constexpr CswStatus validate_csw(const u8* csw, usize bytes, u32 expected_tag, u32& residue) {
    residue = 0;
    if (csw == nullptr || bytes < kCswBytes) {
        return CswStatus::Short;
    }
    if (bot_detail::get_u32(csw) != kCswSignature) {
        return CswStatus::BadSignature;
    }
    residue = bot_detail::get_u32(csw + 8);
    if (bot_detail::get_u32(csw + 4) != expected_tag) {
        return CswStatus::BadTag;
    }
    if (csw[12] == 0) {
        return CswStatus::Ok;
    }
    if (csw[12] == 1) {
        return CswStatus::Failed;
    }
    return CswStatus::PhaseError;
}

// Runs one command: the command block goes out, the data stage follows in
// the given direction, and the status block comes back. A stalled data-in
// endpoint is cleared and the status stage is entered, as the Bulk-Only
// Transport requires. A stalled status read is cleared and tried once more
// before reset recovery. A status block with a phase error, a bad
// signature, a bad tag or a short read also ends in reset recovery.
template <class Transport>
BotResult run_bot_command(Transport& transport, u8 lun, const u8* cdb, u8 cdb_len, u8* data,
                          u32 data_len, DataDirection direction, u32 tag) {
    if (data_len != 0 && data == nullptr) {
        return {BotStatus::TransportError, 0};
    }
    const Cbw cbw = build_cbw(tag, data_len, direction, lun, cdb, cdb_len);
    if (!transport.bulk_out(cbw.bytes, kCbwBytes)) {
        transport.reset_recovery();
        return {BotStatus::TransportError, 0};
    }
    if (data_len != 0) {
        if (direction == DataDirection::In) {
            u32 got = 0;
            const TransportResult state = transport.bulk_in(data, data_len, got);
            if (state == TransportResult::Stall) {
                if (!transport.clear_halt(transport.bulk_in_endpoint())) {
                    transport.reset_recovery();
                    return {BotStatus::TransportError, 0};
                }
            } else if (state != TransportResult::Ok) {
                transport.reset_recovery();
                return {BotStatus::TransportError, 0};
            }
        } else if (!transport.bulk_out(data, data_len)) {
            if (!transport.clear_halt(transport.bulk_out_endpoint())) {
                transport.reset_recovery();
                return {BotStatus::TransportError, 0};
            }
        }
    }
    u8 csw[kCswBytes] = {};
    u32 got = 0;
    TransportResult state = transport.bulk_in(csw, kCswBytes, got);
    if (state == TransportResult::Stall) {
        if (!transport.clear_halt(transport.bulk_in_endpoint())) {
            transport.reset_recovery();
            return {BotStatus::TransportError, 0};
        }
        state = transport.bulk_in(csw, kCswBytes, got);
        if (state == TransportResult::Stall) {
            transport.reset_recovery();
            return {BotStatus::TransportError, 0};
        }
    }
    if (state != TransportResult::Ok) {
        transport.reset_recovery();
        return {BotStatus::TransportError, 0};
    }
    u32 residue = 0;
    switch (validate_csw(csw, got, tag, residue)) {
    case CswStatus::Ok:
        return {BotStatus::Ok, residue};
    case CswStatus::Failed:
        return {BotStatus::Failed, residue};
    default:
        transport.reset_recovery();
        return {BotStatus::PhaseError, residue};
    }
}

struct ScsiRunResult {
    BotStatus status = BotStatus::Ok;
    SenseClass sense = SenseClass::Ok;
    u32 residue = 0;
};

// Runs a SCSI command and, when the device reports a failed status, asks
// for its sense data and classifies it. A device that is still becoming
// ready is retried up to retries times, with delay called between tries.
template <class Transport, class Delay>
ScsiRunResult run_scsi_with_sense(Transport& transport, u8 lun, const Cdb& command, u8* data,
                                  u32 data_len, DataDirection direction, u32 tag, u32 retries,
                                  Delay delay) {
    u32 next_tag = tag;
    for (u32 attempt = 0;; ++attempt) {
        const BotResult result = run_bot_command(transport, lun, command.bytes, command.length,
                                                 data, data_len, direction, next_tag++);
        if (result.status != BotStatus::Failed) {
            return {result.status, SenseClass::Ok, result.residue};
        }
        u8 sense_bytes[18] = {};
        const Cdb sense_command = build_request_sense();
        const BotResult sense_result =
            run_bot_command(transport, lun, sense_command.bytes, sense_command.length, sense_bytes,
                            static_cast<u32>(sizeof(sense_bytes)), DataDirection::In,
                            next_tag++);
        if (sense_result.status != BotStatus::Ok) {
            return {sense_result.status, SenseClass::Other, result.residue};
        }
        const u32 sense_length =
            sense_result.residue < sizeof(sense_bytes)
                ? static_cast<u32>(sizeof(sense_bytes)) - sense_result.residue
                : 0;
        SenseData sense_data;
        if (!parse_sense(sense_bytes, sense_length, sense_data)) {
            return {BotStatus::Failed, SenseClass::Other, result.residue};
        }
        const SenseClass classified =
            classify_sense(sense_data.key, sense_data.asc, sense_data.ascq);
        if (classified != SenseClass::NotReadyBecomingReady || attempt >= retries) {
            return {BotStatus::Failed, classified, result.residue};
        }
        delay();
    }
}

}
