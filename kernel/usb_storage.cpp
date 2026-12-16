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

#include "usb_storage.hpp"

#include "../common/scsi_cdb.hpp"
#include "../common/serial.hpp"
#include "../common/spin_lock.hpp"
#include "../common/usb_bot.hpp"
#include "../common/usb_msd_sector.hpp"
#include "io_wait.hpp"
#include "nap.hpp"
#include "percpu.hpp"
#include "usb_keyboard.hpp"

namespace hombre {

namespace {

constexpr u32 kMaxUsbDisks = 8;
constexpr u64 kPageBytes = 4096;

// The data buffer of a disk: 64 KiB on a 64 KiB boundary, so a transfer of
// up to its size is one TRB on xHCI and needs no cutting at all.
constexpr u32 kDataPages = 16;
constexpr u32 kDataBytes = kDataPages * kPageBytes;
// Command and status blocks, sense data and other small transfers go
// through a page of their own.
constexpr u32 kSmallBytes = kPageBytes;

// A medium that is still spinning up or being read in by a card reader:
// 50 tries 100 ms apart.
constexpr u32 kBecomingReadyRetries = 50;
constexpr u64 kBecomingReadyDelayUs = 100000;
// Unit attentions a fresh device reports, power-on reset and medium change,
// before it answers commands.
constexpr u32 kAttentionRetries = 4;

// A stick plugged in after boot is opened from the emulation's run loop,
// which waits for every command: a bulk transfer gets a second, and the
// first one that times out gives the stick up.
constexpr u64 kOpenBulkTimeoutUs = 1000000;
// How long a stick pulled out waits for a command on another processor to
// end before it is marked gone without the lock.
constexpr u64 kDetachWaitUs = 100000;

constexpr u32 kInquiryBytes = 36;
constexpr u32 kCapacity16Bytes = 32;
constexpr u8 kDirectAccessDevice = 0;

// The Bulk-Only transport over a pipe. Buffers inside the disk's data
// buffer go to the controller as they are; any other buffer is copied
// through the small page, or through the data buffer when it is larger.
class PipeTransport {
public:
    const UsbPipe* pipe = nullptr;
    u8* data = nullptr;
    u64 data_phys = 0;
    u8* small = nullptr;
    u64 small_phys = 0;
    // Set while a stick plugged in after boot is opened: the first bulk
    // transfer that times out ends every later transfer and the reset
    // recovery at once, so the command fails without retries.
    bool give_up_on_timeout = false;
    bool timed_out = false;
    // A transfer could not be cancelled: the controller may still write the
    // disk's buffers, so nothing more goes through them and they are never
    // handed to another device.
    bool stuck = false;

    u8 bulk_in_endpoint() const { return pipe->bulk_in; }
    u8 bulk_out_endpoint() const { return pipe->bulk_out; }

    bool bulk_out(const u8* bytes, u32 length) {
        u64 phys = 0;
        if (!place(bytes, length, phys, true)) {
            return false;
        }
        u32 sent = 0;
        return transfer(false, phys, length, sent) == UsbXfer::Ok && sent == length;
    }

    TransportResult bulk_in(u8* out, u32 length, u32& got) {
        got = 0;
        u64 phys = 0;
        if (!place(out, length, phys, false)) {
            return TransportResult::Error;
        }
        const UsbXfer result = transfer(true, phys, length, got);
        if (got > length) {
            got = length;
        }
        if (result == UsbXfer::Stall) {
            return TransportResult::Stall;
        }
        if (result != UsbXfer::Ok) {
            return TransportResult::Error;
        }
        const u8* bounce = bounce_of(out, length);
        if (bounce != nullptr && got != 0) {
            __builtin_memcpy(out, bounce, got);
        }
        return TransportResult::Ok;
    }

    bool clear_halt(u8 endpoint) {
        return !given_up() && pipe->clear_halt(pipe->ctx, pipe->generation, endpoint);
    }

    // Bulk-Only Mass Storage Reset, then the halts of both endpoints
    // cleared, in the order the class specification gives.
    bool reset_recovery() {
        if (given_up()) {
            return false;
        }
        u32 moved = 0;
        const bool reset = pipe->control(pipe->ctx, pipe->generation,
                                         bulk_only_mass_storage_reset(pipe->interface_number),
                                         nullptr, moved) == UsbXfer::Ok;
        const bool in = clear_halt(pipe->bulk_in);
        const bool out = clear_halt(pipe->bulk_out);
        return reset && in && out;
    }

private:
    bool given_up() const { return stuck || (give_up_on_timeout && timed_out); }

    UsbXfer transfer(bool in, u64 phys, u32 length, u32& moved) {
        moved = 0;
        if (given_up()) {
            return UsbXfer::Timeout;
        }
        const UsbXfer result = pipe->bulk(pipe->ctx, pipe->generation, in, phys, length, moved);
        stuck = result == UsbXfer::Stuck;
        if (result == UsbXfer::Timeout) {
            timed_out = true;
        }
        return result;
    }

    bool inside_data(const u8* bytes, u32 length) const {
        return bytes >= data && length <= kDataBytes &&
               static_cast<u64>(bytes - data) <= kDataBytes - length;
    }

    // The bounce buffer `bytes` goes through, or null when the controller
    // reaches it directly.
    const u8* bounce_of(const u8* bytes, u32 length) const {
        if (inside_data(bytes, length)) {
            return nullptr;
        }
        return length <= kSmallBytes ? small : data;
    }

    bool place(const u8* bytes, u32 length, u64& phys, bool copy) {
        if (length == 0) {
            phys = small_phys;
            return true;
        }
        if (bytes == nullptr || length > kDataBytes || length > pipe->max_bulk) {
            return false;
        }
        if (inside_data(bytes, length)) {
            phys = data_phys + static_cast<u64>(bytes - data);
            return true;
        }
        u8* bounce = length <= kSmallBytes ? small : data;
        phys = length <= kSmallBytes ? small_phys : data_phys;
        if (copy) {
            __builtin_memcpy(bounce, bytes, length);
        }
        return true;
    }
};

struct UsbDisk;

// The native blocks of a disk, for the 512-byte sector adapter.
struct UsbBlocks {
    UsbDisk* disk = nullptr;

    bool read_blocks(u64 lba, u32 count, u8* out);
    bool write_blocks(u64 lba, u32 count, const u8* in);
};

struct UsbDisk {
    UsbPipe pipe{};
    PipeTransport transport{};
    u32 number = 0;
    // The slot holds a device, opened or being opened.
    bool used = false;
    // Opened at boot: the hard disks keep its Disk, so the slot is never
    // given to another device.
    bool pinned = false;
    // The device was pulled out: every read and write fails from then on.
    // Read under `busy`; usb_storage_detach sets it without the lock when
    // a command keeps it too long.
    bool gone = false;
    // How many TEST UNIT READY polls a device opened after boot had.
    u32 ready_polls = 0;
    u32 tag = 1;
    u8 lun = 0;
    u32 block_size = 0;
    u64 last_lba = 0;
    char vendor[sizeof(Inquiry::vendor)] = {};
    char product[sizeof(Inquiry::product)] = {};
    // One command at a time on a device, from whichever processor.
    SpinLock busy{};
    UsbBlocks blocks{};
    MsdSectorAdapter<UsbBlocks> sectors{};
};

constinit UsbDisk disks[kMaxUsbDisks];
constinit u32 disks_opened = 0;

void wait_becoming_ready() {
    sleep_us(kBecomingReadyDelayUs);
}

// Runs one SCSI command, with the sense data asked for when it fails. Each
// command takes fresh tags: the runner numbers its own retries and sense
// requests up from the tag given.
ScsiRunResult run(UsbDisk& disk, const Cdb& cdb, u8* data, u32 length, DataDirection direction,
                  u32 retries) {
    const u32 tag = disk.tag;
    disk.tag += 2 * (retries + 1) + 2;
    return run_scsi_with_sense(disk.transport, disk.lun, cdb, data, length, direction, tag,
                               retries, &wait_becoming_ready);
}

// As run, but a unit attention, which only says something changed since the
// last command, is passed over by asking again.
ScsiRunResult run_past_attention(UsbDisk& disk, const Cdb& cdb, u8* data, u32 length,
                                 DataDirection direction, u32 retries) {
    ScsiRunResult result{};
    for (u32 attempt = 0; attempt <= kAttentionRetries; ++attempt) {
        result = run(disk, cdb, data, length, direction, retries);
        if (result.status != BotStatus::Failed || result.sense != SenseClass::UnitAttention) {
            break;
        }
    }
    return result;
}

// A 10-byte command reaches blocks up to 2^32 - 1; past them the 16-byte
// ones are used.
bool needs16(u64 lba, u32 count) {
    return lba + count - 1 > 0xFFFFFFFFull;
}

// Several blocks per command would plug in here, through a multi-sector
// callback of SectorDevice: the data buffer holds kDataBytes, so one READ
// can move up to 128 sectors of 512 bytes with no other change. Today the
// adapter asks for one native block at a time.
bool UsbBlocks::read_blocks(u64 lba, u32 count, u8* out) {
    UsbDisk& d = *disk;
    const u64 bytes = static_cast<u64>(count) * d.block_size;
    if (count == 0 || bytes > kDataBytes || lba > d.last_lba || count - 1 > d.last_lba - lba) {
        return false;
    }
    const Cdb cdb = needs16(lba, count) ? build_read16(lba, count)
                                         : build_read10(static_cast<u32>(lba),
                                                        static_cast<u16>(count));
    const ScsiRunResult result = run_past_attention(d, cdb, d.transport.data,
                                                    static_cast<u32>(bytes), DataDirection::In, 0);
    if (result.status != BotStatus::Ok || result.residue != 0) {
        return false;
    }
    __builtin_memcpy(out, d.transport.data, bytes);
    return true;
}

bool UsbBlocks::write_blocks(u64 lba, u32 count, const u8* in) {
    UsbDisk& d = *disk;
    const u64 bytes = static_cast<u64>(count) * d.block_size;
    if (count == 0 || bytes > kDataBytes || lba > d.last_lba || count - 1 > d.last_lba - lba) {
        return false;
    }
    __builtin_memcpy(d.transport.data, in, bytes);
    const Cdb cdb = needs16(lba, count) ? build_write16(lba, count)
                                         : build_write10(static_cast<u32>(lba),
                                                         static_cast<u16>(count));
    const ScsiRunResult result = run_past_attention(d, cdb, d.transport.data,
                                                    static_cast<u32>(bytes), DataDirection::Out, 0);
    return result.status == BotStatus::Ok && result.residue == 0;
}

class Busy {
public:
    explicit Busy(UsbDisk& disk) : disk_(disk) { disk_.busy.lock(this_cpu().cpu_id); }
    ~Busy() { disk_.busy.unlock(); }
    Busy(const Busy&) = delete;
    Busy& operator=(const Busy&) = delete;

private:
    UsbDisk& disk_;
};

bool read_sector(void* ctx, u64 sector, u8* out) {
    UsbDisk& disk = *static_cast<UsbDisk*>(ctx);
    const Busy busy(disk);
    return !disk.gone && disk.sectors.read(sector, out);
}

bool write_sector(void* ctx, u64 sector, const u8* data) {
    UsbDisk& disk = *static_cast<UsbDisk*>(ctx);
    const Busy busy(disk);
    return !disk.gone && disk.sectors.write(sector, data);
}

// SYNCHRONIZE CACHE puts what the device keeps in its own cache on the
// medium. Many sticks write through and refuse the command; that is no
// failure.
bool flush(void* ctx) {
    UsbDisk& disk = *static_cast<UsbDisk*>(ctx);
    const Busy busy(disk);
    if (disk.gone) {
        return false;
    }
    run_past_attention(disk, build_synchronize_cache10(0, 0), nullptr, 0, DataDirection::Out, 0);
    return true;
}

void write_prefix(u32 number) {
    serial::write("usb: storage ");
    serial::write_dec(number);
}

u32 fail(u32 number, const char* reason) {
    write_prefix(number);
    serial::write(": ");
    serial::write(reason);
    serial::write_char('\n');
    return 0;
}

// Asks the device what it is. The standard INQUIRY reply is 36 bytes, and
// some devices misbehave when asked for more; but many give an additional
// length that counts bytes beyond those 36, which the parser takes as a
// reply cut short. The first 36 bytes are all that is read here, so such a
// reply is read as if it had ended there.
bool inquire(UsbDisk& disk, Inquiry& inquiry) {
    u8* reply = disk.transport.data;
    __builtin_memset(reply, 0, kInquiryBytes);
    const ScsiRunResult result =
        run_past_attention(disk, build_inquiry(kInquiryBytes), reply, kInquiryBytes,
                           DataDirection::In, 0);
    if (result.status != BotStatus::Ok || result.residue > kInquiryBytes) {
        return false;
    }
    const u32 got = kInquiryBytes - result.residue;
    if (parse_inquiry(reply, got, inquiry)) {
        return true;
    }
    if (got < kInquiryBytes) {
        return false;
    }
    reply[4] = static_cast<u8>(kInquiryBytes - 5);
    return parse_inquiry(reply, got, inquiry);
}

// Waits for the medium. Returns null when it is ready, else why not.
const char* wait_ready(UsbDisk& disk) {
    const ScsiRunResult result = run_past_attention(disk, build_test_unit_ready(), nullptr, 0,
                                                    DataDirection::Out, kBecomingReadyRetries);
    if (result.status == BotStatus::Ok) {
        return nullptr;
    }
    if (result.status != BotStatus::Failed) {
        return "test unit ready failed";
    }
    if (result.sense == SenseClass::NotReadyNoMedium) {
        return "no medium";
    }
    return "medium not ready";
}

// READ CAPACITY(10), and READ CAPACITY(16) for a medium too large for it.
// Returns null when the size is known, else why not.
const char* read_capacity(UsbDisk& disk) {
    u8* reply = disk.transport.data;
    __builtin_memset(reply, 0, kCapacity16Bytes);
    ScsiRunResult result =
        run_past_attention(disk, build_read_capacity10(), reply, 8, DataDirection::In, 0);
    Capacity10 capacity10;
    if (result.status != BotStatus::Ok || result.residue != 0 ||
        !parse_capacity10(reply, 8, capacity10)) {
        return "read capacity failed";
    }
    disk.last_lba = capacity10.last_lba;
    disk.block_size = capacity10.block_size;
    if (capacity10.last_lba != 0xFFFFFFFFu) {
        return nullptr;
    }
    __builtin_memset(reply, 0, kCapacity16Bytes);
    result = run_past_attention(disk, build_read_capacity16(), reply, kCapacity16Bytes,
                                DataDirection::In, 0);
    Capacity16 capacity16;
    if (result.status != BotStatus::Ok || result.residue > kCapacity16Bytes ||
        !parse_capacity16(reply, kCapacity16Bytes - result.residue, capacity16)) {
        return "read capacity(16) failed";
    }
    disk.last_lba = capacity16.last_lba;
    disk.block_size = capacity16.block_size;
    return nullptr;
}

void set_bulk_timeout(UsbDisk& disk, u64 timeout_us) {
    if (disk.pipe.set_bulk_timeout != nullptr) {
        disk.pipe.set_bulk_timeout(disk.pipe.ctx, disk.pipe.generation, timeout_us);
    }
}

// A stick that timed out while it was opened is not asked again.
void log_give_up(const UsbDisk& disk) {
    if (disk.transport.timed_out) {
        fail(disk.number, "no answer in time, given up");
    }
}

// Takes a slot for a device: a free one, or one whose device was pulled out
// and that the hard disks do not hold. Returns null when there is none.
UsbDisk* take_disk() {
    for (u32 i = 0; i < kMaxUsbDisks; ++i) {
        UsbDisk& disk = disks[i];
        // A slot whose device was pulled out during a command is taken
        // again only once that command has ended.
        if (!disk.used || (__atomic_load_n(&disk.gone, __ATOMIC_ACQUIRE) && !disk.pinned &&
                           !disk.busy.held())) {
            if (i >= disks_opened) {
                disks_opened = i + 1;
            }
            return &disk;
        }
    }
    return nullptr;
}

// Points the disk at the pipe and asks the device what it is. The buffers
// sit where the controller can reach them: below its DMA limit, the data
// buffer on a 64 KiB boundary. A slot used before keeps its buffers when
// the new pipe reaches them too. A stick plugged in after boot (`hot`) is
// opened with the short bulk timeout and given up at its first timeout.
// Returns null on success, else why not.
const char* begin_disk(UsbDisk& disk, u32 number, const UsbPipe& pipe, PhysAllocator& pages,
                       bool hot) {
    disk.number = number;
    disk.pipe = pipe;
    disk.lun = 0;
    disk.tag = 1;
    disk.ready_polls = 0;
    disk.block_size = 0;
    disk.last_lba = 0;
    disk.blocks = UsbBlocks{};
    disk.sectors = MsdSectorAdapter<UsbBlocks>{};
    if (disk.transport.stuck) {
        disk.transport.data_phys = 0;
        disk.transport.stuck = false;
    }
    if (disk.transport.data_phys != 0 &&
        (disk.transport.data_phys + kDataBytes > pipe.dma_limit ||
         disk.transport.small_phys + kPageBytes > pipe.dma_limit)) {
        // The old buffers lie beyond this controller's reach: they stay
        // allocated, and the device gets buffers of its own.
        disk.transport.data_phys = 0;
    }
    if (disk.transport.data_phys == 0) {
        const u64 data_phys = pages.alloc_pages_aligned(kDataPages, kDataPages);
        const u64 small_phys = pages.alloc_pages(1);
        if (data_phys == 0 || small_phys == 0) {
            return "no memory";
        }
        if (data_phys + kDataBytes > pipe.dma_limit ||
            small_phys + kPageBytes > pipe.dma_limit) {
            return "no memory the controller reaches";
        }
        disk.transport.data = pages.to_ptr(data_phys);
        disk.transport.data_phys = data_phys;
        disk.transport.small = pages.to_ptr(small_phys);
        disk.transport.small_phys = small_phys;
    }
    disk.transport.pipe = &disk.pipe;
    disk.transport.give_up_on_timeout = hot;
    disk.transport.timed_out = false;
    set_bulk_timeout(disk, hot ? kOpenBulkTimeoutUs : kUsbBulkTimeoutUs);

    Inquiry inquiry;
    if (!inquire(disk, inquiry)) {
        return "inquiry failed";
    }
    if (inquiry.peripheral_device_type != kDirectAccessDevice) {
        return "not a direct access device";
    }
    __builtin_memcpy(disk.vendor, inquiry.vendor, sizeof disk.vendor);
    __builtin_memcpy(disk.product, inquiry.product, sizeof disk.product);
    return nullptr;
}

// Reads the capacity of a disk whose medium is ready and fills `out`.
// Returns 1 when `out` was filled.
u32 finish_disk(UsbDisk& disk, Disk& out) {
    const u32 number = disk.number;
    if (const char* reason = read_capacity(disk)) {
        return fail(number, reason);
    }
    disk.blocks.disk = &disk;
    if (!disk.sectors.init(disk.blocks, disk.last_lba, disk.block_size)) {
        write_prefix(number);
        serial::write(": block size ");
        serial::write_dec(disk.block_size);
        serial::write(" not supported\n");
        return 0;
    }

    out = Disk{};
    out.dev.ctx = &disk;
    out.dev.read = &read_sector;
    out.dev.write = &write_sector;
    out.dev.flush = &flush;
    out.sectors = disk.sectors.sectors();
    out.lba_bytes = disk.block_size;
    // Write protection shows as a failed write; MODE SENSE, which would tell
    // it in advance, is one of the commands cheap sticks get wrong.
    out.read_only = false;
    out.kind = "usb";

    write_prefix(number);
    serial::write(" ready ");
    serial::write_dec(out.sectors);
    serial::write(" sectors ");
    serial::write(disk.vendor);
    serial::write_char(' ');
    serial::write(disk.product);
    serial::write_char('\n');
    return 1;
}

// Brings one device found at boot up as a disk. Returns 1 when `out` was
// filled.
u32 open_one(const UsbPipe& pipe, PhysAllocator& pages, Disk& out) {
    UsbDisk* taken = take_disk();
    if (taken == nullptr) {
        return fail(disks_opened, "too many devices");
    }
    UsbDisk& disk = *taken;
    const u32 number = static_cast<u32>(taken - disks);
    // The hard disks may keep the Disk, whatever comes of it.
    disk.used = true;
    disk.pinned = true;
    disk.gone = false;
    if (const char* reason = begin_disk(disk, number, pipe, pages, false)) {
        return fail(number, reason);
    }
    if (const char* reason = wait_ready(disk)) {
        return fail(number, reason);
    }
    return finish_disk(disk, out);
}

// Lets go of a slot a device opened after boot holds: it may be taken again.
void drop_disk(UsbDisk& disk) {
    const Busy busy(disk);
    disk.gone = true;
}

}

u32 usb_storage_open_pipes(const UsbPipe* pipes, u32 count, PhysAllocator& pages, Disk* out,
                           u32 max) {
    u32 stored = 0;
    for (u32 i = 0; i < count && stored < max; ++i) {
        stored += open_one(pipes[i], pages, out[stored]);
    }
    return stored;
}

u32 usb_storage_open_disks(MmioMapper&, PhysAllocator& pages, Disk* out, u32 max) {
    UsbPipe pipes[kMaxUsbDisks];
    const u32 count = usb_storage_pipes(pipes, kMaxUsbDisks);
    return usb_storage_open_pipes(pipes, count, pages, out, max);
}

bool usb_storage_begin(const UsbPipe& pipe, PhysAllocator& pages, u32& number) {
    UsbDisk* taken = take_disk();
    if (taken == nullptr) {
        fail(disks_opened, "too many devices");
        return false;
    }
    UsbDisk& disk = *taken;
    number = static_cast<u32>(taken - disks);
    {
        const Busy busy(disk);
        disk.used = true;
        disk.pinned = false;
        disk.gone = false;
    }
    if (const char* reason = begin_disk(disk, number, pipe, pages, true)) {
        fail(number, reason);
        log_give_up(disk);
        drop_disk(disk);
        return false;
    }
    return true;
}

UsbOpen usb_storage_ready(u32 number, Disk& out) {
    if (number >= kMaxUsbDisks || !disks[number].used || disks[number].gone) {
        return UsbOpen::Failed;
    }
    UsbDisk& disk = disks[number];
    const ScsiRunResult result = run_past_attention(disk, build_test_unit_ready(), nullptr, 0,
                                                    DataDirection::Out, 0);
    const char* reason = nullptr;
    if (result.status == BotStatus::Ok) {
        if (finish_disk(disk, out) == 1) {
            // Open: reads and writes wait as long as on a stick from boot.
            disk.transport.give_up_on_timeout = false;
            set_bulk_timeout(disk, kUsbBulkTimeoutUs);
            return UsbOpen::Done;
        }
        log_give_up(disk);
        drop_disk(disk);
        return UsbOpen::Failed;
    }
    if (result.status != BotStatus::Failed) {
        reason = "test unit ready failed";
    } else if (result.sense == SenseClass::NotReadyNoMedium) {
        reason = "no medium";
    } else if (++disk.ready_polls < kBecomingReadyRetries) {
        return UsbOpen::Again;
    } else {
        reason = "medium not ready";
    }
    fail(number, reason);
    log_give_up(disk);
    drop_disk(disk);
    return UsbOpen::Failed;
}

const void* usb_storage_detach(const void* pipe_ctx) {
    for (u32 i = 0; i < disks_opened && i < kMaxUsbDisks; ++i) {
        UsbDisk& disk = disks[i];
        if (!disk.used || disk.pipe.ctx != pipe_ctx) {
            continue;
        }
        // Waits a while for a read or write on another processor to end;
        // the pipe fails it soon, the device being gone. One that runs on
        // past the wait finds the disk gone once it has ended; the slot and
        // its buffers stay as they are until then.
        const u32 cpu = this_cpu().cpu_id;
        bool locked = false;
        (void)io_wait([&] { return locked = disk.busy.try_lock(cpu); }, kDetachWaitUs);
        const bool was_gone = __atomic_exchange_n(&disk.gone, true, __ATOMIC_ACQ_REL);
        if (locked) {
            disk.busy.unlock();
        }
        if (was_gone) {
            continue;
        }
        write_prefix(i);
        serial::write(locked ? " removed\n" : " removed during a command\n");
        return &disk;
    }
    return nullptr;
}

}
