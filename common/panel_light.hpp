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

#include "acpi_madt.hpp"
#include "acpi_timers.hpp"
#include "aml_scan.hpp"
#include "types.hpp"

// The light of a laptop's panel, which its embedded controller sets.
//
// On the Intel Santa Rosa laptops built by Compal the controller changes the
// light itself when its keys are pressed, but only once an operating system
// has turned the firmware's ACPI mode on. It goes on doing so after the mode
// is turned off again, which leaves the power button and the rest to the
// firmware. From then on, though, it asks the operating system instead of the
// firmware for the temperature of the chip set, so that question has to be
// answered, the way the firmware's own byte code does.
namespace hombre {

struct PanelLightMap {
    bool present = false;
    u16 smi_port = 0;
    u8 acpi_on = 0;
    u8 acpi_off = 0;
    u16 control_port = 0;   // the PM1a control register
    u64 function = 0;       // where a call to the firmware puts its number
    u64 parameter = 0;      // and its parameter
    u16 trap_port = 0;      // a write there makes the call
    u64 answer = 0;         // where the firmware leaves the temperature
    u8 light = 0;           // the controller's registers for the light
    u8 temperature = 0;     // and for the chip set's temperature
};

inline constexpr u32 kFullPanelLight = 7;

namespace panel_light_detail {

// _Q63: PRM0 = 0x35, SMIF = 0x89, TRP0 = 0, a sleep of 0x32 ms, then
// NBTP = BDB1 unless that is 0xFE.
inline constexpr u8 kAskForTemperature[] = {
    '_',  'Q',  '6',  '3',  0x00, 0x70, 0x0A, 0x35, 'P',  'R',  'M',  '0',  0x70, 0x0A, 0x89,
    'S',  'M',  'I',  'F',  0x70, 0x00, 'T',  'R',  'P',  '0',  0x5B, 0x22, 0x0A, 0x32, 0xA0,
    0x0F, 0x93, 'B',  'D',  'B',  '1',  0x0A, 0xFE, 'P',  '8',  'X',  'H',  0x00, 0x0A, 0xFE,
    0xA1, 0x0A, 0x70, 'B',  'D',  'B',  '1',  'N',  'B',  'T',  'P'};

inline constexpr u32 kFadtDsdtOffset = 40;
inline constexpr u32 kFadtSmiPortOffset = 48;
inline constexpr u32 kFadtAcpiOnOffset = 52;
inline constexpr u32 kFadtAcpiOffOffset = 53;
inline constexpr u32 kFadtControlOffset = 64;
inline constexpr u32 kFadtMinBytes = 68;

}

// Where the firmware of such a laptop keeps all this; not present on any
// other machine.
inline PanelLightMap panel_light_map(const u8* fadt, const u8* dsdt) {
    using namespace panel_light_detail;
    PanelLightMap map{};
    if (fadt == nullptr || dsdt == nullptr || acpi_detail::load_u32(fadt + 4) < kFadtMinBytes) {
        return map;
    }
    const AmlScan code(dsdt, acpi_detail::load_u32(dsdt + 4));
    if (!code.holds(kAskForTemperature, sizeof kAskForTemperature)) {
        return map;
    }
    const AmlRegion shared = code.region("GNVS");
    const AmlRegion trap = code.region("IO_T");
    const AmlRegion bios = code.region("BDAB");
    const AmlRegion controller = code.region("ERAM");
    const i32 function = code.byte_field("GNVS", "SMIF");
    const i32 parameter = code.byte_field("GNVS", "PRM0");
    const i32 trap_at = code.byte_field("IO_T", "TRP0");
    const i32 answer = code.byte_field("BDAB", "BDB1");
    const i32 light = code.byte_field("ERAM", "BNDT");
    const i32 temperature = code.byte_field("ERAM", "NBTP");
    const u32 smi_port = acpi_detail::load_u32(fadt + kFadtSmiPortOffset);
    const u32 control_port = acpi_detail::load_u32(fadt + kFadtControlOffset);
    if (!shared.found || shared.space != kAmlMemory || !bios.found || bios.space != kAmlMemory ||
        !trap.found || trap.space != kAmlPorts || trap.address > 0xFF00 || !controller.found ||
        controller.space != kAmlController || function < 0 || parameter < 0 || trap_at < 0 ||
        trap_at > 0xFF || answer < 0 || light < 0 || light > 0xFF || temperature < 0 ||
        temperature > 0xFF || smi_port == 0 || smi_port > 0xFFFF || control_port == 0 ||
        control_port > 0xFFFF || fadt[kFadtAcpiOnOffset] == 0 || fadt[kFadtAcpiOffOffset] == 0) {
        return map;
    }
    map.present = true;
    map.smi_port = static_cast<u16>(smi_port);
    map.acpi_on = fadt[kFadtAcpiOnOffset];
    map.acpi_off = fadt[kFadtAcpiOffOffset];
    map.control_port = static_cast<u16>(control_port);
    map.function = shared.address + static_cast<u32>(function);
    map.parameter = shared.address + static_cast<u32>(parameter);
    map.trap_port = static_cast<u16>(trap.address + static_cast<u32>(trap_at));
    map.answer = bios.address + static_cast<u32>(answer);
    map.light = static_cast<u8>(light);
    map.temperature = static_cast<u8>(temperature);
    return map;
}

inline PanelLightMap acpi_read_panel_light(u64 rsdp_phys, AcpiRead read) {
    const u8* fadt = acpi_find_table(rsdp_phys, read, "FACP");
    if (fadt == nullptr ||
        acpi_detail::load_u32(fadt + 4) < panel_light_detail::kFadtMinBytes) {
        return PanelLightMap{};
    }
    const u32 dsdt = acpi_detail::load_u32(fadt + panel_light_detail::kFadtDsdtOffset);
    return panel_light_map(fadt, acpi_detail::find_table(dsdt, read, "DSDT"));
}

// Follows the light, a step at each tick and never waiting. Io has in8, in16
// and out8 for ports, and peek and poke for bytes of physical memory.
template <typename Io>
class PanelLight {
public:
    constexpr PanelLight() = default;

    void start(const PanelLightMap& map) {
        map_ = map;
        stage_ = map.present ? Stage::TurnOn : Stage::Off;
    }

    // True when the light was changed since the last call, its level then in
    // level: 0 to kFullPanelLight.
    bool tick(Io& io, u64 now, u32& level) {
        switch (stage_) {
        case Stage::Off:
            return false;
        case Stage::TurnOn:
            io.out8(map_.smi_port, map_.acpi_on);
            enter(Stage::TurnOff, now + kModeUs);
            return false;
        case Stage::TurnOff:
            if ((io.in16(map_.control_port) & kAcpiMode) != 0 || now >= due_) {
                io.out8(map_.smi_port, map_.acpi_off);
                enter(Stage::Idle, now + kLookUs);
            }
            return false;
        case Stage::Answer:
            if (now >= due_) {
                give_answer(io, now);
            }
            return false;
        case Stage::Idle:
            if (now >= due_) {
                begin(io, now);
            }
            return false;
        case Stage::Send:
        case Stage::Receive:
            return go_on(io, now, level);
        }
        return false;
    }

    bool running() const { return stage_ != Stage::Off; }

private:
    enum class Stage : u8 { Off, TurnOn, TurnOff, Idle, Send, Receive, Answer };
    enum class Job : u8 { Light, Question, Temperature };

    static constexpr u16 kData = 0x62;
    static constexpr u16 kCommand = 0x66;
    static constexpr u8 kReplyFull = 0x01;
    static constexpr u8 kInputFull = 0x02;
    static constexpr u8 kAsking = 0x20;
    static constexpr u8 kRead = 0x80;
    static constexpr u8 kWrite = 0x81;
    static constexpr u8 kQuestion = 0x84;
    static constexpr u16 kAcpiMode = 1;
    static constexpr u8 kTemperatureAsked = 0x63;
    static constexpr u8 kNoTemperature = 0xFE;
    static constexpr u8 kTemperatureCall = 0x35;
    static constexpr u8 kControllerCalls = 0x89;
    // How long the firmware may take to change mode, a handshake with the
    // controller, and a call; how often the light is looked at and a
    // question is taken.
    static constexpr u64 kModeUs = 3000000;
    static constexpr u64 kHandshakeUs = 100000;
    static constexpr u64 kCallUs = 50000;
    static constexpr u64 kLookUs = 50000;
    static constexpr u64 kQuestionUs = 1000000;
    // So many handshakes in a row without an end stop it for good.
    static constexpr u32 kMaxFailures = 50;

    void enter(Stage stage, u64 due) {
        stage_ = stage;
        due_ = due;
    }

    void send(Io& io, Job job, u8 command, u32 count, u8 first, u8 second, u64 now) {
        job_ = job;
        out_[0] = first;
        out_[1] = second;
        sent_ = 0;
        count_ = count;
        io.out8(kCommand, command);
        enter(Stage::Send, now + kHandshakeUs);
    }

    void begin(Io& io, u64 now) {
        const u8 status = io.in8(kCommand);
        if ((status & kReplyFull) != 0) {
            // A reply nobody took, as to whoever ran before a restart.
            (void)io.in8(kData);
            fail(now);
        } else if ((status & kInputFull) != 0) {
            fail(now);
        } else if ((status & kAsking) != 0 && now >= next_question_) {
            next_question_ = now + kQuestionUs;
            send(io, Job::Question, kQuestion, 0, 0, 0, now);
        } else {
            send(io, Job::Light, kRead, 1, map_.light, 0, now);
        }
    }

    bool go_on(Io& io, u64 now, u32& level) {
        const u8 status = io.in8(kCommand);
        if (stage_ == Stage::Send && (status & kInputFull) == 0) {
            if (sent_ < count_) {
                io.out8(kData, out_[sent_++]);
                return false;
            }
            if (job_ == Job::Temperature) {
                failures_ = 0;
                enter(Stage::Idle, now + kLookUs);
                return false;
            }
            stage_ = Stage::Receive;
        }
        if (stage_ == Stage::Receive && (status & kReplyFull) != 0) {
            failures_ = 0;
            enter(Stage::Idle, now + kLookUs);
            return take(io, io.in8(kData), now, level);
        }
        if (now >= due_) {
            fail(now);
        }
        return false;
    }

    bool take(Io& io, u8 value, u64 now, u32& level) {
        if (job_ == Job::Question) {
            if (value == kTemperatureAsked) {
                io.poke(map_.parameter, kTemperatureCall);
                io.poke(map_.function, kControllerCalls);
                io.out8(map_.trap_port, 0);
                enter(Stage::Answer, now + kCallUs);
            }
            return false;
        }
        if (value > kFullPanelLight || value == light_) {
            return false;
        }
        const bool known = light_ != kUnknown;
        light_ = value;
        level = value;
        return known;
    }

    void give_answer(Io& io, u64 now) {
        const u8 temperature = io.peek(map_.answer);
        if (temperature == kNoTemperature) {
            enter(Stage::Idle, now + kLookUs);
        } else if ((io.in8(kCommand) & (kInputFull | kReplyFull)) != 0) {
            fail(now);
        } else {
            send(io, Job::Temperature, kWrite, 2, map_.temperature, temperature, now);
        }
    }

    void fail(u64 now) {
        ++failures_;
        enter(failures_ < kMaxFailures ? Stage::Idle : Stage::Off, now + kLookUs);
    }

    static constexpr u32 kUnknown = 0x100;

    PanelLightMap map_{};
    Stage stage_ = Stage::Off;
    Job job_ = Job::Light;
    u8 out_[2]{};
    u32 sent_ = 0;
    u32 count_ = 0;
    u32 failures_ = 0;
    u32 light_ = kUnknown;
    u64 due_ = 0;
    u64 next_question_ = 0;
};

}
