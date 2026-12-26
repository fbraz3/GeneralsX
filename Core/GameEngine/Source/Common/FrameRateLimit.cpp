/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2025 TheSuperHackers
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
#include "Common/FrameRateLimit.h"
#include "PlatformClock.h"

// GeneralsX @build BenderAI 12/02/2026 Platform-specific high-resolution timing
#ifndef _WIN32
#include <time.h>    // nanosleep
#endif
#if defined(__i386__) || defined(__x86_64__)
#include <immintrin.h>
#endif

static inline void cpuSpinRelax()
{
	// GeneralsX @performance Mr. Meeseeks 24/12/2026 Yield CPU pipeline during frame limiter spin wait.
#if defined(_WIN32)
	YieldProcessor();
#elif defined(__i386__) || defined(__x86_64__)
	_mm_pause();
#elif defined(__aarch64__)
	__asm__ __volatile__("yield");
#endif
}

FrameRateLimit::FrameRateLimit()
{
#ifdef _WIN32
	LARGE_INTEGER freq;
	LARGE_INTEGER start;
	QueryPerformanceFrequency(&freq);
	QueryPerformanceCounter(&start);
	m_freq = freq.QuadPart;
	m_start = start.QuadPart;
#else
	// GeneralsX @refactor felipebraz 18/12/2026 Use platform layer monotonic nanosecond helper
	m_freq = 1000000000; // nanoseconds per second
	m_start = Platform::GetMonotonicNanoseconds();
#endif
}

Real FrameRateLimit::wait(UnsignedInt maxFps)
{
	PROFILER_SECTION;

	// GeneralsX @bugfix BenderAI 11/05/2026 Validate FPS limit to prevent division by zero and underflow
	// Skip limiting if maxFps is 0 or extremely high (uncapped mode)
	if (maxFps == 0 || maxFps >= 1000000)
	{
		// Uncapped or invalid: just return elapsed time without limiting
#ifdef _WIN32
		LARGE_INTEGER tick;
		QueryPerformanceCounter(&tick);
		double elapsedSeconds = static_cast<double>(tick.QuadPart - m_start) / m_freq;
		m_start = tick.QuadPart;
		return (Real)elapsedSeconds;
#else
		const Int64 tickValue = Platform::GetMonotonicNanoseconds();
		double elapsedSeconds = static_cast<double>(tickValue - m_start) / static_cast<double>(m_freq);
		m_start = tickValue;
		return static_cast<Real>(elapsedSeconds);
#endif
	}

#ifdef _WIN32
	LARGE_INTEGER tick;
	QueryPerformanceCounter(&tick);
	double elapsedSeconds = static_cast<double>(tick.QuadPart - m_start) / m_freq;
	const double targetSeconds = 1.0 / maxFps;
	// GeneralsX @performance Mr. Meeseeks 24/12/2026 Tighten Windows spin-wait margin from 2.0 ms to 1.0 ms.
	const double sleepSeconds = targetSeconds - elapsedSeconds - 0.001;

	if (sleepSeconds > 0.0)
	{
		// Non busy wait with Munkee sleep
		DWORD dwMilliseconds = static_cast<DWORD>(sleepSeconds * 1000);
		Sleep(dwMilliseconds);
	}

	// Busy wait for remaining time
	do
	{
		cpuSpinRelax();
		QueryPerformanceCounter(&tick);
		elapsedSeconds = static_cast<double>(tick.QuadPart - m_start) / m_freq;
	}
	while (elapsedSeconds < targetSeconds);

	m_start = tick.QuadPart;
	return (Real)elapsedSeconds;
#else
	Int64 tickValue = Platform::GetMonotonicNanoseconds();
	double elapsedSeconds = static_cast<double>(tickValue - m_start) / static_cast<double>(m_freq);
	const double targetSeconds = 1.0 / maxFps;
	// GeneralsX @performance Mr. Meeseeks 24/12/2026 Tighten POSIX spin-wait margin from 2.0 ms to 0.5 ms.
	const double sleepSeconds = targetSeconds - elapsedSeconds - 0.0005;

	if (sleepSeconds > 0.0)
	{
		// Non busy wait with nanosleep
		struct timespec sleepTime;
		sleepTime.tv_sec = static_cast<time_t>(sleepSeconds);
		sleepTime.tv_nsec = static_cast<long>((sleepSeconds - sleepTime.tv_sec) * 1000000000);
		nanosleep(&sleepTime, nullptr);
	}

	// Busy wait for remaining time
	do
	{
		cpuSpinRelax();
		tickValue = Platform::GetMonotonicNanoseconds();
		elapsedSeconds = static_cast<double>(tickValue - m_start) / static_cast<double>(m_freq);
	}
	while (elapsedSeconds < targetSeconds);

	m_start = tickValue;
	return static_cast<Real>(elapsedSeconds);
#endif
}

void FrameRateLimit::reset()
{
#ifdef _WIN32
	LARGE_INTEGER tick;
	QueryPerformanceCounter(&tick);
	m_start = tick.QuadPart;
#else
	// GeneralsX @bugfix fullhead 18/12/2026 Anchor in nanoseconds like wait(), the QueryPerformanceCounter shim counts 100 ns units.
	m_start = Platform::GetMonotonicNanoseconds();
#endif
}


// GeneralsX @doc These are the selectable RENDER frame-rate cap presets (the "FPS Limit"
// option in the UI). The configured simulation profile sets the native logic rate.
//
// IMPORTANT for input responsiveness: the main loop services input (SDL poll ->
// GameClient::UPDATE message processing) exactly ONCE PER RENDER FRAME, and FramePacer::update()
// then sleeps to hold this cap. Consequently the render FPS cap also sets how often the mouse is
// sampled: a low cap (e.g. 30) makes mouse selection/dragging feel laggy and can make fast-moving
// units hard to click, because input is only polled ~cap times/second -- while the simulation
// advances on its own clock. A higher cap (60/120/...) does not speed up the game; it only
// makes input more responsive. (Root cause of a long "mouse input is delayed" investigation.)
const UnsignedInt RenderFpsPreset::s_fpsValues[] = {
	30, 50, 56, 60, 65, 70, 72, 75, 80, 85, 90, 100, 110, 120, 144, 240, 480, UncappedFpsValue };

UnsignedInt RenderFpsPreset::getNextFpsValue(UnsignedInt value)
{
	const Int first = 0;
	const Int last = ARRAY_SIZE(s_fpsValues) - 1;
	for (Int i = first; i < last; ++i)
	{
		if (value >= s_fpsValues[i] && value < s_fpsValues[i + 1])
		{
			return s_fpsValues[i + 1];
		}
	}
	return s_fpsValues[last];
}

UnsignedInt RenderFpsPreset::getPrevFpsValue(UnsignedInt value)
{
	const Int first = 0;
	const Int last = ARRAY_SIZE(s_fpsValues) - 1;
	for (Int i = last; i > first; --i)
	{
		if (value <= s_fpsValues[i] && value > s_fpsValues[i - 1])
		{
			return s_fpsValues[i - 1];
		}
	}
	return s_fpsValues[first];
}

UnsignedInt RenderFpsPreset::changeFpsValue(UnsignedInt value, FpsValueChange change)
{
	switch (change)
	{
	default:
	case FpsValueChange_Increase: return getNextFpsValue(value);
	case FpsValueChange_Decrease: return getPrevFpsValue(value);
	}
}


UnsignedInt LogicTimeScaleFpsPreset::getNextFpsValue(UnsignedInt value)
{
	return value + StepFpsValue;
}

UnsignedInt LogicTimeScaleFpsPreset::getPrevFpsValue(UnsignedInt value)
{
	// GeneralsX @fix Codex 26/11/2026 Guard the unsigned decrement for very low experimental game speeds.
	if ((LOGICFRAMES_PER_SECOND != BaseFps && value < StepFpsValue) || value - StepFpsValue < MinFpsValue)
	{
		return MinFpsValue;
	}
	else
	{
		return value - StepFpsValue;
	}
}

UnsignedInt LogicTimeScaleFpsPreset::changeFpsValue(UnsignedInt value, FpsValueChange change)
{
	switch (change)
	{
	default:
	case FpsValueChange_Increase: return getNextFpsValue(value);
	case FpsValueChange_Decrease: return getPrevFpsValue(value);
	}
}
