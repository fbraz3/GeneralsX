/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2025 Electronic Arts Inc.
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
#include "PreRTS.h"

#include "Common/FramePacer.h"
#include <limits>

#include "GameClient/View.h"

#include "GameLogic/GameLogic.h"
#include "GameLogic/ScriptEngine.h"

#include "GameNetwork/NetworkDefs.h"
#include "GameNetwork/NetworkInterface.h"

#include <Utility/algorithm_adapter.h>


namespace
{
Int nativeRate = DefaultSimulationRate;
Real framesPerMillisecond = Real(DefaultSimulationRate) / Real(MSEC_PER_SECOND);
Real millisecondsPerFrame = Real(MSEC_PER_SECOND) / Real(DefaultSimulationRate);
Real framesPerSecond = Real(DefaultSimulationRate);
Real secondsPerFrame = 1.0f / Real(DefaultSimulationRate);
} // namespace

Int const& LOGICFRAMES_PER_SECOND = nativeRate;
Real const& LOGICFRAMES_PER_MSEC_REAL = framesPerMillisecond;
Real const& MSEC_PER_LOGICFRAME_REAL = millisecondsPerFrame;
Real const& LOGICFRAMES_PER_SECONDS_REAL = framesPerSecond;
Real const& SECONDS_PER_LOGICFRAME_REAL = secondsPerFrame;

// GeneralsX @feature Captain97r 05/12/2026 Change native simulation units only when starting or clearing a world.
void prepareSimulationRateForGame(Int rate)
{
	nativeRate = rate == 60 ? 60 : BaseFps;
	framesPerMillisecond = Real(nativeRate) / Real(MSEC_PER_SECOND);
	millisecondsPerFrame = Real(MSEC_PER_SECOND) / nativeRate;
	framesPerSecond = Real(nativeRate);
	secondsPerFrame = 1.0f / nativeRate;
}

FramePacer* TheFramePacer = nullptr;

FramePacer::FramePacer()
{
	// GeneralsX @bugfix BenderAI 11/05/2026 Protect Windows-specific timer API calls
#ifdef _WIN32
	// Set the time slice size to 1 ms.
	timeBeginPeriod(1);
#endif

	m_maxFPS = BaseFps;
	m_logicTimeScaleFPS = LOGICFRAMES_PER_SECOND;
	m_updateTime = 1.0f / (Real)BaseFps; // initialized to something to avoid division by zero on first use
	m_logicFramePhase = 1.0f;
	m_enableFpsLimit = FALSE;
	// GeneralsX @tweak felipebraz 20/06/2026 Enable logic time scale by default to decouple gameplay tick rate from render FPS
	m_enableLogicTimeScale = TRUE;
	m_isTimeFrozen = FALSE;
	m_isGameHalted = FALSE;
}

FramePacer::~FramePacer()
{
	// GeneralsX @bugfix BenderAI 11/05/2026 Protect Windows-specific timer API calls
#ifdef _WIN32
	// Restore the previous time slice for Windows.
	timeEndPeriod(1);
#endif
}

void FramePacer::update()
{
	// Uses a high resolution counter to cap the frame rate more accurately to the desired limit than retail did.
#if defined(__EMSCRIPTEN__)
	m_updateTime = m_frameRateLimit.wait(RenderFpsPreset::UncappedFpsValue);
#else
	const UnsignedInt maxFps = getActualFramesPerSecondLimit();
	m_updateTime = m_frameRateLimit.wait(maxFps);
#endif

	if (TheGameLogic != nullptr)
	{
		// Set or advance the logic frame phase by the render step that the next update will draw.
		// It is capped at a whole logic frame, because the render steps in between can add up to more than one.
		// Consumers are expected to interpolate towards the next logic frame and not extrapolate past it.
		const Real timeScale = getActualLogicTimeScaleOverFpsRatio();

		if (TheGameLogic->hasUpdated())
		{
			m_logicFramePhase = std::min(1.0f, timeScale);
		}
		else
		{
			m_logicFramePhase = std::min(m_logicFramePhase + timeScale, 1.0f);
		}
	}
}

void FramePacer::reset()
{
	m_frameRateLimit.reset();
	m_updateTime = 1.0f / (Real)getActualFramesPerSecondLimit();
	m_logicFramePhase = 1.0f;
	m_pendingOfflineFrames = 0.0;
}

void FramePacer::setFramesPerSecondLimit( Int fps )
{
	// GeneralsX @bugfix Captain97r 12/12/2026 The standalone pacing tests run before global data is initialized.
	DEBUG_LOG(("FramePacer::setFramesPerSecondLimit() - setting max fps to %d (TheGlobalData->m_useFpsLimit == %d)",
		fps, TheGlobalData && TheGlobalData->m_useFpsLimit));
	m_maxFPS = fps;
}

Int FramePacer::getFramesPerSecondLimit()  const
{
	return m_maxFPS;
}

void FramePacer::enableFramesPerSecondLimit( Bool enable )
{
	m_enableFpsLimit = enable;
}

Bool FramePacer::isFramesPerSecondLimitEnabled() const
{
	return m_enableFpsLimit;
}

Bool FramePacer::isActualFramesPerSecondLimitEnabled() const
{
	Bool allowFpsLimit = true;

	if (TheTacticalView != nullptr)
	{
		allowFpsLimit &= TheTacticalView->getTimeMultiplier()<=1 && !TheScriptEngine->isTimeFast();
	}

	if (TheGameLogic != nullptr)
	{
#if defined(_ALLOW_DEBUG_CHEATS_IN_RELEASE)
		allowFpsLimit &= !(!TheGameLogic->isGamePaused() && TheGlobalData->m_TiVOFastMode);
#else	//always allow this cheat key if we're in a replay game.
		allowFpsLimit &= !(!TheGameLogic->isGamePaused() && TheGlobalData->m_TiVOFastMode && TheGameLogic->isInReplayGame());
#endif
	}

	allowFpsLimit &= TheGlobalData->m_useFpsLimit;
	allowFpsLimit &= isFramesPerSecondLimitEnabled();

	return allowFpsLimit;
}

Int FramePacer::getActualFramesPerSecondLimit() const
{
	if (!isActualFramesPerSecondLimitEnabled())
		return RenderFpsPreset::UncappedFpsValue;
	// GeneralsX @feature Codex 26/11/2026 Lockstep services at most one network frame per render.
	if (LOGICFRAMES_PER_SECOND != BaseFps && TheNetwork && getFramesPerSecondLimit() < LOGICFRAMES_PER_SECOND)
		return LOGICFRAMES_PER_SECOND;
	return getFramesPerSecondLimit();
}

Real FramePacer::getUpdateTime()  const
{
	return m_updateTime;
}

Real FramePacer::getUpdateFps()  const
{
	return 1.0f / m_updateTime;
}

Real FramePacer::getBaseOverUpdateFpsRatio(Real minUpdateFps)
{
	// Update fps is floored to default 5 fps, 200 ms.
	// Useful to prevent insane ratios on frame spikes/stalls.
	return (Real)BaseFps / std::max(getUpdateFps(), minUpdateFps);
}

void FramePacer::setTimeFrozen(Bool frozen)
{
	m_isTimeFrozen = frozen;
}

void FramePacer::setGameHalted(Bool halted)
{
	m_isGameHalted = halted;
}

Bool FramePacer::isTimeFrozen() const
{
	return m_isTimeFrozen;
}

Bool FramePacer::isGameHalted() const
{
	return m_isGameHalted;
}

Bool FramePacer::isLogicFastForwarding() const
{
#if defined(_ALLOW_DEBUG_CHEATS_IN_RELEASE)
	return TheGlobalData->m_TiVOFastMode;
#else
	return TheGlobalData->m_TiVOFastMode && TheGameLogic->isInReplayGame();
#endif
}

void FramePacer::setLogicTimeScaleFps( Int fps )
{
	m_logicTimeScaleFPS = fps;
}

// GeneralsX @feature Codex 22/11/2026 Retain the native clock when the render cap changes during a match.
void FramePacer::configureGameLogicRate(Int fps)
{
	setLogicTimeScaleFps(fps);
	m_pendingOfflineFrames = 0.0;
	enableLogicTimeScale(getSimulationRate() == 60 || fps < getFramesPerSecondLimit());
}

// GeneralsX @feature Captain97r 12/12/2026 Use the same 30-based game speed for new and restored skirmishes.
void FramePacer::configureSkirmishLogicRate(Int gameSpeed)
{
	const Int maximumSpeed = (std::numeric_limits<Int>::max)() / logicFramesFromBaseFrames(1);
	configureOfflineTickRate(gameSpeed > 0 ? logicFramesFromBaseFrames(std::min(gameSpeed, maximumSpeed)) : LOGICFRAMES_PER_SECOND);
}

// GeneralsX @bugfix Captain97r 12/12/2026 A paused game reports zero actual FPS. Without scaling, one tick runs per render.
Int FramePacer::getOfflineTickRate() const
{
	if (!isLogicTimeScaleEnabled() && m_maxFPS > 0 && m_maxFPS < Int(RenderFpsPreset::UncappedFpsValue))
		return m_maxFPS;
	return getLogicTimeScaleFps();
}

// GeneralsX @bugfix Captain97r 12/12/2026 Apply a live tick rate without scaling it a second time during load.
void FramePacer::configureOfflineTickRate(Int tickRate)
{
	// The retail loop services at most one logic tick per render.
	if (LOGICFRAMES_PER_SECOND == BaseFps && getFramesPerSecondLimit() < tickRate)
		setFramesPerSecondLimit(tickRate);

	configureGameLogicRate(tickRate);
}

// GeneralsX @bugfix Codex 23/11/2026 Keep speed hotkeys usable when normal play needs multiple ticks per render.
void FramePacer::changeOfflineLogicTimeScale(FpsValueChange change)
{
	const Int configuredCap = getFramesPerSecondLimit();
	const UnsignedInt renderCap = configuredCap > 0 ? std::min<Int>(configuredCap, RenderFpsPreset::UncappedFpsValue) : RenderFpsPreset::UncappedFpsValue;
	const Bool useRenderClockAtLimit = renderCap > UnsignedInt(LOGICFRAMES_PER_SECOND) &&
		(!isLogicTimeScaleEnabled() || UnsignedInt(getLogicTimeScaleFps()) <= renderCap);
	const UnsignedInt step = LogicTimeScaleFpsPreset::StepFpsValue;
	const UnsignedInt roundedRenderCap = ((renderCap + step - 1) / step) * step;
	const UnsignedInt limit = useRenderClockAtLimit ? roundedRenderCap : renderCap * MaxCatchUpFrames;
	const UnsignedInt current = isLogicTimeScaleEnabled() ? getLogicTimeScaleFps() : roundedRenderCap;
	const UnsignedInt next = std::min(limit, LogicTimeScaleFpsPreset::changeFpsValue(std::min(current, limit), change));

	// Above normal speed a fast renderer can still run one tick per render at its cap.
	const Bool enabled = !useRenderClockAtLimit || next < renderCap;
	if (isLogicTimeScaleEnabled() || enabled)
		setLogicTimeScaleFps(next);
	enableLogicTimeScale(enabled);
}

// GeneralsX @feature Codex 23/11/2026 Advance offline simulation in whole steps, retaining the fractional remainder.
Int FramePacer::takeOfflineLogicFrames(Bool fastMode)
{
	// A script can freeze the world while its own timers still need to advance.
	if (m_isGameHalted || (m_enableLogicTimeScale && m_logicTimeScaleFPS <= 0))
	{
		m_pendingOfflineFrames = 0.0;
		return 0;
	}

	if (fastMode || !m_enableLogicTimeScale)
	{
		m_pendingOfflineFrames = 0.0;
		return 1;
	}

	// Discard excess wall time after a long stall so the next render can still service input.
	if (!(m_updateTime > 0.0f))
		return 0;
	m_pendingOfflineFrames += std::min(double(MaxCatchUpFrames), double(m_updateTime) * m_logicTimeScaleFPS);
	const Int due = static_cast<Int>(m_pendingOfflineFrames);
	m_pendingOfflineFrames -= due;
	return due;
}


Int FramePacer::getLogicTimeScaleFps() const
{
	return m_logicTimeScaleFPS;
}

void FramePacer::enableLogicTimeScale( Bool enable )
{
	m_enableLogicTimeScale = enable;
}

Bool FramePacer::isLogicTimeScaleEnabled() const
{
	return m_enableLogicTimeScale;
}

Int FramePacer::getActualLogicTimeScaleFps(LogicTimeQueryFlags flags) const
{
	if (m_isTimeFrozen && (flags & IgnoreFrozenTime) == 0)
	{
		return 0;
	}

	if (m_isGameHalted && (flags & IgnoreHaltedGame) == 0)
	{
		return 0;
	}

	if (TheNetwork != nullptr)
	{
		return TheNetwork->getFrameRate();
	}

	// GeneralsX @feature felipebraz 17/09/2026 Ensure LAN/Online multiplayer always uses standard logic rate (#281)
	if (TheGameLogic != nullptr && TheGameLogic->isInMultiplayerGame())
	{
		return LOGICFRAMES_PER_SECOND;
	}

	if (isLogicTimeScaleEnabled())
	{
		return getLogicTimeScaleFps();
	}

	// Returns uncapped value to align with the render update as per the original game behavior.
	return RenderFpsPreset::UncappedFpsValue;
}

Real FramePacer::getActualLogicTimeScaleRatio(LogicTimeQueryFlags flags) const
{
	return (Real)getActualLogicTimeScaleFps(flags) / LOGICFRAMES_PER_SECONDS_REAL;
}

Real FramePacer::getActualLogicTimeScaleOverFpsRatio(LogicTimeQueryFlags flags) const
{
	if (getSimulationRate() == 60)
	{
		// Network lockstep grants at most one update per render iteration.
		const Real limit = TheNetwork || !m_enableLogicTimeScale ? 1.0f : Real(MaxCatchUpFrames);
		return std::min(limit, Real(getActualLogicTimeScaleFps(flags)) * m_updateTime);
	}
	else
	{
		// Clamps ratio to min 1, because the logic frame rate is currently capped by the render frame rate.
		return std::min((Real)getActualLogicTimeScaleFps(flags) / getUpdateFps(), 1.0f);
	}
}

Real FramePacer::getLogicTimeStepSeconds(LogicTimeQueryFlags flags) const
{
	return SECONDS_PER_LOGICFRAME_REAL * getActualLogicTimeScaleOverFpsRatio(flags);
}

Real FramePacer::getLogicTimeStepMilliseconds(LogicTimeQueryFlags flags) const
{
	return MSEC_PER_LOGICFRAME_REAL * getActualLogicTimeScaleOverFpsRatio(flags);
}

Real FramePacer::getLogicFramePhase() const
{
	return m_logicFramePhase;
}
