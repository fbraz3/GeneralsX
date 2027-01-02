/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "SimulationRateTest.h"

#include "Common/FramePacer.h"
#include "GameClient/VisualTiming.h"
#include "W3DDevice/GameClient/W3DView.h"

namespace
{
class VisualPacer : public FramePacer
{
public:
	void setElapsed(Real seconds) { m_updateTime = seconds; }
	Int cameraSteps(double &remainder) const
	{
		return takeScriptedCameraFrames(getActualLogicTimeScaleOverFpsRatio(IgnoreFrozenTime), remainder);
	}
};

class ScriptedPitchView : public W3DView
{
public:
	void pitchCamera(Real, Int milliseconds, Real, Real) override { pitchMilliseconds = milliseconds; }
	Int pitchMilliseconds = 0;
};
}

// GeneralsX @bugfix Captain97r 09/12/2026 Check the duration passed from a scripted rotation to its pitch modifier across replays.
TEST(VisualTiming, ScriptedRotationUsesTheActiveReplayClock)
{
	ScriptedPitchView view;
	view.View::setUserControlled(false); // The scripted camera already owns the view, so no terrain lookup is needed.
	for (Int rate : {30, 60, 30})
	{
		SCOPED_TRACE(rate);
		prepareSimulationRateForGame(rate);
		view.rotateCamera(1.0f, 55, 0.0f, 0.0f);
		view.cameraModFinalPitch(1.0f, 0.0f, 0.0f);
		// 55 ms contains one whole camera frame at 30 Hz and three at 60 Hz.
		EXPECT_EQ(rate == 30 ? 33 : 50, view.pitchMilliseconds);
	}
	prepareSimulationRateForGame(DefaultSimulationRate);
}

// GeneralsX @feature Captain97r 02/01/2027 Cover both clocks independently of the startup rate.
class VisualTimingAtRate : public SimulationRateTest {};
INSTANTIATE_TEST_SUITE_P(Clocks, VisualTimingAtRate, testing::Values(30, 60));

TEST_P(VisualTimingAtRate, BeaconAndRiverAdvanceByThirtyAuthoredFramesInOneSecond)
{
	VisualPacer pacer;
	for (const Int fps : {30, 45, 60, 120})
	{
		SCOPED_TRACE(fps);
		pacer.setElapsed(1.0f / fps);
		Real beacon = 0.0f;
		Real river = 0.0f;
		for (Int frame = 0; frame < fps; ++frame)
		{
			const Real step = pacer.getActualLogicTimeScaleOverFpsRatio();
			beacon += logicRateFromBaseRate(0.25f) * step;
			river += 0.002f * logicRateFromBaseRate(step);
		}
		EXPECT_NEAR(7.5f, beacon, 0.0001f);
		EXPECT_NEAR(0.06f, river, 0.000001f);
	}
	pacer.setTimeFrozen(true);
	EXPECT_FLOAT_EQ(0.0f, pacer.getActualLogicTimeScaleOverFpsRatio());
}

TEST_P(VisualTimingAtRate, ShakeChangesPhaseOncePerThirtyHertzRender)
{
	const Int ticks = logicFramesFromBaseFrames(1);
	for (Int render = 0; render < BaseFps; ++render)
	{
		Int advances = 0;
		for (Int tick = render * ticks; tick < (render + 1) * ticks; ++tick)
			if (isCameraShakeFrame(tick))
				++advances;
		EXPECT_EQ(1, advances);
	}
}

// GeneralsX @feature Captain97r 02/01/2027 Exercise the frozen camera at 60 Hz in every build.
TEST(VisualTiming, ScriptedCameraConsumesElapsedFramesWhileTheWorldIsFrozen)
{
	prepareSimulationRateForGame(60);
	VisualPacer pacer;
	pacer.setTimeFrozen(true);
	for (const Int fps : {30, 45, 60, 120})
	{
		SCOPED_TRACE(fps);
		pacer.setElapsed(1.0f / fps);
		double remainder = 0.0;
		Int steps = 0;
		for (Int frame = 0; frame < fps; ++frame)
			steps += pacer.cameraSteps(remainder);
		EXPECT_EQ(LOGICFRAMES_PER_SECOND, steps);
	}

	double remainder = 0.0;
	pacer.setElapsed(0.0f);
	EXPECT_EQ(0, pacer.cameraSteps(remainder));
	pacer.setElapsed(0.5f / LOGICFRAMES_PER_SECOND);
	EXPECT_EQ(0, pacer.cameraSteps(remainder));
	pacer.setGameHalted(true);
	EXPECT_EQ(0, pacer.cameraSteps(remainder));
	pacer.setGameHalted(false);
	EXPECT_EQ(1, pacer.cameraSteps(remainder));
	pacer.setElapsed(3.0f / LOGICFRAMES_PER_SECOND);
	EXPECT_EQ(3, pacer.cameraSteps(remainder));
	prepareSimulationRateForGame(DefaultSimulationRate);
}
