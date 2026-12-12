// Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
// The unit tests: GDI+ and the common controls for the whole run, then GoogleTest.
#include "support.h"

int main(int argc, char** argv)
{
    // ctest reads the output through a pipe: unbuffered, so a hang shows where it stopped.
    setvbuf(stdout, nullptr, _IONBF, 0);
    gfx::GdiPlus gdiplus;
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_LINK_CLASS | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
