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

#include "GraphicsDriver/Common/D3D8ShaderIR.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

namespace
{

using namespace GeneralsX::Graphics::Common;
using GeneralsX::Graphics::RHI::GfxCanonicalVertex;

TEST(D3D8ShaderIRTest, ParseAndEvaluateVertexShader)
{
	// Declaration: stream 0 with v0 (float3), v5 (D3DCOLOR), v7 (float2)
	const std::array<DWORD, 5> declaration = {
		D3DVSD_STREAM(0),
		D3DVSD_REG(D3DVSDE_POSITION, D3DVSDT_FLOAT3),
		D3DVSD_REG(D3DVSDE_DIFFUSE, D3DVSDT_D3DCOLOR),
		D3DVSD_REG(D3DVSDE_TEXCOORD0, D3DVSDT_FLOAT2),
		D3DVSD_END()
	};

	// vs.1.1:
	//   m4x4 oPos, v0, c0
	//   mov oD0, v5
	//   mov oT0, v7
	//   end
	constexpr DWORD kRegOPos = 0xC00F0000U; // D3DSPR_RASTOUT (0x4 << 28 | write all 0xF << 16 | 0x80000000)
	constexpr DWORD kRegOD0  = 0xD00F0000U; // D3DSPR_ATTROUT
	constexpr DWORD kRegOT0  = 0xE00F0000U; // D3DSPR_TEXCRDOUT
	constexpr DWORD kRegV0   = 0x90E40000U | D3DVSDE_POSITION;  // D3DSPR_INPUT | identity swizzle
	constexpr DWORD kRegV5   = 0x90E40000U | D3DVSDE_DIFFUSE;
	constexpr DWORD kRegV7   = 0x90E40000U | D3DVSDE_TEXCOORD0;
	constexpr DWORD kRegC0   = 0xA0E40000U;                     // D3DSPR_CONST | identity swizzle

	const std::array<DWORD, 12> function = {
		D3DVS_VERSION(1, 1),
		D3DSIO_M4x4, kRegOPos, kRegV0, kRegC0,
		D3DSIO_MOV,  kRegOD0,  kRegV5,
		D3DSIO_MOV,  kRegOT0,  kRegV7,
		D3DSIO_END
	};

	VertexShaderProgram program;
	ASSERT_TRUE(parseVertexShader(declaration.data(), function.data(), program));
	EXPECT_EQ(program.elements.size(), 3U);
	EXPECT_EQ(program.instructions.size(), 3U);

	std::array<std::array<float, 4>, 96> constants = {};
	// 2x scale + translation (1, 2, 0.5)
	constants[0] = { 2.0f, 0.0f, 0.0f, 1.0f };
	constants[1] = { 0.0f, 2.0f, 0.0f, 2.0f };
	constants[2] = { 0.0f, 0.0f, 1.0f, 0.5f };
	constants[3] = { 0.0f, 0.0f, 0.0f, 1.0f };

	struct TestVertex
	{
		float x, y, z;
		DWORD color;
		float u, v;
	};
	const TestVertex vertex = { 1.5f, -0.5f, 0.25f, 0xFF4080C0U, 0.25f, 0.75f };

	const GfxCanonicalVertex out = evaluateVertexShader(
		program,
		constants,
		100U,
		200U,
		reinterpret_cast<const uint8_t *>(&vertex),
		sizeof(vertex));

	EXPECT_NEAR(out.position[0], 4.0f + 1.0f / 100.0f, 1e-5f);
	EXPECT_NEAR(out.position[1], 1.0f - 1.0f / 200.0f, 1e-5f);
	EXPECT_NEAR(out.position[2], 0.75f, 1e-5f);
	EXPECT_NEAR(out.position[3], 1.0f, 1e-5f);
	EXPECT_NEAR(out.color[0], 0x40 / 255.0f, 1e-4f);
	EXPECT_NEAR(out.color[1], 0x80 / 255.0f, 1e-4f);
	EXPECT_NEAR(out.color[2], 0xC0 / 255.0f, 1e-4f);
	EXPECT_NEAR(out.color[3], 1.0f, 1e-4f);
	EXPECT_NEAR(out.uv[0][0], 0.25f, 1e-5f);
	EXPECT_NEAR(out.uv[0][1], 0.75f, 1e-5f);
	EXPECT_FLOAT_EQ(out.fog, 1.0f);

	// Reject wrong shader version or missing END token
	const std::array<DWORD, 3> badVersion = { D3DVS_VERSION(2, 0), D3DSIO_END, 0 };
	EXPECT_FALSE(parseVertexShader(declaration.data(), badVersion.data(), program));
	EXPECT_FALSE(parseVertexShader(nullptr, function.data(), program));
}

TEST(D3D8ShaderIRTest, ParsePixelShaderModesAndRejectInvalid)
{
	constexpr DWORD r0Dst = 0x800f0000U;
	constexpr DWORD r0    = 0x80e40000U;
	constexpr DWORD diff  = 0x90e40000U;
	constexpr DWORD diffA = 0x90ff0000U;
	constexpr DWORD tex0  = 0xb0e40000U;
	constexpr DWORD tex1  = 0xb0e40001U;
	constexpr DWORD tex2  = 0xb0e40002U;
	constexpr DWORD tDst0 = D3DSPR_TEXTURE | D3DSP_WRITEMASK_ALL | 0U;
	constexpr DWORD tDst1 = D3DSPR_TEXTURE | D3DSP_WRITEMASK_ALL | 1U;
	constexpr DWORD tDst2 = D3DSPR_TEXTURE | D3DSP_WRITEMASK_ALL | 2U;

	// Mode 1: 2-stage LRP by diffuse.a + MUL diffuse
	{
		const std::array<DWORD, 15> psMode1 = {
			D3DPS_VERSION(1, 1),
			D3DSIO_TEX, tDst0,
			D3DSIO_TEX, tDst1,
			D3DSIO_LRP, r0Dst, diffA, tex1, tex0,
			D3DSIO_MUL, r0Dst, r0, diff,
			D3DSIO_END
		};
		PixelShaderProgram prog;
		ASSERT_TRUE(parsePixelShader(psMode1.data(), prog));
		EXPECT_EQ(prog.mode, 1U);
		EXPECT_EQ(prog.textureCount, 2U);
	}

	// Mode 2: 3-stage MUL t1*t0, *diffuse, *t2
	{
		const std::array<DWORD, 21> psMode2 = {
			D3DPS_VERSION(1, 1),
			D3DSIO_TEX, tDst0,
			D3DSIO_TEX, tDst1,
			D3DSIO_TEX, tDst2,
			D3DSIO_MUL, r0Dst, tex1, tex0,
			D3DSIO_MUL, r0Dst, r0, diff,
			D3DSIO_MUL, r0Dst, r0, tex2,
			D3DSIO_END
		};
		PixelShaderProgram prog;
		ASSERT_TRUE(parsePixelShader(psMode2.data(), prog));
		EXPECT_EQ(prog.mode, 2U);
		EXPECT_EQ(prog.textureCount, 3U);
	}

	// Mode 3: single stage t1 MOV + MUL diffuse
	{
		const std::array<DWORD, 11> psMode3 = {
			D3DPS_VERSION(1, 1),
			D3DSIO_TEX, tDst1,
			D3DSIO_MOV, r0Dst, tex1,
			D3DSIO_MUL, r0Dst, r0, diff,
			D3DSIO_END
		};
		PixelShaderProgram prog;
		ASSERT_TRUE(parsePixelShader(psMode3.data(), prog));
		EXPECT_EQ(prog.mode, 3U);
		EXPECT_EQ(prog.textureCount, 2U);
	}

	// Mode 4: t0*t1*t2*diffuse
	{
		const std::array<DWORD, 21> psMode4 = {
			D3DPS_VERSION(1, 1),
			D3DSIO_TEX, tDst0,
			D3DSIO_TEX, tDst1,
			D3DSIO_TEX, tDst2,
			D3DSIO_MUL, r0Dst, tex0, tex1,
			D3DSIO_MUL, r0Dst, r0, tex2,
			D3DSIO_MUL, r0Dst, r0, diff,
			D3DSIO_END
		};
		PixelShaderProgram prog;
		ASSERT_TRUE(parsePixelShader(psMode4.data(), prog));
		EXPECT_EQ(prog.mode, 4U);
		EXPECT_EQ(prog.textureCount, 3U);
	}

	// Invalid: no textures declared
	const std::array<DWORD, 2> invalidPs = { D3DPS_VERSION(1, 1), D3DSIO_END };
	PixelShaderProgram badProg;
	EXPECT_FALSE(parsePixelShader(invalidPs.data(), badProg));
	EXPECT_FALSE(parsePixelShader(nullptr, badProg));
}

} // namespace
