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
//  GpuSelection.h
//  API-independent hardware adapter ranking and missing-feature diagnostics
//  GeneralsX @refactor Mr. Meeseeks 08/12/2026 Unit-testable GPU selection rules
//
////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace GeneralsX
{
namespace Graphics
{

enum class GpuDeviceKind : uint32_t
{
	Other      = 0,
	Integrated = 1,
	Discrete   = 2,
	Virtual    = 3,
	Cpu        = 4
};

struct GpuCandidate
{
	std::string name;
	GpuDeviceKind kind = GpuDeviceKind::Other;
	uint64_t dedicatedVideoMemory = 0;
	uint32_t missingRequirementsMask = 0;

	bool isUsable() const
	{
		return missingRequirementsMask == 0u;
	}
};

/**
 * Select the best usable GPU candidate according to:
 *   Discrete > Integrated > Virtual > Other > Cpu,
 * breaking ties by largest dedicatedVideoMemory, then lowest array index.
 * Returns -1 when no candidate is usable.
 */
int chooseBestGpu(const GpuCandidate *candidates, size_t count);

/**
 * Return a human-readable lowercase device type name ("discrete", "integrated", etc.).
 */
const char *gpuDeviceKindName(GpuDeviceKind kind);

/**
 * Format a comma-separated list of missing feature names corresponding to set bits in `missingMask`.
 */
std::string describeMissingFeatures(uint32_t missingMask, const char *const *featureNames, size_t featureCount);

} // namespace Graphics
} // namespace GeneralsX
