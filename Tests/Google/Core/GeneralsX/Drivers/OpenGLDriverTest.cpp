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

#ifdef SAGE_GFX_OPENGL
#include "GLFunctions.h"
#include "GLShaders.h"
#endif

#include <algorithm>
#include <cstring>
#include <vector>

namespace
{

#ifdef SAGE_GFX_OPENGL

TEST(OpenGLDriverTest, DescriptorRegisteredWithPriorityAliasAndUI)
{
	GeneralsX::Graphics::resetGraphicsDriverStateForTesting();

	const GeneralsX::Graphics::GraphicsDriverDescriptor *resolved =
		GeneralsX::Graphics::resolveGraphicsDriver("opengl");
	ASSERT_NE(resolved, nullptr);
	EXPECT_STREQ(resolved->id, "opengl");
	EXPECT_STREQ(resolved->displayName, "OpenGL 3.3 (Core)");
	EXPECT_EQ(resolved->defaultPriority, 40);
	EXPECT_TRUE(resolved->selectableInUI);

	const GeneralsX::Graphics::GraphicsDriverDescriptor *aliased =
		GeneralsX::Graphics::resolveGraphicsDriver("gl");
	ASSERT_NE(aliased, nullptr);
	EXPECT_STREQ(aliased->id, "opengl");

#ifdef SAGE_GFX_DXVK
	const GeneralsX::Graphics::GraphicsDriverDescriptor *dxvk =
		GeneralsX::Graphics::resolveGraphicsDriver("dxvk");
	ASSERT_NE(dxvk, nullptr);
	EXPECT_GT(dxvk->defaultPriority, resolved->defaultPriority);
#endif

	const auto available = GeneralsX::Graphics::getAvailableGraphicsDrivers();
	const bool foundOpenGL = std::any_of(available.begin(), available.end(), [](const char *id) {
		return id != nullptr && std::strcmp(id, "opengl") == 0;
	});
	EXPECT_TRUE(foundOpenGL);
	EXPECT_STREQ(GeneralsX::Graphics::getGraphicsDriverDisplayName("opengl"), "OpenGL 3.3 (Core)");

	int dummy = 42;
	GeneralsX::Graphics::setSDLWindow(&dummy);
	EXPECT_EQ(GeneralsX::Graphics::getSDLWindow(), &dummy);
	GeneralsX::Graphics::resetGraphicsDriverStateForTesting();
	EXPECT_EQ(GeneralsX::Graphics::getSDLWindow(), nullptr);
}

TEST(OpenGLDriverTest, ParsesGLVersionStringsAndChecksMinimum)
{
	int major = 0;
	int minor = 0;

	ASSERT_TRUE(GeneralsX::Graphics::OpenGL::parseGLVersionString("4.1 Metal - 89.4", major, minor));
	EXPECT_EQ(major, 4);
	EXPECT_EQ(minor, 1);
	EXPECT_TRUE(GeneralsX::Graphics::OpenGL::isGLVersionAtLeast(major, minor, 3, 3));

	ASSERT_TRUE(GeneralsX::Graphics::OpenGL::parseGLVersionString("3.3.0 NVIDIA 550.54", major, minor));
	EXPECT_EQ(major, 3);
	EXPECT_EQ(minor, 3);
	EXPECT_TRUE(GeneralsX::Graphics::OpenGL::isGLVersionAtLeast(major, minor, 3, 3));

	ASSERT_TRUE(GeneralsX::Graphics::OpenGL::parseGLVersionString("OpenGL ES 3.2 v1", major, minor));
	EXPECT_EQ(major, 3);
	EXPECT_EQ(minor, 2);
	EXPECT_FALSE(GeneralsX::Graphics::OpenGL::isGLVersionAtLeast(major, minor, 3, 3));

	ASSERT_TRUE(GeneralsX::Graphics::OpenGL::parseGLVersionString("2.1 Mesa 24.0", major, minor));
	EXPECT_EQ(major, 2);
	EXPECT_EQ(minor, 1);
	EXPECT_FALSE(GeneralsX::Graphics::OpenGL::isGLVersionAtLeast(major, minor, 3, 3));

	EXPECT_FALSE(GeneralsX::Graphics::OpenGL::parseGLVersionString(nullptr, major, minor));
	EXPECT_FALSE(GeneralsX::Graphics::OpenGL::parseGLVersionString("", major, minor));
	EXPECT_FALSE(GeneralsX::Graphics::OpenGL::parseGLVersionString("no version here", major, minor));
}

TEST(OpenGLDriverTest, PacksVertexUniformBlockInStd140Layout)
{
	GeneralsX::Graphics::RHI::GfxVertexUniforms src;
	src.worldViewProj[0] = 2.0f;
	src.worldViewProj[12] = -3.5f;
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

	// GeneralsX @bugfix Mr. Meeseeks 25/12/2026 Update test call and flipY assertion for current GLVertexUniformBlock layout
	const GeneralsX::Graphics::OpenGL::GLVertexUniformBlock block =
		GeneralsX::Graphics::OpenGL::packVertexUniformBlock(
			src,
			GeneralsX::Graphics::OpenGL::kGLFvfFlag_HasNormal | GeneralsX::Graphics::OpenGL::kGLFvfFlag_HasDiffuse,
			true,
			800.0f,
			600.0f);

	EXPECT_FLOAT_EQ(block.worldViewProj[0], 2.0f);
	EXPECT_FLOAT_EQ(block.worldViewProj[12], -3.5f);
	EXPECT_EQ(block.lightFlags[0], 1u);
	EXPECT_EQ(block.lightFlags[3], 1u);
	EXPECT_EQ(block.fogFlags[0], 1u);
	EXPECT_EQ(block.fogFlags[1], 3u);
	EXPECT_EQ(block.fogFlags[3],
		GeneralsX::Graphics::OpenGL::kGLFvfFlag_HasNormal | GeneralsX::Graphics::OpenGL::kGLFvfFlag_HasDiffuse);
	EXPECT_FLOAT_EQ(block.fogParams[0], 10.0f);
	EXPECT_FLOAT_EQ(block.fogParams[1], 250.0f);
	EXPECT_FLOAT_EQ(block.extraParams[0], -1.0f);
	EXPECT_FLOAT_EQ(block.extraParams[1], 800.0f);
	EXPECT_FLOAT_EQ(block.extraParams[2], 600.0f);
	EXPECT_EQ(block.lights[0].meta[0], 3u);
	EXPECT_EQ(block.lights[0].meta[1], 1u);
	EXPECT_FLOAT_EQ(block.lights[0].attenuation[3], 500.0f);
	EXPECT_FLOAT_EQ(block.lights[0].spotAngles[2], 1.5f);
	EXPECT_FLOAT_EQ(block.lights[0].diffuse[0], 0.75f);
}

TEST(OpenGLDriverTest, ProvidesFfpInstancedVertexShader)
{
	const char *source = GeneralsX::Graphics::OpenGL::getFixedFunctionInstancedVertexShaderGlsl();
	ASSERT_NE(source, nullptr);
	EXPECT_NE(std::strstr(source, "a_instRow0"), nullptr);
}

TEST(OpenGLDriverTest, ProvidesFfpBillboardVertexShader)
{
	const char *source = GeneralsX::Graphics::OpenGL::getFixedFunctionBillboardVertexShaderGlsl();
	ASSERT_NE(source, nullptr);
	EXPECT_NE(std::strstr(source, "a_center"), nullptr);
	EXPECT_NE(std::strstr(source, "a_color.bgra"), nullptr);
	EXPECT_NE(std::strstr(source, "a_axes"), nullptr);
	EXPECT_NE(std::strstr(source, "out float gl_ClipDistance[6];"), nullptr);
	const char *miscPos = std::strstr(source, "uvec4 miscFlags;");
	const char *extraPos = std::strstr(source, "vec4 extraParams;");
	ASSERT_NE(miscPos, nullptr);
	ASSERT_NE(extraPos, nullptr);
	EXPECT_LT(miscPos, extraPos);
}

TEST(OpenGLDriverTest, ProvidesSpecializedCombinerFragShaders)
{
	const char *noDiscard = GeneralsX::Graphics::OpenGL::getCombinerNoDiscardFragGlsl();
	ASSERT_NE(noDiscard, nullptr);
	EXPECT_EQ(std::strncmp(noDiscard, "#version 330 core", 17), 0);
	EXPECT_NE(std::strstr(noDiscard, "SAGE_DISABLE_ALPHA_TEST"), nullptr);

	const char *fastTex0 = GeneralsX::Graphics::OpenGL::getCombinerFastTex0ModFragGlsl();
	ASSERT_NE(fastTex0, nullptr);
	EXPECT_EQ(std::strncmp(fastTex0, "#version 330 core", 17), 0);
	EXPECT_NE(std::strstr(fastTex0, "u_tex0"), nullptr);
	EXPECT_EQ(std::strstr(fastTex0, "discard"), nullptr);

	const char *fastDiff = GeneralsX::Graphics::OpenGL::getCombinerFastDiffuseFragGlsl();
	ASSERT_NE(fastDiff, nullptr);
	EXPECT_EQ(std::strncmp(fastDiff, "#version 330 core", 17), 0);
	EXPECT_EQ(std::strstr(fastDiff, "u_tex0"), nullptr);
	EXPECT_EQ(std::strstr(fastDiff, "discard"), nullptr);
}

#endif // SAGE_GFX_OPENGL

} // namespace
