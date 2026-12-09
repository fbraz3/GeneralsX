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

#include <gtest/gtest.h>

#include "GraphicsDriver/GpuSelection.h"

#include <array>
#include <cstdint>
#include <vector>

namespace
{

using namespace GeneralsX::Graphics;

TEST(GpuSelectionTest, PrefersDiscreteThenIntegratedThenVirtualThenOtherThenCpu)
{
	const std::vector<GpuCandidate> candidates = {
		{ "LLVMpipe",    GpuDeviceKind::Cpu,        4096ULL * 1024 * 1024, 0u },
		{ "Paravirt",    GpuDeviceKind::Virtual,    2048ULL * 1024 * 1024, 0u },
		{ "Intel iGPU",  GpuDeviceKind::Integrated, 1024ULL * 1024 * 1024, 0u },
		{ "AMD dGPU",    GpuDeviceKind::Discrete,   8192ULL * 1024 * 1024, 0u },
		{ "Other GPU",   GpuDeviceKind::Other,      4096ULL * 1024 * 1024, 0u },
	};
	EXPECT_EQ(chooseBestGpu(candidates.data(), candidates.size()), 3);

	// Disable discrete GPU -> picks Integrated over Virtual/Cpu even with less memory
	auto noDiscrete = candidates;
	noDiscrete[3].missingRequirementsMask = 1u << 2;
	EXPECT_EQ(chooseBestGpu(noDiscrete.data(), noDiscrete.size()), 2);

	// Tie within same kind picks largest VRAM
	const std::vector<GpuCandidate> dualDiscrete = {
		{ "dGPU Small", GpuDeviceKind::Discrete, 4096ULL * 1024 * 1024, 0u },
		{ "dGPU Large", GpuDeviceKind::Discrete, 16384ULL * 1024 * 1024, 0u },
	};
	EXPECT_EQ(chooseBestGpu(dualDiscrete.data(), dualDiscrete.size()), 1);

	// Tie in kind and VRAM picks lowest index
	const std::vector<GpuCandidate> equalDiscrete = {
		{ "dGPU 0", GpuDeviceKind::Discrete, 8192ULL * 1024 * 1024, 0u },
		{ "dGPU 1", GpuDeviceKind::Discrete, 8192ULL * 1024 * 1024, 0u },
	};
	EXPECT_EQ(chooseBestGpu(equalDiscrete.data(), equalDiscrete.size()), 0);

	// Empty or all unusable returns -1
	EXPECT_EQ(chooseBestGpu(nullptr, 0u), -1);
	const std::vector<GpuCandidate> unusable = {
		{ "Broken", GpuDeviceKind::Discrete, 8192ULL, 1u },
	};
	EXPECT_EQ(chooseBestGpu(unusable.data(), unusable.size()), -1);
}

TEST(GpuSelectionTest, DeviceKindNamesAndMissingFeaturesFormatting)
{
	EXPECT_STREQ(gpuDeviceKindName(GpuDeviceKind::Discrete), "discrete");
	EXPECT_STREQ(gpuDeviceKindName(GpuDeviceKind::Integrated), "integrated");
	EXPECT_STREQ(gpuDeviceKindName(GpuDeviceKind::Virtual), "virtual");
	EXPECT_STREQ(gpuDeviceKindName(GpuDeviceKind::Cpu), "cpu");
	EXPECT_STREQ(gpuDeviceKindName(GpuDeviceKind::Other), "other");

	const std::array<const char *, 4> features = {
		"Vulkan 1.3",
		"VK_KHR_swapchain",
		"dynamicRendering",
		"textureCompressionBC",
	};
	EXPECT_EQ(describeMissingFeatures(0u, features.data(), features.size()), "");
	EXPECT_EQ(
		describeMissingFeatures((1u << 0) | (1u << 2) | (1u << 3), features.data(), features.size()),
		"Vulkan 1.3, dynamicRendering, textureCompressionBC");
}

} // namespace
