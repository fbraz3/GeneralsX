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
constexpr size_t kUniformOffsetAlignment = 256;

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
    @location(1) uv0: vec2<f32>,
    @location(2) uv1: vec2<f32>,
    @location(3) uv2: vec2<f32>,
    @location(4) uv3: vec2<f32>,
    @location(5) fog: f32,
};

@vertex
fn vertex_main(input: VertexInput) -> VertexOutput {
    var output: VertexOutput;
    output.position = input.position;
    output.color = input.color;
    output.uv0 = input.uv0;
    output.uv1 = input.uv1;
    output.uv2 = input.uv2;
    output.uv3 = input.uv3;
    output.fog = input.fog;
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
    shader_padding0: u32,
    shader_padding1: u32,
};

@group(0) @binding(8) var<uniform> combiner: TextureCombiner;

fn texture_argument(selector: u32, texture_color: vec4<f32>, diffuse: vec4<f32>, current: vec4<f32>) -> vec4<f32> {
    var value: vec4<f32>;
    switch selector & 15u {
        case 1u: { value = current; }
        case 2u: { value = texture_color; }
        case 3u: { value = combiner.texture_factor; }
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

fn combine_color(op: u32, first: vec4<f32>, second: vec4<f32>, texture_color: vec4<f32>, diffuse: vec4<f32>, current: vec4<f32>) -> vec3<f32> {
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
        case 25u: { return first.rgb * second.rgb + current.rgb; }
        case 26u: { return mix(second.rgb, first.rgb, current.rgb); }
        default: { return first.rgb * second.rgb; }
    }
}

fn combine_alpha(op: u32, first: vec4<f32>, second: vec4<f32>, texture_color: vec4<f32>, diffuse: vec4<f32>, current: vec4<f32>) -> f32 {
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
        case 16u: { return mix(second.a, first.a, current.a); }
        default: { return first.a * second.a; }
    }
}

fn apply_stage(current: vec4<f32>, diffuse: vec4<f32>, texture_color: vec4<f32>, color_op: u32, color_arg1: u32, color_arg2: u32, alpha_op: u32, alpha_arg1: u32, alpha_arg2: u32) -> vec4<f32> {
    if (color_op == 1u) {
        return current;
    }
    let first = texture_argument(color_arg1, texture_color, diffuse, current);
    let second = texture_argument(color_arg2, texture_color, diffuse, current);
    let alpha_first = texture_argument(alpha_arg1, texture_color, diffuse, current);
    let alpha_second = texture_argument(alpha_arg2, texture_color, diffuse, current);
    return vec4<f32>(
        clamp(combine_color(color_op, first, second, texture_color, diffuse, current), vec3<f32>(0.0), vec3<f32>(1.0)),
        clamp(combine_alpha(alpha_op, alpha_first, alpha_second, texture_color, diffuse, current), 0.0, 1.0)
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

@fragment
fn fragment_main(input: VertexOutput) -> @location(0) vec4<f32> {
    let texture0 = textureSample(color_texture0, texture_sampler0, input.uv0);
    let texture1 = textureSample(color_texture1, texture_sampler1, input.uv1);
    let texture2 = textureSample(color_texture2, texture_sampler2, input.uv2);
    let texture3 = textureSample(color_texture3, texture_sampler3, input.uv3);
    var color: vec4<f32>;
    if (combiner.pixel_shader_mode == 1u) {
        color = ((texture1 - texture0) * input.color.a + texture0) * input.color;
        if (combiner.pixel_shader_texture_count > 2u) {
            color *= texture2;
        }
        if (combiner.pixel_shader_texture_count > 3u) {
            color *= texture3;
        }
    } else if (combiner.pixel_shader_mode == 2u) {
        color = texture0 * texture1 * input.color;
        if (combiner.pixel_shader_texture_count > 2u) {
            color *= texture2;
        }
        if (combiner.pixel_shader_texture_count > 3u) {
            color *= texture3;
        }
    } else if (combiner.pixel_shader_mode == 3u) {
        color = texture1 * input.color;
        if (combiner.pixel_shader_texture_count > 2u) {
            color *= texture2;
        }
        if (combiner.pixel_shader_texture_count > 3u) {
            color *= texture3;
        }
    } else if (combiner.pixel_shader_mode == 4u) {
        color = texture0 * texture1;
        color *= texture2;
        color *= input.color;
    } else {
        color = apply_stage(input.color, input.color, texture0, combiner.color_op0, combiner.color_arg10, combiner.color_arg20, combiner.alpha_op0, combiner.alpha_arg10, combiner.alpha_arg20);
        if (combiner.color_op1 != 1u) {
            color = apply_stage(color, input.color, texture1, combiner.color_op1, combiner.color_arg11, combiner.color_arg21, combiner.alpha_op1, combiner.alpha_arg11, combiner.alpha_arg21);
            if (combiner.color_op2 != 1u) {
                color = apply_stage(color, input.color, texture2, combiner.color_op2, combiner.color_arg12, combiner.color_arg22, combiner.alpha_op2, combiner.alpha_arg12, combiner.alpha_arg22);
                if (combiner.color_op3 != 1u) {
                    color = apply_stage(color, input.color, texture3, combiner.color_op3, combiner.color_arg13, combiner.color_arg23, combiner.alpha_op3, combiner.alpha_arg13, combiner.alpha_arg23);
                }
            }
        }
    }
    if (combiner.alpha_test_enable != 0u && !alpha_compare(color.a)) {
        discard;
    }
    color = vec4<f32>(mix(combiner.fog_color.rgb, color.rgb, input.fog), color.a);
    return color;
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
	layoutEntries[8].buffer.minBindingSize = sizeof(RHI::GfxCombinerUniforms);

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

		if (!frame.vertexBuffer || !frame.indexBuffer || !frame.uniformBuffer)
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

	m_deviceInitialized = true;
	g_activeWebGPUBackend = this;
	return true;
}

void WebGPUBackend::destroyDevice()
{
	if (g_activeWebGPUBackend == this)
	{
		g_activeWebGPUBackend = nullptr;
	}
	releaseFrame();

	for (auto &[handle, resource] : m_textures)
	{
		(void)handle;
		for (const auto &[mip, view] : resource.renderViews)
		{
			(void)mip;
			if (view) wgpuTextureViewRelease(view);
		}
		if (resource.sampledView) wgpuTextureViewRelease(resource.sampledView);
		if (resource.texture) wgpuTextureRelease(resource.texture);
	}
	m_textures.clear();

	for (const auto &[key, pipelineObject] : m_pipelines)
	{
		(void)key;
		wgpuRenderPipelineRelease(pipelineObject);
	}
	m_pipelines.clear();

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
	frame.vertices.clear();
	frame.indices.clear();
	frame.uniforms.clear();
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
}

bool WebGPUBackend::prepareUploadFrame()
{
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
	frame.vertices.clear();
	frame.indices.clear();
	frame.uniforms.clear();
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

	const RHI::TextureHandle handle = m_nextTextureHandle++;
	TextureResource resource;
	resource.desc = desc;
	resource.desc.mipLevels = descriptor.mipLevelCount;
	resource.texture = gpuTex;
	resource.sampledView = sampledView;
	m_textures.emplace(handle, std::move(resource));
	return handle;
}

void WebGPUBackend::destroyTexture(RHI::TextureHandle handle)
{
	const auto found = m_textures.find(handle);
	if (found == m_textures.end())
	{
		return;
	}
	for (const auto &[mip, view] : found->second.renderViews)
	{
		(void)mip;
		if (view) wgpuTextureViewRelease(view);
	}
	if (found->second.sampledView) wgpuTextureViewRelease(found->second.sampledView);
	if (found->second.texture) wgpuTextureRelease(found->second.texture);
	m_textures.erase(found);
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
	const auto found = m_textures.find(handle);
	if (found == m_textures.end() || !found->second.texture || !data || !width || !height || !rowCount)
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

	WGPUTexelCopyTextureInfo destination = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
	destination.texture = found->second.texture;
	destination.mipLevel = mipLevel;
	destination.aspect = WGPUTextureAspect_All;
	WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
	layout.bytesPerRow = paddedRowBytes;
	layout.rowsPerImage = rowCount;
	WGPUExtent3D extent = { width, height, 1 };
	wgpuQueueWriteTexture(m_context.queue(), &destination, padded.data(), padded.size(), &layout, &extent);
	return true;
}

WGPUTextureView WebGPUBackend::getOrCreateRenderView(RHI::TextureHandle handle, uint32_t mipLevel)
{
	const auto found = m_textures.find(handle);
	if (found == m_textures.end() || !found->second.texture || mipLevel >= found->second.desc.mipLevels)
	{
		return nullptr;
	}
	auto existing = found->second.renderViews.find(mipLevel);
	if (existing != found->second.renderViews.end())
	{
		return existing->second;
	}
	WGPUTextureViewDescriptor descriptor = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
	descriptor.format = toWGPUTextureFormat(found->second.desc.format);
	descriptor.dimension = WGPUTextureViewDimension_2D;
	descriptor.baseMipLevel = mipLevel;
	descriptor.mipLevelCount = 1;
	descriptor.baseArrayLayer = 0;
	descriptor.arrayLayerCount = 1;
	descriptor.aspect = WGPUTextureAspect_All;
	WGPUTextureView view = wgpuTextureCreateView(found->second.texture, &descriptor);
	if (view)
	{
		found->second.renderViews.emplace(mipLevel, view);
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

	m_activeColorFormat = customColorTarget ? WGPUTextureFormat_RGBA8Unorm : m_context.surfaceFormat();
	m_activeHasDepth = depthView != nullptr;
	m_activeSampleCount = sampleCount;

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
	m_pass = wgpuCommandEncoderBeginRenderPass(m_encoder, &passDescriptor);
	if (!m_pass)
	{
		return false;
	}
	wgpuRenderPassEncoderSetViewport(
		m_pass,
		static_cast<float>(viewport.x),
		static_cast<float>(viewport.y),
		static_cast<float>(viewport.width),
		static_cast<float>(viewport.height),
		viewport.minZ,
		viewport.maxZ);
	m_frameLoaded = true;
	return true;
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
}

void WebGPUBackend::setViewport(const RHI::GfxViewport &viewport)
{
	if (m_pass)
	{
		wgpuRenderPassEncoderSetViewport(
			m_pass,
			static_cast<float>(viewport.x),
			static_cast<float>(viewport.y),
			static_cast<float>(viewport.width),
			static_cast<float>(viewport.height),
			viewport.minZ,
			viewport.maxZ);
	}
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
	descriptor.mipmapFilter = state.mipFilter == RHI::GfxFilterMode::Linear
		? WGPUMipmapFilterMode_Linear : WGPUMipmapFilterMode_Nearest;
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

WGPURenderPipeline WebGPUBackend::getOrCreatePipeline(const RHI::GfxPipelineState &state)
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
	const uint64_t key = (static_cast<uint64_t>(state.topology) & 7ULL) |
		(static_cast<uint64_t>(state.alphaBlendEnable) << 3) |
		(static_cast<uint64_t>(state.depthTestEnable) << 4) |
		(static_cast<uint64_t>(state.depthWriteEnable) << 5) |
		(static_cast<uint64_t>(state.cullMode) << 6) |
		(static_cast<uint64_t>(state.srcBlend) << 8) |
		(static_cast<uint64_t>(state.dstBlend) << 12) |
		((static_cast<uint64_t>(m_activeColorFormat) & 31ULL) << 16) |
		(static_cast<uint64_t>(state.colorWriteMask & 15U) << 21) |
		(static_cast<uint64_t>(m_activeHasDepth) << 25) |
		(static_cast<uint64_t>(state.depthFunc) << 26) |
		(static_cast<uint64_t>(state.stencilEnable) << 30) |
		(static_cast<uint64_t>(state.stencilFail) << 31) |
		(static_cast<uint64_t>(state.stencilDepthFail) << 35) |
		(static_cast<uint64_t>(state.stencilPass) << 39) |
		(static_cast<uint64_t>(state.stencilFunc) << 43) |
		(static_cast<uint64_t>(state.stencilReadMask & 0xffU) << 47) |
		(static_cast<uint64_t>(state.stencilWriteMask & 0xffU) << 55) ^
		(static_cast<uint64_t>(m_activeSampleCount > 1U) << 63);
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
	blend.color.operation = WGPUBlendOperation_Add;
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

	WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
	fragment.module = m_shader;
	fragment.entryPoint = makeStringView("fragment_main");
	fragment.targetCount = 1;
	fragment.targets = &target;

	WGPUDepthStencilState depth = WGPU_DEPTH_STENCIL_STATE_INIT;
	depth.format = WGPUTextureFormat_Depth24PlusStencil8;
	depth.depthWriteEnabled = state.depthWriteEnable ? WGPUOptionalBool_True : WGPUOptionalBool_False;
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
			const auto found = m_textures.find(bindings.textures[stage]);
			if (found != m_textures.end() && found->second.sampledView)
			{
				textureViews[stage] = found->second.sampledView;
			}
		}
		samplers[stage] = getOrCreateSampler(bindings.samplers[stage]);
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

	const size_t uniformOffset = (frame.uniforms.size() + kUniformOffsetAlignment - 1) & ~(kUniformOffsetAlignment - 1);
	if (uniformOffset + sizeof(RHI::GfxCombinerUniforms) > kUniformUploadCapacity)
	{
		return {};
	}
	frame.uniforms.resize(uniformOffset + sizeof(RHI::GfxCombinerUniforms));
	std::memcpy(frame.uniforms.data() + uniformOffset, &bindings.uniforms, sizeof(RHI::GfxCombinerUniforms));

	const auto existing = frame.bindGroups.find(bindingKey);
	if (existing != frame.bindGroups.end())
	{
		return { existing->second, static_cast<uint32_t>(uniformOffset) };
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
	entries[8].size = sizeof(RHI::GfxCombinerUniforms);

	WGPUBindGroupDescriptor descriptor = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
	descriptor.layout = m_bindGroupLayout;
	descriptor.entryCount = entries.size();
	descriptor.entries = entries.data();
	WGPUBindGroup group = wgpuDeviceCreateBindGroup(m_context.device(), &descriptor);
	if (group)
	{
		frame.bindGroups.emplace(bindingKey, group);
	}
	return { group, static_cast<uint32_t>(uniformOffset) };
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

	WGPURenderPipeline renderPipeline = getOrCreatePipeline(pipelineState);
	const DrawBindingsResult resolvedBindings = getOrCreateBindGroup(bindings);
	if (!renderPipeline || !resolvedBindings.group)
	{
		return false;
	}

	wgpuRenderPassEncoderSetPipeline(m_pass, renderPipeline);
	wgpuRenderPassEncoderSetStencilReference(m_pass, pipelineState.stencilRef & 0xffU);
	wgpuRenderPassEncoderSetBindGroup(m_pass, 0, resolvedBindings.group, 1, &resolvedBindings.uniformOffset);
	wgpuRenderPassEncoderSetVertexBuffer(m_pass, 0, frame.vertexBuffer, vertexOffset, vertexBytes);
	if (indices && indexCount)
	{
		wgpuRenderPassEncoderSetIndexBuffer(m_pass, frame.indexBuffer, WGPUIndexFormat_Uint32, indexOffset, indexBytes);
		wgpuRenderPassEncoderDrawIndexed(m_pass, indexCount, 1, 0, 0, 0);
	}
	else
	{
		wgpuRenderPassEncoderDraw(m_pass, vertexCount, 1, 0, 0);
	}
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

	WGPUCommandBuffer commands = wgpuCommandEncoderFinish(m_encoder, nullptr);
	wgpuQueueSubmit(m_context.queue(), 1, &commands);
	uploadFrame.busy->store(true, std::memory_order_release);
	wgpuQueueOnSubmittedWorkDone(m_context.queue(), WGPUQueueWorkDoneCallbackInfo {
		.mode = WGPUCallbackMode_AllowSpontaneous,
		.callback = onSubmittedWorkDone,
		.userdata1 = new std::shared_ptr<std::atomic<bool>>(uploadFrame.busy),
		.userdata2 = nullptr,
	});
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

} // namespace WebGPU
} // namespace Graphics
} // namespace GeneralsX
