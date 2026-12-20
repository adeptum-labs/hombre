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

#include "warm_boot.hpp"

#include "../common/ap_trampoline.hpp"
#include "../common/machine_choice.hpp"
#include "../common/serial.hpp"
#include "../common/warm_boot.hpp"
#include "ahci.hpp"
#include "apic.hpp"
#include "bochs_vga.hpp"
#include "boot_disk.hpp"
#include "boot_store.hpp"
#include "clock.hpp"
#include "fault_test.hpp"
#include "gfx_select.hpp"
#include "hda.hpp"
#include "ide.hpp"
#include "m68k_run.hpp"
#include "net.hpp"
#include "nvme.hpp"
#include "panic.hpp"
#include "percpu.hpp"
#include "smp.hpp"
#include "usb_keyboard.hpp"

// The copy code. It runs from the AP trampoline pages, reached through the
// direct map, with interrupts off and RDI pointing at its StubParams (also
// in the direct map); it touches nothing but those, the root table, the
// kept KERNEL.ELF and the kernel's own pages, and uses no stack before it
// has switched to the next kernel's. In order: the next stack; the loader's
// root loaded and its entries copied back from the saved copy; CR3 loaded
// again and CR4.PGE toggled, so no translation of the old kernel's windows
// survives, global or not; each segment copied and its tail zeroed; and the
// entry entered as the loader enters it, with a zero return address pushed
// and RBP clear. The code is position independent and is copied as bytes.
asm(R"(
    .section .text
    .balign 16
    .globl warm_stub_code
    .globl warm_stub_code_end
warm_stub_code:
    cli
    cld
    movq %rdi, %rbx
    movq 24(%rbx), %rsp
    movq 0(%rbx), %rax
    movq %rax, %cr3
    movq 16(%rbx), %rsi
    movq 8(%rbx), %rdi
    movl $512, %ecx
    rep movsq
    movq %cr4, %rax
    movq %rax, %rdx
    btrq $7, %rdx
    movq %rdx, %cr4
    movq %rax, %cr4
    movq 0(%rbx), %rax
    movq %rax, %cr3
    movq 48(%rbx), %r12
    leaq 64(%rbx), %r13
1:
    testq %r12, %r12
    jz 2f
    movq 0(%r13), %rdi
    movq 8(%r13), %rsi
    movq 16(%r13), %rcx
    rep movsb
    movq 24(%r13), %rcx
    xorl %eax, %eax
    rep stosb
    addq $32, %r13
    decq %r12
    jmp 1b
2:
    movq 32(%rbx), %rdi
    movq 40(%rbx), %rax
    xorl %ebp, %ebp
    pushq $0
    jmp *%rax
warm_stub_code_end:
)");

extern "C" const unsigned char warm_stub_code[];
extern "C" const unsigned char warm_stub_code_end[];

namespace hombre {

namespace {

using namespace warm_boot;

// What kmain was entered with, copied before anything changed: the BootInfo
// and the root table, the lower half still in it. On a kernel that a restart
// started they are the restart's BootInfo and the loader's root put back.
constinit BootInfo entry_info{};
constinit WarmTargets entry_targets{};
constinit bool entry_has_targets = false;
alignas(4096) constinit u64 loader_root[512]{};
constinit u64 loader_root_phys = 0;

// What every restart needs: the copy code's pages and the block, set aside
// at boot.
struct Machine {
    const char* refusal = "not set up";
    BlockLayout layout{};
    u64 block_phys = 0;
};

// A kernel file planned for a restart: the one the loader kept, or one the
// dev link received.
struct Prepared {
    bool ready = false;
    const char* refusal = "not set up";
    CopyPlan plan{};
    u64 file_phys = 0;
    u64 file_bytes = 0;
};

constinit Machine machine{};
constinit Prepared prepared{};
constinit Prepared prepared_into{};

// A restart under way: when it began, never 0, the CPU that runs it, and
// how to reset the machine should a step of it fault or hang, as no way
// back is left.
constinit u64 restart_since_us = 0;
constinit u32 restart_cpu = 0;
using ResetFunction = void (*)();
constinit ResetFunction restart_reset = nullptr;
// A restart that runs this long hangs: by the clock, or where none runs by
// the times the cycle counter wrapped (each 2^31 cycles).
constexpr u64 kRestartLimitUs = 10000000;
constexpr u32 kRestartWraps = 16;
constinit u32 restart_wraps = 0;

u64 direct_map() {
    return entry_info.direct_map_base;
}

u64* table_ptr(void*, u64 phys) {
    return reinterpret_cast<u64*>(direct_map() + phys);
}

bool loader_page(void*, u64 phys) {
    return range_is_loader(entry_info.regions, entry_info.region_count, phys, kPageBytes);
}

void write_line(const char* a, const char* b = nullptr) {
    serial::write(a);
    if (b != nullptr) {
        serial::write(b);
    }
    serial::write("\n");
}

const char* check_machine(const BootInfo& info, PhysAllocator& pages) {
    const u64 trampoline = info.ap_trampoline_phys;
    if (!ap_trampoline_usable(trampoline) ||
        !range_is_loader(info.regions, info.region_count, trampoline, kApTrampolineBytes)) {
        return "no trampoline pages";
    }
    const u64 code_bytes = static_cast<u64>(warm_stub_code_end - warm_stub_code);
    if (code_bytes > kStubParamsOffset) {
        return "the copy code does not fit";
    }
    machine.layout = block_layout(info.region_count);
    machine.block_phys = pages.alloc_pages(machine.layout.pages);
    if (machine.block_phys == 0) {
        return "no memory for the restart block";
    }
    return nullptr;
}

// Plans the copy of the kernel file at [phys, phys + bytes) into the kernel
// window, after check_machine passed. The window is the loader's, so the
// file, the block, the trampoline pages and every floppy image lie outside
// it; the plan is still checked against each, as the restart checks the
// images again.
const char* plan_file(u64 phys, u64 bytes, Prepared& out) {
    out.file_phys = phys;
    out.file_bytes = bytes;
    const CopyError error = plan_kernel_copy_in_window(
        reinterpret_cast<const u8*>(direct_map() + phys), phys, bytes,
        entry_info.kernel_window_phys, out.plan);
    if (error != CopyError::Ok) {
        return to_string(error);
    }
    const u64 trampoline = entry_info.ap_trampoline_phys;
    if (spans_overlap(Span{trampoline, trampoline + kApTrampolineBytes}, out.plan.kernel)) {
        return "the trampoline pages overlap the kernel";
    }
    const Span block{machine.block_phys, machine.block_phys + machine.layout.pages * kPageBytes};
    if (spans_overlap(block, out.plan.kernel)) {
        return "the restart block overlaps the kernel";
    }
    return nullptr;
}

// The machine first, as a received kernel needs only that.
const char* check_restart(const BootInfo& info, PhysAllocator& pages) {
    machine.refusal = check_machine(info, pages);
    if (machine.refusal != nullptr) {
        return machine.refusal;
    }
    if (info.kernel_elf_phys == 0 || info.kernel_elf_bytes == 0) {
        return "the loader kept no kernel file";
    }
    if (!range_is_loader(info.regions, info.region_count, info.kernel_elf_phys,
                         info.kernel_elf_bytes)) {
        return "the kernel file is not in loader memory";
    }
    return plan_file(info.kernel_elf_phys, info.kernel_elf_bytes, prepared);
}

bool stopped_or_logged(bool stopped, const char* what) {
    if (!stopped) {
        serial::write("warm: ");
        write_line(what, ": a device did not stop");
    }
    return stopped;
}

// After the machine has been stopped there is no way back: a failure resets
// it instead.
[[noreturn]] void give_up(void (*reset)(), const char* why) {
    write_line("warm: restart failed, resetting: ", why);
    reset();
    panic();
}

}

const WarmTargets* warm_boot_targets() {
    return entry_has_targets ? &entry_targets : nullptr;
}

void warm_boot_capture(const BootInfo& info) {
    entry_info = info;
    entry_has_targets = warm_targets_of(info, entry_targets);
    u64 cr3;
    asm volatile("mov %%cr3, %0" : "=r"(cr3));
    loader_root_phys = cr3 & paging_detail::table_addr_mask;
    const u64* root = reinterpret_cast<const u64*>(info.direct_map_base + loader_root_phys);
    for (u32 i = 0; i < 512; ++i) {
        loader_root[i] = root[i];
    }
}

void warm_boot_init(const BootInfo& info, PhysAllocator& pages) {
    if ((info.warm_flags & kWarmFlagRestarted) != 0) {
        serial::write("warm: started by a restart\n");
    }
    prepared.refusal = check_restart(info, pages);
    prepared.ready = prepared.refusal == nullptr;
    if (!prepared.ready) {
        write_line("warm: reboot resets the machine: ", prepared.refusal);
        return;
    }
    serial::write("warm: ready, kernel file ");
    serial::write_dec(info.kernel_elf_bytes);
    serial::write(" bytes\n");
}

// The restart itself, into the kernel file `ready` planned. `keep_file`
// keeps the file's pages in the next map: a file the dev link received
// lies in memory the next kernel would otherwise reuse.
[[noreturn]] static void restart(const Prepared& ready, bool keep_file, void (*reset)()) {
    restart_reset = reset;
    restart_cpu = this_cpu().cpu_id;
    const u64 now = clock_us();
    __atomic_store_n(&restart_since_us, now != 0 ? now : 1, __ATOMIC_RELEASE);
    // 1. The other CPUs: stopped where they are by NMI, then INIT.
    panic_begin();
    serial::write("warm: restart\n");
    smp_reset_aps();

    // 2. This CPU's interrupts. The cycle counter's NMI goes on, so that a
    //    step that hangs resets the machine.
    apic_quiesce();
    (void)apic_cycle_nmi_start();
#if defined(HOMBRE_FAULT_TEST) && HOMBRE_FAULT_TEST == 6
    fault_test_spot(FaultSpot::Restart);
#endif

    // 3. The bus masters and the display. Each is stopped even when one
    //    before it would not stop; a device that may still read or write
    //    memory rules the restart out, as the next kernel reuses it.
    bool stopped = stopped_or_logged(usb_quiesce(), "usb");
    stopped = stopped_or_logged(boot_disk_quiesce(), "virtio-blk") && stopped;
    stopped = stopped_or_logged(ahci_quiesce(), "ahci") && stopped;
    stopped = stopped_or_logged(ide_quiesce(), "ide") && stopped;
    stopped = stopped_or_logged(nvme_quiesce(), "nvme") && stopped;
    stopped = stopped_or_logged(hda_quiesce(), "hda") && stopped;
    stopped = stopped_or_logged(net_quiesce(), "net") && stopped;
    if (!stopped) {
        give_up(reset, "a device did not stop");
    }
    if (!gfx_select::give_back_display()) {
        give_up(reset, "the G84 did not give the firmware's mode back");
    }
    bochs_vga_restore(entry_info.fb);

    // 4. The next kernel's BootInfo, map, files and stack, in the block.
    const BlockLayout& layout = machine.layout;
    const u64 block = machine.block_phys;
    u8* const block_ptr = reinterpret_cast<u8*>(direct_map() + block);
    BootInfo& next = *reinterpret_cast<BootInfo*>(block_ptr + layout.info_offset);
    MemoryRegion* const regions =
        reinterpret_cast<MemoryRegion*>(block_ptr + layout.regions_offset);
    BootFile* const files = reinterpret_cast<BootFile*>(block_ptr + layout.files_offset);

    DriveState drives[kBootInfoDrives];
    boot_disk_warm_drives(drives);
    u32 current_count = 0;
    const BootFile* current = boot_disk_files(current_count);
    const u32 lasting =
        lasting_boot_files(current, current_count, entry_info.regions, entry_info.region_count);
    const NextFiles next_files = plan_next_files(current, lasting, drives, files);

    Span keep[kMaxKept];
    const u32 keep_count =
        kept_spans(Span{block, block + layout.pages * kPageBytes}, ready.file_phys,
                   ready.file_bytes, keep_file, next_files, keep);
    for (u32 i = 0; i < keep_count; ++i) {
        if (spans_overlap(keep[i], ready.plan.kernel)) {
            give_up(reset, "kept memory overlaps the kernel");
        }
    }
    const u32 region_count = build_next_map(entry_info.regions, entry_info.region_count, keep,
                                            keep_count, regions, layout.region_capacity);
    if (region_count == 0) {
        give_up(reset, "the memory map does not fit");
    }
    next = entry_info;
    // This kernel writes the struct, so it carries this kernel's version even
    // when a newer loader started it.
    next.version = boot_info_version;
    next.region_count = region_count;
    next.regions = reinterpret_cast<MemoryRegion*>(direct_map() + block + layout.regions_offset);
    next.file_count = next_files.count;
    next.files_phys = next_files.count != 0 ? block + layout.files_offset : 0;
    next.warm_flags = kWarmFlagRestarted;
    next.kernel_elf_phys = ready.file_phys;
    next.kernel_elf_bytes = ready.file_bytes;
    next.kernel_phys_start = ready.plan.kernel.start;
    next.kernel_phys_end = ready.plan.kernel.end;
    monitor_prefs::Volume volume;
    if (chosen_master_volume(volume)) {
        next.warm_flags |= warm_volume_flags(volume.level, volume.muted);
    }
    monitor_prefs::Hardware hardware;
    if (g_machine_choice.owned(hardware)) {
        next.warm_flags |= warm_hardware_flags(static_cast<u8>(hardware.cpu),
                                               static_cast<u8>(hardware.chipset),
                                               static_cast<u8>(hardware.floppy),
                                               static_cast<u8>(hardware.joystick),
                                               static_cast<u8>(hardware.max68000),
                                               static_cast<u8>(hardware.max68020),
                                               g_machine_choice.unsaved());
    }
    WarmTargets& targets = *reinterpret_cast<WarmTargets*>(block_ptr + layout.info_offset +
                                                            kWarmTargetsOffset);
    if (warm_targets_from(drives, targets)) {
        next.warm_flags |= kWarmFlagDriveTargets;
        for (u32 n = 0; n < kBootInfoDrives; ++n) {
            if (targets.path[n][0] != '\0') {
                serial::write("warm: DF");
                serial::write_dec(n);
                write_line(": saved to ", targets.path[n]);
            }
        }
    }
    for (u32 n = 0; n < kBootInfoDrives; ++n) {
        next.df_file[n] = next_files.df_file[n];
        if (next.df_file[n] == kNoBootFile) {
            continue;
        }
        serial::write("warm: DF");
        serial::write_dec(n);
        serial::write(": keeps ");
        write_line(files[next.df_file[n]].name);
    }

    // 5. The leaves of the loader's tables as the loader wrote them. The
    //    caches are written back first, as the framebuffer's memory type
    //    changes from write-combining back to write-back.
    asm volatile("wbinvd" : : : "memory");
    if (!scrub_loader_tables(loader_root, entry_info.kernel_window_phys, &table_ptr,
                             &loader_page, nullptr)) {
        give_up(reset, "the page tables are not the loader's");
    }

    // 6. The copy code and its parameters in the trampoline pages.
    const u64 trampoline = entry_info.ap_trampoline_phys;
    u8* const stub = reinterpret_cast<u8*>(direct_map() + trampoline);
    const u64 code_bytes = static_cast<u64>(warm_stub_code_end - warm_stub_code);
    __builtin_memcpy(stub, warm_stub_code, code_bytes);
    __builtin_memcpy(stub + kStubRootCopyOffset, loader_root, sizeof loader_root);
    StubParams& params = *reinterpret_cast<StubParams*>(stub + kStubParamsOffset);
    params = StubParams{};
    params.cr3 = loader_root_phys;
    params.pml4 = direct_map() + loader_root_phys;
    params.pml4_copy = direct_map() + trampoline + kStubRootCopyOffset;
    params.stack_top = direct_map() + block + layout.stack_offset + layout.stack_bytes;
    params.boot_info = direct_map() + block + layout.info_offset;
    params.entry = ready.plan.entry;
    params.step_count = ready.plan.step_count;
    for (u32 i = 0; i < ready.plan.step_count; ++i) {
        const CopyStep& step = ready.plan.steps[i];
        params.steps[i] = StubStep{direct_map() + step.dst, direct_map() + step.src,
                                   step.copy_bytes, step.zero_bytes};
    }
    serial::write("warm: entering the kernel again\n");
    // The next kernel would take the counter's NMI for a failure.
    apic_cycle_nmi_stop();
    asm volatile("jmp *%0" : : "r"(stub), "D"(&params) : "memory");
    __builtin_unreachable();
}

bool warm_boot_restarting() {
    return __atomic_load_n(&restart_since_us, __ATOMIC_ACQUIRE) != 0 &&
           this_cpu().cpu_id == restart_cpu;
}

bool warm_boot_restart_trap(const TrapFrame& frame) {
    constexpr u64 kNmiVector = 2;
    constexpr u64 kExceptions = 32;
    if (frame.vector == kNmiVector) {
        if (apic_cycle_nmi_taken()) {
            const u64 now = clock_us();
            const u64 since = __atomic_load_n(&restart_since_us, __ATOMIC_ACQUIRE);
            const bool timed = since > 1 && now > since;
            if (++restart_wraps >= kRestartWraps ||
                (timed && now - since >= kRestartLimitUs)) {
                give_up(restart_reset, "it hung");
            }
        }
        // A watch that came late, or the counter's.
        return true;
    }
    if (frame.vector >= kExceptions) {
        // Interrupts are off and the APIC quiet: one that slipped in has
        // nothing left to do.
        return true;
    }
    serial::write("warm: exception ");
    serial::write_dec(frame.vector);
    serial::write(" at rip 0x");
    serial::write_hex(frame.rip);
    serial::write("\n");
    give_up(restart_reset, "it faulted");
}

bool warm_boot_restart(void (*reset)()) {
    if (!prepared.ready || this_cpu().cpu_id != 0) {
        return false;
    }
    // The file in memory is no longer the one the loader would start, and
    // only a machine reset runs the loader.
    if (boot_store_slot_changed()) {
        serial::write("warm: the kernel on the boot disk changed, resetting\n");
        return false;
    }
    // A kernel file an earlier restart kept lies in memory the next map
    // would give back.
    restart(prepared,
            in_kept_region(entry_info.regions, entry_info.region_count, prepared.file_phys,
                           prepared.file_bytes),
            reset);
}

const char* warm_boot_check_into(u64 elf_phys, u64 elf_bytes) {
    __atomic_store_n(&prepared_into.ready, false, __ATOMIC_RELEASE);
    if (machine.refusal != nullptr) {
        return machine.refusal;
    }
    if (elf_phys == 0 || elf_bytes == 0 || (elf_phys & (kPageBytes - 1)) != 0) {
        return "no kernel file";
    }
    prepared_into.refusal = plan_file(elf_phys, elf_bytes, prepared_into);
    if (prepared_into.refusal != nullptr) {
        return prepared_into.refusal;
    }
    __atomic_store_n(&prepared_into.ready, true, __ATOMIC_RELEASE);
    return nullptr;
}

bool warm_boot_restart_into(void (*reset)()) {
    if (!__atomic_load_n(&prepared_into.ready, __ATOMIC_ACQUIRE) || this_cpu().cpu_id != 0) {
        return false;
    }
    restart(prepared_into, true, reset);
}

}
