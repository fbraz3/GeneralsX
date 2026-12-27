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

////////////////////////////////////////////////////////////////////////////////
//
//  PerfStats.h
//  Lightweight, zero-game-dependency runtime performance telemetry & CSV logger.
//  GeneralsX @feature Mr. Meeseeks 24/12/2026 Add low-overhead perf stats for bottleneck analysis
//
////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>

namespace GeneralsX
{
namespace Diagnostics
{
namespace PerfStats
{

struct Snapshot
{
	uint64_t frames = 0u;
	uint64_t logicUs = 0u;
	uint64_t clientUs = 0u;
	uint64_t renderUs = 0u;
	uint64_t audioUs = 0u;
	uint64_t presentUs = 0u;
	uint64_t deepCrcUs = 0u;
	uint64_t drawCalls = 0u;
	uint64_t dx8DrawCalls = 0u;
	uint64_t upDrawCalls = 0u;
	uint64_t vertexUniformRebuilds = 0u;
	uint64_t setRenderStateCalls = 0u;
	uint64_t setRenderStateSkipped = 0u;
	uint64_t textureUploads = 0u;
	uint64_t bufferUploads = 0u;
	uint64_t passBreaks = 0u;
	uint64_t audioDecodes = 0u;
	uint64_t audioCacheHits = 0u;
	uint64_t deepCrcCalls = 0u;
	// GeneralsX @performance Mr. Meeseeks 26/12/2026 Wave 6 & Wave 7 nanosecond sub-phase timers
	uint64_t skinRenderNs = 0u;
	uint64_t rigidRenderNs = 0u;
	uint64_t particlesNs = 0u;
	uint64_t treeShadowNs = 0u;
	uint64_t projShadowNs = 0u;
	uint64_t sleepyUpdatesNs = 0u;
	uint64_t aiUpdateNs = 0u;
	uint64_t partitionUpdateNs = 0u;
	uint64_t pathfindNs = 0u;
	uint64_t pathfindCalls = 0u;
	uint64_t partitionQueryNs = 0u;
	uint64_t partitionQueryCalls = 0u;
	// GeneralsX @performance Mr. Meeseeks 26/12/2026 Additional render sub-phase timers for other_rp breakdown
	uint64_t volShadowNs = 0u;
	uint64_t terrainNs = 0u;
	uint64_t waterNs = 0u;
	uint64_t postProcNs = 0u;
	uint64_t sortingNs = 0u;
	uint64_t ui2dNs = 0u;
	// GeneralsX @performance Mr. Meeseeks 26/12/2026 Wave 6.1 hardware rigid instancing counters
	uint64_t instancedDraws = 0u;
	uint64_t instancedInstances = 0u;
	// GeneralsX @performance Mr. Meeseeks 26/12/2026 Wave 6.3 GPU billboard particle counters
	uint64_t billboardDraws = 0u;
	uint64_t billboardInstances = 0u;
	double avgFrameMs = 0.0;
	double p95FrameMs = 0.0;
	double maxFrameMs = 0.0;
	double fps = 0.0;
};

namespace detail
{
extern std::atomic<bool> g_enabled;
extern std::atomic<bool> g_envInitialized;
} // namespace detail

void initializeFromEnv();
void enable(const char *csvPath = nullptr);
void disable();
void shutdown();
void resetForTesting();
void flushNow();

inline bool isEnabled() noexcept
{
	if (!detail::g_envInitialized.load(std::memory_order_acquire))
	{
		initializeFromEnv();
	}
	return detail::g_enabled.load(std::memory_order_relaxed);
}

void addLogicUs(uint64_t us);
void addClientUs(uint64_t us);
void addRenderUs(uint64_t us);
void addAudioUs(uint64_t us);
void addPresentUs(uint64_t us);
void addDeepCrcUs(uint64_t us);

void incDrawCall();
void addDx8DrawCalls(uint64_t count);
void incUpDrawCall();
void incVertexUniformRebuild();
void incSetRenderStateCall();
void incSetRenderStateSkipped();
void incTextureUpload();
void incBufferUpload();
void incPassBreak();
void incAudioDecode();
void incAudioCacheHit();
void incDeepCrcCall();

void addSkinRenderNs(uint64_t ns);
void addRigidRenderNs(uint64_t ns);
void addParticlesNs(uint64_t ns);
void addTreeShadowNs(uint64_t ns);
void addProjShadowNs(uint64_t ns);

void addSleepyUpdatesNs(uint64_t ns);
void addAiUpdateNs(uint64_t ns);
void addPartitionUpdateNs(uint64_t ns);
void addPathfindNs(uint64_t ns);
void incPathfindCall();
void addPartitionQueryNs(uint64_t ns);
void incPartitionQueryCall();

void addVolShadowNs(uint64_t ns);
void addTerrainNs(uint64_t ns);
void addWaterNs(uint64_t ns);
void addPostProcNs(uint64_t ns);
void addSortingNs(uint64_t ns);
void addUi2dNs(uint64_t ns);

void addInstancedDraw(uint64_t instanceCount);
void addBillboardDraw(uint64_t instanceCount);

void endFrame(uint64_t frameDurationUs);
Snapshot getCurrentWindowSnapshot();

class ScopedTimer
{
public:
	using SinkFn = void (*)(uint64_t);

	explicit ScopedTimer(SinkFn sink) noexcept
		: m_sink(sink), m_active(isEnabled() && sink != nullptr)
	{
		if (m_active)
		{
			m_start = std::chrono::steady_clock::now();
		}
	}

	~ScopedTimer() noexcept
	{
		if (m_active)
		{
			const auto elapsed = std::chrono::steady_clock::now() - m_start;
			const auto us = std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count();
			if (us > 0)
			{
				m_sink(static_cast<uint64_t>(us));
			}
		}
	}

	ScopedTimer(const ScopedTimer &) = delete;
	ScopedTimer &operator=(const ScopedTimer &) = delete;

private:
	SinkFn m_sink;
	bool m_active;
	std::chrono::steady_clock::time_point m_start;
};

// GeneralsX @performance Mr. Meeseeks 26/12/2026 Nanosecond scoped timer to avoid truncation on fast sub-phases
class ScopedNsTimer
{
public:
	using SinkFn = void (*)(uint64_t);

	explicit ScopedNsTimer(SinkFn sink) noexcept
		: m_sink(sink), m_active(isEnabled() && sink != nullptr)
	{
		if (m_active)
		{
			m_start = std::chrono::steady_clock::now();
		}
	}

	~ScopedNsTimer() noexcept
	{
		if (m_active)
		{
			const auto elapsed = std::chrono::steady_clock::now() - m_start;
			const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count();
			if (ns > 0)
			{
				m_sink(static_cast<uint64_t>(ns));
			}
		}
	}

	ScopedNsTimer(const ScopedNsTimer &) = delete;
	ScopedNsTimer &operator=(const ScopedNsTimer &) = delete;

private:
	SinkFn m_sink;
	bool m_active;
	std::chrono::steady_clock::time_point m_start;
};

} // namespace PerfStats
} // namespace Diagnostics
} // namespace GeneralsX
