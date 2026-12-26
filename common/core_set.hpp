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

#include "table_memory.hpp"
#include "types.hpp"

namespace hombre {

// A set of processors, by number, a bit for each. It has room for the first
// 64 in itself, and for as many more as reserve() was asked for; a number
// past its room is in no set and joins none.
//
// The members are looked at and changed one by one, each in one atomic
// access, all in one order that every processor agrees on. With one word a
// look at the whole set is of one moment. With several it is not: a member
// that joins or leaves meanwhile may be seen or not, and a set that was never
// empty may look so. A caller that looks at a set others change argues for
// each member by itself, or bears that.
class CoreSet {
public:
    static constexpr u32 kWordBits = 64;
    // What next_after() answers for a set with nothing in it.
    static constexpr u32 kNone = ~u32{0};

    constexpr CoreSet() = default;
    // The set of the processors whose bits are set in first.
    constexpr explicit CoreSet(u64 first) : first_(first) {}
    ~CoreSet() { TableMemory::give(more_); }

    CoreSet(const CoreSet&) = delete;
    CoreSet& operator=(const CoreSet&) = delete;

    // Makes room for the processors below count. False, changing nothing,
    // when there is no memory. One caller at a time, while no other processor
    // changes the set; an interrupt may look at it.
    bool reserve(u32 count) {
        const u32 more = count <= kWordBits ? 0 : (count - 1) / kWordBits;
        if (more <= more_words_) {
            return true;
        }
        u64* const grown = static_cast<u64*>(TableMemory::take(sizeof(u64) * usize{more}));
        if (grown == nullptr) {
            return false;
        }
        for (u32 w = 0; w < more; ++w) {
            grown[w] = w < more_words_ ? more_[w] : 0;
        }
        u64* const old = more_;
        __atomic_store_n(&more_, grown, __ATOMIC_RELEASE);
        __atomic_store_n(&more_words_, more, __ATOMIC_RELEASE);
        TableMemory::give(old);
        return true;
    }

    bool has(u32 core) const {
        const u64* const at = word_of(core);
        return at != nullptr && (__atomic_load_n(at, __ATOMIC_SEQ_CST) & bit(core)) != 0;
    }

    void add(u32 core) {
        if (u64* const at = word_of(core); at != nullptr) {
            __atomic_fetch_or(at, bit(core), __ATOMIC_SEQ_CST);
        }
    }

    // False if the processor was not in it. A look first spares a set it is
    // not in an atomic write.
    bool remove(u32 core) {
        u64* const at = word_of(core);
        return at != nullptr && (__atomic_load_n(at, __ATOMIC_RELAXED) & bit(core)) != 0 &&
               (__atomic_fetch_and(at, ~bit(core), __ATOMIC_SEQ_CST) & bit(core)) != 0;
    }

    // Has the processor in the set or not, for a set only one processor at a
    // time changes: without the cost of an atomic change.
    void put(u32 core, bool in) {
        if (u64* const at = word_of(core); at != nullptr) {
            const u64 old = __atomic_load_n(at, __ATOMIC_RELAXED);
            __atomic_store_n(at, in ? old | bit(core) : old & ~bit(core), __ATOMIC_RELAXED);
        }
    }

    bool any() const {
        for (u32 w = 0; w < words(); ++w) {
            if (word(w) != 0) {
                return true;
            }
        }
        return false;
    }

    // Whether every processor below count is in it.
    bool has_all_below(u32 count) const {
        for (u32 w = 0; w * kWordBits < count; ++w) {
            const u32 left = count - w * kWordBits;
            const u64 all = left >= kWordBits ? ~u64{0} : bit(left) - 1;
            if (w >= words() || (word(w) & all) != all) {
                return false;
            }
        }
        return true;
    }

    // The first member after core, by number, going round, so that core
    // itself comes last; kNone when nothing is found in the set.
    u32 next_after(u32 core) const {
        const u32 count = words();
        const u32 from = core / kWordBits < count ? core / kWordBits : count - 1;
        const u64 own = word(from);
        const u64 later = own & ~((u64{2} << core % kWordBits) - 1);
        if (later != 0) {
            return lowest(from, later);
        }
        for (u32 step = 1; step < count; ++step) {
            const u32 w = (from + step) % count;
            if (const u64 bits = word(w); bits != 0) {
                return lowest(w, bits);
            }
        }
        return own != 0 ? lowest(from, own) : kNone;
    }

    // Calls fn with the number of every member, in order.
    template <typename Fn>
    void for_each(Fn&& fn) const {
        for (u32 w = 0; w < words(); ++w) {
            for_each_in(w, word(w), fn);
        }
    }

    // Calls fn with the number of every processor whose bit is set in bits,
    // taken as word w of a set.
    template <typename Fn>
    static void for_each_in(u32 w, u64 bits, Fn&& fn) {
        for (; bits != 0; bits &= bits - 1) {
            fn(lowest(w, bits));
        }
    }

    void clear() {
        for (u32 w = 0; w < words(); ++w) {
            set_word(w, 0);
        }
    }

    // The set word by word, 64 processors in each, for work on many at once.
    u32 words() const { return 1 + __atomic_load_n(&more_words_, __ATOMIC_ACQUIRE); }
    // Word w, 0 past the last.
    u64 word(u32 w) const {
        const u64* const at = place(w);
        return at != nullptr ? __atomic_load_n(at, __ATOMIC_SEQ_CST) : 0;
    }
    // Stores a word whole, after everything the caller stored before. Word w
    // is one the set has.
    void set_word(u32 w, u64 bits) { __atomic_store_n(place(w), bits, __ATOMIC_RELEASE); }

private:
    static constexpr u64 bit(u32 core) { return u64{1} << core % kWordBits; }

    static u32 lowest(u32 w, u64 bits) {
        return w * kWordBits + static_cast<u32>(__builtin_ctzll(bits));
    }

    const u64* place(u32 w) const {
        if (w == 0) {
            return &first_;
        }
        return w < words() ? __atomic_load_n(&more_, __ATOMIC_ACQUIRE) + (w - 1) : nullptr;
    }
    u64* place(u32 w) { return const_cast<u64*>(static_cast<const CoreSet*>(this)->place(w)); }

    const u64* word_of(u32 core) const { return place(core / kWordBits); }
    u64* word_of(u32 core) { return place(core / kWordBits); }

    u64 first_ = 0;
    u64* more_ = nullptr;
    u32 more_words_ = 0;
};

}
