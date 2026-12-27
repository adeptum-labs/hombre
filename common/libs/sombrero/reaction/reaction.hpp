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

#include "arexx.hpp"
#include "bevel.hpp"
#include "bitmap.hpp"
#include "button.hpp"
#include "checkbox.hpp"
#include "chooser.hpp"
#include "clicktab.hpp"
#include "clip.hpp"
#include "fuelgauge.hpp"
#include "getfile.hpp"
#include "getfont.hpp"
#include "getscreenmode.hpp"
#include "integer.hpp"
#include "label.hpp"
#include "layout.hpp"
#include "listbrowser.hpp"
#include "radiobutton.hpp"
#include "scroller.hpp"
#include "space.hpp"
#include "speedbar.hpp"
#include "string.hpp"
#include "window_class.hpp"

// ReAction's classes, put together. init offers them all to exec.

namespace hombre::reaction {

class Reaction {
public:
    // helper: sets Hombre up
    bool init(m68k::Machine& m, Exec& exec, Intuition& intuition, Graphics& graphics,
              Dos* dos = nullptr) {
        // The layout group first: the others tell it of themselves.
        const Host host{m, exec, intuition, graphics, &bevel, &layout, &tabs, &clip};
        clip.init(m, exec, dos);
        const bool ok[] = {layout.init(host), bevel.init(host),  label.init(host),
                           space.init(host),  button.init(host), tabs.init(host),
                           window.init(host), string.init(host), integer.init(host),
                           checkbox.init(host), radio.init(host), fuelgauge.init(host),
                           chooser.init(host), scroller.init(host), bitmap.init(host),
                           speedbar.init(host), listbrowser.init(host), arexx.init(host),
                           files.init(host), fonts.init(host), modes.init(host)};
        for (const bool one : ok) {
            if (!one) {
                return false;
            }
        }
        return true;
    }

    Layout layout;
    Bevel bevel;
    Label label;
    Space space;
    Button button;
    ClickTab tabs;
    Window window;
    Clip clip;
    String string;
    Integer integer;
    CheckBox checkbox;
    RadioButton radio;
    FuelGauge fuelgauge;
    Chooser chooser;
    Scroller scroller;
    Bitmap bitmap;
    SpeedBar speedbar;
    ListBrowser listbrowser;
    ARexx arexx;
    GetFile files;
    GetFont fonts;
    GetScreenMode modes;
};

}
