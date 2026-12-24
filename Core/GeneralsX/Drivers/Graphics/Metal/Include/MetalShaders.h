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
//  MetalShaders.h
//  MSL shaders and 16-byte aligned uniform packing for MetalBackend
//  GeneralsX @feature Mr. Meeseeks 09/12/2026 Phase 3B Metal backend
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
namespace Metal
{

enum MetalFvfFlagBits : uint32_t
{
	kMetalFvfFlag_PreTransformed = 1u << 0,
	kMetalFvfFlag_HasNormal      = 1u << 1,
	kMetalFvfFlag_HasDiffuse     = 1u << 2,
	kMetalFvfFlag_HasSpecular    = 1u << 3,
	kMetalFvfFlag_Tex0Is2D       = 1u << 4,
	kMetalFvfFlag_Tex1Is2D       = 1u << 5,
	kMetalFvfFlag_Tex2Is2D       = 1u << 6,
	kMetalFvfFlag_Tex3Is2D       = 1u << 7
};

struct MetalLightBlock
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

struct alignas(16) MetalVertexUniformBlock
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
	float physicalViewport[4]     = {}; // pixW, pixH, 0, 0
	float clipPlanes[6][4]        = {};
	MetalLightBlock lights[8]     = {};
};

struct alignas(16) MetalCombinerUniformBlock
{
	RHI::GfxCombinerUniforms base;
	uint32_t colorArg0[4]         = { 1u, 1u, 1u, 1u };
	uint32_t alphaArg0[4]         = { 1u, 1u, 1u, 1u };
	uint32_t texTransformFlags[4] = {};
	uint32_t gammaFlags[4]        = {}; // gammaEnable, 0, 0, 0
	float bumpEnvMat[4][4]        = {};
	float bumpEnvLum[4][4]        = {}; // lscale, loffset, 0, 0
	float mipLodBias[4]           = {};
	float borderColor[4][4]       = {};
	uint32_t borderEnableMask[4]  = {}; // (addrU==Border ? 1 : 0) | (addrV==Border ? 2 : 0)
};

struct alignas(16) MetalVsCustomConstantsBlock
{
	float constants[96][4]    = {};
	float viewport[4]         = {};
	uint32_t flags[4]         = {}; // x=fogEnable
	float physicalViewport[4] = {}; // pixW, pixH, 0, 0
};

struct alignas(16) MetalPsConstantsBlock
{
	float constants[8][4] = {};
};

struct MetalVsInputElement
{
	uint32_t semanticIndex = 0u;
	uint32_t dataType      = 0u;
	uint32_t offset        = 0u;
};

static_assert(sizeof(MetalVertexUniformBlock) % 16 == 0, "MetalVertexUniformBlock must be 16-byte aligned");
static_assert(sizeof(MetalCombinerUniformBlock) % 16 == 0, "MetalCombinerUniformBlock must be 16-byte aligned");
static_assert(sizeof(MetalVsCustomConstantsBlock) % 16 == 0, "MetalVsCustomConstantsBlock must be 16-byte aligned");
static_assert(sizeof(MetalPsConstantsBlock) % 16 == 0, "MetalPsConstantsBlock must be 16-byte aligned");

// GeneralsX @performance Mr. Meeseeks 24/12/2026 Direct-pack into mapped uniform ring buffer, skipping unused lights/matrices.
void packMetalVertexUniformBlockInto(
	MetalVertexUniformBlock &dst,
	const RHI::GfxVertexUniforms &src,
	uint32_t fvfFlags,
	float fbWidth,
	float fbHeight);

MetalVertexUniformBlock packMetalVertexUniformBlock(
	const RHI::GfxVertexUniforms &src,
	uint32_t fvfFlags,
	float fbWidth,
	float fbHeight);

MetalCombinerUniformBlock packMetalCombinerUniformBlock(const RHI::GfxDrawBindings &bindings, bool gammaEnable);

const char *getMetalShaderSource();

bool translateD3D8PixelShaderToMsl(
	const uint32_t *bytecode,
	uint32_t dwordCount,
	std::string &outMsl,
	std::string *outError = nullptr);

bool translateD3D8VertexShaderToMsl(
	const uint32_t *declaration,
	uint32_t declDwordCount,
	const uint32_t *function,
	uint32_t funcDwordCount,
	std::string &outMsl,
	std::vector<MetalVsInputElement> &outInputs,
	std::string *outError = nullptr);

} // namespace Metal
} // namespace Graphics
} // namespace GeneralsX
