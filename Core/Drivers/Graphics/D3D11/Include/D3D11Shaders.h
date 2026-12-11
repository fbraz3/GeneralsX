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
//  D3D11Shaders.h
//  HLSL shaders and 16-byte aligned cbuffer uniform packing for D3D11Backend
//  GeneralsX @feature Antigravity 10/12/2026 Phase 3D Direct3D 11 backend
//
////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "GraphicsDriver/IGfxBackend.h"

#include <cstdint>

namespace GeneralsX
{
namespace Graphics
{
namespace D3D11
{

enum D3D11FvfFlagBits : uint32_t
{
	kD3D11FvfFlag_PreTransformed = 1u << 0,
	kD3D11FvfFlag_HasNormal      = 1u << 1,
	kD3D11FvfFlag_HasDiffuse     = 1u << 2,
	kD3D11FvfFlag_HasSpecular    = 1u << 3
};

struct D3D11LightBlock
{
	uint32_t meta[4]      = {}; // type, enabled, 0, 0
	float position[4]     = {};
	float direction[4]    = {};
	float diffuse[4]      = {};
	float ambient[4]      = {};
	float specular[4]     = {};
	float attenuation[4]  = { 1.0f, 0.0f, 0.0f, 0.0f }; // att0, att1, att2, range
	float spotAngles[4]   = {}; // cosHalfTheta, cosHalfPhi, falloff, 0
};

struct alignas(16) D3D11VertexUniformBlock
{
	float world[16]               = {};
	float view[16]                = {};
	float projection[16]          = {};
	float worldView[16]           = {};
	float worldViewProj[16]       = {};
	float normalMatrix[16]        = {};
	float textureMatrices[4][16]  = {};
	uint32_t texCoordIndex[4]     = {};
	uint32_t texTransformFlags[4] = {};
	float viewport[4]             = {};
	float materialDiffuse[4]      = { 1.0f, 1.0f, 1.0f, 1.0f };
	float materialAmbient[4]      = { 1.0f, 1.0f, 1.0f, 1.0f };
	float materialSpecular[4]     = {};
	float materialEmissive[4]     = {};
	float globalAmbient[4]        = {};
	uint32_t lightFlags[4]        = {}; // lightingEnable, colorVertex, normalizeNormals, specularEnable
	uint32_t materialSources[4]   = {}; // diffuseSource, ambientSource, emissiveSource, specularSource
	uint32_t fogFlags[4]          = {}; // fogEnable, fogVertexMode, rangeFogEnable, fvfFlags
	float fogParams[4]            = {}; // fogStart, fogEnd, fogDensity, unused
	D3D11LightBlock lights[8]     = {};
};

static_assert(sizeof(D3D11VertexUniformBlock) % 16 == 0, "D3D11VertexUniformBlock must be 16-byte aligned for cbuffer");
static_assert(sizeof(RHI::GfxCombinerUniforms) % 16 == 0, "GfxCombinerUniforms must be 16-byte aligned for cbuffer");

D3D11VertexUniformBlock packD3D11VertexUniformBlock(const RHI::GfxVertexUniforms &src, uint32_t fvfFlags);

const char *getCanonicalVertexShaderHlsl();
const char *getFfpVertexShaderHlsl();
const char *getCombinerPixelShaderHlsl();

} // namespace D3D11
} // namespace Graphics
} // namespace GeneralsX
