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
//  VulkanShaders.h
//  Embedded SPIR-V modules and std140 uniform packing for VulkanBackend
//  GeneralsX @feature Mr. Meeseeks 09/12/2026 Phase 3C Vulkan backend
//
////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "GraphicsDriver/IGfxBackend.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace GeneralsX
{
namespace Graphics
{
namespace Vulkan
{

enum VulkanFvfFlagBits : uint32_t
{
	kVulkanFvfFlag_PreTransformed = 1u << 0,
	kVulkanFvfFlag_HasNormal      = 1u << 1,
	kVulkanFvfFlag_HasDiffuse     = 1u << 2,
	kVulkanFvfFlag_HasSpecular    = 1u << 3
};

struct VulkanLightBlock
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

struct alignas(16) VulkanVertexUniformBlock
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
	VulkanLightBlock lights[8]    = {};
};

static_assert(sizeof(VulkanVertexUniformBlock) % 16 == 0, "VulkanVertexUniformBlock must be 16-byte aligned for std140");

struct SpirvBytecodeView
{
	const uint32_t *words = nullptr;
	size_t wordCount = 0u;
};

// GeneralsX @performance Mr. Meeseeks 25/12/2026 Direct-in-place vertex uniform packing skipping unused XYZRHW/unlit fields
void packVulkanVertexUniformBlockInto(VulkanVertexUniformBlock &dst, const RHI::GfxVertexUniforms &src, uint32_t fvfFlags);
VulkanVertexUniformBlock packVulkanVertexUniformBlock(const RHI::GfxVertexUniforms &src, uint32_t fvfFlags);

SpirvBytecodeView getCanonicalVertSpirv();
SpirvBytecodeView getFfpVertSpirv();
SpirvBytecodeView getFfpInstancedVertSpirv();
SpirvBytecodeView getFfpBillboardVertSpirv();
SpirvBytecodeView getCombinerFragSpirv();
// GeneralsX @performance Mr. Meeseeks 27/12/2026 Specialized fragment SPIR-V modules without discard.
SpirvBytecodeView getCombinerNoDiscardFragSpirv();
SpirvBytecodeView getCombinerFastTex0ModFragSpirv();
SpirvBytecodeView getCombinerFastDiffuseFragSpirv();

struct alignas(16) VulkanCustomVsUniformBlock
{
	float vsConst[96][4] = {};
	float viewport[4]    = {};
	uint32_t flags[4]    = {}; // x = fogEnable
};

static_assert(sizeof(VulkanCustomVsUniformBlock) % 16 == 0, "VulkanCustomVsUniformBlock must be 16-byte aligned for std140");
static_assert(sizeof(VulkanCustomVsUniformBlock) <= sizeof(VulkanVertexUniformBlock), "VulkanCustomVsUniformBlock fits inside VS UBO slice");

struct alignas(16) VulkanCustomPsUniformBlock
{
	float psConst[8][4]       = {};
	float fogColor[4]         = {};
	uint32_t alphaParams[4]   = {}; // x=floatBits(alphaRef), y=alphaFunc, z=alphaTestEnable, w=texTransformFlags
	float bumpEnvMat[4][4]    = {};
	float bumpEnvLum[4][4]    = {}; // x=lumScale, y=lumOffset, z,w=0
	uint32_t texTransformFlags[4] = {};
};

static_assert(sizeof(VulkanCustomPsUniformBlock) % 16 == 0, "VulkanCustomPsUniformBlock must be 16-byte aligned for std140");

struct alignas(16) VulkanCombinerUniformBlock
{
	RHI::GfxCombinerUniforms base = {};
	uint32_t colorArg0[4]         = { 1u, 1u, 1u, 1u };
	uint32_t alphaArg0[4]         = { 1u, 1u, 1u, 1u };
};

static_assert(sizeof(VulkanCombinerUniformBlock) == 192u, "VulkanCombinerUniformBlock must be 192 bytes for std140");

struct VulkanVsInputElement
{
	uint32_t regIndex = 0u;
	uint32_t dataType = 0u; // D3DVSDT_*
	uint32_t offset   = 0u;
};

struct VulkanTranslatedVertexShader
{
	std::string glsl450;
	std::vector<VulkanVsInputElement> inputs;
};

bool translateD3D8PixelShaderToGLSL450(
	const uint32_t *bytecode,
	uint32_t dwordCount,
	std::string &outGlsl,
	std::string &outError);

bool translateD3D8VertexShaderToGLSL450(
	const uint32_t *declaration,
	uint32_t declDwords,
	const uint32_t *function,
	uint32_t funcDwords,
	VulkanTranslatedVertexShader &outShader,
	std::string &outError);

} // namespace Vulkan
} // namespace Graphics
} // namespace GeneralsX
