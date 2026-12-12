// Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
#include "support.h"

TEST(Theme, Basics)
{
    SetEnvironmentVariableW(L"DEGHOSTER_FORCE_THEME", L"light");
    EXPECT_TRUE(!Theme::current().dark) << "forced light theme -> dark == false";
    SetEnvironmentVariableW(L"DEGHOSTER_FORCE_THEME", L"dark");
    EXPECT_TRUE(Theme::current().dark) << "forced dark theme -> dark == true";
    SetEnvironmentVariableW(L"DEGHOSTER_FORCE_THEME", nullptr);
}
