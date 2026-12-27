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

#ifdef SAGE_GFX_VULKAN
#include "VulkanShaders.h"
#endif

#include <algorithm>
#include <cstring>

namespace
{

#ifdef SAGE_GFX_VULKAN

TEST(VulkanDriverTest, DescriptorRegisteredWithPriorityAliasAndUI)
{
	const auto &drivers = GeneralsX::Graphics::getRegisteredGraphicsDrivers();
	const auto it = std::find_if(drivers.begin(), drivers.end(), [](const GeneralsX::Graphics::GraphicsDriverDescriptor *desc) {
		return desc && std::strcmp(desc->id, "vulkan") == 0;
	});
	ASSERT_NE(it, drivers.end());
	const GeneralsX::Graphics::GraphicsDriverDescriptor *desc = *it;
	EXPECT_STREQ(desc->alias, "vk");
	EXPECT_EQ(desc->defaultPriority, 100);
	EXPECT_TRUE(desc->selectableInUI);
	EXPECT_TRUE(desc->caps.needsVulkanLoader);
	EXPECT_STREQ(GeneralsX::Graphics::getGraphicsDriverDisplayName("vulkan"), "Vulkan (Native)");
	EXPECT_STREQ(GeneralsX::Graphics::getGraphicsDriverDisplayName("vk"), "Vulkan (Native)");
}

TEST(VulkanDriverTest, ProvidesValidSpirvBytecodeModules)
{
	constexpr uint32_t kSpirvMagic = 0x07230203u;

	const auto canonical = GeneralsX::Graphics::Vulkan::getCanonicalVertSpirv();
	ASSERT_NE(canonical.words, nullptr);
	ASSERT_GT(canonical.wordCount, 5u);
	EXPECT_EQ(canonical.words[0], kSpirvMagic);

	const auto ffp = GeneralsX::Graphics::Vulkan::getFfpVertSpirv();
	ASSERT_NE(ffp.words, nullptr);
	ASSERT_GT(ffp.wordCount, 5u);
	EXPECT_EQ(ffp.words[0], kSpirvMagic);

	const auto combiner = GeneralsX::Graphics::Vulkan::getCombinerFragSpirv();
	ASSERT_NE(combiner.words, nullptr);
	ASSERT_GT(combiner.wordCount, 5u);
	EXPECT_EQ(combiner.words[0], kSpirvMagic);
}

TEST(VulkanDriverTest, PacksVertexUniformBlockInStd140Layout)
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

	const GeneralsX::Graphics::Vulkan::VulkanVertexUniformBlock block =
		GeneralsX::Graphics::Vulkan::packVulkanVertexUniformBlock(
			src,
			GeneralsX::Graphics::Vulkan::kVulkanFvfFlag_HasNormal |
			GeneralsX::Graphics::Vulkan::kVulkanFvfFlag_HasDiffuse);

	EXPECT_FLOAT_EQ(block.worldViewProj[0], 2.0f);
	EXPECT_FLOAT_EQ(block.worldViewProj[12], -3.5f);
	EXPECT_FLOAT_EQ(block.world[12], 7.0f);
	EXPECT_FLOAT_EQ(block.world[15], 1.0f);
	EXPECT_EQ(block.lightFlags[0], 1u);
	EXPECT_EQ(block.lightFlags[3], 1u);
	EXPECT_EQ(block.fogFlags[0], 1u);
	EXPECT_EQ(block.fogFlags[1], 3u);
	EXPECT_EQ(block.fogFlags[3],
		GeneralsX::Graphics::Vulkan::kVulkanFvfFlag_HasNormal |
		GeneralsX::Graphics::Vulkan::kVulkanFvfFlag_HasDiffuse);
	EXPECT_FLOAT_EQ(block.fogParams[0], 10.0f);
	EXPECT_FLOAT_EQ(block.fogParams[1], 250.0f);
	EXPECT_EQ(block.lights[0].meta[0], 3u);
	EXPECT_EQ(block.lights[0].meta[1], 1u);
	EXPECT_FLOAT_EQ(block.lights[0].attenuation[3], 500.0f);
	EXPECT_FLOAT_EQ(block.lights[0].spotAngles[2], 1.5f);
	EXPECT_FLOAT_EQ(block.lights[0].diffuse[0], 0.75f);
}

TEST(VulkanDriverTest, ProvidesFfpInstancedVertSpirv)
{
	const auto spv = GeneralsX::Graphics::Vulkan::getFfpInstancedVertSpirv();
	ASSERT_NE(spv.words, nullptr);
	ASSERT_GT(spv.wordCount, 0u);
	EXPECT_EQ(spv.words[0], 0x07230203u);
}

TEST(VulkanDriverTest, ProvidesFfpBillboardVertSpirv)
{
	const auto spv = GeneralsX::Graphics::Vulkan::getFfpBillboardVertSpirv();
	ASSERT_NE(spv.words, nullptr);
	ASSERT_GT(spv.wordCount, 0u);
	EXPECT_EQ(spv.words[0], 0x07230203u);
}

TEST(VulkanDriverTest, ProvidesSpecializedCombinerFragSpirv)
{
	const auto noDiscard = GeneralsX::Graphics::Vulkan::getCombinerNoDiscardFragSpirv();
	ASSERT_NE(noDiscard.words, nullptr);
	ASSERT_GT(noDiscard.wordCount, 0u);
	EXPECT_EQ(noDiscard.words[0], 0x07230203u);

	const auto fastTex0 = GeneralsX::Graphics::Vulkan::getCombinerFastTex0ModFragSpirv();
	ASSERT_NE(fastTex0.words, nullptr);
	ASSERT_GT(fastTex0.wordCount, 0u);
	EXPECT_EQ(fastTex0.words[0], 0x07230203u);

	const auto fastDiff = GeneralsX::Graphics::Vulkan::getCombinerFastDiffuseFragSpirv();
	ASSERT_NE(fastDiff.words, nullptr);
	ASSERT_GT(fastDiff.wordCount, 0u);
	EXPECT_EQ(fastDiff.words[0], 0x07230203u);
}

#endif // SAGE_GFX_VULKAN

} // namespace
