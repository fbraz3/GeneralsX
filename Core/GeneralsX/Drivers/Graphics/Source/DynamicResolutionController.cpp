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
//  DynamicResolutionController.cpp
//  Frame/GPU-time adaptive resolution scaling controller implementation
//  GeneralsX @feature Mr. Meeseeks 29/12/2026 Dynamic Resolution Scaling (DRS)
//
////////////////////////////////////////////////////////////////////////////////

#include "GraphicsDriver/DynamicResolutionController.h"

#include <algorithm>
#include <cmath>

namespace GeneralsX
{
namespace Graphics
{

DynamicResolutionConfig DynamicResolutionController::sanitizeConfig(const DynamicResolutionConfig &raw)
{
	DynamicResolutionConfig cfg = raw;
	cfg.targetFps = std::clamp(cfg.targetFps, 30, 144);
	// Reject NaN/Inf before std::clamp because std::clamp preserves NaN comparisons.
	if (!std::isfinite(cfg.minScale)) cfg.minScale = 0.50f;
	cfg.minScale = std::clamp(cfg.minScale, 0.50f, 1.00f);
	if (!std::isfinite(cfg.maxScale)) cfg.maxScale = 1.00f;
	cfg.maxScale = std::clamp(cfg.maxScale, cfg.minScale, 1.00f);
	if (!std::isfinite(cfg.stepSize)) cfg.stepSize = 0.05f;
	cfg.stepSize = std::clamp(cfg.stepSize, 0.01f, 0.25f);
	if (!std::isfinite(cfg.maxDownStep)) cfg.maxDownStep = 0.10f;
	cfg.maxDownStep = std::clamp(cfg.maxDownStep, cfg.stepSize, 0.50f);
	if (!std::isfinite(cfg.downThresholdRatio)) cfg.downThresholdRatio = 1.03f;
	cfg.downThresholdRatio = std::clamp(cfg.downThresholdRatio, 1.00f, 1.50f);
	if (!std::isfinite(cfg.spikeThresholdRatio)) cfg.spikeThresholdRatio = 1.25f;
	cfg.spikeThresholdRatio = std::clamp(cfg.spikeThresholdRatio, cfg.downThresholdRatio, 3.00f);
	if (!std::isfinite(cfg.upThresholdRatio)) cfg.upThresholdRatio = 0.85f;
	cfg.upThresholdRatio = std::clamp(cfg.upThresholdRatio, 0.40f, 0.99f);
	if (!std::isfinite(cfg.cpuUpThresholdRatio)) cfg.cpuUpThresholdRatio = 1.02f;
	cfg.cpuUpThresholdRatio = std::clamp(cfg.cpuUpThresholdRatio, 0.40f, cfg.downThresholdRatio);
	if (!std::isfinite(cfg.emaAlpha)) cfg.emaAlpha = 0.20f;
	cfg.emaAlpha = std::clamp(cfg.emaAlpha, 0.05f, 1.00f);
	if (!std::isfinite(cfg.maxValidSampleMs)) cfg.maxValidSampleMs = 250.0f;
	cfg.maxValidSampleMs = (std::max)(cfg.maxValidSampleMs, 33.0f);
	cfg.pixelAlignment = (std::max)(cfg.pixelAlignment, 1u);
	cfg.minDimension = (std::max)(cfg.minDimension, 16u);
	return cfg;
}

uint32_t DynamicResolutionController::alignDimension(
	uint32_t value,
	uint32_t alignment,
	uint32_t minDim,
	uint32_t maxDim)
{
	if (maxDim == 0u)
	{
		return 0u;
	}
	const uint32_t clampedMin = (std::min)(minDim, maxDim);
	const uint32_t clamped = std::clamp(value, clampedMin, maxDim);
	if (alignment <= 1u)
	{
		return (std::max)(1u, clamped);
	}
	// Prefer an aligned value inside [clampedMin, maxDim]; never round down below clampedMin.
	const uint32_t down = (clamped / alignment) * alignment;
	if (down >= clampedMin)
	{
		return (std::max)(1u, (std::min)(down, maxDim));
	}
	const uint64_t up = static_cast<uint64_t>(down) + static_cast<uint64_t>(alignment);
	if (up <= static_cast<uint64_t>(maxDim))
	{
		return static_cast<uint32_t>(up);
	}
	return (std::max)(1u, clampedMin);
}

float DynamicResolutionController::quantizeScale(float scale) const
{
	const float clamped = std::clamp(scale, m_config.minScale, m_config.maxScale);
	if (m_config.maxScale - m_config.minScale <= 1e-4f)
	{
		return m_config.minScale;
	}
	const float step = m_config.stepSize;
	const float offset = clamped - m_config.minScale;
	const float quantized = m_config.minScale + std::round(offset / step) * step;
	return std::clamp(quantized, m_config.minScale, m_config.maxScale);
}

void DynamicResolutionController::configure(const DynamicResolutionConfig &config)
{
	std::lock_guard<std::mutex> lock(m_mutex);
	const bool wasEnabled = m_config.enabled;
	m_config = sanitizeConfig(config);
	if (!m_config.enabled)
	{
		m_currentScale = 1.0f;
		m_hasSample = false;
		m_smoothedMs = 0.0f;
		m_lastSampleMs = 0.0f;
		m_cooldownFrames = 0u;
		m_consecutiveUps = 0u;
		m_consecutiveSpikes = 0u;
		m_cpuProbeBackoff = 0u;
		m_lastStepWasCpuUpProbe = false;
		return;
	}
	if (!wasEnabled)
	{
		m_currentScale = m_config.maxScale;
		m_hasSample = false;
		m_smoothedMs = 0.0f;
		m_lastSampleMs = 0.0f;
		m_cooldownFrames = 0u;
		m_consecutiveUps = 0u;
		m_consecutiveSpikes = 0u;
		m_cpuProbeBackoff = 0u;
		m_lastStepWasCpuUpProbe = false;
		m_downSteps = 0u;
		m_upSteps = 0u;
	}
	else
	{
		m_currentScale = quantizeScale(m_currentScale);
	}
}

DynamicResolutionConfig DynamicResolutionController::getConfig() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return m_config;
}

void DynamicResolutionController::setCommandLineEnabled(bool enabled)
{
	std::lock_guard<std::mutex> lock(m_mutex);
	m_hasCliEnabled = true;
	m_cliEnabled = enabled;
}

void DynamicResolutionController::setCommandLineTargetFps(int fps)
{
	std::lock_guard<std::mutex> lock(m_mutex);
	m_hasCliTargetFps = true;
	m_cliTargetFps = std::clamp(fps, 30, 144);
}

void DynamicResolutionController::setCommandLineMinScale(float minScale)
{
	if (!std::isfinite(minScale))
	{
		return;
	}
	std::lock_guard<std::mutex> lock(m_mutex);
	m_hasCliMinScale = true;
	m_cliMinScale = std::clamp(minScale, 0.50f, 1.00f);
}

void DynamicResolutionController::setCommandLineMaxScale(float maxScale)
{
	if (!std::isfinite(maxScale))
	{
		return;
	}
	std::lock_guard<std::mutex> lock(m_mutex);
	m_hasCliMaxScale = true;
	m_cliMaxScale = std::clamp(maxScale, 0.50f, 1.00f);
}

void DynamicResolutionController::applyCommandLineOverrides(DynamicResolutionConfig &config) const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	if (m_hasCliEnabled) config.enabled = m_cliEnabled;
	if (m_hasCliTargetFps) config.targetFps = m_cliTargetFps;
	if (m_hasCliMinScale) config.minScale = m_cliMinScale;
	if (m_hasCliMaxScale) config.maxScale = m_cliMaxScale;
	if (config.maxScale < config.minScale) config.maxScale = config.minScale;
}

void DynamicResolutionController::reset()
{
	std::lock_guard<std::mutex> lock(m_mutex);
	m_currentScale = m_config.enabled ? m_config.maxScale : 1.0f;
	m_smoothedMs = 0.0f;
	m_lastSampleMs = 0.0f;
	m_hasSample = false;
	m_cooldownFrames = 0u;
	m_consecutiveUps = 0u;
	m_consecutiveSpikes = 0u;
	m_cpuProbeBackoff = 0u;
	m_lastStepWasCpuUpProbe = false;
	m_downSteps = 0u;
	m_upSteps = 0u;
}

float DynamicResolutionController::recordFrameSample(float sampleMs, bool isGpuTime)
{
	std::lock_guard<std::mutex> lock(m_mutex);
	if (!m_config.enabled)
	{
		m_currentScale = 1.0f;
		return 1.0f;
	}

	// Fixed-scale mode when minScale == maxScale
	if (m_config.maxScale - m_config.minScale <= 1e-4f)
	{
		m_currentScale = m_config.minScale;
		m_lastUsedGpuTime = isGpuTime;
		if (std::isfinite(sampleMs) && sampleMs > 0.0f && sampleMs <= m_config.maxValidSampleMs)
		{
			m_lastSampleMs = sampleMs;
		}
		return m_currentScale;
	}

	// Ignore invalid/outlier samples (alt-tab, map load, breakpoint, shader compile)
	if (!std::isfinite(sampleMs) || sampleMs <= 0.0f || sampleMs > m_config.maxValidSampleMs)
	{
		return m_currentScale;
	}
	m_lastSampleMs = sampleMs;

	// While cooldown drains in-flight frames after a resolution change, do not re-seed EMA yet.
	if (m_cooldownFrames > 0u && !m_hasSample)
	{
		if (m_lastUsedGpuTime != isGpuTime)
		{
			m_lastUsedGpuTime = isGpuTime;
			m_cpuProbeBackoff = 0u;
			m_lastStepWasCpuUpProbe = false;
		}
		--m_cooldownFrames;
		return m_currentScale;
	}

	// Reset EMA when timing source switches between CPU fallback and GPU timestamps
	const bool sourceSwitched = (m_lastUsedGpuTime != isGpuTime);
	if (!m_hasSample || sourceSwitched)
	{
		m_smoothedMs = sampleMs;
		m_hasSample = true;
		m_lastUsedGpuTime = isGpuTime;
		m_cooldownFrames = 0u;
		m_consecutiveUps = 0u;
		m_consecutiveSpikes = 0u;
		if (sourceSwitched)
		{
			m_cpuProbeBackoff = 0u;
			m_lastStepWasCpuUpProbe = false;
		}
	}
	else
	{
		const float alpha = m_config.emaAlpha;
		m_smoothedMs = alpha * sampleMs + (1.0f - alpha) * m_smoothedMs;
	}

	const float targetMs = 1000.0f / static_cast<float>(m_config.targetFps);
	const float downThresholdMs = targetMs * m_config.downThresholdRatio;
	const float spikeThresholdMs = targetMs * m_config.spikeThresholdRatio;
	// Presentation-capped CPU fallback (e.g. VSync 60 Hz = 16.67 ms) cannot drop below 0.85 * targetMs,
	// so allow conservative upward probing when CPU+Present stays within the target frame budget.
	const float upThresholdMs = targetMs * (isGpuTime ? m_config.upThresholdRatio : m_config.cpuUpThresholdRatio);

	if (sampleMs > spikeThresholdMs)
	{
		++m_consecutiveSpikes;
	}
	else
	{
		m_consecutiveSpikes = 0u;
	}

	if (m_cooldownFrames > 0u)
	{
		--m_cooldownFrames;
	}

	const bool spikeTrigger = (m_consecutiveSpikes >= 2u);
	if ((m_smoothedMs > downThresholdMs && m_cooldownFrames == 0u) || spikeTrigger)
	{
		m_consecutiveUps = 0u;
		if (m_currentScale > m_config.minScale + 1e-4f)
		{
			const float effectiveMs = spikeTrigger ? (std::max)(sampleMs, m_smoothedMs) : m_smoothedMs;
			const float ratio = std::sqrt(targetMs / (std::max)(effectiveMs, 0.001f));
			const float rawTarget = m_currentScale * ratio;
			float delta = m_currentScale - rawTarget;
			delta = std::clamp(delta, m_config.stepSize, m_config.maxDownStep);
			const float nextScale = quantizeScale(m_currentScale - delta);
			const float finalScale = (nextScale >= m_currentScale - 1e-4f)
				? (std::max)(m_config.minScale, m_currentScale - m_config.stepSize)
				: nextScale;
			if (finalScale < m_currentScale - 1e-4f)
			{
				// GeneralsX @feature Mr. Meeseeks 29/12/2026 Back off CPU upward probes that immediately drop back down to avoid VSync-threshold flicker.
				if (!isGpuTime && m_lastStepWasCpuUpProbe)
				{
					const uint32_t baseHold = (m_config.upHoldFrames > 0u) ? m_config.upHoldFrames : 1u;
					const uint32_t maxBackoff = m_config.cpuMaxProbeBackoffFrames;
					if (m_cpuProbeBackoff == 0u)
					{
						m_cpuProbeBackoff = (std::min)(baseHold, maxBackoff);
					}
					else if (m_cpuProbeBackoff < maxBackoff)
					{
						m_cpuProbeBackoff = (m_cpuProbeBackoff > maxBackoff / 2u) ? maxBackoff : (m_cpuProbeBackoff * 2u);
					}
				}
				m_lastStepWasCpuUpProbe = false;
				m_currentScale = finalScale;
				++m_downSteps;
				// Reset EMA after scale change so stale pre-downscale timings cannot cause overshoot drops.
				m_hasSample = false;
			}
			m_cooldownFrames = m_config.downCooldownFrames;
			m_consecutiveSpikes = 0u;
		}
		return m_currentScale;
	}

	// Deadband hold: prevent oscillation between downThreshold and upThreshold
	if (m_smoothedMs >= upThresholdMs)
	{
		m_consecutiveUps = 0u;
		return m_currentScale;
	}

	// Under GPU-less VSync fallback, allow careful probing upward when we stay well under budget
	if (m_smoothedMs < upThresholdMs && m_currentScale < m_config.maxScale - 1e-4f)
	{
		++m_consecutiveUps;
		const uint32_t requiredHold = isGpuTime
			? m_config.upHoldFrames
			: (m_config.upHoldFrames + m_cpuProbeBackoff);
		if (m_cooldownFrames == 0u && m_consecutiveUps >= requiredHold)
		{
			const float nextScale = quantizeScale(m_currentScale + m_config.stepSize);
			const float finalScale = (nextScale <= m_currentScale + 1e-4f)
				? (std::min)(m_config.maxScale, m_currentScale + m_config.stepSize)
				: nextScale;
			if (finalScale > m_currentScale + 1e-4f)
			{
				if (!isGpuTime && m_lastStepWasCpuUpProbe)
				{
					// Previous CPU upward probe held steady long enough to earn another step up; clear backoff.
					m_cpuProbeBackoff = 0u;
				}
				m_lastStepWasCpuUpProbe = !isGpuTime;
				m_currentScale = finalScale;
				++m_upSteps;
				m_hasSample = false;
			}
			m_consecutiveUps = 0u;
			m_cooldownFrames = m_config.upCooldownFrames;
		}
	}

	return m_currentScale;
}

float DynamicResolutionController::getCurrentScale() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return m_config.enabled ? m_currentScale : 1.0f;
}

bool DynamicResolutionController::isEnabled() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return m_config.enabled;
}

void DynamicResolutionController::computeScaledExtent(
	uint32_t nativeW,
	uint32_t nativeH,
	uint32_t &outW,
	uint32_t &outH) const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	if (nativeW == 0u || nativeH == 0u)
	{
		outW = 0u;
		outH = 0u;
		return;
	}
	if (!m_config.enabled || m_currentScale >= 0.9999f)
	{
		outW = nativeW;
		outH = nativeH;
		return;
	}
	const uint32_t rawW = static_cast<uint32_t>(std::lround(static_cast<float>(nativeW) * m_currentScale));
	const uint32_t rawH = static_cast<uint32_t>(std::lround(static_cast<float>(nativeH) * m_currentScale));
	outW = alignDimension(rawW, m_config.pixelAlignment, m_config.minDimension, nativeW);
	outH = alignDimension(rawH, m_config.pixelAlignment, m_config.minDimension, nativeH);
}

DynamicResolutionStats DynamicResolutionController::getStats(uint32_t nativeW, uint32_t nativeH) const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	DynamicResolutionStats stats;
	stats.enabled = m_config.enabled;
	stats.lastUsedGpuTime = m_lastUsedGpuTime;
	stats.currentScale = m_config.enabled ? m_currentScale : 1.0f;
	stats.targetFrameMs = 1000.0f / static_cast<float>(m_config.targetFps);
	stats.lastSampleMs = m_lastSampleMs;
	stats.smoothedFrameMs = m_smoothedMs;
	stats.downSteps = m_downSteps;
	stats.upSteps = m_upSteps;
	if (nativeW > 0u && nativeH > 0u)
	{
		if (!m_config.enabled || m_currentScale >= 0.9999f)
		{
			stats.scaledWidth = nativeW;
			stats.scaledHeight = nativeH;
		}
		else
		{
			const uint32_t rawW = static_cast<uint32_t>(std::lround(static_cast<float>(nativeW) * m_currentScale));
			const uint32_t rawH = static_cast<uint32_t>(std::lround(static_cast<float>(nativeH) * m_currentScale));
			stats.scaledWidth = alignDimension(rawW, m_config.pixelAlignment, m_config.minDimension, nativeW);
			stats.scaledHeight = alignDimension(rawH, m_config.pixelAlignment, m_config.minDimension, nativeH);
		}
	}
	return stats;
}

DynamicResolutionController &getDynamicResolutionController()
{
	static DynamicResolutionController s_controller;
	return s_controller;
}

} // namespace Graphics
} // namespace GeneralsX
