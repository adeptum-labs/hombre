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

#include "../types.hpp"

namespace hombre {

class Dos;

// Output callback for shell builtins; text may contain '\n'.
using ShellPrint = void (*)(void* ctx, const char* text);

// Internal AmigaDOS Shell commands (CD, ECHO, PATH, WHY, PROMPT, ASK, FAILAT,
// STACK, SET, GET, UNSET, SETENV, GETENV, UNSETENV, ALIAS, UNALIAS, RUN,
// NEWSHELL, NEWCLI, ENDCLI, ENDSHELL, RESIDENT, AVAIL, AMIGAPART, .KEY, .BRA,
// .KET)
// backed by a Dos instance and a text output callback.
class ShellCommands {
public:
    constexpr ShellCommands() = default;
    ShellCommands(Dos& dos, ShellPrint print, void* ctx)
        : dos_(&dos), print_(print), ctx_(ctx) {}

    void init(Dos& dos, ShellPrint print, void* ctx) {
        dos_ = &dos;
        print_ = print;
        ctx_ = ctx;
        ended_ = false;
    }

    // The process whose CLI the builtins act on. 0 is the boot shell's
    // process.
    void set_process(u32 process) { process_ = process; }

    // Leaves how the last command ended in the local variables RC and
    // Result2, for a script or the next line to look at.
    void keep_result();

    // Sets the NewShell hook: it opens a new shell with NewShell's arguments
    // and returns false when none can be opened.
    void set_new_shell(bool (*open)(void* ctx, const char* args), void* ctx) {
        new_shell_ = open;
        new_shell_ctx_ = ctx;
    }

    // True once EndCLI has ended the shell.
    bool ended() const { return ended_; }

    // Runs word with args if word matches an internal command (case-insensitive).
    // Returns false for non-builtin commands.
    bool run(const char* word, const char* args);

    // Makes the directory name the current one, as CD does; false, with
    // nothing said, when there is no such directory.
    bool enter_dir(const char* name);

private:
    // One internal command and what runs it.
    struct Builtin {
        const char* name;
        void (*run)(ShellCommands& shell, const char* args);
    };
    // The internal command with the name, in any case, or null. Avail, which a
    // resident file replaces, and the dot words are not among them.
    static const Builtin* find_builtin(const char* word);

    void emit(const char* text) const;
    void emit_line(const char* text) const;
    void cmd_cd(const char* args);
    void cmd_echo(const char* args);
    void cmd_path(const char* args);
    void cmd_why();
    void cmd_prompt(const char* args);
    void cmd_ask(const char* args);
    void cmd_failat(const char* args);
    void cmd_stack(const char* args);
    void cmd_run(const char* args);
    void cmd_newshell(const char* args);
    void cmd_resident(const char* args);
    void cmd_avail(const char* args);
    void cmd_endcli();
    void cmd_amigapart(const char* args);
    void cmd_set_var(const char* args, bool global);
    void cmd_get_var(const char* args, bool global);
    void cmd_unset_var(const char* args, bool global);
    void cmd_alias(const char* args);
    void cmd_unalias(const char* args);
    void list_aliases() const;
    // The items of a command whose template is NAME or NAME,STRING/F.
    struct NamedText;
    // Parses args; false, with the reason printed and the return code set,
    // when they do not fit the template.
    bool parse_named_text(const char* tmpl, const char* args, NamedText& out);

    Dos* dos_ = nullptr;
    ShellPrint print_ = nullptr;
    void* ctx_ = nullptr;
    u32 process_ = 0;
    bool (*new_shell_)(void* ctx, const char* args) = nullptr;
    void* new_shell_ctx_ = nullptr;
    bool ended_ = false;
};

// Formats the CLI prompt into out using cli_Prompt (%N, %S, %%; unknown %
// sequences copied as is). Returns the length written, excluding NUL. process
// 0 is the boot shell's process.
u32 format_prompt(const Dos& dos, u32 cli_number, char* out, u32 size, u32 process = 0);

}
