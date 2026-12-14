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
//  WebGLShaders.h
//  GLSL ES 3.00 (#version 300 es) shaders and std140 UBOs for WebGLBackend
//  GeneralsX @feature Mr. Meeseeks 12/12/2026 WebGL2 browser backend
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
namespace WebGL
{

enum WebGLFvfFlagBits : uint32_t
{
	kWebGLFvfFlag_PreTransformed = 1u << 0,
	kWebGLFvfFlag_HasNormal      = 1u << 1,
	kWebGLFvfFlag_HasDiffuse     = 1u << 2,
	kWebGLFvfFlag_HasSpecular    = 1u << 3,
	kWebGLFvfFlag_Tex0Is2D       = 1u << 4,
	kWebGLFvfFlag_Tex1Is2D       = 1u << 5,
	kWebGLFvfFlag_Tex2Is2D       = 1u << 6,
	kWebGLFvfFlag_Tex3Is2D       = 1u << 7
};

struct WebGLLightBlock
{
	uint32_t meta[4]     = {}; // type (1=point, 2=spot, 3=directional), enabled, 0, 0
	float position[4]    = {};
	float direction[4]   = {};
	float diffuse[4]     = {};
	float ambient[4]     = {};
	float specular[4]    = {};
	float attenuation[4] = { 1.0f, 0.0f, 0.0f, 0.0f }; // att0, att1, att2, range
	float spotAngles[4]  = {}; // cosHalfTheta, cosHalfPhi, falloff, 0
};

struct alignas(16) WebGLVertexUniformBlock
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
	float extraParams[4]          = { 1.0f, 0.0f, 0.0f, 0.0f }; // flipY, fbWidth, fbHeight, 0
	float clipPlanes[6][4]        = {};
	WebGLLightBlock lights[8]     = {};
};

struct alignas(16) WebGLCombinerUniformBlock
{
	RHI::GfxCombinerUniforms base;
	uint32_t colorArg0[4]         = { 1u, 1u, 1u, 1u };
	uint32_t alphaArg0[4]         = { 1u, 1u, 1u, 1u };
	uint32_t texTransformFlags[4] = {};
	uint32_t gammaFlags[4]        = {}; // gammaEnable, 0, 0, 0
	float bumpEnvMat[4][4]        = {};
	float bumpEnvLum[4][4]        = {}; // lscale, loffset, 0, 0
};

struct alignas(16) WebGLVsCustomConstantsBlock
{
	float constants[96][4] = {};
	float viewport[4]      = {};
	uint32_t flags[4]      = {}; // x=fogEnable, y=clipPlaneMask, 0, 0
	float extraParams[4]   = { 1.0f, 0.0f, 0.0f, 0.0f }; // flipY, fbWidth, fbHeight, 0
};

struct alignas(16) WebGLPsConstantsBlock
{
	float constants[8][4] = {};
};

struct WebGLVsInputElement
{
	uint32_t semanticIndex = 0u;
	uint32_t dataType      = 0u;
	uint32_t offset        = 0u;
};

static_assert(sizeof(WebGLVertexUniformBlock) % 16 == 0, "WebGLVertexUniformBlock must be 16-byte aligned for std140");
static_assert(sizeof(WebGLCombinerUniformBlock) % 16 == 0, "WebGLCombinerUniformBlock must be 16-byte aligned for std140");
static_assert(sizeof(WebGLVsCustomConstantsBlock) % 16 == 0, "WebGLVsCustomConstantsBlock must be 16-byte aligned for std140");
static_assert(sizeof(WebGLPsConstantsBlock) % 16 == 0, "WebGLPsConstantsBlock must be 16-byte aligned for std140");

struct WebGLShaderPrograms
{
	uint32_t canonicalProgram = 0u;
	int32_t canonicalFlipYLoc = -1;
	uint32_t ffpProgram       = 0u;
	uint32_t canonicalVert    = 0u;
	uint32_t ffpVert          = 0u;
	uint32_t combinerFrag     = 0u;
};

WebGLVertexUniformBlock packWebGLVertexUniformBlock(
	const RHI::GfxVertexUniforms &src,
	uint32_t fvfFlags,
	bool flipY,
	float fbWidth,
	float fbHeight);

WebGLCombinerUniformBlock packWebGLCombinerUniformBlock(
	const RHI::GfxDrawBindings &bindings,
	bool gammaEnable);

const char *getCanonicalVertexShaderSource();
const char *getFixedFunctionVertexShaderSource();
const char *getCombinerFragmentShaderSource();

bool translateD3D8PixelShaderToGles3(
	const uint32_t *bytecode,
	uint32_t dwordCount,
	std::string &outGlsl,
	std::string *outError = nullptr);

bool translateD3D8VertexShaderToGles3(
	const uint32_t *declaration,
	uint32_t declDwordCount,
	const uint32_t *function,
	uint32_t funcDwordCount,
	std::string &outGlsl,
	std::vector<WebGLVsInputElement> &outInputs,
	std::string *outError = nullptr);

bool createWebGLShaderPrograms(WebGLShaderPrograms &outPrograms, std::string &outError);
void destroyWebGLShaderPrograms(WebGLShaderPrograms &programs);
bool linkWebGLProgram(uint32_t vertShader, uint32_t fragShader, uint32_t &outProgram, std::string &outError);
uint32_t compileWebGLShader(uint32_t shaderType, const char *source, std::string &outError);

} // namespace WebGL
} // namespace Graphics
} // namespace GeneralsX
