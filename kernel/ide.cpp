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

#include "ide.hpp"

#include "../common/ata_dma.hpp"
#include "../common/ata_pio.hpp"
#include "../common/port_io.hpp"
#include "../common/printable.hpp"
#include "../common/serial.hpp"
#include "../common/spin_lock.hpp"
#include "clock.hpp"
#include "io_wait.hpp"
#include "nap.hpp"
#include "pci.hpp"
#include "percpu.hpp"
#include "virtio_pci.hpp"

namespace hombre {

namespace {

constexpr u8 kPciClassOffset = 0x08;
constexpr u8 kPciBar0Offset = 0x10;
constexpr u32 kPciCommandIoSpace = 1u << 0;
constexpr u32 kIdeBars = 5;

constexpr u32 kMaxIdeControllers = 4;
constexpr u32 kMaxIdeChannels = kMaxIdeControllers * 2;
constexpr u32 kMaxIdeDisks = 8;
// Longer than any one command keeps its channel: the selection, data and
// completion waits and a reset.
constexpr u64 kChannelWaitUs = 120'000'000;

// A channel's registers through I/O ports.
class IdeIoBus {
public:
    constexpr IdeIoBus() = default;
    constexpr IdeIoBus(u16 command, u16 control, u16 bus_master)
        : command_(command), control_(control), bus_master_(bus_master) {}

    u8 read(u8 reg) { return inb(port(reg)); }
    void write(u8 reg, u8 value) { outb(port(reg), value); }
    u8 alt_status() { return inb(control_); }
    void control(u8 value) { outb(control_, value); }
    void read_data(void* to, u32 words) { insw(command_, to, words); }
    void write_data(const void* from, u32 words) { outsw(command_, from, words); }

    // Only on a channel that has_dma.
    bool has_dma() const { return bus_master_ != 0; }
    u8 dma_read(u8 reg) { return inb(static_cast<u16>(bus_master_ + reg)); }
    void dma_write(u8 reg, u8 value) { outb(static_cast<u16>(bus_master_ + reg), value); }
    void dma_table(u32 phys) { outl(static_cast<u16>(bus_master_ + kDmaRegTable), phys); }

    template <typename Done>
    bool wait(Done done, u32 ms) {
        return io_wait(done, u64{ms} * 1000);
    }

    void hold_us(u32 us) {
        if (clock_us() == 0) {
            // Without a calibrated clock, port reads stand in for the time:
            // each takes well over 250 ns.
            for (u64 i = 0; i < u64{us} * 4; ++i) {
                (void)alt_status();
            }
        } else if (us >= 1000) {
            sleep_us(us);
        } else {
            delay_us(us);
        }
    }

private:
    u16 port(u8 reg) const { return static_cast<u16>(command_ + reg); }

    u16 command_ = 0;
    u16 control_ = 0;
    u16 bus_master_ = 0;
};

struct IdeChannel {
    IdeIoBus bus{};
    // One command at a time: the channel's two devices share its registers.
    SpinLock busy{};
    // Set after a command timed out: the device may still hold the channel,
    // so it takes no further commands.
    bool failed = false;
};

// The sectors read with one command.
constexpr u32 kRunSectors = 128;
constexpr u32 kRunBytes = kRunSectors * kAtaSectorBytes;
constexpr u64 kPageBytes = 4096;
constexpr u64 kFourGiB = 1ull << 32;
static_assert(kRunBytes <= kDmaMostBytes);

struct IdeDisk {
    IdeChannel* channel = nullptr;
    AtaTarget target{};
    u64 sectors = 0;       // 512-byte sectors
    u32 sector_bytes = 0;  // the logical sector size
    u8 flush_command = 0;
    // A logical sector larger than 512 bytes is read and written whole here.
    u8 bounce[kAtaMaxSectorBytes]{};
    // What the last run read holds, whole logical sectors: kRunBytes, or
    // null without the memory for it.
    u8* run = nullptr;
    u32 run_phys = 0;
    // The descriptor of a DMA transfer, 0 where runs are read by programmed
    // I/O.
    DmaDescriptor* descriptor = nullptr;
    u32 descriptor_phys = 0;
};

// Every controller taken over, for ide_quiesce.
struct IdeController {
    PciAddress address{};
    u16 bus_master[2]{};
    u16 control[2]{};
};

constinit IdeController controllers[kMaxIdeControllers]{};
constinit u32 controller_count = 0;
constinit IdeChannel channels[kMaxIdeChannels]{};
constinit u32 channel_count = 0;
constinit IdeDisk disks[kMaxIdeDisks]{};
constinit u32 disk_count = 0;
// The command ports of the channels taken, so a compatibility channel two
// controllers both claim is probed once.
constinit u16 taken_ports[kMaxIdeChannels]{};
constinit u32 taken_count = 0;

const char* const kChannelNames[2] = {"primary", "secondary"};
const char* const kDeviceNames[2] = {"master", "slave"};

void write_prefix(PciAddress a) {
    serial::write("ide: ");
    serial::write_hex(a.bus);
    serial::write_char(':');
    serial::write_hex(a.device);
    serial::write_char('.');
    serial::write_hex(a.function);
}

void log_controller(PciAddress a, const char* text) {
    write_prefix(a);
    serial::write(": ");
    serial::write(text);
    serial::write_char('\n');
}

void log_channel(PciAddress a, u32 channel, const char* text) {
    write_prefix(a);
    serial::write_char(' ');
    serial::write(kChannelNames[channel]);
    serial::write(": ");
    serial::write(text);
    serial::write_char('\n');
}

void log_ports(PciAddress a, u32 channel, const IdeChannelPorts& p) {
    write_prefix(a);
    serial::write_char(' ');
    serial::write(kChannelNames[channel]);
    serial::write(": ports 0x");
    serial::write_hex(p.command);
    serial::write(" and 0x");
    serial::write_hex(p.control);
    serial::write(p.native ? ", native\n" : ", compatibility\n");
}

void write_device_prefix(PciAddress a, u32 channel, u8 device) {
    write_prefix(a);
    serial::write_char(' ');
    serial::write(kChannelNames[channel]);
    serial::write_char(' ');
    serial::write(kDeviceNames[device]);
    serial::write(": ");
}

void log_device(PciAddress a, u32 channel, u8 device, const char* text) {
    write_device_prefix(a, channel, device);
    serial::write(text);
    serial::write_char('\n');
}

void log_disk(PciAddress a, u32 channel, u8 device, const AtaIdentify& info, bool dma) {
    char model[sizeof(info.model)];
    sanitize_text(model, sizeof(model), info.model, sizeof(info.model) - 1);
    write_device_prefix(a, channel, device);
    serial::write(model);
    serial::write(", ");
    serial::write_dec(info.sectors);
    serial::write(" sectors, ");
    serial::write_dec(info.sector_bytes);
    serial::write("-byte sectors");
    if (!info.lba48) {
        serial::write(", LBA28");
    }
    if (info.flush_command == 0) {
        serial::write(", no flush");
    }
    if (!dma) {
        serial::write(", no DMA");
    }
    serial::write_char('\n');
}

const char* identify_error_text(AtaIdentifyError e) {
    switch (e) {
    case AtaIdentifyError::NotAta: return "not an ATA disk, skipped";
    case AtaIdentifyError::Checksum: return "IDENTIFY data damaged, skipped";
    case AtaIdentifyError::NoLba: return "no LBA addressing, skipped";
    case AtaIdentifyError::NoSectors: return "no sectors, skipped";
    case AtaIdentifyError::SectorSize: return "logical sector size not supported, skipped";
    case AtaIdentifyError::Ok: return "";
    }
    return "";
}

// Holds a channel for one command, or for the read and the write of one
// logical sector, waiting for it as a command on the other device of the
// channel may take a while.
class ChannelUse {
public:
    explicit ChannelUse(IdeChannel& channel) : channel_(channel) {
        const u32 cpu = this_cpu().cpu_id;
        held_ = io_wait([&] { return channel_.busy.try_lock(cpu); }, kChannelWaitUs);
    }
    ~ChannelUse() {
        if (held_) {
            channel_.busy.unlock();
        }
    }
    ChannelUse(const ChannelUse&) = delete;
    ChannelUse& operator=(const ChannelUse&) = delete;

    bool usable() const { return held_ && !channel_.failed; }

private:
    IdeChannel& channel_;
    bool held_ = false;
};

// A command that timed out leaves the channel unused from then on.
bool finished(IdeChannel& channel, AtaResult result) {
    if (result == AtaResult::Timeout) {
        channel.failed = true;
        serial::write("ide: command timed out, channel no longer used\n");
    }
    return result == AtaResult::Ok;
}

bool read_logical(IdeDisk& disk, u64 lba, void* to) {
    return finished(*disk.channel, ata_read_sector(disk.channel->bus, disk.target, lba, to));
}

bool write_logical(IdeDisk& disk, u64 lba, const void* from) {
    return finished(*disk.channel, ata_write_sector(disk.channel->bus, disk.target, lba, from));
}

bool read_sector(void* ctx, u64 sector, u8* out) {
    IdeDisk& disk = *static_cast<IdeDisk*>(ctx);
    if (sector >= disk.sectors) {
        return false;
    }
    const ChannelUse use(*disk.channel);
    if (!use.usable()) {
        return false;
    }
    if (disk.sector_bytes == kAtaSectorBytes) {
        return read_logical(disk, sector, out);
    }
    const AtaSectorPlace place = ata_sector_place(sector, disk.sector_bytes);
    if (!read_logical(disk, place.logical, disk.bounce)) {
        return false;
    }
    __builtin_memcpy(out, disk.bounce + place.offset, kAtaSectorBytes);
    return true;
}

// Reads whole logical sectors to disk.run, by DMA where that works.
bool read_logical_run(IdeDisk& disk, u64 lba, u32 sectors) {
    IdeChannel& channel = *disk.channel;
    const u8 count = static_cast<u8>(sectors);
    if (disk.descriptor_phys != 0) {
        *disk.descriptor = dma_descriptor(disk.run_phys, sectors * disk.sector_bytes);
        asm volatile("mfence" : : : "memory");
        const AtaDmaResult result =
            ata_read_dma(channel.bus, disk.target, lba, count, disk.descriptor_phys);
        asm volatile("mfence" : : : "memory");
        switch (result) {
        case AtaDmaResult::Ok: return true;
        case AtaDmaResult::DiskError: return false;
        case AtaDmaResult::Timeout: return finished(channel, AtaResult::Timeout);
        case AtaDmaResult::Broken: break;
        }
        disk.descriptor_phys = 0;
        serial::write("ide: DMA failed, programmed I/O from now on\n");
    }
    return finished(channel, ata_read_sectors(channel.bus, disk.target, lba, count, disk.run));
}

const u8* read_run(void* ctx, u64 sector, u32 count) {
    IdeDisk& disk = *static_cast<IdeDisk*>(ctx);
    if (count == 0 || count > kRunSectors || sector >= disk.sectors ||
        count > disk.sectors - sector) {
        return nullptr;
    }
    const AtaSectorPlace place = ata_sector_place(sector, disk.sector_bytes);
    const u32 logical =
        (place.offset + count * kAtaSectorBytes + disk.sector_bytes - 1) / disk.sector_bytes;
    if (logical * disk.sector_bytes > kRunBytes) {
        return nullptr;
    }
    const ChannelUse use(*disk.channel);
    if (!use.usable() || !read_logical_run(disk, place.logical, logical)) {
        return nullptr;
    }
    return disk.run + place.offset;
}

bool write_sector(void* ctx, u64 sector, const u8* data) {
    IdeDisk& disk = *static_cast<IdeDisk*>(ctx);
    if (sector >= disk.sectors) {
        return false;
    }
    const ChannelUse use(*disk.channel);
    if (!use.usable()) {
        return false;
    }
    if (disk.sector_bytes == kAtaSectorBytes) {
        return write_logical(disk, sector, data);
    }
    const AtaSectorPlace place = ata_sector_place(sector, disk.sector_bytes);
    if (!read_logical(disk, place.logical, disk.bounce)) {
        return false;
    }
    __builtin_memcpy(disk.bounce + place.offset, data, kAtaSectorBytes);
    return write_logical(disk, place.logical, disk.bounce);
}

bool flush_disk(void* ctx) {
    IdeDisk& disk = *static_cast<IdeDisk*>(ctx);
    if (disk.flush_command == 0) {
        return true;
    }
    const ChannelUse use(*disk.channel);
    return use.usable() &&
           finished(*disk.channel,
                    ata_flush(disk.channel->bus, disk.target.device, disk.flush_command));
}

bool take_ports(u16 command) {
    for (u32 i = 0; i < taken_count; ++i) {
        if (taken_ports[i] == command) {
            return false;
        }
    }
    taken_ports[taken_count++] = command;
    return true;
}

// Stops a bus master engine the firmware may have left running and clears
// its interrupt and error bits.
void stop_bus_master(u16 base) {
    if (base == 0) {
        return;
    }
    const u16 command = static_cast<u16>(base + kDmaRegCommand);
    const u16 status = static_cast<u16>(base + kDmaRegStatus);
    outb(command, static_cast<u8>(inb(command) & ~kDmaStart));
    outb(status, static_cast<u8>(inb(status) | kDmaError | kDmaInterrupt));
}

// Takes the memory runs are read to. A disk without it is read a sector at
// a time.
void set_up_runs(PhysAllocator& pages, PciAddress address, const AtaIdentify& info,
                 IdeDisk& disk) {
    // Aligned to its own size, so no 64 KiB boundary is crossed.
    constexpr u64 kRunPages = kRunBytes / kPageBytes;
    const u64 run = pages.alloc_pages_aligned(kRunPages, kRunPages);
    if (run == 0 || pages.to_ptr(run) == nullptr) {
        return;
    }
    disk.run = pages.to_ptr(run);
    IdeIoBus& bus = disk.channel->bus;
    if (!info.dma || !bus.has_dma() || (bus.dma_read(kDmaRegStatus) & kDmaSimplex) != 0 ||
        run + kRunBytes > kFourGiB) {
        return;
    }
    const u64 table = pages.alloc_pages(1);
    if (table == 0) {
        return;
    }
    if (table + kPageBytes > kFourGiB || pages.to_ptr(table) == nullptr) {
        pages.free_pages(table, 1);
        return;
    }
    disk.run_phys = static_cast<u32>(run);
    disk.descriptor = reinterpret_cast<DmaDescriptor*>(pages.to_ptr(table));
    disk.descriptor_phys = static_cast<u32>(table);
    pci_set_command(address, kPciCommandBusMaster, 0);
}

struct OpenState {
    PhysAllocator* pages;
    Disk* out;
    u32 max;
    u32 opened;
};

IdeChannel* new_channel(const IdeIoBus& bus) {
    if (channel_count >= kMaxIdeChannels) {
        return nullptr;
    }
    IdeChannel& channel = channels[channel_count++];
    channel.bus = bus;
    return &channel;
}

void open_channel(PciAddress address, u32 index, const IdeChannelPorts& ports, u16 bus_master,
                  OpenState& state) {
    IdeIoBus bus(ports.command, ports.control, bus_master);
    const AtaProbe probe = ata_probe_channel(bus);
    if (probe.reset) {
        log_channel(address, index, "a device held data, channel reset");
    }
    IdeChannel* channel = nullptr;
    for (u8 device = 0; device < 2; ++device) {
        if (state.opened >= state.max || disk_count >= kMaxIdeDisks) {
            return;
        }
        switch (probe.device[device]) {
        case AtaPresence::Absent: continue;
        case AtaPresence::Busy: log_device(address, index, device, "stays busy, skipped"); continue;
        case AtaPresence::Stuck:
            log_device(address, index, device, "holds data after a reset, skipped");
            continue;
        case AtaPresence::Present: break;
        }
        u16 words[kAtaIdentifyWords]{};
        switch (ata_identify(bus, device, words)) {
        case AtaFound::Absent: continue;
        case AtaFound::Atapi: log_device(address, index, device, "ATAPI, skipped"); continue;
        case AtaFound::Failed: log_device(address, index, device, "IDENTIFY failed, skipped"); continue;
        case AtaFound::Timeout:
            log_device(address, index, device, "IDENTIFY timed out, channel not used");
            return;
        case AtaFound::Ata: break;
        }
        AtaIdentify info{};
        const AtaIdentifyError error = ata_parse_identify(words, info);
        if (error != AtaIdentifyError::Ok) {
            log_device(address, index, device, identify_error_text(error));
            continue;
        }
        if (channel == nullptr && (channel = new_channel(bus)) == nullptr) {
            log_channel(address, index, "too many channels, skipped");
            return;
        }
        IdeDisk& disk = disks[disk_count++];
        disk.channel = channel;
        disk.target = AtaTarget{device, info.lba48, info.sector_bytes / 2};
        disk.sector_bytes = info.sector_bytes;
        disk.sectors = ata_disk_sectors(info.sectors, info.sector_bytes);
        disk.flush_command = info.flush_command;
        set_up_runs(*state.pages, address, info, disk);
        log_disk(address, index, device, info, disk.descriptor_phys != 0);
        state.out[state.opened++] =
            Disk{SectorDevice{&disk, read_sector, write_sector, flush_disk,
                              disk.run != nullptr ? read_run : nullptr, kRunSectors},
                 disk.sectors, disk.sector_bytes, false, "ide"};
    }
}

bool open_controller_at(void* ctx, PciAddress address, u16, u16) {
    const u32 class_register = pci_read32(address, kPciClassOffset);
    if (!ide_class(class_register)) {
        return false;
    }
    OpenState& state = *static_cast<OpenState*>(ctx);
    // A channel the firmware left undecoded is not this driver's to turn on:
    // a compatibility one may share its ports with another controller.
    if ((pci_read32(address, kPciCommandOffset) & kPciCommandIoSpace) == 0) {
        log_controller(address, "I/O decoding off, skipped");
        return false;
    }
    if (controller_count >= kMaxIdeControllers) {
        log_controller(address, "too many controllers, skipped");
        return false;
    }
    const u8 prog_if = static_cast<u8>(class_register >> 8);
    u32 bars[kIdeBars]{};
    for (u32 i = 0; i < kIdeBars; ++i) {
        bars[i] = pci_read32(address, static_cast<u8>(kPciBar0Offset + i * 4));
    }
    // Whatever the firmware left running stops here. Bus mastering comes
    // back on for a disk that is read by DMA; the interrupt stays off.
    pci_set_command(address, kPciCommandInterruptDisable, kPciCommandBusMaster);
    IdeController& controller = controllers[controller_count++];
    controller = IdeController{address, {}, {}};
    for (u32 c = 0; c < 2; ++c) {
        controller.bus_master[c] = ide_bus_master_ports(prog_if, bars[4], c);
        stop_bus_master(controller.bus_master[c]);
    }
    for (u32 c = 0; c < 2 && state.opened < state.max; ++c) {
        const IdeChannelPorts ports = ide_channel_ports(prog_if, c, bars);
        if (!ports.usable) {
            log_channel(address, c, "no I/O address, skipped");
            continue;
        }
        if (!take_ports(ports.command)) {
            log_channel(address, c, "ports taken by another controller, skipped");
            continue;
        }
        controller.control[c] = ports.control;
        log_ports(address, c, ports);
        open_channel(address, c, ports, controller.bus_master[c], state);
    }
    return state.opened >= state.max;
}

}

u32 ide_open_disks(PhysAllocator& pages, Disk* out, u32 max) {
    if (out == nullptr || max == 0) {
        return 0;
    }
    OpenState state{&pages, out, max, 0};
    pci_scan(&open_controller_at, &state);
    return state.opened;
}

bool ide_quiesce() {
    for (u32 i = 0; i < controller_count && i < kMaxIdeControllers; ++i) {
        const IdeController& controller = controllers[i];
        pci_set_command(controller.address, 0, kPciCommandBusMaster);
        for (u32 c = 0; c < 2; ++c) {
            stop_bus_master(controller.bus_master[c]);
            if (controller.control[c] != 0) {
                outb(controller.control[c], kAtaControlNien);
            }
        }
    }
    return true;
}

}
