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

#include "../../common/boot_info.hpp"
#include "../../common/format.hpp"
#include "../../common/types.hpp"
#include "../framebuffer.hpp"
#include "g80_bus.hpp"
#include "g80_evo.hpp"
#include "g80_plan.hpp"
#include "g80_regs.hpp"
#include "g80_snapshot.hpp"
#include "g80_timing.hpp"
#include "g80_vbios.hpp"

// The native-mode display driver. It reads the state the firmware left,
// checks it, and then changes only the scan-out methods over a channel it
// takes from the firmware. The raster, the pixel clock and the output route
// keep their values, so every refusal can leave the firmware's picture on
// screen.

namespace hombre::g80 {

struct DisplayBoot {
    FramebufferInfo fb{};
    bool force_vesa = false;
    u32 edid_bytes = 0;
    u8 edid[kEdidBytes] = {};
};

struct G80DisplayVram {
    u64 base = 0;
    u64 reserve = 0;
};

struct G80Log {
    void* context = nullptr;
    void (*line)(void* context, const char* text) = nullptr;
};

enum class DisplayState : u8 {
    Absent,
    Probed,
    Native,
    Vesa,
    Dead,
};

inline const char* refusal_text(Refusal refusal) {
    switch (refusal) {
    case Refusal::None:
        return "none";
    case Refusal::ForcedVesa:
        return "forced vesa";
    case Refusal::NoVesaFramebuffer:
        return "no vesa framebuffer";
    case Refusal::NoDevice:
        return "no device";
    case Refusal::NoClock:
        return "no calibrated clock";
    case Refusal::WrongChipset:
        return "wrong chipset";
    case Refusal::VbiosMissing:
        return "no vbios";
    case Refusal::VbiosInvalid:
        return "invalid vbios";
    case Refusal::NoLvdsInDcb:
        return "no lvds in dcb";
    case Refusal::AmbiguousLvds:
        return "ambiguous lvds";
    case Refusal::DcbHeadMismatch:
        return "dcb head mismatch";
    case Refusal::SorNotLvds:
        return "sor not lvds";
    case Refusal::SorOwnerInvalid:
        return "sor owner invalid";
    case Refusal::HeadNotActive:
        return "head not active";
    case Refusal::SorNotPowered:
        return "sor not powered";
    case Refusal::RasterInvalid:
        return "raster invalid";
    case Refusal::RasterMismatch:
        return "raster mismatch";
    case Refusal::EdidMismatch:
        return "edid mismatch";
    case Refusal::SurfaceMismatch:
        return "surface mismatch";
    case Refusal::ChannelBusy:
        return "channel busy";
    case Refusal::AssemblyDirty:
        return "assembly dirty";
    case Refusal::VramLayoutConflict:
        return "vram layout conflict";
    case Refusal::FirmwareBufferInReserve:
        return "firmware buffer in reserve";
    case Refusal::VramMapFailed:
        return "vram map failed";
    case Refusal::Bar1NotIdentity:
        return "bar1 not identity";
    case Refusal::HandoverTimeout:
        return "handover timeout";
    case Refusal::AcquireTimeout:
        return "acquire timeout";
    case Refusal::MethodBusy:
        return "method busy";
    case Refusal::MethodTimeout:
        return "method timeout";
    case Refusal::ChannelError:
        return "channel error";
    case Refusal::AssemblyMismatch:
        return "assembly mismatch";
    case Refusal::CursorChannelTimeout:
        return "cursor channel timeout";
    case Refusal::VerifyFailed:
        return "verify failed";
    case Refusal::RollbackFailed:
        return "rollback failed";
    }
    return "unknown";
}

// A fixed line with decimal and hexadecimal numbers for the serial log.
class DisplayLogLine {
public:
    DisplayLogLine& text(const char* value) {
        while (value != nullptr && *value != '\0' && length_ + 1 < sizeof buffer_) {
            buffer_[length_++] = *value++;
        }
        return *this;
    }

    DisplayLogLine& dec(u64 value) { return number(value, 10); }
    DisplayLogLine& hex(u32 value) { return number(value, 16); }

    void send(const G80Log& log) const {
        if (log.line == nullptr) {
            return;
        }
        char line[sizeof buffer_];
        for (usize i = 0; i < length_; ++i) {
            line[i] = buffer_[i];
        }
        line[length_] = '\0';
        log.line(log.context, line);
    }

private:
    DisplayLogLine& number(u64 value, unsigned base) {
        char digits[24];
        if (format_u64(digits, sizeof digits, value, base) != 0) {
            text(digits);
        }
        return *this;
    }

    char buffer_[160] = {};
    usize length_ = 0;
};

class G80Display {
public:
    explicit G80Display(G80Bus& bus) : bus_(bus), core_(bus, 0), cursor_(bus, 0) {}

    void set_log(G80Log log) { log_ = log; }

    DisplayState state() const { return state_; }
    Refusal last_refusal() const { return last_refusal_; }
    const VbiosInfo& vbios() const { return vbios_; }
    const TakeoverPlan& chosen() const { return chosen_; }
    const DisplaySnapshot& snapshot() const { return snapshot_; }
    G80DisplayVram vram() const { return G80DisplayVram{chosen_.layout.base, chosen_.layout.reserve}; }
    bool modeset_seen() const { return modeset_seen_; }

    // Reads the firmware state and checks it against the tables, the monitor
    // and the loader's framebuffer. Writes only the PRAMIN window register
    // through the bus, which restores it, and the cursor slot during the
    // BAR1 identity check. Once a takeover has begun the driver owns the
    // core channel, and a second probe changes nothing.
    Refusal probe(const DisplayBoot& boot) {
        if (state_ == DisplayState::Native || state_ == DisplayState::Vesa ||
            state_ == DisplayState::Dead) {
            return Refusal::ChannelBusy;
        }
        boot_ = boot;
        state_ = DisplayState::Absent;
        last_refusal_ = Refusal::None;
        if (boot.force_vesa) {
            return refuse(Refusal::ForcedVesa);
        }
        if (boot.fb.phys == 0 || boot.fb.format != kFramebufferBgrx8 || boot.fb.width == 0 ||
            boot.fb.height == 0) {
            return refuse(Refusal::NoVesaFramebuffer);
        }
        if (bus_.now_us() == 0) {
            return refuse(Refusal::NoClock);
        }
        if (((bus_.rd32(kG80PmcBoot0) >> 20) & 0x1ff) != kG80ChipsetG84) {
            return refuse(Refusal::WrongChipset);
        }
        log_caps();

        u32 bytes = 0;
        Refusal refusal = read_vbios(bus_, vbios_image_, sizeof vbios_image_, bytes);
        if (refusal != Refusal::None) {
            return refuse(refusal);
        }
        refusal = parse_vbios(vbios_image_, bytes, vbios_);
        if (refusal != Refusal::None) {
            return refuse(refusal);
        }
        refusal = capture_snapshot(bus_, snapshot_);
        if (refusal != Refusal::None) {
            return refuse(refusal);
        }
        const u8* edid = boot.edid_bytes == kEdidBytes ? boot.edid : nullptr;
        FirmwareBuffers firmware{};
        TakeoverPlan plan{};
        refusal = plan_takeover(snapshot_, vbios_, edid, boot.fb, bus_.vram_bytes(),
                                bus_.bar1_bytes(), bus_.bar1_phys(), plan, &firmware);
        if (refusal == Refusal::FirmwareBufferInReserve) {
            log_firmware_buffers(firmware);
        }
        if (refusal != Refusal::None) {
            return refuse(refusal);
        }
        chosen_ = plan;
        if (!bus_.map_vram(chosen_.layout.base, chosen_.layout.reserve)) {
            return refuse(Refusal::VramMapFailed);
        }
        refusal = check_bar1_identity();
        if (refusal != Refusal::None) {
            return refuse(refusal);
        }
        log_findings();
        last_refusal_ = Refusal::None;
        state_ = DisplayState::Probed;
        return Refusal::None;
    }

    // Takes the core channel, writes the scan-out state for the native mode
    // and shows it. A failure before the first update leaves the firmware's
    // picture untouched; a failure at or after it puts the firmware's values
    // back.
    Refusal take_over(Framebuffer& out) {
        if (state_ != DisplayState::Probed) {
            return refuse(Refusal::NoDevice);
        }
        Refusal refusal = copy_capabilities();
        if (refusal != Refusal::None) {
            return fail_vesa(refusal);
        }
        core_.set_head(chosen_.head);
        refusal = core_.acquire();
        if (refusal != Refusal::None) {
            return fail_vesa(refusal);
        }
        cursor_.set_head(chosen_.head);
        cursor_available_ = cursor_.acquire() == Refusal::None;
        if (!cursor_available_) {
            log_note("cursor channel unavailable");
        }
        refusal = check_assembly();
        if (refusal != Refusal::None) {
            return fail_vesa(refusal);
        }
        write_pio_memory();

        u8* surface = bus_.vram_cpu(chosen_.layout.base);
        u8* lut = bus_.vram_cpu(chosen_.layout.lut_offset);
        u8* cursor_image = bus_.vram_cpu(chosen_.layout.cursor_offset);
        if (surface == nullptr || lut == nullptr || cursor_image == nullptr) {
            return fail_vesa(Refusal::VramMapFailed);
        }
        zero_bytes(surface, static_cast<u64>(chosen_.layout.surface_pitch) * chosen_.raster.height);
        build_lut(lut);
        zero_bytes(cursor_image, kG80CursorSlotBytes);
        bus_.vram_flush();

        native_width_ = chosen_.raster.width;
        native_height_ = chosen_.raster.height;
        mode_width_ = native_width_;
        mode_height_ = native_height_;
        cursor_visible_ = false;
        ScanoutSpec spec{};
        spec.head = chosen_.head;
        spec.surface_offset = chosen_.layout.base;
        spec.surface_width = native_width_;
        spec.surface_height = native_height_;
        spec.surface_pitch = chosen_.layout.surface_pitch;
        spec.out_width = native_width_;
        spec.out_height = native_height_;
        spec.lut_offset = chosen_.layout.lut_offset;
        spec.cursor_offset = chosen_.layout.cursor_offset;
        spec.cursor_visible = false;
        spec.scaler = 0;
        spec.params = chosen_.params;
        const ScanoutBatch batch = build_scanout(spec);
        refusal = send_batch(batch);
        if (refusal != Refusal::None) {
            return fail_vesa(refusal);
        }
        refusal = check_batch(batch);
        if (refusal != Refusal::None) {
            return fail_vesa(refusal);
        }
        refusal = update();
        if (refusal != Refusal::None) {
            return rollback_after(refusal);
        }
        refusal = verify(batch);
        if (refusal != Refusal::None) {
            return rollback_after(refusal);
        }
        state_ = DisplayState::Native;
        out = Framebuffer(surface, native_width_, native_height_, chosen_.layout.surface_pitch,
                          kFramebufferBgrx8);
        last_refusal_ = Refusal::None;
        return Refusal::None;
    }

    // Scales a smaller picture over the native raster. The raster itself and
    // the pixel clock stay as the firmware left them.
    bool set_mode(u32 width, u32 height, Framebuffer& out) {
        if (state_ != DisplayState::Native || width < 320 || height < 200 ||
            width > native_width_ || height > native_height_) {
            return false;
        }
        const u32 pitch = pitch_for(width);
        if (static_cast<u64>(pitch) * height > chosen_.layout.reserve - kG80CursorFromReserveEnd) {
            return false;
        }
        busy_ = true;
        mode_width_ = width;
        mode_height_ = height;
        u8* surface = bus_.vram_cpu(chosen_.layout.base);
        if (surface == nullptr) {
            busy_ = false;
            return false;
        }
        zero_bytes(surface, static_cast<u64>(pitch) * height);
        bus_.vram_flush();

        const AspectSize fit = fit_aspect(width, height, native_width_, native_height_);
        const u32 scaler = scaler_for(width, height, fit.width, fit.height,
                                      snapshot_.head_caps[chosen_.head][3]);
        ScanoutSpec spec{};
        spec.head = chosen_.head;
        spec.surface_offset = chosen_.layout.base;
        spec.surface_width = width;
        spec.surface_height = height;
        spec.surface_pitch = pitch;
        spec.out_width = fit.width;
        spec.out_height = fit.height;
        spec.lut_offset = chosen_.layout.lut_offset;
        spec.cursor_offset = chosen_.layout.cursor_offset;
        spec.cursor_visible = cursor_visible_;
        spec.scaler = scaler;
        spec.params = chosen_.params;
        const ScanoutBatch batch = build_scanout(spec);
        Refusal refusal = send_batch(batch);
        if (refusal == Refusal::None) {
            refusal = check_batch(batch);
        }
        if (refusal == Refusal::None) {
            refusal = update();
        }
        if (refusal == Refusal::None) {
            refusal = verify(batch);
        }
        if (refusal != Refusal::None) {
            const Refusal rolled = rollback();
            busy_ = false;
            if (rolled != Refusal::None) {
                return false;
            }
            out = Framebuffer(bus_.vram_cpu(chosen_.layout.base), boot_.fb.width,
                              boot_.fb.height, boot_.fb.pitch_bytes, kFramebufferBgrx8);
            apply_queued_cursor();
            return true;
        }
        out = Framebuffer(surface, width, height, pitch, kFramebufferBgrx8);
        busy_ = false;
        last_refusal_ = Refusal::None;
        apply_queued_cursor();
        return true;
    }

    bool cursor_available() const {
        return state_ == DisplayState::Native && cursor_available_;
    }

    // Copies one 64 by 64 A8R8G8B8 image into the cursor slot. The image
    // change needs no update of its own.
    void cursor_shape(const u32* argb64x64) {
        if (argb64x64 == nullptr || state_ != DisplayState::Native) {
            return;
        }
        u8* slot = bus_.vram_cpu(chosen_.layout.cursor_offset);
        if (slot == nullptr) {
            return;
        }
        for (u32 i = 0; i < kG80CursorBytes; ++i) {
            slot[i] = reinterpret_cast<const u8*>(argb64x64)[i];
        }
        bus_.vram_flush();
    }

    // Moves the top-left corner. A move that arrives while the driver is
    // busy is kept and applied when the batch finishes.
    void cursor_move(i32 x, i32 y) {
        cursor_x_ = x;
        cursor_y_ = y;
        if (busy_) {
            queued_cursor_ = true;
            return;
        }
        move_cursor();
    }

    // Shows or hides the cursor with a cursor-only batch on the core channel.
    // A failure comes after the takeover's update, so it puts the firmware's
    // picture back, as a failed mode change does; state() then tells.
    Refusal cursor_show(bool visible) {
        if (state_ != DisplayState::Native || !cursor_available_) {
            cursor_visible_ = false;
            return Refusal::NoDevice;
        }
        busy_ = true;
        const ScanoutBatch batch =
            build_cursor_scanout(chosen_.head, chosen_.layout.cursor_offset, visible);
        Refusal refusal = send_batch(batch);
        if (refusal == Refusal::None) {
            refusal = check_batch(batch);
        }
        if (refusal == Refusal::None) {
            refusal = update();
        }
        if (refusal != Refusal::None) {
            log_refusal(refusal);
            cursor_visible_ = false;
            rollback();
            busy_ = false;
            return refusal;
        }
        cursor_visible_ = visible;
        busy_ = false;
        apply_queued_cursor();
        return Refusal::None;
    }

    // Puts the scan-out methods back to the values the firmware had and
    // updates once. Nothing else is touched, and the core channel stays with
    // this driver. Only a driver in native mode has anything to put back.
    Refusal restore_vesa() {
        if (state_ != DisplayState::Native) {
            return Refusal::NoDevice;
        }
        return rollback();
    }

private:
    Refusal rollback() {
        restore_pio_memory();
        const ScanoutBatch batch = build_restore(snapshot_, chosen_.head);
        Refusal refusal = send_batch(batch);
        if (refusal == Refusal::None) {
            refusal = check_batch(batch);
        }
        if (refusal == Refusal::None) {
            refusal = update();
        }
        if (refusal == Refusal::None) {
            refusal = verify(batch);
        }
        if (refusal != Refusal::None) {
            state_ = DisplayState::Dead;
            log_refusal(Refusal::RollbackFailed);
            return Refusal::RollbackFailed;
        }
        state_ = DisplayState::Vesa;
        last_refusal_ = Refusal::None;
        return Refusal::None;
    }

    // UPDATE, with the stage 2 head clock register logged when a
    // supervisor stage 2 ran.
    Refusal update() {
        core_.clear_supervisor();
        const Refusal refusal = core_.update();
        const SupervisorLog& log = core_.supervisor();
        for (u32 i = 0; i < log.count; ++i) {
            if (log.stages[i].stage != 2) {
                continue;
            }
            DisplayLogLine line;
            line.text("g80: supervisor 2 mask=").hex(log.stages[i].mask);
            line.text(" 614200=").hex(log.stages[i].clock).send(log_);
        }
        return refusal;
    }

    void restore_pio_memory() {
        if (!pio_written_) {
            return;
        }
        for (u32 i = 0; i < 4; ++i) {
            bus_.wr32(kG80PioMemory + i * 4, snapshot_.pio_memory[i]);
        }
        pio_written_ = false;
    }

    void log_firmware_buffers(const FirmwareBuffers& firmware) {
        DisplayLogLine line;
        line.text("g80: firmware lut=").hex(static_cast<u32>(firmware.lut_offset));
        line.text(firmware.lut ? "" : " (off)");
        line.text(" cursor=").hex(static_cast<u32>(firmware.cursor_offset));
        line.text(firmware.cursor ? "" : " (hidden)");
        line.text(" inside the reserve").send(log_);
    }

    Refusal refuse(Refusal refusal) {
        last_refusal_ = refusal;
        state_ = DisplayState::Absent;
        log_refusal(refusal);
        return refusal;
    }

    // No update has been sent, so the armed state is the firmware's; only
    // the memory description may need its old values back.
    Refusal fail_vesa(Refusal refusal) {
        restore_pio_memory();
        last_refusal_ = refusal;
        state_ = DisplayState::Vesa;
        log_refusal(refusal);
        return refusal;
    }

    Refusal rollback_after(Refusal refusal) {
        log_refusal(refusal);
        last_refusal_ = refusal;
        rollback();
        return refusal;
    }

    void log_note(const char* note) {
        DisplayLogLine{}.text("g80: ").text(note).send(log_);
    }

    void log_refusal(Refusal refusal) {
        DisplayLogLine line;
        line.text("g80: refused: ").text(refusal_text(refusal));
        if (last_method_ != 0) {
            line.text(" mthd=").hex(last_method_);
        }
        if (core_.trap_address() != 0) {
            line.text(" trap=").hex(core_.trap_address()).text("/").hex(core_.trap_data());
        }
        line.send(log_);
    }

    void log_caps() {
        DisplayLogLine line;
        line.text("g80: class=").hex(bus_.rd32(kG80DisplayCaps));
        line.text(" chipset=").hex((bus_.rd32(kG80PmcBoot0) >> 20) & 0x1ff);
        line.send(log_);
    }

    // One line per method pair so a photograph of the serial log carries the
    // whole firmware state.
    void log_findings() {
        DisplayLogLine line;
        line.text("g80: head=").dec(chosen_.head).text(" sor=").dec(chosen_.sor);
        line.text(" raster=").dec(chosen_.raster.width).text("x").dec(chosen_.raster.height);
        line.text(" clock=").dec(chosen_.raster.clock_khz).text("khz");
        line.text(" base=").hex(static_cast<u32>(chosen_.layout.base));
        line.text(" reserve=").hex(static_cast<u32>(chosen_.layout.reserve));
        line.send(log_);
        DisplayLogLine control;
        control.text("g80: ctl=").hex(snapshot_.active_heads).text("/").hex(snapshot_.intr1);
        control.text("/").hex(snapshot_.core_control).text("/").hex(snapshot_.method_port);
        control.text(" pio=").hex(snapshot_.pio_memory[0]).text("/")
            .hex(snapshot_.pio_memory[1]).text("/").hex(snapshot_.pio_memory[2]).text("/")
            .hex(snapshot_.pio_memory[3]);
        control.send(log_);
        if (vbios_.device_id != kG80DeviceG84m) {
            log_note("vbios device differs");
        }
        DisplayLogLine source;
        source.text("g80: vpll regs=").hex(snapshot_.vpll_control[chosen_.head]).text("/")
            .hex(snapshot_.vpll_stage1[chosen_.head]).text("/")
            .hex(snapshot_.vpll_stage2[chosen_.head]);
        source.text(" sor=").hex(snapshot_.sor_power[chosen_.sor]).text("/")
            .hex(snapshot_.sor_status[chosen_.sor]);
        source.send(log_);
        for (u32 i = 0; i < snapshot_.method_count; ++i) {
            const MethodState& state = snapshot_.methods[i];
            DisplayLogLine method;
            method.text("g80: mthd=").hex(state.method).text(" asm=").hex(state.assembly);
            method.text(" arm=").hex(state.armed).send(log_);
        }
        const u32 limited =
            chosen_.head == 0 ? vbios_.vpll0_ref_khz : vbios_.vpll1_ref_khz;
        const u32 reference =
            limited != 0 ? limited
                         : vbios_.pll_ref_khz != 0
                               ? vbios_.pll_ref_khz
                               : crystal_khz(snapshot_.pextdev_boot0);
        const VpllCoefficients pll = decode_vpll(snapshot_.vpll_stage1[chosen_.head],
                                                 snapshot_.vpll_stage2[chosen_.head],
                                                 snapshot_.vpll_control[chosen_.head]);
        const u32 generated = vpll_khz(reference, pll);
        DisplayLogLine vpll;
        vpll.text("g80: vpll=").dec(generated);
        vpll.text("khz sor_power=").hex(snapshot_.sor_power[chosen_.sor]);
        vpll.send(log_);
        if (generated != 0 && !close_frequency(generated, chosen_.raster.clock_khz)) {
            log_note("vpll differs from the armed clock");
        }
        if (chosen_.edid_valid) {
            DisplayLogLine edid;
            edid.text("g80: edid=").dec(chosen_.edid.hactive).text("x").dec(chosen_.edid.vactive);
            edid.text(" clock=").dec(chosen_.edid.clock_khz).send(log_);
        }
        VbiosMode strap{};
        const VbiosView view{vbios_image_, vbios_.image_bytes};
        if (vbios_strap_mode(view, vbios_, (snapshot_.pextdev_boot0 >> 24) & 0xf, strap)) {
            DisplayLogLine mode;
            mode.text("g80: strap mode=").dec(strap.hdisplay).text("x").dec(strap.vdisplay);
            mode.text(" clock=").dec(strap.clock_khz).send(log_);
        }
    }

    Refusal check_bar1_identity() {
        u8* slot = bus_.vram_cpu(chosen_.layout.cursor_offset);
        if (slot == nullptr) {
            return Refusal::VramMapFailed;
        }
        const u32 patterns[2] = {0xC0DE5A17, 0x5A17C0DE};
        Refusal refusal = Refusal::None;
        for (const u32 pattern : patterns) {
            __builtin_memcpy(slot, &pattern, sizeof pattern);
            bus_.vram_flush();
            if (bus_.pramin_rd32(chosen_.layout.cursor_offset) != pattern) {
                refusal = Refusal::Bar1NotIdentity;
                break;
            }
            const u32 reverse = ~pattern;
            bus_.pramin_wr32(chosen_.layout.cursor_offset, reverse);
            if (bus_.vram_cpu(chosen_.layout.cursor_offset) == nullptr) {
                refusal = Refusal::Bar1NotIdentity;
                break;
            }
            u32 readback = 0;
            __builtin_memcpy(&readback, slot, sizeof readback);
            if (readback != reverse) {
                refusal = Refusal::Bar1NotIdentity;
                break;
            }
        }
        const u32 zero = 0;
        __builtin_memcpy(slot, &zero, sizeof zero);
        bus_.vram_flush();
        return refusal;
    }

    Refusal copy_capabilities() {
        const struct {
            u32 destination;
            u32 source;
        } pairs[] = {
            {kG80DisplayCapsCopy, kG80DisplayCapsSource},
        };
        for (const auto& pair : pairs) {
            const u32 value = bus_.rd32(pair.source);
            if (bus_.rd32(pair.destination) != value) {
                bus_.wr32(pair.destination, value);
            }
        }
        for (u32 head = 0; head < 2; ++head) {
            for (u32 index = 0; index < 4; ++index) {
                const u32 source = bus_.rd32(kG80HeadCapsSource + head * kG80HeadStride + index * 4);
                const u32 destination = head_caps_register(head, index);
                if (bus_.rd32(destination) != source) {
                    bus_.wr32(destination, source);
                }
            }
        }
        for (u32 dac = 0; dac < 3; ++dac) {
            const u32 source = bus_.rd32(kG80DacCapsSource + dac * kG80DacStride);
            if (bus_.rd32(dac_caps_register(dac)) != source) {
                bus_.wr32(dac_caps_register(dac), source);
            }
        }
        for (u32 sor = 0; sor < 2; ++sor) {
            const u32 source = bus_.rd32(kG80SorCapsSource + sor * kG80SorStride);
            if (bus_.rd32(sor_caps_register(sor)) != source) {
                bus_.wr32(sor_caps_register(sor), source);
            }
        }
        return Refusal::None;
    }

    void write_pio_memory() {
        const u32* firmware = snapshot_.pio_memory;
        if (firmware[0] != 0 || firmware[2] != 0x00150000 || firmware[3] != 0) {
            DisplayLogLine line;
            line.text("g80: warning: pio memory was ").hex(firmware[0]).text("/");
            line.hex(firmware[1]).text("/").hex(firmware[2]).text("/").hex(firmware[3]);
            line.text(", not 0/limit/150000/0").send(log_);
        }
        u64 limit = bus_.vram_bytes() - kG80VramTail;
        if (bus_.bar1_bytes() < limit) {
            limit = bus_.bar1_bytes();
        }
        pio_written_ = true;
        bus_.wr32(kG80PioMemory, 0);
        bus_.wr32(kG80PioMemory + 4, static_cast<u32>(limit - 1));
        bus_.wr32(kG80PioMemory + 8, 0x00150000);
        bus_.wr32(kG80PioMemory + 12, 0);
    }

    bool frozen(u32 method) const {
        return g80_has_frozen_method(method) ||
               (g80_is_head_method(method) && g80_method_head(method) != chosen_.head);
    }

    // The firmware may have left a method pending. Documented methods are
    // written back with their effective value; any other difference aborts
    // before an update, so nothing is committed.
    Refusal check_assembly() {
        bool differs = false;
        for (u32 i = 0; i < snapshot_.method_count && !differs; ++i) {
            const MethodState& state = snapshot_.methods[i];
            if (frozen(state.method) && bus_.rd32(state.reg) != state.armed) {
                differs = true;
            }
        }
        if (!differs) {
            return Refusal::None;
        }
        for (u32 i = 0; i < snapshot_.method_count; ++i) {
            const MethodState& state = snapshot_.methods[i];
            if (frozen(state.method) && !g80_has_replayable_method(state.method) &&
                bus_.rd32(state.reg) != state.armed) {
                return Refusal::AssemblyMismatch;
            }
        }
        for (u32 i = 0; i < snapshot_.method_count; ++i) {
            const MethodState& state = snapshot_.methods[i];
            if (!frozen(state.method) || bus_.rd32(state.reg) == state.armed) {
                continue;
            }
            const Refusal refusal = send_method(state.method, state.armed);
            if (refusal != Refusal::None) {
                return refusal;
            }
        }
        for (u32 i = 0; i < snapshot_.method_count; ++i) {
            const MethodState& state = snapshot_.methods[i];
            if (frozen(state.method) && bus_.rd32(state.reg) != state.armed) {
                return Refusal::AssemblyMismatch;
            }
        }
        return Refusal::None;
    }

    Refusal send_method(u32 method, u32 value) {
        last_method_ = method;
        return core_.method(method, value);
    }

    Refusal send_batch(const ScanoutBatch& batch) {
        for (u32 i = 0; i < batch.count; ++i) {
            const Refusal refusal = send_method(batch.entries[i].method, batch.entries[i].value);
            if (refusal != Refusal::None) {
                return refusal;
            }
        }
        last_method_ = 0;
        return Refusal::None;
    }

    Refusal check_batch(const ScanoutBatch& batch) {
        for (u32 i = 0; i < batch.count; ++i) {
            if (bus_.rd32(g80_method_register(batch.entries[i].method)) !=
                batch.entries[i].value) {
                return Refusal::AssemblyMismatch;
            }
        }
        for (u32 i = 0; i < snapshot_.method_count; ++i) {
            const MethodState& state = snapshot_.methods[i];
            if (frozen(state.method) && bus_.rd32(state.reg) != state.armed) {
                return Refusal::AssemblyMismatch;
            }
        }
        return Refusal::None;
    }

    // The effective copy may latch at the next vertical blank, so a
    // scan-out value gets up to a hundred milliseconds. A frozen value or
    // the output power may not move at all.
    Refusal verify(const ScanoutBatch& batch) {
        for (u32 i = 0; i < snapshot_.method_count; ++i) {
            const MethodState& state = snapshot_.methods[i];
            if (frozen(state.method) && bus_.rd32(state.reg + 4) != state.armed) {
                return Refusal::VerifyFailed;
            }
        }
        if ((bus_.rd32(kG80SorPower + chosen_.sor * kG80SorStride) & 1) == 0) {
            return Refusal::VerifyFailed;
        }
        const u64 start = bus_.now_us();
        u32 polls = 0;
        while (true) {
            bool matches = true;
            for (u32 i = 0; i < batch.count && matches; ++i) {
                if (bus_.rd32(g80_method_register(batch.entries[i].method) + 4) !=
                    batch.entries[i].value) {
                    matches = false;
                }
            }
            if (matches) {
                break;
            }
            if (bus_.now_us() - start >= 100'000 || polls >= kG80MaxPolls) {
                return Refusal::VerifyFailed;
            }
            ++polls;
            bus_.delay_us(kG80PollUs);
        }
        if (core_.supervisor().modeset) {
            modeset_seen_ = true;
            log_note("head modeset on update");
        }
        return Refusal::None;
    }

    void move_cursor() {
        if (!cursor_available_ || state_ != DisplayState::Native) {
            return;
        }
        cursor_.move(cursor_x_, cursor_y_, mode_width_, mode_height_);
    }

    void apply_queued_cursor() {
        if (!queued_cursor_) {
            return;
        }
        queued_cursor_ = false;
        move_cursor();
    }

    static void zero_bytes(u8* base, u64 bytes) {
        for (u64 i = 0; i < bytes; ++i) {
            base[i] = 0;
        }
    }

    G80Bus& bus_;
    G80Log log_{};
    DisplayBoot boot_{};
    VbiosInfo vbios_{};
    DisplaySnapshot snapshot_{};
    TakeoverPlan chosen_{};
    EvoCore core_;
    EvoCursor cursor_;
    DisplayState state_ = DisplayState::Absent;
    Refusal last_refusal_ = Refusal::None;
    bool cursor_available_ = false;
    bool cursor_visible_ = false;
    bool busy_ = false;
    bool queued_cursor_ = false;
    bool modeset_seen_ = false;
    bool pio_written_ = false;
    u32 native_width_ = 0;
    u32 native_height_ = 0;
    u32 mode_width_ = 0;
    u32 mode_height_ = 0;
    i32 cursor_x_ = 0;
    i32 cursor_y_ = 0;
    u32 last_method_ = 0;
    u8 vbios_image_[kG80VbiosMaxBytes] = {};
};

}
