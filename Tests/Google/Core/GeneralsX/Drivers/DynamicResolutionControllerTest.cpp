/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2026 Electronic Arts Inc.
**
**	This program is free software: you can redistribute it and/or modify
**	it under the terms of the GNU General Public License as published by
**	the Free Software Foundation, either version 3 of the License, or
**	(at your option) any later version.
**
**	This program is distributed in the hope that it will be useful,
**	but WITHOUT ANY WARRANTY; without even the implied warranty of
**	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
**	GNU General Public License for more details.
**
**	You should have received a copy of the GNU General Public License
**	along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

#include <gtest/gtest.h>

#include "GraphicsDriver/DynamicResolutionController.h"

#include <cmath>
#include <limits>

using GeneralsX::Graphics::DynamicResolutionConfig;
using GeneralsX::Graphics::DynamicResolutionController;

TEST(DynamicResolutionControllerTest, DisabledReturnsNativeScaleAndExtent)
{
	DynamicResolutionController ctrl;
	DynamicResolutionConfig cfg;
	cfg.enabled = false;
	cfg.minScale = 0.50f;
	ctrl.configure(cfg);

	EXPECT_FALSE(ctrl.isEnabled());
	EXPECT_FLOAT_EQ(ctrl.recordFrameSample(40.0f, true), 1.0f);
	EXPECT_FLOAT_EQ(ctrl.getCurrentScale(), 1.0f);

	uint32_t w = 0u, h = 0u;
	ctrl.computeScaledExtent(1280u, 720u, w, h);
	EXPECT_EQ(w, 1280u);
	EXPECT_EQ(h, 720u);
}

TEST(DynamicResolutionControllerTest, ScalesDownUnderSustainedLoadAndClampsToMin)
{
	DynamicResolutionController ctrl;
	DynamicResolutionConfig cfg;
	cfg.enabled = true;
	cfg.targetFps = 60; // 16.67 ms
	cfg.minScale = 0.50f;
	cfg.maxScale = 1.00f;
	ctrl.configure(cfg);

	for (int i = 0; i < 60; ++i)
	{
		ctrl.recordFrameSample(26.0f, true);
	}

	EXPECT_FLOAT_EQ(ctrl.getCurrentScale(), 0.50f);
	uint32_t w = 0u, h = 0u;
	ctrl.computeScaledExtent(1280u, 720u, w, h);
	EXPECT_EQ(w, 640u);
	EXPECT_EQ(h, 360u);
}

TEST(DynamicResolutionControllerTest, DeadbandPreventsOscillation)
{
	DynamicResolutionController ctrl;
	DynamicResolutionConfig cfg;
	cfg.enabled = true;
	cfg.targetFps = 60; // target 16.67 ms, deadband [14.17, 17.17]
	ctrl.configure(cfg);

	for (int i = 0; i < 120; ++i)
	{
		ctrl.recordFrameSample(15.5f, true);
	}
	EXPECT_FLOAT_EQ(ctrl.getCurrentScale(), 1.00f);

	const auto stats = ctrl.getStats(1920u, 1080u);
	EXPECT_EQ(stats.downSteps, 0u);
	EXPECT_EQ(stats.upSteps, 0u);
}

TEST(DynamicResolutionControllerTest, RejectsOutlierHitches)
{
	DynamicResolutionController ctrl;
	DynamicResolutionConfig cfg;
	cfg.enabled = true;
	cfg.targetFps = 60;
	ctrl.configure(cfg);

	EXPECT_FLOAT_EQ(ctrl.recordFrameSample(10.0f, true), 1.00f);
	EXPECT_FLOAT_EQ(ctrl.recordFrameSample(500.0f, true), 1.00f);
	EXPECT_FLOAT_EQ(ctrl.recordFrameSample(-5.0f, true), 1.00f);
	EXPECT_FLOAT_EQ(ctrl.recordFrameSample(0.0f, true), 1.00f);
}

TEST(DynamicResolutionControllerTest, AsymmetricRampDownFastUpSlow)
{
	DynamicResolutionController ctrl;
	DynamicResolutionConfig cfg;
	cfg.enabled = true;
	cfg.targetFps = 60;
	cfg.upHoldFrames = 20u;
	cfg.upCooldownFrames = 20u;
	cfg.downCooldownFrames = 2u;
	ctrl.configure(cfg);

	// 2 consecutive spikes trigger rapid drop
	ctrl.recordFrameSample(28.0f, true);
	const float afterSpike = ctrl.recordFrameSample(28.0f, true);
	EXPECT_LT(afterSpike, 1.00f);

	// Few light frames must NOT jump back up immediately
	for (int i = 0; i < 5; ++i)
	{
		EXPECT_FLOAT_EQ(ctrl.recordFrameSample(8.0f, true), afterSpike);
	}

	// Sustained headroom ramps gradually back to 1.00
	for (int i = 0; i < 200; ++i)
	{
		ctrl.recordFrameSample(8.0f, true);
	}
	EXPECT_FLOAT_EQ(ctrl.getCurrentScale(), 1.00f);
}

TEST(DynamicResolutionControllerTest, PixelAlignmentAndFixedScaleMode)
{
	DynamicResolutionController ctrl;
	DynamicResolutionConfig cfg;
	cfg.enabled = true;
	cfg.minScale = 0.75f;
	cfg.maxScale = 0.75f;
	cfg.pixelAlignment = 4u;
	ctrl.configure(cfg);

	EXPECT_FLOAT_EQ(ctrl.recordFrameSample(30.0f, false), 0.75f);
	uint32_t w = 0u, h = 0u;
	ctrl.computeScaledExtent(1281u, 721u, w, h);
	EXPECT_EQ(w % 4u, 0u);
	EXPECT_EQ(h % 4u, 0u);
	EXPECT_LE(w, 1281u);
	EXPECT_LE(h, 721u);

	ctrl.reset();
	EXPECT_FLOAT_EQ(ctrl.getCurrentScale(), 0.75f);
}

TEST(DynamicResolutionControllerTest, RejectsNonFiniteScalesAndPreservesMinDimension)
{
	DynamicResolutionController ctrl;
	DynamicResolutionConfig cfg;
	cfg.enabled = true;
	cfg.minScale = std::numeric_limits<float>::quiet_NaN();
	cfg.maxScale = std::numeric_limits<float>::infinity();
	cfg.minDimension = 64u;
	cfg.pixelAlignment = 128u;
	ctrl.configure(cfg);

	const auto sanitized = ctrl.getConfig();
	EXPECT_TRUE(std::isfinite(sanitized.minScale));
	EXPECT_TRUE(std::isfinite(sanitized.maxScale));
	EXPECT_FLOAT_EQ(sanitized.minScale, 0.50f);
	EXPECT_FLOAT_EQ(sanitized.maxScale, 1.00f);

	ctrl.setCommandLineMinScale(std::numeric_limits<float>::quiet_NaN());
	ctrl.setCommandLineMaxScale(std::numeric_limits<float>::quiet_NaN());
	auto overridden = sanitized;
	ctrl.applyCommandLineOverrides(overridden);
	EXPECT_FLOAT_EQ(overridden.minScale, 0.50f);
	EXPECT_FLOAT_EQ(overridden.maxScale, 1.00f);

	cfg.minScale = 0.50f;
	cfg.maxScale = 0.50f;
	ctrl.configure(cfg);
	uint32_t w = 0u, h = 0u;
	ctrl.computeScaledExtent(100u, 100u, w, h);
	EXPECT_EQ(w, 64u);
	EXPECT_EQ(h, 64u);

	cfg.pixelAlignment = 7u;
	ctrl.configure(cfg);
	ctrl.computeScaledExtent(100u, 100u, w, h);
	EXPECT_GE(w, 64u);
	EXPECT_GE(h, 64u);
	EXPECT_LE(w, 100u);
	EXPECT_LE(h, 100u);
}

TEST(DynamicResolutionControllerTest, CpuFallbackRecoversUnderVsyncCap)
{
	DynamicResolutionController ctrl;
	DynamicResolutionConfig cfg;
	cfg.enabled = true;
	cfg.targetFps = 60;
	cfg.upHoldFrames = 10u;
	cfg.upCooldownFrames = 5u;
	cfg.downCooldownFrames = 2u;
	ctrl.configure(cfg);

	for (int i = 0; i < 40; ++i)
	{
		ctrl.recordFrameSample(26.0f, false);
	}
	EXPECT_FLOAT_EQ(ctrl.getCurrentScale(), 0.50f);

	for (int i = 0; i < 250; ++i)
	{
		ctrl.recordFrameSample(16.67f, false);
	}
	EXPECT_FLOAT_EQ(ctrl.getCurrentScale(), 1.00f);
}

TEST(DynamicResolutionControllerTest, CpuFallbackBacksOffAfterFailedUpwardProbe)
{
	DynamicResolutionController ctrl;
	DynamicResolutionConfig cfg;
	cfg.enabled = true;
	cfg.targetFps = 60;
	cfg.minScale = 0.70f;
	cfg.maxScale = 1.00f;
	cfg.upHoldFrames = 10u;
	cfg.upCooldownFrames = 5u;
	cfg.downCooldownFrames = 2u;
	cfg.cpuMaxProbeBackoffFrames = 80u;
	ctrl.configure(cfg);

	// Drive down to floor so base scale stays at 0.70.
	for (int i = 0; i < 40; ++i)
	{
		ctrl.recordFrameSample(26.0f, false);
	}
	ASSERT_FLOAT_EQ(ctrl.getCurrentScale(), 0.70f);

	// Simulate load straddling threshold: 16.0 ms at 0.70, 18.2 ms after stepping up.
	uint32_t lastUpSteps = ctrl.getStats().upSteps;
	int firstProbeFrames = -1;
	int secondProbeFrames = -1;
	int framesSinceStart = 0;
	int framesSinceDrop = 0;
	bool sawFirstDrop = false;
	for (int i = 0; i < 200; ++i)
	{
		const float sampleMs = (ctrl.getCurrentScale() > 0.71f) ? 18.2f : 16.0f;
		ctrl.recordFrameSample(sampleMs, false);
		++framesSinceStart;
		if (sawFirstDrop) ++framesSinceDrop;

		const uint32_t upSteps = ctrl.getStats().upSteps;
		if (upSteps > lastUpSteps)
		{
			if (firstProbeFrames < 0) firstProbeFrames = framesSinceStart;
			else if (secondProbeFrames < 0) { secondProbeFrames = framesSinceDrop; break; }
			lastUpSteps = upSteps;
		}
		if (firstProbeFrames >= 0 && !sawFirstDrop && ctrl.getCurrentScale() <= 0.71f)
		{
			sawFirstDrop = true;
			framesSinceDrop = 0;
		}
	}

	ASSERT_GT(firstProbeFrames, 0);
	ASSERT_GT(secondProbeFrames, 0);
	EXPECT_GT(secondProbeFrames, firstProbeFrames);
}

TEST(DynamicResolutionControllerTest, CpuToGpuToCpuTransitionResetsProbeBackoff)
{
	DynamicResolutionController ctrl;
	DynamicResolutionConfig cfg;
	cfg.enabled = true;
	cfg.targetFps = 60;
	cfg.minScale = 0.70f;
	cfg.maxScale = 1.00f;
	cfg.upHoldFrames = 10u;
	cfg.upCooldownFrames = 5u;
	cfg.downCooldownFrames = 2u;
	cfg.cpuMaxProbeBackoffFrames = 80u;
	ctrl.configure(cfg);

	// Drive down to 0.70 on CPU fallback.
	for (int i = 0; i < 40; ++i)
	{
		ctrl.recordFrameSample(26.0f, false);
	}
	ASSERT_FLOAT_EQ(ctrl.getCurrentScale(), 0.70f);

	// Trigger one failed CPU upward probe so backoff becomes active (> 0).
	uint32_t initialUps = ctrl.getStats().upSteps;
	bool sawDrop = false;
	for (int i = 0; i < 60; ++i)
	{
		const float sampleMs = (ctrl.getCurrentScale() > 0.71f) ? 18.2f : 16.0f;
		ctrl.recordFrameSample(sampleMs, false);
		if (ctrl.getStats().upSteps > initialUps && ctrl.getCurrentScale() <= 0.71f)
		{
			sawDrop = true;
			break;
		}
	}
	ASSERT_TRUE(sawDrop);

	// Drain downCooldownFrames so source transitions are processed, then switch CPU -> GPU -> CPU.
	for (uint32_t i = 0; i < cfg.downCooldownFrames; ++i)
	{
		ctrl.recordFrameSample(16.0f, false);
	}
	ctrl.recordFrameSample(15.5f, true);
	ctrl.recordFrameSample(16.0f, false);

	// With backoff cleared, CPU fallback must probe upward again within upHoldFrames (10) frames.
	const uint32_t upsAfterSwitch = ctrl.getStats().upSteps;
	for (uint32_t i = 1; i < cfg.upHoldFrames; ++i)
	{
		ctrl.recordFrameSample(16.0f, false);
	}
	EXPECT_GT(ctrl.getStats().upSteps, upsAfterSwitch);
}

TEST(DynamicResolutionControllerTest, CpuToGpuToCpuDuringCooldownResetsProbeBackoff)
{
	DynamicResolutionController ctrl;
	DynamicResolutionConfig cfg;
	cfg.enabled = true;
	cfg.targetFps = 60;
	cfg.minScale = 0.70f;
	cfg.maxScale = 1.00f;
	cfg.upHoldFrames = 10u;
	cfg.upCooldownFrames = 5u;
	cfg.downCooldownFrames = 2u;
	cfg.cpuMaxProbeBackoffFrames = 80u;
	ctrl.configure(cfg);

	for (int i = 0; i < 40; ++i)
	{
		ctrl.recordFrameSample(26.0f, false);
	}
	ASSERT_FLOAT_EQ(ctrl.getCurrentScale(), 0.70f);

	uint32_t initialUps = ctrl.getStats().upSteps;
	bool sawDrop = false;
	for (int i = 0; i < 60; ++i)
	{
		const float sampleMs = (ctrl.getCurrentScale() > 0.71f) ? 18.2f : 16.0f;
		ctrl.recordFrameSample(sampleMs, false);
		if (ctrl.getStats().upSteps > initialUps && ctrl.getCurrentScale() <= 0.71f)
		{
			sawDrop = true;
			break;
		}
	}
	ASSERT_TRUE(sawDrop);

	// Send GPU sample inside downCooldownFrames, then resume CPU samples.
	ctrl.recordFrameSample(15.5f, true);
	for (uint32_t i = 1; i < cfg.downCooldownFrames; ++i)
	{
		ctrl.recordFrameSample(16.0f, false);
	}

	const uint32_t upsAfterResume = ctrl.getStats().upSteps;
	for (uint32_t i = 0; i < cfg.upHoldFrames; ++i)
	{
		ctrl.recordFrameSample(16.0f, false);
	}
	EXPECT_GT(ctrl.getStats().upSteps, upsAfterResume);
}
