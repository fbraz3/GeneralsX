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
//  PerfStats.cpp
//  Lightweight runtime performance telemetry & CSV logger.
//  GeneralsX @feature Mr. Meeseeks 24/12/2026 Add low-overhead perf stats for bottleneck analysis
//
////////////////////////////////////////////////////////////////////////////////

#include "GeneralsX/Diagnostics/PerfStats.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace GeneralsX
{
namespace Diagnostics
{
namespace PerfStats
{

namespace detail
{
std::atomic<bool> g_enabled{ false };
std::atomic<bool> g_envInitialized{ false };
} // namespace detail

namespace
{

struct Counters
{
	std::atomic<uint64_t> logicUs{ 0u };
	std::atomic<uint64_t> clientUs{ 0u };
	std::atomic<uint64_t> renderUs{ 0u };
	std::atomic<uint64_t> audioUs{ 0u };
	std::atomic<uint64_t> presentUs{ 0u };
	std::atomic<uint64_t> deepCrcUs{ 0u };
	std::atomic<uint64_t> drawCalls{ 0u };
	std::atomic<uint64_t> dx8DrawCalls{ 0u };
	std::atomic<uint64_t> upDrawCalls{ 0u };
	std::atomic<uint64_t> vertexUniformRebuilds{ 0u };
	std::atomic<uint64_t> setRenderStateCalls{ 0u };
	std::atomic<uint64_t> setRenderStateSkipped{ 0u };
	std::atomic<uint64_t> textureUploads{ 0u };
	std::atomic<uint64_t> bufferUploads{ 0u };
	std::atomic<uint64_t> passBreaks{ 0u };
	std::atomic<uint64_t> audioDecodes{ 0u };
	std::atomic<uint64_t> audioCacheHits{ 0u };
	std::atomic<uint64_t> deepCrcCalls{ 0u };
	std::atomic<uint64_t> skinRenderNs{ 0u };
	std::atomic<uint64_t> rigidRenderNs{ 0u };
	std::atomic<uint64_t> particlesNs{ 0u };
	std::atomic<uint64_t> treeShadowNs{ 0u };
	std::atomic<uint64_t> projShadowNs{ 0u };
	std::atomic<uint64_t> sleepyUpdatesNs{ 0u };
	std::atomic<uint64_t> aiUpdateNs{ 0u };
	std::atomic<uint64_t> partitionUpdateNs{ 0u };
	std::atomic<uint64_t> pathfindNs{ 0u };
	std::atomic<uint64_t> pathfindCalls{ 0u };
	std::atomic<uint64_t> partitionQueryNs{ 0u };
	std::atomic<uint64_t> partitionQueryCalls{ 0u };
	std::atomic<uint64_t> volShadowNs{ 0u };
	std::atomic<uint64_t> terrainNs{ 0u };
	std::atomic<uint64_t> waterNs{ 0u };
	std::atomic<uint64_t> postProcNs{ 0u };
	std::atomic<uint64_t> sortingNs{ 0u };
	std::atomic<uint64_t> ui2dNs{ 0u };
	std::atomic<uint64_t> instancedDraws{ 0u };
	std::atomic<uint64_t> instancedInstances{ 0u };
	std::atomic<uint64_t> billboardDraws{ 0u };
	std::atomic<uint64_t> billboardInstances{ 0u };

	void reset() noexcept
	{
		logicUs.store(0u, std::memory_order_relaxed);
		clientUs.store(0u, std::memory_order_relaxed);
		renderUs.store(0u, std::memory_order_relaxed);
		audioUs.store(0u, std::memory_order_relaxed);
		presentUs.store(0u, std::memory_order_relaxed);
		deepCrcUs.store(0u, std::memory_order_relaxed);
		drawCalls.store(0u, std::memory_order_relaxed);
		dx8DrawCalls.store(0u, std::memory_order_relaxed);
		upDrawCalls.store(0u, std::memory_order_relaxed);
		vertexUniformRebuilds.store(0u, std::memory_order_relaxed);
		setRenderStateCalls.store(0u, std::memory_order_relaxed);
		setRenderStateSkipped.store(0u, std::memory_order_relaxed);
		textureUploads.store(0u, std::memory_order_relaxed);
		bufferUploads.store(0u, std::memory_order_relaxed);
		passBreaks.store(0u, std::memory_order_relaxed);
		audioDecodes.store(0u, std::memory_order_relaxed);
		audioCacheHits.store(0u, std::memory_order_relaxed);
		deepCrcCalls.store(0u, std::memory_order_relaxed);
		skinRenderNs.store(0u, std::memory_order_relaxed);
		rigidRenderNs.store(0u, std::memory_order_relaxed);
		particlesNs.store(0u, std::memory_order_relaxed);
		treeShadowNs.store(0u, std::memory_order_relaxed);
		projShadowNs.store(0u, std::memory_order_relaxed);
		sleepyUpdatesNs.store(0u, std::memory_order_relaxed);
		aiUpdateNs.store(0u, std::memory_order_relaxed);
		partitionUpdateNs.store(0u, std::memory_order_relaxed);
		pathfindNs.store(0u, std::memory_order_relaxed);
		pathfindCalls.store(0u, std::memory_order_relaxed);
		partitionQueryNs.store(0u, std::memory_order_relaxed);
		partitionQueryCalls.store(0u, std::memory_order_relaxed);
		volShadowNs.store(0u, std::memory_order_relaxed);
		terrainNs.store(0u, std::memory_order_relaxed);
		waterNs.store(0u, std::memory_order_relaxed);
		postProcNs.store(0u, std::memory_order_relaxed);
		sortingNs.store(0u, std::memory_order_relaxed);
		ui2dNs.store(0u, std::memory_order_relaxed);
		instancedDraws.store(0u, std::memory_order_relaxed);
		instancedInstances.store(0u, std::memory_order_relaxed);
		billboardDraws.store(0u, std::memory_order_relaxed);
		billboardInstances.store(0u, std::memory_order_relaxed);
	}
};

struct State
{
	std::mutex mutex;
	Counters counters;
	std::vector<uint64_t> frameSamplesUs;
	std::chrono::steady_clock::time_point windowStart = std::chrono::steady_clock::now();
	std::chrono::steady_clock::time_point sessionStart = std::chrono::steady_clock::now();
	FILE *csvFile = nullptr;
	bool csvHeaderWritten = false;
	std::string csvPath;
	uint64_t windowIndex = 0u;

	~State()
	{
		if (csvFile)
		{
			std::fflush(csvFile);
			std::fclose(csvFile);
			csvFile = nullptr;
		}
	}
};

State &state()
{
	static State instance;
	return instance;
}

bool equalsIgnoreCase(const char *a, const char *b)
{
	if (!a || !b)
	{
		return false;
	}
	while (*a && *b)
	{
		if (std::tolower(static_cast<unsigned char>(*a)) != std::tolower(static_cast<unsigned char>(*b)))
		{
			return false;
		}
		++a;
		++b;
	}
	return *a == '\0' && *b == '\0';
}

bool looksLikePath(const char *val)
{
	if (!val || !*val)
	{
		return false;
	}
	return std::strchr(val, '/') != nullptr ||
		std::strchr(val, '\\') != nullptr ||
		std::strstr(val, ".csv") != nullptr;
}

void openCsvLocked(State &s, const char *path)
{
	if (s.csvFile)
	{
		std::fflush(s.csvFile);
		std::fclose(s.csvFile);
		s.csvFile = nullptr;
		s.csvHeaderWritten = false;
	}
	s.csvPath = (path && *path) ? path : "";
	if (!s.csvPath.empty())
	{
		s.csvFile = std::fopen(s.csvPath.c_str(), "w");
		if (!s.csvFile)
		{
			std::fprintf(stderr, "[PerfStats] Failed to open CSV file: %s\n", s.csvPath.c_str());
			std::fflush(stderr);
			s.csvPath.clear();
		}
	}
}

Snapshot buildSnapshotLocked(State &s, bool resetCounters, double elapsedSec)
{
	Snapshot snap;
	snap.frames = static_cast<uint64_t>(s.frameSamplesUs.size());
	if (resetCounters)
	{
		snap.logicUs = s.counters.logicUs.exchange(0u, std::memory_order_relaxed);
		snap.clientUs = s.counters.clientUs.exchange(0u, std::memory_order_relaxed);
		snap.renderUs = s.counters.renderUs.exchange(0u, std::memory_order_relaxed);
		snap.audioUs = s.counters.audioUs.exchange(0u, std::memory_order_relaxed);
		snap.presentUs = s.counters.presentUs.exchange(0u, std::memory_order_relaxed);
		snap.deepCrcUs = s.counters.deepCrcUs.exchange(0u, std::memory_order_relaxed);
		snap.drawCalls = s.counters.drawCalls.exchange(0u, std::memory_order_relaxed);
		snap.dx8DrawCalls = s.counters.dx8DrawCalls.exchange(0u, std::memory_order_relaxed);
		snap.upDrawCalls = s.counters.upDrawCalls.exchange(0u, std::memory_order_relaxed);
		snap.vertexUniformRebuilds = s.counters.vertexUniformRebuilds.exchange(0u, std::memory_order_relaxed);
		snap.setRenderStateCalls = s.counters.setRenderStateCalls.exchange(0u, std::memory_order_relaxed);
		snap.setRenderStateSkipped = s.counters.setRenderStateSkipped.exchange(0u, std::memory_order_relaxed);
		snap.textureUploads = s.counters.textureUploads.exchange(0u, std::memory_order_relaxed);
		snap.bufferUploads = s.counters.bufferUploads.exchange(0u, std::memory_order_relaxed);
		snap.passBreaks = s.counters.passBreaks.exchange(0u, std::memory_order_relaxed);
		snap.audioDecodes = s.counters.audioDecodes.exchange(0u, std::memory_order_relaxed);
		snap.audioCacheHits = s.counters.audioCacheHits.exchange(0u, std::memory_order_relaxed);
		snap.deepCrcCalls = s.counters.deepCrcCalls.exchange(0u, std::memory_order_relaxed);
		snap.skinRenderNs = s.counters.skinRenderNs.exchange(0u, std::memory_order_relaxed);
		snap.rigidRenderNs = s.counters.rigidRenderNs.exchange(0u, std::memory_order_relaxed);
		snap.particlesNs = s.counters.particlesNs.exchange(0u, std::memory_order_relaxed);
		snap.treeShadowNs = s.counters.treeShadowNs.exchange(0u, std::memory_order_relaxed);
		snap.projShadowNs = s.counters.projShadowNs.exchange(0u, std::memory_order_relaxed);
		snap.sleepyUpdatesNs = s.counters.sleepyUpdatesNs.exchange(0u, std::memory_order_relaxed);
		snap.aiUpdateNs = s.counters.aiUpdateNs.exchange(0u, std::memory_order_relaxed);
		snap.partitionUpdateNs = s.counters.partitionUpdateNs.exchange(0u, std::memory_order_relaxed);
		snap.pathfindNs = s.counters.pathfindNs.exchange(0u, std::memory_order_relaxed);
		snap.pathfindCalls = s.counters.pathfindCalls.exchange(0u, std::memory_order_relaxed);
		snap.partitionQueryNs = s.counters.partitionQueryNs.exchange(0u, std::memory_order_relaxed);
		snap.partitionQueryCalls = s.counters.partitionQueryCalls.exchange(0u, std::memory_order_relaxed);
		snap.volShadowNs = s.counters.volShadowNs.exchange(0u, std::memory_order_relaxed);
		snap.terrainNs = s.counters.terrainNs.exchange(0u, std::memory_order_relaxed);
		snap.waterNs = s.counters.waterNs.exchange(0u, std::memory_order_relaxed);
		snap.postProcNs = s.counters.postProcNs.exchange(0u, std::memory_order_relaxed);
		snap.sortingNs = s.counters.sortingNs.exchange(0u, std::memory_order_relaxed);
		snap.ui2dNs = s.counters.ui2dNs.exchange(0u, std::memory_order_relaxed);
		snap.instancedDraws = s.counters.instancedDraws.exchange(0u, std::memory_order_relaxed);
		snap.instancedInstances = s.counters.instancedInstances.exchange(0u, std::memory_order_relaxed);
		snap.billboardDraws = s.counters.billboardDraws.exchange(0u, std::memory_order_relaxed);
		snap.billboardInstances = s.counters.billboardInstances.exchange(0u, std::memory_order_relaxed);
	}
	else
	{
		snap.logicUs = s.counters.logicUs.load(std::memory_order_relaxed);
		snap.clientUs = s.counters.clientUs.load(std::memory_order_relaxed);
		snap.renderUs = s.counters.renderUs.load(std::memory_order_relaxed);
		snap.audioUs = s.counters.audioUs.load(std::memory_order_relaxed);
		snap.presentUs = s.counters.presentUs.load(std::memory_order_relaxed);
		snap.deepCrcUs = s.counters.deepCrcUs.load(std::memory_order_relaxed);
		snap.drawCalls = s.counters.drawCalls.load(std::memory_order_relaxed);
		snap.dx8DrawCalls = s.counters.dx8DrawCalls.load(std::memory_order_relaxed);
		snap.upDrawCalls = s.counters.upDrawCalls.load(std::memory_order_relaxed);
		snap.vertexUniformRebuilds = s.counters.vertexUniformRebuilds.load(std::memory_order_relaxed);
		snap.setRenderStateCalls = s.counters.setRenderStateCalls.load(std::memory_order_relaxed);
		snap.setRenderStateSkipped = s.counters.setRenderStateSkipped.load(std::memory_order_relaxed);
		snap.textureUploads = s.counters.textureUploads.load(std::memory_order_relaxed);
		snap.bufferUploads = s.counters.bufferUploads.load(std::memory_order_relaxed);
		snap.passBreaks = s.counters.passBreaks.load(std::memory_order_relaxed);
		snap.audioDecodes = s.counters.audioDecodes.load(std::memory_order_relaxed);
		snap.audioCacheHits = s.counters.audioCacheHits.load(std::memory_order_relaxed);
		snap.deepCrcCalls = s.counters.deepCrcCalls.load(std::memory_order_relaxed);
		snap.skinRenderNs = s.counters.skinRenderNs.load(std::memory_order_relaxed);
		snap.rigidRenderNs = s.counters.rigidRenderNs.load(std::memory_order_relaxed);
		snap.particlesNs = s.counters.particlesNs.load(std::memory_order_relaxed);
		snap.treeShadowNs = s.counters.treeShadowNs.load(std::memory_order_relaxed);
		snap.projShadowNs = s.counters.projShadowNs.load(std::memory_order_relaxed);
		snap.sleepyUpdatesNs = s.counters.sleepyUpdatesNs.load(std::memory_order_relaxed);
		snap.aiUpdateNs = s.counters.aiUpdateNs.load(std::memory_order_relaxed);
		snap.partitionUpdateNs = s.counters.partitionUpdateNs.load(std::memory_order_relaxed);
		snap.pathfindNs = s.counters.pathfindNs.load(std::memory_order_relaxed);
		snap.pathfindCalls = s.counters.pathfindCalls.load(std::memory_order_relaxed);
		snap.partitionQueryNs = s.counters.partitionQueryNs.load(std::memory_order_relaxed);
		snap.partitionQueryCalls = s.counters.partitionQueryCalls.load(std::memory_order_relaxed);
		snap.volShadowNs = s.counters.volShadowNs.load(std::memory_order_relaxed);
		snap.terrainNs = s.counters.terrainNs.load(std::memory_order_relaxed);
		snap.waterNs = s.counters.waterNs.load(std::memory_order_relaxed);
		snap.postProcNs = s.counters.postProcNs.load(std::memory_order_relaxed);
		snap.sortingNs = s.counters.sortingNs.load(std::memory_order_relaxed);
		snap.ui2dNs = s.counters.ui2dNs.load(std::memory_order_relaxed);
		snap.instancedDraws = s.counters.instancedDraws.load(std::memory_order_relaxed);
		snap.instancedInstances = s.counters.instancedInstances.load(std::memory_order_relaxed);
		snap.billboardDraws = s.counters.billboardDraws.load(std::memory_order_relaxed);
		snap.billboardInstances = s.counters.billboardInstances.load(std::memory_order_relaxed);
	}

	if (!s.frameSamplesUs.empty())
	{
		std::vector<uint64_t> sorted = s.frameSamplesUs;
		std::sort(sorted.begin(), sorted.end());
		uint64_t sum = 0u;
		for (uint64_t v : sorted)
		{
			sum += v;
		}
		snap.avgFrameMs = (static_cast<double>(sum) / static_cast<double>(sorted.size())) / 1000.0;
		const size_t p95Idx = (std::min)(sorted.size() - 1u, static_cast<size_t>((sorted.size() * 95u) / 100u));
		snap.p95FrameMs = static_cast<double>(sorted[p95Idx]) / 1000.0;
		snap.maxFrameMs = static_cast<double>(sorted.back()) / 1000.0;
		const double effectiveSec = (elapsedSec > 1.0e-6) ? elapsedSec : (static_cast<double>(sum) / 1.0e6);
		snap.fps = (effectiveSec > 1.0e-6) ? (static_cast<double>(sorted.size()) / effectiveSec) : 0.0;
	}

	return snap;
}

void flushLocked(State &s, std::chrono::steady_clock::time_point now)
{
	if (s.frameSamplesUs.empty())
	{
		s.windowStart = now;
		return;
	}

	const double elapsedSec = std::chrono::duration<double>(now - s.windowStart).count();
	const double sessionSec = std::chrono::duration<double>(now - s.sessionStart).count();
	const Snapshot snap = buildSnapshotLocked(s, true, elapsedSec);
	const double invFrames = snap.frames > 0u ? (1.0 / static_cast<double>(snap.frames)) : 0.0;
	const double logicMs = (static_cast<double>(snap.logicUs) / 1000.0) * invFrames;
	const double clientMs = (static_cast<double>(snap.clientUs) / 1000.0) * invFrames;
	const double renderMs = (static_cast<double>(snap.renderUs) / 1000.0) * invFrames;
	const double audioMs = (static_cast<double>(snap.audioUs) / 1000.0) * invFrames;
	const double presentMs = (static_cast<double>(snap.presentUs) / 1000.0) * invFrames;
	const double deepCrcMs = (static_cast<double>(snap.deepCrcUs) / 1000.0) * invFrames;
	const double skinRenderMs = (static_cast<double>(snap.skinRenderNs) / 1.0e6) * invFrames;
	const double rigidRenderMs = (static_cast<double>(snap.rigidRenderNs) / 1.0e6) * invFrames;
	const double particlesMs = (static_cast<double>(snap.particlesNs) / 1.0e6) * invFrames;
	const double treeShadowMs = (static_cast<double>(snap.treeShadowNs) / 1.0e6) * invFrames;
	const double projShadowMs = (static_cast<double>(snap.projShadowNs) / 1.0e6) * invFrames;
	const double sleepyUpdatesMs = (static_cast<double>(snap.sleepyUpdatesNs) / 1.0e6) * invFrames;
	const double aiUpdateMs = (static_cast<double>(snap.aiUpdateNs) / 1.0e6) * invFrames;
	const double partitionUpdateMs = (static_cast<double>(snap.partitionUpdateNs) / 1.0e6) * invFrames;
	const double pathfindMs = (static_cast<double>(snap.pathfindNs) / 1.0e6) * invFrames;
	const double partitionQueryMs = (static_cast<double>(snap.partitionQueryNs) / 1.0e6) * invFrames;
	const double volShadowMs = (static_cast<double>(snap.volShadowNs) / 1.0e6) * invFrames;
	const double terrainMs = (static_cast<double>(snap.terrainNs) / 1.0e6) * invFrames;
	const double waterMs = (static_cast<double>(snap.waterNs) / 1.0e6) * invFrames;
	const double postProcMs = (static_cast<double>(snap.postProcNs) / 1.0e6) * invFrames;
	const double sortingMs = (static_cast<double>(snap.sortingNs) / 1.0e6) * invFrames;
	const double ui2dMs = (static_cast<double>(snap.ui2dNs) / 1.0e6) * invFrames;
	const bool hasSubPhases =
		(snap.skinRenderNs | snap.rigidRenderNs | snap.particlesNs | snap.treeShadowNs | snap.projShadowNs |
		 snap.volShadowNs | snap.terrainNs | snap.waterNs | snap.postProcNs | snap.sortingNs | snap.ui2dNs |
		 snap.sleepyUpdatesNs | snap.aiUpdateNs | snap.partitionUpdateNs |
		 snap.pathfindNs | snap.pathfindCalls | snap.partitionQueryNs | snap.partitionQueryCalls) != 0u;
	const double drawsPerFrame = static_cast<double>(snap.drawCalls > 0u ? snap.drawCalls : snap.dx8DrawCalls) * invFrames;
	const double upPerFrame = static_cast<double>(snap.upDrawCalls) * invFrames;
	const double vuRebuildsPerFrame = static_cast<double>(snap.vertexUniformRebuilds) * invFrames;
	const double rsCallsPerFrame = static_cast<double>(snap.setRenderStateCalls) * invFrames;
	const double rsSkipPct = snap.setRenderStateCalls > 0u
		? (100.0 * static_cast<double>(snap.setRenderStateSkipped) / static_cast<double>(snap.setRenderStateCalls))
		: 0.0;

	std::fprintf(
		stderr,
		"[PerfStats] t=%.1fs fps=%.1f frame=%.2f/%.2f/%.2fms (avg/p95/max) "
		"logic=%.2f client=%.2f render=%.2f audio=%.2f present=%.2f crc=%.2fms | "
		"draws=%.1f up=%.1f vuRebuild=%.1f rs=%.1f(skip %.0f%%) texUp=%llu bufUp=%llu passBrk=%llu "
		"audDec=%llu audHit=%llu crcCalls=%llu",
		sessionSec,
		snap.fps,
		snap.avgFrameMs,
		snap.p95FrameMs,
		snap.maxFrameMs,
		logicMs,
		clientMs,
		renderMs,
		audioMs,
		presentMs,
		deepCrcMs,
		drawsPerFrame,
		upPerFrame,
		vuRebuildsPerFrame,
		rsCallsPerFrame,
		rsSkipPct,
		static_cast<unsigned long long>(snap.textureUploads),
		static_cast<unsigned long long>(snap.bufferUploads),
		static_cast<unsigned long long>(snap.passBreaks),
		static_cast<unsigned long long>(snap.audioDecodes),
		static_cast<unsigned long long>(snap.audioCacheHits),
		static_cast<unsigned long long>(snap.deepCrcCalls));
	if (snap.instancedDraws > 0u)
	{
		std::fprintf(
			stderr,
			" inst=%llu(%llu)",
			static_cast<unsigned long long>(snap.instancedDraws),
			static_cast<unsigned long long>(snap.instancedInstances));
	}
	if (snap.billboardDraws > 0u)
	{
		std::fprintf(
			stderr,
			" bb=%llu(%llu)",
			static_cast<unsigned long long>(snap.billboardDraws),
			static_cast<unsigned long long>(snap.billboardInstances));
	}
	std::fprintf(stderr, "\n");
	if (hasSubPhases)
	{
		std::fprintf(
			stderr,
			"[PerfStats:Sub] w6(ms): skin=%.2f rigid=%.2f part=%.2f treeSh=%.2f projSh=%.2f volSh=%.2f terr=%.2f water=%.2f pp=%.2f sort=%.2f ui=%.2f | "
			"w7(ms): sleepy=%.2f ai=%.2f partUpd=%.2f pf=%.2f(%llu) pq=%.2f(%llu)\n",
			skinRenderMs,
			rigidRenderMs,
			particlesMs,
			treeShadowMs,
			projShadowMs,
			volShadowMs,
			terrainMs,
			waterMs,
			postProcMs,
			sortingMs,
			ui2dMs,
			sleepyUpdatesMs,
			aiUpdateMs,
			partitionUpdateMs,
			pathfindMs,
			static_cast<unsigned long long>(snap.pathfindCalls),
			partitionQueryMs,
			static_cast<unsigned long long>(snap.partitionQueryCalls));
	}
	std::fflush(stderr);

	if (s.csvFile)
	{
		if (!s.csvHeaderWritten)
		{
			std::fprintf(
				s.csvFile,
				"window,time_s,frames,fps,avg_ms,p95_ms,max_ms,"
				"logic_ms,client_ms,render_ms,audio_ms,present_ms,crc_ms,"
				"draws_total,dx8_draws_total,up_draws_total,vu_rebuilds_total,rs_calls_total,rs_skipped_total,"
				"tex_uploads,buf_uploads,pass_breaks,audio_decodes,audio_cache_hits,crc_calls,"
				"skin_render_ms,rigid_render_ms,particles_ms,tree_shadow_ms,proj_shadow_ms,"
				"sleepy_updates_ms,ai_update_ms,partition_update_ms,pathfind_ms,pathfind_calls,part_query_ms,part_query_calls,"
				"vol_shadow_ms,terrain_ms,water_ms,postproc_ms,sorting_ms,ui_2d_ms,instanced_draws,instanced_instances,billboard_draws,billboard_instances\n");
			s.csvHeaderWritten = true;
		}
		std::fprintf(
			s.csvFile,
			"%llu,%.3f,%llu,%.2f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,"
			"%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,"
			"%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%llu,%.4f,%llu,"
			"%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%llu,%llu,%llu,%llu\n",
			static_cast<unsigned long long>(s.windowIndex++),
			sessionSec,
			static_cast<unsigned long long>(snap.frames),
			snap.fps,
			snap.avgFrameMs,
			snap.p95FrameMs,
			snap.maxFrameMs,
			logicMs,
			clientMs,
			renderMs,
			audioMs,
			presentMs,
			deepCrcMs,
			static_cast<unsigned long long>(snap.drawCalls),
			static_cast<unsigned long long>(snap.dx8DrawCalls),
			static_cast<unsigned long long>(snap.upDrawCalls),
			static_cast<unsigned long long>(snap.vertexUniformRebuilds),
			static_cast<unsigned long long>(snap.setRenderStateCalls),
			static_cast<unsigned long long>(snap.setRenderStateSkipped),
			static_cast<unsigned long long>(snap.textureUploads),
			static_cast<unsigned long long>(snap.bufferUploads),
			static_cast<unsigned long long>(snap.passBreaks),
			static_cast<unsigned long long>(snap.audioDecodes),
			static_cast<unsigned long long>(snap.audioCacheHits),
			static_cast<unsigned long long>(snap.deepCrcCalls),
			skinRenderMs,
			rigidRenderMs,
			particlesMs,
			treeShadowMs,
			projShadowMs,
			sleepyUpdatesMs,
			aiUpdateMs,
			partitionUpdateMs,
			pathfindMs,
			static_cast<unsigned long long>(snap.pathfindCalls),
			partitionQueryMs,
			static_cast<unsigned long long>(snap.partitionQueryCalls),
			volShadowMs,
			terrainMs,
			waterMs,
			postProcMs,
			sortingMs,
			ui2dMs,
			static_cast<unsigned long long>(snap.instancedDraws),
			static_cast<unsigned long long>(snap.instancedInstances),
			static_cast<unsigned long long>(snap.billboardDraws),
			static_cast<unsigned long long>(snap.billboardInstances));
		std::fflush(s.csvFile);
	}

	s.frameSamplesUs.clear();
	s.windowStart = now;
}

} // namespace

void initializeFromEnv()
{
	bool expected = false;
	if (!detail::g_envInitialized.compare_exchange_strong(expected, true, std::memory_order_acq_rel))
	{
		return;
	}

	const char *envStats = std::getenv("GENERALSX_PERF_STATS");
	const char *envCsv = std::getenv("GENERALSX_PERF_CSV");
	const bool statsFlagOn = envStats && *envStats &&
		!equalsIgnoreCase(envStats, "0") &&
		!equalsIgnoreCase(envStats, "false") &&
		!equalsIgnoreCase(envStats, "off");
	const bool csvEnvSet = envCsv && *envCsv;

	if (statsFlagOn || csvEnvSet)
	{
		const char *csvPath = csvEnvSet ? envCsv : (looksLikePath(envStats) ? envStats : nullptr);
		enable(csvPath);
	}
}

void enable(const char *csvPath)
{
	detail::g_envInitialized.store(true, std::memory_order_release);
	State &s = state();
	std::lock_guard<std::mutex> lock(s.mutex);
	if (csvPath && *csvPath)
	{
		openCsvLocked(s, csvPath);
	}
	const auto now = std::chrono::steady_clock::now();
	s.windowStart = now;
	if (!detail::g_enabled.load(std::memory_order_relaxed))
	{
		s.sessionStart = now;
	}
	detail::g_enabled.store(true, std::memory_order_release);
}

void disable()
{
	detail::g_envInitialized.store(true, std::memory_order_release);
	detail::g_enabled.store(false, std::memory_order_release);
}

void shutdown()
{
	detail::g_enabled.store(false, std::memory_order_release);
	State &s = state();
	std::lock_guard<std::mutex> lock(s.mutex);
	if (!s.frameSamplesUs.empty())
	{
		flushLocked(s, std::chrono::steady_clock::now());
	}
	if (s.csvFile)
	{
		std::fflush(s.csvFile);
		std::fclose(s.csvFile);
		s.csvFile = nullptr;
		s.csvHeaderWritten = false;
	}
}

void resetForTesting()
{
	detail::g_envInitialized.store(true, std::memory_order_release);
	State &s = state();
	std::lock_guard<std::mutex> lock(s.mutex);
	s.counters.reset();
	s.frameSamplesUs.clear();
	const auto now = std::chrono::steady_clock::now();
	s.windowStart = now;
	s.sessionStart = now;
	s.windowIndex = 0u;
	if (s.csvFile)
	{
		std::fflush(s.csvFile);
		std::fclose(s.csvFile);
		s.csvFile = nullptr;
		s.csvHeaderWritten = false;
	}
	s.csvPath.clear();
}

void flushNow()
{
	State &s = state();
	std::lock_guard<std::mutex> lock(s.mutex);
	flushLocked(s, std::chrono::steady_clock::now());
}

void addLogicUs(uint64_t us) { if (isEnabled()) state().counters.logicUs.fetch_add(us, std::memory_order_relaxed); }
void addClientUs(uint64_t us) { if (isEnabled()) state().counters.clientUs.fetch_add(us, std::memory_order_relaxed); }
void addRenderUs(uint64_t us) { if (isEnabled()) state().counters.renderUs.fetch_add(us, std::memory_order_relaxed); }
void addAudioUs(uint64_t us) { if (isEnabled()) state().counters.audioUs.fetch_add(us, std::memory_order_relaxed); }
void addPresentUs(uint64_t us) { if (isEnabled()) state().counters.presentUs.fetch_add(us, std::memory_order_relaxed); }
void addDeepCrcUs(uint64_t us) { if (isEnabled()) state().counters.deepCrcUs.fetch_add(us, std::memory_order_relaxed); }

void incDrawCall() { if (isEnabled()) state().counters.drawCalls.fetch_add(1u, std::memory_order_relaxed); }
void addDx8DrawCalls(uint64_t count) { if (isEnabled() && count > 0u) state().counters.dx8DrawCalls.fetch_add(count, std::memory_order_relaxed); }
void incUpDrawCall() { if (isEnabled()) state().counters.upDrawCalls.fetch_add(1u, std::memory_order_relaxed); }
void incVertexUniformRebuild() { if (isEnabled()) state().counters.vertexUniformRebuilds.fetch_add(1u, std::memory_order_relaxed); }
void incSetRenderStateCall() { if (isEnabled()) state().counters.setRenderStateCalls.fetch_add(1u, std::memory_order_relaxed); }
void incSetRenderStateSkipped() { if (isEnabled()) state().counters.setRenderStateSkipped.fetch_add(1u, std::memory_order_relaxed); }
void incTextureUpload() { if (isEnabled()) state().counters.textureUploads.fetch_add(1u, std::memory_order_relaxed); }
void incBufferUpload() { if (isEnabled()) state().counters.bufferUploads.fetch_add(1u, std::memory_order_relaxed); }
void incPassBreak() { if (isEnabled()) state().counters.passBreaks.fetch_add(1u, std::memory_order_relaxed); }
void incAudioDecode() { if (isEnabled()) state().counters.audioDecodes.fetch_add(1u, std::memory_order_relaxed); }
void incAudioCacheHit() { if (isEnabled()) state().counters.audioCacheHits.fetch_add(1u, std::memory_order_relaxed); }
void incDeepCrcCall() { if (isEnabled()) state().counters.deepCrcCalls.fetch_add(1u, std::memory_order_relaxed); }

void addSkinRenderNs(uint64_t ns) { if (isEnabled()) state().counters.skinRenderNs.fetch_add(ns, std::memory_order_relaxed); }
void addRigidRenderNs(uint64_t ns) { if (isEnabled()) state().counters.rigidRenderNs.fetch_add(ns, std::memory_order_relaxed); }
void addParticlesNs(uint64_t ns) { if (isEnabled()) state().counters.particlesNs.fetch_add(ns, std::memory_order_relaxed); }
void addTreeShadowNs(uint64_t ns) { if (isEnabled()) state().counters.treeShadowNs.fetch_add(ns, std::memory_order_relaxed); }
void addProjShadowNs(uint64_t ns) { if (isEnabled()) state().counters.projShadowNs.fetch_add(ns, std::memory_order_relaxed); }

void addSleepyUpdatesNs(uint64_t ns) { if (isEnabled()) state().counters.sleepyUpdatesNs.fetch_add(ns, std::memory_order_relaxed); }
void addAiUpdateNs(uint64_t ns) { if (isEnabled()) state().counters.aiUpdateNs.fetch_add(ns, std::memory_order_relaxed); }
void addPartitionUpdateNs(uint64_t ns) { if (isEnabled()) state().counters.partitionUpdateNs.fetch_add(ns, std::memory_order_relaxed); }
void addPathfindNs(uint64_t ns) { if (isEnabled()) state().counters.pathfindNs.fetch_add(ns, std::memory_order_relaxed); }
void incPathfindCall() { if (isEnabled()) state().counters.pathfindCalls.fetch_add(1u, std::memory_order_relaxed); }
void addPartitionQueryNs(uint64_t ns) { if (isEnabled()) state().counters.partitionQueryNs.fetch_add(ns, std::memory_order_relaxed); }
void incPartitionQueryCall() { if (isEnabled()) state().counters.partitionQueryCalls.fetch_add(1u, std::memory_order_relaxed); }

void addVolShadowNs(uint64_t ns) { if (isEnabled()) state().counters.volShadowNs.fetch_add(ns, std::memory_order_relaxed); }
void addTerrainNs(uint64_t ns) { if (isEnabled()) state().counters.terrainNs.fetch_add(ns, std::memory_order_relaxed); }
void addWaterNs(uint64_t ns) { if (isEnabled()) state().counters.waterNs.fetch_add(ns, std::memory_order_relaxed); }
void addPostProcNs(uint64_t ns) { if (isEnabled()) state().counters.postProcNs.fetch_add(ns, std::memory_order_relaxed); }
void addSortingNs(uint64_t ns) { if (isEnabled()) state().counters.sortingNs.fetch_add(ns, std::memory_order_relaxed); }
void addUi2dNs(uint64_t ns) { if (isEnabled()) state().counters.ui2dNs.fetch_add(ns, std::memory_order_relaxed); }

void addInstancedDraw(uint64_t instanceCount)
{
	if (isEnabled() && instanceCount > 0u)
	{
		state().counters.instancedDraws.fetch_add(1u, std::memory_order_relaxed);
		state().counters.instancedInstances.fetch_add(instanceCount, std::memory_order_relaxed);
	}
}

void addBillboardDraw(uint64_t instanceCount)
{
	if (isEnabled() && instanceCount > 0u)
	{
		state().counters.billboardDraws.fetch_add(1u, std::memory_order_relaxed);
		state().counters.billboardInstances.fetch_add(instanceCount, std::memory_order_relaxed);
	}
}

void endFrame(uint64_t frameDurationUs)
{
	if (!isEnabled())
	{
		return;
	}
	State &s = state();
	std::lock_guard<std::mutex> lock(s.mutex);
	s.frameSamplesUs.push_back(frameDurationUs);
	const auto now = std::chrono::steady_clock::now();
	if (now - s.windowStart >= std::chrono::seconds(1))
	{
		flushLocked(s, now);
	}
}

Snapshot getCurrentWindowSnapshot()
{
	State &s = state();
	std::lock_guard<std::mutex> lock(s.mutex);
	const double elapsedSec = std::chrono::duration<double>(std::chrono::steady_clock::now() - s.windowStart).count();
	return buildSnapshotLocked(s, false, elapsedSec);
}

} // namespace PerfStats
} // namespace Diagnostics
} // namespace GeneralsX
