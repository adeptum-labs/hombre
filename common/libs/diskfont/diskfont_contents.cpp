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

#include "diskfont_internal.hpp"

#include "../dos/dos_lvo.hpp"

#include <algorithm>
#include <utility>

// The directories of FONTS:, their font contents files, and AvailFonts, which
// lists them.

namespace hombre {

using namespace diskfont_detail;

namespace {

// AvailFonts' flags
constexpr u32 kMemory = 0x0001;
constexpr u32 kDisk = 0x0002;
constexpr u32 kScaled = 0x0004;
constexpr u32 kBitmap = 0x0008;
constexpr u32 kOutlines = 0x0010;
constexpr u32 kTypes = 0x0040;
constexpr u32 kTagged = 0x10000;

// struct AvailFontsHeader, and an element before its TextAttr
constexpr u32 kListHeadBytes = 2;
constexpr u32 kTypeBytes = 2;

constexpr u32 kLockNameBytes = 1024;
constexpr u32 kMaxContentsBytes = kContentsHeadBytes + 0xFFFF * FontContents_SIZEOF;
// The size of its block that NewFontContents keeps before its result. FixFonts
// reads it there, to write what follows it.
constexpr u32 kContentsPrefix = 4;

// One element of AvailFonts' answer.
struct Found {
    u32 type = 0;
    Text name;
    u32 y_size = 0;
    u32 style = 0;
    u32 flags = 0;
    std::vector<Tag> tags;
};

void collect(void* ctx, const char* name, bool is_dir) {
    if (!is_dir) {
        static_cast<std::vector<Text>*>(ctx)->push_back(Text(name));
    }
}

// Leaves out each font after the first of the same name, height, style and
// tags, as another directory of FONTS: may have it too.
void drop_repeated(std::vector<Found>& fonts) {
    const auto order = [&fonts](u32 i, u32 j) {
        const Found& x = fonts[i];
        const Found& y = fonts[j];
        i64 way = compare(x.name.c_str(), y.name.c_str());
        way = way != 0 ? way : i64{x.y_size} - y.y_size;
        way = way != 0 ? way : i64{x.style} - y.style;
        way = way != 0 ? way : static_cast<i64>(x.tags.size()) - static_cast<i64>(y.tags.size());
        for (usize t = 0; way == 0 && t < x.tags.size(); ++t) {
            way = i64{x.tags[t].tag} - y.tags[t].tag;
            way = way != 0 ? way : i64{x.tags[t].data} - y.tags[t].data;
        }
        return way;
    };
    std::vector<u32> sorted;
    for (u32 i = 0; i < fonts.size(); ++i) {
        sorted.push_back(i);
    }
    std::sort(sorted.begin(), sorted.end(), [&order](u32 i, u32 j) {
        const i64 way = order(i, j);
        return way != 0 ? way < 0 : i < j;
    });
    std::vector<u8> repeated(fonts.size());
    for (usize i = 1; i < sorted.size(); ++i) {
        repeated[sorted[i]] = order(sorted[i - 1], sorted[i]) == 0 ? 1 : 0;
    }
    std::vector<Found> kept;
    for (usize i = 0; i < fonts.size(); ++i) {
        if (repeated[i] == 0) {
            kept.push_back(std::move(fonts[i]));
        }
    }
    fonts = std::move(kept);
}

bool contains(const std::vector<Text>& names, const Text& wanted) {
    return std::any_of(names.begin(), names.end(), [&wanted](const Text& name) {
        return compare(name.c_str(), wanted.c_str()) == 0;
    });
}

}

// Every directory FONTS: stands for, in the order of the assign.
std::vector<Text> DiskFont::font_directories() {
    Bus b(*machine_);
    std::vector<Text> out;
    GuestBlock scratch(*exec_);
    if (!scratch.allocate(kLockNameBytes + sizeof kFonts)) {
        return out;
    }
    const u32 name = scratch.address() + kLockNameBytes;
    write_text(b, name, kFonts);
    u32 entry = 0;
    for (;;) {
        LibraryCall next;
        next.d[1] = name;
        next.d[2] = entry;
        entry = call(dos_->dos_base(), dos_lvo::GetDeviceProc, next);
        if (entry == 0) {
            break;
        }
        const u32 lock = b.r32(entry + ndk::dvp_Lock);
        const u32 flags = b.r32(entry + ndk::dvp_Flags);
        Text path;
        if (lock == 0 || !lock_name(lock, path)) {
            path = Text(kFonts);
        }
        if (!contains(out, path)) {
            out.push_back(path);
        }
        if (!b.ok()) {
            break;
        }
        if ((flags & ndk::DVPF_ASSIGN) == 0) {
            LibraryCall done;
            done.d[1] = entry;
            call(dos_->dos_base(), dos_lvo::FreeDeviceProc, done);
            break;
        }
    }
    return out;
}

// The path of a lock; the empty path, the current directory, for none.
bool DiskFont::lock_name(u32 lock, Text& out) {
    out = Text();
    if (lock == 0) {
        return true;
    }
    Bus b(*machine_);
    GuestBlock scratch(*exec_);
    if (!scratch.allocate(kLockNameBytes)) {
        return false;
    }
    LibraryCall args;
    args.d[1] = lock;
    args.d[2] = scratch.address();
    args.d[3] = kLockNameBytes;
    return call(dos_->dos_base(), dos_lvo::NameFromLock, args) != 0 &&
           read_text(b, scratch.address(), out) && !out.empty();
}

// The directory with the volume it is on. OpenOutlineFont looks in FONTS: for
// a name without one, and the engine is told the name.
Text DiskFont::full_directory(const Text& dir) {
    for (const char* p = dir.c_str(); *p != '\0'; ++p) {
        if (*p == ':') {
            return dir;
        }
    }
    const u32 lock = dos_->lock_path(dir.c_str());
    Text full;
    const bool named = lock != 0 && lock_name(lock, full);
    if (lock != 0) {
        dos_->unlock_path(lock);
    }
    return named ? full : dir;
}

// Reads the contents file name of dir, and the heights its .otag file lists
// when it has one. False when there is no such font.
bool DiskFont::read_family(const char* dir, const char* name, bool has_outline, Family& out) {
    out = Family{};
    out.dir = Text(dir);
    out.name = Text(name);
    const Text path = joined(dir, name);
    const Dos::Target file = dos_->examine(path.c_str());
    if (file.kind != Dos::TargetKind::File || file.size < kContentsHeadBytes ||
        file.size > kMaxContentsBytes) {
        return false;
    }
    GuestBlock block(*exec_);
    Bus b(*machine_);
    if (!block.allocate(file.size)) {
        return false;
    }
    u8* bytes = b.bytes_at(block.address(), file.size);
    u32 got = 0;
    u32 error = 0;
    if (bytes == nullptr || !dos_->read_file(path.c_str(), bytes, file.size, got, error)) {
        return false;
    }
    const auto half = [bytes](u32 at) { return u32{bytes[at]} << 8 | bytes[at + 1]; };
    const u32 id = half(0);
    if (id != kContents && id != kTaggedContents && id != kOutlineContents) {
        return false;
    }
    const u32 room = got < kContentsHeadBytes ? 0
                                              : (got - kContentsHeadBytes) / FontContents_SIZEOF;
    const u32 entries = std::min(half(2), room);
    for (u32 i = 0; i < entries; ++i) {
        const u8* entry = bytes + kContentsHeadBytes + usize{i} * FontContents_SIZEOF;
        const u32 at = kContentsHeadBytes + i * FontContents_SIZEOF;
        Size size;
        u32 length = 0;
        while (length < kMaxFontPath && entry[length] != 0) {
            size.file.add(static_cast<char>(entry[length++]));
        }
        size.y_size = half(at + fc_YSize);
        size.style = entry[fc_Style];
        size.flags = entry[fc_Flags] & ~ndk::FPF_REMOVED;
        if (length == 0 || length == kMaxFontPath || size.y_size == 0) {
            continue;
        }
        // The tags end where the count does: it is the last word of their
        // TAG_DONE.
        const u32 count = id == kContents ? 0 : half(at + fc_TagCount);
        if (count != 0 && count * tags::kItemBytes < kMaxFontPath - length) {
            const u32 list = at + kMaxFontPath - count * tags::kItemBytes;
            for (u32 t = 0; t + 1 < count; ++t) {
                const u32 item = list + t * tags::kItemBytes;
                const u32 tag = half(item) << 16 | half(item + 2);
                // Whoever gets the list must not follow it out of the file.
                if (tag == tags::kTagDone || tag == tags::kTagMore || tag == tags::kTagSkip) {
                    break;
                }
                if (tag == tags::kTagIgnore) {
                    continue;
                }
                size.tags.push_back(Tag{tag, half(item + 4) << 16 | half(item + 6)});
            }
        }
        out.sizes.push_back(size);
    }
    if (has_outline) {
        const Text outline = joined(dir, with_suffix(out.name, kOutlineSuffix).c_str());
        add_outline_sizes(outline.c_str(), out);
    }
    return true;
}

void DiskFont::read_directory(Listing& out) {
    for (const Text& file : out.files) {
        if (ended()) {
            return;
        }
        Family family;
        if (ends_with(file, kFontSuffix) &&
            read_family(out.dir.c_str(), file.c_str(),
                        contains(out.files, with_suffix(file, kOutlineSuffix)), family)) {
            out.families.push_back(family);
        }
    }
}

// The fonts of all the directories, from memory where the cache is on and the
// directory has the date and the files it had. Not every filing system gives
// a directory a new date with a new file, so both count.
void DiskFont::disk_families(std::vector<Family>& out) {
    for (const Text& dir : font_directories()) {
        Listing now;
        now.dir = dir;
        const Dos::FileInfo info = dos_->file_info(dir.c_str());
        now.days = info.days;
        now.minutes = info.minutes;
        now.ticks = info.ticks;
        u32 error = 0;
        if (!dos_->list_dir(dir.c_str(), &collect, &now.files, error)) {
            continue;
        }
        const Listing* kept = nullptr;
        for (const Listing& l : state_->cache) {
            if (settings_.cache && l.same_directory(now)) {
                kept = &l;
            }
        }
        if (kept != nullptr) {
            out.insert(out.end(), kept->families.begin(), kept->families.end());
            continue;
        }
        read_directory(now);
        out.insert(out.end(), now.families.begin(), now.families.end());
        if (settings_.cache && !ended()) {
            std::erase_if(state_->cache, [&dir](const Listing& l) {
                return compare(l.dir.c_str(), dir.c_str()) == 0;
            });
            state_->cache.push_back(now);
        }
    }
}

u32 DiskFont::avail_fonts(u32 buffer, u32 room, u32 flags) {
    const InternalCall own(*exec_);
    Bus b(*machine_);
    read_settings();
    std::vector<Found> found;
    if ((flags & kMemory) != 0 && (flags & kOutlines) == 0) {
        ListLoop loop;
        u32 font = b.r32(graphics_->graphics_base() + gb_TextFonts + ndk::LH_HEAD);
        while (font != 0 && b.ok() && !loop.met(font)) {
            const u32 next = b.r32(font + ndk::LN_SUCC);
            if (next == 0) {
                break;
            }
            Found f;
            f.flags = b.r8(font + ndk::tf_Flags);
            const bool designed = (f.flags & ndk::FPF_DESIGNED) != 0;
            if ((f.flags & ndk::FPF_REMOVED) == 0 && (designed || (flags & kScaled) != 0) &&
                read_text(b, b.r32(font + ndk::LN_NAME), f.name)) {
                f.type = designed ? kMemory : kMemory | kScaled;
                f.y_size = b.r16(font + ndk::tf_YSize);
                f.style = b.r8(font + ndk::tf_Style);
                f.tags = read_tags(b, graphics_->font_tags(font));
                found.push_back(f);
            }
            font = next;
        }
    }
    if ((flags & kDisk) != 0) {
        std::vector<Found> on_disk;
        std::vector<Family> families;
        disk_families(families);
        const bool types = (flags & kTypes) != 0;
        for (const Family& family : families) {
            if ((flags & kOutlines) != 0 && !family.outline) {
                continue;
            }
            for (const Size& size : family.sizes) {
                if (size.outline ? (flags & kBitmap) != 0 : (flags & kOutlines) != 0) {
                    continue;
                }
                Found f;
                f.type = kDisk;
                if (types) {
                    f.type |= size.outline ? kOutlines : kBitmap;
                }
                f.name = family.name;
                f.y_size = size.y_size;
                f.style = size.style;
                f.flags = size.flags;
                f.tags = size.tags;
                on_disk.push_back(f);
            }
            const bool any_height =
                types || (flags & (kOutlines | kScaled)) == (kOutlines | kScaled);
            if (family.scalable && any_height && (flags & kBitmap) == 0) {
                Found f;
                f.type = types ? kDisk | kOutlines | kScaled : kDisk;
                f.name = family.name;
                f.flags = ndk::FPF_DISKFONT;
                on_disk.push_back(f);
            }
        }
        drop_repeated(on_disk);
        found.insert(found.end(), on_disk.begin(), on_disk.end());
    }
    if (!b.ok() || ended()) {
        return 0;
    }
    if (settings_.sort != 0) {
        const i32 order = settings_.sort;
        std::stable_sort(found.begin(), found.end(), [order](const Found& x, const Found& y) {
            const i32 names = compare(x.name.c_str(), y.name.c_str()) * order;
            return names != 0 ? names < 0 : x.y_size < y.y_size;
        });
    }

    const bool tagged = (flags & kTagged) != 0;
    const u32 element = kTypeBytes + (tagged ? TTextAttr_SIZEOF : ndk::TextAttr_SIZEOF);
    const u32 count = static_cast<u32>(found.size() < 0xFFFF ? found.size() : 0xFFFF);
    u64 needed = kListHeadBytes + u64{count} * element;
    for (u32 i = 0; i < count; ++i) {
        if (tagged && !found[i].tags.empty()) {
            needed += (found[i].tags.size() + 1) * tags::kItemBytes;
        }
    }
    u64 names_at = needed;
    for (u32 i = 0; i < count; ++i) {
        needed += found[i].name.size() + 1;
    }
    if (needed > room) {
        if (buffer != 0 && room >= kListHeadBytes) {
            b.w16(buffer, 0);
        }
        return static_cast<u32>(needed - room);
    }
    b.w16(buffer, count);
    u32 at = buffer + kListHeadBytes;
    u32 list = at + count * element;
    u32 text = buffer + static_cast<u32>(names_at);
    for (u32 i = 0; i < count && b.ok(); ++i) {
        const Found& f = found[i];
        const bool lists = tagged && !f.tags.empty();
        const u32 attr = at + kTypeBytes;
        b.w16(at, f.type);
        b.w32(attr + ndk::ta_Name, text);
        b.w16(attr + ndk::ta_YSize, f.y_size);
        b.w8(attr + ndk::ta_Style,
             lists ? f.style | ndk::FSF_TAGGED : f.style & ~ndk::FSF_TAGGED);
        b.w8(attr + ndk::ta_Flags, f.flags);
        write_text(b, text, f.name.c_str());
        text += f.name.size() + 1;
        if (tagged) {
            b.w32(attr + tta_Tags, lists ? list : 0);
        }
        if (lists) {
            for (const Tag& t : f.tags) {
                b.w32(list, t.tag);
                b.w32(list + 4, t.data);
                list += tags::kItemBytes;
            }
            b.w32(list, tags::kTagDone);
            b.w32(list + 4, 0);
            list += tags::kItemBytes;
        }
        at += element;
    }
    return 0;
}

// --- NewFontContents and WriteFontContents ---------------------------------

// The contents of the font's directory: an entry for each file in it that is
// a font, the lowest first.
u32 DiskFont::new_contents(u32 lock, u32 name_at) {
    std::vector<Size> sizes;
    bool any_tags = false;
    bool outline = false;
    Bus b(*machine_);
    {
        const InternalCall own(*exec_);
        Text dir;
        Text name;
        if (!read_text(b, name_at, name) || !ends_with(name, kFontSuffix) ||
            !lock_name(lock, dir)) {
            return 0;
        }
        const Text base = with_suffix(name, "");
        if (base.empty()) {
            return 0;
        }
        outline = dos_->examine(joined(dir.c_str(), with_suffix(name, kOutlineSuffix).c_str())
                                    .c_str())
                      .kind == Dos::TargetKind::File;
        std::vector<Text> files;
        u32 error = 0;
        const Text drawer = joined(dir.c_str(), base.c_str());
        if (!dos_->list_dir(drawer.c_str(), &collect, &files, error) && !outline) {
            return 0;
        }
        for (const Text& file : files) {
            Size size;
            size.file = joined(base.c_str(), file.c_str());
            const Text path = joined(drawer.c_str(), file.c_str());
            const u32 seglist =
                size.file.size() < kMaxFontPath ? dos_->load_seg(path.c_str()) : 0;
            if (ended()) {
                return 0;
            }
            if (seglist == 0) {
                continue;
            }
            u32 header = 0;
            const u32 font = check_font(seglist, header);
            if (font != 0) {
                size.y_size = b.r16(font + ndk::tf_YSize);
                size.style = b.r8(font + ndk::tf_Style);
                size.flags = b.r8(font + ndk::tf_Flags) & ~ndk::FPF_REMOVED;
                size.tags = file_tags(seglist, header, font);
                const usize room = kMaxFontPath - size.file.size() - 1;
                if ((size.tags.size() + 1) * tags::kItemBytes > room) {
                    size.tags.clear();
                }
                any_tags = any_tags || !size.tags.empty();
                sizes.push_back(size);
            }
            dos_->unload_seg(seglist);
        }
    }
    if (!b.ok() || sizes.size() > 0xFFFF) {
        return 0;
    }
    std::stable_sort(sizes.begin(), sizes.end(),
                     [](const Size& x, const Size& y) { return x.y_size < y.y_size; });
    const u32 count = static_cast<u32>(sizes.size());
    const u32 bytes = kContentsPrefix + kContentsHeadBytes + count * FontContents_SIZEOF;
    // It belongs to the program that asked, and goes with it.
    const u32 block = exec_->alloc_mem(bytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (block == 0) {
        return 0;
    }
    exec_->claim_for_program(block, bytes);
    const u32 header = block + kContentsPrefix;
    b.w32(block, bytes);
    b.w16(header, outline ? kOutlineContents : any_tags ? kTaggedContents : kContents);
    b.w16(header + 2, count);
    for (u32 i = 0; i < count; ++i) {
        const Size& size = sizes[i];
        const u32 at = header + kContentsHeadBytes + i * FontContents_SIZEOF;
        write_text(b, at, size.file.c_str());
        if (!size.tags.empty()) {
            const u32 items = static_cast<u32>(size.tags.size() + 1);
            u32 list = at + kMaxFontPath - items * tags::kItemBytes;
            for (const Tag& t : size.tags) {
                b.w32(list, t.tag);
                b.w32(list + 4, t.data);
                list += tags::kItemBytes;
            }
            b.w16(at + fc_TagCount, items);
        }
        b.w16(at + fc_YSize, size.y_size);
        b.w8(at + fc_Style, size.style);
        b.w8(at + fc_Flags, size.flags);
    }
    return b.ok() ? header : 0;
}

void DiskFont::dispose_contents(u32 header) {
    if (header != 0) {
        Bus b(*machine_);
        const u32 bytes = b.r32(header - kContentsPrefix);
        if (b.ok()) {
            exec_->free_mem(header - kContentsPrefix, bytes);
        }
    }
}

bool DiskFont::write_contents(u32 lock, u32 name_at, u32 header) {
    const InternalCall own(*exec_);
    Bus b(*machine_);
    Text dir;
    Text name;
    if (header == 0 || !read_text(b, name_at, name) || !ends_with(name, kFontSuffix) ||
        !lock_name(lock, dir)) {
        return false;
    }
    const u32 bytes = kContentsHeadBytes + b.r16(header + 2) * FontContents_SIZEOF;
    const u8* data = b.bytes_at(header, bytes);
    u32 error = 0;
    if (data == nullptr ||
        !dos_->replace_file(joined(dir.c_str(), name.c_str()).c_str(), data, bytes, error)) {
        return false;
    }
    // The directory shows no change when the file was there before.
    state_->cache.clear();
    return true;
}

}
