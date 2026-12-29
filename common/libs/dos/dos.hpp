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

#include "../../amiga_room.hpp"
#include "../../addr_index.hpp"
#include "../../amiga_fs.hpp"
#include "../../archive/archive_cache.hpp"
#include "../../archive/archive_source.hpp"
#include "../../archive/archive_volume.hpp"
#include "../../dos_date.hpp"
#include "../../dos_errors.hpp"
#include "../../disk_unit.hpp"
#include "../../dos_pattern.hpp"
#include "../../guest_chunks.hpp"
#include "../../high_store.hpp"
#include "../../m68k/cpu.hpp"
#include "../../m68k/jit.hpp"
#include "../../nothrow_array.hpp"
#include "../../ram_fs.hpp"
#include "../../rdb.hpp"
#include "../../slot_list.hpp"
#include "../../slot_table.hpp"
#include "../../types.hpp"
#include "../exec/exec.hpp"
#include "../native.hpp"
#include "../utility/utility.hpp"
#include "../version.hpp"
#include "dos_lvo.hpp"
#include "dos_ndk.hpp"

#include <vector>

// dos.library written in C++ for code run by the 68000 translator, over the
// volumes of the floppy drives and of the hard disk partitions.
//
// dos keeps its structures in guest memory with the AmigaOS layout: the
// DosLibrary with its RootNode and DosInfo, a volume node and a device node
// for each drive, a Process with its CommandLineInterface for each command
// process, the file handles and the locks. Each Process is exec's task. run_command runs the shell's
// command on the shell Process, on a 4 KiB stack: it loads it, gives it its
// argument line and the console, and calls it. CreateProc, CreateNewProc,
// RunCommand, SystemTagList and Execute give a program Processes of its own,
// which run in the background unless the call is synchronous.
//
// There are four consoles, each with its own write sink and line reader;
// console 0 is the boot console. Every console stream handle belongs to one
// of them: what a program writes to it goes to that console's ConsoleWrite
// sink, and what it reads is the command's argument line, once, then that
// console's reader. Files on the volume can be opened, read and seeked in.
// RAM: and a hard disk partition read through a block source that also
// writes (and is DOS\0 to DOS\3) can be changed too: files and directories
// are made, written, resized, renamed, deleted and given new protection
// bits, comments and dates. Every call that changed such a disk flushes its
// block source before it returns. Anything else that would write to a volume
// fails with ERROR_DISK_WRITE_PROTECTED. NIL: reads end of file and writes to
// it are discarded.
//
// Variables can be local (LocalVar nodes on pr_LocalVars, as SetVar
// creates by default) or global (files under ENV: on the RAM volume).
//
// Paths are AmigaDOS paths: DF0: to DF3:, the device name of a hard disk
// partition, RAM:, T:, ENV:, C:, LIBS:, S:, SYS:, the name of a volume in a
// drive, ":" and any active assign; any other device is not mounted, and a
// drive without a disk gives ERROR_NO_DISK. The default assigns point into
// the boot volume. A path without a device is relative to the current
// directory, a leading or doubled '/' goes up one level, and names compare
// without regard to case.
//
// Every guest pointer a native takes goes through native::Bus, so a bad
// one ends the run with BusError or AddressError; walks over guest strings
// end at the end of guest memory at the latest. A file handle or lock is
// only ever looked up in dos's own tables, by its BPTR, never by what the
// guest structure says. Vectors dos does not implement log "dos:
// unimplemented LVO -<n>" and end the run with Unimplemented.

namespace hombre {

class ConHandler;

// Where a console's output goes: the bytes a program writes to it, as it
// writes them.
using ConsoleWrite = void (*)(void* ctx, const u8* data, u32 bytes);

// A console's line input: blocks until a line is typed, returns the byte
// count written into buf (final '\n' included), or 0 at end of input.
using ConsoleRead = u32 (*)(void* ctx, u8* buf, u32 size);

// A console's readiness check: returns true if a byte is ready or arrives
// within timeout_us microseconds.
using ConsoleReady = bool (*)(void* ctx, u32 timeout_us);

// The floppy drives dos serves as DF0: to DF3:.
constexpr u32 kFloppyDrives = 4;

// The hard disk partitions dos serves after them, each under its own device
// name.
constexpr u32 kHardVolumes = 8;
constexpr u32 kDriveSlots = kFloppyDrives + kHardVolumes;

// What dos knows of a drive besides its volume: the device name it answers
// to, without the colon (a floppy drive's empty name means "DF<n>"), whether
// it may boot and with which priority, and the DosEnvec of a partition.
struct DriveInfo {
    char device[32]{};
    i32 boot_pri = 0;
    bool bootable = false;
    u32 env[envec::longs]{};
    bool has_env = false;
    // The scsi.device unit of a hard disk partition, ~0u for none.
    u32 unit = ~0u;
};

// A floppy drive's medium, for Inhibit to read a disk in again and Format
// to write one: false for a drive without a disk. Null get for none.
struct FloppyMedium {
    void* ctx = nullptr;
    bool (*get)(void* ctx, u32 drive, BlockSource& source, u32& blocks) = nullptr;
};

// The machine's hard disks, for the shell to make an Amiga partition on. A null
// kind says there are none.
struct HardDiskRoom {
    // What disk n is, null when there is no such disk.
    const char* (*kind)(u32 n, u64& sectors) = nullptr;
    // The room it has for an Amiga partition.
    AmigaRoom (*find)(u32 n) = nullptr;
    // Makes one of that many sectors, or of all the room.
    AmigaRoom (*make)(u32 n, u64 sectors) = nullptr;
};

// The file of a partition a floppy drive's image is saved to; dos keeps it
// out of use while the drive holds that image.
struct ImageFile {
    bool used = false;
    VolumeId volume = 0;
    u32 header_block = 0;
};

// The volume in each drive at boot; null for a drive without one. A slot
// after the floppy drives is a hard disk partition and counts only with a
// device name; one that is not_dos has where its blocks lie in volume all the
// same, for Format.
struct Drives {
    const AdfVolume* volume[kDriveSlots]{};
    // A drive without a volume that holds a disk all the same.
    bool not_dos[kDriveSlots]{};
    DriveInfo info[kDriveSlots]{};
    // The units scsi.device offers, null for none.
    const DiskUnits* units = nullptr;
    // The units trackdisk.device offers, null for none.
    const DiskUnits* floppy_units = nullptr;
    // The ADF image in each floppy drive, for the drive model; null for none.
    const u8* floppy_image[kFloppyDrives]{};
    u8* floppy_writable[kFloppyDrives]{};   // floppy_image, when it may be written
    u32 floppy_bytes[kFloppyDrives]{};
    FloppyMedium floppy_medium{};
    ImageFile floppy_file[kFloppyDrives]{};
    HardDiskRoom hard_disk_room{};
};

class Dos {
public:
    using ConsoleWrite = hombre::ConsoleWrite;
    using ConsoleRead = hombre::ConsoleRead;
    using ConsoleReady = hombre::ConsoleReady;

    // helper: makes a Dos
    Dos() = default;
    // helper: ends a Dos and frees the archive volumes it holds
    ~Dos();

    // Volume ids: the floppy drives DF0: to DF3: are 0 to 3, so a
    // DirEntry's zero volume is DF0:, the hard disk partitions are 4 to 11,
    // and RAM: comes after them.
    static constexpr u32 kMaxDrives = kDriveSlots;
    static constexpr VolumeId kVolDf0 = 0;
    static constexpr VolumeId kVolRam = kMaxDrives;
    // The ROM's stand-in for the Fonts disk. The 3.1 Startup-Sequence
    // takes the FONTS: assign away on a disk without a Fonts drawer, and
    // asl's font requester gives up when GetDeviceProc then finds no
    // FONTS: at all. So while no assign and no disk in a drive answers to
    // FONTS:, the name is this volume: one empty, write-protected
    // directory that is in no list of volumes. The fonts kept in the ROM
    // are in graphics' list of fonts in memory, not in files, so a search
    // of FONTS: finds no disk font and the fonts in memory are all there
    // is. An assign or a disk named Fonts takes the name over at once.
    static constexpr VolumeId kVolRomFonts = kMaxDrives + 1;
    // Archive volumes follow the built-in ones: slot n of the archive table
    // is volume kVolFirstArchive + n.
    static constexpr VolumeId kVolFirstArchive = kVolRomFonts + 1;
    // The consoles of the shell windows, the boot console 0 among them.
    static constexpr u32 kMaxConsoles = 4;
    // The dev link's console, after the windows' and in no window: what the
    // programs it runs write goes to the PC.
    static constexpr u32 kLinkConsole = kMaxConsoles;
    static constexpr u32 kConsoleSlots = kMaxConsoles + 1;
    static constexpr u32 kStackBytes = 4096;
    // The smallest and the largest stack STACK sets for a CLI's commands.
    static constexpr u32 kMinStackBytes = 1600;
    static constexpr u32 kMaxStackBytes = 16u << 20;
    // The stacks of nested commands a process keeps track of.
    static constexpr u32 kCommandStacks = 8;
    static constexpr u32 kMaxArgs = 512;    // bytes of a command's argument line
    static constexpr u32 kMaxPath = 256;    // bytes of a resolved path, NUL included
    static constexpr u32 kMaxComment = 79;  // bytes of a FileInfoBlock comment
    // The file handles, the console pair among them, and the locks dos starts
    // with; it takes room for more from exec as they run out.
    static constexpr u32 kBlockHandles = 256;
    static constexpr u32 kBlockLocks = 128;
    static constexpr u32 kMaxPathDirs = 16;  // directories in the CLI command search path
    static constexpr u32 kMaxAssigns = 1024;
    static constexpr u32 kMaxAssignDirs = 4;
    static constexpr u32 kMaxAssignLocks = 64;
    static constexpr u32 kMaxArgBlocks = 4096;  // ReadArgs results not yet freed
    static constexpr u32 kMaxAnchors = 1024;    // active MatchFirst/MatchNext anchors
    static constexpr u32 kMaxAnchorDepth = 8;
    static constexpr u32 kMaxLoggedActions = 32;
    // The CLI numbers of one block on RootNode's lists; the first block's
    // array is rn_TaskArray.
    static constexpr u32 kClisPerBlock = 32;
    static constexpr u32 kMaxNotifies = 4096;  // active StartNotify requests

    // Makes dos.library over the volumes in the drives, which must stay
    // mounted, with its structures and the shell Process, registers the
    // Process as exec's task and dos as exec's segment loader. The default
    // assigns point into the boot volume, which is the drive with a disk of
    // the highest boot priority, the lowest drive among equals. DF0: counts
    // as priority 5, a hard disk partition only when it is bootable, with
    // its own priority; DF1: to DF3: never boot and may be empty. When no
    // drive boots, DF0: is the boot drive though empty: there are no
    // default assigns, and the shell Process starts in RAM:. exec must be
    // initialised. The boot console's output goes to out with ctx; out may
    // be null. False if exec runs out of memory or native ids.
    // helper: sets Hombre up
    bool init(m68k::Machine& m, Exec& exec, const Drives& drives, ConsoleWrite out, void* ctx);

    // The same with the volume in DF0: and the other drives empty.
    // helper: sets Hombre up
    bool init(m68k::Machine& m, Exec& exec, const AdfVolume& volume, ConsoleWrite out, void* ctx);

    // Runs the command at path in the boot shell's process as the CLI's
    // command: loads it, sets cli_CommandName and cli_Module, gives it args
    // followed by a newline in A0 with its length in D0 (and as what the
    // console reads), the stack size at 4(A7) and the return address at
    // (A7), and calls it for at most max_blocks blocks. The program's D0,
    // or what it gave Exit, is stored in result. False, logged, if it cannot
    // be loaded or the run ends any other way (cpu.exit then says how). The
    // command is unloaded afterwards.
    // helper: runs the Hombre shell
    bool run_command(const char* path, const char* args, u32& result, u64 max_blocks);

    // run_command for the context whose Process is process; normally called
    // from that process's own task.
    // input and output, when not 0, are file handles the command gets as
    // its Input() and Output() instead of the process's own.
    // helper: runs the Hombre shell
    bool run_command_in(u32 process, const char* path, const char* args, u32& result,
                        u64 max_blocks, u32 input = 0, u32 output = 0);

    // A file handle for a command's redirected input or output: NIL:, the
    // console, a file to read, or a RAM: file to write, which append adds
    // to the end of. 0, with the error in IoErr, when it cannot be opened.
    u32 open_redirection(const char* name, bool output, bool append);  // gate: Open
    void close_redirection(u32 fh);                                    // gate: Close

    // Writes bytes to an open file handle; false if it cannot.
    bool write_handle(u32 fh, const u8* data, u32 bytes);  // gate: Write
    // The address of G0 of the system global vector, 0 before init.
    u32 bcpl_global_vector() const;  // helper: reads dos's state

    // Reads up to bytes bytes from an open file handle into buffer, as Read
    // does: got gets the count, 0 at the end of the file. False, with error
    // and IoErr set, when the handle is bad or the read fails.
    bool read_handle(u32 fh, u8* buffer, u32 bytes, u32& got, u32& error);  // gate: Read

    // Moves an open file handle's position, as Seek does: mode is
    // OFFSET_BEGINNING, OFFSET_CURRENT or OFFSET_END, offset is signed, and
    // old_position gets the position it replaced. False, with error and
    // IoErr set, for a bad handle, an unknown mode or a position outside
    // the file. Success clears IoErr.
    bool seek_handle(u32 fh, i32 offset, u32 mode, u32& old_position, u32& error);  // gate: Seek

    // The size of the file an open handle reads; 0 for NIL:. False, with
    // error and IoErr set, for a bad handle or a console.
    // helper: reads dos's state
    bool handle_size(u32 fh, u32& size, u32& error);

    // Builds, but does not start, a CLI process for console: named
    // "HombreShell", with the console's new handle pair as pr_CIS and
    // pr_COS, an interactive CLI, a guest stack and a task array entry. It
    // starts with the opener's current directory, path, local variables,
    // prompt, fail limit and command stack; an opener of 0 is the boot shell,
    // whose fail limit and command stack it does not take. process and
    // cli_number give the Process and its CLI number. False when console does
    // not exist, no context or CLI number is free, or memory runs out.
    // helper: sets Hombre up
    bool create_shell_process(u8 console, u32& process, u32& cli_number, u32 opener = 0);

    // Builds, but does not start, the dev link's process: named "DevLink",
    // a CLI on kLinkConsole's new handle pair that is not interactive, with
    // the boot shell's current directory. It takes no CLI number, so the
    // shells keep theirs. False when no context is free or memory runs out.
    // helper: sets Hombre up
    bool create_link_process(u32& process);

    // Makes a new pair of console stream handles bound to console, owned by
    // nobody, and returns their BPTRs as Open would. False, with the
    // outputs cleared, if console does not exist or no two handle slots are
    // free.
    // helper: sets Hombre up
    bool open_console_handles(u8 console, u32& in_fh, u32& out_fh);

    // The CON: and RAW: handlers, which Open hands those names to.
    // helper: sets Hombre up
    void set_con_handler(ConHandler* handler) { con_ = handler; }

    // Sets the write, read and readiness callbacks and their context of
    // console. Console 0 is the boot console; other consoles have none
    // until set. Out-of-range consoles are ignored.
    // helper: sets Hombre up
    void set_console(u8 console, ConsoleWrite write, ConsoleRead read, ConsoleReady ready,
                     void* ctx);

    // Starts path as a background CLI process with args, reading NIL: and
    // writing to the shell's output. Returns its CLI number, 0 on failure.
    // helper: runs the Hombre shell
    u32 start_background(const char* path, const char* args);

    // LoadSeg of a path, relative to the current directory: the seglist
    // BPTR, or 0 with the Process's IoErr set. Flushes the translations.
    u32 load_seg(const char* path);  // gate: LoadSeg

    // What a name resolves to, for callers that pick behaviour by object
    // type, such as GetDiskObjectNew's choice of default icon.
    enum class TargetKind : u8 { Missing, File, Dir, VolumeRoot };

    struct Target {
        TargetKind kind = TargetKind::Missing;
        u32 size = 0;
    };

    // Looks the name up as dos resolves it, setting IoErr when the path
    // names no mounted volume. A name that is not there reports Missing,
    // with IoErr ERROR_OBJECT_NOT_FOUND.
    Target examine(const char* name);  // gate: Examine

    // What Examine fills a FileInfoBlock with: the type, protection bits,
    // size, blocks, date and comment of an object. A volume root has none of
    // them; it is only named as such.
    struct FileInfo {
        TargetKind kind = TargetKind::Missing;
        u32 protection = 0;
        u32 size = 0;
        u32 blocks = 0;
        u32 days = 0;
        u32 minutes = 0;
        u32 ticks = 0;
        char comment[kMaxComment + 1]{};
    };

    // The same look-up as examine, filling in the details a FileInfoBlock
    // gives. Sets IoErr as examine does.
    FileInfo file_info(const char* name);  // gate: Examine

    // Reads the whole of the file name into data, at most capacity bytes,
    // setting got, error and IoErr. False unless the whole file was read;
    // a file on RAM: protected from reading is not.
    bool read_file(const char* name, u8* data, u32 capacity, u32& got, u32& error);  // gate: Open

    // Reads the first bytes of the file name into data, for a look at what
    // kind of file it is. False when it has fewer or cannot be read.
    bool read_head(const char* name, u8* data, u32 bytes);  // gate: Open

    // A file dos keeps in memory and shows in a directory as if it were on
    // the volume that directory is on.
    struct RomFile {
        const char* name;
        const u8* data;
        u32 size;
    };

    // Makes the files appear in the directory dir names, as read-only files
    // that no change reaches. The name is resolved on each access, so a
    // reassigned assign moves them, and they appear only while the
    // directory exists. A file or directory of the volume with the same
    // name hides a built-in file. False when a table is full, dir or a file
    // name is too long, or a file has no data for its size.
    // helper: sets Hombre up
    bool add_rom_overlay(const char* dir, const RomFile* files, u32 count);

    // The drive of the boot volume.
    u32 boot_volume() const { return boot_vol_; }  // helper: reads dos's state

    // The nth device of the boot list: the boot drive, then the others by
    // boot priority, the lowest drive first among equals. A partition that is
    // not bootable has kNoBoot. False past the last.
    static constexpr i32 kNoBoot = -128;
    // helper: reads dos's state
    bool boot_list_device(u32 n, u32& device_node, i32& priority) const;

    // The drives, the floppy drives first, then the hard disk partitions:
    // whether one holds a disk, the name of its volume ("" for an empty
    // drive) and the device name it answers to, without the colon ("" for a
    // hard disk slot in no use).
    u32 drive_count() const { return kMaxDrives; }  // helper: reads dos's state
    bool has_disk(VolumeId vol) const {  // helper: reads dos's state
        return vol < kMaxDrives ? drives_[vol].has_disk : archive_slot(vol) != nullptr;
    }

    // Changes the disk in a floppy drive to the volume, which must stay
    // mounted, or takes the disk out with nullptr. With not_dos and no
    // volume the drive holds a disk dos reads no files from. What the old
    // disk had locked or open is dropped. False for a drive that is no
    // floppy, before init, or while the DOS list's locks cannot be had.
    // `file` is the file of a partition the disk's image is saved to, which
    // dos keeps out of use until the disk changes again.
    // helper: sets Hombre up
    bool replace_disk(u32 drive, const AdfVolume* volume, bool not_dos = false,
                      const ImageFile& file = {});

    // Whether a lock or an open file holds the object, or a floppy drive's
    // image is saved to it.
    // helper: reads dos's state
    bool file_in_use(VolumeId volume, u32 header_block) const;

    // Takes writes away from the disk in a floppy drive, whose image can no
    // longer be saved: Info reads it as write-protected from then on.
    // helper: sets Hombre up
    void protect_disk(u32 drive);

    // Whether the drive holds a disk without a volume; has_disk is false
    // for it.
    bool not_dos_disk(VolumeId vol) const {  // helper: reads dos's state
        return vol < kMaxDrives && drives_[vol].not_dos;
    }

    // An archive mounted as a volume of its own, read-only apart from its
    // write layer in memory.
    struct ArchiveSlot {
        bool used = false;
        ArchiveVolume* volume = nullptr;   // owns its RamFs, index and source
        char device[8]{};                  // "LH0", no colon
        u32 unit = 0;                      // the number in the device name
        char kind = 'H';                   // 'H' for LHA, 'Z' for LZX
        u32 volume_node = 0, device_node = 0, port = 0;  // guest DosList nodes and MsgPort
        u32 guest = 0, guest_bytes = 0;    // the one block those three lie in
        VolumeId source_vol = kNoVolume;   // a partition the archive file lies on
        u32 source_header = 0;             // its header block there
        u32 serial = 0;                    // changes per mount, for Workbench
        u32 files = 0;                     // file nodes the archive had
        u32 damaged_after = 0;             // entries before damaged headers
        bool damaged = false;
    };

    struct MountResult {
        ArchiveError error = ArchiveError::None;
        VolumeId vol = kNoVolume;
        char device[8]{};
        char volume[32]{};
        u32 files = 0;
        bool damaged = false;
        u32 damaged_after = 0;  // 0 when every header read cleanly
    };

    // What holds an archive volume: user locks, open files, assign locks,
    // match anchors and notifications that name it.
    struct ArchiveBusy {
        u32 locks = 0;
        u32 files = 0;
        u32 assign_locks = 0;
        u32 anchors = 0;
        u32 notifies = 0;
        bool any() const { return locks + files + assign_locks + anchors + notifies != 0; }
    };

    // The archive (see ArchiveSource) becomes a volume with a device LH<n>
    // or LZ<n>, by what it holds. It is owned from now on, also when the
    // mount fails. unit_wanted is the number the caller asks for, wanted_kind
    // the 'H' or 'Z' it came with (0 for any); a taken unit or the wrong
    // kind gives the lowest free unit of the right kind. Nothing more than
    // headers is read.
    // helper: sets Hombre up
    MountResult mount_archive(ArchiveSource* source, const char* file_name, i32 unit_wanted,
                              char wanted_kind = 0);

    // What holds the archive volume now; all zero for none or a free one.
    // helper: reads dos's state
    ArchiveBusy archive_busy(VolumeId vol) const;

    // Takes an archive volume away with its write layer and its source.
    // False, with nothing changed, while anything holds it or the DOS list
    // cannot be changed now.
    // helper: sets Hombre up
    bool unmount_archive(VolumeId vol);

    // Takes the oldest pending reader event of an archive volume, with the
    // path and method text. False when there is none or the DOS list cannot
    // be locked now, so no read runs at the same time.
    // helper: reads dos's state
    bool archive_take_event(VolumeId vol, ArchiveEvent& kind, char* path, u32 cap,
                            char* method, u32 method_cap);

    // The mounted archive of that volume id, null for any other.
    // helper: reads dos's state
    const ArchiveSlot* archive_slot(VolumeId vol) const;

    // The archive volume whose device name ("LH0", with or without the
    // colon) it is, or kNoVolume.
    // helper: reads dos's state
    VolumeId archive_by_device(const char* device) const;

    // The disks in the order Workbench and the monitor list them: the
    // drives, then the archives by unit. kNoVolume gives the first and
    // follows the last.
    // helper: reads dos's state
    VolumeId next_disk_volume(VolumeId after) const;

    // The archives by unit, LH0, LZ0, LH1 ...: kNoVolume gives the first
    // and follows the last.
    // helper: reads dos's state
    VolumeId next_archive_volume(VolumeId after) const;

    // Where the archive cache takes its memory; before init.
    // helper: sets Hombre up
    void set_archive_memory(const HighBlockSource& source);

    // Gives memory back to the archive memory source; the bytes given.
    // helper: sets Hombre up
    u64 trim_archive_cache(u64 bytes);

    // Whether replace_disk could take the DOS list's locks now: it waits for
    // them where it may, else nobody may hold one.
    // helper: reads dos's state
    bool disk_change_possible() const;

    // How many times the disk in the drive has changed since the start,
    // for those that watch the drives.
    u32 disk_serial(VolumeId vol) const {  // helper: reads dos's state
        if (vol < kMaxDrives) {
            return disk_serial_[vol];
        }
        const ArchiveSlot* slot = archive_slot(vol);
        return slot != nullptr ? slot->serial : 0;
    }
    const char* volume_name(VolumeId vol) const;  // helper: reads dos's state
    // The name a path to the volume starts with, as volume_name or the
    // device of an archive whose volume name is taken.
    const char* path_volume_name(VolumeId vol) const;  // helper: reads dos's state
    const char* device_name(VolumeId vol) const {  // helper: reads dos's state
        if (vol < kMaxDrives) {
            return drives_[vol].info.device;
        }
        const ArchiveSlot* slot = archive_slot(vol);
        return slot != nullptr ? slot->device : "";
    }

    // Visits every entry of the directory name, in the order ExNext gives
    // them: the entry's own name and whether it is a directory. False with
    // error and IoErr set when the name is not a directory.
    bool list_dir(const char* name, void (*visit)(void* ctx, const char* name, bool is_dir),
                  void* ctx, u32& error);  // gate: ExNext

    // Lock(name, SHARED_LOCK) and UnLock for code that is not the guest's:
    // the lock's BPTR, or 0 with IoErr set when the name is not there, and
    // false from unlock_path for a BPTR that is no lock of this library's.
    u32 lock_path(const char* name);     // gate: Lock
    bool unlock_path(u32 lock);          // gate: UnLock
    // Tells a lock from a later one in the same place; 0 for no lock.
    u32 lock_serial(u32 lock) const;     // helper: reads dos's state

    // The blocks of the volume the name resolves to and how many of them
    // are used, as Info reports them. False with IoErr set when the name is
    // not there or names no volume.
    bool volume_usage(const char* name, u32& blocks, u32& used);  // gate: Info

    // What Info and the volume's node tell of the volume the name resolves
    // to: its blocks and how many are used, the bytes a block holds,
    // whether it can be written and the date it was made.
    struct VolumeInfo {
        u32 blocks = 0;
        u32 used = 0;
        u32 block_bytes = 0;
        bool writable = false;
        u32 days = 0;
        u32 minutes = 0;
        u32 ticks = 0;
    };

    // False with IoErr set when the name is not there or names no volume.
    bool volume_info(const char* name, VolumeInfo& out);  // gate: Info

    // UnLoadSeg for code that is not the guest's.
    void unload_seg(u32 seglist);  // gate: UnLoadSeg

    // Builds, but does not start, a Process for a native task: no CLI, no
    // seglist, its own message port and stack, and NIL: as its input.
    // False when no process context is free or memory runs out.
    // helper: sets Hombre up
    bool create_native_process(const char* name, u32 stack_bytes, u32& process);

    // Builds, but does not start, a Process for the program in seglist, as
    // a Workbench icon starts one: no CLI, no seglist to free, NIL: as its
    // input, its own stack, the root of the boot disk as its directory and
    // home_dir as its program directory. False when no process context is
    // free or memory runs out.
    // helper: sets Hombre up
    bool create_program_process(const char* name, u32 seglist, u32 stack_bytes,
                                u32 home_dir, u32& process);

    // Ends a process whose task never ran, giving back what it holds as the
    // end of its task would.
    // helper: sets Hombre up
    void end_process(u32 process);

    // Leaves RAM: empty at init, as it is on an Amiga, for a
    // Startup-Sequence to fill; add_ram_defaults then makes up what it did
    // not. Set before init and kept across it.
    // helper: sets Hombre up
    void defer_ram_defaults(bool deferred = true) { ram_defaults_deferred_ = deferred; }

    // Makes whichever of RAM:'s T, Env and Clipboards drawers and of the
    // T: and ENV: assigns are missing; an Env made here gets the saved
    // variables. init calls it unless deferred. False when memory runs out.
    // helper: sets Hombre up
    bool add_ram_defaults();

    // Replaces the file name with the bytes; RAM: and a disk that can be
    // written are the writable volumes, and a file there protected from
    // writing or open elsewhere stays as it is. A disk file that cannot be
    // written to its end is removed. False with error and IoErr set
    // otherwise.
    bool write_file(const char* name, const u8* data, u32 bytes, u32& error);  // gate: Open

    // write_file for a file whose bytes are worth keeping: when the new
    // ones cannot be written, the old ones are written back.
    bool replace_file(const char* name, const u8* data, u32 bytes, u32& error);  // gate: Open

    // Deletes the file name, on RAM: or a disk that can be written.
    bool delete_file(const char* name, u32& error);  // gate: DeleteFile

    // DeleteFile for code that is not the guest's: deletes the file or
    // empty drawer name.
    bool delete_object(const char* name, u32& error);  // gate: DeleteFile

    // Renames the object named from to the name to, on RAM: or a disk that
    // can be written.
    bool rename_path(const char* from, const char* to, u32& error);  // gate: Rename

    // Makes the directory name, on RAM: or a disk that can be written.
    bool make_dir(const char* name, u32& error);  // gate: CreateDir

    // Sets the protection bits of the object name, on RAM: or a disk that
    // can be written.
    bool set_protection_bits(const char* name, u32 mask, u32& error);  // gate: SetProtection

    // Sets the comment of the object name, on RAM: or a disk that can be
    // written.
    bool set_file_comment(const char* name, const char* comment, u32& error);  // gate: SetComment

    // Called with the path of each file that was written to when it is
    // closed, as a file notification would be. Null turns it off.
    using FileClosed = void (*)(void* ctx, const char* path);
    void set_file_closed(FileClosed hook, void* ctx);  // helper: sets Hombre up

    // Sets the clock source returning 50 Hz AmigaDOS ticks since 1978-01-01,
    // or null to report 0/0/0. Stamps any RAM: nodes whose date is still zero.
    // helper: sets Hombre up
    void set_clock(u64 (*now_ticks)());

    void set_high_store(HighStore* store) { high_ = store; }  // helper: sets Hombre up

    // Changes the process's current directory to path ("/" parent, ":"
    // volume root, relative, or volume/assign-qualified). Must be a
    // directory (ERROR_OBJECT_WRONG_TYPE otherwise). Updates pr_CurrentDir
    // (unlocking the previous lock) and cli_SetName. On failure sets error
    // and IoErr. process 0 is the boot shell's process.
    bool change_dir(const char* path, u32& error, u32 process = 0);  // gate: CurrentDir

    // Copies the current directory name (cli_SetName) into out. False if out
    // is null, size is 0, or the name does not fit. process 0 is the boot
    // shell's process.
    bool current_dir_name(char* out, u32 size, u32 process = 0) const;  // gate: GetCurrentDirName

    // Copies the CLI prompt template (cli_Prompt) into out. False if out is
    // null, size is 0, or the template does not fit. process 0 is the boot
    // shell's process.
    bool prompt(char* out, u32 size, u32 process = 0) const;  // gate: GetPrompt

    // Stores text as the CLI prompt template (cli_Prompt, bounded to 255
    // bytes). process 0 is the boot shell's process.
    void set_prompt(const char* text, u32 process = 0);  // gate: SetPrompt

    // Gets or sets the last IoErr code (pr_Result2 / cli_Result2).
    u32 last_error(u32 process = 0) const;  // gate: IoErr
    // helper: sets the process's error
    void set_last_error(u32 code);
    // The running process's pr_Result2 and its CLI's cli_Result2, which
    // work done for no process of its own, such as a poll's, puts back.
    struct SavedError {
        u32 process = 0;
        u32 cli = 0;
    };
    // helper: reads the running process's error
    SavedError save_error() const;
    // helper: puts the running process's error back
    void restore_error(const SavedError& saved);
    // What SetIoErr does: the running process's pr_Result2 alone, leaving
    // its CLI's cli_Result2 as it was.
    void set_io_err(u32 code);  // gate: SetIoErr

    // Gets or sets the last CLI command return code (cli_ReturnCode).
    u32 last_return_code(u32 process = 0) const;  // helper: reads dos's state
    void set_return_code(u32 code);               // helper: sets the process's return code

    // Gets or sets the CLI fail limit (cli_FailLevel).
    u32 fail_level(u32 process = 0) const;  // helper: reads dos's state
    void set_fail_level(u32 level);         // helper: sets the process's fail level

    // Gets or sets the stack, in bytes, the CLI's commands run on
    // (cli_DefaultStack, which holds it in longwords).
    u32 default_stack(u32 process = 0) const;  // helper: reads dos's state
    void set_default_stack(u32 bytes);         // helper: sets the process's command stack

    // Formats the fault text for code without a header into out (at most
    // size - 1 bytes plus NUL) and returns the length written (0 for code 0).
    u32 fault(u32 code, char* out, u32 size) const;  // gate: Fault

    // Appends dir to the running process's command search path (up to
    // kMaxPathDirs), kept as locks and mirrored in its cli_CommandDir. On
    // failure sets error and IoErr.
    // helper: Hombre's command path
    bool path_add(const char* dir, u32& error);

    // Clears the running process's command search path, unlocking all path
    // locks and freeing its cli_CommandDir list.
    // helper: Hombre's command path
    void path_reset();

    // Removes dir from the running process's command search path. False with
    // error set when it cannot be found or is not in the path.
    // helper: Hombre's command path
    bool path_remove(const char* dir, u32& error);

    // Number of directories currently in the running process's command
    // search path.
    u32 path_count() const {  // helper: Hombre's command path
        return procs_[cur_index()].path_count;
    }

    // Copies the NameFromLock text of path entry i into out. False if i is
    // out of range or the name does not fit.
    // helper: Hombre's command path
    bool path_name(u32 i, char* out, u32 size) const;

    // Resolves command word: if it contains ':' or '/', returns it as is
    // when it exists as a file; otherwise checks the process's current
    // directory (the bare name relative to it), then each directory of its
    // command path in order, then "C:<word>". Returns false if none exists
    // as a file or out is too small. process 0 is the boot shell's process.
    // helper: finds commands as the shell does
    bool find_command(const char* word, char* out, u32 size, u32 process = 0);

    // The Resident command: "[NAME] file [PURE|FORCE|SYSTEM|ADD|REPLACE]"
    // makes the file a command known by NAME, the file's own name without
    // NAME, found before the path is searched; "REMOVE name" takes one out.
    // Redirections in args are skipped. Returns the return code: 0, or 20
    // for a file that is not there or a name that is not resident.
    // helper: runs the Hombre shell
    u32 resident_command(const char* args);

    // Registers console 0's interactive input callbacks, used after the
    // command's argument line is exhausted and by read_console_line.
    // WaitForChar uses the readiness callback of the handle's console. Pass
    // null to restore immediate EOF.
    // helper: sets Hombre up
    void set_console_input(ConsoleRead read, ConsoleReady ready, void* ctx);

    // Opens a new shell window for a NewShell that System or Execute run, with
    // what followed NewShell in args;
    // NewShell is part of the shell, not a file in C:. Without it such a
    // command line is not found.
    using NewShell = bool (*)(void* ctx, const char* args);
    // helper: sets Hombre up
    void set_new_shell(NewShell open, void* ctx) {
        new_shell_ = open;
        new_shell_ctx_ = ctx;
    }

    // Reads one line from the interactive console reader into out (trailing
    // newline stripped). False when no reader is set, at EOF, or invalid
    // buffer.
    // helper: Hombre's console
    bool read_console_line(char* out, u32 size);

    // Sets a shell variable (local by default, or global ENV: with
    // GVF_GLOBAL_ONLY); a null value deletes it. False with IoErr set on error.
    bool set_var(const char* name, const char* value, u32 flags = ndk::LV_VAR);  // gate: SetVar

    // Copies the variable into out (up to the first newline unless
    // GVF_BINARY_VAR). Returns bytes copied (excluding NUL), or -1 with IoErr
    // set if missing or invalid.
    i32 get_var(const char* name, char* out, u32 size,  // gate: GetVar
                u32 flags = ndk::LV_VAR);

    // Deletes a variable (local, global, or both per flags). False with IoErr
    // set if missing or on error.
    bool delete_var(const char* name, u32 flags = ndk::LV_VAR);  // gate: DeleteVar

    // Visits every local variable of type (e.g. LV_VAR) in the process's
    // pr_LocalVars, passing its name and first line of value. process 0 is
    // the boot shell's process.
    // helper: reads dos's state
    void list_local_vars(u32 type,
                         void (*visit)(void* ctx, const char* name, const char* value),
                         void* ctx, u32 process = 0) const;

    // Visits every top-level entry in ENV:, passing its name. False on error.
    // helper: reads dos's state
    bool list_env_vars(void (*visit)(void* ctx, const char* name), void* ctx);

    u32 dos_base() const { return base_; }  // helper: reads dos's state
    // helper: reads dos's state
    u32 process() const { return procs_.size() != 0 ? procs_[0].process : 0; }
    RamFs& ram() { return ram_; }                      // helper: reads dos's state
    const RamFs& ram() const { return ram_; }          // helper: reads dos's state

    // helper: reads dos's state
    Exec* exec() const { return exec_; }

    // Whether Resident made name a command whose file is still there.
    // helper: finds commands as the shell does
    bool has_resident(const char* name);
    // helper: reads dos's state
    const HardDiskRoom& hard_disk_room() const { return hard_disk_room_; }

    // Writes the Resident list through print, a line at a time, each ending
    // in '\n': the header, the commands Resident made, then the shell's own.
    // helper: runs the Hombre shell
    void list_residents(void (*print)(void* ctx, const char* line), void* ctx);

    // Parses line against tmpl, a template of count /S items, as ReadArgs
    // does: set[i] tells whether item i was given. A lone "?" is answered as
    // ReadArgs answers it: ask gets "<tmpl>: " to print and returns the next
    // line, at most four times; ask returning false leaves an empty line.
    // Returns 0 or the IoErr code ReadArgs would set.
    // helper: parses a native command's arguments
    static u32 parse_switches(const char* tmpl, const char* line, bool* set, u32 count,
                              bool (*ask)(void* ctx, const char* prompt, char* out, u32 size),
                              void* ctx);

    // What the line gave an item of a template: a /S or /T switch, one string
    // with its quotes and escapes taken out, or a /N number or a /M list.
    enum class ArgKind : u8 { Switch, Text, Other };
    // Gets one item the line gave; text is empty but for ArgKind::Text, and
    // stays valid only for the call.
    using ArgVisit = void (*)(void* ctx, u32 item, ArgKind kind, const char* text);

    // Parses line against any template as ReadArgs does, and calls visit for
    // each item the line gave, in the template's order. A lone "?" goes to ask
    // as parse_switches has it. Returns 0 or the IoErr code ReadArgs would
    // set; visit is then not called.
    // helper: parses a native command's arguments
    static u32 parse_items(const char* tmpl, const char* line, ArgVisit visit,
                           bool (*ask)(void* ctx, const char* prompt, char* out, u32 size),
                           void* ctx);

    // The number of the template's item with the name, in any case and by any
    // of its names, or -1 when none has it.
    // helper: parses a native command's arguments
    static i32 template_item(const char* tmpl, const char* name);

private:
    friend struct DosOps;

    static constexpr u32 kVectors = dos_lvo::ScanStackToken / 6;

    // The slot of the vector at lvo, as make_native_library fills them.
    static constexpr u32 slot_of(u32 lvo) { return lvo / ndk::LIB_VECTSIZE - 1; }

    // Bodies of the gated methods, as they were before the gates.
    u32 open_redirection_body(const char* name, bool output, bool append);
    void close_redirection_body(u32 fh);
    bool write_handle_body(u32 fh, const u8* data, u32 bytes);
    bool read_handle_body(u32 fh, u8* buffer, u32 bytes, u32& got, u32& error);
    bool seek_handle_body(u32 fh, i32 offset, u32 mode, u32& old_position, u32& error);
    u32 load_seg_body(const char* path);
    void unload_seg_body(u32 seglist);
    Target examine_body(const char* name);
    FileInfo file_info_body(const char* name);
    bool list_dir_body(const char* name, void (*visit)(void* ctx, const char* name, bool is_dir),
                       void* ctx, u32& error);
    u32 lock_path_body(const char* name);
    bool unlock_path_body(u32 lock);
    bool volume_info_body(const char* name, VolumeInfo& out);
    bool volume_usage_body(const char* name, u32& blocks, u32& used);
    bool read_file_body(const char* name, u8* data, u32 capacity, u32& got, u32& error);
    bool read_head_body(const char* name, u8* data, u32 bytes);
    bool write_file_body(const char* name, const u8* data, u32 bytes, u32& error);
    bool replace_file_body(const char* name, const u8* data, u32 bytes, u32& error);
    bool delete_file_body(const char* name, u32& error);
    bool delete_object_body(const char* name, u32& error);
    bool rename_path_body(const char* from, const char* to, u32& error);
    bool make_dir_body(const char* name, u32& error);
    bool set_protection_bits_body(const char* name, u32 mask, u32& error);
    bool set_file_comment_body(const char* name, const char* comment, u32& error);
    bool change_dir_body(const char* path, u32& error, u32 process);
    bool current_dir_name_body(char* out, u32 size, u32 process) const;
    bool prompt_body(char* out, u32 size, u32 process) const;
    void set_prompt_body(const char* text, u32 process);
    u32 last_error_body(u32 process) const;
    void set_io_err_body(u32 code);
    u32 fault_body(u32 code, char* out, u32 size) const;
    bool set_var_body(const char* name, const char* value, u32 flags);
    i32 get_var_body(const char* name, char* out, u32 size, u32 flags);
    bool delete_var_body(const char* name, u32 flags);

    // The steps of the composed methods, each through its function's gate.
    bool examine_lock(u32 lock, u32 fib);
    bool ex_next_lock(u32 lock, u32 fib);
    bool info_lock(u32 lock, u32 id);
    bool current_dir_lock(u32 lock, u32& old);
    Target examine_through_patches(const char* name);
    FileInfo file_info_through_patches(const char* name);
    bool list_dir_through_patches(const char* name,
                                  void (*visit)(void* ctx, const char* name, bool is_dir),
                                  void* ctx, u32& error);
    bool volume_info_through_patches(const char* name, VolumeInfo& out);
    bool read_file_through_patches(const char* name, u8* data, u32 capacity, u32& got,
                                   u32& error);
    bool read_head_through_patches(const char* name, u8* data, u32 bytes);
    bool write_file_through_patches(const char* name, const u8* data, u32 bytes, u32& error);
    bool change_dir_through_patches(const char* path, u32& error, u32 process);

    // Whether the calls of dos act on the process: it is the running one.
    bool target_runs(u32 process) const;
    static constexpr u8 kNoConsole = 0xFF;
    static constexpr u32 kMaxOverlays = 2;
    static constexpr u32 kMaxOverlayFiles = 8;
    // The header blocks of the built-in files, above every block of a disk.
    static constexpr u32 kOverlayKeyBase = 0xFFF00000;

    struct OverlayFile {
        char name[32];
        const u8* data;
        u32 size;
        u32 key;
    };

    // A directory name and the files it shows: the path it named at the
    // last access and the volume that path is on.
    struct Overlay {
        char dir[kMaxPath];
        char path[kMaxPath];
        VolumeId volume;
        bool present;
        u32 count;
        OverlayFile files[kMaxOverlayFiles];
    };

    // Con is a CON: or RAW: window, its handler port in the slot's con_port.
    enum class Stream : u8 { Closed, Console, File, Nil, Con };

    // The callbacks of one console. Writes and reads keep their own context
    // so that init and set_console_input can each set their half.
    struct ConsoleBinding {
        ConsoleWrite write = nullptr;
        ConsoleRead read = nullptr;
        ConsoleReady ready = nullptr;
        void* write_ctx = nullptr;
        void* read_ctx = nullptr;
    };

    struct ProcContext {
        u32 index;     // its own place in procs_
        bool claimed;  // taken by a process being made
        bool used;
        u32 process;       // guest Process
        u32 cli;           // guest CommandLineInterface, 0 when none
        u32 args;          // guest argument line buffer
        u32 stack;         // guest stack, kStackBytes
        u32 command_name;  // BSTR buffer of cli_CommandName
        u32 prompt;        // BSTR buffer of cli_Prompt
        u32 set_name;      // BSTR buffer of cli_SetName
        // The console's input: the argument line, read once, then the
        // console's reader.
        char input[kMaxArgs + 2];
        u32 input_length;
        u32 input_pos;
        bool running;
        bool exited;
        u32 exit_code;
        bool bcpl_called;   // its command used the BCPL library
        u32 command_task;   // the task a command run by a call runs on
        u32 start_in;       // the streams the command started with, which
        u32 start_out;      // are its starter's to close
        u32 seglist;        // the running seglist, when the context owns one
        bool free_seglist;
        u32 first_link;     // the link out of the seglist's first segment at the start
        u32 cli_number;     // CLI number from 1, 0 when the process has no CLI
        u32 process_bytes;  // bytes of the Process block, 0 when not owned
        u32 cli_bytes;      // bytes of the CLI block, 0 when not owned
        u32 stack_bytes;    // bytes of the stack, 0 when not owned
        u32 in_handle;      // pr_CIS
        u32 out_handle;     // pr_COS
        bool close_input;
        bool close_output;
        bool shell_console;  // owns the console handle pair create_shell_process opened
        u8 console;          // the console its streams read from and write to
        u32 path_locks[kMaxPathDirs];
        u32 path_nodes[kMaxPathDirs];
        u32 path_count;
        // The stacks dos gave the commands that run in it, each until its
        // command is over: those of a process removed meanwhile go with it.
        u32 command_stacks[kCommandStacks];
        u32 command_stack_bytes[kCommandStacks];
        u32 command_stack_count;
    };
    // The processes, the boot shell's at 0, and the place of each by the
    // address of its Process.
    SlotTable<ProcContext> procs_;
    AddrIndex proc_index_;
    // A bit for each CLI number in use, and the guest address of each CLI
    // number block's array, the first block's in dos's own.
    NothrowArray<u64> cli_used_;
    NothrowArray<u32> cli_blocks_;
    // The context of the running task: the one whose process is exec's
    // this_task(), else context 0 (the boot shell's process).
    inline u32 cur_index() const;
    inline ProcContext& cur();
    // The context whose process is process, or context 0 when process is 0
    // or not a known process.
    inline ProcContext& context_for(u32 process);
    inline const ProcContext& context_for(u32 process) const;
    // The console the process's streams read from and write to.
    u8 console_for_process(u32 process) const;
    // The owner value of the current context, 0 when it has no command running.
    inline u32 cur_owner() const;
    void set_context_error(const ProcContext& p, u32 code);

    // What spawn_process and create_shell_process build a Process and its
    // context from. Pointers stay valid only for the call.
    struct NewProcess {
        const char* name;
        u32 seglist;
        bool free_seglist;
        u32 entry;
        u32 stack_bytes;
        u32 input;   // 0 = NIL:
        u32 output;  // 0 = the parent's, shared and left open
        bool close_input;
        bool close_output;
        u32 current_dir;  // 0 = the parent's
        bool boot_dir = false;  // current_dir stays 0, the boot disk's root
        u32 home_dir = 0;  // 0 = a copy of the parent's
        const char* args;
        const char* command_name;
        bool cli;
        bool numbered = true;     // with cli: claims a CLI number
        u32 priority;
        u8 console = kNoConsole;  // bind pr_CIS and pr_COS to this console's new handles
        bool start = true;        // start a task for the process
        bool interactive = false; // cli_Interactive
        bool background = true;   // cli_Background
        u32 parent = 0;           // the context to inherit from, 0 = the current
        bool copy_vars = true;    // the parent's local variables, NP_CopyVars
    };
    static constexpr u32 kMaxDeferred = 1024;

    struct DeferredFree {
        u32 addr;
        u32 bytes;
    };

    // A place for a new process, claimed for it, and the lowest CLI number
    // free, with its block; nullptr and 0 when there is no memory.
    ProcContext* claim_process();
    u32 claim_cli_number();
    // Gives back the place and the CLI number of a process.
    void release_process(ProcContext& p);
    // Notes a stack dos gave a command that runs in p, and forgets it once
    // the command is over.
    static void note_command_stack(ProcContext& p, u32 stack, u32 bytes);
    static void forget_command_stack(ProcContext& p, u32 stack);
    bool build_process(const NewProcess& spec, u32& process, u32& cli_number);
    bool spawn_process(const NewProcess& spec, u32& process, u32& cli_number);
    u32 open_nil(u32 owner);
    void process_ended(u32 task, bool self);
    void defer_free(u32 at, u32 bytes);
    void drain_deferred();
    u32 task_array_at(u32 cli) const;
    u32 stack_size_of(const ProcContext& p) const;

    struct FileSlot {
        Stream stream;
        DirEntry entry;
        u32 pos;
        bool has_unget;
        u8 unget;
        bool has_last;
        u8 last_char;
        u32 owner;
        bool exclusive;
        u8 console;       // the console of a Console stream
        u32 con_port;     // the handler port of a Con stream
        u8 generation;    // changes each time the slot is opened
        bool written;     // a file written to since it was opened
        char path[kMaxPath];
    };

    struct LockSlot {
        bool used;
        u32 owner;
        bool exclusive;
        DirEntry entry;
        char path[kMaxPath];  // from the root, components separated by '/'
        u32 serial;  // of a user lock, to know it from a later one in its slot
    };

    // owner is the command that called ReadArgs, as cur_owner gives it, 0
    // once that command has ended by itself.
    struct ArgBlock {
        u32 rdargs;
        u32 block;
        u32 bytes;
        bool owns_rdargs;
        u32 owner;
    };

    // A StartNotify request that has not been ended yet, with the name it
    // watches resolved to a volume and a path from that volume's root.
    struct NotifySlot {
        u32 request;
        VolumeId vol;
        u32 full_name_bytes;
        char path[kMaxPath];
    };

    struct AnchorLevel {
        u32 chain_addr;
        u32 chain_bytes;
        u32 lock_bptr;
        DirEntry dir;
        char dir_path[kMaxPath];
        char dir_label[32];
        u32 after;
        bool first;
        bool exhausted;
    };

    struct AnchorSlot {
        u32 owner;
        u32 anchor_addr;  // masked guest AnchorPath address
        bool is_wild;
        bool leaf_empty;
        u32 depth;
        DirEntry cur_entry;
        char prefix[detail::kDosPatMaxPat + 1];
        u8 tokens[detail::kDosPatMaxTokens + 1];
        AnchorLevel levels[kMaxAnchorDepth];
    };

    struct AssignEntry {
        u32 type;
        char name[32];
        u32 locks[kMaxAssignDirs];
        u32 dir_count;
        char path[kMaxPath];
        u32 node;
        u32 node_bytes;
    };

    m68k::Machine* m_ = nullptr;
    Exec* exec_ = nullptr;
    // A drive and the volume of the disk in it. A hard disk slot in no use
    // has no device name.
    struct Drive {
        bool has_disk = false;  // a disk with a volume
        bool not_dos = false;   // a disk without one
        bool inhibited = false;  // Inhibit holds its disk out of use
        // The volume that disk had; for a partition without one, its blocks.
        AdfVolume held{};
        AdfVolume volume{};
        DriveInfo info{};
    };
    Drive drives_[kMaxDrives]{};
    u32 disk_serial_[kMaxDrives]{};
    struct ResidentEntry {
        char name[kMaxPath];
        char path[kMaxPath];
    };
    static constexpr u32 kMaxResidents = 64;
    SlotList<ResidentEntry> residents_{kMaxResidents};
    void write_volume_node(native::Bus& b, u32 drive);
    bool swap_disk(u32 drive, const AdfVolume* volume, bool not_dos);
    VolumeId boot_vol_ = kVolDf0;
    FloppyMedium floppy_medium_{};
    HardDiskRoom hard_disk_room_{};
    ImageFile image_files_[kFloppyDrives]{};
    RamFs ram_{};
    // Where RAM: keeps its files when the machine has memory past the
    // guest; null for guest memory.
    HighStore* high_ = nullptr;
    // The archives mounted as volumes, the cache their reads share and
    // where the cache takes its memory.
    SlotTable<ArchiveSlot> archives_;
    HighBlockSource archive_memory_{};
    ArchiveCache* archive_cache_ = nullptr;
    u32 archive_serial_ = 0;
    // The store RAM: and every archive's write layer keep their data in.
    RamFs::Store ram_store() const;
    void free_archives(bool guest_alive);
    bool ram_defaults_deferred_ = false;
    ConsoleBinding consoles_[kConsoleSlots]{};
    ConHandler* con_ = nullptr;
    NewShell new_shell_ = nullptr;
    void* new_shell_ctx_ = nullptr;

    // Guest addresses.
    u32 base_ = 0;
    u32 block_ = 0;
    u32 block_bytes_ = 0;
    static constexpr u32 kMaxUserEntries = 64;
    // The BCPL runtime AmigaDOS keeps in ROM: the call and return routines,
    // the stubs of the globals, a segment array and the system global
    // vector, all in one block.
    struct Bcpl {
        u32 block = 0;
        u16 global_id = 0;
        // Nodes BCPL code took out of the DOS list and has yet to freevec,
        // with the bytes each was made with.
        struct Dropped {
            u32 node;
            u32 bytes;
        };
        static constexpr u32 kMaxDropped = 16;
        Dropped dropped[kMaxDropped]{};
        u32 next_dropped = 0;
        // The DOS list's nodes as adoption read them, used under its locks;
        // a longer chain loops.
        // The archive volumes add their own two nodes each.
        static constexpr u32 kMaxChain =
            2 * kMaxDrives + 2 + kMaxAssigns + kMaxUserEntries;
        NothrowArray<u32> chain;
    };
    Bcpl bcpl_{};
    u32 root_ = 0;
    u32 volume_node_[kMaxDrives]{};
    u32 ram_volume_node_ = 0;
    u32 device_node_[kMaxDrives]{};
    u32 ram_device_node_ = 0;
    u32 port_[kMaxDrives]{};  // each drive's file system MsgPort
    u32 ram_port_ = 0;        // the RAM: file system's MsgPort
    u32 assign_locks_ = 0;

    // The file handles and the user locks, and where the guest structure of
    // each lies.
    SlotTable<FileSlot> files_;
    GuestChunks handle_chunks_;
    SlotTable<LockSlot> lock_slots_;
    u32 lock_serial_ = 0;
    GuestChunks lock_chunks_;
    Overlay overlays_[kMaxOverlays]{};
    u32 overlay_count_ = 0;
    bool overlays_resolving_ = false;
    // Counts what can make a name lead elsewhere: the dos list linked anew
    // (assigns, disks) and directories made, deleted or renamed on a disk.
    u32 names_changed_ = 0;
    // That count and RAM:'s count of directory changes when the overlays
    // were last resolved: they are resolved again only once one moves.
    bool overlays_current_ = false;
    u32 overlays_names_seen_ = 0;
    u32 overlays_ram_seen_ = 0;
    bool refresh_overlays(native::Bus& b);
    FileClosed file_closed_ = nullptr;
    void* file_closed_ctx_ = nullptr;
    SlotList<NotifySlot> notifies_{kMaxNotifies};
    u32 notify_reply_port_ = 0;  // dos's reply port for notification messages
    LockSlot assign_lock_slots_[kMaxAssignLocks]{};
    SlotList<AssignEntry> assigns_{kMaxAssigns};
    // DosList nodes AddDosEntry put in the list, after the assigns.
    struct UserEntry {
        u32 node;
        bool dos_made;  // by BCPL's adddevice, laid out as made_entry_bytes reads
    };
    SlotList<UserEntry> user_entries_{kMaxUserEntries};
    static constexpr u32 kDefaultBuffers = 5;
    u32 buffers_[kMaxDrives]{};  // the cache of each drive, in buffers
    SlotList<ArgBlock> arg_blocks_{kMaxArgBlocks};
    SlotList<AnchorSlot> anchors_{kMaxAnchors};
    u32 unknown_pkt_actions_[kMaxLoggedActions]{};
    u32 unknown_pkt_count_ = 0;
    NativeVector vectors_[kVectors]{};
    FunctionSlot slots_[kVectors]{};
    u64 (*now_ticks_)() = nullptr;
    // The index of the path directory whose lock holds (vol, canonical), or
    // the path's count when none does.
    static u32 path_index_of(const Dos& d, const ProcContext& p, VolumeId vol, const char* canonical);

    // Memory of processes that ended themselves, freed once nothing runs on
    // it any more.
    std::vector<DeferredFree> deferred_;

    // A record a handle has locked in its file.
    struct RecordLock {
        u32 slot;
        u32 offset;
        u32 length;
        bool shared;
    };
    NothrowArray<RecordLock> record_locks_;
    // The tasks waiting for a record to be given back.
    NothrowArray<u32> record_waiters_;
};

inline u32 Dos::cur_index() const {
    const i32 index = proc_index_.find(exec_ != nullptr ? exec_->this_task() : 0);
    return index >= 0 ? static_cast<u32>(index) : 0;
}

}
