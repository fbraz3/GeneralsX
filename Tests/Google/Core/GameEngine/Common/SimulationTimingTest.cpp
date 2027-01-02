/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <cmath>
#include "SimulationRateTest.h"

#include "GameLogic/PhysicsTimeStep.h"
#include "GameLogic/WeaponTiming.h"
#include "Common/FramePacer.h"
#include "Common/AudioEventRTS.h"
#include "Common/AudioRequest.h"

// GeneralsX @feature Captain97r 12/12/2026 Game speed remains independent of the offline simulation rate.
TEST(SimulationTiming, SkirmishSpeedScalesWithEachWorld)
{
	FramePacer pacer;
	for (Int rate : {30, 60, 30})
	{
		prepareSimulationRateForGame(rate);
		for (Int speed : {15, 30, 60, 0})
		{
			pacer.configureSkirmishLogicRate(speed);
			EXPECT_EQ(speed > 0 ? speed * rate / BaseFps : rate, pacer.getLogicTimeScaleFps());
		}
	}
	prepareSimulationRateForGame(DefaultSimulationRate);
}

// GeneralsX @feature Captain97r 02/01/2027 Cover both clocks independently of the startup rate.
class SimulationTimingAtRate : public SimulationRateTest {};
INSTANTIATE_TEST_SUITE_P(Clocks, SimulationTimingAtRate, testing::Values(30, 60));

TEST_P(SimulationTimingAtRate, ModUnitsUseWallClockSeconds)
{
	const float steps = LOGICFRAMES_PER_SECONDS_REAL;
	EXPECT_FLOAT_EQ(ConvertDurationFromMsecsToFrames(10000.0f), steps * 10.0f); // oil derrick
	EXPECT_FLOAT_EQ(ConvertDurationFromMsecsToFrames(100.0f), steps * 0.1f); // poison damage
	EXPECT_FLOAT_EQ(ConvertVelocityInSecsToFrames(300.0f) * steps, 300.0f);
	EXPECT_FLOAT_EQ(ConvertAccelerationInSecsToFrames(450.0f) * steps * steps, 450.0f);
	EXPECT_FLOAT_EQ(logicFramesFromBaseFrames(3) / steps, 0.1f); // unit path request debounce
}

TEST_P(SimulationTimingAtRate, DragRetainsRetailVelocityOverOneSecond)
{
	const float authoredFractions[] = { -1.0f, 0.0f, 0.00001f, 0.01f, 0.15f, 0.65f, 0.8f, 0.99f, 3.0f };
	for (const float baseFriction : authoredFractions)
	{
		SCOPED_TRACE(baseFriction);
		for (const float minimum : { 0.0f, 0.01f })
		{
			const float stepLoss = physicsFrictionForStep(logicRateFromBaseRate(baseFriction), minimum, 0.99f);
			float remaining = 1.0f;
			for (int i = 0; i < LOGICFRAMES_PER_SECOND; ++i)
				remaining *= 1.0f - stepLoss;
			const float clamped = std::fmin(0.99f, std::fmax(minimum, baseFriction));
			EXPECT_NEAR(remaining, std::pow(1.0f - clamped, BaseFps), 1e-5f);
		}
	}
}

TEST_P(SimulationTimingAtRate, AutomaticFireKeepsSalvosAndExplicitDeadlines)
{
	const UnsignedInt fired = 100;
	const UnsignedInt nextRetailTick = fired + logicFramesFromBaseFrames(1);
	EXPECT_FALSE(weaponIsBetweenZeroDelayShots(fired, fired, fired)); // same-tick salvo
	EXPECT_FALSE(weaponIsBetweenZeroDelayShots(1, 0, 0)); // new weapon
	EXPECT_FALSE(weaponIsBetweenZeroDelayShots(fired + 1, fired, fired + 1)); // explicit cooldown or reload
	EXPECT_FALSE(weaponIsBetweenZeroDelayShots(nextRetailTick, fired, fired));
	for (UnsignedInt frame = fired + 1; frame < nextRetailTick; ++frame)
		EXPECT_TRUE(weaponIsBetweenZeroDelayShots(frame, fired, fired));
}

TEST_P(SimulationTimingAtRate, WeaponBonusesPreserveRetailShotAndReloadCadence)
{
	const Int ticks = logicFramesFromBaseFrames(1);
	const Int fiftyMilliseconds = static_cast<Int>(std::ceil(ConvertDurationFromMsecsToFrames(50.0f)));
	EXPECT_EQ(2, baseFramesFromLogicDuration(fiftyMilliseconds));
	EXPECT_EQ(2 * ticks, weaponCooldownInLogicFrames(baseFramesFromLogicDuration(fiftyMilliseconds), 1.0f));
	EXPECT_EQ(ticks, weaponCooldownInLogicFrames(baseFramesFromLogicDuration(fiftyMilliseconds), 1.5f));
	EXPECT_EQ(3 * ticks, weaponCooldownInLogicFrames(5, 1.5f));
}

// GeneralsX @bugfix Captain97r 12/12/2026 Reloading a paused game must preserve the hotkey speed in native ticks.
TEST(SimulationTiming, RestoreOfflineSpeedAfterPause)
{
	for (Int rate : {30, 60})
	{
		prepareSimulationRateForGame(rate);
		FramePacer pacer;
		pacer.setFramesPerSecondLimit(120);
		pacer.configureSkirmishLogicRate(30);
		pacer.changeOfflineLogicTimeScale(FpsValueChange_Decrease);
		pacer.setGameHalted(true);
		const Int speed = pacer.getOfflineTickRate();
		EXPECT_EQ(rate - 5, speed);

		pacer.configureGameLogicRate(rate);
		pacer.setFramesPerSecondLimit(60);
		pacer.configureOfflineTickRate(speed);
		pacer.setGameHalted(false);
		EXPECT_EQ(speed, pacer.getLogicTimeScaleFps());
		EXPECT_TRUE(pacer.isLogicTimeScaleEnabled());
	}
	prepareSimulationRateForGame(DefaultSimulationRate);
}

TEST(SimulationTiming, RestoreOfflineSpeedBoundToRenderCap)
{
	prepareSimulationRateForGame(30);
	FramePacer pacer;
	pacer.setFramesPerSecondLimit(75);
	pacer.enableLogicTimeScale(false);
	const Int speed = pacer.getOfflineTickRate();
	EXPECT_EQ(75, speed);
	pacer.setFramesPerSecondLimit(60);
	pacer.configureOfflineTickRate(speed);
	EXPECT_EQ(75, pacer.getFramesPerSecondLimit());
	EXPECT_FALSE(pacer.isLogicTimeScaleEnabled());
	prepareSimulationRateForGame(DefaultSimulationRate);
}

// GeneralsX @bugfix Captain97r 02/01/2027 Exercise the 60 Hz clock independently of the initial rate.
TEST(SimulationTiming, OfflineSimulationTracksWallTimeAtDifferentRenderRates)
{
	class OfflinePacer : public FramePacer
	{
	public:
		Int advance(Real seconds)
		{
			m_updateTime = seconds;
			return takeOfflineLogicFrames(false);
		}
	};
	prepareSimulationRateForGame(60);
	for (Int renderFps : {30, 45, 60, 120})
	{
		OfflinePacer pacer;
		pacer.setFramesPerSecondLimit(renderFps);
		pacer.configureGameLogicRate(LOGICFRAMES_PER_SECOND);
		Int frames = 0;
		for (Int i = 0; i < renderFps * 10; ++i)
			frames += pacer.advance(1.0f / renderFps);
		EXPECT_EQ(LOGICFRAMES_PER_SECOND * 10, frames);
		pacer.setGameHalted(true);
		EXPECT_EQ(0, pacer.advance(10.0f));
		pacer.setGameHalted(false);
		EXPECT_EQ(0, pacer.advance(-1.0f));
		pacer.setTimeFrozen(true); // Script countdowns still run while the world is frozen.
		EXPECT_EQ(1, pacer.advance(1.0f / LOGICFRAMES_PER_SECOND));
	}
	prepareSimulationRateForGame(DefaultSimulationRate);
}

TEST_P(SimulationTimingAtRate, SoundLoopsKeepTheRetailImmediateRestartThreshold)
{
	EXPECT_FALSE(AudioRequest::shouldQueueLoop(20.0f));
	EXPECT_TRUE(AudioRequest::shouldQueueLoop(34.0f));
}

// GeneralsX @feature Captain97r 02/01/2027 Select the elapsed-time audio path at runtime.
TEST(SimulationTiming, NonPositiveAudioDelayIsReadyAndClearedWithoutWaiting)
{
	prepareSimulationRateForGame(60);
	AudioRequest *request = newInstance(AudioRequest);
	request->m_pendingEvent.Assign_No_Add_Ref(newInstance(DynamicAudioEventRTS));
	for (Real delay : {0.0f, -4.5f})
	{
		SCOPED_TRACE(delay);
		request->m_pendingEvent->decrementDelay(-delay);
		EXPECT_TRUE(request->isReadyToProcess(request->m_queuedAtMs));
		EXPECT_FLOAT_EQ(0.0f, request->m_pendingEvent->getDelay());
	}
	deleteInstance(request);
	prepareSimulationRateForGame(DefaultSimulationRate);
}

TEST(SimulationTiming, DelayedAudioUsesTimeSinceEnqueueAtEveryRenderRate)
{
	prepareSimulationRateForGame(60);
	for (UnsignedInt fps : {30u, 60u, 120u})
	{
		SCOPED_TRACE(fps);
		AudioRequest *request = newInstance(AudioRequest);
		request->m_pendingEvent.Assign_No_Add_Ref(newInstance(DynamicAudioEventRTS));
		request->m_pendingEvent->decrementDelay(-1000.0f);
		request->m_queuedAtMs = 0xffffff00u; // The millisecond counter wraps during this delay.
		for (UnsignedInt frame = 0; frame < fps; ++frame)
			EXPECT_FALSE(request->isReadyToProcess(request->m_queuedAtMs + frame * 1000 / fps));
		EXPECT_TRUE(request->m_requiresCheckForSample);
		EXPECT_TRUE(request->isReadyToProcess(request->m_queuedAtMs + 1000));
		EXPECT_FLOAT_EQ(0.0f, request->m_pendingEvent->getDelay());
		EXPECT_TRUE(request->isReadyToProcess(request->m_queuedAtMs + 1400));
		deleteInstance(request);
	}
	prepareSimulationRateForGame(DefaultSimulationRate);
}
