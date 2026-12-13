// Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
#include "support.h"

TEST(AutoZoom, Zoom)
{
    EXPECT_TRUE(Settings::ClampZoom(95) == 100) << "ClampZoom(95) = 100";
    EXPECT_TRUE(Settings::ClampZoom(104) == 100) << "ClampZoom(104) = 100";
    EXPECT_TRUE(Settings::ClampZoom(105) == 110) << "ClampZoom(105) = 110";
    EXPECT_TRUE(Settings::ClampZoom(601) == 600) << "ClampZoom(601) = 600";
    EXPECT_TRUE(Settings::ClampZoom(-50) == 100) << "ClampZoom(-50) = 100";
    EXPECT_TRUE(Settings::ClampZoom(INT_MAX) == 600) << "ClampZoom(INT_MAX) = 600, no overflow";
    EXPECT_TRUE(Settings::ClampZoom(INT_MAX - 1) == 600) << "ClampZoom(INT_MAX - 1) = 600, no overflow";
    EXPECT_TRUE(Settings::ClampZoom(INT_MIN) == 100) << "ClampZoom(INT_MIN) = 100";
    EXPECT_TRUE(Settings::ZoomForDpi(96) == 100) << "ZoomForDpi(96) = 100";
    EXPECT_TRUE(Settings::ZoomForDpi(144) == 150) << "ZoomForDpi(144) = 150";
    EXPECT_TRUE(Settings::ZoomForDpi(240) == 250) << "ZoomForDpi(240) = 250 (the POC machine)";
    EXPECT_TRUE(Settings::ZoomForDpi(120) == 130) << "ZoomForDpi(120) = 130 (125 % onto the grid)";
    EXPECT_TRUE(Settings::ZoomForDpi(960) == 600) << "ZoomForDpi(960) is clamped to 600";
}

TEST(AutoZoom, Basics)
{
    AutoZoom az;
    EXPECT_TRUE(az.zoom(40) == 0) << "nothing seen: no automatic zoom";

    // Arrow 16 px tall, I-beam 20 px; the local arrow is 40 px.
    const uint64_t arrow = 1, ibeam = 2;
    ULONGLONG t = 1000;
    az.observe(arrow, 16, t);
    EXPECT_TRUE(az.reference() == arrow && az.zoom(40) == 250) << "the first picture is the reference: 40/16 = 250 %";
    az.observe(ibeam, 20, t += 500); // arrow 500 ms
    az.observe(arrow, 16, t += 300); // I-beam 300 ms
    EXPECT_TRUE(az.reference() == arrow) << "a picture shown less long does not take over";
    az.observe(ibeam, 20, t += 100000); // arrow resting: credited 2000 ms only
    az.observe(ibeam, 20, t += 1000);   // I-beam 1000 ms
    EXPECT_TRUE(az.reference() == arrow) << "resting time is capped, so the arrow keeps the lead";
    for (int i = 0; i < 5; ++i) {         // then text editing
        az.observe(arrow, 16, t += 2000); // I-beam 2000 ms
        az.observe(ibeam, 20, t += 100);  // arrow 100 ms
    }
    EXPECT_TRUE(az.reference() == ibeam && az.zoom(40) == 200)
        << "a picture shown clearly longer takes over: 40/20 = 200 %";

    // Only the last 10 s count: back to the arrow, it takes over within them.
    const ULONGLONG back = t;
    for (int i = 0; i < 5 && az.reference() != arrow; ++i) {
        az.observe(arrow, 16, t += 100);  // I-beam 100 ms
        az.observe(ibeam, 20, t += 2000); // arrow 2000 ms
    }
    EXPECT_TRUE(az.reference() == arrow && t - back <= AutoZoom::kWindowMs)
        << "older time drops out, so the arrow is the reference again within 10 s";
    EXPECT_TRUE(az.zoom(0) == 0) << "no target height: no automatic zoom";

    // Time while the overlay is hidden does not count. Without the pause the
    // gap would be credited (capped) to the last picture and hand it the lead.
    AutoZoom paused;
    paused.observe(arrow, 16, 1000);
    paused.observe(ibeam, 20, 2000); // arrow 1000 ms
    paused.pause(2300);              // I-beam 300 ms, then hidden
    paused.observe(ibeam, 20, 7000); // nothing for the gap
    paused.observe(arrow, 16, 7100); // I-beam 100 ms
    EXPECT_TRUE(paused.reference() == arrow) << "time while the overlay was hidden is not credited";
    paused.pause(7200);
    paused.pause(7300);
    EXPECT_TRUE(paused.reference() == arrow) << "a repeated pause is harmless";
    AutoZoom unpaused;
    unpaused.observe(arrow, 16, 1000);
    unpaused.observe(ibeam, 20, 2000);
    unpaused.observe(ibeam, 20, 7000); // I-beam credited 2000 ms (capped)
    unpaused.observe(arrow, 16, 7100);
    EXPECT_TRUE(unpaused.reference() == ibeam) << "the same gap on screen does hand over the lead";

    AutoZoom tiny;
    tiny.observe(7, 2, 0);
    EXPECT_TRUE(tiny.zoom(40) == Settings::kZoomMax) << "the automatic zoom is clamped to the maximum";
    AutoZoom empty;
    empty.observe(8, 0, 0);
    EXPECT_TRUE(empty.zoom(40) == 0) << "a picture with nothing visible cannot be the reference";
    empty.observe(9, 40, 10);
    EXPECT_TRUE(empty.reference() == 9 && empty.zoom(40) == 100) << "the next visible picture becomes the reference";
}
