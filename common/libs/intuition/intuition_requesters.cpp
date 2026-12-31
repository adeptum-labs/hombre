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

#include "intuition_internal.hpp"

#include "../../hid_mouse.hpp"

#include "../chrome/chrome_amiga.hpp"
#include "../chrome/chrome_paint.hpp"
#include "../chrome/chrome_skins.hpp"
#include "../graphics/lock_set.hpp"

namespace hombre {

using namespace intuition_detail;

namespace {

constexpr char kSystemRequestTitle[] = "System Request";

// Formats the guest format string at format, taking the arguments from the
// stream at data, into out: at most capacity - 1 characters, NUL included.
// A null format gives an empty string.
bool format_requester_text(Exec& exec, Bus& b, u32 format, u32& data, char* out, u32 capacity) {
    out[0] = '\0';
    if (format == 0) {
        return true;
    }
    struct Sink {
        char* out;
        u32 capacity;
        u32 length = 0;

        bool put(u32 c) {
            if (length + 1 >= capacity) {
                return false;
            }
            out[length++] = static_cast<char>(c);
            return true;
        }
    } sink{out, capacity};
    exec.format_text(b, format, data, FormatSink(sink));
    out[sink.length] = '\0';
    return b.ok();
}

struct RequesterLine {
    const char* text;
    u32 length;
};

u32 split_requester_lines(const char* text, RequesterLine* lines, u32 max) {
    u32 count = 0;
    const char* at = text;
    for (;;) {
        const char* end = at;
        while (*end != '\0' && *end != '\n') {
            ++end;
        }
        if (count < max) {
            lines[count++] = RequesterLine{at, static_cast<u32>(end - at)};
        }
        if (*end == '\0') {
            return count;
        }
        at = end + 1;
    }
}

// The characters of the text that fit in room pixels in font, from x on
// the baseline.
void draw_requester_text(Graphics& graphics, u32 rp, i32 x, i32 baseline, const char* text,
                         u32 length, i32 room, u8 pen, u32 font) {
    const u8* chars = reinterpret_cast<const u8*>(text);
    const u32 shown = graphics.text_fit(font, chars, length, room);
    if (shown == 0) {
        return;
    }
    graphics.set_pens(rp, pen, 0, ndk::JAM1);
    graphics.move(rp, x, baseline);
    graphics.plain_text_in(rp, font, chars, shown);
}

}

Intuition::Requester* Intuition::find_requester(u32 window) {
    return requesters_.find_if([&](const Requester& req) { return req.window == window; });
}

const Intuition::Requester* Intuition::find_requester(u32 window) const {
    return requesters_.find_if([&](const Requester& req) { return req.window == window; });
}

void Intuition::drop_requester(u32 window) {
    requesters_.remove_if([&](const Requester& req) { return req.window == window; });
}

Intuition::RequesterScreen Intuition::requester_screen(u32 window) const {
    if (window != 0 && window_open(window)) {
        const u32 screen = Bus(*machine_).r32(window + ndk::wd_WScreen);
        if (screen != 0) {
            return RequesterScreen{screen, false};
        }
    }
    return RequesterScreen{public_screen(), true};
}

i32 Intuition::requester_line_height(u32 window) {
    const ScreenRecord* rec = find_screen_record(requester_screen(window).screen);
    return rec != nullptr ? rec->metrics.font_height : 8;
}

void Intuition::paint_requester_body(const Requester& req) {
    if (machine_ == nullptr || graphics_ == nullptr || !window_open(req.window)) {
        return;
    }
    Bus b(*machine_);
    const u32 rp = b.r32(req.window + ndk::wd_RPort);
    const u32 screen = b.r32(req.window + ndk::wd_WScreen);
    const ScreenRecord* srec = find_screen_record(screen);
    if (!b.ok() || rp == 0 || srec == nullptr) {
        return;
    }
    const i32 req_w = static_cast<i32>(b.r16(req.window + ndk::wd_Width));
    const i32 req_h = static_cast<i32>(b.r16(req.window + ndk::wd_Height));
    const u32 depth = b.r8(b.r32(rp + ndk::rp_BitMap) + ndk::bm_Depth);
    const chrome::DrawInfoPens drawinfo =
        screen_pens(b, srec->draw_info, pen_prefs_for(srec->depth));
    const chrome::BoxPens pens = chrome::requester_pens(depth, drawinfo);
    const chrome::Metrics& style = srec->metrics;
    begin_batch();
    chrome::AmigaSurface state{*graphics_, rp};
    const chrome::Surface surface = chrome::amiga_surface(state, depth);
    const chrome::Skin skin = chrome::skin_for_depth(depth);
    const chrome::Look look{depth};
    const Rect paper{static_cast<i32>(chrome::kBorderLeft), style.border_top(),
                     req_w - static_cast<i32>(chrome::kBorderRight) - 1,
                     req_h - static_cast<i32>(chrome::kBorderBottom) - 1};
    if (paper.x1 >= paper.x0 && paper.y1 >= paper.y0) {
        const bool papered =
            skin == chrome::Skin::OS4 || skin == chrome::Skin::Elementary;
        surface.fill(surface.ctx, paper, papered ? look(chrome::kInactiveBar2) : 0);
    }
    if (req.text_box.x1 >= req.text_box.x0 && req.text_box.y1 >= req.text_box.y0) {
        chrome::paint_requester_field(surface, depth, drawinfo, req.text_box);
        for (u32 i = 0; i < req.run_count && i < kMaxRequesterLines; ++i) {
            const Requester::Run& run = req.runs[i];
            const i32 x = req.text_box.x0 + kRequesterTextPad + run.left;
            const i32 top = req.text_box.y0 + kRequesterTextPad + run.top;
            if (top + style.font_height - 1 > req.text_box.y1) {
                continue;
            }
            draw_requester_text(*graphics_, rp, x, top + style.font_baseline,
                                req.text + run.offset, run.length,
                                req.text_box.x1 - kRequesterTextPad - x + 1, pens.text,
                                style.font);
        }
    }
    for (u32 i = 0; i < req.button_count; ++i) {
        chrome::paint_requester_button(surface, depth, drawinfo, req.buttons[i], false);
        chrome::paint_label(surface, req.buttons[i],
                            reinterpret_cast<const u8*>(req.labels[i]), req.label_length[i],
                            pens.text, style);
    }
    end_batch();
}

u32 Intuition::build_requester(u32 window, u32 title, const RequesterText* text, u32 text_count,
                               const RequesterLabel* labels, u32 label_count, u32 idcmp,
                               i32 min_width, i32 min_height) {
    if (machine_ == nullptr || exec_ == nullptr || graphics_ == nullptr) {
        return 0;
    }
    if (!requesters_.reserve()) {
        LogLine().text("intuition: requester limit reached").send();
        return 0;
    }
    Bus b(*machine_);
    const auto [screen, visits] = requester_screen(window);
    if (!has_screen(screen)) {
        LogLine().text("intuition: requester without a screen").send();
        return 0;
    }
    const i32 screen_w = static_cast<i32>(b.r16(screen + ndk::sc_Width));
    const i32 screen_h = static_cast<i32>(b.r16(screen + ndk::sc_Height));
    if (!b.ok() || screen_w <= 0 || screen_h <= 0) {
        return 0;
    }

    Requester req;
    req.idcmp = idcmp;
    const u32 button_count =
        label_count < kMaxRequesterButtons ? label_count : kMaxRequesterButtons;
    for (u32 i = 0; i < button_count; ++i) {
        u32 length = labels[i].length;
        if (length >= kMaxRequesterLabel) {
            length = kMaxRequesterLabel - 1;
        }
        for (u32 j = 0; j < length; ++j) {
            req.labels[i][j] = labels[i].text[j];
        }
        req.labels[i][length] = '\0';
        req.label_length[i] = static_cast<u8>(length);
        ++req.button_count;
    }

    // The text and the labels are in the font of the screen's titles.
    const chrome::Metrics style = find_screen_record(screen)->metrics;
    const auto text_span = [&](const char* chars, u32 length) {
        return static_cast<i32>(
            graphics_->text_width(style.font, reinterpret_cast<const u8*>(chars), length));
    };
    i32 text_left = text_count != 0 ? text[0].left : 0;
    i32 text_right = 0;
    i32 text_bottom = 0;
    for (u32 i = 0; i < text_count; ++i) {
        text_left = smaller(text_left, text[i].left);
        text_right = larger(text_right, text[i].left + text_span(text[i].text, text[i].length));
        text_bottom = larger(text_bottom, text[i].top + style.font_height);
    }
    i32 widest_label = 0;
    for (u32 i = 0; i < req.button_count; ++i) {
        widest_label = larger(widest_label, text_span(req.labels[i], req.label_length[i]));
    }

    const i32 button_h = style.font_height + kRequesterButtonLeading;
    const i32 button_w = widest_label + kRequesterButtonPad;
    const i32 button_row_w =
        req.button_count <= 1
            ? button_w
            : static_cast<i32>(req.button_count) * button_w +
                  static_cast<i32>(req.button_count - 1) * kRequesterButtonGap;
    const i32 text_box_w = text_right + 2 * kRequesterTextPad;
    const i32 text_box_h = text_bottom + 2 * kRequesterTextPad;
    const i32 content_w = larger(text_box_w, button_row_w);
    const i32 content_h = text_box_h + kRequesterGap + button_h;
    i32 width = content_w + 2 * kRequesterMargin + static_cast<i32>(chrome::kBorderLeft) +
                static_cast<i32>(chrome::kBorderRight);
    const i32 border_top = style.border_top();
    i32 height = content_h + 2 * kRequesterMargin + border_top +
                 static_cast<i32>(chrome::kBorderBottom);
    width = larger(width, min_width);
    height = larger(height, min_height);
    width = smaller(width, screen_w);
    height = smaller(height, screen_h);
    const i32 left = (screen_w - width) / 2;
    const i32 top = (screen_h - height) / 2;

    u32 requester_title = title;
    if (requester_title == 0 && window != 0 && window_open(window)) {
        requester_title = b.r32(window + ndk::wd_Title);
    }
    const bool literal_title = requester_title == 0;
    const u32 title_bytes = literal_title ? sizeof kSystemRequestTitle : 0;
    const u32 new_window_bytes = ndk::NewWindow_SIZEOF + title_bytes;
    const u32 new_window = exec_->alloc_mem(new_window_bytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (new_window == 0) {
        LogLine().text("intuition: no memory for a requester").send();
        return 0;
    }
    if (literal_title) {
        requester_title = new_window + ndk::NewWindow_SIZEOF;
        for (u32 i = 0; i < sizeof kSystemRequestTitle; ++i) {
            b.w8(requester_title + i, static_cast<u8>(kSystemRequestTitle[i]));
        }
    }
    b.w16(new_window + ndk::nw_LeftEdge, static_cast<u32>(left));
    b.w16(new_window + ndk::nw_TopEdge, static_cast<u32>(top));
    b.w16(new_window + ndk::nw_Width, static_cast<u32>(width));
    b.w16(new_window + ndk::nw_Height, static_cast<u32>(height));
    b.w8(new_window + ndk::nw_DetailPen, 0);
    b.w8(new_window + ndk::nw_BlockPen, 1);
    b.w32(new_window + ndk::nw_IDCMPFlags, ndk::IDCMP_MOUSEBUTTONS | idcmp);
    b.w32(new_window + ndk::nw_Flags, ndk::WFLG_DRAGBAR | ndk::WFLG_DEPTHGADGET |
                                          ndk::WFLG_ACTIVATE | ndk::WFLG_RMBTRAP);
    b.w32(new_window + ndk::nw_Title, requester_title);
    b.w32(new_window + ndk::nw_Screen, screen);
    b.w16(new_window + ndk::nw_Type, visits ? ndk::PUBLICSCREEN : ndk::CUSTOMSCREEN);
    const u32 requester = b.ok() ? open_window(new_window, 0) : 0;
    exec_->free_mem(new_window, new_window_bytes);
    if (!b.ok()) {
        return 0;
    }
    if (requester == 0) {
        LogLine().text("intuition: could not open the requester").send();
        return 0;
    }

    const i32 req_w = static_cast<i32>(b.r16(requester + ndk::wd_Width));
    const i32 req_h = static_cast<i32>(b.r16(requester + ndk::wd_Height));
    const i32 inner_x0 = static_cast<i32>(chrome::kBorderLeft) + kRequesterMargin;
    const i32 inner_x1 =
        req_w - static_cast<i32>(chrome::kBorderRight) - 1 - kRequesterMargin;
    const i32 inner_y0 = border_top + kRequesterMargin;
    const i32 inner_y1 =
        req_h - static_cast<i32>(chrome::kBorderBottom) - 1 - kRequesterMargin;
    const i32 button_y1 = inner_y1;
    const i32 button_y0 = button_y1 - button_h + 1;
    const i32 span = larger(0, inner_x1 - inner_x0 + 1);
    const i32 last_x = larger(inner_x0, inner_x1 - button_w + 1);
    for (u32 i = 0; i < req.button_count; ++i) {
        i32 x = inner_x0;
        if (req.button_count == 1) {
            x = span > button_w ? inner_x0 + (span - button_w) / 2 : inner_x0;
        } else {
            x = inner_x0 + (last_x - inner_x0) * static_cast<i32>(i) /
                               static_cast<i32>(req.button_count - 1);
        }
        req.buttons[i] = Rect{x, button_y0, x + button_w - 1, button_y1};
    }
    req.window = requester;
    // The field is as wide as the row of buttons, with the lines in its middle
    // as one block. Text too wide for it starts at its left edge.
    const i32 spare = span - 2 * kRequesterTextPad - (text_right - text_left);
    const i32 text_shift = larger(0, spare) / 2 - text_left;
    req.text_box = Rect{inner_x0, inner_y0, inner_x1,
                        smaller(inner_y0 + text_box_h - 1, button_y0 - kRequesterGap - 1)};
    for (u32 i = 0; i < text_count && req.run_count < kMaxRequesterLines; ++i) {
        const u32 room = req.text_bytes < kMaxRequesterText ? kMaxRequesterText - req.text_bytes
                                                            : 0;
        u32 length = text[i].length < room ? text[i].length : room;
        for (u32 j = 0; j < length; ++j) {
            req.text[req.text_bytes + j] = text[i].text[j];
        }
        req.runs[req.run_count++] =
            Requester::Run{req.text_bytes, length, text[i].left + text_shift, text[i].top};
        req.text_bytes += length;
    }
    Requester* stored = requesters_.add();
    *stored = req;
    paint_requester_body(*stored);

    char name[41];
    name[0] = '\0';
    const u32 title_at = b.r32(requester + ndk::wd_Title);
    for (u32 i = 0; title_at != 0 && i + 1 < sizeof name; ++i) {
        const u32 c = b.r8(title_at + i);
        name[i] = c >= 0x20 && c < 0x7F ? static_cast<char>(c) : '\0';
        name[i + 1] = '\0';
        if (c == 0 || !b.ok()) {
            name[i] = '\0';
            break;
        }
    }
    LogLine().text("intuition: requester ").text(name).text(" opened").send();
    return requester;
}

// body of: BuildEasyRequestArgs build_easy_request build_easy_request_args
u32 Intuition::build_easy_request_body(u32 window, u32 easy_struct, u32 idcmp, u32 args) {
    if (machine_ == nullptr) {
        return 0;
    }
    Bus b(*machine_);
    const u32 easy_title = b.r32(easy_struct + ndk::es_Title);
    const u32 text_format = b.r32(easy_struct + ndk::es_TextFormat);
    const u32 gadget_format = b.r32(easy_struct + ndk::es_GadgetFormat);
    if (!b.ok()) {
        return 0;
    }
    if (gadget_format == 0) {
        LogLine().text("intuition: requester without gadgets").send();
        return 0;
    }

    char text[kMaxRequesterText];
    char gadgets[kMaxRequesterGadgetText];
    u32 stream = args;
    if (!format_requester_text(*exec_, b, text_format, stream, text, sizeof text) ||
        !format_requester_text(*exec_, b, gadget_format, stream, gadgets, sizeof gadgets)) {
        return 0;
    }

    RequesterLine lines[kMaxRequesterLines];
    const u32 line_count = split_requester_lines(text, lines, kMaxRequesterLines);
    RequesterText runs[kMaxRequesterLines];
    const i32 line_height = requester_line_height(window);
    for (u32 i = 0; i < line_count; ++i) {
        runs[i] = RequesterText{lines[i].text, lines[i].length, 0,
                                static_cast<i32>(i) * line_height};
    }

    RequesterLabel labels[kMaxRequesterButtons];
    char label_text[kMaxRequesterButtons][kMaxRequesterLabel];
    u32 label_count = 0;
    bool too_many_buttons = false;
    char* at = gadgets;
    for (;;) {
        char* end = at;
        while (*end != '\0' && *end != '|') {
            ++end;
        }
        if (label_count < kMaxRequesterButtons) {
            u32 length = static_cast<u32>(end - at);
            if (length >= kMaxRequesterLabel) {
                length = kMaxRequesterLabel - 1;
            }
            for (u32 i = 0; i < length; ++i) {
                label_text[label_count][i] = at[i];
            }
            label_text[label_count][length] = '\0';
            labels[label_count] = RequesterLabel{label_text[label_count], length};
            ++label_count;
        } else {
            too_many_buttons = true;
        }
        if (*end == '\0') {
            break;
        }
        at = end + 1;
    }
    if (too_many_buttons) {
        LogLine().text("intuition: requester has more than ").dec(kMaxRequesterButtons)
            .text(" buttons").send();
    }

    return build_requester(window, easy_title, runs, line_count, labels, label_count, idcmp, 0,
                           0);
}

// body of: SysReqHandler sys_req_handler
i32 Intuition::sys_req_handler_body(u32 window, u32 idcmp_ptr, bool wait) {
    Requester* req = find_requester(window);
    if (req == nullptr || machine_ == nullptr || exec_ == nullptr || graphics_ == nullptr) {
        return -2;
    }
    Bus b(*machine_);
    const u32 port = b.r32(window + ndk::wd_UserPort);
    if (!b.ok() || port == 0) {
        return -2;
    }
    for (;;) {
        const u32 message = exec_->get_message(port);
        if (message == 0) {
            if (!wait) {
                return -2;
            }
            const u32 bit = b.r8(port + ndk::mp_SigBit);
            if (!b.ok() || bit >= 32) {
                return -2;
            }
            if (exec_->wait_for(1u << bit, ~u64(0)) == 0) {
                return -2;
            }
            // Other tasks ran while this one waited, and may have closed the window.
            req = find_requester(window);
            if (req == nullptr) {
                return -2;
            }
            continue;
        }
        const u32 idcmp_class = b.r32(message + ndk::im_Class);
        const u32 code = b.r16(message + ndk::im_Code);
        const i32 mouse_x = static_cast<i16>(b.r16(message + ndk::im_MouseX));
        const i32 mouse_y = static_cast<i16>(b.r16(message + ndk::im_MouseY));
        exec_->reply_message(message);
        // A patch on ReplyMsg may have closed the requester's window.
        req = find_requester(window);
        if (req == nullptr || !b.ok()) {
            return -2;
        }
        if (idcmp_class != ndk::IDCMP_MOUSEBUTTONS && (idcmp_class & req->idcmp) != 0) {
            if (idcmp_ptr != 0) {
                Bus out(*machine_);
                out.w32(idcmp_ptr, idcmp_class);
            }
            return -1;
        }
        if (idcmp_class != ndk::IDCMP_MOUSEBUTTONS) {
            continue;
        }
        i32 hit = -1;
        for (u32 i = 0; i < req->button_count; ++i) {
            const Rect& box = req->buttons[i];
            if (mouse_x >= box.x0 && mouse_x <= box.x1 && mouse_y >= box.y0 &&
                mouse_y <= box.y1) {
                hit = static_cast<i32>(i);
                break;
            }
        }
        if (code == ndk::SELECTDOWN) {
            const i32 before = req->pressed;
            req->pressed = hit;
            if (before >= 0 && before != hit) {
                draw_requester_button(window, static_cast<u32>(before), false);
            }
            if (hit >= 0) {
                draw_requester_button(window, static_cast<u32>(hit), true);
            }
        } else if (code == ndk::SELECTUP && req->pressed >= 0) {
            const u32 pressed = static_cast<u32>(req->pressed);
            req->pressed = -1;
            if (hit == static_cast<i32>(pressed)) {
                return pressed + 1 == req->button_count ? 0 : static_cast<i32>(pressed + 1);
            }
            draw_requester_button(window, pressed, false);
        }
    }
}

void Intuition::draw_requester_button(u32 window, u32 index, bool pressed) {
    if (machine_ == nullptr || graphics_ == nullptr) {
        return;
    }
    LockSet locks(*exec_);
    if (!take_window(locks, window)) {
        return;
    }
    const Requester* req = find_requester(window);
    if (req == nullptr || index >= req->button_count) {
        return;
    }
    Bus b(*machine_);
    const u32 rp = b.r32(window + ndk::wd_RPort);
    if (!b.ok() || rp == 0) {
        return;
    }
    const u32 depth = b.r8(b.r32(rp + ndk::rp_BitMap) + ndk::bm_Depth);
    const ScreenRecord* srec = find_screen_record(b.r32(window + ndk::wd_WScreen));
    if (!b.ok() || srec == nullptr) {
        return;
    }
    const chrome::DrawInfoPens drawinfo =
        screen_pens(b, srec->draw_info, pen_prefs_for(srec->depth));
    const chrome::BoxPens pens = chrome::requester_pens(depth, drawinfo);
    begin_batch();
    chrome::AmigaSurface state{*graphics_, rp};
    const chrome::Surface surface = chrome::amiga_surface(state, depth);
    chrome::paint_requester_button(surface, depth, drawinfo, req->buttons[index], pressed);
    chrome::paint_label(surface, req->buttons[index],
                        reinterpret_cast<const u8*>(req->labels[index]),
                        req->label_length[index], pens.text, window_metrics(window));
    end_batch();
}

// body of: FreeSysRequest free_sys_request
void Intuition::free_sys_request_body(u32 window) {
    if (window == 0 || window == 1 || find_requester(window) == nullptr) {
        return;
    }
    close_window(window);
}

// body of: EasyRequestArgs easy_request easy_request_args
i32 Intuition::easy_request_body(u32 window, u32 easy_struct, u32 idcmp_ptr, u32 args) {
    if (machine_ == nullptr) {
        return 0;
    }
    Bus b(*machine_);
    // The classes that end the requester early come in through *idcmp_ptr,
    // which also takes the class that ended it.
    const u32 idcmp = idcmp_ptr != 0 ? b.r32(idcmp_ptr) : 0;
    const u32 requester = b.ok() ? build_easy_request(window, easy_struct, idcmp, args) : 0;
    if (requester == 0) {
        return 0;
    }
    i32 result = -2;
    while (result == -2 && machine_->cpu.exit == m68k::ExitReason::None) {
        result = sys_req_handler(requester, idcmp_ptr, true);
    }
    free_sys_request(requester);
    return result;
}

// The requester AutoRequest and BuildSysRequest show: the texts of the body
// and a button for each of the two others that is there. Its window, or 0.
u32 Intuition::build_text_request(u32 window, u32 body, u32 pos_text, u32 neg_text, u32 idcmp,
                                  i32 width, i32 height) {
    if (machine_ == nullptr || exec_ == nullptr || graphics_ == nullptr) {
        return 0;
    }
    Bus b(*machine_);
    char text[kMaxRequesterText];
    RequesterText runs[kMaxRequesterLines];
    u32 run_count = 0;
    u32 used = 0;
    for (u32 it = body; it != 0 && run_count < kMaxRequesterLines;
         it = b.r32(it + kItNextText)) {
        const u32 text_at = b.r32(it + kItText);
        const u32 chars = itext_chars(b, text_at);
        const u32 room = used < kMaxRequesterText - 1 ? kMaxRequesterText - 1 - used : 0;
        const u32 length = chars < room ? chars : room;
        for (u32 i = 0; i < length; ++i) {
            text[used + i] = static_cast<char>(b.r8(text_at + i));
        }
        runs[run_count++] = RequesterText{text + used, length,
                                          static_cast<i16>(b.r16(it + kItLeftEdge)),
                                          static_cast<i16>(b.r16(it + kItTopEdge))};
        used += length;
        if (!b.ok()) {
            return 0;
        }
    }

    char label_text[2][kMaxRequesterLabel];
    RequesterLabel labels[2];
    u32 label_count = 0;
    auto read_label = [&](u32 it, char* out) {
        const u32 text_at = b.r32(it + kItText);
        const u32 chars = itext_chars(b, text_at);
        const u32 length = chars < kMaxRequesterLabel - 1 ? chars : kMaxRequesterLabel - 1;
        for (u32 i = 0; i < length; ++i) {
            out[i] = static_cast<char>(b.r8(text_at + i));
        }
        out[length] = '\0';
        return length;
    };
    if (pos_text != 0) {
        const u32 length = read_label(pos_text, label_text[label_count]);
        labels[label_count] = RequesterLabel{label_text[label_count], length};
        ++label_count;
    }
    if (neg_text != 0) {
        const u32 length = read_label(neg_text, label_text[label_count]);
        labels[label_count] = RequesterLabel{label_text[label_count], length};
        ++label_count;
    }
    if (!b.ok()) {
        return 0;
    }

    return build_requester(window, 0, runs, run_count, labels, label_count, idcmp, width, height);
}

// body of: AutoRequest auto_request
bool Intuition::auto_request_body(u32 window, u32 body, u32 pos_text, u32 neg_text,
                                  u32 pos_flags, u32 neg_flags, i32 width, i32 height) {
    if (machine_ == nullptr || exec_ == nullptr || graphics_ == nullptr) {
        return false;
    }
    const u32 requester = build_text_request(window, body, pos_text, neg_text,
                                             pos_flags | neg_flags, width, height);
    if (requester == 0) {
        return false;
    }
    Bus b(*machine_);

    const u32 mask = pos_flags | neg_flags;
    u32 mask_at = 0;
    if (mask != 0) {
        mask_at = exec_->alloc_mem(4, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
        if (mask_at != 0) {
            Bus out(*machine_);
            out.w32(mask_at, mask);
        }
    }
    bool result = false;
    i32 answer = -2;
    while (answer == -2 && machine_->cpu.exit == m68k::ExitReason::None) {
        answer = sys_req_handler(requester, mask_at, true);
        if (answer >= 0) {
            result = (pos_text != 0 && neg_text != 0) ? answer != 0 : pos_text != 0;
        } else if (answer == -1 && mask_at != 0) {
            result = (b.r32(mask_at) & pos_flags) != 0;
        }
    }
    free_sys_request(requester);
    if (mask_at != 0) {
        exec_->free_mem(mask_at, 4);
    }
    return result;
}

// --- requesters -------------------------------------------------------------

namespace {

constexpr u32 rq_OlderRequest = 0;
constexpr u32 rq_LeftEdge = 4;
constexpr u32 rq_TopEdge = 6;
constexpr u32 rq_Width = 8;
constexpr u32 rq_Height = 10;
constexpr u32 rq_RelLeft = 12;
constexpr u32 rq_RelTop = 14;
constexpr u32 rq_ReqGadget = 16;
constexpr u32 rq_ReqBorder = 20;
constexpr u32 rq_ReqText = 24;
constexpr u32 rq_Flags = 28;
constexpr u32 rq_BackFill = 30;
constexpr u32 rq_ReqLayer = 32;
constexpr u32 rq_ImageBMap = 68;
constexpr u32 rq_RWindow = 72;
constexpr u32 rq_ReqImage = 76;
constexpr u32 kReqPointRel = 0x0001;
constexpr u32 kReqPredrawn = 0x0002;
constexpr u32 kReqUseImage = 0x0020;
constexpr u32 kReqNoBackFill = 0x0040;
constexpr u32 kReqActive = 0x2000;
constexpr u32 wd_DMRequest = 40;
constexpr u32 wd_FirstRequest = 36;
constexpr u32 wd_ReqCount = 44;

}

// Puts requester, or 0, in the window for a double click of the menu
// button to open. Not while the one there is showing.
bool Intuition::keep_dm_request(u32 window, u32 requester) {
    if (!window_open(window)) {
        return false;
    }
    Bus b(*machine_);
    const u32 now = b.r32(window + wd_DMRequest);
    if (now != 0 && (b.r16(now + rq_Flags) & kReqActive) != 0) {
        return false;
    }
    b.w32(window + wd_DMRequest, requester);
    return b.ok();
}

// The second press of the menu button within the double-click time, in a
// window that has a requester for it: the requester opens.
bool Intuition::open_dm_request(Bus& b) {
    const u32 window = active_window_;
    const u32 requester = window != 0 ? b.r32(window + wd_DMRequest) : 0;
    if (requester == 0 || !b.ok() || clock_ == nullptr ||
        (b.r32(window + ndk::wd_Flags) & ndk::WFLG_RMBTRAP) != 0 ||
        (b.r16(requester + rq_Flags) & kReqActive) != 0) {
        menu_press_window_ = 0;
        return false;
    }
    const u64 now = clock_();
    const bool second = menu_press_window_ == window && now >= menu_press_us_ &&
                        now - menu_press_us_ <= double_click_us();
    menu_press_window_ = second ? 0 : window;
    menu_press_us_ = now;
    return second && begin_request(requester, window, true);
}

// The window of the gadget that holds the left button down: an active
// BOOPSI gadget that is no string gadget, or a pressed boolean. An active
// string gadget does not count.
u32 Intuition::held_gadget_window() const {
    if ((buttons_ & kMouseLeft) == 0) {
        return 0;
    }
    if (custom_.gadget != 0 && !is_strgclass(custom_.gadget)) {
        return custom_.window;
    }
    return pressed_gadget_ == GadgetKind::Bool || pressed_gadget_ == GadgetKind::Requester
               ? pressed_gadget_window_
               : 0;
}

bool Intuition::held_gadget_in(u32 window) const {
    return window != 0 && (window == releasing_window_ || window == held_gadget_window());
}

// Whether the task may sleep for a held gadget to be let go: it is a task
// that may wait, is no input task, holds no lock input needs, and is not
// running a method of the active gadget.
bool Intuition::may_wait_for_held_gadget(u32 task) const {
    return exec_ != nullptr && task != 0 && exec_->this_task() == task && exec_->may_wait() &&
           !on_input_task() && !holds_input_lock() &&
           !(custom_calls_ != 0 && custom_task_ == task);
}

// Whether a BOOPSI gadget is a strgclass or descends from it.
bool Intuition::is_strgclass(u32 gadget) const {
    if (gadget == 0 || strg_class_ == 0 || machine_ == nullptr || !boopsi_.is_object(gadget)) {
        return false;
    }
    Bus b(*machine_);
    u32 cl = boopsi_.class_of(gadget);
    for (u32 step = 0; step < 16 && cl != 0 && b.ok(); ++step) {
        if (cl == strg_class_) {
            return true;
        }
        cl = b.r32(cl + ndk::cl_Super);
    }
    return false;
}

// Wakes every task waiting for a held gadget to be let go.
void Intuition::wake_held_waiters() {
    if (exec_ == nullptr) {
        return;
    }
    // A signal may switch to the woken task, which leaves the list.
    const std::vector<u32> waiters = held_waiters_;
    for (const u32 task : waiters) {
        if (std::find(held_waiters_.begin(), held_waiters_.end(), task) != held_waiters_.end()) {
            exec_->signal_task(task, kAlertSignal);
        }
    }
}

void Intuition::wait_for_held_gadget(u32 window) {
    if (exec_ == nullptr || machine_ == nullptr) {
        return;
    }
    const u32 task = exec_->this_task();
    if (!held_gadget_in(window) || !may_wait_for_held_gadget(task)) {
        return;
    }
    held_waiters_.push_back(task);
    while (held_gadget_in(window) && may_wait_for_held_gadget(task)) {
        (void)exec_->wait_for(kAlertSignal, kHeldWaitUs);
    }
    std::erase(held_waiters_, task);
}

// Request: the requester's box is placed in the window, at its own place,
// with POINTREL centred in the window moved by RelLeft and RelTop, or, for
// a DMRequest with POINTREL, at the pointer moved by them. It is never
// clamped: what lies past the window's interior does not show. What shows
// of the requester is kept, to come back when it ends. It draws its
// backfill, border, texts and image, or its own BitMap when PREDRAWN, then
// its gadgets, joins the window's list of requesters and tells the window
// with REQSET.
bool Intuition::begin_request(u32 requester, u32 window, bool at_pointer) {
    LockSet locks(*exec_);
    if (requester == 0 || !window_open(window) || !take_window(locks, window)) {
        return false;
    }
    WindowRecord* rec = find_window_record(window);
    // One that is active already would be linked to itself.
    const auto in_use = [&]() {
        return std::any_of(blocks_.begin(), blocks_.end(), [&](const Block& other) {
            return other.requester == requester;
        });
    };
    if (rec == nullptr || !window_open(window) || in_use()) {
        return false;
    }
    // The window's gadgets, and those of an older requester, get no more keys.
    if (string_.gadget != 0 && string_.window == window) {
        end_string(false, 0);
        rec = find_window_record(window);
        if (rec == nullptr || !window_open(window)) {
            return false;
        }
    }
    if (custom_.gadget != 0 && custom_.window == window) {
        abort_custom_gadget();
        rec = find_window_record(window);
        if (rec == nullptr || !window_open(window)) {
            return false;
        }
    }
    Bus b(*machine_);
    const WindowView w = load_window(b, window);
    const i32 width = static_cast<i16>(b.r16(requester + rq_Width));
    const i32 height = static_cast<i16>(b.r16(requester + rq_Height));
    const u32 flags = b.r16(requester + rq_Flags);
    const bool pointrel = (flags & kReqPointRel) != 0;
    const i32 border_left = static_cast<i32>(w.border_left);
    const i32 border_top = static_cast<i32>(w.border_top);
    const bool gzz = (w.flags & ndk::WFLG_GIMMEZEROZERO) != 0;
    i32 left = static_cast<i16>(b.r16(requester + rq_LeftEdge));
    i32 top = static_cast<i16>(b.r16(requester + rq_TopEdge));
    if (pointrel && at_pointer) {
        left = static_cast<i16>(b.r16(window + ndk::wd_MouseX)) +
               static_cast<i16>(b.r16(requester + rq_RelLeft));
        top = static_cast<i16>(b.r16(window + ndk::wd_MouseY)) +
              static_cast<i16>(b.r16(requester + rq_RelTop));
    } else if (pointrel) {
        left = std::max(border_left,
                        (w.width - width) / 2 + static_cast<i16>(b.r16(requester + rq_RelLeft)));
        top = std::max(border_top,
                       (w.height - height) / 2 + static_cast<i16>(b.r16(requester + rq_RelTop)));
    } else if (gzz) {
        left += border_left;
        top += border_top;
    }
    if (!b.ok() || !w.ok) {
        return false;
    }
    // A requester without a size shows nothing and has no layer to show to
    // programs, but still blocks.
    Block block{window, requester};
    if (width > 0 && height > 0) {
        block.box = Rect{left, top, left + width - 1, top + height - 1};
        block.clip = requester_clip(block.box, w.width, w.height,
                                    static_cast<i32>(w.border_right),
                                    static_cast<i32>(w.border_bottom));
        block.saved_box = block.clip;
    }
    const bool shown = !empty_rect(block.clip);

    const u32 layer = exec_->alloc_mem(kRequesterLayerBytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (layer == 0) {
        return false;
    }
    const u32 layer_rp =
        exec_->alloc_mem(ndk::RastPort_SIZEOF, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (layer_rp == 0) {
        exec_->free_mem(layer, kRequesterLayerBytes);
        return false;
    }
    block.layer = layer;
    block.layer_rp = layer_rp;
    block.clip_region = layer + kWindowLayerBytes;
    exec_->watch_semaphore(layer + ndk::ly_Lock);
    const auto fail = [&]() {
        free_saved(block);
        free_requester_layer(block);
        return false;
    };
    // A patch on AllocMem may have closed the window.
    rec = find_window_record(window);
    if (rec == nullptr || !window_open(window)) {
        return fail();
    }
    graphics_->init_rastport(layer_rp);
    rec = find_window_record(window);
    if (rec == nullptr || !window_open(window)) {
        return fail();
    }
    b.w32(layer + ndk::ly_rp, layer_rp);
    b.w32(layer + ndk::ly_DamageList, layer + ndk::Layer_SIZEOF);
    b.w16(layer + ndk::ly_Flags, ndk::LAYERSMART);
    b.w32(layer + ndk::ly_LayerInfo, rec->screen + ndk::sc_LayerInfo);
    b.w32(layer + ndk::ly_Window, window);
    b.w32(layer + ndk::ly_SuperBitMap, b.r32(rec->layer + ndk::ly_SuperBitMap));
    for (u32 at = 0; at < ndk::RastPort_SIZEOF; at += 4) {
        b.w32(layer_rp + at, b.r32(rec->rp + at));
    }
    b.w32(layer_rp + ndk::rp_Layer, layer);
    b.w32(layer_rp + ndk::rp_BitMap, b.r32(rec->rp + ndk::rp_BitMap));
    place_requester_layer(b, *rec, block);
    if (!b.ok()) {
        return fail();
    }

    // What shows of the requester, in a BitMap of the window's depth. What
    // was written into the screen's bitmap under the window is taken into
    // its bitmap first, so the saved box holds what shows.
    adopt_screen_writes(rec->screen,
                        Rect{rec->left, rec->top, rec->left + rec->width - 1,
                             rec->top + rec->height - 1});
    const u32 depth = rec->bitmap != 0 ? b.r8(rec->bitmap + ndk::bm_Depth) : 0;
    const Rect& saved = block.saved_box;
    const i32 box_w = saved.x1 >= saved.x0 ? saved.x1 - saved.x0 + 1 : 0;
    const i32 box_h = saved.y1 >= saved.y0 ? saved.y1 - saved.y0 + 1 : 0;
    const u32 bpr = static_cast<u32>((box_w + 15) / 16 * 2);
    const u32 bytes = ndk::BitMap_SIZEOF + bpr * static_cast<u32>(box_h) * depth;
    // A deep window keeps it in a deep bitmap of its format, which
    // saved_bytes 0 marks.
    if (const DeepBitmap* deep = graphics_->deep(rec->bitmap); shown && deep != nullptr) {
        const PixFmt fmt = deep->fmt;
        block.saved = graphics_->alloc_deep_bitmap(static_cast<u32>(box_w),
                                                   static_cast<u32>(box_h), fmt);
        // A patch on AllocBitMap may hand out a bitmap that is not deep,
        // which cannot keep what a deep window shows.
        if (block.saved != 0 && graphics_->deep(block.saved) == nullptr) {
            graphics_->free_deep_bitmap(block.saved);
            block.saved = 0;
        }
        rec = find_window_record(window);
        deep = rec == nullptr ? nullptr : graphics_->deep(rec->bitmap);
        if (block.saved != 0 && deep != nullptr) {
            graphics_->deep(block.saved)->palette = deep->palette;
            graphics_->blt_bitmap(rec->bitmap, saved.x0, saved.y0, block.saved, 0, 0,
                                  box_w, box_h, 0xC0, 0xFF);
        }
    } else if (shown && depth != 0 && depth <= 8) {
        block.saved = exec_->alloc_mem(bytes, ndk::MEMF_CHIP | kDisplayMemory);
        if (block.saved != 0) {
            block.saved_bytes = bytes;
        }
    }
    // A patch on AllocMem may have closed the window.
    rec = find_window_record(window);
    if (rec == nullptr) {
        return fail();
    }
    if (block.saved != 0 && graphics_->deep(block.saved) == nullptr) {
        init_planar_bitmap(b, block.saved, bpr, static_cast<u32>(box_h), depth,
                           block.saved + ndk::BitMap_SIZEOF);
        graphics_->blt_bitmap(rec->bitmap, saved.x0, saved.y0, block.saved, 0, 0, box_w,
                              box_h, 0xC0, 0xFF);
    }

    rec = find_window_record(window);
    if (rec == nullptr || in_use()) {
        return fail();
    }
    place_requester_layer(b, *rec, block);
    b.w32(requester + rq_OlderRequest, b.r32(window + wd_FirstRequest));
    b.w32(window + wd_FirstRequest, requester);
    b.w16(window + wd_ReqCount, b.r16(window + wd_ReqCount) + 1);
    b.w32(requester + rq_RWindow, window);
    b.w32(requester + rq_ReqLayer, empty_rect(block.box) ? 0 : layer);
    b.w16(requester + rq_Flags, flags | kReqActive);
    if (pointrel && !at_pointer) {
        b.w16(requester + rq_LeftEdge, static_cast<u32>(gzz ? left - border_left : left));
        b.w16(requester + rq_TopEdge, static_cast<u32>(gzz ? top - border_top : top));
    }
    if (!b.ok()) {
        return fail();
    }
    blocks_.push_back(block);
    if (const WindowRecord* now = find_window_record(window)) {
        write_window_links(now->screen);
    }
    const auto active = [&]() {
        return std::any_of(blocks_.begin(), blocks_.end(), [&](const Block& other) {
            return other.window == window && other.requester == requester;
        });
    };
    if (shown) {
        draw_requester(b, block);
    }
    if (active()) {
        post_intuimessage(window, kIdcmpReqSet, IECODE_REQSET, window);
    }
    return true;
}

void Intuition::draw_requester(Bus& b, Block block) {
    const WindowRecord* rec = find_window_record(block.window);
    if (rec == nullptr || rec->rp == 0) {
        return;
    }
    const RequestClip clip(b, rec->rp, block.box, block.clip, block.clip_region,
                           [&] { return window_open(block.window); });
    const u32 rp = rec->rp;
    const u32 rq = block.requester;
    const u32 flags = b.r16(rq + rq_Flags);
    const u32 fg = b.r8(rp + ndk::rp_FgPen);
    const u32 bg = b.r8(rp + ndk::rp_BgPen);
    const u32 mode = b.r8(rp + ndk::rp_DrawMode);
    const Rect& box = block.box;
    const u32 image_bmap = b.r32(rq + rq_ImageBMap);
    if ((flags & kReqPredrawn) != 0 && image_bmap != 0) {
        graphics_->blt_bitmap_rastport(image_bmap, 0, 0, rp, box.x0, box.y0,
                                       box.x1 - box.x0 + 1, box.y1 - box.y0 + 1, 0xC0);
    } else {
        if ((flags & kReqNoBackFill) == 0) {
            graphics_->set_pens(rp, b.r8(rq + rq_BackFill), 0, ndk::JAM1);
            graphics_->rect_fill(rp, box.x0, box.y0, box.x1, box.y1);
        }
        IntuitionNatives::border_chain(*this, b, rp, b.r32(rq + rq_ReqBorder), box.x0, box.y0);
        IntuitionNatives::itext_chain(*this, b, rp, b.r32(rq + rq_ReqText), box.x0, box.y0,
                                      raster::TextStyle{});
        const u32 image = b.r32(rq + rq_ReqImage);
        if ((flags & kReqUseImage) != 0 && image != 0) {
            draw_image(rp, image, box.x0, box.y0);
        }
    }
    const u32 first = b.r32(rq + rq_ReqGadget);
    NothrowArray<u32> gadgets;
    u32 gadget = first;
    for (ListLoop loop; gadget != 0 && b.ok() && !loop.met(gadget);
         gadget = b.r32(gadget + ndk::gg_NextGadget)) {
        if (!gadgets.push_back(gadget)) {
            gadgets.clear();
            break;
        }
    }

    if (first != 0 && gadgets.empty()) {
        draw_gadget_list(b, block.window, first, kAllGadgets);
    } else {
        const auto still_active = [&]() {
            return window_open(block.window) &&
                   std::any_of(blocks_.begin(), blocks_.end(), [&](const Block& other) {
                       return other.window == block.window && other.requester == block.requester;
                   });
        };
        for (u32 i = gadgets.size(); i > 0 && still_active(); --i) {
            draw_gadget_list(b, block.window, gadgets[i - 1], 1);
        }
    }
    const WindowRecord* now =
        window_open(block.window) ? find_window_record(block.window) : nullptr;
    if (now != nullptr && now->rp == rp) {
        graphics_->set_pens(rp, fg, bg, mode);
    }
}

// A requester's gadgets count their places from its corner and their
// relative edges from its size; it has no borders of its own.
WindowView Intuition::request_view(Bus& b, const Block& block) {
    WindowView w = load_window(b, block.window);
    w.width = block.box.x1 - block.box.x0 + 1;
    w.height = block.box.y1 - block.box.y0 + 1;
    w.border_left = 0;
    w.border_top = 0;
    w.border_right = 0;
    w.border_bottom = 0;
    w.first_gadget = b.r32(block.requester + rq_ReqGadget);
    w.gadget_x = block.box.x0;
    w.gadget_y = block.box.y0;
    w.requester = block.requester;
    w.clip = block.clip;
    w.ok = w.ok && b.ok();
    return w;
}

bool Intuition::active_request(Bus& b, u32 window, u32 requester, Block& block) const {
    if (window == 0 || requester == 0) {
        return false;
    }
    for (auto it = blocks_.rbegin(); it != blocks_.rend(); ++it) {
        if (it->window != window || it->requester != requester) {
            continue;
        }
        if (b.r32(requester + rq_RWindow) != window ||
            (b.r16(requester + rq_Flags) & kReqActive) == 0 || !b.ok()) {
            return false;
        }
        block = *it;
        return true;
    }
    return false;
}

u32 Intuition::info_requester(Bus& b, u32 window, u32 gadget, u32 named) const {
    const u32 holder = gadget_request(b, window, gadget).requester;
    return holder != 0 ? holder : named;
}

WindowView Intuition::gadget_info_view(Bus& b, u32 info) {
    const u32 window = info != 0 ? b.r32(info + ndk::gi_Window) : 0;
    WindowView w = load_window(b, window);
    if (!w.ok) {
        return w;
    }
    const u32 requester = info != 0 ? b.r32(info + ndk::gi_Requester) : 0;
    if (requester == 0) {
        return w;
    }
    w.left = 0;
    w.top = 0;
    w.width = b.r16(info + ndk::gi_Domain + 4);
    w.height = b.r16(info + ndk::gi_Domain + 6);
    w.border_left = 0;
    w.border_top = 0;
    w.border_right = 0;
    w.border_bottom = 0;
    w.gadget_x = 0;
    w.gadget_y = 0;
    w.requester = requester;
    w.ok = b.ok();
    return w;
}

Intuition::Block Intuition::gadget_request(Bus& b, u32 window, u32 gadget) const {
    for (auto it = blocks_.rbegin(); it != blocks_.rend(); ++it) {
        if (it->window != window) {
            continue;
        }
        u32 at = b.r32(it->requester + rq_ReqGadget);
        for (ListLoop loop; at != 0 && b.ok() && !loop.met(at);
             at = b.r32(at + ndk::gg_NextGadget)) {
            if (at == gadget) {
                return *it;
            }
        }
    }
    return {};
}

WindowView Intuition::gadget_view(Bus& b, u32 window, u32 gadget) {
    const Block block = gadget_request(b, window, gadget);
    return block.window != 0 ? request_view(b, block) : load_window(b, window);
}

WindowView Intuition::press_view(Bus& b, u32 window) {
    const Block block = top_request(window);
    return block.window != 0 ? request_view(b, block) : load_window(b, window);
}

Rect Intuition::requester_gadget_box(Bus& b, Block block, u32 gadget) {
    return resolve_gadget_box(b, request_view(b, block), gadget);
}

// The newest requester of the window, which takes its clicks.
Intuition::Block Intuition::top_request(u32 window) const {
    for (auto it = blocks_.rbegin(); it != blocks_.rend(); ++it) {
        if (it->window == window) {
            return *it;
        }
    }
    return {};
}

// A press in a blocked window: a boolean gadget of its newest requester
// is held, drawn selected and, with GACT_IMMEDIATE, reported.
bool Intuition::hit_requester_gadget(Bus& b, u32 window, i32 x, i32 y) {
    LockSet locks(*exec_);
    if (!take_window(locks, window) || !window_open(window)) {
        return false;
    }
    const Block block = top_request(window);
    const WindowView w = load_window(b, window);
    if (block.window == 0 || !w.ok) {
        return false;
    }
    const i32 wx = x - w.left;
    const i32 wy = y - w.top;
    if (!in_rect(block.clip, wx, wy)) {
        return false;
    }
    u32 gadget = b.r32(block.requester + rq_ReqGadget);
    for (ListLoop loop; gadget != 0 && !loop.met(gadget);) {
        const u32 gflags = b.r16(gadget + ndk::gg_Flags);
        const u32 activation = b.r16(gadget + ndk::gg_Activation);
        const u32 type = b.r16(gadget + ndk::gg_GadgetType);
        const u32 next = b.r32(gadget + ndk::gg_NextGadget);
        if (!b.ok()) {
            return false;
        }
        if ((type & ndk::GTYP_GTYPEMASK) != ndk::GTYP_BOOLGADGET ||
            (gflags & ndk::GFLG_DISABLED) != 0 ||
            !in_rect(requester_gadget_box(b, block, gadget), wx, wy)) {
            gadget = next;
            continue;
        }
        b.w16(gadget + ndk::gg_Flags, pressed_flags(gflags, activation));
        redraw_requester_gadget(b, block, gadget, gflags);
        pressed_gadget_window_ = window;
        pressed_gadget_ = GadgetKind::Requester;
        pressed_bool_gadget_ = gadget;
        if ((activation & ndk::GACT_IMMEDIATE) != 0) {
            post_intuimessage(window, ndk::IDCMP_GADGETDOWN, 0, gadget);
        }
        return true;
    }
    return false;
}

// A requester gadget whose flags were old_flags, as its flags now have it. A
// complemented box is put back by complementing it again over what the
// requester showed there. The RastPort's pens and draw mode stay.
void Intuition::redraw_requester_gadget(Bus& b, Block block, u32 gadget, u32 old_flags) {
    const WindowRecord* rec = find_window_record(block.window);
    if (rec == nullptr) {
        return;
    }
    const RequestClip clip(b, rec->rp, block.box, block.clip, block.clip_region,
                           [&] { return window_open(block.window); });
    const u32 fg = b.r8(rec->rp + ndk::rp_FgPen);
    const u32 bg = b.r8(rec->rp + ndk::rp_BgPen);
    const u32 mode = b.r8(rec->rp + ndk::rp_DrawMode);
    const bool unselected = (old_flags & ndk::GFLG_SELECTED) != 0 &&
                            (b.r16(gadget + ndk::gg_Flags) & ndk::GFLG_SELECTED) == 0;
    if (unselected && (old_flags & ndk::GFLG_GADGHIGHBITS) == ndk::GFLG_GADGHCOMP) {
        complement_box(b, rec->rp, requester_gadget_box(b, block, gadget));
    } else {
        draw_bool_gadget(b, block.window, rec->rp, gadget);
    }
    graphics_->set_pens(rec->rp, fg, bg, mode);
}

// The held requester gadget let go: drawn unselected, or with
// GACT_TOGGLESELECT as the press left it; let go over it, it
// reports GADGETUP with GACT_RELVERIFY and ends the requester with
// GACT_ENDGADGET.
void Intuition::release_requester_gadget(Bus& b, u32 window, i32 x, i32 y) {
    LockSet locks(*exec_);
    if (!take_window(locks, window)) {
        return;
    }
    const u32 gadget = pressed_bool_gadget_;
    pressed_bool_gadget_ = 0;
    const Block block = top_request(window);
    const WindowView w = load_window(b, window);
    if (gadget == 0 || block.window == 0 || !w.ok) {
        return;
    }
    const u32 activation = b.r16(gadget + ndk::gg_Activation);
    const i32 wx = x - w.left;
    const i32 wy = y - w.top;
    const bool inside = window_at(x, y) == window && in_rect(block.clip, wx, wy) &&
                        in_rect(requester_gadget_box(b, block, gadget), wx, wy);
    const u32 requester = block.requester;
    const u32 gflags = b.r16(gadget + ndk::gg_Flags);
    const bool toggles = (activation & ndk::GACT_TOGGLESELECT) != 0;
    const u32 released = released_flags(gflags, activation, inside);
    b.w16(gadget + ndk::gg_Flags, released);
    if (!b.ok()) {
        return;
    }
    if (!toggles || released != gflags) {
        redraw_requester_gadget(b, block, gadget,
                                toggles ? gflags : gflags | ndk::GFLG_SELECTED);
    }
    if (!inside) {
        return;
    }
    if ((activation & ndk::GACT_RELVERIFY) != 0) {
        post_intuimessage(window, ndk::IDCMP_GADGETUP, 0, gadget);
    }
    if ((activation & ndk::GACT_ENDGADGET) != 0) {
        end_request(requester, window);
    }
}

// EndRequest: what the requester covered comes back, it leaves the
// window's list and the window hears REQCLEAR.
void Intuition::end_request(u32 requester, u32 window) {
    LockSet locks(*exec_);
    if (!take_window(locks, window)) {
        ask_later(Change{Change::Kind::EndRequest, window, 0, 0, 0, 0, requester});
        return;
    }
    Bus b(*machine_);
    // A window's own gadget is in no requester, which gadget_request tells as 0.
    if (requester != 0 && string_.gadget != 0 && string_.window == window &&
        gadget_request(b, window, string_.gadget).requester == requester) {
        end_string(false, 0);
    }
    if (requester != 0 && drag_ == Drag::Prop && drag_window_ == window &&
        gadget_request(b, window, drag_gadget_).requester == requester) {
        drop_prop_drag(b);
    }
    if (requester != 0 && custom_.gadget != 0 && custom_.window == window &&
        gadget_request(b, window, custom_.gadget).requester == requester) {
        abort_custom_gadget();
    }
    if (requester != 0 && pressed_bool_gadget_ != 0 && releasing_window_ == window &&
        gadget_request(b, window, pressed_bool_gadget_).requester == requester) {
        // Its release still waits for the window.
        pressed_bool_gadget_ = 0;
    }
    const auto found = std::find_if(blocks_.begin(), blocks_.end(), [&](const Block& block) {
        return block.requester == requester && block.window == window;
    });
    if (found == blocks_.end()) {
        return;
    }
    const Block block = *found;
    blocks_.erase(found);
    if (const WindowRecord* now = find_window_record(window)) {
        write_window_links(now->screen);
    }
    if (pressed_gadget_ == GadgetKind::Requester && pressed_gadget_window_ == window) {
        pressed_gadget_ = GadgetKind::None;
        pressed_gadget_window_ = 0;
        pressed_bool_gadget_ = 0;
        wake_held_waiters();
    }
    const WindowRecord* rec = find_window_record(window);
    if (block.saved != 0) {
        if (rec != nullptr && rec->rp != 0) {
            const Rect& saved = block.saved_box;
            graphics_->blt_bitmap_rastport(block.saved, 0, 0, rec->rp, saved.x0, saved.y0,
                                           saved.x1 - saved.x0 + 1, saved.y1 - saved.y0 + 1,
                                           0xC0);
        }
        free_saved(block);
    }
    // Out of the chain that runs from wd_FirstRequest through OlderRequest.
    u32 link = window + wd_FirstRequest;
    u32 current = b.r32(link);
    for (ListLoop loop; current != 0 && b.ok() && !loop.met(current);) {
        const u32 older = b.r32(current + rq_OlderRequest);
        if (current == requester) {
            b.w32(link, older);
            break;
        }
        link = current + rq_OlderRequest;
        current = older;
    }
    const u32 count = b.r16(window + wd_ReqCount);
    b.w16(window + wd_ReqCount, count != 0 ? count - 1 : 0);
    b.w16(requester + rq_Flags, b.r16(requester + rq_Flags) & ~kReqActive);
    free_requester_layer(block);
    post_intuimessage(window, kIdcmpReqClear, IECODE_REQCLEAR, window);
}

void Intuition::end_gadget_request(Bus& b, u32 window, u32 gadget) {
    const bool ends = (b.r16(gadget + ndk::gg_Activation) & ndk::GACT_ENDGADGET) != 0;
    if (!b.ok() || !ends) {
        return;
    }
    const Block block = gadget_request(b, window, gadget);
    if (block.window != 0) {
        end_request(block.requester, window);
    }
}

void Intuition::free_saved(const Block& block) {
    if (block.saved == 0) {
        return;
    }
    if (block.saved_bytes == 0) {
        graphics_->free_deep_bitmap(block.saved);
    } else {
        exec_->free_mem(block.saved, block.saved_bytes);
    }
}

void Intuition::free_requester_layer(const Block& block) {
    if (block.layer == 0 || exec_ == nullptr || machine_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    // One made active by a patch meanwhile keeps the layer it got then.
    const bool active = std::any_of(blocks_.begin(), blocks_.end(), [&](const Block& other) {
        return other.requester == block.requester;
    });
    if (block.requester != 0 && !active) {
        b.w32(block.requester + rq_ReqLayer, 0);
    }
    forget_layer(block.layer);
    // A refresh under way holds the layer no more.
    for (Refresh& refresh : refreshes_) {
        std::erase(refresh.locks, block.layer + ndk::ly_Lock);
    }
    exec_->unwatch_semaphore(block.layer + ndk::ly_Lock);
    if (block.layer_rp != 0) {
        exec_->free_mem(block.layer_rp, ndk::RastPort_SIZEOF);
    }
    exec_->free_mem(block.layer, kRequesterLayerBytes);
}

// A window that closes takes its requesters with it, unreplied.
void Intuition::drop_requests(u32 window) {
    // Each leaves the list before its bitmap and layer are freed, which a
    // patch may run.
    for (Block block = top_request(window); block.window != 0; block = top_request(window)) {
        std::erase_if(blocks_, [&](const Block& other) {
            return other.window == window && other.requester == block.requester;
        });
        if (const WindowRecord* rec = find_window_record(window)) {
            write_window_links(rec->screen);
        }
        free_saved(block);
        free_requester_layer(block);
    }
    if (pressed_gadget_ == GadgetKind::Requester && pressed_gadget_window_ == window) {
        pressed_gadget_ = GadgetKind::None;
        pressed_gadget_window_ = 0;
        pressed_bool_gadget_ = 0;
    }
}

// SetDMRequest(window A0, requester A1): the requester a double click of
// the menu button opens. ClearDMRequest(window A0) takes it back.
void IntuitionNatives::set_dm_request(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).keep_dm_request(m.cpu.a[0], m.cpu.a[1]) ? 1 : 0);
}

void IntuitionNatives::clear_dm_request(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).keep_dm_request(m.cpu.a[0], 0) ? 1 : 0);
}

}
