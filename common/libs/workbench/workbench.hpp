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

#include "../../m68k/cpu.hpp"
#include "../../slot_list.hpp"
#include "../../types.hpp"
#include "../dos/dos.hpp"
#include "../exec/exec.hpp"
#include "../gadtools/gadtools.hpp"
#include "../graphics/graphics.hpp"
#include "../icon/icon.hpp"
#include "../intuition/intuition.hpp"
#include "../native.hpp"
#include "../version.hpp"
#include "workbench_list.hpp"
#include "workbench_lvo.hpp"

#include <vector>

// workbench.library written in C++ for code run by the 68000 translator.
//
// StartWorkbench starts the Workbench as a native task with a dos Process
// of its own: a root window on the default screen with the icons of the
// disks in the floppy drives and hard disk partitions and of the Ram Disk,
// and a drawer window for every icon opened. The root window is a backdrop
// until the Workbench menu's Backdrop item turns it into an ordinary window.
// A drawer shows the "<name>.info" files of its directory, or with Show >
// All Files an icon for everything beside them; opening an icon starts its
// program with a WBStartup message. A click selects an icon, Shift-click
// adds one or takes it away, and a click on empty space clears them.
// Dragging the button from empty space draws a box that selects the icons
// it touches. The selected icons dragged within their window take their
// new places; dropped on another drawer, or a drawer's or disk's icon,
// their files move there on the same volume and are copied to another. A
// window with borders scrolls over its icons with the sliders and arrows
// in its right and bottom borders. Snapshot keeps an icon's place, or a
// drawer window's box, scroll, Show setting and toolbar, in the .info. The
// other vectors register application windows, icons and menu items, or
// rescan a drawer. WBConfig, IPrefs' private call, hands over the icon and
// system fonts and makes the Workbench read the backdrop pattern prefs
// again.

namespace hombre {

class Workbench {
public:
    static constexpr u32 kMaxWindows = 64;  // the root window and 63 drawers
    static constexpr u32 kMaxIcons = 8192;
    static constexpr u32 kMaxApps = 1024;
    static constexpr u32 kMaxDirEntries = 64;
    // The most objects a drawer to copy or delete may hold.
    static constexpr u32 kMaxTreeEntries = 8192;
    // The most window messages a pass over the ports handles, and the most
    // replies of ended programs.
    static constexpr u32 kMaxMessagesPerPump = 64;
    static constexpr u32 kMaxRepliesPerPump = 256;
    static constexpr u32 kNoIcon = 0xFFFFFFFF;
    static constexpr u32 kNoWindow = 0xFFFFFFFF;
    // The longest name a file can have on an Amiga disk.
    static constexpr u32 kMaxName = 30;
    // The most bytes Execute Command takes, the ending NUL included.
    static constexpr u32 kMaxCommand = 256;
    // The id of the root window; the id of every drawer is above it.
    static constexpr u32 kRootWindow = 0;
    static constexpr u32 kAppBytes = 16;
    // Two clicks on the same icon within this many microseconds open it:
    // a second, so an unhurried double click still counts.
    static constexpr u64 kDoubleClickUs = 1000000;
    // The title bar of the desktop is looked at again this often.
    static constexpr u64 kRefreshUs = 3000000;
    static constexpr u64 kVolumeCheckUs = 1000000;

    // workbench/workbench.h object types.
    static constexpr u8 kDisk = 1;
    static constexpr u8 kDrawer = 2;
    static constexpr u8 kTool = 3;
    static constexpr u8 kProject = 4;
    static constexpr u8 kGarbage = 5;
    static constexpr u8 kAppIcon = 8;

    // One icon of a window: the DiskObject it was built from, the label
    // under it and the place it took. Its id names it for as long as it
    // lives: ids count up from 1 and are not given out again, so the id of
    // an icon that is gone names no icon.
    struct IconEntry {
        u32 id = 0;
        bool placed = false;  // left and top are the icon's own position
        bool owned = false;   // the DiskObject is this library's to free
        // A file or drawer shown by All Files because it has no .info.
        bool plain = false;
        u8 type = 0;
        u32 owner = 0;  // the id of the window the icon belongs to
        u32 object = 0;
        i32 left = 0;
        i32 top = 0;
        i32 width = 0;   // the gadget's box
        i32 height = 0;
        u32 stack_size = 0;
        u32 tool_window = 0;  // the guest string of the DiskObject
        char name[32]{};      // the label under the icon
        char file[32]{};      // the file the icon stands for
        // A disk icon of a floppy or a hard disk partition: the drive it is
        // in; kNoVolume otherwise.
        VolumeId drive = kNoVolume;
        // The disk in the drive has no volume, so the icon opens nothing.
        bool not_dos = false;
        // The mount the icon was made for (Dos::disk_serial): a volume that
        // is mounted anew under the same id and name gets a new icon.
        u32 serial = 0;
        // What a list view shows of the file the icon stands for.
        workbench_list::RowFacts facts;
    };

    // What a click did to the icons of its window.
    enum class ClickAction : u8 { None = 0, Select = 1, Clear = 2, Open = 3 };

    // The state of the mouse between clicks: the icons the window shows
    // selected, in the order they were picked. A plain click selects one
    // icon and a second click on the same icon within kDoubleClickUs opens
    // it; a click on empty space clears the selection. Shift adds an icon,
    // or on a selected one takes it away when the button comes up, and is
    // never half of a double click. A plain press on one icon of a larger
    // selection keeps it for a drag and collapses it when the button comes
    // up.
    class Clicks {
    public:
        ClickAction click(u32 icon, bool shift, u64 now_us);
        const std::vector<u32>& selected() const { return selected_; }
        bool is_selected(u32 icon) const;
        void clear();
        // A drag ended: what a release would apply and the double click
        // memory go.
        void forget();
        void select(u32 icon);
        void add(u32 icon);
        void remove(u32 icon);
        // Applies what the press put off; true when the selection changed.
        bool release();

    private:
        std::vector<u32> selected_;
        u32 pending_ = kNoIcon;  // the icon a release collapses to or drops
        bool pending_remove_ = false;
        u32 last_icon_ = kNoIcon;
        u64 last_us_ = 0;
    };

    // The first and the last view along one axis that a slider reaches.
    struct Travel {
        i32 first = 0;
        i32 last = 0;
    };

    // An open window of the desktop: the root window (kRootWindow), a
    // backdrop or an ordinary window, or a drawer. clip is a Region of its
    // inner area that the Workbench's drawing stays inside, so icons past the
    // edges of a sized window are cut off rather than moved; the window's
    // scroll gadgets bring them into view.
    struct DrawerWindow {
        // kRootWindow, or a drawer's place in the order the desktop opened
        // the windows, so a reset reopens it in its turn.
        u32 id = 0;
        u32 window = 0;
        u32 rp = 0;
        u32 clip = 0;
        i32 inner_left = 0;
        i32 inner_top = 0;
        i32 inner_width = 0;
        i32 inner_height = 0;
        // The inner width and height the bitmap still holds painted; a
        // resize lowers them never raises them, a full paint sets them.
        i32 painted_width = 0;
        i32 painted_height = 0;
        char name[32]{};
        char path[Dos::kMaxPath]{};
        // The drawer point shown at the inner area's top-left corner.
        i32 scroll_x = 0;
        i32 scroll_y = 0;
        // What the sliders were last set to move over.
        Travel travel_x;
        Travel travel_y;
        // All Files: an icon for every file and drawer without an .info.
        bool show_all = false;
        // How the window shows its files: as icons or as a list.
        u8 view = workbench_list::kViewIcon;
        // The block of its scroll gadgets, the window's gadget list; 0 for
        // a backdrop, which has none.
        u32 gadgets = 0;
        // The block of its toolbar's gadgets; 0 while the window shows no
        // toolbar.
        u32 toolbar = 0;
        // The widths of its list's columns.
        workbench_list::Columns columns;
        // The height of one row of its list.
        i32 row_height = 0;
        // The fuel gauge of a volume window: its gadget and the image it
        // shows, the memory of which may hold more rows than the image
        // has, and the used blocks and the share of the volume that image
        // was drawn for.
        u32 gauge = 0;
        u32 gauge_image = 0;
        u32 gauge_bytes = 0;
        i32 gauge_height = 0;
        u32 gauge_depth = 0;
        u32 gauge_used = 0;
        u32 gauge_total = 0;
        u32 gauge_percent = 0;
        Clicks clicks;
    };

    // The scroll gadgets of a window, by their GadgetID: the two sliders
    // in the right and bottom borders and the arrows beside them.
    static constexpr u16 kScrollVert = 1;
    static constexpr u16 kScrollHoriz = 2;
    static constexpr u16 kScrollUp = 3;
    static constexpr u16 kScrollDown = 4;
    static constexpr u16 kScrollLeft = 5;
    static constexpr u16 kScrollRight = 6;
    static constexpr u32 kScrollGadgets = 6;
    // How far one click on an arrow moves the view.
    static constexpr i32 kScrollStep = 8;
    // How far a notch of the mouse wheel scrolls a drawer.
    static constexpr i32 kWheelStep = 3 * kScrollStep;

    // The box the icons of a window take, in drawer coordinates: the
    // origin, every icon with its label, and a margin past the right and
    // bottom ones. max is one past the last point.
    struct Extent {
        i32 min_x = 0;
        i32 min_y = 0;
        i32 max_x = 0;
        i32 max_y = 0;
    };

    // A lock that a message carries, and which one it is: a tool that takes
    // a disk out of use, as Format does, ends its lock, and another may have
    // its place since.
    struct HeldLock {
        u32 lock = 0;
        u32 serial = 0;
    };

    // A program started with a WBStartup message, until the message comes
    // back.
    struct RunningTool {
        u32 message = 0;
        u32 message_bytes = 0;
        u32 process = 0;
        u32 seglist = 0;
        std::vector<HeldLock> locks;  // its arguments' locks
        char name[32]{};
    };

    // The icons held by the left button: armed by the press on the anchor,
    // active once the pointer moved further than kDragThreshold. grab is
    // the pointer's offset from the anchor's corner and start the press on
    // the screen. icons is the window's selection when the drag became
    // active, the anchor always among them.
    struct IconDrag {
        bool armed = false;
        bool active = false;
        u32 window = 0;
        u32 icon = kNoIcon;
        i32 grab_x = 0;
        i32 grab_y = 0;
        i32 start_x = 0;
        i32 start_y = 0;
        std::vector<u32> icons;
    };

    // A selection box dragged out from empty space: armed by the press and
    // active once the pointer moved further than kDragThreshold. start is
    // the press in drawer and screen coordinates, base the selection the
    // press left and touched the icons the box added, in the order they
    // entered.
    struct BoxDrag {
        bool armed = false;
        bool active = false;
        u32 window = kNoWindow;
        i32 start_x = 0;
        i32 start_y = 0;
        i32 start_screen_x = 0;
        i32 start_screen_y = 0;
        std::vector<u32> base;
        std::vector<u32> touched;
    };
    static constexpr i32 kDragThreshold = 2;

    enum class AppKind : u8 { Window = 1, Icon = 2, MenuItem = 3 };

    // One AddAppWindowA, AddAppIconA or AddAppMenuItemA registration.
    struct App {
        AppKind kind = AppKind::Window;
        u32 handle = 0;
        u32 id = 0;
        u32 user = 0;
        u32 port = 0;        // where its AppMessages go; 0 sends none
        u32 icon = kNoIcon;  // the backdrop icon an AppIcon drew
        u32 window = 0;      // an AppWindow's Window
        std::vector<char> text;  // an AppMenuItem's label, its NUL included
    };

    // An AppMessage until its reply comes back.
    struct SentAppMessage {
        u32 message = 0;
        u32 bytes = 0;
        u32 task = 0;     // the task its port signals, 0 for none
        u32 program = 0;  // the program that task ran, 0 for none
        std::vector<HeldLock> locks;
    };

    // What an icon is in an AppMessage: the drawer to lock, empty for
    // none, and the name in it.
    struct AppArg {
        char drawer[Dos::kMaxPath]{};
        char name[sizeof IconEntry::file]{};
    };

    // One argument of a WBStartup message: the drawer to lock and the file
    // name in it.
    struct StartupArg {
        const char* drawer;  // null for a device, which no lock tells
        const char* name;
    };

    // Makes workbench.library and adds it to exec's library list. exec, dos
    // and icon must be initialised; graphics, intuition and gadtools must
    // be before a desktop is opened. False if exec runs out of memory or
    // native ids.
    // helper: makes the library itself, no library function
    bool init(m68k::Machine& m, Exec& exec, Dos& dos, Graphics& graphics, Intuition& intuition,
              GadTools& gadtools, Icon& icon);

    // helper: gives the base
    u32 base() const { return base_; }
    // helper: reads the Workbench's state
    u32 process() const { return process_; }
    // helper: reads the Workbench's state
    u32 reply_port() const { return reply_port_; }
    // The one port the IDCMP messages of every window of the desktop come to.
    // helper: reads the Workbench's state
    u32 window_port() const { return window_port_; }
    // helper: reads the Workbench's state
    bool running() const { return running_; }
    // helper: reads the Workbench's state
    bool desktop_open() const { return desktop_open_; }
    // helper: reads the Workbench's state
    bool backdrop() const { return backdrop_; }
    // helper: reads the Workbench's state
    u32 menu() const { return menu_; }
    // helper: reads the Workbench's state
    bool has_window(u32 id) const { return find_window(id) != nullptr; }
    // The window or icon with that id, which must exist.
    // helper: reads the Workbench's state
    const DrawerWindow& window(u32 id) const { return *find_window(id); }
    // helper: reads the Workbench's state
    const IconEntry& icon(u32 id) const { return *find_icon(id); }
    // The open windows, the icons, the running programs and the
    // registrations, each in the order it was added.
    // helper: reads the Workbench's state
    const SlotList<DrawerWindow>& windows() const { return windows_; }
    // helper: reads the Workbench's state
    const SlotList<IconEntry>& icons() const { return icons_; }
    // helper: reads the Workbench's state
    const SlotList<RunningTool>& tools() const { return tools_; }
    // helper: reads the Workbench's state
    const SlotList<App>& apps() const { return apps_; }
    // helper: reads the Workbench's state
    const SlotList<SentAppMessage>& app_messages() const { return app_messages_; }
    // helper: reads the Workbench's state
    const IconDrag& drag() const { return drag_; }
    // helper: reads the Workbench's state
    const BoxDrag& box() const { return box_; }
    // The TextFont of the icon text font and of the system font IPrefs
    // passed over; 0 is the built-in font.
    // helper: reads a font
    u32 icon_font() const;
    // helper: reads a font
    u32 system_font() const;

    // Answers confirm and ask_text in place of the user: text holds the
    // initial line of ask_text and takes the entered one, and is null for
    // confirm. False cancels.
    using Answer = bool (*)(void* ctx, const char* title, const char* body, char* text,
                            u32 size);
    // helper: sets Hombre up
    void set_answer(Answer answer, void* ctx) {
        answer_ = answer;
        answer_ctx_ = ctx;
    }

    // Starts a command line in a process of its own, as Execute Command
    // does; false when it cannot be started.
    using RunCommand = bool (*)(void* ctx, const char* command);
    // helper: sets Hombre up
    void set_run_command(RunCommand run, void* ctx) {
        run_command_ = run;
        run_command_ctx_ = ctx;
    }

    // Workbench > Execute Command: runs the command line. False, shown, when
    // it cannot be started, and for an empty line.
    // helper: runs the Workbench's own program
    bool execute_command(const char* command);

    // A requester with Ok and Cancel buttons; true for Ok.
    // helper: the Workbench's own requester
    bool confirm(const char* title, const char* text);

    // Asks for a line of text, starting from initial; true for Ok or
    // Return, with the line in out.
    // helper: the Workbench's own requester
    bool ask_text(const char* title, const char* prompt, const char* initial, char* out,
                  u32 size);

    // A modal window of GadTools gadgets, apart from the loop that waits at
    // it so that its input can be fed one step at a time.
    struct Dialog {
        u32 window = 0;
        u32 gadgets = 0;  // the first of its gadget list
        u32 block = 0;    // the strings and structs the gadgets keep
        u32 block_bytes = 0;
    };
    static constexpr u32 kMaxToolTypes = 64;
    static constexpr u8 kNewToolType = 0xFF;
    static constexpr u32 kMaxToolTypeLength = 127;
    static constexpr u32 kMaxDefaultToolLength = 255;
    static constexpr u32 kNoToolType = 0xFFFFFFFF;
    static constexpr u16 kDialogAccept = 2;
    static constexpr u16 kDialogCancel = 3;
    enum class Reply : u8 { Waiting, Accepted, Cancelled };
    // helper: closes the Workbench's own window
    void close_dialog(Dialog& dialog);

    // The window of ask_text.
    struct TextRequest : Dialog {
        u32 string = 0;
    };
    static constexpr u16 kRequestString = 1;
    static constexpr u16 kRequestOk = kDialogAccept;
    static constexpr u16 kRequestCancel = kDialogCancel;
    // helper: the Workbench's own window
    bool open_text_request(const char* title, const char* prompt, const char* initial, u32 size,
                           TextRequest& request);
    // Handles the input waiting at the request's window.
    // helper: feeds input
    Reply text_request_input(const TextRequest& request, char* out, u32 size);

    // The window of Icons > Information, laid out as the 3.1 one. Its title
    // is the drawer the object is in. The name and type stand above the
    // framed image, with the blocks, bytes and stack to its left and a
    // check box for each protection bit down the right edge, their labels
    // left of them. Under those come the date, the comment, a project's or
    // disk's default tool, and the tool types with New, Del and the string
    // that edits the selected one, then Save and Cancel. A drawer has no
    // sizes, stack, Script or Executable box; a disk shows its blocks, how
    // many are used and free, the size of one, the date it was made and
    // whether it can be written, and has no check boxes or comment.
    // path finds the object again when it is saved, name names it in an
    // error; protection, comment_text and the original_ fields are what
    // the window opened with. has_object is false for an icon that stands
    // for nothing but its .info, whose check boxes and comment are ghosted.
    struct InfoRequest : Dialog {
        u32 comment_gadget = 0;
        u32 stack_gadget = 0;
        u32 default_tool_gadget = 0;
        u32 tool_types_gadget = 0;  // the list view of the rows
        u32 tool_gadget = 0;        // the string editing the selected row
        u32 delete_gadget = 0;      // Del, ghosted with the string
        u32 list = 0;               // the exec List of the rows, in extra
        u32 rows = 0;               // the row strings, in extra
        u32 default_text = 0;       // the default tool string, in extra
        u32 original_default = 0;   // the default tool as it opened, in extra
        u32 tags = 0;               // the tag list of gadget changes, in extra
        u32 empty_text = 0;
        u32 window_id = 0;
        u32 icon_id = 0;
        u32 row_count = 0;
        u32 original_row_count = 0;
        u32 original_stack = 0;
        u32 selected = kNoToolType;
        u32 visible_rows = 0;       // the rows the list view shows at once
        // The frame around the image, in the window.
        i32 frame_left = 0;
        i32 frame_top = 0;
        i32 frame_width = 0;
        i32 frame_height = 0;
        char path[Dos::kMaxPath]{};
        char name[32]{};
        char comment_text[Dos::kMaxComment + 1]{};
        u32 protection = 0;
        VolumeId drive = kNoVolume;
        bool has_object = false;
        bool is_disk = false;
        bool show_stack = false;
        bool show_default_tool = false;
        bool show_tool_types = false;
        // Whether a row is selected for Del and the string to work on.
        bool editing = false;
        // The tool type of the .info each row is, kNewToolType for a row
        // that was added or changed.
        u8 origin[kMaxToolTypes]{};
    };
    // The most rows of tool types the window shows at once; a short screen
    // gets fewer.
    static constexpr u32 kInfoToolTypeRows = 7;
    static constexpr u16 kInfoComment = 1;
    static constexpr u16 kInfoSave = kDialogAccept;
    static constexpr u16 kInfoCancel = kDialogCancel;
    static constexpr u16 kInfoScript = 4;
    static constexpr u16 kInfoArchived = 5;
    static constexpr u16 kInfoReadable = 6;
    static constexpr u16 kInfoWritable = 7;
    static constexpr u16 kInfoExecutable = 8;
    static constexpr u16 kInfoDeletable = 9;
    static constexpr u16 kInfoName = 10;
    static constexpr u16 kInfoBlocks = 11;
    static constexpr u16 kInfoBytes = 12;
    static constexpr u16 kInfoDate = 13;
    static constexpr u16 kInfoStack = 14;
    static constexpr u16 kInfoDefaultTool = 15;
    static constexpr u16 kInfoToolTypes = 16;
    static constexpr u16 kInfoTool = 17;
    static constexpr u16 kInfoNew = 18;
    static constexpr u16 kInfoDel = 19;
    static constexpr u16 kInfoUsed = 20;
    static constexpr u16 kInfoFree = 21;
    static constexpr u16 kInfoBlockSize = 22;
    static constexpr u16 kInfoStatus = 23;
    // False, shown, for an icon that is no file, drawer or disk.
    // helper: the Workbench's own window
    bool open_info(u32 window_id, u32 icon_id, InfoRequest& request);
    // Handles the input waiting at the information window: Accepted for
    // Save, Cancelled for Cancel or the close gadget.
    // helper: feeds input
    Reply info_input(InfoRequest& request);
    // Writes the protection bits and the comment that changed, and the
    // stack, default tool and tool types into the .info. False, shown, when
    // one cannot be written; nothing is written when nothing changed.
    // helper: the Workbench's own program
    bool save_info(InfoRequest& request);
    // The Icons > Information menu item: opens the window, waits for Save or
    // Cancel, saves on Save and closes it.
    // helper: runs the Workbench's own program
    void show_information(u32 window_id, u32 icon_id);

    // The window's scroll gadget with the GadgetID id; 0 when it has none.
    // helper: reads the Workbench's state
    u32 scroll_gadget(u32 window_id, u16 id) const;
    // The gadget of a drawer window's toolbar button, 0 for a window without.
    // helper: reads the Workbench's state
    u32 toolbar_gadget(u32 window_id, u32 button) const;
    // helper: reads the Workbench's state
    Extent extent(u32 window_id) const;

    // StartWorkbench: starts the Workbench as a detached task with a
    // Process of its own and returns DOSTRUE. A call while it runs returns
    // DOSTRUE without a second desktop.
    u32 start(u32 flags, u32 path);  // gate: StartWorkbench

    // Builds the desktop on the default screen: the menu strip, the
    // backdrop with the volume icons, and the tools of SYS:WBStartup. The
    // task calls it first; the tests call it themselves.
    // helper: runs the Workbench's own program
    void open_desktop();

    // Rescans the drawer window whose path or title is name. False when no
    // open window matches.
    bool update_workbench(u32 name);  // gate: UpdateWorkbench

    // CloseWorkBench: remembers every drawer's place and closes the
    // drawers and the root window, dropping the drag and the selection.
    // False when no desktop is open.
    // helper: runs the Workbench's own program
    bool close_for_reset();

    // OpenWorkBench: opens the root window again and the drawers
    // close_for_reset remembered, at their boxes and in the order they
    // were opened.
    // helper: runs the Workbench's own program
    void open_after_reset();

    // The application registration vectors. Every Add hands out a handle
    // the matching Remove takes back; a Remove is false for a handle no
    // Add of its kind handed out.
    u32 add_app_window(u32 id, u32 user, u32 window, u32 msg_port, u32 tags);  // gate: AddAppWindowA
    bool remove_app_window(u32 handle);  // gate: RemoveAppWindow
    u32 add_app_icon(u32 id, u32 user, u32 name, u32 msg_port, u32 lock, u32 object,
                     u32 tags);  // gate: AddAppIconA
    bool remove_app_icon(u32 handle);  // gate: RemoveAppIcon
    u32 add_app_menu_item(u32 id, u32 user, u32 text, u32 msg_port,
                          u32 tags);  // gate: AddAppMenuItemA
    bool remove_app_menu_item(u32 handle);  // gate: RemoveAppMenuItem
    // WBConfig of the kind in D0 and its data in D1: the icon and system
    // font kinds keep the struct and give back the one they replace, 0 the
    // first time; the backdrop kinds wake the Workbench to read the pattern
    // prefs again.
    u32 wb_config(u32 kind, u32 data);  // gate: WBConfig

    // Builds the WBStartup message posted to a started process: its
    // ReplyPort is the Workbench's port, and each argument gets the lock of
    // its drawer. locks receives those locks and bytes the size to free the
    // message with. 0 when memory runs out or a lock cannot be had, with
    // locks empty.
    // helper: builds a Workbench message
    u32 build_startup(u32 process, u32 seglist, const StartupArg* args, u32 nargs,
                      const char* tool_window, std::vector<HeldLock>& locks, u32& bytes);

    // Icons > Delete: deletes what the icon stands for, a drawer with
    // everything in it, and the icon's .info, closing the windows of what
    // goes. False, shown, for a disk, a Trashcan or an AppIcon and when
    // something cannot be deleted.
    // helper: runs the Workbench's own program
    bool delete_icon(u32 window_id, u32 icon_id);

    // Icons > Rename: gives what the icon stands for and its .info the name
    // new_name, closing the windows of a renamed drawer. False, shown, for a
    // disk or an AppIcon and for a name that cannot be had.
    // helper: runs the Workbench's own program
    bool rename_icon(u32 window_id, u32 icon_id, const char* new_name);

    // Window > New Drawer: makes the drawer name with its icon in the
    // window's drawer. False, shown, when either cannot be made and for the
    // root window.
    // helper: runs the Workbench's own program
    bool new_drawer(u32 window_id, const char* name);

    // Icons > Copy: duplicates what the icon stands for, a drawer with
    // everything in it, and its .info under a "copy_of_" name in the same
    // drawer. False, shown, for a disk or an AppIcon and when something
    // cannot be copied, which leaves no part of the copy.
    // helper: runs the Workbench's own program
    bool copy_icon(u32 window_id, u32 icon_id);

    // Icons > Leave Out: shows the icon of the drawer window on the root
    // window too and lists it in its volume's .backdrop file, which brings
    // it back with the volume. False, shown, for a disk, a Trashcan or an
    // AppIcon and when the file cannot be written.
    // helper: runs the Workbench's own program
    bool leave_out(u32 window_id, u32 icon_id);

    // Icons > Put Away: takes a left out icon off the root window and out
    // of its volume's .backdrop. False for any other icon and, shown, when
    // the file cannot be written.
    // helper: runs the Workbench's own program
    bool put_away(u32 icon_id);

    // Icons > Empty Trash: deletes everything in the Trashcan the icon
    // stands for. False for any other icon and, shown, when something
    // cannot be deleted.
    // helper: runs the Workbench's own program
    bool empty_trash(u32 window_id, u32 icon_id);

    // Workbench > Quit: closes the desktop for good, which ends its task.
    // False, shown, while programs it started run or have application
    // icons, windows or menu items, and when no desktop is open.
    // helper: runs the Workbench's own program
    bool quit();
    // helper: reads the Workbench's state
    bool quit_pending() const { return quit_pending_; }

    // The error shown last, which Workbench > Last Message shows again.
    // helper: reads the Workbench's state
    const char* last_message() const { return last_message_; }

    // Opens the window the icon of window window_id stands for, or
    // brings the window already open for it to the front.
    // helper: runs the Workbench's own program
    void open_drawer(u32 window_id, const IconEntry& icon);

    // Closes a drawer's window and gives its icons back; the backdrop
    // stays.
    // helper: runs the Workbench's own program
    void close_drawer(u32 window_id);

    // Starts the tool or project the icon describes from drawer, with a
    // message it finds on its port. False, logged, when the program cannot
    // be loaded or started.
    // helper: runs the Workbench's own program
    bool launch(const IconEntry& icon, const char* drawer);
    // helper: runs the Workbench's own program
    bool start_tool(const IconEntry& icon, const char* drawer);
    // helper: runs the Workbench's own program
    bool start_project(const IconEntry& icon, const char* drawer);

    // What a double click on the icon does: its window, its program or its
    // project's program.
    // helper: runs the Workbench's own program
    void open_icon(u32 window_id, u32 icon_id);

    // The reply to a running tool's message: unloads its seglist, unlocks
    // the arguments' locks and frees the message. False for a message no
    // running tool sent.
    // helper: runs the Workbench's own program
    bool tool_reply(u32 message);

    // The reply to an AppMessage: unlocks its arguments' locks and frees
    // it. False for a message that is none.
    // helper: runs the Workbench's own program
    bool app_reply(u32 message);

    // Does the same for every program whose process has ended without
    // replying its message, as one that faulted has.
    // helper: runs the Workbench's own program
    void reap_tools();

    // Takes back every AppMessage whose application has ended without
    // replying it.
    // helper: runs the Workbench's own program
    void reap_app_messages();

    // The Window menu's Open Parent: opens the drawer the window's drawer
    // lies in, or brings its window to the front. A disk's window has none.
    // helper: runs the Workbench's own program
    void open_parent(u32 window_id);

    // The Workbench menu's Backdrop: reopens the root window as a backdrop
    // behind every other window, or as an ordinary "Workbench" window with
    // a drag bar, depth and size gadgets. Its icons stay, placed again for
    // the new size, and the menu item's check mark follows.
    // helper: runs the Workbench's own program
    void set_backdrop(bool on);

    // Does what the menu item numbered number picks in the window.
    // helper: runs the Workbench's own program
    void menu_pick(u32 window_id, u32 number);

    // Icons > Snapshot: stores the icon's place in its .info. Unsnapshot
    // stores "no place" and puts it back on the grid. False, logged, when
    // the .info cannot be written; an AppIcon's object is left alone.
    // helper: runs the Workbench's own program
    bool snapshot_icon(u32 window_id, u32 icon_id);
    // helper: runs the Workbench's own program
    bool unsnapshot_icon(u32 window_id, u32 icon_id);

    // Window > Snapshot: stores the drawer window's place, size and scroll
    // in the icon of its drawer or disk, and with all every icon's place
    // too.
    // helper: runs the Workbench's own program
    bool snapshot_window(u32 window_id, bool all);

    // View By: shows the drawer window's files as icons or as a list in the
    // order the view names; the root window keeps its icons.
    // helper: runs the Workbench's own program
    void set_view(u32 window_id, u8 view);

    // Window > Toolbar: gives the drawer window a toolbar or takes its
    // toolbar away, the border, the gadgets and the layout following.
    // helper: runs the Workbench's own program
    void set_toolbar(u32 window_id, bool on);

    // Moves the drawer window's view dx across and dy down, kept inside its
    // icons, and draws it again when it moved.
    // helper: runs the Workbench's own program
    void scroll_by(u32 window_id, i32 dx, i32 dy);

    // Handles the replies of ended programs and the messages waiting at
    // the windows' port. True when the port had more messages than one
    // pass takes.
    // helper: feeds input
    bool pump();

    // The signals of the ports the desktop gets its messages at: the reply
    // port and the windows' port.
    // helper: reads the Workbench's state
    u32 wait_mask() const;

private:
    friend struct WorkbenchNatives;

    static constexpr u32 kVectors = workbench_lvo::Last / 6;
    static constexpr u32 kTaskStackBytes = 8192;

    // An object of a drawer tree.
    struct TreeEntry {
        char path[Dos::kMaxPath]{};
        bool is_dir = false;
    };

    // The drawer of a left out icon, which the root window shows.
    struct LeftOut {
        u32 icon = 0;
        char drawer[Dos::kMaxPath]{};
    };

    const LeftOut* left_out(u32 icon_id) const;
    // The drawer the icon's file is in: its window's, or the one a left out
    // icon came from.
    const char* drawer_of(const DrawerWindow& window, const IconEntry& icon) const;
    // The .backdrop of the volume path is on and the line that names path
    // in it.
    bool backdrop_entry(const char* path, char (&file)[Dos::kMaxPath],
                        char (&line)[Dos::kMaxPath]) const;
    // Rewrites the .backdrop file with or without the line.
    bool set_backdrop_line(const char* file, const char* line, bool listed, u32& error);
    // Shows the icon of the object file of drawer on the root window,
    // unless it is there.
    bool add_left_out(const char* drawer, const char* file);
    // The icons the .backdrop of the volume "Name:" lists.
    void add_left_outs(const char* volume);
    void remove_root_icon(u32 icon_id);
    // Follows a file or drawer that went from from to to with its left out
    // icons; a null to drops them.
    void move_left_outs(const char* from, const char* to);

    // A drawer close_for_reset closed: how to find it again and where its
    // window stood.
    struct RememberedDrawer {
        char path[Dos::kMaxPath]{};
        char name[32]{};
        i32 left = 0;
        i32 top = 0;
        i32 width = 0;
        i32 height = 0;
        bool show_all = false;
        u8 view = workbench_list::kViewIcon;
        bool toolbar = false;
    };

    // The box open_drawer_window opens a drawer at instead of the one its
    // icon keeps.
    struct DrawerBox {
        i32 left = 0;
        i32 top = 0;
        i32 width = 0;
        i32 height = 0;
    };

    static void task_entry(void* ctx);
    // Names to exec the DiskObjects AppIcons show and the ports AppMessages
    // go to, which an ended program's end must leave.
    static void keep_app_icons(void* ctx);
    static void file_closed(void* ctx, const char* path);
    void wake_for_patterns();
    // Has the Workbench's task make a pass over its ports.
    void wake();
    static bool hook_close(void* ctx);
    static void hook_open(void* ctx);
    static void hook_redraw(void* ctx, u32 screen);
    static void hook_retheme(void* ctx);
    void run();
    void handle_message(u32 message);
    void show_about();
    void refresh_title();

public:
    // Makes the disk icons follow the disks in the drives: the icon of a
    // disk that is gone or replaced goes, with its open windows, and a disk
    // without an icon gets one. The desktop does it a second.
    // helper: runs the Workbench's own program
    void refresh_volumes();

    // Reads WBPattern's prefs again and draws the windows again when the
    // file, the screen, its format or, with a picture shown, its colours
    // changed. The desktop does it every kRefreshUs and when WBPattern's
    // prefs say so.
    // helper: runs the Workbench's own program
    void refresh_patterns();

private:

    // The strip with the applications' items in it, and its labels, which
    // are a block of their own.
    struct MenuStrip {
        u32 menu = 0;
        u32 labels = 0;
        u32 label_bytes = 0;
        std::vector<u32> app_items;  // the handles of its AppMenuItems
    };
    // A strip without a menu when there is no memory.
    MenuStrip build_menu_strip();
    // Gives every window a strip with the AppMenuItems there are now.
    void rebuild_menu_strip();
    // Answers what the windows sent; true when a full pass left some.
    bool take_window_messages();
    DrawerWindow& attach_window(u32 id, u32 window, const char* name, const char* path,
                                u32 gadgets);
    void measure_window(DrawerWindow& w);
    void release_window(DrawerWindow& w);
    u32 open_window_on_port(u32 new_window, u32 idcmp, const char* zoom_title = nullptr);
    u32 make_zoom_tags(u32 new_window, const char* title);
    void open_drawer_window(const char* path, const char* name, u32 object,
                            const DrawerBox* box = nullptr, bool inherit_all = false,
                            u8 inherit_view = workbench_list::kViewIcon,
                            bool inherit_toolbar = false);
    void release_tool(RunningTool& tool);
    void open_root();
    void place_root_icon(const DrawerWindow& root, IconEntry& icon);
    void place_root_icons(const DrawerWindow& root);
    void read_position(IconEntry& icon);
    u32 backdrop_item() const;
    // The menu menu_ numbers along, its item item and, when sub is not
    // kNoSub, its sub item sub; 0 when anything is missing.
    u32 menu_item_at(u32 menu, u32 item, u32 sub) const;
    u32 show_item(u32 index) const;
    void set_show_marks(bool all);
    // Sets the View By check mark to the view, Icon's for any other.
    void set_view_marks(u8 view);
    void set_item_enabled(u32 menu, u32 item, bool on);
    // The Show and View By marks and the items a list view cannot use
    // follow the window.
    void sync_menu(u32 window_id);
    void pick_show(u32 window_id, bool all);
    void add_volume_icons();
    void add_dir_icon(const DrawerWindow& drawer, const char* entry, bool is_dir);
    void add_plain_icon(const DrawerWindow& drawer, const char* name, bool is_dir);
    u8 plain_type(const char* path, bool is_dir) const;
    void add_volume(const char* label, const char* icon_path, VolumeId drive);
    void add_drive_volume(VolumeId drive);
    bool disk_label(VolumeId drive, char (&out)[sizeof(IconEntry::name)]) const;
    bool volume_root(const IconEntry& icon, char (&out)[Dos::kMaxPath]) const;
    void fill_drawer(DrawerWindow& drawer);
    // Reads with Examine what a list view shows of each icon's file.
    void read_details(u32 window_id);
    void place_icons(const DrawerWindow& drawer);
    void place_down_columns(const DrawerWindow& drawer);
    void place_rows(DrawerWindow& drawer);
    // Lays a drawer's icons out as its view asks: rows or the grid.
    void lay_out(DrawerWindow& drawer);
    void draw_window(u32 window_id);
    void paint_window(DrawerWindow& drawer);
    // Paints what a resize left unpainted while the scroll stood still,
    // then records the window painted at its new size.
    void paint_new_size(DrawerWindow& drawer);
    // Paints the background and icons of the part of the window's inner
    // area that area covers, leaving the rest as it is.
    void paint_area(const DrawerWindow& drawer, const Rect& area);
    // The window's pixels an icon draws in: its images, frame and label.
    Rect icon_area(const DrawerWindow& drawer, const IconEntry& icon) const;
    // Repaints the icons of the window whose selected state differs from
    // before.
    void repaint_selection(u32 window_id, const std::vector<u32>& before);
    // Makes the window's clip Region the rectangle area, in window pixels.
    void set_clip(const DrawerWindow& drawer, const Rect& area);
    bool load_patterns();
    void load_picture(u32 which, const char* name);
    // The bitmap a picture fills on a deep screen: of the screen's format
    // and colours, 0 when there is no room.
    u32 make_picture_bitmap(u32 width, u32 height);
    void drop_picture(u32 which);
    void fill_pattern(const DrawerWindow& drawer, u32 which, const Rect& area);
    u32 make_scroll_gadgets();
    u32 make_volume_gauge(u32 gadgets, i32 top, i32 height);
    void layout_gauge(DrawerWindow& w);
    u32 pen_depth(native::Bus& b) const;
    bool fit_gauge(DrawerWindow& w);
    void fill_gauge_image(DrawerWindow& w);
    // Intuition's size hook: records the paint a resize kept, then keeps a
    // gauge from reaching through the bottom border.
    static void window_sized(void* ctx, u32 window);
    void refresh_gauges();
    bool build_arrow_images();
    void paint_arrow_images();
    bool build_toolbar_images();
    void paint_toolbar_images();
    u32 make_toolbar(bool has_parent, u8 view, i32 bar_height);
    u32 toolbar_image(u32 button, bool pressed) const;
    u32 toolbar_button(u32 window_id, u32 address) const;
    // The toolbar's button states, lit as the window's view and selection
    // ask.
    void update_toolbar(u32 window_id);
    void toolbar_pick(u32 window_id, u32 button);
    // The Window > Toolbar item follows the active window.
    void sync_toolbar_item();
    void set_toolbar_mark(bool checked);
    // Gives the icon's tool types TOOLBAR when on and takes it away when
    // not, keeping the others as they are. array, bytes and name are the
    // memory the caller frees once the icon has been written; 0 when
    // nothing changed.
    bool set_toolbar_tooltype(native::Bus& b, u32 object, bool on, u32& array, u32& bytes,
                              u32& name);
    void update_scroll(DrawerWindow& w);
    void follow_sliders(u32 window_id);
    u16 scroll_gadget_id(u32 window_id, u32 address) const;
    void scroll_message(u32 window_id, u32 idcmp_class, u16 id);
    void draw_icon(const DrawerWindow& drawer, const IconEntry& icon, bool selected);
    // The pens of the screen's DrawInfo, for the list rows.
    chrome::DrawInfoPens screen_pens();
    void draw_row(const DrawerWindow& drawer, const IconEntry& icon, bool selected,
                  const chrome::DrawInfoPens& pens);
    Graphics::FontMetrics label_metrics() const;
    i32 label_span(const IconEntry& icon) const;
    void set_label_pens(u32 rp);
    void relayout_labels();
    void redraw_all();
    void update_all();
    // Reads a drawer window's directory again; the root window stays.
    void update_window(DrawerWindow& drawer);
    // The object at path and, for a drawer, everything below it, each
    // drawer before what is in it. Nothing there leaves out empty. False,
    // with error set, when a drawer cannot be read.
    bool collect_tree(const char* path, std::vector<TreeEntry>& out, u32& error);
    // Deletes the object at path, a drawer with everything in it.
    bool delete_tree(const char* path, u32& error);
    // Copies the bytes of the file at from to the new file to.
    bool copy_file(const char* from, const char* to, u32& error);
    // Takes the place away from the icon in the .info file.
    void clear_icon_position(const char* info);
    void copy_attributes(const char* from, const char* to);
    // Copies the object at from and its .info to the free path to.
    bool duplicate(const char* from, const char* to, u32& error);
    // The icon that stands for a file or drawer the desktop may change, or
    // null.
    const IconEntry* file_icon(u32 window_id, u32 icon_id) const;
    // The icon that stands for a file or drawer Delete may take: no Trashcan.
    const IconEntry* deletable_icon(u32 window_id, u32 icon_id) const;
    void close_windows_below(const char* path);
    void ask_delete(u32 window_id, u32 icon_id);
    void ask_rename(u32 window_id, u32 icon_id);
    void ask_new_drawer(u32 window_id);
    void ask_command();
    void ask_empty_trash(u32 window_id, u32 icon_id);
    // The path of the Trashcan the icon stands for.
    bool trash_path(u32 window_id, u32 icon_id, char (&out)[Dos::kMaxPath]) const;
    bool can_show_dialog() const;
    // Handles the messages at the dialog's window: its close gadget and
    // Cancel cancel it, on_gadget answers for any other gadget let go.
    template <typename OnGadget>
    Reply dialog_input(const Dialog& dialog, OnGadget on_gadget);
    // Waits at the dialog's window until step answers.
    template <typename Step>
    Reply wait_for_reply(const Dialog& dialog, Step step);
    // The rows of the information window's tool types: their exec List, how
    // they show with one selected, and what New, Del and Return do.
    void link_tool_types(const InfoRequest& request);
    void show_tool_types(InfoRequest& request, u32 selected);
    void add_tool_type(InfoRequest& request);
    void delete_tool_type(InfoRequest& request);
    void edit_tool_type(InfoRequest& request);
    void commit_tool_type(InfoRequest& request);
    void drop_empty_tool_types(InfoRequest& request);
    // Del and the string under the rows are ghosted unless editing.
    void set_tool_type_editing(InfoRequest& request, bool editing);
    // The frame of the information window's image and the icon's image in
    // the middle of it, cut off at the frame through the Region at clip.
    void draw_info_image(const InfoRequest& request, u32 object, u32 clip);
    // The disk's icon on the desktop takes the .info that was written.
    void reload_disk_icon(const InfoRequest& request);
    // Writes the stack, default tool and tool types the information window
    // changed into the icon's .info; changed tells whether it wrote it.
    bool save_icon_info(InfoRequest& request, bool& changed, u32& error);
    // Renames the object and its .info, both or neither.
    bool rename_with_info(const char* from, const char* to, u32& error);
    void select_contents(u32 window_id);
    void clean_up(u32 window_id);
    // The selected icons of the window, copied before an Icons menu item
    // acts on them.
    std::vector<u32> selected_icons(u32 window_id) const;
    // The items of the Icons menu, in its order, and the bit of each in a
    // mask of them.
    enum class IconsItem : u32 {
        Open, Copy, Rename, Information, Snapshot, Unsnapshot, LeaveOut, PutAway, Delete,
        FormatDisk, EmptyTrash
    };
    static constexpr u32 kIconsItemCount = 11;
    static constexpr u32 icons_bit(IconsItem item) { return 1u << static_cast<u32>(item); }
    // The items that can act on the icon of the window.
    u32 icons_items_for(u32 window_id, const IconEntry& icon) const;
    // The items that can act on every icon selected in the window; 0 while
    // none is.
    u32 icons_items_allowed(u32 window_id) const;
    // Ghosts the Icons menu's items the active window's selection cannot take.
    void sync_icons_menu();
    // The toolbar and the Icons menu follow a change of the window's
    // selection.
    void selection_changed(u32 window_id);
    // The desktop's window Intuition has active; kNoWindow for none.
    u32 active_window_id() const;
    // An icon whose place Snapshot and Unsnapshot can keep in its .info.
    bool keeps_snapshot(const IconEntry& icon) const;
    // An icon of the drawer window that stands for a file or drawer.
    static bool stands_for_file(u32 window_id, const IconEntry& icon);
    // An icon of that snapshot and the file name a refilled window gives it
    // back by.
    struct IconTarget {
        u32 id = kNoIcon;
        char file[32]{};
    };
    std::vector<IconTarget> icon_targets(const std::vector<u32>& icons) const;
    // The target's icon, by its id or, once a refill has taken that, by its
    // file name; kNoIcon when it is gone.
    u32 resolve_icon(u32 window_id, const IconTarget& target) const;
    void open_selected(u32 window_id);
    void copy_icons(u32 window_id, const std::vector<u32>& icons);
    void format_disks(const std::vector<u32>& icons);
    void delete_icons(u32 window_id, const std::vector<u32>& icons);
    void rename_icons(u32 window_id, const std::vector<u32>& icons);
    void information_icons(u32 window_id, const std::vector<u32>& icons);
    void snapshot_icons(u32 window_id, const std::vector<u32>& icons, bool keep);
    void leave_out_icons(u32 window_id, const std::vector<u32>& icons);
    void put_away_icons(const std::vector<u32>& icons);
    void empty_trash_icons(u32 window_id, const std::vector<u32>& icons);
    // The work of copy_icon and delete_icon for one icon, leaving the refill
    // of the window to their caller.
    bool copy_one_icon(u32 window_id, u32 icon_id);
    bool delete_one_icon(u32 window_id, u32 icon_id);
    void mouse_click(u32 window_id, i32 mx, i32 my, bool shift, u64 now_us);
    void start_icon_drag(u32 window_id, i32 mx, i32 my, i32 x, i32 y, const IconEntry& hit);
    // A press on empty space inside the inner area starts the selection box.
    void start_box(u32 window_id, i32 mx, i32 my, i32 x, i32 y);
    void drag_to(u32 window_id, i32 mx, i32 my);
    void drag_icon_to(u32 window_id, i32 mx, i32 my);
    void drag_box_to(u32 window_id, i32 mx, i32 my);
    void end_drag(u32 window_id, i32 mx, i32 my);
    void end_icon_drag(u32 window_id, i32 mx, i32 my);
    void end_box();
    void cancel_drag();
    void cancel_box();
    // Whether an armed drag has icon_id among the icons it would drag.
    bool drag_holds(u32 icon_id) const;
    // The box in drawer coordinates, the pointer clamped to the inner area.
    Rect box_rect(const DrawerWindow& window, i32 mx, i32 my) const;
    // Sets the selection to the box's base, then the icons it touches.
    void select_box(u32 window_id, const Rect& area);
    // Fills the window again and paints only what the refill changed, or
    // the whole window when the view moved.
    void refill_window(DrawerWindow& drawer);
    void drop(const IconDrag& drag, i32 sx, i32 sy);
    // Tells the application of the icons dropped at sx, sy of the screen on
    // its window. False when the window is no AppWindow.
    bool drop_on_app_window(u32 window, const IconDrag& drag, const std::vector<u32>& ids, i32 sx,
                            i32 sy);
    // Moves the icons, by dx and dy from the places moving has, and paints
    // what changed.
    void shift_icons(DrawerWindow& window, const std::vector<IconEntry>& moving, i32 dx, i32 dy);
    bool transfer(const IconEntry& icon, const char* from, const char* to, i32 left, i32 top);
    bool icon_path(const DrawerWindow& window, const IconEntry& icon,
                   char (&out)[Dos::kMaxPath]) const;
    bool icon_target_path(const DrawerWindow& window, const IconEntry& icon,
                          char (&out)[Dos::kMaxPath]) const;
    bool screen_origin(u32 window_id, i32& x, i32& y) const;
    void show_error(const char* what, const char* name, u32 error);
    void show_requester(const char* title, const char* text);
    // EasyRequest over the desktop with the text and the buttons of
    // gadgets, giving its answer; 0 when none can be shown.
    i32 easy(const char* title, const char* text, const char* gadgets);
    const IconEntry* icon_at(u32 window_id, i32 x, i32 y) const;
    void start_wbstartup();

    u32 start_body(u32 flags, u32 path);
    // Builds workbench.task's ROM module, the resident tag and the 1.2 and
    // 1.3 entry seglists, and adds it to exec's ResModules array. A failure
    // logs one line and leaves the library itself working.
    void make_task_resident(Exec& exec, u32 id_string);
    // workbench.task's 1.2 entry: starts the Workbench and gives the process
    // its exit code, 0 or 20.
    u32 start_task_12();
    // workbench.task's 1.3 entry: takes the startup message on the running
    // process's port, starts the Workbench with its path and replies the
    // message; the process's exit code, 0 or 20.
    u32 start_task_13();
    bool update_workbench_body(u32 name);
    u32 add_app_window_body(u32 id, u32 user, u32 window, u32 msg_port, u32 tags);
    bool remove_app_window_body(u32 handle);
    u32 add_app_icon_body(u32 id, u32 user, u32 name, u32 msg_port, u32 lock, u32 object,
                          u32 tags);
    bool remove_app_icon_body(u32 handle);
    u32 add_app_menu_item_body(u32 id, u32 user, u32 text, u32 msg_port, u32 tags);
    bool remove_app_menu_item_body(u32 handle);
    u32 wb_config_body(u32 kind, u32 data);

    DrawerWindow* find_window(u32 id) {
        return windows_.find_if([&](const DrawerWindow& w) { return w.id == id; });
    }
    const DrawerWindow* find_window(u32 id) const {
        return windows_.find_if([&](const DrawerWindow& w) { return w.id == id; });
    }
    IconEntry* find_icon(u32 id) {
        return icons_.find_if([&](const IconEntry& icon) { return icon.id == id; });
    }
    const IconEntry* find_icon(u32 id) const {
        return icons_.find_if([&](const IconEntry& icon) { return icon.id == id; });
    }
    IconEntry* take_icon(u32 owner);
    void free_icons(u32 owner);
    void measure(IconEntry& icon);
    bool split_tool(const char* reference, const char* drawer, char (&dir)[Dos::kMaxPath],
                    char (&name)[Dos::kMaxPath]) const;
    bool start_program(const char* name, u32 seglist, const char* home_dir,
                       const StartupArg* args, u32 nargs, const char* tool_window,
                       u32 stack_size);
    // The bytes count WBArgs and their names take.
    static u32 args_bytes(const StartupArg* args, u32 count);
    // Writes count WBArgs at at and their names behind them. locks gets the
    // lock of every drawer. False when a drawer could not be locked; its
    // wa_Lock is then 0.
    bool put_args(u32 at, const StartupArg* args, u32 count, std::vector<HeldLock>& locks);
    // Gives back the locks that are still the ones taken.
    void release_locks(const std::vector<HeldLock>& locks);
    u32 record_app(AppKind kind, u32 id, u32 user, u32 port);
    App* find_app(u32 handle, AppKind kind);
    // Frees the handle and forgets the registration. False without one.
    bool forget_app(u32 handle, AppKind kind);
    void drop_app_icon(u32 icon_id);
    const App* app_of_icon(u32 icon) const;
    // What the icons of the window are in an AppMessage, in their order.
    std::vector<AppArg> app_args(u32 window_id, const std::vector<u32>& icons) const;
    // Sends the application an AppMessage of its kind. x and y are where
    // icons were dropped in its window and when_us the time it says.
    void send_app_message(const App& app, const std::vector<AppArg>& args, i32 x, i32 y,
                          u64 when_us);

    m68k::Machine* machine_ = nullptr;
    Exec* exec_ = nullptr;
    Dos* dos_ = nullptr;
    Graphics* graphics_ = nullptr;
    Intuition* intuition_ = nullptr;
    GadTools* gadtools_ = nullptr;
    Icon* icon_ = nullptr;
    RunCommand run_command_ = nullptr;
    void* run_command_ctx_ = nullptr;
    char last_command_[kMaxCommand]{};  // offered again by Execute Command
    char last_message_[Dos::kMaxPath + 128]{};
    Answer answer_ = nullptr;
    void* answer_ctx_ = nullptr;
    u32 base_ = 0;
    u32 process_ = 0;
    u32 screen_ = 0;
    u32 reply_port_ = 0;
    u32 window_port_ = 0;
    u32 menu_ = 0;
    u32 menu_labels_ = 0;
    u32 menu_label_bytes_ = 0;
    std::vector<u32> menu_app_items_;  // the AppMenuItems in the strip, by handle
    bool app_items_changed_ = false;   // the strip does not show them yet
    u32 title_buffer_ = 0;
    bool no_other_mem_ = false;  // the title bar last showed none
    u32 arrows_ = 0;  // the arrow gadgets' images, made once
    // The depth and pens the arrow images were last painted for.
    u32 arrow_depth_ = 0;
    chrome::Skin arrow_skin_ = chrome::Skin::Classic;
    chrome::DrawInfoPens arrow_pens_{};
    u32 toolbar_images_ = 0;  // the toolbar buttons' images, made once
    // The depth, skin, theme and pens the toolbar images were last painted
    // for.
    u32 toolbar_depth_ = 0;
    chrome::Skin toolbar_skin_ = chrome::Skin::Classic;
    chrome::Theme toolbar_theme_{};
    chrome::DrawInfoPens toolbar_pens_{};
    // The structs IPrefs passed over for the icon text font and the system
    // font: a TextAttr, a TextFont, a draw mode, a front and a back pen,
    // and a TextAttr and name of their own. IPrefs frees the ones a
    // WBConfig hands back.
    u32 icon_font_ = 0;
    u32 system_font_config_ = 0;
    // The backdrops of ENV:Sys/WBPattern.prefs, the root window's and the
    // drawers': a BitMap of up to eight planes to tile them from, a 16 by
    // 16 pixel pattern or a picture as large as it is; depth 0 for none.
    // A picture's BitMap is a block of picture_bytes of its own, or a deep
    // one that FreeBitMap gives back. pattern_sum_ tells when the file
    // changed; the screen, its format and the sum of its colours when a
    // picture was made for another one.
    struct Pattern {
        u32 bitmap = 0;
        u32 depth = 0;
        i32 width = 16;
        i32 height = 16;
        u32 picture = 0;
        u32 picture_bytes = 0;
        bool picture_deep = false;
    };
    Pattern patterns_[2]{};
    u32 pattern_sum_ = 0;
    u32 pattern_screen_ = 0;
    u32 pattern_colormap_ = 0;
    u32 pattern_format_ = 0;
    u32 pattern_palette_ = 0;
    i32 volume_top_ = 0;
    u64 next_volume_us_ = 0;
    u64 next_refresh_us_ = 0;
    bool patterns_changed_ = false;  // WBPattern's prefs were written
    bool reopen_pending_ = false;  // OpenWorkBench asked for the windows back
    bool quit_pending_ = false;    // Quit was picked and answered Ok
    bool running_ = false;
    bool desktop_open_ = false;
    bool backdrop_ = true;
    std::vector<LeftOut> left_out_;
    SlotList<IconEntry> icons_{kMaxIcons};
    u32 last_icon_id_ = 0;  // the id of the icon made last
    SlotList<DrawerWindow> windows_{kMaxWindows};
    // The drawers close_for_reset closed, in the order they were opened.
    std::vector<RememberedDrawer> remembered_;
    u32 open_count_ = 0;  // the drawers opened so far; the id of the last
    SlotList<RunningTool> tools_;
    SlotList<App> apps_{kMaxApps};
    SlotList<SentAppMessage> app_messages_;
    u64 event_us_ = 0;  // when the window message in hand was sent
    IconDrag drag_{};
    BoxDrag box_{};
    // The icon a double click opens when its second press comes up, and
    // the window it is in, so that what it starts does not find the button
    // still held; kNoIcon when no open waits.
    u32 open_window_ = kNoWindow;
    u32 open_icon_ = kNoIcon;
    NativeVector vectors_[kVectors]{};
    FunctionSlot slots_[kVectors]{};
};

}
