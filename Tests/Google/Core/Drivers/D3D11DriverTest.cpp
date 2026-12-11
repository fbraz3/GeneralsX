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

#include "GraphicsDriver/GraphicsDriver.h"

#ifdef SAGE_GFX_D3D11
#include "D3D11Shaders.h"
#endif

#include <algorithm>
#include <cstring>

namespace
{

#ifdef SAGE_GFX_D3D11

TEST(D3D11DriverTest, DescriptorRegisteredWithPriorityAliasAndUI)
{
	const auto &drivers = GeneralsX::Graphics::getRegisteredGraphicsDrivers();
	const auto it = std::find_if(drivers.begin(), drivers.end(), [](const GeneralsX::Graphics::GraphicsDriverDescriptor *desc) {
		return desc && std::strcmp(desc->id, "d3d11") == 0;
	});
	ASSERT_NE(it, drivers.end());
	const GeneralsX::Graphics::GraphicsDriverDescriptor *desc = *it;
	EXPECT_STREQ(desc->alias, "dx11");
	EXPECT_EQ(desc->defaultPriority, 100);
	EXPECT_TRUE(desc->selectableInUI);
	EXPECT_FALSE(desc->caps.needsVulkanLoader);
	EXPECT_STREQ(GeneralsX::Graphics::getGraphicsDriverDisplayName("d3d11"), "Direct3D 11 (Native)");
	EXPECT_STREQ(GeneralsX::Graphics::getGraphicsDriverDisplayName("dx11"), "Direct3D 11 (Native)");
}

TEST(D3D11DriverTest, PriorityExceedsD3D8To9Fallback)
{
	const auto &drivers = GeneralsX::Graphics::getRegisteredGraphicsDrivers();
	const auto d3d11It = std::find_if(drivers.begin(), drivers.end(), [](const GeneralsX::Graphics::GraphicsDriverDescriptor *desc) {
		return desc && std::strcmp(desc->id, "d3d11") == 0;
	});
	ASSERT_NE(d3d11It, drivers.end());

#ifdef SAGE_GFX_D3D8TO9
	const auto d3d8to9It = std::find_if(drivers.begin(), drivers.end(), [](const GeneralsX::Graphics::GraphicsDriverDescriptor *desc) {
		return desc && std::strcmp(desc->id, "d3d8to9") == 0;
	});
	ASSERT_NE(d3d8to9It, drivers.end());
	EXPECT_GT((*d3d11It)->defaultPriority, (*d3d8to9It)->defaultPriority);
	EXPECT_LT(d3d11It, d3d8to9It);
#endif
}

TEST(D3D11DriverTest, ProbeReportsSuccessOnWindows)
{
	char reason[256] = "uninitialized";
	EXPECT_TRUE(GeneralsX::Graphics::probeGraphicsDriver("d3d11", reason, sizeof(reason)));
	EXPECT_STREQ(reason, "");
}

TEST(D3D11DriverTest, ProvidesNonEmptyHlslShaders)
{
	const char *canonical = GeneralsX::Graphics::D3D11::getCanonicalVertexShaderHlsl();
	ASSERT_NE(canonical, nullptr);
	EXPECT_NE(std::strstr(canonical, "SV_POSITION"), nullptr);

	const char *ffp = GeneralsX::Graphics::D3D11::getFfpVertexShaderHlsl();
	ASSERT_NE(ffp, nullptr);
	EXPECT_NE(std::strstr(ffp, "cbuffer VertexUniforms : register(b0)"), nullptr);
	EXPECT_NE(std::strstr(ffp, "column_major float4x4"), nullptr);

	const char *combiner = GeneralsX::Graphics::D3D11::getCombinerPixelShaderHlsl();
	ASSERT_NE(combiner, nullptr);
	EXPECT_NE(std::strstr(combiner, "cbuffer CombinerUniforms : register(b0)"), nullptr);
	EXPECT_NE(std::strstr(combiner, "SV_TARGET"), nullptr);
}

TEST(D3D11DriverTest, PacksVertexUniformBlockForCbuffer)
{
	GeneralsX::Graphics::RHI::GfxVertexUniforms src;
	src.worldViewProj[0] = 2.0f;
	src.worldViewProj[12] = -3.5f;
	src.world[12] = 7.0f;
	src.world[15] = 1.0f;
	src.lightingEnable = 1u;
	src.specularEnable = 1u;
	src.fogEnable = 1u;
	src.fogVertexMode = 3u;
	src.fogStart = 10.0f;
	src.fogEnd = 250.0f;
	src.lights[0].type = 3u;
	src.lights[0].enabled = 1u;
	src.lights[0].range = 500.0f;
	src.lights[0].falloff = 1.5f;
	src.lights[0].diffuse[0] = 0.75f;

	const GeneralsX::Graphics::D3D11::D3D11VertexUniformBlock block =
		GeneralsX::Graphics::D3D11::packD3D11VertexUniformBlock(
			src,
			GeneralsX::Graphics::D3D11::kD3D11FvfFlag_HasNormal |
			GeneralsX::Graphics::D3D11::kD3D11FvfFlag_HasDiffuse);

	EXPECT_FLOAT_EQ(block.worldViewProj[0], 2.0f);
	EXPECT_FLOAT_EQ(block.worldViewProj[12], -3.5f);
	EXPECT_FLOAT_EQ(block.world[12], 7.0f);
	EXPECT_FLOAT_EQ(block.world[15], 1.0f);
	EXPECT_EQ(block.lightFlags[0], 1u);
	EXPECT_EQ(block.lightFlags[3], 1u);
	EXPECT_EQ(block.fogFlags[0], 1u);
	EXPECT_EQ(block.fogFlags[1], 3u);
	EXPECT_EQ(block.fogFlags[3],
		GeneralsX::Graphics::D3D11::kD3D11FvfFlag_HasNormal |
		GeneralsX::Graphics::D3D11::kD3D11FvfFlag_HasDiffuse);
	EXPECT_FLOAT_EQ(block.fogParams[0], 10.0f);
	EXPECT_FLOAT_EQ(block.fogParams[1], 250.0f);
	EXPECT_EQ(block.lights[0].meta[0], 3u);
	EXPECT_EQ(block.lights[0].meta[1], 1u);
	EXPECT_FLOAT_EQ(block.lights[0].attenuation[3], 500.0f);
	EXPECT_FLOAT_EQ(block.lights[0].spotAngles[2], 1.5f);
	EXPECT_FLOAT_EQ(block.lights[0].diffuse[0], 0.75f);
}

#endif // SAGE_GFX_D3D11

} // namespace
