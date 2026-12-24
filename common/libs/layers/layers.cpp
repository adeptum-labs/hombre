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

#include "layers.hpp"

#include "../../log.hpp"
#include "../graphics/lock_set.hpp"

#include <algorithm>

namespace hombre {

using m68k::Machine;
using native::Bus;

namespace {

constexpr char kName[] = "layers.library";
constexpr char kIdString[] = "layers 60.0 (Hombre)\r\n";

// Adds the semaphore at sem to the set if it is one: a Layer or Layer_Info a
// program builds may have none.
void add_lock(Exec& exec, LockSet& locks, u32 sem) {
    if (exec.lockable(sem)) {
        locks.add(sem);
    }
}

// Layers a Layer_Info chain is followed through at most, so that a broken
// chain cannot hold the caller.
constexpr u32 kMaxChain = 1024;

// WhichLayer: the frontmost layer of the Layer_Info at A0 whose bounds,
// edges included, hold the point D0, D1, found from the top layer through
// the ly_back links; 0 when none does.
void which_layer(void*, Machine& m) {
    Bus b(m);
    const i32 x = static_cast<i32>(m.cpu.d[0]);
    const i32 y = static_cast<i32>(m.cpu.d[1]);
    native::set_result(m, 0);
    const u32 info = m.cpu.a[0];
    if (info == 0) {
        return;
    }
    const auto edge = [&](u32 at) { return static_cast<i32>(static_cast<i16>(b.r16(at))); };
    u32 layer = b.r32(info + ndk::li_top_layer);
    for (u32 step = 0; step < kMaxChain && layer != 0 && b.ok(); ++step) {
        if (x >= edge(layer + ndk::ly_MinX) && x <= edge(layer + ndk::ly_MaxX) &&
            y >= edge(layer + ndk::ly_MinY) && y <= edge(layer + ndk::ly_MaxY)) {
            if (b.ok()) {
                native::set_result(m, layer);
            }
            return;
        }
        layer = b.r32(layer + ndk::ly_back);
    }
}

// struct Layer's BackFill: the hook that fills what drawing uncovers.
constexpr u32 ly_BackFill = 118;

// InstallLayerInfoHook: the screen's backfill hook; there is none to give
// back, the default.
void install_layer_info_hook(void*, Machine& m) { native::set_result(m, 0); }

struct Function {
    u32 lvo;
    m68k::NativeFn fn;
    const char* name;
};

}

struct LayersNatives {
    static Layers& of(void* ctx) { return *static_cast<Layers*>(ctx); }

    // NewLayerInfo: an empty Layer_Info with its lock, or 0.
    static void new_layer_info(void* ctx, Machine& m) {
        Exec& exec = *of(ctx).exec_;
        const u32 info =
            exec.alloc_mem(ndk::LayerInfo_SIZEOF, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
        if (info != 0) {
            exec.watch_semaphore(info + ndk::li_Lock);
        }
        native::set_result(m, info);
    }

    // DisposeLayerInfo: gives back the Layer_Info at A0 once its lock is free;
    // those waiting for it go on without it.
    static void dispose_layer_info(void* ctx, Machine& m) {
        Exec& exec = *of(ctx).exec_;
        const u32 info = m.cpu.a[0];
        if (info == 0) {
            return;
        }
        const u32 lock = info + ndk::li_Lock;
        if (exec.semaphore_watched(lock)) {
            if (!exec.obtain_semaphore(lock, false)) {
                return;
            }
            exec.unwatch_semaphore(lock);
        }
        exec.free_mem(info, ndk::LayerInfo_SIZEOF);
    }

    // LockLayer(dummy A0, layer A1) and UnlockLayer(layer A0): the layer's
    // lock, as graphics.library's LockLayerRom takes it.
    static void lock_layer(void* ctx, Machine& m) { lock(ctx, m.cpu.a[1], ndk::ly_Lock); }
    static void unlock_layer(void* ctx, Machine& m) { unlock(ctx, m.cpu.a[0], ndk::ly_Lock); }

    // LockLayerInfo(li A0) and UnlockLayerInfo(li A0).
    static void lock_layer_info(void* ctx, Machine& m) { lock(ctx, m.cpu.a[0], ndk::li_Lock); }
    static void unlock_layer_info(void* ctx, Machine& m) {
        unlock(ctx, m.cpu.a[0], ndk::li_Lock);
    }

    static void lock(void* ctx, u32 owner, u32 offset) {
        Exec& exec = *of(ctx).exec_;
        if (owner != 0 && exec.lockable(owner + offset)) {
            exec.obtain_semaphore(owner + offset, false);
        }
    }

    static void unlock(void* ctx, u32 owner, u32 offset) {
        if (owner != 0) {
            of(ctx).exec_->release_semaphore(owner + offset);
        }
    }

    // The locks LockLayers takes: the Layer_Info's, then those of its layers
    // from front to back and of those a program made on it.
    static std::vector<u32> all_locks(Layers& layers, Machine& m, u32 info) {
        Exec& exec = *layers.exec_;
        std::vector<u32> locks;
        const auto add = [&](u32 sem) {
            if (exec.lockable(sem) &&
                std::find(locks.begin(), locks.end(), sem) == locks.end()) {
                locks.push_back(sem);
            }
        };
        add(info + ndk::li_Lock);
        Bus b(m);
        u32 layer = b.r32(info + ndk::li_top_layer);
        for (u32 step = 0; step < kMaxChain && layer != 0 && b.ok(); ++step) {
            add(layer + ndk::ly_Lock);
            layer = b.r32(layer + ndk::ly_back);
        }
        for (const Layers::Made& made : layers.made_) {
            if (made.info == info) {
                add(made.layer + ndk::ly_Lock);
            }
        }
        return locks;
    }

    // LockLayers(li A0): all of them, taken as a LockSet takes them, and
    // li_LockLayersCount counts.
    static void lock_layers(void* ctx, Machine& m) {
        Layers& layers = of(ctx);
        Exec& exec = *layers.exec_;
        const u32 info = m.cpu.a[0];
        if (info == 0) {
            return;
        }
        const bool locked_info = exec.lockable(info + ndk::li_Lock);
        for (;;) {
            const std::vector<u32> wanted = all_locks(layers, m, info);
            LockSet locks(exec);
            for (const u32 sem : wanted) {
                locks.add(sem);
            }
            if (!locks.obtain()) {
                // A layer that went while it waited is left out.
                if (locks.vanished() && exec.lockable(info + ndk::li_Lock) == locked_info) {
                    continue;
                }
                return;
            }
            // The layers may have changed while it waited.
            if (locks.waited() && all_locks(layers, m, info) != wanted) {
                continue;
            }
            locks.keep();
            layers.locked_.push_back(Layers::Locked{info, exec.this_task(), wanted});
            count_layer_locks(layers, m, info, 1);
            return;
        }
    }

    // UnlockLayers(li A0): what LockLayers took last for this task; TRUE.
    static void unlock_layers(void* ctx, Machine& m) {
        Layers& layers = of(ctx);
        Exec& exec = *layers.exec_;
        const u32 info = m.cpu.a[0];
        const u32 task = exec.this_task();
        const auto at = std::find_if(
            layers.locked_.rbegin(), layers.locked_.rend(),
            [&](const Layers::Locked& l) { return l.info == info && l.task == task; });
        if (at != layers.locked_.rend()) {
            const std::vector<u32> locks = at->locks;
            layers.locked_.erase(std::next(at).base());
            for (auto sem = locks.rbegin(); sem != locks.rend(); ++sem) {
                exec.release_semaphore(*sem);
            }
            count_layer_locks(layers, m, info, -1);
        }
        native::set_result(m, 1);
    }

    static void count_layer_locks(Layers& layers, Machine& m, u32 info, i32 change) {
        if (!layers.exec_->lockable(info + ndk::li_Lock)) {
            return;
        }
        Bus b(m);
        b.w8(info + ndk::li_LockLayersCount,
             static_cast<u32>(static_cast<i32>(b.r8(info + ndk::li_LockLayersCount)) + change));
    }

    // A task that goes gave back its locks.
    static void task_ended(void* ctx, u32 task, bool) {
        Layers& layers = of(ctx);
        for (usize i = layers.locked_.size(); i > 0; --i) {
            const Layers::Locked l = layers.locked_[i - 1];
            if (l.task == task) {
                layers.locked_.erase(layers.locked_.begin() + (i - 1));
                count_layer_locks(layers, *layers.exec_->machine(), l.info, -1);
            }
        }
    }

    // InstallClipRegion: makes the region at A1, or none for 0, the clip
    // region of the layer at A0 and returns the one it replaces. Drawing
    // through the layer's RastPort stays inside the region until another call
    // takes it out again; the region stays the caller's to dispose of.
    static void install_clip_region(void* ctx, Machine& m) {
        swap_field(ctx, m, ndk::ly_ClipRegion);
    }

    // InstallLayerHook: the layer at A0 takes the backfill hook at A1 and the
    // one it had comes back. The display fills uncovered parts with pen 0,
    // whatever the hook.
    static void install_layer_hook(void* ctx, Machine& m) { swap_field(ctx, m, ly_BackFill); }

    // Puts A1 into the field of the layer at A0 under the layer's lock and
    // returns what it held.
    static void swap_field(void* ctx, Machine& m, u32 field) {
        Exec& exec = *of(ctx).exec_;
        const u32 layer = m.cpu.a[0];
        if (layer == 0) {
            native::set_result(m, 0);
            return;
        }
        LockSet locks(exec);
        add_lock(exec, locks, layer + ndk::ly_Lock);
        if (!locks.obtain()) {
            native::set_result(m, 0);
            return;
        }
        Bus b(m);
        const u32 old = b.r32(layer + field);
        b.w32(layer + field, m.cpu.a[1]);
        if (b.ok()) {
            native::set_result(m, old);
        }
    }

    // CreateUpfrontLayer: a layer over the BitMap at A1 from D0, D1 to D2,
    // D3, both corners inside, with the flags in D4 and a RastPort of its
    // own; 0 when it cannot be made. It takes the Layer_Info at A0's lock.
    static void create_upfront_layer(void* ctx, Machine& m) {
        Layers& layers = of(ctx);
        const u32 bitmap = m.cpu.a[1];
        const i32 x0 = static_cast<i32>(m.cpu.d[0]);
        const i32 y0 = static_cast<i32>(m.cpu.d[1]);
        const i32 x1 = static_cast<i32>(m.cpu.d[2]);
        const i32 y1 = static_cast<i32>(m.cpu.d[3]);
        const u32 flags = m.cpu.d[4];
        native::set_result(m, 0);
        if ((flags & ndk::LAYERSUPER) != 0) {
            LogLine().text("layers: a super bitmap layer is not made").send();
            return;
        }
        if (layers.graphics_ == nullptr || m.cpu.a[0] == 0 || bitmap == 0 || x1 < x0 ||
            y1 < y0) {
            return;
        }
        Exec& exec = *layers.exec_;
        const u32 info = m.cpu.a[0];
        LockSet locks(exec);
        add_lock(exec, locks, info + ndk::li_Lock);
        if (!locks.obtain()) {
            return;
        }
        const u32 layer = exec.alloc_mem(ndk::Layer_SIZEOF, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
        const u32 rp = exec.alloc_mem(ndk::RastPort_SIZEOF, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
        if (layer == 0 || rp == 0) {
            if (layer != 0) {
                exec.free_mem(layer, ndk::Layer_SIZEOF);
            }
            if (rp != 0) {
                exec.free_mem(rp, ndk::RastPort_SIZEOF);
            }
            return;
        }
        layers.graphics_->init_rastport(rp);
        Bus b(m);
        b.w32(rp + ndk::rp_BitMap, bitmap);
        b.w32(rp + ndk::rp_Layer, layer);
        b.w32(layer + ndk::ly_rp, rp);
        b.w16(layer + ndk::ly_MinX, static_cast<u32>(x0));
        b.w16(layer + ndk::ly_MinY, static_cast<u32>(y0));
        b.w16(layer + ndk::ly_MaxX, static_cast<u32>(x1));
        b.w16(layer + ndk::ly_MaxY, static_cast<u32>(y1));
        b.w16(layer + ndk::ly_Flags, flags);
        b.w32(layer + ndk::ly_LayerInfo, info);
        exec.watch_semaphore(layer + ndk::ly_Lock);
        layers.made_.push_back(Layers::Made{layer, rp, info});
        native::set_result(m, layer);
    }

    static const Layers::Made* find_made(const Layers& layers, u32 layer) {
        for (const Layers::Made& made : layers.made_) {
            if (made.layer == layer) {
                return &made;
            }
        }
        return nullptr;
    }

    // DeleteLayer: gives back the layer at A1 and its RastPort, once the
    // locks of its Layer_Info and of it are free; FALSE for one
    // CreateUpfrontLayer did not make.
    static void delete_layer(void* ctx, Machine& m) {
        Layers& layers = of(ctx);
        Exec& exec = *layers.exec_;
        const u32 layer = m.cpu.a[1];
        native::set_result(m, 0);
        const Layers::Made* made = find_made(layers, layer);
        if (made == nullptr) {
            return;
        }
        LockSet locks(exec);
        add_lock(exec, locks, made->info + ndk::li_Lock);
        locks.add(layer + ndk::ly_Lock);
        // Another may have deleted it while this one waited.
        if (!locks.obtain() || (made = find_made(layers, layer)) == nullptr) {
            return;
        }
        const u32 rp = made->rp;
        std::erase_if(layers.made_,
                      [layer](const Layers::Made& one) { return one.layer == layer; });
        exec.unwatch_semaphore(layer + ndk::ly_Lock);
        exec.free_mem(rp, ndk::RastPort_SIZEOF);
        exec.free_mem(layer, ndk::Layer_SIZEOF);
        native::set_result(m, 1);
    }
};

namespace {

constexpr Function kFunctions[] = {
    {layers_lvo::CreateUpfrontLayer, LayersNatives::create_upfront_layer, "CreateUpfrontLayer"},
    {layers_lvo::DeleteLayer, LayersNatives::delete_layer, "DeleteLayer"},
    {layers_lvo::NewLayerInfo, LayersNatives::new_layer_info, "NewLayerInfo"},
    {layers_lvo::DisposeLayerInfo, LayersNatives::dispose_layer_info, "DisposeLayerInfo"},
    {layers_lvo::LockLayer, LayersNatives::lock_layer, "LockLayer"},
    {layers_lvo::UnlockLayer, LayersNatives::unlock_layer, "UnlockLayer"},
    {layers_lvo::LockLayers, LayersNatives::lock_layers, "LockLayers"},
    {layers_lvo::UnlockLayers, LayersNatives::unlock_layers, "UnlockLayers"},
    {layers_lvo::LockLayerInfo, LayersNatives::lock_layer_info, "LockLayerInfo"},
    {layers_lvo::WhichLayer, which_layer, "WhichLayer"},
    {layers_lvo::UnlockLayerInfo, LayersNatives::unlock_layer_info, "UnlockLayerInfo"},
    {layers_lvo::InstallClipRegion, LayersNatives::install_clip_region, "InstallClipRegion"},
    {layers_lvo::InstallLayerHook, LayersNatives::install_layer_hook, "InstallLayerHook"},
    {layers_lvo::InstallLayerInfoHook, install_layer_info_hook, "InstallLayerInfoHook"},
};

}

bool Layers::init(Machine& m, Exec& exec) {
    base_ = 0;
    exec_ = &exec;
    made_.clear();
    locked_.clear();
    exec.set_task_end_hook(LayersNatives::task_ended, this);
    for (NativeVector& v : vectors_) {
        v = NativeVector{nullptr, nullptr};
    }
    for (const Function& f : kFunctions) {
        vectors_[f.lvo / ndk::LIB_VECTSIZE - 1] = NativeVector{f.fn, f.name};
    }
    const u32 id_string = exec.alloc_mem(sizeof kIdString, ndk::MEMF_PUBLIC);
    if (id_string == 0) {
        return false;
    }
    const u32 base =
        exec.make_native_library(kName, kHombreLibVersion, vectors_, kVectors, this);
    if (base == 0) {
        exec.free_mem(id_string, sizeof kIdString);
        return false;
    }
    Bus b(m);
    for (u32 i = 0; i < sizeof kIdString; ++i) {
        b.w8(id_string + i, static_cast<u8>(kIdString[i]));
    }
    b.w16(base + ndk::LIB_REVISION, kHombreLibRevision);
    b.w32(base + ndk::LIB_IDSTRING, id_string);
    if (!b.ok()) {
        return false;
    }
    base_ = base;
    return true;
}

}
