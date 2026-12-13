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

#include "icon.hpp"

#include "../dos/dos.hpp"
#include "../gfx.hpp"
#include "../tags.hpp"
#include "icon_internal.hpp"
#include "icon_png.hpp"

// The icon.library V44 functions: IconControlA, GetIconTagList,
// PutIconTagList, DupDiskObjectA, NewDiskObject, LayoutIconA and the small
// calls the 3.2 library added.

namespace hombre {

using native::Bus;
using namespace icon_detail;

namespace {

constexpr char kDefaultPrefix[] = "ENV:Sys/def_";

bool known_type(u32 type) { return type >= 1 && type <= 8; }

}

u32 Icon::free_free(u32, u32) { return 0; }

u32 Icon::bump_revision_length(Bus& b, u32 new_name, u32 old_name, u32 length) {
    if (new_name == 0 || length < sizeof "copy_of_") {
        return 0;
    }
    return bump_revision(b, new_name, old_name, length);
}

void Icon::change_to_selected_icon_color(Bus& b, u32 registers) {
    if (registers == 0) {
        return;
    }
    for (u32 i = 0; i < 3; ++i) {
        b.w8(registers + i, icon_png::selected_channel(static_cast<u8>(b.r8(registers + i))));
    }
}

u32 Icon::new_disk_object(u32 type) {
    if (!known_type(type)) {
        set_io_error(ndk::ERROR_BAD_NUMBER);
        return 0;
    }
    IconFile info;
    info.flags = kGflgGadgImage;
    info.activation = ndk::GACT_RELVERIFY;
    info.gadget_type = 1;
    info.user_data = kDiskRevision;
    info.type = static_cast<u8>(type);
    info.current_x = static_cast<i32>(kNoIconPosition);
    info.current_y = static_cast<i32>(kNoIconPosition);
    info.stack_size = static_cast<i32>(kDefaultStack);
    info.render.present = true;
    info.has_drawer = type == kWBDisk || type == kWBDrawer || type == kWBGarbage;
    return build_object(info);
}

u32 Icon::layout_icon_a(u32 icon) {
    if (icon == 0) {
        set_io_error(ndk::ERROR_REQUIRED_ARG_MISSING);
        return 0;
    }
    return 1;
}

u32 Icon::icon_control(Bus& b, u32 object, u32 list) {
    const u32 error_item = tags::find(b, tag::ctrl::ErrorCode, list);
    const u32 error_tag_item = tags::find(b, tag::ctrl::ErrorTagItem, list);
    Block* block = find_block(object);
    u32 processed = 0;
    u32 error = 0;
    u32 failed = 0;
    u32 budget = tags::kMaxTagItems;
    for (u32 item = tags::next(b, list, budget); item != 0;
         item = tags::next(b, list, budget)) {
        const u32 which = b.r32(item);
        const u32 value = b.r32(item + 4);
        if (!b.ok()) {
            break;
        }
        auto need_icon = [&]() {
            if (object != 0) {
                return true;
            }
            error = ndk::ERROR_REQUIRED_ARG_MISSING;
            failed = item;
            return false;
        };
        bool counted = true;
        switch (which) {
        case tag::ctrl::ErrorCode:
        case tag::ctrl::ErrorTagItem:
            // Where to report to, not something processed.
            counted = false;
            break;
        case tag::ctrl::SetGlobalScreen:
            if (value != 0 && global_screen_ != 0) {
                error = ndk::ERROR_OBJECT_IN_USE;
                failed = item;
            } else {
                global_screen_ = value;
            }
            break;
        case tag::ctrl::GetGlobalScreen:
            b.w32(value, global_screen_);
            break;
        case tag::ctrl::SetGlobalPrecision:
            global_precision_ = static_cast<i32>(value);
            break;
        case tag::ctrl::GetGlobalPrecision:
            b.w32(value, static_cast<u32>(global_precision_));
            break;
        case tag::ctrl::SetGlobalEmbossRect: {
            const i32 min_x = static_cast<i16>(b.r16(value));
            const i32 min_y = static_cast<i16>(b.r16(value + 2));
            const i32 max_x = static_cast<i16>(b.r16(value + 4));
            const i32 max_y = static_cast<i16>(b.r16(value + 6));
            if (min_x < -255 || min_x > -1 || min_y < -255 || min_y > -1 || max_x < 1 ||
                max_x > 255 || max_y < 1 || max_y > 255) {
                error = ndk::ERROR_BAD_NUMBER;
                failed = item;
                break;
            }
            emboss_[0] = static_cast<i16>(min_x);
            emboss_[1] = static_cast<i16>(min_y);
            emboss_[2] = static_cast<i16>(max_x);
            emboss_[3] = static_cast<i16>(max_y);
            break;
        }
        case tag::ctrl::GetGlobalEmbossRect:
            for (u32 i = 0; i < 4; ++i) {
                b.w16(value + i * 2, static_cast<u32>(emboss_[i]));
            }
            break;
        case tag::ctrl::SetGlobalFrameless:
            global_frameless_ = value != 0;
            break;
        case tag::ctrl::GetGlobalFrameless:
            b.w32(value, global_frameless_ ? 1 : 0);
            break;
        case tag::ctrl::SetGlobalNewIconsSupport:
            new_icons_ = value != 0;
            break;
        case tag::ctrl::GetGlobalNewIconsSupport:
            b.w32(value, new_icons_ ? 1 : 0);
            break;
        // TODO: call the identify hook from GetIconTagList
        case tag::ctrl::SetGlobalIdentifyHook:
            identify_hook_ = value;
            break;
        case tag::ctrl::GetGlobalIdentifyHook:
            b.w32(value, identify_hook_);
            break;
        case tag::ctrl::SetGlobalColorIconSupport:
            colour_icons_ = value != 0;
            break;
        case tag::ctrl::GetGlobalColorIconSupport:
            b.w32(value, colour_icons_ ? 1 : 0);
            break;
        case tag::ctrl::SetGlobalMaxNameLength:
            if (value < 8 || value > 255) {
                error = ndk::ERROR_BAD_NUMBER;
                failed = item;
            } else {
                max_name_length_ = value;
            }
            break;
        case tag::ctrl::GetGlobalMaxNameLength:
            b.w32(value, max_name_length_);
            break;
        case tag::ctrl::GetImageMask1:
            if (!need_icon()) {
                break;
            }
            b.w32(value, block != nullptr && block->mask[0] != 0 ? block->addr + block->mask[0]
                                                                 : 0);
            break;
        case tag::ctrl::GetImageMask2:
            if (!need_icon()) {
                break;
            }
            b.w32(value, block != nullptr && block->mask[1] != 0 ? block->addr + block->mask[1]
                                                                 : 0);
            break;
        case tag::ctrl::SetTransparentColor1:
        case tag::ctrl::SetTransparentColor2:
        case tag::ctrl::SetPalette1:
        case tag::ctrl::SetPalette2:
        case tag::ctrl::SetPaletteSize1:
        case tag::ctrl::SetPaletteSize2:
        case tag::ctrl::SetImageData1:
        case tag::ctrl::SetImageData2:
            if (!need_icon()) {
                break;
            }
            error = ndk::ERROR_OBJECT_WRONG_TYPE;
            failed = item;
            break;
        case tag::ctrl::GetTransparentColor1:
        case tag::ctrl::GetTransparentColor2: {
            if (!need_icon()) {
                break;
            }
            const u32 index = which == tag::ctrl::GetTransparentColor1 ? 0 : 1;
            u32 transparent = 0xFFFFFFFFu;
            if (block != nullptr && block->palette_mapped &&
                index < static_cast<u32>(block->real_images)) {
                transparent = block->transparent[index];
            }
            b.w32(value, transparent);
            break;
        }
        case tag::ctrl::GetPalette1:
        case tag::ctrl::GetPalette2:
        case tag::ctrl::GetPaletteSize1:
        case tag::ctrl::GetPaletteSize2:
        case tag::ctrl::GetImageData1:
        case tag::ctrl::GetImageData2: {
            if (!need_icon()) {
                break;
            }
            const u32 index =
                (which == tag::ctrl::GetPalette1 || which == tag::ctrl::GetPaletteSize1 ||
                 which == tag::ctrl::GetImageData1)
                    ? 0
                    : 1;
            u32 answer = 0;
            if (block != nullptr && block->palette_mapped &&
                index < static_cast<u32>(block->real_images)) {
                if (which == tag::ctrl::GetPaletteSize1 ||
                    which == tag::ctrl::GetPaletteSize2) {
                    answer = block->palette_colours[index];
                } else if (which == tag::ctrl::GetImageData1 ||
                           which == tag::ctrl::GetImageData2) {
                    answer = block->chunky[index] != 0 ? block->addr + block->chunky[index] : 0;
                } else {
                    answer = block->palette[index] != 0 ? block->addr + block->palette[index] : 0;
                }
            }
            b.w32(value, answer);
            break;
        }
        case tag::ctrl::SetFrameless:
            if (!need_icon()) {
                break;
            }
            if (block == nullptr) {
                error = ndk::ERROR_OBJECT_WRONG_TYPE;
                failed = item;
            } else {
                block->frameless = value != 0;
            }
            break;
        case tag::ctrl::GetFrameless:
            if (!need_icon()) {
                break;
            }
            b.w32(value, block != nullptr && block->frameless ? 1 : 0);
            break;
        case tag::ctrl::SetNewIconsSupport:
            if (!need_icon()) {
                break;
            }
            if (block == nullptr) {
                error = ndk::ERROR_OBJECT_WRONG_TYPE;
                failed = item;
            } else {
                block->new_icons = value != 0;
            }
            break;
        case tag::ctrl::GetNewIconsSupport:
            if (!need_icon()) {
                break;
            }
            b.w32(value, block != nullptr && block->new_icons ? 1 : 0);
            break;
        case tag::ctrl::SetAspectRatio:
            if (!need_icon()) {
                break;
            }
            if (block == nullptr) {
                error = ndk::ERROR_OBJECT_WRONG_TYPE;
                failed = item;
            } else {
                block->aspect = static_cast<u8>(value);
            }
            break;
        case tag::ctrl::GetAspectRatio:
            if (!need_icon()) {
                break;
            }
            b.w8(value, block != nullptr ? block->aspect : 0);
            break;
        case tag::ctrl::SetWidth:
        case tag::ctrl::SetHeight:
            if (!need_icon()) {
                break;
            }
            error = ndk::ERROR_OBJECT_WRONG_TYPE;
            failed = item;
            break;
        case tag::ctrl::GetWidth:
        case tag::ctrl::GetHeight: {
            if (!need_icon()) {
                break;
            }
            u32 extent = 0;
            if (block != nullptr && block->real_images != 0) {
                extent = which == tag::ctrl::GetWidth ? block->width : block->height;
            } else {
                const u32 render =
                    b.r32(object + disk_object::Gadget + ndk::gg_GadgetRender);
                if (render != 0) {
                    extent = b.r16(render + (which == tag::ctrl::GetWidth ? image::Width
                                                                          : image::Height));
                }
            }
            b.w32(value, extent);
            break;
        }
        case tag::ctrl::IsPaletteMapped:
            if (!need_icon()) {
                break;
            }
            b.w32(value, block != nullptr && block->palette_mapped ? 1 : 0);
            break;
        case tag::ctrl::GetScreen:
        case tag::ctrl::IsNewIcon:
            if (!need_icon()) {
                break;
            }
            b.w32(value, 0);
            break;
        case tag::ctrl::HasRealImage2: {
            if (!need_icon()) {
                break;
            }
            bool has = false;
            if (block != nullptr && block->real_images != 0) {
                has = block->real_images == 2;
            } else {
                const u32 flags = b.r16(object + disk_object::Gadget + ndk::gg_Flags);
                const u32 select =
                    b.r32(object + disk_object::Gadget + ndk::gg_SelectRender);
                has = (flags & kGflgGadghImage) != 0 && select != 0;
            }
            b.w32(value, has ? 1 : 0);
            break;
        }
        case tag::ctrl::IsNativeIcon:
            if (!need_icon()) {
                break;
            }
            b.w32(value, block != nullptr ? 1 : 0);
            break;
        case tag::get::IsDefaultIcon:
            if (!need_icon()) {
                break;
            }
            b.w32(value, block != nullptr && block->is_default ? 1 : 0);
            break;
        case tag::get::GetArgbImageData1:
        case tag::get::GetArgbImageData2: {
            if (!need_icon()) {
                break;
            }
            if (block != nullptr && block->real_images != 0) {
                const u32 image_bytes =
                    static_cast<u32>(block->width) * block->height * 4;
                const u32 index = which == tag::get::GetArgbImageData1 ? 0 : 1;
                b.w32(value, block->addr + block->argb + index * image_bytes);
            } else {
                b.w32(value, 0);
                counted = false;
            }
            break;
        }
        default:
            counted = false;
            break;
        }
        if (error != 0) {
            break;
        }
        if (counted) {
            ++processed;
        }
    }
    if (error_item != 0) {
        b.w32(b.r32(error_item + 4), error);
    }
    if (error_tag_item != 0) {
        b.w32(b.r32(error_tag_item + 4), failed);
    }
    set_io_error(error);
    return processed;
}

u32 Icon::get_icon_tag_list(Bus& b, u32 name, u32 list) {
    const u32 error_item = tags::find(b, tag::ctrl::ErrorCode, list);
    const u32 default_item = tags::find(b, tag::get::IsDefaultIcon, list);
    auto finish = [&](u32 object, u32 error, bool is_default) {
        if (default_item != 0) {
            b.w32(b.r32(default_item + 4), is_default ? 1 : 0);
        }
        if (error_item != 0) {
            b.w32(b.r32(error_item + 4), error);
        }
        set_io_error(error);
        return object;
    };
    const u32 identify_buffer = tags::data(b, tag::get::IdentifyBuffer, list, 0);
    const bool identify_only = tags::data(b, tag::get::IdentifyOnly, list, 0) != 0;
    if (identify_buffer != 0) {
        b.w8(identify_buffer, 0);
    }
    if (identify_only && identify_buffer != 0) {
        return finish(0, 0, false);
    }
    const bool keep_tail = tags::data(b, tag::get::GetPaletteMappedIcon, list, 1) != 0;
    const u32 default_name_item = tags::find(b, tag::get::GetDefaultName, list);
    const u32 default_type_item = tags::find(b, tag::get::GetDefaultType, list);
    if (default_name_item != 0) {
        char name_text[kMaxNameChars + 1];
        if (!b.string(b.r32(default_name_item + 4), name_text, sizeof name_text)) {
            return finish(0, b.ok() ? ndk::ERROR_INVALID_COMPONENT_NAME
                                    : ndk::ERROR_REQUIRED_ARG_MISSING,
                          false);
        }
        char path[kPathBytes];
        u32 at = 0;
        for (u32 i = 0; i < sizeof kDefaultPrefix - 1; ++i) {
            path[at++] = kDefaultPrefix[i];
        }
        for (u32 i = 0; name_text[i] != '\0'; ++i) {
            if (at + 1 >= sizeof path) {
                return finish(0, ndk::ERROR_INVALID_COMPONENT_NAME, false);
            }
            path[at++] = name_text[i];
        }
        path[at] = '\0';
        u32 object = load_name_path(path, keep_tail);
        if (object != 0) {
            return finish(object, 0, false);
        }
        if (default_type_item != 0) {
            object = default_object_body(b.r32(default_type_item + 4));
            return finish(object, object != 0 ? 0 : dos_->last_error(), object != 0);
        }
        const u32 error = dos_->last_error();
        return finish(0, error != 0 ? error : ndk::ERROR_OBJECT_NOT_FOUND, false);
    }
    if (default_type_item != 0) {
        const u32 object = default_object_body(b.r32(default_type_item + 4));
        return finish(object, object != 0 ? 0 : dos_->last_error(), object != 0);
    }
    if (name == 0) {
        return finish(0, ndk::ERROR_REQUIRED_ARG_MISSING, false);
    }
    char name_text[kMaxNameChars + 1];
    if (!b.string(name, name_text, sizeof name_text)) {
        return finish(0, b.ok() ? ndk::ERROR_INVALID_COMPONENT_NAME
                                : ndk::ERROR_REQUIRED_ARG_MISSING,
                      false);
    }
    const u32 object = load_name_path(name_text, keep_tail);
    if (object != 0) {
        return finish(object, 0, false);
    }
    const u32 error = dos_->last_error();
    if (error == ndk::ERROR_OBJECT_NOT_FOUND &&
        tags::data(b, tag::get::FailIfUnavailable, list, 1) == 0) {
        const u32 fallback = default_object_body(object_type(name_text));
        return finish(fallback, fallback != 0 ? 0 : dos_->last_error(), fallback != 0);
    }
    return finish(0, error != 0 ? error : ndk::ERROR_OBJECT_NOT_FOUND, false);
}

// Fills in the caller's ICONA_ErrorCode variable, whether the call failed
// or not.
void Icon::report_error(Bus& b, u32 list, bool failed) {
    const u32 item = tags::find(b, tag::ctrl::ErrorCode, list);
    if (item != 0) {
        b.w32(b.r32(item + 4), failed ? dos_->last_error() : 0);
    }
}

u32 Icon::put_icon_tag_list(Bus& b, u32 name, u32 object, u32 list) {
    const u32 done = put_icon_tags(b, name, object, list);
    report_error(b, list, done == 0);
    return done;
}

u32 Icon::put_icon_tags(Bus& b, u32 name, u32 object, u32 list) {
    if (tags::find(b, tag::put::PutDefaultType, list) != 0 ||
        tags::find(b, tag::put::PutDefaultName, list) != 0) {
        set_io_error(ndk::ERROR_DISK_WRITE_PROTECTED);
        return 0;
    }
    char name_text[kMaxNameChars + 1];
    if (name == 0 || !b.string(name, name_text, sizeof name_text)) {
        set_io_error(ndk::ERROR_INVALID_COMPONENT_NAME);
        return 0;
    }
    char path[kPathBytes];
    if (!object_info_path(name_text, path, sizeof path)) {
        set_io_error(ndk::ERROR_INVALID_COMPONENT_NAME);
        return 0;
    }
    if (object == 0) {
        set_io_error(ndk::ERROR_REQUIRED_ARG_MISSING);
        return 0;
    }
    u32 error = 0;
    if (tags::data(b, tag::put::OnlyUpdatePosition, list, 0) != 0) {
        const Dos::Target target = dos_->examine(path);
        if (target.kind != Dos::TargetKind::File || target.size == 0) {
            set_io_error(target.kind == Dos::TargetKind::Missing ? dos_->last_error()
                                                                 : ndk::ERROR_OBJECT_WRONG_TYPE);
            return 0;
        }
        if (target.size > kMaxInfoBytes) {
            set_io_error(ndk::ERROR_OBJECT_TOO_LARGE);
            return 0;
        }
        HostBuffer file(target.size);
        if (file.data() == nullptr) {
            set_io_error(ndk::ERROR_NO_FREE_STORE);
            return 0;
        }
        u32 got = 0;
        if (!dos_->read_file(path, file.data(), target.size, got, error)) {
            return 0;
        }
        u8* bytes = file.data();
        const u32 x = b.r32(object + disk_object::CurrentX);
        const u32 y = b.r32(object + disk_object::CurrentY);
        const bool has_position = !(x == kNoIconPosition && y == kNoIconPosition);
        if (got >= disk_object::Bytes &&
            ((u32{bytes[0]} << 8) | bytes[1]) == kMagic) {
            write_be32(bytes + disk_object::CurrentX, x);
            write_be32(bytes + disk_object::CurrentY, y);
            return dos_->replace_file(path, bytes, got, error) ? 1 : 0;
        }
        if (got >= sizeof icon_png::kSignature &&
            __builtin_memcmp(bytes, icon_png::kSignature, sizeof icon_png::kSignature) == 0) {
            icon_png::Layout layout;
            if (icon_png::split(bytes, got, layout) == icon_png::Split::Ok) {
                const u8* old = layout.first.icon_chunk != 0
                                    ? bytes + layout.first.icon_data
                                    : nullptr;
                const u32 old_bytes = layout.first.icon_bytes;
                const u32 chunk_bytes =
                    icon_png::encode_position(old, old_bytes, has_position, x, y, nullptr);
                HostBuffer chunk(chunk_bytes != 0 ? chunk_bytes : 1);
                if (chunk.data() == nullptr) {
                    set_io_error(ndk::ERROR_NO_FREE_STORE);
                    return 0;
                }
                icon_png::encode_position(old, old_bytes, has_position, x, y, chunk.data());
                const u32 length = icon_png::rewrite(bytes, got, layout, chunk.data(),
                                                     chunk_bytes, nullptr);
                if (length == 0) {
                    set_io_error(ndk::ERROR_OBJECT_WRONG_TYPE);
                    return 0;
                }
                HostBuffer out(length);
                if (out.data() == nullptr) {
                    set_io_error(ndk::ERROR_NO_FREE_STORE);
                    return 0;
                }
                icon_png::rewrite(bytes, got, layout, chunk.data(), chunk_bytes, out.data());
                return dos_->replace_file(path, out.data(), length, error) ? 1 : 0;
            }
        }
    }
    // TODO: tell the Workbench about ICONPUTA_NotifyWorkbench
    HostBuffer out(kMaxInfoBytes);
    if (out.data() == nullptr) {
        set_io_error(ndk::ERROR_NO_FREE_STORE);
        return 0;
    }
    PutOptions options;
    options.preserve_old_images =
        tags::data(b, tag::put::PreserveOldIconImages, list, 1) != 0;
    options.drop_chunky = tags::data(b, tag::put::DropChunkyIconImage, list, 0) != 0;
    u32 length = 0;
    if (!encode_object(b, object, options, out, length, error, path)) {
        set_io_error(error);
        return 0;
    }
    return dos_->replace_file(path, out.data(), length, error) ? 1 : 0;
}

u32 Icon::dup_disk_object(Bus& b, u32 object, u32 list) {
    const u32 copy = dup_icon_object(b, object, list);
    report_error(b, list, copy == 0);
    return copy;
}

u32 Icon::dup_icon_object(Bus& b, u32 object, u32 list) {
    if (object == 0) {
        set_io_error(ndk::ERROR_REQUIRED_ARG_MISSING);
        return 0;
    }
    HostBuffer out(kMaxInfoBytes);
    if (out.data() == nullptr) {
        set_io_error(ndk::ERROR_NO_FREE_STORE);
        return 0;
    }
    u32 length = 0;
    u32 error = 0;
    if (!encode_object(b, object, PutOptions{}, out, length, error, nullptr)) {
        set_io_error(error);
        return 0;
    }
    const u32 copy = build_from_bytes(nullptr, out.data(), length, true);
    if (copy == 0) {
        return 0;
    }
    const bool keep_drawer = tags::data(b, tag::dup::DuplicateDrawerData, list, 1) != 0;
    const bool keep_images = tags::data(b, tag::dup::DuplicateImages, list, 1) != 0;
    const bool keep_image_data = tags::data(b, tag::dup::DuplicateImageData, list, 1) != 0;
    const bool keep_default_tool = tags::data(b, tag::dup::DuplicateDefaultTool, list, 1) != 0;
    const bool keep_tool_types = tags::data(b, tag::dup::DuplicateToolTypes, list, 1) != 0;
    const bool keep_tool_window = tags::data(b, tag::dup::DuplicateToolWindow, list, 1) != 0;
    const u32 gadget = copy + disk_object::Gadget;
    if (!keep_drawer) {
        b.w32(copy + disk_object::DrawerData, 0);
    }
    if (!keep_images) {
        b.w32(gadget + ndk::gg_GadgetRender, 0);
        b.w32(gadget + ndk::gg_SelectRender, 0);
    } else if (!keep_image_data) {
        for (u32 which : {ndk::gg_GadgetRender, ndk::gg_SelectRender}) {
            const u32 picture = b.r32(gadget + which);
            if (picture != 0) {
                b.w32(picture + image::ImageData, 0);
            }
        }
    }
    if (!keep_default_tool) {
        b.w32(copy + disk_object::DefaultTool, 0);
    }
    if (!keep_tool_types) {
        b.w32(copy + disk_object::ToolTypes, 0);
    }
    if (!keep_tool_window) {
        b.w32(copy + disk_object::ToolWindow, 0);
    }
    return copy;
}

bool Icon::colour_size(u32 object, i32& width, i32& height) const {
    const Block* block = find_block(object);
    if (block == nullptr || block->real_images == 0 || !colour_icons_) {
        return false;
    }
    width = block->width;
    height = block->height;
    return true;
}

bool Icon::frameless(u32 object) const {
    const Block* block = find_block(object);
    return global_frameless_ || (block != nullptr && block->frameless);
}

}
