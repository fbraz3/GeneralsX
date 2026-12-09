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
//  D3D8VertexLayout.cpp
//  Decode Direct3D 8 FVF bitfields into backend-agnostic GfxVertexLayout descriptors
//  GeneralsX @refactor Mr. Meeseeks 08/12/2026 Zero-conversion GPU vertex layout support
//
////////////////////////////////////////////////////////////////////////////////

#include "GraphicsDriver/Common/D3D8VertexLayout.h"

#include <algorithm>

namespace GeneralsX
{
namespace Graphics
{
namespace Common
{
namespace
{

uint32_t texCoordComponentCount(DWORD fvf, uint32_t stage)
{
	const DWORD sizeBits = (fvf >> (16u + stage * 2u)) & 3u;
	switch (sizeBits)
	{
		case 0u: return 2u; // D3DFVF_TEXCOORDSIZE2(stage) == 0
		case 1u: return 3u; // D3DFVF_TEXCOORDSIZE3(stage) == 1
		case 2u: return 4u; // D3DFVF_TEXCOORDSIZE4(stage) == 2
		case 3u: return 1u; // D3DFVF_TEXCOORDSIZE1(stage) == 3
		default: return 2u;
	}
}

RHI::GfxVertexAttrFormat texCoordFormat(uint32_t componentCount)
{
	switch (componentCount)
	{
		case 1u: return RHI::GfxVertexAttrFormat::Float1;
		case 2u: return RHI::GfxVertexAttrFormat::Float2;
		case 3u: return RHI::GfxVertexAttrFormat::Float3;
		case 4u:
		default: return RHI::GfxVertexAttrFormat::Float4;
	}
}

} // namespace

uint32_t computeFVFStride(DWORD fvf)
{
	RHI::GfxVertexLayout layout;
	if (!buildVertexLayoutFromFVF(fvf, 0u, layout))
	{
		return 0u;
	}
	return layout.stride;
}

bool buildVertexLayoutFromFVF(DWORD fvf, uint32_t stride, RHI::GfxVertexLayout &outLayout)
{
	if (fvf == 0u)
	{
		return false;
	}

	RHI::GfxVertexLayout layout;
	layout.fvfKey = static_cast<uint32_t>(fvf);

	uint32_t offset = 0u;
	auto addAttr = [&](RHI::GfxVertexAttrSemantic semantic, RHI::GfxVertexAttrFormat format, uint32_t sizeBytes) {
		if (layout.attributeCount < layout.attributes.size())
		{
			layout.attributes[layout.attributeCount++] = { semantic, format, offset };
		}
		offset += sizeBytes;
	};

	const DWORD positionType = fvf & D3DFVF_POSITION_MASK;
	if (positionType == D3DFVF_XYZ)
	{
		addAttr(RHI::GfxVertexAttrSemantic::Position, RHI::GfxVertexAttrFormat::Float3, 3u * sizeof(float));
	}
	else if (positionType == D3DFVF_XYZRHW)
	{
		layout.preTransformed = true;
		addAttr(RHI::GfxVertexAttrSemantic::PositionRHW, RHI::GfxVertexAttrFormat::Float4, 4u * sizeof(float));
	}
	else if (positionType >= D3DFVF_XYZB1 && positionType <= D3DFVF_XYZB5)
	{
		addAttr(RHI::GfxVertexAttrSemantic::Position, RHI::GfxVertexAttrFormat::Float3, 3u * sizeof(float));
		const uint32_t blendWordCount = ((positionType - D3DFVF_XYZB1) / 2u) + 1u;
		offset += blendWordCount * static_cast<uint32_t>(sizeof(float));
	}
	else
	{
		return false;
	}

	if (fvf & D3DFVF_NORMAL)
	{
		addAttr(RHI::GfxVertexAttrSemantic::Normal, RHI::GfxVertexAttrFormat::Float3, 3u * sizeof(float));
	}
	if (fvf & D3DFVF_PSIZE)
	{
		offset += sizeof(float);
	}
	if (fvf & D3DFVF_DIFFUSE)
	{
		addAttr(RHI::GfxVertexAttrSemantic::Diffuse, RHI::GfxVertexAttrFormat::ColorBGRA8, sizeof(DWORD));
	}
	if (fvf & D3DFVF_SPECULAR)
	{
		addAttr(RHI::GfxVertexAttrSemantic::Specular, RHI::GfxVertexAttrFormat::ColorBGRA8, sizeof(DWORD));
	}

	const uint32_t textureCount = (fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT;
	if (textureCount > 8u)
	{
		return false;
	}

	constexpr std::array<RHI::GfxVertexAttrSemantic, 4> kTexSemantics = {
		RHI::GfxVertexAttrSemantic::TexCoord0,
		RHI::GfxVertexAttrSemantic::TexCoord1,
		RHI::GfxVertexAttrSemantic::TexCoord2,
		RHI::GfxVertexAttrSemantic::TexCoord3,
	};
	for (uint32_t stage = 0u; stage < textureCount; ++stage)
	{
		const uint32_t components = texCoordComponentCount(fvf, stage);
		const uint32_t byteSize = components * static_cast<uint32_t>(sizeof(float));
		if (stage < kTexSemantics.size())
		{
			addAttr(kTexSemantics[stage], texCoordFormat(components), byteSize);
		}
		else
		{
			offset += byteSize;
		}
	}

	if (stride == 0u)
	{
		layout.stride = offset;
	}
	else if (stride < offset)
	{
		return false;
	}
	else
	{
		layout.stride = stride;
	}

	outLayout = layout;
	return true;
}

} // namespace Common
} // namespace Graphics
} // namespace GeneralsX
