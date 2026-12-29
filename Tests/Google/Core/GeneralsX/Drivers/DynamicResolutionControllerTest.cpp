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
