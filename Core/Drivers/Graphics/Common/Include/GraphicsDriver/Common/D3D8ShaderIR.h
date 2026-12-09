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
//  D3D8ShaderIR.h
//  Shared Direct3D 8 vs_1_1 / ps_1_1 bytecode parser and vertex shader evaluator
//  GeneralsX @refactor Mr. Meeseeks 08/12/2026 Extract shader IR from WebGPUD3D8 into Common
//
////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "GraphicsDriver/IGfxBackend.h"

#include <d3d8.h>

#include <array>
#include <cstdint>
#include <vector>

namespace GeneralsX
{
namespace Graphics
{
namespace Common
{

struct PixelShaderInstruction
{
	DWORD opcode = 0;
	std::array<DWORD, 4> parameters = {};
	uint32_t parameterCount = 0;
};

struct PixelShaderProgram
{
	uint32_t mode = 0;
	uint32_t textureCount = 0;
	std::vector<DWORD> textureRegisters;
	std::vector<PixelShaderInstruction> instructions;
};

struct VertexDeclarationElement
{
	DWORD vertexRegister = 0;
	DWORD dataType = 0;
	uint32_t offset = 0;
};

struct VertexShaderInstruction
{
	DWORD opcode = 0;
	DWORD destination = 0;
	std::array<DWORD, 3> sources = {};
	uint32_t sourceCount = 0;
};

struct VertexShaderProgram
{
	std::vector<DWORD> declaration;
	std::vector<DWORD> function;
	std::vector<VertexDeclarationElement> elements;
	std::vector<VertexShaderInstruction> instructions;
};

bool parseVertexShader(const DWORD *declaration, const DWORD *function, VertexShaderProgram &outProgram);
bool parsePixelShader(const DWORD *function, PixelShaderProgram &outProgram);

RHI::GfxCanonicalVertex evaluateVertexShader(
	const VertexShaderProgram &program,
	const std::array<std::array<float, 4>, 96> &constants,
	uint32_t viewportWidth,
	uint32_t viewportHeight,
	const uint8_t *vertexBytes,
	uint32_t stride);

} // namespace Common
} // namespace Graphics
} // namespace GeneralsX
