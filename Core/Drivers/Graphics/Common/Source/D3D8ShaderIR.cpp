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
//  D3D8ShaderIR.cpp
//  Shared Direct3D 8 vs_1_1 / ps_1_1 bytecode parser and vertex shader evaluator
//  GeneralsX @refactor Mr. Meeseeks 08/12/2026 Extract shader IR from WebGPUD3D8 into Common
//
////////////////////////////////////////////////////////////////////////////////

#include "GraphicsDriver/Common/D3D8ShaderIR.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace GeneralsX
{
namespace Graphics
{
namespace Common
{

bool parseVertexShader(const DWORD *declaration, const DWORD *function, VertexShaderProgram &outProgram)
{
	if (!declaration || !function || (function[0] != D3DVS_VERSION(1, 0) && function[0] != D3DVS_VERSION(1, 1)))
	{
		return false;
	}

	VertexShaderProgram program;
	uint32_t streamOffset = 0;
	bool hasStream = false;
	bool declarationEnded = false;

	for (uint32_t index = 0; index < 128; ++index)
	{
		const DWORD token = declaration[index];
		program.declaration.push_back(token);
		if (token == D3DVSD_END())
		{
			declarationEnded = true;
			break;
		}
		const DWORD tokenType = (token & D3DVSD_TOKENTYPEMASK) >> D3DVSD_TOKENTYPESHIFT;
		if (tokenType == D3DVSD_TOKEN_STREAM)
		{
			if ((token & D3DVSD_STREAMTESSMASK) || (token & D3DVSD_STREAMNUMBERMASK) != 0)
			{
				return false;
			}
			hasStream = true;
			streamOffset = 0;
			continue;
		}
		if (tokenType != D3DVSD_TOKEN_STREAMDATA || !hasStream)
		{
			return false;
		}
		if (token & D3DVSD_DATALOADTYPEMASK)
		{
			streamOffset += static_cast<uint32_t>(((token & D3DVSD_SKIPCOUNTMASK) >> D3DVSD_SKIPCOUNTSHIFT) * sizeof(DWORD));
			continue;
		}
		const DWORD dataType = (token & D3DVSD_DATATYPEMASK) >> D3DVSD_DATATYPESHIFT;
		uint32_t dataSize = 0;
		switch (dataType)
		{
			case D3DVSDT_FLOAT1: dataSize = sizeof(float); break;
			case D3DVSDT_FLOAT2: dataSize = 2U * sizeof(float); break;
			case D3DVSDT_FLOAT3: dataSize = 3U * sizeof(float); break;
			case D3DVSDT_FLOAT4: dataSize = 4U * sizeof(float); break;
			case D3DVSDT_D3DCOLOR:
			case D3DVSDT_UBYTE4:
			case D3DVSDT_SHORT2: dataSize = sizeof(DWORD); break;
			case D3DVSDT_SHORT4: dataSize = 2U * sizeof(DWORD); break;
			default: return false;
		}
		program.elements.push_back({ token & D3DVSD_VERTEXREGMASK, dataType, streamOffset });
		streamOffset += dataSize;
	}
	if (!declarationEnded)
	{
		return false;
	}

	program.function.push_back(function[0]);
	bool functionEnded = false;
	uint32_t offset = 1;
	for (uint32_t instructionIndex = 0; instructionIndex < 256; ++instructionIndex)
	{
		const DWORD token = function[offset++];
		program.function.push_back(token);
		const DWORD opcode = token & D3DSI_OPCODE_MASK;
		if (opcode == D3DSIO_END)
		{
			functionEnded = true;
			break;
		}
		if (opcode == D3DSIO_COMMENT)
		{
			const uint32_t commentSize = (token & D3DSI_COMMENTSIZE_MASK) >> D3DSI_COMMENTSIZE_SHIFT;
			for (uint32_t index = 0; index < commentSize; ++index)
			{
				program.function.push_back(function[offset++]);
			}
			continue;
		}
		uint32_t sourceCount = 0;
		switch (opcode)
		{
			case D3DSIO_MOV:
			case D3DSIO_RCP:
			case D3DSIO_RSQ:
			case D3DSIO_EXP:
			case D3DSIO_EXPP:
			case D3DSIO_LOG:
			case D3DSIO_LOGP:
			case D3DSIO_LIT:
			case D3DSIO_FRC: sourceCount = 1; break;
			case D3DSIO_ADD:
			case D3DSIO_SUB:
			case D3DSIO_MUL:
			case D3DSIO_DP3:
			case D3DSIO_DP4:
			case D3DSIO_MIN:
			case D3DSIO_MAX:
			case D3DSIO_SLT:
			case D3DSIO_SGE:
			case D3DSIO_DST:
			case D3DSIO_M4x4:
			case D3DSIO_M4x3:
			case D3DSIO_M3x4:
			case D3DSIO_M3x3:
			case D3DSIO_M3x2: sourceCount = 2; break;
			case D3DSIO_MAD: sourceCount = 3; break;
			case D3DSIO_NOP: continue;
			default: return false;
		}
		VertexShaderInstruction instruction = { opcode, function[offset++], {}, sourceCount };
		program.function.push_back(instruction.destination);
		for (uint32_t sourceIndex = 0; sourceIndex < sourceCount; ++sourceIndex)
		{
			instruction.sources[sourceIndex] = function[offset++];
			program.function.push_back(instruction.sources[sourceIndex]);
		}
		program.instructions.push_back(instruction);
	}
	if (!functionEnded)
	{
		return false;
	}

	outProgram = std::move(program);
	return true;
}

bool parsePixelShader(const DWORD *function, PixelShaderProgram &outProgram)
{
	if (!function || function[0] != D3DPS_VERSION(1, 1))
	{
		return false;
	}

	std::vector<DWORD> textureRegisters;
	std::vector<PixelShaderInstruction> instructions;
	uint32_t offset = 1;
	bool ended = false;
	for (uint32_t instructionIndex = 0; instructionIndex < 64; ++instructionIndex)
	{
		const DWORD token = function[offset++];
		const DWORD opcode = token & D3DSI_OPCODE_MASK;
		if (opcode == D3DSIO_END)
		{
			ended = true;
			break;
		}
		if (opcode == D3DSIO_COMMENT)
		{
			offset += (token & D3DSI_COMMENTSIZE_MASK) >> D3DSI_COMMENTSIZE_SHIFT;
			continue;
		}
		if (opcode == D3DSIO_TEX)
		{
			if (!instructions.empty())
			{
				return false;
			}
			const DWORD destination = function[offset++];
			if ((destination & D3DSP_REGTYPE_MASK) != D3DSPR_TEXTURE ||
				(destination & D3DSP_WRITEMASK_ALL) != D3DSP_WRITEMASK_ALL)
			{
				return false;
			}
			const DWORD textureRegister = destination & 0x7ffU;
			if (textureRegister > 3U)
			{
				return false;
			}
			textureRegisters.push_back(textureRegister);
			continue;
		}
		uint32_t parameterCount = 0;
		switch (opcode)
		{
			case D3DSIO_MOV: parameterCount = 2; break;
			case D3DSIO_MUL: parameterCount = 3; break;
			case D3DSIO_LRP: parameterCount = 4; break;
			default: return false;
		}
		PixelShaderInstruction instruction = { opcode, {}, parameterCount };
		for (uint32_t parameter = 0; parameter < parameterCount; ++parameter)
		{
			instruction.parameters[parameter] = function[offset++];
		}
		instructions.push_back(instruction);
	}
	if (!ended || textureRegisters.empty())
	{
		return false;
	}

	constexpr DWORD r0Destination = 0x800f0000U;
	constexpr DWORD r0 = 0x80e40000U;
	constexpr DWORD diffuse = 0x90e40000U;
	constexpr DWORD diffuseAlpha = 0x90ff0000U;
	auto texture = [](DWORD stage) { return 0xb0e40000U | stage; };
	auto matches = [](const PixelShaderInstruction &instruction, DWORD opcode,
		const std::array<DWORD, 4> &parameters, uint32_t parameterCount) {
		if (instruction.opcode != opcode || instruction.parameterCount != parameterCount)
		{
			return false;
		}
		return std::equal(parameters.begin(), parameters.begin() + parameterCount, instruction.parameters.begin());
	};
	auto hasSequentialTextures = [&]() {
		if (textureRegisters.size() < 2 || textureRegisters.size() > 4)
		{
			return false;
		}
		for (uint32_t stage = 0; stage < textureRegisters.size(); ++stage)
		{
			if (textureRegisters[stage] != stage)
			{
				return false;
			}
		}
		return true;
	};
	auto hasMultiplicationTail = [&](uint32_t firstTextureStage) {
		for (uint32_t stage = firstTextureStage; stage < textureRegisters.size(); ++stage)
		{
			if (!matches(instructions[stage], D3DSIO_MUL, { r0Destination, r0, texture(stage), 0 }, 3))
			{
				return false;
			}
		}
		return true;
	};

	PixelShaderProgram program = {};
	if (hasSequentialTextures() && instructions.size() == textureRegisters.size() &&
		matches(instructions[0], D3DSIO_LRP, { r0Destination, diffuseAlpha, texture(1), texture(0) }, 4) &&
		matches(instructions[1], D3DSIO_MUL, { r0Destination, r0, diffuse, 0 }, 3) &&
		hasMultiplicationTail(2))
	{
		program.mode = 1;
		program.textureCount = static_cast<uint32_t>(textureRegisters.size());
	}
	else if (hasSequentialTextures() && instructions.size() == textureRegisters.size() &&
		matches(instructions[0], D3DSIO_MUL, { r0Destination, texture(1), texture(0), 0 }, 3) &&
		matches(instructions[1], D3DSIO_MUL, { r0Destination, r0, diffuse, 0 }, 3) &&
		hasMultiplicationTail(2))
	{
		program.mode = 2;
		program.textureCount = static_cast<uint32_t>(textureRegisters.size());
	}
	else if (textureRegisters == std::vector<DWORD>{ 1 } && instructions.size() == 2 &&
		matches(instructions[0], D3DSIO_MOV, { r0Destination, texture(1), 0, 0 }, 2) &&
		matches(instructions[1], D3DSIO_MUL, { r0Destination, r0, diffuse, 0 }, 3))
	{
		program.mode = 3;
		program.textureCount = 2;
	}
	else if (textureRegisters == std::vector<DWORD>{ 0, 1, 2 } && instructions.size() == 3 &&
		matches(instructions[0], D3DSIO_MUL, { r0Destination, texture(0), texture(1), 0 }, 3) &&
		matches(instructions[1], D3DSIO_MUL, { r0Destination, r0, texture(2), 0 }, 3) &&
		matches(instructions[2], D3DSIO_MUL, { r0Destination, r0, diffuse, 0 }, 3))
	{
		program.mode = 4;
		program.textureCount = 3;
	}
	else
	{
		return false;
	}

	program.textureRegisters = std::move(textureRegisters);
	program.instructions = std::move(instructions);
	outProgram = std::move(program);
	return true;
}

RHI::GfxCanonicalVertex evaluateVertexShader(
	const VertexShaderProgram &program,
	const std::array<std::array<float, 4>, 96> &constants,
	uint32_t viewportWidth,
	uint32_t viewportHeight,
	const uint8_t *vertexBytes,
	uint32_t stride)
{
	using Vector = std::array<float, 4>;
	std::array<Vector, 16> inputs = {};
	std::array<Vector, 12> temporaries = {};
	std::array<Vector, 3> rasterOutputs = {};
	std::array<Vector, 2> attributeOutputs = {};
	std::array<Vector, 8> textureOutputs = {};
	Vector address = {};
	bool wroteFog = false;
	rasterOutputs[0][3] = 1.0f;
	attributeOutputs[0] = { 1.0f, 1.0f, 1.0f, 1.0f };

	if (vertexBytes)
	{
		for (const VertexDeclarationElement &element : program.elements)
		{
			if (element.vertexRegister >= inputs.size() || element.offset >= stride)
			{
				continue;
			}
			Vector value = { 0.0f, 0.0f, 0.0f, 1.0f };
			const uint8_t *data = vertexBytes + element.offset;
			switch (element.dataType)
			{
				case D3DVSDT_FLOAT1:
				case D3DVSDT_FLOAT2:
				case D3DVSDT_FLOAT3:
				case D3DVSDT_FLOAT4:
				{
					const uint32_t count = element.dataType + 1U;
					if (element.offset + count * sizeof(float) > stride)
					{
						continue;
					}
					std::copy_n(reinterpret_cast<const float *>(data), count, value.begin());
					break;
				}
				case D3DVSDT_D3DCOLOR:
				{
					if (element.offset + sizeof(DWORD) > stride)
					{
						continue;
					}
					const DWORD color = *reinterpret_cast<const DWORD *>(data);
					value = {
						static_cast<float>((color >> 16) & 0xff) / 255.0f,
						static_cast<float>((color >> 8) & 0xff) / 255.0f,
						static_cast<float>(color & 0xff) / 255.0f,
						static_cast<float>((color >> 24) & 0xff) / 255.0f
					};
					break;
				}
				case D3DVSDT_UBYTE4:
					if (element.offset + 4U > stride)
					{
						continue;
					}
					for (uint32_t component = 0; component < 4U; ++component)
					{
						value[component] = data[component];
					}
					break;
				case D3DVSDT_SHORT2:
				case D3DVSDT_SHORT4:
				{
					const uint32_t count = element.dataType == D3DVSDT_SHORT2 ? 2U : 4U;
					if (element.offset + count * sizeof(int16_t) > stride)
					{
						continue;
					}
					const auto *values = reinterpret_cast<const int16_t *>(data);
					for (uint32_t component = 0; component < count; ++component)
					{
						value[component] = values[component];
					}
					break;
				}
				default:
					continue;
			}
			inputs[element.vertexRegister] = value;
		}
	}

	auto readSource = [&](DWORD token, int constantOffset = 0) {
		Vector value = {};
		const DWORD type = token & D3DSP_REGTYPE_MASK;
		uint32_t index = token & 0x7ffU;
		if (type == D3DSPR_TEMP && index < temporaries.size())
		{
			value = temporaries[index];
		}
		else if (type == D3DSPR_INPUT && index < inputs.size())
		{
			value = inputs[index];
		}
		else if (type == D3DSPR_CONST)
		{
			if (token & D3DVS_ADDRESSMODE_MASK)
			{
				index += static_cast<uint32_t>((std::max)(0.0f, std::floor(address[0] + 0.5f)));
			}
			index += constantOffset;
			if (index < constants.size())
			{
				value = constants[index];
			}
		}
		else if (type == D3DSPR_ADDR)
		{
			value = address;
		}
		Vector swizzled = {};
		for (uint32_t component = 0; component < 4U; ++component)
		{
			swizzled[component] = value[(token >> (D3DVS_SWIZZLE_SHIFT + component * 2)) & 3];
		}
		if ((token & D3DSP_SRCMOD_MASK) == D3DSPSM_NEG)
		{
			for (float &component : swizzled)
			{
				component = -component;
			}
		}
		return swizzled;
	};

	auto writeDestination = [&](DWORD token, const Vector &value) {
		Vector *destination = nullptr;
		const DWORD type = token & D3DSP_REGTYPE_MASK;
		const uint32_t index = token & 0x7ffU;
		if (type == D3DSPR_TEMP && index < temporaries.size())
		{
			destination = &temporaries[index];
		}
		else if (type == D3DSPR_ADDR)
		{
			destination = &address;
		}
		else if (type == D3DSPR_RASTOUT && index < rasterOutputs.size())
		{
			destination = &rasterOutputs[index];
		}
		else if (type == D3DSPR_ATTROUT && index < attributeOutputs.size())
		{
			destination = &attributeOutputs[index];
		}
		else if (type == D3DSPR_TEXCRDOUT && index < textureOutputs.size())
		{
			destination = &textureOutputs[index];
		}
		if (!destination)
		{
			return;
		}
		if (type == D3DSPR_RASTOUT && index == 1U && (token & D3DSP_WRITEMASK_0) != 0)
		{
			wroteFog = true;
		}
		for (uint32_t component = 0; component < 4U; ++component)
		{
			if (token & (D3DSP_WRITEMASK_0 << component))
			{
				(*destination)[component] = value[component];
			}
		}
	};

	for (const VertexShaderInstruction &instruction : program.instructions)
	{
		Vector result = {};
		const Vector first = readSource(instruction.sources[0]);
		const Vector second = instruction.sourceCount > 1 ? readSource(instruction.sources[1]) : Vector{};
		const Vector third = instruction.sourceCount > 2 ? readSource(instruction.sources[2]) : Vector{};
		switch (instruction.opcode)
		{
			case D3DSIO_MOV:
				result = first;
				break;
			case D3DSIO_ADD:
				for (uint32_t component = 0; component < 4U; ++component)
				{
					result[component] = first[component] + second[component];
				}
				break;
			case D3DSIO_SUB:
				for (uint32_t component = 0; component < 4U; ++component)
				{
					result[component] = first[component] - second[component];
				}
				break;
			case D3DSIO_MUL:
				for (uint32_t component = 0; component < 4U; ++component)
				{
					result[component] = first[component] * second[component];
				}
				break;
			case D3DSIO_MAD:
				for (uint32_t component = 0; component < 4U; ++component)
				{
					result[component] = first[component] * second[component] + third[component];
				}
				break;
			case D3DSIO_DP3:
			{
				const float d = first[0] * second[0] + first[1] * second[1] + first[2] * second[2];
				result = { d, d, d, d };
				break;
			}
			case D3DSIO_DP4:
			{
				const float d = first[0] * second[0] + first[1] * second[1] + first[2] * second[2] + first[3] * second[3];
				result = { d, d, d, d };
				break;
			}
			case D3DSIO_RCP:
			{
				const float r = std::abs(first[3]) > 1.0e-20f ? (1.0f / first[3]) : (first[3] < 0.0f ? -1.0e20f : 1.0e20f);
				result = { r, r, r, r };
				break;
			}
			case D3DSIO_RSQ:
			{
				const float a = std::abs(first[3]);
				const float r = a > 1.0e-20f ? (1.0f / std::sqrt(a)) : 1.0e20f;
				result = { r, r, r, r };
				break;
			}
			case D3DSIO_MIN:
				for (uint32_t c = 0; c < 4U; ++c) result[c] = (std::min)(first[c], second[c]);
				break;
			case D3DSIO_MAX:
				for (uint32_t c = 0; c < 4U; ++c) result[c] = (std::max)(first[c], second[c]);
				break;
			case D3DSIO_SLT:
				for (uint32_t c = 0; c < 4U; ++c) result[c] = first[c] < second[c] ? 1.0f : 0.0f;
				break;
			case D3DSIO_SGE:
				for (uint32_t c = 0; c < 4U; ++c) result[c] = first[c] >= second[c] ? 1.0f : 0.0f;
				break;
			case D3DSIO_EXP:
			case D3DSIO_EXPP:
			{
				const float f = std::floor(first[3]);
				const float frac = first[3] - f;
				result = { std::pow(2.0f, f), frac, std::pow(2.0f, first[3]), 1.0f };
				break;
			}
			case D3DSIO_LOG:
			case D3DSIO_LOGP:
			{
				const float v = std::abs(first[3]);
				if (v > 1.0e-20f)
				{
					int e = 0;
					const float m = std::frexp(v, &e);
					result = { static_cast<float>(e - 1), m * 2.0f, std::log2(v), 1.0f };
				}
				else
				{
					result = { -1.0e20f, 1.0f, -1.0e20f, 1.0f };
				}
				break;
			}
			case D3DSIO_LIT:
			{
				const float power = std::clamp(first[3], -127.9961f, 127.9961f);
				const float diff = first[0] > 0.0f ? first[0] : 0.0f;
				const float spec = (first[0] > 0.0f && first[1] > 0.0f) ? std::pow(first[1], power) : 0.0f;
				result = { 1.0f, diff, spec, 1.0f };
				break;
			}
			case D3DSIO_DST:
				result = { 1.0f, first[1] * second[1], first[2], second[3] };
				break;
			case D3DSIO_FRC:
				for (uint32_t c = 0; c < 4U; ++c) result[c] = first[c] - std::floor(first[c]);
				break;
			case D3DSIO_M4x4:
			case D3DSIO_M4x3:
			case D3DSIO_M3x4:
			case D3DSIO_M3x3:
			case D3DSIO_M3x2:
			{
				const uint32_t rows = (instruction.opcode == D3DSIO_M4x4 || instruction.opcode == D3DSIO_M3x4) ? 4U
					: (instruction.opcode == D3DSIO_M3x2 ? 2U : 3U);
				const uint32_t cols = (instruction.opcode == D3DSIO_M4x4 || instruction.opcode == D3DSIO_M4x3) ? 4U : 3U;
				for (uint32_t row = 0; row < rows; ++row)
				{
					const Vector matrixRow = readSource(instruction.sources[1], static_cast<int>(row));
					for (uint32_t component = 0; component < cols; ++component)
					{
						result[row] += first[component] * matrixRow[component];
					}
				}
				break;
			}
			default:
				continue;
		}
		writeDestination(instruction.destination, result);
	}

	RHI::GfxCanonicalVertex output = {};
	std::copy(rasterOutputs[0].begin(), rasterOutputs[0].end(), output.position);
	if (viewportWidth > 0U && viewportHeight > 0U)
	{
		output.position[0] += output.position[3] / static_cast<float>(viewportWidth);
		output.position[1] -= output.position[3] / static_cast<float>(viewportHeight);
	}
	for (uint32_t component = 0; component < 4U; ++component)
	{
		output.color[component] = std::clamp(attributeOutputs[0][component], 0.0f, 1.0f);
	}
	for (uint32_t stage = 0; stage < 4U; ++stage)
	{
		output.uv[stage][0] = textureOutputs[stage][0];
		output.uv[stage][1] = textureOutputs[stage][1];
	}
	output.fog = wroteFog ? std::clamp(rasterOutputs[1][0], 0.0f, 1.0f) : 1.0f;
	return output;
}

} // namespace Common
} // namespace Graphics
} // namespace GeneralsX
