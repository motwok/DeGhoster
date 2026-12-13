// Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
#include "support.h"

TEST(Faults, Fault)
{
    SetEnvironmentVariableW(L"DEGHOSTER_TEST_FAULTS", nullptr);
    EXPECT_TRUE(!sys::Fault(L"tray")) << "no faults unless asked for";
    SetEnvironmentVariableW(L"DEGHOSTER_TEST_FAULTS", L"other,tray");
    EXPECT_TRUE(sys::Fault(L"tray") && sys::Fault(L"tray")) << "a named fault fails every time";
    EXPECT_TRUE(!sys::Fault(L"main-window")) << "an unnamed step does not fail";
    SetEnvironmentVariableW(L"DEGHOSTER_TEST_FAULTS", L"unit-count:2");
    EXPECT_TRUE(sys::Fault(L"unit-count") && sys::Fault(L"unit-count") && !sys::Fault(L"unit-count"))
        << "a counted fault fails that often, then not";
    SetEnvironmentVariableW(L"DEGHOSTER_TEST_FAULTS", nullptr);
}
