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
#include <string>
#include <vector>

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
	kD3D11FvfFlag_HasSpecular    = 1u << 3,
	kD3D11FvfFlag_Tex0Is2D       = 1u << 4,
	kD3D11FvfFlag_Tex1Is2D       = 1u << 5,
	kD3D11FvfFlag_Tex2Is2D       = 1u << 6,
	kD3D11FvfFlag_Tex3Is2D       = 1u << 7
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
	float fogParams[4]            = {}; // fogStart, fogEnd, fogDensity, materialPower
	uint32_t miscFlags[4]         = {}; // localViewer, clipPlaneMask, 0, 0
	float clipPlanes[6][4]        = {};
	D3D11LightBlock lights[8]     = {};
};

struct alignas(16) D3D11CombinerUniformBlock
{
	RHI::GfxCombinerUniforms base;
	uint32_t colorArg0[4]         = { 1u, 1u, 1u, 1u };
	uint32_t alphaArg0[4]         = { 1u, 1u, 1u, 1u };
	uint32_t texTransformFlags[4] = {};
	uint32_t gammaFlags[4]        = {}; // gammaEnable, 0, 0, 0
	float bumpEnvMat[4][4]        = {};
	float bumpEnvLum[4][4]        = {}; // lscale, loffset, 0, 0
};

struct alignas(16) D3D11VsCustomConstantsBlock
{
	float constants[96][4] = {};
	float viewport[4]      = {};
	uint32_t flags[4]      = {}; // x=fogEnable
};

struct alignas(16) D3D11PsConstantsBlock
{
	float constants[8][4] = {};
};

struct D3D11VsInputElement
{
	uint32_t semanticIndex = 0u;
	uint32_t dataType      = 0u;
	uint32_t offset        = 0u;
};

static_assert(sizeof(D3D11VertexUniformBlock) % 16 == 0, "D3D11VertexUniformBlock must be 16-byte aligned for cbuffer");
static_assert(sizeof(D3D11CombinerUniformBlock) % 16 == 0, "D3D11CombinerUniformBlock must be 16-byte aligned for cbuffer");
static_assert(sizeof(D3D11VsCustomConstantsBlock) % 16 == 0, "D3D11VsCustomConstantsBlock must be 16-byte aligned for cbuffer");
static_assert(sizeof(D3D11PsConstantsBlock) % 16 == 0, "D3D11PsConstantsBlock must be 16-byte aligned for cbuffer");

// GeneralsX @performance Antigravity 25/12/2026 Direct-in-place vertex uniform packing into mapped cbuffer memory
void packD3D11VertexUniformBlockInto(D3D11VertexUniformBlock &dst, const RHI::GfxVertexUniforms &src, uint32_t fvfFlags);
D3D11VertexUniformBlock packD3D11VertexUniformBlock(const RHI::GfxVertexUniforms &src, uint32_t fvfFlags);
D3D11CombinerUniformBlock packD3D11CombinerUniformBlock(const RHI::GfxDrawBindings &bindings, bool gammaEnable);

const char *getCanonicalVertexShaderHlsl();
const char *getFfpVertexShaderHlsl();
const char *getFfpInstancedVertexShaderHlsl();
const char *getFfpBillboardVertexShaderHlsl();
const char *getCombinerPixelShaderHlsl();
// GeneralsX @performance Mr. Meeseeks 27/12/2026 Specialized HLSL pixel shaders without discard.
const char *getCombinerNoDiscardPixelShaderHlsl();
const char *getCombinerFastTex0ModPixelShaderHlsl();
const char *getCombinerFastDiffusePixelShaderHlsl();
bool translateD3D8PixelShaderToHlsl(const uint32_t *bytecode, uint32_t dwordCount, std::string &outHlsl, std::string *outError = nullptr);
bool translateD3D8VertexShaderToHlsl(
	const uint32_t *declaration,
	uint32_t declDwordCount,
	const uint32_t *function,
	uint32_t funcDwordCount,
	std::string &outHlsl,
	std::vector<D3D11VsInputElement> &outInputs,
	std::string *outError = nullptr);

} // namespace D3D11
} // namespace Graphics
} // namespace GeneralsX
