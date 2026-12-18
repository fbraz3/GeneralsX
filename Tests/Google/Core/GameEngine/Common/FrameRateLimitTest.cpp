/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <gtest/gtest.h>

#include "Common/FrameRateLimit.h"

TEST(FrameRateLimit, ResetDiscardsElapsedTime)
{
	FrameRateLimit limit;
	limit.reset();

	// A reset anchor in the wrong time unit makes this return nearly the whole system uptime.
	const Real elapsedSeconds = limit.wait(RenderFpsPreset::UncappedFpsValue);
	EXPECT_GE(elapsedSeconds, 0.0f);
	EXPECT_LT(elapsedSeconds, 1.0f);
}
