// Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
// The integration tests: one throwaway registry root for the run, then GoogleTest.
#include "support.h"

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    itest::settings::SweepLeftovers();
    testing::InitGoogleTest(&argc, argv);
    const int rc = RUN_ALL_TESTS();
    itest::settings::DeleteRoot();
    return rc;
}
