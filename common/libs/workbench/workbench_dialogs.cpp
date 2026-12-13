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

#include "workbench_internal.hpp"

#include "../lock_set.hpp"

#include "../../dos_date.hpp"

#include <initializer_list>

namespace hombre {

using namespace workbench_detail;

namespace {

// struct DiskObject (workbench/workbench.h): the Gadget comes first.
constexpr u32 do_ToolTypes = 54;

// AmigaDOS protection bits: the four that deny an access are active low, so
// their check boxes show an allowed access; archive, pure, script and hold
// are set flags. Only the bits with a check box in the information window
// are here; the others stay as the object had them.
constexpr u32 kProtectDelete = 1u << 0;
constexpr u32 kProtectExecute = 1u << 1;
constexpr u32 kProtectWrite = 1u << 2;
constexpr u32 kProtectRead = 1u << 3;
constexpr u32 kProtectArchive = 1u << 4;
constexpr u32 kProtectScript = 1u << 6;

struct ProtectionBox {
    u16 id;
    u32 bit;
    bool denies;     // checked while the bit is clear
    bool on_drawer;  // a drawer has the box too
    const char* label;
};

// The boxes from the top down, a row each.
constexpr ProtectionBox kProtectionBoxes[] = {
    {Workbench::kInfoScript, kProtectScript, false, false, "Script"},
    {Workbench::kInfoArchived, kProtectArchive, false, true, "Archived"},
    {Workbench::kInfoReadable, kProtectRead, true, true, "Readable"},
    {Workbench::kInfoWritable, kProtectWrite, true, true, "Writable"},
    {Workbench::kInfoExecutable, kProtectExecute, true, false, "Executable"},
    {Workbench::kInfoDeletable, kProtectDelete, true, true, "Deletable"},
};
constexpr u32 kProtectionBoxCount = sizeof kProtectionBoxes / sizeof kProtectionBoxes[0];
// The characters of the longest of the labels.
constexpr i32 kProtectionLabelChars = 10;

// The type a Workbench object has, as the information window names it.
const char* object_type_name(u8 type) {
    switch (type) {
    case Workbench::kDrawer:
        return "Drawer";
    case Workbench::kTool:
        return "Tool";
    case Workbench::kProject:
        return "Project";
    case Workbench::kGarbage:
        return "Trashcan";
    case Workbench::kDisk:
        return "Volume";
    default:
        return "Unknown";
    }
}

// Writes a tag list from pairs of tag and data, ending it with TAG_DONE.
u32 write_tags(Bus& b, u32 at, std::initializer_list<u32> words) {
    u32 p = at;
    for (const u32 word : words) {
        b.w32(p, word);
        p += 4;
    }
    b.w32(p, ndk::TAG_DONE);
    return at;
}

// Builds the window of a dialog, sized by the screen's font. Its block of
// exec memory holds the NewWindow, the NewGadget and tags of the gadget
// being made and the strings the gadgets keep, and room a dialog asks for.
class DialogBuilder {
public:
    static constexpr i32 kMargin = 8;
    static constexpr u32 kTagWords = 10;

    DialogBuilder(m68k::Machine& m, Exec& exec, Graphics& graphics, Intuition& intuition,
                  GadTools& gadtools, u32 screen, Workbench::Dialog& dialog,
                  std::initializer_list<const char*> strings, u32 extra_bytes = 0,
                  i32 columns = 40)
        : bus_(m), intuition_(intuition), gadtools_(gadtools), dialog_(dialog), screen_(screen),
          font_(graphics.font_metrics(intuition.font_of_screen(screen))),
          bar_height_(static_cast<i32>(bus_.r8(screen + ndk::sc_BarHeight))),
          screen_width_(static_cast<i32>(bus_.r16(screen + ndk::sc_Width))),
          screen_height_(static_cast<i32>(bus_.r16(screen + ndk::sc_Height))),
          columns_(columns) {
        u32 bytes = kList + 4;
        for (const char* text : strings) {
            bytes += text_length(text) + 1;
        }
        // The structs in the extra room need an even address.
        bytes = (bytes + 3) & ~3u;
        dialog.block = exec.alloc_mem(bytes + extra_bytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
        dialog.block_bytes = bytes + extra_bytes;
        extra_ = dialog.block != 0 ? dialog.block + bytes : 0;
        at_ = dialog.block + kList + 4;
        if (dialog.block != 0) {
            dialog.gadgets = gadtools.create_context(dialog.block + kList);
            previous_ = dialog.gadgets;
        }
    }

    i32 width() const {
        const i32 wanted = columns_ * font_.x_size;
        const i32 room = screen_width_ - 2 * kCascadeX;
        return wanted < room ? wanted : room;
    }
    i32 inner_width() const { return width() - 2 * kMargin; }
    i32 line_height() const { return font_.y_size + 6; }
    i32 char_width() const { return font_.x_size; }
    i32 font_height() const { return font_.y_size; }
    i32 top() const { return bar_height_ + kMargin; }
    // The rows a window can take under the screen's bar.
    i32 room_below_bar() const { return screen_height_ - bar_height_ - 1; }
    // The room after the strings, which a dialog lays out itself.
    u32 extra() const { return extra_; }

    // Copies one of the strings the block was sized for into it.
    u32 put(const char* text) {
        const u32 start = at_;
        if (dialog_.block != 0) {
            for (u32 i = 0; text[i] != '\0'; ++i) {
                bus_.w8(at_++, static_cast<u8>(text[i]));
            }
            bus_.w8(at_++, 0);
        }
        return start;
    }

    // The tag list of the next gadget made, from pairs of tag and data.
    u32 tags(std::initializer_list<u32> words) {
        return dialog_.block != 0 ? write_tags(bus_, dialog_.block + kTags, words) : 0;
    }

    u32 add(u32 kind, u16 id, i32 left, i32 top, i32 width, u32 label, u32 place,
            u32 gadget_tags = 0, i32 height = 0) {
        using namespace gadtools_defs;
        if (previous_ == 0) {
            return 0;
        }
        const u32 gadget = dialog_.block + kNewGadget;
        bus_.w16(gadget + ng_LeftEdge, static_cast<u32>(left));
        bus_.w16(gadget + ng_TopEdge, static_cast<u32>(top));
        bus_.w16(gadget + ng_Width, static_cast<u32>(width));
        bus_.w16(gadget + ng_Height, static_cast<u32>(height > 0 ? height : line_height()));
        bus_.w32(gadget + ng_GadgetText, label);
        bus_.w16(gadget + ng_GadgetID, id);
        bus_.w32(gadget + ng_Flags, place);
        previous_ = gadtools_.create_gadget(kind, previous_, gadget, gadget_tags);
        return previous_;
    }

    // The accepting button on the left and Cancel on the right, each
    // columns characters wide.
    void buttons(i32 top, u32 accept, u32 cancel, i32 columns = 9) {
        using namespace gadtools_defs;
        const i32 button = columns * font_.x_size;
        add(BUTTON_KIND, Workbench::kDialogAccept, kMargin, top, button, accept, PLACETEXT_IN);
        add(BUTTON_KIND, Workbench::kDialogCancel, width() - kMargin - button, top, button,
            cancel, PLACETEXT_IN);
    }

    // Opens the window and draws its gadgets; height is what they take,
    // with bottom rows under them. A window that would pass the bottom of
    // the screen opens further up.
    bool open(u32 title, i32 height, i32 bottom = kMargin) {
        if (previous_ == 0) {
            return false;
        }
        const u32 window = dialog_.block;
        const i32 rows = height + bottom;
        i32 top = 2 * bar_height_;
        if (top + rows > screen_height_) {
            top = screen_height_ > rows ? screen_height_ - rows : 0;
        }
        bus_.w16(window + ndk::nw_LeftEdge, kCascadeX);
        bus_.w16(window + ndk::nw_TopEdge, static_cast<u32>(top));
        bus_.w16(window + ndk::nw_Width, static_cast<u32>(width()));
        bus_.w16(window + ndk::nw_Height, static_cast<u32>(rows));
        bus_.w8(window + ndk::nw_BlockPen, 1);
        bus_.w32(window + ndk::nw_IDCMPFlags, ndk::IDCMP_CLOSEWINDOW | ndk::IDCMP_GADGETUP);
        bus_.w32(window + ndk::nw_Flags, ndk::WFLG_DRAGBAR | ndk::WFLG_DEPTHGADGET |
                                             ndk::WFLG_CLOSEGADGET | ndk::WFLG_ACTIVATE);
        bus_.w32(window + ndk::nw_FirstGadget, dialog_.gadgets);
        bus_.w32(window + ndk::nw_Title, title);
        bus_.w32(window + ndk::nw_Screen, screen_);
        bus_.w16(window + ndk::nw_Type, ndk::CUSTOMSCREEN);
        dialog_.window = bus_.ok() ? intuition_.open_window(window, 0) : 0;
        if (dialog_.window != 0) {
            gadtools_.refresh_window(dialog_.window);
        }
        return dialog_.window != 0;
    }

private:
    static constexpr u32 kNewGadget = ndk::NewWindow_SIZEOF;
    static constexpr u32 kTags = kNewGadget + gadtools_defs::NewGadget_SIZEOF;
    static constexpr u32 kList = kTags + kTagWords * 4;

    Bus bus_;
    Intuition& intuition_;
    GadTools& gadtools_;
    Workbench::Dialog& dialog_;
    u32 screen_;
    Graphics::FontMetrics font_;
    i32 bar_height_;
    i32 screen_width_;
    i32 screen_height_;
    i32 columns_;
    u32 extra_ = 0;
    u32 at_ = 0;
    u32 previous_ = 0;
};

// Where an information dialog keeps the tool type rows, the default tool
// and the tag list of its later gadget changes, after its strings.
constexpr u32 kInfoRowStride = Workbench::kMaxToolTypeLength + 1;
constexpr u32 kInfoRowBytes = Workbench::kMaxToolTypes * kInfoRowStride;
constexpr u32 kInfoTagWords = 10;
constexpr u32 kInfoNodesAt = ndk::LH_SIZE;
constexpr u32 kInfoRowsAt = kInfoNodesAt + Workbench::kMaxToolTypes * ndk::LN_SIZE;
constexpr u32 kInfoDefaultAt = kInfoRowsAt + kInfoRowBytes;
constexpr u32 kInfoOriginalDefaultAt = kInfoDefaultAt + Workbench::kMaxDefaultToolLength + 1;
constexpr u32 kInfoTagsAt =
    kInfoOriginalDefaultAt + Workbench::kMaxDefaultToolLength + 1;
// The Region the image is cut off at while it is drawn.
constexpr u32 kInfoClipAt = kInfoTagsAt + kInfoTagWords * 4;
constexpr u32 kInfoExtraBytes = kInfoClipAt + kClipBytes;
// The most entries a tool type array can hold, its 64K .info bounding it.
constexpr u32 kMaxToolTypeTail = Icon::kMaxInfoBytes / 5;

// Copies the NUL-terminated string at from into to, at most max bytes of it.
void copy_guest_text(Bus& b, u32 to, u32 from, u32 max) {
    u32 i = 0;
    for (; i < max; ++i) {
        const u32 c = b.r8(from + i);
        if (c == 0) {
            break;
        }
        b.w8(to + i, static_cast<u8>(c));
    }
    b.w8(to + i, 0);
}

// Whether the text equals the string at guest up to text's NUL, a text of
// max bytes counting equal into a longer string: the window shows no more.
bool same_guest_prefix(Bus& b, u32 guest, const char* text, u32 max) {
    if (guest == 0) {
        return text[0] == '\0';
    }
    for (u32 i = 0;; ++i) {
        const u32 c = b.r8(guest + i);
        if (text[i] == '\0') {
            return c == 0;
        }
        if (c != static_cast<u8>(text[i])) {
            return false;
        }
        if (i + 1 == max) {
            return true;
        }
    }
}

const char* error_text(u32 error) {
    switch (error) {
    case ERROR_DISK_WRITE_PROTECTED:
        return "Disk is write-protected";
    case ERROR_OBJECT_EXISTS:
        return "Object already exists";
    case ERROR_OBJECT_NOT_FOUND:
        return "Object not found";
    case ERROR_NO_FREE_STORE:
        return "Not enough memory";
    case ERROR_NOT_A_DOS_DISK:
        return "Not a DOS disk";
    default:
        return nullptr;
    }
}

}  // namespace

// --- requesters and the information window --------------------------------

void Workbench::show_error(const char* what, const char* name, u32 error) {
    Message message;
    message.add(name).add(": ");
    const char* reason = error_text(error);
    if (reason != nullptr) {
        message.add(reason);
    } else {
        message.add("Error ").number(error);
    }
    LogLine().text("workbench: ").text(what).text(" ").text(message.text).send();
    copy_text(last_message_, sizeof last_message_, message.text);
    show_requester("Workbench Request", message.text);
}

void Workbench::show_requester(const char* title, const char* text) {
    easy(title, text, "Ok");
}

bool Workbench::confirm(const char* title, const char* text) {
    if (answer_ != nullptr) {
        return answer_(answer_ctx_, title, text, nullptr, 0);
    }
    return easy(title, text, "Ok|Cancel") == 1;
}

// Only the running desktop shows a requester: it waits for a button, which
// nothing presses in a test.
i32 Workbench::easy(const char* title, const char* text, const char* gadgets) {
    if (!running_ || machine_ == nullptr || exec_ == nullptr || intuition_ == nullptr) {
        return 0;
    }
    constexpr char kFormat[] = "%s";
    const u32 title_bytes = text_length(title) + 1;
    const u32 text_bytes = text_length(text) + 1;
    const u32 gadgets_bytes = text_length(gadgets) + 1;
    const u32 bytes = ndk::EasyStruct_SIZEOF + 4 + sizeof kFormat + gadgets_bytes + title_bytes +
                      text_bytes;
    const u32 block = exec_->alloc_mem(bytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (block == 0) {
        return 0;
    }
    Bus b(*machine_);
    const u32 args = block + ndk::EasyStruct_SIZEOF;
    u32 at = args + 4;
    auto put = [&](const char* part, u32 length) {
        const u32 start = at;
        for (u32 i = 0; i < length; ++i) {
            b.w8(at + i, static_cast<u8>(part[i]));
        }
        at += length;
        return start;
    };
    const u32 format_at = put(kFormat, sizeof kFormat);
    const u32 gadgets_at = put(gadgets, gadgets_bytes);
    const u32 title_at = put(title, title_bytes);
    const u32 text_at = put(text, text_bytes);
    b.w32(block + ndk::es_StructSize, ndk::EasyStruct_SIZEOF);
    b.w32(block + ndk::es_Flags, 0);
    b.w32(block + ndk::es_Title, title_at);
    b.w32(block + ndk::es_TextFormat, format_at);
    b.w32(block + ndk::es_GadgetFormat, gadgets_at);
    b.w32(args, text_at);
    const DrawerWindow* root = find_window(kRootWindow);
    const u32 window = root != nullptr ? root->window : 0;
    const i32 answer = b.ok() ? intuition_->easy_request(window, block, 0, args) : 0;
    exec_->free_mem(block, bytes);
    return answer;
}

bool Workbench::can_show_dialog() const {
    return machine_ != nullptr && exec_ != nullptr && intuition_ != nullptr &&
           gadtools_ != nullptr && graphics_ != nullptr && dos_ != nullptr && screen_ != 0;
}

template <typename OnGadget>
Workbench::Reply Workbench::dialog_input(const Dialog& dialog, OnGadget on_gadget) {
    Bus b(*machine_);
    const u32 port = b.r32(dialog.window + ndk::wd_UserPort);
    u32 message = 0;
    while (b.ok() && port != 0 && (message = exec_->get_message(port)) != 0) {
        const u32 idcmp_class = b.r32(message + ndk::im_Class);
        const u32 code = b.r16(message + ndk::im_Code);
        const u32 gadget = b.r32(message + ndk::im_IAddress);
        exec_->reply_message(message);
        if (idcmp_class == ndk::IDCMP_CLOSEWINDOW) {
            return Reply::Cancelled;
        }
        if (idcmp_class != ndk::IDCMP_GADGETUP) {
            continue;
        }
        const u32 id = b.r16(gadget + ndk::gg_GadgetID);
        const Reply reply = id == kDialogCancel ? Reply::Cancelled : on_gadget(id, code);
        if (reply != Reply::Waiting) {
            return reply;
        }
    }
    return b.ok() && port != 0 ? Reply::Waiting : Reply::Cancelled;
}

template <typename Step>
Workbench::Reply Workbench::wait_for_reply(const Dialog& dialog, Step step) {
    Bus b(*machine_);
    const u32 bit = b.r8(b.r32(dialog.window + ndk::wd_UserPort) + ndk::mp_SigBit);
    Reply reply = Reply::Cancelled;
    while (b.ok() && bit < 32 && (reply = step()) == Reply::Waiting &&
           exec_->wait_for(1u << bit, ~u64(0)) != 0) {
    }
    return reply;
}

void Workbench::close_dialog(Dialog& dialog) {
    if (dialog.window != 0) {
        intuition_->close_window(dialog.window);
    }
    gadtools_->free_gadgets(dialog.gadgets);
    if (dialog.block != 0) {
        exec_->free_mem(dialog.block, dialog.block_bytes);
    }
    dialog = Dialog{};
}

bool Workbench::ask_text(const char* title, const char* prompt, const char* initial, char* out,
                         u32 size) {
    if (out == nullptr || size == 0) {
        return false;
    }
    if (answer_ != nullptr) {
        copy_text(out, size, initial);
        return answer_(answer_ctx_, title, prompt, out, size);
    }
    TextRequest request{};
    if (!running_ || !open_text_request(title, prompt, initial, size, request)) {
        return false;
    }
    const Reply reply =
        wait_for_reply(request, [&] { return text_request_input(request, out, size); });
    close_dialog(request);
    return reply == Reply::Accepted;
}

// A prompt above a string gadget, with Ok and Cancel buttons under it.
bool Workbench::open_text_request(const char* title, const char* prompt, const char* initial,
                                  u32 size, TextRequest& request) {
    using namespace gadtools_defs;
    if (!can_show_dialog() || size < 2) {
        return false;
    }
    request = TextRequest{};
    DialogBuilder dialog(*machine_, *exec_, *graphics_, *intuition_, *gadtools_, screen_, request,
                         {title, prompt, initial, "Ok", "Cancel"});
    const u32 title_at = dialog.put(title);
    const u32 prompt_at = dialog.put(prompt);
    const u32 initial_at = dialog.put(initial);
    const u32 ok_at = dialog.put("Ok");
    const u32 cancel_at = dialog.put("Cancel");
    // The prompt takes a line above the string gadget.
    const i32 string_top = dialog.top() + dialog.font_height() + 2;
    const i32 button_top = string_top + dialog.line_height() + DialogBuilder::kMargin;
    request.string =
        dialog.add(STRING_KIND, kRequestString, DialogBuilder::kMargin, string_top,
                   dialog.inner_width(), prompt_at, PLACETEXT_ABOVE,
                   dialog.tags({GTST_String, initial_at, GTST_MaxChars, size - 1}));
    dialog.buttons(button_top, ok_at, cancel_at);
    if (!dialog.open(title_at, button_top + dialog.line_height())) {
        LogLine().text("workbench: could not ask for ").text(prompt).send();
        close_dialog(request);
        return false;
    }
    intuition_->activate_string(request.string, request.window);
    return true;
}

Workbench::Reply Workbench::text_request_input(const TextRequest& request, char* out, u32 size) {
    return dialog_input(request, [&](u32 id, u32 code) {
        if (id != kRequestOk && (id != kRequestString || code != '\r')) {
            return Reply::Waiting;
        }
        Bus b(*machine_);
        const u32 info = b.r32(request.string + ndk::gg_SpecialInfo);
        return b.string(b.r32(info + ndk::si_Buffer), out, size) ? Reply::Accepted
                                                                  : Reply::Cancelled;
    });
}

// The information window, laid out as the 3.1 one. The check boxes go down
// the right edge, a row each; the lines of the left block share those rows
// and the framed image stands between the two, under the name. The date is
// on the last of the rows, and the string gadgets, the tool types and the
// buttons follow below. A short screen gets fewer rows of tool types.
bool Workbench::open_info(u32 window_id, u32 icon_id, InfoRequest& request) {
    using namespace gadtools_defs;
    const DrawerWindow* window = find_window(window_id);
    const IconEntry* icon = file_icon(window_id, icon_id);
    if (icon == nullptr && window != nullptr && window_id == kRootWindow) {
        // A disk on the desktop.
        const IconEntry* disk = find_icon(icon_id);
        icon = disk != nullptr && disk->owner == kRootWindow && disk->type == kDisk ? disk
                                                                                   : nullptr;
    }
    if (icon == nullptr) {
        const IconEntry* other = find_icon(icon_id);
        show_error("cannot show", other != nullptr ? other->name : "?",
                   ERROR_OBJECT_WRONG_TYPE);
        return false;
    }
    if (icon->not_dos) {
        show_error("cannot show", icon->name, ERROR_NOT_A_DOS_DISK);
        return false;
    }
    if (!can_show_dialog() || icon->object == 0) {
        return false;
    }
    const bool is_disk = icon->type == kDisk;
    char path[Dos::kMaxPath];
    char drawer[Dos::kMaxPath];
    if (!icon_path(*window, *icon, path)) {
        return false;
    }
    if (!is_disk) {
        copy_text(drawer, sizeof drawer, drawer_of(*window, *icon));
    } else if (!volume_root(*icon, drawer)) {
        return false;
    }
    Bus b(*machine_);
    Dos::FileInfo info{};
    Dos::VolumeInfo volume{};
    bool has_object = false;
    if (is_disk) {
        has_object = dos_->volume_info(drawer, volume);
    } else {
        info = dos_->file_info(path);
        has_object = info.kind != Dos::TargetKind::Missing;
    }
    // An icon that stands for nothing but its .info shows what its type has.
    const bool as_file = !is_disk && (has_object ? info.kind == Dos::TargetKind::File
                                                 : icon->type == kTool || icon->type == kProject);
    const bool show_stack = icon->type == kTool || icon->type == kProject;
    const bool show_default_tool = icon->type == kProject || is_disk;
    const bool show_tool_types = show_stack || is_disk || icon->type == kDrawer ||
                                 icon->type == kGarbage;

    Message name_line;
    name_line.add(icon->name).add(" (").add(object_type_name(icon->type)).add(")");
    // A file's blocks and bytes; a disk's blocks, those used and free and
    // the bytes of one.
    Message blocks_line;
    Message second_line;
    Message free_line;
    Message block_size_line;
    if (is_disk && has_object) {
        blocks_line.grouped(volume.blocks);
        second_line.grouped(volume.used);
        free_line.grouped(volume.blocks > volume.used ? volume.blocks - volume.used : 0);
        block_size_line.grouped(volume.block_bytes);
    } else if (has_object && as_file) {
        blocks_line.grouped(info.blocks);
        second_line.grouped(info.size);
    }
    Message date_line;
    if (has_object) {
        char date[LEN_DATSTRING];
        char time[LEN_DATSTRING];
        const DosStamp stamp = is_disk ? DosStamp{volume.days, volume.minutes, volume.ticks}
                                       : DosStamp{info.days, info.minutes, info.ticks};
        if (dos_format_date(stamp, FORMAT_DEF, 0, 0, date, sizeof date, nullptr, 0, time,
                            sizeof time) != 0) {
            date_line.add(date).add(" ").add(time);
        }
    }
    const char* status = !is_disk || !has_object ? ""
                         : volume.writable       ? "Read/Write"
                                                 : "Read Only";
    char default_tool[kMaxDefaultToolLength + 1]{};
    const u32 default_ptr = b.r32(icon->object + do_DefaultTool);
    for (u32 i = 0; default_ptr != 0 && i < kMaxDefaultToolLength; ++i) {
        const u32 c = b.r8(default_ptr + i);
        if (c == 0) {
            break;
        }
        default_tool[i] = static_cast<char>(c);
        default_tool[i + 1] = '\0';
    }
    const i32 stack = static_cast<i32>(b.r32(icon->object + do_StackSize));

    request = InfoRequest{};
    copy_text(request.path, sizeof request.path, path);
    copy_text(request.name, sizeof request.name, icon->name);
    copy_text(request.comment_text, sizeof request.comment_text, info.comment);
    request.protection = info.protection;
    request.has_object = has_object;
    request.is_disk = is_disk;
    request.drive = icon->drive;
    request.window_id = window_id;
    request.icon_id = icon_id;
    request.show_stack = show_stack;
    request.show_default_tool = show_default_tool;
    request.show_tool_types = show_tool_types;

    static_assert(kProtectionBoxCount == 6);
    DialogBuilder dialog(
        *machine_, *exec_, *graphics_, *intuition_, *gadtools_, screen_, request,
        {name_line.text, blocks_line.text, second_line.text, free_line.text,
         block_size_line.text, date_line.text, status, default_tool, drawer, info.comment,
         "Blocks:", "Bytes:", "Used:", "Free:", "Block size:", "Stack:", "Last Changed:",
         "Created:", "Status:", "Comment:", "Default Tool:", "Tool Types:", "New", "Del",
         "Save", "Cancel", "", kProtectionBoxes[0].label, kProtectionBoxes[1].label,
         kProtectionBoxes[2].label, kProtectionBoxes[3].label, kProtectionBoxes[4].label,
         kProtectionBoxes[5].label},
        kInfoExtraBytes, 58);
    if (dialog.extra() == 0) {
        close_dialog(request);
        return false;
    }

    const u32 extra = dialog.extra();
    request.list = extra;
    request.rows = extra + kInfoRowsAt;
    request.default_text = extra + kInfoDefaultAt;
    request.original_default = extra + kInfoOriginalDefaultAt;
    request.tags = extra + kInfoTagsAt;
    request.empty_text = dialog.put("");
    request.original_stack = static_cast<u32>(stack);
    u32 default_length = 0;
    for (; default_tool[default_length] != '\0'; ++default_length) {
        b.w8(request.default_text + default_length,
             static_cast<u8>(default_tool[default_length]));
        b.w8(request.original_default + default_length,
             static_cast<u8>(default_tool[default_length]));
    }
    b.w8(request.default_text + default_length, 0);
    b.w8(request.original_default + default_length, 0);
    if (show_tool_types) {
        const u32 array = b.r32(icon->object + do_ToolTypes);
        while (array != 0 && request.row_count < kMaxToolTypes) {
            const u32 entry = b.r32(array + request.row_count * 4);
            if (entry == 0) {
                break;
            }
            const u32 row = request.rows + request.row_count * kInfoRowStride;
            copy_guest_text(b, row, entry, kMaxToolTypeLength);
            request.origin[request.row_count] = static_cast<u8>(request.row_count);
            ++request.row_count;
        }
    }
    request.original_row_count = request.row_count;
    link_tool_types(request);

    // The columns: a label ends a gap before its gadget, the labels of the
    // left block before value_left, those of the rows below before
    // field_left, and those of the check boxes before box_left.
    constexpr i32 kLeftLabelChars = 11;   // "Block size:"
    constexpr i32 kFieldLabelChars = 13;  // "Last Changed:"
    constexpr i32 kValueChars = 12;
    constexpr i32 kStatusChars = 10;      // "Read/Write"
    constexpr i32 kRowGap = 4;
    constexpr i32 kBottom = 6;
    const i32 margin = DialogBuilder::kMargin;
    const i32 cell = dialog.char_width();
    const i32 font_h = dialog.font_height();
    const i32 gadget_h = dialog.line_height();
    const i32 right = dialog.width() - margin;
    const i32 box_w = static_cast<i32>(kCheckBoxWidth);
    const i32 box_h = static_cast<i32>(kCheckBoxHeight);
    const i32 row_h = std::max(box_h, font_h + 3);
    const i32 rows_top = dialog.top() - 4;
    const i32 box_left = right - box_w;
    const i32 box_labels_left = box_left - kGadgetLabelGap - kProtectionLabelChars * cell;
    const i32 value_left = margin + kLeftLabelChars * cell + kGadgetLabelGap;
    const i32 field_left = margin + kFieldLabelChars * cell + kGadgetLabelGap;
    const i32 field_width = right - field_left;
    const auto row_top = [&](i32 row) { return rows_top + row * row_h; };
    const auto text_line = [&](u16 id, i32 left, i32 row, i32 width, const char* label,
                               const char* text) {
        dialog.add(TEXT_KIND, id, left, row_top(row), std::max(width, cell), dialog.put(label),
                   PLACETEXT_LEFT, dialog.tags({GTTX_Text, dialog.put(text)}), row_h);
    };

    // The frame of the image, between the left block and the labels of
    // the check boxes, and the name in the middle above it. A long name
    // moves left to stay clear of the first check box's label.
    request.frame_left = value_left + (kValueChars + 1) * cell + 4;
    request.frame_top = rows_top + font_h + 3;
    request.frame_width = box_labels_left - 5 - request.frame_left;
    request.frame_height = row_top(5) - 2 - request.frame_top;
    const u32 font = intuition_->font_of_screen(screen_);
    const i32 name_span = static_cast<i32>(graphics_->text_width(
        font, reinterpret_cast<const u8*>(name_line.text), text_length(name_line.text)));
    const i32 name_limit =
        as_file ? box_left - kGadgetLabelGap -
                      (static_cast<i32>(text_length(kProtectionBoxes[0].label)) + 1) * cell
                : right;
    i32 name_left = request.frame_left + (request.frame_width - name_span) / 2;
    name_left = std::max(margin, std::min(name_left, name_limit - name_span));
    dialog.add(TEXT_KIND, kInfoName, name_left, rows_top,
               std::max(cell, std::min(name_span, name_limit - name_left)), 0, 0,
               dialog.tags({GTTX_Text, dialog.put(name_line.text)}), font_h + 2);

    const i32 value_width = kValueChars * cell;
    if (is_disk) {
        text_line(kInfoBlocks, value_left, 1, value_width, "Blocks:", blocks_line.text);
        text_line(kInfoUsed, value_left, 2, value_width, "Used:", second_line.text);
        text_line(kInfoFree, value_left, 3, value_width, "Free:", free_line.text);
        text_line(kInfoBlockSize, value_left, 4, value_width, "Block size:",
                  block_size_line.text);
    } else if (as_file) {
        text_line(kInfoBlocks, value_left, 1, value_width, "Blocks:", blocks_line.text);
        text_line(kInfoBytes, value_left, 2, value_width, "Bytes:", second_line.text);
    }
    if (show_stack) {
        // In the middle of the two rows above the date.
        request.stack_gadget = dialog.add(
            INTEGER_KIND, kInfoStack, value_left, row_top(3) + (2 * row_h - gadget_h) / 2,
            value_width, dialog.put("Stack:"), PLACETEXT_LEFT,
            dialog.tags({GTIN_Number, static_cast<u32>(stack), GTIN_MaxChars, 10}));
    }
    for (u32 i = 0; !is_disk && i < kProtectionBoxCount; ++i) {
        const ProtectionBox& box = kProtectionBoxes[i];
        if (!as_file && !box.on_drawer) {
            continue;
        }
        const bool set = (info.protection & box.bit) != 0;
        dialog.add(CHECKBOX_KIND, box.id, box_left,
                   row_top(static_cast<i32>(i)) + (row_h - box_h) / 2, 0,
                   dialog.put(box.label), PLACETEXT_LEFT,
                   dialog.tags({GTCB_Checked, has_object && box.denies != set ? 1u : 0u,
                                ndk::GA_Disabled, has_object ? 0u : 1u}));
    }
    // The date shares the last row with the Deletable box, or with
    // whether a disk can be written.
    i32 date_right = box_labels_left;
    if (is_disk) {
        const i32 status_left = right - kStatusChars * cell;
        text_line(kInfoStatus, status_left, 5, kStatusChars * cell, "Status:", status);
        date_right = status_left - kGadgetLabelGap - 7 * cell;
    }
    text_line(kInfoDate, field_left, 5, date_right - cell - field_left,
              is_disk ? "Created:" : "Last Changed:", date_line.text);

    i32 top = row_top(static_cast<i32>(kProtectionBoxCount)) + 3;
    if (!is_disk) {
        request.comment_gadget = dialog.add(
            STRING_KIND, kInfoComment, field_left, top, field_width, dialog.put("Comment:"),
            PLACETEXT_LEFT,
            dialog.tags({GTST_String, dialog.put(info.comment), GTST_MaxChars,
                         Dos::kMaxComment, ndk::GA_Disabled, has_object ? 0u : 1u}));
        top += gadget_h + kRowGap;
    }
    if (show_default_tool) {
        request.default_tool_gadget = dialog.add(
            STRING_KIND, kInfoDefaultTool, field_left, top, field_width,
            dialog.put("Default Tool:"), PLACETEXT_LEFT,
            dialog.tags({GTST_String, dialog.put(default_tool), GTST_MaxChars,
                         kMaxDefaultToolLength}));
        top += gadget_h + kRowGap;
    }
    if (show_tool_types) {
        // As many rows as the screen has room for under its bar, with the
        // string, the buttons and the bottom edge below them.
        const i32 item_h = font_h + 1;
        const i32 below = 2 * kListViewFrame + gadget_h + kRowGap + gadget_h + kBottom;
        const i32 rows = std::clamp((dialog.room_below_bar() - top - below) / item_h, 1,
                                    static_cast<i32>(kInfoToolTypeRows));
        const i32 list_h = rows * item_h + 2 * kListViewFrame;
        request.visible_rows = static_cast<u32>(rows);
        // The list view puts the string that edits the selected row under
        // its rows; New and Del stand left of it, and Del and the string
        // are ghosted until a row is selected.
        request.tool_gadget = dialog.add(
            STRING_KIND, kInfoTool, field_left, top + list_h, field_width, 0, 0,
            dialog.tags({GTST_String, request.empty_text, GTST_MaxChars, kMaxToolTypeLength,
                         ndk::GA_Disabled, 1}));
        request.tool_types_gadget = dialog.add(
            LISTVIEW_KIND, kInfoToolTypes, field_left, top, field_width,
            dialog.put("Tool Types:"), PLACETEXT_LEFT,
            dialog.tags({GTLV_Labels, request.list, GTLV_ShowSelected, request.tool_gadget,
                         GTLV_ItemHeight, static_cast<u32>(item_h)}),
            list_h + gadget_h);
        const i32 button = (kFieldLabelChars * cell + 2) / 2;
        dialog.add(BUTTON_KIND, kInfoNew, margin, top + list_h, button, dialog.put("New"),
                   PLACETEXT_IN);
        request.delete_gadget = dialog.add(
            BUTTON_KIND, kInfoDel, margin + button + 2, top + list_h, button,
            dialog.put("Del"), PLACETEXT_IN, dialog.tags({ndk::GA_Disabled, 1}));
        top += list_h + gadget_h + kRowGap;
    }
    const u32 save_at = dialog.put("Save");
    const u32 cancel_at = dialog.put("Cancel");
    dialog.buttons(top, save_at, cancel_at, 8);
    if (!dialog.open(dialog.put(drawer), top + gadget_h, kBottom)) {
        LogLine().text("workbench: could not show information for ").text(icon->name).send();
        close_dialog(request);
        return false;
    }
    draw_info_image(request, icon->object, extra + kInfoClipAt);
    return true;
}

// The frame is recessed: dark along the top and left, light along the
// bottom and right.
void Workbench::draw_info_image(const InfoRequest& request, u32 object, u32 clip) {
    const i32 inner_width = request.frame_width - 2;
    const i32 inner_height = request.frame_height - 2;
    if (inner_width <= 0 || inner_height <= 0) {
        return;
    }
    Bus b(*machine_);
    const u32 rp = b.r32(request.window + ndk::wd_RPort);
    // The layer's clip region changes under its lock.
    const DrawLock lock(*graphics_, rp);
    if (!lock || !intuition_->window_open(request.window)) {
        return;
    }
    const i32 x0 = request.frame_left;
    const i32 y0 = request.frame_top;
    const i32 x1 = x0 + request.frame_width - 1;
    const i32 y1 = y0 + request.frame_height - 1;
    graphics_->set_pens(rp, kFrameShadowPen, 0, ndk::JAM1);
    graphics_->rect_fill(rp, x0, y0, x1 - 1, y0);
    graphics_->rect_fill(rp, x0, y0, x0, y1 - 1);
    graphics_->set_pens(rp, kFrameShinePen, 0, ndk::JAM1);
    graphics_->rect_fill(rp, x0 + 1, y1, x1, y1);
    graphics_->rect_fill(rp, x1, y0 + 1, x1, y1);
    const IconArt art = art_of(b, object, icon_);
    if (art.render == 0) {
        return;
    }
    // The Region's box is the inside of the frame; its one rectangle is
    // relative to the box.
    const u32 rect = clip + ndk::Region_SIZEOF;
    b.w16(clip + ndk::rg_bounds, static_cast<u32>(x0 + 1));
    b.w16(clip + ndk::rg_bounds + 2, static_cast<u32>(y0 + 1));
    b.w16(clip + ndk::rg_bounds + 4, static_cast<u32>(x1 - 1));
    b.w16(clip + ndk::rg_bounds + 6, static_cast<u32>(y1 - 1));
    b.w32(clip + ndk::rg_RegionRectangle, rect);
    b.w32(rect + ndk::rr_Next, 0);
    b.w32(rect + ndk::rr_Prev, 0);
    b.w16(rect + ndk::rr_bounds, 0);
    b.w16(rect + ndk::rr_bounds + 2, 0);
    b.w16(rect + ndk::rr_bounds + 4, static_cast<u32>(inner_width - 1));
    b.w16(rect + ndk::rr_bounds + 6, static_cast<u32>(inner_height - 1));
    const InnerClip inside(*machine_, rp, clip);
    Icon::DrawOptions options;
    options.frameless = true;
    options.erase = false;
    icon_->draw_icon_state(rp, object, nullptr,
                           x0 + 1 + (inner_width - art.width) / 2 - art.left,
                           y0 + 1 + (inner_height - art.height) / 2 - art.top, 0, options);
}

// Makes the exec List of the rows anew.
void Workbench::link_tool_types(const InfoRequest& request) {
    Bus b(*machine_);
    b.w32(request.list + ndk::LH_HEAD, request.list + ndk::LH_TAIL);
    b.w32(request.list + ndk::LH_TAIL, 0);
    b.w32(request.list + ndk::LH_TAILPRED, request.list + ndk::LH_HEAD);
    for (u32 i = 0; i < request.row_count; ++i) {
        const u32 node = request.list + ndk::LH_SIZE + i * ndk::LN_SIZE;
        const u32 last = b.r32(request.list + ndk::LH_TAILPRED);
        b.w32(node + ndk::LN_SUCC, request.list + ndk::LH_TAIL);
        b.w32(node + ndk::LN_PRED, last);
        b.w32(last + ndk::LN_SUCC, node);
        b.w32(request.list + ndk::LH_TAILPRED, node);
        b.w32(node + ndk::LN_NAME, request.rows + i * kInfoRowStride);
    }
}

// The list scrolls the selected row into view and puts its text in the
// string gadget.
void Workbench::show_tool_types(InfoRequest& request, u32 selected) {
    using namespace gadtools_defs;
    Bus b(*machine_);
    link_tool_types(request);
    if (selected == kNoToolType) {
        gadtools_->set_gadget_attrs(
            request.tool_gadget, request.window,
            write_tags(b, request.tags, {GTST_String, request.empty_text}));
    }
    // The tags stop before GTLV_MakeVisible when no row is selected.
    const u32 tags = write_tags(b, request.tags,
                                {GTLV_Labels, request.list, GTLV_Selected, selected,
                                 selected != kNoToolType ? GTLV_MakeVisible : ndk::TAG_DONE,
                                 selected});
    gadtools_->set_gadget_attrs(request.tool_types_gadget, request.window, tags);
    request.selected = selected;
    set_tool_type_editing(request, selected != kNoToolType);
}

void Workbench::set_tool_type_editing(InfoRequest& request, bool editing) {
    if (request.editing == editing) {
        return;
    }
    Bus b(*machine_);
    for (const u32 gadget : {request.tool_gadget, request.delete_gadget}) {
        gadtools_->set_gadget_attrs(
            gadget, request.window,
            write_tags(b, request.tags, {ndk::GA_Disabled, editing ? 0u : 1u}));
    }
    request.editing = editing;
}

void Workbench::add_tool_type(InfoRequest& request) {
    if (request.row_count >= kMaxToolTypes) {
        return;
    }
    Bus b(*machine_);
    b.w8(request.rows + request.row_count * kInfoRowStride, 0);
    request.origin[request.row_count] = kNewToolType;
    ++request.row_count;
    show_tool_types(request, request.row_count - 1);
    intuition_->activate_string(request.tool_gadget, request.window);
}

void Workbench::delete_tool_type(InfoRequest& request) {
    const u32 removed = request.selected;
    if (removed >= request.row_count) {
        return;
    }
    Bus b(*machine_);
    const u32 later = request.row_count - removed - 1;
    u8* rows = b.bytes_at(request.rows + removed * kInfoRowStride,
                          (later + 1) * kInfoRowStride);
    if (rows == nullptr) {
        return;
    }
    __builtin_memmove(rows, rows + kInfoRowStride, later * kInfoRowStride);
    __builtin_memmove(request.origin + removed, request.origin + removed + 1, later);
    --request.row_count;
    show_tool_types(request, request.row_count == 0 ? kNoToolType
                             : later != 0          ? removed
                                                   : removed - 1);
}

// A row that shows only the start of a longer tool type stays that tool
// type until its text is changed.
void Workbench::commit_tool_type(InfoRequest& request) {
    if (request.selected >= request.row_count) {
        return;
    }
    Bus b(*machine_);
    const u32 string_info = b.r32(request.tool_gadget + ndk::gg_SpecialInfo);
    char text[kMaxToolTypeLength + 1]{};
    const u32 row = request.rows + request.selected * kInfoRowStride;
    if (b.string(b.r32(string_info + ndk::si_Buffer), text, sizeof text) &&
        !same_guest_prefix(b, row, text, kMaxToolTypeLength)) {
        copy_guest_text(b, row, b.r32(string_info + ndk::si_Buffer), kMaxToolTypeLength);
        request.origin[request.selected] = kNewToolType;
    }
}

// Rows added and left empty are no tool types.
void Workbench::drop_empty_tool_types(InfoRequest& request) {
    Bus b(*machine_);
    for (u32 i = request.row_count; i > 0; --i) {
        if (request.origin[i - 1] == kNewToolType &&
            b.r8(request.rows + (i - 1) * kInfoRowStride) == 0) {
            request.selected = i - 1;
            delete_tool_type(request);
        }
    }
}

// Return in the string gadget replaces the selected row's text.
void Workbench::edit_tool_type(InfoRequest& request) {
    commit_tool_type(request);
    if (request.selected < request.row_count) {
        show_tool_types(request, request.selected);
    }
}

Workbench::Reply Workbench::info_input(InfoRequest& request) {
    return dialog_input(request, [&](u32 id, u32 code) {
        if (id == kInfoSave) {
            return Reply::Accepted;
        }
        if (id == kInfoToolTypes && code < request.row_count) {
            request.selected = code;
            set_tool_type_editing(request, true);
            intuition_->activate_string(request.tool_gadget, request.window);
        } else if (id == kInfoNew) {
            add_tool_type(request);
        } else if (id == kInfoDel) {
            delete_tool_type(request);
        } else if (id == kInfoTool && code == '\r') {
            edit_tool_type(request);
        }
        return Reply::Waiting;
    });
}

// Writes the stack, default tool and tool types the window changed into the
// .info. The rows and strings set on the object are this block's own, and
// the object's pointers go back before it is freed, so it frees only its
// own memory.
bool Workbench::save_icon_info(InfoRequest& request, bool& changed, u32& error) {
    changed = false;
    error = 0;
    Bus b(*machine_);
    const u32 stack_info =
        request.stack_gadget != 0 ? b.r32(request.stack_gadget + ndk::gg_SpecialInfo) : 0;
    const i32 stack =
        stack_info != 0 ? static_cast<i32>(b.r32(stack_info + ndk::si_LongInt)) : 0;
    char default_tool[kMaxDefaultToolLength + 1]{};
    if (request.show_default_tool) {
        const u32 string_info = b.r32(request.default_tool_gadget + ndk::gg_SpecialInfo);
        if (string_info == 0 ||
            !b.string(b.r32(string_info + ndk::si_Buffer), default_tool, sizeof default_tool)) {
            error = ERROR_OBJECT_WRONG_TYPE;
            return false;
        }
    }
    const bool stack_changed =
        request.show_stack && static_cast<u32>(stack) != request.original_stack;
    const bool default_changed =
        request.show_default_tool &&
        !same_guest_prefix(b, request.original_default, default_tool, kMaxDefaultToolLength);
    if (request.show_tool_types) {
        // The string gadget may hold a row Return was not pressed in.
        commit_tool_type(request);
        drop_empty_tool_types(request);
    }
    bool types_changed = request.show_tool_types &&
                         request.row_count != request.original_row_count;
    for (u32 i = 0; request.show_tool_types && !types_changed && i < request.row_count; ++i) {
        types_changed = request.origin[i] != i;
    }
    if (!stack_changed && !default_changed && !types_changed) {
        return true;
    }

    u32 object = icon_->load_object(request.path);
    if (object == 0 && request.is_disk) {
        // A disk without a Disk.info gets one of the shape it shows.
        object = request.drive == kNoDrive ? icon_->ram_disk_object()
                                           : icon_->default_object(kDisk);
    }
    if (object == 0) {
        error = dos_->last_error();
        if (error == 0) {
            error = ERROR_OBJECT_WRONG_TYPE;
        }
        return false;
    }
    const u32 object_default = b.r32(object + do_DefaultTool);
    const u32 object_types = b.r32(object + do_ToolTypes);
    u32 block = 0;
    u32 block_bytes = 0;
    if (types_changed) {
        // Rows past the window's cap stay as the .info has them.
        u32 original_count = 0;
        while (object_types != 0 && original_count < kMaxToolTypeTail &&
               b.r32(object_types + original_count * 4) != 0) {
            ++original_count;
        }
        const u32 tail = original_count > kMaxToolTypes ? original_count - kMaxToolTypes : 0;
        const u32 count = request.row_count + tail;
        if (count != 0) {
            block_bytes = (count + 1) * 4;
            block = exec_->alloc_mem(block_bytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
            if (block == 0) {
                error = ERROR_NO_FREE_STORE;
                icon_->free_object(object);
                return false;
            }
            // A row that was not changed keeps the object's own string,
            // which may be longer than the row.
            for (u32 i = 0; i < request.row_count; ++i) {
                const u32 origin = request.origin[i];
                b.w32(block + i * 4, origin < original_count
                                         ? b.r32(object_types + origin * 4)
                                         : request.rows + i * kInfoRowStride);
            }
            for (u32 i = 0; i < tail; ++i) {
                b.w32(block + (request.row_count + i) * 4,
                      b.r32(object_types + (kMaxToolTypes + i) * 4));
            }
        }
        b.w32(object + do_ToolTypes, block);
    }
    if (stack_changed) {
        b.w32(object + do_StackSize, static_cast<u32>(stack));
    }
    if (default_changed) {
        u32 length = 0;
        for (; default_tool[length] != '\0'; ++length) {
            b.w8(request.default_text + length, static_cast<u8>(default_tool[length]));
        }
        b.w8(request.default_text + length, 0);
        b.w32(object + do_DefaultTool,
              default_tool[0] != '\0' ? request.default_text : 0);
    }
    const bool saved = b.ok() && icon_->save_object(request.path, object, error);
    b.w32(object + do_DefaultTool, object_default);
    b.w32(object + do_ToolTypes, object_types);
    icon_->free_object(object);
    if (block != 0) {
        exec_->free_mem(block, block_bytes);
    }
    if (!saved) {
        if (error == 0) {
            error = ERROR_OBJECT_WRONG_TYPE;
        }
        return false;
    }
    request.original_stack = static_cast<u32>(stack);
    request.original_row_count = request.row_count;
    for (u32 i = 0; i < request.row_count; ++i) {
        request.origin[i] = static_cast<u8>(i);
    }
    copy_guest_text(b, request.original_default, request.default_text, kMaxDefaultToolLength);
    changed = true;
    return true;
}

bool Workbench::save_info(InfoRequest& request) {
    if (machine_ == nullptr || dos_ == nullptr || icon_ == nullptr) {
        return false;
    }
    Bus b(*machine_);
    u32 error = 0;
    bool changed = false;
    if (request.has_object && request.comment_gadget != 0) {
        const auto box_gadget = [&](u16 id) {
            for (u32 gadget = request.gadgets, i = 0; gadget != 0 && i < 64;
                 ++i, gadget = b.r32(gadget + ndk::gg_NextGadget)) {
                if (b.r16(gadget + ndk::gg_GadgetID) == id) {
                    return gadget;
                }
            }
            return u32{0};
        };
        // A bit without a check box stays as the object has it.
        u32 protection = request.protection;
        for (const ProtectionBox& box : kProtectionBoxes) {
            const u32 gadget = box_gadget(box.id);
            if (gadget == 0) {
                continue;
            }
            const bool allowed = (b.r16(gadget + ndk::gg_Flags) & ndk::GFLG_SELECTED) != 0;
            const bool set = box.denies ? !allowed : allowed;
            protection = set ? protection | box.bit : protection & ~box.bit;
        }
        char comment[Dos::kMaxComment + 1]{};
        const u32 string_info = b.r32(request.comment_gadget + ndk::gg_SpecialInfo);
        if (!b.ok() || !b.string(b.r32(string_info + ndk::si_Buffer), comment, sizeof comment)) {
            return false;
        }
        if (protection != request.protection) {
            if (!dos_->set_protection_bits(request.path, protection, error)) {
                show_error("cannot save", request.name, error);
                return false;
            }
            request.protection = protection;
            changed = true;
        }
        if (!same_text(comment, request.comment_text)) {
            if (!dos_->set_file_comment(request.path, comment, error)) {
                show_error("cannot save", request.name, error);
                return false;
            }
            copy_text(request.comment_text, sizeof request.comment_text, comment);
            changed = true;
        }
    }
    bool info_changed = false;
    if ((request.show_stack || request.show_default_tool || request.show_tool_types) &&
        !save_icon_info(request, info_changed, error)) {
        show_error("cannot save", request.name, error);
        return false;
    }
    if (info_changed) {
        if (request.is_disk) {
            reload_disk_icon(request);
        } else if (DrawerWindow* window = find_window(request.window_id); window != nullptr) {
            update_window(*window);
        }
        changed = true;
    }
    if (changed) {
        LogLine().text("workbench: saved ").text(request.path).send();
    }
    return true;
}

void Workbench::reload_disk_icon(const InfoRequest& request) {
    IconEntry* icon = find_icon(request.icon_id);
    if (icon == nullptr || icon->owner != kRootWindow || icon->type != kDisk) {
        return;
    }
    const u32 fresh = icon_->load_object(request.path);
    if (fresh == 0) {
        return;
    }
    if (icon->owned && icon->object != 0) {
        icon_->free_object(icon->object);
    }
    icon = find_icon(request.icon_id);
    if (icon == nullptr) {
        icon_->free_object(fresh);
        return;
    }
    icon->object = fresh;
    icon->owned = true;
}

void Workbench::show_information(u32 window_id, u32 icon_id) {
    InfoRequest request{};
    if (!running_ || !open_info(window_id, icon_id, request)) {
        return;
    }
    if (wait_for_reply(request, [&] { return info_input(request); }) == Reply::Accepted) {
        save_info(request);
    }
    close_dialog(request);
}

}
