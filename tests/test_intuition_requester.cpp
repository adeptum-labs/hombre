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

// The requesters a program opens in a window with Request, and their gadgets.

#include "hid_mouse.hpp"
#include "intuition_rig.hpp"
#include "libs/intuition/sghooks_ndk.hpp"
#include "libs/layers/layers.hpp"
#include "libs/utility/utility.hpp"

#include <algorithm>
#include <functional>
#include <memory>
#include <pthread.h>
#include <sanitizer/common_interface_defs.h>
#include <ucontext.h>
#include <utility>

using namespace hombre;
using namespace hombre::ndk;
using namespace intuition_test;

namespace {

// The tasks of a rig's exec, taken in turn on host stacks of their own; the
// boot task stays on the test's thread with no Task, as a direct rig call
// runs in none.
struct RigContext {
    ucontext_t uc{};
    std::vector<u8> stack;
    const void* bottom = nullptr;
    usize bytes = 0;
    void* fake_stack = nullptr;
    Exec* exec = nullptr;
    u32 id = 0;
};

constexpr usize kHostStackBytes = 256 * 1024;
constexpr u32 kGuestStackBytes = 4096;
constexpr u32 kTaskContexts = 64;

RigContext* g_rig_starting = nullptr;

void begin_rig_context() {
    __sanitizer_finish_switch_fiber(nullptr, nullptr, nullptr);
    RigContext& c = *g_rig_starting;
    c.exec->task_main(c.id);
    check::fail(__FILE__, __LINE__, "a task context ran to its end");
}

class RigTasks {
public:
    explicit RigTasks(GfxRig& rig) : rig_(&rig), exec_(&rig.exec) {
        pthread_attr_t attr;
        CHECK(pthread_getattr_np(pthread_self(), &attr) == 0);
        void* bottom = nullptr;
        size_t bytes = 0;
        CHECK(pthread_attr_getstack(&attr, &bottom, &bytes) == 0);
        pthread_attr_destroy(&attr);
        contexts_[0].bottom = bottom;
        contexts_[0].bytes = bytes;
        rig.exec.set_task_host(host());
    }

    ~RigTasks() {
        CHECK(!stuck_);
        rig_->exec.set_task_host(TaskHost{});
    }

    TaskHost host() {
        TaskHost h;
        h.create = create;
        h.switch_to = switch_to;
        h.destroy = destroy;
        h.slice_over = slice_over;
        h.idle = idle;
        h.now_us = now;
        h.ctx = this;
        return h;
    }

    // A task that runs body once the test lets it run.
    u32 spawn(std::function<void()> body, const char* name, i8 pri = 1) {
        const u32 task =
            exec_->raw_alloc(TC_SIZE + 16 + kGuestStackBytes, MEMF_PUBLIC | MEMF_CLEAR);
        CHECK(task != 0);
        const u32 name_at = task + TC_SIZE;
        const u32 low = name_at + 16;
        rig_->put8(task + LN_TYPE, NT_TASK);
        rig_->put32(task + LN_NAME, rig_->str(name_at, name));
        rig_->put32(task + TC_SIGALLOC, 0x0000FFFF);
        rig_->put32(task + TC_SPLOWER, low);
        rig_->put32(task + TC_SPUPPER, low + kGuestStackBytes);
        rig_->put32(task + TC_SPREG, low + kGuestStackBytes);
        bodies_.push_back(std::make_unique<std::function<void()>>(std::move(body)));
        CHECK_EQ(exec_->spawn_native(task, run_body, bodies_.back().get(), pri, true), task);
        return task;
    }

    bool run(u32 task) { return exec_->let_run(task); }

    bool waiting(u32 task) const {
        const i32 slot = exec_->scheduler().find(task);
        return slot >= 0 &&
               exec_->scheduler().slot(static_cast<u32>(slot)).state == TaskState::Waiting;
    }

private:
    static RigTasks& of(void* ctx) { return *static_cast<RigTasks*>(ctx); }

    static void run_body(void* arg) { (*static_cast<std::function<void()>*>(arg))(); }

    static void jump(RigContext& from, RigContext& to) {
        g_rig_starting = &to;
        __sanitizer_start_switch_fiber(&from.fake_stack, to.bottom, to.bytes);
        CHECK(swapcontext(&from.uc, &to.uc) == 0);
        __sanitizer_finish_switch_fiber(from.fake_stack, nullptr, nullptr);
    }

    static bool create(void* ctx, u32 id) {
        CHECK(id < kTaskContexts);
        RigContext& c = of(ctx).contexts_[id];
        c.stack.assign(kHostStackBytes, 0);
        c.bottom = c.stack.data();
        c.bytes = c.stack.size();
        c.fake_stack = nullptr;
        c.exec = of(ctx).exec_;
        c.id = id;
        CHECK(getcontext(&c.uc) == 0);
        c.uc.uc_stack.ss_sp = c.stack.data();
        c.uc.uc_stack.ss_size = c.stack.size();
        c.uc.uc_link = nullptr;
        makecontext(&c.uc, begin_rig_context, 0);
        return true;
    }

    static void switch_to(void* ctx, u32 from, u32 to) {
        CHECK(from < kTaskContexts && to < kTaskContexts);
        jump(of(ctx).contexts_[from], of(ctx).contexts_[to]);
    }

    static void destroy(void* ctx, u32 id) {
        CHECK(id < kTaskContexts);
        of(ctx).contexts_[id].stack.clear();
    }

    static bool slice_over(void*) { return false; }

    // The boot task stays runnable while another waits, so no task that
    // sleeps until a signal leaves all of them waiting.
    static bool idle(void* ctx) {
        RigTasks& t = of(ctx);
        t.stuck_ = true;
        CHECK(++t.idles_ < 100);
        return false;
    }

    // The clock stands still: no timed wait ever runs out.
    static u64 now(void*) { return 1000; }

    RigContext contexts_[kTaskContexts];
    std::vector<std::unique_ptr<std::function<void()>>> bodies_;
    GfxRig* rig_ = nullptr;
    Exec* exec_ = nullptr;
    bool stuck_ = false;
    u32 idles_ = 0;
};

// Calls the vector of a library as a program's task does.
u32 call_in_task(GfxRig& r, u32 base, u32 lvo, u32 a0 = 0, u32 a1 = 0, u32 d0 = 0) {
    LibraryCall args;
    args.d[0] = d0;
    args.a[0] = a0;
    args.a[1] = a1;
    u32 result = 0;
    CHECK(r.exec.call_library(base, lvo, args, result));
    return result;
}

u32 intuition_in_task(GfxRig& r, u32 lvo, u32 a0 = 0, u32 a1 = 0, u32 d0 = 0) {
    return call_in_task(r, r.intuition.intuition_base(), lvo, a0, a1, d0);
}

// A window with a requester of 160 by 80 at 20,20 in it, which holds two
// string gadgets, two proportional ones and a boolean one. The requester
// is filled with pen 3.
struct RequesterRig {
    static constexpr u32 kReqSet = 0x80;
    static constexpr u32 kReqClear = 0x1000;
    static constexpr u32 kReqGadget = 0x1000;
    GfxRig r;
    u32 window = 0;
    u32 port = 0;
    u32 req = kBuffer + 0x100;
    u32 text[2]{};    // the string gadgets, at 10,10 and 10,30
    u32 string[2]{};  // their StringInfos
    u32 buffer[2]{};
    u32 bar = 0;      // a proportional gadget at 100,10, upright
    u32 bar_info = 0;
    u32 slide = 0;    // one at 10,50, lying
    u32 slide_info = 0;
    u32 button = 0;   // a boolean gadget at 120,50

    explicit RequesterRig(u32 idcmp = IDCMP_GADGETUP | IDCMP_GADGETDOWN | IDCMP_MOUSEBUTTONS |
                                      kReqSet | kReqClear,
                          u32 flags = WFLG_ACTIVATE) {
        put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
        CHECK(open_new(r, kNewScreen) != 0);
        put_new_window(r, kNewWindow, 50, 50, 240, 130, flags, 0, 0, 0);
        r.put32(kNewWindow + nw_IDCMPFlags, idcmp);
        window = open_win(r, kNewWindow);
        CHECK(window != 0);
        port = r.get32(window + wd_UserPort);
        const auto room = [&](u32 bytes) {
            return r.exec.raw_alloc(bytes, MEMF_PUBLIC | MEMF_CLEAR);
        };
        text[0] = room(Gadget_SIZEOF);
        text[1] = room(Gadget_SIZEOF);
        bar = room(Gadget_SIZEOF);
        slide = room(Gadget_SIZEOF);
        button = room(Gadget_SIZEOF);
        for (u32 i = 0; i < 2; ++i) {
            string[i] = room(StringInfo_SIZEOF);
            buffer[i] = room(16);
            r.str(buffer[i], i == 0 ? "abc" : "def");
            r.put32(string[i] + si_Buffer, buffer[i]);
            r.put16(string[i] + si_MaxChars, 8);
            r.put16(string[i] + si_NumChars, 3);
        }
        bar_info = room(PropInfo_SIZEOF);
        slide_info = room(PropInfo_SIZEOF);
        put_prop_info(r, bar_info, AUTOKNOB | FREEVERT, 0, 0, MAXBODY, MAXBODY / 2);
        put_prop_info(r, slide_info, AUTOKNOB | FREEHORIZ, 0, 0, MAXBODY / 4, MAXBODY);
        put_gadget(r, text[0], text[1], 10, 10, 80, 10, GFLG_GADGHCOMP, GACT_RELVERIFY,
                   GTYP_STRGADGET | kReqGadget, string[0]);
        put_gadget(r, text[1], bar, 10, 30, 80, 10, GFLG_GADGHCOMP, GACT_RELVERIFY,
                   GTYP_STRGADGET | kReqGadget, string[1]);
        put_gadget(r, bar, slide, 100, 10, 12, 60, GFLG_GADGHNONE, GACT_RELVERIFY,
                   GTYP_PROPGADGET | kReqGadget, bar_info);
        put_gadget(r, slide, button, 10, 50, 82, 12, GFLG_GADGHNONE, GACT_RELVERIFY,
                   GTYP_PROPGADGET | kReqGadget, slide_info);
        put_gadget(r, button, 0, 120, 50, 30, 12, GFLG_GADGHCOMP, GACT_RELVERIFY,
                   GTYP_BOOLGADGET | kReqGadget, 0);
        r.cpu().a[0] = req;
        r.call(Base::Intuition, intuition_lvo::InitRequester);
        r.put16(req + 4, 20);
        r.put16(req + 6, 20);
        r.put16(req + 8, 160);
        r.put16(req + 10, 80);
        r.put32(req + 16, text[0]);
        r.put8(req + 30, 3);
    }

    void request(u32 requester) {
        r.cpu().a[0] = requester;
        r.cpu().a[1] = window;
        CHECK_EQ(r.result(Base::Intuition, intuition_lvo::Request), 1u);
    }

    void end(u32 requester) {
        r.cpu().a[0] = requester;
        r.cpu().a[1] = window;
        r.call(Base::Intuition, intuition_lvo::EndRequest);
    }

    // The pen at a place of the requester.
    u32 pixel(i32 x, i32 y) { return window_pixel(r, window, 20 + x, 20 + y); }

    // The mouse at a place of the requester: the left button pressed, moved
    // and let go.
    void press(i32 x, i32 y) { r.intuition.pointer_event(70 + x, 70 + y, 1, 1, 0, true); }
    void move(i32 x, i32 y) { r.intuition.pointer_event(70 + x, 70 + y, 1, 0, 0, true); }
    void release(i32 x, i32 y) { r.intuition.pointer_event(70 + x, 70 + y, 0, 0, 1, false); }
    void click(i32 x, i32 y) {
        press(x, y);
        release(x, y);
    }

    void type(const char* keys) {
        for (; *keys != 0; ++keys) {
            r.intuition.string_key(static_cast<u8>(*keys));
        }
    }

    // The next message is of this class, gadget and code.
    void hears(u32 idcmp, u32 gadget, u32 code = 0) {
        // What tells of a requester names the window; REQSET has code 1.
        if (idcmp == kReqSet || idcmp == kReqClear) {
            gadget = window;
            code = idcmp == kReqSet ? 1 : 0;
        }
        const u32 msg = get_msg(r, port);
        CHECK(msg != 0);
        if (msg != 0) {
            CHECK_EQ(r.get32(msg + im_Class), idcmp);
            CHECK_EQ(r.get16(msg + im_Code), code);
            if (gadget != 0) {
                CHECK_EQ(r.get32(msg + im_IAddress), gadget);
            }
            reply_msg(r, msg);
        }
    }
    void hears_nothing() { CHECK_EQ(get_msg(r, port), 0u); }
};

// Places the rig's requester at left, top of the size given, with no
// gadgets, filled with pen fill.
void simple_requester(RequesterRig& q, i32 left, i32 top, i32 width, i32 height, u8 fill) {
    q.r.put16(q.req + 4, static_cast<u32>(left));
    q.r.put16(q.req + 6, static_cast<u32>(top));
    q.r.put16(q.req + 8, static_cast<u32>(width));
    q.r.put16(q.req + 10, static_cast<u32>(height));
    q.r.put32(q.req + 16, 0);
    q.r.put8(q.req + 30, fill);
}

struct SeenInfo {
    u32 object = 0;
    u32 info = 0;
    u32 window = 0;
    u32 requester = 0;
    u32 x0 = 0;
    u32 y0 = 0;
    u32 x1 = 0;
    u32 y1 = 0;
    u32 layer = 0;
    u32 rp_layer = 0;
    u32 redraw = 0;
};

struct InfoSpy {
    GfxRig* rig = nullptr;
    Boopsi* boopsi = nullptr;
    std::vector<SeenInfo> seen;
    std::vector<u32> methods;
};

u32 info_spy_dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    InfoSpy& s = *static_cast<InfoSpy*>(ctx);
    native::Bus b(s.rig->machine);
    const u32 method = b.r32(msg);
    s.methods.push_back(method);
    u32 info = 0;
    if (method == OM_SET) {
        info = b.r32(msg + 8);
    } else if (method == GM_LAYOUT || method == GM_RENDER || method == 0x7777) {
        info = b.r32(msg + 4);
    } else {
        return s.boopsi->call_super(cl, object, msg);
    }
    SeenInfo seen;
    seen.object = object;
    seen.info = info;
    if (method == GM_RENDER) {
        seen.redraw = b.r32(msg + 12);
    }
    if (info != 0) {
        seen.window = b.r32(info + gi_Window);
        seen.requester = b.r32(info + gi_Requester);
        seen.x0 = b.r16(info + gi_Domain);
        seen.y0 = b.r16(info + gi_Domain + 2);
        seen.x1 = b.r16(info + gi_Domain + 4);
        seen.y1 = b.r16(info + gi_Domain + 6);
        seen.layer = b.r32(info + gi_Layer);
        const u32 rp = b.r32(info + gi_RastPort);
        seen.rp_layer = rp != 0 ? b.r32(rp + rp_Layer) : 0;
    }
    s.seen.push_back(seen);
    if (method == OM_SET) {
        return s.boopsi->call_super(cl, object, msg);
    }
    if (method == GM_LAYOUT || method == GM_RENDER) {
        return 0;
    }
    return 0x1234;
}

struct SeenInput {
    u32 method = 0;
    u32 object = 0;
    u32 info = 0;
    u32 requester = 0;
    i32 x = 0;
    i32 y = 0;
    u32 event_class = 0;
    u32 event_code = 0;
    u32 abort = 0;
    u32 event_pointer = 0;
};

struct InputSpy {
    GfxRig* rig = nullptr;
    Boopsi* boopsi = nullptr;
    std::vector<SeenInput> events;
    bool hit = true;
    bool verify_release = false;
    bool noreuse_release = false;
    u32 termination = 0;
    u32 goinactive_count = 0;
    u32 abort_count = 0;
    u32 end_requester = 0;
    bool end_on_hit = false;
    u32 window = 0;
    u32 wheel_count = 0;
    u32 wheel_requester = 0;
    i32 wheel_x = 0;
    i32 wheel_y = 0;
    u32 end_key = 0;
    std::function<void()> on_release;  // runs once, within the release
};

i32 signed_word(u32 value) {
    return static_cast<__INT16_TYPE__>(value);
}

u32 input_spy_dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    InputSpy& s = *static_cast<InputSpy*>(ctx);
    native::Bus b(s.rig->machine);
    const u32 method = b.r32(msg);
    if (method == 14) {  // GM_HANDLESCROLL
        const u32 info = b.r32(msg + 4);
        if (info != 0) {
            s.wheel_requester = b.r32(info + gi_Requester);
        }
        const u32 point = b.r32(msg + 16);
        s.wheel_x = signed_word(point >> 16);
        s.wheel_y = signed_word(point);
        ++s.wheel_count;
        return GMR_NOREUSE;
    }
    if (method != GM_HITTEST && method != GM_GOACTIVE && method != GM_HANDLEINPUT &&
        method != GM_GOINACTIVE) {
        if (method == GM_RENDER || method == GM_LAYOUT) {
            return 0;
        }
        return s.boopsi->call_super(cl, object, msg);
    }
    SeenInput seen;
    seen.method = method;
    seen.object = object;
    seen.info = b.r32(msg + 4);
    if (seen.info != 0) {
        seen.requester = b.r32(seen.info + gi_Requester);
    }
    if (method == GM_HITTEST) {
        seen.x = signed_word(b.r16(msg + 8));
        seen.y = signed_word(b.r16(msg + 10));
    } else if (method == GM_GOACTIVE || method == GM_HANDLEINPUT) {
        seen.x = signed_word(b.r16(msg + 16));
        seen.y = signed_word(b.r16(msg + 18));
        if (method == GM_HANDLEINPUT) {
            const u32 event = b.r32(msg + 8);
            seen.event_class = b.r8(event + 4);
            seen.event_code = b.r16(event + 6);
        } else {
            seen.event_pointer = b.r32(msg + 8);
        }
    } else {
        seen.abort = b.r32(msg + 8);
        ++s.goinactive_count;
        if (seen.abort != 0) {
            ++s.abort_count;
        }
    }
    s.events.push_back(seen);
    if (method == GM_HITTEST && !s.end_on_hit) {
        return s.hit ? GMR_GADGETHIT : 0;
    }
    if (method == GM_GOACTIVE) {
        return GMR_MEACTIVE;
    }
    if (method == GM_GOINACTIVE) {
        return 0;
    }
    const bool release = seen.event_class == 2 && seen.event_code == 0xE8;
    if (release && s.on_release) {
        const std::function<void()> run = std::move(s.on_release);
        s.on_release = nullptr;
        run();
    }
    u32 result = GMR_MEACTIVE;
    if (method == GM_HANDLEINPUT && s.end_key != 0 && seen.event_class == 1 &&
        seen.event_code == s.end_key) {
        const u32 termination = b.r32(msg + 12);
        if (termination != 0) {
            b.w32(termination, s.termination);
        }
        result = GMR_NOREUSE | GMR_VERIFY;
    } else if (release && s.verify_release) {
        const u32 termination = b.r32(msg + 12);
        if (termination != 0) {
            b.w32(termination, s.termination);
        }
        result = GMR_NOREUSE | GMR_VERIFY;
    } else if (release && s.noreuse_release) {
        result = GMR_NOREUSE;
    }
    if (s.end_requester != 0 && (method != GM_HANDLEINPUT || release)) {
        const u32 requester = s.end_requester;
        s.end_requester = 0;
        s.rig->cpu().a[0] = requester;
        s.rig->cpu().a[1] = s.window;
        s.rig->call(Base::Intuition, intuition_lvo::EndRequest);
    }
    if (method == GM_HITTEST) {
        return s.hit ? GMR_GADGETHIT : 0;
    }
    return result;
}

struct TracedMethod {
    u32 method = 0;
    u32 first = 0;
    u32 second = 0;
    bool operator==(const TracedMethod&) const = default;
};

struct ButtonTrace {
    GfxRig* rig = nullptr;
    Boopsi* boopsi = nullptr;
    std::vector<TracedMethod> methods;
};

u32 button_trace_dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    ButtonTrace& s = *static_cast<ButtonTrace*>(ctx);
    native::Bus b(s.rig->machine);
    const u32 method = b.r32(msg);
    TracedMethod traced{method, 0, 0};
    switch (method) {
    case GM_GOACTIVE:
    case GM_HANDLEINPUT: {
        const u32 event = b.r32(msg + 8);
        if (event != 0) {
            traced.first = b.r8(event + 4);
            traced.second = b.r16(event + 6);
        }
        break;
    }
    case GM_RENDER:
        traced.first = b.r32(msg + 12);
        break;
    case OM_NOTIFY: {
        const u32 list = b.r32(msg + 4);
        traced.first = b.r32(msg + 12);
        if (list != 0 && b.r32(list) == GA_ID) {
            traced.second = b.r32(list + 4);
        }
        break;
    }
    case GM_GOINACTIVE:
        traced.first = b.r32(msg + 8);
        break;
    default:
        break;
    }
    s.methods.push_back(traced);
    return s.boopsi->call_super(cl, object, msg);
}

u32 spy_gadget(RequesterRig& q, InputSpy& spy, const char* name,
               std::initializer_list<std::pair<u32, u32>> attrs) {
    Boopsi& bo = q.r.intuition.boopsi();
    spy.rig = &q.r;
    spy.boopsi = &bo;
    spy.window = q.window;
    const u32 cl = bo.make_native_class(name, bo.gadget_class(), 0, input_spy_dispatch, &spy);
    CHECK(cl != 0);
    u32 at = kData + 0x800;
    for (const auto& [tag, data] : attrs) {
        q.r.put32(at, tag);
        q.r.put32(at + 4, data);
        at += 8;
    }
    q.r.put32(at, TAG_DONE);
    q.r.put32(at + 4, 0);
    const u32 gadget = bo.new_object(cl, 0, kData + 0x800);
    CHECK(gadget != 0);
    return gadget;
}

void attach_requester_gadget(RequesterRig& q, u32 gadget) {
    q.r.put32(gadget + gg_NextGadget, q.r.get32(q.req + 16));
    q.r.put32(q.req + 16, gadget);
}

// Request shows the requester in the window: its backfill, and its
// gadgets placed from its own corner and size. Its end gadget reports
// GADGETUP, ends it with REQCLEAR and gives back what it covered, and the
// window's own gadgets answer again.
void a_requester_shows_and_ends_with_its_gadget() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    const u32 gad = r.exec.raw_alloc(Gadget_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    put_gadget(r, gad, 0, 20, 20, 40, 14, GFLG_GADGHCOMP, GACT_RELVERIFY, GTYP_BOOLGADGET, 0);
    put_new_window(r, kNewWindow, 50, 50, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    constexpr u32 kReqSet = 0x80;
    constexpr u32 kReqClear = 0x1000;
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_GADGETUP | kReqSet | kReqClear);
    r.put32(kNewWindow + nw_FirstGadget, gad);
    const u32 window = open_win(r, kNewWindow);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    const u32 port = r.get32(window + wd_UserPort);
    CHECK_EQ(window_pixel(r, window, 12, 17), 0u);

    // A 120 by 60 requester at 10,15 filled with pen 1, its end gadget 20
    // pixels up from its bottom.
    const u32 req_gad = r.exec.raw_alloc(Gadget_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    put_gadget(r, req_gad, 0, 10, -20, 40, 14, GFLG_GADGHCOMP | GFLG_RELBOTTOM,
               GACT_RELVERIFY | GACT_ENDGADGET, GTYP_BOOLGADGET | 0x1000, 0);
    const u32 req = kBuffer + 0x100;
    r.cpu().a[0] = req;
    r.call(Base::Intuition, intuition_lvo::InitRequester);
    r.put16(req + 4, 10);
    r.put16(req + 6, 15);
    r.put16(req + 8, 120);
    r.put16(req + 10, 60);
    r.put32(req + 16, req_gad);
    r.put8(req + 30, 1);
    r.cpu().a[0] = req;
    r.cpu().a[1] = window;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::Request), 1u);
    CHECK_EQ(window_pixel(r, window, 12, 17), 1u);
    CHECK_EQ(window_pixel(r, window, 131, 17), 0u);
    CHECK_EQ(r.get32(window + 36), req);
    CHECK_EQ(r.get16(window + 44), 1u);
    CHECK_EQ(r.get32(req + 72), window);
    u32 msg = get_msg(r, port);
    CHECK(msg != 0);
    CHECK_EQ(r.get32(msg + im_Class), kReqSet);
    reply_msg(r, msg);

    // The window's gadget under the requester takes no click.
    r.intuition.pointer_event(75, 75, 1, 1, 0, true);
    r.intuition.pointer_event(75, 75, 0, 0, 1, false);
    CHECK_EQ(get_msg(r, port), 0u);

    // The end gadget sits at 20,54 in the window: 10,15 plus 10,39.
    r.intuition.pointer_event(50 + 25, 50 + 58, 1, 1, 0, true);
    r.intuition.pointer_event(50 + 25, 50 + 58, 0, 0, 1, false);
    msg = get_msg(r, port);
    CHECK(msg != 0);
    CHECK_EQ(r.get32(msg + im_Class), IDCMP_GADGETUP);
    CHECK_EQ(r.get32(msg + im_IAddress), req_gad);
    reply_msg(r, msg);
    msg = get_msg(r, port);
    CHECK(msg != 0);
    CHECK_EQ(r.get32(msg + im_Class), kReqClear);
    reply_msg(r, msg);
    CHECK_EQ(window_pixel(r, window, 12, 17), 0u);
    CHECK_EQ(r.get32(window + 36), 0u);
    CHECK_EQ(r.get16(window + 44), 0u);

    r.intuition.pointer_event(75, 75, 1, 1, 0, true);
    r.intuition.pointer_event(75, 75, 0, 0, 1, false);
    msg = get_msg(r, port);
    CHECK(msg != 0);
    CHECK_EQ(r.get32(msg + im_Class), IDCMP_GADGETUP);
    CHECK_EQ(r.get32(msg + im_IAddress), gad);
    reply_msg(r, msg);
}

// The same of a gadget in a requester.
void a_toggle_gadget_of_a_requester_keeps_its_state() {
    GfxRig r;
    put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
    CHECK(open_new(r, kNewScreen) != 0);
    put_new_window(r, kNewWindow, 50, 50, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_GADGETUP);
    const u32 window = open_win(r, kNewWindow);
    CHECK(window != 0);
    const u32 gad = r.exec.raw_alloc(Gadget_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    put_gadget(r, gad, 0, 10, 10, 40, 14, GFLG_GADGHCOMP, GACT_RELVERIFY | GACT_TOGGLESELECT,
               GTYP_BOOLGADGET | 0x1000, 0);
    const u32 req = kBuffer + 0x100;
    r.cpu().a[0] = req;
    r.call(Base::Intuition, intuition_lvo::InitRequester);
    r.put16(req + 4, 10);
    r.put16(req + 6, 15);
    r.put16(req + 8, 120);
    r.put16(req + 10, 60);
    r.put32(req + 16, gad);
    r.put8(req + 30, 1);
    r.cpu().a[0] = req;
    r.cpu().a[1] = window;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::Request), 1u);
    const auto stands = [&](bool on) {
        CHECK_EQ((r.get16(gad + gg_Flags) & GFLG_SELECTED) != 0, on);
        CHECK_EQ(window_pixel(r, window, 25, 30), on ? 2u : 1u);
    };
    stands(false);
    for (const bool on : {true, false, true}) {
        r.intuition.pointer_event(75, 80, 1, 1, 0, true);
        stands(on);
        r.intuition.pointer_event(75, 80, 0, 0, 1, false);
        stands(on);
    }
    r.intuition.pointer_event(75, 80, 1, 1, 0, true);
    stands(false);
    r.intuition.pointer_event(200, 140, 1, 0, 0, true);
    r.intuition.pointer_event(200, 140, 0, 0, 1, false);
    stands(true);

    // Without GACT_RELVERIFY it stays as the press left it.
    r.put16(gad + gg_Activation, GACT_IMMEDIATE | GACT_TOGGLESELECT);
    r.intuition.pointer_event(75, 80, 1, 1, 0, true);
    stands(false);
    r.intuition.pointer_event(200, 140, 1, 0, 0, true);
    r.intuition.pointer_event(200, 140, 0, 0, 1, false);
    stands(false);
}

// Request draws the string and proportional gadgets of the requester from
// its own corner, and RefreshGList and NewModifyProp draw them there again.
void a_requester_draws_its_string_and_prop_gadgets() {
    RequesterRig q;
    GfxRig& r = q.r;
    q.request(q.req);
    // The fields are pen 0 on the requester's pen 3, with the text in pen 1.
    CHECK_EQ(q.pixel(5, 5), 3u);
    CHECK_EQ(q.pixel(88, 15), 0u);
    CHECK_EQ(q.pixel(88, 35), 0u);
    const auto inked = [&](i32 x0, i32 y0, i32 x1, i32 y1) {
        u32 count = 0;
        for (i32 y = y0; y <= y1; ++y) {
            for (i32 x = x0; x <= x1; ++x) {
                count += q.pixel(x, y) == 1 ? 1 : 0;
            }
        }
        return count;
    };
    CHECK(inked(10, 10, 33, 19) != 0);
    CHECK(inked(10, 30, 33, 39) != 0);
    // The upright bar's knob fills its upper half: its last row is in pen 1.
    CHECK_EQ(q.pixel(105, 38), 1u);
    CHECK_EQ(q.pixel(105, 60), 0u);

    // New text and a new pot show in the requester.
    const u32 before = inked(10, 10, 33, 19);
    r.str(q.buffer[0], "...");
    r.cpu().a[0] = q.text[0];
    r.cpu().a[1] = q.window;
    r.cpu().a[2] = q.req;
    r.cpu().d[0] = 1;
    r.call(Base::Intuition, intuition_lvo::RefreshGList);
    CHECK(inked(10, 10, 33, 19) < before);
    r.cpu().a[0] = q.bar;
    r.cpu().a[1] = q.window;
    r.cpu().a[2] = q.req;
    r.cpu().d[0] = AUTOKNOB | FREEVERT;
    r.cpu().d[1] = 0;
    r.cpu().d[2] = MAXPOT;
    r.cpu().d[3] = MAXBODY;
    r.cpu().d[4] = MAXBODY / 2;
    r.cpu().d[5] = 1;
    r.call(Base::Intuition, intuition_lvo::NewModifyProp);
    CHECK_EQ(q.pixel(105, 38), 0u);
    CHECK_EQ(q.pixel(105, 41), 2u);
    CHECK_EQ(q.pixel(105, 68), 1u);

    q.end(q.req);
    CHECK_EQ(q.pixel(5, 5), 0u);
    CHECK_EQ(q.pixel(105, 41), 0u);
}

// OffGadget dots a disabled string or proportional gadget with the
// window's detail pen as it does a boolean one, and OnGadget takes the dots
// away.
void a_disabled_string_or_prop_gadget_is_ghosted() {
    RequesterRig q;
    GfxRig& r = q.r;
    r.put8(q.window + wd_DetailPen, 1);
    q.request(q.req);
    // The dots stand at x mod 4 = 1 in the window's even rows. The string's
    // field is empty at 81,14 and the bar's track at 105,50 of the requester,
    // which are 101,34 and 125,70 of the window.
    const auto dotted = [&](u32 gadget, i32 x, i32 y) {
        const u32 plain = q.pixel(x, y);
        CHECK(plain != 1);
        r.cpu().a[0] = gadget;
        r.cpu().a[1] = q.window;
        r.cpu().a[2] = q.req;
        r.call(Base::Intuition, intuition_lvo::OffGadget);
        CHECK_EQ(q.pixel(x, y), 1u);
        CHECK_EQ(q.pixel(x + 1, y), plain);
        r.cpu().a[0] = gadget;
        r.cpu().a[1] = q.window;
        r.cpu().a[2] = q.req;
        r.call(Base::Intuition, intuition_lvo::OnGadget);
        CHECK_EQ(q.pixel(x, y), plain);
    };
    dotted(q.text[0], 81, 14);
    dotted(q.bar, 105, 50);
}

// A string gadget shows its Border round its field and its GadgetText.
void a_string_gadget_shows_its_border_and_text() {
    RequesterRig q;
    GfxRig& r = q.r;
    const u32 border = kBuffer + 0x40;
    const u32 points = kBuffer + 0x60;
    const i32 frame[5][2] = {{-2, -2}, {81, -2}, {81, 11}, {-2, 11}, {-2, -2}};
    for (u32 i = 0; i < 5; ++i) {
        r.put16(points + i * 4, static_cast<u32>(frame[i][0]));
        r.put16(points + i * 4 + 2, static_cast<u32>(frame[i][1]));
    }
    r.put16(border, 0);
    r.put16(border + 2, 0);
    r.put8(border + 4, 2);
    r.put8(border + 5, 0);
    r.put8(border + 6, JAM1);
    r.put8(border + 7, 5);
    r.put32(border + 8, points);
    r.put32(border + 12, 0);
    r.put32(q.text[1] + gg_GadgetRender, border);
    // A text in pen 1 over JAM2's pen 2, two lines under the field.
    const u32 label = kBuffer;
    r.str(kTitle, "X");
    r.put8(label, 1);
    r.put8(label + 1, 2);
    r.put8(label + 2, JAM2);
    r.put16(label + 4, 0);
    r.put16(label + 6, 13);
    r.put32(label + 8, 0);
    r.put32(label + 12, kTitle);
    r.put32(label + 16, 0);
    r.put32(q.text[1] + gg_GadgetText, label);
    q.request(q.req);
    CHECK_EQ(q.pixel(8, 28), 2u);
    CHECK_EQ(q.pixel(91, 41), 2u);
    CHECK_EQ(q.pixel(9, 35), 3u);
    CHECK_EQ(q.pixel(88, 35), 0u);
    CHECK_EQ(q.pixel(17, 43), 2u);
}

// The program hears nothing of a click on a string gadget or in a window
// with a requester, neither the press nor the release.
void a_click_intuition_takes_is_not_reported() {
    RequesterRig q;
    GfxRig& r = q.r;
    const u32 gad = r.exec.raw_alloc(Gadget_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    put_gadget(r, gad, 0, 10, 100, 80, 10, GFLG_GADGHCOMP, GACT_RELVERIFY, GTYP_STRGADGET,
               q.string[1]);
    r.cpu().a[0] = q.window;
    r.cpu().a[1] = gad;
    r.cpu().d[0] = 0;
    r.result(Base::Intuition, intuition_lvo::AddGadget);
    r.intuition.pointer_event(50 + 40, 50 + 104, 1, 1, 0, true);
    r.intuition.pointer_event(50 + 40, 50 + 104, 0, 0, 1, false);
    CHECK(r.intuition.string_active());
    q.hears_nothing();
    // The end of no requester leaves a window's gadget be.
    q.end(0);
    CHECK(r.intuition.string_active());
    r.intuition.string_key('\r');
    q.hears(IDCMP_GADGETUP, gad, 0);

    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    q.click(3, 3);
    q.hears_nothing();
    r.intuition.pointer_event(50 + 40, 50 + 104, 1, 1, 0, true);
    r.intuition.pointer_event(50 + 40, 50 + 104, 0, 0, 1, false);
    CHECK(!r.intuition.string_active());
    q.hears_nothing();
    q.end(q.req);
    q.hears(RequesterRig::kReqClear, 0);
    r.intuition.pointer_event(50 + 200, 50 + 110, 1, 1, 0, true);
    q.hears(IDCMP_MOUSEBUTTONS, 0, SELECTDOWN);
    r.intuition.pointer_event(50 + 200, 50 + 110, 0, 0, 1, false);
    q.hears(IDCMP_MOUSEBUTTONS, 0, SELECTUP);
}

// A press on a string gadget of a requester puts the cursor under the
// pointer and the keys edit its text there. A press elsewhere ends the
// editing without a word and still reaches what it is on. Return reports
// GADGETUP, and a disabled gadget takes no press.
void a_string_gadget_of_a_requester_is_edited() {
    RequesterRig q;
    GfxRig& r = q.r;
    r.put16(q.text[0] + gg_Activation, GACT_RELVERIFY | GACT_IMMEDIATE);
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    q.click(10 + 8 + 2, 14);
    CHECK(r.intuition.string_active());
    q.hears(IDCMP_GADGETDOWN, q.text[0]);
    q.hears_nothing();
    CHECK_EQ(r.get16(q.string[0] + si_BufferPos), 1u);
    // The cursor is the second cell complemented.
    CHECK_EQ(q.pixel(25, 11), 3u);
    CHECK_EQ(q.pixel(41, 11), 0u);
    q.type("xy");
    CHECK(r.read_str(q.buffer[0]) == "axybc");
    CHECK_EQ(q.pixel(41, 11), 3u);

    // On to the other one, and then to the boolean gadget.
    q.click(80, 34);
    CHECK(r.intuition.string_active());
    q.type("g");
    CHECK(r.read_str(q.buffer[0]) == "axybc");
    CHECK(r.read_str(q.buffer[1]) == "defg");
    q.hears_nothing();
    q.click(125, 55);
    CHECK(!r.intuition.string_active());
    q.hears(IDCMP_GADGETUP, q.button);
    q.click(20, 34);
    q.click(3, 3);
    CHECK(!r.intuition.string_active());
    q.hears_nothing();

    q.click(20, 34);
    q.type("\n");
    CHECK(!r.intuition.string_active());
    q.hears(IDCMP_GADGETUP, q.text[1], 0);

    r.put16(q.text[1] + gg_Flags, GFLG_GADGHCOMP | GFLG_DISABLED);
    q.click(20, 34);
    CHECK(!r.intuition.string_active());
    q.hears_nothing();
}

// SetEditHook puts a hook over the editing of every string gadget. It is
// asked with a struct SGWork of the text and says what follows in its
// Actions; the hook it is given back does the usual editing, which one may
// call to have the key edited as it always was. Without a hook of its own
// Intuition's own does the editing.
void a_global_hook_edits_string_gadgets() {
    RequesterRig q;
    GfxRig& r = q.r;
    r.put16(q.text[0] + gg_Activation, GACT_RELVERIFY | GACT_IMMEDIATE);
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    q.click(10 + 8 + 2, 14);
    CHECK(r.intuition.string_active());
    q.hears(IDCMP_GADGETDOWN, q.text[0]);
    CHECK_EQ(r.get16(q.string[0] + si_BufferPos), 1u);

    // The hook's code and the hook itself, where the requester keeps nothing.
    constexpr u32 kCode = kData + 0x1D00;
    constexpr u32 kHook = kData + 0x1E00;
    const auto put_code = [&](const u16* code, u32 count) {
        for (u32 i = 0; i < count; ++i) {
            r.put16(kCode + i * 2, code[i]);
        }
        r.jit.flush();
    };
    const auto set_hook = [&](u32 hook) {
        r.cpu().a[0] = hook;
        return r.result(Base::Intuition, intuition_lvo::SetEditHook);
    };

    // A hook that answers without touching the SGWork leaves the text as it
    // is. The hook it is given back is a real one of its own.
    const u16 nothing[] = {0x7001, 0x4E75};  // moveq #1,d0; rts
    put_code(nothing, 2);
    r.put32(kHook + 8, kCode);
    const u32 own = set_hook(kHook);
    CHECK(own != 0);
    CHECK(r.get32(own + 8) != 0);
    q.type("x");
    CHECK(r.read_str(q.buffer[0]) == "abc");

    // What the hook leaves in the WorkBuffer is the text, when it says
    // SGA_USE.
    const u16 writes[] = {0x206A, 0x0008,                    // movea.l sgw_WorkBuffer(a2),a0
                          0x10BC, 0x005A,                    // move.b #'Z',(a0)
                          0x257C, 0x0000, 0x0001, 0x001E,    // move.l #SGA_USE,sgw_Actions(a2)
                          0x7001, 0x4E75};                   // moveq #1,d0; rts
    put_code(writes, 10);
    q.type("x");
    CHECK(r.read_str(q.buffer[0]) == "Zbc");

    // A hook that gives the key to the one it was given back has it edited
    // as usual, and the cursor goes on.
    const u16 passes[] = {0x207C, static_cast<u16>(own >> 16), static_cast<u16>(own),
                          0x2F28, 0x0008, 0x4E75};  // movea.l #own,a0; move.l h_Entry(a0),-(sp); rts
    put_code(passes, 6);
    q.type("x");
    CHECK(r.read_str(q.buffer[0]) == "Zxbc");
    const u32 at = r.get16(q.string[0] + si_BufferPos);
    r.intuition.string_key(0x9B);
    r.intuition.string_key('C');
    CHECK_EQ(r.get16(q.string[0] + si_BufferPos), at + 1);

    // The hook never hears of more characters than its WorkBuffer holds.
    constexpr u32 kHeard = kData + 0x1F00;
    const u16 hears[] = {0x33EA, 0x001C, kHeard >> 16, kHeard & 0xFFFF,  // move.w sgw_NumChars(a2)
                         0x7001, 0x4E75};                                // moveq #1,d0; rts
    put_code(hears, 6);
    const u32 count = r.get16(q.string[0] + si_NumChars);
    r.put16(q.string[0] + si_NumChars, 5000);
    q.type("x");
    CHECK_EQ(r.get16(kHeard), r.get16(q.string[0] + si_MaxChars) - 1u);
    r.put16(q.string[0] + si_NumChars, count);

    // Its Modes are those the gadget's StringExtend asks for, with
    // SGM_LONGINT for a number.
    const u16 modes[] = {0x23EA, 0x0010, kHeard >> 16, kHeard & 0xFFFF,  // move.l sgw_Modes(a2)
                         0x7001, 0x4E75};                                // moveq #1,d0; rts
    put_code(modes, 6);
    r.put32(kHeard, 0xFFFFFFFF);
    q.type("x");
    CHECK_EQ(r.get32(kHeard), 0u);
    const u32 extend = r.exec.raw_alloc(StringExtend_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    r.put32(extend + sex_InitialModes, SGM_NOFILTER);
    r.put32(q.string[0] + si_Extension, extend);
    r.put16(q.text[0] + gg_Flags, GFLG_GADGHCOMP | GFLG_STRINGEXTEND);
    r.put16(q.text[0] + gg_Activation, GACT_RELVERIFY | GACT_IMMEDIATE | GACT_LONGINT);
    q.type("x");
    CHECK_EQ(r.get32(kHeard), SGM_NOFILTER | reaction::SGM_LONGINT);
    r.put32(q.string[0] + si_Extension, 0);
    r.put16(q.text[0] + gg_Flags, GFLG_GADGHCOMP);
    r.put16(q.text[0] + gg_Activation, GACT_RELVERIFY | GACT_IMMEDIATE);
    r.exec.raw_free(extend, StringExtend_SIZEOF);
    put_code(passes, 6);

    // Return ends the editing, as it does without a hook.
    q.type("\n");
    CHECK(!r.intuition.string_active());
    q.hears(IDCMP_GADGETUP, q.text[0], 0);

    // Without a hook of its own the editing is Intuition's own again, and
    // what SetEditHook gives back is the hook it took.
    CHECK_EQ(set_hook(0), kHook);
    CHECK_EQ(set_hook(0), own);
    q.click(10 + 8 + 2, 14);
    CHECK(r.intuition.string_active());
    q.type("y");
    CHECK(r.read_str(q.buffer[0]) == "Zyxbc");

    // A hooked key takes no memory of its own.
    const u32 before = r.exec.free_bytes();
    q.type("z");
    CHECK_EQ(r.exec.free_bytes(), before);
    q.end(q.req);
}

// SGA_BEEP from an editing hook flashes the screen of the gadget's window,
// through DisplayBeep, so a patch on that vector sees the call.
void a_hook_that_asks_for_a_beep_flashes_the_screen() {
    RequesterRig q;
    GfxRig& r = q.r;
    r.intuition.set_clock(fake_clock);
    g_fake_time_us = 10000000ULL;
    r.put16(q.text[0] + gg_Activation, GACT_RELVERIFY | GACT_IMMEDIATE);
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    q.click(10 + 8 + 2, 14);
    CHECK(r.intuition.string_active());
    q.hears(IDCMP_GADGETDOWN, q.text[0]);
    const u32 screen = r.intuition.front_screen();
    CHECK(screen != 0);
    CHECK_EQ(r.get16(screen + sc_Flags) & 0x20, 0u);

    constexpr u32 kCode = kData + 0x1D00;
    constexpr u32 kHook = kData + 0x1E00;
    constexpr u32 kPatch = kData + 0x1F00;
    constexpr u32 kSeen = kData + 0x1F80;
    const auto put_code = [&](u32 at, const u16* code, u32 count) {
        for (u32 i = 0; i < count; ++i) {
            r.put16(at + i * 2, code[i]);
        }
        r.jit.flush();
    };
    const u16 beep[] = {0x257C, 0x0000, static_cast<u16>(reaction::SGA_BEEP), 0x001E,
                        0x7001, 0x4E75};
    put_code(kCode, beep, 6);
    r.put32(kHook + 8, kCode);
    r.cpu().a[0] = kHook;
    CHECK(r.result(Base::Intuition, intuition_lvo::SetEditHook) != 0);
    q.type("x");
    CHECK((r.get16(screen + sc_Flags) & 0x20) != 0);
    CHECK_EQ(r.display.shown[0].screen, screen);

    // A patch on DisplayBeep sees the screen the hook asks to flash.
    r.put32(kSeen, 0);
    const u16 patch[] = {0x23C8, static_cast<u16>(kSeen >> 16), static_cast<u16>(kSeen), 0x4E75};
    put_code(kPatch, patch, 4);
    r.cpu().a[1] = r.base(Base::Intuition);
    r.cpu().a[0] = 0u - intuition_lvo::DisplayBeep;
    r.cpu().d[0] = kPatch;
    CHECK(r.result(Base::Exec, exec_lvo::SetFunction) != 0);
    q.type("y");
    CHECK_EQ(r.get32(kSeen), screen);
}

// SetDMRequest keeps a requester in the window and ClearDMRequest takes it
// back; a double click of the menu button opens the one kept, and neither
// call works while it is showing.
void a_double_click_of_the_menu_button_opens_the_dm_requester() {
    RequesterRig q;
    GfxRig& r = q.r;
    r.intuition.set_clock(fake_clock);
    g_fake_time_us = 5000000;
    const auto right_click = [&]() {
        r.intuition.pointer_event(75, 75, kMouseRight, kMouseRight, 0, false);
        r.intuition.pointer_event(75, 75, 0, 0, kMouseRight, false);
    };
    const auto set_dm = [&]() {
        r.cpu().a[0] = q.window;
        r.cpu().a[1] = q.req;
        return r.result(Base::Intuition, intuition_lvo::SetDMRequest);
    };
    const auto clear_dm = [&]() {
        r.cpu().a[0] = q.window;
        return r.result(Base::Intuition, intuition_lvo::ClearDMRequest);
    };

    CHECK_EQ(clear_dm(), 1u);
    CHECK_EQ(set_dm(), 1u);
    CHECK_EQ(r.get32(q.window + 40), q.req);

    // One press of the menu button opens nothing.
    right_click();
    q.hears(IDCMP_MOUSEBUTTONS, 0, MENUDOWN);
    q.hears(IDCMP_MOUSEBUTTONS, 0, MENUUP);

    // The second within the double-click time opens the requester.
    g_fake_time_us += 200000;
    right_click();
    q.hears(RequesterRig::kReqSet, 0);
    q.hears_nothing();

    // While it is showing, neither call changes anything.
    CHECK_EQ(set_dm(), 0u);
    CHECK_EQ(clear_dm(), 0u);
    q.end(q.req);
    q.hears(RequesterRig::kReqClear, 0);

    // Two presses far apart open nothing.
    g_fake_time_us += 5000000;
    right_click();
    q.hears(IDCMP_MOUSEBUTTONS, 0, MENUDOWN);
    q.hears(IDCMP_MOUSEBUTTONS, 0, MENUUP);
    g_fake_time_us += 5000000;
    right_click();
    q.hears(IDCMP_MOUSEBUTTONS, 0, MENUDOWN);
    q.hears(IDCMP_MOUSEBUTTONS, 0, MENUUP);
    q.hears_nothing();

    CHECK_EQ(clear_dm(), 1u);
    CHECK_EQ(r.get32(q.window + 40), 0u);
    // A double click now opens nothing.
    g_fake_time_us += 200000;
    right_click();
    q.hears(IDCMP_MOUSEBUTTONS, 0, MENUDOWN);
    q.hears(IDCMP_MOUSEBUTTONS, 0, MENUUP);
    g_fake_time_us += 200000;
    right_click();
    q.hears(IDCMP_MOUSEBUTTONS, 0, MENUDOWN);
    q.hears(IDCMP_MOUSEBUTTONS, 0, MENUUP);
    q.hears_nothing();
    g_fake_time_us = 0;
}

// A requester past the window's edge keeps its place and fields: its layer
// is cut at the window's interior, its border keeps its pixels and what it
// covered comes back whole when it ends.
void a_requester_is_not_moved_into_the_window() {
    RequesterRig q;
    GfxRig& r = q.r;
    simple_requester(q, 200, 100, 160, 80, 3);
    const auto snapshot = [&]() {
        std::vector<u32> pixels;
        pixels.reserve(240 * 130);
        for (i32 y = 0; y < 130; ++y) {
            for (i32 x = 0; x < 240; ++x) {
                pixels.push_back(window_pixel(r, q.window, x, y));
            }
        }
        return pixels;
    };
    const std::vector<u32> before = snapshot();
    const i32 border_right = static_cast<i32>(r.get8(q.window + wd_BorderRight));
    const i32 border_bottom = static_cast<i32>(r.get8(q.window + wd_BorderBottom));
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    CHECK_EQ(r.get16(q.req + 4), 200u);
    CHECK_EQ(r.get16(q.req + 6), 100u);
    const u32 layer = r.get32(q.req + 32);
    CHECK(layer != 0);
    CHECK_EQ(r.get16(layer + ly_MinX), 250u);
    CHECK_EQ(r.get16(layer + ly_MinY), 150u);
    CHECK_EQ(r.get16(layer + ly_MaxX), static_cast<u32>(50 + 240 - 1 - border_right));
    CHECK_EQ(r.get16(layer + ly_MaxY), static_cast<u32>(50 + 130 - 1 - border_bottom));
    CHECK_EQ(window_pixel(r, q.window, 205, 105), 3u);
    CHECK_EQ(window_pixel(r, q.window, 240 - border_right, 110),
             before[110 * 240 + (240 - border_right)]);
    CHECK_EQ(window_pixel(r, q.window, 210, 130 - border_bottom),
             before[(130 - border_bottom) * 240 + 210]);
    q.end(q.req);
    q.hears(RequesterRig::kReqClear, 0);
    CHECK(snapshot() == before);
}

// A requester may start before the window's corner: its layer begins there
// and its gadget is hit where it shows.
void a_requester_may_start_outside_the_window() {
    RequesterRig q;
    GfxRig& r = q.r;
    simple_requester(q, -10, -5, 120, 80, 3);
    const u32 gadget = r.exec.raw_alloc(Gadget_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    put_gadget(r, gadget, 0, 20, 20, 30, 12, GFLG_GADGHCOMP, GACT_RELVERIFY,
               GTYP_BOOLGADGET | RequesterRig::kReqGadget, 0);
    r.put32(q.req + 16, gadget);
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    const u32 layer = r.get32(q.req + 32);
    CHECK(layer != 0);
    CHECK_EQ(r.get16(layer + ly_MinX), 40u);
    CHECK_EQ(r.get16(layer + ly_MinY), 45u);
    // The gadget's corner is 10,15 of the window: screen 60,65.
    r.intuition.pointer_event(60, 65, 1, 1, 0, true);
    r.intuition.pointer_event(60, 65, 0, 0, 1, false);
    q.hears(IDCMP_GADGETUP, gadget);
    q.hears_nothing();
    q.end(q.req);
    q.hears(RequesterRig::kReqClear, 0);
}

// A GimmeZeroZero requester's place counts from the window's inner corner.
void a_requester_in_a_gimmezerozero_window_counts_from_the_inner_corner() {
    RequesterRig q(IDCMP_GADGETUP | IDCMP_GADGETDOWN | IDCMP_MOUSEBUTTONS | RequesterRig::kReqSet |
                       RequesterRig::kReqClear,
                   WFLG_ACTIVATE | WFLG_GIMMEZEROZERO);
    GfxRig& r = q.r;
    simple_requester(q, 10, 15, 100, 40, 1);
    const i32 border_left = static_cast<i32>(r.get8(q.window + wd_BorderLeft));
    const i32 border_top = static_cast<i32>(r.get8(q.window + wd_BorderTop));
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    CHECK_EQ(r.get16(q.req + 4), 10u);
    CHECK_EQ(r.get16(q.req + 6), 15u);
    const u32 layer = r.get32(q.req + 32);
    CHECK(layer != 0);
    CHECK_EQ(r.get16(layer + ly_MinX), static_cast<u32>(50 + border_left + 10));
    CHECK_EQ(r.get16(layer + ly_MinY), static_cast<u32>(50 + border_top + 15));
    // The window's inner RastPort counts from the same inner corner.
    CHECK_EQ(window_pixel(r, q.window, 11, 16), 1u);
    q.end(q.req);
    q.hears(RequesterRig::kReqClear, 0);
}

// A POINTREL requester is centred in the window, not placed at the pointer,
// and its fields take the place it got; a requester too large is kept at
// the borders.
void a_pointrel_requester_is_centred() {
    RequesterRig q;
    GfxRig& r = q.r;
    const i32 border_left = static_cast<i32>(r.get8(q.window + wd_BorderLeft));
    const i32 border_top = static_cast<i32>(r.get8(q.window + wd_BorderTop));
    const i32 border_right = static_cast<i32>(r.get8(q.window + wd_BorderRight));
    const i32 border_bottom = static_cast<i32>(r.get8(q.window + wd_BorderBottom));
    r.intuition.pointer_event(400, 300, 0, 0, 0, true);
    struct Case {
        i32 width, height, rel_left, rel_top;
    };
    const Case cases[] = {
        {100, 50, 0, 0},
        {101, 51, 0, 0},
        {100, 50, 5, 7},
        {300, 200, 0, 0},
    };
    for (const Case& c : cases) {
        simple_requester(q, 20, 20, c.width, c.height, 3);
        r.put16(q.req + 12, static_cast<u32>(c.rel_left));
        r.put16(q.req + 14, static_cast<u32>(c.rel_top));
        r.put16(q.req + 28, 1);
        const i32 want_left = std::max(border_left, (240 - c.width) / 2 + c.rel_left);
        const i32 want_top = std::max(border_top, (130 - c.height) / 2 + c.rel_top);
        q.request(q.req);
        q.hears(RequesterRig::kReqSet, 0);
        CHECK_EQ(r.get16(q.req + 4), static_cast<u32>(want_left));
        CHECK_EQ(r.get16(q.req + 6), static_cast<u32>(want_top));
        const u32 layer = r.get32(q.req + 32);
        CHECK(layer != 0);
        CHECK_EQ(r.get16(layer + ly_MinX), static_cast<u32>(50 + want_left));
        CHECK_EQ(r.get16(layer + ly_MinY), static_cast<u32>(50 + want_top));
        CHECK_EQ(r.get16(layer + ly_MaxX),
                 static_cast<u32>(std::min(50 + 240 - 1 - border_right,
                                           50 + want_left + c.width - 1)));
        CHECK_EQ(r.get16(layer + ly_MaxY),
                 static_cast<u32>(std::min(50 + 130 - 1 - border_bottom,
                                           50 + want_top + c.height - 1)));
        CHECK_EQ(window_pixel(r, q.window, want_left + 1, want_top + 1), 3u);
        q.end(q.req);
        q.hears(RequesterRig::kReqClear, 0);
    }
}

// A DMRequest with POINTREL opens where the pointer is, moved by RelLeft
// and RelTop.
void the_menu_button_opens_its_requester_at_the_pointer() {
    RequesterRig q;
    GfxRig& r = q.r;
    simple_requester(q, 20, 20, 100, 50, 3);
    r.put16(q.req + 12, 5);
    r.put16(q.req + 14, 7);
    r.put16(q.req + 28, 1);
    r.intuition.set_clock(fake_clock);
    g_fake_time_us = 5000000;
    const auto right_click = [&]() {
        r.intuition.pointer_event(95, 85, kMouseRight, kMouseRight, 0, false);
        r.intuition.pointer_event(95, 85, 0, 0, kMouseRight, false);
    };
    r.cpu().a[0] = q.window;
    r.cpu().a[1] = q.req;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::SetDMRequest), 1u);
    right_click();
    q.hears(IDCMP_MOUSEBUTTONS, 0, MENUDOWN);
    q.hears(IDCMP_MOUSEBUTTONS, 0, MENUUP);
    g_fake_time_us += 200000;
    right_click();
    q.hears(RequesterRig::kReqSet, 0);
    q.hears_nothing();
    const u32 layer = r.get32(q.req + 32);
    CHECK(layer != 0);
    // The pointer is at 45,35 of the window: 5,7 moved from there.
    CHECK_EQ(r.get16(layer + ly_MinX), static_cast<u32>(50 + 45 + 5));
    CHECK_EQ(r.get16(layer + ly_MinY), static_cast<u32>(50 + 35 + 7));
    q.end(q.req);
    q.hears(RequesterRig::kReqClear, 0);
    g_fake_time_us = 0;
}

// A requester without a size opens and blocks the window, and has no layer.
// Its gadgets show nowhere, drawn again or not.
void a_requester_without_a_size_shows_nothing() {
    RequesterRig q;
    GfxRig& r = q.r;
    simple_requester(q, 20, 20, 0, 0, 3);
    const u32 gadget = r.exec.raw_alloc(Gadget_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    put_gadget(r, gadget, 0, 20, 20, 30, 12, GFLG_SELECTED | GFLG_GADGHCOMP, GACT_RELVERIFY,
               GTYP_BOOLGADGET | RequesterRig::kReqGadget, 0);
    r.put32(q.req + 16, gadget);
    const u32 before = window_pixel(r, q.window, 25, 25);
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    CHECK_EQ(r.get32(q.req + 32), 0u);
    CHECK_EQ(window_pixel(r, q.window, 25, 25), before);
    r.cpu().a[0] = gadget;
    r.cpu().a[1] = q.window;
    r.cpu().a[2] = q.req;
    r.cpu().d[0] = 1;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::RefreshGList), ExitReason::Halt);
    CHECK_EQ(window_pixel(r, q.window, 25, 25), before);
    r.intuition.pointer_event(75, 75, 1, 1, 0, true);
    r.intuition.pointer_event(75, 75, 0, 0, 1, false);
    q.hears_nothing();
    q.end(q.req);
    q.hears(RequesterRig::kReqClear, 0);
}

// A gadget that goes on under the window's border is let go over it only
// where it shows.
void a_release_over_the_border_is_not_over_the_gadget() {
    RequesterRig q;
    GfxRig& r = q.r;
    simple_requester(q, 200, 20, 80, 30, 3);
    const u32 gadget = r.exec.raw_alloc(Gadget_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    put_gadget(r, gadget, 0, 10, 0, 60, 20, GFLG_GADGHCOMP, GACT_RELVERIFY,
               GTYP_BOOLGADGET | RequesterRig::kReqGadget, 0);
    r.put32(q.req + 16, gadget);
    const i32 border = 240 - static_cast<i32>(r.get8(q.window + wd_BorderRight));
    CHECK(border < 240);
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    for (const i32 x : {border - 1, border}) {
        r.intuition.pointer_event(50 + 215, 50 + 30, 1, 1, 0, true);
        CHECK_EQ(r.get16(gadget + gg_Flags) & GFLG_SELECTED, GFLG_SELECTED);
        r.intuition.pointer_event(50 + x, 50 + 30, 0, 0, 1, false);
        CHECK_EQ(r.get16(gadget + gg_Flags) & GFLG_SELECTED, 0u);
        if (x < border) {
            q.hears(IDCMP_GADGETUP, gadget);
        }
        q.hears_nothing();
    }
    q.end(q.req);
    q.hears(RequesterRig::kReqClear, 0);
}

// A boolean gadget drawn by Intuition past the window's right edge stops at
// the border.
void a_boolean_gadget_past_the_edge_is_cut() {
    RequesterRig q;
    GfxRig& r = q.r;
    simple_requester(q, 200, 20, 80, 30, 3);
    const u32 gadget = r.exec.raw_alloc(Gadget_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    put_gadget(r, gadget, 0, 30, 0, 40, 10, GFLG_GADGHCOMP | GFLG_SELECTED, GACT_RELVERIFY,
               GTYP_BOOLGADGET | RequesterRig::kReqGadget, 0);
    r.put32(q.req + 16, gadget);
    const i32 border_right = static_cast<i32>(r.get8(q.window + wd_BorderRight));
    const u32 border_before = window_pixel(r, q.window, 240 - border_right, 25);
    const u32 background = window_pixel(r, q.window, 205, 40);
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    CHECK_EQ(window_pixel(r, q.window, 205, 40), 3u);
    // The selected gadget complements the requester's pen 3 to 0 up to the
    // last column inside the border.
    CHECK_EQ(window_pixel(r, q.window, 240 - border_right - 1, 25), 0u);
    CHECK_EQ(window_pixel(r, q.window, 240 - border_right, 25), border_before);
    q.end(q.req);
    q.hears(RequesterRig::kReqClear, 0);
    CHECK_EQ(window_pixel(r, q.window, 205, 40), background);
}

// Return on a string gadget with GACT_ENDGADGET ends its requester, after
// GADGETUP when it has GACT_RELVERIFY as well. A press elsewhere does not.
void a_string_gadget_ends_its_requester() {
    RequesterRig q;
    GfxRig& r = q.r;
    for (const u32 verify : {u32(GACT_RELVERIFY), 0u}) {
        r.put16(q.text[1] + gg_Activation, GACT_ENDGADGET | verify);
        q.request(q.req);
        q.hears(RequesterRig::kReqSet, 0);
        q.click(20, 34);
        q.click(3, 3);
        q.hears_nothing();
        CHECK_EQ(r.get32(q.window + 36), q.req);
        q.click(20, 34);
        q.type("\n");
        if (verify != 0) {
            q.hears(IDCMP_GADGETUP, q.text[1], 0);
        }
        q.hears(RequesterRig::kReqClear, 0);
        q.hears_nothing();
        CHECK_EQ(r.get32(q.window + 36), 0u);
        CHECK_EQ(q.pixel(20, 34), 0u);
        CHECK_EQ(q.pixel(5, 5), 0u);
    }
}

// Request and EndRequest end the editing of a string gadget they take the
// keys from, without GADGETUP, and leave no cursor behind.
void a_request_ends_the_editing_of_a_string() {
    RequesterRig q;
    GfxRig& r = q.r;
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    q.click(12, 14);
    CHECK_EQ(q.pixel(17, 11), 3u);
    const u32 second = kBuffer + 0x180;
    r.cpu().a[0] = second;
    r.call(Base::Intuition, intuition_lvo::InitRequester);
    r.put16(second + 4, 20);
    r.put16(second + 6, 20);
    r.put16(second + 8, 60);
    r.put16(second + 10, 40);
    r.put8(second + 30, 2);
    q.request(second);
    CHECK(!r.intuition.string_active());
    q.hears(RequesterRig::kReqSet, 0);
    q.end(second);
    q.hears(RequesterRig::kReqClear, 0);
    CHECK_EQ(q.pixel(17, 11), 0u);
    CHECK(!r.intuition.string_active());

    q.click(12, 14);
    CHECK(r.intuition.string_active());
    q.end(q.req);
    CHECK(!r.intuition.string_active());
    q.hears(RequesterRig::kReqClear, 0);
    q.hears_nothing();
    CHECK_EQ(q.pixel(17, 11), 0u);
}

// ActivateGadget starts the editing of a string gadget of the newest
// requester, with GADGETDOWN for GACT_IMMEDIATE, once. For a gadget the
// requester keeps from the keys it does nothing and still says it did.
void activate_gadget_reaches_the_newest_requester() {
    RequesterRig q;
    GfxRig& r = q.r;
    r.put16(q.text[0] + gg_Activation, GACT_RELVERIFY | GACT_IMMEDIATE);
    const u32 gad = r.exec.raw_alloc(Gadget_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    put_gadget(r, gad, 0, 10, 110, 80, 10, GFLG_GADGHCOMP, GACT_RELVERIFY, GTYP_STRGADGET,
               q.string[1]);
    r.cpu().a[0] = q.window;
    r.cpu().a[1] = gad;
    r.cpu().d[0] = 0;
    r.result(Base::Intuition, intuition_lvo::AddGadget);
    const auto activate = [&](u32 gadget, u32 requester) {
        r.cpu().a[0] = gadget;
        r.cpu().a[1] = q.window;
        r.cpu().a[2] = requester;
        CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ActivateGadget), 1u);
    };
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    activate(gad, 0);
    CHECK(!r.intuition.string_active());
    q.hears_nothing();
    activate(q.text[0], q.req);
    CHECK(r.intuition.string_active());
    q.hears(IDCMP_GADGETDOWN, q.text[0]);
    activate(q.text[0], q.req);
    q.click(12, 14);
    q.hears_nothing();
    q.type("z");
    CHECK(r.read_str(q.buffer[0]) == "zabc");
    q.type("\n");
    q.hears(IDCMP_GADGETUP, q.text[0], 0);

    const u32 second = kBuffer + 0x180;
    r.cpu().a[0] = second;
    r.call(Base::Intuition, intuition_lvo::InitRequester);
    q.request(second);
    q.hears(RequesterRig::kReqSet, 0);
    activate(q.text[0], q.req);
    CHECK(!r.intuition.string_active());
    q.hears_nothing();
}

// The knob of a requester's proportional gadget follows the pointer, and a
// press beside it moves it by its body. Both report as in a window.
void a_prop_gadget_of_a_requester_is_dragged() {
    RequesterRig q(IDCMP_GADGETUP | IDCMP_GADGETDOWN | IDCMP_MOUSEBUTTONS | IDCMP_MOUSEMOVE);
    GfxRig& r = q.r;
    r.put16(q.bar + gg_Activation, GACT_RELVERIFY | GACT_IMMEDIATE | GACT_FOLLOWMOUSE);
    r.put16(q.slide + gg_Activation, GACT_RELVERIFY | GACT_IMMEDIATE);
    q.request(q.req);
    q.press(105, 20);
    q.hears(IDCMP_GADGETDOWN, q.bar);
    CHECK((r.get16(q.bar_info + pi_Flags) & KNOBHIT) != 0);
    CHECK((r.get16(q.bar + gg_Flags) & GFLG_SELECTED) != 0);
    // The held knob is in the fill pen. It has 30 rows to go.
    CHECK_EQ(q.pixel(105, 20), 3u);
    q.move(105, 35);
    q.hears(IDCMP_MOUSEMOVE, q.bar);
    CHECK_EQ(r.get16(q.bar_info + pi_VertPot), (MAXPOT + 1) / 2);
    CHECK_EQ(q.pixel(105, 25), 0u);
    CHECK_EQ(q.pixel(105, 26), 2u);
    CHECK_EQ(q.pixel(105, 40), 3u);
    // Far below it the knob stops at the end.
    q.move(105, 100);
    q.hears(IDCMP_MOUSEMOVE, q.bar);
    CHECK_EQ(r.get16(q.bar_info + pi_VertPot), MAXPOT);
    q.release(105, 100);
    q.hears(IDCMP_GADGETUP, q.bar);
    q.hears_nothing();
    CHECK_EQ(r.get16(q.bar_info + pi_Flags) & KNOBHIT, 0u);
    CHECK_EQ(r.get16(q.bar + gg_Flags) & GFLG_SELECTED, 0u);
    CHECK_EQ(q.pixel(105, 60), 0u);

    // Beside the lying one's knob: down and up at the press.
    q.press(80, 56);
    q.hears(IDCMP_GADGETDOWN, q.slide);
    q.hears(IDCMP_GADGETUP, q.slide);
    CHECK_EQ(r.get16(q.slide_info + pi_HorizPot), MAXBODY / 4);
    q.release(80, 56);
    q.hears_nothing();

    r.put16(q.slide + gg_Flags, GFLG_GADGHNONE | GFLG_DISABLED);
    q.click(80, 56);
    q.hears_nothing();
    CHECK_EQ(r.get16(q.slide_info + pi_HorizPot), MAXBODY / 4);
}

// A proportional gadget with GACT_ENDGADGET ends its requester when its
// knob is let go, and at once when the press is beside the knob. When the
// program ends the requester the held knob is let go without a word.
void a_prop_gadget_ends_its_requester() {
    RequesterRig q;
    GfxRig& r = q.r;
    r.put16(q.bar + gg_Activation, GACT_RELVERIFY | GACT_ENDGADGET);
    r.put16(q.slide + gg_Activation, GACT_ENDGADGET);
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    q.press(105, 20);
    q.move(105, 35);
    q.hears_nothing();
    q.release(105, 35);
    q.hears(IDCMP_GADGETUP, q.bar);
    q.hears(RequesterRig::kReqClear, 0);
    q.hears_nothing();
    CHECK_EQ(r.get32(q.window + 36), 0u);
    CHECK_EQ(q.pixel(5, 5), 0u);
    CHECK_EQ(q.pixel(105, 40), 0u);

    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    q.press(80, 56);
    q.hears(RequesterRig::kReqClear, 0);
    q.release(80, 56);
    q.hears_nothing();
    CHECK_EQ(q.pixel(5, 5), 0u);

    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    q.press(105, 35);
    q.end(q.req);
    q.hears(RequesterRig::kReqClear, 0);
    CHECK_EQ(r.get16(q.bar_info + pi_Flags) & KNOBHIT, 0u);
    CHECK_EQ(r.get16(q.bar + gg_Flags) & GFLG_SELECTED, 0u);
    q.move(105, 50);
    q.release(105, 50);
    q.hears_nothing();
    CHECK_EQ(q.pixel(105, 40), 0u);
}

// Tab goes round the string gadgets of a requester that have
// GFLG_TABCYCLE, and Tab with Shift goes back, each with GADGETUP of code 9.
// It does nothing in a gadget without the flag.
void tab_goes_round_the_strings_of_a_requester() {
    RequesterRig q;
    GfxRig& r = q.r;
    const u32 gad = r.exec.raw_alloc(Gadget_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    put_gadget(r, gad, 0, 10, 110, 80, 10, GFLG_GADGHCOMP | GFLG_TABCYCLE, GACT_RELVERIFY,
               GTYP_STRGADGET, q.string[1]);
    r.cpu().a[0] = q.window;
    r.cpu().a[1] = gad;
    r.cpu().d[0] = 0;
    r.result(Base::Intuition, intuition_lvo::AddGadget);
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    q.click(80, 14);
    q.type("\t1");
    q.hears_nothing();
    CHECK(r.read_str(q.buffer[0]) == "abc1");

    r.put16(q.text[0] + gg_Flags, GFLG_GADGHCOMP | GFLG_TABCYCLE);
    r.put16(q.text[1] + gg_Flags, GFLG_GADGHCOMP | GFLG_TABCYCLE);
    q.type("\t");
    q.hears(IDCMP_GADGETUP, q.text[0], 9);
    CHECK(r.intuition.string_active());
    q.type("2");
    CHECK(r.read_str(q.buffer[1]) == "2def");
    q.type("\t3");
    q.hears(IDCMP_GADGETUP, q.text[1], 9);
    CHECK(r.read_str(q.buffer[0]) == "abc13");
    q.type("\x9BZ");
    q.hears(IDCMP_GADGETUP, q.text[0], 9);
    q.type("4");
    CHECK(r.read_str(q.buffer[1]) == "24def");
}

void a_gadget_info_knows_its_requester() {
    RequesterRig q;
    GfxRig& r = q.r;
    const u32 window_info = r.intuition.make_gadget_info(q.window);
    CHECK(window_info != 0);
    CHECK_EQ(r.get32(window_info + gi_Window), q.window);
    CHECK_EQ(r.get32(window_info + gi_Requester), 0u);
    CHECK_EQ(r.get16(window_info + gi_Domain), 0u);
    CHECK_EQ(r.get16(window_info + gi_Domain + 2), 0u);
    CHECK_EQ(r.get16(window_info + gi_Domain + 4), r.get16(q.window + wd_Width));
    CHECK_EQ(r.get16(window_info + gi_Domain + 6), r.get16(q.window + wd_Height));
    r.intuition.free_gadget_info(window_info);

    // An inactive or foreign requester gives no GadgetInfo.
    CHECK_EQ(r.intuition.make_gadget_info(q.window, q.req), 0u);
    CHECK_EQ(r.intuition.make_gadget_info(q.window, 0xFFFFFF00u), 0u);

    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    const u32 info = r.intuition.make_gadget_info(q.window, q.req);
    CHECK(info != 0);
    CHECK_EQ(r.get32(info + gi_Window), q.window);
    CHECK_EQ(r.get32(info + gi_Requester), q.req);
    CHECK_EQ(r.get16(info + gi_Domain), 20u);
    CHECK_EQ(r.get16(info + gi_Domain + 2), 20u);
    CHECK_EQ(r.get16(info + gi_Domain + 4), 160u);
    CHECK_EQ(r.get16(info + gi_Domain + 6), 80u);
    r.intuition.free_gadget_info(info);

    const u32 new2 = kData + 0x600;
    put_new_window(r, new2, 300, 50, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
    const u32 other = open_win(r, new2);
    CHECK(other != 0);
    CHECK_EQ(r.intuition.make_gadget_info(other, q.req), 0u);

    // Its RWindow must still name the window.
    const u32 saved_window = r.get32(q.req + 72);
    r.put32(q.req + 72, other);
    CHECK_EQ(r.intuition.make_gadget_info(q.window, q.req), 0u);
    r.put32(q.req + 72, saved_window);
    const u32 again = r.intuition.make_gadget_info(q.window, q.req);
    CHECK(again != 0);
    r.intuition.free_gadget_info(again);

    q.end(q.req);
    q.hears(RequesterRig::kReqClear, 0);
    CHECK_EQ(r.intuition.make_gadget_info(q.window, q.req), 0u);
}

void gadget_attributes_and_methods_carry_the_requester_info() {
    RequesterRig q;
    GfxRig& r = q.r;
    Boopsi& bo = r.intuition.boopsi();
    InfoSpy spy;
    spy.rig = &r;
    spy.boopsi = &bo;
    const u32 cl =
        bo.make_native_class("infospyclass", bo.gadget_class(), 0, info_spy_dispatch, &spy);
    CHECK(cl != 0);
    const u32 attrs = r.tags(kData + 0x700, {{GA_Width, 23}, {TAG_DONE, 0}});
    const u32 gadget = bo.new_object(
        cl, 0,
        r.tags(kData + 0x740, {{GA_Left, 10}, {GA_Top, 10}, {GA_Width, 20}, {GA_Height, 10},
                               {TAG_DONE, 0}}));
    CHECK(gadget != 0);
    const auto set_attrs = [&](u32 window, u32 requester) {
        spy.seen.clear();
        r.cpu().a[0] = gadget;
        r.cpu().a[1] = window;
        r.cpu().a[2] = requester;
        r.cpu().a[3] = attrs;
        CHECK_EQ(r.call(Base::Intuition, intuition_lvo::SetGadgetAttrsA), ExitReason::Halt);
    };
    set_attrs(q.window, q.req);
    CHECK_EQ(spy.seen.size(), 1u);
    CHECK_EQ(spy.seen[0].info, 0u);
    set_attrs(q.window, 0);
    CHECK_EQ(spy.seen.size(), 1u);
    CHECK(spy.seen[0].info != 0);
    CHECK_EQ(spy.seen[0].window, q.window);
    CHECK_EQ(spy.seen[0].requester, 0u);
    CHECK_EQ(spy.seen[0].x1, r.get16(q.window + wd_Width));
    CHECK_EQ(spy.seen[0].y1, r.get16(q.window + wd_Height));
    set_attrs(q.window, 0xFFFFFF00u);
    CHECK_EQ(spy.seen[0].info, 0u);

    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    set_attrs(q.window, q.req);
    CHECK(spy.seen.size() == 1u && spy.seen[0].info != 0);
    CHECK_EQ(spy.seen[0].window, q.window);
    CHECK_EQ(spy.seen[0].requester, q.req);
    CHECK_EQ(spy.seen[0].x0, 20u);
    CHECK_EQ(spy.seen[0].y0, 20u);
    CHECK_EQ(spy.seen[0].x1, 160u);
    CHECK_EQ(spy.seen[0].y1, 80u);

    constexpr u32 kMsg = kData + 0x800;
    const auto method = [&](u32 window, u32 requester, u32 id, u32 tags) {
        spy.seen.clear();
        for (u32 i = 0; i < 5; ++i) {
            r.put32(kMsg + i * 4, 0);
        }
        r.put32(kMsg, id);
        r.put32(kMsg + 4, tags);
        r.cpu().a[0] = gadget;
        r.cpu().a[1] = window;
        r.cpu().a[2] = requester;
        r.cpu().a[3] = kMsg;
        CHECK_EQ(r.call(Base::Intuition, intuition_lvo::DoGadgetMethodA), ExitReason::Halt);
    };
    method(q.window, q.req, 0x7777, 0);
    CHECK_EQ(spy.seen.size(), 1u);
    CHECK(spy.seen[0].info != 0);
    CHECK_EQ(spy.seen[0].requester, q.req);
    CHECK_EQ(spy.seen[0].x1, 160u);
    CHECK_EQ(spy.seen[0].y1, 80u);
    method(q.window, 0xFFFFFF00u, 0x7777, 0);
    CHECK_EQ(spy.seen.size(), 1u);
    CHECK_EQ(spy.seen[0].info, 0u);

    const u32 set_tags = r.tags(kData + 0x840, {{GA_Width, 31}, {TAG_DONE, 0}});
    method(q.window, q.req, OM_SET, set_tags);
    CHECK_EQ(spy.seen.size(), 1u);
    CHECK(spy.seen[0].info != 0);
    CHECK_EQ(spy.seen[0].requester, q.req);
    CHECK_EQ(r.get32(kMsg + 4), set_tags);
    CHECK(r.get32(kMsg + 8) != 0);
    CHECK_EQ(r.get16(gadget + gg_Width), 31u);

    // One the requester holds has it in its GadgetInfo when none is named,
    // or another.
    const u32 first = r.get32(q.req + 16);
    attach_requester_gadget(q, gadget);
    for (const u32 named : {0u, 0xFFFFFF00u}) {
        set_attrs(q.window, named);
        CHECK_EQ(spy.seen.size(), 1u);
        CHECK_EQ(spy.seen[0].requester, q.req);
        CHECK_EQ(spy.seen[0].layer, r.get32(q.req + 32));
        method(q.window, named, 0x7777, 0);
        CHECK_EQ(spy.seen.size(), 1u);
        CHECK_EQ(spy.seen[0].requester, q.req);
    }
    r.put32(q.req + 16, first);

    q.end(q.req);
    q.hears(RequesterRig::kReqClear, 0);
    method(q.window, q.req, 0x7777, 0);
    CHECK_EQ(spy.seen.size(), 1u);
    CHECK_EQ(spy.seen[0].info, 0u);
    bo.dispose_object(gadget);
}

// A gadget with the requester gadget bit gets nothing while its requester
// is not up: not before Request, not after EndRequest. An open requester
// gets its attributes and methods, window 0 still sets them, and the
// refused calls leave a click to work.
void a_requester_gadget_gets_nothing_while_its_requester_is_down() {
    RequesterRig q;
    GfxRig& r = q.r;
    Boopsi& bo = r.intuition.boopsi();
    InfoSpy spy;
    spy.rig = &r;
    spy.boopsi = &bo;
    const u32 cl = bo.make_native_class("downspyclass", bo.gadget_class(), 0,
                                        info_spy_dispatch, &spy);
    CHECK(cl != 0);
    const u32 gadget = bo.new_object(
        cl, 0,
        r.tags(kData + 0x740, {{GA_Left, 0}, {GA_Top, 0}, {GA_Width, 5}, {GA_Height, 5},
                               {TAG_DONE, 0}}));
    CHECK(gadget != 0);
    r.put16(gadget + gg_GadgetType, GTYP_CUSTOMGADGET | 0x1000);
    const u32 first = r.get32(q.req + 16);
    attach_requester_gadget(q, gadget);

    constexpr u32 kMsg = kData + 0x800;
    constexpr u32 kSentinel = 0xDEADBEEF;
    const auto set_attrs = [&](u32 window, i32 width) {
        spy.seen.clear();
        r.cpu().a[0] = gadget;
        r.cpu().a[1] = window;
        r.cpu().a[2] = q.req;
        r.cpu().a[3] = r.tags(kData + 0x700, {{GA_Width, static_cast<u32>(width)},
                                               {TAG_DONE, 0}});
        return r.result(Base::Intuition, intuition_lvo::SetGadgetAttrsA);
    };
    const auto method = [&](u32 window) {
        spy.seen.clear();
        r.put32(kMsg, 0x7777);
        r.put32(kMsg + 4, kSentinel);
        r.put32(kMsg + 8, kSentinel);
        r.cpu().a[0] = gadget;
        r.cpu().a[1] = window;
        r.cpu().a[2] = q.req;
        r.cpu().a[3] = kMsg;
        return r.result(Base::Intuition, intuition_lvo::DoGadgetMethodA);
    };
    const auto down = [&](u32 width) {
        CHECK_EQ(set_attrs(q.window, 23), 0u);
        CHECK(spy.seen.empty());
        CHECK_EQ(r.get16(gadget + gg_Width), width);
        CHECK_EQ(method(q.window), 0u);
        CHECK(spy.seen.empty());
        CHECK_EQ(r.get32(kMsg + 4), kSentinel);
    };

    // Never opened.
    down(5);

    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    q.click(125, 55);
    q.hears(IDCMP_GADGETUP, q.button);

    // Open, the gadget takes its attributes and methods again.
    CHECK(set_attrs(q.window, 23) != 0u);
    CHECK_EQ(spy.seen.size(), 1u);
    CHECK_EQ(spy.seen[0].requester, q.req);
    CHECK_EQ(r.get16(gadget + gg_Width), 23u);
    CHECK_EQ(method(q.window), 0x1234u);
    CHECK_EQ(spy.seen.size(), 1u);
    CHECK_EQ(spy.seen[0].requester, q.req);
    CHECK(r.get32(kMsg + 4) != kSentinel);
    // Window 0 sets the attribute and sends the method too.
    set_attrs(0, 31);
    CHECK_EQ(spy.seen.size(), 1u);
    CHECK_EQ(spy.seen[0].info, 0u);
    CHECK_EQ(r.get16(gadget + gg_Width), 31u);
    CHECK_EQ(method(0), 0x1234u);
    CHECK_EQ(spy.seen.size(), 1u);
    CHECK_EQ(spy.seen[0].info, 0u);

    q.end(q.req);
    q.hears(RequesterRig::kReqClear, 0);
    down(31);

    r.put32(q.req + 16, first);
    bo.dispose_object(gadget);
}

void gadget_classes_resolve_requester_boxes_from_the_info() {
    RequesterRig q;
    GfxRig& r = q.r;
    Boopsi& bo = r.intuition.boopsi();
    const u32 button_class = bo.find_class_named("buttongclass");
    CHECK(button_class != 0);
    const u32 button = bo.new_object(
        button_class, 0,
        r.tags(kData + 0x700, {{GA_Width, 20}, {GA_RelHeight, static_cast<u32>(-5)},
                               {TAG_DONE, 0}}));
    CHECK(button != 0);
    constexpr u32 kEvent = kData + 0x740;
    constexpr u32 kMsg = kData + 0x780;
    r.put8(kEvent + 4, 2);  // IECLASS_RAWMOUSE
    r.put16(kEvent + 6, 0);
    const auto send_input = [&](u32 requester) {
        r.put32(kMsg, GM_HANDLEINPUT);
        r.put32(kMsg + 4, 0);
        r.put32(kMsg + 8, kEvent);
        r.put32(kMsg + 12, 0);
        r.put32(kMsg + 16, (5u << 16) | 100u);
        r.cpu().a[0] = button;
        r.cpu().a[1] = q.window;
        r.cpu().a[2] = requester;
        r.cpu().a[3] = kMsg;
        CHECK_EQ(r.call(Base::Intuition, intuition_lvo::DoGadgetMethodA), ExitReason::Halt);
    };
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    // Requester height 80: the box's relative height is 75, so y=100 is out.
    send_input(q.req);
    CHECK_EQ(r.get16(button + gg_Flags) & GFLG_SELECTED, 0u);
    // Window height 130: relative height 125, so y=100 is in.
    send_input(0);
    CHECK((r.get16(button + gg_Flags) & GFLG_SELECTED) != 0);
    q.end(q.req);
    q.hears(RequesterRig::kReqClear, 0);
    bo.dispose_object(button);
}

void a_requester_layer_clips_and_moves_its_boopsi_gadgets() {
    RequesterRig q;
    GfxRig& r = q.r;
    Boopsi& bo = r.intuition.boopsi();
    const u32 fill = bo.new_object(
        bo.find_class_named("fillrectclass"), 0,
        r.tags(kData + 0x700, {{IA_Width, 40}, {IA_Height, 10}, {IA_FGPen, 2}, {TAG_DONE, 0}}));
    const u32 button = bo.new_object(
        bo.find_class_named("buttongclass"), 0,
        r.tags(kData + 0x740, {{GA_Left, 140}, {GA_Top, 10}, {GA_Width, 40}, {GA_Height, 10},
                               {GA_Image, fill}, {TAG_DONE, 0}}));
    CHECK(fill != 0 && button != 0);
    const u32 first = r.get32(q.req + 16);
    r.put32(button + gg_NextGadget, first);
    r.put32(q.req + 16, button);
    const u32 outside = q.pixel(160, 12);
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);

    const u32 layer = r.get32(q.req + 32);
    CHECK(layer != 0);
    CHECK_EQ(r.get32(layer + ly_Window), q.window);
    CHECK_EQ(r.get16(layer + ly_MinX), 70u);
    CHECK_EQ(r.get16(layer + ly_MinY), 70u);
    CHECK_EQ(r.get16(layer + ly_MaxX), 229u);
    CHECK_EQ(r.get16(layer + ly_MaxY), 149u);
    const u32 layer_rp = r.get32(layer + ly_rp);
    CHECK(layer_rp != 0);
    CHECK_EQ(r.get32(layer_rp + rp_Layer), layer);
    CHECK_EQ(r.get32(layer_rp + rp_BitMap), r.get32(r.get32(q.window + wd_RPort) + rp_BitMap));
    const u32 screen = r.get32(q.window + wd_WScreen);
    CHECK_EQ(r.get32(screen + sc_LayerInfo + li_top_layer), layer);
    CHECK_EQ(q.pixel(139, 12), 3u);
    CHECK_EQ(q.pixel(145, 12), 2u);
    CHECK_EQ(q.pixel(159, 12), 2u);
    CHECK_EQ(q.pixel(160, 12), outside);
    CHECK_EQ(q.pixel(165, 12), outside);

    r.cpu().a[0] = q.window;
    r.cpu().d[0] = 30;
    r.cpu().d[1] = 20;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::MoveWindow), ExitReason::Halt);
    CHECK_EQ(r.get16(layer + ly_MinX), 100u);
    CHECK_EQ(r.get16(layer + ly_MinY), 90u);
    CHECK_EQ(r.get16(layer + ly_MaxX), 259u);
    CHECK_EQ(r.get16(layer + ly_MaxY), 169u);
    const u32 rp = r.get32(q.window + wd_RPort);
    r.cpu().a[1] = rp;
    r.cpu().d[0] = 3;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::SetAPen), ExitReason::Halt);
    r.cpu().a[1] = rp;
    r.cpu().d[0] = 160;
    r.cpu().d[1] = 30;
    r.cpu().d[2] = 179;
    r.cpu().d[3] = 39;
    CHECK_EQ(r.call(Base::Graphics, graphics_lvo::RectFill), ExitReason::Halt);
    CHECK_EQ(q.pixel(145, 12), 3u);
    r.cpu().a[0] = button;
    r.cpu().a[1] = q.window;
    r.cpu().d[0] = 1;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::RefreshGList), ExitReason::Halt);
    CHECK_EQ(q.pixel(145, 12), 2u);
    CHECK_EQ(q.pixel(159, 12), 2u);
    CHECK_EQ(q.pixel(160, 12), outside);

    CHECK(r.intuition.window_limits(q.window, 40, 40, 600, 400));
    r.intuition.size_window_to(q.window, 140, 80);
    CHECK_EQ(r.get16(q.window + wd_Width), 140u);
    const i32 border_right = static_cast<i32>(r.get8(q.window + wd_BorderRight));
    const i32 border_bottom = static_cast<i32>(r.get8(q.window + wd_BorderBottom));
    CHECK_EQ(r.get16(layer + ly_MaxX), static_cast<u32>(80 + 140 - 1 - border_right));
    CHECK_EQ(r.get16(layer + ly_MaxY), static_cast<u32>(70 + 80 - 1 - border_bottom));

    q.end(q.req);
    q.hears(RequesterRig::kReqClear, 0);
    CHECK_EQ(r.get32(q.req + 32), 0u);
    CHECK_EQ(r.get32(screen + sc_LayerInfo + li_top_layer),
             r.get32(r.get32(q.window + wd_RPort) + rp_Layer));
    r.put32(q.req + 16, first);
    bo.dispose_object(button);
    bo.dispose_object(fill);
}

// Request and its rendering send the requester's gadgets no GM_LAYOUT and
// draw them last first with GREDRAW_REDRAW.
void a_requester_renders_its_boopsi_gadgets_last_first() {
    RequesterRig q;
    GfxRig& r = q.r;
    Boopsi& bo = r.intuition.boopsi();
    InfoSpy spy;
    spy.rig = &r;
    spy.boopsi = &bo;
    const u32 cl = bo.make_native_class("requesterrenderspy", bo.gadget_class(), 0,
                                        info_spy_dispatch, &spy);
    CHECK(cl != 0);
    const u32 gadgets[] = {
        bo.new_object(cl, 0, r.tags(kData + 0x780, {{GA_Height, 10}, {TAG_DONE, 0}})),
        bo.new_object(cl, 0, r.tags(kData + 0x780, {{GA_Height, 10}, {TAG_DONE, 0}})),
        bo.new_object(cl, 0, r.tags(kData + 0x780, {{GA_Height, 10}, {TAG_DONE, 0}})),
    };
    for (const u32 gadget : gadgets) {
        CHECK(gadget != 0);
    }
    spy.methods.clear();
    spy.seen.clear();
    const u32 first = r.get32(q.req + 16);
    // In the list they stand 1, 2, 3.
    r.put32(gadgets[2] + gg_NextGadget, first);
    r.put32(gadgets[1] + gg_NextGadget, gadgets[2]);
    r.put32(gadgets[0] + gg_NextGadget, gadgets[1]);
    r.put32(q.req + 16, gadgets[0]);
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    CHECK(spy.methods == (std::vector<u32>{GM_RENDER, GM_RENDER, GM_RENDER}));
    CHECK_EQ(spy.seen.size(), 3u);
    const u32 layer = r.get32(q.req + 32);
    CHECK(layer != 0);
    for (u32 i = 0; i < 3 && i < spy.seen.size(); ++i) {
        CHECK_EQ(spy.seen[i].object, gadgets[2 - i]);
        CHECK_EQ(spy.seen[i].redraw, GREDRAW_REDRAW);
        CHECK_EQ(spy.seen[i].requester, q.req);
        CHECK_EQ(spy.seen[i].x1, 160u);
        CHECK_EQ(spy.seen[i].y1, 80u);
        CHECK_EQ(spy.seen[i].layer, layer);
        CHECK_EQ(spy.seen[i].rp_layer, layer);
    }
    q.end(q.req);
    q.hears(RequesterRig::kReqClear, 0);
    r.put32(q.req + 16, first);
    for (const u32 gadget : gadgets) {
        bo.dispose_object(gadget);
    }
}

// Two boolean gadgets over one another: the first in the list is drawn last
// and so on top, its complement turning the other's pen 2 to 1.
void the_first_of_two_overlapping_boolean_gadgets_is_on_top() {
    RequesterRig q;
    GfxRig& r = q.r;
    Boopsi& bo = r.intuition.boopsi();
    simple_requester(q, 20, 20, 100, 40, 3);
    const u32 fill = bo.new_object(
        bo.find_class_named("fillrectclass"), 0,
        r.tags(kData + 0x700, {{IA_Width, 60}, {IA_Height, 20}, {IA_FGPen, 2}, {TAG_DONE, 0}}));
    CHECK(fill != 0);
    const u32 top = r.exec.raw_alloc(Gadget_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    const u32 below = r.exec.raw_alloc(Gadget_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    put_gadget(r, top, below, 10, 10, 60, 20, GFLG_SELECTED | GFLG_GADGHCOMP, GACT_RELVERIFY,
               GTYP_BOOLGADGET | RequesterRig::kReqGadget, 0);
    put_gadget(r, below, 0, 10, 10, 60, 20, GFLG_GADGIMAGE | GFLG_GADGHNONE, GACT_RELVERIFY,
               GTYP_BOOLGADGET | RequesterRig::kReqGadget, 0);
    r.put32(below + gg_GadgetRender, fill);
    r.put32(q.req + 16, top);
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    CHECK_EQ(window_pixel(r, q.window, 50, 40), 1u);
    q.end(q.req);
    q.hears(RequesterRig::kReqClear, 0);
    bo.dispose_object(fill);
}

void a_requester_gadget_info_forgets_a_layer_that_is_freed() {
    RequesterRig q;
    GfxRig& r = q.r;
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    const u32 layer = r.get32(q.req + 32);
    CHECK(layer != 0);
    const u32 info = r.intuition.make_gadget_info(q.window, q.req);
    const u32 window_info = r.intuition.make_gadget_info(q.window);
    CHECK(info != 0 && window_info != 0);
    const u32 rp = r.get32(info + gi_RastPort);
    const u32 window_layer = r.get32(window_info + gi_Layer);
    CHECK_EQ(r.get32(info + gi_Layer), layer);
    CHECK_EQ(r.get32(rp + rp_Layer), layer);
    CHECK_EQ(r.get32(rp + rp_BitMap), r.get32(r.get32(q.window + wd_RPort) + rp_BitMap));

    q.end(q.req);
    q.hears(RequesterRig::kReqClear, 0);
    CHECK_EQ(r.get32(q.req + 32), 0u);
    CHECK_EQ(r.get32(info + gi_Layer), 0u);
    CHECK_EQ(r.get32(rp + rp_Layer), 0u);
    CHECK_EQ(r.get32(rp + rp_BitMap), 0u);
    CHECK_EQ(r.get32(window_info + gi_Layer), window_layer);
    r.intuition.free_gadget_info(info);
    r.intuition.free_gadget_info(window_info);
}

void a_requester_layer_is_freed_on_end_close_and_task_end() {
    {
        RequesterRig q;
        GfxRig& r = q.r;
        q.request(q.req);
        q.hears(RequesterRig::kReqSet, 0);
        q.end(q.req);
        q.hears(RequesterRig::kReqClear, 0);
        const u32 baseline = r.exec.free_bytes();
        q.request(q.req);
        q.hears(RequesterRig::kReqSet, 0);
        CHECK(r.get32(q.req + 32) != 0);
        q.end(q.req);
        q.hears(RequesterRig::kReqClear, 0);
        CHECK_EQ(r.get32(q.req + 32), 0u);
        CHECK_EQ(r.exec.free_bytes(), baseline);
    }
    for (const bool task_end : {false, true}) {
        GfxRig r;
        put_new_screen(r, kNewScreen, 640, 400, 2, 0, 1, 0);
        const u32 screen = open_new(r, kNewScreen);
        CHECK(screen != 0);
        put_new_window(r, kNewWindow, 10, 20, 100, 60, WFLG_ACTIVATE, 0, 0, 0);
        const u32 keeper = open_win(r, kNewWindow);
        CHECK(keeper != 0);
        const u32 baseline = r.exec.free_bytes();
        put_new_window(r, kNewWindow, 50, 50, 200, 100, WFLG_ACTIVATE, 0, 0, 0);
        const u32 window = open_win(r, kNewWindow);
        CHECK(window != 0);
        const u32 req = kBuffer + 0x180;
        r.cpu().a[0] = req;
        r.call(Base::Intuition, intuition_lvo::InitRequester);
        r.put16(req + 4, 20);
        r.put16(req + 6, 20);
        r.put16(req + 8, 160);
        r.put16(req + 10, 80);
        r.put8(req + 30, 2);
        r.cpu().a[0] = req;
        r.cpu().a[1] = window;
        CHECK_EQ(r.result(Base::Intuition, intuition_lvo::Request), 1u);
        CHECK(r.get32(req + 32) != 0);
        if (task_end) {
            r.intuition.reclaim_owned_by(r.exec.this_task(), keeper, screen);
        } else {
            r.cpu().a[0] = window;
            CHECK_EQ(r.call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
        }
        CHECK(!r.intuition.window_open(window));
        CHECK_EQ(r.get32(req + 32), 0u);
        CHECK_EQ(r.exec.free_bytes(), baseline);
    }
}

void a_requester_layer_is_freed_when_request_has_no_memory() {
    RequesterRig q;
    GfxRig& r = q.r;
    const u32 before = r.exec.free_bytes();
    std::vector<u32> big;
    for (;;) {
        const u32 at = r.exec.raw_alloc(4096, MEMF_PUBLIC);
        if (at == 0) {
            break;
        }
        big.push_back(at);
    }
    std::vector<u32> tail;
    for (;;) {
        const u32 at = r.exec.raw_alloc(160, MEMF_PUBLIC);
        if (at == 0) {
            break;
        }
        tail.push_back(at);
    }
    r.cpu().a[0] = q.req;
    r.cpu().a[1] = q.window;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::Request), 0u);
    CHECK_EQ(r.get32(q.req + 32), 0u);
    CHECK_EQ(r.get16(q.req + 28) & 0x2000, 0u);
    CHECK_EQ(r.get32(q.window + 36), 0u);
    for (const u32 at : tail) {
        r.exec.raw_free(at, 160);
    }
    for (const u32 at : big) {
        r.exec.raw_free(at, 4096);
    }
    CHECK_EQ(r.exec.free_bytes(), before);
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    CHECK(r.get32(q.req + 32) != 0);
    q.end(q.req);
    q.hears(RequesterRig::kReqClear, 0);
    CHECK_EQ(r.exec.free_bytes(), before);
}

void a_requester_custom_gadget_takes_input_at_its_origin() {
    RequesterRig q;
    GfxRig& r = q.r;
    InputSpy spy;
    spy.verify_release = true;
    spy.termination = 0x42;
    const u32 gadget = spy_gadget(
        q, spy, "requesterinputspy",
        {{GA_Left, 30}, {GA_Top, 20}, {GA_Width, 40}, {GA_Height, 14},
         {GA_RelVerify, 1}, {GA_Immediate, 1}});
    const u32 first = r.get32(q.req + 16);
    attach_requester_gadget(q, gadget);
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);

    q.press(35, 24);
    CHECK(r.intuition.gadget_active(gadget));
    q.hears(IDCMP_GADGETDOWN, gadget);
    CHECK_EQ(spy.events.size(), 3u);
    CHECK_EQ(spy.events[0].method, GM_HITTEST);
    CHECK_EQ(spy.events[0].requester, q.req);
    CHECK_EQ(spy.events[0].x, 5);
    CHECK_EQ(spy.events[0].y, 4);
    CHECK_EQ(spy.events[1].method, GM_GOACTIVE);
    CHECK_EQ(spy.events[1].requester, q.req);
    CHECK_EQ(spy.events[1].x, 5);
    CHECK_EQ(spy.events[1].y, 4);
    CHECK_EQ(spy.events[2].method, GM_HANDLEINPUT);
    CHECK_EQ(spy.events[2].x, 5);
    CHECK_EQ(spy.events[2].y, 4);
    CHECK_EQ(spy.events[2].event_class, 2u);
    CHECK_EQ(spy.events[2].event_code, 0xFFu);

    q.move(37, 25);
    CHECK_EQ(spy.events.size(), 4u);
    CHECK_EQ(spy.events[3].method, GM_HANDLEINPUT);
    CHECK_EQ(spy.events[3].x, 7);
    CHECK_EQ(spy.events[3].y, 5);
    CHECK_EQ(spy.events[3].event_class, 2u);
    CHECK_EQ(spy.events[3].event_code, 0xFFu);

    q.release(35, 24);
    q.hears(IDCMP_GADGETUP, gadget, 0x42);
    q.hears_nothing();
    CHECK(!r.intuition.gadget_active(gadget));
    CHECK_EQ(spy.events.size(), 6u);
    CHECK_EQ(spy.events[4].method, GM_HANDLEINPUT);
    CHECK_EQ(spy.events[4].x, 5);
    CHECK_EQ(spy.events[4].y, 4);
    CHECK_EQ(spy.events[4].event_class, 2u);
    CHECK_EQ(spy.events[4].event_code, 0xE8u);
    CHECK_EQ(spy.events[5].method, GM_GOINACTIVE);
    CHECK_EQ(spy.events[5].abort, 0u);
    CHECK_EQ(spy.goinactive_count, 1u);
    CHECK_EQ(spy.abort_count, 0u);
    CHECK(r.get32(q.req + 32) != 0);

    r.intuition.pointer_event(105, 94, 0, 0, 0, true);
    r.intuition.wheel_event(2);
    CHECK_EQ(spy.wheel_count, 2u);
    CHECK_EQ(spy.wheel_requester, q.req);
    CHECK_EQ(spy.wheel_x, 5);
    CHECK_EQ(spy.wheel_y, 4);

    q.end(q.req);
    q.hears(RequesterRig::kReqClear, 0);
    r.put32(q.req + 16, first);
    r.intuition.boopsi().dispose_object(gadget);
}

void a_requester_custom_gadget_dragged_off_stays_inactive() {
    RequesterRig q;
    GfxRig& r = q.r;
    InputSpy spy;
    spy.noreuse_release = true;
    const u32 gadget = spy_gadget(
        q, spy, "requesterdragon",
        {{GA_Left, 30}, {GA_Top, 20}, {GA_Width, 40}, {GA_Height, 14},
         {GA_RelVerify, 1}, {GA_EndGadget, 1}});
    const u32 first = r.get32(q.req + 16);
    attach_requester_gadget(q, gadget);
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);

    q.press(35, 24);
    CHECK(r.intuition.gadget_active(gadget));
    q.move(5, 5);
    q.release(5, 5);
    CHECK(!r.intuition.gadget_active(gadget));
    CHECK_EQ(spy.events.size(), 6u);
    CHECK_EQ(spy.events[2].method, GM_HANDLEINPUT);
    CHECK_EQ(spy.events[2].x, 5);
    CHECK_EQ(spy.events[2].y, 4);
    CHECK_EQ(spy.events[2].event_code, 0xFFu);
    CHECK_EQ(spy.events[3].method, GM_HANDLEINPUT);
    CHECK_EQ(spy.events[3].x, -25);
    CHECK_EQ(spy.events[3].y, -15);
    CHECK_EQ(spy.events[4].method, GM_HANDLEINPUT);
    CHECK_EQ(spy.events[4].x, -25);
    CHECK_EQ(spy.events[4].y, -15);
    CHECK_EQ(spy.events[4].event_code, 0xE8u);
    CHECK_EQ(spy.events[5].method, GM_GOINACTIVE);
    CHECK_EQ(spy.events[5].abort, 0u);
    CHECK_EQ(spy.goinactive_count, 1u);
    CHECK_EQ(spy.abort_count, 0u);
    CHECK(r.get32(q.req + 32) != 0);
    q.hears_nothing();

    q.end(q.req);
    q.hears(RequesterRig::kReqClear, 0);
    r.put32(q.req + 16, first);
    r.intuition.boopsi().dispose_object(gadget);
}

void a_requester_custom_gadget_ends_it_only_with_verify() {
    for (const bool relverify : {false, true}) {
        RequesterRig q;
        GfxRig& r = q.r;
        InputSpy spy;
        spy.verify_release = true;
        spy.termination = 0x33;
        const u32 gadget = spy_gadget(
            q, spy, "requesterendspy",
            {{GA_Left, 30}, {GA_Top, 20}, {GA_Width, 40}, {GA_Height, 14},
             {GA_RelVerify, relverify ? 1u : 0u}, {GA_EndGadget, 1}});
        const u32 first = r.get32(q.req + 16);
        attach_requester_gadget(q, gadget);
        q.request(q.req);
        q.hears(RequesterRig::kReqSet, 0);

        q.press(35, 24);
        CHECK(r.intuition.gadget_active(gadget));
        q.release(35, 24);
        if (relverify) {
            q.hears(IDCMP_GADGETUP, gadget, 0x33);
        }
        q.hears(RequesterRig::kReqClear, 0);
        q.hears_nothing();
        CHECK(!r.intuition.gadget_active(gadget));
        CHECK_EQ(r.get32(q.req + 32), 0u);
        CHECK_EQ(spy.goinactive_count, 1u);
        CHECK_EQ(spy.abort_count, 0u);

        const u32 attrs = r.tags(kData + 0x880, {{GA_Width, 31}, {TAG_DONE, 0}});
        r.cpu().a[0] = gadget;
        r.cpu().a[1] = q.window;
        r.cpu().a[2] = q.req;
        r.cpu().a[3] = attrs;
        CHECK_EQ(r.call(Base::Intuition, intuition_lvo::SetGadgetAttrsA), ExitReason::Halt);
        CHECK_EQ(r.get16(gadget + gg_Width), 31u);
        r.put32(q.req + 16, first);
        r.intuition.boopsi().dispose_object(gadget);
    }
}

void a_requester_aborts_its_active_custom_gadget() {
    for (u32 end = 0; end < 3; ++end) {
        RequesterRig q;
        GfxRig& r = q.r;
        InputSpy spy;
        const u32 gadget = spy_gadget(
            q, spy, "requesterabortspy",
            {{GA_Left, 30}, {GA_Top, 20}, {GA_Width, 40}, {GA_Height, 14},
             {GA_RelVerify, 1}});
        attach_requester_gadget(q, gadget);
        q.request(q.req);
        q.hears(RequesterRig::kReqSet, 0);
        q.press(35, 24);
        CHECK(r.intuition.gadget_active(gadget));

        if (end == 0) {
            q.end(q.req);
            q.hears(RequesterRig::kReqClear, 0);
        } else if (end == 1) {
            r.intuition.close_window(q.window);
        } else {
            r.intuition.reclaim_owned_by(r.exec.this_task(), 0, 0);
        }
        CHECK(!r.intuition.gadget_active(gadget));
        CHECK_EQ(r.get32(q.req + 32), 0u);
        CHECK_EQ(spy.goinactive_count, 1u);
        CHECK_EQ(spy.abort_count, 1u);

        const usize seen = spy.events.size();
        q.release(35, 24);
        CHECK_EQ(spy.events.size(), seen);
        if (end == 0) {
            q.hears_nothing();
        }
        r.intuition.boopsi().dispose_object(gadget);
    }
}

void a_requester_blocks_a_window_custom_gadget() {
    RequesterRig q;
    GfxRig& r = q.r;
    InputSpy spy;
    InputSpy win_spy;
    const u32 gadget = spy_gadget(
        q, spy, "requesterblockspy",
        {{GA_Left, 30}, {GA_Top, 20}, {GA_Width, 40}, {GA_Height, 14}});
    const u32 first = r.get32(q.req + 16);
    attach_requester_gadget(q, gadget);
    const u32 window_gadget = spy_gadget(
        q, win_spy, "windowblockspy",
        {{GA_Left, 50}, {GA_Top, 85}, {GA_Width, 40}, {GA_Height, 14},
         {GA_RelVerify, 1}});
    r.put32(q.window + wd_FirstGadget, window_gadget);
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);

    q.press(35, 70);
    q.release(35, 70);
    CHECK(!r.intuition.gadget_active(window_gadget));
    CHECK(win_spy.events.empty());

    r.cpu().a[0] = window_gadget;
    r.cpu().a[1] = q.window;
    r.cpu().a[2] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ActivateGadget), 1u);
    CHECK(!r.intuition.gadget_active(window_gadget));
    CHECK(win_spy.events.empty());

    q.end(q.req);
    q.hears(RequesterRig::kReqClear, 0);
    win_spy.verify_release = true;
    win_spy.termination = 0x21;
    q.press(35, 70);
    CHECK(r.intuition.gadget_active(window_gadget));
    q.release(35, 70);
    q.hears(IDCMP_GADGETUP, window_gadget, 0x21);
    CHECK(!r.intuition.gadget_active(window_gadget));
    CHECK_EQ(win_spy.events[0].method, GM_HITTEST);
    CHECK_EQ(win_spy.events[0].x, 5);
    CHECK_EQ(win_spy.events[0].y, 5);

    r.put32(q.window + wd_FirstGadget, 0);
    r.put32(q.req + 16, first);
    r.intuition.boopsi().dispose_object(window_gadget);
    r.intuition.boopsi().dispose_object(gadget);
}

void a_custom_gadget_can_end_its_requester_from_handle_input() {
    RequesterRig q;
    GfxRig& r = q.r;
    InputSpy spy;
    const u32 gadget = spy_gadget(
        q, spy, "requesterhandleendspy",
        {{GA_Left, 30}, {GA_Top, 20}, {GA_Width, 40}, {GA_Height, 14},
         {GA_RelVerify, 1}});
    const u32 first = r.get32(q.req + 16);
    attach_requester_gadget(q, gadget);
    spy.end_requester = q.req;
    spy.window = q.window;
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);

    q.press(35, 24);
    CHECK(r.intuition.gadget_active(gadget));
    q.release(35, 24);
    CHECK(!r.intuition.gadget_active(gadget));
    CHECK_EQ(r.get32(q.req + 32), 0u);
    q.hears(RequesterRig::kReqClear, 0);
    q.hears_nothing();
    CHECK_EQ(spy.goinactive_count, 0u);

    const usize seen = spy.events.size();
    q.move(35, 24);
    CHECK_EQ(spy.events.size(), seen);
    r.put32(q.req + 16, first);
    r.intuition.boopsi().dispose_object(gadget);
}

// A hit test that ends the requester, whatever it answers, ends the press:
// no gadget further on in the ended requester hears of it.
void a_hit_test_that_ends_its_requester_ends_the_press() {
    for (const bool hit : {false, true}) {
        RequesterRig q;
        GfxRig& r = q.r;
        InputSpy under_spy;
        InputSpy spy;
        const std::initializer_list<std::pair<u32, u32>> place = {
            {GA_Left, 30}, {GA_Top, 20}, {GA_Width, 40}, {GA_Height, 14}};
        const u32 under = spy_gadget(q, under_spy, "requesterunderspy", place);
        const u32 gadget = spy_gadget(q, spy, "requesterhitendspy", place);
        const u32 first = r.get32(q.req + 16);
        attach_requester_gadget(q, under);
        attach_requester_gadget(q, gadget);
        spy.hit = hit;
        spy.end_on_hit = true;
        spy.end_requester = q.req;
        q.request(q.req);
        q.hears(RequesterRig::kReqSet, 0);

        q.press(35, 24);
        CHECK_EQ(spy.events.size(), 1u);
        CHECK(under_spy.events.empty());
        CHECK(!r.intuition.gadget_active(gadget));
        CHECK(!r.intuition.gadget_active(under));
        q.release(35, 24);
        q.hears(RequesterRig::kReqClear, 0);
        q.hears_nothing();
        r.put32(q.req + 16, first);
        r.intuition.boopsi().dispose_object(gadget);
        r.intuition.boopsi().dispose_object(under);
    }
}

// Request of a requester that is active already does nothing, so what it
// covers and its layer are kept, and given back, once.
void a_requester_is_active_once() {
    RequesterRig q;
    GfxRig& r = q.r;
    q.request(q.req);
    q.end(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    q.hears(RequesterRig::kReqClear, 0);
    const u32 before = r.exec.free_bytes();
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    const u32 layer = r.get32(q.req + 32);
    r.cpu().a[0] = q.req;
    r.cpu().a[1] = q.window;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::Request), 0u);
    q.hears_nothing();
    CHECK_EQ(r.get32(q.req + 32), layer);
    CHECK_EQ(r.get32(q.req), 0u);
    CHECK_EQ(r.get16(q.window + 44), 1u);
    q.end(q.req);
    q.hears(RequesterRig::kReqClear, 0);
    CHECK_EQ(r.get32(q.window + 36), 0u);
    CHECK_EQ(r.exec.free_bytes(), before);
}

// A window takes any number of requesters, and they may end in any order.
void a_window_takes_many_requesters() {
    constexpr u32 kCount = 100;
    RequesterRig q(0);
    GfxRig& r = q.r;
    q.request(q.req);
    q.end(q.req);
    const u32 before = r.exec.free_bytes();
    const u32 many = r.exec.raw_alloc(112 * kCount, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(many != 0);
    for (u32 i = 0; i < kCount; ++i) {
        r.put16(many + i * 112 + 8, 8);
        r.put16(many + i * 112 + 10, 4);
        q.request(many + i * 112);
    }
    CHECK_EQ(r.get16(q.window + 44), kCount);
    for (u32 i = 0; i < kCount; ++i) {
        q.end(many + (i * 37 % kCount) * 112);
        CHECK_EQ(r.get16(q.window + 44), kCount - 1 - i);
    }
    CHECK_EQ(r.get32(q.window + 36), 0u);
    r.exec.raw_free(many, 112 * kCount);
    CHECK_EQ(r.exec.free_bytes(), before);
}

// A requester that ends between BeginRefresh and EndRefresh takes its layer
// with it: EndRefresh leaves the memory alone.
void a_requester_may_end_during_a_refresh() {
    constexpr u32 kSemaphoreOwner = 40;
    RequesterRig q;
    GfxRig& r = q.r;
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    const u32 layer = r.get32(q.req + 32);
    r.cpu().a[0] = q.window;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::BeginRefresh), ExitReason::Halt);
    q.end(q.req);
    q.hears(RequesterRig::kReqClear, 0);
    // The freed layer's memory, filled so that a write to it shows.
    for (u32 at = 8; at < Layer_SIZEOF; at += 4) {
        r.put32(layer + at, 0xA5A5A5A5);
    }
    r.cpu().a[0] = q.window;
    r.cpu().d[0] = 1;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::EndRefresh), ExitReason::Halt);
    for (u32 at = 8; at < Layer_SIZEOF; at += 4) {
        CHECK_EQ(r.get32(layer + at), 0xA5A5A5A5u);
    }
    const u32 window_layer = r.get32(r.get32(q.window + wd_RPort) + rp_Layer);
    CHECK_EQ(r.get32(window_layer + ly_Lock + kSemaphoreOwner), 0u);
}

// buttongclass as on 3.1: the press tells its ID and shows nothing; the
// 0xFF event asks its hit test and shows it selected; each timer asks
// again and tells the ID, negative off the gadget; the release shows it
// unselected, tells the ID and reports GADGETUP with it; let go off, it
// tells the negative ID and no GADGETUP.
void a_button_traces_its_press_ticks_and_releases() {
    RequesterRig q(IDCMP_GADGETUP | IDCMP_GADGETDOWN | RequesterRig::kReqSet |
                   RequesterRig::kReqClear);
    GfxRig& r = q.r;
    Boopsi& bo = r.intuition.boopsi();
    ButtonTrace trace;
    trace.rig = &r;
    trace.boopsi = &bo;
    const u32 cl = bo.make_native_class("buttontraceclass", bo.find_class_named("buttongclass"), 0,
                                        button_trace_dispatch, &trace);
    CHECK(cl != 0);
    const u32 button = bo.new_object(
        cl, 0, r.tags(kData + 0x700, {{GA_Left, 115}, {GA_Top, 20}, {GA_Width, 40},
                                      {GA_Height, 14}, {GA_ID, 5}, {GA_Immediate, 1},
                                      {GA_RelVerify, 1}, {TAG_DONE, 0}}));
    CHECK(button != 0);
    const u32 first = r.get32(q.req + 16);
    attach_requester_gadget(q, button);
    r.intuition.set_clock(fake_clock);
    g_fake_time_us = 1000000;
    r.intuition.intui_ticks();
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    trace.methods.clear();

    const TracedMethod kHit{GM_HITTEST, 0, 0};
    const TracedMethod kGo{GM_GOACTIVE, 2, 0x68};
    const TracedMethod kNotify{OM_NOTIFY, OPUF_INTERIM, 5};
    const TracedMethod kNotifyOff{OM_NOTIFY, OPUF_INTERIM, 0u - 5u};
    const TracedMethod kMove{GM_HANDLEINPUT, 2, 0xFF};
    const TracedMethod kTimer{GM_HANDLEINPUT, 6, 0xFF};
    const TracedMethod kRender{GM_RENDER, 2, 0};
    const TracedMethod kRelease{GM_HANDLEINPUT, 2, 0xE8};
    const TracedMethod kFinal{OM_NOTIFY, 0, 5};
    const TracedMethod kFinalOff{OM_NOTIFY, 0, 0u - 5u};
    const TracedMethod kInactive{GM_GOINACTIVE, 0, 0};

    q.press(115, 20);
    q.hears(IDCMP_GADGETDOWN, button, 0);
    CHECK(trace.methods ==
          (std::vector<TracedMethod>{kHit, kGo, kNotify, kMove, kHit, kRender}));
    CHECK_EQ(r.get16(button + gg_Flags) & GFLG_SELECTED, GFLG_SELECTED);

    trace.methods.clear();
    g_fake_time_us += 100000;
    r.intuition.intui_ticks();
    CHECK(trace.methods == (std::vector<TracedMethod>{kTimer, kHit, kNotify}));

    trace.methods.clear();
    q.move(115, 70);
    CHECK_EQ(r.get16(button + gg_Flags) & GFLG_SELECTED, 0u);
    CHECK(trace.methods == (std::vector<TracedMethod>{kMove, kHit, kRender}));
    trace.methods.clear();
    g_fake_time_us += 100000;
    r.intuition.intui_ticks();
    CHECK(trace.methods == (std::vector<TracedMethod>{kTimer, kHit, kNotifyOff}));

    trace.methods.clear();
    q.move(115, 20);
    CHECK_EQ(r.get16(button + gg_Flags) & GFLG_SELECTED, GFLG_SELECTED);
    CHECK(trace.methods == (std::vector<TracedMethod>{kMove, kHit, kRender}));
    trace.methods.clear();
    q.release(115, 20);
    q.hears(IDCMP_GADGETUP, button, 5);
    q.hears_nothing();
    CHECK(trace.methods ==
          (std::vector<TracedMethod>{kRelease, kHit, kRender, kFinal, kInactive}));

    trace.methods.clear();
    q.press(115, 20);
    q.hears(IDCMP_GADGETDOWN, button, 0);
    trace.methods.clear();
    q.move(115, 70);
    q.release(115, 70);
    q.hears_nothing();
    CHECK(trace.methods == (std::vector<TracedMethod>{kMove, kHit, kRender, kRelease, kHit,
                                                       kFinalOff, kInactive}));

    q.end(q.req);
    q.hears(RequesterRig::kReqClear, 0);
    r.put32(q.req + 16, first);
    bo.dispose_object(button);
    g_fake_time_us = 0;
}

// A button let go over itself after leaving and returning reports
// GADGETUP; let go off it, it reports nothing more than the press did.
void a_button_released_after_leaving_and_returning_gets_up() {
    RequesterRig q;
    GfxRig& r = q.r;
    Boopsi& bo = r.intuition.boopsi();
    const u32 button = bo.new_object(
        bo.find_class_named("buttongclass"), 0,
        r.tags(kData + 0x700, {{GA_Left, 115}, {GA_Top, 20}, {GA_Width, 40}, {GA_Height, 14},
                               {GA_ID, 5}, {GA_Immediate, 1}, {GA_RelVerify, 1},
                               {TAG_DONE, 0}}));
    CHECK(button != 0);
    const u32 first = r.get32(q.req + 16);
    attach_requester_gadget(q, button);
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);

    q.press(115, 20);
    q.hears(IDCMP_GADGETDOWN, button, 0);
    q.move(115, 70);
    CHECK_EQ(r.get16(button + gg_Flags) & GFLG_SELECTED, 0u);
    q.move(115, 20);
    CHECK_EQ(r.get16(button + gg_Flags) & GFLG_SELECTED, GFLG_SELECTED);
    q.release(115, 20);
    q.hears(IDCMP_GADGETUP, button, 5);
    q.hears_nothing();

    q.press(115, 20);
    q.hears(IDCMP_GADGETDOWN, button, 0);
    q.move(115, 70);
    q.release(115, 70);
    q.hears_nothing();
    CHECK_EQ(r.get16(button + gg_Flags) & GFLG_SELECTED, 0u);

    q.end(q.req);
    q.hears(RequesterRig::kReqClear, 0);
    r.put32(q.req + 16, first);
    bo.dispose_object(button);
}

// A disabled custom gadget is asked whether it is hit, and then takes no
// input and hides the click from the gadgets behind it.
void a_disabled_custom_gadget_is_asked_but_not_activated() {
    RequesterRig q;
    GfxRig& r = q.r;
    InputSpy under_spy;
    InputSpy spy;
    const u32 under = spy_gadget(
        q, under_spy, "requesterdisabledunder",
        {{GA_Left, 30}, {GA_Top, 20}, {GA_Width, 40}, {GA_Height, 14}});
    const u32 gadget = spy_gadget(
        q, spy, "requesterdisabled",
        {{GA_Left, 30}, {GA_Top, 20}, {GA_Width, 40}, {GA_Height, 14}, {GA_Disabled, 1}});
    const u32 first = r.get32(q.req + 16);
    attach_requester_gadget(q, under);
    attach_requester_gadget(q, gadget);
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);

    q.press(35, 24);
    q.hears_nothing();
    CHECK_EQ(spy.events.size(), 1u);
    CHECK_EQ(spy.events[0].method, GM_HITTEST);
    CHECK(under_spy.events.empty());
    CHECK(!r.intuition.gadget_active(gadget));
    CHECK(!r.intuition.gadget_active(under));
    q.release(35, 24);
    q.hears_nothing();

    q.end(q.req);
    q.hears(RequesterRig::kReqClear, 0);
    r.put32(q.req + 16, first);
    r.intuition.boopsi().dispose_object(gadget);
    r.intuition.boopsi().dispose_object(under);
}

// In a window with no requester, a disabled custom gadget uses up the
// click: the window hears neither the press nor the release.
void a_disabled_window_gadget_takes_the_whole_click() {
    RequesterRig q;
    GfxRig& r = q.r;
    InputSpy spy;
    const u32 gadget = spy_gadget(
        q, spy, "windowdisabled",
        {{GA_Left, 30}, {GA_Top, 20}, {GA_Width, 40}, {GA_Height, 14}, {GA_Disabled, 1}});
    r.cpu().a[0] = q.window;
    r.cpu().a[1] = gadget;
    r.cpu().d[0] = 0;
    r.call(Base::Intuition, intuition_lvo::AddGadget);
    // The window is at 50,50.
    r.intuition.pointer_event(90, 75, 0, 0, 0, true);
    r.intuition.pointer_event(90, 75, 1, 1, 0, false);
    CHECK_EQ(spy.events.size(), 1u);
    r.intuition.pointer_event(90, 75, 0, 0, 1, false);
    CHECK_EQ(spy.events.size(), 1u);
    q.hears_nothing();
    // A click beside it still goes to the window.
    r.intuition.pointer_event(200, 160, 1, 1, 0, true);
    q.hears(IDCMP_MOUSEBUTTONS, 0, SELECTDOWN);
    r.intuition.pointer_event(200, 160, 0, 0, 1, false);
    q.hears(IDCMP_MOUSEBUTTONS, 0, SELECTUP);
    r.cpu().a[0] = q.window;
    r.cpu().a[1] = gadget;
    r.call(Base::Intuition, intuition_lvo::RemoveGadget);
    r.intuition.boopsi().dispose_object(gadget);
}

// ActivateGadget gives the custom gadget the pointer relative to itself
// and, with GACT_IMMEDIATE, posts GADGETDOWN; no 0xFF event follows.
void activate_gadget_gives_a_custom_gadget_the_mouse_and_gadgetdown() {
    RequesterRig q(IDCMP_GADGETUP | IDCMP_GADGETDOWN | RequesterRig::kReqSet |
                   RequesterRig::kReqClear);
    GfxRig& r = q.r;
    InputSpy spy;
    const u32 gadget = spy_gadget(
        q, spy, "activatemousespy",
        {{GA_Left, 30}, {GA_Top, 20}, {GA_Width, 40}, {GA_Height, 14}, {GA_Immediate, 1}});
    const u32 first = r.get32(q.req + 16);
    attach_requester_gadget(q, gadget);
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);

    r.intuition.pointer_event(120, 100, 0, 0, 0, true);
    r.cpu().a[0] = gadget;
    r.cpu().a[1] = q.window;
    r.cpu().a[2] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ActivateGadget), 1u);
    q.hears(IDCMP_GADGETDOWN, gadget, 0);
    q.hears_nothing();
    CHECK(r.intuition.gadget_active(gadget));
    CHECK_EQ(spy.events.size(), 1u);
    CHECK_EQ(spy.events[0].method, GM_GOACTIVE);
    CHECK_EQ(spy.events[0].x, 20);
    CHECK_EQ(spy.events[0].y, 10);
    CHECK_EQ(spy.events[0].event_pointer, 0u);

    q.end(q.req);
    q.hears(RequesterRig::kReqClear, 0);
    r.put32(q.req + 16, first);
    r.intuition.boopsi().dispose_object(gadget);
}

// A key that a custom gadget takes while ending itself has its key-up
// swallowed while its requester stays, and delivered to the window when
// the requester ended.
void a_return_key_up_follows_its_requester() {
    for (const bool ends : {false, true}) {
        RequesterRig q(IDCMP_GADGETUP | IDCMP_GADGETDOWN | IDCMP_RAWKEY |
                       RequesterRig::kReqSet | RequesterRig::kReqClear);
        GfxRig& r = q.r;
        InputSpy spy;
        spy.end_key = 0x44;
        spy.termination = 0x66;
        const u32 gadget = spy_gadget(
            q, spy, ends ? "returnendspy" : "returnstayspy",
            {{GA_Left, 30}, {GA_Top, 20}, {GA_Width, 40}, {GA_Height, 14},
             {GA_RelVerify, 1}, {GA_EndGadget, ends ? 1u : 0u}});
        const u32 first = r.get32(q.req + 16);
        attach_requester_gadget(q, gadget);
        q.request(q.req);
        q.hears(RequesterRig::kReqSet, 0);
        q.press(35, 24);
        CHECK(r.intuition.gadget_active(gadget));

        r.intuition.raw_key(0x44, 0);
        q.hears(IDCMP_GADGETUP, gadget, 0x66);
        if (ends) {
            q.hears(RequesterRig::kReqClear, 0);
        }
        CHECK(!r.intuition.gadget_active(gadget));
        r.intuition.raw_key(0x44 | 0x80, 0);
        if (ends) {
            q.hears(IDCMP_RAWKEY, 0, 0x44 | 0x80);
        } else {
            q.hears_nothing();
            q.end(q.req);
            q.hears(RequesterRig::kReqClear, 0);
        }
        r.put32(q.req + 16, first);
        r.intuition.boopsi().dispose_object(gadget);
    }
}

// The key with raw code 0 is released to its window like any other.
void the_first_raw_key_is_released_to_the_window() {
    RequesterRig q(IDCMP_RAWKEY);
    q.r.intuition.raw_key(0, 0);
    q.hears(IDCMP_RAWKEY, 0, 0);
    q.r.intuition.raw_key(0x80, 0);
    q.hears(IDCMP_RAWKEY, 0, 0x80);
    q.hears_nothing();
}

u32 attach_held_spy_gadget(RequesterRig& q, InputSpy& spy, const char* name) {
    const u32 gadget = spy_gadget(
        q, spy, name,
        {{GA_Left, 30}, {GA_Top, 20}, {GA_Width, 40}, {GA_Height, 14},
         {GA_RelVerify, 1}});
    attach_requester_gadget(q, gadget);
    return gadget;
}

// EndRequest from a task returns only once the held custom gadget has let
// go, in the order the gadget and the requester report it.
void a_task_waits_to_end_its_requester_while_a_gadget_is_held() {
    RequesterRig q;
    GfxRig& r = q.r;
    RigTasks tasks(r);
    InputSpy spy;
    spy.verify_release = true;
    spy.termination = 0x42;
    const u32 gadget = attach_held_spy_gadget(q, spy, "heldendspy");
    const u32 first = r.get32(q.req + 16);
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    q.press(35, 24);
    CHECK(r.intuition.gadget_active(gadget));

    bool returned = false;
    const u32 task = tasks.spawn(
        [&] {
            intuition_in_task(r, intuition_lvo::EndRequest, q.req, q.window);
            returned = true;
        },
        "endwaiter");
    CHECK(tasks.run(task));
    CHECK(!returned);
    CHECK(tasks.waiting(task));
    CHECK(r.get32(q.req + 32) != 0);

    q.release(35, 24);
    CHECK(!returned);
    CHECK_EQ(spy.events.size(), 5u);
    CHECK_EQ(spy.events[3].method, GM_HANDLEINPUT);
    CHECK_EQ(spy.events[3].event_code, 0xE8u);
    CHECK_EQ(spy.events[4].method, GM_GOINACTIVE);
    CHECK_EQ(spy.events[4].abort, 0u);
    q.hears(IDCMP_GADGETUP, gadget, 0x42);

    // The woken task may have run already.
    if (!returned) {
        CHECK(tasks.run(task));
    }
    CHECK(returned);
    q.hears(RequesterRig::kReqClear, 0);
    q.hears_nothing();
    CHECK(!r.intuition.gadget_active(gadget));
    CHECK_EQ(r.get32(q.req + 32), 0u);
    r.put32(q.req + 16, first);
    r.intuition.boopsi().dispose_object(gadget);
}

// A task that calls EndRequest while the gadget still works on its
// release waits as well: the gadget is not cut short and its GADGETUP
// comes before REQCLEAR.
void a_task_waits_for_a_gadget_that_is_being_let_go() {
    RequesterRig q;
    GfxRig& r = q.r;
    RigTasks tasks(r);
    InputSpy spy;
    spy.verify_release = true;
    spy.termination = 0x45;
    const u32 gadget = attach_held_spy_gadget(q, spy, "lettinggospy");
    const u32 first = r.get32(q.req + 16);
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    q.press(35, 24);

    bool returned = false;
    u32 task = 0;
    spy.on_release = [&] {
        task = tasks.spawn(
            [&] {
                intuition_in_task(r, intuition_lvo::EndRequest, q.req, q.window);
                returned = true;
            },
            "lateender");
        CHECK(tasks.run(task));
        CHECK(!returned);
        CHECK(tasks.waiting(task));
        CHECK(r.intuition.gadget_active(gadget));
    };
    q.release(35, 24);
    CHECK(task != 0);
    CHECK_EQ(spy.goinactive_count, 1u);
    CHECK_EQ(spy.abort_count, 0u);
    q.hears(IDCMP_GADGETUP, gadget, 0x45);
    CHECK(!tasks.waiting(task));
    if (!returned) {
        CHECK(tasks.run(task));
    }
    CHECK(returned);
    q.hears(RequesterRig::kReqClear, 0);
    q.hears_nothing();
    CHECK_EQ(r.get32(q.req + 32), 0u);
    r.put32(q.req + 16, first);
    r.intuition.boopsi().dispose_object(gadget);
}

// A gadget that stays active once the button is up holds nobody up: the
// task that waited goes on at the release.
void a_gadget_that_stays_active_wakes_the_waiting_task() {
    RequesterRig q;
    GfxRig& r = q.r;
    RigTasks tasks(r);
    InputSpy spy;
    const u32 gadget = attach_held_spy_gadget(q, spy, "staysactivespy");
    const u32 first = r.get32(q.req + 16);
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    q.press(35, 24);
    bool returned = false;
    const u32 task = tasks.spawn(
        [&] {
            intuition_in_task(r, intuition_lvo::EndRequest, q.req, q.window);
            returned = true;
        },
        "staysender");
    CHECK(tasks.run(task));
    CHECK(tasks.waiting(task));

    q.release(35, 24);
    CHECK(returned || !tasks.waiting(task));
    if (!returned) {
        CHECK(tasks.run(task));
    }
    CHECK(returned);
    CHECK_EQ(spy.abort_count, 1u);
    q.hears(RequesterRig::kReqClear, 0);
    q.hears_nothing();
    r.put32(q.req + 16, first);
    r.intuition.boopsi().dispose_object(gadget);
}

// A Request from a task for a second requester waits for the held gadget
// of the first before it opens on top of it.
void a_task_waits_to_request_while_a_gadget_is_held() {
    RequesterRig q;
    GfxRig& r = q.r;
    RigTasks tasks(r);
    InputSpy spy;
    spy.verify_release = true;
    spy.termination = 0x43;
    const u32 gadget = attach_held_spy_gadget(q, spy, "heldrequestspy");
    const u32 first = r.get32(q.req + 16);
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    const u32 second = kBuffer + 0x180;
    r.cpu().a[0] = second;
    r.call(Base::Intuition, intuition_lvo::InitRequester);
    r.put16(second + 4, 50);
    r.put16(second + 6, 30);
    r.put16(second + 8, 80);
    r.put16(second + 10, 40);
    q.press(35, 24);
    CHECK(r.intuition.gadget_active(gadget));

    u32 answer = 0;
    bool returned = false;
    const u32 task = tasks.spawn(
        [&] {
            answer = intuition_in_task(r, intuition_lvo::Request, second, q.window);
            returned = true;
        },
        "requestwaiter");
    CHECK(tasks.run(task));
    CHECK(!returned);
    CHECK(tasks.waiting(task));
    CHECK_EQ(r.get16(q.window + 44), 1u);
    q.hears_nothing();

    q.release(35, 24);
    CHECK(!returned);
    CHECK_EQ(spy.events.size(), 5u);
    CHECK_EQ(spy.events[3].method, GM_HANDLEINPUT);
    CHECK_EQ(spy.events[3].event_code, 0xE8u);
    CHECK_EQ(spy.events[4].method, GM_GOINACTIVE);
    CHECK_EQ(spy.events[4].abort, 0u);
    q.hears(IDCMP_GADGETUP, gadget, 0x43);

    // The woken task may have run already.
    if (!returned) {
        CHECK(tasks.run(task));
    }
    CHECK(returned);
    CHECK_EQ(answer, 1u);
    q.hears(RequesterRig::kReqSet, 0);
    CHECK_EQ(r.get16(q.window + 44), 2u);
    q.end(second);
    q.hears(RequesterRig::kReqClear, 0);
    q.end(q.req);
    q.hears(RequesterRig::kReqClear, 0);
    r.put32(q.req + 16, first);
    r.intuition.boopsi().dispose_object(gadget);
}

// A boolean gadget held in a requester makes EndRequest wait as a custom
// gadget does.
void a_task_waits_to_end_its_requester_while_a_boolean_is_held() {
    RequesterRig q;
    GfxRig& r = q.r;
    RigTasks tasks(r);
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    q.press(125, 55);

    bool returned = false;
    const u32 task = tasks.spawn(
        [&] {
            intuition_in_task(r, intuition_lvo::EndRequest, q.req, q.window);
            returned = true;
        },
        "boolwaiter");
    CHECK(tasks.run(task));
    CHECK(!returned);
    CHECK(tasks.waiting(task));

    q.release(125, 55);
    CHECK(!returned);
    q.hears(IDCMP_GADGETUP, q.button, 0);

    // The woken task may have run already.
    if (!returned) {
        CHECK(tasks.run(task));
    }
    CHECK(returned);
    q.hears(RequesterRig::kReqClear, 0);
    q.hears_nothing();
    CHECK_EQ(r.get32(q.req + 32), 0u);
}

// A held string gadget, of the old kind or a strgclass, does not make
// EndRequest wait: it aborts the editing at once.
void a_held_string_gadget_does_not_make_a_task_wait() {
    {
        RequesterRig q;
        GfxRig& r = q.r;
        RigTasks tasks(r);
        q.request(q.req);
        q.hears(RequesterRig::kReqSet, 0);
        q.press(12, 14);
        CHECK(r.intuition.string_active());
        bool returned = false;
        const u32 task = tasks.spawn(
            [&] {
                intuition_in_task(r, intuition_lvo::EndRequest, q.req, q.window);
                returned = true;
            },
            "stringend");
        // The woken task may have run already.
        if (!returned) {
            CHECK(tasks.run(task));
        }
        CHECK(returned);
        CHECK(!r.intuition.string_active());
        q.hears(RequesterRig::kReqClear, 0);
        q.release(12, 14);
        q.hears_nothing();
    }

    RequesterRig s;
    GfxRig& sr = s.r;
    RigTasks stasks(sr);
    Boopsi& bo = sr.intuition.boopsi();
    const u32 buffer = sr.exec.raw_alloc(32, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(buffer != 0);
    sr.str(buffer, "abc");
    const u32 tags = sr.tags(kData + 0x800,
                             {{GA_Left, 30},
                              {GA_Top, 20},
                              {GA_Width, 40},
                              {GA_Height, 14},
                              {GA_RelVerify, 1},
                              {STRINGA_TextVal, buffer},
                              {STRINGA_MaxChars, 20},
                              {TAG_DONE, 0}});
    const u32 gadget = bo.new_object(bo.find_class_named("strgclass"), 0, tags);
    CHECK(gadget != 0);
    const u32 first = sr.get32(s.req + 16);
    attach_requester_gadget(s, gadget);
    s.request(s.req);
    s.hears(RequesterRig::kReqSet, 0);
    s.press(35, 24);
    CHECK(sr.intuition.gadget_active(gadget));
    bool returned = false;
    const u32 string_task = stasks.spawn(
        [&] {
            intuition_in_task(sr, intuition_lvo::EndRequest, s.req, s.window);
            returned = true;
        },
        "strgclassend");
    CHECK(stasks.run(string_task));
    CHECK(returned);
    CHECK(!sr.intuition.gadget_active(gadget));
    s.hears(RequesterRig::kReqClear, 0);
    s.release(35, 24);
    s.hears_nothing();
    sr.put32(s.req + 16, first);
    bo.dispose_object(gadget);
}

// A direct call from the rig has no task to sleep in: EndRequest aborts
// the held gadget at once, as before.
void a_held_gadget_does_not_wait_without_a_task() {
    RequesterRig q;
    GfxRig& r = q.r;
    InputSpy spy;
    const u32 gadget = attach_held_spy_gadget(q, spy, "notaskheldspy");
    const u32 first = r.get32(q.req + 16);
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    q.press(35, 24);
    CHECK(r.intuition.gadget_active(gadget));

    q.end(q.req);
    q.hears(RequesterRig::kReqClear, 0);
    CHECK(!r.intuition.gadget_active(gadget));
    CHECK_EQ(spy.goinactive_count, 1u);
    CHECK_EQ(spy.abort_count, 1u);
    const usize seen = spy.events.size();
    q.release(35, 24);
    CHECK_EQ(spy.events.size(), seen);
    q.hears_nothing();
    r.put32(q.req + 16, first);
    r.intuition.boopsi().dispose_object(gadget);
}

// Closing the window lets go of the held gadget and wakes the task that
// waits in EndRequest; the requester is gone, so it does nothing.
void closing_the_window_wakes_a_task_waiting_for_a_held_gadget() {
    RequesterRig q;
    GfxRig& r = q.r;
    RigTasks tasks(r);
    InputSpy spy;
    const u32 gadget = attach_held_spy_gadget(q, spy, "closewaitspy");
    const u32 first = r.get32(q.req + 16);
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    q.press(35, 24);
    CHECK(r.intuition.gadget_active(gadget));

    bool returned = false;
    const u32 task = tasks.spawn(
        [&] {
            intuition_in_task(r, intuition_lvo::EndRequest, q.req, q.window);
            returned = true;
        },
        "closewaiter");
    CHECK(tasks.run(task));
    CHECK(!returned);
    CHECK(tasks.waiting(task));

    r.intuition.close_window(q.window);
    CHECK(!returned);
    CHECK(!r.intuition.gadget_active(gadget));
    CHECK_EQ(spy.goinactive_count, 1u);
    CHECK_EQ(spy.abort_count, 1u);
    // The woken task may have run already.
    if (!returned) {
        CHECK(tasks.run(task));
    }
    CHECK(returned);
    const usize seen = spy.events.size();
    q.release(35, 24);
    CHECK_EQ(spy.events.size(), seen);
    r.put32(q.req + 16, first);
    r.intuition.boopsi().dispose_object(gadget);
}

// Two tasks asleep for the same held gadget both wake when it is let go:
// the first ends the requester, the second finds it gone.
void two_tasks_wait_for_a_held_gadget() {
    RequesterRig q;
    GfxRig& r = q.r;
    RigTasks tasks(r);
    InputSpy spy;
    spy.verify_release = true;
    spy.termination = 0x44;
    const u32 gadget = attach_held_spy_gadget(q, spy, "twowaitspy");
    const u32 first = r.get32(q.req + 16);
    q.request(q.req);
    q.hears(RequesterRig::kReqSet, 0);
    q.press(35, 24);
    CHECK(r.intuition.gadget_active(gadget));

    u32 returned = 0;
    const u32 one = tasks.spawn(
        [&] {
            intuition_in_task(r, intuition_lvo::EndRequest, q.req, q.window);
            ++returned;
        },
        "waiterone");
    CHECK(tasks.run(one));
    CHECK(tasks.waiting(one));
    const u32 two = tasks.spawn(
        [&] {
            intuition_in_task(r, intuition_lvo::EndRequest, q.req, q.window);
            ++returned;
        },
        "waitertwo");
    CHECK(tasks.run(two));
    CHECK(tasks.waiting(two));
    CHECK_EQ(returned, 0u);

    q.release(35, 24);
    CHECK_EQ(returned, 0u);
    q.hears(IDCMP_GADGETUP, gadget, 0x44);
    // Either woken task may have run already.
    (void)tasks.run(one);
    (void)tasks.run(two);
    CHECK_EQ(returned, 2u);
    q.hears(RequesterRig::kReqClear, 0);
    q.hears_nothing();
    CHECK_EQ(r.get32(q.req + 32), 0u);
    r.put32(q.req + 16, first);
    r.intuition.boopsi().dispose_object(gadget);
}

// A task that already holds IntuitionBase's lock or the layers' locks
// does not sleep for the gadget, which would deadlock against input.
void a_task_holding_input_locks_does_not_wait_for_a_held_gadget() {
    for (const bool ibase : {true, false}) {
        RequesterRig q;
        GfxRig& r = q.r;
        RigTasks tasks(r);
        Layers layers;
        CHECK(layers.init(r.machine, r.exec));
        layers.set_graphics(r.graphics);
        InputSpy spy;
        const u32 gadget = attach_held_spy_gadget(
            q, spy, ibase ? "ibasewaitspy" : "layerwaitspy");
        const u32 first = r.get32(q.req + 16);
        q.request(q.req);
        q.hears(RequesterRig::kReqSet, 0);
        q.press(35, 24);
        CHECK(r.intuition.gadget_active(gadget));
        const u32 info = r.get32(q.window + wd_WScreen) + sc_LayerInfo;

        bool returned = false;
        const u32 task = tasks.spawn(
            [&, ibase] {
                if (ibase) {
                    const u32 old = intuition_in_task(r, intuition_lvo::LockIBase);
                    intuition_in_task(r, intuition_lvo::EndRequest, q.req, q.window);
                    intuition_in_task(r, intuition_lvo::UnlockIBase, old);
                } else {
                    call_in_task(r, layers.base(), layers_lvo::LockLayers, info);
                    intuition_in_task(r, intuition_lvo::EndRequest, q.req, q.window);
                    call_in_task(r, layers.base(), layers_lvo::UnlockLayers, info);
                }
                returned = true;
            },
            ibase ? "ibaselock" : "layerlock");
        // The woken task may have run already.
        if (!returned) {
            CHECK(tasks.run(task));
        }
        CHECK(returned);
        CHECK(!r.intuition.gadget_active(gadget));
        CHECK_EQ(spy.goinactive_count, 1u);
        CHECK_EQ(spy.abort_count, 1u);
        q.hears(RequesterRig::kReqClear, 0);
        const usize seen = spy.events.size();
        q.release(35, 24);
        CHECK_EQ(spy.events.size(), seen);
        q.hears_nothing();
        r.put32(q.req + 16, first);
        r.intuition.boopsi().dispose_object(gadget);
    }
}

}

int main() {
    a_requester_shows_and_ends_with_its_gadget();
    a_toggle_gadget_of_a_requester_keeps_its_state();
    a_requester_draws_its_string_and_prop_gadgets();
    a_disabled_string_or_prop_gadget_is_ghosted();
    a_string_gadget_shows_its_border_and_text();
    a_click_intuition_takes_is_not_reported();
    a_string_gadget_of_a_requester_is_edited();
    a_global_hook_edits_string_gadgets();
    a_hook_that_asks_for_a_beep_flashes_the_screen();
    a_double_click_of_the_menu_button_opens_the_dm_requester();
    a_requester_is_not_moved_into_the_window();
    a_requester_may_start_outside_the_window();
    a_requester_in_a_gimmezerozero_window_counts_from_the_inner_corner();
    a_pointrel_requester_is_centred();
    the_menu_button_opens_its_requester_at_the_pointer();
    a_requester_without_a_size_shows_nothing();
    a_release_over_the_border_is_not_over_the_gadget();
    a_boolean_gadget_past_the_edge_is_cut();
    a_string_gadget_ends_its_requester();
    a_request_ends_the_editing_of_a_string();
    activate_gadget_reaches_the_newest_requester();
    a_prop_gadget_of_a_requester_is_dragged();
    a_prop_gadget_ends_its_requester();
    tab_goes_round_the_strings_of_a_requester();
    a_gadget_info_knows_its_requester();
    gadget_attributes_and_methods_carry_the_requester_info();
    a_requester_gadget_gets_nothing_while_its_requester_is_down();
    gadget_classes_resolve_requester_boxes_from_the_info();
    a_requester_layer_clips_and_moves_its_boopsi_gadgets();
    a_requester_renders_its_boopsi_gadgets_last_first();
    the_first_of_two_overlapping_boolean_gadgets_is_on_top();
    a_requester_gadget_info_forgets_a_layer_that_is_freed();
    a_requester_layer_is_freed_on_end_close_and_task_end();
    a_requester_layer_is_freed_when_request_has_no_memory();
    a_requester_custom_gadget_takes_input_at_its_origin();
    a_requester_custom_gadget_dragged_off_stays_inactive();
    a_requester_custom_gadget_ends_it_only_with_verify();
    a_requester_aborts_its_active_custom_gadget();
    a_requester_blocks_a_window_custom_gadget();
    a_custom_gadget_can_end_its_requester_from_handle_input();
    a_hit_test_that_ends_its_requester_ends_the_press();
    a_requester_is_active_once();
    a_window_takes_many_requesters();
    a_requester_may_end_during_a_refresh();
    a_button_traces_its_press_ticks_and_releases();
    a_button_released_after_leaving_and_returning_gets_up();
    a_disabled_custom_gadget_is_asked_but_not_activated();
    a_disabled_window_gadget_takes_the_whole_click();
    activate_gadget_gives_a_custom_gadget_the_mouse_and_gadgetdown();
    a_return_key_up_follows_its_requester();
    the_first_raw_key_is_released_to_the_window();
    a_task_waits_to_end_its_requester_while_a_gadget_is_held();
    a_task_waits_for_a_gadget_that_is_being_let_go();
    a_gadget_that_stays_active_wakes_the_waiting_task();
    a_task_waits_to_request_while_a_gadget_is_held();
    a_task_waits_to_end_its_requester_while_a_boolean_is_held();
    a_held_string_gadget_does_not_make_a_task_wait();
    a_held_gadget_does_not_wait_without_a_task();
    closing_the_window_wakes_a_task_waiting_for_a_held_gadget();
    two_tasks_wait_for_a_held_gadget();
    a_task_holding_input_locks_does_not_wait_for_a_held_gadget();
    return check::finish("test_intuition_requester");
}
