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
//  GLShaders.h
//  GLSL 330 Core programs and std140 uniform packing for OpenGLBackend
//  GeneralsX @feature Mr. Meeseeks 09/12/2026 Phase 3A OpenGL 3.3 Core backend
//
////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "GLFunctions.h"
#include "GraphicsDriver/IGfxBackend.h"

#include <cstdint>
#include <string>
#include <vector>

namespace GeneralsX
{
namespace Graphics
{
namespace OpenGL
{

enum GLFvfFlagBits : uint32_t
{
	kGLFvfFlag_PreTransformed = 1u << 0,
	kGLFvfFlag_HasNormal      = 1u << 1,
	kGLFvfFlag_HasDiffuse     = 1u << 2,
	kGLFvfFlag_HasSpecular    = 1u << 3,
	kGLFvfFlag_Tex0Is2D       = 1u << 4,
	kGLFvfFlag_Tex1Is2D       = 1u << 5,
	kGLFvfFlag_Tex2Is2D       = 1u << 6,
	kGLFvfFlag_Tex3Is2D       = 1u << 7
};

struct GLLightBlock
{
	uint32_t meta[4]        = {}; // type, enabled, 0, 0
	float position[4]       = {};
	float direction[4]      = {};
	float diffuse[4]        = {};
	float ambient[4]        = {};
	float specular[4]       = {};
	float attenuation[4]    = { 1.0f, 0.0f, 0.0f, 0.0f }; // att0, att1, att2, range
	float spotAngles[4]     = {}; // cosHalfTheta, cosHalfPhi, falloff, 0
};

struct alignas(16) GLVertexUniformBlock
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
	GLLightBlock lights[8]        = {};
};

struct alignas(16) GLCombinerUniformBlock
{
	RHI::GfxCombinerUniforms base;
	uint32_t colorArg0[4]         = { 1u, 1u, 1u, 1u };
	uint32_t alphaArg0[4]         = { 1u, 1u, 1u, 1u };
	uint32_t texTransformFlags[4] = {};
	uint32_t gammaFlags[4]        = {}; // gammaEnable, 0, 0, 0
	float bumpEnvMat[4][4]        = {};
	float bumpEnvLum[4][4]        = {}; // lscale, loffset, 0, 0
};

struct alignas(16) GLVsCustomConstantsBlock
{
	float constants[96][4] = {};
	float viewport[4]      = {};
	uint32_t flags[4]      = {}; // x=fogEnable, 0, 0, 0
	float extraParams[4]   = { 1.0f, 0.0f, 0.0f, 0.0f }; // flipY, fbWidth, fbHeight, 0
};

struct alignas(16) GLPsConstantsBlock
{
	float constants[8][4] = {};
};

struct GLVsInputElement
{
	uint32_t semanticIndex = 0u;
	uint32_t dataType      = 0u;
	uint32_t offset        = 0u;
};

static_assert(sizeof(GLVertexUniformBlock) % 16 == 0, "GLVertexUniformBlock must be 16-byte aligned for std140");
static_assert(sizeof(GLCombinerUniformBlock) % 16 == 0, "GLCombinerUniformBlock must be 16-byte aligned for std140");
static_assert(sizeof(GLVsCustomConstantsBlock) % 16 == 0, "GLVsCustomConstantsBlock must be 16-byte aligned for std140");
static_assert(sizeof(GLPsConstantsBlock) % 16 == 0, "GLPsConstantsBlock must be 16-byte aligned for std140");

struct GLShaderPrograms
{
	GLuint canonicalProgram     = 0;
	GLint canonicalFlipYLoc     = -1;
	GLuint ffpProgram           = 0;
	GLuint ffpInstancedProgram  = 0;
	GLuint ffpBillboardProgram  = 0;
	GLuint canonicalVert        = 0;
	GLuint ffpVert              = 0;
	GLuint ffpInstancedVert     = 0;
	GLuint ffpBillboardVert     = 0;
	GLuint combinerFrag         = 0;
	// GeneralsX @performance Mr. Meeseeks 27/12/2026 Specialized fragment stages and lazy-linked variant caches.
	GLuint combinerNoDiscardFrag   = 0;
	GLuint combinerFastTex0ModFrag = 0;
	GLuint combinerFastDiffuseFrag = 0;
	GLuint canonicalVariantPrograms[4] = {};
	GLint  canonicalVariantFlipYLoc[4] = { -1, -1, -1, -1 };
	bool   canonicalVariantAttempted[4] = {};
	GLuint ffpVariantPrograms[3][4] = {};
	bool   ffpVariantAttempted[3][4] = {};
};

/**
 * Pack RHI::GfxVertexUniforms into std140 layout matching the FFP GLSL vertex shader UBO.
 */
GLVertexUniformBlock packVertexUniformBlock(
	const RHI::GfxVertexUniforms &src,
	uint32_t fvfFlags,
	bool flipY,
	float fbWidth,
	float fbHeight);

/**
 * Pack RHI::GfxDrawBindings into std140 layout matching GLSL CombinerUniforms UBO.
 */
GLCombinerUniformBlock packGLCombinerUniformBlock(const RHI::GfxDrawBindings &bindings, bool gammaEnable);

/**
 * Return the GLSL 330 Core instanced FFP vertex shader source (for unit tests).
 */
const char *getFixedFunctionInstancedVertexShaderGlsl();
/**
 * Return the GLSL 330 Core GPU billboard FFP vertex shader source (for unit tests).
 */
const char *getFixedFunctionBillboardVertexShaderGlsl();
/**
 * Return specialized GLSL 330 Core combiner fragment shader sources (for unit tests).
 */
const char *getCombinerNoDiscardFragGlsl();
const char *getCombinerFastTex0ModFragGlsl();
const char *getCombinerFastDiffuseFragGlsl();

/**
 * Compile and link the canonical and fixed-function GLSL 330 Core programs.
 */
bool createGLShaderPrograms(const GLFunctionTable &gl, GLShaderPrograms &outPrograms, std::string &outError);

/**
 * Compile a standalone GLSL 330 Core shader stage.
 */
GLuint compileGLShaderStage(const GLFunctionTable &gl, GLenum type, const char *source, const char *label, std::string &outError);

/**
 * Link any GLSL vertex + fragment shader stage pair and bind standard texture units & UBO blocks.
 */
GLuint linkGLProgramPair(const GLFunctionTable &gl, GLuint vertShader, GLuint fragShader, const char *label, std::string &outError);

/**
 * Translate D3D8 ps_1_0..ps_1_4 bytecode into GLSL 330 Core fragment shader source.
 */
bool translateD3D8PixelShaderToGlsl(const uint32_t *bytecode, uint32_t dwordCount, std::string &outGlsl, std::string *outError = nullptr);

/**
 * Translate D3D8 vs_1_0..vs_1_1 bytecode + declaration into GLSL 330 Core vertex shader source.
 */
bool translateD3D8VertexShaderToGlsl(
	const uint32_t *declaration,
	uint32_t declDwordCount,
	const uint32_t *function,
	uint32_t funcDwordCount,
	std::string &outGlsl,
	std::vector<GLVsInputElement> &outInputs,
	std::string *outError = nullptr);

/**
 * Delete shader programs and retained stage objects created by createGLShaderPrograms().
 */
void destroyGLShaderPrograms(const GLFunctionTable &gl, GLShaderPrograms &programs);

} // namespace OpenGL
} // namespace Graphics
} // namespace GeneralsX
