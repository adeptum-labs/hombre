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

#include "check.hpp"
#include "ehci_qtd.hpp"

using namespace hombre;

namespace {

static_assert(sizeof(Qtd) == 32);
static_assert(alignof(Qtd) == 32);
static_assert(sizeof(Qh) == 48);
static_assert(kQueueHeadAlignment == 32);

void expect_plan(const QtdPlan& plan, u64 phys, u32 bytes, bool toggle) {
    CHECK_EQ(plan.phys, phys);
    CHECK_EQ(plan.bytes, bytes);
    CHECK_EQ(plan.toggle, toggle);
}

void token_fields_round_trip() {
    CHECK_EQ(kQtdActive, 0x80u);
    CHECK_EQ(kQtdHalted, 0x40u);
    CHECK_EQ(kQtdDataBufferError, 0x20u);
    CHECK_EQ(kQtdBabble, 0x10u);
    CHECK_EQ(kQtdTransactionError, 0x08u);
    CHECK_EQ(kQtdMissedMicroFrame, 0x04u);
    CHECK_EQ(kQtdIoc, 0x8000u);
    CHECK_EQ(kQtdDataToggle, 0x80000000u);

    const u32 token = make_qtd_token(Pid::In, 512, true, 2);
    CHECK_EQ(token, 0x82008980u);
    CHECK(qtd_active(token));
    CHECK(!qtd_halted(token));
    CHECK(!qtd_data_buffer_error(token));
    CHECK(!qtd_babble(token));
    CHECK(!qtd_transaction_error(token));
    CHECK(!qtd_missed_micro_frame(token));
    CHECK_EQ(qtd_pid(token), Pid::In);
    CHECK_EQ(qtd_cerr(token), 2u);
    CHECK(qtd_ioc(token));
    CHECK_EQ(qtd_total_bytes(token), 512u);
    CHECK(qtd_data_toggle(token));

    const u32 out = make_qtd_token(Pid::Out, 13, false, 7);
    CHECK_EQ(qtd_pid(out), Pid::Out);
    CHECK_EQ(qtd_cerr(out), 3u);
    CHECK_EQ(qtd_total_bytes(out), 13u);
    CHECK(!qtd_data_toggle(out));
    CHECK_EQ(qtd_pid(make_qtd_token(Pid::Setup, 8, false)), Pid::Setup);
    CHECK_EQ(qtd_total_bytes(make_qtd_token(Pid::In, 0xFFFF, false)), 0x7FFFu);

    u32 status = kQtdHalted | kQtdDataBufferError | kQtdBabble | kQtdTransactionError |
                 kQtdMissedMicroFrame;
    CHECK(!qtd_active(status));
    CHECK(qtd_halted(status));
    CHECK(qtd_data_buffer_error(status));
    CHECK(qtd_babble(status));
    CHECK(qtd_transaction_error(status));
    CHECK(qtd_missed_micro_frame(status));

    CHECK_EQ(qtd_current_page(5u << kQtdCurrentPageShift), 5u);
    CHECK(!qtd_ioc(0));
}

void a_short_transfer_is_one_plan() {
    QtdPlan plans[4] = {};
    CHECK_EQ(build_qtd_chain(0x1000, 512, Pid::In, false, 512, plans, 4), 1u);
    expect_plan(plans[0], 0x1000, 512, false);

    CHECK_EQ(build_qtd_chain(0x1000, 1000, Pid::In, true, 512, plans, 4), 1u);
    expect_plan(plans[0], 0x1000, 1000, true);
}

void a_transfer_of_five_pages_is_one_plan() {
    QtdPlan plans[4] = {};
    CHECK_EQ(build_qtd_chain(0x1000, kQtdMaxBytes, Pid::In, false, 512, plans, 4), 1u);
    expect_plan(plans[0], 0x1000, 20480, false);
}

void two_full_page_spans_keep_the_toggle() {
    QtdPlan plans[4] = {};
    CHECK_EQ(build_qtd_chain(0x1000, 40960, Pid::In, false, 512, plans, 4), 2u);
    expect_plan(plans[0], 0x1000, 20480, false);
    expect_plan(plans[1], 0x6000, 20480, false);
}

void an_unaligned_start_splits_on_the_last_page_and_flips_the_toggle() {
    QtdPlan plans[4] = {};
    CHECK_EQ(build_qtd_chain(0x1100, 40000, Pid::In, false, 512, plans, 4), 3u);
    expect_plan(plans[0], 0x1100, 19968, false);
    expect_plan(plans[1], 0x5F00, 16384, true);
    expect_plan(plans[2], 0x9F00, 3648, true);
}

void a_four_kib_boundary_splits_the_transfer() {
    QtdPlan plans[4] = {};
    CHECK_EQ(build_qtd_chain(0x1F00, 20480, Pid::Out, false, 512, plans, 4), 2u);
    expect_plan(plans[0], 0x1F00, 16384, false);
    expect_plan(plans[1], 0x5F00, 4096, false);
}

void a_full_span_and_one_byte_make_two_plans() {
    QtdPlan plans[4] = {};
    CHECK_EQ(build_qtd_chain(0x1000, 20481, Pid::In, false, 512, plans, 4), 2u);
    expect_plan(plans[0], 0x1000, 20480, false);
    expect_plan(plans[1], 0x6000, 1, false);
}

void impossible_and_unusable_arguments_are_refused() {
    QtdPlan plans[4] = {};
    CHECK_EQ(build_qtd_chain(0x1FF0, 32, Pid::In, false, 512, plans, 4), 1u);
    expect_plan(plans[0], 0x1FF0, 32, false);
    // No whole packet fits before the end of the five pages.
    CHECK_EQ(build_qtd_chain(0x4F00, 40000, Pid::In, false, 20000, plans, 4), 0u);
    CHECK_EQ(build_qtd_chain(0x1100, 40000, Pid::In, false, 512, plans, 2), 0u);
    CHECK_EQ(build_qtd_chain(0x1000, 0, Pid::In, false, 512, plans, 4), 0u);
    CHECK_EQ(build_qtd_chain(0x1000, 512, Pid::In, false, 0, plans, 4), 0u);
    CHECK_EQ(build_qtd_chain(0x1000, 512, Pid::In, false, 512, nullptr, 4), 0u);
    CHECK_EQ(build_qtd_chain(0x1000, 9, Pid::Setup, false, 512, plans, 4), 0u);
    CHECK_EQ(build_qtd_chain(0x1000, 8, Pid::Setup, false, 512, plans, 4), 1u);
    expect_plan(plans[0], 0x1000, 8, false);
    CHECK_EQ(build_qtd_chain(~static_cast<u64>(0) - 511, 512, Pid::In, false, 512, plans, 4),
             0u);
}

}

int main() {
    token_fields_round_trip();
    a_short_transfer_is_one_plan();
    a_transfer_of_five_pages_is_one_plan();
    two_full_page_spans_keep_the_toggle();
    an_unaligned_start_splits_on_the_last_page_and_flips_the_toggle();
    a_four_kib_boundary_splits_the_transfer();
    a_full_span_and_one_byte_make_two_plans();
    impossible_and_unusable_arguments_are_refused();
    return check::finish("test_ehci_qtd");
}
