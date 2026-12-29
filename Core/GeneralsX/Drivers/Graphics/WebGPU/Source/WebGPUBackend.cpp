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
//  WebGPUBackend.cpp
//  IGfxBackend implementation backed by Chrome WebGPU (emdawnwebgpu)
//  GeneralsX @refactor Mr. Meeseeks 08/12/2026 Separate WebGPU GPU execution from D3D8 COM frontend
//
////////////////////////////////////////////////////////////////////////////////

#include "WebGPUBackend.h"

#include <emscripten.h>

#include <algorithm>
#include <cstddef>
#include <cstring>

namespace GeneralsX
{
namespace Graphics
{
namespace WebGPU
{
namespace
{

constexpr uint32_t kDefaultWidth = 1024;
constexpr uint32_t kDefaultHeight = 768;
constexpr size_t kVertexUploadCapacity = 32 * 1024 * 1024;
constexpr size_t kIndexUploadCapacity = 4 * 1024 * 1024;
constexpr size_t kUniformUploadCapacity = 2 * 1024 * 1024;
constexpr size_t kVertexUniformUploadCapacity = 4 * 1024 * 1024;
constexpr size_t kUniformOffsetAlignment = 256;

struct WebGPULightBlock
{
	uint32_t lightInfo[4] = {};
	float position[4]     = {};
	float direction[4]    = {};
	float diffuse[4]      = {};
	float ambient[4]      = {};
	float specular[4]     = {};
	float attenuation[4]  = { 1.0f, 0.0f, 0.0f, 0.0f };
	float spotAngles[4]   = {};
};

struct alignas(16) WebGPUVertexUniformBlock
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
	float fogParams[4]           = {}; // fogStart, fogEnd, fogDensity, materialPower
	WebGPULightBlock lights[8]   = {};
};

static_assert(sizeof(WebGPUVertexUniformBlock) == 1856u, "WebGPUVertexUniformBlock must match WGSL std140 layout");

struct alignas(16) WebGPUCombinerUniformBlock
{
	RHI::GfxCombinerUniforms base = {};
	uint32_t colorArg0[4]         = { 1u, 1u, 1u, 1u };
	uint32_t alphaArg0[4]         = { 1u, 1u, 1u, 1u };
};

static_assert(sizeof(WebGPUCombinerUniformBlock) == 192u, "WebGPUCombinerUniformBlock must match WGSL std140 layout");

void packWebGPUVertexUniformBlockInto(WebGPUVertexUniformBlock &dst, const RHI::GfxVertexUniforms &src, uint32_t fvfFlags)
{
	const bool preTransformed = (fvfFlags & 1u) != 0u;
	std::memcpy(dst.texCoordIndex, src.texCoordIndex, sizeof(dst.texCoordIndex));
	std::memcpy(dst.texTransformFlags, src.texTransformFlags, sizeof(dst.texTransformFlags));
	std::memcpy(dst.viewport, src.viewport, sizeof(dst.viewport));

	dst.fogFlags[0] = src.fogEnable;
	dst.fogFlags[1] = src.fogVertexMode;
	dst.fogFlags[2] = src.rangeFogEnable;
	dst.fogFlags[3] = fvfFlags | (src.localViewer ? (1u << 8) : 0u);

	dst.fogParams[0] = src.fogStart;
	dst.fogParams[1] = src.fogEnd;
	dst.fogParams[2] = src.fogDensity;
	dst.fogParams[3] = src.materialPower;

	if (preTransformed)
	{
		dst.lightFlags[0] = 0u;
		dst.lightFlags[1] = 0u;
		dst.lightFlags[2] = 0u;
		dst.lightFlags[3] = 0u;
		return;
	}

	std::memcpy(dst.world, src.world, sizeof(dst.world));
	std::memcpy(dst.view, src.view, sizeof(dst.view));
	std::memcpy(dst.projection, src.projection, sizeof(dst.projection));
	std::memcpy(dst.worldView, src.worldView, sizeof(dst.worldView));
	std::memcpy(dst.worldViewProj, src.worldViewProj, sizeof(dst.worldViewProj));
	std::memcpy(dst.normalMatrix, src.normalMatrix, sizeof(dst.normalMatrix));
	std::memcpy(dst.textureMatrices, src.textureMatrices, sizeof(dst.textureMatrices));

	dst.lightFlags[0] = src.lightingEnable;
	dst.lightFlags[1] = src.colorVertex;
	dst.lightFlags[2] = src.normalizeNormals;
	dst.lightFlags[3] = src.specularEnable;

	if (src.lightingEnable == 0u)
	{
		return;
	}

	std::memcpy(dst.materialDiffuse, src.materialDiffuse, sizeof(dst.materialDiffuse));
	std::memcpy(dst.materialAmbient, src.materialAmbient, sizeof(dst.materialAmbient));
	std::memcpy(dst.materialSpecular, src.materialSpecular, sizeof(dst.materialSpecular));
	std::memcpy(dst.materialEmissive, src.materialEmissive, sizeof(dst.materialEmissive));
	std::memcpy(dst.globalAmbient, src.globalAmbient, sizeof(dst.globalAmbient));

	dst.materialSources[0] = src.diffuseSource;
	dst.materialSources[1] = src.ambientSource;
	dst.materialSources[2] = src.emissiveSource;
	dst.materialSources[3] = src.specularSource;

	for (size_t i = 0; i < 8; ++i)
	{
		const RHI::GfxLightData &lightSrc = src.lights[i];
		WebGPULightBlock &lightDst = dst.lights[i];
		lightDst.lightInfo[0] = lightSrc.type;
		lightDst.lightInfo[1] = lightSrc.enabled;
		if (!lightSrc.enabled)
		{
			continue;
		}
		std::memcpy(lightDst.position, lightSrc.position, sizeof(lightDst.position));
		std::memcpy(lightDst.direction, lightSrc.direction, sizeof(lightDst.direction));
		std::memcpy(lightDst.diffuse, lightSrc.diffuse, sizeof(lightDst.diffuse));
		std::memcpy(lightDst.ambient, lightSrc.ambient, sizeof(lightDst.ambient));
		std::memcpy(lightDst.specular, lightSrc.specular, sizeof(lightDst.specular));
		lightDst.attenuation[0] = lightSrc.attenuation[0];
		lightDst.attenuation[1] = lightSrc.attenuation[1];
		lightDst.attenuation[2] = lightSrc.attenuation[2];
		lightDst.attenuation[3] = lightSrc.range;
		lightDst.spotAngles[0] = lightSrc.spotAngles[0];
		lightDst.spotAngles[1] = lightSrc.spotAngles[1];
		lightDst.spotAngles[2] = lightSrc.falloff;
		lightDst.spotAngles[3] = 0.0f;
	}
}

uint32_t buildFvfFlagsForLayout(const RHI::GfxVertexLayout &layout)
{
	uint32_t flags = layout.preTransformed ? (1u << 0) : 0u;
	for (uint32_t i = 0; i < layout.attributeCount; ++i)
	{
		const RHI::GfxVertexAttribute &attr = layout.attributes[i];
		switch (attr.semantic)
		{
			case RHI::GfxVertexAttrSemantic::Normal:
				flags |= (1u << 1);
				break;
			case RHI::GfxVertexAttrSemantic::Diffuse:
				flags |= (1u << 2);
				break;
			case RHI::GfxVertexAttrSemantic::Specular:
				flags |= (1u << 3);
				break;
			case RHI::GfxVertexAttrSemantic::TexCoord0:
			case RHI::GfxVertexAttrSemantic::TexCoord1:
			case RHI::GfxVertexAttrSemantic::TexCoord2:
			case RHI::GfxVertexAttrSemantic::TexCoord3:
			{
				if (attr.format == RHI::GfxVertexAttrFormat::Float1 || attr.format == RHI::GfxVertexAttrFormat::Float2)
				{
					const uint32_t stage = static_cast<uint32_t>(attr.semantic) - static_cast<uint32_t>(RHI::GfxVertexAttrSemantic::TexCoord0);
					flags |= (1u << (4u + stage));
				}
				break;
			}
			default:
				break;
		}
	}
	return flags;
}

uint64_t hashFnv1a64(const void *data, size_t bytes, uint64_t seed = 14695981039346656037ULL)
{
	uint64_t h = seed;
	const uint8_t *ptr = static_cast<const uint8_t *>(data);
	for (size_t i = 0; i < bytes; ++i)
	{
		h ^= ptr[i];
		h *= 1099511628211ULL;
	}
	return h;
}

// GeneralsX @bugfix Mr. Meeseeks 27/12/2026 Hash only descriptor-relevant pipeline fields (no struct padding, excludes dynamic stencilRef).
uint64_t hashWebGpuPipelineState(const RHI::GfxPipelineState &state)
{
	uint64_t h = 14695981039346656037ULL;
	auto mixByte = [&h](uint8_t v) {
		h ^= v;
		h *= 1099511628211ULL;
	};
	mixByte(static_cast<uint8_t>(state.topology));
	mixByte(state.alphaBlendEnable ? 1u : 0u);
	if (state.alphaBlendEnable)
	{
		mixByte(static_cast<uint8_t>(state.srcBlend));
		mixByte(static_cast<uint8_t>(state.dstBlend));
		mixByte(static_cast<uint8_t>(state.blendOp));
	}
	mixByte(static_cast<uint8_t>(state.colorWriteMask & 0x0fu));
	mixByte(state.depthTestEnable ? 1u : 0u);
	mixByte((state.depthTestEnable && state.depthWriteEnable) ? 1u : 0u);
	if (state.depthTestEnable)
	{
		mixByte(static_cast<uint8_t>(state.depthFunc));
	}
	mixByte(static_cast<uint8_t>(state.cullMode));
	mixByte(state.stencilEnable ? 1u : 0u);
	if (state.stencilEnable)
	{
		mixByte(static_cast<uint8_t>(state.stencilFunc));
		mixByte(static_cast<uint8_t>(state.stencilFail));
		mixByte(static_cast<uint8_t>(state.stencilDepthFail));
		mixByte(static_cast<uint8_t>(state.stencilPass));
		mixByte(static_cast<uint8_t>(state.stencilReadMask & 0xffu));
		mixByte(static_cast<uint8_t>(state.stencilWriteMask & 0xffu));
	}
	return h;
}

WGPUBlendOperation toWGPUBlendOp(RHI::GfxBlendOp op)
{
	switch (op)
	{
		case RHI::GfxBlendOp::Subtract:    return WGPUBlendOperation_Subtract;
		case RHI::GfxBlendOp::RevSubtract: return WGPUBlendOperation_ReverseSubtract;
		case RHI::GfxBlendOp::Min:         return WGPUBlendOperation_Min;
		case RHI::GfxBlendOp::Max:         return WGPUBlendOperation_Max;
		default:                           return WGPUBlendOperation_Add;
	}
}

void writeBufferAligned4(WGPUQueue queue, WGPUBuffer dst, uint32_t offsetBytes, const void *data, uint32_t sizeBytes)
{
	if (!sizeBytes)
	{
		return;
	}
	if ((sizeBytes & 3u) == 0u)
	{
		wgpuQueueWriteBuffer(queue, dst, offsetBytes, data, sizeBytes);
		return;
	}
	const size_t paddedSize = (static_cast<size_t>(sizeBytes) + 3u) & ~size_t(3u);
	std::vector<uint8_t> padded(paddedSize, 0u);
	std::memcpy(padded.data(), data, sizeBytes);
	wgpuQueueWriteBuffer(queue, dst, offsetBytes, padded.data(), paddedSize);
}

WebGPUBackend *g_activeWebGPUBackend = nullptr;

WGPUStringView makeStringView(const char *value)
{
	return { value, WGPU_STRLEN };
}

WGPUTextureFormat toWGPUTextureFormat(RHI::GfxPixelFormat format)
{
	switch (format)
	{
		case RHI::GfxPixelFormat::RGBA8Unorm:    return WGPUTextureFormat_RGBA8Unorm;
		case RHI::GfxPixelFormat::BGRA8Unorm:    return WGPUTextureFormat_BGRA8Unorm;
		case RHI::GfxPixelFormat::BC1RGBAUnorm:  return WGPUTextureFormat_BC1RGBAUnorm;
		case RHI::GfxPixelFormat::BC2RGBAUnorm:  return WGPUTextureFormat_BC2RGBAUnorm;
		case RHI::GfxPixelFormat::BC3RGBAUnorm:  return WGPUTextureFormat_BC3RGBAUnorm;
		case RHI::GfxPixelFormat::Depth24Stencil8: return WGPUTextureFormat_Depth24PlusStencil8;
		default:                                 return WGPUTextureFormat_Undefined;
	}
}

WGPUBlendFactor toWGPUBlendFactor(RHI::GfxBlendFactor factor)
{
	switch (factor)
	{
		case RHI::GfxBlendFactor::Zero:        return WGPUBlendFactor_Zero;
		case RHI::GfxBlendFactor::One:         return WGPUBlendFactor_One;
		case RHI::GfxBlendFactor::SrcColor:    return WGPUBlendFactor_Src;
		case RHI::GfxBlendFactor::InvSrcColor: return WGPUBlendFactor_OneMinusSrc;
		case RHI::GfxBlendFactor::SrcAlpha:    return WGPUBlendFactor_SrcAlpha;
		case RHI::GfxBlendFactor::InvSrcAlpha: return WGPUBlendFactor_OneMinusSrcAlpha;
		case RHI::GfxBlendFactor::DstAlpha:    return WGPUBlendFactor_DstAlpha;
		case RHI::GfxBlendFactor::InvDstAlpha: return WGPUBlendFactor_OneMinusDstAlpha;
		case RHI::GfxBlendFactor::DstColor:    return WGPUBlendFactor_Dst;
		case RHI::GfxBlendFactor::InvDstColor: return WGPUBlendFactor_OneMinusDst;
		default:                               return WGPUBlendFactor_One;
	}
}

WGPUCompareFunction toWGPUCompareFunction(RHI::GfxCompareFunc function)
{
	switch (function)
	{
		case RHI::GfxCompareFunc::Never:        return WGPUCompareFunction_Never;
		case RHI::GfxCompareFunc::Less:         return WGPUCompareFunction_Less;
		case RHI::GfxCompareFunc::Equal:        return WGPUCompareFunction_Equal;
		case RHI::GfxCompareFunc::LessEqual:    return WGPUCompareFunction_LessEqual;
		case RHI::GfxCompareFunc::Greater:      return WGPUCompareFunction_Greater;
		case RHI::GfxCompareFunc::NotEqual:     return WGPUCompareFunction_NotEqual;
		case RHI::GfxCompareFunc::GreaterEqual: return WGPUCompareFunction_GreaterEqual;
		default:                                return WGPUCompareFunction_Always;
	}
}

WGPUStencilOperation toWGPUStencilOp(RHI::GfxStencilOp operation)
{
	switch (operation)
	{
		case RHI::GfxStencilOp::Zero:     return WGPUStencilOperation_Zero;
		case RHI::GfxStencilOp::Replace:  return WGPUStencilOperation_Replace;
		case RHI::GfxStencilOp::IncrSat:  return WGPUStencilOperation_IncrementClamp;
		case RHI::GfxStencilOp::DecrSat:  return WGPUStencilOperation_DecrementClamp;
		case RHI::GfxStencilOp::Invert:   return WGPUStencilOperation_Invert;
		case RHI::GfxStencilOp::IncrWrap: return WGPUStencilOperation_IncrementWrap;
		case RHI::GfxStencilOp::DecrWrap: return WGPUStencilOperation_DecrementWrap;
		default:                          return WGPUStencilOperation_Keep;
	}
}

WGPUAddressMode toWGPUAddressMode(RHI::GfxAddressMode mode)
{
	switch (mode)
	{
		case RHI::GfxAddressMode::Mirror: return WGPUAddressMode_MirrorRepeat;
		case RHI::GfxAddressMode::Clamp:  return WGPUAddressMode_ClampToEdge;
		default:                          return WGPUAddressMode_Repeat;
	}
}

WGPUFilterMode toWGPUFilterMode(RHI::GfxFilterMode mode)
{
	return mode == RHI::GfxFilterMode::Linear ? WGPUFilterMode_Linear : WGPUFilterMode_Nearest;
}

} // namespace

WebGPUBackend::~WebGPUBackend()
{
	destroyDevice();
}

bool WebGPUBackend::initializeAdapter()
{
	if (!m_context.initialize("#canvas", kDefaultWidth, kDefaultHeight, nullptr, nullptr))
	{
		return false;
	}
	while (!m_context.isReady() && !m_context.hasFailed())
	{
		emscripten_sleep(1);
	}
	return m_context.isReady();
}

RHI::GfxAdapterInfo WebGPUBackend::queryAdapterInfo() const
{
	RHI::GfxAdapterInfo info;
	info.driverName = "WebGPU";
	info.description = "Chrome WebGPU";
	info.vendorId = 0;
	info.deviceId = 0;
	info.whqlLevel = 1;
	info.maxTextureSize = 8192;
	info.maxAnisotropy = 16;
	info.availableTextureMem = 256U * 1024U * 1024U;
	info.supportsBCCompression = m_context.device()
		? (wgpuDeviceHasFeature(m_context.device(), WGPUFeatureName_TextureCompressionBC) != 0)
		: false;
	info.supportsMSAA4x = true;
	info.supportsGpuFixedFunction = true;
	info.supportsGpuInstancing = true;
	info.supportsGpuBillboardInstancing = true;
	info.supportsBlendOp = true;
	info.supportsDot3 = true;
	info.supportsSpecular = true;
	info.supportsBgraTextures = true;
	info.defaultDisplayMode = { kDefaultWidth, kDefaultHeight, 60U };
	info.displayModes = {
		{ 800U, 600U, 60U },
		{ 1024U, 768U, 60U },
		{ 1280U, 720U, 60U },
		{ 1280U, 800U, 60U },
		{ 1600U, 900U, 60U },
		{ 1920U, 1080U, 60U },
	};
	return info;
}

bool WebGPUBackend::createDevice(const RHI::GfxSwapchainDesc &desc)
{
	destroyDevice();
	m_swapchain = desc;
	if (!m_swapchain.width)
	{
		m_swapchain.width = m_context.width() ? m_context.width() : kDefaultWidth;
	}
	if (!m_swapchain.height)
	{
		m_swapchain.height = m_context.height() ? m_context.height() : kDefaultHeight;
	}
	if (!m_context.resize(m_swapchain.width, m_swapchain.height))
	{
		return false;
	}

	static constexpr const char *shaderSource = R"(
struct VertexInput {
    @location(0) position: vec4<f32>,
    @location(1) color: vec4<f32>,
    @location(2) uv0: vec2<f32>,
    @location(3) uv1: vec2<f32>,
    @location(4) uv2: vec2<f32>,
    @location(5) uv3: vec2<f32>,
    @location(6) fog: f32,
};

struct VertexOutput {
    @builtin(position) position: vec4<f32>,
    @location(0) color: vec4<f32>,
    @location(1) uv0: vec4<f32>,
    @location(2) uv1: vec4<f32>,
    @location(3) uv2: vec4<f32>,
    @location(4) uv3: vec4<f32>,
    @location(5) fog: f32,
    @location(6) specular: vec4<f32>,
};

@vertex
fn vertex_main(input: VertexInput) -> VertexOutput {
    var output: VertexOutput;
    output.position = input.position;
    output.color = input.color;
    output.uv0 = vec4<f32>(input.uv0, 0.0, 1.0);
    output.uv1 = vec4<f32>(input.uv1, 0.0, 1.0);
    output.uv2 = vec4<f32>(input.uv2, 0.0, 1.0);
    output.uv3 = vec4<f32>(input.uv3, 0.0, 1.0);
    output.fog = input.fog;
    output.specular = vec4<f32>(0.0, 0.0, 0.0, 1.0);
    return output;
}

@group(0) @binding(0) var texture_sampler0: sampler;
@group(0) @binding(1) var color_texture0: texture_2d<f32>;
@group(0) @binding(2) var texture_sampler1: sampler;
@group(0) @binding(3) var color_texture1: texture_2d<f32>;
@group(0) @binding(4) var texture_sampler2: sampler;
@group(0) @binding(5) var color_texture2: texture_2d<f32>;
@group(0) @binding(6) var texture_sampler3: sampler;
@group(0) @binding(7) var color_texture3: texture_2d<f32>;

struct TextureCombiner {
    color_op0: u32,
    color_arg10: u32,
    color_arg20: u32,
    alpha_op0: u32,
    alpha_arg10: u32,
    alpha_arg20: u32,
    color_op1: u32,
    color_arg11: u32,
    color_arg21: u32,
    alpha_op1: u32,
    alpha_arg11: u32,
    alpha_arg21: u32,
    color_op2: u32,
    color_arg12: u32,
    color_arg22: u32,
    alpha_op2: u32,
    alpha_arg12: u32,
    alpha_arg22: u32,
    color_op3: u32,
    color_arg13: u32,
    color_arg23: u32,
    alpha_op3: u32,
    alpha_arg13: u32,
    alpha_arg23: u32,
    texture_factor: vec4<f32>,
    fog_color: vec4<f32>,
    alpha_ref: f32,
    alpha_func: u32,
    alpha_test_enable: u32,
    padding: u32,
    pixel_shader_mode: u32,
    pixel_shader_texture_count: u32,
    specular_enable: u32,
    shader_padding1: u32,
    color_arg0: vec4<u32>,
    alpha_arg0: vec4<u32>,
};

@group(0) @binding(8) var<uniform> combiner: TextureCombiner;

fn texture_argument(selector: u32, texture_color: vec4<f32>, diffuse: vec4<f32>, specular: vec4<f32>, current: vec4<f32>) -> vec4<f32> {
    var value: vec4<f32>;
    switch selector & 15u {
        case 1u: { value = current; }
        case 2u: { value = texture_color; }
        case 3u: { value = combiner.texture_factor; }
        case 4u: { value = specular; }
        default: { value = diffuse; }
    }
    if ((selector & 32u) != 0u) {
        value = vec4<f32>(value.a);
    }
    if ((selector & 16u) != 0u) {
        value = vec4<f32>(1.0) - value;
    }
    return value;
}

fn combine_color(op: u32, first: vec4<f32>, second: vec4<f32>, arg0: vec4<f32>, texture_color: vec4<f32>, diffuse: vec4<f32>, current: vec4<f32>) -> vec3<f32> {
    switch op {
        case 2u: { return first.rgb; }
        case 3u: { return second.rgb; }
        case 5u: { return 2.0 * first.rgb * second.rgb; }
        case 6u: { return 4.0 * first.rgb * second.rgb; }
        case 7u: { return first.rgb + second.rgb; }
        case 8u: { return first.rgb + second.rgb - vec3<f32>(0.5); }
        case 9u: { return 2.0 * (first.rgb + second.rgb - vec3<f32>(0.5)); }
        case 10u: { return first.rgb - second.rgb; }
        case 11u: { return first.rgb + second.rgb - first.rgb * second.rgb; }
        case 12u: { return mix(second.rgb, first.rgb, diffuse.a); }
        case 13u: { return mix(second.rgb, first.rgb, texture_color.a); }
        case 14u: { return mix(second.rgb, first.rgb, combiner.texture_factor.a); }
        case 15u: { return first.rgb + second.rgb * (1.0 - first.a); }
        case 16u: { return mix(second.rgb, first.rgb, current.a); }
        case 18u: { return first.rgb + second.rgb * first.a; }
        case 19u: { return first.rgb * second.a + second.rgb; }
        case 20u: { return (1.0 - first.a) * second.rgb + first.rgb; }
        case 21u: { return (1.0 - second.a) * first.rgb + second.rgb; }
        case 24u: {
            let d = 4.0 * dot(first.rgb - vec3<f32>(0.5), second.rgb - vec3<f32>(0.5));
            return vec3<f32>(d);
        }
        case 25u: { return arg0.rgb + first.rgb * second.rgb; }
        case 26u: { return mix(second.rgb, first.rgb, arg0.rgb); }
        default: { return first.rgb * second.rgb; }
    }
}

fn combine_alpha(op: u32, first: vec4<f32>, second: vec4<f32>, arg0: vec4<f32>, texture_color: vec4<f32>, diffuse: vec4<f32>, current: vec4<f32>) -> f32 {
    switch op {
        case 1u: { return current.a; }
        case 2u: { return first.a; }
        case 3u: { return second.a; }
        case 5u: { return 2.0 * first.a * second.a; }
        case 6u: { return 4.0 * first.a * second.a; }
        case 7u: { return first.a + second.a; }
        case 8u: { return first.a + second.a - 0.5; }
        case 9u: { return 2.0 * (first.a + second.a - 0.5); }
        case 10u: { return first.a - second.a; }
        case 11u: { return first.a + second.a - first.a * second.a; }
        case 12u: { return mix(second.a, first.a, diffuse.a); }
        case 13u: { return mix(second.a, first.a, texture_color.a); }
        case 14u: { return mix(second.a, first.a, combiner.texture_factor.a); }
        case 15u: { return first.a + second.a * (1.0 - first.a); }
        case 16u: { return mix(second.a, first.a, current.a); }
        case 18u: { return first.a + second.a * first.a; }
        case 19u: { return first.a * second.a + second.a; }
        case 20u: { return (1.0 - first.a) * second.a + first.a; }
        case 21u: { return (1.0 - second.a) * first.a + second.a; }
        case 24u: { return 4.0 * dot(first.rgb - vec3<f32>(0.5), second.rgb - vec3<f32>(0.5)); }
        case 25u: { return arg0.a + first.a * second.a; }
        case 26u: { return mix(second.a, first.a, arg0.a); }
        default: { return first.a * second.a; }
    }
}

fn apply_stage(current: vec4<f32>, diffuse: vec4<f32>, specular: vec4<f32>, texture_color: vec4<f32>, color_op: u32, color_arg1: u32, color_arg2: u32, color_arg0: u32, alpha_op: u32, alpha_arg1: u32, alpha_arg2: u32, alpha_arg0: u32) -> vec4<f32> {
    if (color_op == 1u) {
        return current;
    }
    let first = texture_argument(color_arg1, texture_color, diffuse, specular, current);
    let second = texture_argument(color_arg2, texture_color, diffuse, specular, current);
    let zero_color = texture_argument(color_arg0, texture_color, diffuse, specular, current);
    let alpha_first = texture_argument(alpha_arg1, texture_color, diffuse, specular, current);
    let alpha_second = texture_argument(alpha_arg2, texture_color, diffuse, specular, current);
    let alpha_zero = texture_argument(alpha_arg0, texture_color, diffuse, specular, current);
    return vec4<f32>(
        clamp(combine_color(color_op, first, second, zero_color, texture_color, diffuse, current), vec3<f32>(0.0), vec3<f32>(1.0)),
        clamp(combine_alpha(alpha_op, alpha_first, alpha_second, alpha_zero, texture_color, diffuse, current), 0.0, 1.0)
    );
}

fn alpha_compare(value: f32) -> bool {
    switch combiner.alpha_func {
        case 1u: { return false; }
        case 2u: { return value < combiner.alpha_ref; }
        case 3u: { return value == combiner.alpha_ref; }
        case 4u: { return value <= combiner.alpha_ref; }
        case 5u: { return value > combiner.alpha_ref; }
        case 6u: { return value != combiner.alpha_ref; }
        case 7u: { return value >= combiner.alpha_ref; }
        default: { return true; }
    }
}

fn resolve_uv(uv: vec4<f32>) -> vec2<f32> {
    if (uv.z > 0.5 && abs(uv.w) > 1e-6) {
        return uv.xy / uv.w;
    }
    return uv.xy;
}

// GeneralsX @performance Mr. Meeseeks 27/12/2026 Specialized WGSL combiner entry points without discard and with lazy uniform-control-flow sampling.
fn eval_combiner(input: VertexOutput) -> vec4<f32> {
    var color: vec4<f32> = input.color;
    if (combiner.pixel_shader_mode == 1u) {
        let texture0 = textureSample(color_texture0, texture_sampler0, resolve_uv(input.uv0));
        let texture1 = textureSample(color_texture1, texture_sampler1, resolve_uv(input.uv1));
        color = ((texture1 - texture0) * input.color.a + texture0) * input.color;
        if (combiner.pixel_shader_texture_count > 2u) {
            color *= textureSample(color_texture2, texture_sampler2, resolve_uv(input.uv2));
        }
        if (combiner.pixel_shader_texture_count > 3u) {
            color *= textureSample(color_texture3, texture_sampler3, resolve_uv(input.uv3));
        }
        color = clamp(color, vec4<f32>(0.0), vec4<f32>(1.0));
    } else if (combiner.pixel_shader_mode == 2u) {
        let texture0 = textureSample(color_texture0, texture_sampler0, resolve_uv(input.uv0));
        let texture1 = textureSample(color_texture1, texture_sampler1, resolve_uv(input.uv1));
        color = texture0 * texture1 * input.color;
        if (combiner.pixel_shader_texture_count > 2u) {
            color *= textureSample(color_texture2, texture_sampler2, resolve_uv(input.uv2));
        }
        if (combiner.pixel_shader_texture_count > 3u) {
            color *= textureSample(color_texture3, texture_sampler3, resolve_uv(input.uv3));
        }
        color = clamp(color, vec4<f32>(0.0), vec4<f32>(1.0));
    } else if (combiner.pixel_shader_mode == 3u) {
        let texture1 = textureSample(color_texture1, texture_sampler1, resolve_uv(input.uv1));
        color = texture1 * input.color;
        if (combiner.pixel_shader_texture_count > 2u) {
            color *= textureSample(color_texture2, texture_sampler2, resolve_uv(input.uv2));
        }
        if (combiner.pixel_shader_texture_count > 3u) {
            color *= textureSample(color_texture3, texture_sampler3, resolve_uv(input.uv3));
        }
        color = clamp(color, vec4<f32>(0.0), vec4<f32>(1.0));
    } else if (combiner.pixel_shader_mode == 4u) {
        let texture0 = textureSample(color_texture0, texture_sampler0, resolve_uv(input.uv0));
        let texture1 = textureSample(color_texture1, texture_sampler1, resolve_uv(input.uv1));
        let texture2 = textureSample(color_texture2, texture_sampler2, resolve_uv(input.uv2));
        color = texture0 * texture1;
        color *= texture2;
        color *= input.color;
        color = clamp(color, vec4<f32>(0.0), vec4<f32>(1.0));
    } else {
        if (combiner.color_op0 != 1u) {
            let texture0 = textureSample(color_texture0, texture_sampler0, resolve_uv(input.uv0));
            color = apply_stage(color, input.color, input.specular, texture0, combiner.color_op0, combiner.color_arg10, combiner.color_arg20, combiner.color_arg0.x, combiner.alpha_op0, combiner.alpha_arg10, combiner.alpha_arg20, combiner.alpha_arg0.x);
            if (combiner.color_op1 != 1u) {
                let texture1 = textureSample(color_texture1, texture_sampler1, resolve_uv(input.uv1));
                color = apply_stage(color, input.color, input.specular, texture1, combiner.color_op1, combiner.color_arg11, combiner.color_arg21, combiner.color_arg0.y, combiner.alpha_op1, combiner.alpha_arg11, combiner.alpha_arg21, combiner.alpha_arg0.y);
                if (combiner.color_op2 != 1u) {
                    let texture2 = textureSample(color_texture2, texture_sampler2, resolve_uv(input.uv2));
                    color = apply_stage(color, input.color, input.specular, texture2, combiner.color_op2, combiner.color_arg12, combiner.color_arg22, combiner.color_arg0.z, combiner.alpha_op2, combiner.alpha_arg12, combiner.alpha_arg22, combiner.alpha_arg0.z);
                    if (combiner.color_op3 != 1u) {
                        let texture3 = textureSample(color_texture3, texture_sampler3, resolve_uv(input.uv3));
                        color = apply_stage(color, input.color, input.specular, texture3, combiner.color_op3, combiner.color_arg13, combiner.color_arg23, combiner.color_arg0.w, combiner.alpha_op3, combiner.alpha_arg13, combiner.alpha_arg23, combiner.alpha_arg0.w);
                    }
                }
            }
        }
    }
    if (combiner.specular_enable != 0u) {
        color = vec4<f32>(min(color.rgb + input.specular.rgb, vec3<f32>(1.0)), color.a);
    }
    return color;
}

@fragment
fn fragment_main(input: VertexOutput) -> @location(0) vec4<f32> {
    let color = eval_combiner(input);
    if (combiner.alpha_test_enable != 0u && !alpha_compare(color.a)) {
        discard;
    }
    return vec4<f32>(mix(combiner.fog_color.rgb, color.rgb, input.fog), color.a);
}

@fragment
fn fragment_no_discard_main(input: VertexOutput) -> @location(0) vec4<f32> {
    let color = eval_combiner(input);
    return vec4<f32>(mix(combiner.fog_color.rgb, color.rgb, input.fog), color.a);
}

@fragment
fn fragment_fast_tex0_mod_main(input: VertexOutput) -> @location(0) vec4<f32> {
    let texture0 = textureSample(color_texture0, texture_sampler0, input.uv0.xy);
    let color = clamp(texture0 * input.color, vec4<f32>(0.0), vec4<f32>(1.0));
    return vec4<f32>(mix(combiner.fog_color.rgb, color.rgb, input.fog), color.a);
}

@fragment
fn fragment_fast_diffuse_main(input: VertexOutput) -> @location(0) vec4<f32> {
    let color = clamp(input.color, vec4<f32>(0.0), vec4<f32>(1.0));
    return vec4<f32>(mix(combiner.fog_color.rgb, color.rgb, input.fog), color.a);
}
)";

	WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
	source.code = makeStringView(shaderSource);
	WGPUShaderModuleDescriptor shaderDescriptor = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
	shaderDescriptor.nextInChain = &source.chain;
	m_shader = wgpuDeviceCreateShaderModule(m_context.device(), &shaderDescriptor);
	if (!m_shader)
	{
		destroyDevice();
		return false;
	}

	std::array<WGPUBindGroupLayoutEntry, 9> layoutEntries = {
		WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
		WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
		WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
		WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
		WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
		WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
		WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
		WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
		WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
	};
	layoutEntries[0].binding = 0;
	layoutEntries[0].visibility = WGPUShaderStage_Fragment;
	layoutEntries[0].sampler.type = WGPUSamplerBindingType_Filtering;
	layoutEntries[1].binding = 1;
	layoutEntries[1].visibility = WGPUShaderStage_Fragment;
	layoutEntries[1].texture.sampleType = WGPUTextureSampleType_Float;
	layoutEntries[1].texture.viewDimension = WGPUTextureViewDimension_2D;
	layoutEntries[1].texture.multisampled = WGPU_FALSE;
	layoutEntries[2] = layoutEntries[0];
	layoutEntries[2].binding = 2;
	layoutEntries[3] = layoutEntries[1];
	layoutEntries[3].binding = 3;
	layoutEntries[4] = layoutEntries[0];
	layoutEntries[4].binding = 4;
	layoutEntries[5] = layoutEntries[1];
	layoutEntries[5].binding = 5;
	layoutEntries[6] = layoutEntries[0];
	layoutEntries[6].binding = 6;
	layoutEntries[7] = layoutEntries[1];
	layoutEntries[7].binding = 7;
	layoutEntries[8].binding = 8;
	layoutEntries[8].visibility = WGPUShaderStage_Fragment;
	layoutEntries[8].buffer.type = WGPUBufferBindingType_Uniform;
	layoutEntries[8].buffer.hasDynamicOffset = WGPU_TRUE;
	layoutEntries[8].buffer.minBindingSize = sizeof(WebGPUCombinerUniformBlock);

	WGPUBindGroupLayoutDescriptor bindGroupLayoutDescriptor = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
	bindGroupLayoutDescriptor.entryCount = layoutEntries.size();
	bindGroupLayoutDescriptor.entries = layoutEntries.data();
	m_bindGroupLayout = wgpuDeviceCreateBindGroupLayout(m_context.device(), &bindGroupLayoutDescriptor);
	if (!m_bindGroupLayout)
	{
		destroyDevice();
		return false;
	}

	WGPUPipelineLayoutDescriptor pipelineLayoutDescriptor = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
	pipelineLayoutDescriptor.bindGroupLayoutCount = 1;
	pipelineLayoutDescriptor.bindGroupLayouts = &m_bindGroupLayout;
	m_pipelineLayout = wgpuDeviceCreatePipelineLayout(m_context.device(), &pipelineLayoutDescriptor);
	if (!m_pipelineLayout)
	{
		destroyDevice();
		return false;
	}

	static constexpr const char *ffpVertexShaderSource = R"(
struct FfpLight {
    lightInfo: vec4<u32>,
    position: vec4<f32>,
    direction: vec4<f32>,
    diffuse: vec4<f32>,
    ambient: vec4<f32>,
    specular: vec4<f32>,
    attenuation: vec4<f32>,
    spotAngles: vec4<f32>,
};

struct VertexUniforms {
    world: mat4x4<f32>,
    view: mat4x4<f32>,
    projection: mat4x4<f32>,
    worldView: mat4x4<f32>,
    worldViewProj: mat4x4<f32>,
    normalMatrix: mat4x4<f32>,
    textureMatrices: array<mat4x4<f32>, 4>,
    texCoordIndex: vec4<u32>,
    texTransformFlags: vec4<u32>,
    viewport: vec4<f32>,
    materialDiffuse: vec4<f32>,
    materialAmbient: vec4<f32>,
    materialSpecular: vec4<f32>,
    materialEmissive: vec4<f32>,
    globalAmbient: vec4<f32>,
    lightFlags: vec4<u32>,
    materialSources: vec4<u32>,
    fogFlags: vec4<u32>,
    fogParams: vec4<f32>,
    lights: array<FfpLight, 8>,
};

@group(1) @binding(0) var<uniform> u_vs: VertexUniforms;

struct FfpVertexInput {
    @location(0) a_position: vec4<f32>,
    @location(1) a_normal: vec3<f32>,
    @location(2) a_diffuse: vec4<f32>,
    @location(3) a_specular: vec4<f32>,
    @location(4) a_uv0: vec4<f32>,
    @location(5) a_uv1: vec4<f32>,
    @location(6) a_uv2: vec4<f32>,
    @location(7) a_uv3: vec4<f32>,
};

struct VertexOutput {
    @builtin(position) position: vec4<f32>,
    @location(0) color: vec4<f32>,
    @location(1) uv0: vec4<f32>,
    @location(2) uv1: vec4<f32>,
    @location(3) uv2: vec4<f32>,
    @location(4) uv3: vec4<f32>,
    @location(5) fog: f32,
    @location(6) specular: vec4<f32>,
};

fn safe_normalize(v: vec3<f32>) -> vec3<f32> {
    let lenSq = dot(v, v);
    if (lenSq > 1e-12) {
        return v * inverseSqrt(lenSq);
    }
    return vec3<f32>(0.0, 0.0, 1.0);
}

fn pick_material_source(sourceMode: u32, materialColor: vec4<f32>, diffuseColor: vec4<f32>, specularColor: vec4<f32>, fvfFlags: u32) -> vec4<f32> {
    if (u_vs.lightFlags.y != 0u) {
        if (sourceMode == 1u && (fvfFlags & 4u) != 0u) {
            return diffuseColor;
        }
        if (sourceMode == 2u && (fvfFlags & 8u) != 0u) {
            return specularColor;
        }
    }
    return materialColor;
}

fn fetch_tex_coord(input: FfpVertexInput, index: u32) -> vec4<f32> {
    switch index {
        case 0u: { return input.a_uv0; }
        case 1u: { return input.a_uv1; }
        case 2u: { return input.a_uv2; }
        case 3u: { return input.a_uv3; }
        default: { return vec4<f32>(0.0, 0.0, 0.0, 1.0); }
    }
}

fn compute_stage_uv(input: FfpVertexInput, stage: u32, preTransformed: bool, cameraPos: vec4<f32>, camNormal: vec3<f32>, coordIndex: u32, transformFlags: u32, fvfFlags: u32) -> vec4<f32> {
    let genMode = coordIndex & 0xffff0000u;
    var coords: vec4<f32>;
    if (!preTransformed && genMode == 0x00010000u) {
        coords = vec4<f32>(camNormal, 1.0);
    } else if (!preTransformed && genMode == 0x00020000u) {
        coords = cameraPos;
    } else if (!preTransformed && genMode == 0x00030000u) {
        let eye = safe_normalize(cameraPos.xyz);
        coords = vec4<f32>(reflect(eye, camNormal), 1.0);
    } else {
        let srcStage = coordIndex & 0xffffu;
        coords = fetch_tex_coord(input, srcStage);
        let is2D = (srcStage < 4u) && ((fvfFlags & (1u << (4u + srcStage))) != 0u);
        if (is2D) {
            coords = vec4<f32>(coords.x, coords.y, 1.0, 0.0);
        }
    }
    // GeneralsX @bugfix Mr. Meeseeks 22/12/2026 D3D8 pre-transformed (XYZRHW) vertices skip D3DTS_TEXTURE* matrix transforms
    if (!preTransformed && (transformFlags & 0xffu) != 0u) {
        coords = u_vs.textureMatrices[stage] * coords;
    }
    let projected = ((transformFlags & 256u) != 0u);
    if (projected) {
        let elemCount = transformFlags & 0xffu;
        let denom = select(coords.w, coords.z, elemCount == 3u);
        return vec4<f32>(coords.x, coords.y, 1.0, denom);
    }
    return vec4<f32>(coords.x, coords.y, 0.0, 1.0);
}

@vertex
fn vertex_ffp_main(input: FfpVertexInput) -> VertexOutput {
    let fvfFlags = u_vs.fogFlags.w;
    let preTransformed = (fvfFlags & 1u) != 0u;
    let hasNormal = (fvfFlags & 2u) != 0u;
    let hasDiffuse = (fvfFlags & 4u) != 0u;
    let hasSpecular = (fvfFlags & 8u) != 0u;
    let localViewer = (fvfFlags & 256u) != 0u;

    var clipPos: vec4<f32>;
    var cameraPos = vec4<f32>(0.0);
    if (preTransformed) {
        let vpW = max(u_vs.viewport.z, 1.0);
        let vpH = max(u_vs.viewport.w, 1.0);
        let xNdc = ((input.a_position.x - u_vs.viewport.x) / vpW) * 2.0 - 1.0;
        let yNdc = 1.0 - ((input.a_position.y - u_vs.viewport.y) / vpH) * 2.0;
        let invRhw = select(1.0, 1.0 / input.a_position.w, abs(input.a_position.w) > 1e-6);
        clipPos = vec4<f32>(xNdc * invRhw, yNdc * invRhw, input.a_position.z * invRhw, invRhw);
    } else {
        let worldPos = vec4<f32>(input.a_position.xyz, 1.0);
        cameraPos = u_vs.worldView * worldPos;
        clipPos = u_vs.projection * cameraPos;
    }

    if (u_vs.viewport.z > 0.0 && u_vs.viewport.w > 0.0) {
        clipPos.x += clipPos.w / u_vs.viewport.z;
        clipPos.y -= clipPos.w / u_vs.viewport.w;
    }

    var camNormal = vec3<f32>(0.0, 0.0, 1.0);
    if (!preTransformed && hasNormal) {
        let m = mat3x3<f32>(u_vs.normalMatrix[0].xyz, u_vs.normalMatrix[1].xyz, u_vs.normalMatrix[2].xyz);
        let transformedNormal = m * input.a_normal;
        camNormal = select(transformedNormal, safe_normalize(transformedNormal), u_vs.lightFlags.z != 0u);
    }

    let diffuseColor = select(vec4<f32>(1.0), input.a_diffuse.bgra, hasDiffuse);
    let specularColor = select(vec4<f32>(0.0), input.a_specular.bgra, hasSpecular);

    var fogFactor = 1.0;
    if (!preTransformed && u_vs.fogFlags.x != 0u) {
        let dist = select(abs(cameraPos.z), length(cameraPos.xyz), u_vs.fogFlags.z != 0u);
        let fogMode = u_vs.fogFlags.y;
        if (fogMode == 3u) {
            let fogStart = u_vs.fogParams.x;
            let fogEnd = u_vs.fogParams.y;
            if (fogEnd == fogStart) {
                fogFactor = select(0.0, 1.0, dist <= fogEnd);
            } else {
                fogFactor = (fogEnd - dist) / (fogEnd - fogStart);
            }
        } else if (fogMode == 1u) {
            fogFactor = exp(-u_vs.fogParams.z * dist);
        } else if (fogMode == 2u) {
            let dd = u_vs.fogParams.z * dist;
            fogFactor = exp(-(dd * dd));
        } else if (fogMode == 0u && hasSpecular) {
            fogFactor = specularColor.a;
        }
        fogFactor = clamp(fogFactor, 0.0, 1.0);
    } else if (u_vs.fogFlags.x != 0u && hasSpecular && u_vs.fogFlags.y == 0u) {
        fogFactor = specularColor.a;
    }

    var outColor = diffuseColor;
    var outSpecular = specularColor;
    if (!preTransformed && u_vs.lightFlags.x != 0u) {
        let matDiff = pick_material_source(u_vs.materialSources.x, u_vs.materialDiffuse, diffuseColor, specularColor, fvfFlags);
        let matAmb = pick_material_source(u_vs.materialSources.y, u_vs.materialAmbient, diffuseColor, specularColor, fvfFlags);
        let matEmiss = pick_material_source(u_vs.materialSources.z, u_vs.materialEmissive, diffuseColor, specularColor, fvfFlags);
        let matSpec = pick_material_source(u_vs.materialSources.w, u_vs.materialSpecular, diffuseColor, specularColor, fvfFlags);

        var lightAmbient = vec4<f32>(0.0);
        var lightDiffuse = vec4<f32>(0.0);
        var lightSpecular = vec4<f32>(0.0);
        let viewDir = select(vec3<f32>(0.0, 0.0, -1.0), safe_normalize(-cameraPos.xyz), localViewer);
        let specEnable = (u_vs.lightFlags.w != 0u);
        let specPower = max(u_vs.fogParams.w, 0.0);

        for (var i = 0; i < 8; i = i + 1) {
            let light = u_vs.lights[i];
            if (light.lightInfo.y == 0u) {
                continue;
            }
            let lType = light.lightInfo.x;
            let lightPos = (u_vs.view * vec4<f32>(light.position.xyz, 1.0)).xyz;
            let lightDir = safe_normalize((u_vs.view * vec4<f32>(light.direction.xyz, 0.0)).xyz);

            var lVec = vec3<f32>(0.0, 0.0, 1.0);
            var atten = 1.0;
            var spot = 1.0;
            var skip = false;

            if (lType == 3u) {
                lVec = -lightDir;
            } else {
                let delta = lightPos - cameraPos.xyz;
                let d = length(delta);
                if (light.attenuation.w > 0.0 && d > light.attenuation.w) {
                    skip = true;
                } else {
                    lVec = select(vec3<f32>(0.0, 0.0, 1.0), delta / d, d > 1e-6);
                    let denom = light.attenuation.x + light.attenuation.y * d + light.attenuation.z * d * d;
                    atten = select(1.0, 1.0 / denom, denom > 1e-6);
                    if (lType == 2u) {
                        let rho = dot(lightDir, -lVec);
                        let cosHalfTheta = light.spotAngles.x;
                        let cosHalfPhi = light.spotAngles.y;
                        if (rho <= cosHalfPhi) {
                            skip = true;
                        } else if (rho < cosHalfTheta) {
                            let span = max(cosHalfTheta - cosHalfPhi, 1e-6);
                            spot = pow(clamp((rho - cosHalfPhi) / span, 0.0, 1.0), max(light.spotAngles.z, 0.0));
                        }
                    }
                }
            }

            if (!skip) {
                let w = atten * spot;
                lightAmbient += light.ambient * w;
                if (hasNormal) {
                    let nDotL = max(dot(camNormal, lVec), 0.0);
                    if (nDotL > 0.0) {
                        lightDiffuse += light.diffuse * (nDotL * w);
                        if (specEnable) {
                            let halfVec = safe_normalize(lVec + viewDir);
                            let nDotH = max(dot(camNormal, halfVec), 0.0);
                            if (nDotH > 0.0) {
                                let sf = select(1.0, pow(nDotH, specPower), specPower > 0.0);
                                lightSpecular += light.specular * (sf * w);
                            }
                        }
                    }
                }
            }
        }

        let shaded = matEmiss.rgb + matAmb.rgb * (u_vs.globalAmbient.rgb + lightAmbient.rgb) + matDiff.rgb * lightDiffuse.rgb;
        outColor = clamp(vec4<f32>(shaded, matDiff.a), vec4<f32>(0.0), vec4<f32>(1.0));
        if (specEnable) {
            outSpecular = clamp(vec4<f32>(matSpec.rgb * lightSpecular.rgb, outSpecular.a), vec4<f32>(0.0), vec4<f32>(1.0));
        }
    }

    var output: VertexOutput;
    output.position = clipPos;
    output.color = outColor;
    output.uv0 = compute_stage_uv(input, 0u, preTransformed, cameraPos, camNormal, u_vs.texCoordIndex.x, u_vs.texTransformFlags.x, fvfFlags);
    output.uv1 = compute_stage_uv(input, 1u, preTransformed, cameraPos, camNormal, u_vs.texCoordIndex.y, u_vs.texTransformFlags.y, fvfFlags);
    output.uv2 = compute_stage_uv(input, 2u, preTransformed, cameraPos, camNormal, u_vs.texCoordIndex.z, u_vs.texTransformFlags.z, fvfFlags);
    output.uv3 = compute_stage_uv(input, 3u, preTransformed, cameraPos, camNormal, u_vs.texCoordIndex.w, u_vs.texTransformFlags.w, fvfFlags);
    output.fog = fogFactor;
    output.specular = outSpecular;
    return output;
}

// GeneralsX @performance Mr. Meeseeks 26/12/2026 Wave 6.1 hardware rigid mesh instancing vertex shader
struct FfpInstancedVertexInput {
    @location(0) a_position: vec4<f32>,
    @location(1) a_normal: vec3<f32>,
    @location(2) a_diffuse: vec4<f32>,
    @location(3) a_specular: vec4<f32>,
    @location(4) a_uv0: vec4<f32>,
    @location(5) a_uv1: vec4<f32>,
    @location(6) a_uv2: vec4<f32>,
    @location(7) a_uv3: vec4<f32>,
    @location(8) a_instRow0: vec4<f32>,
    @location(9) a_instRow1: vec4<f32>,
    @location(10) a_instRow2: vec4<f32>,
};

@vertex
fn vertex_ffp_instanced_main(input: FfpInstancedVertexInput) -> VertexOutput {
    let fvfFlags = u_vs.fogFlags.w;
    let preTransformed = (fvfFlags & 1u) != 0u;
    let hasNormal = (fvfFlags & 2u) != 0u;
    let hasDiffuse = (fvfFlags & 4u) != 0u;
    let hasSpecular = (fvfFlags & 8u) != 0u;
    let localViewer = (fvfFlags & 256u) != 0u;

    let localPos = vec4<f32>(input.a_position.xyz, 1.0);
    // GeneralsX @bugfix Mr. Meeseeks 26/12/2026 a_instRow0..2 carry CPU-premultiplied worldView rows; reuse u_vs.worldView 4th row for bit-exact depth parity with vertex_ffp_main.
    let instWorldView = mat4x4<f32>(
        vec4<f32>(input.a_instRow0.x, input.a_instRow1.x, input.a_instRow2.x, u_vs.worldView[0].w),
        vec4<f32>(input.a_instRow0.y, input.a_instRow1.y, input.a_instRow2.y, u_vs.worldView[1].w),
        vec4<f32>(input.a_instRow0.z, input.a_instRow1.z, input.a_instRow2.z, u_vs.worldView[2].w),
        vec4<f32>(input.a_instRow0.w, input.a_instRow1.w, input.a_instRow2.w, u_vs.worldView[3].w));
    let cameraPos = instWorldView * localPos;
    var clipPos = u_vs.projection * cameraPos;

    if (u_vs.viewport.z > 0.0 && u_vs.viewport.w > 0.0) {
        clipPos.x += clipPos.w / u_vs.viewport.z;
        clipPos.y -= clipPos.w / u_vs.viewport.w;
    }

    var camNormal = vec3<f32>(0.0, 0.0, 1.0);
    if (!preTransformed && hasNormal) {
        let r0 = input.a_instRow0.xyz;
        let r1 = input.a_instRow1.xyz;
        let r2 = input.a_instRow2.xyz;
        let cf0 = cross(r1, r2);
        let cf1 = cross(r2, r0);
        let cf2 = cross(r0, r1);
        // GeneralsX @bugfix Mr. Meeseeks 26/12/2026 Match D3D8Frontend singular normal-matrix threshold and identity fallback (avoid select evaluating 1.0/det).
        let det = dot(r0, cf0);
        var transformedNormal = input.a_normal;
        if (abs(det) > 1.0e-20) {
            let invDet = 1.0 / det;
            transformedNormal = vec3<f32>(
                dot(cf0, input.a_normal),
                dot(cf1, input.a_normal),
                dot(cf2, input.a_normal)) * invDet;
        }
        camNormal = select(transformedNormal, safe_normalize(transformedNormal), u_vs.lightFlags.z != 0u);
    }

    let diffuseColor = select(vec4<f32>(1.0), input.a_diffuse.bgra, hasDiffuse);
    let specularColor = select(vec4<f32>(0.0), input.a_specular.bgra, hasSpecular);

    var fogFactor = 1.0;
    if (!preTransformed && u_vs.fogFlags.x != 0u) {
        let dist = select(abs(cameraPos.z), length(cameraPos.xyz), u_vs.fogFlags.z != 0u);
        let fogMode = u_vs.fogFlags.y;
        if (fogMode == 3u) {
            let fogStart = u_vs.fogParams.x;
            let fogEnd = u_vs.fogParams.y;
            if (fogEnd == fogStart) {
                fogFactor = select(0.0, 1.0, dist <= fogEnd);
            } else {
                fogFactor = (fogEnd - dist) / (fogEnd - fogStart);
            }
        } else if (fogMode == 1u) {
            fogFactor = exp(-u_vs.fogParams.z * dist);
        } else if (fogMode == 2u) {
            let dd = u_vs.fogParams.z * dist;
            fogFactor = exp(-(dd * dd));
        } else if (fogMode == 0u && hasSpecular) {
            fogFactor = specularColor.a;
        }
        fogFactor = clamp(fogFactor, 0.0, 1.0);
    }

    var outColor = diffuseColor;
    var outSpecular = specularColor;
    if (!preTransformed && u_vs.lightFlags.x != 0u) {
        let matDiff = pick_material_source(u_vs.materialSources.x, u_vs.materialDiffuse, diffuseColor, specularColor, fvfFlags);
        let matAmb = pick_material_source(u_vs.materialSources.y, u_vs.materialAmbient, diffuseColor, specularColor, fvfFlags);
        let matEmiss = pick_material_source(u_vs.materialSources.z, u_vs.materialEmissive, diffuseColor, specularColor, fvfFlags);
        let matSpec = pick_material_source(u_vs.materialSources.w, u_vs.materialSpecular, diffuseColor, specularColor, fvfFlags);

        var lightAmbient = vec4<f32>(0.0);
        var lightDiffuse = vec4<f32>(0.0);
        var lightSpecular = vec4<f32>(0.0);
        let viewDir = select(vec3<f32>(0.0, 0.0, -1.0), safe_normalize(-cameraPos.xyz), localViewer);
        let specEnable = (u_vs.lightFlags.w != 0u);
        let specPower = max(u_vs.fogParams.w, 0.0);

        for (var i = 0; i < 8; i = i + 1) {
            let light = u_vs.lights[i];
            if (light.lightInfo.y == 0u) {
                continue;
            }
            let lType = light.lightInfo.x;
            let lightPos = (u_vs.view * vec4<f32>(light.position.xyz, 1.0)).xyz;
            let lightDir = safe_normalize((u_vs.view * vec4<f32>(light.direction.xyz, 0.0)).xyz);

            var lVec = vec3<f32>(0.0, 0.0, 1.0);
            var atten = 1.0;
            var spot = 1.0;
            var skip = false;

            if (lType == 3u) {
                lVec = -lightDir;
            } else {
                let delta = lightPos - cameraPos.xyz;
                let d = length(delta);
                if (light.attenuation.w > 0.0 && d > light.attenuation.w) {
                    skip = true;
                } else {
                    lVec = select(vec3<f32>(0.0, 0.0, 1.0), delta / d, d > 1e-6);
                    let denom = light.attenuation.x + light.attenuation.y * d + light.attenuation.z * d * d;
                    atten = select(1.0, 1.0 / denom, denom > 1e-6);
                    if (lType == 2u) {
                        let rho = dot(lightDir, -lVec);
                        let cosHalfTheta = light.spotAngles.x;
                        let cosHalfPhi = light.spotAngles.y;
                        if (rho <= cosHalfPhi) {
                            skip = true;
                        } else if (rho < cosHalfTheta) {
                            let span = max(cosHalfTheta - cosHalfPhi, 1e-6);
                            spot = pow(clamp((rho - cosHalfPhi) / span, 0.0, 1.0), max(light.spotAngles.z, 0.0));
                        }
                    }
                }
            }

            if (!skip) {
                let w = atten * spot;
                lightAmbient += light.ambient * w;
                if (hasNormal) {
                    let nDotL = max(dot(camNormal, lVec), 0.0);
                    if (nDotL > 0.0) {
                        lightDiffuse += light.diffuse * (nDotL * w);
                        if (specEnable) {
                            let halfVec = safe_normalize(lVec + viewDir);
                            let nDotH = max(dot(camNormal, halfVec), 0.0);
                            if (nDotH > 0.0) {
                                let sf = select(1.0, pow(nDotH, specPower), specPower > 0.0);
                                lightSpecular += light.specular * (sf * w);
                            }
                        }
                    }
                }
            }
        }

        let shaded = matEmiss.rgb + matAmb.rgb * (u_vs.globalAmbient.rgb + lightAmbient.rgb) + matDiff.rgb * lightDiffuse.rgb;
        outColor = clamp(vec4<f32>(shaded, matDiff.a), vec4<f32>(0.0), vec4<f32>(1.0));
        if (specEnable) {
            outSpecular = clamp(vec4<f32>(matSpec.rgb * lightSpecular.rgb, outSpecular.a), vec4<f32>(0.0), vec4<f32>(1.0));
        }
    }

    var baseIn: FfpVertexInput;
    baseIn.a_position = input.a_position;
    baseIn.a_normal = input.a_normal;
    baseIn.a_diffuse = input.a_diffuse;
    baseIn.a_specular = input.a_specular;
    baseIn.a_uv0 = input.a_uv0;
    baseIn.a_uv1 = input.a_uv1;
    baseIn.a_uv2 = input.a_uv2;
    baseIn.a_uv3 = input.a_uv3;

    var output: VertexOutput;
    output.position = clipPos;
    output.color = outColor;
    output.uv0 = compute_stage_uv(baseIn, 0u, preTransformed, cameraPos, camNormal, u_vs.texCoordIndex.x, u_vs.texTransformFlags.x, fvfFlags);
    output.uv1 = compute_stage_uv(baseIn, 1u, preTransformed, cameraPos, camNormal, u_vs.texCoordIndex.y, u_vs.texTransformFlags.y, fvfFlags);
    output.uv2 = compute_stage_uv(baseIn, 2u, preTransformed, cameraPos, camNormal, u_vs.texCoordIndex.z, u_vs.texTransformFlags.z, fvfFlags);
    output.uv3 = compute_stage_uv(baseIn, 3u, preTransformed, cameraPos, camNormal, u_vs.texCoordIndex.w, u_vs.texTransformFlags.w, fvfFlags);
    output.fog = fogFactor;
    output.specular = outSpecular;
    return output;
}

// GeneralsX @performance Mr. Meeseeks 26/12/2026 Wave 6.3 GPU billboard particle expansion shader
struct FfpBillboardInput {
    @location(0) a_center: vec3<f32>,
    @location(1) a_color: vec4<f32>,
    @location(2) a_uvRect: vec4<f32>,
    @location(3) a_axes: vec4<f32>,
};

@vertex
fn vertex_ffp_billboard_main(@builtin(vertex_index) vid: u32, input: FfpBillboardInput) -> VertexOutput {
    var corner = vec2<f32>(1.0, 1.0);
    var uv = vec2<f32>(input.a_uvRect.z, input.a_uvRect.y);
    if (vid == 0u || vid == 5u) {
        corner = vec2<f32>(-1.0, 1.0);
        uv = vec2<f32>(input.a_uvRect.x, input.a_uvRect.y);
    } else if (vid == 1u) {
        corner = vec2<f32>(-1.0, -1.0);
        uv = vec2<f32>(input.a_uvRect.x, input.a_uvRect.w);
    } else if (vid == 2u || vid == 3u) {
        corner = vec2<f32>(1.0, -1.0);
        uv = vec2<f32>(input.a_uvRect.z, input.a_uvRect.w);
    }

    let cameraPos = vec4<f32>(
        input.a_center.x + corner.x * input.a_axes.x + corner.y * input.a_axes.z,
        input.a_center.y + corner.x * input.a_axes.y + corner.y * input.a_axes.w,
        input.a_center.z,
        1.0);
    var clipPos = u_vs.projection * cameraPos;

    if (u_vs.viewport.z > 0.0 && u_vs.viewport.w > 0.0) {
        clipPos.x += clipPos.w / u_vs.viewport.z;
        clipPos.y -= clipPos.w / u_vs.viewport.w;
    }

    var fogFactor = 1.0;
    if (u_vs.fogFlags.x != 0u) {
        let dist = select(abs(cameraPos.z), length(cameraPos.xyz), u_vs.fogFlags.z != 0u);
        let fogMode = u_vs.fogFlags.y;
        if (fogMode == 3u) {
            let fogStart = u_vs.fogParams.x;
            let fogEnd = u_vs.fogParams.y;
            if (fogEnd == fogStart) {
                fogFactor = select(0.0, 1.0, dist <= fogEnd);
            } else {
                fogFactor = (fogEnd - dist) / (fogEnd - fogStart);
            }
        } else if (fogMode == 1u) {
            fogFactor = exp(-u_vs.fogParams.z * dist);
        } else if (fogMode == 2u) {
            let dd = u_vs.fogParams.z * dist;
            fogFactor = exp(-(dd * dd));
        }
        fogFactor = clamp(fogFactor, 0.0, 1.0);
    }

    var output: VertexOutput;
    output.position = clipPos;
    output.color = input.a_color.bgra;
    output.uv0 = vec4<f32>(uv.x, uv.y, 0.0, 1.0);
    output.uv1 = vec4<f32>(0.0, 0.0, 0.0, 1.0);
    output.uv2 = vec4<f32>(0.0, 0.0, 0.0, 1.0);
    output.uv3 = vec4<f32>(0.0, 0.0, 0.0, 1.0);
    output.fog = fogFactor;
    output.specular = vec4<f32>(0.0, 0.0, 0.0, 0.0);
    return output;
}
)";

	WGPUShaderSourceWGSL ffpSource = WGPU_SHADER_SOURCE_WGSL_INIT;
	ffpSource.code = makeStringView(ffpVertexShaderSource);
	WGPUShaderModuleDescriptor ffpShaderDescriptor = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
	ffpShaderDescriptor.nextInChain = &ffpSource.chain;
	m_ffpShader = wgpuDeviceCreateShaderModule(m_context.device(), &ffpShaderDescriptor);
	if (!m_ffpShader)
	{
		destroyDevice();
		return false;
	}

	WGPUBindGroupLayoutEntry vsLayoutEntry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
	vsLayoutEntry.binding = 0;
	vsLayoutEntry.visibility = WGPUShaderStage_Vertex;
	vsLayoutEntry.buffer.type = WGPUBufferBindingType_Uniform;
	vsLayoutEntry.buffer.hasDynamicOffset = WGPU_TRUE;
	vsLayoutEntry.buffer.minBindingSize = sizeof(WebGPUVertexUniformBlock);

	WGPUBindGroupLayoutDescriptor vsBindGroupLayoutDescriptor = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
	vsBindGroupLayoutDescriptor.entryCount = 1;
	vsBindGroupLayoutDescriptor.entries = &vsLayoutEntry;
	m_ffpVertexBindGroupLayout = wgpuDeviceCreateBindGroupLayout(m_context.device(), &vsBindGroupLayoutDescriptor);
	if (!m_ffpVertexBindGroupLayout)
	{
		destroyDevice();
		return false;
	}

	std::array<WGPUBindGroupLayout, 2> ffpLayouts = { m_bindGroupLayout, m_ffpVertexBindGroupLayout };
	WGPUPipelineLayoutDescriptor ffpPipelineLayoutDescriptor = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
	ffpPipelineLayoutDescriptor.bindGroupLayoutCount = ffpLayouts.size();
	ffpPipelineLayoutDescriptor.bindGroupLayouts = ffpLayouts.data();
	m_ffpPipelineLayout = wgpuDeviceCreatePipelineLayout(m_context.device(), &ffpPipelineLayoutDescriptor);
	if (!m_ffpPipelineLayout)
	{
		destroyDevice();
		return false;
	}

	WGPUBufferDescriptor dummyVbDescriptor = WGPU_BUFFER_DESCRIPTOR_INIT;
	dummyVbDescriptor.usage = WGPUBufferUsage_Vertex | WGPUBufferUsage_CopyDst;
	dummyVbDescriptor.size = 16;
	m_dummyVertexBuffer = wgpuDeviceCreateBuffer(m_context.device(), &dummyVbDescriptor);
	if (!m_dummyVertexBuffer)
	{
		destroyDevice();
		return false;
	}
	const std::array<uint8_t, 16> zeroDummy = {};
	wgpuQueueWriteBuffer(m_context.queue(), m_dummyVertexBuffer, 0, zeroDummy.data(), zeroDummy.size());

	for (UploadFrame &frame : m_uploadFrames)
	{
		WGPUBufferDescriptor vertexDescriptor = WGPU_BUFFER_DESCRIPTOR_INIT;
		vertexDescriptor.usage = WGPUBufferUsage_Vertex | WGPUBufferUsage_CopyDst;
		vertexDescriptor.size = kVertexUploadCapacity;
		frame.vertexBuffer = wgpuDeviceCreateBuffer(m_context.device(), &vertexDescriptor);

		WGPUBufferDescriptor indexDescriptor = WGPU_BUFFER_DESCRIPTOR_INIT;
		indexDescriptor.usage = WGPUBufferUsage_Index | WGPUBufferUsage_CopyDst;
		indexDescriptor.size = kIndexUploadCapacity;
		frame.indexBuffer = wgpuDeviceCreateBuffer(m_context.device(), &indexDescriptor);

		WGPUBufferDescriptor uniformDescriptor = WGPU_BUFFER_DESCRIPTOR_INIT;
		uniformDescriptor.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
		uniformDescriptor.size = kUniformUploadCapacity;
		frame.uniformBuffer = wgpuDeviceCreateBuffer(m_context.device(), &uniformDescriptor);

		WGPUBufferDescriptor vsUniformDescriptor = WGPU_BUFFER_DESCRIPTOR_INIT;
		vsUniformDescriptor.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
		vsUniformDescriptor.size = kVertexUniformUploadCapacity;
		frame.vertexUniformBuffer = wgpuDeviceCreateBuffer(m_context.device(), &vsUniformDescriptor);

		if (!frame.vertexBuffer || !frame.indexBuffer || !frame.uniformBuffer || !frame.vertexUniformBuffer)
		{
			destroyDevice();
			return false;
		}

		WGPUBindGroupEntry vsEntry = WGPU_BIND_GROUP_ENTRY_INIT;
		vsEntry.binding = 0;
		vsEntry.buffer = frame.vertexUniformBuffer;
		vsEntry.offset = 0;
		vsEntry.size = sizeof(WebGPUVertexUniformBlock);

		WGPUBindGroupDescriptor vsBindGroupDesc = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
		vsBindGroupDesc.layout = m_ffpVertexBindGroupLayout;
		vsBindGroupDesc.entryCount = 1;
		vsBindGroupDesc.entries = &vsEntry;
		frame.vertexUniformBindGroup = wgpuDeviceCreateBindGroup(m_context.device(), &vsBindGroupDesc);
		if (!frame.vertexUniformBindGroup)
		{
			destroyDevice();
			return false;
		}
	}

	WGPUTextureDescriptor whiteDescriptor = WGPU_TEXTURE_DESCRIPTOR_INIT;
	whiteDescriptor.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
	whiteDescriptor.dimension = WGPUTextureDimension_2D;
	whiteDescriptor.size = { 1, 1, 1 };
	whiteDescriptor.format = WGPUTextureFormat_RGBA8Unorm;
	m_whiteTexture = wgpuDeviceCreateTexture(m_context.device(), &whiteDescriptor);
	m_whiteView = m_whiteTexture ? wgpuTextureCreateView(m_whiteTexture, nullptr) : nullptr;
	if (!m_whiteTexture || !m_whiteView)
	{
		destroyDevice();
		return false;
	}

	const std::array<uint8_t, 4> white = { 255, 255, 255, 255 };
	WGPUTexelCopyTextureInfo whiteDestination = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
	whiteDestination.texture = m_whiteTexture;
	whiteDestination.aspect = WGPUTextureAspect_All;
	WGPUTexelCopyBufferLayout whiteLayout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
	whiteLayout.bytesPerRow = 4;
	whiteLayout.rowsPerImage = 1;
	WGPUExtent3D whiteExtent = { 1, 1, 1 };
	wgpuQueueWriteTexture(m_context.queue(), &whiteDestination, white.data(), white.size(), &whiteLayout, &whiteExtent);

	createDepthAndMsaaBuffers();
	if (!m_depthTexture || !m_depthView)
	{
		destroyDevice();
		return false;
	}

	m_defaultSampler = getOrCreateSampler(RHI::GfxSamplerState{});
	if (!m_defaultSampler)
	{
		destroyDevice();
		return false;
	}

	initTimestampQueries();
	m_deviceInitialized = true;
	g_activeWebGPUBackend = this;
	return true;
}

WebGPUBackend::TextureResource *WebGPUBackend::findTexture(RHI::TextureHandle handle)
{
	if (handle == RHI::kInvalidTexture || handle >= m_textureSlots.size() || !m_textureSlots[handle].alive)
	{
		return nullptr;
	}
	return &m_textureSlots[handle].resource;
}

const WebGPUBackend::TextureResource *WebGPUBackend::findTexture(RHI::TextureHandle handle) const
{
	if (handle == RHI::kInvalidTexture || handle >= m_textureSlots.size() || !m_textureSlots[handle].alive)
	{
		return nullptr;
	}
	return &m_textureSlots[handle].resource;
}

WebGPUBackend::BufferResource *WebGPUBackend::findBuffer(RHI::BufferHandle handle)
{
	if (handle == RHI::kInvalidBuffer || handle >= m_bufferSlots.size() || !m_bufferSlots[handle].alive)
	{
		return nullptr;
	}
	return &m_bufferSlots[handle].resource;
}

const WebGPUBackend::BufferResource *WebGPUBackend::findBuffer(RHI::BufferHandle handle) const
{
	if (handle == RHI::kInvalidBuffer || handle >= m_bufferSlots.size() || !m_bufferSlots[handle].alive)
	{
		return nullptr;
	}
	return &m_bufferSlots[handle].resource;
}

void WebGPUBackend::resetPassStateCache()
{
	m_boundPipeline = nullptr;
	m_boundStencilRef = UINT32_MAX;
	m_boundBindGroup0 = nullptr;
	m_boundBindGroup0Offset = UINT32_MAX;
	m_boundBindGroup1 = nullptr;
	m_boundBindGroup1Offset = UINT32_MAX;
	m_boundVb0 = nullptr;
	m_boundVb0Offset = UINT64_MAX;
	m_boundVb0Size = UINT64_MAX;
	m_boundDummyVb1 = false;
	m_boundIb = nullptr;
	m_boundIbFormat = WGPUIndexFormat_Undefined;
	m_boundIbOffset = UINT64_MAX;
	m_boundIbSize = UINT64_MAX;
}

void WebGPUBackend::destroyDevice()
{
	if (g_activeWebGPUBackend == this)
	{
		g_activeWebGPUBackend = nullptr;
	}
	releaseTimestampQueries();
	releaseFrame();

	for (TextureSlot &slot : m_textureSlots)
	{
		if (!slot.alive)
		{
			continue;
		}
		for (const auto &[mip, view] : slot.resource.renderViews)
		{
			(void)mip;
			if (view) wgpuTextureViewRelease(view);
		}
		if (slot.resource.sampledView) wgpuTextureViewRelease(slot.resource.sampledView);
		if (slot.resource.texture) wgpuTextureRelease(slot.resource.texture);
		slot.alive = false;
	}
	m_textureSlots.clear();
	m_freeTextureSlots.clear();

	for (const auto &[key, pipelineObject] : m_pipelines)
	{
		(void)key;
		wgpuRenderPipelineRelease(pipelineObject);
	}
	m_pipelines.clear();

	for (const auto &[key, pipelineObject] : m_ffpPipelines)
	{
		(void)key;
		wgpuRenderPipelineRelease(pipelineObject);
	}
	m_ffpPipelines.clear();

	for (BufferSlot &slot : m_bufferSlots)
	{
		if (!slot.alive)
		{
			continue;
		}
		if (slot.resource.buffer) wgpuBufferRelease(slot.resource.buffer);
		slot.alive = false;
	}
	m_bufferSlots.clear();
	m_freeBufferSlots.clear();

	for (const RetiredBuffer &pooled : m_freeVertexBuffers)
	{
		if (pooled.buffer) wgpuBufferRelease(pooled.buffer);
	}
	m_freeVertexBuffers.clear();
	for (const RetiredBuffer &pooled : m_freeIndexBuffers)
	{
		if (pooled.buffer) wgpuBufferRelease(pooled.buffer);
	}
	m_freeIndexBuffers.clear();

	releaseDepthAndMsaaBuffers();

	if (m_whiteView)
	{
		wgpuTextureViewRelease(m_whiteView);
		m_whiteView = nullptr;
	}
	if (m_whiteTexture)
	{
		wgpuTextureRelease(m_whiteTexture);
		m_whiteTexture = nullptr;
	}
	m_defaultSampler = nullptr;
	for (const auto &[key, samplerObject] : m_samplers)
	{
		(void)key;
		wgpuSamplerRelease(samplerObject);
	}
	m_samplers.clear();

	for (UploadFrame &frame : m_uploadFrames)
	{
		releaseUploadFrame(frame);
	}

	if (m_dummyVertexBuffer)
	{
		wgpuBufferRelease(m_dummyVertexBuffer);
		m_dummyVertexBuffer = nullptr;
	}
	if (m_ffpPipelineLayout)
	{
		wgpuPipelineLayoutRelease(m_ffpPipelineLayout);
		m_ffpPipelineLayout = nullptr;
	}
	if (m_ffpVertexBindGroupLayout)
	{
		wgpuBindGroupLayoutRelease(m_ffpVertexBindGroupLayout);
		m_ffpVertexBindGroupLayout = nullptr;
	}
	if (m_ffpShader)
	{
		wgpuShaderModuleRelease(m_ffpShader);
		m_ffpShader = nullptr;
	}
	if (m_pipelineLayout)
	{
		wgpuPipelineLayoutRelease(m_pipelineLayout);
		m_pipelineLayout = nullptr;
	}
	if (m_bindGroupLayout)
	{
		wgpuBindGroupLayoutRelease(m_bindGroupLayout);
		m_bindGroupLayout = nullptr;
	}
	if (m_shader)
	{
		wgpuShaderModuleRelease(m_shader);
		m_shader = nullptr;
	}

	m_activeUploadFrame = 0;
	m_nextUploadFrame = 0;
	m_deviceInitialized = false;
}

bool WebGPUBackend::resetDevice(const RHI::GfxSwapchainDesc &desc)
{
	releaseFrame();
	m_swapchain = desc;
	if (!m_swapchain.width) m_swapchain.width = m_context.width() ? m_context.width() : kDefaultWidth;
	if (!m_swapchain.height) m_swapchain.height = m_context.height() ? m_context.height() : kDefaultHeight;
	// GeneralsX @port Codex 04/08/2026 Keep the WebGPU surface and viewport aligned with Direct3D reset dimensions.
	if (!m_context.resize(m_swapchain.width, m_swapchain.height))
	{
		return false;
	}
	createDepthAndMsaaBuffers();
	return m_depthTexture && m_depthView;
}

bool WebGPUBackend::canSubmitFrame() const
{
	return !m_uploadFrames[m_nextUploadFrame].busy->load(std::memory_order_acquire);
}

bool WebGPUBackend::canActiveDeviceSubmitFrame()
{
	return !g_activeWebGPUBackend || g_activeWebGPUBackend->canSubmitFrame();
}

void WebGPUBackend::releaseDepthAndMsaaBuffers()
{
	if (m_multisampleView)
	{
		wgpuTextureViewRelease(m_multisampleView);
		m_multisampleView = nullptr;
	}
	if (m_multisampleTexture)
	{
		wgpuTextureRelease(m_multisampleTexture);
		m_multisampleTexture = nullptr;
	}
	if (m_depthView)
	{
		wgpuTextureViewRelease(m_depthView);
		m_depthView = nullptr;
	}
	if (m_depthTexture)
	{
		wgpuTextureRelease(m_depthTexture);
		m_depthTexture = nullptr;
	}
}

void WebGPUBackend::createDepthAndMsaaBuffers()
{
	releaseDepthAndMsaaBuffers();
	const uint32_t sampleCount = m_swapchain.sampleCount > 1U ? 4U : 1U;
	if (sampleCount > 1U)
	{
		WGPUTextureDescriptor colorDescriptor = WGPU_TEXTURE_DESCRIPTOR_INIT;
		colorDescriptor.usage = WGPUTextureUsage_RenderAttachment;
		colorDescriptor.dimension = WGPUTextureDimension_2D;
		colorDescriptor.size = { m_swapchain.width, m_swapchain.height, 1 };
		colorDescriptor.format = m_context.surfaceFormat();
		colorDescriptor.sampleCount = sampleCount;
		m_multisampleTexture = wgpuDeviceCreateTexture(m_context.device(), &colorDescriptor);
		m_multisampleView = m_multisampleTexture ? wgpuTextureCreateView(m_multisampleTexture, nullptr) : nullptr;
	}
	WGPUTextureDescriptor descriptor = WGPU_TEXTURE_DESCRIPTOR_INIT;
	descriptor.usage = WGPUTextureUsage_RenderAttachment;
	descriptor.dimension = WGPUTextureDimension_2D;
	descriptor.size = { m_swapchain.width, m_swapchain.height, 1 };
	descriptor.format = WGPUTextureFormat_Depth24PlusStencil8;
	descriptor.sampleCount = sampleCount;
	m_depthTexture = wgpuDeviceCreateTexture(m_context.device(), &descriptor);
	m_depthView = m_depthTexture ? wgpuTextureCreateView(m_depthTexture, nullptr) : nullptr;
}

void WebGPUBackend::releaseUploadFrame(UploadFrame &frame)
{
	for (const auto &[key, group] : frame.bindGroups)
	{
		(void)key;
		wgpuBindGroupRelease(group);
	}
	frame.bindGroups.clear();
	for (const RetiredBuffer &retired : frame.retiredBuffers)
	{
		if (retired.buffer) wgpuBufferRelease(retired.buffer);
	}
	frame.retiredBuffers.clear();
	frame.vertices.clear();
	frame.indices.clear();
	frame.uniforms.clear();
	frame.vertexUniforms.clear();
	frame.hasLastVertexUniform = false;
	frame.lastVertexUniformVersion = 0u;
	frame.hasLastCombiner = false;
	frame.lastCombinerVersion = 0u;
	frame.lastCombinerOffset = 0u;
	frame.lastBindingKey = {};
	frame.lastBindGroup = nullptr;
	if (frame.vertexUniformBindGroup)
	{
		wgpuBindGroupRelease(frame.vertexUniformBindGroup);
		frame.vertexUniformBindGroup = nullptr;
	}
	if (frame.vertexUniformBuffer)
	{
		wgpuBufferRelease(frame.vertexUniformBuffer);
		frame.vertexUniformBuffer = nullptr;
	}
	if (frame.indexBuffer)
	{
		wgpuBufferRelease(frame.indexBuffer);
		frame.indexBuffer = nullptr;
	}
	if (frame.uniformBuffer)
	{
		wgpuBufferRelease(frame.uniformBuffer);
		frame.uniformBuffer = nullptr;
	}
	if (frame.vertexBuffer)
	{
		wgpuBufferRelease(frame.vertexBuffer);
		frame.vertexBuffer = nullptr;
	}
	if (frame.instanceBuffer)
	{
		wgpuBufferRelease(frame.instanceBuffer);
		frame.instanceBuffer = nullptr;
		frame.instanceCapacity = 0u;
		frame.instanceOffset = 0u;
	}
}

bool WebGPUBackend::prepareUploadFrame()
{
	constexpr size_t kMaxPooledDynamicBuffers = 64u;
	UploadFrame &frame = m_uploadFrames[m_nextUploadFrame];
	if (frame.busy->load(std::memory_order_acquire))
	{
		return false;
	}
	for (const auto &[key, group] : frame.bindGroups)
	{
		(void)key;
		wgpuBindGroupRelease(group);
	}
	frame.bindGroups.clear();
	for (const RetiredBuffer &retired : frame.retiredBuffers)
	{
		if (!retired.buffer)
		{
			continue;
		}
		std::vector<RetiredBuffer> &pool = retired.isIndex ? m_freeIndexBuffers : m_freeVertexBuffers;
		if (pool.size() < kMaxPooledDynamicBuffers)
		{
			pool.push_back(retired);
		}
		else
		{
			wgpuBufferRelease(retired.buffer);
		}
	}
	frame.retiredBuffers.clear();
	frame.vertices.clear();
	frame.indices.clear();
	frame.uniforms.clear();
	frame.vertexUniforms.clear();
	frame.hasLastVertexUniform = false;
	frame.lastVertexUniformVersion = 0u;
	frame.hasLastCombiner = false;
	frame.lastCombinerVersion = 0u;
	frame.lastCombinerOffset = 0u;
	frame.lastBindingKey = {};
	frame.lastBindGroup = nullptr;
	frame.instanceOffset = 0u;
	m_activeUploadFrame = m_nextUploadFrame;
	return true;
}

RHI::TextureHandle WebGPUBackend::createTexture(const RHI::GfxTextureDesc &desc)
{
	if (!m_deviceInitialized || !m_context.device() || !desc.width || !desc.height)
	{
		return RHI::kInvalidTexture;
	}
	const WGPUTextureFormat wgpuFormat = toWGPUTextureFormat(desc.format);
	if (wgpuFormat == WGPUTextureFormat_Undefined)
	{
		return RHI::kInvalidTexture;
	}

	const bool isDepth = (desc.usage & RHI::GfxTextureUsage_DepthStencil) != 0 || desc.format == RHI::GfxPixelFormat::Depth24Stencil8;
	WGPUTextureDescriptor descriptor = WGPU_TEXTURE_DESCRIPTOR_INIT;
	descriptor.dimension = WGPUTextureDimension_2D;
	descriptor.size = { desc.width, desc.height, 1 };
	descriptor.format = wgpuFormat;
	descriptor.mipLevelCount = std::max(1U, desc.mipLevels);
	descriptor.sampleCount = 1;

	if (isDepth)
	{
		descriptor.usage = WGPUTextureUsage_RenderAttachment;
		if (desc.usage & RHI::GfxTextureUsage_Sampled)
		{
			descriptor.usage |= WGPUTextureUsage_TextureBinding;
		}
	}
	else
	{
		descriptor.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
		if (desc.usage & RHI::GfxTextureUsage_RenderTarget)
		{
			descriptor.usage |= WGPUTextureUsage_RenderAttachment;
		}
	}

	WGPUTexture gpuTex = wgpuDeviceCreateTexture(m_context.device(), &descriptor);
	if (!gpuTex)
	{
		return RHI::kInvalidTexture;
	}

	WGPUTextureView sampledView = nullptr;
	if (desc.usage & RHI::GfxTextureUsage_Sampled)
	{
		if (isDepth)
		{
			WGPUTextureViewDescriptor viewDesc = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
			viewDesc.format = WGPUTextureFormat_Depth24PlusStencil8;
			viewDesc.dimension = WGPUTextureViewDimension_2D;
			viewDesc.baseMipLevel = 0;
			viewDesc.mipLevelCount = descriptor.mipLevelCount;
			viewDesc.baseArrayLayer = 0;
			viewDesc.arrayLayerCount = 1;
			viewDesc.aspect = WGPUTextureAspect_DepthOnly;
			sampledView = wgpuTextureCreateView(gpuTex, &viewDesc);
		}
		else
		{
			sampledView = wgpuTextureCreateView(gpuTex, nullptr);
		}
		if (!sampledView)
		{
			wgpuTextureRelease(gpuTex);
			return RHI::kInvalidTexture;
		}
	}

	TextureResource resource;
	resource.desc = desc;
	resource.desc.mipLevels = descriptor.mipLevelCount;
	resource.texture = gpuTex;
	resource.sampledView = sampledView;
	if (m_textureSlots.empty())
	{
		m_textureSlots.emplace_back();
	}
	RHI::TextureHandle handle = RHI::kInvalidTexture;
	if (!m_freeTextureSlots.empty())
	{
		handle = m_freeTextureSlots.back();
		m_freeTextureSlots.pop_back();
	}
	else
	{
		handle = static_cast<RHI::TextureHandle>(m_textureSlots.size());
		m_textureSlots.emplace_back();
	}
	m_textureSlots[handle].alive = true;
	m_textureSlots[handle].resource = std::move(resource);
	return handle;
}

void WebGPUBackend::destroyTexture(RHI::TextureHandle handle)
{
	TextureResource *res = findTexture(handle);
	if (!res)
	{
		return;
	}
	for (const auto &[mip, view] : res->renderViews)
	{
		(void)mip;
		if (view) wgpuTextureViewRelease(view);
	}
	if (res->sampledView) wgpuTextureViewRelease(res->sampledView);
	if (res->texture) wgpuTextureRelease(res->texture);
	*res = TextureResource{};
	m_textureSlots[handle].alive = false;
	m_freeTextureSlots.push_back(handle);
}

bool WebGPUBackend::uploadTextureMip(
	RHI::TextureHandle handle,
	uint32_t mipLevel,
	uint32_t width,
	uint32_t height,
	const uint8_t *data,
	uint32_t rowPitch,
	uint32_t rowCount)
{
	TextureResource *res = findTexture(handle);
	if (!res || !res->texture || !data || !width || !height || !rowCount)
	{
		return false;
	}
	const uint32_t paddedRowBytes = (rowPitch + 255U) & ~255U;
	std::vector<uint8_t> padded(static_cast<size_t>(paddedRowBytes) * rowCount);
	for (uint32_t y = 0; y < rowCount; ++y)
	{
		std::memcpy(
			padded.data() + static_cast<size_t>(y) * paddedRowBytes,
			data + static_cast<size_t>(y) * rowPitch,
			rowPitch);
	}

	const bool isCompressed =
		res->desc.format == RHI::GfxPixelFormat::BC1RGBAUnorm ||
		res->desc.format == RHI::GfxPixelFormat::BC2RGBAUnorm ||
		res->desc.format == RHI::GfxPixelFormat::BC3RGBAUnorm;
	const uint32_t copyWidth = isCompressed ? ((width + 3U) & ~3U) : width;
	const uint32_t copyHeight = isCompressed ? ((height + 3U) & ~3U) : height;

	WGPUTexelCopyTextureInfo destination = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
	destination.texture = res->texture;
	destination.mipLevel = mipLevel;
	destination.aspect = WGPUTextureAspect_All;
	WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
	layout.bytesPerRow = paddedRowBytes;
	layout.rowsPerImage = rowCount;
	WGPUExtent3D extent = { copyWidth, copyHeight, 1 };
	wgpuQueueWriteTexture(m_context.queue(), &destination, padded.data(), padded.size(), &layout, &extent);
	return true;
}

WGPUTextureView WebGPUBackend::getOrCreateRenderView(RHI::TextureHandle handle, uint32_t mipLevel)
{
	TextureResource *res = findTexture(handle);
	if (!res || !res->texture || mipLevel >= res->desc.mipLevels)
	{
		return nullptr;
	}
	auto existing = res->renderViews.find(mipLevel);
	if (existing != res->renderViews.end())
	{
		return existing->second;
	}
	WGPUTextureViewDescriptor descriptor = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
	descriptor.format = toWGPUTextureFormat(res->desc.format);
	descriptor.dimension = WGPUTextureViewDimension_2D;
	descriptor.baseMipLevel = mipLevel;
	descriptor.mipLevelCount = 1;
	descriptor.baseArrayLayer = 0;
	descriptor.arrayLayerCount = 1;
	descriptor.aspect = WGPUTextureAspect_All;
	WGPUTextureView view = wgpuTextureCreateView(res->texture, &descriptor);
	if (view)
	{
		res->renderViews.emplace(mipLevel, view);
	}
	return view;
}

bool WebGPUBackend::beginPass(
	const RHI::GfxRenderTargetBinding &target,
	const RHI::GfxViewport &viewport,
	const RHI::GfxClearParams &clear)
{
	if (!m_deviceInitialized)
	{
		return false;
	}
	if (clear.flags != RHI::GfxClear_None && m_pass)
	{
		endPass();
	}
	if (!m_surfaceTexture.texture)
	{
		if (!prepareUploadFrame())
		{
			return false;
		}
		m_surfaceTexture = WGPU_SURFACE_TEXTURE_INIT;
		wgpuSurfaceGetCurrentTexture(m_context.surface(), &m_surfaceTexture);
		if (m_surfaceTexture.status != WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal &&
			m_surfaceTexture.status != WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal)
		{
			return false;
		}
		m_surfaceView = wgpuTextureCreateView(m_surfaceTexture.texture, nullptr);
		m_encoder = wgpuDeviceCreateCommandEncoder(m_context.device(), nullptr);
		m_frameLoaded = false;
		m_timestampBegunThisFrame = false;
		m_timestampCopyQueued = false;
	}
	if (m_pass)
	{
		return true;
	}

	const bool customColorTarget = target.colorTexture != RHI::kInvalidTexture;
	const uint32_t sampleCount = (!customColorTarget && m_swapchain.sampleCount > 1U) ? 4U : 1U;
	WGPUTextureView colorView = customColorTarget
		? getOrCreateRenderView(target.colorTexture, target.colorMipLevel)
		: (sampleCount > 1U ? m_multisampleView : m_surfaceView);

	WGPUTextureView depthView = nullptr;
	if (customColorTarget)
	{
		if (target.depthTexture != RHI::kInvalidTexture)
		{
			depthView = getOrCreateRenderView(target.depthTexture, target.depthMipLevel);
		}
		else if (target.useDefaultDepth)
		{
			depthView = m_depthView;
		}
	}
	else
	{
		depthView = target.depthTexture != RHI::kInvalidTexture
			? getOrCreateRenderView(target.depthTexture, target.depthMipLevel)
			: m_depthView;
	}

	if (!colorView || ((target.useDefaultDepth || target.depthTexture != RHI::kInvalidTexture) && !depthView && !customColorTarget))
	{
		return false;
	}

	WGPUTextureFormat customColorFormat = WGPUTextureFormat_RGBA8Unorm;
	if (customColorTarget)
	{
		const TextureResource *texRes = findTexture(target.colorTexture);
		if (texRes)
		{
			const WGPUTextureFormat fmt = toWGPUTextureFormat(texRes->desc.format);
			if (fmt != WGPUTextureFormat_Undefined)
			{
				customColorFormat = fmt;
			}
		}
	}
	m_activeColorFormat = customColorTarget ? customColorFormat : m_context.surfaceFormat();
	m_activeHasDepth = depthView != nullptr;
	m_activeSampleCount = sampleCount;
	if (customColorTarget)
	{
		const TextureResource *texRes = findTexture(target.colorTexture);
		m_activeTargetWidth = texRes ? (std::max)(1u, texRes->desc.width >> target.colorMipLevel) : m_swapchain.width;
		m_activeTargetHeight = texRes ? (std::max)(1u, texRes->desc.height >> target.colorMipLevel) : m_swapchain.height;
	}
	else
	{
		m_activeTargetWidth = m_swapchain.width ? m_swapchain.width : m_context.width();
		m_activeTargetHeight = m_swapchain.height ? m_swapchain.height : m_context.height();
	}

	const bool mustClearColor = !m_frameLoaded || (clear.flags & RHI::GfxClear_Color) != 0;
	const bool mustClearDepth = !m_frameLoaded || (clear.flags & RHI::GfxClear_Depth) != 0;
	const bool mustClearStencil = !m_frameLoaded || (clear.flags & RHI::GfxClear_Stencil) != 0;

	WGPURenderPassColorAttachment colorAttachment = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
	colorAttachment.view = colorView;
	colorAttachment.resolveTarget = (!customColorTarget && sampleCount > 1U) ? m_surfaceView : nullptr;
	colorAttachment.loadOp = mustClearColor ? WGPULoadOp_Clear : WGPULoadOp_Load;
	colorAttachment.storeOp = WGPUStoreOp_Store;
	colorAttachment.clearValue = { clear.color[0], clear.color[1], clear.color[2], clear.color[3] };

	WGPURenderPassDepthStencilAttachment depthAttachment = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
	depthAttachment.view = depthView;
	depthAttachment.depthLoadOp = mustClearDepth ? WGPULoadOp_Clear : WGPULoadOp_Load;
	depthAttachment.depthStoreOp = WGPUStoreOp_Store;
	depthAttachment.depthClearValue = clear.depth;
	depthAttachment.depthReadOnly = WGPU_FALSE;
	depthAttachment.stencilLoadOp = mustClearStencil ? WGPULoadOp_Clear : WGPULoadOp_Load;
	depthAttachment.stencilStoreOp = WGPUStoreOp_Store;
	depthAttachment.stencilClearValue = clear.stencil;

	WGPURenderPassDescriptor passDescriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
	passDescriptor.colorAttachmentCount = 1;
	passDescriptor.colorAttachments = &colorAttachment;
	passDescriptor.depthStencilAttachment = depthView ? &depthAttachment : nullptr;
	WGPUPassTimestampWrites timestampWrites = WGPU_PASS_TIMESTAMP_WRITES_INIT;
	if (m_timestampQueryEnabled && m_timestampQuerySet)
	{
		timestampWrites.querySet = m_timestampQuerySet;
		timestampWrites.beginningOfPassWriteIndex = m_timestampBegunThisFrame ? WGPU_QUERY_SET_INDEX_UNDEFINED : 0u;
		timestampWrites.endOfPassWriteIndex = 1u;
		passDescriptor.timestampWrites = &timestampWrites;
		m_timestampBegunThisFrame = true;
	}
	m_pass = wgpuCommandEncoderBeginRenderPass(m_encoder, &passDescriptor);
	if (!m_pass)
	{
		return false;
	}
	resetPassStateCache();
	applyViewportAndScissor(viewport);
	m_frameLoaded = true;
	return true;
}

void WebGPUBackend::applyViewportAndScissor(const RHI::GfxViewport &viewport)
{
	if (!m_pass)
	{
		return;
	}
	wgpuRenderPassEncoderSetViewport(
		m_pass,
		static_cast<float>(viewport.x),
		static_cast<float>(viewport.y),
		static_cast<float>(viewport.width),
		static_cast<float>(viewport.height),
		viewport.minZ,
		viewport.maxZ);
	if (m_activeTargetWidth > 0u && m_activeTargetHeight > 0u)
	{
		const uint32_t sx = (std::min)(viewport.x, m_activeTargetWidth - 1u);
		const uint32_t sy = (std::min)(viewport.y, m_activeTargetHeight - 1u);
		const uint32_t maxW = m_activeTargetWidth - sx;
		const uint32_t maxH = m_activeTargetHeight - sy;
		const uint32_t sw = std::clamp(viewport.width, 1u, maxW);
		const uint32_t sh = std::clamp(viewport.height, 1u, maxH);
		wgpuRenderPassEncoderSetScissorRect(m_pass, sx, sy, sw, sh);
	}
}

void WebGPUBackend::initTimestampQueries()
{
	releaseTimestampQueries();
	WGPUDevice device = m_context.device();
	if (!device || !wgpuDeviceHasFeature(device, WGPUFeatureName_TimestampQuery))
	{
		return;
	}
	m_timestampState = std::make_shared<TimestampReadbackState>();
	WGPUQuerySetDescriptor qDesc = WGPU_QUERY_SET_DESCRIPTOR_INIT;
	qDesc.type = WGPUQueryType_Timestamp;
	qDesc.count = 2u;
	m_timestampQuerySet = wgpuDeviceCreateQuerySet(device, &qDesc);
	if (!m_timestampQuerySet)
	{
		return;
	}
	WGPUBufferDescriptor resolveDesc = WGPU_BUFFER_DESCRIPTOR_INIT;
	resolveDesc.size = sizeof(uint64_t) * 2u;
	resolveDesc.usage = WGPUBufferUsage_QueryResolve | WGPUBufferUsage_CopySrc;
	m_timestampResolveBuffer = wgpuDeviceCreateBuffer(device, &resolveDesc);

	WGPUBufferDescriptor readDesc = WGPU_BUFFER_DESCRIPTOR_INIT;
	readDesc.size = sizeof(uint64_t) * 2u;
	readDesc.usage = WGPUBufferUsage_CopyDst | WGPUBufferUsage_MapRead;
	m_timestampState->readbackBuffer = wgpuDeviceCreateBuffer(device, &readDesc);

	if (!m_timestampResolveBuffer || !m_timestampState->readbackBuffer)
	{
		releaseTimestampQueries();
		return;
	}
	m_timestampQueryEnabled = true;
}

void WebGPUBackend::releaseTimestampQueries()
{
	m_timestampQueryEnabled = false;
	m_timestampBegunThisFrame = false;
	m_timestampCopyQueued = false;
	if (m_timestampState)
	{
		m_timestampState->destroyed.store(true, std::memory_order_release);
		if (m_timestampState->readbackBuffer)
		{
			wgpuBufferRelease(m_timestampState->readbackBuffer);
			m_timestampState->readbackBuffer = nullptr;
		}
		{
			std::lock_guard<std::mutex> lock(m_timestampState->sampleMutex);
			m_timestampState->lastGpuFrameTimeNs = 0u;
			m_timestampState->lastGpuFrameSeq = 0u;
		}
	}
	if (m_timestampResolveBuffer)
	{
		wgpuBufferRelease(m_timestampResolveBuffer);
		m_timestampResolveBuffer = nullptr;
	}
	if (m_timestampQuerySet)
	{
		wgpuQuerySetRelease(m_timestampQuerySet);
		m_timestampQuerySet = nullptr;
	}
}

void WebGPUBackend::endPass()
{
	if (!m_pass)
	{
		return;
	}
	wgpuRenderPassEncoderEnd(m_pass);
	wgpuRenderPassEncoderRelease(m_pass);
	m_pass = nullptr;
	resetPassStateCache();
}

void WebGPUBackend::setViewport(const RHI::GfxViewport &viewport)
{
	applyViewportAndScissor(viewport);
}

void WebGPUBackend::releaseFrame()
{
	endPass();
	if (m_encoder)
	{
		wgpuCommandEncoderRelease(m_encoder);
		m_encoder = nullptr;
	}
	if (m_surfaceView)
	{
		wgpuTextureViewRelease(m_surfaceView);
		m_surfaceView = nullptr;
	}
	if (m_surfaceTexture.texture)
	{
		wgpuTextureRelease(m_surfaceTexture.texture);
		m_surfaceTexture = WGPU_SURFACE_TEXTURE_INIT;
	}
	m_frameLoaded = false;
}

WGPUSampler WebGPUBackend::getOrCreateSampler(const RHI::GfxSamplerState &state)
{
	const uint64_t key = static_cast<uint64_t>(state.addressU) |
		(static_cast<uint64_t>(state.addressV) << 3) |
		(static_cast<uint64_t>(state.magFilter) << 6) |
		(static_cast<uint64_t>(state.minFilter) << 8) |
		(static_cast<uint64_t>(state.mipFilter) << 10) |
		(static_cast<uint64_t>(state.mipDisable) << 12) |
		(static_cast<uint64_t>(state.anisotropic) << 13) |
		(static_cast<uint64_t>(state.maxMipLevel & 15U) << 14) |
		(static_cast<uint64_t>(state.maxAnisotropy & 31U) << 18);
	const auto existing = m_samplers.find(key);
	if (existing != m_samplers.end())
	{
		return existing->second;
	}

	WGPUSamplerDescriptor descriptor = WGPU_SAMPLER_DESCRIPTOR_INIT;
	descriptor.addressModeU = toWGPUAddressMode(state.addressU);
	descriptor.addressModeV = toWGPUAddressMode(state.addressV);
	descriptor.addressModeW = WGPUAddressMode_Repeat;
	descriptor.magFilter = state.anisotropic ? WGPUFilterMode_Linear : toWGPUFilterMode(state.magFilter);
	descriptor.minFilter = state.anisotropic ? WGPUFilterMode_Linear : toWGPUFilterMode(state.minFilter);
	descriptor.mipmapFilter = state.anisotropic
		? WGPUMipmapFilterMode_Linear
		: (state.mipFilter == RHI::GfxFilterMode::Linear ? WGPUMipmapFilterMode_Linear : WGPUMipmapFilterMode_Nearest);
	descriptor.lodMinClamp = static_cast<float>(state.maxMipLevel);
	descriptor.lodMaxClamp = state.mipDisable ? static_cast<float>(state.maxMipLevel) : 32.0f;
	descriptor.maxAnisotropy = state.anisotropic ? state.maxAnisotropy : 1U;
	WGPUSampler created = wgpuDeviceCreateSampler(m_context.device(), &descriptor);
	if (created)
	{
		m_samplers.emplace(key, created);
	}
	return created;
}

WGPURenderPipeline WebGPUBackend::getOrCreatePipeline(const RHI::GfxPipelineState &state, uint8_t combinerVariant)
{
	WGPUPrimitiveTopology topology = WGPUPrimitiveTopology_TriangleList;
	switch (state.topology)
	{
		case RHI::GfxPrimitiveTopology::PointList:     topology = WGPUPrimitiveTopology_PointList; break;
		case RHI::GfxPrimitiveTopology::LineList:      topology = WGPUPrimitiveTopology_LineList; break;
		case RHI::GfxPrimitiveTopology::LineStrip:     topology = WGPUPrimitiveTopology_LineStrip; break;
		case RHI::GfxPrimitiveTopology::TriangleStrip: topology = WGPUPrimitiveTopology_TriangleStrip; break;
		case RHI::GfxPrimitiveTopology::TriangleList:
		default:                                       topology = WGPUPrimitiveTopology_TriangleList; break;
	}
	uint64_t key = hashWebGpuPipelineState(state);
	key = hashFnv1a64(&m_activeColorFormat, sizeof(m_activeColorFormat), key);
	key = hashFnv1a64(&m_activeHasDepth, sizeof(m_activeHasDepth), key);
	key = hashFnv1a64(&m_activeSampleCount, sizeof(m_activeSampleCount), key);
	key = hashFnv1a64(&combinerVariant, sizeof(combinerVariant), key);
	const auto existing = m_pipelines.find(key);
	if (existing != m_pipelines.end())
	{
		return existing->second;
	}

	std::array<WGPUVertexAttribute, 7> attributes = {
		WGPU_VERTEX_ATTRIBUTE_INIT,
		WGPU_VERTEX_ATTRIBUTE_INIT,
		WGPU_VERTEX_ATTRIBUTE_INIT,
		WGPU_VERTEX_ATTRIBUTE_INIT,
		WGPU_VERTEX_ATTRIBUTE_INIT,
		WGPU_VERTEX_ATTRIBUTE_INIT,
		WGPU_VERTEX_ATTRIBUTE_INIT,
	};
	attributes[0].format = WGPUVertexFormat_Float32x4;
	attributes[0].offset = offsetof(RHI::GfxCanonicalVertex, position);
	attributes[0].shaderLocation = 0;
	attributes[1].format = WGPUVertexFormat_Float32x4;
	attributes[1].offset = offsetof(RHI::GfxCanonicalVertex, color);
	attributes[1].shaderLocation = 1;
	attributes[2].format = WGPUVertexFormat_Float32x2;
	attributes[2].offset = offsetof(RHI::GfxCanonicalVertex, uv);
	attributes[2].shaderLocation = 2;
	attributes[3].format = WGPUVertexFormat_Float32x2;
	attributes[3].offset = offsetof(RHI::GfxCanonicalVertex, uv) + sizeof(float) * 2;
	attributes[3].shaderLocation = 3;
	attributes[4].format = WGPUVertexFormat_Float32x2;
	attributes[4].offset = offsetof(RHI::GfxCanonicalVertex, uv) + sizeof(float) * 4;
	attributes[4].shaderLocation = 4;
	attributes[5].format = WGPUVertexFormat_Float32x2;
	attributes[5].offset = offsetof(RHI::GfxCanonicalVertex, uv) + sizeof(float) * 6;
	attributes[5].shaderLocation = 5;
	attributes[6].format = WGPUVertexFormat_Float32;
	attributes[6].offset = offsetof(RHI::GfxCanonicalVertex, fog);
	attributes[6].shaderLocation = 6;

	WGPUVertexBufferLayout vertexLayout = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
	vertexLayout.stepMode = WGPUVertexStepMode_Vertex;
	vertexLayout.arrayStride = sizeof(RHI::GfxCanonicalVertex);
	vertexLayout.attributeCount = attributes.size();
	vertexLayout.attributes = attributes.data();

	WGPUBlendState blend = WGPU_BLEND_STATE_INIT;
	blend.color.operation = toWGPUBlendOp(state.blendOp);
	blend.color.srcFactor = toWGPUBlendFactor(state.srcBlend);
	blend.color.dstFactor = toWGPUBlendFactor(state.dstBlend);
	blend.alpha = blend.color;

	WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
	target.format = m_activeColorFormat;
	target.blend = state.alphaBlendEnable ? &blend : nullptr;
	target.writeMask = WGPUColorWriteMask_None;
	if (state.colorWriteMask & RHI::GfxColorWrite_Red)   target.writeMask |= WGPUColorWriteMask_Red;
	if (state.colorWriteMask & RHI::GfxColorWrite_Green) target.writeMask |= WGPUColorWriteMask_Green;
	if (state.colorWriteMask & RHI::GfxColorWrite_Blue)  target.writeMask |= WGPUColorWriteMask_Blue;
	if (state.colorWriteMask & RHI::GfxColorWrite_Alpha) target.writeMask |= WGPUColorWriteMask_Alpha;

	const char *fsEntry = "fragment_main";
	if (combinerVariant == RHI::kGfxCombinerVariant_FastDiffuse) fsEntry = "fragment_fast_diffuse_main";
	else if (combinerVariant == RHI::kGfxCombinerVariant_FastTex0Mod) fsEntry = "fragment_fast_tex0_mod_main";
	else if (combinerVariant == RHI::kGfxCombinerVariant_NoDiscard) fsEntry = "fragment_no_discard_main";

	WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
	fragment.module = m_shader;
	fragment.entryPoint = makeStringView(fsEntry);
	fragment.targetCount = 1;
	fragment.targets = &target;

	WGPUDepthStencilState depth = WGPU_DEPTH_STENCIL_STATE_INIT;
	depth.format = WGPUTextureFormat_Depth24PlusStencil8;
	depth.depthWriteEnabled = (state.depthTestEnable && state.depthWriteEnable) ? WGPUOptionalBool_True : WGPUOptionalBool_False;
	depth.depthCompare = !state.depthTestEnable
		? WGPUCompareFunction_Always : toWGPUCompareFunction(state.depthFunc);
	depth.stencilFront.compare = state.stencilEnable
		? toWGPUCompareFunction(state.stencilFunc) : WGPUCompareFunction_Always;
	depth.stencilFront.failOp = toWGPUStencilOp(state.stencilFail);
	depth.stencilFront.depthFailOp = toWGPUStencilOp(state.stencilDepthFail);
	depth.stencilFront.passOp = toWGPUStencilOp(state.stencilPass);
	depth.stencilBack = depth.stencilFront;
	depth.stencilReadMask = state.stencilEnable ? (state.stencilReadMask & 0xffU) : 0xffU;
	depth.stencilWriteMask = state.stencilEnable ? (state.stencilWriteMask & 0xffU) : 0U;

	WGPURenderPipelineDescriptor descriptor = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
	descriptor.layout = m_pipelineLayout;
	descriptor.vertex.module = m_shader;
	descriptor.vertex.entryPoint = makeStringView("vertex_main");
	descriptor.vertex.bufferCount = 1;
	descriptor.vertex.buffers = &vertexLayout;
	descriptor.primitive.topology = topology;
	// GeneralsX @port Codex 04/08/2026 Match Direct3D screen-space winding after converting Y-down coordinates to WebGPU NDC.
	descriptor.primitive.frontFace = WGPUFrontFace_CW;
	switch (state.cullMode)
	{
		case RHI::GfxCullMode::Front: descriptor.primitive.cullMode = WGPUCullMode_Front; break;
		case RHI::GfxCullMode::Back:  descriptor.primitive.cullMode = WGPUCullMode_Back; break;
		default:                      descriptor.primitive.cullMode = WGPUCullMode_None; break;
	}
	descriptor.depthStencil = m_activeHasDepth ? &depth : nullptr;
	descriptor.multisample.count = m_activeSampleCount;
	descriptor.multisample.mask = 0xffffffffU;
	descriptor.multisample.alphaToCoverageEnabled = WGPU_FALSE;
	descriptor.fragment = &fragment;

	WGPURenderPipeline created = wgpuDeviceCreateRenderPipeline(m_context.device(), &descriptor);
	if (created)
	{
		m_pipelines.emplace(key, created);
	}
	return created;
}

WebGPUBackend::DrawBindingsResult WebGPUBackend::getOrCreateBindGroup(const RHI::GfxDrawBindings &bindings)
{
	UploadFrame &frame = m_uploadFrames[m_activeUploadFrame];
	std::array<WGPUTextureView, 4> textureViews = {};
	std::array<WGPUSampler, 4> samplers = {};
	for (uint32_t stage = 0; stage < 4U; ++stage)
	{
		textureViews[stage] = m_whiteView;
		if (bindings.textures[stage] != RHI::kInvalidTexture)
		{
			const TextureResource *texRes = findTexture(bindings.textures[stage]);
			if (texRes && texRes->sampledView)
			{
				textureViews[stage] = texRes->sampledView;
			}
			samplers[stage] = getOrCreateSampler(bindings.samplers[stage]);
		}
		else
		{
			samplers[stage] = m_defaultSampler;
		}
		if (!samplers[stage])
		{
			return {};
		}
	}

	std::array<uintptr_t, 8> bindingKey = {};
	for (uint32_t stage = 0; stage < 4U; ++stage)
	{
		bindingKey[stage * 2] = reinterpret_cast<uintptr_t>(samplers[stage]);
		bindingKey[stage * 2 + 1] = reinterpret_cast<uintptr_t>(textureViews[stage]);
	}

	uint32_t uniformOffset = 0u;
	if (frame.hasLastCombiner &&
		bindings.combinerVersion != 0u &&
		bindings.combinerVersion == frame.lastCombinerVersion)
	{
		uniformOffset = frame.lastCombinerOffset;
	}
	else
	{
		const size_t newOffset = (frame.uniforms.size() + kUniformOffsetAlignment - 1) & ~(kUniformOffsetAlignment - 1);
		if (newOffset + sizeof(WebGPUCombinerUniformBlock) > kUniformUploadCapacity)
		{
			return {};
		}
		frame.uniforms.resize(newOffset + sizeof(WebGPUCombinerUniformBlock));
		auto *dstBlock = reinterpret_cast<WebGPUCombinerUniformBlock *>(frame.uniforms.data() + newOffset);
		dstBlock->base = bindings.uniforms;
		std::memcpy(dstBlock->colorArg0, bindings.colorArg0.data(), sizeof(dstBlock->colorArg0));
		std::memcpy(dstBlock->alphaArg0, bindings.alphaArg0.data(), sizeof(dstBlock->alphaArg0));
		uniformOffset = static_cast<uint32_t>(newOffset);
		frame.hasLastCombiner = true;
		frame.lastCombinerVersion = bindings.combinerVersion;
		frame.lastCombinerOffset = uniformOffset;
	}

	if (frame.lastBindGroup && bindingKey == frame.lastBindingKey)
	{
		return { frame.lastBindGroup, uniformOffset };
	}

	const auto existing = frame.bindGroups.find(bindingKey);
	if (existing != frame.bindGroups.end())
	{
		frame.lastBindingKey = bindingKey;
		frame.lastBindGroup = existing->second;
		return { existing->second, uniformOffset };
	}

	std::array<WGPUBindGroupEntry, 9> entries = {
		WGPU_BIND_GROUP_ENTRY_INIT,
		WGPU_BIND_GROUP_ENTRY_INIT,
		WGPU_BIND_GROUP_ENTRY_INIT,
		WGPU_BIND_GROUP_ENTRY_INIT,
		WGPU_BIND_GROUP_ENTRY_INIT,
		WGPU_BIND_GROUP_ENTRY_INIT,
		WGPU_BIND_GROUP_ENTRY_INIT,
		WGPU_BIND_GROUP_ENTRY_INIT,
		WGPU_BIND_GROUP_ENTRY_INIT,
	};
	for (uint32_t stage = 0; stage < 4U; ++stage)
	{
		entries[stage * 2].binding = stage * 2;
		entries[stage * 2].sampler = samplers[stage];
		entries[stage * 2 + 1].binding = stage * 2 + 1;
		entries[stage * 2 + 1].textureView = textureViews[stage];
	}
	entries[8].binding = 8;
	entries[8].buffer = frame.uniformBuffer;
	entries[8].offset = 0;
	entries[8].size = sizeof(WebGPUCombinerUniformBlock);

	WGPUBindGroupDescriptor descriptor = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
	descriptor.layout = m_bindGroupLayout;
	descriptor.entryCount = entries.size();
	descriptor.entries = entries.data();
	WGPUBindGroup group = wgpuDeviceCreateBindGroup(m_context.device(), &descriptor);
	if (group)
	{
		frame.bindGroups.emplace(bindingKey, group);
		frame.lastBindingKey = bindingKey;
		frame.lastBindGroup = group;
	}
	return { group, uniformOffset };
}

bool WebGPUBackend::drawVertices(
	const RHI::GfxPipelineState &pipelineState,
	const RHI::GfxDrawBindings &bindings,
	const RHI::GfxCanonicalVertex *vertices,
	uint32_t vertexCount,
	const uint32_t *indices,
	uint32_t indexCount)
{
	if (!m_pass || !vertices || !vertexCount)
	{
		return false;
	}

	UploadFrame &frame = m_uploadFrames[m_activeUploadFrame];
	const size_t vertexOffset = frame.vertices.size() * sizeof(RHI::GfxCanonicalVertex);
	const size_t vertexBytes = static_cast<size_t>(vertexCount) * sizeof(RHI::GfxCanonicalVertex);
	const size_t indexOffset = frame.indices.size() * sizeof(uint32_t);
	const size_t indexBytes = static_cast<size_t>(indexCount) * sizeof(uint32_t);

	if (vertexOffset + vertexBytes > kVertexUploadCapacity)
	{
		return false;
	}
	if (indices && indexCount && (indexOffset + indexBytes > kIndexUploadCapacity))
	{
		return false;
	}

	frame.vertices.insert(frame.vertices.end(), vertices, vertices + vertexCount);
	if (indices && indexCount)
	{
		frame.indices.insert(frame.indices.end(), indices, indices + indexCount);
	}

	WGPURenderPipeline renderPipeline = getOrCreatePipeline(pipelineState, RHI::selectCombinerVariant(bindings, false, false));
	const DrawBindingsResult resolvedBindings = getOrCreateBindGroup(bindings);
	if (!renderPipeline || !resolvedBindings.group)
	{
		return false;
	}

	if (m_boundPipeline != renderPipeline)
	{
		wgpuRenderPassEncoderSetPipeline(m_pass, renderPipeline);
		m_boundPipeline = renderPipeline;
	}
	const uint32_t stencilRef = pipelineState.stencilRef & 0xffU;
	if (m_boundStencilRef != stencilRef)
	{
		wgpuRenderPassEncoderSetStencilReference(m_pass, stencilRef);
		m_boundStencilRef = stencilRef;
	}
	if (m_boundBindGroup0 != resolvedBindings.group || m_boundBindGroup0Offset != resolvedBindings.uniformOffset)
	{
		wgpuRenderPassEncoderSetBindGroup(m_pass, 0, resolvedBindings.group, 1, &resolvedBindings.uniformOffset);
		m_boundBindGroup0 = resolvedBindings.group;
		m_boundBindGroup0Offset = resolvedBindings.uniformOffset;
	}
	if (m_boundVb0 != frame.vertexBuffer || m_boundVb0Offset != vertexOffset || m_boundVb0Size != vertexBytes)
	{
		wgpuRenderPassEncoderSetVertexBuffer(m_pass, 0, frame.vertexBuffer, vertexOffset, vertexBytes);
		m_boundVb0 = frame.vertexBuffer;
		m_boundVb0Offset = vertexOffset;
		m_boundVb0Size = vertexBytes;
	}
	if (indices && indexCount)
	{
		if (m_boundIb != frame.indexBuffer || m_boundIbFormat != WGPUIndexFormat_Uint32 ||
			m_boundIbOffset != indexOffset || m_boundIbSize != indexBytes)
		{
			wgpuRenderPassEncoderSetIndexBuffer(m_pass, frame.indexBuffer, WGPUIndexFormat_Uint32, indexOffset, indexBytes);
			m_boundIb = frame.indexBuffer;
			m_boundIbFormat = WGPUIndexFormat_Uint32;
			m_boundIbOffset = indexOffset;
			m_boundIbSize = indexBytes;
		}
		wgpuRenderPassEncoderDrawIndexed(m_pass, indexCount, 1, 0, 0, 0);
	}
	else
	{
		wgpuRenderPassEncoderDraw(m_pass, vertexCount, 1, 0, 0);
	}
	return true;
}

RHI::BufferHandle WebGPUBackend::createBuffer(const RHI::GfxBufferDesc &desc)
{
	if (!m_deviceInitialized || !m_context.device() || !desc.sizeBytes)
	{
		return RHI::kInvalidBuffer;
	}
	const size_t alignedSize = (static_cast<size_t>(desc.sizeBytes) + 3u) & ~size_t(3u);
	WGPUBufferDescriptor descriptor = WGPU_BUFFER_DESCRIPTOR_INIT;
	descriptor.usage = WGPUBufferUsage_CopyDst |
		((desc.type == RHI::GfxBufferType::Index) ? WGPUBufferUsage_Index : WGPUBufferUsage_Vertex);
	descriptor.size = alignedSize;
	WGPUBuffer gpuBuffer = wgpuDeviceCreateBuffer(m_context.device(), &descriptor);
	if (!gpuBuffer)
	{
		return RHI::kInvalidBuffer;
	}
	BufferResource resource;
	resource.desc = desc;
	resource.buffer = gpuBuffer;
	resource.sizeBytes = alignedSize;
	if (desc.type == RHI::GfxBufferType::Index)
	{
		resource.cpuShadow.assign(alignedSize, 0u);
	}
	if (m_bufferSlots.empty())
	{
		m_bufferSlots.emplace_back();
	}
	RHI::BufferHandle handle = RHI::kInvalidBuffer;
	if (!m_freeBufferSlots.empty())
	{
		handle = m_freeBufferSlots.back();
		m_freeBufferSlots.pop_back();
	}
	else
	{
		handle = static_cast<RHI::BufferHandle>(m_bufferSlots.size());
		m_bufferSlots.emplace_back();
	}
	m_bufferSlots[handle].alive = true;
	m_bufferSlots[handle].resource = std::move(resource);
	return handle;
}

void WebGPUBackend::destroyBuffer(RHI::BufferHandle handle)
{
	BufferResource *res = findBuffer(handle);
	if (!res)
	{
		return;
	}
	if (res->buffer)
	{
		if (m_surfaceTexture.texture)
		{
			m_uploadFrames[m_activeUploadFrame].retiredBuffers.push_back({
				res->buffer,
				res->sizeBytes,
				res->desc.type == RHI::GfxBufferType::Index,
			});
		}
		else
		{
			wgpuBufferRelease(res->buffer);
		}
	}
	*res = BufferResource{};
	m_bufferSlots[handle].alive = false;
	m_freeBufferSlots.push_back(handle);
}

bool WebGPUBackend::updateBuffer(
	RHI::BufferHandle handle,
	uint32_t offsetBytes,
	const void *data,
	uint32_t sizeBytes,
	RHI::GfxBufferUpdateMode mode)
{
	if (!m_deviceInitialized || !m_context.device() || !m_context.queue() || !data || !sizeBytes)
	{
		return false;
	}
	BufferResource *res = findBuffer(handle);
	if (!res || static_cast<size_t>(offsetBytes) + sizeBytes > res->desc.sizeBytes)
	{
		return false;
	}

	// On Discard re-upload (or full Dynamic overwrite from 0) while the active command buffer may still
	// reference the previous WGPUBuffer, swap in a pooled/fresh buffer and defer releasing the old handle until the frame completes.
	const bool replaceDynamicBuffer =
		(offsetBytes == 0u && res->buffer != nullptr) &&
		(mode == RHI::GfxBufferUpdateMode::Discard ||
		 (res->desc.usage == RHI::GfxBufferUsage::Dynamic &&
		  mode == RHI::GfxBufferUpdateMode::Default &&
		  sizeBytes == res->desc.sizeBytes));
	if (replaceDynamicBuffer)
	{
		const bool isIndex = (res->desc.type == RHI::GfxBufferType::Index);
		WGPUBuffer replacement = nullptr;
		std::vector<RetiredBuffer> &pool = isIndex ? m_freeIndexBuffers : m_freeVertexBuffers;
		for (size_t i = pool.size(); i > 0u; --i)
		{
			if (pool[i - 1u].sizeBytes == res->sizeBytes)
			{
				replacement = pool[i - 1u].buffer;
				pool[i - 1u] = pool.back();
				pool.pop_back();
				break;
			}
		}
		if (!replacement)
		{
			WGPUBufferDescriptor descriptor = WGPU_BUFFER_DESCRIPTOR_INIT;
			descriptor.usage = WGPUBufferUsage_CopyDst |
				(isIndex ? WGPUBufferUsage_Index : WGPUBufferUsage_Vertex);
			descriptor.size = res->sizeBytes;
			replacement = wgpuDeviceCreateBuffer(m_context.device(), &descriptor);
		}
		if (replacement)
		{
			if (m_surfaceTexture.texture)
			{
				m_uploadFrames[m_activeUploadFrame].retiredBuffers.push_back({ res->buffer, res->sizeBytes, isIndex });
			}
			else
			{
				wgpuBufferRelease(res->buffer);
			}
			res->buffer = replacement;
		}
	}

	if (!res->cpuShadow.empty() || (offsetBytes & 3u) != 0u)
	{
		if (res->cpuShadow.empty())
		{
			res->cpuShadow.assign(res->sizeBytes, 0u);
		}
		std::memcpy(res->cpuShadow.data() + offsetBytes, data, sizeBytes);
		const uint32_t alignedOffset = offsetBytes & ~3u;
		const size_t alignedEnd = (std::min)(
			res->sizeBytes,
			(static_cast<size_t>(offsetBytes) + sizeBytes + 3u) & ~size_t(3u));
		wgpuQueueWriteBuffer(
			m_context.queue(),
			res->buffer,
			alignedOffset,
			res->cpuShadow.data() + alignedOffset,
			alignedEnd - alignedOffset);
		return true;
	}
	writeBufferAligned4(m_context.queue(), res->buffer, offsetBytes, data, sizeBytes);
	return true;
}

WGPURenderPipeline WebGPUBackend::getOrCreateFfpPipeline(
	const RHI::GfxPipelineState &state,
	const RHI::GfxVertexLayout &layout,
	uint8_t instancingMode,
	uint8_t combinerVariant)
{
	uint64_t key = hashWebGpuPipelineState(state);
	key = hashFnv1a64(&instancingMode, sizeof(instancingMode), key);
	key = hashFnv1a64(&combinerVariant, sizeof(combinerVariant), key);
	if (instancingMode != 2u)
	{
		key = hashFnv1a64(&layout.stride, sizeof(layout.stride), key);
		key = hashFnv1a64(&layout.preTransformed, sizeof(layout.preTransformed), key);
		key = hashFnv1a64(&layout.attributeCount, sizeof(layout.attributeCount), key);
		if (layout.attributeCount > 0u)
		{
			key = hashFnv1a64(layout.attributes.data(), sizeof(RHI::GfxVertexAttribute) * layout.attributeCount, key);
		}
	}
	key = hashFnv1a64(&m_activeColorFormat, sizeof(m_activeColorFormat), key);
	key = hashFnv1a64(&m_activeHasDepth, sizeof(m_activeHasDepth), key);
	key = hashFnv1a64(&m_activeSampleCount, sizeof(m_activeSampleCount), key);

	const auto existing = m_ffpPipelines.find(key);
	if (existing != m_ffpPipelines.end())
	{
		return existing->second;
	}

	WGPUPrimitiveTopology topology = WGPUPrimitiveTopology_TriangleList;
	switch (state.topology)
	{
		case RHI::GfxPrimitiveTopology::PointList:     topology = WGPUPrimitiveTopology_PointList; break;
		case RHI::GfxPrimitiveTopology::LineList:      topology = WGPUPrimitiveTopology_LineList; break;
		case RHI::GfxPrimitiveTopology::LineStrip:     topology = WGPUPrimitiveTopology_LineStrip; break;
		case RHI::GfxPrimitiveTopology::TriangleStrip: topology = WGPUPrimitiveTopology_TriangleStrip; break;
		case RHI::GfxPrimitiveTopology::TriangleList:
		default:                                       topology = WGPUPrimitiveTopology_TriangleList; break;
	}

	std::array<WGPUVertexAttribute, 8> slot0Attrs = {};
	uint32_t slot0Count = 0u;
	uint32_t providedMask = 0u;
	for (uint32_t i = 0u; i < layout.attributeCount && slot0Count < 8u; ++i)
	{
		const RHI::GfxVertexAttribute &attr = layout.attributes[i];
		uint32_t loc = 0u;
		switch (attr.semantic)
		{
			case RHI::GfxVertexAttrSemantic::Position:
			case RHI::GfxVertexAttrSemantic::PositionRHW: loc = 0u; break;
			case RHI::GfxVertexAttrSemantic::Normal:      loc = 1u; break;
			case RHI::GfxVertexAttrSemantic::Diffuse:     loc = 2u; break;
			case RHI::GfxVertexAttrSemantic::Specular:    loc = 3u; break;
			case RHI::GfxVertexAttrSemantic::TexCoord0:   loc = 4u; break;
			case RHI::GfxVertexAttrSemantic::TexCoord1:   loc = 5u; break;
			case RHI::GfxVertexAttrSemantic::TexCoord2:   loc = 6u; break;
			case RHI::GfxVertexAttrSemantic::TexCoord3:   loc = 7u; break;
			default:                                      continue;
		}
		if (providedMask & (1u << loc))
		{
			continue;
		}
		WGPUVertexFormat fmt = WGPUVertexFormat_Float32x3;
		switch (attr.format)
		{
			case RHI::GfxVertexAttrFormat::Float1:     fmt = WGPUVertexFormat_Float32; break;
			case RHI::GfxVertexAttrFormat::Float2:     fmt = WGPUVertexFormat_Float32x2; break;
			case RHI::GfxVertexAttrFormat::Float3:     fmt = WGPUVertexFormat_Float32x3; break;
			case RHI::GfxVertexAttrFormat::Float4:     fmt = WGPUVertexFormat_Float32x4; break;
			case RHI::GfxVertexAttrFormat::ColorBGRA8: fmt = WGPUVertexFormat_Unorm8x4; break;
			default: break;
		}
		slot0Attrs[slot0Count] = WGPU_VERTEX_ATTRIBUTE_INIT;
		slot0Attrs[slot0Count].format = fmt;
		slot0Attrs[slot0Count].offset = attr.offset;
		slot0Attrs[slot0Count].shaderLocation = loc;
		++slot0Count;
		providedMask |= (1u << loc);
	}

	std::array<WGPUVertexAttribute, 8> slot1Attrs = {};
	uint32_t slot1Count = 0u;
	for (uint32_t loc = 0u; loc < 8u; ++loc)
	{
		if (providedMask & (1u << loc))
		{
			continue;
		}
		slot1Attrs[slot1Count] = WGPU_VERTEX_ATTRIBUTE_INIT;
		slot1Attrs[slot1Count].format = (loc == 1u) ? WGPUVertexFormat_Float32x3 : WGPUVertexFormat_Float32x4;
		slot1Attrs[slot1Count].offset = 0u;
		slot1Attrs[slot1Count].shaderLocation = loc;
		++slot1Count;
	}

	std::array<WGPUVertexAttribute, 3> instAttrs = {};
	std::array<WGPUVertexAttribute, 4> billboardAttrs = {};
	std::array<WGPUVertexBufferLayout, 3> vbLayouts = {
		WGPU_VERTEX_BUFFER_LAYOUT_INIT,
		WGPU_VERTEX_BUFFER_LAYOUT_INIT,
		WGPU_VERTEX_BUFFER_LAYOUT_INIT
	};
	uint32_t vbCount = 0u;
	if (instancingMode == 2u)
	{
		billboardAttrs[0] = WGPU_VERTEX_ATTRIBUTE_INIT;
		billboardAttrs[0].format = WGPUVertexFormat_Float32x3;
		billboardAttrs[0].offset = 0u;
		billboardAttrs[0].shaderLocation = 0u;

		billboardAttrs[1] = WGPU_VERTEX_ATTRIBUTE_INIT;
		billboardAttrs[1].format = WGPUVertexFormat_Unorm8x4;
		billboardAttrs[1].offset = 12u;
		billboardAttrs[1].shaderLocation = 1u;

		billboardAttrs[2] = WGPU_VERTEX_ATTRIBUTE_INIT;
		billboardAttrs[2].format = WGPUVertexFormat_Float32x4;
		billboardAttrs[2].offset = 16u;
		billboardAttrs[2].shaderLocation = 2u;

		billboardAttrs[3] = WGPU_VERTEX_ATTRIBUTE_INIT;
		billboardAttrs[3].format = WGPUVertexFormat_Float32x4;
		billboardAttrs[3].offset = 32u;
		billboardAttrs[3].shaderLocation = 3u;

		vbLayouts[0].stepMode = WGPUVertexStepMode_Instance;
		vbLayouts[0].arrayStride = sizeof(RHI::GfxBillboardInstanceData);
		vbLayouts[0].attributeCount = 4u;
		vbLayouts[0].attributes = billboardAttrs.data();
		vbCount = 1u;
	}
	else
	{
		vbLayouts[0].stepMode = WGPUVertexStepMode_Vertex;
		vbLayouts[0].arrayStride = layout.stride;
		vbLayouts[0].attributeCount = slot0Count;
		vbLayouts[0].attributes = slot0Attrs.data();
		vbCount = 1u;
		if (slot1Count > 0u)
		{
			// Stride 0 keeps dummy buffer valid across multi-instance draws under WebGPU validation.
			vbLayouts[1].stepMode = WGPUVertexStepMode_Instance;
			vbLayouts[1].arrayStride = 0u;
			vbLayouts[1].attributeCount = slot1Count;
			vbLayouts[1].attributes = slot1Attrs.data();
			vbCount = 2u;
		}
		if (instancingMode == 1u)
		{
			for (uint32_t r = 0u; r < 3u; ++r)
			{
				instAttrs[r] = WGPU_VERTEX_ATTRIBUTE_INIT;
				instAttrs[r].format = WGPUVertexFormat_Float32x4;
				instAttrs[r].offset = r * 16u;
				instAttrs[r].shaderLocation = 8u + r;
			}
			vbLayouts[vbCount].stepMode = WGPUVertexStepMode_Instance;
			vbLayouts[vbCount].arrayStride = sizeof(RHI::GfxRigidInstanceData);
			vbLayouts[vbCount].attributeCount = 3u;
			vbLayouts[vbCount].attributes = instAttrs.data();
			++vbCount;
		}
	}

	WGPUBlendState blend = WGPU_BLEND_STATE_INIT;
	blend.color.operation = toWGPUBlendOp(state.blendOp);
	blend.color.srcFactor = toWGPUBlendFactor(state.srcBlend);
	blend.color.dstFactor = toWGPUBlendFactor(state.dstBlend);
	blend.alpha = blend.color;

	WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
	target.format = m_activeColorFormat;
	target.blend = state.alphaBlendEnable ? &blend : nullptr;
	target.writeMask = WGPUColorWriteMask_None;
	if (state.colorWriteMask & RHI::GfxColorWrite_Red)   target.writeMask |= WGPUColorWriteMask_Red;
	if (state.colorWriteMask & RHI::GfxColorWrite_Green) target.writeMask |= WGPUColorWriteMask_Green;
	if (state.colorWriteMask & RHI::GfxColorWrite_Blue)  target.writeMask |= WGPUColorWriteMask_Blue;
	if (state.colorWriteMask & RHI::GfxColorWrite_Alpha) target.writeMask |= WGPUColorWriteMask_Alpha;

	const char *fsEntry = "fragment_main";
	if (combinerVariant == RHI::kGfxCombinerVariant_FastDiffuse) fsEntry = "fragment_fast_diffuse_main";
	else if (combinerVariant == RHI::kGfxCombinerVariant_FastTex0Mod) fsEntry = "fragment_fast_tex0_mod_main";
	else if (combinerVariant == RHI::kGfxCombinerVariant_NoDiscard) fsEntry = "fragment_no_discard_main";

	WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
	fragment.module = m_shader;
	fragment.entryPoint = makeStringView(fsEntry);
	fragment.targetCount = 1;
	fragment.targets = &target;

	WGPUDepthStencilState depth = WGPU_DEPTH_STENCIL_STATE_INIT;
	depth.format = WGPUTextureFormat_Depth24PlusStencil8;
	depth.depthWriteEnabled = (state.depthTestEnable && state.depthWriteEnable) ? WGPUOptionalBool_True : WGPUOptionalBool_False;
	depth.depthCompare = !state.depthTestEnable
		? WGPUCompareFunction_Always : toWGPUCompareFunction(state.depthFunc);
	depth.stencilFront.compare = state.stencilEnable
		? toWGPUCompareFunction(state.stencilFunc) : WGPUCompareFunction_Always;
	depth.stencilFront.failOp = toWGPUStencilOp(state.stencilFail);
	depth.stencilFront.depthFailOp = toWGPUStencilOp(state.stencilDepthFail);
	depth.stencilFront.passOp = toWGPUStencilOp(state.stencilPass);
	depth.stencilBack = depth.stencilFront;
	depth.stencilReadMask = state.stencilEnable ? (state.stencilReadMask & 0xffU) : 0xffU;
	depth.stencilWriteMask = state.stencilEnable ? (state.stencilWriteMask & 0xffU) : 0U;

	WGPURenderPipelineDescriptor descriptor = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
	descriptor.layout = m_ffpPipelineLayout;
	descriptor.vertex.module = m_ffpShader;
	const char *vsEntry = "vertex_ffp_main";
	if (instancingMode == 1u) vsEntry = "vertex_ffp_instanced_main";
	else if (instancingMode == 2u) vsEntry = "vertex_ffp_billboard_main";
	descriptor.vertex.entryPoint = makeStringView(vsEntry);
	descriptor.vertex.bufferCount = vbCount;
	descriptor.vertex.buffers = vbLayouts.data();
	descriptor.primitive.topology = topology;
	descriptor.primitive.frontFace = WGPUFrontFace_CW;
	switch (state.cullMode)
	{
		case RHI::GfxCullMode::Front: descriptor.primitive.cullMode = WGPUCullMode_Front; break;
		case RHI::GfxCullMode::Back:  descriptor.primitive.cullMode = WGPUCullMode_Back; break;
		default:                      descriptor.primitive.cullMode = WGPUCullMode_None; break;
	}
	descriptor.depthStencil = m_activeHasDepth ? &depth : nullptr;
	descriptor.multisample.count = m_activeSampleCount;
	descriptor.multisample.mask = 0xffffffffU;
	descriptor.multisample.alphaToCoverageEnabled = WGPU_FALSE;
	descriptor.fragment = &fragment;

	WGPURenderPipeline created = wgpuDeviceCreateRenderPipeline(m_context.device(), &descriptor);
	if (created)
	{
		m_ffpPipelines.emplace(key, created);
	}
	return created;
}

uint32_t WebGPUBackend::appendVertexUniforms(
	UploadFrame &frame,
	const RHI::GfxVertexUniforms &src,
	uint32_t fvfFlags)
{
	if (frame.hasLastVertexUniform &&
		src.version != 0u &&
		frame.lastVertexUniformVersion == src.version &&
		frame.lastVertexFvfFlags == fvfFlags)
	{
		return frame.lastVertexUniformOffset;
	}

	const size_t offset = (frame.vertexUniforms.size() + kUniformOffsetAlignment - 1u) & ~(kUniformOffsetAlignment - 1u);
	if (offset + sizeof(WebGPUVertexUniformBlock) > kVertexUniformUploadCapacity)
	{
		return UINT32_MAX;
	}
	frame.vertexUniforms.resize(offset + sizeof(WebGPUVertexUniformBlock));
	auto *dstBlock = reinterpret_cast<WebGPUVertexUniformBlock *>(frame.vertexUniforms.data() + offset);
	packWebGPUVertexUniformBlockInto(*dstBlock, src, fvfFlags);

	frame.hasLastVertexUniform = true;
	frame.lastVertexUniformVersion = src.version;
	frame.lastVertexFvfFlags = fvfFlags;
	frame.lastVertexUniformOffset = static_cast<uint32_t>(offset);
	return static_cast<uint32_t>(offset);
}

uint32_t WebGPUBackend::appendInstanceBytes(
	UploadFrame &frame,
	const void *data,
	uint32_t bytes)
{
	const uint32_t offset = (frame.instanceOffset + 15u) & ~15u;
	if (!frame.instanceBuffer || offset + bytes > frame.instanceCapacity)
	{
		if (frame.instanceBuffer)
		{
			frame.retiredBuffers.push_back({ frame.instanceBuffer, frame.instanceCapacity, false });
			frame.instanceBuffer = nullptr;
		}
		uint32_t newCap = frame.instanceCapacity ? frame.instanceCapacity * 2u : (64u * 1024u);
		while (newCap < bytes)
		{
			newCap *= 2u;
		}
		WGPUBufferDescriptor desc = WGPU_BUFFER_DESCRIPTOR_INIT;
		desc.size = newCap;
		desc.usage = WGPUBufferUsage_Vertex | WGPUBufferUsage_CopyDst;
		frame.instanceBuffer = wgpuDeviceCreateBuffer(m_context.device(), &desc);
		if (!frame.instanceBuffer)
		{
			frame.instanceCapacity = 0u;
			frame.instanceOffset = 0u;
			return UINT32_MAX;
		}
		frame.instanceCapacity = newCap;
		frame.instanceOffset = bytes;
		wgpuQueueWriteBuffer(m_context.queue(), frame.instanceBuffer, 0u, data, bytes);
		return 0u;
	}
	wgpuQueueWriteBuffer(m_context.queue(), frame.instanceBuffer, offset, data, bytes);
	frame.instanceOffset = offset + bytes;
	return offset;
}

bool WebGPUBackend::drawGpuBuffers(const RHI::GfxGpuDrawDesc &draw)
{
	if (!m_pass || draw.vertexShader != RHI::kInvalidVertexShader)
	{
		return false;
	}
	const BufferResource *vbRes = findBuffer(draw.vertexBuffer);
	if (!vbRes || !vbRes->buffer || draw.vertexLayout.stride == 0u)
	{
		return false;
	}
	if (draw.vertexOffsetBytes > vbRes->sizeBytes)
	{
		return false;
	}

	const BufferResource *ibRes = (draw.indexBuffer != RHI::kInvalidBuffer)
		? findBuffer(draw.indexBuffer)
		: nullptr;
	if (draw.indexBuffer != RHI::kInvalidBuffer && (!ibRes || !ibRes->buffer || draw.indexCount == 0u))
	{
		return false;
	}

	const bool instanced = (draw.instanceData != nullptr && draw.instanceCount > 1u);
	WGPURenderPipeline renderPipeline = getOrCreateFfpPipeline(
		draw.pipeline,
		draw.vertexLayout,
		instanced ? 1u : 0u,
		RHI::selectCombinerVariant(draw.bindings, false, false));
	const DrawBindingsResult resolvedBindings = getOrCreateBindGroup(draw.bindings);
	if (!renderPipeline || !resolvedBindings.group)
	{
		return false;
	}

	UploadFrame &frame = m_uploadFrames[m_activeUploadFrame];
	uint32_t instOffset = 0u;
	uint32_t instBytes = 0u;
	if (instanced)
	{
		instBytes = draw.instanceCount * static_cast<uint32_t>(sizeof(RHI::GfxRigidInstanceData));
		instOffset = appendInstanceBytes(frame, draw.instanceData, instBytes);
		if (instOffset == UINT32_MAX || !frame.instanceBuffer)
		{
			return false;
		}
	}
	const uint32_t fvfFlags = buildFvfFlagsForLayout(draw.vertexLayout);
	if (!draw.vertexUniforms)
	{
		return false;
	}
	const uint32_t vsOffset = appendVertexUniforms(frame, *draw.vertexUniforms, fvfFlags);
	if (vsOffset == UINT32_MAX || !frame.vertexUniformBindGroup)
	{
		return false;
	}

	uint32_t providedMask = 0u;
	for (uint32_t i = 0u; i < draw.vertexLayout.attributeCount; ++i)
	{
		switch (draw.vertexLayout.attributes[i].semantic)
		{
			case RHI::GfxVertexAttrSemantic::Position:
			case RHI::GfxVertexAttrSemantic::PositionRHW: providedMask |= (1u << 0); break;
			case RHI::GfxVertexAttrSemantic::Normal:      providedMask |= (1u << 1); break;
			case RHI::GfxVertexAttrSemantic::Diffuse:     providedMask |= (1u << 2); break;
			case RHI::GfxVertexAttrSemantic::Specular:    providedMask |= (1u << 3); break;
			case RHI::GfxVertexAttrSemantic::TexCoord0:   providedMask |= (1u << 4); break;
			case RHI::GfxVertexAttrSemantic::TexCoord1:   providedMask |= (1u << 5); break;
			case RHI::GfxVertexAttrSemantic::TexCoord2:   providedMask |= (1u << 6); break;
			case RHI::GfxVertexAttrSemantic::TexCoord3:   providedMask |= (1u << 7); break;
			default: break;
		}
	}

	if (m_boundPipeline != renderPipeline)
	{
		wgpuRenderPassEncoderSetPipeline(m_pass, renderPipeline);
		m_boundPipeline = renderPipeline;
	}
	const uint32_t stencilRef = draw.pipeline.stencilRef & 0xffU;
	if (m_boundStencilRef != stencilRef)
	{
		wgpuRenderPassEncoderSetStencilReference(m_pass, stencilRef);
		m_boundStencilRef = stencilRef;
	}
	if (m_boundBindGroup0 != resolvedBindings.group || m_boundBindGroup0Offset != resolvedBindings.uniformOffset)
	{
		wgpuRenderPassEncoderSetBindGroup(m_pass, 0, resolvedBindings.group, 1, &resolvedBindings.uniformOffset);
		m_boundBindGroup0 = resolvedBindings.group;
		m_boundBindGroup0Offset = resolvedBindings.uniformOffset;
	}
	if (m_boundBindGroup1 != frame.vertexUniformBindGroup || m_boundBindGroup1Offset != vsOffset)
	{
		wgpuRenderPassEncoderSetBindGroup(m_pass, 1, frame.vertexUniformBindGroup, 1, &vsOffset);
		m_boundBindGroup1 = frame.vertexUniformBindGroup;
		m_boundBindGroup1Offset = vsOffset;
	}
	const uint64_t vbSize = vbRes->sizeBytes - draw.vertexOffsetBytes;
	if (m_boundVb0 != vbRes->buffer || m_boundVb0Offset != draw.vertexOffsetBytes || m_boundVb0Size != vbSize)
	{
		wgpuRenderPassEncoderSetVertexBuffer(m_pass, 0, vbRes->buffer, draw.vertexOffsetBytes, vbSize);
		m_boundVb0 = vbRes->buffer;
		m_boundVb0Offset = draw.vertexOffsetBytes;
		m_boundVb0Size = vbSize;
	}
	if (providedMask != 0xffu && !m_boundDummyVb1)
	{
		wgpuRenderPassEncoderSetVertexBuffer(m_pass, 1, m_dummyVertexBuffer, 0, 16);
		m_boundDummyVb1 = true;
	}
	if (instanced)
	{
		const uint32_t instSlot = (providedMask != 0xffu) ? 2u : 1u;
		wgpuRenderPassEncoderSetVertexBuffer(m_pass, instSlot, frame.instanceBuffer, instOffset, instBytes);
		if (instSlot == 1u)
		{
			m_boundDummyVb1 = false;
		}
	}

	const uint32_t instanceCount = instanced ? draw.instanceCount : 1u;
	if (ibRes)
	{
		const uint32_t indexStride = (draw.indexFormat == RHI::GfxIndexFormat::UInt32) ? 4u : 2u;
		const uint64_t indexOffset = static_cast<uint64_t>(draw.indexStart) * indexStride;
		if (indexOffset >= ibRes->sizeBytes)
		{
			return false;
		}
		const WGPUIndexFormat indexFormat =
			(draw.indexFormat == RHI::GfxIndexFormat::UInt32) ? WGPUIndexFormat_Uint32 : WGPUIndexFormat_Uint16;
		if (m_boundIb != ibRes->buffer || m_boundIbFormat != indexFormat ||
			m_boundIbOffset != 0u || m_boundIbSize != ibRes->sizeBytes)
		{
			wgpuRenderPassEncoderSetIndexBuffer(m_pass, ibRes->buffer, indexFormat, 0, ibRes->sizeBytes);
			m_boundIb = ibRes->buffer;
			m_boundIbFormat = indexFormat;
			m_boundIbOffset = 0u;
			m_boundIbSize = ibRes->sizeBytes;
		}
		wgpuRenderPassEncoderDrawIndexed(m_pass, draw.indexCount, instanceCount, draw.indexStart, draw.baseVertex, 0);
	}
	else
	{
		wgpuRenderPassEncoderDraw(m_pass, draw.vertexCount, instanceCount, 0, 0);
	}
	return true;
}

bool WebGPUBackend::drawGpuBillboards(const RHI::GfxBillboardDrawDesc &draw)
{
	if (!m_pass || !draw.instances || draw.instanceCount == 0u || !draw.vertexUniforms)
	{
		return false;
	}

	RHI::GfxVertexLayout dummyLayout;
	WGPURenderPipeline renderPipeline = getOrCreateFfpPipeline(
		draw.pipeline,
		dummyLayout,
		2u,
		RHI::selectCombinerVariant(draw.bindings, false, false));
	const DrawBindingsResult resolvedBindings = getOrCreateBindGroup(draw.bindings);
	if (!renderPipeline || !resolvedBindings.group)
	{
		return false;
	}

	UploadFrame &frame = m_uploadFrames[m_activeUploadFrame];
	const uint32_t instBytes = draw.instanceCount * static_cast<uint32_t>(sizeof(RHI::GfxBillboardInstanceData));
	const uint32_t instOffset = appendInstanceBytes(frame, draw.instances, instBytes);
	if (instOffset == UINT32_MAX || !frame.instanceBuffer)
	{
		return false;
	}

	constexpr uint32_t kBillboardFvfFlags = 4u; // HasDiffuse
	const uint32_t vsOffset = appendVertexUniforms(frame, *draw.vertexUniforms, kBillboardFvfFlags);
	if (vsOffset == UINT32_MAX || !frame.vertexUniformBindGroup)
	{
		return false;
	}

	if (m_boundPipeline != renderPipeline)
	{
		wgpuRenderPassEncoderSetPipeline(m_pass, renderPipeline);
		m_boundPipeline = renderPipeline;
	}
	const uint32_t stencilRef = draw.pipeline.stencilRef & 0xffU;
	if (m_boundStencilRef != stencilRef)
	{
		wgpuRenderPassEncoderSetStencilReference(m_pass, stencilRef);
		m_boundStencilRef = stencilRef;
	}
	if (m_boundBindGroup0 != resolvedBindings.group || m_boundBindGroup0Offset != resolvedBindings.uniformOffset)
	{
		wgpuRenderPassEncoderSetBindGroup(m_pass, 0, resolvedBindings.group, 1, &resolvedBindings.uniformOffset);
		m_boundBindGroup0 = resolvedBindings.group;
		m_boundBindGroup0Offset = resolvedBindings.uniformOffset;
	}
	if (m_boundBindGroup1 != frame.vertexUniformBindGroup || m_boundBindGroup1Offset != vsOffset)
	{
		wgpuRenderPassEncoderSetBindGroup(m_pass, 1, frame.vertexUniformBindGroup, 1, &vsOffset);
		m_boundBindGroup1 = frame.vertexUniformBindGroup;
		m_boundBindGroup1Offset = vsOffset;
	}

	wgpuRenderPassEncoderSetVertexBuffer(m_pass, 0, frame.instanceBuffer, instOffset, instBytes);
	m_boundVb0 = nullptr;
	m_boundVb0Offset = 0u;
	m_boundVb0Size = 0u;

	wgpuRenderPassEncoderDraw(m_pass, 6u, draw.instanceCount, 0u, 0u);
	return true;
}

void WebGPUBackend::onSubmittedWorkDone(WGPUQueueWorkDoneStatus, WGPUStringView, void *userdata1, void *)
{
	auto *busyFlag = static_cast<std::shared_ptr<std::atomic<bool>> *>(userdata1);
	if (busyFlag)
	{
		(*busyFlag)->store(false, std::memory_order_release);
		delete busyFlag;
	}
}

bool WebGPUBackend::present()
{
	if (!m_encoder)
	{
		RHI::GfxRenderTargetBinding defaultTarget;
		RHI::GfxViewport defaultViewport = { 0, 0, m_swapchain.width, m_swapchain.height, 0.0f, 1.0f };
		RHI::GfxClearParams defaultClear = {
			RHI::GfxClear_Color | RHI::GfxClear_Depth,
			{ 0.0f, 0.0f, 0.0f, 1.0f },
			1.0f,
			0U
		};
		if (!beginPass(defaultTarget, defaultViewport, defaultClear))
		{
			return false;
		}
	}
	endPass();

	// GeneralsX @feature Mr. Meeseeks 29/12/2026 Resolve optional GPU timestamp query set without blocking.
	bool copyQueued = false;
	if (m_timestampQueryEnabled && m_timestampBegunThisFrame && m_timestampQuerySet &&
		m_timestampResolveBuffer && m_timestampState && m_timestampState->readbackBuffer)
	{
		wgpuCommandEncoderResolveQuerySet(m_encoder, m_timestampQuerySet, 0u, 2u, m_timestampResolveBuffer, 0u);
		bool expected = false;
		if (m_timestampState->mappingInFlight.compare_exchange_strong(expected, true, std::memory_order_acq_rel))
		{
			wgpuCommandEncoderCopyBufferToBuffer(
				m_encoder,
				m_timestampResolveBuffer, 0u,
				m_timestampState->readbackBuffer, 0u,
				sizeof(uint64_t) * 2u);
			copyQueued = true;
		}
	}
	m_timestampCopyQueued = copyQueued;

	UploadFrame &uploadFrame = m_uploadFrames[m_activeUploadFrame];
	if (!uploadFrame.vertices.empty())
	{
		wgpuQueueWriteBuffer(m_context.queue(), uploadFrame.vertexBuffer, 0, uploadFrame.vertices.data(), uploadFrame.vertices.size() * sizeof(RHI::GfxCanonicalVertex));
	}
	if (!uploadFrame.indices.empty())
	{
		wgpuQueueWriteBuffer(m_context.queue(), uploadFrame.indexBuffer, 0, uploadFrame.indices.data(), uploadFrame.indices.size() * sizeof(uint32_t));
	}
	if (!uploadFrame.uniforms.empty())
	{
		wgpuQueueWriteBuffer(m_context.queue(), uploadFrame.uniformBuffer, 0, uploadFrame.uniforms.data(), uploadFrame.uniforms.size());
	}
	if (!uploadFrame.vertexUniforms.empty())
	{
		wgpuQueueWriteBuffer(m_context.queue(), uploadFrame.vertexUniformBuffer, 0, uploadFrame.vertexUniforms.data(), uploadFrame.vertexUniforms.size());
	}

	WGPUCommandBuffer commands = wgpuCommandEncoderFinish(m_encoder, nullptr);
	wgpuQueueSubmit(m_context.queue(), 1, &commands);
	uploadFrame.busy->store(true, std::memory_order_release);
	wgpuQueueOnSubmittedWorkDone(m_context.queue(), WGPUQueueWorkDoneCallbackInfo {
		.mode = WGPUCallbackMode_AllowSpontaneous,
		.callback = onSubmittedWorkDone,
		.userdata1 = new std::shared_ptr<std::atomic<bool>>(uploadFrame.busy),
		.userdata2 = nullptr,
	});
	if (m_timestampCopyQueued && m_timestampState && m_timestampState->readbackBuffer)
	{
		auto *tsStatePtr = new std::shared_ptr<TimestampReadbackState>(m_timestampState);
		wgpuBufferMapAsync(
			m_timestampState->readbackBuffer,
			WGPUMapMode_Read,
			0u,
			sizeof(uint64_t) * 2u,
			WGPUBufferMapCallbackInfo {
				.mode = WGPUCallbackMode_AllowSpontaneous,
				.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *userdata1, void *) {
					std::unique_ptr<std::shared_ptr<TimestampReadbackState>> holder(
						static_cast<std::shared_ptr<TimestampReadbackState> *>(userdata1));
					if (!holder || !(*holder))
					{
						return;
					}
					TimestampReadbackState &st = **holder;
					if (!st.destroyed.load(std::memory_order_acquire) && st.readbackBuffer)
					{
						if (status == WGPUMapAsyncStatus_Success)
						{
							const auto *ts = static_cast<const uint64_t *>(
								wgpuBufferGetConstMappedRange(st.readbackBuffer, 0u, sizeof(uint64_t) * 2u));
							if (ts && ts[1] > ts[0])
							{
								const uint64_t deltaNs = ts[1] - ts[0];
								if (deltaNs > 0u && deltaNs < 10000000000ull)
								{
									std::lock_guard<std::mutex> lock(st.sampleMutex);
									st.lastGpuFrameTimeNs = deltaNs;
									++st.lastGpuFrameSeq;
								}
							}
							wgpuBufferUnmap(st.readbackBuffer);
						}
					}
					st.mappingInFlight.store(false, std::memory_order_release);
				},
				.userdata1 = tsStatePtr,
				.userdata2 = nullptr,
			});
		m_timestampCopyQueued = false;
	}
	m_nextUploadFrame = (m_activeUploadFrame + 1) % kUploadFrameCount;
#if !defined(__EMSCRIPTEN__)
	// GeneralsX @port Codex 04/08/2026 Browsers present WebGPU surfaces when requestAnimationFrame returns.
	wgpuSurfacePresent(m_context.surface());
#endif
	wgpuCommandBufferRelease(commands);
	wgpuCommandEncoderRelease(m_encoder);
	m_encoder = nullptr;
	releaseFrame();
	return true;
}

uint64_t WebGPUBackend::queryLastGpuFrameTimeNs() const
{
	if (!m_timestampState)
	{
		return 0u;
	}
	std::lock_guard<std::mutex> lock(m_timestampState->sampleMutex);
	return m_timestampState->lastGpuFrameTimeNs;
}

uint64_t WebGPUBackend::queryLastGpuFrameSample(uint64_t *outSeq) const
{
	if (!m_timestampState)
	{
		if (outSeq) *outSeq = 0u;
		return 0u;
	}
	std::lock_guard<std::mutex> lock(m_timestampState->sampleMutex);
	if (outSeq) *outSeq = m_timestampState->lastGpuFrameSeq;
	return m_timestampState->lastGpuFrameTimeNs;
}

} // namespace WebGPU
} // namespace Graphics
} // namespace GeneralsX
