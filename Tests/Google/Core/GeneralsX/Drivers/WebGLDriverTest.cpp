#include <gtest/gtest.h>

#include "WebGLShaders.h"

#include <array>
#include <string>
#include <vector>

namespace
{

using namespace GeneralsX::Graphics::WebGL;
namespace RHI = GeneralsX::Graphics::RHI;

TEST(WebGLDriverTest, UniformBlocksAre16ByteAlignedAndPacked)
{
	EXPECT_EQ(sizeof(WebGLVertexUniformBlock) % 16u, 0u);
	EXPECT_EQ(sizeof(WebGLCombinerUniformBlock) % 16u, 0u);
	EXPECT_EQ(sizeof(WebGLVsCustomConstantsBlock) % 16u, 0u);
	EXPECT_EQ(sizeof(WebGLPsConstantsBlock) % 16u, 0u);

	RHI::GfxVertexUniforms src;
	src.lightingEnable = 1u;
	src.specularEnable = 1u;
	src.fogEnable = 1u;
	src.clipPlaneMask = 0x5u;
	const WebGLVertexUniformBlock packed = packWebGLVertexUniformBlock(
		src,
		kWebGLFvfFlag_HasNormal | kWebGLFvfFlag_Tex0Is2D,
		true,
		1280.0f,
		800.0f);
	EXPECT_EQ(packed.lightFlags[0], 1u);
	EXPECT_EQ(packed.lightFlags[3], 1u);
	EXPECT_EQ(packed.fogFlags[0], 1u);
	EXPECT_EQ(packed.fogFlags[3], kWebGLFvfFlag_HasNormal | kWebGLFvfFlag_Tex0Is2D);
	EXPECT_EQ(packed.miscFlags[1], 0x5u);
	EXPECT_FLOAT_EQ(packed.extraParams[0], -1.0f);
	EXPECT_FLOAT_EQ(packed.extraParams[1], 1280.0f);
	EXPECT_FLOAT_EQ(packed.extraParams[2], 800.0f);
}

TEST(WebGLDriverTest, CoreShadersUseGles300AndSupportDot3AndClipPlanes)
{
	const std::string canonVs = getCanonicalVertexShaderSource();
	const std::string ffpVs = getFixedFunctionVertexShaderSource();
	const std::string combFs = getCombinerFragmentShaderSource();

	EXPECT_NE(canonVs.find("#version 300 es"), std::string::npos);
	EXPECT_NE(ffpVs.find("#version 300 es"), std::string::npos);
	EXPECT_NE(combFs.find("#version 300 es"), std::string::npos);
	EXPECT_NE(ffpVs.find("v_clipDist[p] = dot(clipWorldPos, u_vs.clipPlanes[p])"), std::string::npos);
	EXPECT_NE(combFs.find("apply_user_clip_planes()"), std::string::npos);
	EXPECT_NE(combFs.find("if (op == 24u)"), std::string::npos);
	EXPECT_EQ(ffpVs.find("gl_ClipDistance"), std::string::npos);
}

TEST(WebGLDriverTest, TranslatesD3D8PixelAndVertexShadersToGles300)
{
	// ps_1_1: tex t0; mov r0, t0; end
	const uint32_t psBytecode[] = {
		0xFFFF0101u,
		0x00000042u, 0xB00F0000u,
		0x00000001u, 0x800F0000u, 0xB0E40000u,
		0x0000FFFFu
	};
	std::string psGlsl;
	std::string psErr;
	ASSERT_TRUE(translateD3D8PixelShaderToGles3(psBytecode, 7u, psGlsl, &psErr)) << psErr;
	EXPECT_NE(psGlsl.find("#version 300 es"), std::string::npos);
	EXPECT_NE(psGlsl.find("texture(u_tex0"), std::string::npos);

	// vs_1_1: stream 0, v0 float3; m4x4 oPos, v0, c0; end
	const uint32_t vsDecl[] = {
		0x20000000u, // STREAM 0
		0x40020000u, // STREAMDATA float3 -> v0
		0xFFFFFFFFu
	};
	const uint32_t vsFunc[] = {
		0xFFFE0101u,
		0x00000014u, 0xC00F0000u, 0x90E40000u, 0xA0E40000u,
		0x0000FFFFu
	};
	std::string vsGlsl;
	std::vector<WebGLVsInputElement> inputs;
	std::string vsErr;
	ASSERT_TRUE(translateD3D8VertexShaderToGles3(vsDecl, 3u, vsFunc, 6u, vsGlsl, inputs, &vsErr)) << vsErr;
	ASSERT_EQ(inputs.size(), 1u);
	EXPECT_EQ(inputs[0].semanticIndex, 0u);
	EXPECT_NE(vsGlsl.find("#version 300 es"), std::string::npos);
	EXPECT_NE(vsGlsl.find("u_vsCustom.vsConst[0]"), std::string::npos);
}

} // namespace
