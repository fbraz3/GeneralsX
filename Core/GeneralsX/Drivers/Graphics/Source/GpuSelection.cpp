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
//  GpuSelection.cpp
//  API-independent hardware adapter ranking and missing-feature diagnostics
//  GeneralsX @refactor Mr. Meeseeks 08/12/2026 Unit-testable GPU selection rules
//
////////////////////////////////////////////////////////////////////////////////

#include "GraphicsDriver/GpuSelection.h"

namespace GeneralsX
{
namespace Graphics
{
namespace
{

int deviceKindRank(GpuDeviceKind kind)
{
	switch (kind)
	{
		case GpuDeviceKind::Discrete:   return 5;
		case GpuDeviceKind::Integrated: return 4;
		case GpuDeviceKind::Virtual:    return 3;
		case GpuDeviceKind::Other:      return 2;
		case GpuDeviceKind::Cpu:        return 1;
		default:                        return 0;
	}
}

} // namespace

int chooseBestGpu(const GpuCandidate *candidates, size_t count)
{
	if (!candidates || count == 0u)
	{
		return -1;
	}

	int bestIndex = -1;
	for (size_t i = 0u; i < count; ++i)
	{
		const GpuCandidate &candidate = candidates[i];
		if (!candidate.isUsable())
		{
			continue;
		}
		if (bestIndex < 0)
		{
			bestIndex = static_cast<int>(i);
			continue;
		}
		const GpuCandidate &best = candidates[bestIndex];
		const int candidateRank = deviceKindRank(candidate.kind);
		const int bestRank = deviceKindRank(best.kind);
		if (candidateRank > bestRank ||
			(candidateRank == bestRank && candidate.dedicatedVideoMemory > best.dedicatedVideoMemory))
		{
			bestIndex = static_cast<int>(i);
		}
	}
	return bestIndex;
}

const char *gpuDeviceKindName(GpuDeviceKind kind)
{
	switch (kind)
	{
		case GpuDeviceKind::Discrete:   return "discrete";
		case GpuDeviceKind::Integrated: return "integrated";
		case GpuDeviceKind::Virtual:    return "virtual";
		case GpuDeviceKind::Cpu:        return "cpu";
		case GpuDeviceKind::Other:
		default:                        return "other";
	}
}

std::string describeMissingFeatures(uint32_t missingMask, const char *const *featureNames, size_t featureCount)
{
	if (missingMask == 0u || !featureNames || featureCount == 0u)
	{
		return {};
	}
	std::string result;
	const size_t limit = featureCount < 32u ? featureCount : 32u;
	for (size_t bit = 0u; bit < limit; ++bit)
	{
		if ((missingMask & (1u << bit)) == 0u)
		{
			continue;
		}
		const char *name = featureNames[bit];
		if (!name || name[0] == '\0')
		{
			continue;
		}
		if (!result.empty())
		{
			result += ", ";
		}
		result += name;
	}
	return result;
}

} // namespace Graphics
} // namespace GeneralsX
