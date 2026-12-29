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
//  DynamicResolutionController.h
//  Frame/GPU-time adaptive resolution scaling controller with EMA & hysteresis
//  GeneralsX @feature Mr. Meeseeks 29/12/2026 Dynamic Resolution Scaling (DRS)
//
////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cstdint>
#include <mutex>

namespace GeneralsX
{
namespace Graphics
{

struct DynamicResolutionConfig
{
	bool enabled              = false;
	int targetFps             = 60;
	float minScale            = 0.50f;
	float maxScale            = 1.00f;
	float stepSize            = 0.05f;
	float maxDownStep         = 0.10f;
	float downThresholdRatio  = 1.03f;
	float spikeThresholdRatio = 1.25f;
	float upThresholdRatio    = 0.85f;
	// Presentation-capped CPU fallback (e.g. VSync 60 Hz = 16.67 ms) needs a relaxed upward threshold.
	float cpuUpThresholdRatio = 1.02f;
	float emaAlpha            = 0.20f;
	uint32_t downCooldownFrames = 3u;
	uint32_t upHoldFrames          = 24u;
	uint32_t cpuMaxProbeBackoffFrames = 240u;
	uint32_t upCooldownFrames      = 30u;
	float maxValidSampleMs      = 250.0f;
	uint32_t pixelAlignment     = 2u;
	uint32_t minDimension       = 64u;
};

struct DynamicResolutionStats
{
	bool enabled          = false;
	bool lastUsedGpuTime  = false;
	float currentScale    = 1.0f;
	float targetFrameMs   = 16.6667f;
	float lastSampleMs    = 0.0f;
	float smoothedFrameMs = 0.0f;
	uint32_t scaledWidth  = 0u;
	uint32_t scaledHeight = 0u;
	uint32_t downSteps    = 0u;
	uint32_t upSteps      = 0u;
};

/**
 * Pure rendering-side DRS controller (zero dependency on GameLogic or simulation state).
 * Uses EMA smoothing, deadband hysteresis, asymmetric ramp (fast down / slow up),
 * spike detection, outlier rejection, and quantized pixel-aligned dimensions.
 */
class DynamicResolutionController
{
public:
	DynamicResolutionController() = default;

	void configure(const DynamicResolutionConfig &config);
	DynamicResolutionConfig getConfig() const;

	// Optional CLI overrides applied on top of Options.ini/GlobalData values (matches -graphicsDriver precedence).
	void setCommandLineEnabled(bool enabled);
	void setCommandLineTargetFps(int fps);
	void setCommandLineMinScale(float minScale);
	void setCommandLineMaxScale(float maxScale);
	void applyCommandLineOverrides(DynamicResolutionConfig &config) const;

	/** Reset adaptive history and return scale to maxScale. */
	void reset();

	/**
	 * Record a frame timing sample in milliseconds and update the target scale.
	 * Pass `isGpuTime = true` when the sample came from hardware GPU timestamp queries.
	 * Returns the updated scale in [minScale, maxScale].
	 */
	float recordFrameSample(float sampleMs, bool isGpuTime = false);

	/** Return the current effective scale (1.0f when disabled). */
	float getCurrentScale() const;

	/** Return true if DRS is enabled (even when currently at 1.0f). */
	bool isEnabled() const;

	/**
	 * Compute aligned sub-viewport dimensions for a native render target size.
	 * Guaranteed to satisfy: minDimension <= outW <= nativeW (or nativeW if smaller).
	 */
	void computeScaledExtent(uint32_t nativeW, uint32_t nativeH, uint32_t &outW, uint32_t &outH) const;

	/** Return diagnostic snapshot suitable for FPS overlays and telemetry. */
	DynamicResolutionStats getStats(uint32_t nativeW = 0u, uint32_t nativeH = 0u) const;

private:
	static DynamicResolutionConfig sanitizeConfig(const DynamicResolutionConfig &raw);
	static uint32_t alignDimension(uint32_t value, uint32_t alignment, uint32_t minDim, uint32_t maxDim);
	float quantizeScale(float scale) const;

	mutable std::mutex m_mutex;
	DynamicResolutionConfig m_config;
	float m_currentScale    = 1.0f;
	float m_smoothedMs      = 0.0f;
	float m_lastSampleMs    = 0.0f;
	bool m_hasSample        = false;
	bool m_lastUsedGpuTime  = false;
	uint32_t m_cooldownFrames = 0u;
	uint32_t m_consecutiveUps = 0u;
	uint32_t m_consecutiveSpikes = 0u;
	uint32_t m_cpuProbeBackoff = 0u;
	bool m_lastStepWasCpuUpProbe = false;
	uint32_t m_downSteps    = 0u;
	uint32_t m_upSteps      = 0u;
	bool m_hasCliEnabled    = false;
	bool m_cliEnabled       = false;
	bool m_hasCliTargetFps  = false;
	int m_cliTargetFps      = 60;
	bool m_hasCliMinScale   = false;
	float m_cliMinScale     = 0.50f;
	bool m_hasCliMaxScale   = false;
	float m_cliMaxScale     = 1.00f;
};

/** Global DRS controller shared by display, post-process, CLI, and options menu. */
DynamicResolutionController &getDynamicResolutionController();

} // namespace Graphics
} // namespace GeneralsX
