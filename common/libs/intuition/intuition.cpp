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

#include "../graphics/lock_set.hpp"
#include "../version.hpp"

namespace hombre {

using namespace intuition_detail;

namespace {

// The instance data of frameiclass: its IA_FrameType and its flags.
constexpr u32 kFrameClassBytes = 4;

// The IntuitionBase past the ViewLord.
constexpr u32 kActiveWindowAt = 52;
constexpr u32 kActiveScreenAt = 56;
constexpr u32 kFirstScreenAt = 60;
constexpr u32 kIntuitionBaseBytes = 80;

constexpr char kIntuitionName[] = "intuition.library";

// The slot of the vector at lvo, as make_native_library fills them.
constexpr u32 slot_of(u32 lvo) { return lvo / ndk::LIB_VECTSIZE - 1; }

}

template <typename Collect>
void Intuition::lock_for_patch(LockSet& locks, Collect collect) {
    if (machine_->jit->run_depth() == 0) {
        (void)take_locks(*exec_, locks, LockWait::Block, collect);
    }
}

// intuition's gated functions.
constexpr FunctionDef kCloseScreen{intuition_lvo::CloseScreen, "CloseScreen",
                                   IntuitionNatives::close_screen, 1, {Reg::A0}, false, 0,
                                   false};
constexpr FunctionDef kOpenScreenTagList{intuition_lvo::OpenScreenTagList, "OpenScreenTagList",
                                         IntuitionNatives::open_screen_tag_list, 2,
                                         {Reg::A0, Reg::A1}, false, 0, false};
constexpr FunctionDef kScreenToFront{intuition_lvo::ScreenToFront, "ScreenToFront",
                                     IntuitionNatives::screen_to_front, 1, {Reg::A0}, false, 0,
                                     false};
constexpr FunctionDef kMoveScreen{intuition_lvo::MoveScreen, "MoveScreen",
                                  IntuitionNatives::move_screen, 3,
                                  {Reg::A0, Reg::D0, Reg::D1}, false, 0, false};
constexpr FunctionDef kOpenWindowTagList{intuition_lvo::OpenWindowTagList, "OpenWindowTagList",
                                         IntuitionNatives::open_window_tag_list, 2,
                                         {Reg::A0, Reg::A1}, false, 0, false};
constexpr FunctionDef kCloseWindow{intuition_lvo::CloseWindow, "CloseWindow",
                                   IntuitionNatives::close_window, 1, {Reg::A0}, false, 0, false};
constexpr FunctionDef kBuildEasyRequestArgs{intuition_lvo::BuildEasyRequestArgs,
                                            "BuildEasyRequestArgs",
                                            IntuitionNatives::build_easy_request_args, 4,
                                            {Reg::A0, Reg::A1, Reg::D0, Reg::A3}, false, 0,
                                            false};
constexpr FunctionDef kSysReqHandler{intuition_lvo::SysReqHandler, "SysReqHandler",
                                     IntuitionNatives::sys_req_handler, 3,
                                     {Reg::A0, Reg::A1, Reg::D0}, false, 0, false};
constexpr FunctionDef kFreeSysRequest{intuition_lvo::FreeSysRequest, "FreeSysRequest",
                                      IntuitionNatives::free_sys_request, 1, {Reg::A0}, false,
                                      0, false};
constexpr FunctionDef kEasyRequestArgs{intuition_lvo::EasyRequestArgs, "EasyRequestArgs",
                                       IntuitionNatives::easy_request_args, 4,
                                       {Reg::A0, Reg::A1, Reg::A2, Reg::A3}, false, 0, false};
constexpr FunctionDef kAutoRequest{intuition_lvo::AutoRequest, "AutoRequest",
                                   IntuitionNatives::auto_request, 8,
                                   {Reg::A0, Reg::A1, Reg::A2, Reg::A3, Reg::D0, Reg::D1,
                                    Reg::D2, Reg::D3},
                                   false, 0, false};
constexpr FunctionDef kModifyIDCMP{intuition_lvo::ModifyIDCMP, "ModifyIDCMP",
                                   IntuitionNatives::modify_idcmp, 2, {Reg::A0, Reg::D0}, false,
                                   0, true};
constexpr FunctionDef kSetWindowTitles{intuition_lvo::SetWindowTitles, "SetWindowTitles",
                                       IntuitionNatives::set_window_titles, 3,
                                       {Reg::A0, Reg::A1, Reg::A2}, false, 0, true};
constexpr FunctionDef kRefreshWindowFrame{intuition_lvo::RefreshWindowFrame,
                                          "RefreshWindowFrame",
                                          IntuitionNatives::refresh_window_frame, 1, {Reg::A0},
                                          false, 0, false};
constexpr FunctionDef kWindowToFront{intuition_lvo::WindowToFront, "WindowToFront",
                                     IntuitionNatives::window_to_front, 1, {Reg::A0}, false, 0,
                                     false};
constexpr FunctionDef kWindowToBack{intuition_lvo::WindowToBack, "WindowToBack",
                                    IntuitionNatives::window_to_back, 1, {Reg::A0}, false, 0,
                                    false};
constexpr FunctionDef kWindowLimits{intuition_lvo::WindowLimits, "WindowLimits",
                                    IntuitionNatives::window_limits, 5,
                                    {Reg::A0, Reg::D0, Reg::D1, Reg::D2, Reg::D3}, false, 0,
                                    true};
constexpr FunctionDef kAddGList{intuition_lvo::AddGList, "AddGList",
                                IntuitionNatives::add_glist, 5,
                                {Reg::A0, Reg::A1, Reg::D0, Reg::D1, Reg::A2}, false, 0, false};
constexpr FunctionDef kRemoveGList{intuition_lvo::RemoveGList, "RemoveGList",
                                   IntuitionNatives::remove_glist, 3,
                                   {Reg::A0, Reg::A1, Reg::D0}, false, 0, false};
constexpr FunctionDef kRefreshGList{intuition_lvo::RefreshGList, "RefreshGList",
                                    IntuitionNatives::refresh_glist, 4,
                                    {Reg::A0, Reg::A1, Reg::A2, Reg::D0}, false, 0, false};
constexpr FunctionDef kNewModifyProp{intuition_lvo::NewModifyProp, "NewModifyProp",
                                     IntuitionNatives::new_modify_prop, 9,
                                     {Reg::A0, Reg::A1, Reg::A2, Reg::D0, Reg::D1, Reg::D2,
                                      Reg::D3, Reg::D4, Reg::D5},
                                     false, 0, false};
constexpr FunctionDef kOnGadget{intuition_lvo::OnGadget, "OnGadget",
                                IntuitionNatives::on_gadget, 3, {Reg::A0, Reg::A1, Reg::A2},
                                false, 0, true};
constexpr FunctionDef kOffGadget{intuition_lvo::OffGadget, "OffGadget",
                                 IntuitionNatives::off_gadget, 3, {Reg::A0, Reg::A1, Reg::A2},
                                 false, 0, true};
constexpr FunctionDef kActivateGadget{intuition_lvo::ActivateGadget, "ActivateGadget",
                                      IntuitionNatives::activate_gadget, 3,
                                      {Reg::A0, Reg::A1, Reg::A2}, false, 0, true};
constexpr FunctionDef kDrawImage{intuition_lvo::DrawImage, "DrawImage",
                                 IntuitionNatives::draw_image, 4,
                                 {Reg::A0, Reg::A1, Reg::D0, Reg::D1}, false, 0, false};
constexpr FunctionDef kDrawImageState{intuition_lvo::DrawImageState, "DrawImageState",
                                      IntuitionNatives::draw_image_state, 6,
                                      {Reg::A0, Reg::A1, Reg::D0, Reg::D1, Reg::D2, Reg::A2},
                                      false, 0, false};
constexpr FunctionDef kEraseImage{intuition_lvo::EraseImage, "EraseImage",
                                  IntuitionNatives::erase_image, 4,
                                  {Reg::A0, Reg::A1, Reg::D0, Reg::D1}, false, 0, false};
constexpr FunctionDef kReportMouse{intuition_lvo::ReportMouse, "ReportMouse",
                                   IntuitionNatives::report_mouse, 2, {Reg::D0, Reg::A0},
                                   false, 0, false};
constexpr FunctionDef kHelpControl{intuition_lvo::HelpControl, "HelpControl",
                                   IntuitionNatives::help_control, 2, {Reg::A0, Reg::D0},
                                   false, 0, true};
constexpr FunctionDef kSetMenuStrip{intuition_lvo::SetMenuStrip, "SetMenuStrip",
                                    IntuitionNatives::set_menu_strip, 2, {Reg::A0, Reg::A1},
                                    false, 0, true};
constexpr FunctionDef kClearMenuStrip{intuition_lvo::ClearMenuStrip, "ClearMenuStrip",
                                      IntuitionNatives::clear_menu_strip, 1, {Reg::A0}, false,
                                      0, true};
constexpr FunctionDef kGetScreenDrawInfo{intuition_lvo::GetScreenDrawInfo, "GetScreenDrawInfo",
                                         IntuitionNatives::get_screen_draw_info, 1, {Reg::A0},
                                         false, 0, false};
constexpr FunctionDef kMoveWindow{intuition_lvo::MoveWindow, "MoveWindow",
                                  IntuitionNatives::move_window, 3, {Reg::A0, Reg::D0, Reg::D1},
                                  false, 0, false};
constexpr FunctionDef kSizeWindow{intuition_lvo::SizeWindow, "SizeWindow",
                                  IntuitionNatives::size_window, 3, {Reg::A0, Reg::D0, Reg::D1},
                                  false, 0, false};
constexpr FunctionDef kChangeWindowBox{intuition_lvo::ChangeWindowBox, "ChangeWindowBox",
                                       IntuitionNatives::change_window_box, 5,
                                       {Reg::A0, Reg::D0, Reg::D1, Reg::D2, Reg::D3}, false, 0,
                                       false};
constexpr FunctionDef kZipWindow{intuition_lvo::ZipWindow, "ZipWindow",
                                 IntuitionNatives::zip_window, 1, {Reg::A0}, false, 0, false};

// The BOOPSI gates, in the order of Boopsi::Gate.
constexpr FunctionDef kNewObjectA{intuition_lvo::NewObjectA, "NewObjectA",
                                  IntuitionNatives::new_object, 3,
                                  {Reg::A0, Reg::A1, Reg::A2}, false, 0, false};
constexpr FunctionDef kDisposeObject{intuition_lvo::DisposeObject, "DisposeObject",
                                     IntuitionNatives::dispose_object, 1, {Reg::A0}, false, 0,
                                     false};
constexpr FunctionDef kSetAttrsA{intuition_lvo::SetAttrsA, "SetAttrsA",
                                 IntuitionNatives::set_attrs, 2, {Reg::A0, Reg::A1}, false, 0,
                                 false};
constexpr FunctionDef kGetAttr{intuition_lvo::GetAttr, "GetAttr",
                               IntuitionNatives::get_attr, 3, {Reg::D0, Reg::A0, Reg::A1}, false,
                               0, false};
constexpr FunctionDef kNextObject{intuition_lvo::NextObject, "NextObject",
                                  IntuitionNatives::next_object, 1, {Reg::A0}, false, 0, true};
constexpr FunctionDef kMakeClass{intuition_lvo::MakeClass, "MakeClass",
                                 IntuitionNatives::make_class, 5,
                                 {Reg::A0, Reg::A1, Reg::A2, Reg::D0, Reg::D1}, false, 0,
                                 false};
constexpr FunctionDef kAddClass{intuition_lvo::AddClass, "AddClass",
                                IntuitionNatives::add_class, 1, {Reg::A0}, false, 0, true};
constexpr FunctionDef kRemoveClass{intuition_lvo::RemoveClass, "RemoveClass",
                                   IntuitionNatives::remove_class, 1, {Reg::A0}, false, 0, true};
constexpr FunctionDef kFreeClass{intuition_lvo::FreeClass, "FreeClass",
                                 IntuitionNatives::free_class, 1, {Reg::A0}, false, 0, false};

constexpr const FunctionDef* kBoopsiGates[] = {
    &kNewObjectA,  &kDisposeObject, &kSetAttrsA, &kGetAttr,   &kNextObject,
    &kMakeClass,   &kAddClass,      &kRemoveClass, &kFreeClass,
};

namespace {

struct IntuitionFunction {
    u32 lvo;
    m68k::NativeFn fn;
    const char* name;
};

constexpr IntuitionFunction kIntuitionFunctions[] = {
    {intuition_lvo::IntuiTextLength, IntuitionNatives::intui_text_length, "IntuiTextLength"},
    {intuition_lvo::InitRequester, IntuitionNatives::init_requester, "InitRequester"},
    {intuition_lvo::DoubleClick, IntuitionNatives::double_click, "DoubleClick"},
    {intuition_lvo::CurrentTime, IntuitionNatives::current_time, "CurrentTime"},
    {intuition_lvo::OnMenu, IntuitionNatives::on_menu, "OnMenu"},
    {intuition_lvo::OffMenu, IntuitionNatives::off_menu, "OffMenu"},
    {intuition_lvo::ReportMouse, IntuitionNatives::report_mouse, "ReportMouse"},
    {intuition_lvo::HelpControl, IntuitionNatives::help_control, "HelpControl"},
    {intuition_lvo::GetDefPrefs, IntuitionNatives::get_def_prefs, "GetDefPrefs"},
    {intuition_lvo::GetPrefs, IntuitionNatives::get_prefs, "GetPrefs"},
    {intuition_lvo::SetPrefs, IntuitionNatives::set_prefs, "SetPrefs"},
    {intuition_lvo::SetIPrefs, IntuitionNatives::set_iprefs, "SetIPrefs"},
    {intuition_lvo::PubScreenStatus, IntuitionNatives::pub_screen_status, "PubScreenStatus"},
    {intuition_lvo::ScrollWindowRaster, IntuitionNatives::scroll_window_raster,
     "ScrollWindowRaster"},
    {intuition_lvo::ActivateGadget, IntuitionNatives::activate_gadget, "ActivateGadget"},
    {intuition_lvo::ClearPointer, IntuitionNatives::clear_pointer, "ClearPointer"},
    {intuition_lvo::SetPointer, IntuitionNatives::set_pointer, "SetPointer"},
    {intuition_lvo::SetWindowPointerA, IntuitionNatives::set_window_pointer, "SetWindowPointerA"},
    {intuition_lvo::Request, IntuitionNatives::request, "Request"},
    {intuition_lvo::EndRequest, IntuitionNatives::end_request, "EndRequest"},
    {intuition_lvo::DrawBorder, IntuitionNatives::draw_border, "DrawBorder"},
    {intuition_lvo::PrintIText, IntuitionNatives::print_itext, "PrintIText"},
    {intuition_lvo::NewObjectA, IntuitionNatives::new_object, "NewObjectA"},
    {intuition_lvo::DisposeObject, IntuitionNatives::dispose_object, "DisposeObject"},
    {intuition_lvo::SetAttrsA, IntuitionNatives::set_attrs, "SetAttrsA"},
    {intuition_lvo::GetAttr, IntuitionNatives::get_attr, "GetAttr"},
    {intuition_lvo::SetGadgetAttrsA, IntuitionNatives::set_gadget_attrs, "SetGadgetAttrsA"},
    {intuition_lvo::NextObject, IntuitionNatives::next_object, "NextObject"},
    {intuition_lvo::MakeClass, IntuitionNatives::make_class, "MakeClass"},
    {intuition_lvo::AddClass, IntuitionNatives::add_class, "AddClass"},
    {intuition_lvo::RemoveClass, IntuitionNatives::remove_class, "RemoveClass"},
    {intuition_lvo::FreeClass, IntuitionNatives::free_class, "FreeClass"},
    {intuition_lvo::DoGadgetMethodA, IntuitionNatives::do_gadget_method, "DoGadgetMethodA"},
    {intuition_lvo::ObtainGIRPort, IntuitionNatives::obtain_gi_rport, "ObtainGIRPort"},
    {intuition_lvo::ReleaseGIRPort, IntuitionNatives::release_gi_rport, "ReleaseGIRPort"},
    {intuition_lvo::GadgetMouse, IntuitionNatives::gadget_mouse, "GadgetMouse"},
    {intuition_lvo::AddGadget, IntuitionNatives::add_gadget, "AddGadget"},
    {intuition_lvo::DrawImage, IntuitionNatives::draw_image, "DrawImage"},
    {intuition_lvo::PointInImage, IntuitionNatives::point_in_image, "PointInImage"},
    {intuition_lvo::EraseImage, IntuitionNatives::erase_image, "EraseImage"},
    {intuition_lvo::DrawImageState, IntuitionNatives::draw_image_state, "DrawImageState"},
    {intuition_lvo::CloseScreen, IntuitionNatives::close_screen, "CloseScreen"},
    {intuition_lvo::CloseWorkBench, IntuitionNatives::close_workbench, "CloseWorkBench"},
    {intuition_lvo::CloseWindow, IntuitionNatives::close_window, "CloseWindow"},
    {intuition_lvo::ModifyIDCMP, IntuitionNatives::modify_idcmp, "ModifyIDCMP"},
    {intuition_lvo::ModifyProp, IntuitionNatives::modify_prop, "ModifyProp"},
    {intuition_lvo::OffGadget, IntuitionNatives::off_gadget, "OffGadget"},
    {intuition_lvo::OnGadget, IntuitionNatives::on_gadget, "OnGadget"},
    {intuition_lvo::OpenScreen, IntuitionNatives::open_screen, "OpenScreen"},
    {intuition_lvo::AllocScreenBuffer, IntuitionNatives::alloc_screen_buffer,
     "AllocScreenBuffer"},
    {intuition_lvo::FreeScreenBuffer, IntuitionNatives::free_screen_buffer,
     "FreeScreenBuffer"},
    {intuition_lvo::ChangeScreenBuffer, IntuitionNatives::change_screen_buffer,
     "ChangeScreenBuffer"},
    {intuition_lvo::OpenWindow, IntuitionNatives::open_window, "OpenWindow"},
    {intuition_lvo::OpenWorkBench, IntuitionNatives::open_workbench, "OpenWorkBench"},
    {intuition_lvo::RefreshGadgets, IntuitionNatives::refresh_gadgets, "RefreshGadgets"},
    {intuition_lvo::RemoveGadget, IntuitionNatives::remove_gadget, "RemoveGadget"},
    {intuition_lvo::ScreenToBack, IntuitionNatives::screen_to_back, "ScreenToBack"},
    {intuition_lvo::DisplayBeep, IntuitionNatives::display_beep, "DisplayBeep"},
    {intuition_lvo::DisplayAlert, IntuitionNatives::display_alert, "DisplayAlert"},
    {intuition_lvo::TimedDisplayAlert, IntuitionNatives::timed_display_alert,
     "TimedDisplayAlert"},
    {intuition_lvo::ShowTitle, IntuitionNatives::show_title, "ShowTitle"},
    {intuition_lvo::ViewAddress, IntuitionNatives::view_address, "ViewAddress"},
    {intuition_lvo::ViewPortAddress, IntuitionNatives::view_port_address, "ViewPortAddress"},
    {intuition_lvo::ActivateWindow, IntuitionNatives::activate_window, "ActivateWindow"},
    {intuition_lvo::MakeScreen, IntuitionNatives::make_screen, "MakeScreen"},
    {intuition_lvo::RemakeDisplay, IntuitionNatives::remake_display, "RemakeDisplay"},
    {intuition_lvo::RethinkDisplay, IntuitionNatives::rethink_display, "RethinkDisplay"},
    {intuition_lvo::ScreenToFront, IntuitionNatives::screen_to_front, "ScreenToFront"},
    {intuition_lvo::MoveScreen, IntuitionNatives::move_screen, "MoveScreen"},
    {intuition_lvo::ScreenPosition, IntuitionNatives::screen_position, "ScreenPosition"},
    {intuition_lvo::ScreenDepth, IntuitionNatives::screen_depth, "ScreenDepth"},
    {intuition_lvo::WBenchToFront, IntuitionNatives::wbench_to_front, "WBenchToFront"},
    {intuition_lvo::WBenchToBack, IntuitionNatives::wbench_to_back, "WBenchToBack"},
    {intuition_lvo::SetWindowTitles, IntuitionNatives::set_window_titles, "SetWindowTitles"},
    {intuition_lvo::RefreshWindowFrame, IntuitionNatives::refresh_window_frame,
     "RefreshWindowFrame"},
    {intuition_lvo::WindowToBack, IntuitionNatives::window_to_back, "WindowToBack"},
    {intuition_lvo::WindowToFront, IntuitionNatives::window_to_front, "WindowToFront"},
    {intuition_lvo::WindowLimits, IntuitionNatives::window_limits, "WindowLimits"},
    {intuition_lvo::MoveWindow, IntuitionNatives::move_window, "MoveWindow"},
    {intuition_lvo::SizeWindow, IntuitionNatives::size_window, "SizeWindow"},
    {intuition_lvo::MoveWindowInFrontOf, IntuitionNatives::move_window_in_front_of,
     "MoveWindowInFrontOf"},
    {intuition_lvo::ChangeWindowBox, IntuitionNatives::change_window_box, "ChangeWindowBox"},
    {intuition_lvo::SetEditHook, IntuitionNatives::set_edit_hook, "SetEditHook"},
    {intuition_lvo::SetMouseQueue, IntuitionNatives::set_mouse_queue, "SetMouseQueue"},
    {intuition_lvo::ZipWindow, IntuitionNatives::zip_window, "ZipWindow"},
    {intuition_lvo::LockIBase, IntuitionNatives::lock_i_base, "LockIBase"},
    {intuition_lvo::UnlockIBase, IntuitionNatives::unlock_i_base, "UnlockIBase"},
    {intuition_lvo::GetScreenData, IntuitionNatives::get_screen_data, "GetScreenData"},
    {intuition_lvo::RefreshGList, IntuitionNatives::refresh_glist, "RefreshGList"},
    {intuition_lvo::AddGList, IntuitionNatives::add_glist, "AddGList"},
    {intuition_lvo::RemoveGList, IntuitionNatives::remove_glist, "RemoveGList"},
    {intuition_lvo::NewModifyProp, IntuitionNatives::new_modify_prop, "NewModifyProp"},
    {intuition_lvo::QueryOverscan, IntuitionNatives::query_overscan, "QueryOverscan"},
    {intuition_lvo::LockPubScreen, IntuitionNatives::lock_pub_screen, "LockPubScreen"},
    {intuition_lvo::SetDMRequest, IntuitionNatives::set_dm_request, "SetDMRequest"},
    {intuition_lvo::LendMenus, IntuitionNatives::lend_menus, "LendMenus"},
    {intuition_lvo::SetMenuStrip, IntuitionNatives::set_menu_strip, "SetMenuStrip"},
    {intuition_lvo::ResetMenuStrip, IntuitionNatives::set_menu_strip, "ResetMenuStrip"},
    {intuition_lvo::ClearDMRequest, IntuitionNatives::clear_dm_request, "ClearDMRequest"},
    {intuition_lvo::ClearMenuStrip, IntuitionNatives::clear_menu_strip, "ClearMenuStrip"},
    {intuition_lvo::ItemAddress, IntuitionNatives::item_address, "ItemAddress"},
    {intuition_lvo::BeginRefresh, IntuitionNatives::begin_refresh, "BeginRefresh"},
    {intuition_lvo::BuildSysRequest, IntuitionNatives::build_sys_request, "BuildSysRequest"},
    {intuition_lvo::EndRefresh, IntuitionNatives::end_refresh, "EndRefresh"},
    {intuition_lvo::FreeSysRequest, IntuitionNatives::free_sys_request, "FreeSysRequest"},
    {intuition_lvo::AllocRemember, IntuitionNatives::alloc_remember, "AllocRemember"},
    {intuition_lvo::FreeRemember, IntuitionNatives::free_remember, "FreeRemember"},
    {intuition_lvo::EasyRequestArgs, IntuitionNatives::easy_request_args, "EasyRequestArgs"},
    {intuition_lvo::BuildEasyRequestArgs, IntuitionNatives::build_easy_request_args,
     "BuildEasyRequestArgs"},
    {intuition_lvo::SysReqHandler, IntuitionNatives::sys_req_handler, "SysReqHandler"},
    {intuition_lvo::AutoRequest, IntuitionNatives::auto_request, "AutoRequest"},
    {intuition_lvo::GetScreenDrawInfo, IntuitionNatives::get_screen_draw_info,
     "GetScreenDrawInfo"},
    {intuition_lvo::FreeScreenDrawInfo, IntuitionNatives::free_screen_draw_info,
     "FreeScreenDrawInfo"},
    {intuition_lvo::UnlockPubScreen, IntuitionNatives::unlock_pub_screen, "UnlockPubScreen"},
    {intuition_lvo::LockPubScreenList, IntuitionNatives::lock_pub_screen_list,
     "LockPubScreenList"},
    {intuition_lvo::UnlockPubScreenList, IntuitionNatives::unlock_pub_screen_list,
     "UnlockPubScreenList"},
    {intuition_lvo::NextPubScreen, IntuitionNatives::next_pub_screen, "NextPubScreen"},
    {intuition_lvo::SetPubScreenModes, IntuitionNatives::set_pub_screen_modes,
     "SetPubScreenModes"},
    {intuition_lvo::GetDefaultPubScreen, IntuitionNatives::get_default_pub_screen,
     "GetDefaultPubScreen"},
    {intuition_lvo::SetDefaultPubScreen, IntuitionNatives::set_default_pub_screen,
     "SetDefaultPubScreen"},
    {intuition_lvo::OpenWindowTagList, IntuitionNatives::open_window_tag_list,
     "OpenWindowTagList"},
    {intuition_lvo::OpenScreenTagList, IntuitionNatives::open_screen_tag_list,
     "OpenScreenTagList"},
};

}

Rect Intuition::close_box_rect(i32 left, i32 top, const chrome::Metrics& metrics) {
    const Rect box = chrome::close_button_box(metrics);
    return Rect{left + box.x0, top + box.y0, left + box.x1, top + box.y1};
}

Rect Intuition::depth_box_rect(i32 left, i32 top, i32 width, const chrome::Metrics& metrics) {
    const Rect box = chrome::depth_button_box(width, metrics);
    return Rect{left + box.x0, top + box.y0, left + box.x1, top + box.y1};
}

Rect Intuition::zoom_box_rect(i32 left, i32 top, i32 width, u32 flags,
                              const chrome::Metrics& metrics) {
    const Rect box = chrome::zoom_button_box(width, flags, metrics);
    return Rect{left + box.x0, top + box.y0, left + box.x1, top + box.y1};
}

Rect Intuition::screen_depth_box_rect(i32 width, const chrome::Metrics& metrics) {
    const Rect box = chrome::depth_button_box(width, metrics);
    return Rect{box.x0, 0, width - 1, metrics.bar_height()};
}

Rect Intuition::size_box_rect(i32 left, i32 top, i32 width, i32 height, u32 flags) {
    const i32 right = left + width - 1;
    const i32 bottom = top + height - 1;
    const i32 y0 = (flags & ndk::WFLG_SIZEBBOTTOM) != 0 ? bottom - 8 : bottom - 10;
    return Rect{right - 10, y0, right - 1, bottom - 1};
}

bool Intuition::init(Machine& m, Exec& exec, Graphics& graphics, DisplayState& display) {
    machine_ = &m;
    exec_ = &exec;
    graphics_ = &graphics;
    display_ = &display;
    graphics.set_text_backdrop(&Intuition::bar_behind_text, this);
    graphics.set_vp_bitmap_shown(&Intuition::on_vp_bitmap, this);
    graphics.set_own_view_shown(
        [](void* ctx) { static_cast<Intuition*>(ctx)->publish_view(); }, this);
    graphics.set_pointer_sprite(
        [](void* ctx, u32 data, u32 height) {
            static_cast<Intuition*>(ctx)->show_sprite_as_pointer(data, height);
        },
        this);
    exec.set_view_program_gone(&Intuition::view_program_gone, this);
    display.palette.ctx = this;
    display.palette.colormap_of = [](void* ctx, u32 bitmap) {
        return static_cast<const Intuition*>(ctx)->colormap_of_bitmap(bitmap);
    };
    clock_ = nullptr;
    base_ = 0;
    front_ = 0;
    default_screen_ = 0;
    screen_font_ = 0;
    screen_font_attr_ = 0;
    workbench_hooks_ = WorkbenchHooks{};
    workbench_redraw_ = nullptr;
    workbench_redraw_ctx_ = nullptr;
    workbench_retheme_ = nullptr;
    workbench_retheme_ctx_ = nullptr;
    screen_redraw_ = nullptr;
    screen_redraw_ctx_ = nullptr;
    workbench_closed_ = false;
    workbench_task_ = 0;
    workbench_hook_caller_ = 0;
    pub_screen_list_ = 0;
    pub_screens_.clear();
    pub_default_ = 0;
    pub_modes_ = 0;
    reply_port_ = 0;
    active_window_ = 0;
    pressed_gadget_window_ = 0;
    pressed_gadget_screen_ = 0;
    pressed_gadget_ = GadgetKind::None;
    bar_button_lit_ = false;
    drag_ = Drag::None;
    drag_window_ = 0;
    drag_screen_ = 0;
    drag_gadget_ = 0;
    icon_drag_ = IconDrag{};
    drag_box_ = DragBox{};
    menu_.active = false;
    menu_.screen = 0;
    menu_.window = 0;
    menu_.strip = 0;
    menu_.title = menu_layout::kNoTitle;
    menu_.item = -1;
    menu_.sub = -1;
    menu_.sub_hover = false;
    menu_.title_count = 0;
    menu_.item_count = 0;
    menu_.sub_count = 0;
    menu_.overlay = Rect{0, 0, -1, -1};
    mouse_x_ = 0;
    mouse_y_ = 0;
    view_x_ = 0;
    view_y_ = 0;
    menu_press_window_ = 0;
    menu_press_us_ = 0;
    dm_press_ = false;
    input_screen_ = 0;
    dropped_messages_ = 0;
    input_head_ = 0;
    input_count_ = 0;
    input_depth_ = 0;
    input_task_ = 0;
    input_stack_top_ = 0;
    custom_ = ActiveCustom{};
    string_ = ActiveString{};
    batches_.clear();
    changes_.clear();
    making_.clear();
    change_serial_ = 0;
    activations_ = 0;
    running_change_ = 0;
    running_task_ = 0;
    running_changes_ = false;
    removing_ = 0;
    visits_.clear();
    refreshes_.clear();
    ibase_lock_ = 0;
    pub_list_lock_ = 0;
    menu_lock_ = 0;
    menu_locked_ = false;
    command_down_ = kNoCommandKey;
    display.front_screen = 0;
    display.shown_count = 0;
    set_front_mode(display, kInvalidModeId);
    display.palette_dirty = false;
    screens_.clear();
    windows_.clear();
    messages_.clear();
    screen_records_.clear();
    window_records_.clear();
    exec.set_free_guard(&Intuition::keeps_plane_memory, this);
    requesters_.clear();
    alert_ = Alert{};
    alert_release_ = 0;
    gadget_hooks_.clear();
    gadget_infos_.clear();
    blocks_.clear();
    for (bool& set : palette_prefs_set_) {
        set = false;
    }
    for (u32& rgb : palette_prefs_) {
        rgb = 0;
    }
    for (PenPrefs& prefs : pen_prefs_) {
        prefs = PenPrefs{};
    }
    wb_mode_ = ScreenModePrefs{};
    wb_mode_sent_ = false;
    pointer_shapes_[0] = kDefaultPointerShape;
    pointer_shapes_[1] = kBusyPointerShape;
    for (u32& bitmap : pointer_bitmaps_) {
        bitmap = 0;
    }
    window_pointers_.clear();
    pending_pointers_.clear();
    display.pointer = nullptr;
    for (bool& seen : unhandled_gadget_types_) {
        seen = false;
    }
    for (NativeVector& v : vectors_) {
        v = NativeVector{nullptr, nullptr};
    }
    for (FunctionSlot& s : slots_) {
        s = FunctionSlot{};
    }
    for (const IntuitionFunction& f : kIntuitionFunctions) {
        vectors_[f.lvo / ndk::LIB_VECTSIZE - 1] = NativeVector{f.fn, f.name};
    }
    const u32 reply_port = exec.create_port();
    if (reply_port == 0) {
        return false;
    }
    const u32 base = exec.make_native_library(kIntuitionName, kHombreLibVersion, vectors_, kVectors,
                                              this, kIntuitionBaseBytes, slots_);
    if (base == 0) {
        exec.delete_port(reply_port);
        return false;
    }
    reply_port_ = reply_port;
    {
        const InternalCall system(exec);
        ibase_lock_ = exec.alloc_mem(ndk::SS_SIZE, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
        pub_list_lock_ = exec.alloc_mem(ndk::SS_SIZE, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
        menu_lock_ = exec.alloc_mem(ndk::SS_SIZE, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
        pub_screen_list_ = exec.alloc_mem(kPubListBytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    }
    if (ibase_lock_ == 0 || pub_list_lock_ == 0 || menu_lock_ == 0 || pub_screen_list_ == 0 ||
        !exec.add_program_end_hook(program_ended, this)) {
        return false;
    }
    write_pub_list();
    exec.watch_semaphore(ibase_lock_);
    exec.watch_semaphore(pub_list_lock_);
    exec.watch_semaphore(menu_lock_);
    exec.set_task_end_hook(task_ended, this);
    exec.set_reply_handler(reply_port_, reply_message, this);
    display.damage = DamageSink{on_damage, this};
    boopsi_.set_gate_context(exec, base, slots_, kBoopsiGates);
    if (!boopsi_.init(m, exec)) {
        return false;
    }
    boopsi_.set_idcmp_update_hook(notify_idcmp_update, this);
    boopsi_.set_sys_image_renderer(draw_sys_image, this);
    boopsi_.set_own_pens_test(has_own_pens);
    if (boopsi_.make_native_class("buttongclass", boopsi_.gadget_class(), 0, button_class,
                                  this) == 0 ||
        boopsi_.make_native_class("propgclass", boopsi_.gadget_class(), kPropClassBytes,
                                  prop_class, this) == 0 ||
        boopsi_.make_native_class("strgclass", boopsi_.gadget_class(), kStrgClassBytes,
                                  strg_class, this) == 0 ||
        boopsi_.make_native_class("frameiclass", boopsi_.find_class_named("imageclass"),
                                  kFrameClassBytes, frame_class, this) == 0) {
        return false;
    }
    strg_class_ = boopsi_.find_class_named("strgclass");
    // Intuition's own editing hook, which SetEditHook gives back and puts
    // back. A hook is called as a class is, through its h_Entry, so the one
    // Intuition keeps is a class of its own whose dispatcher does the
    // editing; a program's hook is 68000 code behind the same h_Entry.
    default_edit_hook_ =
        boopsi_.make_native_class("intuition edit hook", 0, 0, default_edit_hook, this);
    if (default_edit_hook_ == 0) {
        return false;
    }
    edit_hook_ = default_edit_hook_;
    base_ = base;
    // The screens' View, at the place InitView gives one.
    Bus b(m);
    b.w32(default_edit_hook_ + ndk::h_Data, base);
    b.w16(base + kViewLordAt + ndk::v_DyOffset, kViewLordDy);
    b.w16(base + kViewLordAt + ndk::v_DxOffset, kViewLordDx);
    graphics.set_system_view(base + kViewLordAt);
    return b.ok();
}

// The fields of the IntuitionBase past the Library node: ViewLord (a View)
// at 34, then ActiveWindow, ActiveScreen and FirstScreen, and further on
// MouseY and MouseX.
void Intuition::sync_base() {
    if (machine_ == nullptr || base_ == 0) {
        return;
    }
    Bus b(*machine_);
    u32 active_screen = front_;
    if (active_window_ != 0 && window_open(active_window_)) {
        const u32 screen = b.r32(active_window_ + ndk::wd_WScreen);
        if (b.ok() && screen != 0) {
            active_screen = screen;
        }
    }
    b.w32(base_ + kViewLordAt, front_ != 0 ? front_ + ndk::sc_ViewPort : 0);
    b.w32(base_ + kActiveWindowAt, active_window_ != 0 && window_open(active_window_)
                                       ? active_window_
                                       : 0);
    b.w32(base_ + kActiveScreenAt, active_screen);
    b.w32(base_ + kFirstScreenAt, front_);
    b.w16(base_ + kMouseYAt, static_cast<u32>(view_y_));
    b.w16(base_ + kMouseXAt, static_cast<u32>(view_x_));
}

void Intuition::begin_batch() {
    const u32 task = exec_ != nullptr ? exec_->this_task() : 0;
    for (Batch& batch : batches_) {
        if (batch.task == task) {
            ++batch.depth;
            return;
        }
    }
    batches_.push_back(Batch{task, 1});
}

bool Intuition::batching() const {
    const u32 task = exec_ != nullptr ? exec_->this_task() : 0;
    return std::any_of(batches_.begin(), batches_.end(),
                       [task](const Batch& batch) { return batch.task == task; });
}

void Intuition::flush_palette() {
    if (display_ == nullptr || !display_->palette_dirty || machine_ == nullptr || batching()) {
        return;
    }
    display_->palette_dirty = false;
    const u32 screen = display_->front_screen;
    if (screen == 0) {
        return;
    }
    const ScreenRecord* srec = find_screen_record(screen);
    if (srec != nullptr) {
        if (chrome::style_for_depth(srec->depth) == chrome::Style::Modern) {
            compose(screen, Rect{0, 0, static_cast<i32>(srec->width) - 1,
                                 static_cast<i32>(srec->height) - 1});
        } else {
            refresh_screen(screen);
        }
        return;
    }
    Bus b(*machine_);
    const u32 width = b.r16(screen + ndk::sc_Width);
    const u32 height = b.r16(screen + ndk::sc_Height);
    if (b.ok() && width > 0 && height > 0) {
        refresh_full(*display_, *machine_, screen, width, height);
    }
}

void Intuition::set_workbench_hooks(const WorkbenchHooks& hooks) {
    workbench_hooks_ = hooks;
    workbench_task_ = exec_ != nullptr ? exec_->this_task() : 0;
}

void Intuition::set_workbench_redraw(WorkbenchRedraw redraw, void* ctx) {
    workbench_redraw_ = redraw;
    workbench_redraw_ctx_ = ctx;
}

void Intuition::set_workbench_retheme(WorkbenchRetheme retheme, void* ctx) {
    workbench_retheme_ = retheme;
    workbench_retheme_ctx_ = ctx;
}

void Intuition::set_screen_redraw(ScreenRedraw redraw, void* ctx) {
    screen_redraw_ = redraw;
    screen_redraw_ctx_ = ctx;
}

void Intuition::set_default_screen(u32 screen) {
    const u32 before = std::exchange(default_screen_, screen);
    if (screen == 0) {
        return;
    }
    name_workbench(before, screen);
    ScreenRecord* rec = find_screen_record(screen);
    if (rec == nullptr) {
        return;
    }
    // The system's own, whichever program had it opened.
    rec->program = 0;
    Bus b(*machine_);
    b.w16(screen + ndk::sc_Flags,
          (b.r16(screen + ndk::sc_Flags) & ~ndk::SCREENTYPE) | ndk::WBENCHSCREEN);
    publish_view();
    apply_font_prefs(screen);
    apply_palette_prefs(*rec);
    apply_pen_prefs(screen);
    update_chrome_palette(screen);
    flush_palette();
    publish_pens();
}

void Intuition::apply_pen_prefs(u32 screen) {
    ScreenRecord* rec = find_screen_record(screen);
    if (rec == nullptr || rec->draw_info == 0 || machine_ == nullptr) {
        return;
    }
    const u16* pens = pen_prefs_for(rec->depth);
    if (pens == nullptr) {
        return;
    }
    Bus b(*machine_);
    for (u32 i = 0; i < kDriPenCount; ++i) {
        b.w16(rec->draw_info + kDrawInfoPensAt + i * 2, pens[i]);
    }
    if (default_candidate(screen)) {
        update_chrome_palette(screen);
    }
    publish_pens();
}

bool Intuition::default_candidate(u32 screen) const {
    return screen == default_screen_ || (default_screen_ == 0 && screen == front_);
}

void Intuition::end_batch() {
    const u32 task = exec_ != nullptr ? exec_->this_task() : 0;
    const auto batch = std::find_if(batches_.begin(), batches_.end(),
                                    [task](const Batch& b) { return b.task == task; });
    if (batch == batches_.end() || --batch->depth != 0) {
        return;
    }
    batches_.erase(batch);
    if (display_ != nullptr && display_->palette_dirty) {
        ScreenRecord* front = find_screen_record(display_->front_screen);
        if (front != nullptr &&
            (chrome::style_for_depth(front->depth) == chrome::Style::Modern ||
             (front->pending.x0 <= front->pending.x1 &&
              front->pending.y0 <= front->pending.y1))) {
            display_->palette_dirty = false;
            front->pending = Rect{0, 0, static_cast<i32>(front->width) - 1,
                                  static_cast<i32>(front->height) - 1};
        }
    }
    for (ScreenRecord& srec : screen_records_) {
        if (srec.pending.x0 <= srec.pending.x1 && srec.pending.y0 <= srec.pending.y1) {
            const Rect r = srec.pending;
            srec.pending = Rect{0, 0, -1, -1};
            compose(srec.addr, r);
        }
    }
    flush_palette();
}

u32 Intuition::open_screen(u32 new_screen, u32 tags) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::OpenScreenTagList)];
    if (exec_ != nullptr && exec_->patched(s)) {
        LockSet locks(*exec_);
        lock_for_patch(locks, [&](LockSet& set) { set.add(ibase_lock_); });
        const CallResult c = exec_->call_patched(
            s, kOpenScreenTagList, base_, args_of<kOpenScreenTagList>(new_screen, tags));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return open_screen_body(new_screen, tags);
}

bool Intuition::close_screen(u32 screen) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::CloseScreen)];
    if (exec_ != nullptr && exec_->patched(s)) {
        LockSet locks(*exec_);
        lock_for_patch(locks, [&](LockSet& set) { closing_locks(set, screen); });
        const CallResult c = exec_->call_patched(s, kCloseScreen, base_,
                                                 args_of<kCloseScreen>(screen));
        if (c.state != CallState::Refused) {
            return c.d0 != 0;
        }
    }
    return close_screen_body(screen);
}

void Intuition::move_screen(u32 screen, i32 dx, i32 dy) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::MoveScreen)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kMoveScreen, base_, args_of<kMoveScreen>(screen, dx, dy)).state !=
            CallState::Refused) {
        return;
    }
    move_screen_body(screen, dx, dy);
}

void Intuition::screen_to_front(u32 screen) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::ScreenToFront)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kScreenToFront, base_, args_of<kScreenToFront>(screen)).state !=
            CallState::Refused) {
        return;
    }
    screen_to_front_body(screen);
}

u32 Intuition::open_window(u32 new_window, u32 tags, bool copy_title) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::OpenWindowTagList)];
    if (exec_ != nullptr && exec_->patched(s)) {
        Bus b(*machine_);
        WindowArgs a;
        read_new_window(b, new_window, a);
        read_window_tags(b, tags, a);
        LockSet locks(*exec_);
        lock_for_patch(locks, [&](LockSet& set) {
            opening_locks(set, IntuitionNatives::asked_screen(*this, a), a.flags);
        });
        const CallResult c = exec_->call_patched(
            s, kOpenWindowTagList, base_, args_of<kOpenWindowTagList>(new_window, tags));
        if (c.state != CallState::Refused) {
            if (copy_title && c.d0 != 0) {
                keep_title_copy(c.d0, 0);
            }
            return c.d0;
        }
    }
    return open_window_body(new_window, tags, copy_title);
}

void Intuition::close_window(u32 window) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::CloseWindow)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kCloseWindow, base_, args_of<kCloseWindow>(window)).state !=
            CallState::Refused) {
        return;
    }
    close_window_body(window);
}

u32 Intuition::build_easy_request(u32 window, u32 easy_struct, u32 idcmp, u32 args) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::BuildEasyRequestArgs)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kBuildEasyRequestArgs, base_,
            args_of<kBuildEasyRequestArgs>(window, easy_struct, idcmp, args));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return build_easy_request_body(window, easy_struct, idcmp, args);
}

i32 Intuition::sys_req_handler(u32 window, u32 idcmp_ptr, bool wait) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::SysReqHandler)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kSysReqHandler, base_, args_of<kSysReqHandler>(window, idcmp_ptr, wait));
        if (c.state != CallState::Refused) {
            return static_cast<i32>(c.d0);
        }
    }
    return sys_req_handler_body(window, idcmp_ptr, wait);
}

void Intuition::free_sys_request(u32 window) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::FreeSysRequest)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kFreeSysRequest, base_, args_of<kFreeSysRequest>(window)).state !=
            CallState::Refused) {
        return;
    }
    free_sys_request_body(window);
}

i32 Intuition::easy_request(u32 window, u32 easy_struct, u32 idcmp_ptr, u32 args) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::EasyRequestArgs)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kEasyRequestArgs, base_,
            args_of<kEasyRequestArgs>(window, easy_struct, idcmp_ptr, args));
        if (c.state != CallState::Refused) {
            return static_cast<i32>(c.d0);
        }
    }
    return easy_request_body(window, easy_struct, idcmp_ptr, args);
}

bool Intuition::auto_request(u32 window, u32 body, u32 pos_text, u32 neg_text, u32 pos_flags,
                             u32 neg_flags, i32 width, i32 height) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::AutoRequest)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kAutoRequest, base_,
            args_of<kAutoRequest>(window, body, pos_text, neg_text, pos_flags, neg_flags, width,
                                  height));
        if (c.state != CallState::Refused) {
            return c.d0 != 0;
        }
    }
    return auto_request_body(window, body, pos_text, neg_text, pos_flags, neg_flags, width,
                             height);
}

void Intuition::set_menu_strip(u32 window, u32 menu) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::SetMenuStrip)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kSetMenuStrip, base_, args_of<kSetMenuStrip>(window, menu)).state !=
            CallState::Refused) {
        return;
    }
    set_menu_strip_body(window, menu);
}

void Intuition::clear_menu_strip(u32 window) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::ClearMenuStrip)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kClearMenuStrip, base_, args_of<kClearMenuStrip>(window)).state !=
            CallState::Refused) {
        return;
    }
    clear_menu_strip_body(window);
}

bool Intuition::modify_idcmp(u32 window, u32 flags) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::ModifyIDCMP)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(s, kModifyIDCMP, base_,
                                                 args_of<kModifyIDCMP>(window, flags));
        if (c.state != CallState::Refused) {
            return c.d0 != 0;
        }
    }
    return modify_idcmp_body(window, flags);
}

void Intuition::set_window_titles(u32 window, u32 title, u32 screen_title, bool copy_title) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::SetWindowTitles)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kSetWindowTitles, base_,
            args_of<kSetWindowTitles>(window, title, screen_title));
        if (c.state != CallState::Refused) {
            if (copy_title) {
                keep_title_copy(window, title);
                keep_screen_title_copy(window, screen_title);
            }
            return;
        }
    }
    set_window_titles_body(window, title, screen_title, copy_title);
}

void Intuition::refresh_window_frame(u32 window) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::RefreshWindowFrame)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kRefreshWindowFrame, base_,
                            args_of<kRefreshWindowFrame>(window)).state != CallState::Refused) {
        return;
    }
    refresh_window_frame_body(window);
}

void Intuition::window_to_front(u32 window) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::WindowToFront)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kWindowToFront, base_, args_of<kWindowToFront>(window)).state !=
            CallState::Refused) {
        return;
    }
    window_to_front_body(window);
}

void Intuition::window_to_back(u32 window) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::WindowToBack)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kWindowToBack, base_, args_of<kWindowToBack>(window)).state !=
            CallState::Refused) {
        return;
    }
    window_to_back_body(window);
}

// WindowLimits: 0 leaves a limit alone, a limit the window already breaks
// is left out, and the ones set are kept inside the screen.
bool Intuition::window_limits(u32 window, i32 width_min, i32 height_min, u32 width_max,
                              u32 height_max) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::WindowLimits)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kWindowLimits, base_,
            args_of<kWindowLimits>(window, width_min, height_min, width_max, height_max));
        if (c.state != CallState::Refused) {
            return c.d0 != 0;
        }
    }
    return window_limits_body(window, width_min, height_min, width_max, height_max);
}

void Intuition::move_window_to(u32 window, i32 left, i32 top) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::MoveWindow)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const WindowRecord* rec = window_open(window) ? find_window_record(window) : nullptr;
        if (rec != nullptr) {
            const CallResult c = exec_->call_patched(
                s, kMoveWindow, base_,
                args_of<kMoveWindow>(window, left - rec->left, top - rec->top));
            if (c.state != CallState::Refused) {
                return;
            }
        }
    }
    move_window_to_body(window, left, top);
}

void Intuition::size_window_to(u32 window, i32 width, i32 height) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::SizeWindow)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const WindowRecord* rec = window_open(window) ? find_window_record(window) : nullptr;
        if (rec != nullptr) {
            const CallResult c = exec_->call_patched(
                s, kSizeWindow, base_,
                args_of<kSizeWindow>(window, width - rec->width, height - rec->height));
            if (c.state != CallState::Refused) {
                return;
            }
        }
    }
    size_window_to_body(window, width, height);
}

void Intuition::change_window_box(u32 window, i32 left, i32 top, i32 width, i32 height) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::ChangeWindowBox)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kChangeWindowBox, base_,
            args_of<kChangeWindowBox>(window, left, top, width, height));
        if (c.state != CallState::Refused) {
            return;
        }
    }
    change_window_box_body(window, left, top, width, height);
}

void Intuition::zip_window(u32 window) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::ZipWindow)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kZipWindow, base_, args_of<kZipWindow>(window)).state !=
            CallState::Refused) {
        return;
    }
    zip_window_body(window);
}

void Intuition::reclaim_owned_by(u32 task, u32 keep_window, u32 keep_screen) {
    reclaim_owned_by(task, &keep_window, keep_window != 0 ? 1u : 0u, keep_screen);
}

void Intuition::reclaim_owned_by(u32 task, const u32* keep_windows, u32 count,
                                 u32 keep_screen) {
    // Run where nothing may wait, as when exec ends a task, windows and
    // screens go only once nobody holds any of their locks.
    const u32 removal = exec_ != nullptr && !exec_->may_wait() ? 1 : 0;
    removing_ += removal;
    std::vector<u32> win_to_close;
    for (u32 window : windows_) {
        const WindowRecord* rec = find_window_record(window);
        if (rec == nullptr || rec->owner != task) {
            continue;
        }
        bool keep = false;
        for (u32 i = 0; i < count && !keep; ++i) {
            keep = keep_windows[i] == window;
        }
        if (!keep) {
            win_to_close.push_back(window);
        }
    }
    for (u32 window : win_to_close) {
        close_window(window);
    }

    std::vector<u32> scr_to_close;
    for (u32 screen : screens_) {
        if (screen == keep_screen) {
            continue;
        }
        const ScreenRecord* rec = find_screen_record(screen);
        if (rec != nullptr && rec->owner == task) {
            scr_to_close.push_back(screen);
        }
    }
    for (u32 screen : scr_to_close) {
        if (close_screen(screen)) {
            continue;
        }
        if (ScreenRecord* rec = find_screen_record(screen); rec != nullptr) {
            // It closes once its visitors, or the windows closing on it and
            // the holders of its locks, are done with it.
            rec->orphaned = true;
            const bool others = window_records_.find_if([screen](const WindowRecord& w) {
                                    return w.screen == screen && !w.closing;
                                }) != nullptr;
            if (!others && visitors(screen) == 0) {
                ask_later(Change{Change::Kind::CloseScreen, screen});
            }
        }
    }
    // A task that opened no screen leaves the screens in the order they are:
    // a program's helper processes end while its own screen is in front.
    if (!scr_to_close.empty() && front_ != keep_screen && has_screen(keep_screen)) {
        screen_to_front(keep_screen);
    }

    for (u32 i = 0; i < count; ++i) {
        if (keep_windows[i] != 0) {
            if (const WindowRecord* krec = find_window_record(keep_windows[i]);
                krec != nullptr && krec->owner == task && krec->user_port != 0) {
                remove_window_messages(krec->user_port, keep_windows[i]);
            }
        }
    }
    // The messages leave the list before they are freed: a patch on FreeMem
    // may send more.
    std::vector<TrackedMessage> owned;
    for (const TrackedMessage& tracked : messages_) {
        if (tracked.owner == task) {
            owned.push_back(tracked);
        }
    }
    std::erase_if(messages_, [&](const TrackedMessage& tracked) { return tracked.owner == task; });
    if (exec_ != nullptr) {
        for (const TrackedMessage& tracked : owned) {
            free_message_update(tracked);
            exec_->free_mem(tracked.message, ndk::IntuiMessage_SIZEOF);
        }
    }

    if (!window_open(active_window_)) {
        active_window_ = 0;
        show_pointer();
    }
    pressed_gadget_window_ = 0;
    pressed_gadget_screen_ = 0;
    pressed_gadget_ = GadgetKind::None;
    bar_button_lit_ = false;
    removing_ -= removal;
}

// The damage of a window's layer: all of it while the window is refreshed,
// as nothing keeps track of less, and nothing otherwise.
void Intuition::damage_layer(u32 layer, bool all) {
    Bus b(*machine_);
    const u32 region = layer + ndk::Layer_SIZEOF;
    const u32 only = region + ndk::Region_SIZEOF;
    const u32 right = b.r16(layer + ndk::ly_MaxX) - b.r16(layer + ndk::ly_MinX);
    const u32 bottom = b.r16(layer + ndk::ly_MaxY) - b.r16(layer + ndk::ly_MinY);
    b.w32(region + ndk::rg_bounds + 4, all ? right << 16 | (bottom & 0xFFFF) : 0);
    b.w32(only + ndk::rr_Prev, region + ndk::rg_RegionRectangle);
    b.w32(only + ndk::rr_bounds + 4, b.r32(region + ndk::rg_bounds + 4));
    b.w32(region + ndk::rg_RegionRectangle, all ? only : 0);
    b.w32(layer + ndk::ly_DamageList, region);
}

// As layers.library's rules have it, the layers are taken only together with
// the Layer_Info, all of them or none, and it goes again once they are had.
void Intuition::begin_refresh(u32 window) {
    const WindowRecord* rec = window_open(window) ? find_window_record(window) : nullptr;
    if (rec == nullptr) {
        return;
    }
    const u32 info = rec->screen + ndk::sc_LayerInfo + ndk::li_Lock;
    Refresh held{window, exec_->this_task(), {}};
    LockSet locks(*exec_);
    locks.add(info);
    for (const u32 layer : {rec->layer, rec->inner_layer}) {
        if (layer != 0) {
            locks.add(layer + ndk::ly_Lock);
            held.locks.push_back(layer + ndk::ly_Lock);
        }
    }
    if (!locks.obtain() || !window_open(window)) {
        return;
    }
    locks.keep();
    exec_->release_semaphore(info);
    for (const u32 lock : held.locks) {
        damage_layer(lock - ndk::ly_Lock, true);
    }
    refreshes_.push_back(std::move(held));
}

void Intuition::end_refresh(u32 window) {
    const u32 task = exec_->this_task();
    const auto held =
        std::find_if(refreshes_.rbegin(), refreshes_.rend(), [&](const Refresh& r) {
            return r.window == window && r.task == task;
        });
    if (held == refreshes_.rend()) {
        return;
    }
    const std::vector<u32> locks = held->locks;
    refreshes_.erase(std::next(held).base());
    for (const u32 lock : locks) {
        if (window_open(window)) {
            damage_layer(lock - ndk::ly_Lock, false);
        }
        exec_->release_semaphore(lock);
    }
}

u32 Intuition::public_screen() const {
    return pub_default_ != 0 ? pub_default_ : workbench_screen();
}

u32 Intuition::asked_workbench() const {
    return (pub_modes_ & ndk::SHANGHAI) != 0 ? public_screen() : workbench_screen();
}

u32 Intuition::workbench_screen() const {
    return default_screen_ != 0 ? default_screen_ : usual_front();
}

u32 Intuition::visitors(u32 screen) const {
    u32 count = 0;
    for (const Visit& visit : visits_) {
        count += visit.screen == screen ? visit.count : 0;
    }
    return count;
}

u32 Intuition::visitor_count(u32 screen) const {
    u32 count = visitors(screen);
    for (const WindowRecord& window : window_records_) {
        count += window.screen == screen && (window.flags & ndk::WFLG_VISITOR) != 0 ? 1 : 0;
    }
    return count;
}

bool Intuition::has_windows(u32 screen) const {
    return window_records_.find_if(
               [screen](const WindowRecord& w) { return w.screen == screen; }) != nullptr;
}

void Intuition::add_visit(u32 screen) {
    const u32 task = exec_->this_task();
    const u32 program = exec_->program_of(task);
    const auto visit = std::find_if(visits_.begin(), visits_.end(), [&](const Visit& v) {
        return v.screen == screen && v.task == task && v.program == program;
    });
    if (visit != visits_.end()) {
        ++visit->count;
    } else {
        visits_.push_back(Visit{screen, task, program, 1});
    }
    visits_changed(screen);
}

// A visit is a count: the caller's own goes first, then any of the screen's,
// as one task may end the visit another began.
void Intuition::drop_visit(u32 screen) {
    const u32 task = exec_->this_task();
    const u32 program = exec_->program_of(task);
    const auto find = [&](auto matches) {
        return std::find_if(visits_.begin(), visits_.end(), [&](const Visit& v) {
            return v.screen == screen && matches(v);
        });
    };
    auto visit = find([&](const Visit& v) { return v.task == task && v.program == program; });
    if (visit == visits_.end()) {
        visit = find([&](const Visit& v) { return v.task == task; });
    }
    if (visit == visits_.end()) {
        visit = find([](const Visit&) { return true; });
    }
    if (visit == visits_.end()) {
        return;
    }
    if (--visit->count == 0) {
        visits_.erase(visit);
    }
    visitor_left(screen);
}

template <typename Match>
void Intuition::drop_visits(Match matches) {
    std::vector<u32> screens;
    std::erase_if(visits_, [&](const Visit& v) {
        if (!matches(v)) {
            return false;
        }
        screens.push_back(v.screen);
        return true;
    });
    for (const u32 screen : screens) {
        visitor_left(screen);
    }
}

void Intuition::visits_changed(u32 screen) {
    const ScreenRecord* rec = find_screen_record(screen);
    if (rec == nullptr) {
        return;
    }
    if (rec->pub_node != 0) {
        pub_list_changed(screen);
    }
    const bool closing = std::any_of(changes_.begin(), changes_.end(), [&](const Change& c) {
        return c.kind == Change::Kind::CloseScreen && c.target == screen;
    });
    if (rec->orphaned && visitors(screen) == 0 && !has_windows(screen) && !closing) {
        ask_later(Change{Change::Kind::CloseScreen, screen});
    }
}

// A task that goes takes its batch and the record of what it holds along;
// exec releases the locks. One removed gives up its visits as well, which one
// that ends on its own keeps, as on AmigaOS.
void Intuition::task_ended(void* ctx, u32 task, bool self) {
    Intuition& in = *static_cast<Intuition*>(ctx);
    if (task == in.input_task_) {
        // Input is taken as it comes again.
        in.input_task_ = 0;
        in.input_depth_ = 0;
        in.running_changes_ = false;
        in.menu_locked_ = false;
    }
    if (task == in.workbench_hook_caller_) {
        in.workbench_hook_caller_ = 0;
    }
    if (task != 0 && task == in.alert_.waiter) {
        // Nobody is left for the answer: the alert goes.
        in.end_alert(false, true);
        in.alert_ = Alert{};
    }
    std::erase_if(in.making_, [task](const Making& m) { return m.task == task; });
    std::erase_if(in.batches_, [task](const Batch& b) { return b.task == task; });
    std::erase_if(in.refreshes_, [task](const Refresh& r) { return r.task == task; });
    for (ScreenRecord& rec : in.screen_records_) {
        if (rec.pub_sig_task == task && task != 0) {
            rec.pub_sig_task = 0;
            in.pub_list_changed(rec.addr);
        }
    }
    if (!self) {
        in.drop_visits([task](const Visit& v) { return v.task == task; });
    }
}

// A program that was ended gives up the visits its code made.
// A screen the program left open goes back to the usual place, drawn there
// with the next flush.
void Intuition::view_program_gone(void* ctx) {
    Intuition& self = *static_cast<Intuition*>(ctx);
    if (self.display_ != nullptr && self.display_->mode_as_view) {
        self.publish_view();
        self.display_->palette_dirty = self.display_->palette_dirty ||
                                       !self.display_->mode_as_view;
    }
}

void Intuition::program_ended(void* ctx, u32 program) {
    static_cast<Intuition*>(ctx)->drop_visits(
        [program](const Visit& v) { return v.program == program; });
}

u32 Intuition::window_owner(u32 window) const {
    if (window == 0) {
        return 0;
    }
    const WindowRecord* rec = find_window_record(window);
    return rec != nullptr ? rec->owner : 0;
}

u32 Intuition::window_screen(u32 window) const {
    const WindowRecord* rec = find_window_record(window);
    return rec != nullptr ? rec->screen : 0;
}

bool Intuition::window_open(u32 window) const {
    return std::find(windows_.begin(), windows_.end(), window) != windows_.end();
}

void Intuition::log_unhandled_gadget_type(u32 gtype) {
    const u32 idx = gtype & ndk::GTYP_GTYPEMASK;
    if (!unhandled_gadget_types_[idx]) {
        unhandled_gadget_types_[idx] = true;
        LogLine().text("intuition: gadget type ").dec(idx).text(" not handled").send();
    }
}

u32 Intuition::find_gadget_window(u32 gadget) const {
    if (gadget == 0 || machine_ == nullptr) {
        return 0;
    }
    const u32 target = native::guest_address(*machine_, gadget);
    Bus b(*machine_);
    for (u32 window : windows_) {
        u32 cur = b.r32(window + ndk::wd_FirstGadget);
        for (ListLoop loop; cur != 0 && !loop.met(cur);) {
            if (native::guest_address(*machine_, cur) == target) {
                return window;
            }
            cur = b.r32(cur + ndk::gg_NextGadget);
            if (!b.ok()) {
                break;
            }
        }
    }
    return 0;
}

void Intuition::clear_gadget_hook(u32 gadget) {
    if (gadget == 0 || machine_ == nullptr) {
        return;
    }
    const u32 target = native::guest_address(*machine_, gadget);
    std::erase_if(gadget_hooks_, [&](const GadgetHookEntry& entry) {
        return native::guest_address(*machine_, entry.gadget) == target;
    });
}

void Intuition::clear_window_gadget_hooks(u32 window) {
    if (window == 0 || machine_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    u32 gadget = b.r32(window + ndk::wd_FirstGadget);
    for (ListLoop loop; gadget != 0 && !loop.met(gadget);) {
        clear_gadget_hook(gadget);
        gadget = b.r32(gadget + ndk::gg_NextGadget);
        if (!b.ok()) {
            break;
        }
    }
    std::erase_if(gadget_hooks_,
                  [&](const GadgetHookEntry& entry) { return entry.window == window; });
}

void Intuition::call_gadget_hook(u32 gadget, u32 vert_pot) {
    if (gadget == 0 || machine_ == nullptr) {
        return;
    }
    const u32 target = native::guest_address(*machine_, gadget);
    const auto entry = std::find_if(gadget_hooks_.begin(), gadget_hooks_.end(),
                                    [&](const GadgetHookEntry& hooked) {
                                        return native::guest_address(*machine_, hooked.gadget) ==
                                                   target &&
                                               hooked.hook != nullptr;
                                    });
    if (entry != gadget_hooks_.end()) {
        entry->hook(entry->ctx, gadget, vert_pot);
    }
}

void Intuition::set_gadget_hook(u32 gadget, GadgetHook hook, void* ctx) {
    if (gadget == 0 || machine_ == nullptr) {
        return;
    }
    const u32 target = native::guest_address(*machine_, gadget);
    const auto slot = std::find_if(gadget_hooks_.begin(), gadget_hooks_.end(),
                                   [&](const GadgetHookEntry& entry) {
                                       return native::guest_address(*machine_, entry.gadget) ==
                                              target;
                                   });
    if (hook == nullptr) {
        if (slot != gadget_hooks_.end()) {
            gadget_hooks_.erase(slot);
        }
        return;
    }
    const GadgetHookEntry entry{gadget, find_gadget_window(gadget), hook, ctx};
    if (slot != gadget_hooks_.end()) {
        *slot = entry;
    } else {
        gadget_hooks_.push_back(entry);
    }
}

void Intuition::report_image_damage(const raster::RastPortView& view, const Rect& rect) {
    if (display_ == nullptr || rect.x1 < rect.x0 || rect.y1 < rect.y0) {
        return;
    }
    const u32 shown = screen_showing(*display_, view.bitmap_addr);
    if (shown != 0) {
        raster::cpu_access(view.bitmap);
        if (display_->sink.refresh != nullptr) {
            display_->sink.refresh(display_->sink.ctx, *machine_, shown, rect);
        }
        if (view.layer == 0) {
            return;
        }
    }
    if (display_->damage.damaged != nullptr) {
        display_->damage.damaged(display_->damage.ctx, *machine_, view.bitmap_addr,
                                 view.layer, rect);
    }
}

// A DrawInfo per screen, made on first use and freed with the screen: the
// pens IPrefs sent for the default screen (the 3.1 default pens before
// they arrive or on another screen), the screen's font, its depth and a
// 1:1 resolution. FreeScreenDrawInfo leaves it in place.
u32 Intuition::screen_draw_info(u32 screen) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::GetScreenDrawInfo)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kGetScreenDrawInfo, base_, args_of<kGetScreenDrawInfo>(screen));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return screen_draw_info_body(screen);
}

void Intuition::draw_image(u32 rp, u32 image, i32 left, i32 top) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::DrawImage)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kDrawImage, base_, args_of<kDrawImage>(rp, image, left, top));
        if (c.state != CallState::Refused) {
            return;
        }
    }
    draw_image_body(rp, image, left, top);
}

void Intuition::draw_image_state(u32 rp, u32 image, i32 left, i32 top, u32 state,
                                 u32 draw_info) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::DrawImageState)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kDrawImageState, base_,
            args_of<kDrawImageState>(rp, image, left, top, state, draw_info));
        if (c.state != CallState::Refused) {
            return;
        }
    }
    draw_image_state_body(rp, image, left, top, state, draw_info);
}

void Intuition::report_mouse(u32 window, bool on) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::ReportMouse)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kReportMouse, base_,
                            args_of<kReportMouse>(on ? 1u : 0u, window))
                .state != CallState::Refused) {
        return;
    }
    report_mouse_body(window, on);
}

void Intuition::help_control(u32 window, u32 flags) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::HelpControl)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kHelpControl, base_, args_of<kHelpControl>(window, flags))
                .state != CallState::Refused) {
        return;
    }
    help_control_body(window, flags);
}

void Intuition::erase_image(u32 rp, u32 image, i32 left, i32 top) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::EraseImage)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kEraseImage, base_, args_of<kEraseImage>(rp, image, left, top));
        if (c.state != CallState::Refused) {
            return;
        }
    }
    erase_image_body(rp, image, left, top);
}

bool Intuition::activate_string(u32 gadget, u32 window) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::ActivateGadget)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(s, kActivateGadget, base_,
                                                 args_of<kActivateGadget>(gadget, window, 0));
        if (c.state != CallState::Refused) {
            return c.d0 != 0;
        }
    }
    return activate_string_body(gadget, window);
}

u32 Intuition::add_glist(u32 window, u32 gadget, i32 position, i32 count) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::AddGList)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kAddGList, base_,
            args_of<kAddGList>(window, gadget, position, count, 0));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return add_glist_body(window, gadget, position, count);
}

u32 Intuition::remove_glist(u32 window, u32 gadget, i32 count) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::RemoveGList)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kRemoveGList, base_, args_of<kRemoveGList>(window, gadget, count));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return remove_glist_body(window, gadget, count);
}

void Intuition::refresh_glist(u32 gadget, u32 window, i32 count) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::RefreshGList)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kRefreshGList, base_,
                            args_of<kRefreshGList>(gadget, window, 0, count)).state !=
            CallState::Refused) {
        return;
    }
    refresh_glist_body(gadget, window, count);
}

void Intuition::new_modify_prop(u32 gadget, u32 window, u32 flags, u32 hpot, u32 vpot, u32 hbody,
                                u32 vbody, i32 count) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::NewModifyProp)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kNewModifyProp, base_,
            args_of<kNewModifyProp>(gadget, window, 0, flags, hpot, vpot, hbody, vbody, count));
        if (c.state != CallState::Refused) {
            return;
        }
    }
    new_modify_prop_body(gadget, window, flags, hpot, vpot, hbody, vbody, count);
}

void Intuition::on_gadget(u32 gadget, u32 window) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::OnGadget)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kOnGadget, base_, args_of<kOnGadget>(gadget, window, 0)).state !=
            CallState::Refused) {
        return;
    }
    on_gadget_body(gadget, window);
}

void Intuition::off_gadget(u32 gadget, u32 window) {
    const FunctionSlot& s = slots_[slot_of(intuition_lvo::OffGadget)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kOffGadget, base_,
                            args_of<kOffGadget>(gadget, window, 0)).state !=
            CallState::Refused) {
        return;
    }
    off_gadget_body(gadget, window);
}

}
