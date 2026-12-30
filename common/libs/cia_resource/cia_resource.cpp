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

#include "cia_resource.hpp"

#include "../../log.hpp"
#include "../native.hpp"
#include "../version.hpp"

namespace hombre {

using m68k::ExitReason;
using m68k::Machine;

namespace {

constexpr const char* kNames[CiaResource::kUnits] = {"ciaa.resource", "ciab.resource"};
// struct Interrupt: its Node, then is_Data and is_Code.
constexpr u32 kIsData = 14;
constexpr u32 kIsCode = 18;
// The rounds serve goes for requests that come while handlers run.
constexpr u32 kServeRounds = 4;

}

struct CiaNatives {
    using Unit = CiaResource::Unit;

    static Unit& of(void* ctx) { return *static_cast<Unit*>(ctx); }

    // The ICR bit of D0, a WORD; kBits for one that is none.
    static u32 bit_of(const Machine& m) {
        const u32 bit = m.cpu.d[0] & 0xFFFF;
        return bit < CiaResource::kBits ? bit : CiaResource::kBits;
    }

    // AddICRVector(iCRBit D0, interrupt A1): the owner's interrupt when the
    // bit has one, else 0 with the bit taken and enabled.
    static void add(void* ctx, Machine& m) {
        Unit& unit = of(ctx);
        const u32 bit = bit_of(m);
        const u32 interrupt = m.cpu.a[1];
        if (bit == CiaResource::kBits || interrupt == 0) {
            native::set_result(m, interrupt);
            return;
        }
        if (unit.vectors[bit] != 0) {
            native::set_result(m, unit.vectors[bit]);
            return;
        }
        CiaResource& r = *unit.owner;
        if (r.is_keys_bit(unit, bit) && r.system_keys_ != 0) {
            // The system owns the bit until a program takes it: it gets the
            // system's interrupt back, and a program gets the system's.
            if (interrupt == r.system_keys_) {
                r.put_system_keys_back();
                native::set_result(m, 0);
                return;
            }
            if (r.system_keys_in_place_) {
                native::set_result(m, r.system_keys_);
                return;
            }
            m.mem.write8(r.passed_flag_, 0);
        }
        unit.vectors[bit] = interrupt;
        unit.owners[bit] = r.exec_->this_task();
        unit.enabled = static_cast<u8>(unit.enabled | 1u << bit);
        r.write_mask(unit, static_cast<u8>(CiaResource::kSetClear | 1u << bit));
        LogLine()
            .text("cia: ")
            .text(kNames[unit.index])
            .text(" bit ")
            .dec(bit)
            .text(" taken")
            .send();
        r.exec_->wake_interrupts();
        native::set_result(m, 0);
    }

    // RemICRVector(iCRBit D0, interrupt A1): the bit is given up, and
    // disabled, when interrupt owns it.
    static void remove(void* ctx, Machine& m) {
        Unit& unit = of(ctx);
        const u32 bit = bit_of(m);
        CiaResource& r = *unit.owner;
        // Taking the system's owner away leaves the bit free for the program
        // that asks next, and remembers who did it.
        if (r.is_keys_bit(unit, bit) && r.system_keys_ != 0 && r.system_keys_in_place_ &&
            m.cpu.a[1] == r.system_keys_) {
            r.system_keys_in_place_ = false;
            r.system_keys_remover_ = r.exec_->this_task();
            return;
        }
        if (bit == CiaResource::kBits || unit.vectors[bit] == 0 ||
            unit.vectors[bit] != m.cpu.a[1]) {
            return;
        }
        r.drop(unit, bit);
    }

    // AbleICR(mask D0): the enable mask before, changed as mask says: bit 7
    // set enables its bits, clear disables them; 0 only reads it.
    static void able(void* ctx, Machine& m) {
        Unit& unit = of(ctx);
        const u8 mask = static_cast<u8>(m.cpu.d[0]);
        const u8 old = unit.enabled;
        const u8 bits = mask & CiaResource::kBitsMask;
        if (bits != 0) {
            unit.enabled = (mask & CiaResource::kSetClear) != 0
                               ? static_cast<u8>(unit.enabled | bits)
                               : static_cast<u8>(unit.enabled & ~bits);
            unit.owner->write_mask(unit, static_cast<u8>(mask & (CiaResource::kSetClear | bits)));
            unit.owner->exec_->wake_interrupts();
        }
        native::set_result(m, old);
    }

    // SetICR(mask D0): the requests before, changed as mask says: bit 7 set
    // causes its bits, clear clears them; 0 only reads them.
    static void set(void* ctx, Machine& m) {
        Unit& unit = of(ctx);
        CiaResource& r = *unit.owner;
        r.sample(unit);
        const u8 mask = static_cast<u8>(m.cpu.d[0]);
        const u8 old = unit.pending;
        const u8 bits = mask & CiaResource::kBitsMask;
        if ((mask & CiaResource::kSetClear) != 0) {
            unit.pending = static_cast<u8>(unit.pending | bits);
            if (bits != 0) {
                r.exec_->wake_interrupts();
            }
        } else {
            unit.pending = static_cast<u8>(unit.pending & ~bits);
        }
        native::set_result(m, old);
    }
};

namespace {

struct Function {
    u32 lvo;
    m68k::NativeFn fn;
    const char* name;
};

constexpr Function kFunctions[] = {
    {cia_lvo::AddICRVector, CiaNatives::add, "AddICRVector"},
    {cia_lvo::RemICRVector, CiaNatives::remove, "RemICRVector"},
    {cia_lvo::AbleICR, CiaNatives::able, "AbleICR"},
    {cia_lvo::SetICR, CiaNatives::set, "SetICR"},
};

u64 source_due(void* ctx) {
    return static_cast<CiaResource*>(ctx)->due_us();
}

void source_serve(void* ctx) {
    static_cast<CiaResource*>(ctx)->serve();
}

}

bool CiaResource::init(Machine& m, Exec& exec, const Host& host) {
    m_ = &m;
    exec_ = &exec;
    host_ = host;
    system_keys_ = 0;
    passed_flag_ = 0;
    system_keys_in_place_ = false;
    system_keys_remover_ = 0;
    for (u32 i = 0; i < kUnits; ++i) {
        Unit& unit = units_[i];
        unit = Unit{};
        unit.owner = this;
        unit.index = i;
        for (const Function& f : kFunctions) {
            unit.fns[f.lvo / ndk::LIB_VECTSIZE - 1] = NativeVector{f.fn, f.name};
        }
        unit.base = exec.make_native_resource(kNames[i], kHombreLibVersion, unit.fns, kVectors,
                                              &unit);
        if (unit.base == 0) {
            return false;
        }
    }
    exec.set_interrupt_source(Exec::InterruptSource{&source_due, &source_serve, this});
    return true;
}

void CiaResource::drop(Unit& unit, u32 bit) {
    unit.vectors[bit] = 0;
    unit.owners[bit] = 0;
    unit.enabled = static_cast<u8>(unit.enabled & ~(1u << bit));
    unit.pending = static_cast<u8>(unit.pending & ~(1u << bit));
    write_mask(unit, static_cast<u8>(1u << bit));
}

void CiaResource::put_system_keys_back() {
    system_keys_in_place_ = system_keys_ != 0;
    system_keys_remover_ = 0;
}

void CiaResource::set_system_keys(u32 interrupt, u32 flag) {
    system_keys_ = interrupt;
    passed_flag_ = flag;
    put_system_keys_back();
}

bool CiaResource::keyboard_passed_on() const {
    if (!keyboard_taken() || passed_flag_ == 0) {
        return false;
    }
    u32 value = 0;
    return m_->mem.read8(passed_flag_, value) && value != 0;
}

void CiaResource::give_back_of(u32 task) {
    if (task == 0) {
        return;
    }
    bool keys_dropped = false;
    for (Unit& unit : units_) {
        for (u32 bit = 0; bit < kBits; ++bit) {
            if (unit.vectors[bit] != 0 && unit.owners[bit] == task) {
                const bool keys = is_keys_bit(unit, bit);
                drop(unit, bit);
                keys_dropped = keys_dropped || keys;
                LogLine()
                    .text("cia: ")
                    .text(kNames[unit.index])
                    .text(" bit ")
                    .dec(bit)
                    .text(" given back for an ended program")
                    .send();
            }
        }
    }
    // The system's owner comes back when the bit is free again, whether the
    // program that had it ended or only gave it up.
    if (system_keys_ != 0 && !system_keys_in_place_ && units_[0].vectors[kSerialBit] == 0 &&
        (keys_dropped || system_keys_remover_ == task)) {
        put_system_keys_back();
    }
}

bool CiaResource::has_vectors(const Unit& unit) const {
    for (u32 vector : unit.vectors) {
        if (vector != 0) {
            return true;
        }
    }
    return false;
}

void CiaResource::sample(Unit& unit) {
    if (host_.read != nullptr) {
        unit.pending = static_cast<u8>(unit.pending | (host_.read(host_.ctx, unit.index, kIcr) &
                                                       kBitsMask));
    }
}

void CiaResource::write_mask(Unit& unit, u8 value) {
    if (host_.write != nullptr) {
        host_.write(host_.ctx, unit.index, kIcr, value);
    }
}

u64 CiaResource::due_us() {
    u64 due = ~0ull;
    for (u32 i = 0; i < kUnits; ++i) {
        const Unit& unit = units_[i];
        if (!has_vectors(unit)) {
            continue;
        }
        // What SetICR caused, or a handler left for the next round.
        if ((unit.pending & unit.enabled) != 0) {
            return 0;
        }
        const u64 at = host_.due_us != nullptr ? host_.due_us(host_.ctx, i) : ~0ull;
        if (at < due) {
            due = at;
        }
    }
    return due;
}

void CiaResource::serve() {
    for (Unit& unit : units_) {
        if (has_vectors(unit)) {
            serve_unit(unit);
        }
    }
}

// As the system's server for the level: ICR is read once a round, which
// clears it, and each bit that is set, enabled and owned has its handler
// called, lowest bit first, until a round finds nothing more.
void CiaResource::serve_unit(Unit& unit) {
    const u32 chips = unit.index == 0 ? kCiaA : kCiaB;
    for (u32 round = 0; round < kServeRounds; ++round) {
        if (host_.due_us != nullptr && host_.due_us(host_.ctx, unit.index) == 0) {
            sample(unit);
        }
        const u8 ready = static_cast<u8>(unit.pending & unit.enabled);
        bool ran = false;
        for (u32 bit = 0; bit < kBits; ++bit) {
            const u32 interrupt = unit.vectors[bit];
            if ((ready & 1u << bit) == 0 || interrupt == 0) {
                continue;
            }
            unit.pending = static_cast<u8>(unit.pending & ~(1u << bit));
            u32 code = 0;
            u32 data = 0;
            if (!m_->mem.read32(interrupt + kIsCode, code) ||
                !m_->mem.read32(interrupt + kIsData, data)) {
                code = 0;
            }
            const ExitReason why = exec_->call_interrupt_code(code, data, chips);
            ran = true;
            if (why != ExitReason::Returned && unit.vectors[bit] == interrupt) {
                // A handler that does not return would take every later one
                // with it: the bit is free and quiet again.
                LogLine()
                    .text("cia: took the handler of ")
                    .text(kNames[unit.index])
                    .text(" bit ")
                    .dec(bit)
                    .text(" off: ")
                    .text(code == 0 ? "no code" : m68k::exit_reason_name(why))
                    .send();
                drop(unit, bit);
                if (is_keys_bit(unit, bit)) {
                    put_system_keys_back();
                }
            }
        }
        if (!ran) {
            return;
        }
    }
}

}
