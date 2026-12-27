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
#include "GraphicsDriver/Common/D3D8FormatUtils.h"
#include "GraphicsDriver/Common/D3D8ShaderIR.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3dcompiler.h>
#endif

#include <algorithm>
#include <array>
#include <cstring>
#include <string>
#include <vector>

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

TEST(D3D11DriverTest, PacksExtendedVertexAndCombinerBlocks)
{
	GeneralsX::Graphics::RHI::GfxVertexUniforms vsSrc;
	vsSrc.materialPower = 32.0f;
	vsSrc.localViewer = 0u;
	vsSrc.clipPlaneMask = 0x5u;
	vsSrc.clipPlanes[0][0] = 1.0f;
	vsSrc.clipPlanes[2][3] = -4.0f;
	const auto vsBlock = GeneralsX::Graphics::D3D11::packD3D11VertexUniformBlock(vsSrc, 0u);
	EXPECT_FLOAT_EQ(vsBlock.fogParams[3], 32.0f);
	EXPECT_EQ(vsBlock.miscFlags[0], 0u);
	EXPECT_EQ(vsBlock.miscFlags[1], 0x5u);
	EXPECT_FLOAT_EQ(vsBlock.clipPlanes[0][0], 1.0f);
	EXPECT_FLOAT_EQ(vsBlock.clipPlanes[2][3], -4.0f);

	GeneralsX::Graphics::RHI::GfxDrawBindings bindings;
	bindings.colorArg0 = { 2u, 3u, 1u, 0u };
	bindings.alphaArg0 = { 4u, 1u, 2u, 3u };
	bindings.texTransformFlags = { 0x103u, 2u, 0u, 0u };
	const auto psBlock = GeneralsX::Graphics::D3D11::packD3D11CombinerUniformBlock(bindings, true);
	EXPECT_EQ(psBlock.colorArg0[0], 2u);
	EXPECT_EQ(psBlock.alphaArg0[0], 4u);
	EXPECT_EQ(psBlock.texTransformFlags[0], 0x103u);
	EXPECT_EQ(psBlock.gammaFlags[0], 1u);
}

TEST(D3D11DriverTest, PacksVertexUniformBlockIntoSkipsUnusedFieldsAndPreservesRequired)
{
	using namespace GeneralsX::Graphics::D3D11;
	GeneralsX::Graphics::RHI::GfxVertexUniforms src;
	src.viewport[0] = 10.0f;
	src.viewport[2] = 1280.0f;
	src.viewport[3] = 720.0f;
	src.texCoordIndex[0] = 2u;
	src.fogEnable = 1u;
	src.fogVertexMode = 3u;
	src.rangeFogEnable = 1u;
	src.world[0] = 3.0f;
	src.normalizeNormals = 1u;
	src.lightingEnable = 0u;
	src.clipPlaneMask = 0x2u;
	src.clipPlanes[1][2] = 9.0f;
	src.texTransformFlags[0] = 2u;
	src.textureMatrices[0][0] = 5.0f;
	src.textureMatrices[1][0] = 7.0f;
	src.materialDiffuse[0] = 0.25f;
	src.lights[0].type = 3u;
	src.lights[0].enabled = 1u;
	src.lights[0].diffuse[0] = 0.9f;

	// 1) Pre-transformed (XYZRHW): only viewport, texCoordIndex, fogFlags are written.
	D3D11VertexUniformBlock dst;
	std::memset(&dst, 0xA5, sizeof(dst));
	packD3D11VertexUniformBlockInto(dst, src, kD3D11FvfFlag_PreTransformed);
	EXPECT_FLOAT_EQ(dst.viewport[0], 10.0f);
	EXPECT_FLOAT_EQ(dst.viewport[2], 1280.0f);
	EXPECT_EQ(dst.texCoordIndex[0], 2u);
	EXPECT_EQ(dst.fogFlags[0], 1u);
	EXPECT_EQ(dst.fogFlags[1], 3u);
	EXPECT_EQ(dst.fogFlags[2], 1u);
	EXPECT_EQ(dst.fogFlags[3], kD3D11FvfFlag_PreTransformed);
	uint8_t sentinelByte = 0u;
	std::memcpy(&sentinelByte, &dst.world[0], 1u);
	EXPECT_EQ(sentinelByte, 0xA5u);
	std::memcpy(&sentinelByte, &dst.lights[0].meta[0], 1u);
	EXPECT_EQ(sentinelByte, 0xA5u);

	// 2) 3D unlit: matrices, normalizeNormals, fog, active clip planes & tex matrices written; lights/materials skipped.
	std::memset(&dst, 0x5A, sizeof(dst));
	packD3D11VertexUniformBlockInto(dst, src, kD3D11FvfFlag_HasNormal);
	EXPECT_FLOAT_EQ(dst.world[0], 3.0f);
	EXPECT_EQ(dst.lightFlags[0], 0u);
	EXPECT_EQ(dst.lightFlags[2], 1u);
	EXPECT_EQ(dst.miscFlags[1], 0x2u);
	EXPECT_FLOAT_EQ(dst.clipPlanes[1][2], 9.0f);
	EXPECT_FLOAT_EQ(dst.textureMatrices[0][0], 5.0f);
	std::memcpy(&sentinelByte, &dst.textureMatrices[1][0], 1u);
	EXPECT_EQ(sentinelByte, 0x5Au);
	std::memcpy(&sentinelByte, &dst.materialDiffuse[0], 1u);
	EXPECT_EQ(sentinelByte, 0x5Au);
	std::memcpy(&sentinelByte, &dst.lights[0].meta[0], 1u);
	EXPECT_EQ(sentinelByte, 0x5Au);

	// 3) 3D lit: materials, materialSources, globalAmbient, and enabled light payloads are written.
	src.lightingEnable = 1u;
	std::memset(&dst, 0x3C, sizeof(dst));
	packD3D11VertexUniformBlockInto(dst, src, kD3D11FvfFlag_HasNormal);
	EXPECT_EQ(dst.lightFlags[0], 1u);
	EXPECT_FLOAT_EQ(dst.materialDiffuse[0], 0.25f);
	EXPECT_EQ(dst.lights[0].meta[0], 3u);
	EXPECT_EQ(dst.lights[0].meta[1], 1u);
	EXPECT_FLOAT_EQ(dst.lights[0].diffuse[0], 0.9f);
	EXPECT_EQ(dst.lights[1].meta[1], 0u);
}

TEST(D3D11DriverTest, FormatUtilsPitchAndReadbackConversion)
{
	EXPECT_EQ(GeneralsX::Graphics::Common::formatRowPitch(D3DFMT_V8U8, 16u), 32u);
	EXPECT_EQ(GeneralsX::Graphics::Common::formatRowPitch(D3DFMT_R8G8B8, 16u), 48u);
	EXPECT_EQ(GeneralsX::Graphics::Common::formatRowPitch(D3DFMT_D16, 16u), 32u);
	EXPECT_EQ(GeneralsX::Graphics::Common::formatRowPitch(D3DFMT_D24S8, 16u), 64u);

	const std::array<uint8_t, 8> srcRgba = {
		0x11u, 0x22u, 0x33u, 0x44u,
		0xF8u, 0x00u, 0x00u, 0xFFu
	};
	std::array<uint8_t, 8> argbBuf = {};
	ASSERT_TRUE(GeneralsX::Graphics::Common::convertFromRGBA8(
		srcRgba.data(), 8u, 2u, 1u, D3DFMT_A8R8G8B8, argbBuf.data(), 8u));
	std::vector<uint8_t> roundTrip;
	GeneralsX::Graphics::Common::convertToRGBA8(argbBuf.data(), 2u, 1u, D3DFMT_A8R8G8B8, roundTrip);
	ASSERT_EQ(roundTrip.size(), 8u);
	for (size_t i = 0; i < srcRgba.size(); ++i)
	{
		EXPECT_EQ(roundTrip[i], srcRgba[i]);
	}

	std::array<uint8_t, 4> rgb565Buf = {};
	ASSERT_TRUE(GeneralsX::Graphics::Common::convertFromRGBA8(
		srcRgba.data(), 8u, 2u, 1u, D3DFMT_R5G6B5, rgb565Buf.data(), 4u));
	GeneralsX::Graphics::Common::convertToRGBA8(rgb565Buf.data(), 2u, 1u, D3DFMT_R5G6B5, roundTrip);
	EXPECT_EQ(roundTrip[4], 255u);
	EXPECT_EQ(roundTrip[5], 0u);
	EXPECT_EQ(roundTrip[6], 0u);
}

TEST(D3D11DriverTest, LiveD3DCompileValidatesCoreAndPostProcessShaders)
{
	wchar_t sysDir[MAX_PATH] = {};
	ASSERT_GT(GetSystemDirectoryW(sysDir, MAX_PATH), 0u);
	wchar_t dllPath[MAX_PATH] = {};
	ASSERT_GT(swprintf_s(dllPath, MAX_PATH, L"%ls\\d3dcompiler_47.dll", sysDir), 0);
	HMODULE comp = LoadLibraryExW(dllPath, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
	if (!comp)
	{
		comp = LoadLibraryW(L"d3dcompiler_47.dll");
	}
	ASSERT_NE(comp, nullptr);
	auto compileFn = reinterpret_cast<pD3DCompile>(GetProcAddress(comp, "D3DCompile"));
	ASSERT_NE(compileFn, nullptr);

	auto verifyCompile = [&](const char *name, const char *src, const char *target) {
		ID3DBlob *blob = nullptr;
		ID3DBlob *err = nullptr;
		const HRESULT hr = compileFn(src, std::strlen(src), name, nullptr, nullptr, "main", target,
			D3DCOMPILE_ENABLE_STRICTNESS, 0u, &blob, &err);
		std::string errMsg;
		if (err && err->GetBufferPointer())
		{
			errMsg.assign(static_cast<const char *>(err->GetBufferPointer()), err->GetBufferSize());
			err->Release();
		}
		if (blob) blob->Release();
		EXPECT_TRUE(SUCCEEDED(hr)) << name << " failed: " << errMsg;
	};

	verifyCompile("canonical_vs", GeneralsX::Graphics::D3D11::getCanonicalVertexShaderHlsl(), "vs_4_0");
	verifyCompile("ffp_vs", GeneralsX::Graphics::D3D11::getFfpVertexShaderHlsl(), "vs_4_0");
	verifyCompile("combiner_ps", GeneralsX::Graphics::D3D11::getCombinerPixelShaderHlsl(), "ps_4_0");

	static const uint32_t kCopyPs[] = {
		0xFFFF0101u, 0x00000042u, 0xB00F0000u, 0x00000001u, 0x800F0000u, 0xB0E40000u, 0x0000FFFFu
	};
	static const uint32_t kBloomExtractPs[] = {
		0xFFFF0101u,
		0x00000051u, 0xA00F0000u, 0x3E991687u, 0x3F1645A2u, 0x3DE978D5u, 0x00000000u,
		0x00000051u, 0xA00F0001u, 0x3F333333u, 0x3F333333u, 0x3F333333u, 0x00000000u,
		0x00000051u, 0xA00F0002u, 0x40000000u, 0x40000000u, 0x40000000u, 0x3F800000u,
		0x00000042u, 0xB00F0000u,
		0x00000008u, 0x80070001u, 0xB0E40000u, 0xA0E40000u,
		0x00000003u, 0x80170001u, 0x80E40001u, 0xA0E40001u,
		0x00000005u, 0x80070000u, 0xB0E40000u, 0x80E40001u,
		0x00000005u, 0x80070000u, 0x80E40000u, 0xA0E40002u,
		0x40000001u, 0x80080000u, 0xA0E40002u,
		0x0000FFFFu
	};
	static const uint32_t kBloomBlur4TapPs[] = {
		0xFFFF0101u,
		0x00000051u, 0xA00F0000u, 0x3E800000u, 0x3E800000u, 0x3E800000u, 0x3E800000u,
		0x00000042u, 0xB00F0000u, 0x00000042u, 0xB00F0001u, 0x00000042u, 0xB00F0002u, 0x00000042u, 0xB00F0003u,
		0x00000002u, 0x800F0000u, 0xB0E40000u, 0xB0E40001u,
		0x00000002u, 0x800F0001u, 0xB0E40002u, 0xB0E40003u,
		0x00000002u, 0x800F0000u, 0x80E40000u, 0x80E40001u,
		0x00000005u, 0x800F0000u, 0x80E40000u, 0xA0E40000u,
		0x0000FFFFu
	};
	static const uint32_t kBloomCompositePs[] = {
		0xFFFF0101u,
		0x00000051u, 0xA00F0000u, 0x3F266666u, 0x3F266666u, 0x3F266666u, 0x3F800000u,
		0x00000042u, 0xB00F0000u, 0x00000042u, 0xB00F0001u,
		0x00000004u, 0x80170000u, 0xB0E40001u, 0xA0E40000u, 0xB0E40000u,
		0x40000001u, 0x80080000u, 0xB0E40000u,
		0x0000FFFFu
	};
	static const uint32_t kBloomCompositeHdrPs[] = {
		0xFFFF0101u,
		0x00000051u, 0xA00F0000u, 0x3F266666u, 0x3F266666u, 0x3F266666u, 0x3F800000u,
		0x00000051u, 0xA00F0001u, 0x3E4CCCCDu, 0x3E4CCCCDu, 0x3E4CCCCDu, 0x00000000u,
		0x00000042u, 0xB00F0000u, 0x00000042u, 0xB00F0001u,
		0x00000004u, 0x80070000u, 0xB0E40001u, 0xA0E40000u, 0xB0E40000u,
		0x00000005u, 0x80070001u, 0x80E40000u, 0xA0E40001u,
		0x00000001u, 0x80070001u, 0x86E40001u,
		0x00000005u, 0x80070000u, 0x80E40000u, 0x80E40001u,
		0x40000001u, 0x80080000u, 0xB0E40000u,
		0x0000FFFFu
	};
	static const uint32_t kToneMapOnlyPs[] = {
		0xFFFF0101u,
		0x00000051u, 0xA00F0001u, 0x3E4CCCCDu, 0x3E4CCCCDu, 0x3E4CCCCDu, 0x00000000u,
		0x00000042u, 0xB00F0000u,
		0x00000005u, 0x80070001u, 0xB0E40000u, 0xA0E40001u,
		0x00000001u, 0x80070001u, 0x86E40001u,
		0x00000005u, 0x80070000u, 0xB0E40000u, 0x80E40001u,
		0x40000001u, 0x80080000u, 0xB0E40000u,
		0x0000FFFFu
	};
	static const uint32_t kFxaaPs[] = {
		0xFFFF0101u,
		0x00000051u, 0xA00F0000u, 0x3E991687u, 0x3F1645A2u, 0x3DE978D5u, 0x00000000u,
		0x00000051u, 0xA00F0001u, 0x3EAAAAAFu, 0x3EAAAAAFu, 0x3EAAAAAFu, 0x3F800000u,
		0x00000042u, 0xB00F0000u, 0x00000042u, 0xB00F0001u, 0x00000042u, 0xB00F0002u, 0x00000042u, 0xB00F0003u,
		0x00000002u, 0x800F0000u, 0xB0E40001u, 0xB0E40002u,
		0x00000002u, 0x800F0000u, 0x80E40000u, 0xB0E40003u,
		0x00000005u, 0x800F0000u, 0x80E40000u, 0xA0E40001u,
		0x00000003u, 0x800F0001u, 0xB0E40001u, 0xB0E40003u,
		0x00000008u, 0x80070001u, 0x80E40001u, 0xA0E40000u,
		0x00000012u, 0x80070000u, 0x80E40001u, 0x80E40000u, 0xB0E40000u,
		0x40000001u, 0x80080000u, 0xB0E40000u,
		0x0000FFFFu
	};
	// ps.1.4 texld r0, t0; mad r0, r0, c0, c1
	static const uint32_t kPs14Sample[] = {
		0xFFFF0104u,
		0x00000042u, 0x800F0000u, 0xB0E40000u,
		0x00000004u, 0x800F0000u, 0x80E40000u, 0xA0E40000u, 0xA0E40001u,
		0x0000FFFFu
	};

	struct ShaderCase { const char *name; const uint32_t *code; uint32_t count; };
	const ShaderCase cases[] = {
		{ "Copy", kCopyPs, static_cast<uint32_t>(std::size(kCopyPs)) },
		{ "BloomExtract", kBloomExtractPs, static_cast<uint32_t>(std::size(kBloomExtractPs)) },
		{ "BloomBlur4Tap", kBloomBlur4TapPs, static_cast<uint32_t>(std::size(kBloomBlur4TapPs)) },
		{ "BloomComposite", kBloomCompositePs, static_cast<uint32_t>(std::size(kBloomCompositePs)) },
		{ "BloomCompositeHDR", kBloomCompositeHdrPs, static_cast<uint32_t>(std::size(kBloomCompositeHdrPs)) },
		{ "ToneMapOnly", kToneMapOnlyPs, static_cast<uint32_t>(std::size(kToneMapOnlyPs)) },
		{ "FXAA", kFxaaPs, static_cast<uint32_t>(std::size(kFxaaPs)) },
		{ "ps_1_4", kPs14Sample, static_cast<uint32_t>(std::size(kPs14Sample)) }
	};
	for (const auto &sc : cases)
	{
		std::string hlsl;
		std::string err;
		ASSERT_TRUE(GeneralsX::Graphics::D3D11::translateD3D8PixelShaderToHlsl(sc.code, sc.count, hlsl, &err))
			<< sc.name << " translate error: " << err;
		verifyCompile(sc.name, hlsl.c_str(), "ps_4_0");
	}

	FreeLibrary(comp);
}

TEST(D3D11DriverTest, VertexShaderIrPreservesZeroFogAndClampsOutputColor)
{
	using namespace GeneralsX::Graphics::Common;
	const DWORD decl[] = {
		D3DVSD_STREAM(0),
		D3DVSD_REG(0, D3DVSDT_FLOAT3),
		D3DVSD_END()
	};
	const DWORD kNoSwizzle = 0xE4u << D3DVS_SWIZZLE_SHIFT;
	const DWORD dstPos = 0x80000000u | D3DSPR_RASTOUT | D3DSP_WRITEMASK_ALL | 0u;
	const DWORD dstFog = 0x80000000u | D3DSPR_RASTOUT | D3DSP_WRITEMASK_0 | 1u;
	const DWORD dstD0  = 0x80000000u | D3DSPR_ATTROUT | D3DSP_WRITEMASK_ALL | 0u;
	const DWORD srcC0  = 0x80000000u | D3DSPR_CONST | kNoSwizzle | 0u;
	const DWORD srcC1  = 0x80000000u | D3DSPR_CONST | kNoSwizzle | 1u;

	const DWORD funcWithFogZero[] = {
		D3DVS_VERSION(1, 1),
		D3DSIO_MOV, dstPos, 0x80000000u | D3DSPR_INPUT | kNoSwizzle | 0u,
		D3DSIO_MOV, dstD0, srcC0,
		D3DSIO_MOV, dstFog, srcC1,
		D3DSIO_END
	};
	const DWORD funcWithoutFog[] = {
		D3DVS_VERSION(1, 1),
		D3DSIO_MOV, dstPos, 0x80000000u | D3DSPR_INPUT | kNoSwizzle | 0u,
		D3DSIO_END
	};

	VertexShaderProgram progWithFog;
	ASSERT_TRUE(parseVertexShader(decl, funcWithFogZero, progWithFog));
	VertexShaderProgram progNoFog;
	ASSERT_TRUE(parseVertexShader(decl, funcWithoutFog, progNoFog));

	std::array<std::array<float, 4>, 96> constants = {};
	constants[0] = { 1.5f, -0.25f, 0.5f, 2.0f };
	constants[1] = { 0.0f, 0.0f, 0.0f, 0.0f };
	const float pos[3] = { 0.0f, 0.0f, 0.5f };

	const auto outFog = evaluateVertexShader(progWithFog, constants, 0u, 0u,
		reinterpret_cast<const uint8_t *>(pos), sizeof(pos));
	EXPECT_FLOAT_EQ(outFog.fog, 0.0f);
	EXPECT_FLOAT_EQ(outFog.color[0], 1.0f);
	EXPECT_FLOAT_EQ(outFog.color[1], 0.0f);
	EXPECT_FLOAT_EQ(outFog.color[2], 0.5f);
	EXPECT_FLOAT_EQ(outFog.color[3], 1.0f);

	const auto outDefaultFog = evaluateVertexShader(progNoFog, constants, 0u, 0u,
		reinterpret_cast<const uint8_t *>(pos), sizeof(pos));
	EXPECT_FLOAT_EQ(outDefaultFog.fog, 1.0f);
}

TEST(D3D11DriverTest, LiveD3DCompileValidatesCustomVertexAndBumpShaders)
{
	wchar_t sysDir[MAX_PATH] = {};
	ASSERT_GT(GetSystemDirectoryW(sysDir, MAX_PATH), 0u);
	wchar_t dllPath[MAX_PATH] = {};
	ASSERT_GT(swprintf_s(dllPath, MAX_PATH, L"%ls\\d3dcompiler_47.dll", sysDir), 0);
	HMODULE comp = LoadLibraryExW(dllPath, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
	if (!comp)
	{
		comp = LoadLibraryW(L"d3dcompiler_47.dll");
	}
	ASSERT_NE(comp, nullptr);
	auto compileFn = reinterpret_cast<pD3DCompile>(GetProcAddress(comp, "D3DCompile"));
	ASSERT_NE(compileFn, nullptr);

	auto verifyCompile = [&](const char *name, const char *src, const char *target) {
		ID3DBlob *blob = nullptr;
		ID3DBlob *err = nullptr;
		const HRESULT hr = compileFn(src, std::strlen(src), name, nullptr, nullptr, "main", target,
			D3DCOMPILE_ENABLE_STRICTNESS, 0u, &blob, &err);
		std::string errMsg;
		if (err && err->GetBufferPointer())
		{
			errMsg.assign(static_cast<const char *>(err->GetBufferPointer()), err->GetBufferSize());
			err->Release();
		}
		if (blob) blob->Release();
		EXPECT_TRUE(SUCCEEDED(hr)) << name << " failed:\n" << errMsg << "\nSource:\n" << src;
	};

	const DWORD kNoSwizzle = 0xE4u << D3DVS_SWIZZLE_SHIFT;
	const uint32_t treesDecl[] = {
		D3DVSD_STREAM(0),
		D3DVSD_REG(0, D3DVSDT_FLOAT3),
		D3DVSD_REG(1, D3DVSDT_D3DCOLOR),
		D3DVSD_REG(2, D3DVSDT_UBYTE4),
		D3DVSD_END()
	};
	const uint32_t dstPos = 0x80000000u | D3DSPR_RASTOUT | D3DSP_WRITEMASK_ALL | 0u;
	const uint32_t dstFog = 0x80000000u | D3DSPR_RASTOUT | D3DSP_WRITEMASK_0 | 1u;
	const uint32_t dstD0  = 0x80000000u | D3DSPR_ATTROUT | D3DSP_WRITEMASK_ALL | 0u;
	const uint32_t dstT0  = 0x80000000u | D3DSPR_TEXCRDOUT | D3DSP_WRITEMASK_ALL | 0u;
	const uint32_t dstR0  = 0x80000000u | 0u /* TEMP */ | D3DSP_WRITEMASK_ALL | 0u;
	const uint32_t dstA0X = 0x80000000u | D3DSPR_ADDR | D3DSP_WRITEMASK_0 | 0u;
	const uint32_t srcV0  = 0x80000000u | D3DSPR_INPUT | kNoSwizzle | 0u;
	const uint32_t srcV1  = 0x80000000u | D3DSPR_INPUT | kNoSwizzle | 1u;
	const uint32_t srcV2  = 0x80000000u | D3DSPR_INPUT | kNoSwizzle | 2u;
	const uint32_t srcR0  = 0x80000000u | 0u /* TEMP */ | kNoSwizzle | 0u;
	const uint32_t srcC0  = 0x80000000u | D3DSPR_CONST | kNoSwizzle | 0u;
	const uint32_t srcC4  = 0x80000000u | D3DSPR_CONST | kNoSwizzle | 4u;
	const uint32_t srcC8Rel = 0x80000000u | D3DSPR_CONST | D3DVS_ADDRMODE_RELATIVE | kNoSwizzle | 8u;

	const uint32_t treesFunc[] = {
		D3DVS_VERSION(1, 1),
		D3DSIO_MOV, dstA0X, srcV2,
		D3DSIO_MAD, dstR0, srcV0, srcC8Rel, srcC0,
		D3DSIO_M4x4, dstPos, srcR0, srcC4,
		D3DSIO_MOV, dstD0, srcV1,
		D3DSIO_MOV, dstFog, srcR0,
		D3DSIO_MOV, dstT0, srcV0,
		D3DSIO_END
	};
	std::string treesHlsl;
	std::vector<GeneralsX::Graphics::D3D11::D3D11VsInputElement> inputs;
	std::string err;
	ASSERT_TRUE(GeneralsX::Graphics::D3D11::translateD3D8VertexShaderToHlsl(
		treesDecl, static_cast<uint32_t>(std::size(treesDecl)),
		treesFunc, static_cast<uint32_t>(std::size(treesFunc)),
		treesHlsl, inputs, &err)) << err;
	EXPECT_EQ(inputs.size(), 3u);
	verifyCompile("trees_vs", treesHlsl.c_str(), "vs_4_0");

	const uint32_t extendedVsFunc[] = {
		D3DVS_VERSION(1, 1),
		D3DSIO_DP3, dstR0, srcV0, srcC0,
		D3DSIO_DP4, dstR0, srcR0, srcC4,
		D3DSIO_RCP, dstR0, srcR0,
		D3DSIO_RSQ, dstR0, srcR0,
		D3DSIO_MIN, dstR0, srcR0, srcC0,
		D3DSIO_MAX, dstR0, srcR0, srcC4,
		D3DSIO_SLT, dstR0, srcR0, srcC0,
		D3DSIO_SGE, dstR0, srcR0, srcC4,
		D3DSIO_FRC, dstR0, srcR0,
		D3DSIO_EXP, dstR0, srcR0,
		D3DSIO_LOG, dstR0, srcR0,
		D3DSIO_LIT, dstR0, srcR0,
		D3DSIO_DST, dstR0, srcR0, srcC0,
		D3DSIO_M3x3, dstR0, srcV0, srcC0,
		D3DSIO_M4x3, dstPos, srcR0, srcC4,
		D3DSIO_END
	};
	std::string extHlsl;
	ASSERT_TRUE(GeneralsX::Graphics::D3D11::translateD3D8VertexShaderToHlsl(
		treesDecl, static_cast<uint32_t>(std::size(treesDecl)),
		extendedVsFunc, static_cast<uint32_t>(std::size(extendedVsFunc)),
		extHlsl, inputs, &err)) << err;
	verifyCompile("extended_vs", extHlsl.c_str(), "vs_4_0");

	// ps.1.1 tex t0; texbem t1, t0; texbeml t2, t0; mov r0, t1; add r0, r0, t2
	const uint32_t bumpPs[] = {
		0xFFFF0101u,
		0x00000042u, 0xB00F0000u,
		0x00000044u, 0xB00F0001u, 0xB0E40000u,
		0x00000045u, 0xB00F0002u, 0xB0E40000u,
		0x00000001u, 0x800F0000u, 0xB0E40001u,
		0x00000002u, 0x800F0000u, 0x80E40000u, 0xB0E40002u,
		0x0000FFFFu
	};
	std::string bumpHlsl;
	ASSERT_TRUE(GeneralsX::Graphics::D3D11::translateD3D8PixelShaderToHlsl(
		bumpPs, static_cast<uint32_t>(std::size(bumpPs)), bumpHlsl, &err)) << err;
	verifyCompile("bump_ps", bumpHlsl.c_str(), "ps_4_0");

	FreeLibrary(comp);
}

TEST(D3D11DriverTest, FormatUtilsDXT2UnpremultiplyAndV8U8)
{
	using namespace GeneralsX::Graphics::Common;
	EXPECT_EQ(toCompressedGfxFormat(D3DFMT_DXT2), GeneralsX::Graphics::RHI::GfxPixelFormat::Unknown);
	EXPECT_EQ(toCompressedGfxFormat(D3DFMT_DXT4), GeneralsX::Graphics::RHI::GfxPixelFormat::Unknown);

	const int8_t v8u8Src[4] = { -128, 127, 0, -1 };
	std::vector<uint8_t> rgba;
	convertToRGBA8(reinterpret_cast<const uint8_t *>(v8u8Src), 2u, 1u, D3DFMT_V8U8, rgba);
	ASSERT_EQ(rgba.size(), 8u);
	EXPECT_EQ(rgba[0], 0u);
	EXPECT_EQ(rgba[1], 255u);
	EXPECT_EQ(rgba[4], 128u);
	EXPECT_EQ(rgba[5], 127u);

	// 4x4 DXT2 block: alpha = 0x88 (~136), solid premultiplied color ~ (128, 0, 0) in 565 (c0=c1=0x8000, idx=0)
	uint8_t dxt2[16] = {};
	std::fill_n(dxt2, 8, uint8_t{ 0x88 });
	dxt2[8] = 0x00; dxt2[9] = 0x80; // RGB565 red = 16 -> ~131
	dxt2[10] = 0x00; dxt2[11] = 0x80;
	convertToRGBA8(dxt2, 4u, 4u, D3DFMT_DXT2, rgba);
	ASSERT_EQ(rgba.size(), 64u);
	EXPECT_EQ(rgba[3], 0x88u);
	EXPECT_GT(rgba[0], 200u);
}

TEST(D3D11DriverTest, ProvidesFfpInstancedVertexShaderHlsl)
{
	const char *source = GeneralsX::Graphics::D3D11::getFfpInstancedVertexShaderHlsl();
	ASSERT_NE(source, nullptr);
	EXPECT_NE(std::strstr(source, "instRow0"), nullptr);
	EXPECT_NE(std::strstr(source, "TEXCOORD5"), nullptr);
}

TEST(D3D11DriverTest, ProvidesFfpBillboardVertexShaderHlsl)
{
	const char *source = GeneralsX::Graphics::D3D11::getFfpBillboardVertexShaderHlsl();
	ASSERT_NE(source, nullptr);
	EXPECT_NE(std::strstr(source, "SV_VertexID"), nullptr);
	EXPECT_NE(std::strstr(source, "input.axes"), nullptr);
	EXPECT_EQ(std::strstr(source, ".bgra"), nullptr);
}

TEST(D3D11DriverTest, ProvidesSpecializedCombinerPixelShadersHlsl)
{
	const char *noDiscard = GeneralsX::Graphics::D3D11::getCombinerNoDiscardPixelShaderHlsl();
	ASSERT_NE(noDiscard, nullptr);
	EXPECT_NE(std::strstr(noDiscard, "SAGE_DISABLE_ALPHA_TEST"), nullptr);

	const char *fastTex0 = GeneralsX::Graphics::D3D11::getCombinerFastTex0ModPixelShaderHlsl();
	ASSERT_NE(fastTex0, nullptr);
	EXPECT_NE(std::strstr(fastTex0, "u_tex0.Sample"), nullptr);
	EXPECT_EQ(std::strstr(fastTex0, "discard"), nullptr);

	const char *fastDiff = GeneralsX::Graphics::D3D11::getCombinerFastDiffusePixelShaderHlsl();
	ASSERT_NE(fastDiff, nullptr);
	EXPECT_EQ(std::strstr(fastDiff, "u_tex0"), nullptr);
	EXPECT_EQ(std::strstr(fastDiff, "discard"), nullptr);
}

#endif // SAGE_GFX_D3D11

} // namespace
