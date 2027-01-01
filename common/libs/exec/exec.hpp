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

#include "../../core_set.hpp"
#include "../../high_figures.hpp"
#include "../../library_lock.hpp"
#include "../../m68k/cpu.hpp"
#include "../../m68k/jit.hpp"
#include "../../per_core.hpp"
#include "../../private_spaces.hpp"
#include "../../sched.hpp"
#include "../../addr_index.hpp"
#include "../../nothrow_array.hpp"
#include "../../slot_list.hpp"
#include "../../slot_table.hpp"
#include "../../types.hpp"
#include "../native.hpp"
#include "../version.hpp"
#include "patch_gate.hpp"
#include "patch_native.hpp"
#include "patch_registry.hpp"
#include "exec_lvo.hpp"

#include <vector>

// exec.library written in C++ for code run by the 68000 translator.
//
// Every structure exec keeps lives in guest memory with the AmigaOS layout:
// ExecBase with its lists, the libraries, the memory header and its free
// chunks. A vector of a native library is the A-line opcode of its native
// followed by RTS (see native.hpp); libraries made from 68000 code get
// JMP abs.l vectors.
//
// A native given a pointer the guest memory does not hold ends the run with
// BusError, or AddressError for a word or long at an odd address. Walks of
// guest lists and tables are bounded, so a corrupt list cannot hang the
// host. Calls back into 68000 code (library init, Open and Close vectors,
// the RawDoFmt character routine) go through Jit::call_guest, nest at most
// eight deep, and leave every register but the result as it was.

namespace hombre {

// Offsets and values of the AmigaOS structures exec works with, named as
// the NDK assembler includes name them.
namespace ndk {

// struct Node
constexpr u32 LN_SUCC = 0;
constexpr u32 LN_PRED = 4;
constexpr u32 LN_TYPE = 8;
constexpr u32 LN_PRI = 9;
constexpr u32 LN_NAME = 10;
constexpr u32 LN_SIZE = 14;

// struct List
constexpr u32 LH_HEAD = 0;
constexpr u32 LH_TAIL = 4;
constexpr u32 LH_TAILPRED = 8;
constexpr u32 LH_TYPE = 12;
constexpr u32 LH_SIZE = 14;

// struct MinList
constexpr u32 MLH_HEAD = 0;
constexpr u32 MLH_TAIL = 4;
constexpr u32 MLH_TAILPRED = 8;
constexpr u32 MLH_SIZE = 12;

// struct Library
constexpr u32 LIB_FLAGS = 14;
constexpr u32 LIB_NEGSIZE = 16;
constexpr u32 LIB_POSSIZE = 18;
constexpr u32 LIB_VERSION = 20;
constexpr u32 LIB_REVISION = 22;
constexpr u32 LIB_IDSTRING = 24;
constexpr u32 LIB_SUM = 28;
constexpr u32 LIB_OPENCNT = 32;
constexpr u32 LIB_SIZE = 34;
constexpr u32 LIB_VECTSIZE = 6;

constexpr u8 LIBF_SUMMING = 0x01;
constexpr u8 LIBF_CHANGED = 0x02;
constexpr u8 LIBF_SUMUSED = 0x04;
constexpr u8 LIBF_DELEXP = 0x08;

// struct ExecBase
constexpr u32 SoftVer = 34;
constexpr u32 MaxLocMem = 62;
constexpr u32 IntVects = 84;
constexpr u32 IV_SIZE = 12;
constexpr u32 ThisTask = 276;
constexpr u32 IDNestCnt = 294;
constexpr u32 TDNestCnt = 295;
constexpr u32 AttnFlags = 296;
constexpr u16 AFF_68010 = 0x0001;
constexpr u16 AFF_68020 = 0x0002;
constexpr u16 AFF_68030 = 0x0004;
constexpr u16 AFF_68040 = 0x0008;
constexpr u16 AFF_68881 = 0x0010;
constexpr u16 AFF_68882 = 0x0020;
constexpr u16 AFF_FPU40 = 0x0040;
constexpr u32 ResModules = 300;
constexpr u32 TaskTrapCode = 304;
constexpr u32 MemList = 322;
constexpr u32 ResourceList = 336;
constexpr u32 DeviceList = 350;
constexpr u32 IntrList = 364;
constexpr u32 LibList = 378;
constexpr u32 PortList = 392;
constexpr u32 TaskReady = 406;
constexpr u32 TaskWait = 420;
constexpr u32 SoftInts = 434;
// struct SoftIntList: a List and a pad word.
constexpr u32 SH_SIZE = 16;
constexpr u32 SIH_QUEUES = 5;
constexpr u32 VBlankFrequency = 530;
constexpr u32 PowerSupplyFrequency = 531;
constexpr u32 SemaphoreList = 532;
constexpr u32 KickMemPtr = 546;
constexpr u32 KickTagPtr = 550;
constexpr u32 KickCheckSum = 554;
constexpr u32 ex_EClockFrequency = 568;
constexpr u32 ex_MemHandlers = 616;  // a MinList
constexpr u32 ex_MemHandler = 628;
constexpr u32 SYSBASESIZE = 632;

// struct MemHeader and struct MemChunk
constexpr u32 MH_ATTRIBUTES = 14;
constexpr u32 MH_FIRST = 16;
constexpr u32 MH_LOWER = 20;
constexpr u32 MH_UPPER = 24;
constexpr u32 MH_FREE = 28;
constexpr u32 MH_SIZE = 32;
constexpr u32 MC_NEXT = 0;
constexpr u32 MC_BYTES = 4;
constexpr u32 MC_SIZE = 8;

// struct MemList and struct MemEntry
constexpr u32 ML_NUMENTRIES = 14;
constexpr u32 ML_ME = 16;
constexpr u32 ME_ADDR = 0;  // ME_REQS before the entry is allocated
constexpr u32 ME_LENGTH = 4;
constexpr u32 ME_SIZE = 8;

constexpr u32 MEMF_ANY = 0;
constexpr u32 MEMF_PUBLIC = 1u << 0;
constexpr u32 MEMF_CHIP = 1u << 1;
constexpr u32 MEMF_FAST = 1u << 2;
constexpr u32 MEMF_CLEAR = 1u << 16;
constexpr u32 MEMF_LARGEST = 1u << 17;
constexpr u32 MEMF_REVERSE = 1u << 18;
constexpr u32 MEMF_TOTAL = 1u << 19;
constexpr u32 MEMF_NO_EXPUNGE = 1u << 31;

// struct MemHandlerData, which a low memory handler gets in A0, and what
// the handler answers in D0.
constexpr u32 memh_RequestSize = 0;
constexpr u32 memh_RequestFlags = 4;
constexpr u32 memh_Flags = 8;
constexpr u32 memh_SIZEOF = 12;
constexpr u32 MEMHF_RECYCLE = 1u << 0;
constexpr u32 MEM_DID_NOTHING = 0;
constexpr u32 MEM_ALL_DONE = 0xFFFFFFFF;
constexpr u32 MEM_TRY_AGAIN = 1;

// struct Resident
constexpr u32 RT_MATCHWORD = 0;
constexpr u32 RT_MATCHTAG = 2;
constexpr u32 RT_ENDSKIP = 6;
constexpr u32 RT_FLAGS = 10;
constexpr u32 RT_VERSION = 11;
constexpr u32 RT_TYPE = 12;
constexpr u32 RT_PRI = 13;
constexpr u32 RT_NAME = 14;
constexpr u32 RT_IDSTRING = 18;
constexpr u32 RT_INIT = 22;
constexpr u32 RT_SIZE = 26;
constexpr u16 RTC_MATCHWORD = 0x4AFC;
constexpr u8 RTF_AUTOINIT = 0x80;

// struct Task
constexpr u32 TC_STATE = 15;
constexpr u32 TC_IDNESTCNT = 16;
constexpr u32 TC_TDNESTCNT = 17;
constexpr u32 TC_SIGALLOC = 18;
constexpr u32 TC_SIGWAIT = 22;
constexpr u32 TC_SIGRECVD = 26;
constexpr u32 TC_TRAPALLOC = 34;
constexpr u32 TC_TRAPABLE = 36;
constexpr u32 TC_TRAPCODE = 50;
constexpr u32 TC_SPREG = 54;
constexpr u32 TC_SPLOWER = 58;
constexpr u32 TC_SPUPPER = 62;
constexpr u32 TC_SIZE = 92;

// StackSwapStruct
constexpr u32 STK_LOWER = 0;
constexpr u32 STK_UPPER = 4;
constexpr u32 STK_POINTER = 8;

// The traps every task has allocated from the start: trap 15.
constexpr u16 SYS_TRAPALLOC = 0x8000;

constexpr u8 TS_RUN = 2;
constexpr u8 TS_READY = 3;
constexpr u8 TS_WAIT = 4;
constexpr u8 TS_REMOVED = 6;

constexpr u32 SIGBREAKF_CTRL_C = 1u << 12;
// The signal the system's own code may use for one wait at a time.
constexpr u32 SIGF_SINGLE = 1u << 4;

// struct SignalSemaphore
constexpr u32 SS_NESTCOUNT = 14;
constexpr u32 SS_WAITQUEUE = 16;
constexpr u32 SS_MULTIPLELINK = 28;
constexpr u32 SS_OWNER = 40;
constexpr u32 SS_QUEUECOUNT = 44;
constexpr u32 SS_SIZE = 46;

// struct MsgPort and struct Message
constexpr u32 mp_Flags = 14;
constexpr u32 mp_SigBit = 15;
constexpr u32 mp_SigTask = 16;
constexpr u32 mp_MsgList = 20;
constexpr u32 MP_SIZE = 34;

constexpr u8 PA_SIGNAL = 0;
constexpr u8 PA_SOFTINT = 1;
constexpr u8 PA_IGNORE = 2;

constexpr u32 mn_ReplyPort = 14;
constexpr u32 mn_Length = 18;
constexpr u32 MN_SIZE = 20;

// struct SemaphoreMessage, a Message with the semaphore after it; its ln_Name
// says whether the bid is for shared use
constexpr u32 ssm_Semaphore = 20;
constexpr u32 SM_SHARED = 1;

// struct IORequest and struct IOStdReq
constexpr u32 io_Device = 20;
constexpr u32 io_Unit = 24;
constexpr u32 io_Command = 28;
constexpr u32 io_Flags = 30;
constexpr u32 io_Error = 31;
constexpr u32 IO_SIZE = 32;

constexpr u32 io_Actual = 32;
constexpr u32 io_Length = 36;
constexpr u32 io_Data = 40;
constexpr u32 io_Offset = 44;
constexpr u32 IOSTD_SIZE = 48;

constexpr u8 IOF_QUICK = 1;

constexpr u16 CMD_INVALID = 0;
constexpr u16 CMD_RESET = 1;
constexpr u16 CMD_READ = 2;
constexpr u16 CMD_WRITE = 3;
constexpr u16 CMD_UPDATE = 4;
constexpr u16 CMD_CLEAR = 5;
constexpr u16 CMD_STOP = 6;
constexpr u16 CMD_START = 7;
constexpr u16 CMD_FLUSH = 8;
constexpr u16 CMD_NONSTD = 9;

constexpr i8 IOERR_OPENFAIL = -1;
constexpr i8 IOERR_ABORTED = -2;
constexpr i8 IOERR_NOCMD = -3;
constexpr i8 IOERR_BADLENGTH = -4;
constexpr i8 IOERR_BADADDRESS = -5;

// Node types
constexpr u8 NT_TASK = 1;
constexpr u8 NT_INTERRUPT = 2;
constexpr u8 NT_DEVICE = 3;
constexpr u8 NT_MSGPORT = 4;
constexpr u8 NT_MESSAGE = 5;
constexpr u8 NT_FREEMSG = 6;
constexpr u8 NT_REPLYMSG = 7;
constexpr u8 NT_RESOURCE = 8;
constexpr u8 NT_LIBRARY = 9;
constexpr u8 NT_MEMORY = 10;
constexpr u8 NT_SOFTINT = 11;
constexpr u8 NT_SIGNALSEM = 15;

}

// Host context-switch and idle interface supplied by the kernel (or a fake
// in unit tests).
//
// A host of several processors gives the lock and every service after it, and
// has to be set before init, which the processor numbered 0 calls: from then
// on it holds the lock, as every processor does while it runs the system's
// own code, and the others call enter_core. A host without the lock is one
// processor, and the services after it are not used.
struct TaskHost {
    // Processor n's own stack, no task's, is the context kCoreContext + n; a
    // task's is numbered as its slot.
    static constexpr u32 kCoreContext = hombre::kCoreContext;

    // Creates a host context that will call Exec::task_main(id) when first
    // switched to. False when no stack can be had.
    bool (*create)(void* ctx, u32 id) = nullptr;
    // Saves the running host context of `from` and resumes `to`. A processor's
    // own is the one it called enter_core on, and for processor 0, which
    // calls none, one that create makes during init.
    void (*switch_to)(void* ctx, u32 from, u32 to) = nullptr;
    // Frees the context of a removed task that no processor runs or stands on.
    void (*destroy)(void* ctx, u32 id) = nullptr;
    // True once per time slice of the calling processor (take_need_resched).
    // The tick that sets it also calls Jit::request_resched for its
    // processor, which has the preempt hook ask.
    bool (*slice_over)(void* ctx) = nullptr;
    // Polls input and flushes the display without halting; called at slice
    // end. With several processors every one calls it, holding the lock, also
    // before it halts: it polls devices on processor 0 only. On a processor's
    // own stack no task is current when it does.
    void (*poll)(void* ctx) = nullptr;
    // Polls input and halts until the next interrupt; called while no
    // task can run. False when nothing can ever wake a waiter (no
    // keyboard). Not used with several processors.
    bool (*idle)(void* ctx) = nullptr;
    // Monotonic microseconds since boot, or null when no clock is wired.
    u64 (*now_us)(void* ctx) = nullptr;
    void* ctx = nullptr;
    // Lets one processor at a time into the system's own code.
    LibraryLock<>* lock = nullptr;
    // The calling processor, below core_count.
    u32 (*core)(void* ctx) = nullptr;
    // How many processors run tasks, numbered from 0. It does not grow once
    // init has been called.
    u32 (*core_count)(void* ctx) = nullptr;
    // Interrupts another processor, which ends its halt.
    void (*kick)(void* ctx, u32 core) = nullptr;
    // Halts the calling processor until an interrupt, such as a kick or its
    // timer tick, with interrupts on. Returns at once, without halting, once
    // *kicks differs from seen: it looks with interrupts off and halts with
    // no interrupt in between (cli, look, sti and hlt). False when no input
    // can ever come that would wake a task, as idle answers.
    bool (*halt)(void* ctx, const u32* kicks, u32 seen) = nullptr;
    // Executes a serializing instruction.
    void (*serialize)(void* ctx) = nullptr;
    // One turn of a wait for another processor, such as for the lock.
    void (*relax)(void* ctx) = nullptr;
    // Slows the calling processor's timer tick, for halts that only a kick is
    // to end, and gives it the normal rate again before the processor goes on
    // to anything else. Optional.
    void (*slow_tick)(void* ctx, bool slow) = nullptr;
    // Halts the calling processor, which waits for the lock and is noted with
    // it, until an interrupt, such as the kick of the release that names it or
    // its timer tick. Returns at once, without halting, once the lock has it
    // noted no more: it looks with interrupts off and halts with no interrupt
    // in between. Where interrupts are off as it is called, it does not halt.
    // Optional: without it a processor that waits for the lock looks on.
    void (*park)(void* ctx, u32 core) = nullptr;
    // Reports the processors that did not leave translated code in time while
    // the caller waited for them by now_us. It is meant to end the machine.
    // Optional: without it, or without now_us, the wait has no limit.
    void (*no_answer)(void* ctx, const CoreSet& cores) = nullptr;
    // Makes room for what the host keeps of task id, before the task is made:
    // false when there is no memory for it. Optional.
    bool (*reserve)(void* ctx, u32 id) = nullptr;
    // Looks after what goes on while the calling processor's task holds
    // Forbid, at its slice end, in place of poll: the sound, which plays on
    // as Paula's DMA and audio.device's interrupts do. Holding the lock.
    // Optional.
    void (*forbidden_poll)(void* ctx) = nullptr;
    // Whether the first processor may slow its tick to the idle rate before
    // this halt, all_idle true when every processor waits: nothing may need
    // the tick sooner. Asked with the lock held, by the first processor
    // alone. Optional.
    bool (*may_slow_first)(void* ctx, bool all_idle) = nullptr;
};

// What the watch on a long Forbid asks the kernel, which knows the windows
// and the devices (see Exec::set_forbid_watch).
struct ForbidWatch {
    // Whether a gadget in one of the task's windows is held pressed.
    bool (*gadget_pressed)(void* ctx, u32 task_addr) = nullptr;
    // Whether pointer input waits that the devices' poll has not read.
    bool (*input_waiting)(void* ctx) = nullptr;
    void* ctx = nullptr;
};

// A list a task's own Forbid waits for while another task writes it, as the
// DOS list (see Exec::add_forbid_gate).
struct ForbidGate {
    // What the log names the list by.
    const char* list = nullptr;
    // Writes the semaphores that guard the list to out, at most max of them:
    // how many it wrote.
    u32 (*semaphores)(void* ctx, u32* out, u32 max) = nullptr;
    void* ctx = nullptr;
};

// Called at slice end, yield points, and before idling in Wait/Delay to
// complete due timer requests.
struct TimerHook {
    void (*expire)(void* ctx, u64 now_us) = nullptr;
    bool (*has_pending)(void* ctx) = nullptr;
    void* ctx = nullptr;
    // The earliest moment a request of the device waits for, ~0 for none.
    u64 (*next_due_us)(void* ctx) = nullptr;
};

// Loads a file the way dos LoadSeg does and hands back its seglist BPTR.
// The segments must come from Exec::alloc, so that exec can free them.
struct SegmentLoader {
    bool (*load)(void* ctx, const char* path, u32& seglist_bptr);
    void* ctx;
};

// A built-in library OpenLibrary offers under leaf, whatever the case of
// the name asked for and whatever path is before it. Its disk copy is
// LIBS:<dir><leaf> (dir empty or ending in '/'), the same file however the
// first open names it; that copy is used instead when its resident has a
// higher version, is named leaf, starts and opens. Otherwise make builds
// the library, adds it to LibList under leaf and returns its base, or
// returns 0. A disk copy that is not named leaf or does not open is not
// tried again.
struct LibraryProvider {
    const char* leaf;
    u16 version;
    u32 (*make)(void* ctx);
    void* ctx;
    const char* dir = nullptr;
};

// Runs while Wait or WaitPort blocks with no wanted signal pending. False
// stops the wait.
struct IdleHook {
    bool (*poll)(void* ctx);
    void* ctx;
};

// Called by PutMsg before it queues a message. True means the host took
// the message, as a file system handler takes a DOS packet.
struct MessageHook {
    bool (*take)(void* ctx, u32 port, u32 message);
    void* ctx;
};

// What the system monitor may ask: of a task, or, with several processors,
// that only the first one or all of them run tasks.
enum class Rescue : u8 { None, Suspend, Resume, End, OneCore, AllCores };

// What an attempt at a semaphore for Hombre's own code came to. Open means
// no task runs that could hold it, and none does: nothing was taken, and
// there is nothing to give back.
enum class SemaphoreTake : u8 { Busy, Held, Open };

// A task the scheduler holds, as the system monitor reports it.
struct TaskInfo {
    u32 task_addr = 0;
    char name[32]{};
    TaskState state = TaskState::Free;
    i8 priority = 0;
    bool forbid = false;
    bool disable = false;
    bool suspended = false;
    // The processor that runs it and the one it last ran on, -1 for none.
    i32 core = -1;
    i32 last_core = -1;
};

// What ended a wait_native.
struct NativeWait {
    u32 signals = 0;  // those of the mask that are pending
    bool woken = false;
    bool timed_out = false;
};

// Where text formatted for Hombre goes, a character at a time: any object
// whose put(c) returns false to stop.
class FormatSink {
public:
    template <typename Out>
    explicit FormatSink(Out& out)
        : out_(&out), put_([](void* o, u32 c) { return static_cast<Out*>(o)->put(c); }) {}

    bool put(u32 c) { return put_(out_, c); }

private:
    void* out_;
    bool (*put_)(void* out, u32 c);
};

class Exec {
public:
    // Builds ExecBase and exec's memory list in guest memory, stores the
    // ExecBase address at guest address 4 and registers exec's natives with
    // the machine's Jit, which must be initialised. The free memory is
    // [free_start, fast_end): chip memory up to chip_end, and from there fast
    // memory, which is left out when fast_end equals chip_end. Chip memory
    // leaves the hardware's addresses out, and then is two regions. Fast
    // memory is not split: with hardware it must lie above those addresses.
    // The free memory must lie above the Jit stubs (0x408) and inside guest
    // memory. False if it does not, or if it is too small.
    // helper: sets Hombre up
    bool init(m68k::Machine& m, u32 free_start, u32 chip_end, u32 fast_end);
    // For a program that takes the memory MemList names as its own, from a
    // region's header on, as one from a boot block may: moves the header of
    // the region that holds ExecBase past what is allocated in it, so that
    // MemList names only the free memory at its end. What lies below stays
    // allocated, can be freed and is allocated from after the other
    // regions. Nothing happens with ExecBase in chip memory.
    // helper: sets a boot block's program up
    void hide_system_memory();

    u32 exec_base() const { return base_; }  // helper: reads exec's state

    // The bytes no allocation holds in the regions whose attributes contain
    // every MEMF_PUBLIC, MEMF_CHIP and MEMF_FAST bit of attributes; all free
    // memory for MEMF_ANY, as a title bar reports it.
    u32 free_bytes(u32 attributes = ndk::MEMF_ANY) const;  // helper: the monitor's figure

    // The bytes of the regions whose attributes contain every memory-type
    // bit of attributes, headers included, as free_bytes selects them.
    u32 total_bytes(u32 attributes = ndk::MEMF_ANY) const;  // helper: the monitor's figure

    // exec's own allocation, which no patch sees: for what Hombre keeps
    // that no library function hands out, such as the stubs of patches.
    // Library code allocates through alloc_mem and free_mem.
    // helper: exec's own memory
    u32 raw_alloc(u32 bytes, u32 flags) { return alloc(bytes, flags); }
    void raw_free(u32 addr, u32 bytes) { free(addr, bytes); }  // helper: exec's own memory

    // The attributes of the region that holds addr, 0 if none does.
    u32 type_of_mem(u32 addr);  // gate: TypeOfMem

    // AddResource: puts the resource node at node on ResourceList by its
    // priority, as AddResource does.
    void add_resource(u32 node);  // gate: AddResource

    // Creates a native library and adds it to the library list. Vector n
    // (at base - 6 * n) is [0xA000 | id][0x4E75] and calls fns[n - 1].fn
    // with ctx. Where fns[n - 1].fn is null, the Open, Close, Expunge and
    // reserved vectors (1 to 4) get exec's own, which count the opens in
    // lib_OpenCnt, and any other vector ends the run as unimplemented.
    // The name is copied into guest memory, but it and the vector names
    // are also kept as pointers for the log, so they must stay valid. The
    // positive part of the base is pos_size bytes (at least LIB_SIZE, at
    // most 0xFFFF), cleared, for a library with fields past the Library
    // node; the name follows it. Returns the library base, 0 on failure.
    // slots, when given, receive the count vectors, for the library's gates.
    // helper: builds a native library
    u32 make_native_library(const char* name, u16 version, const NativeVector* fns, u32 count,
                            void* ctx = nullptr, u32 pos_size = ndk::LIB_SIZE,
                            FunctionSlot* slots = nullptr);

    // Like make_native_library, but sets LN_TYPE = NT_DEVICE and enqueues on
    // ExecBase->DeviceList.
    // helper: builds a native library
    u32 make_native_device(const char* name, u16 version, const NativeVector* fns, u32 count,
                           void* ctx = nullptr, u32 pos_size = ndk::LIB_SIZE,
                           FunctionSlot* slots = nullptr);

    // Like make_native_library, but sets LN_TYPE = NT_RESOURCE and enqueues
    // on ExecBase->ResourceList, where OpenResource finds it.
    // helper: builds a native library
    u32 make_native_resource(const char* name, u16 version, const NativeVector* fns, u32 count,
                             void* ctx = nullptr, u32 pos_size = ndk::LIB_SIZE,
                             FunctionSlot* slots = nullptr);

    // OpenLibrary of a library not in the list asks this for LIBS:<name>.
    // It may be set before init and is kept across it.
    // helper: sets Hombre up
    void set_segment_loader(const SegmentLoader& loader) { loader_ = loader; }

    // Registers a built-in library offered whenever OpenLibrary is asked for
    // its leaf and the library is not yet in the list. They are forgotten
    // on init. False where there is no memory.
    bool add_library_provider(const LibraryProvider& provider);  // helper: sets Hombre up

    // Puts the resident tag of a ROM module at tag on the ResModules array
    // and remembers [tag, rt_EndSkip) as ROM code. Up to kMaxRomResidents
    // are kept; reset on init. False, with one line in the log, when the
    // tag is not valid or the room is used up.
    // helper: sets Hombre up
    bool add_rom_resident(u32 tag);

    // Whether addr lies in the code of a ROM resident add_rom_resident
    // kept.
    // helper: reads exec's state
    bool in_rom_resident(u32 addr) const;

    // Opens and closes a library as the OpenLibrary and CloseLibrary vectors
    // do, for C++ code running in a native of a task.
    u32 open_library(const char* name, u16 version);  // gate: OpenLibrary
    void close_library(u32 base);                      // gate: CloseLibrary

    // Calls the function at vector lvo (n of LVO -n) of the library at base
    // with the registers of args, as 68000 code calls it: a native vector
    // straight from C++, which counts as one level of nesting, any other,
    // one SetFunction replaced too, as a nested run of 68000 code. Every
    // register is left as it was. True with the function's D0 in d0. False
    // when the running task's 68000 code has already ended, when the run
    // ends inside the function, when a 68000 function nests too deep (which
    // ends the run), or, with the run going on, when a native one would.
    // 68000 code that runs without end ends the run too, except with endless:
    // for what the user takes as long over as he likes, in his program's task.
    // helper: the patch machinery
    bool call_library(u32 base, u32 lvo, const LibraryCall& args, u32& d0,
                      bool endless = false);

    // Wait and WaitPort call this while no wanted signal is pending. It may
    // be set before init and is kept across it.
    void set_idle_hook(const IdleHook& hook) { idle_ = hook; }  // helper: sets Hombre up

    // True when a patch record names a function in [lo, hi), put on a library
    // vector or replaced on one: such code stays loaded.
    bool function_set_within(u32 lo, u32 hi) const;  // helper: reads exec's state

    // Puts function on the vector at vec of the library at lib, as SetFunction
    // does. The vector's stub puts the native call it stands for back.
    void write_vector(u32 lib, u32 vec, u32 function);  // helper: the patch machinery

    // The stub standing for the native function of the vector at vec; 0 when
    // SetFunction never replaced it.
    u32 vector_stub(u32 vec) const;  // helper: reads exec's state

    u32 patch_records() const { return patches_.size(); }  // helper: reads exec's state

    // Whether the vector of slot no longer holds what it was made with.
    bool patched(const FunctionSlot& slot) const {  // helper: the patch machinery
        u32 now = 0;
        return slot.vector != 0 && m_->mem.read32(slot.vector, now) && now != slot.original;
    }

    // Calls the vector of a patched function of the library at base, for its
    // gate. When the call is refused, the gate runs its own code instead.
    // helper: the patch machinery
    CallResult call_patched(const FunctionSlot& slot, const FunctionDef& f, u32 base,
                            const LibraryCall& regs);

    // exec's memory functions, for Hombre's own calls: each runs the patch
    // on its vector when there is one.
    u32 alloc_mem(u32 bytes, u32 flags);    // gate: AllocMem
    bool free_mem(u32 addr, u32 bytes);     // gate: FreeMem, false when refused
    u32 alloc_abs(u32 bytes, u32 location);  // gate: AllocAbs
    u32 allocate_in(u32 header, u32 bytes);  // gate: Allocate
    void deallocate_in(u32 header, u32 memory, u32 bytes);  // gate: Deallocate
    u32 avail_mem(u32 flags);               // gate: AvailMem
    u32 alloc_vec(u32 bytes, u32 flags);    // gate: AllocVec
    void free_vec(u32 addr);                // gate: FreeVec
    u32 create_pool(u32 flags, u32 puddle, u32 thresh);  // gate: CreatePool
    void delete_pool(u32 pool);                          // gate: DeletePool
    u32 alloc_pooled(u32 pool, u32 bytes);               // gate: AllocPooled
    void free_pooled(u32 pool, u32 memory, u32 bytes);   // gate: FreePooled
    u32 alloc_trap(u32 number);             // gate: AllocTrap
    void free_trap(u32 number);             // gate: FreeTrap
    u32 alloc_entry(u32 list);              // gate: AllocEntry
    void free_entry(u32 list);              // gate: FreeEntry

    // Formats the string at format for Hombre's own calls as RawDoFmt does,
    // the arguments taken from the stream at data, which is left where the
    // function left it. A patch on RawDoFmt, as locale.library puts there to
    // group the digits of %lU, does the formatting. The closing NUL is not
    // passed on. False when out stopped, the format did or the patch failed.
    // gate: RawDoFmt
    bool format_text(native::Bus& b, u32 format, u32& data, FormatSink out);

    // Puts an x86-64 patch on a function, for abi/hombre_patch.h.
    // helper: the patch machinery
    i32 install_patch(const HombrePatchDesc& d, u32& handle, u32& old_fn);
    i32 remove_patch(u32 handle);  // helper: the patch machinery
    // A patch's calls: of the function it replaced, and of any function
    // through its vector.
    // helper: the patch machinery
    i32 patch_call_old(const NativePatch& patch, u32 outside, HombreRegs& regs);
    i32 patch_call(u32 library, i32 offset, HombreRegs& regs);  // helper: the patch machinery
    // The base of the open library of the name, 0 without one.
    u32 library_base(const char* name);  // helper: reads exec's state
    // Host access to the length bytes of guest memory at addr, else null.
    uint8_t* guest_pointer(u32 addr, u32 length);  // helper: reads exec's state

    // How often a patched function ran its own code for the reason.
    // helper: reads exec's state
    u32 patch_bypasses(Bypass why) const { return bypasses_[static_cast<u32>(why)]; }

    // PutMsg offers each message to this hook first. Kept across init.
    // helper: sets Hombre up
    void set_message_hook(const MessageHook& hook) { message_hook_ = hook; }

    // Supplies the host context-switch and timer callbacks. Kept across init.
    void set_task_host(const TaskHost& host) { task_host_ = host; }  // helper: sets Hombre up

    // Gives exec the machine's private memory, a program holding at most
    // limit_units of it; a host without take_block turns it off. What the
    // old host gave goes back to it first.
    void set_private_host(const PrivateHost& host, u32 limit_units);  // helper: sets Hombre up

    // Gives exec the kernel's figures of the memory past the guest. Kept
    // across init.
    // helper: sets Hombre up
    void set_high_figures_source(const HighFiguresSource& source) { high_source_ = source; }

    // The memory past the guest: what the source reads, and the private
    // memory every program holds. All 0 without a source and private memory.
    // helper: Hombre's memory figures
    HighFigures high_figures() const;

    // What PrivateInfo would fill in for the running task, in units; false
    // where it would return 0.
    // helper: Hombre's memory figures
    bool private_figures(PrivateFigures& out) const;

    // Asks ten times for 0x7FFFFFF0 bytes of MEMF_PUBLIC memory, through the
    // AllocMem gate and the memory handlers, as Avail's FLUSH does, and frees
    // anything it gets.
    // helper: the Avail command
    void flush_memory();

    static constexpr u32 kMaxTimerHooks = 16;

    // Registers a timer hook, called at slice end, yield points, and before
    // idling. Up to kMaxTimerHooks devices can have one; a hook with the same
    // context as a registered one replaces it. False when the list is full.
    // Reset on init.
    bool add_timer_hook(const TimerHook& hook);  // helper: sets Hombre up

    // Same as add_timer_hook, for callers that register a single hook.
    // helper: sets Hombre up
    bool set_timer_hook(const TimerHook& hook) { return add_timer_hook(hook); }

    // Registers a hook called with each task exec removes, so that a device
    // can drop the requests that task issued. Up to kMaxTimerHooks hooks are
    // kept; one with the same function and context as a registered one is not
    // added twice. False when the list is full. Reset on init.
    // helper: sets Hombre up
    bool add_timer_drop_hook(void (*hook)(void* ctx, u32 task), void* ctx);

    // Same as add_timer_drop_hook, for callers that register a single hook.
    // helper: sets Hombre up
    bool set_timer_drop_hook(void (*hook)(void* ctx, u32 task), void* ctx) {
        return add_timer_drop_hook(hook, ctx);
    }

    // Entry point for newly created host task contexts.
    void task_main(u32 id);  // helper: scheduler internals

    // Runs tasks on a processor other than the first, with several of them:
    // the processor calls it once, without the lock, on a stack of its own,
    // which no task runs on. It halts there until it may take a task, and
    // switches to it; it is back there whenever its task is removed and it
    // may take no other. A host whose switch_to returns gets control back
    // with the lock held and the processor on that task.
    void enter_core();  // helper: scheduler internals

    // Waits for an interrupt, as the kernel does for a key, with several
    // processors: the lock is dropped meanwhile, and the running task stays
    // this processor's, which goes on with it afterwards. A task removed
    // meanwhile runs no further. False, and nothing done, with one processor.
    bool idle_unlocked();  // helper: scheduler internals

    // Whether init was given several processors.
    bool multiprocessor() const { return multi_; }  // helper: reads exec's state

    // How many processors may run tasks, 1 without several. Asked without the
    // lock as well.
    u32 cores() const;  // helper: the monitor's figure

    // Whether only the first of several processors is given tasks.
    // helper: reads exec's state
    bool one_core() const { return multi_ && sched_.core_limit() == 1; }

    // Keeps the task at task_addr, 0 for none, off the first processor
    // while others take tasks too, for a program that the work of that
    // processor's own interrupts would hold up. Safe from an interrupt: it
    // takes effect at the next look of a processor that runs a task's code,
    // which the caller brings on with a resched of the one that runs it.
    // helper: scheduler internals
    void keep_off_first_core(u32 task_addr) {
        __atomic_store_n(&off_first_wanted_, task_addr, __ATOMIC_RELEASE);
    }
    // Keeps exec's interrupt and vertical blank tasks off the first
    // processor too while keep is true, as keep_off_first_core does, for a
    // program whose handlers poll the beam, which the work of that
    // processor's own interrupts would hold up. Safe from an interrupt.
    // helper: scheduler internals
    void keep_servers_off_first_core(bool keep) {
        __atomic_store_n(&servers_off_first_wanted_, keep ? 1u : 0u, __ATOMIC_RELEASE);
    }

    // How often processors took the lock, and what those that found it taken
    // waited. Each counter is read whole, but not all of them at one moment,
    // so that an interrupt may ask without the lock.
    struct LockStats {
        u64 takes = 0;
        u64 waits = 0;
        u64 waited_us = 0;
        u64 longest_us = 0;
    };
    LockStats lock_stats() const;  // helper: the monitor's figure

    // Whether the processor waits for the lock, so that it runs no task
    // meanwhile. Asked without the lock.
    bool waits_for_lock(u32 core) const;  // helper: the monitor's figure

    // Whether another processor removed the running task and this is a call of
    // the task's own code, not of the scheduler's on its stack. It is then left
    // for good before the call writes anything, as its memory may be someone
    // else's, and what the removal cleaned up is not to be touched. The calls
    // of exec that signal or change tasks ask this first; code that goes on
    // after a run of 68000 code asks it there. Comes back only from a host
    // whose switch returns, with the task's run ended.
    bool leave_if_removed();  // helper: scheduler internals

    // Yields from the boot task when another task is Ready and scheduling is
    // permitted.
    void yield_if_ready();  // helper: scheduler internals

    // Yields from inside a native call when another task is Ready and
    // scheduling is permitted, returning true after switching back or false
    // when no switch took place. With several processors one that waits for
    // the lock is let in first, whether a switch follows or not, as long as
    // this one keeps none out. Under the same terms the devices are polled
    // once the time slice has ended, so a task the poll wakes is switched to.
    bool yield_in_native();  // helper: scheduler internals

    // Removes and reaps every non-detached task the boot task created, and
    // their non-detached descendants, and clears their semaphore wait queue
    // entries. One another processor runs or stands on is reaped once that
    // one leaves it; away from the boot task, with several processors, it is
    // woken to take over on its own.
    void end_child_tasks();  // helper: scheduler internals

    // Removes and reaps every non-detached task whose parent is the task at
    // parent, and their non-detached descendants, logging each as ended.
    void end_tasks_of(u32 parent);  // helper: scheduler internals

    // Marks every live task whose parent is the task at parent detached, so
    // that it outlives its parent: end_tasks_of and end_child_tasks leave it.
    // The program the parent started is marked detached too.
    void detach_tasks_of(u32 parent);  // helper: scheduler internals

    // Puts the task's nest counts back to -1 (0xFF), clears its received
    // signals and gives it all signals back. ExecBase gets the nest counts
    // when the task is the running one.
    void reset_task_state(u32 task);  // helper: scheduler internals

    // Resets TDNestCnt and IDNestCnt to -1 (0xFF) in ExecBase, the host
    // context, and the boot task's Task structure.
    void reset_nest_counts();  // helper: scheduler internals

    // Counts one nested call into 68000 code against the same limit as the
    // translator's own calls. False, logged, when the limit is reached.
    bool enter_nested_run();  // helper: scheduler internals

    // Gives back a count enter_nested_run took.
    void leave_nested_run();  // helper: scheduler internals

    // Whether the run of a program a native starts may be open (see
    // Jit::call_guest): preempted and, with several processors, run without
    // the lock as its caller's code is. Not under Forbid or Disable, in a
    // library's code, a patch run from C++, a poll, a timer expiry or the
    // scheduler, nor where no task may wait.
    bool may_open_run() const;  // helper: scheduler internals

    const Scheduler& scheduler() const { return sched_; }  // helper: reads exec's state

    // Fills out with the task in scheduler slot when it is Ready, Running or
    // Waiting: its address, name, state, priority and whether it holds Forbid
    // and Disable. Reads only, for the system monitor, which asks from an
    // interrupt, also while a processor changes what is read; the answer may
    // then be half changed. False otherwise.
    bool task_info(u32 slot, TaskInfo& out) const;  // helper: reads exec's state

    // The scheduler slots there have been, which task_info answers for. As
    // task_info, for the system monitor.
    u32 task_slots() const { return sched_.size(); }  // helper: reads exec's state

    // True while the running task holds Forbid or Disable, so code that must
    // not run in the middle of a file system operation waits.
    bool forbidden() const;  // helper: reads exec's state

    // The 68000 registers of the task in slot, live for the running one and
    // as saved for another, and the native it is in, null outside one. Reads
    // only; false for a slot without a task.
    // helper: reads exec's state
    bool task_context(u32 slot, m68k::CpuState& cpu, const char*& native) const;

    // Asks that the task in slot, if it is still task_addr, be suspended,
    // resumed or ended, or, naming no task, that from then on the first
    // processor alone run tasks, or all of them. Every other one leaves its
    // task to the first as soon as another could take its place there: not
    // under Forbid or Disable, which keep that task the only one that runs,
    // and not between the blocks of a patch run. Only remembers the request,
    // in place of one still waiting, so an interrupt may call it at any time;
    // run_rescue carries it out before the next block of 68000 code,
    // and whatever polls in normal context calls it too. Suspending the
    // running task takes effect at its next block in an open run (see
    // Jit::call_guest), under Forbid too; ending it ends its 68000 code with
    // Stopped. Ending a shell or the boot task stops only the command it runs;
    // one at its prompt is ended through set_end_hook. Any other task is
    // removed, a damaged one too. With several processors any carries it out,
    // the others paused, but for an End of the code of a task another halts
    // on: that is left to its processor, unless a newer request has come
    // meanwhile.
    void request_rescue(Rescue op, u32 slot, u32 task_addr);  // helper: scheduler internals
    void run_rescue();  // helper: scheduler internals

    // Where an interrupt keeps its requests when it keeps more than the one
    // request_rescue remembers: while none waits, run_rescue calls take, with
    // the lock held, which hands the next on through request_rescue. Whoever
    // queues one raises the translator's attention, so that run_rescue comes
    // soon. Kept across init.
    // helper: sets Hombre up
    void set_rescue_source(void (*take)(void* ctx), void* ctx) {
        rescue_source_ = take;
        rescue_source_ctx_ = ctx;
    }

    // Restarts the machine soon, for ColdReboot. Kept across init.
    // helper: sets Hombre up
    void set_cold_reboot(void (*reboot)()) { cold_reboot_ = reboot; }

    // Asked by an End of the boot task, a shell or the Workbench when it
    // runs no 68000 code: true when the task's owner takes it as a request
    // to end, as a shell's EndCLI. Kept across init.
    void set_end_hook(bool (*hook)(void* ctx, u32 task), void* ctx) {  // helper: sets Hombre up
        end_hook_ = hook;
        end_hook_ctx_ = ctx;
    }

    // Unlike AmigaOS, a task's Forbid is ended when the task has held it
    // for more than kForbidWatchUs without leaving it (a Permit to -1, a
    // Wait or a switch away starts the clock again), a gadget of one of its
    // windows is held pressed and pointer input waits that the poll cannot
    // read while the Forbid lasts: a program that spins on its gadget under
    // Forbid would otherwise never see the release. Without both hooks
    // nothing is watched. Kept across init.
    void set_forbid_watch(const ForbidWatch& watch) {  // helper: sets Hombre up
        forbid_watch_ = watch;
    }
    static constexpr u64 kForbidWatchUs = 2000000;

    // With several processors, a task's own Forbid that is to keep the
    // others out (the first, with interrupts on and no library code run as
    // under Forbid) first waits while another task that can go on holds a
    // semaphore of a gated list exclusively: on AmigaOS the call that locks
    // such a list for writing forbids as well, which here would stop every
    // processor for as long as the list is held. The wait is without the
    // lock, so the writer can let go, and lasts at most kForbidGateUs, after
    // which the Forbid takes effect anyway and the log names the writer
    // once; later Forbids wait for that writer again only once it let go
    // of the list. Only the time with the lock free counts. The last look
    // is under the hold of the lock that every call taking a semaphore
    // needs, and the release of the list kicks the halt that follows, as
    // does the next timer tick at the latest. Each list only delays the
    // Forbid, never another list's locks. A writer that waits, or is
    // suspended, keeps no Forbid back: it changes nothing until it runs
    // again, which the Forbid keeps it from. With tasks on one processor
    // alone a writer that is Ready can go on there only: the Forbid hands
    // it the processor, which it keeps from every task until it lets go,
    // within the same kForbidGateUs; without a Forbid that waits it keeps
    // it from the tasks of its own priority alone. Nor are waited for:
    // Disable, a library's Open, Close, Expunge and init, the code of a
    // poll and code a native runs in a closed run, as a hook, a BOOPSI
    // dispatcher or a BeginIO, which take the lock as before or keep it; a
    // Forbid taken up again after a Wait; and one taken under Disable,
    // which stays in force after the Enable. False when every place is
    // taken; a gate with the same semaphores and ctx is replaced. Init
    // forgets them all.
    bool add_forbid_gate(const ForbidGate& gate);  // helper: sets Hombre up
    void remove_forbid_gate(void* ctx);  // helper: sets Hombre up
    static constexpr u32 kForbidGates = 4;
    static constexpr u32 kGateSemaphores = 8;
    static constexpr u64 kForbidGateUs = 500000;

    // A free the guard keeps, as one inside a live screen's plane block, is
    // not given back: the object that owns the block frees it. Called with
    // the address and size of every free, before the memory list changes;
    // true keeps the block. Reset on init.
    // helper: sets Hombre up
    void set_free_guard(bool (*keep)(void* ctx, u32 addr, u32 bytes), void* ctx) {
        free_guard_ = keep;
        free_guard_ctx_ = ctx;
    }

    // The task FindTask(0) and ExecBase->ThisTask report, and whose
    // tc_SigRecvd SetSignal and Wait use. It may be set before init and is
    // kept across it. It names the boot task: with several processors, on one
    // running another task, only the boot task's record changes.
    void set_this_task(u32 task_addr);  // helper: scheduler internals

    // Makes task_addr the program that owns a boot-block machine: its
    // processor exceptions go through the 68000's vector table, and other
    // tasks keep tc_TrapCode as on a machine whose program has taken the
    // vectors; 0 for a machine whose tasks all use the table, as Kickstart's.
    void set_machine_owner(u32 task_addr);  // helper: scheduler internals
    u32 machine_owner() const { return machine_owner_; }  // helper: reads exec's state

    // Has the host polled at a slice's end even while only one task runs,
    // for a program that never waits and reads its input from the chips.
    void set_poll_alone(bool alone) { poll_alone_ = alone; }  // helper: scheduler internals

    // The running task's guest address.
    u32 this_task() const { return task_; }  // helper: reads exec's state

    // Takes a hardware interrupt of the level, 1 to 7, as a 68000 does
    // between two instructions, into the handler at the level's autovector,
    // which the program put there: the pc and SR go, taken in user mode, on
    // the task's supervisor stack, which exec gives it the first time, and
    // in supervisor mode on A7, below which there must be room on its
    // stack, and the handler runs in supervisor mode with the mask at the
    // level. False, changing nothing, while the mask holds the level off,
    // while Disable does (below level 7) and the program has not set
    // INTENA's master bit since (note_master_set), or when the vector names
    // no code or still the system's handler, which the processor never runs.
    // The program's handler returns with RTE.
    bool enter_interrupt(u32 level);  // helper: hardware for 68000 code
    // The running task's code set INTENA's master bit itself. Under Disable
    // that lets the interrupts in again, as Disable clears no more than that
    // bit, until the task's next Disable. Only the program's own handlers
    // come in: exec's servers and handlers wait for Enable. Without the lock.
    void note_master_set();  // helper: hardware for 68000 code

    // The supervisor stack a task gets at its first entry into supervisor
    // mode is as large as its stack, between this and
    // kSupervisorStackCapBytes, rounded up to 8: room for every interrupt
    // level nested with its handler's registers, and the size a boot
    // block's program runs on.
    static constexpr u32 kMinSupervisorStackBytes = 8192;
    // Supervisor code needs little: a real Amiga gives it about 6 KiB, and
    // a larger task stack does not make a larger supervisor stack.
    static constexpr u32 kSupervisorStackCapBytes = 64u << 10;
    // Stack bounds further apart than this are no stack the system gave: the
    // largest a command gets.
    static constexpr u32 kMaxSupervisorStackBytes = 16u << 20;

    // The supervisor stack exec gave the task in slot, as [lower, upper).
    // False for a task that has none.
    bool supervisor_stack_of(u32 slot, u32& lower, u32& upper) const;  // helper: reads exec's state

    // As a command the running task ran ends: a task with banked stacks
    // goes back to one A7, in user mode at level 0 on its user stack, and
    // the supervisor stack exec gave it is freed, so that the next command
    // starts as a fresh task does.
    void end_banked_stacks();  // helper: scheduler internals

    // Adds task to the scheduler, starting at init_pc; final_pc is written
    // where its final RTS returns, the exit stub when it is 0. A detached
    // task outlives the command that started it: end_child_tasks leaves it
    // running. Returns task, or 0 if it could not be started.
    u32 spawn(u32 task, u32 init_pc, u32 final_pc, bool detached);  // gate: AddTask

    // Like spawn, but task_main calls body(arg) with the task's exec state
    // (ThisTask, nest counts) set as for 68000 code, then ends the task as a
    // returned one. The task must be initialised by the caller. Returns task,
    // or 0 if it could not be started.
    // helper: scheduler internals
    u32 spawn_native(u32 task, void (*body)(void* arg), void* arg, i8 pri, bool detached);

    // Sets the bits of mask in the task's tc_SigRecvd and wakes it when it
    // waits for them; Ctrl+C also cuts a non-boot task's Delay short. An
    // address that is not a scheduled task is logged and left alone.
    void signal_task(u32 task, u32 mask);  // gate: Signal

    // The running task's signal bits: signal_num, or any with all ones.
    // All ones when the bit cannot be had.
    u32 alloc_signal(u32 signal_num);  // gate: AllocSignal
    void free_signal(u32 signal_num);  // gate: FreeSignal
    // Sets the bits of mask in the running task's signals to those of value
    // and returns the signals as they were.
    u32 set_signal(u32 value, u32 mask);  // gate: SetSignal

    // Called for every task exec removes, before the task's slot is
    // released. self is true when the task removed itself, in which case D0
    // holds its return value. Each ctx has one hook, which a later call
    // replaces and a null hook removes; kMaxTaskEndHooks contexts at most.
    static constexpr u32 kMaxTaskEndHooks = 8;
    // helper: sets Hombre up
    void set_task_end_hook(void (*hook)(void* ctx, u32 task, bool self), void* ctx);

    // Allocates and initialises a PA_SIGNAL MsgPort for the current task, or
    // returns 0 if memory or signals are exhausted.
    u32 create_port();  // gate: CreateMsgPort

    // Frees a port made by create_port or CreateMsgPort; ignores 0.
    void delete_port(u32 port);  // gate: DeleteMsgPort

    // Queues message at the tail of port and signals mp_SigTask when
    // mp_Flags is PA_SIGNAL. False if port or message is 0 or faults.
    bool post_message(u32 port, u32 message);  // gate: PutMsg

    // Removes and returns the head message of port, or 0 if it is empty.
    u32 get_message(u32 port);  // gate: GetMsg

    // Replies message to its mn_ReplyPort (or marks it NT_FREEMSG when null).
    bool reply_message(u32 message);  // gate: ReplyMsg

    // Takes message off the port it is queued on, wherever in the queue it
    // is. Nothing happens when it is on none, as once GetMsg gave it out.
    void unlink_message(u32 message);  // helper: the system's own messages

    // Replies a timer's request. A fault on the request or on its reply port
    // is logged and dropped, and the current task's run state is left alone.
    // False when the reply was not delivered.
    bool reply_timer_message(u32 message);  // gate: ReplyMsg

    // Expires any due sleeping tasks and invokes the registered timer hook.
    void expire_timers();  // helper: scheduler internals

    // True when a task is sleeping in sleep_us or the timer hook reports
    // pending requests.
    bool has_pending_timers() const;  // helper: reads exec's state

    // The earliest moment a sleeping task or a timer hook waits for, ~0 for
    // none. With the lock held.
    u64 next_deadline_us() const;  // helper: reads exec's state

    // Blocks the current task in the scheduler for at least us microseconds
    // (returns at once when us == 0 or no clock is wired, or with an exit
    // set).
    void sleep_us(u64 us);  // helper: scheduler internals

    // One sleep_us of a loop in which a native waits for what another task
    // does. An exit left from before, outside any run, does not cut it short
    // and stays. False when the loop has to give up: the run has ended, the
    // sleep set an exit, or there is no clock or no task to sleep.
    bool sleep_turn(u64 us);  // helper: scheduler internals

    // Blocks the current task until one of the signals in mask is set or us
    // microseconds have passed, whichever comes first, as a Wait with a
    // time limit. Returns the signals of mask that were set, cleared from
    // tc_SigRecvd, or 0 when the time ran out. With us == 0 or no clock
    // wired it only takes the signals already set.
    u32 wait_for(u32 mask, u64 us);  // helper: scheduler internals

    // As wait_for, for a native of the system's own that waits for what the
    // system brings, as a shell for its keys: Ctrl+C neither ends the wait nor
    // is taken, and an exit left from before, outside any run, does not cut it
    // short and stays. True once a signal of mask came or the time ran out;
    // false where the running task cannot block, or the wait ended its run.
    bool await_signals(u32 mask, u64 us);  // helper: scheduler internals

    // Sleeps the running task from inside a library call until a signal of
    // mask arrives, wake_native names the task, or us passes (~0 for no
    // limit). The signals stay pending. Ctrl+C is a signal like any other
    // here: it ends the wait only when mask has it, and it never ends the run.
    // False when the task may not wait or must leave (removed, the run
    // ended); out is then clear.
    bool wait_native(u32 mask, u64 us, NativeWait& out);  // helper: scheduler internals

    // Ends a wait_native of the task at task_addr. A task not in one finds its
    // next wait_native over at once. An address exec does not know is ignored.
    void wake_native(u32 task_addr);  // helper: scheduler internals

    // Current monotonic microseconds from TaskHost::now_us, or 0 if unset.
    u64 now_us() const {  // helper: reads exec's state
        return task_host_.now_us != nullptr ? task_host_.now_us(task_host_.ctx) : 0;
    }

    // Calls every server on the vertical blank chain once, in their order,
    // as under Disable: VERTB servers return with Z set, so none ends the
    // chain. A server that does not return is taken off it. With
    // others_out the caller keeps the other tasks out already, as a task
    // under Forbid does.
    void call_vertb_servers(bool others_out = false);  // helper: scheduler internals

    // A source of hardware interrupts whose handlers the system calls, as
    // the CIA resources' vectors: due_us says when it next has work, 0 for
    // now and ~0 for not by time alone, and serve calls the handlers of the
    // requests pending, as under Disable. A task of its own at the highest
    // priority waits for it, and a task under Forbid serves it itself, as
    // Forbid holds tasks off but not interrupts. One source; set it again
    // to replace it.
    struct InterruptSource {
        u64 (*due_us)(void* ctx) = nullptr;
        void (*serve)(void* ctx) = nullptr;
        void* ctx = nullptr;
    };
    // helper: sets Hombre up
    void set_interrupt_source(const InterruptSource& source);
    // Tells the source's task that its work may have changed: a handler was
    // added or enabled, or a request came that no time foretold, as a key.
    // From task context only.
    void wake_interrupts();  // helper: scheduler internals
    // As wake_interrupts, from code that may not hold the lock, as the
    // chips' hooks that translated code calls: the processor's attention
    // hook, which holds it, wakes the task before the next block.
    void ask_interrupts();  // helper: scheduler internals
    // Calls interrupt code as AmigaOS calls a handler: A1 is_Data, A5 the
    // code, A6 ExecBase, A0 chips, on the interrupt stack. With level 1 to
    // 6 the code runs in supervisor mode at that interrupt level, with D1
    // active, as the handler of a chip's interrupt does; with level 0 as
    // the caller's mode is. Returns how it ended; ExitReason::Returned when
    // it returned.
    // helper: scheduler internals
    m68k::ExitReason call_interrupt_code(u32 code, u32 data, u32 chips, u32 level = 0,
                                         u32 active = 0);

    // The interrupt lines of the custom chips, for the handlers that
    // SetIntVector puts in ExecBase's IntVects. Lines are INTREQ bits.
    // requests gives the lines that ask for their interrupt now, as INTENA
    // lets them through, the master bit included. due_us says when one of
    // lines next asks by time alone: 0 for now, ~0 for not by time. enter
    // does what taking the interrupt of lines does to the chips, so that a
    // handler that clears a request clears it, and gives requests as
    // they are then. writes counts the processor's writes to INTENA and
    // INTREQ. serving is told of the lines whose handlers are about to run,
    // the vertical blank's and the copper's for their server chains, and
    // then of 0 once they have returned. enable sets or clears lines in
    // INTENA and clear clears them in INTREQ, as a server chain's line goes
    // on or off and after its servers have run. Each may be called from any
    // processor.
    struct ChipLines {
        u16 (*requests)(void* ctx) = nullptr;
        u64 (*due_us)(void* ctx, u16 lines) = nullptr;
        u16 (*enter)(void* ctx, u16 lines) = nullptr;
        u32 (*writes)(void* ctx) = nullptr;
        void* ctx = nullptr;
        void (*serving)(void* ctx, u16 lines) = nullptr;
        void (*enable)(void* ctx, u16 lines, bool on) = nullptr;
        void (*clear)(void* ctx, u16 lines) = nullptr;
    };
    // helper: sets Hombre up
    void set_chip_lines(const ChipLines& lines);
    // The lines whose IntVects entry a task's SetIntVector holds with code
    // to call: the lines whose request is to wake the interrupt task.
    // Without the lock.
    u16 vector_lines() const {  // helper: reads exec's state
        return __atomic_load_n(&vector_lines_, __ATOMIC_ACQUIRE);
    }
    // How long a Disable holds the interrupts off before exec counts them
    // as held off for longer than a moment (interrupts_held_off).
    static constexpr u64 kHeldOffUs = 2000;
    // Whether a task has held the interrupts off with Disable, which keeps
    // exec from calling handlers until Enable, since kHeldOffUs or more
    // before now_us, as a program that takes the machine over does. Exec
    // and the system's tasks hold them off for a moment only, on any
    // processor, and exec calls the handlers right after; its own call of
    // them, which counts as one, does not count. It is held off since the
    // first look that found it so, after one that did not. Without the
    // lock.
    bool interrupts_held_off(u64 now_us);  // helper: reads exec's state
    // The same for a program's own handlers at the autovectors, which its
    // write of INTENA's master bit under Disable lets in (note_master_set).
    bool own_interrupts_held_off(u64 now_us);  // helper: reads exec's state
    // The lines of vector_lines whose level's autovector is the system's:
    // those whose handlers the interrupt task calls once they ask, as soon
    // as the code that runs lets it. None while a task has held the
    // interrupts off with Disable for longer than a moment at now_us
    // (interrupts_held_off), nor a line whose handler left its request,
    // until INTENA or INTREQ is written. Without the lock.
    u16 served_vector_lines(u64 now_us);  // helper: reads exec's state
    // Whether exec calls the vertical blank's servers this frame: its chain
    // holds a server and no task has held the interrupts off with Disable
    // for longer than a moment at now_us. Without the lock.
    bool calls_vertb_servers(u64 now_us);  // helper: reads exec's state
    // Takes the Interrupts SetIntVector put in IntVects for task off, for a
    // program that ended with its handlers in place: an entry that held one
    // gets the Interrupt it had before back, or the system's.
    // With the task a program started, the copper's servers in the program's
    // code go too.
    void give_back_vectors_of(u32 task);  // helper: scheduler internals

    // Writes the vertical blank and power supply rates and the E clock of
    // the video standard the machine runs at into ExecBase.
    void publish_video_standard();  // helper: writes exec's state

    // Sets the bits of mask in the current task's tc_SigRecvd.
    void signal_current_task(u32 mask);  // helper: scheduler internals

    // Restores the boot task's tc_SigAlloc to 0x0000FFFF, clears its
    // tc_SigRecvd and nest counts, and clears the tracked raisable-port mask.
    void reset_task_signals();  // helper: scheduler internals

    // Registers a reply port whose replies go to handler instead of being
    // queued on the port. A second call for the same port replaces its
    // handler; up to kMaxReplyHandlers ports have one.
    static constexpr u32 kMaxReplyHandlers = 4;
    // helper: sets Hombre up
    void set_reply_handler(u32 port, void (*handler)(void* ctx, u32 message), void* ctx);

    // --- the memory of a program --------------------------------------------
    //
    // A program is the code dos or the Workbench starts: a command on a
    // shell's task, or a process with a seglist of its own. The tasks it
    // starts belong to it too. Exec records the blocks its code asks for,
    // through AllocMem, AllocVec, CreateMsgPort and CreateIORequest and
    // through the library calls that hand it an object of its own, as long
    // as the call comes straight from one of its seglists and no library is
    // being loaded. A program that ends by itself keeps what it left behind,
    // as on an Amiga. One the system monitor ends gets its blocks freed once
    // its last task is gone, except a block that holds a task still alive,
    // its stack, a node on a system list or a message on a public port.
    // Freeing a recorded block in any other way drops its record. With no
    // memory for a record, a block is not recorded.
    static constexpr u32 kMaxProgramCode = 4;
    static constexpr u32 kMaxReleasers = 15;
    static constexpr u32 kMaxKeptLists = 4;

    // Starts a program on task, whose code is the seglist (a BPTR), and
    // returns its id. A task that has a program already, the one that
    // started it or the one it took over from its parent, keeps it and only
    // adds the seglist to its code, unless fresh is set: then the program
    // the task started is ended as end_program ends it and a new one starts.
    // 0 when the task is not scheduled or no program can be started.
    u32 begin_program(u32 task, u32 seglist, bool fresh);  // helper: records what a program owns

    // Ends the program task started, once its last task is gone: its blocks
    // are freed when the system monitor ended it and are forgotten, left
    // allocated, otherwise. For a program the monitor ended, the device
    // requests task issued are dropped first, as at a task's end, since the
    // task outlives its command.
    void end_program(u32 task);  // helper: records what a program owns

    // Records the block [addr, addr + bytes) as the running program's when
    // the native that runs was called straight from its code. release is 0
    // for a block exec frees, or an id add_program_releaser handed out for a
    // library's own object.
    // helper: records what a program owns
    void claim_for_program(u32 addr, u32 bytes, u8 release = 0);

    // claim_for_program for a native whose caller's return address is not on
    // the 68000 stack, as a BCPL procedure's is in its frame.
    // helper: records what a program owns
    void claim_for_caller(u32 return_address, u32 addr, u32 bytes);

    // Registers how a library frees an object of its own that it handed a
    // program, so that ending the program releases it as the library's free
    // call does. Returns the id to give claim_for_program, 0 when the table
    // is full (the objects are then not recorded). Reset on init.
    // helper: sets Hombre up
    u8 add_program_releaser(void (*release)(void* ctx, u32 addr), void* ctx);

    // A list outside ExecBase whose nodes a program's blocks may hold and
    // must keep: an exec List at head, or with bptr_chain a chain of nodes
    // whose first longword is the BPTR of the next, starting at the BPTR at
    // head. False when kMaxKeptLists are registered. Reset on init.
    bool add_kept_list(u32 head, bool bptr_chain);  // helper: sets Hombre up

    // A library that keeps addresses a program gave it, outside any list,
    // names them through keep, which exec calls while it picks what an
    // ended program's end frees; keep calls keep_block_at for each. False
    // when kMaxKeepers are registered. Reset on init.
    static constexpr u32 kMaxKeepers = 4;
    bool add_program_keeper(void (*keep)(void* ctx), void* ctx);  // helper: sets Hombre up

    // Keeps the program block that holds addr, if one does: for a keeper.
    // helper: records what a program owns
    void keep_block_at(u32 addr) { keep_block_holding(addr); }

    // A library or device that keeps addresses a program gave it and calls
    // them, as input.device its handlers, hears through hook of each
    // program the system monitor ends: once when the End is asked for, and
    // again just before the program's blocks are freed. program_holds tells
    // it which addresses it must let go. False when kMaxEndHooks hooks are
    // registered. Reset on init.
    static constexpr u32 kMaxEndHooks = 8;
    // helper: sets Hombre up
    bool add_program_end_hook(void (*hook)(void* ctx, u32 program), void* ctx);

    // True when addr lies in a segment of the program's code or in a block
    // exec recorded as the program's.
    bool program_holds(u32 program, u32 addr) const;  // helper: reads exec's state

    // Ends the 68000 code the task at task is in, as an End from the system
    // monitor ends a shell's command: its run ends with Stopped, at its next
    // block or out of the wait it is in. A task in no 68000 code is left
    // alone.
    void stop_code_of(u32 task);  // helper: scheduler internals

    // Lets the Ready task at task run now, from a native of the running
    // task that waits for it, as Wait lets other tasks run under Forbid;
    // back once the caller is picked again. False when that task is not
    // Ready or is the caller, or no switch could be made, as for a task
    // below one that another processor runs.
    bool let_run(u32 task);  // helper: scheduler internals

    // --- the locks of the system's libraries --------------------------------
    //
    // The libraries arbitrate with SignalSemaphores, such as a layer's lock,
    // and take them without a call through a vector, as exec keeps its lists
    // without one: a patch on the semaphore functions sees 68000 callers
    // only. Of a watched semaphore exec counts who holds it, so that what a
    // task that is removed, or a program that ends, still holds is released
    // and nothing waits for it for good. When it goes, by unwatch_semaphore
    // or with its memory, those that wait for it are woken without it.

    // InitSemaphore on the semaphore at sem, which is watched from then on.
    void watch_semaphore(u32 sem);          // helper: the system's locks
    void unwatch_semaphore(u32 sem);        // helper: the system's locks
    bool semaphore_watched(u32 sem) const;  // helper: reads exec's state
    // Whether sem can be locked: watched, or made one by InitSemaphore.
    bool lockable(u32 sem) const;  // helper: reads exec's state
    // Whether the running task holds the semaphore.
    bool holds_semaphore(u32 sem) const;  // helper: reads exec's state
    // Whether nobody holds the semaphore.
    bool semaphore_free(u32 sem) const;  // helper: reads exec's state

    // Whether the running code may block for a semaphore: code of a running
    // task, outside the scheduler, polls, timer expiry, a patch run that
    // holds switches and code held with NoWait.
    bool may_wait() const;  // helper: reads exec's state

    // ObtainSemaphore, or ObtainSemaphoreShared, and their attempt forms for
    // a library call a program makes. It waits as a task, and unlike theirs
    // leaves a pending Ctrl+C to the program. False when the semaphore is not
    // had: the run ended, or a watched one went first.
    //
    // A task that takes several semaphores gives in kept those it holds
    // already: it goes on holding them while it waits, for as long as every
    // holder of sem can go on. Once one waits or is suspended exec releases
    // them for the task and takes them out of kept, so that holding them
    // never closes a circle of tasks that wait for each other.
    // helper: the system's locks
    bool obtain_semaphore(u32 sem, bool shared, std::vector<u32>* kept = nullptr);
    bool attempt_semaphore(u32 sem, bool shared);  // helper: the system's locks
    // The same for Hombre's own code: lock_semaphore waits where may_wait
    // says so, and try_semaphore never waits. Both give Busy when it is not
    // had.
    SemaphoreTake try_semaphore(u32 sem, bool shared);  // helper: the system's locks
    // helper: the system's locks
    SemaphoreTake lock_semaphore(u32 sem, bool shared, std::vector<u32>* kept = nullptr);
    // ReleaseSemaphore of one hold the running task has; nothing without one.
    void release_semaphore(u32 sem);  // helper: the system's locks

    // Releases the watched semaphores that code of the program the task
    // started took and did not give back, once that program has ended.
    void release_program_locks(u32 task);  // helper: the system's locks

    // The program the task at task runs, 0 for none.
    u32 program_of(u32 task) const;  // helper: reads exec's state
    // Whether a task of the program begin_program gave that id is left.
    bool program_exists(u32 program) const;  // helper: reads exec's state
    // Whether exec knows a task at that address.
    bool task_exists(u32 task) const;  // helper: reads exec's state
    // The program of the task a core runs, 0 for none, for that core to ask
    // about itself without the lock, which program_of() needs.
    u32 program_on(u32 core) const;  // helper: reads exec's state

    // Notes that the running task's program showed a View of its own, which
    // counts until it ends. True the first time; false without a program.
    bool note_view_shown();  // helper: records what a program does
    bool program_shows_views(u32 program) const;  // helper: reads exec's state
    // Calls gone once a program that showed a View has ended, however it
    // did. Reset on init.
    // helper: sets Hombre up
    void set_view_program_gone(void (*gone)(void* ctx), void* ctx) {
        view_program_gone_ = gone;
        view_program_gone_ctx_ = ctx;
    }

    // Whether task is the root of the program it runs and the program did not
    // hand its code to tasks through cli_Module that outlive it: the program
    // ends with the task.
    bool task_ends_program(u32 task) const;  // helper: reads exec's state

    // The machine exec runs on, null before init.
    m68k::Machine* machine() const { return m_; }  // helper: reads exec's state

    // Signals task with mask whenever another gives back a watched semaphore
    // that nobody waits for; a task of 0 asks for nothing. A task that waits
    // for a lock without blocking for it asks while it has work left.
    void wake_on_release(u32 task, u32 mask);  // helper: the system's locks

private:
    // Allocates from the free list of the first region, fast before chip,
    // whose attributes contain every MEMF_PUBLIC, MEMF_CHIP and MEMF_FAST
    // bit of flags. First fit, 8-byte aligned; MEMF_CLEAR zeroes the block,
    // other options are ignored. 0 on failure.
    u32 alloc(u32 bytes, u32 flags);

    // Returns a block to the free list of the region that holds it and
    // merges it with its neighbours. A block exec did not hand out, or one
    // already free, is logged and left alone. False when it was refused.
    bool free(u32 addr, u32 bytes);

    friend struct ExecOps;
    friend struct ExecTest;

    // The nest counts as a poll or a timer expiry found them. Its code keeps
    // the other processors out while it holds either of them higher.
    struct PollNest {
        bool active = false;
        i8 td = -1;
        i8 id = -1;
    };

    // The native libraries with a resident tag of their own: those Hombre
    // starts with. The ones a program opens later are no modules of the ROM.
    static constexpr u32 kModuleLibraries = 32;
    static constexpr u32 kMaxRomResidents = 4;
    // The ResModules array in exec's block: a long for exec and each native
    // library, room for kMaxRomResidents ROM residents, then a 0, then the
    // native libraries' resident tags, kResidentStride bytes apart.
    static constexpr u32 kResidentStride = 28;
    static constexpr u32 kResidentEntries = kModuleLibraries + kMaxRomResidents;
    static constexpr u32 kResidentsBytes =
        (kResidentEntries + 1) * 4 + kModuleLibraries * kResidentStride;
    static constexpr u32 kMaxLoaded = 1024;
    static constexpr u32 kMaxDeviceLoads = 8;
    static constexpr u32 kMaxDeviceName = 256;

    // Context of the native every unimplemented vector of a library runs.
    struct LibraryInfo {
        Exec* exec;
        u32 base;
        const char* name;
    };

    struct TaskContext {
        m68k::CpuState cpu{};
        m68k::Jit::RunState run_state{};
        u32 call_depth = 0;
        u32 load_depth = 0;
        u32 sched_busy = 0;
        u32 switch_hold = 0;
        u32 internal_calls = 0;
        u32 forbid_scopes = 0;
        u32 no_wait = 0;
        u32 mem_handler_runs = 0;
        PollNest poll_nest{};
        // The semaphore a release handed the waiting task, and the watched one
        // that went while it waited.
        u32 granted = 0;
        u32 abandoned = 0;
        // The semaphores the task goes on holding while it waits for awaited,
        // for as long as every holder of that one can go on.
        std::vector<u32> kept;
        u32 awaited = 0;
        // Held, suspended, where it was preempted in a patch run.
        bool held_in_patch = false;
        // Since when the task holds the Forbid the watch times, if it does,
        // and whether the watch has ended one of its Forbids yet.
        bool forbid_timed = false;
        u64 forbid_since_us = 0;
        bool forbid_broken = false;
        // Under Forbid, but waiting for a gated list's writer: the Forbid
        // keeps no one out yet.
        bool forbid_gated = false;
        // Removed, and not by itself: what it still calls writes nothing.
        bool removed_by_other = false;
        u32 task_addr = 0;
        u32 parent = 0;
        u64 budget = 0;
        u8 td_nest = 0xFF;
        u8 id_nest = 0xFF;
        bool sleeping = false;
        // Signals that end the task's sleep early, for wait_for.
        u32 sleep_signals = 0;
        // Ctrl+C neither ends the sleep nor is taken, as await_signals asks.
        bool sleep_quiet = false;
        // Asleep in wait_native, and woken by wake_native since the last one.
        bool native_sleep = false;
        bool native_wake = false;
        bool detached = false;
        u64 sleep_deadline_us = 0;
        // The next sleeper while sleeping, -1 for none.
        i32 sleep_next = -1;
        // The parent was ended with its tasks, so this one is to end too.
        bool parent_ended = false;
        void (*native_body)(void*) = nullptr;
        void* native_arg = nullptr;
        // Started by spawn_native: a shell or the Workbench, whose own code
        // is no program's.
        bool native_task = false;
        // The program the task runs, 0 for none, and whether the task
        // started it rather than taking it over from its parent.
        u32 program = 0;
        bool program_root = false;
        // The blocks RemTask found on tc_MemEntry, freed once the slot is
        // released and nothing reads the task any more.
        struct Owned {
            u32 address;
            u32 bytes;
        };
        std::vector<Owned> owned;
        // The supervisor stack exec gave the task at its first entry into
        // supervisor mode, 0 for none, and its size; and whether exec logged
        // that none could be had.
        u32 super_stack = 0;
        u32 super_stack_bytes = 0;
        bool super_stack_refused = false;
    };

    struct Program {
        u32 id = 0;  // 0 for a free entry
        u32 code[kMaxProgramCode]{};  // seglist BPTRs
        bool doomed = false;  // ended by the system monitor
        bool uses_commodities = false;  // opened commodities.library
        // Handed its code to tasks through cli_Module, which outlive it.
        bool detached = false;
        // A task of it was released, which may have been its last.
        bool lost_task = false;
        bool shows_views = false;  // showed a graphics.library View it made
        // The copper's servers in its code are off, which may be unloaded.
        bool copper_servers_gone = false;
    };

    struct ProgramBlock {
        u32 addr = 0;
        u32 bytes = 0;
        u32 program = 0;
        u8 release = 0;
        bool keep = false;
    };

    struct Releaser {
        void (*fn)(void* ctx, u32 addr) = nullptr;
        void* ctx = nullptr;
    };

    struct KeptList {
        u32 head = 0;
        bool bptr_chain = false;
    };

    struct SemWaitQueue {
        struct Waiter {
            u32 id = 0;
            bool shared = false;
            u32 bid = 0;  // the message of a Procure, which nobody sleeps on
        };
        u32 addr = 0;
        NothrowArray<Waiter> waiters;  // in the order they came
    };

    u32 make_native_node(const char* name, u16 version, u8 node_type, u32 list_offset,
                         const NativeVector* fns, u32 count, void* ctx, u32 pos_size,
                         FunctionSlot* slots);
    // Writes the resident tag of the native library in slot into the tag
    // area and appends it to the ResModules array: a tag that never
    // initialises, so InitResident makes nothing of it.
    void add_resident(native::Bus& b, u32 slot, u32 name, u32 id_string, u8 version, u8 type);
    void maybe_preempt();
    // Runs the software interrupts that wait, highest priority first and in
    // the order they came within one, where interrupts allow.
    void run_softints();
    // Cause's queueing: the Interrupt node joins the SoftInts list of its
    // priority unless it waits there already. False for a node that is not
    // in memory.
    bool queue_softint(native::Bus& b, u32 node);
    // Where no dispatch may follow soon, as for a message that C++ code
    // queues while every task waits, the vertical blank task runs them.
    void wake_softint_host();
    // Whether the running native was called from a block of an open run, so
    // that 68000 code may run before it returns, as an interrupt would.
    bool at_open_native() const;
    // The watch of set_forbid_watch: whether the running task's Forbid is to
    // end now, which starts the clock at the first look; and the ending.
    bool forbid_overdue(i32 cur);
    void end_stuck_forbid(i32 cur);
    // A Forbid left or given up, as by a Permit to -1 or a Wait.
    void restart_forbid_clock(i32 slot);
    // Where pass_forbid_gates is called: by the Forbid call, after a store
    // of translated code to TDNestCnt, after which no task may be switched
    // to, or at the preempt hook of the task's open run, for a Forbid that
    // hands its processor to a writer.
    enum class GateAt : u8 { Call, InlineStore, PreemptHook };
    // The wait of add_forbid_gate, for a Forbid the running task's TDNestCnt
    // holds already, before it keeps the others out. Nothing where the
    // Forbid keeps no one out or does so already. A removal found ends the
    // run, or after the call abandons the task: false then.
    bool pass_forbid_gates(GateAt at);
    // How the running task keeps its processor as a gated list's writer,
    // with tasks on one processor alone (see maybe_preempt).
    enum class GateHold : u8 { None, OwnPriority, All };
    GateHold gate_hold();
    // The task that keeps the running task's Forbid back: one that holds a
    // gated list's semaphore exclusively and can go on, 0 for none; list
    // names its list.
    u32 gated_writer(const char** list = nullptr) const;
    // Whether the code that made a nest count change runs in an open run,
    // where nothing of the host's lies between it and the task's own code:
    // a native called from its block, or with inline_store a store of its
    // translated code.
    bool in_open_run(bool inline_store) const;
    // Whether the task at the address holds a gated list's semaphore
    // exclusively.
    bool holds_gated_list(u32 task) const;
    // A Forbid takes effect while writer still writes list: later ones do
    // not wait for it again until it let go; the log names it once.
    void give_up_on(u32 writer, const char* list);
    // Forgets the writer given up on once it holds no gated list.
    void forget_given_up();
    // Whether, with several processors served, tasks run on one alone, as
    // one_core says or as when the host has no other.
    bool tasks_on_one_core() const;
    // The nest count and owner of the semaphore at sem; false if it cannot
    // be read.
    bool semaphore_state(u32 sem, i16& nest, u32& owner) const;
    // Polls the devices if the time slice ended, which it then answers.
    bool poll_at_slice_end();
    // preempted says the task's own code was stopped, rather than that it
    // waited.
    void hold_while_suspended(bool preempted);
    void end_for_rescue(u32 slot, const TaskInfo& info);
    // sleep_us, quiet where Ctrl+C neither ends it nor is taken.
    void sleep_task(u64 us, bool quiet);
    // sleep_task, with an exit left from before outside any run kept. False
    // when the caller's wait has to give up, as sleep_turn answers.
    bool sleep_keeping_exit(u64 us, bool quiet);
    void run_rescue_now();
    void stop_command_of(u32 slot);
    bool unlink_task(u32 addr);
    void rebuild_task_lists(u32 leave_out = 0);
    void doom_program_of(u32 slot);
    i32 slot_of(u32 task) const;
    // Runs every task end hook for the task exec is removing.
    void task_ended(u32 task, bool self);
    Program* find_program(u32 id);
    bool program_alive(u32 id) const;
    bool in_program_code(const Program& p, u32 pc) const;
    u32 calling_program() const;
    // The running program when its code holds return_address, else 0.
    u32 calling_program(u32 return_address) const;
    void record_program_block(u32 addr, u32 bytes, u32 program, u8 release);
    u32 first_block_at_or_after(u32 addr) const;
    void erase_program_block(u32 index);
    void drop_program_blocks(u32 addr, u32 bytes);
    void settle_program(u32 id);
    void mark_kept_blocks();
    void keep_block_holding(u32 addr);
    void keep_blocks_within(u32 lo, u32 hi);
    void keep_list_nodes(u32 list, bool with_messages);
    void keep_deaf_ports(u32 id);
    void free_program_blocks(u32 id, bool keep_ports);
    bool switch_to_task(i32 next_id);
    // What the shared objects are loaded with: the task in slot, or with -1
    // the processor's own stack, which has no task.
    TaskContext& context_of(i32 slot) {
        return slot >= 0 ? tasks_[slot] : own_contexts_[this_core()];
    }
    // Saves what the shared objects and ExecBase hold of the task in slot,
    // the one they are loaded with: all that a task has of its own there.
    // False if its nest counts could not be written to its Task.
    bool store_context(i32 slot);
    // Loads them with what store_context saved of the task in slot.
    void load_context(i32 slot);
    // The part of load_context that says which task is running: FindTask(0),
    // ThisTask and the nest counts.
    void load_identity(native::Bus& b, const TaskContext& tc);
    // --- several processors -------------------------------------------------
    //
    // A processor holds the lock while it runs exec: the scheduler looks from
    // it, and the shared objects hold its task. With one processor, what is
    // asked here answers as for it, and nothing else of these runs.

    // The calling processor's number, 0 with one.
    u32 this_core() const {
        return multi_ ? task_host_.core(task_host_.ctx) : 0;
    }
    // Whether a switch is due on the calling processor.
    bool& pending_switch() { return pending_switch_[this_core()]; }
    // Waits until the lock is this processor's.
    void lock_core();
    // Looks for the lock, which another processor had at from, and halts for
    // it, until it is this one's.
    void wait_for_lock(u32 core, u64 from);
    // Drops the lock and wakes the processor that halts for it and is to have
    // it next.
    void unlock_core();
    // Drops the lock for a processor that waits for it and takes it back once
    // one has had it. The caller's task stays this processor's.
    void let_others_in();
    // Puts the processor's task away and drops the lock.
    void release_core();
    // Takes the lock and puts the processor's task in place again. False if it
    // has none or its task was removed meanwhile.
    bool acquire_core();
    // Whether the running task's code may go on without the lock.
    bool may_release() const;
    // Answers a change of the nest counts that translated code made.
    void nest_changed();
    // ExecBase's TDNestCnt or IDNestCnt, -1 while nothing holds it.
    // Whether the running task's code set INTENA's master bit since the
    // Disable in force (note_master_set).
    bool master_set_under_disable() const;
    i8 nest_count(u32 field) const {
        u32 count = 0xFF;
        m_->mem.read8(base_ + field, count);
        return static_cast<i8>(count);
    }
    // Whether no other processor may run while what is loaded goes on.
    bool keeps_others_out() const;
    // Makes this processor the lock's owner, and pauses the others, exactly
    // while keeps_others_out says so.
    void update_owner();
    // The running task holds Forbid or Disable and is to leave the processor:
    // it goes on on an idle one, which becomes the lock's owner with it, so
    // that no other gets in between. False, and nothing done, where none is
    // idle. Back once the task goes on.
    bool move_forbidding(i32 cur);
    // Whether a task comes to this processor that way: it goes on before a
    // timer ends, a request is carried out or another task runs here.
    bool receiving_move() const { return moving_ >= 0 && moving_to_ == this_core(); }
    // Ends a move whose processor did not go on with the task, before it lets
    // go of the lock.
    void end_lost_move();
    // Interrupts the processors that now have something to do: an idle one for
    // a Ready task it may take and would, one whose task has to give way.
    void kick_cores();
    // Wakes a processor out of its halt, or interrupts it.
    void kick_core(u32 core);
    // The other processor that runs the task in slot or stands on its stack,
    // -1 for none.
    i32 core_elsewhere(i32 slot) const;
    // Makes a processor look at its task again.
    void evict(u32 core);
    // Gives tasks to the first processor alone, or to all of them again.
    void use_one_core(bool one);
    // Tells the scheduler of the tasks keep_off_first_core and
    // keep_servers_off_first_core asked for, once.
    void follow_off_first();
    // Where a task's slot goes: none, and the processor's own stack, where it
    // has no task.
    static constexpr i32 kNoTask = -1;
    static constexpr i32 kOwnStack = -2;
    // Whether the calling processor has a task and is to run none.
    bool must_leave() const {
        const i32 cur = sched_.current();
        return multi_ && cur >= 0 && !sched_.allows_task(cur, this_core());
    }
    // What the processor goes to from its task: its own stack where it must
    // leave, else the scheduler's pick, kNoTask for none.
    i32 next_task() const {
        return must_leave() ? kOwnStack : sched_.pick_next();
    }
    // Halts this processor, the lock dropped, until it is kicked or
    // interrupted. Its task stays its own, parked. What the host's halt said.
    // With may_switch a processor other than the first, which polls for
    // none, halts again after each interrupt without the lock until it is
    // kicked, for as long as input can come and it is not the lock's owner.
    // Its timer tick is slow meanwhile. Without, it keeps its task whatever
    // else is ready: it comes back at each interrupt, and no task any
    // processor may take wakes it.
    bool idle_core(bool may_switch);
    // Whether a task runs on another processor, or is ready there.
    bool others_may_run() const;
    // Whether another processor has a claim on the boot task.
    bool boot_elsewhere() const;
    // Whether the running task was removed by another processor; if so it is
    // left for good, its run ended.
    bool abandon_if_removed(native::Bus& b);
    // Puts the running task back on TaskReady, as it is parked.
    void queue_current(native::Bus& b);
    // Has the processor go on with its parked or queued task.
    void resume_current(native::Bus& b);
    // Stands on the running task's stack while another processor runs a higher
    // one and this one has nothing it may take.
    void give_way();
    // Leaves the task in slot, which was removed, for the processor's own
    // stack, so that its stack and memory can go.
    void leave_removed(i32 slot);
    // Runs on the processor's own stack while it has no task: takes one as
    // soon as it may, and polls and halts meanwhile.
    void idle_loop();
    // While the processor keeps the others out, the tasks they run are on
    // TaskReady as preempted ones are, for a program that walks the lists.
    void list_tasks_elsewhere(bool listed);
    void show_task(u32 slot);
    // Takes a task shown so off TaskReady again; any other is left alone.
    void hide_task(u32 slot);
    bool shown(u32 slot) const;
    // Makes room for what is kept of each of the host's processors. False
    // when there is no memory.
    bool reserve_cores();
    void reap_removed();
    // Makes room for one more task: its slot, its context and what the host
    // keeps of it. False when there is no memory; what was made stays for
    // the next.
    bool reserve_slot();
    // Puts the task in slot on the list of sleepers, which is in the order
    // they are due, and takes it off again. A task is sleeping exactly while
    // it is on the list.
    void begin_sleep(u32 slot, u64 deadline_us);
    void end_sleep(u32 slot);
    // Takes the task's wait out of the semaphore queues, or with bids the
    // messages it left there with Procure.
    void remove_sem_waiter(u32 task_id, bool bids = false);
    bool has_sem_waiter(u32 sem_addr, u32 task_id) const;
    SemWaitQueue* sem_queue(u32 sem_addr, bool create);

    // How often a task holds a watched semaphore, apart for each program whose
    // code took it.
    struct Hold {
        u32 sem = 0;
        u32 task = 0;
        u32 program = 0;
        u32 count = 0;
    };
    void note_hold(u32 sem, u32 task, u32 program);
    void drop_hold(u32 sem, u32 task);
    // Releases what the task holds of watched semaphores: all of it, or with a
    // program only what that program's code took.
    void release_holds(u32 task, u32 program);
    // Unwatches the semaphores in [lo, hi), whose memory is going.
    void forget_semaphores(u32 lo, u32 hi);
    // Whether a task runs the current code. With none, as before exec runs
    // tasks, nothing can hold a lock against another, so none is taken.
    bool task_runs() const { return task_ != 0 && sched_.current() >= 0; }

    // One MemHeader and the free chunks within [lower, upper).
    struct Region {
        u32 header = 0;
        u32 lower = 0;
        u32 upper = 0;
        u32 free_bytes = 0;
        u32 attributes = 0;
    };

    static bool accepts(const Region& region, u32 flags);
    bool make_region(native::Bus& b, u32 from, u32 until, u32 attributes, u8 priority);
    // Chip memory in [from, until), as one region or, around the hardware's
    // addresses, two. False if no region could be made.
    bool make_chip_regions(native::Bus& b, u32 from, u32 until);
    u32 alloc_from(Region& region, u32 size);
    u32 alloc_from_top(Region& region, u32 size);
    void take_from_count(Region& region, u32 size);
    u32 largest_free(const Region& region) const;
    // The index of the region that holds [addr, addr + bytes), region_count_
    // if none does.
    u32 region_holding(u32 addr, u32 bytes) const;

    // Private memory (exec_private.cpp).
    u64 private_key(i32 slot) const;
    void private_enter(i32 slot);
    bool private_caller(u64& key) const;
    static u8* reach_private(void* ctx, u32 addr, u32 bytes);
    PrivateSpaces private_;
    HighFiguresSource high_source_{};

    m68k::Machine* m_ = nullptr;
    u32 base_ = 0;
    static constexpr u32 kMaxRegions = 8;
    // In MemList order, then the part hide_system_memory took off it.
    Region regions_[kMaxRegions]{};
    u32 region_count_ = 0;
    // Below it lie the vectors, the Jit's stubs and the boot stack.
    u32 free_start_ = 0;
    u32 task_ = 0;
    // The task whose exceptions go through the vector table on a boot-block
    // machine, 0 for none.
    u32 machine_owner_ = 0;
    bool poll_alone_ = false;
    // The task asked to be kept off the first processor, and the one asked
    // for when the scheduler was last told.
    u32 off_first_wanted_ = 0;
    u32 off_first_told_ = 0;
    u32 servers_off_first_wanted_ = 0;
    u32 servers_off_first_told_ = 0;
    // The interrupt and vertical blank tasks as follow_off_first last saw
    // them.
    u32 server_tasks_told_[2] = {};
    u32 sig_alloc_ = 0x0000FFFF;  // while no task is set
    u32 signals_ = 0;             // while no task is set
    u32 port_signals_ = 0;        // mp_SigBit mask of live exec-created ports
    u32 call_depth_ = 0;
    u32 load_depth_ = 0;
    // Above 0 inside the scheduler, where no patch runs. Per task.
    u32 sched_busy_ = 0;
    // Above 0 while a patch called from C++ outside any 68000 run is
    // running: no other task is switched to. Per task.
    u32 switch_hold_ = 0;
    // Above 0 while Hombre's own code makes a library call: what it
    // allocates belongs to no program. Per task.
    u32 internal_calls_ = 0;
    // Above 0 while a library's code runs as under Forbid. Per task.
    u32 forbid_scopes_ = 0;
    // Above 0 while NoWait holds the code from waiting for a lock. Per task.
    u32 no_wait_ = 0;
    // Above 0 while the low memory handlers run for an allocation that
    // failed: one that fails inside them calls none. Per task.
    u32 mem_handler_runs_ = 0;
    // The watched semaphores in address order, and who holds them.
    std::vector<u32> watched_;
    std::vector<Hold> holds_;
    u32 release_wake_task_ = 0;
    u32 release_wake_mask_ = 0;
    // What the outermost poll or timer expiry on the running stack found, while
    // one runs. Per task.
    PollNest poll_nest_{};
    // The slots of exec's gated functions, in the order of their
    // definitions.
    enum Gate : u32 {
        kGateAllocMem,
        kGateFreeMem,
        kGateAvailMem,
        kGateAllocVec,
        kGateFreeVec,
        kGateAllocEntry,
        kGateFreeEntry,
        kGateCreatePool,
        kGateDeletePool,
        kGateAllocPooled,
        kGateFreePooled,
        kGateAllocAbs,
        kGateAllocate,
        kGateDeallocate,
        kGateAllocTrap,
        kGateFreeTrap,
        kGateTypeOfMem,
        kGateAddResource,
        kGateOpenLibrary,
        kGateCloseLibrary,
        kGateCreateMsgPort,
        kGateDeleteMsgPort,
        kGatePutMsg,
        kGateGetMsg,
        kGateReplyMsg,
        kGateSignal,
        kGateAllocSignal,
        kGateFreeSignal,
        kGateSetSignal,
        kGateAddTask,
        kGateRawDoFmt,
        kGates
    };
    FunctionSlot slots_[kGates]{};
    u32 avail_mem_body(u32 flags) const;
    u32 alloc_abs_body(u32 bytes, u32 location);
    u32 allocate_body(u32 header, u32 bytes);
    u32 alloc_trap_body(u32 number);
    void free_trap_body(u32 number);
    void deallocate_body(u32 header, u32 memory, u32 bytes);
    // The MemHeader at addr as a guest address, 0 when it cannot be one.
    u32 checked_header(u32 header) const;
    u32 alloc_vec_body(u32 bytes, u32 flags);
    void free_vec_body(u32 addr);
    u32 create_pool_body(u32 flags, u32 puddle, u32 thresh);
    void delete_pool_body(u32 pool);
    u32 alloc_mem_low(u32 bytes, u32 flags, bool handlers);
    u32 alloc_pooled_body(u32 pool, u32 bytes, bool handlers = false);
    void free_pooled_body(u32 pool, u32 memory);
    bool unlink_pooled(u32 pool, u32 block, u32 memory);
    // The pool at addr as a guest address, 0 when it cannot be a pool.
    u32 checked_pool(u32 pool) const;
    u32 alloc_entry_body(u32 list, bool handlers = false);
    // The block a patch answered, 0 when it is no block of bytes bytes.
    // A block that must be aligned to alignment bytes, 4 for the usual.
    u32 checked_block(u32 block, u32 bytes, const char* function, u32 alignment = 4) const;
    void free_entry_body(u32 list);
    u32 type_of_mem_body(u32 addr) const;
    void add_resource_body(u32 node);
    u32 open_library_body(const char* name, u16 version);
    void close_library_body(u32 base);
    u32 create_port_body();
    void delete_port_body(u32 port);
    bool post_message_body(u32 port, u32 message);
    u32 get_message_body(u32 port);
    bool reply_message_body(u32 message);
    bool reply_timer_message_body(u32 message);
    u32 spawn_body(u32 task, u32 init_pc, u32 final_pc, bool detached);
    void signal_task_body(u32 task, u32 mask);
    u32 alloc_signal_body(u32 signal_num);
    void free_signal_body(u32 signal_num);
    u32 set_signal_body(u32 value, u32 mask);
    // Gives the task a patched AddTask started what a detached spawn gives:
    // AddTask itself has no word for it.
    void detach_spawned(u32 task);
    // Takes every patch off the vector of slot, keeping the records.
    void quarantine(const FunctionSlot& slot, u32 base);
    friend class InternalCall;
    friend class GuestRun;
    u32 bypasses_[static_cast<u32>(Bypass::Count)]{};
    // Whether the function on the vector at vec cannot be called now.
    bool refused(u32 vec, Bypass& why) const;
    // The room a 68000 patch gets below the stack pointer at least.
    static constexpr u32 kPatchStackRoom = 256;
    bool has_stack_room() const;

    // Gives the running task banked stacks as it enters supervisor mode from
    // user mode: cpu.ssp at the top of a supervisor stack of its own, which
    // is allocated the first time. True when cpu is banked now, as it may
    // have been already; false, with cpu as it was, without a task or the
    // memory for a stack.
    bool bank_stacks(m68k::CpuState& cpu);
    // Whether a frame of bytes below top reaches under the supervisor stack
    // exec gave the running task, top lying inside it.
    bool overflows_supervisor_stack(u32 top, u32 bytes) const;
    friend class SchedBusy;
    friend class ForbidScope;
    friend class PollScope;
    friend class NoWait;
    u16 open_id_ = 0;
    u16 close_id_ = 0;
    u16 expunge_id_ = 0;
    u16 reserved_id_ = 0;
    u32 task_exit_stub_ = 0;
    u32 trap_stub_ = 0;  // the default tc_TrapCode
    u32 collect_stub_ = 0;  // the character routine format_text gives a patch
    // Where the ResModules array starts, 0 before init has made it, how
    // many entries it holds, and the [tag, end) code ranges of the ROM
    // residents add_rom_resident took.
    u32 residents_ = 0;
    u32 resident_count_ = 0;
    struct RomResident {
        u32 tag = 0;
        u32 end = 0;
    };
    RomResident rom_residents_[kMaxRomResidents]{};
    u32 rom_resident_count_ = 0;
    // The lists of the server chains, made by the first AddIntServer, and
    // the task that calls the vertical blank servers once a frame.
    u32 server_lists_ = 0;
    u32 vertb_task_ = 0;
    // How many walks of the low memory handlers have started, the handler
    // the running walk calls and the one it goes on to. Taking a handler
    // off moves the walk past it.
    u32 mem_handler_walks_ = 0;
    u32 mem_handler_at_ = 0;
    u32 mem_handler_next_ = 0;
    u32 vertb_stack_top_ = 0;
    // The last frame whose vertical blank servers were called.
    u64 vertb_frame_ = 0;
    // Whether a frame began whose servers have not been called; claims it.
    bool claim_vertb_frame();
    // The list of interrupt num's server chain, 0 for an interrupt that has
    // none; with make, the lists are made when there are none yet.
    u32 server_chain(u32 num, bool make);
    // Whether the server chain of interrupt num holds a server.
    bool server_chain_has_server(u32 num) const;
    // Calls the servers of the chain at list, each with A0 the custom
    // chips, A1 its data, A5 its code and A6 ExecBase, on the stack whose
    // top is stack_top. A server that does not return is taken off the
    // chain and logged, name saying which chain it was. With stop_on_zero
    // the first server that returns with Z clear ends the walk. Returns
    // whether a server was taken off.
    bool call_servers(u32 list, u32 stack_top, bool stop_on_zero, const char* name);
    // Calls the copper's server chain, clears its request afterwards and
    // takes the line off when the chain is left empty.
    void call_copper_servers();
    // Sets or clears the copper's line in INTENA.
    void set_copper_line(bool on);
    // A server left the copper's chain: with none left the line goes off,
    // once no handler SetIntVector put in place holds it.
    void copper_server_gone();
    // Takes off the copper's servers whose Interrupt, code or data goes with
    // the ended program: its code, and for one the system monitor ended its
    // blocks too. One in a block a program left allocated stays.
    void drop_copper_servers_of(const Program& program);
    // Starts the vertical blank task, or wakes it for a new server.
    void wake_vertb();
    static void vertb_body(void* arg);
    // Makes a native task at the highest priority for interrupt code, with
    // name and a stack of its own whose top it gives; 0 when out of memory.
    u32 start_interrupt_task(const char* name, void (*body)(void*), u32& stack_top);
    InterruptSource interrupt_source_{};
    u32 interrupt_task_ = 0;
    u32 interrupt_stack_top_ = 0;
    // Set while a processor serves the source, which another then leaves.
    u32 interrupts_serving_ = 0;
    // Set by ask_interrupts until the attention hook wakes the task.
    u32 interrupts_asked_ = 0;
    // An Interrupt SetIntVector put in an IntVects entry, with the data and
    // code it gave, and the task it is given back for when that task ends:
    // 0 for none.
    struct VectorInstall {
        u32 node = 0;
        u32 data = 0;
        u32 code = 0;
        u32 task = 0;
    };
    static constexpr u32 kVectorInstalls = 8;
    // An IntVects entry SetIntVector changed: the entry as the system had
    // it, and the Interrupts put there since, the one the entry holds last.
    // count is 0 while the entry is the system's.
    struct VectorHold {
        u32 data = 0;
        u32 code = 0;
        u32 node = 0;
        VectorInstall installs[kVectorInstalls]{};
        u32 count = 0;
    };
    static constexpr u32 kIntVectors = 16;
    VectorHold vector_holds_[kIntVectors]{};
    ChipLines chip_lines_{};
    // The held lines whose handler the interrupt task calls, as
    // vector_lines gives them.
    u16 vector_lines_ = 0;
    // The copper's chain emptied under a handler SetIntVector put in place:
    // the line goes off when the handler does.
    bool copper_line_off_due_ = false;
    // Lines whose handler returned with the request still there and
    // without a write to INTENA or INTREQ, and the count of writes then:
    // they wait for the next such write instead of being served again and
    // again.
    u16 stuck_lines_ = 0;
    u32 stuck_writes_ = 0;
    // Makes the entry of line the vector of the Interrupt at node, with
    // its data and code. An Interrupt put there before comes back with the
    // task it had, the system's own ends the changes; any other is task's.
    // Gives the node the entry had.
    u32 set_int_vector(u32 line, u32 data, u32 code, u32 node, u32 task);
    // The task an Interrupt whose code is at code that the running code
    // puts in place belongs to: the running task, unless that is exec's
    // interrupt or vertical blank task or interrupt code runs, which run
    // for any program. Then the task of the program whose code or memory
    // holds code, 0 for none.
    u32 vector_owner(u32 code) const;
    // The task that started the program whose code or recorded memory
    // holds addr, 0 for none.
    u32 task_of_code(u32 addr) const;
    // Writes the entry of line as the system had it and ends the changes.
    void release_vector(u32 line);
    // Takes the installs for which drop says so off line, and writes the
    // entry anew when the one it held went: the install before, or the
    // system's. Returns whether the entry changed.
    template <typename Drop>
    bool drop_installs(u32 line, Drop drop);
    // Writes the install of line the entry is to hold, or the system's.
    void write_vector(u32 line);
    // The changed lines whose handler is called now: with code, at a level
    // above the running code's interrupt mask whose autovector is the
    // system's own, and not stuck.
    u16 servable_lines();
    void update_vector_lines();
    // Tells chip_lines_.serving of lines, as ChipLines says.
    void tell_serving(u16 lines);
    // When a held line next asks: 0 for now, ~0 for not by time.
    u64 vectors_due_us();
    // Calls the handlers of the held lines that ask, highest level first.
    void serve_vectors();
    // When either kind of interrupt next has work, and whether there is
    // anything to serve at all.
    u64 interrupts_due_us();
    bool has_interrupt_sources() const;
    // Serves the source if it has work now; with others_out the caller
    // keeps the other tasks out already.
    void serve_interrupts(bool others_out);
    static void interrupt_body(void* arg);
    // Set by the default trap handler for the exit it leaves the run with,
    // which no handler is to get again.
    bool exception_declined_ = false;
    SegmentLoader loader_{nullptr, nullptr};
    IdleHook idle_{nullptr, nullptr};
    ForbidWatch forbid_watch_{};
    ForbidGate forbid_gates_[kForbidGates]{};
    u32 forbid_gate_count_ = 0;
    // The writer a Forbid gave up on last, which no later one waits for
    // while it holds the list, and the one the log named last.
    u32 gate_given_up_ = 0;
    u32 gate_logged_ = 0;
    // With tasks on one processor alone, the writer a Forbid handed the
    // processor to, since when it first had it, and its list.
    u32 gate_handoff_ = 0;
    u64 gate_handoff_us_ = 0;
    const char* gate_handoff_list_ = nullptr;
    // The guard of set_free_guard.
    bool (*free_guard_)(void* ctx, u32 addr, u32 bytes) = nullptr;
    void* free_guard_ctx_ = nullptr;
    MessageHook message_hook_{nullptr, nullptr};
    // A native vector SetFunction replaced: the stub that still calls its
    // native, and the six bytes the vector held.
    struct VectorStub {
        u32 vector = 0;
        u32 stub = 0;
        u32 original = 0;
        u16 tail = 0;
    };
    VectorStub* stub_of(u32 vec);
    // The vector the stub at at stands for; at itself when it is no stub.
    u32 vector_of_stub(u32 at) const;
    // Takes off every patch of program that is on top of its vector.
    void take_patches_off(u32 program);
    void take_vector_back(const FunctionSlot& slot, u32 base);
    // The functions of patches a monitor End took off, whose code stays.
    std::vector<u32> retired_;
    // Forgets the stubs and records of the vectors in [lo, hi), which are
    // gone: the memory was freed or a new table was made there.
    void forget_vectors(u32 lo, u32 hi);
    PatchRegistry patches_;
    // Puts function on the vector at vec of the library at lib, as
    // SetFunction does, for the owner. The old function, 0 when refused.
    u32 set_vector(u32 lib, u32 vec, u32 function, u32 program, u32 task);
    NativePatch native_patches_[kMaxNativePatches]{};
    u32 native_patch_count_ = 0;
    u16 patch_native_id_ = 0;
    // Runs the function at target, which a patch calls for the vector at
    // vec, with the patch's registers.
    i32 run_for_patch(u32 target, u32 vec, HombreRegs& regs);
    i32 run_target(u32 target, HombreRegs& regs);
    // The definition of the gated function on the vector, else null.
    const FunctionDef* def_of(u32 vec) const;
    // The native in every x86-64 patch's stub.
    void run_native_patch(m68k::Machine& m);
    void bind_patch_api();
    SlotTable<VectorStub> stubs_;  // the first stub_count_ are in use
    u32 stub_count_ = 0;
    void (*cold_reboot_)() = nullptr;
    u32 cache_bits_ = 0;  // what CacheControl was last given
    // The request waiting for run_rescue, 0 for none: the task's address, its
    // slot above that and the operation in the top byte. One word, written,
    // taken and put back each in one atomic access, so that an interrupt finds
    // it whole at any instruction.
    static constexpr u32 kRescueSlotShift = 32;
    static constexpr u32 kRescueOpShift = 56;
    static constexpr u32 kRescueSlotMask = 0xFFFFFF;
    u64 rescue_ = 0;
    TaskHost task_host_{};
    struct DropHook {
        void (*fn)(void* ctx, u32 task) = nullptr;
        void* ctx = nullptr;
    };
    TimerHook timer_hooks_[kMaxTimerHooks]{};
    DropHook timer_drop_hooks_[kMaxTimerHooks]{};
    void drop_timer_requests_of(u32 task);
    Scheduler sched_{};
    // By slot, there for every slot the scheduler has.
    SlotTable<TaskContext> tasks_;
    // What each processor's own stack is loaded with, and the 68000 stack it
    // has there for what a poll runs.
    static constexpr u32 kOwnStackBytes = 4096;
    PerCore<TaskContext> own_contexts_;
    // The slots of the tasks that list_tasks_elsewhere put on TaskReady, the
    // first shown_count_ of them: no processor runs more than one.
    PerCore<u32> shown_;
    u32 shown_count_ = 0;
    // Where it puts the slots in order.
    PerCore<u32> running_;
    SlotList<SemWaitQueue> sem_queues_;
    // The sleeper due first, -1 for none.
    i32 sleep_head_ = -1;
    // A switch that is due, one for each processor.
    PerCore<bool> pending_switch_;
    // Set by init for a host of several processors.
    bool multi_ = false;
    // Counts the kicks of each processor, which its halt looks at.
    PerCore<u32> kicks_;
    // The processors that wait for the lock, and what the waits came to; only
    // its holder adds to the figures.
    CoreSet waiting_;
    // The processors whose Forbid waits for a list's writer; under the lock.
    CoreSet gate_waiters_;
    LockStats lock_stats_{};
    void (*rescue_source_)(void* ctx) = nullptr;
    void* rescue_source_ctx_ = nullptr;
    // How long a processor that lets another in looks for it to take the lock.
    static constexpr u32 kLetInTurns = 1000;
    // How long a processor looks for a lock nobody else owns before it halts
    // for it, and how long it waits before it has a turn.
    static constexpr u64 kLookUs = 50;
    static constexpr u64 kTurnAfterUs = 1000;
    // The processors that halt in idle_core and were not kicked since; under
    // the lock.
    CoreSet idle_cores_;
    // Those whose latest halt there was to keep their task; under the lock.
    CoreSet keeping_cores_;
    // Those that halt there, or wait for the lock on their way back, and may
    // take any task, whether or not they were kicked; under the lock.
    CoreSet free_cores_;
    // The task move_forbidding has under way, -1 for none, and the processor
    // it goes to; under the lock.
    i32 moving_ = -1;
    u32 moving_to_ = 0;
    bool softint_logged_ = false;
    bool user_state_logged_ = false;
    // Whether a node may wait on a SoftInts list; whether a handler runs from
    // them now, which leaves a Cause inside it to the dispatch; and whether
    // the vertical blank servers run, which hold the software level off.
    bool softint_pending_ = false;
    bool softint_running_ = false;
    bool servers_running_ = false;
    u64 held_off_since_us_ = 0;  // see interrupts_held_off; 0 for not
    // The task that set INTENA's master bit under its Disable, above the low
    // byte, which has the IDNestCnt it did so at; 0 for none.
    u64 master_set_ = 0;
    u32 unknown_signal_addr_ = 0;  // the last logged unknown Signal target
    bool every_task_waits_logged_ = false;
    bool abort_to_boot_task_ = false;
    struct ReplyHandler {
        u32 port = 0;
        void (*handler)(void* ctx, u32 message) = nullptr;
        void* ctx = nullptr;
    };
    ReplyHandler reply_handlers_[kMaxReplyHandlers]{};
    struct TaskEndHook {
        void (*hook)(void* ctx, u32 task, bool self) = nullptr;
        void* ctx = nullptr;
    };
    TaskEndHook task_end_hooks_[kMaxTaskEndHooks]{};
    bool (*end_hook_)(void* ctx, u32 task) = nullptr;
    void* end_hook_ctx_ = nullptr;
    LibraryInfo own_info_{};
    SlotList<LibraryInfo> libraries_;
    // A provider and what became of it: the task that is loading or making
    // its library, while one is, and whether its disk copy is given up.
    struct ProviderSlot {
        LibraryProvider provider{};
        bool loading = false;
        u32 loader = 0;
        bool built_in_only = false;
    };
    SlotList<ProviderSlot> providers_;
    // A device being loaded from DEVS:, by the leaf of its name, and the
    // task loading it.
    struct DeviceLoad {
        char leaf[kMaxDeviceName]{};
        bool loading = false;
        u32 task = 0;
    };
    DeviceLoad device_loads_[kMaxDeviceLoads]{};
    // The programs, in entries that are free with id 0, and the entry of
    // each id.
    SlotTable<Program> programs_;
    AddrIndex program_index_;
    u32 next_program_ = 1;
    NothrowArray<ProgramBlock> program_blocks_;  // by address
    bool blocks_unrecorded_logged_ = false;
    Releaser releasers_[kMaxReleasers + 1]{};  // 0 is exec's own free
    KeptList kept_lists_[kMaxKeptLists]{};
    u32 kept_list_count_ = 0;
    struct Keeper {
        void (*keep)(void* ctx) = nullptr;
        void* ctx = nullptr;
    };
    Keeper keepers_[kMaxKeepers]{};
    struct EndHook {
        void (*fn)(void* ctx, u32 program) = nullptr;
        void* ctx = nullptr;
    };
    EndHook end_hooks_[kMaxEndHooks]{};
    void (*view_program_gone_)(void* ctx) = nullptr;
    void* view_program_gone_ctx_ = nullptr;
    void tell_program_ended(u32 id);
    // Takes off ex_MemHandlers the handlers whose node, code or data the
    // program holds.
    void drop_mem_handlers_of(u32 program);
    std::vector<u32> loaded_;  // seglists of libraries exec loaded
};

// Held over a library call that Hombre makes for itself.
// Guest copies of what C++ hands a patched function, gone with the object.
// No patch sees them allocated.
class GuestArgs {
public:
    explicit GuestArgs(Exec& e) : e_(e) {}
    ~GuestArgs();

    GuestArgs(const GuestArgs&) = delete;
    GuestArgs& operator=(const GuestArgs&) = delete;

    // The string with its NUL, 0 when there is no memory. One per object.
    u32 string(const char* s);

    // The n bytes at p, 0 when there is no memory. One per object, as string().
    u32 bytes(const void* p, u32 n);

    // A cleared buffer of n bytes for a result, 0 when there is no memory.
    u32 buffer(u32 n);

    // Copies the n bytes at guest into host. False outside guest memory.
    bool copy_out(u32 guest, void* host, u32 n);

private:
    static constexpr u32 kBlocks = 4;

    u32 allocate(u32 n, bool clear);
    void release();

    Exec& e_;
    struct Block {
        u32 addr;
        u32 bytes;
    };
    Block blocks_[kBlocks]{};
    u32 count_ = 0;
};

class InternalCall {
public:
    explicit InternalCall(Exec& e) : e_(e) { ++e_.internal_calls_; }
    ~InternalCall() { --e_.internal_calls_; }

    InternalCall(const InternalCall&) = delete;
    InternalCall& operator=(const InternalCall&) = delete;

private:
    Exec& e_;
};

// Held over a call into a program's code, such as a hook: what that code
// allocates is claimed as usual, whatever Hombre was doing around it.
class GuestRun {
public:
    explicit GuestRun(Exec& e) : e_(e), outside_(e.internal_calls_) { e_.internal_calls_ = 0; }
    ~GuestRun() { e_.internal_calls_ = outside_; }

    GuestRun(const GuestRun&) = delete;
    GuestRun& operator=(const GuestRun&) = delete;

private:
    Exec& e_;
    u32 outside_;
};

// Held over a library's Open, Close, Expunge and init, which AmigaOS calls
// under Forbid: with several processors no other runs meanwhile, until the
// task blocks. With one it changes nothing.
class ForbidScope {
public:
    explicit ForbidScope(Exec& e) : e_(e) {
        ++e_.forbid_scopes_;
        e_.update_owner();
    }
    ~ForbidScope() {
        --e_.forbid_scopes_;
        e_.update_owner();
    }

    ForbidScope(const ForbidScope&) = delete;
    ForbidScope& operator=(const ForbidScope&) = delete;

private:
    Exec& e_;
};

// Held over code that must go on without waiting for the system's locks, such
// as a task's end or input that other input waits behind: what it cannot do at
// once it leaves for later.
class NoWait {
public:
    explicit NoWait(Exec& e) : e_(e) { ++e_.no_wait_; }
    ~NoWait() { --e_.no_wait_; }

    NoWait(const NoWait&) = delete;
    NoWait& operator=(const NoWait&) = delete;

private:
    Exec& e_;
};

// Held over the code that runs between two instructions of whatever task is
// current, or that switches tasks: a patch must not run, or wait, there.
class SchedBusy {
public:
    explicit SchedBusy(Exec& e) : e_(e) { ++e_.sched_busy_; }
    ~SchedBusy() { --e_.sched_busy_; }

    SchedBusy(const SchedBusy&) = delete;
    SchedBusy& operator=(const SchedBusy&) = delete;

private:
    Exec& e_;
};

// Held over a poll and over a timer expiry, which run on the stack of a task
// that need not be running, or on a processor's own: while their code has the
// nest counts above what they were at the start, by Forbid or Disable, no
// other processor runs. What a task there holds already keeps no one out. With
// one processor it changes nothing.
class PollScope {
public:
    explicit PollScope(Exec& e) : e_(e), outer_(e.poll_nest_) {
        if (!outer_.active) {
            e_.poll_nest_ = {true, e_.nest_count(ndk::TDNestCnt),
                             e_.nest_count(ndk::IDNestCnt)};
        }
    }
    ~PollScope() {
        e_.poll_nest_ = outer_;
        e_.update_owner();
    }

    PollScope(const PollScope&) = delete;
    PollScope& operator=(const PollScope&) = delete;

private:
    Exec& e_;
    Exec::PollNest outer_;
};

}
