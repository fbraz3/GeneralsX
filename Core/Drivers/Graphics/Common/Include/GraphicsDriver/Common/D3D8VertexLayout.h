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
//  D3D8VertexLayout.h
//  Decode Direct3D 8 FVF bitfields into backend-agnostic GfxVertexLayout descriptors
//  GeneralsX @refactor Mr. Meeseeks 08/12/2026 Zero-conversion GPU vertex layout support
//
////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "GraphicsDriver/IGfxBackend.h"

#include <d3d8.h>

#include <cstdint>

namespace GeneralsX
{
namespace Graphics
{
namespace Common
{

/**
 * Compute byte stride implied by a Direct3D 8 Flexible Vertex Format (FVF) mask.
 * Returns 0 for unrecognized/empty position formats.
 */
uint32_t computeFVFStride(DWORD fvf);

/**
 * Populate `outLayout` from a Direct3D 8 FVF bitmask and optional vertex `stride`
 * (if `stride == 0`, uses computeFVFStride(fvf)). Returns false if invalid or out of bounds.
 */
bool buildVertexLayoutFromFVF(DWORD fvf, uint32_t stride, RHI::GfxVertexLayout &outLayout);

} // namespace Common
} // namespace Graphics
} // namespace GeneralsX
