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
//  VulkanBackend.cpp
//  IGfxBackend implementation backed by native Vulkan 1.1+ via SDL3
//  GeneralsX @feature Mr. Meeseeks 09/12/2026 Phase 3C Vulkan backend
//
////////////////////////////////////////////////////////////////////////////////

#include "VulkanBackend.h"
#include "VulkanFunctions.h"
#include "VulkanShaders.h"

#include "GraphicsDriver/GpuSelection.h"
#include "GraphicsDriver/GraphicsDriver.h"
#include "GeneralsX/Diagnostics/PerfStats.h"

#ifdef SAGE_USE_SDL3
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#endif

#if defined(SAGE_VULKAN_HAS_SHADERC)
#include <shaderc/shaderc.hpp>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace GeneralsX
{
namespace Graphics
{
namespace Vulkan
{
namespace
{

inline constexpr uint32_t kFramesInFlight      = 2u;
inline constexpr size_t kUniformRingBytes      = 6u * 1024u * 1024u;
inline constexpr size_t kCanonicalRingBytes    = 4u * 1024u * 1024u;
inline constexpr size_t kStagingRingBytes      = 16u * 1024u * 1024u;
inline constexpr size_t kDefaultAttrBufferSize = 64u;
inline constexpr size_t kMaxDynamicPoolEntries = 6u;
inline constexpr size_t kMaxPipelineCacheBytes = 64u * 1024u * 1024u;
inline constexpr VkDeviceSize kDeviceLocalSlabBytes = 32ull * 1024ull * 1024ull;
inline constexpr VkDeviceSize kHostVisibleSlabBytes = 16ull * 1024ull * 1024ull;

// GeneralsX @performance Mr. Meeseeks 24/12/2026 Persist VkPipelineCache across launches to cut shader stutter
std::string resolvePipelineCachePath(const VkPhysicalDeviceProperties &props)
{
	std::string baseDir;
#ifdef SAGE_USE_SDL3
	if (char *prefPath = SDL_GetPrefPath("GeneralsX", "ShaderCache"))
	{
		baseDir = prefPath;
		SDL_free(prefPath);
	}
#endif
	if (baseDir.empty())
	{
		if (const char *xdg = std::getenv("XDG_CACHE_HOME"); xdg && *xdg)
		{
			baseDir = std::string(xdg) + "/GeneralsX/";
		}
		else if (const char *home = std::getenv("HOME"); home && *home)
		{
			baseDir = std::string(home) + "/.cache/GeneralsX/";
		}
		else
		{
			return {};
		}
	}
	char filename[128] = {};
	std::snprintf(
		filename,
		sizeof(filename),
		"vk_pipeline_cache_%04x_%04x_%08x.bin",
		props.vendorID,
		props.deviceID,
		props.driverVersion);
	return baseDir + filename;
}

std::vector<uint8_t> loadPipelineCacheFile(const std::string &path)
{
	if (path.empty())
	{
		return {};
	}
	FILE *fp = std::fopen(path.c_str(), "rb");
	if (!fp)
	{
		return {};
	}
	if (std::fseek(fp, 0, SEEK_END) != 0)
	{
		std::fclose(fp);
		return {};
	}
	const long sz = std::ftell(fp);
	if (sz <= 0 || static_cast<size_t>(sz) > kMaxPipelineCacheBytes)
	{
		std::fclose(fp);
		return {};
	}
	std::rewind(fp);
	std::vector<uint8_t> data(static_cast<size_t>(sz));
	if (std::fread(data.data(), 1u, data.size(), fp) != data.size())
	{
		std::fclose(fp);
		return {};
	}
	std::fclose(fp);
	return data;
}

void savePipelineCacheFile(const std::string &path, const std::vector<uint8_t> &data)
{
	if (path.empty() || data.empty() || data.size() > kMaxPipelineCacheBytes)
	{
		return;
	}
	const std::string tmpPath = path + ".tmp";
	FILE *fp = std::fopen(tmpPath.c_str(), "wb");
	if (!fp)
	{
		return;
	}
	const bool ok = (std::fwrite(data.data(), 1u, data.size(), fp) == data.size()) && (std::fflush(fp) == 0);
	std::fclose(fp);
	if (ok)
	{
		std::rename(tmpPath.c_str(), path.c_str());
	}
	else
	{
		std::remove(tmpPath.c_str());
	}
}

std::atomic<VulkanBackend *> g_activeVulkanBackend{ nullptr };

#ifdef SAGE_USE_SDL3
// GeneralsX @bugfix Mr. Meeseeks 18/12/2026 External host windows (e.g. Qt Viewport3D) do not pump SDL X11 ConfigureNotify events, so rely on swapchainDesc dimensions instead of stale SDL_GetWindowSizeInPixels.
bool isExternalWindow(SDL_Window *window)
{
	return window != nullptr && (SDL_GetWindowFlags(window) & SDL_WINDOW_EXTERNAL) != 0;
}
#endif

#ifndef VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME
#define VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME "VK_KHR_portability_enumeration"
#endif
#ifndef VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR
#define VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR 0x00000001
#endif
#ifndef VK_KHR_PORTABILITY_SUBSET_EXTENSION_NAME
#define VK_KHR_PORTABILITY_SUBSET_EXTENSION_NAME "VK_KHR_portability_subset"
#endif

uint32_t floatToBits(float f)
{
	uint32_t bits = 0u;
	std::memcpy(&bits, &f, sizeof(bits));
	return bits;
}

uint64_t makeDepthKey(uint32_t width, uint32_t height)
{
	return (static_cast<uint64_t>(width) << 32) | static_cast<uint64_t>(height);
}

struct RenderPassKey
{
	uint32_t colorFormat = 0u;
	uint32_t depthFormat = 0u;
	uint8_t sampleCount = 1u;
	bool resolveToSwapchain = false;
	uint8_t colorLoadOp = 0u;
	uint8_t depthLoadOp = 0u;
	uint8_t stencilLoadOp = 0u;
	bool isOffscreen = false;

	bool operator==(const RenderPassKey &other) const
	{
		return colorFormat == other.colorFormat &&
			depthFormat == other.depthFormat &&
			sampleCount == other.sampleCount &&
			resolveToSwapchain == other.resolveToSwapchain &&
			colorLoadOp == other.colorLoadOp &&
			depthLoadOp == other.depthLoadOp &&
			stencilLoadOp == other.stencilLoadOp &&
			isOffscreen == other.isOffscreen;
	}
};

struct RenderPassKeyHash
{
	size_t operator()(const RenderPassKey &k) const
	{
		size_t h = 14695981039346656037ull;
		auto mix = [&h](uint64_t v) {
			h ^= v;
			h *= 1099511628211ull;
		};
		mix(k.colorFormat);
		mix(k.depthFormat);
		mix(k.sampleCount);
		mix(k.resolveToSwapchain ? 1ull : 0ull);
		mix(k.colorLoadOp);
		mix(k.depthLoadOp);
		mix(k.stencilLoadOp);
		mix(k.isOffscreen ? 1ull : 0ull);
		return h;
	}
};

struct PipelineKey
{
	bool isFfp = false;
	uint8_t instancingMode = 0u; // 0=none, 1=rigid, 2=billboard
	uint8_t combinerVariant = 0u; // 0=full, 1=no_discard, 2=fast_tex0_mod, 3=fast_diffuse
	RHI::VertexShaderHandle customVertexShader = RHI::kInvalidVertexShader;
	RHI::PixelShaderHandle customPixelShader = RHI::kInvalidPixelShader;
	uint32_t colorFormat = 0u;
	uint32_t depthFormat = 0u;
	uint8_t sampleCount = 1u;
	bool resolveToSwapchain = false;
	bool isOffscreen = false;
	uint32_t topology = 0u;
	bool alphaBlendEnable = false;
	uint8_t srcBlend = 0u;
	uint8_t dstBlend = 0u;
	uint8_t blendOp = 0u;
	uint8_t colorWriteMask = 0x0fu;
	bool depthTestEnable = true;
	bool depthWriteEnable = true;
	uint8_t depthFunc = 0u;
	uint8_t cullMode = 0u;
	uint8_t fillMode = 2u;
	bool zBiasEnable = false;
	bool stencilEnable = false;
	uint8_t stencilFunc = 0u;
	uint8_t stencilFail = 0u;
	uint8_t stencilDepthFail = 0u;
	uint8_t stencilPass = 0u;
	RHI::GfxVertexLayout layout = {};

	bool operator==(const PipelineKey &other) const
	{
		if (isFfp != other.isFfp ||
			instancingMode != other.instancingMode ||
			combinerVariant != other.combinerVariant ||
			customVertexShader != other.customVertexShader ||
			customPixelShader != other.customPixelShader ||
			colorFormat != other.colorFormat ||
			depthFormat != other.depthFormat ||
			sampleCount != other.sampleCount ||
			resolveToSwapchain != other.resolveToSwapchain ||
			isOffscreen != other.isOffscreen ||
			topology != other.topology ||
			alphaBlendEnable != other.alphaBlendEnable ||
			srcBlend != other.srcBlend ||
			dstBlend != other.dstBlend ||
			blendOp != other.blendOp ||
			colorWriteMask != other.colorWriteMask ||
			depthTestEnable != other.depthTestEnable ||
			depthWriteEnable != other.depthWriteEnable ||
			depthFunc != other.depthFunc ||
			cullMode != other.cullMode ||
			fillMode != other.fillMode ||
			zBiasEnable != other.zBiasEnable ||
			stencilEnable != other.stencilEnable ||
			stencilFunc != other.stencilFunc ||
			stencilFail != other.stencilFail ||
			stencilDepthFail != other.stencilDepthFail ||
			stencilPass != other.stencilPass)
		{
			return false;
		}
		if ((!isFfp && customVertexShader == RHI::kInvalidVertexShader) ||
			(isFfp && instancingMode == 2u))
		{
			return true;
		}
		if (customVertexShader != RHI::kInvalidVertexShader)
		{
			return layout.stride == other.layout.stride;
		}
		if (layout.fvfKey != other.layout.fvfKey ||
			layout.stride != other.layout.stride ||
			layout.preTransformed != other.layout.preTransformed ||
			layout.attributeCount != other.layout.attributeCount)
		{
			return false;
		}
		for (uint32_t i = 0u; i < layout.attributeCount; ++i)
		{
			if (layout.attributes[i].semantic != other.layout.attributes[i].semantic ||
				layout.attributes[i].format != other.layout.attributes[i].format ||
				layout.attributes[i].offset != other.layout.attributes[i].offset)
			{
				return false;
			}
		}
		return true;
	}
};

struct PipelineKeyHash
{
	size_t operator()(const PipelineKey &key) const
	{
		size_t h = 14695981039346656037ull;
		auto mix = [&h](uint64_t v) {
			h ^= v;
			h *= 1099511628211ull;
		};
		mix(key.isFfp ? 1ull : 0ull);
		mix(key.instancingMode);
		mix(key.combinerVariant);
		mix(key.customVertexShader);
		mix(key.customPixelShader);
		mix(key.colorFormat);
		mix(key.depthFormat);
		mix(key.sampleCount);
		mix(key.resolveToSwapchain ? 1ull : 0ull);
		mix(key.isOffscreen ? 1ull : 0ull);
		mix(key.topology);
		mix(key.alphaBlendEnable ? 1ull : 0ull);
		mix(key.srcBlend);
		mix(key.dstBlend);
		mix(key.blendOp);
		mix(key.colorWriteMask);
		mix(key.depthTestEnable ? 1ull : 0ull);
		mix(key.depthWriteEnable ? 1ull : 0ull);
		mix(key.depthFunc);
		mix(key.cullMode);
		mix(key.fillMode);
		mix(key.zBiasEnable ? 1ull : 0ull);
		mix(key.stencilEnable ? 1ull : 0ull);
		mix(key.stencilFunc);
		mix(key.stencilFail);
		mix(key.stencilDepthFail);
		mix(key.stencilPass);
		if (key.isFfp && key.instancingMode != 2u)
		{
			mix(key.layout.fvfKey);
			mix(key.layout.stride);
			mix(key.layout.preTransformed ? 1ull : 0ull);
			mix(key.layout.attributeCount);
			for (uint32_t i = 0u; i < key.layout.attributeCount; ++i)
			{
				mix(static_cast<uint64_t>(key.layout.attributes[i].semantic));
				mix(static_cast<uint64_t>(key.layout.attributes[i].format));
				mix(key.layout.attributes[i].offset);
			}
		}
		return h;
	}
};

struct FramebufferKey
{
	VkRenderPass renderPass = VK_NULL_HANDLE;
	VkImageView colorView = VK_NULL_HANDLE;
	VkImageView depthView = VK_NULL_HANDLE;
	VkImageView resolveView = VK_NULL_HANDLE;
	uint32_t width = 0u;
	uint32_t height = 0u;

	bool operator==(const FramebufferKey &other) const
	{
		return renderPass == other.renderPass &&
			colorView == other.colorView &&
			depthView == other.depthView &&
			resolveView == other.resolveView &&
			width == other.width &&
			height == other.height;
	}
};

struct FramebufferKeyHash
{
	size_t operator()(const FramebufferKey &k) const
	{
		size_t h = 14695981039346656037ull;
		auto mix = [&h](uint64_t v) {
			h ^= v;
			h *= 1099511628211ull;
		};
		mix(reinterpret_cast<uint64_t>(k.renderPass));
		mix(reinterpret_cast<uint64_t>(k.colorView));
		mix(reinterpret_cast<uint64_t>(k.depthView));
		mix(reinterpret_cast<uint64_t>(k.resolveView));
		mix(k.width);
		mix(k.height);
		return h;
	}
};

struct VkSamplerKey
{
	uint8_t addressU = 0;
	uint8_t addressV = 0;
	uint8_t magFilter = 0;
	uint8_t minFilter = 0;
	uint8_t mipFilter = 0;
	uint8_t mipDisable = 0;
	uint8_t anisotropic = 0;
	uint8_t maxMipLevel = 0;
	uint8_t maxAnisotropy = 1;
	uint32_t mipLodBiasBits = 0;
	uint32_t borderColor = 0;

	bool operator==(const VkSamplerKey &o) const
	{
		return addressU == o.addressU &&
			addressV == o.addressV &&
			magFilter == o.magFilter &&
			minFilter == o.minFilter &&
			mipFilter == o.mipFilter &&
			mipDisable == o.mipDisable &&
			anisotropic == o.anisotropic &&
			maxMipLevel == o.maxMipLevel &&
			maxAnisotropy == o.maxAnisotropy &&
			mipLodBiasBits == o.mipLodBiasBits &&
			borderColor == o.borderColor;
	}
};

struct VkSamplerKeyHash
{
	size_t operator()(const VkSamplerKey &k) const noexcept
	{
		size_t h = static_cast<size_t>(k.addressU) |
			(static_cast<size_t>(k.addressV) << 3) |
			(static_cast<size_t>(k.magFilter) << 6) |
			(static_cast<size_t>(k.minFilter) << 8) |
			(static_cast<size_t>(k.mipFilter) << 10) |
			(static_cast<size_t>(k.mipDisable) << 12) |
			(static_cast<size_t>(k.anisotropic) << 13) |
			(static_cast<size_t>(k.maxMipLevel) << 16) |
			(static_cast<size_t>(k.maxAnisotropy) << 24);
		h ^= static_cast<size_t>(k.mipLodBiasBits) * 0x9e3779b9u;
		h ^= static_cast<size_t>(k.borderColor) * 0x85ebca6bu;
		return h;
	}
};

// GeneralsX @performance Mr. Meeseeks 25/12/2026 Persistent Set 1 sampler descriptor key (no UBOs)
struct SamplerDescriptorKey
{
	std::array<VkImageView, 4> views = {};
	std::array<VkSampler, 4> samplers = {};

	bool operator==(const SamplerDescriptorKey &other) const
	{
		return views == other.views && samplers == other.samplers;
	}
};

struct SamplerDescriptorKeyHash
{
	size_t operator()(const SamplerDescriptorKey &k) const
	{
		size_t h = 14695981039346656037ull;
		for (size_t i = 0u; i < 4u; ++i)
		{
			h ^= reinterpret_cast<uint64_t>(k.views[i]);
			h *= 1099511628211ull;
			h ^= reinterpret_cast<uint64_t>(k.samplers[i]);
			h *= 1099511628211ull;
		}
		return h;
	}
};

struct OverflowUboSetKey
{
	VkBuffer vsBuffer = VK_NULL_HANDLE;
	VkBuffer psBuffer = VK_NULL_HANDLE;
	bool isCustomPs = false;

	bool operator==(const OverflowUboSetKey &other) const
	{
		return vsBuffer == other.vsBuffer && psBuffer == other.psBuffer && isCustomPs == other.isCustomPs;
	}
};

struct OverflowUboSetKeyHash
{
	size_t operator()(const OverflowUboSetKey &k) const
	{
		size_t h = reinterpret_cast<uint64_t>(k.vsBuffer);
		h ^= reinterpret_cast<uint64_t>(k.psBuffer) * 0x9e3779b97f4a7c15ull;
		h ^= k.isCustomPs ? 0xbf58476d1ce4e5b9ull : 0u;
		return h;
	}
};

VkBlendFactor toVkBlendFactorRgb(RHI::GfxBlendFactor factor)
{
	switch (factor)
	{
		case RHI::GfxBlendFactor::Zero:        return VK_BLEND_FACTOR_ZERO;
		case RHI::GfxBlendFactor::One:         return VK_BLEND_FACTOR_ONE;
		case RHI::GfxBlendFactor::SrcColor:    return VK_BLEND_FACTOR_SRC_COLOR;
		case RHI::GfxBlendFactor::InvSrcColor: return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
		case RHI::GfxBlendFactor::SrcAlpha:    return VK_BLEND_FACTOR_SRC_ALPHA;
		case RHI::GfxBlendFactor::InvSrcAlpha: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
		case RHI::GfxBlendFactor::DstAlpha:    return VK_BLEND_FACTOR_DST_ALPHA;
		case RHI::GfxBlendFactor::InvDstAlpha: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
		case RHI::GfxBlendFactor::DstColor:    return VK_BLEND_FACTOR_DST_COLOR;
		case RHI::GfxBlendFactor::InvDstColor: return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
		default:                               return VK_BLEND_FACTOR_ONE;
	}
}

VkBlendFactor toVkBlendFactorAlpha(RHI::GfxBlendFactor factor)
{
	switch (factor)
	{
		case RHI::GfxBlendFactor::Zero:        return VK_BLEND_FACTOR_ZERO;
		case RHI::GfxBlendFactor::One:         return VK_BLEND_FACTOR_ONE;
		case RHI::GfxBlendFactor::SrcColor:
		case RHI::GfxBlendFactor::SrcAlpha:    return VK_BLEND_FACTOR_SRC_ALPHA;
		case RHI::GfxBlendFactor::InvSrcColor:
		case RHI::GfxBlendFactor::InvSrcAlpha: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
		case RHI::GfxBlendFactor::DstColor:
		case RHI::GfxBlendFactor::DstAlpha:    return VK_BLEND_FACTOR_DST_ALPHA;
		case RHI::GfxBlendFactor::InvDstColor:
		case RHI::GfxBlendFactor::InvDstAlpha: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
		default:                               return VK_BLEND_FACTOR_ONE;
	}
}

VkBlendOp toVkBlendOp(RHI::GfxBlendOp op)
{
	switch (op)
	{
		case RHI::GfxBlendOp::Subtract:    return VK_BLEND_OP_SUBTRACT;
		case RHI::GfxBlendOp::RevSubtract: return VK_BLEND_OP_REVERSE_SUBTRACT;
		case RHI::GfxBlendOp::Min:         return VK_BLEND_OP_MIN;
		case RHI::GfxBlendOp::Max:         return VK_BLEND_OP_MAX;
		case RHI::GfxBlendOp::Add:
		default:                           return VK_BLEND_OP_ADD;
	}
}

VkPolygonMode toVkPolygonMode(RHI::GfxFillMode mode)
{
	switch (mode)
	{
		case RHI::GfxFillMode::Point:     return VK_POLYGON_MODE_POINT;
		case RHI::GfxFillMode::Wireframe: return VK_POLYGON_MODE_LINE;
		case RHI::GfxFillMode::Solid:
		default:                          return VK_POLYGON_MODE_FILL;
	}
}

VkCompareOp toVkCompareOp(RHI::GfxCompareFunc func)
{
	switch (func)
	{
		case RHI::GfxCompareFunc::Never:        return VK_COMPARE_OP_NEVER;
		case RHI::GfxCompareFunc::Less:         return VK_COMPARE_OP_LESS;
		case RHI::GfxCompareFunc::Equal:        return VK_COMPARE_OP_EQUAL;
		case RHI::GfxCompareFunc::LessEqual:    return VK_COMPARE_OP_LESS_OR_EQUAL;
		case RHI::GfxCompareFunc::Greater:      return VK_COMPARE_OP_GREATER;
		case RHI::GfxCompareFunc::NotEqual:     return VK_COMPARE_OP_NOT_EQUAL;
		case RHI::GfxCompareFunc::GreaterEqual: return VK_COMPARE_OP_GREATER_OR_EQUAL;
		default:                                return VK_COMPARE_OP_ALWAYS;
	}
}

VkStencilOp toVkStencilOp(RHI::GfxStencilOp op)
{
	switch (op)
	{
		case RHI::GfxStencilOp::Zero:     return VK_STENCIL_OP_ZERO;
		case RHI::GfxStencilOp::Replace:  return VK_STENCIL_OP_REPLACE;
		case RHI::GfxStencilOp::IncrSat:  return VK_STENCIL_OP_INCREMENT_AND_CLAMP;
		case RHI::GfxStencilOp::DecrSat:  return VK_STENCIL_OP_DECREMENT_AND_CLAMP;
		case RHI::GfxStencilOp::Invert:   return VK_STENCIL_OP_INVERT;
		case RHI::GfxStencilOp::IncrWrap: return VK_STENCIL_OP_INCREMENT_AND_WRAP;
		case RHI::GfxStencilOp::DecrWrap: return VK_STENCIL_OP_DECREMENT_AND_WRAP;
		default:                          return VK_STENCIL_OP_KEEP;
	}
}

VkSamplerAddressMode toVkAddressMode(RHI::GfxAddressMode mode)
{
	switch (mode)
	{
		case RHI::GfxAddressMode::Mirror: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
		case RHI::GfxAddressMode::Clamp:  return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		case RHI::GfxAddressMode::Border: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
		default:                          return VK_SAMPLER_ADDRESS_MODE_REPEAT;
	}
}

VkBorderColor toVkBorderColor(uint32_t argb)
{
	const uint32_t alpha = (argb >> 24) & 0xffu;
	if (alpha == 0u)
	{
		return VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
	}
	const uint32_t rgb = argb & 0x00ffffffu;
	return (rgb >= 0x00808080u) ? VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE : VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
}

VkPrimitiveTopology toVkTopology(RHI::GfxPrimitiveTopology topology)
{
	switch (topology)
	{
		case RHI::GfxPrimitiveTopology::PointList:     return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
		case RHI::GfxPrimitiveTopology::LineList:      return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
		case RHI::GfxPrimitiveTopology::LineStrip:     return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
		case RHI::GfxPrimitiveTopology::TriangleStrip: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
		case RHI::GfxPrimitiveTopology::TriangleList:
		default:                                       return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
	}
}

VkFormat toVkFormat(RHI::GfxPixelFormat format, VkFormat preferredDepth)
{
	switch (format)
	{
		case RHI::GfxPixelFormat::RGBA8Unorm:     return VK_FORMAT_R8G8B8A8_UNORM;
		case RHI::GfxPixelFormat::BGRA8Unorm:     return VK_FORMAT_B8G8R8A8_UNORM;
		case RHI::GfxPixelFormat::BC1RGBAUnorm:   return VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
		case RHI::GfxPixelFormat::BC2RGBAUnorm:   return VK_FORMAT_BC2_UNORM_BLOCK;
		case RHI::GfxPixelFormat::BC3RGBAUnorm:   return VK_FORMAT_BC3_UNORM_BLOCK;
		case RHI::GfxPixelFormat::Depth24Stencil8: return preferredDepth;
		default:                                  return VK_FORMAT_UNDEFINED;
	}
}

bool isCompressedFormat(RHI::GfxPixelFormat format)
{
	return format == RHI::GfxPixelFormat::BC1RGBAUnorm ||
		format == RHI::GfxPixelFormat::BC2RGBAUnorm ||
		format == RHI::GfxPixelFormat::BC3RGBAUnorm;
}

uint32_t attribLocationForSemantic(RHI::GfxVertexAttrSemantic semantic)
{
	switch (semantic)
	{
		case RHI::GfxVertexAttrSemantic::Position:
		case RHI::GfxVertexAttrSemantic::PositionRHW: return 0u;
		case RHI::GfxVertexAttrSemantic::Normal:      return 1u;
		case RHI::GfxVertexAttrSemantic::Diffuse:     return 2u;
		case RHI::GfxVertexAttrSemantic::Specular:    return 3u;
		case RHI::GfxVertexAttrSemantic::TexCoord0:   return 4u;
		case RHI::GfxVertexAttrSemantic::TexCoord1:   return 5u;
		case RHI::GfxVertexAttrSemantic::TexCoord2:   return 6u;
		case RHI::GfxVertexAttrSemantic::TexCoord3:   return 7u;
		default:                                      return 0u;
	}
}

VkFormat toVkVertexFormat(RHI::GfxVertexAttrFormat format)
{
	switch (format)
	{
		case RHI::GfxVertexAttrFormat::Float1:     return VK_FORMAT_R32_SFLOAT;
		case RHI::GfxVertexAttrFormat::Float2:     return VK_FORMAT_R32G32_SFLOAT;
		case RHI::GfxVertexAttrFormat::Float3:     return VK_FORMAT_R32G32B32_SFLOAT;
		case RHI::GfxVertexAttrFormat::Float4:     return VK_FORMAT_R32G32B32A32_SFLOAT;
		case RHI::GfxVertexAttrFormat::ColorBGRA8: return VK_FORMAT_R8G8B8A8_UNORM;
		default:                                   return VK_FORMAT_R32G32B32A32_SFLOAT;
	}
}

uint32_t fvfFlagsFromLayout(const RHI::GfxVertexLayout &layout)
{
	uint32_t flags = layout.preTransformed ? kVulkanFvfFlag_PreTransformed : 0u;
	for (uint32_t i = 0u; i < layout.attributeCount; ++i)
	{
		switch (layout.attributes[i].semantic)
		{
			case RHI::GfxVertexAttrSemantic::Normal:   flags |= kVulkanFvfFlag_HasNormal; break;
			case RHI::GfxVertexAttrSemantic::Diffuse:  flags |= kVulkanFvfFlag_HasDiffuse; break;
			case RHI::GfxVertexAttrSemantic::Specular: flags |= kVulkanFvfFlag_HasSpecular; break;
			default: break;
		}
	}
	return flags;
}

GpuDeviceKind toGpuDeviceKind(VkPhysicalDeviceType type)
{
	switch (type)
	{
		case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:   return GpuDeviceKind::Discrete;
		case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return GpuDeviceKind::Integrated;
		case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:    return GpuDeviceKind::Virtual;
		case VK_PHYSICAL_DEVICE_TYPE_CPU:            return GpuDeviceKind::Cpu;
		default:                                     return GpuDeviceKind::Other;
	}
}

bool viewportsEqual(const RHI::GfxViewport &a, const RHI::GfxViewport &b)
{
	return a.x == b.x &&
		a.y == b.y &&
		a.width == b.width &&
		a.height == b.height &&
		a.minZ == b.minZ &&
		a.maxZ == b.maxZ;
}

// GeneralsX @performance Mr. Meeseeks 25/12/2026 Minimal slab sub-allocator avoiding per-resource vkAllocateMemory
struct GpuMemorySubAlloc
{
	VkDeviceMemory memory = VK_NULL_HANDLE;
	VkDeviceSize offset = 0u;
	VkDeviceSize size = 0u;
	void *mapped = nullptr;
	uint32_t blockIndex = UINT32_MAX;
	bool isDedicated = false;
};

struct VulkanMemoryAllocator
{
	struct FreeRange
	{
		VkDeviceSize offset = 0u;
		VkDeviceSize size = 0u;
	};

	struct Block
	{
		VkDeviceMemory memory = VK_NULL_HANDLE;
		VkDeviceSize size = 0u;
		uint32_t memoryTypeIndex = 0u;
		bool hostVisible = false;
		bool isLinear = true;
		void *mappedBase = nullptr;
		std::vector<FreeRange> freeList;
	};

	VulkanFunctions *vk = nullptr;
	VkDevice device = VK_NULL_HANDLE;
	std::vector<Block> blocks;
	uint64_t totalVkAllocations = 0u;
	uint64_t activeVkAllocations = 0u;
	uint64_t totalSubAllocations = 0u;

	void init(VulkanFunctions *vkFns, VkDevice dev)
	{
		vk = vkFns;
		device = dev;
	}

	static VkDeviceSize alignUp(VkDeviceSize v, VkDeviceSize align)
	{
		const VkDeviceSize a = align > 0u ? align : 1u;
		return ((v + a - 1u) / a) * a;
	}

	bool allocate(
		const VkMemoryRequirements &req,
		uint32_t memTypeIndex,
		bool hostVisible,
		bool isLinear,
		bool mapMemory,
		GpuMemorySubAlloc &outAlloc)
	{
		outAlloc = {};
		if (!vk || !device || req.size == 0u)
		{
			return false;
		}
		const VkDeviceSize slabSize = hostVisible ? kHostVisibleSlabBytes : kDeviceLocalSlabBytes;
		const VkDeviceSize dedicatedThreshold = slabSize / 4u;
		if (req.size > dedicatedThreshold)
		{
			VkMemoryAllocateInfo mai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size, memTypeIndex };
			VkDeviceMemory mem = VK_NULL_HANDLE;
			if (vk->vkAllocateMemory(device, &mai, nullptr, &mem) != VK_SUCCESS || !mem)
			{
				return false;
			}
			void *mapped = nullptr;
			if (mapMemory)
			{
				if (vk->vkMapMemory(device, mem, 0u, req.size, 0u, &mapped) != VK_SUCCESS)
				{
					vk->vkFreeMemory(device, mem, nullptr);
					return false;
				}
			}
			++totalVkAllocations;
			++activeVkAllocations;
			outAlloc.memory = mem;
			outAlloc.offset = 0u;
			outAlloc.size = req.size;
			outAlloc.mapped = mapped;
			outAlloc.blockIndex = UINT32_MAX;
			outAlloc.isDedicated = true;
			return true;
		}

		auto trySubAllocFromBlock = [&](uint32_t bIdx) -> bool {
			Block &b = blocks[bIdx];
			if (!b.memory || b.memoryTypeIndex != memTypeIndex || b.hostVisible != hostVisible || b.isLinear != isLinear)
			{
				return false;
			}
			if (mapMemory && !b.mappedBase)
			{
				return false;
			}
			for (size_t i = 0u; i < b.freeList.size(); ++i)
			{
				FreeRange &r = b.freeList[i];
				const VkDeviceSize alignedStart = alignUp(r.offset, req.alignment);
				const VkDeviceSize pad = alignedStart - r.offset;
				if (pad > r.size || (r.size - pad) < req.size)
				{
					continue;
				}
				const VkDeviceSize usedEnd = alignedStart + req.size;
				const VkDeviceSize rangeEnd = r.offset + r.size;
				if (pad > 0u && usedEnd < rangeEnd)
				{
					r.size = pad;
					b.freeList.insert(b.freeList.begin() + static_cast<ptrdiff_t>(i + 1u), FreeRange{ usedEnd, rangeEnd - usedEnd });
				}
				else if (pad > 0u)
				{
					r.size = pad;
				}
				else if (usedEnd < rangeEnd)
				{
					r.offset = usedEnd;
					r.size = rangeEnd - usedEnd;
				}
				else
				{
					b.freeList.erase(b.freeList.begin() + static_cast<ptrdiff_t>(i));
				}
				outAlloc.memory = b.memory;
				outAlloc.offset = alignedStart;
				outAlloc.size = req.size;
				outAlloc.mapped = (mapMemory && b.mappedBase)
					? static_cast<uint8_t *>(b.mappedBase) + alignedStart
					: nullptr;
				outAlloc.blockIndex = bIdx;
				outAlloc.isDedicated = false;
				++totalSubAllocations;
				return true;
			}
			return false;
		};

		for (uint32_t i = 0u; i < static_cast<uint32_t>(blocks.size()); ++i)
		{
			if (trySubAllocFromBlock(i))
			{
				return true;
			}
		}

		// Allocate a new slab block
		VkMemoryAllocateInfo mai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, slabSize, memTypeIndex };
		VkDeviceMemory mem = VK_NULL_HANDLE;
		if (vk->vkAllocateMemory(device, &mai, nullptr, &mem) != VK_SUCCESS || !mem)
		{
			return false;
		}
		void *mappedBase = nullptr;
		if (hostVisible)
		{
			if (vk->vkMapMemory(device, mem, 0u, slabSize, 0u, &mappedBase) != VK_SUCCESS)
			{
				vk->vkFreeMemory(device, mem, nullptr);
				return false;
			}
		}
		++totalVkAllocations;
		++activeVkAllocations;

		Block b;
		b.memory = mem;
		b.size = slabSize;
		b.memoryTypeIndex = memTypeIndex;
		b.hostVisible = hostVisible;
		b.isLinear = isLinear;
		b.mappedBase = mappedBase;
		b.freeList.push_back(FreeRange{ 0u, slabSize });

		uint32_t slotIdx = UINT32_MAX;
		for (uint32_t i = 0u; i < static_cast<uint32_t>(blocks.size()); ++i)
		{
			if (!blocks[i].memory)
			{
				blocks[i] = std::move(b);
				slotIdx = i;
				break;
			}
		}
		if (slotIdx == UINT32_MAX)
		{
			slotIdx = static_cast<uint32_t>(blocks.size());
			blocks.push_back(std::move(b));
		}
		if (!trySubAllocFromBlock(slotIdx))
		{
			if (blocks[slotIdx].mappedBase)
			{
				vk->vkUnmapMemory(device, blocks[slotIdx].memory);
			}
			vk->vkFreeMemory(device, blocks[slotIdx].memory, nullptr);
			blocks[slotIdx] = {};
			if (activeVkAllocations > 0u) --activeVkAllocations;
			return false;
		}
		return true;
	}

	void free(GpuMemorySubAlloc &alloc)
	{
		if (!alloc.memory || !vk || !device)
		{
			alloc = {};
			return;
		}
		if (alloc.isDedicated)
		{
			if (alloc.mapped)
			{
				vk->vkUnmapMemory(device, alloc.memory);
			}
			vk->vkFreeMemory(device, alloc.memory, nullptr);
			if (activeVkAllocations > 0u) --activeVkAllocations;
			alloc = {};
			return;
		}
		if (alloc.blockIndex < blocks.size())
		{
			Block &b = blocks[alloc.blockIndex];
			if (b.memory == alloc.memory)
			{
				auto &fl = b.freeList;
				const FreeRange ins{ alloc.offset, alloc.size };
				auto it = std::lower_bound(fl.begin(), fl.end(), ins.offset,
					[](const FreeRange &a, VkDeviceSize off) { return a.offset < off; });
				it = fl.insert(it, ins);
				// Coalesce with next
				if (it + 1 != fl.end() && it->offset + it->size == (it + 1)->offset)
				{
					it->size += (it + 1)->size;
					fl.erase(it + 1);
				}
				// Coalesce with prev
				if (it != fl.begin() && (it - 1)->offset + (it - 1)->size == it->offset)
				{
					(it - 1)->size += it->size;
					fl.erase(it);
				}
				// Keep at most one warm empty block per (memType, isLinear) pool
				if (fl.size() == 1u && fl[0].offset == 0u && fl[0].size == b.size)
				{
					uint32_t emptySamePool = 0u;
					for (const Block &other : blocks)
					{
						if (other.memory && other.memoryTypeIndex == b.memoryTypeIndex &&
							other.hostVisible == b.hostVisible && other.isLinear == b.isLinear &&
							other.freeList.size() == 1u && other.freeList[0].offset == 0u && other.freeList[0].size == other.size)
						{
							++emptySamePool;
						}
					}
					if (emptySamePool > 1u)
					{
						if (b.mappedBase)
						{
							vk->vkUnmapMemory(device, b.memory);
						}
						vk->vkFreeMemory(device, b.memory, nullptr);
						b = {};
						if (activeVkAllocations > 0u) --activeVkAllocations;
					}
				}
			}
		}
		alloc = {};
	}

	void destroyAll()
	{
		if (vk && device)
		{
			for (Block &b : blocks)
			{
				if (b.memory)
				{
					if (b.mappedBase)
					{
						vk->vkUnmapMemory(device, b.memory);
					}
					vk->vkFreeMemory(device, b.memory, nullptr);
					b = {};
				}
			}
		}
		blocks.clear();
		activeVkAllocations = 0u;
	}
};

struct VkBufferAllocation
{
	VkBuffer buffer = VK_NULL_HANDLE;
	GpuMemorySubAlloc memAlloc;
	void *mapped = nullptr;
	VkDeviceSize size = 0u;
	uint64_t lastUsedFrame = 0u;
};

struct RetiredBufferEntry
{
	VkBufferAllocation alloc;
	uint64_t retireAfterFrame = 0u;
};

struct RetiredImageEntry
{
	VkImage image = VK_NULL_HANDLE;
	GpuMemorySubAlloc memAlloc;
	std::vector<VkImageView> views;
	uint64_t retireAfterFrame = 0u;
};

struct RetiredFramebufferEntry
{
	VkFramebuffer fb = VK_NULL_HANDLE;
	uint64_t retireAfterFrame = 0u;
};

struct RetiredDescriptorSetEntry
{
	VkDescriptorSet set = VK_NULL_HANDLE;
	VkDescriptorPool pool = VK_NULL_HANDLE;
	uint64_t retireAfterFrame = 0u;
};

struct PersistentSamplerSet
{
	VkDescriptorSet set = VK_NULL_HANDLE;
	VkDescriptorPool pool = VK_NULL_HANDLE;
	std::array<VkImageView, 4> views = {};
};

struct DepthTargetAllocation
{
	VkImage image = VK_NULL_HANDLE;
	GpuMemorySubAlloc memAlloc;
	VkImageView view = VK_NULL_HANDLE;
	VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
};

struct VkTextureResource
{
	VkImage image = VK_NULL_HANDLE;
	GpuMemorySubAlloc memAlloc;
	VkImageView view = VK_NULL_HANDLE;
	std::vector<VkImageView> mipViews;
	std::vector<VkImageLayout> mipLayouts;
	VkFormat vkFormat = VK_FORMAT_UNDEFINED;
	bool isDepth = false;
	uint64_t lastUsedInFrame = 0u;
	RHI::GfxTextureDesc desc;
};

struct VkBufferResource
{
	VkBufferAllocation active;
	std::vector<VkBufferAllocation> pool;
	size_t activePoolIndex = 0u;
	bool deviceLocal = false;
	bool hostMapped = false;
	uint64_t lastUsedInFrame = 0u;
	RHI::GfxBufferDesc desc;
};

struct TextureSlot
{
	bool alive = false;
	VkTextureResource res;
};

struct BufferSlot
{
	bool alive = false;
	VkBufferResource res;
};

struct FrameSlot
{
	VkCommandPool cmdPool = VK_NULL_HANDLE;
	VkCommandBuffer cmdBuffer = VK_NULL_HANDLE;
	VkCommandBuffer prePassCmdBuffer = VK_NULL_HANDLE;
	bool prePassCmdOpen = false;
	bool prePassCmdHasWork = false;
	VkFence inFlightFence = VK_NULL_HANDLE;
	bool fenceSignaled = true;
	VkSemaphore imageAvailableSem = VK_NULL_HANDLE;
	bool imageAvailableConsumed = false;
	VkDescriptorSet uboSetCombiner = VK_NULL_HANDLE;
	VkDescriptorSet uboSetCustomPs = VK_NULL_HANDLE;
	VkDescriptorPool overflowUboPool = VK_NULL_HANDLE;
	std::unordered_map<OverflowUboSetKey, VkDescriptorSet, OverflowUboSetKeyHash> overflowUboSets;
	VkBufferAllocation uniformRing;
	std::vector<VkBufferAllocation> overflowUniformRings;
	size_t uniformOffset = 0u;
	VkBufferAllocation canonicalRing;
	std::vector<VkBufferAllocation> overflowCanonicalRings;
	size_t canonicalOffset = 0u;
	VkBufferAllocation stagingRing;
	std::vector<VkBufferAllocation> overflowStagingRings;
	size_t stagingOffset = 0u;
	VkQueryPool timestampPool = VK_NULL_HANDLE;
	bool timestampWritten = false;
	uint64_t frameId = 0u;
};

} // namespace

struct VulkanBackend::Impl
{
	std::string *externalErrorSink = nullptr;
	SDL_Window *window = nullptr;
	VulkanFunctions vk;
	VkInstance instance = VK_NULL_HANDLE;
	bool instanceOwned = false;
	VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
	VkPhysicalDeviceProperties physProps = {};
	VkPhysicalDeviceFeatures physFeatures = {};
	VkPhysicalDeviceMemoryProperties physMemProps = {};
	VkFormat depthFormat = VK_FORMAT_D32_SFLOAT_S8_UINT;
	VkSurfaceKHR surface = VK_NULL_HANDLE;
	uint32_t graphicsQueueFamily = UINT32_MAX;
	uint32_t presentQueueFamily = UINT32_MAX;
	VkDevice device = VK_NULL_HANDLE;
	VkQueue graphicsQueue = VK_NULL_HANDLE;
	VkQueue presentQueue = VK_NULL_HANDLE;
	VkPipelineCache pipelineCacheObj = VK_NULL_HANDLE;
	std::string pipelineCachePath;

	VkSwapchainKHR swapchain = VK_NULL_HANDLE;
	VkFormat swapchainFormat = VK_FORMAT_B8G8R8A8_UNORM;
	VkExtent2D swapchainExtent = { 1024u, 768u };
	bool swapchainSupportsTransferSrc = false;
	std::vector<VkImage> swapchainImages;
	std::vector<VkImageView> swapchainViews;
	std::vector<VkImageLayout> swapchainLayouts;
	std::vector<VkSemaphore> renderFinishedSems;
	bool swapchainOutOfDate = false;

	DepthTargetAllocation mainDepth;
	VkImage msaaColorImage = VK_NULL_HANDLE;
	GpuMemorySubAlloc msaaColorAlloc;
	VkImageView msaaColorView = VK_NULL_HANDLE;
	VkImageLayout msaaColorLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	DepthTargetAllocation msaaDepth;
	uint32_t msaaWidth = 0u;
	uint32_t msaaHeight = 0u;
	std::unordered_map<uint64_t, DepthTargetAllocation> offscreenDepthCache;

	VkCommandPool uploadCmdPool = VK_NULL_HANDLE;
	VkCommandBuffer uploadCmdBuffer = VK_NULL_HANDLE;
	VkFence uploadFence = VK_NULL_HANDLE;
	bool uploadCmdOpen = false;
	VkBufferAllocation uploadStagingRing;
	std::vector<VkBufferAllocation> uploadOverflowStagingRings;
	size_t uploadStagingOffset = 0u;

	VulkanMemoryAllocator memAllocator;

	VkShaderModule canonicalVertMod = VK_NULL_HANDLE;
	VkShaderModule ffpVertMod = VK_NULL_HANDLE;
	VkShaderModule ffpInstancedVertMod = VK_NULL_HANDLE;
	VkShaderModule ffpBillboardVertMod = VK_NULL_HANDLE;
	VkShaderModule combinerFragMod = VK_NULL_HANDLE;
	VkShaderModule combinerNoDiscardFragMod = VK_NULL_HANDLE;
	VkShaderModule combinerFastTex0ModFragMod = VK_NULL_HANDLE;
	VkShaderModule combinerFastDiffuseFragMod = VK_NULL_HANDLE;
	VkDescriptorSetLayout uboSetLayout = VK_NULL_HANDLE;
	VkDescriptorSetLayout samplerSetLayout = VK_NULL_HANDLE;
	VkDescriptorPool uboDescPool = VK_NULL_HANDLE;
	std::vector<VkDescriptorPool> persistentSamplerPools;
	std::unordered_map<SamplerDescriptorKey, PersistentSamplerSet, SamplerDescriptorKeyHash> persistentSamplerSets;
	VkSampler defaultSampler = VK_NULL_HANDLE;
	VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;

	VkTextureResource whiteTexture;
	VkBufferAllocation defaultAttrBuffer;

	std::array<FrameSlot, kFramesInFlight> frames = {};
	uint32_t frameIndex = 0u;
	uint64_t currentFrameId = 1u;
	uint64_t lastSubmittedFrameId = 0u;
	uint64_t completedFrameId = 0u;
	// GeneralsX @feature Mr. Meeseeks 29/12/2026 Asynchronous GPU timestamp tracking for DRS
	uint32_t timestampValidBits = 0u;
	uint64_t lastGpuFrameTimeNs = 0u;
	uint64_t lastGpuFrameSeq = 0u;
	size_t uniformAlignment = 256u;
	size_t stagingAlignment = 256u;

	std::vector<RetiredBufferEntry> retiredBuffers;
	std::vector<RetiredImageEntry> retiredImages;
	std::vector<RetiredFramebufferEntry> retiredFramebuffers;
	std::vector<RetiredDescriptorSetEntry> retiredDescriptorSets;

	bool frameStarted = false;
	uint32_t acquiredImageIndex = 0u;
	bool hasAcquiredImage = false;
	// GeneralsX @bugfix fbraz3 27/12/2026 Backend-owned snapshot of last presented frame for post-present readback (screenshots)
	VkImage lastPresentedImage = VK_NULL_HANDLE;
	GpuMemorySubAlloc lastPresentedAlloc;
	VkFormat lastPresentedFormat = VK_FORMAT_UNDEFINED;
	VkExtent2D lastPresentedExtent = { 0u, 0u };
	VkExtent2D lastPresentedLogicalExtent = { 0u, 0u };
	VkImageLayout lastPresentedLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	bool hasLastPresentedSnapshot = false;
	VkExtent2D lastPresentedFailedExtent = { 0u, 0u };
	VkFormat lastPresentedFailedFormat = VK_FORMAT_UNDEFINED;
	bool lastPresentedAllocFailed = false;
	bool pendingReopenTarget = false;
	RHI::GfxRenderTargetBinding savedTarget = {};
	RHI::GfxViewport savedViewport = {};

	bool renderPassActive = false;
	VkRenderPass activeRenderPass = VK_NULL_HANDLE;
	RHI::GfxRenderTargetBinding activeTarget = {};
	VkFormat activeColorFormat = VK_FORMAT_B8G8R8A8_UNORM;
	VkFormat activeDepthFormat = VK_FORMAT_D32_SFLOAT_S8_UINT;
	uint8_t activeSampleCount = 1u;
	bool activeResolveToSwapchain = false;
	uint32_t targetWidth = 1024u;
	uint32_t targetHeight = 768u;
	uint32_t activeFbW = 1024u;
	uint32_t activeFbH = 768u;
	RHI::GfxViewport currentViewport = {};
	bool viewportValid = false;

	// Per-render-pass / per-command-buffer cached bindings
	VkPipeline boundPipeline = VK_NULL_HANDLE;
	PipelineKey lastPipelineKey = {};
	bool hasLastPipelineKey = false;
	bool stencilRefSet = false;
	uint32_t boundStencilRef = 0u;
	uint32_t boundStencilReadMask = 0xffu;
	uint32_t boundStencilWriteMask = 0xffu;
	int32_t boundZBias = 0;
	bool zBiasSet = false;
	VkBuffer boundVB = VK_NULL_HANDLE;
	uint32_t boundVBOffset = 0u;
	bool defaultAttrBound = false;
	VkBuffer boundIB = VK_NULL_HANDLE;
	VkIndexType boundIndexType = VK_INDEX_TYPE_MAX_ENUM;

	VkDescriptorSet boundUboSet = VK_NULL_HANDLE;
	VkDescriptorSet boundSamplerSet = VK_NULL_HANDLE;
	VkBuffer boundVsUboBuffer = VK_NULL_HANDLE;
	VkBuffer boundPsUboBuffer = VK_NULL_HANDLE;
	uint32_t boundVsUboOffset = UINT32_MAX;
	uint32_t boundPsUboOffset = UINT32_MAX;
	bool hasLastCombinerUniforms = false;
	uint32_t lastCombinerVersion = 0u;
	VulkanCombinerUniformBlock lastCombinerUniforms = {};
	bool hasLastCustomPsBlock = false;
	VulkanCustomPsUniformBlock lastCustomPsBlock = {};
	bool hasLastVertexBlock = false;
	uint32_t lastVertexUniformVersion = 0u;
	uint32_t lastVertexFvfFlags = 0u;
	bool hasLastCustomVsBlock = false;
	VulkanCustomVsUniformBlock lastCustomVsBlock = {};

	RHI::GfxSwapchainDesc swapchainDesc = {};
	RHI::GfxAdapterInfo cachedAdapterInfo = {};
	std::string lastError;
	bool deviceReady = false;

	std::vector<TextureSlot> textureSlots;
	std::vector<RHI::TextureHandle> freeTextureHandles;
	std::vector<BufferSlot> bufferSlots;
	std::vector<RHI::BufferHandle> freeBufferHandles;
	std::unordered_map<VkSamplerKey, VkSampler, VkSamplerKeyHash> samplerCache;
	std::unordered_map<RenderPassKey, VkRenderPass, RenderPassKeyHash> renderPassCache;
	std::unordered_map<FramebufferKey, VkFramebuffer, FramebufferKeyHash> framebufferCache;
	std::unordered_map<PipelineKey, VkPipeline, PipelineKeyHash> pipelineCache;
	struct VkCustomVertexShader
	{
		VkShaderModule module = VK_NULL_HANDLE;
		std::vector<VulkanVsInputElement> inputs;
	};
	std::unordered_map<RHI::VertexShaderHandle, VkCustomVertexShader> customVertexShaders;
	std::unordered_map<RHI::PixelShaderHandle, VkShaderModule> customPixelShaders;
	RHI::VertexShaderHandle nextVertexShaderHandle = 1u;
	RHI::PixelShaderHandle nextPixelShaderHandle = 1u;
#if defined(SAGE_VULKAN_HAS_SHADERC)
	shaderc::Compiler shaderCompiler;
#endif

	VkTextureResource *findTexture(RHI::TextureHandle handle)
	{
		if (handle > 0u && handle < textureSlots.size() && textureSlots[handle].alive)
		{
			return &textureSlots[handle].res;
		}
		return nullptr;
	}

	const VkTextureResource *findTexture(RHI::TextureHandle handle) const
	{
		if (handle > 0u && handle < textureSlots.size() && textureSlots[handle].alive)
		{
			return &textureSlots[handle].res;
		}
		return nullptr;
	}

	RHI::TextureHandle allocTextureSlot(VkTextureResource &&res)
	{
		if (textureSlots.empty())
		{
			textureSlots.emplace_back(); // slot 0 reserved for kInvalidTexture
		}
		RHI::TextureHandle handle = RHI::kInvalidTexture;
		if (!freeTextureHandles.empty())
		{
			handle = freeTextureHandles.back();
			freeTextureHandles.pop_back();
			textureSlots[handle].alive = true;
			textureSlots[handle].res = std::move(res);
		}
		else
		{
			handle = static_cast<RHI::TextureHandle>(textureSlots.size());
			TextureSlot slot;
			slot.alive = true;
			slot.res = std::move(res);
			textureSlots.push_back(std::move(slot));
		}
		return handle;
	}

	VkBufferResource *findBuffer(RHI::BufferHandle handle)
	{
		if (handle > 0u && handle < bufferSlots.size() && bufferSlots[handle].alive)
		{
			return &bufferSlots[handle].res;
		}
		return nullptr;
	}

	RHI::BufferHandle allocBufferSlot(VkBufferResource &&res)
	{
		if (bufferSlots.empty())
		{
			bufferSlots.emplace_back(); // slot 0 reserved for kInvalidBuffer
		}
		RHI::BufferHandle handle = RHI::kInvalidBuffer;
		if (!freeBufferHandles.empty())
		{
			handle = freeBufferHandles.back();
			freeBufferHandles.pop_back();
			bufferSlots[handle].alive = true;
			bufferSlots[handle].res = std::move(res);
		}
		else
		{
			handle = static_cast<RHI::BufferHandle>(bufferSlots.size());
			BufferSlot slot;
			slot.alive = true;
			slot.res = std::move(res);
			bufferSlots.push_back(std::move(slot));
		}
		return handle;
	}

	void setError(const std::string &err)
	{
		lastError = err;
		if (externalErrorSink)
		{
			*externalErrorSink = err;
		}
	}

	uint64_t nextRetireSerial() const
	{
		return frameStarted ? currentFrameId : lastSubmittedFrameId;
	}

	uint32_t findMemoryType(uint32_t typeFilter, VkMemoryPropertyFlags properties) const
	{
		for (uint32_t i = 0u; i < physMemProps.memoryTypeCount; ++i)
		{
			if ((typeFilter & (1u << i)) &&
				(physMemProps.memoryTypes[i].propertyFlags & properties) == properties)
			{
				return i;
			}
		}
		return UINT32_MAX;
	}

	bool createBufferAlloc(
		VkDeviceSize size,
		VkBufferUsageFlags usage,
		VkMemoryPropertyFlags memProps,
		bool mapMemory,
		VkBufferAllocation &outAlloc)
	{
		VkBufferCreateInfo bci = {};
		bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		bci.size = size;
		bci.usage = usage;
		bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

		if (vk.vkCreateBuffer(device, &bci, nullptr, &outAlloc.buffer) != VK_SUCCESS)
		{
			return false;
		}

		VkMemoryRequirements req = {};
		vk.vkGetBufferMemoryRequirements(device, outAlloc.buffer, &req);
		const uint32_t memType = findMemoryType(req.memoryTypeBits, memProps);
		if (memType == UINT32_MAX)
		{
			vk.vkDestroyBuffer(device, outAlloc.buffer, nullptr);
			outAlloc.buffer = VK_NULL_HANDLE;
			return false;
		}

		const bool hostVisible = (memProps & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0u;
		if (!memAllocator.allocate(req, memType, hostVisible, true, mapMemory, outAlloc.memAlloc))
		{
			vk.vkDestroyBuffer(device, outAlloc.buffer, nullptr);
			outAlloc.buffer = VK_NULL_HANDLE;
			return false;
		}

		vk.vkBindBufferMemory(device, outAlloc.buffer, outAlloc.memAlloc.memory, outAlloc.memAlloc.offset);
		outAlloc.size = size;
		outAlloc.mapped = outAlloc.memAlloc.mapped;
		return true;
	}

	void destroyBufferAlloc(VkBufferAllocation &alloc)
	{
		if (alloc.buffer)
		{
			vk.vkDestroyBuffer(device, alloc.buffer, nullptr);
			alloc.buffer = VK_NULL_HANDLE;
		}
		if (alloc.memAlloc.memory)
		{
			memAllocator.free(alloc.memAlloc);
		}
		alloc.mapped = nullptr;
		alloc.size = 0u;
	}

	void ensureUploadCmdOpen()
	{
		if (!uploadCmdOpen)
		{
			VkCommandBufferBeginInfo cbi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr };
			vk.vkBeginCommandBuffer(uploadCmdBuffer, &cbi);
			uploadCmdOpen = true;
		}
	}

	void flushPendingUploadsIfNeeded()
	{
		if (!uploadCmdOpen)
		{
			return;
		}
		vk.vkEndCommandBuffer(uploadCmdBuffer);
		VkSubmitInfo sub = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
		sub.commandBufferCount = 1u;
		sub.pCommandBuffers = &uploadCmdBuffer;
		vk.vkQueueSubmit(graphicsQueue, 1u, &sub, uploadFence);
		vk.vkWaitForFences(device, 1u, &uploadFence, VK_TRUE, UINT64_MAX);
		vk.vkResetFences(device, 1u, &uploadFence);
		uploadCmdOpen = false;
		uploadStagingOffset = 0u;
		for (VkBufferAllocation &ov : uploadOverflowStagingRings)
		{
			destroyBufferAlloc(ov);
		}
		uploadOverflowStagingRings.clear();
	}

	void ensurePrePassCmdOpen(FrameSlot &slot)
	{
		if (!slot.prePassCmdOpen)
		{
			VkCommandBufferBeginInfo cbi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr };
			vk.vkBeginCommandBuffer(slot.prePassCmdBuffer, &cbi);
			slot.prePassCmdOpen = true;
		}
		slot.prePassCmdHasWork = true;
	}

	bool allocateStagingSlice(bool inFrame, size_t bytes, VkBuffer &outBuf, VkDeviceSize &outOffset, void *&outMapped)
	{
		const size_t align = stagingAlignment > 0u ? stagingAlignment : 256u;
		if (inFrame)
		{
			FrameSlot &slot = frames[frameIndex];
			const size_t alignedOff = ((slot.stagingOffset + align - 1u) / align) * align;
			if (slot.stagingRing.buffer && alignedOff + bytes <= slot.stagingRing.size)
			{
				outBuf = slot.stagingRing.buffer;
				outOffset = static_cast<VkDeviceSize>(alignedOff);
				outMapped = static_cast<uint8_t *>(slot.stagingRing.mapped) + alignedOff;
				slot.stagingOffset = alignedOff + bytes;
				return true;
			}
			VkBufferAllocation temp;
			if (!createBufferAlloc(
					bytes,
					VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
					VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
					true,
					temp))
			{
				return false;
			}
			outBuf = temp.buffer;
			outOffset = 0u;
			outMapped = temp.mapped;
			slot.overflowStagingRings.push_back(temp);
			return true;
		}

		size_t alignedOff = ((uploadStagingOffset + align - 1u) / align) * align;
		if (uploadStagingRing.buffer && alignedOff + bytes > uploadStagingRing.size && uploadCmdOpen)
		{
			flushPendingUploadsIfNeeded();
			alignedOff = 0u;
		}
		if (uploadStagingRing.buffer && alignedOff + bytes <= uploadStagingRing.size)
		{
			outBuf = uploadStagingRing.buffer;
			outOffset = static_cast<VkDeviceSize>(alignedOff);
			outMapped = static_cast<uint8_t *>(uploadStagingRing.mapped) + alignedOff;
			uploadStagingOffset = alignedOff + bytes;
			return true;
		}
		VkBufferAllocation temp;
		if (!createBufferAlloc(
				bytes,
				VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
				VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
				true,
				temp))
		{
			return false;
		}
		outBuf = temp.buffer;
		outOffset = 0u;
		outMapped = temp.mapped;
		uploadOverflowStagingRings.push_back(temp);
		return true;
	}

	void drainRetiredResources(uint64_t completedSerial, bool drainAll)
	{
		for (auto it = retiredDescriptorSets.begin(); it != retiredDescriptorSets.end();)
		{
			if (drainAll || it->retireAfterFrame <= completedSerial)
			{
				if (it->set && it->pool && vk.vkFreeDescriptorSets)
				{
					vk.vkFreeDescriptorSets(device, it->pool, 1u, &it->set);
				}
				it = retiredDescriptorSets.erase(it);
			}
			else
			{
				++it;
			}
		}
		for (auto it = retiredFramebuffers.begin(); it != retiredFramebuffers.end();)
		{
			if (drainAll || it->retireAfterFrame <= completedSerial)
			{
				if (it->fb) vk.vkDestroyFramebuffer(device, it->fb, nullptr);
				it = retiredFramebuffers.erase(it);
			}
			else
			{
				++it;
			}
		}
		for (auto it = retiredImages.begin(); it != retiredImages.end();)
		{
			if (drainAll || it->retireAfterFrame <= completedSerial)
			{
				for (VkImageView v : it->views)
				{
					if (v) vk.vkDestroyImageView(device, v, nullptr);
				}
				if (it->image) vk.vkDestroyImage(device, it->image, nullptr);
				if (it->memAlloc.memory) memAllocator.free(it->memAlloc);
				it = retiredImages.erase(it);
			}
			else
			{
				++it;
			}
		}
		for (auto it = retiredBuffers.begin(); it != retiredBuffers.end();)
		{
			if (drainAll || it->retireAfterFrame <= completedSerial)
			{
				destroyBufferAlloc(it->alloc);
				it = retiredBuffers.erase(it);
			}
			else
			{
				++it;
			}
		}
	}

	void invalidateDescriptorCacheForViews(const std::vector<VkImageView> &viewsToInvalidate, uint64_t retireSerial)
	{
		for (auto it = persistentSamplerSets.begin(); it != persistentSamplerSets.end();)
		{
			bool matches = false;
			for (VkImageView boundV : it->second.views)
			{
				for (VkImageView deadV : viewsToInvalidate)
				{
					if (deadV && boundV == deadV)
					{
						matches = true;
						break;
					}
				}
				if (matches) break;
			}
			if (matches)
			{
				if (boundSamplerSet == it->second.set)
				{
					boundSamplerSet = VK_NULL_HANDLE;
				}
				retiredDescriptorSets.push_back(RetiredDescriptorSetEntry{ it->second.set, it->second.pool, retireSerial });
				it = persistentSamplerSets.erase(it);
			}
			else
			{
				++it;
			}
		}
	}

	void retireFramebuffersMatchingView(VkImageView targetView, uint64_t retireSerial)
	{
		if (!targetView)
		{
			return;
		}
		for (auto it = framebufferCache.begin(); it != framebufferCache.end();)
		{
			if (it->first.colorView == targetView ||
				it->first.depthView == targetView ||
				it->first.resolveView == targetView)
			{
				retiredFramebuffers.push_back(RetiredFramebufferEntry{ it->second, retireSerial });
				it = framebufferCache.erase(it);
			}
			else
			{
				++it;
			}
		}
	}

	void cmdTransitionImage(
		VkCommandBuffer cmd,
		VkImage image,
		VkImageAspectFlags aspect,
		uint32_t baseMip,
		uint32_t mipCount,
		VkImageLayout oldLayout,
		VkImageLayout newLayout)
	{
		if (oldLayout == newLayout || !image)
		{
			return;
		}

		VkImageMemoryBarrier barrier = {};
		barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		barrier.oldLayout = oldLayout;
		barrier.newLayout = newLayout;
		barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.image = image;
		barrier.subresourceRange.aspectMask = aspect;
		barrier.subresourceRange.baseMipLevel = baseMip;
		barrier.subresourceRange.levelCount = mipCount;
		barrier.subresourceRange.baseArrayLayer = 0u;
		barrier.subresourceRange.layerCount = 1u;

		VkPipelineStageFlags srcStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
		VkPipelineStageFlags dstStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
		barrier.srcAccessMask = 0u;
		barrier.dstAccessMask = 0u;

		if (oldLayout == VK_IMAGE_LAYOUT_UNDEFINED &&
			newLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
		{
			// Synchronize with imageAvailableSem waiting at COLOR_ATTACHMENT_OUTPUT_BIT
			srcStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		}
		else if (oldLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)
		{
			srcStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
			barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		}
		else if (oldLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)
		{
			srcStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
			barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		}
		else if (oldLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
		{
			srcStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
			barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
		}
		else if (oldLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
		{
			srcStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
			barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
		}
		else if (oldLayout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL)
		{
			srcStage = VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
			barrier.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		}
		else if (oldLayout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR)
		{
			srcStage = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
		}

		if (newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)
		{
			dstStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
			barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		}
		else if (newLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)
		{
			dstStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
			barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		}
		else if (newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
		{
			dstStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
			barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		}
		else if (newLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
		{
			dstStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
			barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
		}
		else if (newLayout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL)
		{
			dstStage = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
			barrier.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		}
		else if (newLayout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR)
		{
			dstStage = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
		}

		vk.vkCmdPipelineBarrier(cmd, srcStage, dstStage, 0u, 0u, nullptr, 0u, nullptr, 1u, &barrier);
	}

	void resetRenderPassCaches()
	{
		boundPipeline = VK_NULL_HANDLE;
		hasLastPipelineKey = false;
		stencilRefSet = false;
		boundStencilReadMask = 0xffu;
		boundStencilWriteMask = 0xffu;
		zBiasSet = false;
		boundVB = VK_NULL_HANDLE;
		boundVBOffset = 0u;
		defaultAttrBound = false;
		boundIB = VK_NULL_HANDLE;
		boundIndexType = VK_INDEX_TYPE_MAX_ENUM;
		boundUboSet = VK_NULL_HANDLE;
		boundSamplerSet = VK_NULL_HANDLE;
		viewportValid = false;
	}

	void endActiveRenderPass()
	{
		if (renderPassActive && frameStarted)
		{
			vk.vkCmdEndRenderPass(frames[frameIndex].cmdBuffer);
			renderPassActive = false;
			activeRenderPass = VK_NULL_HANDLE;
			if (activeTarget.colorTexture != RHI::kInvalidTexture)
			{
				VkTextureResource *tex = findTexture(activeTarget.colorTexture);
				if (tex && !tex->mipLayouts.empty())
				{
					const uint32_t mip = (std::min)(activeTarget.colorMipLevel, tex->desc.mipLevels - 1u);
					tex->mipLayouts[mip] = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
				}
			}
			resetRenderPassCaches();
		}
	}

	void pauseRenderPassForCommandIfNeeded()
	{
		if (renderPassActive && frameStarted)
		{
			GeneralsX::Diagnostics::PerfStats::incPassBreak();
			savedTarget = activeTarget;
			savedViewport = currentViewport;
			pendingReopenTarget = true;
			endActiveRenderPass();
		}
	}

	bool createColorMsaaImage(uint32_t width, uint32_t height, VkFormat fmt, VkSampleCountFlagBits samples)
	{
		VkImageCreateInfo ici = {};
		ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		ici.imageType = VK_IMAGE_TYPE_2D;
		ici.format = fmt;
		ici.extent = { (std::max)(1u, width), (std::max)(1u, height), 1u };
		ici.mipLevels = 1u;
		ici.arrayLayers = 1u;
		ici.samples = samples;
		ici.tiling = VK_IMAGE_TILING_OPTIMAL;
		ici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
		ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

		if (vk.vkCreateImage(device, &ici, nullptr, &msaaColorImage) != VK_SUCCESS)
		{
			ici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
			if (vk.vkCreateImage(device, &ici, nullptr, &msaaColorImage) != VK_SUCCESS)
			{
				return false;
			}
		}

		VkMemoryRequirements req = {};
		vk.vkGetImageMemoryRequirements(device, msaaColorImage, &req);
		uint32_t memType = findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
		if (memType == UINT32_MAX)
		{
			vk.vkDestroyImage(device, msaaColorImage, nullptr);
			msaaColorImage = VK_NULL_HANDLE;
			return false;
		}
		if (!memAllocator.allocate(req, memType, false, false, false, msaaColorAlloc))
		{
			vk.vkDestroyImage(device, msaaColorImage, nullptr);
			msaaColorImage = VK_NULL_HANDLE;
			return false;
		}
		vk.vkBindImageMemory(device, msaaColorImage, msaaColorAlloc.memory, msaaColorAlloc.offset);

		VkImageViewCreateInfo vci = {};
		vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		vci.image = msaaColorImage;
		vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
		vci.format = fmt;
		vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u };
		if (vk.vkCreateImageView(device, &vci, nullptr, &msaaColorView) != VK_SUCCESS)
		{
			vk.vkDestroyImage(device, msaaColorImage, nullptr);
			memAllocator.free(msaaColorAlloc);
			msaaColorImage = VK_NULL_HANDLE;
			return false;
		}
		msaaColorLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		return true;
	}

	bool createDepthResources(
		uint32_t width,
		uint32_t height,
		VkSampleCountFlagBits samples,
		DepthTargetAllocation &outDepth)
	{
		VkImageCreateInfo ici = {};
		ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		ici.imageType = VK_IMAGE_TYPE_2D;
		ici.format = depthFormat;
		ici.extent = { (std::max)(1u, width), (std::max)(1u, height), 1u };
		ici.mipLevels = 1u;
		ici.arrayLayers = 1u;
		ici.samples = samples;
		ici.tiling = VK_IMAGE_TILING_OPTIMAL;
		ici.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
		ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

		if (vk.vkCreateImage(device, &ici, nullptr, &outDepth.image) != VK_SUCCESS)
		{
			return false;
		}

		VkMemoryRequirements req = {};
		vk.vkGetImageMemoryRequirements(device, outDepth.image, &req);
		const uint32_t memType = findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
		if (memType == UINT32_MAX)
		{
			vk.vkDestroyImage(device, outDepth.image, nullptr);
			outDepth.image = VK_NULL_HANDLE;
			return false;
		}

		if (!memAllocator.allocate(req, memType, false, false, false, outDepth.memAlloc))
		{
			vk.vkDestroyImage(device, outDepth.image, nullptr);
			outDepth.image = VK_NULL_HANDLE;
			return false;
		}
		vk.vkBindImageMemory(device, outDepth.image, outDepth.memAlloc.memory, outDepth.memAlloc.offset);

		VkImageViewCreateInfo vci = {};
		vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		vci.image = outDepth.image;
		vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
		vci.format = depthFormat;
		vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
		vci.subresourceRange.baseMipLevel = 0u;
		vci.subresourceRange.levelCount = 1u;
		vci.subresourceRange.baseArrayLayer = 0u;
		vci.subresourceRange.layerCount = 1u;
		if (vk.vkCreateImageView(device, &vci, nullptr, &outDepth.view) != VK_SUCCESS)
		{
			vk.vkDestroyImage(device, outDepth.image, nullptr);
			memAllocator.free(outDepth.memAlloc);
			outDepth.image = VK_NULL_HANDLE;
			return false;
		}
		outDepth.layout = VK_IMAGE_LAYOUT_UNDEFINED;
		return true;
	}

	void destroyDepthResources(DepthTargetAllocation &depth)
	{
		if (depth.view)
		{
			for (auto it = framebufferCache.begin(); it != framebufferCache.end(); )
			{
				if (it->first.depthView == depth.view)
				{
					vk.vkDestroyFramebuffer(device, it->second, nullptr);
					it = framebufferCache.erase(it);
				}
				else
				{
					++it;
				}
			}
			vk.vkDestroyImageView(device, depth.view, nullptr);
			depth.view = VK_NULL_HANDLE;
		}
		if (depth.image)
		{
			vk.vkDestroyImage(device, depth.image, nullptr);
			depth.image = VK_NULL_HANDLE;
		}
		if (depth.memAlloc.memory)
		{
			memAllocator.free(depth.memAlloc);
		}
		depth.layout = VK_IMAGE_LAYOUT_UNDEFINED;
	}

	void destroyMsaaTargets()
	{
		if (msaaColorView)
		{
			for (auto it = framebufferCache.begin(); it != framebufferCache.end();)
			{
				if (it->first.colorView == msaaColorView)
				{
					vk.vkDestroyFramebuffer(device, it->second, nullptr);
					it = framebufferCache.erase(it);
				}
				else
				{
					++it;
				}
			}
			vk.vkDestroyImageView(device, msaaColorView, nullptr);
			msaaColorView = VK_NULL_HANDLE;
		}
		if (msaaColorImage)
		{
			vk.vkDestroyImage(device, msaaColorImage, nullptr);
			msaaColorImage = VK_NULL_HANDLE;
		}
		if (msaaColorAlloc.memory)
		{
			memAllocator.free(msaaColorAlloc);
		}
		msaaColorLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		destroyDepthResources(msaaDepth);
		msaaWidth = 0u;
		msaaHeight = 0u;
	}

	DepthTargetAllocation *ensureOffscreenDepth(uint32_t width, uint32_t height)
	{
		const uint64_t key = makeDepthKey(width, height);
		const auto it = offscreenDepthCache.find(key);
		if (it != offscreenDepthCache.end())
		{
			return &it->second;
		}
		DepthTargetAllocation alloc;
		if (!createDepthResources(width, height, VK_SAMPLE_COUNT_1_BIT, alloc))
		{
			return nullptr;
		}
		const auto ins = offscreenDepthCache.emplace(key, alloc);
		return &ins.first->second;
	}

	bool createSwapchainObjects()
	{
		VkSurfaceCapabilitiesKHR caps = {};
		if (vk.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice, surface, &caps) != VK_SUCCESS)
		{
			setError("vkGetPhysicalDeviceSurfaceCapabilitiesKHR failed");
			return false;
		}

		VkExtent2D extent = {
			swapchainDesc.width ? swapchainDesc.width : 1024u,
			swapchainDesc.height ? swapchainDesc.height : 768u
		};
		if (caps.currentExtent.width != UINT32_MAX)
		{
			extent = caps.currentExtent;
		}
		else
		{
#ifdef SAGE_USE_SDL3
			if (window && !isExternalWindow(window))
			{
				int pixW = 0;
				int pixH = 0;
				SDL_GetWindowSizeInPixels(window, &pixW, &pixH);
				if (pixW > 0 && pixH > 0)
				{
					extent.width = static_cast<uint32_t>(pixW);
					extent.height = static_cast<uint32_t>(pixH);
				}
				else if (pixW == 0 || pixH == 0)
				{
					return false;
				}
			}
#endif
			extent.width = std::clamp(extent.width, caps.minImageExtent.width, caps.maxImageExtent.width);
			extent.height = std::clamp(extent.height, caps.minImageExtent.height, caps.maxImageExtent.height);
		}
		// Never clamp 0x0 minimized extent to 1x1 (violates VUID-VkSwapchainCreateInfoKHR-imageExtent-01274)
		if (extent.width == 0u || extent.height == 0u)
		{
			return false;
		}

		uint32_t formatCount = 0u;
		vk.vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, surface, &formatCount, nullptr);
		std::vector<VkSurfaceFormatKHR> formats(formatCount);
		if (formatCount > 0u)
		{
			vk.vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, surface, &formatCount, formats.data());
		}
		VkSurfaceFormatKHR chosenFormat = { VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR };
		if (!formats.empty())
		{
			chosenFormat = formats[0];
			for (const VkSurfaceFormatKHR &f : formats)
			{
				if ((f.format == VK_FORMAT_B8G8R8A8_UNORM || f.format == VK_FORMAT_R8G8B8A8_UNORM) &&
					f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
				{
					chosenFormat = f;
					break;
				}
			}
		}

		uint32_t modeCount = 0u;
		vk.vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, surface, &modeCount, nullptr);
		std::vector<VkPresentModeKHR> modes(modeCount);
		if (modeCount > 0u)
		{
			vk.vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, surface, &modeCount, modes.data());
		}
		VkPresentModeKHR chosenMode = VK_PRESENT_MODE_FIFO_KHR;
		if (swapchainDesc.presentInterval == 0u)
		{
			for (VkPresentModeKHR m : modes)
			{
				if (m == VK_PRESENT_MODE_IMMEDIATE_KHR)
				{
					chosenMode = m;
					break;
				}
				if (m == VK_PRESENT_MODE_MAILBOX_KHR)
				{
					chosenMode = m;
				}
			}
		}

		uint32_t imageCount = caps.minImageCount + 1u;
		if (caps.maxImageCount > 0u && imageCount > caps.maxImageCount)
		{
			imageCount = caps.maxImageCount;
		}

		VkCompositeAlphaFlagBitsKHR chosenAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
		const VkCompositeAlphaFlagBitsKHR alphaCandidates[4] = {
			VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
			VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
			VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR,
			VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR
		};
		for (VkCompositeAlphaFlagBitsKHR bit : alphaCandidates)
		{
			if ((caps.supportedCompositeAlpha & bit) != 0)
			{
				chosenAlpha = bit;
				break;
			}
		}

		swapchainSupportsTransferSrc = (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;

		VkSwapchainKHR oldSwap = swapchain;

		VkSwapchainCreateInfoKHR sci = {};
		sci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
		sci.surface = surface;
		sci.minImageCount = imageCount;
		sci.imageFormat = chosenFormat.format;
		sci.imageColorSpace = chosenFormat.colorSpace;
		sci.imageExtent = extent;
		sci.imageArrayLayers = 1u;
		sci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
			(swapchainSupportsTransferSrc ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0u);
		uint32_t queueFamilies[2] = { graphicsQueueFamily, presentQueueFamily };
		if (graphicsQueueFamily != presentQueueFamily)
		{
			sci.imageSharingMode = VK_SHARING_MODE_CONCURRENT;
			sci.queueFamilyIndexCount = 2u;
			sci.pQueueFamilyIndices = queueFamilies;
		}
		else
		{
			sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
		}
		sci.preTransform = caps.currentTransform;
		sci.compositeAlpha = chosenAlpha;
		sci.presentMode = chosenMode;
		sci.clipped = VK_TRUE;
		sci.oldSwapchain = oldSwap;

		VkSwapchainKHR newSwap = VK_NULL_HANDLE;
		if (vk.vkCreateSwapchainKHR(device, &sci, nullptr, &newSwap) != VK_SUCCESS)
		{
			setError("vkCreateSwapchainKHR failed");
			return false;
		}

		if (oldSwap)
		{
			destroySwapchainViewsAndDepthOnly();
			vk.vkDestroySwapchainKHR(device, oldSwap, nullptr);
		}
		swapchain = newSwap;
		swapchainFormat = chosenFormat.format;
		swapchainExtent = extent;

		uint32_t actualImages = 0u;
		vk.vkGetSwapchainImagesKHR(device, swapchain, &actualImages, nullptr);
		swapchainImages.resize(actualImages);
		vk.vkGetSwapchainImagesKHR(device, swapchain, &actualImages, swapchainImages.data());
		swapchainViews.resize(actualImages, VK_NULL_HANDLE);
		swapchainLayouts.assign(actualImages, VK_IMAGE_LAYOUT_UNDEFINED);
		renderFinishedSems.resize(actualImages, VK_NULL_HANDLE);

		for (uint32_t i = 0u; i < actualImages; ++i)
		{
			VkImageViewCreateInfo ivci = {};
			ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
			ivci.image = swapchainImages[i];
			ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
			ivci.format = swapchainFormat;
			ivci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u };
			if (vk.vkCreateImageView(device, &ivci, nullptr, &swapchainViews[i]) != VK_SUCCESS)
			{
				setError("vkCreateImageView failed for swapchain image");
				return false;
			}
			VkSemaphoreCreateInfo semInfo = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, nullptr, 0u };
			if (vk.vkCreateSemaphore(device, &semInfo, nullptr, &renderFinishedSems[i]) != VK_SUCCESS)
			{
				setError("vkCreateSemaphore failed for renderFinished");
				return false;
			}
		}

		if (!createDepthResources(swapchainExtent.width, swapchainExtent.height, VK_SAMPLE_COUNT_1_BIT, mainDepth))
		{
			setError("Failed to create main Vulkan depth-stencil image");
			return false;
		}
		if (swapchainDesc.sampleCount >= 4u && cachedAdapterInfo.supportsMSAA4x)
		{
			if (createColorMsaaImage(swapchainExtent.width, swapchainExtent.height, swapchainFormat, VK_SAMPLE_COUNT_4_BIT) &&
				createDepthResources(swapchainExtent.width, swapchainExtent.height, VK_SAMPLE_COUNT_4_BIT, msaaDepth))
			{
				msaaWidth = swapchainExtent.width;
				msaaHeight = swapchainExtent.height;
			}
			else
			{
				destroyMsaaTargets();
			}
		}
		swapchainOutOfDate = false;
		return true;
	}

	void destroyLastPresentedSnapshot()
	{
		if (lastPresentedImage)
		{
			vk.vkDestroyImage(device, lastPresentedImage, nullptr);
			lastPresentedImage = VK_NULL_HANDLE;
		}
		if (lastPresentedAlloc.memory)
		{
			memAllocator.free(lastPresentedAlloc);
			lastPresentedAlloc = {};
		}
		lastPresentedFormat = VK_FORMAT_UNDEFINED;
		lastPresentedExtent = { 0u, 0u };
		lastPresentedLogicalExtent = { 0u, 0u };
		lastPresentedLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		hasLastPresentedSnapshot = false;
	}

	bool ensureLastPresentedSnapshot(VkExtent2D extent, VkFormat fmt)
	{
		if (!extent.width || !extent.height || fmt == VK_FORMAT_UNDEFINED)
		{
			return false;
		}
		if (lastPresentedImage &&
			lastPresentedExtent.width == extent.width &&
			lastPresentedExtent.height == extent.height &&
			lastPresentedFormat == fmt)
		{
			return true;
		}
		// GeneralsX @bugfix fbraz3 27/12/2026 Avoid per-frame vkDeviceWaitIdle and allocation retry
		// after a failed snapshot creation/allocation for the same extent and format.
		if (lastPresentedAllocFailed &&
			lastPresentedFailedExtent.width == extent.width &&
			lastPresentedFailedExtent.height == extent.height &&
			lastPresentedFailedFormat == fmt)
		{
			return false;
		}
		vk.vkDeviceWaitIdle(device);
		destroyLastPresentedSnapshot();

		VkImageCreateInfo ici = {};
		ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		ici.imageType = VK_IMAGE_TYPE_2D;
		ici.format = fmt;
		ici.extent = { extent.width, extent.height, 1u };
		ici.mipLevels = 1u;
		ici.arrayLayers = 1u;
		ici.samples = VK_SAMPLE_COUNT_1_BIT;
		ici.tiling = VK_IMAGE_TILING_OPTIMAL;
		ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
		ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

		auto recordFailure = [&]() {
			lastPresentedAllocFailed = true;
			lastPresentedFailedExtent = extent;
			lastPresentedFailedFormat = fmt;
		};

		if (vk.vkCreateImage(device, &ici, nullptr, &lastPresentedImage) != VK_SUCCESS)
		{
			lastPresentedImage = VK_NULL_HANDLE;
			recordFailure();
			return false;
		}

		VkMemoryRequirements req = {};
		vk.vkGetImageMemoryRequirements(device, lastPresentedImage, &req);
		const uint32_t memType = findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
		if (memType == UINT32_MAX || !memAllocator.allocate(req, memType, false, false, false, lastPresentedAlloc))
		{
			destroyLastPresentedSnapshot();
			recordFailure();
			return false;
		}
		if (vk.vkBindImageMemory(device, lastPresentedImage, lastPresentedAlloc.memory, lastPresentedAlloc.offset) != VK_SUCCESS)
		{
			destroyLastPresentedSnapshot();
			recordFailure();
			return false;
		}
		lastPresentedFormat = fmt;
		lastPresentedExtent = extent;
		lastPresentedLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		lastPresentedAllocFailed = false;
		return true;
	}

	void destroySwapchainViewsAndDepthOnly()
	{
		for (auto it = framebufferCache.begin(); it != framebufferCache.end(); )
		{
			bool matchesSwapchain = (it->first.depthView == mainDepth.view ||
				it->first.colorView == msaaColorView ||
				it->first.depthView == msaaDepth.view);
			if (!matchesSwapchain)
			{
				for (VkImageView sv : swapchainViews)
				{
					if (it->first.colorView == sv || it->first.resolveView == sv)
					{
						matchesSwapchain = true;
						break;
					}
				}
			}
			if (matchesSwapchain)
			{
				vk.vkDestroyFramebuffer(device, it->second, nullptr);
				it = framebufferCache.erase(it);
			}
			else
			{
				++it;
			}
		}

		destroyMsaaTargets();
		destroyDepthResources(mainDepth);
		for (VkSemaphore sem : renderFinishedSems)
		{
			if (sem) vk.vkDestroySemaphore(device, sem, nullptr);
		}
		renderFinishedSems.clear();
		for (VkImageView view : swapchainViews)
		{
			if (view) vk.vkDestroyImageView(device, view, nullptr);
		}
		swapchainViews.clear();
		swapchainImages.clear();
		swapchainLayouts.clear();
		destroyLastPresentedSnapshot();
	}

	void destroySwapchainObjects()
	{
		destroySwapchainViewsAndDepthOnly();
		if (swapchain)
		{
			vk.vkDestroySwapchainKHR(device, swapchain, nullptr);
			swapchain = VK_NULL_HANDLE;
		}
	}

	bool recreateSwapchain()
	{
		vk.vkDeviceWaitIdle(device);
		return createSwapchainObjects();
	}

	VkRenderPass getOrCreateRenderPass(const RenderPassKey &key)
	{
		const auto it = renderPassCache.find(key);
		if (it != renderPassCache.end())
		{
			return it->second;
		}

		const VkSampleCountFlagBits samples = (key.sampleCount >= 4u) ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT;
		VkAttachmentDescription attachments[3] = {};
		attachments[0].format = static_cast<VkFormat>(key.colorFormat);
		attachments[0].samples = samples;
		attachments[0].loadOp = static_cast<VkAttachmentLoadOp>(key.colorLoadOp);
		attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		attachments[0].initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		attachments[0].finalLayout = key.isOffscreen
			? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
			: VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

		attachments[1].format = static_cast<VkFormat>(key.depthFormat);
		attachments[1].samples = samples;
		attachments[1].loadOp = static_cast<VkAttachmentLoadOp>(key.depthLoadOp);
		attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		attachments[1].stencilLoadOp = static_cast<VkAttachmentLoadOp>(key.stencilLoadOp);
		attachments[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
		attachments[1].initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
		attachments[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

		VkAttachmentReference colorRef = { 0u, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
		VkAttachmentReference depthRef = { 1u, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
		VkAttachmentReference resolveRef = { 2u, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };

		VkSubpassDescription subpass = {};
		subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
		subpass.colorAttachmentCount = 1u;
		subpass.pColorAttachments = &colorRef;
		subpass.pDepthStencilAttachment = &depthRef;

		uint32_t attCount = 2u;
		if (key.resolveToSwapchain)
		{
			attachments[2].format = static_cast<VkFormat>(key.colorFormat);
			attachments[2].samples = VK_SAMPLE_COUNT_1_BIT;
			attachments[2].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
			attachments[2].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
			attachments[2].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
			attachments[2].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
			attachments[2].initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
			attachments[2].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
			subpass.pResolveAttachments = &resolveRef;
			attCount = 3u;
		}

		VkSubpassDependency deps[2] = {};
		deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
		deps[0].dstSubpass = 0u;
		deps[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
		deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
		deps[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

		deps[1].srcSubpass = 0u;
		deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
		deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
		deps[1].dstStageMask = (key.isOffscreen ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT) | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
		deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		deps[1].dstAccessMask = (key.isOffscreen ? VK_ACCESS_SHADER_READ_BIT : (VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT)) | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

		VkRenderPassCreateInfo rpci = {};
		rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
		rpci.attachmentCount = attCount;
		rpci.pAttachments = attachments;
		rpci.subpassCount = 1u;
		rpci.pSubpasses = &subpass;
		rpci.dependencyCount = 2u;
		rpci.pDependencies = deps;

		VkRenderPass rp = VK_NULL_HANDLE;
		if (vk.vkCreateRenderPass(device, &rpci, nullptr, &rp) != VK_SUCCESS)
		{
			return VK_NULL_HANDLE;
		}
		renderPassCache.emplace(key, rp);
		return rp;
	}

	VkFramebuffer getOrCreateFramebuffer(
		VkRenderPass renderPass,
		VkImageView colorView,
		VkImageView depthView,
		VkImageView resolveView,
		uint32_t width,
		uint32_t height)
	{
		FramebufferKey key{ renderPass, colorView, depthView, resolveView, width, height };
		const auto it = framebufferCache.find(key);
		if (it != framebufferCache.end())
		{
			return it->second;
		}

		VkImageView views[3] = { colorView, depthView, resolveView };
		VkFramebufferCreateInfo fbci = {};
		fbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
		fbci.renderPass = renderPass;
		fbci.attachmentCount = resolveView ? 3u : 2u;
		fbci.pAttachments = views;
		fbci.width = width;
		fbci.height = height;
		fbci.layers = 1u;

		VkFramebuffer fb = VK_NULL_HANDLE;
		if (vk.vkCreateFramebuffer(device, &fbci, nullptr, &fb) != VK_SUCCESS)
		{
			return VK_NULL_HANDLE;
		}
		framebufferCache.emplace(key, fb);
		return fb;
	}

	VkSampler getOrCreateSampler(const RHI::GfxSamplerState &state)
	{
		VkSamplerKey key;
		key.addressU = static_cast<uint8_t>(state.addressU);
		key.addressV = static_cast<uint8_t>(state.addressV);
		key.magFilter = static_cast<uint8_t>(state.magFilter);
		key.minFilter = static_cast<uint8_t>(state.minFilter);
		key.mipFilter = static_cast<uint8_t>(state.mipFilter);
		key.mipDisable = state.mipDisable ? 1u : 0u;
		key.anisotropic = state.anisotropic ? 1u : 0u;
		key.maxMipLevel = static_cast<uint8_t>((std::min)(state.maxMipLevel, 255u));
		key.maxAnisotropy = static_cast<uint8_t>((std::min)(state.maxAnisotropy, 255u));
		key.mipLodBiasBits = floatToBits(state.mipLodBias);
		key.borderColor = state.borderColor;

		const auto it = samplerCache.find(key);
		if (it != samplerCache.end())
		{
			return it->second;
		}

		VkSamplerCreateInfo sci = {};
		sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
		const bool linearMag = state.anisotropic || state.magFilter == RHI::GfxFilterMode::Linear;
		const bool linearMin = state.anisotropic || state.minFilter == RHI::GfxFilterMode::Linear;
		sci.magFilter = linearMag ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
		sci.minFilter = linearMin ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
		sci.mipmapMode = (!state.mipDisable && state.mipFilter == RHI::GfxFilterMode::Linear)
			? VK_SAMPLER_MIPMAP_MODE_LINEAR
			: VK_SAMPLER_MIPMAP_MODE_NEAREST;
		sci.addressModeU = toVkAddressMode(state.addressU);
		sci.addressModeV = toVkAddressMode(state.addressV);
		sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		sci.mipLodBias = state.mipLodBias;
		sci.borderColor = toVkBorderColor(state.borderColor);
		sci.minLod = static_cast<float>(state.maxMipLevel);
		sci.maxLod = state.mipDisable ? static_cast<float>(state.maxMipLevel) : 32.0f;
		if (physFeatures.samplerAnisotropy == VK_TRUE && state.anisotropic)
		{
			sci.anisotropyEnable = VK_TRUE;
			sci.maxAnisotropy = std::clamp(
				static_cast<float>(state.maxAnisotropy),
				1.0f,
				(std::max)(1.0f, physProps.limits.maxSamplerAnisotropy));
		}

		VkSampler samp = VK_NULL_HANDLE;
		if (vk.vkCreateSampler(device, &sci, nullptr, &samp) != VK_SUCCESS)
		{
			return VK_NULL_HANDLE;
		}
		samplerCache.emplace(key, samp);
		return samp;
	}

	VkPipeline getOrCreatePipeline(const PipelineKey &key, VkRenderPass compatibleRenderPass)
	{
		const auto it = pipelineCache.find(key);
		if (it != pipelineCache.end())
		{
			return it->second;
		}

		VkShaderModule vsMod = key.isFfp
			? (key.instancingMode == 2u ? ffpBillboardVertMod : (key.instancingMode == 1u ? ffpInstancedVertMod : ffpVertMod))
			: canonicalVertMod;
		const VkCustomVertexShader *customVsEntry = nullptr;
		if (key.customVertexShader != RHI::kInvalidVertexShader)
		{
			const auto vsIt = customVertexShaders.find(key.customVertexShader);
			if (vsIt == customVertexShaders.end() || !vsIt->second.module)
			{
				return VK_NULL_HANDLE;
			}
			vsMod = vsIt->second.module;
			customVsEntry = &vsIt->second;
		}
		VkShaderModule psMod = combinerFragMod;
		if (key.customPixelShader != RHI::kInvalidPixelShader)
		{
			const auto psIt = customPixelShaders.find(key.customPixelShader);
			if (psIt == customPixelShaders.end() || !psIt->second)
			{
				return VK_NULL_HANDLE;
			}
			psMod = psIt->second;
		}
		// GeneralsX @performance Mr. Meeseeks 27/12/2026 Select specialized fragment SPIR-V module without discard when eligible.
		else if (key.combinerVariant == RHI::kGfxCombinerVariant_FastDiffuse && combinerFastDiffuseFragMod)
		{
			psMod = combinerFastDiffuseFragMod;
		}
		else if (key.combinerVariant == RHI::kGfxCombinerVariant_FastTex0Mod && combinerFastTex0ModFragMod)
		{
			psMod = combinerFastTex0ModFragMod;
		}
		else if (key.combinerVariant == RHI::kGfxCombinerVariant_NoDiscard && combinerNoDiscardFragMod)
		{
			psMod = combinerNoDiscardFragMod;
		}

		VkPipelineShaderStageCreateInfo stages[2] = {};
		stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
		stages[0].module = vsMod;
		stages[0].pName = "main";
		stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
		stages[1].module = psMod;
		stages[1].pName = "main";

		std::vector<VkVertexInputBindingDescription> bindings;
		std::vector<VkVertexInputAttributeDescription> attrs;
		if (customVsEntry)
		{
			bindings.push_back({ 0u, key.layout.stride > 0u ? key.layout.stride : 16u, VK_VERTEX_INPUT_RATE_VERTEX });
			if (customVsEntry->inputs.empty())
			{
				attrs.push_back({ 0u, 0u, VK_FORMAT_R32G32B32_SFLOAT, 0u });
			}
			else
			{
				for (const VulkanVsInputElement &el : customVsEntry->inputs)
				{
					VkFormat fmt = VK_FORMAT_R32G32B32A32_SFLOAT;
					switch (el.dataType)
					{
						case 0u: fmt = VK_FORMAT_R32_SFLOAT; break;
						case 1u: fmt = VK_FORMAT_R32G32_SFLOAT; break;
						case 2u: fmt = VK_FORMAT_R32G32B32_SFLOAT; break;
						case 3u: fmt = VK_FORMAT_R32G32B32A32_SFLOAT; break;
						case 4u:
						case 5u: fmt = VK_FORMAT_R8G8B8A8_UNORM; break;
						case 6u: fmt = VK_FORMAT_R16G16_SNORM; break;
						case 7u: fmt = VK_FORMAT_R16G16B16A16_SNORM; break;
						default: break;
					}
					attrs.push_back({ el.regIndex, 0u, fmt, el.offset });
				}
			}
		}
		else if (!key.isFfp)
		{
			bindings.push_back({ 0u, static_cast<uint32_t>(sizeof(RHI::GfxCanonicalVertex)), VK_VERTEX_INPUT_RATE_VERTEX });
			attrs.push_back({ 0u, 0u, VK_FORMAT_R32G32B32A32_SFLOAT, static_cast<uint32_t>(offsetof(RHI::GfxCanonicalVertex, position)) });
			attrs.push_back({ 1u, 0u, VK_FORMAT_R32G32B32A32_SFLOAT, static_cast<uint32_t>(offsetof(RHI::GfxCanonicalVertex, color)) });
			attrs.push_back({ 2u, 0u, VK_FORMAT_R32G32_SFLOAT, static_cast<uint32_t>(offsetof(RHI::GfxCanonicalVertex, uv)) });
			attrs.push_back({ 3u, 0u, VK_FORMAT_R32G32_SFLOAT, static_cast<uint32_t>(offsetof(RHI::GfxCanonicalVertex, uv) + sizeof(float) * 2) });
			attrs.push_back({ 4u, 0u, VK_FORMAT_R32G32_SFLOAT, static_cast<uint32_t>(offsetof(RHI::GfxCanonicalVertex, uv) + sizeof(float) * 4) });
			attrs.push_back({ 5u, 0u, VK_FORMAT_R32G32_SFLOAT, static_cast<uint32_t>(offsetof(RHI::GfxCanonicalVertex, uv) + sizeof(float) * 6) });
			attrs.push_back({ 6u, 0u, VK_FORMAT_R32_SFLOAT, static_cast<uint32_t>(offsetof(RHI::GfxCanonicalVertex, fog)) });
		}
		else if (key.isFfp && key.instancingMode == 2u)
		{
			bindings.push_back({ 0u, static_cast<uint32_t>(sizeof(RHI::GfxBillboardInstanceData)), VK_VERTEX_INPUT_RATE_INSTANCE });
			attrs.push_back({ 0u, 0u, VK_FORMAT_R32G32B32_SFLOAT, 0u });
			attrs.push_back({ 1u, 0u, VK_FORMAT_R8G8B8A8_UNORM, 12u });
			attrs.push_back({ 2u, 0u, VK_FORMAT_R32G32B32A32_SFLOAT, 16u });
			attrs.push_back({ 3u, 0u, VK_FORMAT_R32G32B32A32_SFLOAT, 32u });
		}
		else
		{
			bindings.push_back({ 0u, key.layout.stride > 0u ? key.layout.stride : 16u, VK_VERTEX_INPUT_RATE_VERTEX });
			bindings.push_back({ 1u, 0u, VK_VERTEX_INPUT_RATE_INSTANCE });

			std::array<bool, 8> activeLocs = {};
			for (uint32_t i = 0u; i < key.layout.attributeCount; ++i)
			{
				const RHI::GfxVertexAttribute &attr = key.layout.attributes[i];
				const uint32_t loc = attribLocationForSemantic(attr.semantic);
				if (loc >= activeLocs.size())
				{
					continue;
				}
				activeLocs[loc] = true;
				attrs.push_back({ loc, 0u, toVkVertexFormat(attr.format), attr.offset });
			}
			for (uint32_t loc = 0u; loc < activeLocs.size(); ++loc)
			{
				if (activeLocs[loc])
				{
					continue;
				}
				if (loc == 1u)
				{
					attrs.push_back({ loc, 1u, VK_FORMAT_R32G32B32_SFLOAT, 0u });
				}
				else if (loc == 2u)
				{
					attrs.push_back({ loc, 1u, VK_FORMAT_R32G32B32A32_SFLOAT, 16u });
				}
				else
				{
					attrs.push_back({ loc, 1u, VK_FORMAT_R32G32B32A32_SFLOAT, 32u });
				}
			}
			if (key.instancingMode == 1u)
			{
				bindings.push_back({ 2u, static_cast<uint32_t>(sizeof(RHI::GfxRigidInstanceData)), VK_VERTEX_INPUT_RATE_INSTANCE });
				attrs.push_back({ 8u, 2u, VK_FORMAT_R32G32B32A32_SFLOAT, 0u });
				attrs.push_back({ 9u, 2u, VK_FORMAT_R32G32B32A32_SFLOAT, 16u });
				attrs.push_back({ 10u, 2u, VK_FORMAT_R32G32B32A32_SFLOAT, 32u });
			}
		}

		VkPipelineVertexInputStateCreateInfo vertexInput = {};
		vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
		vertexInput.vertexBindingDescriptionCount = static_cast<uint32_t>(bindings.size());
		vertexInput.pVertexBindingDescriptions = bindings.data();
		vertexInput.vertexAttributeDescriptionCount = static_cast<uint32_t>(attrs.size());
		vertexInput.pVertexAttributeDescriptions = attrs.data();

		VkPipelineInputAssemblyStateCreateInfo inputAsm = {};
		inputAsm.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
		inputAsm.topology = static_cast<VkPrimitiveTopology>(key.topology);

		VkPipelineViewportStateCreateInfo vpState = {};
		vpState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
		vpState.viewportCount = 1u;
		vpState.scissorCount = 1u;

		VkPipelineRasterizationStateCreateInfo raster = {};
		raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
		raster.polygonMode = (physFeatures.fillModeNonSolid == VK_TRUE)
			? toVkPolygonMode(static_cast<RHI::GfxFillMode>(key.fillMode))
			: VK_POLYGON_MODE_FILL;
		raster.lineWidth = 1.0f;
		raster.frontFace = VK_FRONT_FACE_CLOCKWISE;
		raster.depthBiasEnable = key.zBiasEnable ? VK_TRUE : VK_FALSE;
		const RHI::GfxCullMode cullMode = static_cast<RHI::GfxCullMode>(key.cullMode);
		if (cullMode == RHI::GfxCullMode::Front)      raster.cullMode = VK_CULL_MODE_FRONT_BIT;
		else if (cullMode == RHI::GfxCullMode::Back)  raster.cullMode = VK_CULL_MODE_BACK_BIT;
		else                                          raster.cullMode = VK_CULL_MODE_NONE;

		VkPipelineMultisampleStateCreateInfo msaa = {};
		msaa.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
		msaa.rasterizationSamples = (key.sampleCount >= 4u) ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT;

		VkPipelineDepthStencilStateCreateInfo ds = {};
		ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
		// P0 fix: respect key.depthTestEnable cleanly instead of forcing VK_TRUE
		ds.depthTestEnable = key.depthTestEnable ? VK_TRUE : VK_FALSE;
		ds.depthWriteEnable = (key.depthTestEnable && key.depthWriteEnable) ? VK_TRUE : VK_FALSE;
		ds.depthCompareOp = key.depthTestEnable
			? toVkCompareOp(static_cast<RHI::GfxCompareFunc>(key.depthFunc))
			: VK_COMPARE_OP_ALWAYS;
		ds.stencilTestEnable = key.stencilEnable ? VK_TRUE : VK_FALSE;
		if (key.stencilEnable)
		{
			VkStencilOpState st = {};
			st.compareOp = toVkCompareOp(static_cast<RHI::GfxCompareFunc>(key.stencilFunc));
			st.failOp = toVkStencilOp(static_cast<RHI::GfxStencilOp>(key.stencilFail));
			st.depthFailOp = toVkStencilOp(static_cast<RHI::GfxStencilOp>(key.stencilDepthFail));
			st.passOp = toVkStencilOp(static_cast<RHI::GfxStencilOp>(key.stencilPass));
			ds.front = st;
			ds.back = st;
		}

		VkPipelineColorBlendAttachmentState blendAtt = {};
		blendAtt.blendEnable = key.alphaBlendEnable ? VK_TRUE : VK_FALSE;
		if (key.alphaBlendEnable)
		{
			const VkBlendOp vkOp = toVkBlendOp(static_cast<RHI::GfxBlendOp>(key.blendOp));
			blendAtt.colorBlendOp = vkOp;
			blendAtt.alphaBlendOp = vkOp;
			blendAtt.srcColorBlendFactor = toVkBlendFactorRgb(static_cast<RHI::GfxBlendFactor>(key.srcBlend));
			blendAtt.srcAlphaBlendFactor = toVkBlendFactorAlpha(static_cast<RHI::GfxBlendFactor>(key.srcBlend));
			blendAtt.dstColorBlendFactor = toVkBlendFactorRgb(static_cast<RHI::GfxBlendFactor>(key.dstBlend));
			blendAtt.dstAlphaBlendFactor = toVkBlendFactorAlpha(static_cast<RHI::GfxBlendFactor>(key.dstBlend));
		}
		if (key.colorWriteMask & RHI::GfxColorWrite_Red)   blendAtt.colorWriteMask |= VK_COLOR_COMPONENT_R_BIT;
		if (key.colorWriteMask & RHI::GfxColorWrite_Green) blendAtt.colorWriteMask |= VK_COLOR_COMPONENT_G_BIT;
		if (key.colorWriteMask & RHI::GfxColorWrite_Blue)  blendAtt.colorWriteMask |= VK_COLOR_COMPONENT_B_BIT;
		if (key.colorWriteMask & RHI::GfxColorWrite_Alpha) blendAtt.colorWriteMask |= VK_COLOR_COMPONENT_A_BIT;

		VkPipelineColorBlendStateCreateInfo blend = {};
		blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
		blend.attachmentCount = 1u;
		blend.pAttachments = &blendAtt;

		const VkDynamicState dynStates[6] = {
			VK_DYNAMIC_STATE_VIEWPORT,
			VK_DYNAMIC_STATE_SCISSOR,
			VK_DYNAMIC_STATE_DEPTH_BIAS,
			VK_DYNAMIC_STATE_STENCIL_REFERENCE,
			VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK,
			VK_DYNAMIC_STATE_STENCIL_WRITE_MASK
		};
		VkPipelineDynamicStateCreateInfo dyn = {};
		dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
		dyn.dynamicStateCount = 6u;
		dyn.pDynamicStates = dynStates;

		VkGraphicsPipelineCreateInfo pci = {};
		pci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
		pci.stageCount = 2u;
		pci.pStages = stages;
		pci.pVertexInputState = &vertexInput;
		pci.pInputAssemblyState = &inputAsm;
		pci.pViewportState = &vpState;
		pci.pRasterizationState = &raster;
		pci.pMultisampleState = &msaa;
		pci.pDepthStencilState = &ds;
		pci.pColorBlendState = &blend;
		pci.pDynamicState = &dyn;
		pci.layout = pipelineLayout;
		pci.renderPass = compatibleRenderPass;

		VkPipeline pipeline = VK_NULL_HANDLE;
		if (vk.vkCreateGraphicsPipelines(device, pipelineCacheObj, 1u, &pci, nullptr, &pipeline) != VK_SUCCESS)
		{
			return VK_NULL_HANDLE;
		}
		pipelineCache.emplace(key, pipeline);
		return pipeline;
	}

	void applyViewportScaled(const RHI::GfxViewport &viewport)
	{
		currentViewport = viewport;
		viewportValid = true;
		if (!renderPassActive)
		{
			return;
		}

		const uint32_t logicalW = targetWidth ? targetWidth : 1u;
		const uint32_t logicalH = targetHeight ? targetHeight : 1u;
		const uint32_t pixW = (activeTarget.colorTexture != RHI::kInvalidTexture) ? logicalW : swapchainExtent.width;
		const uint32_t pixH = (activeTarget.colorTexture != RHI::kInvalidTexture) ? logicalH : swapchainExtent.height;

		const double scaleX = static_cast<double>(pixW) / static_cast<double>(logicalW);
		const double scaleY = static_cast<double>(pixH) / static_cast<double>(logicalH);

		double vx = static_cast<double>(viewport.x) * scaleX;
		double vy = static_cast<double>(viewport.y) * scaleY;
		double vw = (std::max)(1.0, static_cast<double>(viewport.width) * scaleX);
		double vh = (std::max)(1.0, static_cast<double>(viewport.height) * scaleY);

		vx = std::clamp(vx, 0.0, static_cast<double>(pixW > 0u ? pixW - 1u : 0u));
		vy = std::clamp(vy, 0.0, static_cast<double>(pixH > 0u ? pixH - 1u : 0u));
		if (vx + vw > static_cast<double>(pixW)) vw = static_cast<double>(pixW) - vx;
		if (vy + vh > static_cast<double>(pixH)) vh = static_cast<double>(pixH) - vy;

		VkViewport vp = {};
		vp.x = static_cast<float>(vx);
		vp.y = static_cast<float>(vy);
		vp.width = static_cast<float>((std::max)(1.0, vw));
		vp.height = static_cast<float>((std::max)(1.0, vh));
		vp.minDepth = viewport.minZ;
		vp.maxDepth = viewport.maxZ;

		VkRect2D scissor = {};
		scissor.offset = { static_cast<int32_t>(vx), static_cast<int32_t>(vy) };
		scissor.extent = {
			static_cast<uint32_t>(std::clamp(vw, 0.0, static_cast<double>(pixW) - vx)),
			static_cast<uint32_t>(std::clamp(vh, 0.0, static_cast<double>(pixH) - vy))
		};

		VkCommandBuffer cmd = frames[frameIndex].cmdBuffer;
		vk.vkCmdSetViewport(cmd, 0u, 1u, &vp);
		vk.vkCmdSetScissor(cmd, 0u, 1u, &scissor);
	}

	bool allocateUniformSlice(size_t bytes, VkBuffer &outBuffer, uint32_t &outOffset, void *&outMapped)
	{
		FrameSlot &slot = frames[frameIndex];
		const size_t aligned = ((bytes + uniformAlignment - 1u) / uniformAlignment) * uniformAlignment;
		if (slot.uniformOffset + aligned > slot.uniformRing.size)
		{
			const size_t nextCap = (std::max)(kUniformRingBytes, aligned);
			VkBufferAllocation fresh;
			if (!createBufferAlloc(
					nextCap,
					VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
					VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
					true,
					fresh))
			{
				setError("Vulkan uniform ring overflow allocation failed");
				return false;
			}
			// GeneralsX @bugfix Mr. Meeseeks 27/12/2026 Retire old ring only after overflow allocation succeeds to avoid double-destroy.
			slot.overflowUniformRings.push_back(slot.uniformRing);
			slot.uniformRing = fresh;
			slot.uniformOffset = 0u;
		}
		outBuffer = slot.uniformRing.buffer;
		outMapped = static_cast<uint8_t *>(slot.uniformRing.mapped) + slot.uniformOffset;
		outOffset = static_cast<uint32_t>(slot.uniformOffset);
		slot.uniformOffset += aligned;
		return true;
	}

	bool allocateCanonicalSlice(size_t bytes, size_t align, VkBuffer &outBuffer, size_t &outOffset, void *&outMapped)
	{
		FrameSlot &slot = frames[frameIndex];
		const size_t start = ((slot.canonicalOffset + align - 1u) / align) * align;
		if (start + bytes > slot.canonicalRing.size)
		{
			const size_t newCap = (std::max)(static_cast<size_t>(slot.canonicalRing.size) * 2u, bytes);
			VkBufferAllocation fresh;
			if (!createBufferAlloc(
					newCap,
					VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
					VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
					true,
					fresh))
			{
				return false;
			}
			// GeneralsX @bugfix Mr. Meeseeks 27/12/2026 Retire old ring only after overflow allocation succeeds to avoid double-destroy.
			slot.overflowCanonicalRings.push_back(slot.canonicalRing);
			slot.canonicalRing = fresh;
			outBuffer = fresh.buffer;
			outMapped = fresh.mapped;
			outOffset = 0u;
			slot.canonicalOffset = bytes;
			return true;
		}
		outBuffer = slot.canonicalRing.buffer;
		outMapped = static_cast<uint8_t *>(slot.canonicalRing.mapped) + start;
		outOffset = start;
		slot.canonicalOffset = start + bytes;
		return true;
	}

	VkDescriptorSet allocateAndWriteUboSet(VkDescriptorPool pool, VkBuffer vsBuffer, VkBuffer psBuffer, bool isCustomPs)
	{
		VkDescriptorSet set = VK_NULL_HANDLE;
		VkDescriptorSetAllocateInfo dsai = {};
		dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		dsai.descriptorPool = pool;
		dsai.descriptorSetCount = 1u;
		dsai.pSetLayouts = &uboSetLayout;
		if (vk.vkAllocateDescriptorSets(device, &dsai, &set) != VK_SUCCESS || !set)
		{
			return VK_NULL_HANDLE;
		}
		const VkDeviceSize psRange = isCustomPs
			? sizeof(VulkanCustomPsUniformBlock)
			: sizeof(VulkanCombinerUniformBlock);
		VkDescriptorBufferInfo vsBufInfo = { vsBuffer, 0u, sizeof(VulkanVertexUniformBlock) };
		VkDescriptorBufferInfo psBufInfo = { psBuffer, 0u, psRange };

		VkWriteDescriptorSet writes[2] = {};
		writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[0].dstSet = set;
		writes[0].dstBinding = 0u;
		writes[0].descriptorCount = 1u;
		writes[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
		writes[0].pBufferInfo = &vsBufInfo;

		writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[1].dstSet = set;
		writes[1].dstBinding = 1u;
		writes[1].descriptorCount = 1u;
		writes[1].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
		writes[1].pBufferInfo = &psBufInfo;

		vk.vkUpdateDescriptorSets(device, 2u, writes, 0u, nullptr);
		return set;
	}

	VkDescriptorSet getOrAllocateUboSet(VkBuffer vsBuffer, VkBuffer psBuffer, bool isCustomPs)
	{
		FrameSlot &slot = frames[frameIndex];
		if (vsBuffer == slot.uniformRing.buffer && psBuffer == slot.uniformRing.buffer)
		{
			return isCustomPs ? slot.uboSetCustomPs : slot.uboSetCombiner;
		}
		const OverflowUboSetKey key{ vsBuffer, psBuffer, isCustomPs };
		const auto it = slot.overflowUboSets.find(key);
		if (it != slot.overflowUboSets.end())
		{
			return it->second;
		}
		if (!slot.overflowUboPool)
		{
			const VkDescriptorPoolSize poolSize = { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 128u };
			VkDescriptorPoolCreateInfo dpci = {};
			dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
			dpci.maxSets = 64u;
			dpci.poolSizeCount = 1u;
			dpci.pPoolSizes = &poolSize;
			if (vk.vkCreateDescriptorPool(device, &dpci, nullptr, &slot.overflowUboPool) != VK_SUCCESS)
			{
				return VK_NULL_HANDLE;
			}
		}
		VkDescriptorSet set = allocateAndWriteUboSet(slot.overflowUboPool, vsBuffer, psBuffer, isCustomPs);
		if (!set)
		{
			return VK_NULL_HANDLE;
		}
		slot.overflowUboSets.emplace(key, set);
		return set;
	}

	VkDescriptorSet getOrAllocateSamplerDescriptorSet(const RHI::GfxDrawBindings &bindings)
	{
		SamplerDescriptorKey skey;
		for (uint32_t stage = 0u; stage < 4u; ++stage)
		{
			VkImageView view = whiteTexture.view;
			VkSampler sampler = defaultSampler;
			if (bindings.textures[stage] != RHI::kInvalidTexture)
			{
				VkTextureResource *tex = findTexture(bindings.textures[stage]);
				if (tex && tex->view)
				{
					view = tex->view;
					sampler = getOrCreateSampler(bindings.samplers[stage]);
					tex->lastUsedInFrame = currentFrameId;
				}
			}
			skey.views[stage] = view;
			skey.samplers[stage] = sampler;
		}

		const auto it = persistentSamplerSets.find(skey);
		if (it != persistentSamplerSets.end())
		{
			return it->second.set;
		}

		VkDescriptorSet set = VK_NULL_HANDLE;
		VkDescriptorPool usedPool = VK_NULL_HANDLE;
		auto tryAllocFromPool = [&](VkDescriptorPool pool) -> VkResult {
			VkDescriptorSetAllocateInfo dsai = {};
			dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
			dsai.descriptorPool = pool;
			dsai.descriptorSetCount = 1u;
			dsai.pSetLayouts = &samplerSetLayout;
			return vk.vkAllocateDescriptorSets(device, &dsai, &set);
		};

		for (VkDescriptorPool pool : persistentSamplerPools)
		{
			const VkResult r = tryAllocFromPool(pool);
			if (r == VK_SUCCESS)
			{
				usedPool = pool;
				break;
			}
		}
		if (!usedPool)
		{
			const VkDescriptorPoolSize poolSize = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 8192u };
			VkDescriptorPoolCreateInfo dpci = {};
			dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
			dpci.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
			dpci.maxSets = 2048u;
			dpci.poolSizeCount = 1u;
			dpci.pPoolSizes = &poolSize;
			VkDescriptorPool extraPool = VK_NULL_HANDLE;
			if (vk.vkCreateDescriptorPool(device, &dpci, nullptr, &extraPool) != VK_SUCCESS)
			{
				return VK_NULL_HANDLE;
			}
			persistentSamplerPools.push_back(extraPool);
			if (tryAllocFromPool(extraPool) != VK_SUCCESS)
			{
				return VK_NULL_HANDLE;
			}
			usedPool = extraPool;
		}

		VkDescriptorImageInfo imgInfos[4] = {};
		VkWriteDescriptorSet writes[4] = {};
		for (uint32_t s = 0u; s < 4u; ++s)
		{
			imgInfos[s].sampler = skey.samplers[s];
			imgInfos[s].imageView = skey.views[s];
			imgInfos[s].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

			writes[s].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			writes[s].dstSet = set;
			writes[s].dstBinding = s;
			writes[s].descriptorCount = 1u;
			writes[s].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
			writes[s].pImageInfo = &imgInfos[s];
		}

		vk.vkUpdateDescriptorSets(device, 4u, writes, 0u, nullptr);
		persistentSamplerSets.emplace(skey, PersistentSamplerSet{ set, usedPool, skey.views });
		return set;
	}

	bool bindPipelineAndDescriptors(
		bool isFfp,
		const RHI::GfxPipelineState &pipeline,
		const RHI::GfxVertexLayout *vertexLayout,
		const RHI::GfxDrawBindings &bindings,
		const RHI::GfxVertexUniforms *vertexUniforms,
		RHI::VertexShaderHandle customVertexShader,
		const std::array<std::array<float, 4>, 96> *customVsConstants,
		uint8_t instancingMode = 0u)
	{
		PipelineKey pkey;
		pkey.isFfp = isFfp;
		pkey.instancingMode = instancingMode;
		// GeneralsX @performance Mr. Meeseeks 27/12/2026 Compute shared combiner variant for pipeline cache key.
		pkey.combinerVariant = RHI::selectCombinerVariant(bindings, false, false);
		pkey.customVertexShader = customVertexShader;
		pkey.customPixelShader = bindings.pixelShader;
		pkey.colorFormat = static_cast<uint32_t>(activeColorFormat);
		pkey.depthFormat = static_cast<uint32_t>(activeDepthFormat);
		pkey.sampleCount = activeSampleCount;
		pkey.resolveToSwapchain = activeResolveToSwapchain;
		pkey.isOffscreen = (activeTarget.colorTexture != RHI::kInvalidTexture);
		pkey.topology = static_cast<uint32_t>(toVkTopology(pipeline.topology));
		pkey.alphaBlendEnable = pipeline.alphaBlendEnable;
		if (pipeline.alphaBlendEnable)
		{
			pkey.srcBlend = static_cast<uint8_t>(pipeline.srcBlend);
			pkey.dstBlend = static_cast<uint8_t>(pipeline.dstBlend);
			pkey.blendOp = static_cast<uint8_t>(pipeline.blendOp);
		}
		pkey.colorWriteMask = static_cast<uint8_t>(pipeline.colorWriteMask & 0x0fu);
		pkey.depthTestEnable = pipeline.depthTestEnable;
		pkey.depthWriteEnable = pipeline.depthTestEnable && pipeline.depthWriteEnable;
		pkey.depthFunc = static_cast<uint8_t>(pipeline.depthTestEnable ? pipeline.depthFunc : RHI::GfxCompareFunc::Always);
		pkey.cullMode = static_cast<uint8_t>(pipeline.cullMode);
		pkey.fillMode = static_cast<uint8_t>(pipeline.fillMode);
		pkey.zBiasEnable = (pipeline.zBias != 0);
		pkey.stencilEnable = pipeline.stencilEnable;
		if (pipeline.stencilEnable)
		{
			pkey.stencilFunc = static_cast<uint8_t>(pipeline.stencilFunc);
			pkey.stencilFail = static_cast<uint8_t>(pipeline.stencilFail);
			pkey.stencilDepthFail = static_cast<uint8_t>(pipeline.stencilDepthFail);
			pkey.stencilPass = static_cast<uint8_t>(pipeline.stencilPass);
		}
		if ((isFfp || customVertexShader != RHI::kInvalidVertexShader) && vertexLayout)
		{
			pkey.layout = *vertexLayout;
		}

		VkCommandBuffer cmd = frames[frameIndex].cmdBuffer;
		if (!hasLastPipelineKey || !(pkey == lastPipelineKey))
		{
			VkPipeline pso = getOrCreatePipeline(pkey, activeRenderPass);
			if (!pso)
			{
				return false;
			}
			if (pso != boundPipeline)
			{
				vk.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pso);
				boundPipeline = pso;
			}
			lastPipelineKey = pkey;
			hasLastPipelineKey = true;
		}

		if (pkey.zBiasEnable && (!zBiasSet || pipeline.zBias != boundZBias))
		{
			vk.vkCmdSetDepthBias(cmd, static_cast<float>(pipeline.zBias) * -2.0f, 0.0f, 0.0f);
			boundZBias = pipeline.zBias;
			zBiasSet = true;
		}

		if (pipeline.stencilEnable)
		{
			const uint32_t ref = pipeline.stencilRef & 0xffu;
			const uint32_t readMask = pipeline.stencilReadMask & 0xffu;
			const uint32_t writeMask = pipeline.stencilWriteMask & 0xffu;
			if (!stencilRefSet || ref != boundStencilRef)
			{
				vk.vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, ref);
				boundStencilRef = ref;
			}
			if (!stencilRefSet || readMask != boundStencilReadMask)
			{
				vk.vkCmdSetStencilCompareMask(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, readMask);
				boundStencilReadMask = readMask;
			}
			if (!stencilRefSet || writeMask != boundStencilWriteMask)
			{
				vk.vkCmdSetStencilWriteMask(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, writeMask);
				boundStencilWriteMask = writeMask;
			}
			stencilRefSet = true;
		}

		if (boundVsUboBuffer == VK_NULL_HANDLE)
		{
			boundVsUboBuffer = frames[frameIndex].uniformRing.buffer;
			boundVsUboOffset = 0u;
		}
		if (boundPsUboBuffer == VK_NULL_HANDLE)
		{
			boundPsUboBuffer = frames[frameIndex].uniformRing.buffer;
			boundPsUboOffset = 0u;
		}

		bool dynOffsetChanged = false;
		if (customVertexShader != RHI::kInvalidVertexShader && vertexUniforms)
		{
			VulkanCustomVsUniformBlock customVsBlock;
			if (customVsConstants)
			{
				std::memcpy(customVsBlock.vsConst, customVsConstants->data(), sizeof(customVsBlock.vsConst));
			}
			std::memcpy(customVsBlock.viewport, vertexUniforms->viewport, sizeof(customVsBlock.viewport));
			customVsBlock.flags[0] = vertexUniforms->fogEnable;
			if (!hasLastCustomVsBlock || boundVsUboBuffer == VK_NULL_HANDLE || boundVsUboOffset == UINT32_MAX ||
				std::memcmp(&customVsBlock, &lastCustomVsBlock, sizeof(customVsBlock)) != 0)
			{
				VkBuffer buf = VK_NULL_HANDLE;
				uint32_t offset = 0u;
				void *mapped = nullptr;
				if (!allocateUniformSlice(sizeof(VulkanVertexUniformBlock), buf, offset, mapped))
				{
					return false;
				}
				std::memcpy(mapped, &customVsBlock, sizeof(customVsBlock));
				boundVsUboBuffer = buf;
				boundVsUboOffset = offset;
				lastCustomVsBlock = customVsBlock;
				hasLastCustomVsBlock = true;
				hasLastVertexBlock = false;
				dynOffsetChanged = true;
			}
		}
		else if (isFfp && vertexUniforms)
		{
			const uint32_t fvfFlags = fvfFlagsFromLayout(*vertexLayout);
			const bool versionSkip = (hasLastVertexBlock &&
				vertexUniforms->version != 0u &&
				vertexUniforms->version == lastVertexUniformVersion &&
				fvfFlags == lastVertexFvfFlags &&
				boundVsUboBuffer != VK_NULL_HANDLE &&
				boundVsUboOffset != UINT32_MAX);
			if (!versionSkip)
			{
				VkBuffer buf = VK_NULL_HANDLE;
				uint32_t offset = 0u;
				void *mapped = nullptr;
				if (!allocateUniformSlice(sizeof(VulkanVertexUniformBlock), buf, offset, mapped))
				{
					return false;
				}
				packVulkanVertexUniformBlockInto(*reinterpret_cast<VulkanVertexUniformBlock *>(mapped), *vertexUniforms, fvfFlags);
				boundVsUboBuffer = buf;
				boundVsUboOffset = offset;
				hasLastVertexBlock = true;
				hasLastCustomVsBlock = false;
				lastVertexUniformVersion = vertexUniforms->version;
				lastVertexFvfFlags = fvfFlags;
				dynOffsetChanged = true;
			}
		}

		const bool isCustomPs = (bindings.pixelShader != RHI::kInvalidPixelShader);
		if (isCustomPs)
		{
			VulkanCustomPsUniformBlock psCustomBlock;
			std::memcpy(psCustomBlock.psConst, bindings.pixelShaderConstants.data(), sizeof(psCustomBlock.psConst));
			std::memcpy(psCustomBlock.fogColor, bindings.uniforms.fogColor, sizeof(psCustomBlock.fogColor));
			psCustomBlock.alphaParams[0] = floatToBits(bindings.uniforms.alphaRef);
			psCustomBlock.alphaParams[1] = bindings.uniforms.alphaFunc;
			psCustomBlock.alphaParams[2] = bindings.uniforms.alphaTestEnable;
			psCustomBlock.alphaParams[3] = 0u;
			for (size_t s = 0u; s < 4u; ++s)
			{
				std::memcpy(psCustomBlock.bumpEnvMat[s], bindings.bumpEnvMat[s].data(), sizeof(psCustomBlock.bumpEnvMat[s]));
				psCustomBlock.bumpEnvLum[s][0] = bindings.bumpEnvLum[s][0];
				psCustomBlock.bumpEnvLum[s][1] = bindings.bumpEnvLum[s][1];
				psCustomBlock.texTransformFlags[s] = bindings.texTransformFlags[s];
			}
			if (!hasLastCustomPsBlock || boundPsUboBuffer == VK_NULL_HANDLE || boundPsUboOffset == UINT32_MAX ||
				std::memcmp(&psCustomBlock, &lastCustomPsBlock, sizeof(psCustomBlock)) != 0)
			{
				VkBuffer buf = VK_NULL_HANDLE;
				uint32_t offset = 0u;
				void *mapped = nullptr;
				if (!allocateUniformSlice(sizeof(VulkanCustomPsUniformBlock), buf, offset, mapped))
				{
					return false;
				}
				std::memcpy(mapped, &psCustomBlock, sizeof(psCustomBlock));
				boundPsUboBuffer = buf;
				boundPsUboOffset = offset;
				lastCustomPsBlock = psCustomBlock;
				hasLastCustomPsBlock = true;
				hasLastCombinerUniforms = false;
				lastCombinerVersion = 0u;
				dynOffsetChanged = true;
			}
		}
		else
		{
			const bool combinerVersionHit = (hasLastCombinerUniforms &&
				bindings.combinerVersion != 0u &&
				bindings.combinerVersion == lastCombinerVersion &&
				boundPsUboBuffer != VK_NULL_HANDLE &&
				boundPsUboOffset != UINT32_MAX);
			if (!combinerVersionHit)
			{
				VulkanCombinerUniformBlock combinerBlock;
				combinerBlock.base = bindings.uniforms;
				std::memcpy(combinerBlock.colorArg0, bindings.colorArg0.data(), sizeof(combinerBlock.colorArg0));
				std::memcpy(combinerBlock.alphaArg0, bindings.alphaArg0.data(), sizeof(combinerBlock.alphaArg0));
				if (!hasLastCombinerUniforms || boundPsUboOffset == UINT32_MAX ||
					std::memcmp(&combinerBlock, &lastCombinerUniforms, sizeof(combinerBlock)) != 0)
				{
					VkBuffer buf = VK_NULL_HANDLE;
					uint32_t offset = 0u;
					void *mapped = nullptr;
					if (!allocateUniformSlice(sizeof(VulkanCombinerUniformBlock), buf, offset, mapped))
					{
						return false;
					}
					std::memcpy(mapped, &combinerBlock, sizeof(combinerBlock));
					boundPsUboBuffer = buf;
					boundPsUboOffset = offset;
					lastCombinerUniforms = combinerBlock;
					hasLastCombinerUniforms = true;
					dynOffsetChanged = true;
				}
				hasLastCustomPsBlock = false;
				lastCombinerVersion = bindings.combinerVersion;
			}
		}

		VkDescriptorSet uboSet = getOrAllocateUboSet(boundVsUboBuffer, boundPsUboBuffer, isCustomPs);
		VkDescriptorSet samplerSet = getOrAllocateSamplerDescriptorSet(bindings);
		if (!uboSet || !samplerSet)
		{
			return false;
		}

		if (uboSet != boundUboSet || dynOffsetChanged)
		{
			const uint32_t dynOffsets[2] = { boundVsUboOffset, boundPsUboOffset };
			vk.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout,
				0u, 1u, &uboSet, 2u, dynOffsets);
			boundUboSet = uboSet;
		}
		if (samplerSet != boundSamplerSet)
		{
			vk.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout,
				1u, 1u, &samplerSet, 0u, nullptr);
			boundSamplerSet = samplerSet;
		}
		return true;
	}

	void destroyLogicalDeviceOnly()
	{
		if (device)
		{
			flushPendingUploadsIfNeeded();
			vk.vkDeviceWaitIdle(device);

			drainRetiredResources(UINT64_MAX, true);

			for (TextureSlot &ts : textureSlots)
			{
				if (!ts.alive) continue;
				VkTextureResource &tex = ts.res;
				for (VkImageView mv : tex.mipViews)
				{
					if (mv) vk.vkDestroyImageView(device, mv, nullptr);
				}
				if (tex.view) vk.vkDestroyImageView(device, tex.view, nullptr);
				if (tex.image) vk.vkDestroyImage(device, tex.image, nullptr);
				if (tex.memAlloc.memory) memAllocator.free(tex.memAlloc);
			}
			textureSlots.clear();
			freeTextureHandles.clear();

			for (BufferSlot &bs : bufferSlots)
			{
				if (!bs.alive) continue;
				for (VkBufferAllocation &alloc : bs.res.pool)
				{
					destroyBufferAlloc(alloc);
				}
			}
			bufferSlots.clear();
			freeBufferHandles.clear();

			for (FrameSlot &slot : frames)
			{
				for (VkBufferAllocation &alloc : slot.overflowUniformRings)
				{
					destroyBufferAlloc(alloc);
				}
				slot.overflowUniformRings.clear();
				for (VkBufferAllocation &alloc : slot.overflowCanonicalRings)
				{
					destroyBufferAlloc(alloc);
				}
				slot.overflowCanonicalRings.clear();
				for (VkBufferAllocation &alloc : slot.overflowStagingRings)
				{
					destroyBufferAlloc(alloc);
				}
				slot.overflowStagingRings.clear();
				destroyBufferAlloc(slot.uniformRing);
				destroyBufferAlloc(slot.canonicalRing);
				destroyBufferAlloc(slot.stagingRing);
				slot.overflowUboSets.clear();
				if (slot.overflowUboPool) vk.vkDestroyDescriptorPool(device, slot.overflowUboPool, nullptr);
				if (slot.timestampPool && vk.vkDestroyQueryPool) vk.vkDestroyQueryPool(device, slot.timestampPool, nullptr);
				if (slot.imageAvailableSem) vk.vkDestroySemaphore(device, slot.imageAvailableSem, nullptr);
				if (slot.inFlightFence) vk.vkDestroyFence(device, slot.inFlightFence, nullptr);
				if (slot.cmdPool) vk.vkDestroyCommandPool(device, slot.cmdPool, nullptr);
				slot = {};
			}

			for (VkBufferAllocation &ov : uploadOverflowStagingRings)
			{
				destroyBufferAlloc(ov);
			}
			uploadOverflowStagingRings.clear();
			destroyBufferAlloc(uploadStagingRing);
			uploadStagingOffset = 0u;
			uploadCmdOpen = false;

			persistentSamplerSets.clear();
			for (VkDescriptorPool dp : persistentSamplerPools)
			{
				if (dp) vk.vkDestroyDescriptorPool(device, dp, nullptr);
			}
			persistentSamplerPools.clear();
			if (uboDescPool) vk.vkDestroyDescriptorPool(device, uboDescPool, nullptr);
			uboDescPool = VK_NULL_HANDLE;
			defaultSampler = VK_NULL_HANDLE;

			for (auto &[key, samp] : samplerCache)
			{
				(void)key;
				if (samp) vk.vkDestroySampler(device, samp, nullptr);
			}
			samplerCache.clear();

			for (auto &[key, pso] : pipelineCache)
			{
				(void)key;
				if (pso) vk.vkDestroyPipeline(device, pso, nullptr);
			}
			pipelineCache.clear();

			for (auto &[handle, cvs] : customVertexShaders)
			{
				(void)handle;
				if (cvs.module) vk.vkDestroyShaderModule(device, cvs.module, nullptr);
			}
			customVertexShaders.clear();
			for (auto &[handle, cps] : customPixelShaders)
			{
				(void)handle;
				if (cps) vk.vkDestroyShaderModule(device, cps, nullptr);
			}
			customPixelShaders.clear();

			for (auto &[key, fb] : framebufferCache)
			{
				(void)key;
				if (fb) vk.vkDestroyFramebuffer(device, fb, nullptr);
			}
			framebufferCache.clear();

			for (auto &[key, rp] : renderPassCache)
			{
				(void)key;
				if (rp) vk.vkDestroyRenderPass(device, rp, nullptr);
			}
			renderPassCache.clear();

			for (auto &[key, depth] : offscreenDepthCache)
			{
				(void)key;
				destroyDepthResources(depth);
			}
			offscreenDepthCache.clear();
			destroySwapchainObjects();

			destroyBufferAlloc(defaultAttrBuffer);
			if (whiteTexture.view) vk.vkDestroyImageView(device, whiteTexture.view, nullptr);
			if (whiteTexture.image) vk.vkDestroyImage(device, whiteTexture.image, nullptr);
			if (whiteTexture.memAlloc.memory) memAllocator.free(whiteTexture.memAlloc);
			whiteTexture = {};

			if (memAllocator.totalVkAllocations > 0u)
			{
				fprintf(stderr, "INFO: VulkanMemoryAllocator stats: totalVkAllocations=%llu, totalSubAllocations=%llu, activeBlocks=%llu\n",
					static_cast<unsigned long long>(memAllocator.totalVkAllocations),
					static_cast<unsigned long long>(memAllocator.totalSubAllocations),
					static_cast<unsigned long long>(memAllocator.activeVkAllocations));
			}
			memAllocator.destroyAll();

			if (pipelineCacheObj)
			{
				if (vk.vkGetPipelineCacheData && !pipelineCachePath.empty())
				{
					size_t cacheSize = 0u;
					if (vk.vkGetPipelineCacheData(device, pipelineCacheObj, &cacheSize, nullptr) == VK_SUCCESS &&
						cacheSize > 0u && cacheSize <= kMaxPipelineCacheBytes)
					{
						std::vector<uint8_t> cacheData(cacheSize);
						if (vk.vkGetPipelineCacheData(device, pipelineCacheObj, &cacheSize, cacheData.data()) == VK_SUCCESS && cacheSize > 0u)
						{
							cacheData.resize(cacheSize);
							savePipelineCacheFile(pipelineCachePath, cacheData);
						}
					}
				}
				vk.vkDestroyPipelineCache(device, pipelineCacheObj, nullptr);
			}
			pipelineCacheObj = VK_NULL_HANDLE;
			if (pipelineLayout) vk.vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
			pipelineLayout = VK_NULL_HANDLE;
			if (uboSetLayout) vk.vkDestroyDescriptorSetLayout(device, uboSetLayout, nullptr);
			uboSetLayout = VK_NULL_HANDLE;
			if (samplerSetLayout) vk.vkDestroyDescriptorSetLayout(device, samplerSetLayout, nullptr);
			samplerSetLayout = VK_NULL_HANDLE;
			if (canonicalVertMod) vk.vkDestroyShaderModule(device, canonicalVertMod, nullptr);
			canonicalVertMod = VK_NULL_HANDLE;
			if (ffpVertMod) vk.vkDestroyShaderModule(device, ffpVertMod, nullptr);
			ffpVertMod = VK_NULL_HANDLE;
			if (ffpInstancedVertMod) vk.vkDestroyShaderModule(device, ffpInstancedVertMod, nullptr);
			ffpInstancedVertMod = VK_NULL_HANDLE;
			if (ffpBillboardVertMod) vk.vkDestroyShaderModule(device, ffpBillboardVertMod, nullptr);
			ffpBillboardVertMod = VK_NULL_HANDLE;
			if (combinerFragMod) vk.vkDestroyShaderModule(device, combinerFragMod, nullptr);
			combinerFragMod = VK_NULL_HANDLE;
			if (combinerNoDiscardFragMod) vk.vkDestroyShaderModule(device, combinerNoDiscardFragMod, nullptr);
			combinerNoDiscardFragMod = VK_NULL_HANDLE;
			if (combinerFastTex0ModFragMod) vk.vkDestroyShaderModule(device, combinerFastTex0ModFragMod, nullptr);
			combinerFastTex0ModFragMod = VK_NULL_HANDLE;
			if (combinerFastDiffuseFragMod) vk.vkDestroyShaderModule(device, combinerFastDiffuseFragMod, nullptr);
			combinerFastDiffuseFragMod = VK_NULL_HANDLE;

			if (uploadFence) vk.vkDestroyFence(device, uploadFence, nullptr);
			uploadFence = VK_NULL_HANDLE;
			if (uploadCmdPool) vk.vkDestroyCommandPool(device, uploadCmdPool, nullptr);
			uploadCmdPool = VK_NULL_HANDLE;
			uploadCmdBuffer = VK_NULL_HANDLE;

			vk.vkDestroyDevice(device, nullptr);
			device = VK_NULL_HANDLE;
		}

		if (surface && instance)
		{
			vk.vkDestroySurfaceKHR(instance, surface, nullptr);
			surface = VK_NULL_HANDLE;
		}
		graphicsQueue = VK_NULL_HANDLE;
		presentQueue = VK_NULL_HANDLE;
		graphicsQueueFamily = UINT32_MAX;
		presentQueueFamily = UINT32_MAX;
		frameStarted = false;
		hasAcquiredImage = false;
		hasLastPresentedSnapshot = false;
		lastPresentedAllocFailed = false;
		pendingReopenTarget = false;
		renderPassActive = false;
		activeRenderPass = VK_NULL_HANDLE;
		deviceReady = false;
	}
};

VulkanBackend::VulkanBackend(std::string *externalErrorSink) :
	m_impl(std::make_unique<Impl>())
{
	m_impl->externalErrorSink = externalErrorSink;
	g_activeVulkanBackend.store(this, std::memory_order_release);
}

VulkanBackend::~VulkanBackend()
{
	destroyDevice();
	VulkanBackend *expected = this;
	g_activeVulkanBackend.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
}

const std::string &VulkanBackend::lastError() const
{
	return m_impl->lastError;
}

bool VulkanBackend::canSubmitFrameActive()
{
	VulkanBackend *active = g_activeVulkanBackend.load(std::memory_order_acquire);
	return active ? active->canSubmitFrame() : true;
}

bool VulkanBackend::canSubmitFrame() const
{
#ifdef SAGE_USE_SDL3
	if (!m_impl->deviceReady || !m_impl->window)
	{
		return false;
	}
	if (isExternalWindow(m_impl->window))
	{
		return m_impl->swapchainDesc.width > 0u && m_impl->swapchainDesc.height > 0u;
	}
	const SDL_WindowFlags flags = SDL_GetWindowFlags(m_impl->window);
	if ((flags & SDL_WINDOW_MINIMIZED) != 0)
	{
		return false;
	}
	int pixW = 0;
	int pixH = 0;
	SDL_GetWindowSizeInPixels(m_impl->window, &pixW, &pixH);
	if (pixW <= 0 || pixH <= 0)
	{
		return false;
	}
#endif
	return true;
}

bool VulkanBackend::initializeAdapter()
{
	if (m_impl->instance && m_impl->physicalDevice)
	{
		return true;
	}

	if (!loadVulkanGlobal(m_impl->vk, m_impl->lastError))
	{
		m_impl->setError(m_impl->lastError);
		fprintf(stderr, "ERROR: VulkanBackend - %s\n", m_impl->lastError.c_str());
		return false;
	}

	uint32_t instanceVersion = VK_API_VERSION_1_0;
	if (!m_impl->vk.vkEnumerateInstanceVersion ||
		m_impl->vk.vkEnumerateInstanceVersion(&instanceVersion) != VK_SUCCESS ||
		instanceVersion < VK_API_VERSION_1_1)
	{
		m_impl->setError("Vulkan 1.1+ loader required");
		fprintf(stderr, "ERROR: VulkanBackend - %s\n", m_impl->lastError.c_str());
		return false;
	}

#ifdef SAGE_USE_SDL3
	Uint32 sdlExtCount = 0u;
	const char *const *sdlExts = SDL_Vulkan_GetInstanceExtensions(&sdlExtCount);
	if (!sdlExts || sdlExtCount == 0u)
	{
		m_impl->setError(std::string("SDL_Vulkan_GetInstanceExtensions failed: ") + SDL_GetError());
		fprintf(stderr, "ERROR: VulkanBackend - %s\n", m_impl->lastError.c_str());
		return false;
	}

	std::vector<const char *> enabledExts(sdlExts, sdlExts + sdlExtCount);
	uint32_t availExtCount = 0u;
	m_impl->vk.vkEnumerateInstanceExtensionProperties(nullptr, &availExtCount, nullptr);
	std::vector<VkExtensionProperties> availExts(availExtCount);
	if (availExtCount > 0u)
	{
		m_impl->vk.vkEnumerateInstanceExtensionProperties(nullptr, &availExtCount, availExts.data());
	}
	bool hasPortability = false;
	for (const VkExtensionProperties &ext : availExts)
	{
		if (std::strcmp(ext.extensionName, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME) == 0)
		{
			hasPortability = true;
			break;
		}
	}

	VkApplicationInfo appInfo = {};
	appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
	appInfo.pApplicationName = "GeneralsX";
	appInfo.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
	appInfo.pEngineName = "SAGE";
	appInfo.engineVersion = VK_MAKE_VERSION(1, 0, 0);
	appInfo.apiVersion = VK_API_VERSION_1_1;

	VkInstanceCreateInfo ici = {};
	ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
	ici.pApplicationInfo = &appInfo;
	if (hasPortability)
	{
		enabledExts.push_back(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
		ici.flags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
	}
	ici.enabledExtensionCount = static_cast<uint32_t>(enabledExts.size());
	ici.ppEnabledExtensionNames = enabledExts.data();

	if (m_impl->vk.vkCreateInstance(&ici, nullptr, &m_impl->instance) != VK_SUCCESS)
	{
		m_impl->setError("vkCreateInstance failed");
		fprintf(stderr, "ERROR: VulkanBackend - %s\n", m_impl->lastError.c_str());
		return false;
	}
	m_impl->instanceOwned = true;
	if (!loadVulkanInstance(m_impl->vk, m_impl->instance, m_impl->lastError))
	{
		m_impl->setError(m_impl->lastError);
		fprintf(stderr, "ERROR: VulkanBackend - %s\n", m_impl->lastError.c_str());
		m_impl->vk.vkDestroyInstance(m_impl->instance, nullptr);
		m_impl->instance = VK_NULL_HANDLE;
		m_impl->instanceOwned = false;
		return false;
	}

	uint32_t deviceCount = 0u;
	m_impl->vk.vkEnumeratePhysicalDevices(m_impl->instance, &deviceCount, nullptr);
	if (deviceCount == 0u)
	{
		m_impl->setError("No Vulkan physical devices found");
		fprintf(stderr, "ERROR: VulkanBackend - %s\n", m_impl->lastError.c_str());
		return false;
	}
	std::vector<VkPhysicalDevice> physDevices(deviceCount);
	m_impl->vk.vkEnumeratePhysicalDevices(m_impl->instance, &deviceCount, physDevices.data());

	std::vector<GpuCandidate> candidates;
	std::vector<VkPhysicalDevice> eligibleDevices;
	candidates.reserve(deviceCount);
	eligibleDevices.reserve(deviceCount);

	for (VkPhysicalDevice dev : physDevices)
	{
		VkPhysicalDeviceProperties props = {};
		m_impl->vk.vkGetPhysicalDeviceProperties(dev, &props);
		if (props.apiVersion < VK_API_VERSION_1_1)
		{
			continue;
		}

		uint32_t devExtCount = 0u;
		m_impl->vk.vkEnumerateDeviceExtensionProperties(dev, nullptr, &devExtCount, nullptr);
		std::vector<VkExtensionProperties> devExts(devExtCount);
		if (devExtCount > 0u)
		{
			m_impl->vk.vkEnumerateDeviceExtensionProperties(dev, nullptr, &devExtCount, devExts.data());
		}
		bool hasSwapchain = false;
		for (const VkExtensionProperties &ext : devExts)
		{
			if (std::strcmp(ext.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0)
			{
				hasSwapchain = true;
				break;
			}
		}
		if (!hasSwapchain)
		{
			continue;
		}

		VkPhysicalDeviceMemoryProperties mem = {};
		m_impl->vk.vkGetPhysicalDeviceMemoryProperties(dev, &mem);
		uint64_t vram = 0u;
		for (uint32_t h = 0u; h < mem.memoryHeapCount; ++h)
		{
			if (mem.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
			{
				vram += mem.memoryHeaps[h].size;
			}
		}

		GpuCandidate c;
		c.name = props.deviceName;
		c.kind = toGpuDeviceKind(props.deviceType);
		c.dedicatedVideoMemory = vram;
		candidates.push_back(c);
		eligibleDevices.push_back(dev);
	}

	if (eligibleDevices.empty())
	{
		m_impl->setError("No Vulkan 1.1+ swapchain-capable physical devices found");
		fprintf(stderr, "ERROR: VulkanBackend - %s\n", m_impl->lastError.c_str());
		return false;
	}

	const int best = chooseBestGpu(candidates.data(), candidates.size());
	const size_t chosenIndex = (best >= 0) ? static_cast<size_t>(best) : 0u;
	m_impl->physicalDevice = eligibleDevices[chosenIndex];
	m_impl->vk.vkGetPhysicalDeviceProperties(m_impl->physicalDevice, &m_impl->physProps);
	m_impl->vk.vkGetPhysicalDeviceFeatures(m_impl->physicalDevice, &m_impl->physFeatures);
	m_impl->vk.vkGetPhysicalDeviceMemoryProperties(m_impl->physicalDevice, &m_impl->physMemProps);

	VkFormatProperties depthProps = {};
	m_impl->vk.vkGetPhysicalDeviceFormatProperties(m_impl->physicalDevice, VK_FORMAT_D32_SFLOAT_S8_UINT, &depthProps);
	if (depthProps.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)
	{
		m_impl->depthFormat = VK_FORMAT_D32_SFLOAT_S8_UINT;
	}
	else
	{
		m_impl->depthFormat = VK_FORMAT_D24_UNORM_S8_UINT;
	}

	VkFormatProperties bc1Props = {};
	m_impl->vk.vkGetPhysicalDeviceFormatProperties(m_impl->physicalDevice, VK_FORMAT_BC1_RGBA_UNORM_BLOCK, &bc1Props);
	const bool bcSampled = (bc1Props.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) != 0;

	RHI::GfxAdapterInfo &info = m_impl->cachedAdapterInfo;
	info = {};
	info.driverName = "Vulkan";
	info.description = m_impl->physProps.deviceName;
	info.vendorId = m_impl->physProps.vendorID;
	info.deviceId = m_impl->physProps.deviceID;
	info.whqlLevel = 1u;
	info.maxTextureSize = (std::min)(16384u, m_impl->physProps.limits.maxImageDimension2D);
	info.maxAnisotropy = (m_impl->physFeatures.samplerAnisotropy == VK_TRUE)
		? static_cast<uint32_t>(m_impl->physProps.limits.maxSamplerAnisotropy)
		: 1u;
	info.availableTextureMem = static_cast<uint32_t>(
		(std::min)(candidates[chosenIndex].dedicatedVideoMemory, uint64_t{ 2147483647ull }));
	info.supportsBCCompression = (m_impl->physFeatures.textureCompressionBC == VK_TRUE) && bcSampled;
	const VkSampleCountFlags msaaMask =
		m_impl->physProps.limits.framebufferColorSampleCounts &
		m_impl->physProps.limits.framebufferDepthSampleCounts;
	info.supportsMSAA4x = (msaaMask & VK_SAMPLE_COUNT_4_BIT) != 0;
	info.supportsGpuFixedFunction = true;
	// GeneralsX @performance Mr. Meeseeks 26/12/2026 Advertise Wave 6.1 rigid instancing and Wave 6.3 GPU billboard expansion.
	info.supportsGpuInstancing = true;
	info.supportsGpuBillboardInstancing = true;
	info.supportsZBias = true;
	info.supportsBlendOp = true;
	info.supportsBorderAddress = true;
	info.supportsGammaRamp = false; // Pending SPIR-V UBO upgrade in combiner.frag
	info.supportsDot3 = true;
	info.supportsSpecular = false;  // Pending SPIR-V UBO upgrade in ffp.vert
	info.supportsBgraTextures = true;
	info.supportsBumpEnvMap = false; // Pending SPIR-V UBO upgrade in combiner.frag
	info.defaultDisplayMode = { 1024u, 768u, 60u };

	const SDL_DisplayID primaryDisplay = SDL_GetPrimaryDisplay();
	if (primaryDisplay != 0)
	{
		if (const SDL_DisplayMode *desktopMode = SDL_GetDesktopDisplayMode(primaryDisplay))
		{
			const float density = desktopMode->pixel_density > 0.0f ? desktopMode->pixel_density : 1.0f;
			const uint32_t dw = static_cast<uint32_t>(desktopMode->w * density + 0.5f);
			const uint32_t dh = static_cast<uint32_t>(desktopMode->h * density + 0.5f);
			if (dw > 0u && dh > 0u)
			{
				info.defaultDisplayMode = {
					dw,
					dh,
					desktopMode->refresh_rate > 0.0f ? static_cast<uint32_t>(desktopMode->refresh_rate + 0.5f) : 60u
				};
			}
		}

		int modeCount = 0;
		SDL_DisplayMode **modes = SDL_GetFullscreenDisplayModes(primaryDisplay, &modeCount);
		if (modes)
		{
			auto addMode = [&info](uint32_t w, uint32_t h, uint32_t hz) {
				if (w < 800u || h < 600u)
				{
					return;
				}
				const bool duplicate = std::any_of(
					info.displayModes.begin(),
					info.displayModes.end(),
					[w, h, hz](const RHI::GfxDisplayMode &existing) {
						return existing.width == w && existing.height == h && existing.refreshRate == hz;
					});
				if (!duplicate)
				{
					info.displayModes.push_back({ w, h, hz });
				}
			};
			for (int i = 0; i < modeCount; ++i)
			{
				const SDL_DisplayMode *mode = modes[i];
				if (!mode)
				{
					continue;
				}
				const float density = mode->pixel_density > 0.0f ? mode->pixel_density : 1.0f;
				const uint32_t physW = static_cast<uint32_t>(mode->w * density + 0.5f);
				const uint32_t physH = static_cast<uint32_t>(mode->h * density + 0.5f);
				const uint32_t hz = mode->refresh_rate > 0.0f ? static_cast<uint32_t>(mode->refresh_rate + 0.5f) : 60u;
				addMode(physW, physH, hz);
				if (mode->w > 0 && mode->h > 0)
				{
					const uint32_t logW = static_cast<uint32_t>(mode->w);
					const uint32_t logH = static_cast<uint32_t>(mode->h);
					if (logW != physW || logH != physH)
					{
						addMode(logW, logH, hz);
					}
				}
			}
			SDL_free(modes);
		}
	}

	if (info.displayModes.empty())
	{
		info.displayModes = {
			{ 800u, 600u, 60u },
			{ 1024u, 768u, 60u },
			{ 1280u, 720u, 60u },
			{ 1280u, 800u, 60u },
			{ 1600u, 900u, 60u },
			{ 1920u, 1080u, 60u },
		};
	}

	return true;
#else
	m_impl->setError("VulkanBackend requires SAGE_USE_SDL3=ON");
	return false;
#endif
}

RHI::GfxAdapterInfo VulkanBackend::queryAdapterInfo() const
{
	return m_impl->cachedAdapterInfo;
}

bool VulkanBackend::createDevice(const RHI::GfxSwapchainDesc &desc)
{
	m_impl->destroyLogicalDeviceOnly();
	m_impl->lastError.clear();
	m_impl->swapchainDesc = desc;
	if (!m_impl->swapchainDesc.width) m_impl->swapchainDesc.width = 1024u;
	if (!m_impl->swapchainDesc.height) m_impl->swapchainDesc.height = 768u;

	if (!m_impl->instance && !initializeAdapter())
	{
		return false;
	}

#ifdef SAGE_USE_SDL3
	m_impl->window = static_cast<SDL_Window *>(GeneralsX::Graphics::getSDLWindow());
	if (!m_impl->window && desc.nativeWindow)
	{
		m_impl->window = static_cast<SDL_Window *>(desc.nativeWindow);
	}
	if (!m_impl->window)
	{
		m_impl->setError("No active SDL_Window available for Vulkan surface creation");
		fprintf(stderr, "ERROR: VulkanBackend - %s\n", m_impl->lastError.c_str());
		return false;
	}

	if (!SDL_Vulkan_CreateSurface(m_impl->window, m_impl->instance, nullptr, &m_impl->surface))
	{
		m_impl->setError(std::string("SDL_Vulkan_CreateSurface failed: ") + SDL_GetError());
		fprintf(stderr, "ERROR: VulkanBackend - %s\n", m_impl->lastError.c_str());
		destroyDevice();
		return false;
	}

	uint32_t qCount = 0u;
	m_impl->vk.vkGetPhysicalDeviceQueueFamilyProperties(m_impl->physicalDevice, &qCount, nullptr);
	std::vector<VkQueueFamilyProperties> qProps(qCount);
	m_impl->vk.vkGetPhysicalDeviceQueueFamilyProperties(m_impl->physicalDevice, &qCount, qProps.data());

	m_impl->graphicsQueueFamily = UINT32_MAX;
	m_impl->presentQueueFamily = UINT32_MAX;
	m_impl->timestampValidBits = 0u;
	for (uint32_t i = 0u; i < qCount; ++i)
	{
		const bool hasGraphics = (qProps[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0;
		VkBool32 hasPresent = VK_FALSE;
		m_impl->vk.vkGetPhysicalDeviceSurfaceSupportKHR(m_impl->physicalDevice, i, m_impl->surface, &hasPresent);
		if (hasGraphics && hasPresent)
		{
			m_impl->graphicsQueueFamily = i;
			m_impl->presentQueueFamily = i;
			m_impl->timestampValidBits = qProps[i].timestampValidBits;
			break;
		}
		if (hasGraphics && m_impl->graphicsQueueFamily == UINT32_MAX)
		{
			m_impl->graphicsQueueFamily = i;
			m_impl->timestampValidBits = qProps[i].timestampValidBits;
		}
		if (hasPresent && m_impl->presentQueueFamily == UINT32_MAX)
		{
			m_impl->presentQueueFamily = i;
		}
	}
	if (m_impl->graphicsQueueFamily == UINT32_MAX || m_impl->presentQueueFamily == UINT32_MAX)
	{
		m_impl->setError("No suitable Vulkan graphics/present queue family found");
		fprintf(stderr, "ERROR: VulkanBackend - %s\n", m_impl->lastError.c_str());
		destroyDevice();
		return false;
	}

	uint32_t devExtCount = 0u;
	m_impl->vk.vkEnumerateDeviceExtensionProperties(m_impl->physicalDevice, nullptr, &devExtCount, nullptr);
	std::vector<VkExtensionProperties> devExts(devExtCount);
	if (devExtCount > 0u)
	{
		m_impl->vk.vkEnumerateDeviceExtensionProperties(m_impl->physicalDevice, nullptr, &devExtCount, devExts.data());
	}

	std::vector<const char *> enabledDevExts = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
	for (const VkExtensionProperties &ext : devExts)
	{
		if (std::strcmp(ext.extensionName, VK_KHR_PORTABILITY_SUBSET_EXTENSION_NAME) == 0)
		{
			enabledDevExts.push_back(VK_KHR_PORTABILITY_SUBSET_EXTENSION_NAME);
			break;
		}
	}

	float queuePriority = 1.0f;
	VkDeviceQueueCreateInfo queueInfos[2] = {};
	uint32_t uniqueQueues = 0u;
	queueInfos[uniqueQueues].sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
	queueInfos[uniqueQueues].queueFamilyIndex = m_impl->graphicsQueueFamily;
	queueInfos[uniqueQueues].queueCount = 1u;
	queueInfos[uniqueQueues].pQueuePriorities = &queuePriority;
	++uniqueQueues;
	if (m_impl->presentQueueFamily != m_impl->graphicsQueueFamily)
	{
		queueInfos[uniqueQueues].sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
		queueInfos[uniqueQueues].queueFamilyIndex = m_impl->presentQueueFamily;
		queueInfos[uniqueQueues].queueCount = 1u;
		queueInfos[uniqueQueues].pQueuePriorities = &queuePriority;
		++uniqueQueues;
	}

	VkPhysicalDeviceFeatures enabledFeatures = {};
	enabledFeatures.textureCompressionBC = m_impl->physFeatures.textureCompressionBC;
	enabledFeatures.samplerAnisotropy = m_impl->physFeatures.samplerAnisotropy;
	enabledFeatures.fillModeNonSolid = m_impl->physFeatures.fillModeNonSolid;
	enabledFeatures.depthBiasClamp = m_impl->physFeatures.depthBiasClamp;

	VkDeviceCreateInfo dci = {};
	dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
	dci.queueCreateInfoCount = uniqueQueues;
	dci.pQueueCreateInfos = queueInfos;
	dci.enabledExtensionCount = static_cast<uint32_t>(enabledDevExts.size());
	dci.ppEnabledExtensionNames = enabledDevExts.data();
	dci.pEnabledFeatures = &enabledFeatures;

	if (m_impl->vk.vkCreateDevice(m_impl->physicalDevice, &dci, nullptr, &m_impl->device) != VK_SUCCESS)
	{
		m_impl->setError("vkCreateDevice failed");
		fprintf(stderr, "ERROR: VulkanBackend - %s\n", m_impl->lastError.c_str());
		destroyDevice();
		return false;
	}
	if (!loadVulkanDevice(m_impl->vk, m_impl->device, m_impl->lastError))
	{
		m_impl->setError(m_impl->lastError);
		fprintf(stderr, "ERROR: VulkanBackend - %s\n", m_impl->lastError.c_str());
		destroyDevice();
		return false;
	}

	m_impl->vk.vkGetDeviceQueue(m_impl->device, m_impl->graphicsQueueFamily, 0u, &m_impl->graphicsQueue);
	m_impl->vk.vkGetDeviceQueue(m_impl->device, m_impl->presentQueueFamily, 0u, &m_impl->presentQueue);
	m_impl->uniformAlignment = (std::max)(size_t{ 256u }, static_cast<size_t>(m_impl->physProps.limits.minUniformBufferOffsetAlignment));
	m_impl->stagingAlignment = (std::max)(size_t{ 256u }, static_cast<size_t>(m_impl->physProps.limits.optimalBufferCopyOffsetAlignment));
	m_impl->memAllocator.init(&m_impl->vk, m_impl->device);

	m_impl->pipelineCachePath = resolvePipelineCachePath(m_impl->physProps);
	const std::vector<uint8_t> initialCacheData = loadPipelineCacheFile(m_impl->pipelineCachePath);
	VkPipelineCacheCreateInfo pcci = {
		VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO,
		nullptr,
		0u,
		initialCacheData.size(),
		initialCacheData.empty() ? nullptr : initialCacheData.data()
	};
	m_impl->vk.vkCreatePipelineCache(m_impl->device, &pcci, nullptr, &m_impl->pipelineCacheObj);

	if (!m_impl->createSwapchainObjects())
	{
		fprintf(stderr, "ERROR: VulkanBackend - %s\n", m_impl->lastError.c_str());
		destroyDevice();
		return false;
	}

	VkCommandPoolCreateInfo uploadPoolInfo = {};
	uploadPoolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
	uploadPoolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT | VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
	uploadPoolInfo.queueFamilyIndex = m_impl->graphicsQueueFamily;
	if (m_impl->vk.vkCreateCommandPool(m_impl->device, &uploadPoolInfo, nullptr, &m_impl->uploadCmdPool) != VK_SUCCESS)
	{
		m_impl->setError("Failed to create Vulkan upload command pool");
		destroyDevice();
		return false;
	}
	VkCommandBufferAllocateInfo uploadAlloc = {};
	uploadAlloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
	uploadAlloc.commandPool = m_impl->uploadCmdPool;
	uploadAlloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	uploadAlloc.commandBufferCount = 1u;
	m_impl->vk.vkAllocateCommandBuffers(m_impl->device, &uploadAlloc, &m_impl->uploadCmdBuffer);
	VkFenceCreateInfo fenceInfo = {};
	fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
	m_impl->vk.vkCreateFence(m_impl->device, &fenceInfo, nullptr, &m_impl->uploadFence);

	auto makeShaderModule = [&](SpirvBytecodeView spv, VkShaderModule &outMod) -> bool {
		VkShaderModuleCreateInfo smci = {};
		smci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
		smci.codeSize = spv.wordCount * sizeof(uint32_t);
		smci.pCode = spv.words;
		return m_impl->vk.vkCreateShaderModule(m_impl->device, &smci, nullptr, &outMod) == VK_SUCCESS;
	};
	if (!makeShaderModule(getCanonicalVertSpirv(), m_impl->canonicalVertMod) ||
		!makeShaderModule(getFfpVertSpirv(), m_impl->ffpVertMod) ||
		!makeShaderModule(getFfpInstancedVertSpirv(), m_impl->ffpInstancedVertMod) ||
		!makeShaderModule(getFfpBillboardVertSpirv(), m_impl->ffpBillboardVertMod) ||
		!makeShaderModule(getCombinerFragSpirv(), m_impl->combinerFragMod))
	{
		m_impl->setError("Failed to create Vulkan SPIR-V shader modules");
		destroyDevice();
		return false;
	}
	// GeneralsX @performance Mr. Meeseeks 27/12/2026 Optional specialized fragment modules; fall back to combinerFragMod if unavailable.
	if (!makeShaderModule(getCombinerNoDiscardFragSpirv(), m_impl->combinerNoDiscardFragMod))
	{
		fprintf(stderr, "[GeneralsX/Vulkan] Optional combiner_no_discard SPIR-V unavailable, using fallback\n");
		fflush(stderr);
		m_impl->combinerNoDiscardFragMod = VK_NULL_HANDLE;
	}
	if (!makeShaderModule(getCombinerFastTex0ModFragSpirv(), m_impl->combinerFastTex0ModFragMod))
	{
		fprintf(stderr, "[GeneralsX/Vulkan] Optional combiner_fast_tex0_mod SPIR-V unavailable, using fallback\n");
		fflush(stderr);
		m_impl->combinerFastTex0ModFragMod = VK_NULL_HANDLE;
	}
	if (!makeShaderModule(getCombinerFastDiffuseFragSpirv(), m_impl->combinerFastDiffuseFragMod))
	{
		fprintf(stderr, "[GeneralsX/Vulkan] Optional combiner_fast_diffuse SPIR-V unavailable, using fallback\n");
		fflush(stderr);
		m_impl->combinerFastDiffuseFragMod = VK_NULL_HANDLE;
	}

	VkDescriptorSetLayoutBinding uboBindings[2] = {};
	uboBindings[0] = { 0u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1u, VK_SHADER_STAGE_VERTEX_BIT, nullptr };
	uboBindings[1] = { 1u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1u, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr };
	VkDescriptorSetLayoutCreateInfo uboDslci = {};
	uboDslci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
	uboDslci.bindingCount = 2u;
	uboDslci.pBindings = uboBindings;
	if (m_impl->vk.vkCreateDescriptorSetLayout(m_impl->device, &uboDslci, nullptr, &m_impl->uboSetLayout) != VK_SUCCESS)
	{
		m_impl->setError("Failed to create UBO VkDescriptorSetLayout");
		destroyDevice();
		return false;
	}

	VkDescriptorSetLayoutBinding samplerBindings[4] = {};
	samplerBindings[0] = { 0u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1u, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr };
	samplerBindings[1] = { 1u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1u, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr };
	samplerBindings[2] = { 2u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1u, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr };
	samplerBindings[3] = { 3u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1u, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr };
	VkDescriptorSetLayoutCreateInfo sampDslci = {};
	sampDslci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
	sampDslci.bindingCount = 4u;
	sampDslci.pBindings = samplerBindings;
	if (m_impl->vk.vkCreateDescriptorSetLayout(m_impl->device, &sampDslci, nullptr, &m_impl->samplerSetLayout) != VK_SUCCESS)
	{
		m_impl->setError("Failed to create sampler VkDescriptorSetLayout");
		destroyDevice();
		return false;
	}

	VkDescriptorSetLayout setLayouts[2] = { m_impl->uboSetLayout, m_impl->samplerSetLayout };
	VkPipelineLayoutCreateInfo plci = {};
	plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
	plci.setLayoutCount = 2u;
	plci.pSetLayouts = setLayouts;
	if (m_impl->vk.vkCreatePipelineLayout(m_impl->device, &plci, nullptr, &m_impl->pipelineLayout) != VK_SUCCESS)
	{
		m_impl->setError("Failed to create VkPipelineLayout");
		destroyDevice();
		return false;
	}

	const float defaultAttrs[16] = {
		0.0f, 0.0f, 1.0f, 0.0f,
		1.0f, 1.0f, 1.0f, 1.0f,
		0.0f, 0.0f, 0.0f, 1.0f,
		0.0f, 0.0f, 0.0f, 0.0f
	};
	if (!m_impl->createBufferAlloc(
			kDefaultAttrBufferSize,
			VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
			true,
			m_impl->defaultAttrBuffer))
	{
		m_impl->setError("Failed to allocate Vulkan default vertex attribute buffer");
		destroyDevice();
		return false;
	}
	std::memcpy(m_impl->defaultAttrBuffer.mapped, defaultAttrs, sizeof(defaultAttrs));

	// 1x1 white fallback texture
	VkImageCreateInfo whiteImgInfo = {};
	whiteImgInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	whiteImgInfo.imageType = VK_IMAGE_TYPE_2D;
	whiteImgInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
	whiteImgInfo.extent = { 1u, 1u, 1u };
	whiteImgInfo.mipLevels = 1u;
	whiteImgInfo.arrayLayers = 1u;
	whiteImgInfo.samples = VK_SAMPLE_COUNT_1_BIT;
	whiteImgInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
	whiteImgInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
	whiteImgInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	if (m_impl->vk.vkCreateImage(m_impl->device, &whiteImgInfo, nullptr, &m_impl->whiteTexture.image) != VK_SUCCESS)
	{
		m_impl->setError("Failed to create Vulkan 1x1 white image");
		destroyDevice();
		return false;
	}
	VkMemoryRequirements whiteReq = {};
	m_impl->vk.vkGetImageMemoryRequirements(m_impl->device, m_impl->whiteTexture.image, &whiteReq);
	const uint32_t whiteMemType = m_impl->findMemoryType(whiteReq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
	if (!m_impl->memAllocator.allocate(whiteReq, whiteMemType, false, false, false, m_impl->whiteTexture.memAlloc))
	{
		m_impl->setError("Failed to allocate Vulkan 1x1 white image memory");
		destroyDevice();
		return false;
	}
	m_impl->vk.vkBindImageMemory(m_impl->device, m_impl->whiteTexture.image, m_impl->whiteTexture.memAlloc.memory, m_impl->whiteTexture.memAlloc.offset);
	VkImageViewCreateInfo whiteVci = {};
	whiteVci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	whiteVci.image = m_impl->whiteTexture.image;
	whiteVci.viewType = VK_IMAGE_VIEW_TYPE_2D;
	whiteVci.format = VK_FORMAT_R8G8B8A8_UNORM;
	whiteVci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u };
	m_impl->vk.vkCreateImageView(m_impl->device, &whiteVci, nullptr, &m_impl->whiteTexture.view);
	m_impl->whiteTexture.vkFormat = VK_FORMAT_R8G8B8A8_UNORM;

	m_impl->defaultSampler = m_impl->getOrCreateSampler(RHI::GfxSamplerState{});

	if (!m_impl->createBufferAlloc(
			kStagingRingBytes,
			VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
			true,
			m_impl->uploadStagingRing))
	{
		m_impl->setError("Failed to allocate Vulkan upload staging ring buffer");
		destroyDevice();
		return false;
	}
	m_impl->uploadStagingOffset = 0u;
	m_impl->uploadCmdOpen = false;

	VkBuffer stagingBuf = VK_NULL_HANDLE;
	VkDeviceSize stagingOffset = 0u;
	void *stagingMapped = nullptr;
	if (!m_impl->allocateStagingSlice(false, 4u, stagingBuf, stagingOffset, stagingMapped))
	{
		m_impl->setError("Failed to allocate Vulkan staging slice for white texture");
		destroyDevice();
		return false;
	}
	const uint8_t whiteBytes[4] = { 255, 255, 255, 255 };
	std::memcpy(stagingMapped, whiteBytes, 4u);

	m_impl->ensureUploadCmdOpen();
	m_impl->cmdTransitionImage(m_impl->uploadCmdBuffer, m_impl->whiteTexture.image, VK_IMAGE_ASPECT_COLOR_BIT,
		0u, 1u, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
	VkBufferImageCopy region = {};
	region.bufferOffset = stagingOffset;
	region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u };
	region.imageExtent = { 1u, 1u, 1u };
	m_impl->vk.vkCmdCopyBufferToImage(m_impl->uploadCmdBuffer, stagingBuf, m_impl->whiteTexture.image,
		VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &region);
	m_impl->cmdTransitionImage(m_impl->uploadCmdBuffer, m_impl->whiteTexture.image, VK_IMAGE_ASPECT_COLOR_BIT,
		0u, 1u, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	m_impl->flushPendingUploadsIfNeeded();
	m_impl->whiteTexture.mipLayouts = { VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };

	{
		const VkDescriptorPoolSize uboPoolSize = { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, kFramesInFlight * 4u };
		VkDescriptorPoolCreateInfo uboDpci = {};
		uboDpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
		uboDpci.maxSets = kFramesInFlight * 2u;
		uboDpci.poolSizeCount = 1u;
		uboDpci.pPoolSizes = &uboPoolSize;
		if (m_impl->vk.vkCreateDescriptorPool(m_impl->device, &uboDpci, nullptr, &m_impl->uboDescPool) != VK_SUCCESS)
		{
			m_impl->setError("Failed to create Vulkan UBO descriptor pool");
			destroyDevice();
			return false;
		}
	}

	for (uint32_t i = 0u; i < kFramesInFlight; ++i)
	{
		FrameSlot &slot = m_impl->frames[i];
		VkCommandPoolCreateInfo cpci = {};
		cpci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
		cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
		cpci.queueFamilyIndex = m_impl->graphicsQueueFamily;
		m_impl->vk.vkCreateCommandPool(m_impl->device, &cpci, nullptr, &slot.cmdPool);
		VkCommandBuffer cmds[2] = {};
		VkCommandBufferAllocateInfo cbai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, slot.cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 2u };
		m_impl->vk.vkAllocateCommandBuffers(m_impl->device, &cbai, cmds);
		slot.cmdBuffer = cmds[0];
		slot.prePassCmdBuffer = cmds[1];
		slot.prePassCmdOpen = false;
		slot.prePassCmdHasWork = false;

		VkFenceCreateInfo fci = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, VK_FENCE_CREATE_SIGNALED_BIT };
		m_impl->vk.vkCreateFence(m_impl->device, &fci, nullptr, &slot.inFlightFence);
		slot.fenceSignaled = true;
		VkSemaphoreCreateInfo sci = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, nullptr, 0u };
		m_impl->vk.vkCreateSemaphore(m_impl->device, &sci, nullptr, &slot.imageAvailableSem);
		// GeneralsX @feature Mr. Meeseeks 29/12/2026 Optional GPU timestamp pool per frame slot for DRS
		slot.timestampPool = VK_NULL_HANDLE;
		slot.timestampWritten = false;
		if (m_impl->timestampValidBits > 0u &&
			m_impl->physProps.limits.timestampComputeAndGraphics != VK_FALSE &&
			m_impl->physProps.limits.timestampPeriod > 0.0f &&
			m_impl->vk.vkCreateQueryPool &&
			m_impl->vk.vkDestroyQueryPool &&
			m_impl->vk.vkCmdResetQueryPool &&
			m_impl->vk.vkCmdWriteTimestamp &&
			m_impl->vk.vkGetQueryPoolResults)
		{
			VkQueryPoolCreateInfo qpci = {};
			qpci.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
			qpci.queryType = VK_QUERY_TYPE_TIMESTAMP;
			qpci.queryCount = 2u;
			if (m_impl->vk.vkCreateQueryPool(m_impl->device, &qpci, nullptr, &slot.timestampPool) != VK_SUCCESS)
			{
				slot.timestampPool = VK_NULL_HANDLE;
			}
		}

		if (!m_impl->createBufferAlloc(
				kUniformRingBytes,
				VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
				VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
				true,
				slot.uniformRing) ||
			!m_impl->createBufferAlloc(
				kCanonicalRingBytes,
				VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
				VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
				true,
				slot.canonicalRing) ||
			!m_impl->createBufferAlloc(
				kStagingRingBytes,
				VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
				VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
				true,
				slot.stagingRing))
		{
			m_impl->setError("Failed to allocate Vulkan per-frame ring buffers");
			destroyDevice();
			return false;
		}
		slot.uboSetCombiner = m_impl->allocateAndWriteUboSet(m_impl->uboDescPool, slot.uniformRing.buffer, slot.uniformRing.buffer, false);
		slot.uboSetCustomPs = m_impl->allocateAndWriteUboSet(m_impl->uboDescPool, slot.uniformRing.buffer, slot.uniformRing.buffer, true);
		if (!slot.uboSetCombiner || !slot.uboSetCustomPs)
		{
			m_impl->setError("Failed to allocate persistent Set 0 UBO descriptor sets");
			destroyDevice();
			return false;
		}
	}

	m_impl->frameIndex = 0u;
	m_impl->currentFrameId = 1u;
	m_impl->lastSubmittedFrameId = 0u;
	m_impl->completedFrameId = 0u;
	m_impl->frameStarted = false;
	m_impl->hasAcquiredImage = false;
	m_impl->hasLastPresentedSnapshot = false;
	m_impl->lastPresentedAllocFailed = false;
	m_impl->pendingReopenTarget = false;
	m_impl->renderPassActive = false;
	m_impl->targetWidth = m_impl->swapchainDesc.width;
	m_impl->targetHeight = m_impl->swapchainDesc.height;
	m_impl->currentViewport = { 0u, 0u, m_impl->targetWidth, m_impl->targetHeight, 0.0f, 1.0f };
	m_impl->deviceReady = true;

	fprintf(stderr, "INFO: Native Vulkan 1.1 backend initialized (Device: %s, Swapchain: %ux%u, MSAA4x: %s, BC: %s)\n",
		m_impl->physProps.deviceName,
		m_impl->swapchainExtent.width,
		m_impl->swapchainExtent.height,
		m_impl->cachedAdapterInfo.supportsMSAA4x ? "yes" : "no",
		m_impl->cachedAdapterInfo.supportsBCCompression ? "yes" : "no");
	return true;
#else
	m_impl->setError("VulkanBackend requires SAGE_USE_SDL3=ON");
	return false;
#endif
}

void VulkanBackend::destroyDevice()
{
	m_impl->destroyLogicalDeviceOnly();

	if (m_impl->instance && m_impl->instanceOwned)
	{
		m_impl->vk.vkDestroyInstance(m_impl->instance, nullptr);
		m_impl->instance = VK_NULL_HANDLE;
		m_impl->instanceOwned = false;
	}

	m_impl->window = nullptr;
	m_impl->physicalDevice = VK_NULL_HANDLE;
}

bool VulkanBackend::resetDevice(const RHI::GfxSwapchainDesc &desc)
{
	if (!m_impl->deviceReady)
	{
		return false;
	}
	m_impl->flushPendingUploadsIfNeeded();
	m_impl->vk.vkDeviceWaitIdle(m_impl->device);
	m_impl->drainRetiredResources(UINT64_MAX, true);
	for (FrameSlot &slot : m_impl->frames)
	{
		if (!slot.fenceSignaled && slot.inFlightFence)
		{
			m_impl->vk.vkDestroyFence(m_impl->device, slot.inFlightFence, nullptr);
			VkFenceCreateInfo fci = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, VK_FENCE_CREATE_SIGNALED_BIT };
			m_impl->vk.vkCreateFence(m_impl->device, &fci, nullptr, &slot.inFlightFence);
			slot.fenceSignaled = true;
		}
		slot.prePassCmdOpen = false;
		slot.prePassCmdHasWork = false;
	}

	m_impl->swapchainDesc = desc;
	if (!m_impl->swapchainDesc.width) m_impl->swapchainDesc.width = 1024u;
	if (!m_impl->swapchainDesc.height) m_impl->swapchainDesc.height = 768u;
	m_impl->frameStarted = false;
	m_impl->hasAcquiredImage = false;
	m_impl->hasLastPresentedSnapshot = false;
	m_impl->lastPresentedAllocFailed = false;
	m_impl->pendingReopenTarget = false;
	m_impl->renderPassActive = false;
	m_impl->activeRenderPass = VK_NULL_HANDLE;
	m_impl->resetRenderPassCaches();
	if (!m_impl->recreateSwapchain())
	{
		m_impl->swapchainOutOfDate = true;
		return true;
	}
	m_impl->targetWidth = m_impl->swapchainDesc.width;
	m_impl->targetHeight = m_impl->swapchainDesc.height;
	m_impl->currentViewport = { 0u, 0u, m_impl->targetWidth, m_impl->targetHeight, 0.0f, 1.0f };
	return true;
}

bool VulkanBackend::supportsCustomPixelShaders() const
{
#if defined(SAGE_VULKAN_HAS_SHADERC)
	return true;
#else
	return false;
#endif
}

RHI::PixelShaderHandle VulkanBackend::createPixelShader(const uint32_t *bytecode, uint32_t dwordCount)
{
#if defined(SAGE_VULKAN_HAS_SHADERC)
	if (!m_impl->deviceReady)
	{
		return RHI::kInvalidPixelShader;
	}
	std::string glsl;
	std::string err;
	if (!translateD3D8PixelShaderToGLSL450(bytecode, dwordCount, glsl, err))
	{
		fprintf(stderr, "WARNING: VulkanBackend::createPixelShader translation failed: %s\n", err.c_str());
		fflush(stderr);
		return RHI::kInvalidPixelShader;
	}
	shaderc::CompileOptions options;
	options.SetOptimizationLevel(shaderc_optimization_level_performance);
	options.SetTargetEnvironment(shaderc_target_env_vulkan, shaderc_env_version_vulkan_1_1);
	const shaderc::SpvCompilationResult result = m_impl->shaderCompiler.CompileGlslToSpv(
		glsl, shaderc_fragment_shader, "d3d8_ps.frag", options);
	if (result.GetCompilationStatus() != shaderc_compilation_status_success)
	{
		fprintf(stderr, "WARNING: VulkanBackend::createPixelShader shaderc failed: %s\n", result.GetErrorMessage().c_str());
		fflush(stderr);
		return RHI::kInvalidPixelShader;
	}
	const std::vector<uint32_t> spirv(result.cbegin(), result.cend());
	VkShaderModuleCreateInfo smci = {};
	smci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
	smci.codeSize = spirv.size() * sizeof(uint32_t);
	smci.pCode = spirv.data();
	VkShaderModule mod = VK_NULL_HANDLE;
	if (m_impl->vk.vkCreateShaderModule(m_impl->device, &smci, nullptr, &mod) != VK_SUCCESS || !mod)
	{
		return RHI::kInvalidPixelShader;
	}
	const RHI::PixelShaderHandle handle = m_impl->nextPixelShaderHandle++;
	m_impl->customPixelShaders.emplace(handle, mod);
	return handle;
#else
	(void)bytecode;
	(void)dwordCount;
	return RHI::kInvalidPixelShader;
#endif
}

void VulkanBackend::destroyPixelShader(RHI::PixelShaderHandle handle)
{
	const auto it = m_impl->customPixelShaders.find(handle);
	if (it == m_impl->customPixelShaders.end())
	{
		return;
	}
	if (m_impl->device)
	{
		m_impl->vk.vkDeviceWaitIdle(m_impl->device);
		if (it->second)
		{
			m_impl->vk.vkDestroyShaderModule(m_impl->device, it->second, nullptr);
		}
	}
	m_impl->customPixelShaders.erase(it);
}

bool VulkanBackend::supportsCustomVertexShaders() const
{
#if defined(SAGE_VULKAN_HAS_SHADERC)
	return true;
#else
	return false;
#endif
}

RHI::VertexShaderHandle VulkanBackend::createVertexShader(
	const uint32_t *declaration,
	uint32_t declDwords,
	const uint32_t *function,
	uint32_t funcDwords)
{
#if defined(SAGE_VULKAN_HAS_SHADERC)
	if (!m_impl->deviceReady)
	{
		return RHI::kInvalidVertexShader;
	}
	VulkanTranslatedVertexShader translated;
	std::string err;
	if (!translateD3D8VertexShaderToGLSL450(declaration, declDwords, function, funcDwords, translated, err))
	{
		fprintf(stderr, "WARNING: VulkanBackend::createVertexShader translation failed: %s\n", err.c_str());
		fflush(stderr);
		return RHI::kInvalidVertexShader;
	}
	shaderc::CompileOptions options;
	options.SetOptimizationLevel(shaderc_optimization_level_performance);
	options.SetTargetEnvironment(shaderc_target_env_vulkan, shaderc_env_version_vulkan_1_1);
	const shaderc::SpvCompilationResult result = m_impl->shaderCompiler.CompileGlslToSpv(
		translated.glsl450, shaderc_vertex_shader, "d3d8_vs.vert", options);
	if (result.GetCompilationStatus() != shaderc_compilation_status_success)
	{
		fprintf(stderr, "WARNING: VulkanBackend::createVertexShader shaderc failed: %s\n", result.GetErrorMessage().c_str());
		fflush(stderr);
		return RHI::kInvalidVertexShader;
	}
	const std::vector<uint32_t> spirv(result.cbegin(), result.cend());
	VkShaderModuleCreateInfo smci = {};
	smci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
	smci.codeSize = spirv.size() * sizeof(uint32_t);
	smci.pCode = spirv.data();
	VkShaderModule mod = VK_NULL_HANDLE;
	if (m_impl->vk.vkCreateShaderModule(m_impl->device, &smci, nullptr, &mod) != VK_SUCCESS || !mod)
	{
		return RHI::kInvalidVertexShader;
	}
	const RHI::VertexShaderHandle handle = m_impl->nextVertexShaderHandle++;
	m_impl->customVertexShaders.emplace(handle, Impl::VkCustomVertexShader{ mod, std::move(translated.inputs) });
	return handle;
#else
	(void)declaration;
	(void)declDwords;
	(void)function;
	(void)funcDwords;
	return RHI::kInvalidVertexShader;
#endif
}

void VulkanBackend::destroyVertexShader(RHI::VertexShaderHandle handle)
{
	const auto it = m_impl->customVertexShaders.find(handle);
	if (it == m_impl->customVertexShaders.end())
	{
		return;
	}
	if (m_impl->device)
	{
		m_impl->vk.vkDeviceWaitIdle(m_impl->device);
		if (it->second.module)
		{
			m_impl->vk.vkDestroyShaderModule(m_impl->device, it->second.module, nullptr);
		}
	}
	m_impl->customVertexShaders.erase(it);
}

RHI::TextureHandle VulkanBackend::createTexture(const RHI::GfxTextureDesc &desc)
{
	if (!m_impl->deviceReady || !desc.width || !desc.height)
	{
		return RHI::kInvalidTexture;
	}
	const bool isDepth = (desc.usage & RHI::GfxTextureUsage_DepthStencil) != 0 ||
		desc.format == RHI::GfxPixelFormat::Depth24Stencil8;
	const VkFormat vkFmt = toVkFormat(desc.format, m_impl->depthFormat);
	if (vkFmt == VK_FORMAT_UNDEFINED)
	{
		return RHI::kInvalidTexture;
	}
	if (isCompressedFormat(desc.format) && !m_impl->cachedAdapterInfo.supportsBCCompression)
	{
		return RHI::kInvalidTexture;
	}

	const uint32_t mipLevels = (std::max)(1u, desc.mipLevels);
	VkImageCreateInfo ici = {};
	ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	ici.imageType = VK_IMAGE_TYPE_2D;
	ici.format = vkFmt;
	ici.extent = { desc.width, desc.height, 1u };
	ici.mipLevels = mipLevels;
	ici.arrayLayers = 1u;
	ici.samples = VK_SAMPLE_COUNT_1_BIT;
	ici.tiling = VK_IMAGE_TILING_OPTIMAL;
	ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	if (isDepth)
	{
		ici.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
	}
	else
	{
		ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
		if ((desc.usage & RHI::GfxTextureUsage_RenderTarget) && !isCompressedFormat(desc.format))
		{
			ici.usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
		}
	}

	VkImage img = VK_NULL_HANDLE;
	if (m_impl->vk.vkCreateImage(m_impl->device, &ici, nullptr, &img) != VK_SUCCESS)
	{
		return RHI::kInvalidTexture;
	}

	VkMemoryRequirements req = {};
	m_impl->vk.vkGetImageMemoryRequirements(m_impl->device, img, &req);
	const uint32_t memType = m_impl->findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
	if (memType == UINT32_MAX)
	{
		m_impl->vk.vkDestroyImage(m_impl->device, img, nullptr);
		return RHI::kInvalidTexture;
	}

	GpuMemorySubAlloc imgMem;
	if (!m_impl->memAllocator.allocate(req, memType, false, false, false, imgMem))
	{
		m_impl->vk.vkDestroyImage(m_impl->device, img, nullptr);
		return RHI::kInvalidTexture;
	}
	m_impl->vk.vkBindImageMemory(m_impl->device, img, imgMem.memory, imgMem.offset);

	const VkImageAspectFlags aspect = isDepth ? (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT) : VK_IMAGE_ASPECT_COLOR_BIT;
	VkImageViewCreateInfo vci = {};
	vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	vci.image = img;
	vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
	vci.format = vkFmt;
	vci.subresourceRange = { aspect, 0u, mipLevels, 0u, 1u };

	VkImageView fullView = VK_NULL_HANDLE;
	if (m_impl->vk.vkCreateImageView(m_impl->device, &vci, nullptr, &fullView) != VK_SUCCESS)
	{
		m_impl->vk.vkDestroyImage(m_impl->device, img, nullptr);
		m_impl->memAllocator.free(imgMem);
		return RHI::kInvalidTexture;
	}

	VkTextureResource res;
	res.image = img;
	res.memAlloc = imgMem;
	res.view = fullView;
	res.vkFormat = vkFmt;
	res.isDepth = isDepth;
	res.desc = desc;
	res.desc.mipLevels = mipLevels;
	res.mipLayouts.assign(mipLevels, VK_IMAGE_LAYOUT_UNDEFINED);
	res.mipViews.resize(mipLevels, VK_NULL_HANDLE);
	if ((desc.usage & RHI::GfxTextureUsage_RenderTarget) || isDepth)
	{
		for (uint32_t m = 0u; m < mipLevels; ++m)
		{
			vci.subresourceRange = { aspect, m, 1u, 0u, 1u };
			m_impl->vk.vkCreateImageView(m_impl->device, &vci, nullptr, &res.mipViews[m]);
		}
	}

	if (!isDepth && (desc.usage & RHI::GfxTextureUsage_RenderTarget))
	{
		if (m_impl->frameStarted)
		{
			FrameSlot &slot = m_impl->frames[m_impl->frameIndex];
			m_impl->ensurePrePassCmdOpen(slot);
			m_impl->cmdTransitionImage(slot.prePassCmdBuffer, img, aspect, 0u, mipLevels,
				VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		}
		else
		{
			m_impl->ensureUploadCmdOpen();
			m_impl->cmdTransitionImage(m_impl->uploadCmdBuffer, img, aspect, 0u, mipLevels,
				VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		}
		std::fill(res.mipLayouts.begin(), res.mipLayouts.end(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	}

	return m_impl->allocTextureSlot(std::move(res));
}

void VulkanBackend::destroyTexture(RHI::TextureHandle handle)
{
	VkTextureResource *resPtr = m_impl->findTexture(handle);
	if (!resPtr)
	{
		return;
	}
	if (!m_impl->frameStarted && m_impl->uploadCmdOpen)
	{
		m_impl->flushPendingUploadsIfNeeded();
	}
	if (m_impl->renderPassActive &&
		(m_impl->activeTarget.colorTexture == handle || m_impl->activeTarget.depthTexture == handle))
	{
		m_impl->endActiveRenderPass();
	}
	if (m_impl->pendingReopenTarget &&
		(m_impl->savedTarget.colorTexture == handle || m_impl->savedTarget.depthTexture == handle))
	{
		m_impl->pendingReopenTarget = false;
	}

	VkTextureResource &res = *resPtr;
	const uint64_t retireSerial = m_impl->nextRetireSerial();

	std::vector<VkImageView> allViews;
	allViews.reserve(1u + res.mipViews.size());
	if (res.view)
	{
		allViews.push_back(res.view);
		m_impl->retireFramebuffersMatchingView(res.view, retireSerial);
	}
	for (VkImageView mv : res.mipViews)
	{
		if (mv)
		{
			allViews.push_back(mv);
			m_impl->retireFramebuffersMatchingView(mv, retireSerial);
		}
	}
	m_impl->invalidateDescriptorCacheForViews(allViews, retireSerial);

	RetiredImageEntry retired;
	retired.image = res.image;
	retired.memAlloc = res.memAlloc;
	retired.views = std::move(allViews);
	retired.retireAfterFrame = retireSerial;
	m_impl->retiredImages.push_back(std::move(retired));

	m_impl->textureSlots[handle].res = {};
	m_impl->textureSlots[handle].alive = false;
	m_impl->freeTextureHandles.push_back(handle);
}

bool VulkanBackend::uploadTextureMip(
	RHI::TextureHandle handle,
	uint32_t mipLevel,
	uint32_t width,
	uint32_t height,
	const uint8_t *data,
	uint32_t rowPitch,
	uint32_t rowCount)
{
	VkTextureResource *resPtr = m_impl->findTexture(handle);
	if (!resPtr || !resPtr->image || !data || !width || !height || !rowCount)
	{
		return false;
	}
	VkTextureResource &res = *resPtr;
	if (mipLevel >= res.desc.mipLevels || res.isDepth)
	{
		return false;
	}

	const bool compressed = isCompressedFormat(res.desc.format);
	const uint32_t tightRowBytes = compressed
		? ((std::max)(1u, (width + 3u) / 4u) * (res.desc.format == RHI::GfxPixelFormat::BC1RGBAUnorm ? 8u : 16u))
		: (width * 4u);
	const size_t tightBytes = static_cast<size_t>(tightRowBytes) * rowCount;

	VkBuffer stagingBuf = VK_NULL_HANDLE;
	VkDeviceSize stagingOffset = 0u;
	void *stagingMapped = nullptr;
	if (!m_impl->allocateStagingSlice(m_impl->frameStarted, tightBytes, stagingBuf, stagingOffset, stagingMapped))
	{
		return false;
	}

	if (rowPitch == tightRowBytes)
	{
		std::memcpy(stagingMapped, data, tightBytes);
	}
	else
	{
		uint8_t *dst = static_cast<uint8_t *>(stagingMapped);
		for (uint32_t y = 0u; y < rowCount; ++y)
		{
			std::memcpy(dst + static_cast<size_t>(y) * tightRowBytes,
				data + static_cast<size_t>(y) * rowPitch, tightRowBytes);
		}
	}

	VkBufferImageCopy region = {};
	region.bufferOffset = stagingOffset;
	region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, mipLevel, 0u, 1u };
	region.imageExtent = { width, height, 1u };

	if (m_impl->frameStarted)
	{
		FrameSlot &slot = m_impl->frames[m_impl->frameIndex];
		VkCommandBuffer targetCmd = VK_NULL_HANDLE;
		// GeneralsX @performance Mr. Meeseeks 25/12/2026 Record uploads for textures not yet used this frame into prePassCmdBuffer to avoid mid-pass breaks
		if (m_impl->renderPassActive && res.lastUsedInFrame != m_impl->currentFrameId)
		{
			m_impl->ensurePrePassCmdOpen(slot);
			targetCmd = slot.prePassCmdBuffer;
		}
		else
		{
			m_impl->pauseRenderPassForCommandIfNeeded();
			targetCmd = slot.cmdBuffer;
		}
		const VkImageLayout oldLayout = res.mipLayouts[mipLevel];
		m_impl->cmdTransitionImage(targetCmd, res.image, VK_IMAGE_ASPECT_COLOR_BIT,
			mipLevel, 1u, oldLayout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
		m_impl->vk.vkCmdCopyBufferToImage(targetCmd, stagingBuf, res.image,
			VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &region);
		m_impl->cmdTransitionImage(targetCmd, res.image, VK_IMAGE_ASPECT_COLOR_BIT,
			mipLevel, 1u, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		res.mipLayouts[mipLevel] = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	}
	else
	{
		m_impl->ensureUploadCmdOpen();
		const VkImageLayout oldLayout = res.mipLayouts[mipLevel];
		m_impl->cmdTransitionImage(m_impl->uploadCmdBuffer, res.image, VK_IMAGE_ASPECT_COLOR_BIT,
			mipLevel, 1u, oldLayout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
		m_impl->vk.vkCmdCopyBufferToImage(m_impl->uploadCmdBuffer, stagingBuf, res.image,
			VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &region);
		m_impl->cmdTransitionImage(m_impl->uploadCmdBuffer, res.image, VK_IMAGE_ASPECT_COLOR_BIT,
			mipLevel, 1u, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		res.mipLayouts[mipLevel] = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	}
	return true;
}

bool VulkanBackend::copyTexture(
	RHI::TextureHandle src,
	uint32_t srcMip,
	const RHI::GfxRect *srcRect,
	RHI::TextureHandle dst,
	uint32_t dstMip,
	uint32_t dstX,
	uint32_t dstY)
{
	if (!m_impl->deviceReady || dst == RHI::kInvalidTexture)
	{
		return false;
	}
	m_impl->flushPendingUploadsIfNeeded();
	VkTextureResource *dstPtr = m_impl->findTexture(dst);
	if (!dstPtr || !dstPtr->image || dstMip >= dstPtr->desc.mipLevels)
	{
		return false;
	}
	dstPtr->lastUsedInFrame = m_impl->currentFrameId;

	VkImage srcImage = VK_NULL_HANDLE;
	VkFormat srcFmt = VK_FORMAT_UNDEFINED;
	VkImageLayout *srcLayoutPtr = nullptr;
	uint32_t srcW = 0u;
	uint32_t srcH = 0u;
	uint32_t srcLogW = 0u;
	uint32_t srcLogH = 0u;
	bool srcIsSwapchain = (src == RHI::kInvalidTexture);

	if (srcIsSwapchain)
	{
		if (!m_impl->hasAcquiredImage || !m_impl->swapchainSupportsTransferSrc ||
			m_impl->acquiredImageIndex >= m_impl->swapchainImages.size())
		{
			return false;
		}
		m_impl->pauseRenderPassForCommandIfNeeded();
		const uint32_t imgIdx = m_impl->acquiredImageIndex;
		srcImage = m_impl->swapchainImages[imgIdx];
		srcFmt = m_impl->swapchainFormat;
		srcLayoutPtr = &m_impl->swapchainLayouts[imgIdx];
		srcMip = 0u;
		srcW = m_impl->swapchainExtent.width;
		srcH = m_impl->swapchainExtent.height;
		srcLogW = m_impl->swapchainDesc.width ? m_impl->swapchainDesc.width : srcW;
		srcLogH = m_impl->swapchainDesc.height ? m_impl->swapchainDesc.height : srcH;
	}
	else
	{
		VkTextureResource *srcPtr = m_impl->findTexture(src);
		if (!srcPtr || !srcPtr->image || srcMip >= srcPtr->desc.mipLevels || srcPtr->isDepth)
		{
			return false;
		}
		srcPtr->lastUsedInFrame = m_impl->currentFrameId;
		m_impl->pauseRenderPassForCommandIfNeeded();
		srcImage = srcPtr->image;
		srcFmt = srcPtr->vkFormat;
		srcLayoutPtr = &srcPtr->mipLayouts[srcMip];
		srcW = (std::max)(1u, srcPtr->desc.width >> srcMip);
		srcH = (std::max)(1u, srcPtr->desc.height >> srcMip);
		srcLogW = srcW;
		srcLogH = srcH;
	}

	VkTextureResource &dstRes = *dstPtr;
	const uint32_t dstW = (std::max)(1u, dstRes.desc.width >> dstMip);
	const uint32_t dstH = (std::max)(1u, dstRes.desc.height >> dstMip);

	const uint32_t left = srcRect ? (std::min)(srcRect->left, srcLogW) : 0u;
	const uint32_t top = srcRect ? (std::min)(srcRect->top, srcLogH) : 0u;
	const uint32_t right = srcRect ? (std::min)(srcRect->right, srcLogW) : srcLogW;
	const uint32_t bottom = srcRect ? (std::min)(srcRect->bottom, srcLogH) : srcLogH;
	if (right <= left || bottom <= top)
	{
		return false;
	}

	const double sx = static_cast<double>(srcW) / static_cast<double>(srcLogW ? srcLogW : 1u);
	const double sy = static_cast<double>(srcH) / static_cast<double>(srcLogH ? srcLogH : 1u);
	const uint32_t phyLeft = static_cast<uint32_t>(left * sx);
	const uint32_t phyTop = static_cast<uint32_t>(top * sy);
	const uint32_t phyW = (std::max)(1u, static_cast<uint32_t>((right - left) * sx));
	const uint32_t phyH = (std::max)(1u, static_cast<uint32_t>((bottom - top) * sy));

	const uint32_t dstCopyW = (std::min)(right - left, dstW > dstX ? dstW - dstX : 0u);
	const uint32_t dstCopyH = (std::min)(bottom - top, dstH > dstY ? dstH - dstY : 0u);
	if (!dstCopyW || !dstCopyH)
	{
		return false;
	}

	VkCommandBuffer cmd = m_impl->frameStarted ? m_impl->frames[m_impl->frameIndex].cmdBuffer : m_impl->uploadCmdBuffer;
	if (!m_impl->frameStarted)
	{
		VkCommandBufferBeginInfo cbi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr };
		m_impl->vk.vkBeginCommandBuffer(cmd, &cbi);
	}

	const VkImageLayout origSrcLayout = *srcLayoutPtr;
	const VkImageLayout origDstLayout = dstRes.mipLayouts[dstMip];
	m_impl->cmdTransitionImage(cmd, srcImage, VK_IMAGE_ASPECT_COLOR_BIT, srcMip, 1u, origSrcLayout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
	m_impl->cmdTransitionImage(cmd, dstRes.image, VK_IMAGE_ASPECT_COLOR_BIT, dstMip, 1u, origDstLayout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);

	if (srcFmt == dstRes.vkFormat && phyW == dstCopyW && phyH == dstCopyH)
	{
		VkImageCopy region = {};
		region.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, srcMip, 0u, 1u };
		region.srcOffset = { static_cast<int32_t>(phyLeft), static_cast<int32_t>(phyTop), 0 };
		region.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, dstMip, 0u, 1u };
		region.dstOffset = { static_cast<int32_t>(dstX), static_cast<int32_t>(dstY), 0 };
		region.extent = { dstCopyW, dstCopyH, 1u };
		m_impl->vk.vkCmdCopyImage(cmd, srcImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
			dstRes.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &region);
	}
	else
	{
		VkImageBlit blit = {};
		blit.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, srcMip, 0u, 1u };
		blit.srcOffsets[0] = { static_cast<int32_t>(phyLeft), static_cast<int32_t>(phyTop), 0 };
		blit.srcOffsets[1] = { static_cast<int32_t>(phyLeft + phyW), static_cast<int32_t>(phyTop + phyH), 1 };
		blit.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, dstMip, 0u, 1u };
		blit.dstOffsets[0] = { static_cast<int32_t>(dstX), static_cast<int32_t>(dstY), 0 };
		blit.dstOffsets[1] = { static_cast<int32_t>(dstX + dstCopyW), static_cast<int32_t>(dstY + dstCopyH), 1 };
		m_impl->vk.vkCmdBlitImage(cmd, srcImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
			dstRes.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &blit,
			(phyW == dstCopyW && phyH == dstCopyH) ? VK_FILTER_NEAREST : VK_FILTER_LINEAR);
	}

	const VkImageLayout restoredSrcLayout = srcIsSwapchain ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	m_impl->cmdTransitionImage(cmd, srcImage, VK_IMAGE_ASPECT_COLOR_BIT, srcMip, 1u, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, restoredSrcLayout);
	m_impl->cmdTransitionImage(cmd, dstRes.image, VK_IMAGE_ASPECT_COLOR_BIT, dstMip, 1u, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	*srcLayoutPtr = restoredSrcLayout;
	dstRes.mipLayouts[dstMip] = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	if (!m_impl->frameStarted)
	{
		m_impl->vk.vkEndCommandBuffer(cmd);
		VkSubmitInfo sub = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
		sub.commandBufferCount = 1u;
		sub.pCommandBuffers = &cmd;
		m_impl->vk.vkQueueSubmit(m_impl->graphicsQueue, 1u, &sub, m_impl->uploadFence);
		m_impl->vk.vkWaitForFences(m_impl->device, 1u, &m_impl->uploadFence, VK_TRUE, UINT64_MAX);
		m_impl->vk.vkResetFences(m_impl->device, 1u, &m_impl->uploadFence);
	}
	return true;
}

bool VulkanBackend::readbackTexture(
	RHI::TextureHandle src,
	uint32_t srcMip,
	const RHI::GfxRect *srcRect,
	uint8_t *outBuffer,
	uint32_t outRowPitch)
{
	if (!m_impl->deviceReady || !outBuffer || !outRowPitch)
	{
		return false;
	}

	VkImage srcImage = VK_NULL_HANDLE;
	VkFormat srcFmt = VK_FORMAT_UNDEFINED;
	VkImageLayout *srcLayoutPtr = nullptr;
	uint32_t texW = 0u;
	uint32_t texH = 0u;
	uint32_t logW = 0u;
	uint32_t logH = 0u;
	bool srcIsSwapchain = (src == RHI::kInvalidTexture);
	bool useSnapshot = false;

	if (srcIsSwapchain)
	{
		// GeneralsX @bugfix fbraz3 27/12/2026 Serve outside-frame readback (e.g., F12/Ctrl+F12 screenshots
		// in CommandXlat) from the backend-owned snapshot captured before vkQueuePresentKHR instead of
		// accessing a presented swapchain image without reacquiring it.
		if (m_impl->hasAcquiredImage)
		{
			if (!m_impl->swapchainSupportsTransferSrc ||
				m_impl->acquiredImageIndex >= m_impl->swapchainImages.size() ||
				m_impl->swapchainLayouts[m_impl->acquiredImageIndex] == VK_IMAGE_LAYOUT_UNDEFINED)
			{
				return false;
			}
			m_impl->endActiveRenderPass();
			m_impl->pendingReopenTarget = false;
			const uint32_t imgIdx = m_impl->acquiredImageIndex;
			srcImage = m_impl->swapchainImages[imgIdx];
			srcFmt = m_impl->swapchainFormat;
			srcLayoutPtr = &m_impl->swapchainLayouts[imgIdx];
			srcMip = 0u;
			texW = m_impl->swapchainExtent.width;
			texH = m_impl->swapchainExtent.height;
		}
		else
		{
			if (!m_impl->hasLastPresentedSnapshot ||
				!m_impl->lastPresentedImage ||
				m_impl->lastPresentedLayout == VK_IMAGE_LAYOUT_UNDEFINED ||
				!m_impl->lastPresentedExtent.width ||
				!m_impl->lastPresentedExtent.height)
			{
				return false;
			}
			useSnapshot = true;
			srcImage = m_impl->lastPresentedImage;
			srcFmt = m_impl->lastPresentedFormat;
			srcLayoutPtr = &m_impl->lastPresentedLayout;
			srcMip = 0u;
			texW = m_impl->lastPresentedExtent.width;
			texH = m_impl->lastPresentedExtent.height;
			logW = m_impl->lastPresentedLogicalExtent.width ? m_impl->lastPresentedLogicalExtent.width : texW;
			logH = m_impl->lastPresentedLogicalExtent.height ? m_impl->lastPresentedLogicalExtent.height : texH;
		}
	}
	else
	{
		m_impl->flushPendingUploadsIfNeeded();
		VkTextureResource *srcPtr = m_impl->findTexture(src);
		if (!srcPtr || !srcPtr->image || srcMip >= srcPtr->desc.mipLevels || srcPtr->isDepth)
		{
			return false;
		}
		m_impl->endActiveRenderPass();
		m_impl->pendingReopenTarget = false;
		srcImage = srcPtr->image;
		srcFmt = srcPtr->vkFormat;
		srcLayoutPtr = &srcPtr->mipLayouts[srcMip];
		texW = (std::max)(1u, srcPtr->desc.width >> srcMip);
		texH = (std::max)(1u, srcPtr->desc.height >> srcMip);
	}

	// GeneralsX @bugfix fbraz3 27/12/2026 Validate logical bounds for snapshot readback and map
	// logical back-buffer coordinates to physical snapshot pixels when HiDPI scaling is active.
	uint32_t outW = 0u;
	uint32_t outH = 0u;
	uint32_t left = 0u;
	uint32_t top = 0u;
	uint32_t right = 0u;
	uint32_t bottom = 0u;
	if (useSnapshot)
	{
		if (srcRect &&
			(srcRect->left > srcRect->right || srcRect->top > srcRect->bottom ||
				srcRect->right > logW || srcRect->bottom > logH))
		{
			return false;
		}
		const uint32_t reqLeft = srcRect ? srcRect->left : 0u;
		const uint32_t reqTop = srcRect ? srcRect->top : 0u;
		const uint32_t reqRight = srcRect ? srcRect->right : logW;
		const uint32_t reqBottom = srcRect ? srcRect->bottom : logH;
		if (reqRight <= reqLeft || reqBottom <= reqTop)
		{
			return false;
		}
		outW = reqRight - reqLeft;
		outH = reqBottom - reqTop;
		if (logW == texW && logH == texH)
		{
			left = reqLeft;
			top = reqTop;
			right = reqRight;
			bottom = reqBottom;
		}
		else
		{
			const double sx = static_cast<double>(texW) / static_cast<double>(logW);
			const double sy = static_cast<double>(texH) / static_cast<double>(logH);
			left = (std::min)(static_cast<uint32_t>(reqLeft * sx), texW);
			top = (std::min)(static_cast<uint32_t>(reqTop * sy), texH);
			right = (std::min)((std::max)(left + 1u, static_cast<uint32_t>(reqRight * sx)), texW);
			bottom = (std::min)((std::max)(top + 1u, static_cast<uint32_t>(reqBottom * sy)), texH);
		}
	}
	else
	{
		left = srcRect ? (std::min)(srcRect->left, texW) : 0u;
		top = srcRect ? (std::min)(srcRect->top, texH) : 0u;
		right = srcRect ? (std::min)(srcRect->right, texW) : texW;
		bottom = srcRect ? (std::min)(srcRect->bottom, texH) : texH;
		outW = right > left ? (right - left) : 0u;
		outH = bottom > top ? (bottom - top) : 0u;
	}
	if (right <= left || bottom <= top || !outW || !outH)
	{
		return false;
	}
	const uint32_t copyW = right - left;
	const uint32_t copyH = bottom - top;
	const uint32_t stagingRowBytes = copyW * 4u;
	const uint32_t outRowBytes = outW * 4u;
	if (outRowPitch < outRowBytes)
	{
		return false;
	}

	VkBufferAllocation staging;
	if (!m_impl->createBufferAlloc(
			static_cast<size_t>(stagingRowBytes) * copyH,
			VK_BUFFER_USAGE_TRANSFER_DST_BIT,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
			true,
			staging))
	{
		return false;
	}

	if (m_impl->frameStarted)
	{
		// Flush frame commands recorded so far cleanly before host readback
		FrameSlot &slot = m_impl->frames[m_impl->frameIndex];
		m_impl->vk.vkEndCommandBuffer(slot.cmdBuffer);
		VkCommandBuffer submitCmds[2] = {};
		uint32_t submitCmdCount = 0u;
		if (slot.prePassCmdHasWork)
		{
			if (slot.prePassCmdOpen)
			{
				m_impl->vk.vkEndCommandBuffer(slot.prePassCmdBuffer);
				slot.prePassCmdOpen = false;
			}
			submitCmds[submitCmdCount++] = slot.prePassCmdBuffer;
		}
		submitCmds[submitCmdCount++] = slot.cmdBuffer;
		VkSubmitInfo sub = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
		sub.commandBufferCount = submitCmdCount;
		sub.pCommandBuffers = submitCmds;
		if (m_impl->hasAcquiredImage && !slot.imageAvailableConsumed)
		{
			const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
			sub.waitSemaphoreCount = 1u;
			sub.pWaitSemaphores = &slot.imageAvailableSem;
			sub.pWaitDstStageMask = &waitStage;
		}
		m_impl->vk.vkQueueSubmit(m_impl->graphicsQueue, 1u, &sub, slot.inFlightFence);
		slot.prePassCmdHasWork = false;
		slot.fenceSignaled = true;
		slot.imageAvailableConsumed = slot.imageAvailableConsumed || m_impl->hasAcquiredImage;
		m_impl->vk.vkWaitForFences(m_impl->device, 1u, &slot.inFlightFence, VK_TRUE, UINT64_MAX);
		m_impl->vk.vkResetFences(m_impl->device, 1u, &slot.inFlightFence);
		slot.fenceSignaled = false;
		slot.frameId = m_impl->currentFrameId;
		m_impl->lastSubmittedFrameId = m_impl->currentFrameId;
		++m_impl->currentFrameId;
		m_impl->completedFrameId = (std::max)(m_impl->completedFrameId, slot.frameId);
		m_impl->drainRetiredResources(m_impl->completedFrameId, false);
		for (VkBufferAllocation &ov : slot.overflowStagingRings)
		{
			m_impl->destroyBufferAlloc(ov);
		}
		slot.overflowStagingRings.clear();
		slot.stagingOffset = 0u;
		m_impl->vk.vkResetCommandPool(m_impl->device, slot.cmdPool, 0u);
		VkCommandBufferBeginInfo cbi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr };
		m_impl->vk.vkBeginCommandBuffer(slot.cmdBuffer, &cbi);
	}
	else
	{
		m_impl->flushPendingUploadsIfNeeded();
		m_impl->vk.vkDeviceWaitIdle(m_impl->device);
	}

	VkCommandBufferBeginInfo cbi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr };
	m_impl->vk.vkBeginCommandBuffer(m_impl->uploadCmdBuffer, &cbi);
	const VkImageLayout origLayout = *srcLayoutPtr;
	m_impl->cmdTransitionImage(m_impl->uploadCmdBuffer, srcImage, VK_IMAGE_ASPECT_COLOR_BIT,
		srcMip, 1u, origLayout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);

	VkBufferImageCopy copy = {};
	copy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, srcMip, 0u, 1u };
	copy.imageOffset = { static_cast<int32_t>(left), static_cast<int32_t>(top), 0 };
	copy.imageExtent = { copyW, copyH, 1u };
	m_impl->vk.vkCmdCopyImageToBuffer(m_impl->uploadCmdBuffer, srcImage,
		VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, staging.buffer, 1u, &copy);

	const VkImageLayout restored = useSnapshot
		? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL
		: (srcIsSwapchain ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	m_impl->cmdTransitionImage(m_impl->uploadCmdBuffer, srcImage, VK_IMAGE_ASPECT_COLOR_BIT,
		srcMip, 1u, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, restored);
	m_impl->vk.vkEndCommandBuffer(m_impl->uploadCmdBuffer);
	*srcLayoutPtr = restored;

	VkSubmitInfo sub = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
	sub.commandBufferCount = 1u;
	sub.pCommandBuffers = &m_impl->uploadCmdBuffer;
	if (m_impl->vk.vkQueueSubmit(m_impl->graphicsQueue, 1u, &sub, m_impl->uploadFence) != VK_SUCCESS)
	{
		*srcLayoutPtr = origLayout;
		m_impl->destroyBufferAlloc(staging);
		return false;
	}
	if (m_impl->vk.vkWaitForFences(m_impl->device, 1u, &m_impl->uploadFence, VK_TRUE, UINT64_MAX) != VK_SUCCESS)
	{
		m_impl->destroyBufferAlloc(staging);
		return false;
	}
	m_impl->vk.vkResetFences(m_impl->device, 1u, &m_impl->uploadFence);

	const bool isBgra = (srcFmt == VK_FORMAT_B8G8R8A8_UNORM);
	const uint8_t *mapped = static_cast<const uint8_t *>(staging.mapped);
	if (outW == copyW && outH == copyH)
	{
		for (uint32_t y = 0u; y < copyH; ++y)
		{
			const uint8_t *srcRow = mapped + static_cast<size_t>(y) * stagingRowBytes;
			uint8_t *dstRow = outBuffer + static_cast<size_t>(y) * outRowPitch;
			if (!isBgra)
			{
				std::memcpy(dstRow, srcRow, stagingRowBytes);
			}
			else
			{
				for (uint32_t x = 0u; x < copyW; ++x)
				{
					dstRow[x * 4u + 0u] = srcRow[x * 4u + 2u];
					dstRow[x * 4u + 1u] = srcRow[x * 4u + 1u];
					dstRow[x * 4u + 2u] = srcRow[x * 4u + 0u];
					dstRow[x * 4u + 3u] = srcRow[x * 4u + 3u];
				}
			}
		}
	}
	else
	{
		for (uint32_t y = 0u; y < outH; ++y)
		{
			const uint32_t sy = (std::min)(static_cast<uint32_t>((static_cast<uint64_t>(y) * copyH) / outH), copyH - 1u);
			const uint8_t *srcRow = mapped + static_cast<size_t>(sy) * stagingRowBytes;
			uint8_t *dstRow = outBuffer + static_cast<size_t>(y) * outRowPitch;
			for (uint32_t x = 0u; x < outW; ++x)
			{
				const uint32_t sx = (std::min)(static_cast<uint32_t>((static_cast<uint64_t>(x) * copyW) / outW), copyW - 1u);
				const uint8_t *px = srcRow + static_cast<size_t>(sx) * 4u;
				if (isBgra)
				{
					dstRow[x * 4u + 0u] = px[2];
					dstRow[x * 4u + 1u] = px[1];
					dstRow[x * 4u + 2u] = px[0];
					dstRow[x * 4u + 3u] = px[3];
				}
				else
				{
					dstRow[x * 4u + 0u] = px[0];
					dstRow[x * 4u + 1u] = px[1];
					dstRow[x * 4u + 2u] = px[2];
					dstRow[x * 4u + 3u] = px[3];
				}
			}
		}
	}

	m_impl->destroyBufferAlloc(staging);
	return true;
}

RHI::BufferHandle VulkanBackend::createBuffer(const RHI::GfxBufferDesc &desc)
{
	if (!m_impl->deviceReady || !desc.sizeBytes)
	{
		return RHI::kInvalidBuffer;
	}
	const bool isDynamic = (desc.usage == RHI::GfxBufferUsage::Dynamic);
	const VkBufferUsageFlags usage = ((desc.type == RHI::GfxBufferType::Index)
		? VK_BUFFER_USAGE_INDEX_BUFFER_BIT
		: VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) | (isDynamic ? 0u : VK_BUFFER_USAGE_TRANSFER_DST_BIT);
	const VkMemoryPropertyFlags memProps = isDynamic
		? (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)
		: VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;

	VkBufferAllocation alloc;
	if (!m_impl->createBufferAlloc(desc.sizeBytes, usage, memProps, isDynamic, alloc))
	{
		return RHI::kInvalidBuffer;
	}

	VkBufferResource res;
	res.active = alloc;
	res.pool.push_back(alloc);
	res.activePoolIndex = 0u;
	res.deviceLocal = !isDynamic;
	res.desc = desc;
	return m_impl->allocBufferSlot(std::move(res));
}

void VulkanBackend::destroyBuffer(RHI::BufferHandle handle)
{
	VkBufferResource *resPtr = m_impl->findBuffer(handle);
	if (!resPtr)
	{
		return;
	}
	if (!m_impl->frameStarted && m_impl->uploadCmdOpen)
	{
		m_impl->flushPendingUploadsIfNeeded();
	}
	const uint64_t retireSerial = m_impl->nextRetireSerial();
	for (VkBufferAllocation &alloc : resPtr->pool)
	{
		if (m_impl->boundVB == alloc.buffer) m_impl->boundVB = VK_NULL_HANDLE;
		if (m_impl->boundIB == alloc.buffer) m_impl->boundIB = VK_NULL_HANDLE;
		m_impl->retiredBuffers.push_back(RetiredBufferEntry{ alloc, retireSerial });
	}
	m_impl->bufferSlots[handle].res = {};
	m_impl->bufferSlots[handle].alive = false;
	m_impl->freeBufferHandles.push_back(handle);
}

bool VulkanBackend::updateBuffer(
	RHI::BufferHandle handle,
	uint32_t offsetBytes,
	const void *data,
	uint32_t sizeBytes,
	RHI::GfxBufferUpdateMode mode)
{
	VkBufferResource *resPtr = m_impl->findBuffer(handle);
	if (!resPtr || !resPtr->active.buffer || !data || !sizeBytes)
	{
		return false;
	}
	VkBufferResource &res = *resPtr;
	if (static_cast<size_t>(offsetBytes) + sizeBytes > res.desc.sizeBytes)
	{
		return false;
	}

	if (res.deviceLocal)
	{
		VkBuffer stagingBuf = VK_NULL_HANDLE;
		VkDeviceSize stagingOffset = 0u;
		void *stagingMapped = nullptr;
		if (!m_impl->allocateStagingSlice(m_impl->frameStarted, sizeBytes, stagingBuf, stagingOffset, stagingMapped))
		{
			return false;
		}
		std::memcpy(stagingMapped, data, sizeBytes);

		VkBufferCopy region = { stagingOffset, offsetBytes, sizeBytes };
		auto recordCopyWithBarriers = [&](VkCommandBuffer cmd) {
			VkBufferMemoryBarrier preBarrier = {};
			preBarrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
			preBarrier.srcAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
			preBarrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			preBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			preBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			preBarrier.buffer = res.active.buffer;
			preBarrier.offset = offsetBytes;
			preBarrier.size = sizeBytes;
			m_impl->vk.vkCmdPipelineBarrier(
				cmd,
				VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
				VK_PIPELINE_STAGE_TRANSFER_BIT,
				0u,
				0u, nullptr,
				1u, &preBarrier,
				0u, nullptr);

			m_impl->vk.vkCmdCopyBuffer(cmd, stagingBuf, res.active.buffer, 1u, &region);

			VkBufferMemoryBarrier postBarrier = {};
			postBarrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
			postBarrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			postBarrier.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT;
			postBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			postBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			postBarrier.buffer = res.active.buffer;
			postBarrier.offset = offsetBytes;
			postBarrier.size = sizeBytes;
			m_impl->vk.vkCmdPipelineBarrier(
				cmd,
				VK_PIPELINE_STAGE_TRANSFER_BIT,
				VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
				0u,
				0u, nullptr,
				1u, &postBarrier,
				0u, nullptr);
		};
		if (m_impl->frameStarted)
		{
			FrameSlot &slot = m_impl->frames[m_impl->frameIndex];
			if (m_impl->renderPassActive && res.lastUsedInFrame != m_impl->currentFrameId)
			{
				m_impl->ensurePrePassCmdOpen(slot);
				recordCopyWithBarriers(slot.prePassCmdBuffer);
			}
			else
			{
				m_impl->pauseRenderPassForCommandIfNeeded();
				recordCopyWithBarriers(slot.cmdBuffer);
			}
		}
		else
		{
			m_impl->ensureUploadCmdOpen();
			recordCopyWithBarriers(m_impl->uploadCmdBuffer);
		}
		return true;
	}

	const bool inFlight = res.pool[res.activePoolIndex].lastUsedFrame > m_impl->completedFrameId;
	if (mode == RHI::GfxBufferUpdateMode::Discard ||
		(mode == RHI::GfxBufferUpdateMode::Default && inFlight))
	{
		size_t chosenIdx = res.pool.size();
		for (size_t i = 0u; i < res.pool.size(); ++i)
		{
			if (res.pool[i].lastUsedFrame <= m_impl->completedFrameId)
			{
				chosenIdx = i;
				break;
			}
		}

		if (res.pool.size() > kMaxDynamicPoolEntries)
		{
			for (size_t i = res.pool.size(); i > 0u;)
			{
				--i;
				if (i != res.activePoolIndex && i != chosenIdx &&
					res.pool[i].lastUsedFrame + 8u < m_impl->currentFrameId &&
					res.pool[i].lastUsedFrame <= m_impl->completedFrameId)
				{
					m_impl->retiredBuffers.push_back(RetiredBufferEntry{ res.pool[i], m_impl->nextRetireSerial() });
					if (chosenIdx != res.pool.size() && chosenIdx > i) --chosenIdx;
					if (res.activePoolIndex > i) --res.activePoolIndex;
					res.pool.erase(res.pool.begin() + static_cast<ptrdiff_t>(i));
				}
			}
		}

		if (chosenIdx == res.pool.size())
		{
			const VkBufferUsageFlags usage = (res.desc.type == RHI::GfxBufferType::Index)
				? VK_BUFFER_USAGE_INDEX_BUFFER_BIT
				: VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
			VkBufferAllocation fresh;
			if (!m_impl->createBufferAlloc(
					res.desc.sizeBytes,
					usage,
					VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
					true,
					fresh))
			{
				return false;
			}
			res.pool.push_back(fresh);
		}

		VkBufferAllocation &chosen = res.pool[chosenIdx];
		if (mode == RHI::GfxBufferUpdateMode::Default &&
			chosen.buffer != res.active.buffer &&
			(offsetBytes > 0u || sizeBytes < res.desc.sizeBytes))
		{
			std::memcpy(chosen.mapped, res.active.mapped, res.desc.sizeBytes);
		}
		std::memcpy(static_cast<uint8_t *>(chosen.mapped) + offsetBytes, data, sizeBytes);
		chosen.lastUsedFrame = m_impl->currentFrameId;
		res.active = chosen;
		res.activePoolIndex = chosenIdx;
		return true;
	}

	std::memcpy(static_cast<uint8_t *>(res.active.mapped) + offsetBytes, data, sizeBytes);
	res.pool[res.activePoolIndex].lastUsedFrame = m_impl->currentFrameId;
	return true;
}

void *VulkanBackend::mapBuffer(
	RHI::BufferHandle handle,
	uint32_t offsetBytes,
	uint32_t sizeBytes,
	RHI::GfxBufferUpdateMode mode)
{
	VkBufferResource *resPtr = m_impl->findBuffer(handle);
	if (!resPtr || !resPtr->active.buffer || !sizeBytes || resPtr->deviceLocal || resPtr->hostMapped)
	{
		return nullptr;
	}
	VkBufferResource &res = *resPtr;
	if (static_cast<size_t>(offsetBytes) + sizeBytes > res.desc.sizeBytes)
	{
		return nullptr;
	}

	const bool inFlight = res.pool[res.activePoolIndex].lastUsedFrame > m_impl->completedFrameId;
	if (mode == RHI::GfxBufferUpdateMode::Discard ||
		(mode == RHI::GfxBufferUpdateMode::Default && inFlight))
	{
		size_t chosenIdx = res.pool.size();
		for (size_t i = 0u; i < res.pool.size(); ++i)
		{
			if (res.pool[i].lastUsedFrame <= m_impl->completedFrameId)
			{
				chosenIdx = i;
				break;
			}
		}

		if (res.pool.size() > kMaxDynamicPoolEntries)
		{
			for (size_t i = res.pool.size(); i > 0u;)
			{
				--i;
				if (i != res.activePoolIndex && i != chosenIdx &&
					res.pool[i].lastUsedFrame + 8u < m_impl->currentFrameId &&
					res.pool[i].lastUsedFrame <= m_impl->completedFrameId)
				{
					m_impl->retiredBuffers.push_back(RetiredBufferEntry{ res.pool[i], m_impl->nextRetireSerial() });
					if (chosenIdx != res.pool.size() && chosenIdx > i) --chosenIdx;
					if (res.activePoolIndex > i) --res.activePoolIndex;
					res.pool.erase(res.pool.begin() + static_cast<ptrdiff_t>(i));
				}
			}
		}

		if (chosenIdx == res.pool.size())
		{
			const VkBufferUsageFlags usage = (res.desc.type == RHI::GfxBufferType::Index)
				? VK_BUFFER_USAGE_INDEX_BUFFER_BIT
				: VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
			VkBufferAllocation fresh;
			if (!m_impl->createBufferAlloc(
					res.desc.sizeBytes,
					usage,
					VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
					true,
					fresh))
			{
				return nullptr;
			}
			res.pool.push_back(fresh);
		}
		if (mode == RHI::GfxBufferUpdateMode::Default &&
			res.pool[chosenIdx].buffer != res.active.buffer &&
			(offsetBytes > 0u || sizeBytes < res.desc.sizeBytes))
		{
			std::memcpy(res.pool[chosenIdx].mapped, res.active.mapped, res.desc.sizeBytes);
		}
		res.active = res.pool[chosenIdx];
		res.activePoolIndex = chosenIdx;
	}

	res.hostMapped = true;
	res.pool[res.activePoolIndex].lastUsedFrame = m_impl->currentFrameId;
	return static_cast<uint8_t *>(res.active.mapped) + offsetBytes;
}

void VulkanBackend::unmapBuffer(RHI::BufferHandle handle)
{
	VkBufferResource *resPtr = m_impl->findBuffer(handle);
	if (resPtr)
	{
		resPtr->hostMapped = false;
	}
}

bool VulkanBackend::beginPass(
	const RHI::GfxRenderTargetBinding &target,
	const RHI::GfxViewport &viewport,
	const RHI::GfxClearParams &clear)
{
	if (!m_impl->deviceReady)
	{
		return false;
	}
	m_impl->pendingReopenTarget = false;

#ifdef SAGE_USE_SDL3
	// GeneralsX @performance Mr. Meeseeks 24/12/2026 Query window pixel size once per frame, not on every draw
	if (!m_impl->frameStarted && target.colorTexture == RHI::kInvalidTexture && m_impl->window && !isExternalWindow(m_impl->window))
	{
		int pixW = 0;
		int pixH = 0;
		SDL_GetWindowSizeInPixels(m_impl->window, &pixW, &pixH);
		if (pixW <= 0 || pixH <= 0)
		{
			return false;
		}
		if (static_cast<uint32_t>(pixW) != m_impl->swapchainExtent.width ||
			static_cast<uint32_t>(pixH) != m_impl->swapchainExtent.height)
		{
			m_impl->swapchainOutOfDate = true;
		}
	}
#endif

	const uint32_t targetLogW = (target.colorTexture != RHI::kInvalidTexture)
		? m_impl->targetWidth
		: (m_impl->swapchainDesc.width ? m_impl->swapchainDesc.width : 1024u);
	const uint32_t targetLogH = (target.colorTexture != RHI::kInvalidTexture)
		? m_impl->targetHeight
		: (m_impl->swapchainDesc.height ? m_impl->swapchainDesc.height : 768u);

	const bool isPartialRectClear = (clear.flags != RHI::GfxClear_None) && (clear.rectCount > 0u);
	const bool isSubViewportClear = (clear.flags != RHI::GfxClear_None) && !isPartialRectClear &&
		(viewport.x > 0u || viewport.y > 0u || viewport.width < targetLogW || viewport.height < targetLogH);
	const bool useCmdClearAttachments = isPartialRectClear || isSubViewportClear;

	const bool sameTargetAlreadyOpen = m_impl->frameStarted && m_impl->renderPassActive &&
		target.colorTexture == m_impl->activeTarget.colorTexture &&
		target.colorMipLevel == m_impl->activeTarget.colorMipLevel &&
		target.depthTexture == m_impl->activeTarget.depthTexture &&
		target.depthMipLevel == m_impl->activeTarget.depthMipLevel &&
		target.useDefaultDepth == m_impl->activeTarget.useDefaultDepth;

	if (sameTargetAlreadyOpen && clear.flags == RHI::GfxClear_None)
	{
		if (!m_impl->viewportValid || !viewportsEqual(viewport, m_impl->currentViewport))
		{
			m_impl->applyViewportScaled(viewport);
		}
		return true;
	}

	if (!m_impl->frameStarted)
	{
		m_impl->flushPendingUploadsIfNeeded();
		if (m_impl->swapchainOutOfDate && !m_impl->recreateSwapchain())
		{
			return false;
		}

		FrameSlot &slot = m_impl->frames[m_impl->frameIndex];
		// GeneralsX @performance Mr. Meeseeks 25/12/2026 Isolate fence wait and swapchain acquire in present_ms instead of inflating render_ms
		if (slot.fenceSignaled)
		{
			GeneralsX::Diagnostics::PerfStats::ScopedTimer presentTimer(&GeneralsX::Diagnostics::PerfStats::addPresentUs);
			m_impl->vk.vkWaitForFences(m_impl->device, 1u, &slot.inFlightFence, VK_TRUE, UINT64_MAX);
			if (slot.timestampPool && slot.timestampWritten && m_impl->vk.vkGetQueryPoolResults)
			{
				uint64_t timestamps[2] = { 0u, 0u };
				const VkResult qr = m_impl->vk.vkGetQueryPoolResults(
					m_impl->device,
					slot.timestampPool,
					0u,
					2u,
					sizeof(timestamps),
					timestamps,
					sizeof(uint64_t),
					VK_QUERY_RESULT_64_BIT);
				if (qr == VK_SUCCESS)
				{
					// GeneralsX @feature Mr. Meeseeks 29/12/2026 Mask GPU timestamp deltas to timestampValidBits to recover counter wrap.
					uint64_t rawDelta = timestamps[1] - timestamps[0];
					if (m_impl->timestampValidBits > 0u && m_impl->timestampValidBits < 64u)
					{
						const uint64_t mask = (1ull << m_impl->timestampValidBits) - 1ull;
						rawDelta &= mask;
					}
					if (rawDelta > 0u)
					{
						const double deltaNs = static_cast<double>(rawDelta) *
							static_cast<double>(m_impl->physProps.limits.timestampPeriod);
						if (deltaNs > 0.0 && deltaNs < 1.0e10)
						{
							m_impl->lastGpuFrameTimeNs = static_cast<uint64_t>(deltaNs);
							++m_impl->lastGpuFrameSeq;
						}
					}
				}
				slot.timestampWritten = false;
			}
		}
		m_impl->completedFrameId = (std::max)(m_impl->completedFrameId, slot.frameId);
		m_impl->drainRetiredResources(m_impl->completedFrameId, false);

		for (VkBufferAllocation &alloc : slot.overflowUniformRings)
		{
			m_impl->destroyBufferAlloc(alloc);
		}
		slot.overflowUniformRings.clear();
		if (slot.overflowUboPool)
		{
			m_impl->vk.vkResetDescriptorPool(m_impl->device, slot.overflowUboPool, 0u);
			slot.overflowUboSets.clear();
		}
		for (VkBufferAllocation &alloc : slot.overflowCanonicalRings)
		{
			m_impl->destroyBufferAlloc(alloc);
		}
		slot.overflowCanonicalRings.clear();
		for (VkBufferAllocation &alloc : slot.overflowStagingRings)
		{
			m_impl->destroyBufferAlloc(alloc);
		}
		slot.overflowStagingRings.clear();

		VkResult acq = VK_SUCCESS;
		{
			GeneralsX::Diagnostics::PerfStats::ScopedTimer presentTimer(&GeneralsX::Diagnostics::PerfStats::addPresentUs);
			acq = m_impl->vk.vkAcquireNextImageKHR(
				m_impl->device,
				m_impl->swapchain,
				UINT64_MAX,
				slot.imageAvailableSem,
				VK_NULL_HANDLE,
				&m_impl->acquiredImageIndex);
		}
		if (acq == VK_ERROR_OUT_OF_DATE_KHR)
		{
			if (!m_impl->recreateSwapchain())
			{
				return false;
			}
			GeneralsX::Diagnostics::PerfStats::ScopedTimer presentTimer(&GeneralsX::Diagnostics::PerfStats::addPresentUs);
			acq = m_impl->vk.vkAcquireNextImageKHR(
				m_impl->device,
				m_impl->swapchain,
				UINT64_MAX,
				slot.imageAvailableSem,
				VK_NULL_HANDLE,
				&m_impl->acquiredImageIndex);
		}
		if (acq == VK_SUBOPTIMAL_KHR)
		{
			m_impl->swapchainOutOfDate = true;
		}
		else if (acq != VK_SUCCESS)
		{
			m_impl->setError("vkAcquireNextImageKHR failed");
			return false;
		}

		m_impl->vk.vkResetFences(m_impl->device, 1u, &slot.inFlightFence);
		slot.fenceSignaled = false;
		slot.imageAvailableConsumed = false;
		slot.prePassCmdOpen = false;
		slot.prePassCmdHasWork = false;
		m_impl->vk.vkResetCommandPool(m_impl->device, slot.cmdPool, 0u);
		slot.uniformOffset = 0u;
		slot.canonicalOffset = 0u;
		slot.stagingOffset = 0u;

		VkCommandBufferBeginInfo cbi = {};
		cbi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
		cbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		if (m_impl->vk.vkBeginCommandBuffer(slot.cmdBuffer, &cbi) != VK_SUCCESS)
		{
			m_impl->vk.vkDestroyFence(m_impl->device, slot.inFlightFence, nullptr);
			VkFenceCreateInfo fci = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, VK_FENCE_CREATE_SIGNALED_BIT };
			m_impl->vk.vkCreateFence(m_impl->device, &fci, nullptr, &slot.inFlightFence);
			slot.fenceSignaled = true;
			m_impl->setError("vkBeginCommandBuffer failed");
			return false;
		}
		if (slot.timestampPool && m_impl->vk.vkCmdResetQueryPool && m_impl->vk.vkCmdWriteTimestamp)
		{
			m_impl->vk.vkCmdResetQueryPool(slot.cmdBuffer, slot.timestampPool, 0u, 2u);
			m_impl->vk.vkCmdWriteTimestamp(slot.cmdBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, slot.timestampPool, 0u);
		}

		m_impl->frameStarted = true;
		m_impl->hasAcquiredImage = true;
		m_impl->hasLastVertexBlock = false;
		m_impl->hasLastCustomVsBlock = false;
		m_impl->lastVertexUniformVersion = 0u;
		m_impl->hasLastCombinerUniforms = false;
		m_impl->lastCombinerVersion = 0u;
		m_impl->hasLastCustomPsBlock = false;
		m_impl->boundVsUboBuffer = slot.uniformRing.buffer;
		m_impl->boundPsUboBuffer = slot.uniformRing.buffer;
		m_impl->boundVsUboOffset = UINT32_MAX;
		m_impl->boundPsUboOffset = UINT32_MAX;
	}

	if (!sameTargetAlreadyOpen || !useCmdClearAttachments)
	{
		m_impl->endActiveRenderPass();

		VkCommandBuffer cmd = m_impl->frames[m_impl->frameIndex].cmdBuffer;
		const bool isOffscreen = (target.colorTexture != RHI::kInvalidTexture);
		VkImageView colorView = VK_NULL_HANDLE;
		VkImageView depthView = VK_NULL_HANDLE;
		VkImageView resolveView = VK_NULL_HANDLE;
		uint32_t fbW = 0u;
		uint32_t fbH = 0u;
		uint8_t sampleCount = 1u;
		bool resolveToSwapchain = false;

		const uint32_t rpClearFlags = useCmdClearAttachments ? RHI::GfxClear_None : clear.flags;
		bool clearColor = (rpClearFlags & RHI::GfxClear_Color) != 0;
		bool clearDepth = (rpClearFlags & RHI::GfxClear_Depth) != 0;
		bool clearStencil = (rpClearFlags & RHI::GfxClear_Stencil) != 0;

		if (isOffscreen)
		{
			VkTextureResource *cResPtr = m_impl->findTexture(target.colorTexture);
			if (!cResPtr || !cResPtr->image)
			{
				return false;
			}
			VkTextureResource &cRes = *cResPtr;
			cRes.lastUsedInFrame = m_impl->currentFrameId;
			const uint32_t mip = (std::min)(target.colorMipLevel, cRes.desc.mipLevels - 1u);
			colorView = cRes.mipViews[mip] ? cRes.mipViews[mip] : cRes.view;
			fbW = (std::max)(1u, cRes.desc.width >> mip);
			fbH = (std::max)(1u, cRes.desc.height >> mip);
			m_impl->targetWidth = fbW;
			m_impl->targetHeight = fbH;
			m_impl->activeColorFormat = cRes.vkFormat;

			if (cRes.mipLayouts[mip] != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
			{
				m_impl->cmdTransitionImage(cmd, cRes.image, VK_IMAGE_ASPECT_COLOR_BIT,
					mip, 1u, cRes.mipLayouts[mip], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
				cRes.mipLayouts[mip] = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
			}

			if (target.depthTexture != RHI::kInvalidTexture)
			{
				VkTextureResource *dResPtr = m_impl->findTexture(target.depthTexture);
				if (dResPtr && dResPtr->image)
				{
					VkTextureResource &dRes = *dResPtr;
					dRes.lastUsedInFrame = m_impl->currentFrameId;
					const uint32_t dMip = (std::min)(target.depthMipLevel, dRes.desc.mipLevels - 1u);
					const uint32_t dW = (std::max)(1u, dRes.desc.width >> dMip);
					const uint32_t dH = (std::max)(1u, dRes.desc.height >> dMip);
					if (dW >= fbW && dH >= fbH)
					{
						depthView = dRes.mipViews[dMip] ? dRes.mipViews[dMip] : dRes.view;
						if (dRes.mipLayouts[dMip] != VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL)
						{
							m_impl->cmdTransitionImage(cmd, dRes.image, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT,
								dMip, 1u, dRes.mipLayouts[dMip], VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
							dRes.mipLayouts[dMip] = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
						}
					}
				}
			}
			if (!depthView)
			{
				DepthTargetAllocation *offDepth = m_impl->ensureOffscreenDepth(fbW, fbH);
				if (!offDepth)
				{
					return false;
				}
				if (offDepth->layout != VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL)
				{
					m_impl->cmdTransitionImage(cmd, offDepth->image, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT,
						0u, 1u, offDepth->layout, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
					offDepth->layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
				}
				depthView = offDepth->view;
			}
			m_impl->activeDepthFormat = m_impl->depthFormat;
		}
		else
		{
			const uint32_t imgIdx = m_impl->acquiredImageIndex;
			fbW = m_impl->swapchainExtent.width;
			fbH = m_impl->swapchainExtent.height;
			m_impl->targetWidth = m_impl->swapchainDesc.width ? m_impl->swapchainDesc.width : fbW;
			m_impl->targetHeight = m_impl->swapchainDesc.height ? m_impl->swapchainDesc.height : fbH;
			m_impl->activeColorFormat = m_impl->swapchainFormat;
			m_impl->activeDepthFormat = m_impl->depthFormat;

			const bool useMsaa = (m_impl->msaaColorView != VK_NULL_HANDLE) &&
				(m_impl->msaaWidth == fbW && m_impl->msaaHeight == fbH) &&
				(target.depthTexture == RHI::kInvalidTexture);

			if (m_impl->swapchainLayouts[imgIdx] == VK_IMAGE_LAYOUT_UNDEFINED)
			{
				clearColor = true;
			}
			if (m_impl->swapchainLayouts[imgIdx] != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
			{
				m_impl->cmdTransitionImage(cmd, m_impl->swapchainImages[imgIdx], VK_IMAGE_ASPECT_COLOR_BIT,
					0u, 1u, m_impl->swapchainLayouts[imgIdx], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
				m_impl->swapchainLayouts[imgIdx] = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
			}

			if (useMsaa)
			{
				sampleCount = 4u;
				resolveToSwapchain = true;
				colorView = m_impl->msaaColorView;
				resolveView = m_impl->swapchainViews[imgIdx];
				depthView = m_impl->msaaDepth.view;
				if (m_impl->msaaColorLayout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
				{
					clearColor = true;
					m_impl->cmdTransitionImage(cmd, m_impl->msaaColorImage, VK_IMAGE_ASPECT_COLOR_BIT,
						0u, 1u, m_impl->msaaColorLayout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
					m_impl->msaaColorLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
				}
				if (m_impl->msaaDepth.layout != VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL)
				{
					clearDepth = true;
					clearStencil = true;
					m_impl->cmdTransitionImage(cmd, m_impl->msaaDepth.image, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT,
						0u, 1u, m_impl->msaaDepth.layout, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
					m_impl->msaaDepth.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
				}
			}
			else
			{
				colorView = m_impl->swapchainViews[imgIdx];
				if (target.depthTexture != RHI::kInvalidTexture)
				{
					VkTextureResource *dResPtr = m_impl->findTexture(target.depthTexture);
					if (dResPtr && dResPtr->image)
					{
						VkTextureResource &dRes = *dResPtr;
						dRes.lastUsedInFrame = m_impl->currentFrameId;
						const uint32_t dMip = (std::min)(target.depthMipLevel, dRes.desc.mipLevels - 1u);
						const uint32_t dW = (std::max)(1u, dRes.desc.width >> dMip);
						const uint32_t dH = (std::max)(1u, dRes.desc.height >> dMip);
						if (dW >= fbW && dH >= fbH)
						{
							depthView = dRes.mipViews[dMip] ? dRes.mipViews[dMip] : dRes.view;
							if (dRes.mipLayouts[dMip] != VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL)
							{
								m_impl->cmdTransitionImage(cmd, dRes.image, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT,
									dMip, 1u, dRes.mipLayouts[dMip], VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
								dRes.mipLayouts[dMip] = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
							}
						}
					}
				}
				if (!depthView)
				{
					depthView = m_impl->mainDepth.view;
					if (m_impl->mainDepth.layout != VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL)
					{
						clearDepth = true;
						clearStencil = true;
						m_impl->cmdTransitionImage(cmd, m_impl->mainDepth.image, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT,
							0u, 1u, m_impl->mainDepth.layout, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
						m_impl->mainDepth.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
					}
				}
			}
		}

		RenderPassKey rpKey;
		rpKey.colorFormat = static_cast<uint32_t>(m_impl->activeColorFormat);
		rpKey.depthFormat = static_cast<uint32_t>(m_impl->activeDepthFormat);
		rpKey.sampleCount = sampleCount;
		rpKey.resolveToSwapchain = resolveToSwapchain;
		rpKey.colorLoadOp = static_cast<uint8_t>(clearColor ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD);
		rpKey.depthLoadOp = static_cast<uint8_t>(clearDepth ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD);
		rpKey.stencilLoadOp = static_cast<uint8_t>(clearStencil ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD);
		rpKey.isOffscreen = isOffscreen;

		VkRenderPass rp = m_impl->getOrCreateRenderPass(rpKey);
		VkFramebuffer fb = m_impl->getOrCreateFramebuffer(rp, colorView, depthView, resolveView, fbW, fbH);
		if (!rp || !fb)
		{
			return false;
		}

		VkClearValue clearValues[3] = {};
		clearValues[0].color.float32[0] = (rpClearFlags & RHI::GfxClear_Color) ? clear.color[0] : 0.0f;
		clearValues[0].color.float32[1] = (rpClearFlags & RHI::GfxClear_Color) ? clear.color[1] : 0.0f;
		clearValues[0].color.float32[2] = (rpClearFlags & RHI::GfxClear_Color) ? clear.color[2] : 0.0f;
		clearValues[0].color.float32[3] = (rpClearFlags & RHI::GfxClear_Color) ? clear.color[3] : 1.0f;
		clearValues[1].depthStencil.depth = (rpClearFlags & RHI::GfxClear_Depth) ? clear.depth : 1.0f;
		clearValues[1].depthStencil.stencil = (rpClearFlags & RHI::GfxClear_Stencil) ? clear.stencil : 0u;

		VkRenderPassBeginInfo rpbi = {};
		rpbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
		rpbi.renderPass = rp;
		rpbi.framebuffer = fb;
		rpbi.renderArea = { { 0, 0 }, { fbW, fbH } };
		rpbi.clearValueCount = resolveToSwapchain ? 3u : 2u;
		rpbi.pClearValues = clearValues;

		m_impl->vk.vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
		m_impl->renderPassActive = true;
		m_impl->activeRenderPass = rp;
		m_impl->activeTarget = target;
		m_impl->activeSampleCount = sampleCount;
		m_impl->activeResolveToSwapchain = resolveToSwapchain;
		m_impl->activeFbW = fbW;
		m_impl->activeFbH = fbH;
		m_impl->resetRenderPassCaches();
	}

	m_impl->applyViewportScaled(viewport);

	if (useCmdClearAttachments && m_impl->renderPassActive)
	{
		VkClearAttachment clearAtts[2] = {};
		uint32_t attCount = 0u;
		if (clear.flags & RHI::GfxClear_Color)
		{
			clearAtts[attCount].aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
			clearAtts[attCount].colorAttachment = 0u;
			clearAtts[attCount].clearValue.color.float32[0] = clear.color[0];
			clearAtts[attCount].clearValue.color.float32[1] = clear.color[1];
			clearAtts[attCount].clearValue.color.float32[2] = clear.color[2];
			clearAtts[attCount].clearValue.color.float32[3] = clear.color[3];
			++attCount;
		}
		if (clear.flags & (RHI::GfxClear_Depth | RHI::GfxClear_Stencil))
		{
			clearAtts[attCount].aspectMask =
				((clear.flags & RHI::GfxClear_Depth) ? VK_IMAGE_ASPECT_DEPTH_BIT : 0u) |
				((clear.flags & RHI::GfxClear_Stencil) ? VK_IMAGE_ASPECT_STENCIL_BIT : 0u);
			clearAtts[attCount].clearValue.depthStencil.depth = clear.depth;
			clearAtts[attCount].clearValue.depthStencil.stencil = clear.stencil;
			++attCount;
		}

		if (attCount > 0u)
		{
			const uint32_t logicalW = m_impl->targetWidth ? m_impl->targetWidth : 1u;
			const uint32_t logicalH = m_impl->targetHeight ? m_impl->targetHeight : 1u;
			const double sx = static_cast<double>(m_impl->activeFbW) / static_cast<double>(logicalW);
			const double sy = static_cast<double>(m_impl->activeFbH) / static_cast<double>(logicalH);

			std::array<VkClearRect, 8> clearRects = {};
			uint32_t cRectCount = 0u;
			if (isPartialRectClear)
			{
				const uint32_t rCount = (std::min)(clear.rectCount, static_cast<uint32_t>(clear.rects.size()));
				for (uint32_t i = 0u; i < rCount; ++i)
				{
					const RHI::GfxRect &r = clear.rects[i];
					const uint32_t x0 = std::clamp(static_cast<uint32_t>(r.left * sx), 0u, m_impl->activeFbW);
					const uint32_t y0 = std::clamp(static_cast<uint32_t>(r.top * sy), 0u, m_impl->activeFbH);
					const uint32_t x1 = std::clamp(static_cast<uint32_t>(r.right * sx), 0u, m_impl->activeFbW);
					const uint32_t y1 = std::clamp(static_cast<uint32_t>(r.bottom * sy), 0u, m_impl->activeFbH);
					if (x1 > x0 && y1 > y0)
					{
						clearRects[cRectCount].rect = { { static_cast<int32_t>(x0), static_cast<int32_t>(y0) }, { x1 - x0, y1 - y0 } };
						clearRects[cRectCount].baseArrayLayer = 0u;
						clearRects[cRectCount].layerCount = 1u;
						++cRectCount;
					}
				}
			}
			else
			{
				const uint32_t x0 = std::clamp(static_cast<uint32_t>(viewport.x * sx), 0u, m_impl->activeFbW);
				const uint32_t y0 = std::clamp(static_cast<uint32_t>(viewport.y * sy), 0u, m_impl->activeFbH);
				const uint32_t x1 = std::clamp(static_cast<uint32_t>((viewport.x + viewport.width) * sx), 0u, m_impl->activeFbW);
				const uint32_t y1 = std::clamp(static_cast<uint32_t>((viewport.y + viewport.height) * sy), 0u, m_impl->activeFbH);
				if (x1 > x0 && y1 > y0)
				{
					clearRects[0].rect = { { static_cast<int32_t>(x0), static_cast<int32_t>(y0) }, { x1 - x0, y1 - y0 } };
					clearRects[0].baseArrayLayer = 0u;
					clearRects[0].layerCount = 1u;
					cRectCount = 1u;
				}
			}

			if (cRectCount > 0u)
			{
				m_impl->vk.vkCmdClearAttachments(
					m_impl->frames[m_impl->frameIndex].cmdBuffer,
					attCount,
					clearAtts,
					cRectCount,
					clearRects.data());
			}
		}
	}

	return true;
}

void VulkanBackend::endPass()
{
	m_impl->endActiveRenderPass();
	m_impl->pendingReopenTarget = false;
}

void VulkanBackend::setViewport(const RHI::GfxViewport &viewport)
{
	if (!m_impl->deviceReady)
	{
		return;
	}
	m_impl->applyViewportScaled(viewport);
}

bool VulkanBackend::drawVertices(
	const RHI::GfxPipelineState &pipeline,
	const RHI::GfxDrawBindings &bindings,
	const RHI::GfxCanonicalVertex *vertices,
	uint32_t vertexCount,
	const uint32_t *indices,
	uint32_t indexCount)
{
	if (!m_impl->deviceReady || !vertices || !vertexCount)
	{
		return false;
	}
	if (m_impl->pendingReopenTarget && !m_impl->renderPassActive)
	{
		if (!beginPass(m_impl->savedTarget, m_impl->savedViewport, RHI::GfxClearParams{}))
		{
			return false;
		}
	}
	if (!m_impl->renderPassActive)
	{
		return false;
	}

	if (!m_impl->bindPipelineAndDescriptors(false, pipeline, nullptr, bindings, nullptr, RHI::kInvalidVertexShader, nullptr))
	{
		return false;
	}

	const size_t vertexBytes = static_cast<size_t>(vertexCount) * sizeof(RHI::GfxCanonicalVertex);
	VkBuffer vBuffer = VK_NULL_HANDLE;
	size_t vertexOffset = 0u;
	void *vMapped = nullptr;
	if (!m_impl->allocateCanonicalSlice(vertexBytes, 16u, vBuffer, vertexOffset, vMapped))
	{
		return false;
	}
	std::memcpy(vMapped, vertices, vertexBytes);

	VkCommandBuffer cmd = m_impl->frames[m_impl->frameIndex].cmdBuffer;
	const VkDeviceSize vbOffset = vertexOffset;
	m_impl->vk.vkCmdBindVertexBuffers(cmd, 0u, 1u, &vBuffer, &vbOffset);
	m_impl->boundVB = vBuffer;
	m_impl->boundVBOffset = static_cast<uint32_t>(vertexOffset);
	m_impl->defaultAttrBound = false;

	if (indices && indexCount)
	{
		const size_t indexBytes = static_cast<size_t>(indexCount) * sizeof(uint32_t);
		VkBuffer iBuffer = VK_NULL_HANDLE;
		size_t indexOffset = 0u;
		void *iMapped = nullptr;
		if (!m_impl->allocateCanonicalSlice(indexBytes, 4u, iBuffer, indexOffset, iMapped))
		{
			return false;
		}
		std::memcpy(iMapped, indices, indexBytes);
		m_impl->vk.vkCmdBindIndexBuffer(cmd, iBuffer, indexOffset, VK_INDEX_TYPE_UINT32);
		m_impl->boundIB = iBuffer;
		m_impl->boundIndexType = VK_INDEX_TYPE_UINT32;
		m_impl->vk.vkCmdDrawIndexed(cmd, indexCount, 1u, 0u, 0, 0u);
	}
	else
	{
		m_impl->vk.vkCmdDraw(cmd, vertexCount, 1u, 0u, 0u);
	}
	return true;
}

bool VulkanBackend::drawGpuBuffers(const RHI::GfxGpuDrawDesc &draw)
{
	if (!m_impl->deviceReady || draw.vertexBuffer == RHI::kInvalidBuffer)
	{
		return false;
	}
	if (m_impl->pendingReopenTarget && !m_impl->renderPassActive)
	{
		if (!beginPass(m_impl->savedTarget, m_impl->savedViewport, RHI::GfxClearParams{}))
		{
			return false;
		}
	}
	if (!m_impl->renderPassActive)
	{
		return false;
	}

	VkBufferResource *vbRes = m_impl->findBuffer(draw.vertexBuffer);
	if (!vbRes || !vbRes->active.buffer)
	{
		return false;
	}

	const bool indexed = (draw.indexBuffer != RHI::kInvalidBuffer && draw.indexCount > 0u);
	VkBuffer indexBuf = VK_NULL_HANDLE;
	if (indexed)
	{
		VkBufferResource *ibRes = m_impl->findBuffer(draw.indexBuffer);
		if (!ibRes || !ibRes->active.buffer)
		{
			return false;
		}
		indexBuf = ibRes->active.buffer;
		ibRes->pool[ibRes->activePoolIndex].lastUsedFrame = m_impl->currentFrameId;
		ibRes->lastUsedInFrame = m_impl->currentFrameId;
	}

	const bool isCustomVs = (draw.vertexShader != RHI::kInvalidVertexShader);
	const bool instanced = (!isCustomVs &&
		draw.instanceData != nullptr &&
		draw.instanceCount > 1u &&
		m_impl->ffpInstancedVertMod != VK_NULL_HANDLE);
	if (!m_impl->bindPipelineAndDescriptors(!isCustomVs, draw.pipeline, &draw.vertexLayout, draw.bindings, draw.vertexUniforms, draw.vertexShader, draw.vertexShaderConstants, instanced ? 1u : 0u))
	{
		return false;
	}

	VkCommandBuffer cmd = m_impl->frames[m_impl->frameIndex].cmdBuffer;
	if (instanced)
	{
		const size_t instBytes = static_cast<size_t>(draw.instanceCount) * sizeof(RHI::GfxRigidInstanceData);
		VkBuffer instBuf = VK_NULL_HANDLE;
		VkDeviceSize instOffset = 0u;
		void *instMapped = nullptr;
		if (!m_impl->allocateStagingSlice(true, instBytes, instBuf, instOffset, instMapped))
		{
			return false;
		}
		std::memcpy(instMapped, draw.instanceData, instBytes);
		m_impl->vk.vkCmdBindVertexBuffers(cmd, 2u, 1u, &instBuf, &instOffset);
	}
	vbRes->pool[vbRes->activePoolIndex].lastUsedFrame = m_impl->currentFrameId;
	vbRes->lastUsedInFrame = m_impl->currentFrameId;
	VkBuffer vb = vbRes->active.buffer;

	if (isCustomVs)
	{
		if (m_impl->boundVB != vb || m_impl->boundVBOffset != draw.vertexOffsetBytes || m_impl->defaultAttrBound)
		{
			const VkDeviceSize offset = draw.vertexOffsetBytes;
			m_impl->vk.vkCmdBindVertexBuffers(cmd, 0u, 1u, &vb, &offset);
			m_impl->boundVB = vb;
			m_impl->boundVBOffset = draw.vertexOffsetBytes;
			m_impl->defaultAttrBound = false;
		}
	}
	else if (m_impl->boundVB != vb || m_impl->boundVBOffset != draw.vertexOffsetBytes || !m_impl->defaultAttrBound)
	{
		const VkBuffer vbs[2] = { vb, m_impl->defaultAttrBuffer.buffer };
		const VkDeviceSize offsets[2] = { draw.vertexOffsetBytes, 0u };
		m_impl->vk.vkCmdBindVertexBuffers(cmd, 0u, 2u, vbs, offsets);
		m_impl->boundVB = vb;
		m_impl->boundVBOffset = draw.vertexOffsetBytes;
		m_impl->defaultAttrBound = true;
	}

	const uint32_t instanceCount = instanced ? draw.instanceCount : 1u;
	if (indexed)
	{
		const VkIndexType idxType = (draw.indexFormat == RHI::GfxIndexFormat::UInt32)
			? VK_INDEX_TYPE_UINT32
			: VK_INDEX_TYPE_UINT16;
		if (m_impl->boundIB != indexBuf || m_impl->boundIndexType != idxType)
		{
			m_impl->vk.vkCmdBindIndexBuffer(cmd, indexBuf, 0u, idxType);
			m_impl->boundIB = indexBuf;
			m_impl->boundIndexType = idxType;
		}
		m_impl->vk.vkCmdDrawIndexed(
			cmd,
			draw.indexCount,
			instanceCount,
			draw.indexStart,
			draw.baseVertex,
			0u);
	}
	else
	{
		m_impl->vk.vkCmdDraw(cmd, draw.vertexCount, instanceCount, 0u, 0u);
	}
	return true;
}

// GeneralsX @performance Mr. Meeseeks 26/12/2026 Wave 6.3 GPU billboard particle expansion for Vulkan.
bool VulkanBackend::drawGpuBillboards(const RHI::GfxBillboardDrawDesc &draw)
{
	if (!m_impl->deviceReady || !m_impl->ffpBillboardVertMod ||
		!draw.instances || draw.instanceCount == 0u || !draw.vertexUniforms)
	{
		return false;
	}
	if (m_impl->pendingReopenTarget && !m_impl->renderPassActive)
	{
		if (!beginPass(m_impl->savedTarget, m_impl->savedViewport, RHI::GfxClearParams{}))
		{
			return false;
		}
	}
	if (!m_impl->renderPassActive)
	{
		return false;
	}

	RHI::GfxVertexLayout dummyLayout;
	dummyLayout.fvfKey = 0x42u; // D3DFVF_XYZ | D3DFVF_DIFFUSE -> sets kVulkanFvfFlag_HasDiffuse (4u)
	dummyLayout.stride = static_cast<uint32_t>(sizeof(RHI::GfxBillboardInstanceData));
	dummyLayout.attributeCount = 1u;
	dummyLayout.attributes[0].semantic = RHI::GfxVertexAttrSemantic::Diffuse;
	dummyLayout.attributes[0].format = RHI::GfxVertexAttrFormat::ColorBGRA8;
	dummyLayout.attributes[0].offset = 12u;

	if (!m_impl->bindPipelineAndDescriptors(
			true,
			draw.pipeline,
			&dummyLayout,
			draw.bindings,
			draw.vertexUniforms,
			RHI::kInvalidVertexShader,
			nullptr,
			2u))
	{
		return false;
	}

	const size_t instBytes = static_cast<size_t>(draw.instanceCount) * sizeof(RHI::GfxBillboardInstanceData);
	VkBuffer instBuf = VK_NULL_HANDLE;
	VkDeviceSize instOffset = 0u;
	void *instMapped = nullptr;
	if (!m_impl->allocateStagingSlice(true, instBytes, instBuf, instOffset, instMapped))
	{
		return false;
	}
	std::memcpy(instMapped, draw.instances, instBytes);

	VkCommandBuffer cmd = m_impl->frames[m_impl->frameIndex].cmdBuffer;
	m_impl->vk.vkCmdBindVertexBuffers(cmd, 0u, 1u, &instBuf, &instOffset);
	m_impl->boundVB = VK_NULL_HANDLE;
	m_impl->defaultAttrBound = false;

	m_impl->vk.vkCmdDraw(cmd, 6u, draw.instanceCount, 0u, 0u);
	return true;
}

bool VulkanBackend::present()
{
	if (!m_impl->deviceReady)
	{
		return false;
	}

	m_impl->endActiveRenderPass();
	m_impl->pendingReopenTarget = false;

	if (m_impl->frameStarted && m_impl->hasAcquiredImage)
	{
		FrameSlot &slot = m_impl->frames[m_impl->frameIndex];
		const uint32_t imgIdx = m_impl->acquiredImageIndex;

		if (m_impl->swapchainLayouts[imgIdx] == VK_IMAGE_LAYOUT_UNDEFINED)
		{
			m_impl->cmdTransitionImage(
				slot.cmdBuffer,
				m_impl->swapchainImages[imgIdx],
				VK_IMAGE_ASPECT_COLOR_BIT,
				0u,
				1u,
				VK_IMAGE_LAYOUT_UNDEFINED,
				VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
			m_impl->swapchainLayouts[imgIdx] = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		}

		// GeneralsX @bugfix fbraz3 27/12/2026 Copy rendered frame into backend-owned snapshot before
		// vkQueuePresentKHR releases the swapchain image, so outside-frame screenshots never access
		// an unacquired swapchain image.
		bool copiedSnapshot = false;
		if (m_impl->swapchainSupportsTransferSrc &&
			m_impl->ensureLastPresentedSnapshot(m_impl->swapchainExtent, m_impl->swapchainFormat))
		{
			m_impl->cmdTransitionImage(
				slot.cmdBuffer,
				m_impl->swapchainImages[imgIdx],
				VK_IMAGE_ASPECT_COLOR_BIT,
				0u,
				1u,
				m_impl->swapchainLayouts[imgIdx],
				VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
			m_impl->swapchainLayouts[imgIdx] = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;

			m_impl->cmdTransitionImage(
				slot.cmdBuffer,
				m_impl->lastPresentedImage,
				VK_IMAGE_ASPECT_COLOR_BIT,
				0u,
				1u,
				m_impl->lastPresentedLayout,
				VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);

			VkImageCopy snapRegion = {};
			snapRegion.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u };
			snapRegion.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u };
			snapRegion.extent = { m_impl->swapchainExtent.width, m_impl->swapchainExtent.height, 1u };
			m_impl->vk.vkCmdCopyImage(
				slot.cmdBuffer,
				m_impl->swapchainImages[imgIdx],
				VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
				m_impl->lastPresentedImage,
				VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
				1u,
				&snapRegion);

			m_impl->cmdTransitionImage(
				slot.cmdBuffer,
				m_impl->lastPresentedImage,
				VK_IMAGE_ASPECT_COLOR_BIT,
				0u,
				1u,
				VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
				VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
			m_impl->lastPresentedLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
			m_impl->lastPresentedLogicalExtent = {
				m_impl->swapchainDesc.width ? m_impl->swapchainDesc.width : m_impl->targetWidth,
				m_impl->swapchainDesc.height ? m_impl->swapchainDesc.height : m_impl->targetHeight
			};
			copiedSnapshot = true;
		}

		if (m_impl->swapchainLayouts[imgIdx] != VK_IMAGE_LAYOUT_PRESENT_SRC_KHR)
		{
			m_impl->cmdTransitionImage(
				slot.cmdBuffer,
				m_impl->swapchainImages[imgIdx],
				VK_IMAGE_ASPECT_COLOR_BIT,
				0u,
				1u,
				m_impl->swapchainLayouts[imgIdx],
				VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
			m_impl->swapchainLayouts[imgIdx] = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
		}

		if (slot.timestampPool && m_impl->vk.vkCmdWriteTimestamp)
		{
			m_impl->vk.vkCmdWriteTimestamp(slot.cmdBuffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, slot.timestampPool, 1u);
			slot.timestampWritten = true;
		}
		m_impl->vk.vkEndCommandBuffer(slot.cmdBuffer);

		VkCommandBuffer submitCmds[2] = {};
		uint32_t submitCmdCount = 0u;
		if (slot.prePassCmdHasWork)
		{
			if (slot.prePassCmdOpen)
			{
				m_impl->vk.vkEndCommandBuffer(slot.prePassCmdBuffer);
				slot.prePassCmdOpen = false;
			}
			submitCmds[submitCmdCount++] = slot.prePassCmdBuffer;
		}
		submitCmds[submitCmdCount++] = slot.cmdBuffer;

		const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		VkSemaphore renderFinished = m_impl->renderFinishedSems[imgIdx];
		VkSubmitInfo submit = {};
		submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
		if (!slot.imageAvailableConsumed)
		{
			submit.waitSemaphoreCount = 1u;
			submit.pWaitSemaphores = &slot.imageAvailableSem;
			submit.pWaitDstStageMask = &waitStage;
		}
		submit.commandBufferCount = submitCmdCount;
		submit.pCommandBuffers = submitCmds;
		submit.signalSemaphoreCount = 1u;
		submit.pSignalSemaphores = &renderFinished;

		if (m_impl->vk.vkQueueSubmit(m_impl->graphicsQueue, 1u, &submit, slot.inFlightFence) != VK_SUCCESS)
		{
			m_impl->vk.vkDestroyFence(m_impl->device, slot.inFlightFence, nullptr);
			VkFenceCreateInfo fci = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, VK_FENCE_CREATE_SIGNALED_BIT };
			m_impl->vk.vkCreateFence(m_impl->device, &fci, nullptr, &slot.inFlightFence);
			slot.fenceSignaled = true;
			slot.prePassCmdHasWork = false;
			m_impl->frameStarted = false;
			m_impl->hasAcquiredImage = false;
			m_impl->hasLastPresentedSnapshot = false;
			m_impl->lastPresentedLayout = VK_IMAGE_LAYOUT_UNDEFINED;
			m_impl->setError("vkQueueSubmit failed");
			return false;
		}
		slot.prePassCmdHasWork = false;
		slot.fenceSignaled = true;
		slot.frameId = m_impl->currentFrameId;
		m_impl->lastSubmittedFrameId = m_impl->currentFrameId;
		++m_impl->currentFrameId;

		VkPresentInfoKHR presentInfo = {};
		presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
		presentInfo.waitSemaphoreCount = 1u;
		presentInfo.pWaitSemaphores = &renderFinished;
		presentInfo.swapchainCount = 1u;
		presentInfo.pSwapchains = &m_impl->swapchain;
		presentInfo.pImageIndices = &imgIdx;

		const VkResult pres = m_impl->vk.vkQueuePresentKHR(m_impl->presentQueue, &presentInfo);
		if (pres == VK_ERROR_OUT_OF_DATE_KHR || pres == VK_SUBOPTIMAL_KHR)
		{
			m_impl->swapchainOutOfDate = true;
		}
		m_impl->hasLastPresentedSnapshot = copiedSnapshot && (pres == VK_SUCCESS || pres == VK_SUBOPTIMAL_KHR);

		m_impl->frameStarted = false;
		m_impl->hasAcquiredImage = false;
		slot.imageAvailableConsumed = false;
		m_impl->frameIndex = (m_impl->frameIndex + 1u) % kFramesInFlight;
	}

	return true;
}

uint64_t VulkanBackend::queryLastGpuFrameTimeNs() const
{
	return m_impl ? m_impl->lastGpuFrameTimeNs : 0u;
}

uint64_t VulkanBackend::queryLastGpuFrameSample(uint64_t *outSeq) const
{
	if (!m_impl)
	{
		if (outSeq) *outSeq = 0u;
		return 0u;
	}
	if (outSeq) *outSeq = m_impl->lastGpuFrameSeq;
	return m_impl->lastGpuFrameTimeNs;
}

} // namespace Vulkan
} // namespace Graphics
} // namespace GeneralsX
