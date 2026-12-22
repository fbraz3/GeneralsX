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
//  D3D8FormatUtils.h
//  Shared Direct3D 8 surface format, pitch, DXT decompression, and RGBA8 helpers
//  GeneralsX @refactor Mr. Meeseeks 08/12/2026 Extract format logic from WebGPUD3D8 into Common
//
////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "GraphicsDriver/IGfxBackend.h"

#include <d3d8.h>

#include <cstdint>
#include <vector>

namespace GeneralsX
{
namespace Graphics
{
namespace Common
{

uint32_t formatRowPitch(D3DFORMAT format, uint32_t width);
uint32_t formatRowCount(D3DFORMAT format, uint32_t height);
bool isCompressedFormat(D3DFORMAT format);
bool isDepthStencilFormat(D3DFORMAT format);
RHI::GfxPixelFormat toCompressedGfxFormat(D3DFORMAT format);

void decode565(uint16_t value, uint8_t rgba[4]);
void decodeDXT(const uint8_t *source, uint32_t width, uint32_t height, D3DFORMAT format, std::vector<uint8_t> &rgba);
void convertToRGBA8(const uint8_t *source, uint32_t width, uint32_t height, D3DFORMAT format, std::vector<uint8_t> &rgba);
bool convertFromRGBA8(const uint8_t *rgba, uint32_t srcPitch, uint32_t width, uint32_t height, D3DFORMAT dstFormat, uint8_t *dst, uint32_t dstPitch);

} // namespace Common
} // namespace Graphics
} // namespace GeneralsX
