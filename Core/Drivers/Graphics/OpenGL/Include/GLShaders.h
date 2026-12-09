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
	kGLFvfFlag_HasSpecular    = 1u << 3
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
	float world[16]              = {};
	float view[16]               = {};
	float projection[16]         = {};
	float worldView[16]          = {};
	float worldViewProj[16]      = {};
	float normalMatrix[16]       = {};
	float textureMatrices[4][16] = {};
	uint32_t texCoordIndex[4]    = {};
	uint32_t texTransformFlags[4] = {};
	float viewport[4]            = {};
	float materialDiffuse[4]     = { 1.0f, 1.0f, 1.0f, 1.0f };
	float materialAmbient[4]     = { 1.0f, 1.0f, 1.0f, 1.0f };
	float materialSpecular[4]    = {};
	float materialEmissive[4]    = {};
	float globalAmbient[4]       = {};
	uint32_t lightFlags[4]       = {}; // lightingEnable, colorVertex, normalizeNormals, specularEnable
	uint32_t materialSources[4]  = {}; // diffuseSource, ambientSource, emissiveSource, specularSource
	uint32_t fogFlags[4]         = {}; // fogEnable, fogVertexMode, rangeFogEnable, fvfFlags
	float fogParams[4]           = {}; // fogStart, fogEnd, fogDensity, flipY
	GLLightBlock lights[8]       = {};
};

static_assert(sizeof(GLVertexUniformBlock) % 16 == 0, "GLVertexUniformBlock must be 16-byte aligned for std140");

struct GLShaderPrograms
{
	GLuint canonicalProgram = 0;
	GLint canonicalFlipYLoc = -1;
	GLuint ffpProgram       = 0;
};

/**
 * Pack RHI::GfxVertexUniforms into std140 layout matching the FFP GLSL vertex shader UBO.
 */
GLVertexUniformBlock packVertexUniformBlock(const RHI::GfxVertexUniforms &src, uint32_t fvfFlags, bool flipY);

/**
 * Compile and link the canonical and fixed-function GLSL 330 Core programs.
 */
bool createGLShaderPrograms(const GLFunctionTable &gl, GLShaderPrograms &outPrograms, std::string &outError);

/**
 * Delete shader programs created by createGLShaderPrograms().
 */
void destroyGLShaderPrograms(const GLFunctionTable &gl, GLShaderPrograms &programs);

} // namespace OpenGL
} // namespace Graphics
} // namespace GeneralsX
