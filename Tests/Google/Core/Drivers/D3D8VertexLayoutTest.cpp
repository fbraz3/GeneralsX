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

#include "GraphicsDriver/Common/D3D8VertexLayout.h"

namespace
{

using namespace GeneralsX::Graphics::Common;
using namespace GeneralsX::Graphics::RHI;

TEST(D3D8VertexLayoutTest, ComputesExpectedStridesAndAttributesForGeneralsFVFs)
{
	// XYZ (12) + NORMAL (12) + DIFFUSE (4) + TEX1 float2 (8) = 36 bytes
	{
		const DWORD fvf = D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE | D3DFVF_TEX1;
		EXPECT_EQ(computeFVFStride(fvf), 36U);

		GfxVertexLayout layout;
		ASSERT_TRUE(buildVertexLayoutFromFVF(fvf, 0U, layout));
		EXPECT_FALSE(layout.preTransformed);
		EXPECT_EQ(layout.stride, 36U);
		ASSERT_EQ(layout.attributeCount, 4U);

		EXPECT_EQ(layout.attributes[0].semantic, GfxVertexAttrSemantic::Position);
		EXPECT_EQ(layout.attributes[0].format, GfxVertexAttrFormat::Float3);
		EXPECT_EQ(layout.attributes[0].offset, 0U);

		EXPECT_EQ(layout.attributes[1].semantic, GfxVertexAttrSemantic::Normal);
		EXPECT_EQ(layout.attributes[1].format, GfxVertexAttrFormat::Float3);
		EXPECT_EQ(layout.attributes[1].offset, 12U);

		EXPECT_EQ(layout.attributes[2].semantic, GfxVertexAttrSemantic::Diffuse);
		EXPECT_EQ(layout.attributes[2].format, GfxVertexAttrFormat::ColorBGRA8);
		EXPECT_EQ(layout.attributes[2].offset, 24U);

		EXPECT_EQ(layout.attributes[3].semantic, GfxVertexAttrSemantic::TexCoord0);
		EXPECT_EQ(layout.attributes[3].format, GfxVertexAttrFormat::Float2);
		EXPECT_EQ(layout.attributes[3].offset, 28U);
	}

	// XYZRHW (16) + DIFFUSE (4) + TEX1 float2 (8) = 28 bytes
	{
		const DWORD fvf = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1;
		GfxVertexLayout layout;
		ASSERT_TRUE(buildVertexLayoutFromFVF(fvf, 0U, layout));
		EXPECT_TRUE(layout.preTransformed);
		EXPECT_EQ(layout.stride, 28U);
		ASSERT_EQ(layout.attributeCount, 3U);
		EXPECT_EQ(layout.attributes[0].semantic, GfxVertexAttrSemantic::PositionRHW);
		EXPECT_EQ(layout.attributes[0].format, GfxVertexAttrFormat::Float4);
	}

	// XYZ (12) + SPECULAR (4) + TEX2 with TEX0=Float3 (12) + TEX1=Float1 (4) = 32 bytes
	{
		const DWORD fvf = D3DFVF_XYZ | D3DFVF_SPECULAR | D3DFVF_TEX2 |
			D3DFVF_TEXCOORDSIZE3(0) | D3DFVF_TEXCOORDSIZE1(1);
		GfxVertexLayout layout;
		ASSERT_TRUE(buildVertexLayoutFromFVF(fvf, 0U, layout));
		EXPECT_EQ(layout.stride, 32U);
		ASSERT_EQ(layout.attributeCount, 4U);
		EXPECT_EQ(layout.attributes[1].semantic, GfxVertexAttrSemantic::Specular);
		EXPECT_EQ(layout.attributes[1].offset, 12U);
		EXPECT_EQ(layout.attributes[2].semantic, GfxVertexAttrSemantic::TexCoord0);
		EXPECT_EQ(layout.attributes[2].format, GfxVertexAttrFormat::Float3);
		EXPECT_EQ(layout.attributes[2].offset, 16U);
		EXPECT_EQ(layout.attributes[3].semantic, GfxVertexAttrSemantic::TexCoord1);
		EXPECT_EQ(layout.attributes[3].format, GfxVertexAttrFormat::Float1);
		EXPECT_EQ(layout.attributes[3].offset, 28U);
	}

	// XYZB4 (12 + 16) + NORMAL (12) = 40 bytes
	{
		const DWORD fvf = D3DFVF_XYZB4 | D3DFVF_LASTBETA_UBYTE4 | D3DFVF_NORMAL;
		GfxVertexLayout layout;
		ASSERT_TRUE(buildVertexLayoutFromFVF(fvf, 0U, layout));
		EXPECT_EQ(layout.stride, 40U);
		ASSERT_EQ(layout.attributeCount, 2U);
		EXPECT_EQ(layout.attributes[1].semantic, GfxVertexAttrSemantic::Normal);
		EXPECT_EQ(layout.attributes[1].offset, 28U);
	}

	// Rejects empty/invalid FVF or stride smaller than computed vertex size
	GfxVertexLayout bad;
	EXPECT_EQ(computeFVFStride(0U), 0U);
	EXPECT_FALSE(buildVertexLayoutFromFVF(0U, 0U, bad));
	EXPECT_FALSE(buildVertexLayoutFromFVF(D3DFVF_XYZ | D3DFVF_NORMAL, 16U, bad));
	EXPECT_TRUE(buildVertexLayoutFromFVF(D3DFVF_XYZ, 32U, bad));
	EXPECT_EQ(bad.stride, 32U);
}

} // namespace
