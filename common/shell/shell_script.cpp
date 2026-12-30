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

#include "shell_script.hpp"
#include "shell_words.hpp"

#include "../table_memory.hpp"

#include <new>
#include <utility>

namespace hombre {

using namespace shell_words;

namespace {

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r'; }

// Case-insensitive ordering of two strings: negative, zero or positive. It
// compares lower case, so '_' comes before the letters.
i32 compare_nocase(const char* a, const char* b) {
    while (*a != '\0' && lower(*a) == lower(*b)) {
        ++a;
        ++b;
    }
    return static_cast<i32>(static_cast<u8>(lower(*a))) -
           static_cast<i32>(static_cast<u8>(lower(*b)));
}

bool parse_number(const char* s, i64& out) {
    while (is_space(*s)) {
        ++s;
    }
    bool negative = false;
    if (*s == '-' || *s == '+') {
        negative = *s == '-';
        ++s;
    }
    if (*s < '0' || *s > '9') {
        return false;
    }
    i64 value = 0;
    while (*s >= '0' && *s <= '9') {
        value = value * 10 + (*s - '0');
        ++s;
    }
    while (is_space(*s)) {
        ++s;
    }
    if (*s != '\0') {
        return false;
    }
    out = negative ? -value : value;
    return true;
}

// Splits text into at most max words, a quoted word losing its quotes.
// Returns how many words were found.
u32 split_words(const char* text, char words[][ScriptRunner::kMaxLine], u32 max) {
    u32 count = 0;
    const char* p = text;
    while (count < max) {
        while (is_space(*p)) {
            ++p;
        }
        if (*p == '\0') {
            break;
        }
        u32 n = 0;
        if (*p == '"') {
            ++p;
            while (*p != '\0' && *p != '"') {
                if (n + 1 < ScriptRunner::kMaxLine) {
                    words[count][n++] = *p;
                }
                ++p;
            }
            if (*p == '"') {
                ++p;
            }
        } else {
            while (*p != '\0' && !is_space(*p)) {
                if (n + 1 < ScriptRunner::kMaxLine) {
                    words[count][n++] = *p;
                }
                ++p;
            }
        }
        words[count][n] = '\0';
        ++count;
    }
    return count;
}

class Out {
public:
    Out(char* buf, u32 size) : buf_(buf), size_(size) {}
    bool put(char c) {
        if (len_ + 1 >= size_) {
            ok_ = false;
            return false;
        }
        buf_[len_++] = c;
        buf_[len_] = '\0';
        return true;
    }
    void put(const char* s) {
        while (*s != '\0') {
            put(*s++);
        }
    }
    bool ok() const { return ok_; }

private:
    char* buf_;
    u32 size_;
    u32 len_ = 0;
    bool ok_ = true;
};

// Follows a line's quotes and backquotes to find where its comment begins.
class CommentFinder {
public:
    // True when c is the ';' that begins the comment.
    bool begins(char c) {
        if (c == '"' && !backquoted_) {
            quoted_ = !quoted_;
        } else if (c == '`') {
            backquoted_ = !backquoted_;
        }
        return c == ';' && !quoted_ && !backquoted_;
    }

private:
    bool quoted_ = false;
    bool backquoted_ = false;
};

// The length of text up to its comment or its end, without blanks there.
u32 length_without_comment(const char* text) {
    CommentFinder finder;
    u32 n = 0;
    while (text[n] != '\0' && !finder.begins(text[n])) {
        ++n;
    }
    while (n > 0 && is_space(text[n - 1])) {
        --n;
    }
    return n;
}

// The line from at up to its end, without the newline, with a ';'
// outside quotes and backquotes cutting off a comment, trimmed.
void take_line(const char* text, u32 length, u32& at, char* line) {
    u32 n = 0;
    CommentFinder finder;
    bool comment = false;
    while (at < length && text[at] != '\n') {
        const char c = text[at++];
        if (comment) {
            continue;
        }
        if (finder.begins(c)) {
            comment = true;
            continue;
        }
        if (n + 1 < ScriptRunner::kMaxLine) {
            line[n++] = c;
        }
    }
    if (at < length) {
        ++at;
    }
    while (n > 0 && is_space(line[n - 1])) {
        --n;
    }
    line[n] = '\0';
    u32 lead = 0;
    while (is_space(line[lead])) {
        ++lead;
    }
    if (lead > 0) {
        for (u32 i = 0; i + lead <= n; ++i) {
            line[i] = line[i + lead];
        }
    }
}

// Splits line into its first word, lower case, and the rest.
const char* first_word(const char* line, char* word, u32 size) {
    const char* p = line;
    while (is_space(*p)) {
        ++p;
    }
    u32 n = 0;
    while (*p != '\0' && !is_space(*p)) {
        if (n + 1 < size) {
            word[n++] = lower(*p);
        }
        ++p;
    }
    word[n] = '\0';
    while (is_space(*p)) {
        ++p;
    }
    return p;
}

}

bool expand_alias(const ScriptHost& host, const char* line, char* out, u32 size) {
    if (size == 0) {
        return false;
    }
    out[0] = '\0';
    Out o(out, size);
    const auto put = [&](const char* from, const char* to) {
        while (from < to) {
            o.put(*from++);
        }
    };
    const char* end = line + length_without_comment(line);
    const char* word = line;
    while (word < end && is_space(*word)) {
        ++word;
    }
    const char* args = word;
    char name[ScriptRunner::kMaxLine];
    u32 n = 0;
    while (args < end && !is_space(*args) && n + 1 < sizeof name) {
        name[n++] = *args++;
    }
    name[n] = '\0';
    char value[ScriptRunner::kMaxLine];
    if (host.get_alias == nullptr || n == 0 || name[0] == '"' ||
        !host.get_alias(host.ctx, name, value, sizeof value)) {
        put(line, end);
        return o.ok();
    }
    while (args < end && is_space(*args)) {
        ++args;
    }
    // A [] at the very start does not count.
    const char* mark = value;
    while (*mark != '\0' && (mark == value || mark[0] != '[' || mark[1] != ']')) {
        ++mark;
    }
    put(value, mark);
    if (*mark != '\0') {
        put(args, end);
        o.put(mark + 2);
    } else if (args < end) {
        o.put(' ');
        put(args, end);
    }
    // The alias's text may bring a comment of its own.
    out[length_without_comment(out)] = '\0';
    return o.ok();
}

bool expand_line(const ScriptHost& host, const char* line, char* out, u32 size) {
    if (size == 0) {
        return false;
    }
    out[0] = '\0';
    Out o(out, size);
    const char* p = line;
    while (*p != '\0') {
        if (*p == '`') {
            const char* end = p + 1;
            while (*end != '\0' && *end != '`') {
                ++end;
            }
            if (*end != '`' || host.capture == nullptr) {
                o.put(*p++);
                continue;
            }
            char command[ScriptRunner::kMaxLine];
            u32 n = 0;
            for (const char* q = p + 1; q < end && n + 1 < sizeof command; ++q) {
                command[n++] = *q;
            }
            command[n] = '\0';
            char output[ScriptRunner::kMaxLine];
            output[0] = '\0';
            if (host.capture(host.ctx, command, output, sizeof output)) {
                u32 len = 0;
                while (output[len] != '\0') {
                    if (output[len] == '\n' || output[len] == '\r') {
                        output[len] = ' ';
                    }
                    ++len;
                }
                while (len > 0 && output[len - 1] == ' ') {
                    output[--len] = '\0';
                }
                o.put(output);
            }
            p = end + 1;
            continue;
        }
        if (*p == '$' && p[1] == '$') {
            p += 2;
            continue;
        }
        if (*p == '$' && host.get_var != nullptr) {
            const char* start = p + 1;
            const bool braced = *start == '{';
            if (braced) {
                ++start;
            }
            const char* end = start;
            while ((*end >= 'a' && *end <= 'z') || (*end >= 'A' && *end <= 'Z') ||
                   (*end >= '0' && *end <= '9') || *end == '_' || *end == '.') {
                ++end;
            }
            if (end == start || (braced && *end != '}')) {
                o.put(*p++);
                continue;
            }
            char name[ScriptRunner::kMaxLine];
            u32 n = 0;
            for (const char* q = start; q < end && n + 1 < sizeof name; ++q) {
                name[n++] = *q;
            }
            name[n] = '\0';
            char value[ScriptRunner::kMaxLine];
            const char* after = braced ? end + 1 : end;
            if (host.get_var(host.ctx, name, value, sizeof value)) {
                o.put(value);
            } else {
                for (const char* q = p; q < after; ++q) {
                    o.put(*q);
                }
            }
            p = after;
            continue;
        }
        o.put(*p++);
    }
    return o.ok();
}

bool ScriptRunner::condition(const char* args) const {
    char words[6][kMaxLine];
    u32 count = split_words(args, words, 6);
    u32 i = 0;
    bool negate = false;
    if (i < count && same_word(words[i], "not")) {
        negate = true;
        ++i;
    }
    bool result = false;
    if (i < count && same_word(words[i], "exists")) {
        result = i + 1 < count && host_.exists != nullptr && host_.exists(host_.ctx, words[i + 1]);
    } else if (i < count && same_word(words[i], "warn")) {
        result = rc_ >= 5;
    } else if (i < count && same_word(words[i], "error")) {
        result = rc_ >= 10;
    } else if (i < count && same_word(words[i], "fail")) {
        result = rc_ >= 20;
    } else if (i + 2 < count) {
        const char* a = words[i];
        const char* op = words[i + 1];
        const char* b = words[i + 2];
        const bool val = i + 3 < count && same_word(words[i + 3], "val");
        i32 order = 0;
        i64 x = 0;
        i64 y = 0;
        if (val && parse_number(a, x) && parse_number(b, y)) {
            order = x < y ? -1 : x > y ? 1 : 0;
        } else if (val) {
            // A value that is no number counts as 0, as AmigaDOS does.
            if (!parse_number(a, x)) {
                x = 0;
            }
            if (!parse_number(b, y)) {
                y = 0;
            }
            order = x < y ? -1 : x > y ? 1 : 0;
        } else {
            order = compare_nocase(a, b);
        }
        if (same_word(op, "eq")) {
            result = order == 0;
        } else if (same_word(op, "gt")) {
            result = order > 0;
        } else if (same_word(op, "ge")) {
            result = order >= 0;
        }
    }
    return negate ? !result : result;
}

bool ScriptRunner::skip_to(const char* text, u32 length, u32& at, const char* label, bool back) {
    u32 pos = back ? 0 : at;
    char line[kMaxLine];
    char word[16];
    while (pos < length) {
        take_line(text, length, pos, line);
        const char* rest = first_word(line, word, sizeof word);
        if (same_word(word, "lab") && same_word(rest, label)) {
            at = pos;
            return true;
        }
    }
    return false;
}

bool ScriptRunner::ended_inside() {
    if (host_.ended != nullptr && host_.ended(host_.ctx)) {
        stop_ = Stop::Ended;
        return true;
    }
    if (host_.quit_inside != nullptr && host_.quit_inside(host_.ctx, rc_)) {
        stop_ = Stop::Quit;
        return true;
    }
    return false;
}

struct ScriptRunner::Frame {
    Frame* parent = nullptr;    // the script that waits for this one
    NothrowArray<char> script;  // holds the text of a script a line asked for
    const char* text = nullptr;
    u32 length = 0;
    u32 at = 0;  // where the next line begins
    // The IFs around that line.
    bool active[kMaxDepth]{};
    bool taken[kMaxDepth]{};
    u32 depth = 0;
    u32 inactive = 0;       // IFs opened inside a branch that does not run
    char line[kMaxLine]{};  // the line that asked for the script
};

ScriptRunner::Frame* ScriptRunner::make_frame(NothrowArray<char>& script, const char* line) {
    void* memory = TableMemory::take(sizeof(Frame));
    if (memory == nullptr) {
        return nullptr;
    }
    Frame* frame = ::new (memory) Frame{};
    frame->script = std::move(script);
    frame->text = frame->script.begin();
    frame->length = frame->script.size();
    for (u32 n = 0; line[n] != '\0' && n + 1 < kMaxLine; ++n) {
        frame->line[n] = line[n];
    }
    return frame;
}

void ScriptRunner::free_frame(Frame* frame) {
    frame->~Frame();
    TableMemory::give(frame);
}

bool ScriptRunner::nothing_left(const Frame& frame) const {
    u32 at = frame.at;
    char written[kMaxLine];
    char line[kMaxLine];
    char word[16];
    while (at < frame.length) {
        take_line(frame.text, frame.length, at, written);
        if (written[0] == '\0') {
            continue;
        }
        if (!expand_alias(host_, written, line, sizeof line)) {
            return false;
        }
        first_word(line, word, sizeof word);
        if (!same_word(word, "endif") && !same_word(word, "lab")) {
            return false;
        }
    }
    return true;
}

bool ScriptRunner::line_stops() {
    if (ended_inside()) {
        return true;
    }
    const u32 level = host_.fail_level != nullptr ? host_.fail_level(host_.ctx) : 10;
    if (rc_ < level) {
        return false;
    }
    stop_ = Stop::Failed;
    return true;
}

u32 ScriptRunner::run(const char* text, u32 length) {
    stop_ = Stop::None;
    rc_ = 0;
    Frame first;
    first.text = text;
    first.length = length;
    Frame* top = &first;
    for (;;) {
        if (Frame* child = run_lines(*top); child != nullptr) {
            const bool waits = !nothing_left(*top);
            child->parent = waits ? top : top->parent;
            if (!waits && top != &first) {
                free_frame(top);
            }
            top = child;
            rc_ = 0;
            continue;
        }
        // The script is over, and with it each waiting one: all of them after
        // QUIT or Ctrl+D, else those that its return code or the end of the
        // shell stops.
        const bool all = stop_ == Stop::Quit || stop_ == Stop::Break;
        for (bool stops = true; stops;) {
            if (top == nullptr || top == &first) {
                return rc_;
            }
            Frame* over = top;
            top = over->parent;
            host_.returned(host_.ctx, over->line, rc_);
            free_frame(over);
            if (!all) {
                stop_ = Stop::None;
                stops = line_stops() || top == nullptr;
            }
        }
    }
}

ScriptRunner::Frame* ScriptRunner::run_lines(Frame& f) {
    char written[kMaxLine];
    char line[kMaxLine];
    char word[16];
    while (f.at < f.length) {
        take_line(f.text, f.length, f.at, written);
        if (written[0] == '\0') {
            continue;
        }
        if (host_.break_requested != nullptr && host_.break_requested(host_.ctx)) {
            if (host_.message != nullptr) {
                host_.message(host_.ctx, "***Break\n");
            }
            stop_ = Stop::Break;
            return nullptr;
        }
        if (!expand_alias(host_, written, line, sizeof line)) {
            if (host_.message != nullptr) {
                host_.message(host_.ctx, "Line too long\n");
            }
            rc_ = 10;
            stop_ = Stop::Failed;
            return nullptr;
        }
        const char* rest = first_word(line, word, sizeof word);
        const bool running = f.inactive == 0 && (f.depth == 0 || f.active[f.depth - 1]);
        if (same_word(word, "if")) {
            if (!running || f.depth == kMaxDepth) {
                ++f.inactive;
                continue;
            }
            char expanded[kMaxLine];
            if (!expand_line(host_, rest, expanded, sizeof expanded)) {
                expanded[0] = '\0';
            }
            if (ended_inside()) {
                return nullptr;
            }
            const bool c = condition(expanded);
            f.active[f.depth] = c;
            f.taken[f.depth] = c;
            ++f.depth;
            continue;
        }
        if (same_word(word, "else")) {
            if (f.inactive == 0 && f.depth > 0) {
                f.active[f.depth - 1] = !f.taken[f.depth - 1];
                f.taken[f.depth - 1] = true;
            }
            continue;
        }
        if (same_word(word, "endif")) {
            if (f.inactive > 0) {
                --f.inactive;
            } else if (f.depth > 0) {
                --f.depth;
            }
            continue;
        }
        if (!running || same_word(word, "lab")) {
            continue;
        }
        if (same_word(word, "skip")) {
            char words[2][kMaxLine];
            const u32 count = split_words(rest, words, 2);
            const bool back = count > 1 && same_word(words[1], "back");
            if (count == 0 || !skip_to(f.text, f.length, f.at, words[0], back)) {
                if (host_.message != nullptr) {
                    host_.message(host_.ctx, "SKIP: label not found\n");
                }
                rc_ = 10;
                stop_ = Stop::Failed;
                return nullptr;
            }
            f.depth = 0;
            f.inactive = 0;
            continue;
        }
        if (same_word(word, "quit")) {
            i64 value = 0;
            rc_ = parse_number(rest, value) && value >= 0 ? static_cast<u32>(value) : 0;
            stop_ = Stop::Quit;
            return nullptr;
        }
        char expanded[kMaxLine];
        const bool fits = expand_line(host_, line, expanded, sizeof expanded);
        // A command in backquotes may have ended the shell.
        if (ended_inside()) {
            return nullptr;
        }
        if (!fits) {
            if (host_.message != nullptr) {
                host_.message(host_.ctx, "Line too long\n");
            }
            rc_ = 10;
        } else {
            rc_ = host_.run_line(host_.ctx, expanded);
            NothrowArray<char> script;
            if (host_.next_script != nullptr && host_.next_script(host_.ctx, script)) {
                if (Frame* child = make_frame(script, expanded); child != nullptr) {
                    return child;
                }
                rc_ = host_.no_memory(host_.ctx);
                host_.returned(host_.ctx, expanded, rc_);
            }
        }
        if (line_stops()) {
            return nullptr;
        }
    }
    return nullptr;
}

}
